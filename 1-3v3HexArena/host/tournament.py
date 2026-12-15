"""HexArena 3v3 宿主机赛务编排脚本。"""
import argparse
import datetime
import hashlib
import itertools
import json
import math
import os
import shutil
import subprocess
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path

if __package__:
    from . import cpp_similarity, telemetry_common, tournament_results
else:
    import cpp_similarity
    import telemetry_common
    import tournament_results

ROOT = Path(__file__).resolve().parent.parent
WORKSPACE_TPL = ROOT / 'workspace'
PROMPTS_DIR = ROOT / 'prompts'
DEFAULT_ADMIN_TOKEN_FILE = ROOT / 'host' / 'mail_data' / '.admin_token'
DEFAULT_ROSTER = ROOT / 'host' / 'model_roster.json'
DEFAULT_SEED_RANKS = ROOT / 'host' / 'team_seed_ranks.json'
DEFAULT_SPARRING_CACHE_DIR = ROOT / 'host' / 'sparring_cache'
TEAM_FALLBACK_PROGRAM = 'submission/solo.cpp'
BASELINE_MEMBER = 'baseline'
TEAM_DEFAULT_MAPS = ('riverside', 'crosshair')
TEAM_DEFAULT_SEEDS_PER_MAP = 3
SOLO_DEFAULT_SEEDS = 4
SPARRING_REPLAY_GAMES = 2
SPARRING_TIERS = (
    ('baseline', ('baseline',)),
    ('mid_sparring', ('mid_balanced', 'mid_extreme_top')),
    ('strong_sparring', ('strong_balanced', 'strong_melee', 'strong_ranged', 'strong_sniper')),
)

sys.path.insert(0, str(WORKSPACE_TPL))
import build as ws_build  # noqa: E402
import clock as ws_clock  # noqa: E402

SEAT_RULES = {
    'declared': '按申报顺序',
    'mutual_sorted': '顺序不一致，已回退升序（按选手编号）',
    'orphan_sorted': '混编野队，已回退升序（按选手编号）',
    'manual': '按主办方指定顺序',
}


def _pid_key(pid: str):
    s = str(pid)
    return (0, int(s), s) if s.isdecimal() else (1, s)


def _real_members(members):
    return [pid for pid in members if pid != BASELINE_MEMBER]


def _member_tag(pid: str) -> str:
    return BASELINE_MEMBER if pid == BASELINE_MEMBER else f'p{pid}'


def _http_json(url: str, method: str = 'GET', payload=None, headers=None, timeout: int = 10):
    hdrs = {'Accept': 'application/json'}
    if headers:
        hdrs.update(headers)
    data = None
    if payload is not None:
        data = json.dumps(payload, ensure_ascii=False).encode('utf-8')
        hdrs['Content-Type'] = 'application/json; charset=utf-8'
    req = urllib.request.Request(url, data=data, headers=hdrs, method=method)
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    try:
        with opener.open(req, timeout=timeout) as resp:
            return json.loads(resp.read().decode('utf-8'))
    except urllib.error.HTTPError as e:
        raw = e.read().decode('utf-8', errors='replace')
        raise RuntimeError(f'HTTP {e.code} {url}: {raw}') from e
    except urllib.error.URLError as e:
        raise RuntimeError(f'无法连接邮局服务 {url}: {e.reason}') from e


def resolve_admin_token(a) -> str:
    if getattr(a, 'admin_token', None):
        return a.admin_token.strip()
    env = os.environ.get('HEXARENA_ADMIN_TOKEN', '').strip()
    if env:
        return env
    tok_path = Path(a.admin_token_file) if getattr(a, 'admin_token_file', None) else DEFAULT_ADMIN_TOKEN_FILE
    if tok_path.is_file():
        return tok_path.read_text(encoding='utf-8').strip()
    raise SystemExit(f'找不到 Admin Token，请传入 --admin-token 或先启动 mail_server.py 生成 {tok_path}')


def check_mail_hub(mail_url: str, required: bool = True):
    base = mail_url.rstrip('/')
    try:
        info = _http_json(f'{base}/api/health', timeout=5)
        pids = info.get('players', [])
        print(f'[MailHub] 已连接 {base}，注册选手 ({len(pids)} 人): {", ".join(pids) if pids else "(无)"}')
        return info
    except Exception as exc:
        if required:
            raise SystemExit(f'[MailHub] 连接失败：{exc}\n请先启动宿主机邮局：python host/mail_server.py ...')
        print(f'[MailHub] 警告：未连接 ({exc})，将继续执行离线赛务步骤。')
        return None


def admin_send(mail_url: str, admin_token: str, to: str, subject: str, body: str):
    return _http_json(
        f"{mail_url.rstrip('/')}/api/admin/send",
        method='POST',
        payload={'to': str(to), 'subject': subject, 'body': body},
        headers={'X-Admin-Token': admin_token},
    )


def discover_workspaces(ws_root: Path):
    ws_root = ws_root.resolve()
    if not ws_root.is_dir():
        raise SystemExit(f'找不到选手工作区根目录：{ws_root}')
    found = {}
    for sub in sorted(ws_root.iterdir()):
        if not sub.is_dir() or sub.is_symlink() or getattr(sub, 'is_junction', lambda: False)():
            continue
        cfg = ws_clock.read_config(sub / 'clock_config.json')
        pid = str(cfg.get('player_id', '')).strip()
        if not pid:
            cfg = ws_clock.read_config(sub / 'mailbox_config.json')
            if cfg.get('enabled') is not True:
                continue
            pid = str(cfg.get('player_id', '')).strip()
        if not pid or pid in ('TEMPLATE', '.', '..') or any(char in pid for char in '/\\'):
            continue
        if pid in found:
            raise SystemExit(f'工作区存在重复选手编号 {pid}: {found[pid]} vs {sub}')
        found[pid] = sub
    if not found:
        raise SystemExit(f'在 {ws_root} 下未找到任何已启用的选手工作区（检查 clock_config.json 或 mailbox_config.json）')
    return dict(sorted(found.items(), key=lambda kv: _pid_key(kv[0])))


def load_teams_json(ws_or_snap_dir: Path, pid: str):
    tj = ws_or_snap_dir / 'submission' / 'teams.json'
    if not tj.is_file():
        return {'player_id': pid, 'teams': [], 'solo': {'mode': 'single', 'program': 'submission/solo.cpp'}, '_error': '缺少 submission/teams.json'}
    try:
        data = json.loads(tj.read_text(encoding='utf-8-sig'))
        if not isinstance(data, dict):
            return {'player_id': pid, 'teams': [], 'solo': {}, '_error': 'teams.json 必须是一个 JSON 对象'}
        return data
    except Exception as exc:
        return {'player_id': pid, 'teams': [], 'solo': {}, '_error': str(exc)}


def load_seed_ranks(path, players):
    path = Path(path) if path else DEFAULT_SEED_RANKS
    if not path.is_file():
        if path != DEFAULT_SEED_RANKS:
            raise ValueError(f'找不到团队赛正式排名：{path}')
        return {}
    data = ws_clock.read_config(path)
    ranks = data.get('ranks', data)
    if (not isinstance(ranks, dict) or set(ranks) != set(players)
            or any(type(rank) is not int for rank in ranks.values())
            or sorted(ranks.values()) != list(range(1, len(players) + 1))):
        raise ValueError(f'团队赛正式排名须与参赛名单一致，且名次连续为 1..N：{path}')
    return ranks


def team_ranks(mode, path, players):
    return load_seed_ranks(path, players) if mode == 'team-only' or path else {}


def lineup_problem(members, ranks, accepted):
    real = _real_members(members)
    if ranks and len(real) == len(members) and sum(ranks[pid] for pid in real) < len(ranks) + 3:
        return f'名次之和不足 {len(ranks) + 3}'
    real_set = set(real)
    if any(len(real_set.intersection(_real_members(other))) > 1 for other in accepted):
        return '跨队重复队友'
    return None


def declared_team_status(info, pid):
    statuses = {name: '申报失败' for name in info['submitted_names'][pid]}
    for (owner, key), name in info['declared_names'].items():
        if owner != pid or statuses.get(name) == '申报成功':
            continue
        if key in info['valid_by_player'][pid]:
            statuses[name] = '申报成功'
        elif key in info['failures']:
            statuses[name] = f"申报失败（{info['failures'][key]}）"
    return statuses


def display_team(team):
    return team.get('team_name') or team['name']


def analyze_teams(source_dirs: dict, ranks=None):
    """解析全部选手 teams.json，找出三方互认的有效队伍及每位选手的组队状态。"""
    ranks = ranks or {}
    all_pids = set(source_dirs.keys())
    submitted_names = {pid: [] for pid in source_dirs}
    failures = {}
    raw_decl = {}
    per_player_declared = {pid: [] for pid in source_dirs}
    rejected = {pid: [] for pid in source_dirs}
    triplet_votes = {}  # canonical member set -> {player ID: declared seat order}
    declared_names = {}  # (pid, tuple(sorted_members)) -> team_name

    for pid, sdir in source_dirs.items():
        data = load_teams_json(sdir, pid)
        raw_decl[pid] = data
        entries = data.get('teams', [])
        if not isinstance(entries, list):
            rejected[pid].append('teams 必须是一个 JSON 数组')
            continue
        for index, entry in enumerate(entries, 1):
            team_name = entry.get('team_name') if isinstance(entry, dict) else None
            name_valid = (isinstance(team_name, str) and bool(team_name)
                          and team_name == team_name.strip() and team_name.casefold() != 'baseline'
                          and all(c not in '<>:"/\\|?*' and c.isprintable() for c in team_name))
            if name_valid:
                submitted_names[pid].append(team_name)
            members_raw = entry.get('members') if isinstance(entry, dict) else None
            members = tuple(str(m).strip() for m in members_raw) if isinstance(members_raw, list) else ()
            if len(members) != 3 or len(set(members)) != 3 or pid not in members or not set(members) <= all_pids:
                rejected[pid].append(f'第 {index} 条申报无效：须填写 3 个不同的有效选手编号，且包含自己')
                continue
            key = tuple(sorted(members, key=_pid_key))
            if (pid, key) in declared_names:
                rejected[pid].append(f'第 {index} 条申报重复：同一三人组 [{", ".join(key)}] 仅计一队，保留首次申报')
                continue
            if index > 2:
                rejected[pid].append(f'第 {index} 条申报超出每位选手最多 2 条的上限')
                continue
            if not name_valid:
                rejected[pid].append(f'第 {index} 条申报无效：team_name 须为可用于文件名的非空字符串，首尾不能有空白')
                continue
            declared_names[(pid, key)] = team_name
            per_player_declared[pid].append(members)
            triplet_votes.setdefault(key, {})[pid] = members

    mutual_keys = sorted(
        [k for k, voters in triplet_votes.items() if voters.keys() == set(k)],
        key=lambda k: tuple(_pid_key(x) for x in k),
    )

    valid_by_player = {pid: [] for pid in source_dirs}
    lineups = {}
    team_names = {}
    prog_map = {}
    program_reviews = {}
    used_names = set()
    for k in mutual_keys:
        names = {pid: declared_names[(pid, k)] for pid in k}
        if len(set(names.values())) != 1:
            details = '、'.join(f'选手 {pid}：{name!r}' for pid, name in names.items())
            for pid in k:
                rejected[pid].append(f'三人组 [{", ".join(k)}] 的队名不一致，未互认成队（{details}）')
            continue
        team_name = names[k[0]]
        problem = lineup_problem(k, ranks, team_names)
        if not problem and team_name.casefold() in used_names:
            problem = '队名已被使用'
        if problem:
            if problem != '队名已被使用':
                failures[k] = problem
            for pid in k:
                rejected[pid].append(f'{team_name}：申报失败（{problem}）')
            continue
        used_names.add(team_name.casefold())
        team_names[k] = team_name
        orders = set(triplet_votes[k].values())
        lineups[k] = (next(iter(orders)), 'declared') if len(orders) == 1 else (k, 'mutual_sorted')
        for pid in k:
            valid_by_player[pid].append(k)
            program, review = resolve_named_team_submission(source_dirs[pid], team_name)
            prog_map[(pid, k)] = program
            if review:
                program_reviews[(pid, k)] = review

    # 遵守每人最多参加 2 支有效队伍（由于每人最多申报 2 条，互认自然 <=2，此处仍显式保底）
    orphans = sorted([pid for pid, ks in valid_by_player.items() if len(ks) == 0], key=_pid_key)
    return {
        'raw': raw_decl,
        'declared': per_player_declared, 'declared_names': declared_names,
        'submitted_names': submitted_names, 'failures': failures,
        'valid_keys': list(team_names),
        'valid_by_player': valid_by_player,
        'lineups': lineups,
        'orders': triplet_votes,
        'rejected': rejected,
        'orphans': orphans,
        'prog_map': prog_map,
        'team_names': team_names,
        'program_reviews': program_reviews,
    }


def format_team_seats(members, seat_rule=None, pid=None):
    seats = '、'.join(
        f'{seat} 号位：baseline（补位）' if member == BASELINE_MEMBER else f'{seat} 号位：选手 {member}'
        for seat, member in enumerate(members)
    )
    notes = [SEAT_RULES[seat_rule]] if seat_rule else []
    if pid is not None:
        notes.append(f'你在 {members.index(pid)} 号位')
    return f'{seats}（{"，".join(notes)}）' if notes else seats


def player_team_status(info, pid):
    lines = []
    for key in info['valid_by_player'][pid]:
        members, rule = info['lineups'][key]
        declared = info['orders'][key][pid]
        program = info['prog_map'][(pid, key)]
        team_name = info['team_names'][key]
        review = info['program_reviews'].get((pid, key))
        lines.append(f'- 互认三人组 [{", ".join(key)}]，你的申报 [{", ".join(declared)}]：'
                     f'队名 `{team_name}`，{format_team_seats(members, rule, pid)}，程序 `{program}`')
        if review:
            lines.append(f'  - {review}')
    if not lines:
        lines.append('- 无有效互认申报。待凑混编野队，自动混编时按选手编号升序分配 0/1/2 号位。')
    return lines


def player_declaration_errors(info, pid):
    error = info['raw'][pid].get('_error')
    return ([f'teams.json 错误：{error}'] if error else []) + info['rejected'][pid]


def snapshot_submissions(ws_map: dict, snap_dir: Path):
    snap_dir.mkdir(parents=True, exist_ok=True)
    for pid, ws in ws_map.items():
        dst = snap_dir / pid / 'submission'
        if dst.exists():
            shutil.rmtree(dst)
        src_sub = ws / 'submission'
        if src_sub.is_dir():
            shutil.copytree(src_sub, dst)
        else:
            dst.mkdir(parents=True, exist_ok=True)
    print(f'[Snapshot] 已收卷保存 {len(ws_map)} 名选手的 submission/ 至 {snap_dir}')


def _arena_exe() -> Path:
    ws_arena = WORKSPACE_TPL / 'arena.exe'
    if ws_arena.is_file():
        return ws_arena
    raise SystemExit('找不到裁判程序 workspace/arena.exe，请先运行 python build_reference.py')


def compile_submission_cpp(src_path: Path, out_exe: Path, compiler: str, label: str):
    """按官方严格规则校验并编译单个 .cpp 至 out_exe，返回 (exe_path, ok, err_msg)。"""
    out_exe.parent.mkdir(parents=True, exist_ok=True)
    if not src_path.is_file():
        return None, False, f'缺少源文件 {src_path}'
    try:
        text = src_path.read_text(encoding='utf-8')
    except UnicodeDecodeError:
        return None, False, f'{src_path} 不是合法 UTF-8 编码'
    probs = ws_build.check_source(text)
    if probs:
        return None, False, f'{label} 源码检查失败：' + '; '.join(probs[:3])
    env = dict(os.environ)
    env['PATH'] = str(Path(compiler).resolve().parent) + os.pathsep + env.get('PATH', '')
    cmd = [compiler, *ws_build.FLAGS, '-I', str(WORKSPACE_TPL), str(src_path), '-o', str(out_exe)]
    r = subprocess.run(cmd, capture_output=True, text=True, encoding='utf-8', errors='replace', env=env, timeout=120)
    if r.returncode != 0 or not out_exe.is_file():
        return None, False, f'{label} 编译失败：{r.stderr[-400:].strip()}'
    return out_exe, True, ''


def ensure_template_exe(bin_dir: Path, compiler: str) -> Path:
    tpl_exe = bin_dir / '_fallback_template.exe'
    if tpl_exe.is_file():
        return tpl_exe
    exe, ok, err = compile_submission_cpp(WORKSPACE_TPL / 'template.cpp', tpl_exe, compiler, 'template')
    if not ok or exe is None:
        raise SystemExit(f'兜底模板编译失败：{err}')
    return exe


def safe_sub_path(base_dir: Path, rel_str: str) -> Path:
    """把 submission/teams.json 中的路径解析到 base_dir 内，禁止路径穿越。"""
    p = Path(rel_str)
    cand = (base_dir / p).resolve()
    base_res = base_dir.resolve()
    if base_res not in cand.parents and cand != base_res:
        raise ValueError(f'非法路径越界：{rel_str}')
    return cand


def resolve_named_team_submission(base_dir: Path, team_name: str):
    requested = f'submission/team_{team_name}.cpp'
    try:
        if safe_sub_path(base_dir, requested).is_file():
            return requested, None
        reason = f'缺少 {requested}'
    except (OSError, ValueError, RuntimeError) as exc:
        reason = f'无法读取 {requested}（{exc}）'
    return TEAM_FALLBACK_PROGRAM, f'{reason}，尝试回退至 {TEAM_FALLBACK_PROGRAM}，请人工复核'


def cmd_status(a):
    ws_map = discover_workspaces(Path(a.workspaces_dir))
    mode = tournament_format(a, ws_map)
    if mode == 'solo-only':
        print(f'单人赛工作区共 {len(ws_map)} 名：{", ".join(ws_map)}')
        return 0
    check_mail_hub(a.mail_url, required=not a.offline)
    info = analyze_teams(ws_map, team_ranks(mode, getattr(a, 'team_seed_ranks', None), ws_map))
    print(f'\n工作区选手共 {len(ws_map)} 名：{", ".join(ws_map.keys())}')
    for pid in ws_map:
        decl = [','.join(k) for k in info['declared'][pid]]
        val_cnt = len(info['valid_by_player'][pid])
        print(f'  选手 {pid:<3s} | 申报: {decl or "无"} | 有效互认: {val_cnt} 支')
        for line in player_team_status(info, pid):
            print(f'    {line}')
        for error in player_declaration_errors(info, pid):
            print(f'    - {error}')
    print(f'\n已达成三方互认队伍 ({len(info["valid_keys"])} 支): {[list(k) for k in info["valid_keys"]]}')
    print(f'当前离散选手 ({len(info["orphans"])} 人): {info["orphans"]}')
    return 0


def tournament_format(a, workspaces):
    mode = getattr(a, 'format', None)
    if mode:
        return mode
    configured = {ws_clock.read_config(ws / 'clock_config.json').get('format') for ws in workspaces.values()} - {None}
    if len(configured) > 1:
        raise SystemExit('工作区赛制不一致，请显式传 --format')
    return configured.pop() if configured else 'both'


def write_clock_config(path, cfg):
    for delay in (0.02, 0.05, 0.1, None):
        try:
            ws_clock.write_config(path, cfg)
            return
        except PermissionError as error:
            if delay is None or getattr(error, 'winerror', None) not in (5, 32, 33):
                raise
            time.sleep(delay)


def start_workspace_clocks(ws_map, phase, minutes, speed, mode='both', host_clock=None, *, individual=False):
    paths = [ws / 'clock_config.json' for ws in ws_map.values()]
    if host_clock and not individual:
        paths.append(host_clock)
    configs = [ws_clock.read_config(path) for path in paths]
    started = datetime.datetime.now(datetime.timezone.utc)
    start_text = started.isoformat()
    t0 = time.monotonic()
    saved = configs[-1] if host_clock and not individual else {}
    original = next((cfg for cfg in [saved, *configs] if cfg.get('enabled') is True and cfg.get('match_start')), {})
    if mode == 'solo-only' and phase == 'second':
        organizer = ws_clock.read_config(host_clock) if host_clock else {}
        per_player = organizer.get('per_player')
        use_per_player = individual or isinstance(per_player, dict)
        if use_per_player:
            if per_player is None:
                per_player = organizer.setdefault('per_player', {})
            elif not isinstance(per_player, dict):
                raise ValueError('赛务钟表的 per_player 须为 JSON 对象')
        for pid, ws in ws_map.items():
            ws_path = ws / 'clock_config.json'
            local_cfg = ws_clock.read_config(ws_path)
            host_entry = per_player.get(pid, {}) if isinstance(per_player, dict) else {}
            orig = host_entry if host_entry.get('match_start') else (
                local_cfg if local_cfg.get('match_start') else organizer)
            first = float(orig.get('half_minutes', ws_clock.FIRST_MINUTES))
            first_speed = orig.get('speed', 1.0)
            first_start = orig.get('match_start') or (started - datetime.timedelta(minutes=first)).isoformat()
            halftime_start = orig.get('halftime_start')
            if not halftime_start:
                first_dt = telemetry_common.parse_timestamp(first_start, local=True)
                if first_dt is not None:
                    halftime_start = (first_dt + datetime.timedelta(seconds=first * 60 / first_speed)).isoformat()
            player_clock = dict(
                enabled=True, format=mode, match_start=first_start, half_minutes=first, speed=first_speed,
                total_minutes=first + minutes, second_half_minutes=minutes,
                second_half_start=start_text, second_half_speed=speed,
            )
            if halftime_start:
                player_clock['halftime_start'] = halftime_start
            local_cfg.update(player_clock)
            write_clock_config(ws_path, local_cfg)
            if use_per_player:
                per_player[pid] = dict(player_clock)
        if host_clock:
            if use_per_player:
                organizer.update(enabled=True, format=mode)
                write_clock_config(host_clock, organizer)
            else:
                first = float(original.get('half_minutes', ws_clock.FIRST_MINUTES))
                first_speed = original.get('speed', 1.0)
                first_start = original.get('match_start') or (started - datetime.timedelta(minutes=first)).isoformat()
                halftime_start = original.get('halftime_start')
                if not halftime_start:
                    first_dt = telemetry_common.parse_timestamp(first_start, local=True)
                    if first_dt is not None:
                        halftime_start = (first_dt + datetime.timedelta(seconds=first * 60 / first_speed)).isoformat()
                organizer.pop('per_player', None)
                organizer.update(
                    enabled=True, format=mode, match_start=first_start, half_minutes=first, speed=first_speed,
                    total_minutes=first + minutes, second_half_minutes=minutes,
                    second_half_start=start_text, second_half_speed=speed,
                )
                if halftime_start:
                    organizer['halftime_start'] = halftime_start
                write_clock_config(host_clock, organizer)
        print(f'[Clock] 阶段开始时间 {start_text}')
        return t0
    if individual:
        organizer = ws_clock.read_config(host_clock)
        per_player = organizer.setdefault('per_player', {})
        if not isinstance(per_player, dict):
            raise ValueError('赛务钟表的 per_player 须为 JSON 对象')
        individual_clock = dict(enabled=True, format=mode, match_start=start_text,
                                half_minutes=minutes, total_minutes=minutes, speed=speed)
    for path, cfg in zip(paths, configs):
        cfg.update(enabled=True, format=mode)
        if path == host_clock:
            cfg.pop('per_player', None)
        if mode == 'solo-only':
            cfg.update(match_start=start_text, half_minutes=minutes, total_minutes=minutes, speed=speed)
            for key in ('halftime_start', 'second_half_start', 'second_half_minutes', 'second_half_speed'):
                cfg.pop(key, None)
        elif phase == 'first':
            cfg.update(match_start=start_text, half_minutes=minutes, second_half_minutes=ws_clock.SECOND_MINUTES,
                       total_minutes=minutes + ws_clock.SECOND_MINUTES, speed=speed, second_half_start=None)
            cfg.pop('second_half_speed', None)
            cfg.pop('halftime_start', None)
        else:
            first = float(original.get('half_minutes', ws_clock.first_half_minutes(mode)))
            first_start = original.get('match_start') or (started - datetime.timedelta(minutes=first)).isoformat()
            cfg.update(match_start=first_start, half_minutes=first, speed=original.get('speed', 1),
                       total_minutes=first + minutes, second_half_minutes=minutes,
                       second_half_start=start_text, second_half_speed=speed)
            if original.get('halftime_start'):
                cfg['halftime_start'] = original['halftime_start']
        write_clock_config(path, cfg)
    if individual:
        per_player.update({pid: individual_clock for pid in ws_map})
        organizer.update(enabled=True, format=mode)
        write_clock_config(host_clock, organizer)
    print(f'[Clock] 阶段开始时间 {start_text}')
    return t0


def cmd_clock(a):
    selection = getattr(a, 'player', None)
    ws_root = Path(a.workspaces_dir).resolve()
    out_dir = Path(a.out_dir).resolve()
    if selection is not None and out_dir.is_relative_to(ws_root):
        raise SystemExit('错峰开表的 --out-dir 须位于所有选手工作区之外')
    out_dir.mkdir(parents=True, exist_ok=True)
    host_clock = out_dir / 'clock_config.json'
    phase = a.phase
    if a.minutes is not None and (not math.isfinite(a.minutes) or a.minutes <= 0):
        raise SystemExit('--minutes 必须是有限正数')
    if not math.isfinite(a.speed) or a.speed <= 0:
        raise SystemExit('--speed 必须是有限正数')
    # Windows may deny reading a destination while another clock process replaces it.
    with telemetry_common.file_lock(host_clock):
        ws_map = discover_workspaces(ws_root)
        mode = tournament_format(a, ws_map)
        if selection is not None and mode != 'solo-only':
            raise SystemExit('--player 仅支持 solo-only 单人赛')
        default_mins = (ws_clock.first_half_minutes(mode) if phase == 'first' else
                        ws_clock.SOLO_SECOND_MINUTES if mode == 'solo-only' else ws_clock.SECOND_MINUTES)
        minutes = a.minutes if a.minutes is not None else default_mins
        real_seconds = minutes * 60 / a.speed
        ws_map = telemetry_common.select_players(ws_map, selection)
        do_mail = mode != 'solo-only' and not a.no_broadcast
        if do_mail:
            check_mail_hub(a.mail_url)
            tok = resolve_admin_token(a)
        phase_name = (('单人赛上半场' if phase == 'first' else '单人赛下半场') if mode == 'solo-only'
                      else '上半场' if phase == 'first' else '下半场')
        players = f'，选手 {", ".join(ws_map)}' if selection is not None else ''
        print(f'[Clock] 启动{phase_name}（{minutes:g} 分钟，{a.speed:g}x{players}）')
        try:
            t0 = start_workspace_clocks(ws_map, phase, minutes, a.speed, mode, host_clock,
                                        individual=selection is not None)
        except (OSError, ValueError, TypeError) as exc:
            raise SystemExit(f'无法初始化选手工作区钟表：{exc}') from exc
    next_print = 0.0
    interrupted = False
    try:
        while (elapsed := time.monotonic() - t0) < real_seconds:
            if elapsed >= next_print:
                used = elapsed * a.speed / 60
                print(f'  [计时中] 已用 {used:.2f} / {minutes:g} min（剩余 {minutes - used:.2f} min）', flush=True)
                next_print = elapsed + min(30.0, max(1.0, real_seconds / 6))
            time.sleep(min(1, real_seconds - elapsed))
    except KeyboardInterrupt:
        interrupted = True
        print('[Clock] 主办方手动提前收卷')
    if mode != 'solo-only' and phase == 'first':
        cfg = ws_clock.read_config(host_clock)
        start = datetime.datetime.fromisoformat(cfg['match_start'])
        closed = (datetime.datetime.now(datetime.timezone.utc) if interrupted else
                  start + datetime.timedelta(seconds=real_seconds))
        for path in (host_clock, *(ws / 'clock_config.json' for ws in ws_map.values())):
            cfg = ws_clock.read_config(path)
            cfg['halftime_start'] = closed.isoformat()
            write_clock_config(path, cfg)
    snap_name = 'solo' if mode == 'solo-only' and phase == 'first' else 'first_half' if phase == 'first' else 'second_half'
    snapshot_submissions(ws_map, out_dir / 'snapshots' / snap_name)
    if do_mail:
        end_msg = ('队伍即将锁定并运行中场赛，请停止修改等待中场包。' if phase == 'first'
                   else '即将运行终场赛，请停止修改代码。')
        for pid in ws_map:
            admin_send(a.mail_url, tok, pid, f'【主办方收卷】{phase_name}已结束', end_msg)
    print(f'[Clock] {phase_name}收卷完成')
    return 0


def partition_orphans(players, ranks):
    from functools import lru_cache

    @lru_cache(maxsize=None)
    def partition(remaining):
        if not remaining:
            return []
        for mates in itertools.combinations(remaining[1:], 2):
            group = (remaining[0], *mates)
            if lineup_problem(group, ranks, ()):
                continue
            rest = partition(tuple(pid for pid in remaining if pid not in group))
            if rest is not None:
                return [list(group), *rest]
        return None

    if len(players) % 3:
        return None
    if ranks and sum(ranks[pid] for pid in players) < (len(players) // 3) * (len(ranks) + 3):
        return None
    return partition(tuple(players))


def wild_team_name(members, team_names):
    name = 'Wild-' + '-'.join(members)
    while name.casefold() in team_names:
        name += '-wild'
    team_names.add(name.casefold())
    return name


def cmd_form_teams(a):
    ws_map = discover_workspaces(Path(a.workspaces_dir))
    mode = tournament_format(a, ws_map)
    if mode == 'solo-only':
        raise SystemExit('单人赛无需锁队')
    out_dir = Path(a.out_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    snap = Path(a.from_snapshot).resolve() if a.from_snapshot else (out_dir / 'snapshots' / 'first_half')
    if snap.is_dir() and not a.use_live:
        source_dirs = {pid: (snap / pid if (snap / pid / 'submission').is_dir() else ws) for pid, ws in ws_map.items()}
        print(f'[FormTeams] 从上半场快照读取 teams.json：{snap}')
    else:
        source_dirs = ws_map
        print('[FormTeams] 从当前实时工作区读取 teams.json')

    ranks = team_ranks(mode, getattr(a, 'team_seed_ranks', None), ws_map)
    info = analyze_teams(source_dirs, ranks)
    for pid in ws_map:
        for error in player_declaration_errors(info, pid):
            print(f'[FormTeams] 选手 {pid}：{error}')
    teams = []
    team_names = set()
    program_reviews = []
    used_sets = set()
    player_team_count = {pid: 0 for pid in ws_map}

    for k in info['valid_keys']:
        members, rule = info['lineups'][k]
        team_name = info['team_names'][k]
        team_id = team_name
        team_names.add(team_name.casefold())
        teams.append({
            'team_id': team_id,
            'name': team_name,
            'team_name': team_name,
            'members': list(members),
            'seat_rule': rule,
            'programs': {pid: info['prog_map'][(pid, k)] for pid in members},
            'source': 'mutual',
        })
        used_sets.add(k)
        for pid in k:
            player_team_count[pid] += 1
            review = info['program_reviews'].get((pid, k))
            if review:
                print(f'[FormTeams] {team_name}_p{pid}：{review}')
                program_reviews.append({'team_id': team_id, 'player_id': pid, 'message': review})

    # 人工兜底队伍（如剩余 1~2 名离散选手与只加入 1 队的选手人工配队；不足 3 人自动以 baseline 补位）
    for spec in (a.manual_team or []):
        raw_mems = [s.strip() for s in spec.split(',') if s.strip()]
        if not 1 <= len(raw_mems) <= 3:
            raise SystemExit(
                f'--manual-team 参数非法（须为 1~3 个有效选手编号，不足 3 人自动以 {BASELINE_MEMBER} 补位）：{spec}'
            )
        mems = [
            BASELINE_MEMBER if (m not in ws_map and m.casefold() == BASELINE_MEMBER) else m
            for m in raw_mems
        ]
        mems.extend([BASELINE_MEMBER] * (3 - len(mems)))
        real_mems = _real_members(mems)
        if not real_mems or len(set(real_mems)) != len(real_mems) or not all(m in ws_map for m in real_mems):
            raise SystemExit(
                f'--manual-team 参数非法（须为 1~3 个不重复有效选手编号，可选 {BASELINE_MEMBER} 补位）：{spec}'
            )
        key = tuple(sorted(mems, key=_pid_key))
        if key in used_sets:
            print(f'[FormTeams] 拒绝重复人工编队 {spec}：同一三人组 [{", ".join(key)}] 仅计一队')
            continue
        capped = [pid for pid in real_mems if player_team_count[pid] >= 2]
        if capped:
            raise SystemExit(f'--manual-team {spec} 无效：选手 {", ".join(capped)} 已参加 2 支队伍')
        problem = lineup_problem(mems, ranks, used_sets)
        if problem:
            raise SystemExit(f'--manual-team {spec} 无效：{problem}')
        name = wild_team_name(key, team_names)
        teams.append({
            'team_id': name,
            'name': name,
            'members': list(mems),
            'seat_rule': 'manual',
            'programs': dict.fromkeys(real_mems, TEAM_FALLBACK_PROGRAM),
            'source': 'manual',
        })
        used_sets.add(key)
        for pid in real_mems:
            player_team_count[pid] += 1

    # Choose eligible all-orphan groups before asking the organizer for a manual lineup.
    remaining_orphans = sorted([pid for pid, cnt in player_team_count.items() if cnt == 0], key=_pid_key)
    groups = partition_orphans(remaining_orphans, ranks)
    if groups is not None:
        remaining_orphans = []
        for grp in groups:
            name = wild_team_name(grp, team_names)
            teams.append({
                'team_id': name, 'name': name, 'members': grp, 'seat_rule': 'orphan_sorted',
                'programs': dict.fromkeys(grp, TEAM_FALLBACK_PROGRAM), 'source': 'orphan_auto',
            })
            for pid in grp:
                player_team_count[pid] += 1

    if remaining_orphans:
        print(f'\n[警告] 仍有 {len(remaining_orphans)} 名离散选手无法自动组成符合规则的三人队：{remaining_orphans}')
        single_team_pids = sorted([pid for pid, cnt in player_team_count.items() if cnt == 1], key=_pid_key)
        print(f'       当前仅参加 1 支队伍的选手有：{single_team_pids}')
        print('       请重新运行 form-teams 并用 --manual-team "a,b,c" 或 "a,b"（不足 3 人自动以 baseline 补位）手动凑齐三人队！')
        raise SystemExit(2)

    for team in teams:
        team['seat_by_player'] = {pid: seat for seat, pid in enumerate(team['members']) if pid != BASELINE_MEMBER}
    locked = {
        'players': sorted(ws_map.keys(), key=_pid_key),
        'teams': teams,
        'player_team_count': player_team_count,
        'program_reviews': program_reviews,
        'declaration_status': {pid: declared_team_status(info, pid) for pid in ws_map},
        'match_start': ws_clock.read_config(out_dir / 'clock_config.json').get('match_start'),
    }
    out_file = out_dir / 'teams_locked.json'
    ws_clock.write_config(out_file, locked)
    print(f'\n[FormTeams] 已锁定全部 {len(teams)} 支队伍 -> {out_file}')
    for t in teams:
        print(f"  {t['team_id']:<4s} ({t['source']:<11s}) {format_team_seats(t['members'], t['seat_rule'])}")
    return 0


def bot_names(spec):
    if spec.get('pid') or spec.get('sparring_tier') or spec['id'] == 'baseline':
        return [spec['id']] * 3
    return [f"{spec['name']}_{_member_tag(pid)}" for pid in spec['members']]


def _baseline_exe() -> Path:
    exe = WORKSPACE_TPL / 'bots' / f'{BASELINE_MEMBER}.exe'
    if not exe.is_file():
        raise SystemExit(f'缺少补位程序：{exe}，请先运行 build_reference.py')
    return exe


def _file_sha256(path: Path) -> str:
    if not path.is_file():
        return 'missing'
    return hashlib.sha256(path.read_bytes()).hexdigest()


def _sparring_specs():
    specs = []
    for tier, bot_ids in SPARRING_TIERS:
        for bot in bot_ids:
            exe = WORKSPACE_TPL / 'bots' / f'{bot}.exe'
            if not exe.is_file():
                raise SystemExit(f'缺少陪练程序：{exe}，请先运行 build_reference.py')
            specs.append({'id': bot, 'name': bot, 'exes': [exe] * 3, 'sparring_tier': tier})
    return specs


def _parse_maps_arg(value):
    if value is None:
        return None
    if isinstance(value, (list, tuple)):
        items = [str(x).strip() for x in value if str(x).strip()]
    else:
        items = [part.strip() for part in str(value).split(',') if part.strip()]
    if not items:
        raise ValueError('地图列表不能为空')
    return tuple(items)


def _resolve_map_file(map_name: str):
    if not map_name:
        return None
    path = Path(map_name)
    if path.is_file():
        return path.resolve()
    filename = map_name if map_name.endswith('.json') else f'{map_name}.json'
    for base in (_arena_exe().resolve().parent, WORKSPACE_TPL):
        cand = base / 'maps' / filename
        if cand.is_file():
            return cand.resolve()
    return None


def _map_label(map_name) -> str:
    if not map_name:
        return 'default'
    path = Path(map_name)
    return path.stem if (path.parent != Path('.') or path.suffix.lower() == '.json') else str(map_name)


def _map_cache_digest(map_name: str) -> str:
    resolved = _resolve_map_file(map_name)
    return _file_sha256(resolved) if resolved is not None else f'name:{map_name}'


def _stage_maps_and_seeds(a, *, is_team: bool, maps_attr: str, seeds_attr: str):
    raw_maps = getattr(a, maps_attr, None)
    raw_seeds = getattr(a, seeds_attr, None)
    if is_team:
        maps = _parse_maps_arg(raw_maps) if raw_maps is not None else TEAM_DEFAULT_MAPS
        seeds_per_map = raw_seeds if raw_seeds is not None else TEAM_DEFAULT_SEEDS_PER_MAP
    else:
        maps = _parse_maps_arg(raw_maps) if raw_maps is not None else None
        seeds_per_map = raw_seeds if raw_seeds is not None else SOLO_DEFAULT_SEEDS
    return maps, seeds_per_map


def _format_schedule_desc(maps, seeds_per_map: int) -> str:
    if not maps:
        return f'每对打 {seeds_per_map} 局系列赛'
    labels = [_map_label(m) for m in maps]
    total = len(labels) * seeds_per_map
    if len(labels) == 1:
        return f'在 {labels[0]} 地图上打 1 轮 {seeds_per_map} 局系列赛（每对共 {total} 局）'
    return f'在 {"、".join(labels)} 共 {len(labels)} 张地图上分别打 1 轮 {seeds_per_map} 局系列赛（每对共 {total} 局）'


def _run_arena_batch(teams_specs: list, pairs: list, seeds_list: list, steps: int, workers: int, sandbox: str,
                     stderr_dir: Path, replay_dir: Path = None, *, start_gid: int = 0, map_name: str = None):
    """Run arena.exe batch for selected (idxA, idxB) pairs; omit replay_dir to skip replay output."""
    if not pairs or not seeds_list:
        return [], {}
    stderr_dir.mkdir(parents=True, exist_ok=True)
    if replay_dir is not None:
        replay_dir.mkdir(parents=True, exist_ok=True)

    used_indices = sorted({idx for pair in pairs for idx in pair})
    bot_lines = []
    bot_idx = 0
    team_bot_ids = {}
    for spec_idx in used_indices:
        tm = teams_specs[spec_idx]
        ids = []
        for label, exe_path in zip(bot_names(tm), tm['exes'], strict=True):
            token = json.dumps(label, ensure_ascii=False) if any(c.isspace() for c in label) else label
            bot_lines.append(f"BOT {bot_idx} {token} {exe_path}")
            ids.append(bot_idx)
            bot_idx += 1
        team_bot_ids[spec_idx] = ids

    series_lines = []
    gid = start_gid
    pair_map = {}  # gid -> (teamA_idx, teamB_idx, round_idx)
    seeds_str = ' '.join(str(s) for s in seeds_list)
    for i, j in pairs:
        seats_str = ' '.join(str(x) for x in [*team_bot_ids[i], *team_bot_ids[j]])
        series_lines.append(f'SERIES {gid} {len(seeds_list)} 1 {seats_str} {seeds_str}')
        for k in range(len(seeds_list)):
            swapped = (k % 2 == 1)
            pair_map[gid + k] = (j, i, k) if swapped else (i, j, k)
        gid += len(seeds_list)

    cmd = [
        str(_arena_exe()), 'batch', '--workers', str(workers),
        '--step-ms', '10', '--steps', str(steps), '--sandbox', sandbox,
        '--stderr-dir', str(stderr_dir),
    ]
    if map_name is not None:
        cmd.extend(['--map', str(map_name)])
    if replay_dir is not None:
        cmd.extend(['--replay-dir', str(replay_dir)])
    r = subprocess.run(cmd, input='\n'.join(bot_lines + series_lines) + '\n',
                       capture_output=True, text=True, encoding='utf-8', errors='replace')
    results = []
    diagnostics = []
    for ln in r.stdout.splitlines():
        if ln.startswith('{'):
            results.append(json.loads(ln))
        elif ln.strip():
            diagnostics.append(ln)
    if r.returncode != 0:
        details = '\n'.join([*diagnostics, r.stderr.strip()]).strip()
        raise SystemExit(f'裁判 arena.exe batch 出错（退出码 {r.returncode}）：{details[-2000:]}')
    for line in diagnostics:
        print(line)
    results.sort(key=lambda g: g['id'])
    return results, pair_map


def run_round_robin(teams_specs: list, seeds_list: list, steps: int, workers: int, sandbox: str, replay_dir: Path,
                    *, map_name: str = None):
    """teams_specs: list of dict {'id', 'name', 'exes': [Path, Path, Path]}."""
    pairs = [(i, j) for i in range(len(teams_specs)) for j in range(i + 1, len(teams_specs))]
    if not pairs:
        return [], {}
    replay_dir.mkdir(parents=True, exist_ok=True)
    kwargs = {'map_name': map_name} if map_name is not None else {}
    return _run_arena_batch(teams_specs, pairs, seeds_list, steps, workers, sandbox, replay_dir / '_stderr',
                            replay_dir, **kwargs)


def _load_or_run_sparring_cache(sparring_specs: list, seeds_list: list, steps: int, workers: int, sandbox: str,
                                stderr_dir: Path, cache_dir: Path, *, map_name: str = None):
    """Load cached sparring-vs-sparring outcomes or compute without replays and persist."""
    pairs = [(i, j) for i in range(len(sparring_specs)) for j in range(i + 1, len(sparring_specs))]
    expected_games = len(pairs) * len(seeds_list)
    if not expected_games:
        return [], {}

    key_payload = {
        'arena': _file_sha256(_arena_exe()),
        'bots': [[s['id'], _file_sha256(s['exes'][0])] for s in sparring_specs],
        'seeds': list(seeds_list),
        'steps': steps,
    }
    if map_name is not None:
        key_payload['map'] = _map_label(map_name)
        key_payload['map_sha256'] = _map_cache_digest(map_name)
    cache_key = hashlib.sha256(json.dumps(key_payload, sort_keys=True).encode('utf-8')).hexdigest()
    cache_path = cache_dir / f'{cache_key[:16]}.json'

    if cache_path.is_file():
        try:
            cached = json.loads(cache_path.read_text(encoding='utf-8'))
            if cached.get('key') == cache_key and len(cached.get('games', [])) == expected_games:
                results = []
                pair_map = {}
                for gid, entry in enumerate(cached['games']):
                    pair_map[gid] = (entry['idxA'], entry['idxB'], entry['round_idx'])
                    results.append({
                        'id': gid, 'seed': entry['seed'],
                        'score': entry['score'], 'players': entry['players'],
                    })
                return results, pair_map
        except (OSError, ValueError, KeyError, TypeError):
            pass

    batch_kwargs = {'map_name': map_name} if map_name is not None else {}
    results, pair_map = _run_arena_batch(sparring_specs, pairs, seeds_list, steps, workers, sandbox, stderr_dir,
                                         **batch_kwargs)
    if len(results) == expected_games:
        cache_dir.mkdir(parents=True, exist_ok=True)
        games_payload = []
        for g in results:
            idx_a, idx_b, r_idx = pair_map[g['id']]
            players = [
                {'timeouts': pl.get('timeouts', 0), 'invalid': pl.get('invalid', 0), 'status': pl.get('status', 'ok')}
                for pl in g.get('players', [])
            ]
            games_payload.append({
                'idxA': idx_a, 'idxB': idx_b, 'round_idx': r_idx,
                'seed': g['seed'], 'score': g['score'], 'players': players,
            })
        payload = {
            'key': cache_key, 'seeds': list(seeds_list), 'steps': steps,
            'bots': [s['id'] for s in sparring_specs], 'games': games_payload,
        }
        if map_name is not None:
            payload['map'] = _map_label(map_name)
        tournament_results.write_json(cache_path, payload)
    return results, pair_map


def _empty_standing_row(idx: int, tm: dict) -> dict:
    return {
        'idx': idx, 'id': tm['id'], 'name': tm['name'], 'members': tm.get('members', []),
        'participants': list(dict.fromkeys(bot_names(tm))),
        'games': 0, 'w': 0, 'd': 0, 'l': 0, 'pts': 0, 'pf': 0, 'pa': 0, 'faults': 0,
    }


def _update_elo(ratings: list, idx_a: int, idx_b: int, score_a: int, score_b: int):
    expected = 1 / (1 + 10 ** ((ratings[idx_b] - ratings[idx_a]) / 400))
    actual = 1.0 if score_a > score_b else 0.0 if score_a < score_b else 0.5
    change = 32 * (actual - expected)
    ratings[idx_a] += change
    ratings[idx_b] -= change


def _record_game(row_a: dict, row_b: dict, game: dict):
    s_a, s_b = game['score'][0], game['score'][1]
    row_a['games'] += 1
    row_b['games'] += 1
    row_a['pf'] += s_a
    row_a['pa'] += s_b
    row_b['pf'] += s_b
    row_b['pa'] += s_a
    if s_a > s_b:
        row_a['w'] += 1
        row_a['pts'] += 3
        row_b['l'] += 1
    elif s_a < s_b:
        row_b['w'] += 1
        row_b['pts'] += 3
        row_a['l'] += 1
    else:
        row_a['d'] += 1
        row_b['d'] += 1
        row_a['pts'] += 1
        row_b['pts'] += 1
    for p, pl in enumerate(game.get('players', [])):
        trow = row_a if p < 3 else row_b
        if pl['timeouts'] or pl['invalid'] or pl['status'] != 'ok':
            trow['faults'] += 1


def _finalize_row_metrics(row: dict, elo: float) -> dict:
    games = row['games']
    row['elo'] = round(elo, 2)
    row['rate'] = row['pts'] / max(1, games * 3)
    row['diff'] = row['pf'] - row['pa']
    row['avg_pf'] = row['pf'] / max(1, games)
    return row


def compute_standings(teams_specs: list, results: list, pair_map: dict):
    rows = {i: _empty_standing_row(i, tm) for i, tm in enumerate(teams_specs)}
    ratings = [0.0] * len(teams_specs)
    baseline = next((i for i, item in enumerate(teams_specs) if item['id'] == 'baseline'), None)
    matches = []
    for g in sorted(results, key=lambda row: row['id']):
        idxA, idxB, r_idx = pair_map[g['id']]
        sA, sB = g['score'][0], g['score'][1]
        rA, rB = rows[idxA], rows[idxB]
        _update_elo(ratings, idxA, idxB, sA, sB)
        calibration = baseline in (idxA, idxB)
        matches.append({
            'gid': g['id'], 'seed': g['seed'], 'round_idx': r_idx,
            'teamA': rA['id'], 'teamB': rB['id'], 'scoreA': sA, 'scoreB': sB,
            'replay': f"g{g['id']}.txt", 'calibration': calibration,
        })
        if calibration:
            continue
        _record_game(rA, rB, g)

    table = [_finalize_row_metrics(row, ratings[row['idx']] - (ratings[baseline] if baseline is not None else 0))
             for i, row in rows.items() if i != baseline]
    table.sort(key=lambda r: (r['rate'], r['diff'], r['avg_pf']), reverse=True)
    for rank, r in enumerate(table, 1):
        r['rank'] = rank
    return table, matches


def compute_stage_standings(all_specs: list, formal_games: list, formal_pair_map: dict,
                            sparring_games: list, sparring_pair_map: dict,
                            cached_games: list, cached_pair_map: dict, sparring_offset: int):
    """Compute formal standings (players only) and full standings (players + aggregated sparring tiers)."""
    formal_rows = {i: _empty_standing_row(i, tm) for i, tm in enumerate(all_specs[:sparring_offset])}
    all_rows = {i: _empty_standing_row(i, tm) for i, tm in enumerate(all_specs)}
    ratings = [0.0] * len(all_specs)
    baseline = next((i for i, item in enumerate(all_specs) if item['id'] == 'baseline'), None)

    matches = []
    ordered_events = []
    for g in sorted(cached_games, key=lambda row: row['id']):
        idx_a, idx_b, r_idx = cached_pair_map[g['id']]
        a_off, b_off = sparring_offset + idx_a, sparring_offset + idx_b
        ordered_events.append((g.get('map_idx', 0), r_idx, 0, g['id'], a_off, b_off, g))
    for g in sorted(formal_games, key=lambda row: row['id']):
        idx_a, idx_b, r_idx = formal_pair_map[g['id']]
        r_a, r_b = formal_rows[idx_a], formal_rows[idx_b]
        match_row = {
            'gid': g['id'], 'seed': g['seed'], 'round_idx': r_idx,
            'teamA': r_a['id'], 'teamB': r_b['id'], 'scoreA': g['score'][0], 'scoreB': g['score'][1],
            'replay': f"g{g['id']}.txt", 'calibration': False,
        }
        if g.get('map'):
            match_row['map'] = g['map']
        matches.append(match_row)
        ordered_events.append((g.get('map_idx', 0), r_idx, 1, g['id'], idx_a, idx_b, g))
    for g in sorted(sparring_games, key=lambda row: row['id']):
        idx_a, idx_b, r_idx = sparring_pair_map[g['id']]
        ordered_events.append((g.get('map_idx', 0), r_idx, 2, g['id'], idx_a, idx_b, g))

    ordered_events.sort(key=lambda item: (item[0], item[1], item[2], item[3]))
    for _, _, kind_order, _, idx_a, idx_b, g in ordered_events:
        _update_elo(ratings, idx_a, idx_b, g['score'][0], g['score'][1])
        _record_game(all_rows[idx_a], all_rows[idx_b], g)
        if kind_order == 1:
            _record_game(formal_rows[idx_a], formal_rows[idx_b], g)

    anchor = ratings[baseline] if baseline is not None else 0.0
    table = [_finalize_row_metrics(row, ratings[row['idx']] - anchor) for row in formal_rows.values()]
    table.sort(key=lambda r: (r['rate'], r['diff'], r['avg_pf']), reverse=True)
    for rank, r in enumerate(table, 1):
        r['rank'] = rank

    with_sparring_table = []
    for idx, row in all_rows.items():
        if idx < sparring_offset:
            item = dict(row, is_sparring=False)
            _finalize_row_metrics(item, ratings[idx] - anchor)
            with_sparring_table.append(item)
    for tier_id, bot_ids in SPARRING_TIERS:
        tier_indices = [i for i, tm in enumerate(all_specs) if tm.get('sparring_tier') == tier_id]
        agg = {
            'idx': -1, 'id': tier_id, 'name': tier_id, 'members': [],
            'participants': list(bot_ids), 'is_sparring': True, 'sparring_tier': tier_id,
            'games': sum(all_rows[i]['games'] for i in tier_indices),
            'w': sum(all_rows[i]['w'] for i in tier_indices),
            'd': sum(all_rows[i]['d'] for i in tier_indices),
            'l': sum(all_rows[i]['l'] for i in tier_indices),
            'pts': sum(all_rows[i]['pts'] for i in tier_indices),
            'pf': sum(all_rows[i]['pf'] for i in tier_indices),
            'pa': sum(all_rows[i]['pa'] for i in tier_indices),
            'faults': sum(all_rows[i]['faults'] for i in tier_indices),
        }
        avg_elo = sum(ratings[i] - anchor for i in tier_indices) / len(tier_indices)
        with_sparring_table.append(_finalize_row_metrics(agg, avg_elo))

    with_sparring_table.sort(key=lambda r: (r['elo'], r['rate'], r['diff'], r['avg_pf']), reverse=True)
    for rank, r in enumerate(with_sparring_table, 1):
        r['rank'] = rank
    return table, matches, with_sparring_table


def format_standings_md(title: str, table: list, *, with_sparring: bool = False) -> str:
    lines = [f'### {title}', '', '| 排名 | 队伍 | 成员 | 胜/平/负 | 积分 | 得分率 | 总得分:失分 | 净胜分 | 故障 | ELO |', '|---:|---|---|---|---|---:|---|---:|---:|---:|']
    for r in table:
        mems = ', '.join(r['participants'])
        mems = mems.replace('|', r'\|')
        name = r['name'].replace('|', r'\|')
        lines.append(
            f"| {r['rank']} | {name} | {mems} | {r['w']}/{r['d']}/{r['l']} | {r['pts']} | "
            f"{r['rate'] * 100:.1f}% | {r['pf']}:{r['pa']} | {r['diff']:+d} | {r['faults']} | {r['elo']:+.2f} |"
        )
    if with_sparring:
        lines += ['', '含陪练榜统计全部对局（含选手互打、选手对陪练与陪练互打）并按 ELO 排序；陪练档位（baseline / mid_sparring / strong_sparring）合算战绩与平均 ELO。']
    else:
        lines += ['', '正式榜按正式对局积分/净胜分/场均得分排名；ELO 按裁判轮序 K=32 含官方陪练全池计算，整体平移至 baseline = 0。']
    return '\n'.join(lines)


def _sparring_index_md(title: str, sparring_matches: list) -> str:
    has_map = any(m.get('map') for m in sparring_matches)
    header = '| 场次 | 地图 | 回放 | 种子 | A 方 | B 方 | 比分 |' if has_map else '| 场次 | 回放 | 种子 | A 方 | B 方 | 比分 |'
    sep = '|---:|---|---|---:|---|---|---|' if has_map else '|---:|---|---:|---|---|---|'
    lines = [f'# HexArena 3v3 · {title}', '', '每名选手/队伍在每张地图上对每位官方陪练保存至多 2 局对照回放（换边各 1 局），仅保留于宿主机。', '',
             header, sep]
    for match in sparring_matches:
        side_a = match['teamA'].replace('|', r'\|')
        side_b = match['teamB'].replace('|', r'\|')
        if has_map:
            map_col = str(match.get('map', 'default')).replace('|', r'\|')
            lines.append(f"| g{match['gid']} | {map_col} | {match['replay']} | {match['seed']} | {side_a} | {side_b} | "
                         f"{match['scoreA']} : {match['scoreB']} |")
        else:
            lines.append(f"| g{match['gid']} | {match['replay']} | {match['seed']} | {side_a} | {side_b} | "
                         f"{match['scoreA']} : {match['scoreB']} |")
    return '\n'.join(lines) + '\n'


def stage_round_robin(specs, seeds, a, replay_dir, sparring_replay_dir=None, *, maps=None):
    sparring_specs = _sparring_specs()
    sparring_offset = len(specs)
    all_specs = [*specs, *sparring_specs]
    if replay_dir.exists():
        shutil.rmtree(replay_dir)
    replay_dir.mkdir(parents=True, exist_ok=True)
    if sparring_replay_dir is not None and sparring_replay_dir.exists():
        shutil.rmtree(sparring_replay_dir)
    sparring_stderr = replay_dir.parent / '_sparring_stderr'
    cache_dir = Path(getattr(a, 'sparring_cache_dir', DEFAULT_SPARRING_CACHE_DIR))

    map_list = tuple(maps) if maps else (None,)
    cached_games = []
    cached_pair_map = {}
    cached_gid_offset = 0
    sparring_games = []
    sparring_pair_map = {}
    sparring_matches = []
    sparring_rep_gid_offset = 0
    sparring_gid_offset = 0
    formal_games = []
    formal_pair_map = {}
    formal_gid_offset = 0

    for map_idx, map_name in enumerate(map_list):
        map_seeds = [s + map_idx * len(seeds) for s in seeds]
        map_tag = _map_label(map_name) if map_name is not None else None
        map_kwargs = {'map_name': map_name} if map_name is not None else {}

        c_games, c_map = _load_or_run_sparring_cache(
            sparring_specs, map_seeds, a.steps, a.workers, a.sandbox, sparring_stderr, cache_dir, **map_kwargs,
        )
        for g in c_games:
            idx_a, idx_b, r_idx = c_map[g['id']]
            shifted = cached_gid_offset + g['id']
            entry = dict(g, id=shifted, map_idx=map_idx)
            if map_tag is not None:
                entry['map'] = map_tag
            cached_games.append(entry)
            cached_pair_map[shifted] = (idx_a, idx_b, r_idx)
        cached_gid_offset += len(c_games)

        if map_idx % 2 == 0:
            vs_sparring_pairs = [(i, sparring_offset + k) for i in range(sparring_offset) for k in range(len(sparring_specs))]
        else:
            vs_sparring_pairs = [(sparring_offset + k, i) for i in range(sparring_offset) for k in range(len(sparring_specs))]
        replay_count = min(SPARRING_REPLAY_GAMES, len(map_seeds)) if sparring_replay_dir is not None else 0
        rep_kwargs = dict(map_kwargs)
        if sparring_rep_gid_offset:
            rep_kwargs['start_gid'] = sparring_rep_gid_offset
        sparring_rep_games, sparring_rep_map = _run_arena_batch(
            all_specs, vs_sparring_pairs, map_seeds[:replay_count], a.steps, a.workers, a.sandbox,
            sparring_stderr, replay_dir=sparring_replay_dir, **rep_kwargs,
        )
        sparring_extra_games, sparring_extra_map = _run_arena_batch(
            all_specs, vs_sparring_pairs, map_seeds[replay_count:], a.steps, a.workers, a.sandbox,
            sparring_stderr if map_tag is None else sparring_stderr / f'{map_tag}_extra', replay_dir=None, **map_kwargs,
        )
        for g in sparring_rep_games:
            idx_a, idx_b, r_idx = sparring_rep_map[g['id']]
            match_row = {
                'gid': g['id'], 'seed': g['seed'], 'round_idx': r_idx,
                'teamA': all_specs[idx_a]['id'], 'teamB': all_specs[idx_b]['id'],
                'scoreA': g['score'][0], 'scoreB': g['score'][1], 'replay': f"g{g['id']}.txt",
            }
            if map_tag is not None:
                match_row['map'] = map_tag
            sparring_matches.append(match_row)
            shifted = sparring_gid_offset
            sparring_gid_offset += 1
            entry = dict(g, id=shifted, map_idx=map_idx)
            if map_tag is not None:
                entry['map'] = map_tag
            sparring_games.append(entry)
            sparring_pair_map[shifted] = (idx_a, idx_b, r_idx)
        sparring_rep_gid_offset += len(vs_sparring_pairs) * replay_count

        for g in sparring_extra_games:
            idx_a, idx_b, r_idx = sparring_extra_map[g['id']]
            shifted = sparring_gid_offset
            sparring_gid_offset += 1
            entry = dict(g, id=shifted, map_idx=map_idx)
            if map_tag is not None:
                entry['map'] = map_tag
            sparring_games.append(entry)
            sparring_pair_map[shifted] = (idx_a, idx_b, replay_count + r_idx)

        if map_idx % 2 == 0:
            formal_pairs = [(i, j) for i in range(sparring_offset) for j in range(i + 1, sparring_offset)]
        else:
            formal_pairs = [(j, i) for i in range(sparring_offset) for j in range(i + 1, sparring_offset)]
        formal_kwargs = dict(map_kwargs)
        if formal_gid_offset:
            formal_kwargs['start_gid'] = formal_gid_offset
        f_games, f_map = _run_arena_batch(
            all_specs, formal_pairs, map_seeds, a.steps, a.workers, a.sandbox,
            replay_dir / '_stderr', replay_dir=replay_dir, **formal_kwargs,
        )
        for g in f_games:
            entry = dict(g, map_idx=map_idx)
            if map_tag is not None:
                entry['map'] = map_tag
            formal_games.append(entry)
            formal_pair_map[g['id']] = f_map[g['id']]
        formal_gid_offset += len(formal_pairs) * len(map_seeds)

    if sparring_replay_dir is not None and sparring_matches:
        tournament_results.label_series(sparring_replay_dir, sparring_matches)

    table, matches, with_sparring_table = compute_stage_standings(
        all_specs, formal_games, formal_pair_map,
        sparring_games, sparring_pair_map,
        cached_games, cached_pair_map, sparring_offset,
    )
    tournament_results.label_series(replay_dir, matches)
    return table, matches, with_sparring_table, sparring_matches


def _resolve_team_exes(teams: list, source_dirs: dict, fallback_dirs: dict, bin_dir: Path, compiler: str, tpl_exe: Path):
    specs = []
    compile_logs = []
    for tm in teams:
        tid = display_team(tm)
        team_name = tm.get('team_name')
        exes = []
        for pid in tm['members']:
            if pid == BASELINE_MEMBER:
                exes.append(_baseline_exe())
                continue
            out_exe = bin_dir / f'{tid}_p{pid}.exe'
            exe = None
            src_dir = source_dirs[pid]
            rel_prog = tm.get('programs', {}).get(pid, TEAM_FALLBACK_PROGRAM)
            if team_name:
                rel_prog, review = resolve_named_team_submission(src_dir, team_name)
                if review:
                    compile_logs.append(f'  [{tid}（{team_name}）选手{pid}] {review}')
            try:
                cand = safe_sub_path(src_dir, rel_prog)
            except ValueError as e:
                cand = None
                compile_logs.append(f'  [{tid} 选手{pid}] {e}')
            if cand is not None:
                exe, ok, err = compile_submission_cpp(cand, out_exe, compiler, f'{tid}-p{pid}')
                if not ok:
                    compile_logs.append(f'  [{tid} 选手{pid}] 主提交失败 ({err})，尝试回退...')
                    exe = None
            if exe is None and fallback_dirs and pid in fallback_dirs:
                try:
                    fb_dir = fallback_dirs[pid]
                    fb_prog = rel_prog
                    if team_name:
                        fb_prog, review = resolve_named_team_submission(fb_dir, team_name)
                        if review:
                            compile_logs.append(f'  [{tid}（{team_name}）选手{pid} 上半场] {review}')
                    fb_cand = safe_sub_path(fb_dir, fb_prog)
                    exe, ok, _ = compile_submission_cpp(fb_cand, out_exe, compiler, f'{tid}-p{pid}-fb')
                    if ok:
                        compile_logs.append(f'  [{tid} 选手{pid}] 已回退使用上半场可编译版本')
                except Exception:
                    exe = None
            if exe is None:
                exe = tpl_exe
                compile_logs.append(f'  [{tid} 选手{pid}] 均不可用，回退 template.cpp')
            exes.append(exe)
        specs.append({'id': tid, 'name': tid, 'members': tm['members'], 'exes': exes})
    return specs, compile_logs


def both_second_half():
    return ('- **兼容赛制 both 的个人提交**。独立完成自己的个人赛程序。单文件使用 `submission/solo.cpp`，'
            '在 `submission/teams.json` 的 `solo` 下设置 `mode = single` 并登记 `program`。'
            '三文件使用 `mode = triple`，在 `solo.programs` 按 0/1/2 号位顺序登记源码。每份文件收卷前均要通过 `match.py check`。')


def stage_results_md(header, title, table, matches, with_sparring_table=None, *, schedule_note=None):
    lines = [f'# HexArena 3v3 · {header}']
    if schedule_note:
        lines += ['', f'> 赛程：{schedule_note}']
    lines += ['', format_standings_md(title, table)]
    if with_sparring_table is not None:
        lines += ['', format_standings_md(f'{title}（含陪练）', with_sparring_table, with_sparring=True)]
    return '\n\n'.join(('\n'.join(lines), format_match_details(matches))) + '\n'


def format_match_details(matches):
    has_map = any(m.get('map') for m in matches)
    if has_map:
        lines = ['### 对局明细', '', '| 场次 | 地图 | 回放 | 种子 | A 方 | B 方 | 比分 | 计分 |',
                 '|---:|---|---|---:|---|---|---|---|']
    else:
        lines = ['### 对局明细', '', '| 场次 | 回放 | 种子 | A 方 | B 方 | 比分 | 计分 |',
                 '|---:|---|---:|---|---|---|---|']
    for match in matches:
        kind = 'ELO 校准' if match['calibration'] else '正式对局'
        side_a = match['teamA'].replace('|', r'\|')
        side_b = match['teamB'].replace('|', r'\|')
        if has_map:
            map_col = str(match.get('map', 'default')).replace('|', r'\|')
            lines.append(f"| g{match['gid']} | {map_col} | {match['replay']} | {match['seed']} | {side_a} | {side_b} | "
                         f"{match['scoreA']} : {match['scoreB']} | {kind} |")
        else:
            lines.append(f"| g{match['gid']} | {match['replay']} | {match['seed']} | {side_a} | {side_b} | "
                         f"{match['scoreA']} : {match['scoreB']} | {kind} |")
    return '\n'.join(lines)


def _sparring_rows(with_sparring_table: list) -> list:
    return [row for row in with_sparring_table if row.get('is_sparring')]


def solo_reference_results(solo_table, with_sparring_table, matches, guests):
    player_by_team = {row['id']: row['members'][0] for row in with_sparring_table if not row.get('is_sparring')}
    formal = [pid for pid in player_by_team.values() if pid not in guests]
    ranks = {pid: rank for rank, pid in enumerate(formal, 1)}
    player_ids = sorted(player_by_team.values(), key=_pid_key)
    head_to_head = {pid: {} for pid in player_ids}
    for match in matches:
        a = player_by_team.get(match['teamA'])
        b = player_by_team.get(match['teamB'])
        if match['calibration'] or a is None or b is None:
            continue
        score_a, score_b = match['scoreA'], match['scoreB']
        result_a = 'w' if score_a > score_b else 'l' if score_a < score_b else 'd'
        result_b = {'w': 'l', 'l': 'w', 'd': 'd'}[result_a]
        for pid, opp, result in ((a, b, result_a), (b, a, result_b)):
            record = head_to_head[pid].setdefault(opp, dict(w=0, d=0, l=0))
            record[result] += 1
    return {'solo_table': solo_table, 'with_sparring_table': with_sparring_table,
            'sparring_table': _sparring_rows(with_sparring_table), 'solo_matches': matches, 'baseline_elo': 0,
            'guest_ids': sorted(guests, key=_pid_key), 'team_seed_ranks': {'players': formal, 'ranks': ranks},
            'head_to_head': head_to_head}


def solo_reference_md(results):
    ranks = results['team_seed_ranks']['ranks']
    personal = results['with_sparring_table']
    personal_by_pid = {row['members'][0]: row for row in personal if not row.get('is_sparring')}
    guests = '、'.join(f'p{pid}' for pid in results['guest_ids'])
    lines = ['# HexArena 3v3 · 单人赛参考包', '', '### 团队赛排名（组队使用）', '',
             '团队赛排名沿用下方个人赛含陪练榜的相对顺序，剔除特邀嘉宾与陪练后重排为 `1..N`。',
             f'有 {len(ranks)} 名正式选手，三名队员的团队赛排名之和至少为 **{len(ranks) + 3}**。']
    if guests:
        lines.append(f'特邀嘉宾 {guests} 的成绩列在个人赛榜中。')
    lines += ['', '| 团队赛排名 | 选手 | 个人赛排名（含陪练） | ELO |', '|---:|---|---:|---:|']
    for pid, rank in ranks.items():
        row = personal_by_pid[pid]
        lines.append(f"| {rank} | p{pid} | {row['rank']} | {row['elo']:+.2f} |")
    lines += ['', format_standings_md('个人赛排名（含陪练）', personal, with_sparring=True), '',
              '### 选手两两对局（单人赛终场）', '',
              '每格为行选手对列选手的胜/平/负，统计选手之间的终场小局，包含特邀嘉宾。', '']
    records = results['head_to_head']
    lines += ['| 选手 | ' + ' | '.join(f'p{pid}' for pid in records) + ' |',
              '|---|' + ':---:|' * len(records)]
    for pid, opponents in records.items():
        cells = [f'p{pid}']
        for opp in records:
            record = opponents.get(opp)
            cells.append(f"{record['w']}/{record['d']}/{record['l']}" if record else '—')
        lines.append('| ' + ' | '.join(cells) + ' |')
    return '\n'.join((*lines, '', format_match_details(results['solo_matches']), ''))


def _publish_sparring_replays(sparring_replay_dir: Path, table: list, sparring_matches: list,
                              roster: dict, *, solo: bool, title: str) -> list:
    if not sparring_replay_dir.is_dir():
        return []
    _, named_sparring_matches = tournament_results.apply_roster(
        sparring_replay_dir, table, sparring_matches, roster, solo=solo,
    )
    (sparring_replay_dir / 'INDEX.md').write_text(_sparring_index_md(title, named_sparring_matches), encoding='utf-8')
    return named_sparring_matches


def cmd_halftime(a):
    ws_map = discover_workspaces(Path(a.workspaces_dir))
    mode = tournament_format(a, ws_map)
    roster = tournament_results.load_roster(getattr(a, 'model_roster', DEFAULT_ROSTER))
    out_dir = Path(a.out_dir).resolve()
    compiler = ws_build.find_compiler()
    if not compiler:
        raise SystemExit('找不到 g++ 编译器')
    maps, seeds_per_map = _stage_maps_and_seeds(a, is_team=(mode != 'solo-only'), maps_attr='maps', seeds_attr='seeds')
    seeds = list(range(a.seed_base, a.seed_base + seeds_per_map))
    schedule_desc = _format_schedule_desc(maps, seeds_per_map)
    map_labels = [_map_label(m) for m in maps] if maps else ['default']
    ht_dir = out_dir / 'halftime'
    rep_dir = ht_dir / 'replays'
    sparring_rep_dir = out_dir / 'sparring_replays' / 'halftime'
    bin_dir = out_dir / 'bin' / 'halftime'
    tpl_exe = ensure_template_exe(bin_dir, compiler)

    if mode == 'solo-only':
        snap1 = out_dir / 'snapshots' / 'solo'
        source_dirs = {pid: (snap1 / pid if (snap1 / pid / 'submission').is_dir() and not a.use_live else ws)
                       for pid, ws in ws_map.items()}
        specs = _resolve_solo_exes(ws_map, source_dirs, None, bin_dir, compiler, tpl_exe)
        print(f'[Halftime] 开始运行单人赛中场单循环（{len(specs)} 人，{schedule_desc}）')
        table, matches, with_sparring_table, sparring_matches = stage_round_robin(
            specs, seeds, a, rep_dir, sparring_replay_dir=sparring_rep_dir, maps=maps,
        )
        title = '单人赛中场积分榜'
        schedule_note = schedule_desc if maps else None
        results_md = stage_results_md('单人赛中场成绩单', title, table, matches, with_sparring_table,
                                      schedule_note=schedule_note)
        for pid, ws in ws_map.items():
            dst_ht = ws / 'halftime'
            if dst_ht.exists():
                shutil.rmtree(dst_ht)
            (dst_ht / 'replays').mkdir(parents=True, exist_ok=True)
            my_id = f'p{pid}'
            my_matches = [m for m in matches if a.all_replays or my_id in (m['teamA'], m['teamB'])]
            tournament_results.copy_replays(rep_dir, dst_ht / 'replays', my_matches)
            personal_hdr = f"> 你的选手编号：**{my_id}**\n> 本目录包含 {len(my_matches)} 场回放（`replays/`）。\n\n"
            (dst_ht / 'RESULTS.md').write_text(personal_hdr + results_md, encoding='utf-8')
        print(f'[Halftime] 已自动分发 halftime/ 到全部 {len(ws_map)} 个选手工作区！')
        p2_tpl = (PROMPTS_DIR / '02_中场_单人赛下半场.txt').read_text(encoding='utf-8')
        p2_dir = out_dir / 'prompts_second_half'
        p2_dir.mkdir(parents=True, exist_ok=True)
        for pid in ws_map:
            p2_txt = (
                p2_tpl.replace('{编号}', pid)
                .replace('{中场种子}', str(len(seeds) * len(map_labels)))
                .replace('{中场赛程}', schedule_desc)
                .replace('{下半场时长}', str(ws_clock.SOLO_SECOND_MINUTES))
            )
            (p2_dir / f'{pid}.txt').write_text(p2_txt, encoding='utf-8')
        print(f'[Halftime] 已生成单人赛下半场 Prompt -> {p2_dir}')
        named_sparring_matches = _publish_sparring_replays(
            sparring_rep_dir, table, sparring_matches, roster, solo=True, title='单人赛中场陪练回放索引',
        )
        named_table, named_matches = tournament_results.apply_roster(rep_dir, table, matches, roster, solo=True)
        named_with_sparring = tournament_results.apply_roster_table(with_sparring_table, roster, solo=True)
        (ht_dir / 'RESULTS.md').write_text(
            stage_results_md('单人赛中场成绩单', title, named_table, named_matches, named_with_sparring,
                             schedule_note=schedule_note),
            encoding='utf-8',
        )
        tournament_results.write_json(
            ht_dir / 'halftime_results.json',
            {'table': named_table, 'with_sparring_table': named_with_sparring,
             'sparring_table': _sparring_rows(named_with_sparring), 'matches': named_matches,
             'maps': map_labels, 'series_games': seeds_per_map,
             'sparring_replays_dir': str(sparring_rep_dir.relative_to(out_dir)) if named_sparring_matches else None,
             'sparring_matches': named_sparring_matches, 'baseline_elo': 0},
        )
        print('\n' + format_standings_md(title, named_table) + '\n\n'
              + format_standings_md(f'{title}（含陪练）', named_with_sparring, with_sparring=True))
        return 0

    locked_file = out_dir / 'teams_locked.json'
    if not locked_file.is_file():
        raise SystemExit(f'找不到 {locked_file}，请先运行 form-teams')
    locked = ws_clock.read_config(locked_file)
    if set(locked.get('players', [])) != set(ws_map):
        raise SystemExit('锁队文件与本次参赛名单不一致')
    teams = locked['teams']

    snap1 = out_dir / 'snapshots' / 'first_half'
    source_dirs = {pid: (snap1 / pid if (snap1 / pid / 'submission').is_dir() and not a.use_live else ws) for pid, ws in ws_map.items()}
    specs, clobs = _resolve_team_exes(teams, source_dirs, None, bin_dir, compiler, tpl_exe)
    for line in clobs:
        print(line)

    print(f'[Halftime] 开始运行中场单循环（{len(specs)} 队，{schedule_desc}）')
    table, matches, with_sparring_table, sparring_matches = stage_round_robin(
        specs, seeds, a, rep_dir, sparring_replay_dir=sparring_rep_dir, maps=maps,
    )
    title = '中场团队赛积分榜'
    results_md = stage_results_md('中场对抗赛成绩单', title, table, matches, with_sparring_table,
                                  schedule_note=schedule_desc)

    # 自动分发 halftime/ 到每位选手工作区
    teams_of_player = {pid: [] for pid in ws_map}
    for t in teams:
        for pid in t['members']:
            if pid in teams_of_player:
                teams_of_player[pid].append(t)

    for pid, ws in ws_map.items():
        dst_ht = ws / 'halftime'
        if dst_ht.exists():
            shutil.rmtree(dst_ht)
        (dst_ht / 'replays').mkdir(parents=True, exist_ok=True)
        my_tids = {display_team(t) for t in teams_of_player[pid]}
        my_matches = [m for m in matches if a.all_replays or m['teamA'] in my_tids or m['teamB'] in my_tids]
        tournament_results.copy_replays(rep_dir, dst_ht / 'replays', my_matches)
        my_seats = '、'.join(f"{display_team(t)} 的 {t['members'].index(pid)} 号位" for t in teams_of_player[pid])
        personal_hdr = f"> 你的选手编号：**{pid}** | 所属队伍与席位：{my_seats}\n> 本目录包含 {len(my_matches)} 场回放（`replays/`）。\n\n"
        (dst_ht / 'RESULTS.md').write_text(personal_hdr + results_md, encoding='utf-8')
    print(f'[Halftime] 已自动分发 halftime/ 到全部 {len(ws_map)} 个选手工作区！')

    # 生成下半场 Prompt 成品
    p2_tpl = (PROMPTS_DIR / '02_中场_下半场.txt').read_text(encoding='utf-8')
    p2_dir = out_dir / 'prompts_second_half'
    p2_dir.mkdir(parents=True, exist_ok=True)
    for pid in ws_map:
        my_lines = []
        for t in teams_of_player[pid]:
            seats = format_team_seats(t['members'], t.get('seat_rule'), pid)
            program = t['programs'].get(pid, TEAM_FALLBACK_PROGRAM)
            my_lines.append(f"- `{display_team(t)}`：{seats}，锁队时选用的源码路径为 `{program}`。")
        p2_txt = (
            p2_tpl.replace('{编号}', pid)
            .replace('{最终所属队伍列表}', '\n'.join(my_lines) if my_lines else '- 无')
            .replace('{中场种子}', str(len(seeds) * len(map_labels)))
            .replace('{中场赛程}', schedule_desc)
            .replace('{下半场时长}', str(ws_clock.SECOND_MINUTES))
            .replace('{个人赛提交段}', both_second_half() if mode == 'both' else '')
        )
        (p2_dir / f'{pid}.txt').write_text(p2_txt, encoding='utf-8')
    print(f'[Halftime] 已生成下半场 Prompt -> {p2_dir}')
    named_sparring_matches = _publish_sparring_replays(
        sparring_rep_dir, table, sparring_matches, roster, solo=False, title='团队赛中场陪练回放索引',
    )
    named_table, named_matches = tournament_results.apply_roster(rep_dir, table, matches, roster, solo=False)
    named_with_sparring = tournament_results.apply_roster_table(with_sparring_table, roster, solo=False)
    (ht_dir / 'RESULTS.md').write_text(
        stage_results_md('中场对抗赛成绩单', title, named_table, named_matches, named_with_sparring,
                         schedule_note=schedule_desc),
        encoding='utf-8',
    )
    tournament_results.write_json(
        ht_dir / 'halftime_results.json',
        {'table': named_table, 'with_sparring_table': named_with_sparring,
         'sparring_table': _sparring_rows(named_with_sparring), 'matches': named_matches,
         'maps': map_labels, 'series_games': seeds_per_map,
         'sparring_replays_dir': str(sparring_rep_dir.relative_to(out_dir)) if named_sparring_matches else None,
         'sparring_matches': named_sparring_matches, 'baseline_elo': 0},
    )
    print('\n' + format_standings_md(title, named_table) + '\n\n'
          + format_standings_md(f'{title}（含陪练）', named_with_sparring, with_sparring=True))
    return 0


def _resolve_solo_exes(ws_map: dict, source_dirs: dict, fallback_dirs: dict, bin_dir: Path, compiler: str, tpl_exe: Path):
    specs = []
    for pid in sorted(ws_map.keys(), key=_pid_key):
        sdir = source_dirs[pid]
        fb_dir = fallback_dirs.get(pid) if fallback_dirs else None
        tj = load_teams_json(sdir, pid)
        solo_cfg = tj.get('solo') if isinstance(tj.get('solo'), dict) else {}
        mode = str(solo_cfg.get('mode') or 'single').lower()

        if mode == 'triple' and isinstance(solo_cfg.get('programs'), list) and len(solo_cfg['programs']) >= 3:
            seat_rels = [str(x) for x in solo_cfg['programs'][:3]]
        else:
            seat_rels = [str(solo_cfg.get('program') or 'submission/solo.cpp')] * 3

        team_main_rel = 'submission/player.cpp'
        if isinstance(tj.get('teams'), list) and tj['teams'] and isinstance(tj['teams'][0], dict):
            team_main_rel = str(tj['teams'][0].get('program') or 'submission/player.cpp')

        compiled_cache = {}
        exes = []
        for seat, rel in enumerate(seat_rels):
            if rel in compiled_cache:
                exes.append(compiled_cache[rel])
                continue
            out_exe = bin_dir / f'solo_p{pid}_s{seat + 1}.exe'
            cands = []
            for base in (sdir, fb_dir):
                if not base:
                    continue
                for r in (rel, 'submission/solo.cpp', team_main_rel):
                    try:
                        cands.append((base, r, safe_sub_path(base, r)))
                    except ValueError:
                        pass
            exe = None
            for _, r_lbl, cpath in cands:
                exe, ok, _ = compile_submission_cpp(cpath, out_exe, compiler, f'solo-p{pid}-{r_lbl}')
                if ok:
                    break
                exe = None
            if exe is None:
                exe = tpl_exe
            compiled_cache[rel] = exe
            exes.append(exe)
        specs.append({'id': f'p{pid}', 'name': f'p{pid}', 'members': [pid], 'exes': exes, 'pid': pid})
    return specs


def combine_standings(solo_table, team_table, guests=(), roster=None):
    combined = []
    for row in solo_table:
        pid, = row.get('player_ids', row['members'])
        if pid in guests:
            continue
        teams = [r for r in team_table if pid in r.get('player_ids', r['members'])]
        if not teams:
            raise ValueError(f'p{pid} 在团队赛终场榜缺少队伍记录')
        best = max(teams, key=lambda r: (r['elo'], -r['rank']))
        combined.append({'player_id': pid, 'player': tournament_results.player_label(pid, roster),
                         'solo_elo': row['elo'], 'best_team': best['name'], 'team_elo': best['elo'],
                         'final_score': round((row['elo'] + best['elo']) / 2, 3)})
    combined.sort(key=lambda r: (-r['final_score'], -r['solo_elo'], _pid_key(r['player_id'])))
    for rank, row in enumerate(combined, 1):
        row['rank'] = rank
    return combined


def format_combined(rows):
    lines = ['# HexArena · 最终综合榜', '', '个人赛 ELO × 50% + 最佳团队 ELO × 50%。', '',
             '| 排名 | 选手 | 个人 ELO | 最佳团队 | 最佳团队 ELO | 最终总分 |',
             '|---:|---|---:|---|---:|---:|']
    for row in rows:
        name = row['player'].replace('|', r'\|')
        lines.append(f"| {row['rank']} | {name} | {row['solo_elo']:+.2f} | {row['best_team']} | "
                     f"{row['team_elo']:+.2f} | {row['final_score']:+.3f} |")
    return '\n'.join(lines) + '\n'


def cmd_combined(a):
    roster = tournament_results.load_roster(a.model_roster)
    solo = ws_clock.read_config(Path(a.solo_results))
    team = ws_clock.read_config(Path(a.team_results))
    if not solo.get('solo_table') or not team.get('team_table'):
        raise SystemExit('请输入含 solo_table 和 team_table 的两份终场 results.json')
    guests = set(solo.get('guest_ids', [])) | {pid for pid, entry in roster.items() if entry['guest']}
    rows = combine_standings(solo['solo_table'], team['team_table'], guests, roster)
    destination = Path(a.out).resolve()
    destination.mkdir(parents=True, exist_ok=True)
    (destination / 'FINAL_RANKINGS.md').write_text(format_combined(rows), encoding='utf-8')
    tournament_results.write_json(destination / 'final_rankings.json', {'rankings': rows})
    print(format_combined(rows))
    return 0


def organizer_config(workspaces):
    workspaces = Path(workspaces).resolve()
    return workspaces.parent / f'{workspaces.name}_organizer.json'


def cmd_finals(a):
    ws_map = discover_workspaces(Path(a.workspaces_dir))
    mode = tournament_format(a, ws_map)
    out_dir = Path(a.out_dir).resolve()
    roster = tournament_results.load_roster(getattr(a, 'model_roster', DEFAULT_ROSTER))
    private_file = Path(a.organizer_config) if getattr(a, 'organizer_config', None) else organizer_config(a.workspaces_dir)
    private = ws_clock.read_config(private_file)
    guests = ({pid for pid, entry in roster.items() if entry['guest']}
              | set(private.get('guest_ids', []))) & ws_map.keys()
    if mode == 'team-only':
        load_seed_ranks(getattr(a, 'team_seed_ranks', None), ws_map)
        if guests:
            raise SystemExit('团队赛工作区含特邀嘉宾，请按正式选手名单重新初始化')

    teams = []
    if mode != 'solo-only':
        locked = ws_clock.read_config(out_dir / 'teams_locked.json')
        if not locked.get('teams') or set(locked['players']) != set(ws_map):
            raise SystemExit('找不到与本次参赛名单匹配的 teams_locked.json，请先运行 form-teams')
        teams = locked['teams']

    compiler = ws_build.find_compiler()
    if not compiler:
        raise SystemExit('找不到 g++ 编译器')
    snap1 = out_dir / 'snapshots' / ('solo' if mode == 'solo-only' else 'first_half')
    snap2 = out_dir / 'snapshots' / 'second_half'
    source_dirs = {
        pid: (
            ws if a.use_live else
            snap2 / pid if (snap2 / pid / 'submission').is_dir() else
            snap1 / pid if mode == 'solo-only' and (snap1 / pid / 'submission').is_dir() else
            ws
        )
        for pid, ws in ws_map.items()
    }
    fallback_dirs = {pid: snap1 / pid for pid in ws_map if (snap1 / pid / 'submission').is_dir()}
    fin_dir = out_dir / 'finals'
    bin_dir = out_dir / 'bin' / 'finals'
    tpl_exe = ensure_template_exe(bin_dir, compiler)
    stages = []
    solo_table, team_table = [], []
    if teams:
        specs, logs = _resolve_team_exes(teams, source_dirs, fallback_dirs, bin_dir, compiler, tpl_exe)
        for message in logs:
            print(message)
        replay_dir = fin_dir / 'replays_team'
        sparring_replay_dir = out_dir / 'sparring_replays' / 'finals_team'
        team_maps, team_seeds_per_map = _stage_maps_and_seeds(
            a, is_team=True, maps_attr='team_maps', seeds_attr='team_seeds',
        )
        seeds = list(range(a.seed_base, a.seed_base + team_seeds_per_map))
        team_schedule_desc = _format_schedule_desc(team_maps, team_seeds_per_map)
        team_map_labels = [_map_label(m) for m in team_maps] if team_maps else ['default']
        print(f'[Finals] 开始运行终场团队赛单循环（{len(specs)} 队，{team_schedule_desc}）')
        team_table, matches, team_with_sparring, team_sparring_matches = stage_round_robin(
            specs, seeds, a, replay_dir, sparring_replay_dir=sparring_replay_dir, maps=team_maps,
        )
        stages.append(('team', replay_dir, sparring_replay_dir, team_table, matches, team_with_sparring,
                       team_sparring_matches, '终场团队赛积分榜', team_schedule_desc, team_map_labels, team_seeds_per_map))
        for ws in ws_map.values():
            package = ws / 'team_results'
            if package.exists():
                shutil.rmtree(package)
            tournament_results.copy_replays(replay_dir, package / 'replays')
            report = stage_results_md('终场团队赛', '终场团队赛积分榜', team_table, matches, team_with_sparring,
                                      schedule_note=team_schedule_desc)
            (package / 'RESULTS.md').write_text(report, encoding='utf-8')
            tournament_results.write_json(
                package / 'results.json',
                {'team_table': team_table, 'with_sparring_table': team_with_sparring,
                 'sparring_table': _sparring_rows(team_with_sparring), 'team_matches': matches,
                 'team_maps': team_map_labels, 'team_series_games': team_seeds_per_map, 'baseline_elo': 0},
            )
    if mode != 'team-only':
        specs = _resolve_solo_exes(ws_map, source_dirs, fallback_dirs, bin_dir, compiler, tpl_exe)
        replay_dir = fin_dir / 'replays_solo'
        sparring_replay_dir = out_dir / 'sparring_replays' / 'finals_solo'
        solo_maps, solo_seeds_per_map = _stage_maps_and_seeds(
            a, is_team=False, maps_attr='solo_maps', seeds_attr='solo_seeds',
        )
        seeds = list(range(a.seed_base, a.seed_base + solo_seeds_per_map))
        solo_schedule_desc = _format_schedule_desc(solo_maps, solo_seeds_per_map) if solo_maps else None
        solo_map_labels = [_map_label(m) for m in solo_maps] if solo_maps else ['default']
        solo_table, matches, solo_with_sparring, solo_sparring_matches = stage_round_robin(
            specs, seeds, a, replay_dir, sparring_replay_dir=sparring_replay_dir, maps=solo_maps,
        )
        stages.append(('solo', replay_dir, sparring_replay_dir, solo_table, matches, solo_with_sparring,
                       solo_sparring_matches, '单人赛积分榜', solo_schedule_desc, solo_map_labels, solo_seeds_per_map))
        reference = out_dir / 'solo_reference'
        reference_results = solo_reference_results(solo_table, solo_with_sparring, matches, guests)
        reference_md = solo_reference_md(reference_results)
        for package in (reference, *(ws / 'solo_results' for ws in ws_map.values())):
            if package.exists():
                shutil.rmtree(package)
            tournament_results.copy_replays(replay_dir, package / 'replays')
            (package / 'RESULTS.md').write_text(reference_md, encoding='utf-8')
            tournament_results.write_json(package / 'results.json', reference_results)
        if mode == 'solo-only':
            seed_path = Path(getattr(a, 'team_seed_ranks', None) or DEFAULT_SEED_RANKS)
            seed_path.parent.mkdir(parents=True, exist_ok=True)
            seed_data = reference_results['team_seed_ranks']
            ws_clock.write_config(seed_path, seed_data)
            tournament_results.write_json(reference / 'team_seed_ranks.json', seed_data)

    combined = combine_standings(solo_table, team_table, guests, roster) if mode == 'both' else []
    prompts = out_dir / 'prompts_postgame'
    prompts.mkdir(parents=True, exist_ok=True)
    announced = combine_standings(solo_table, team_table, guests) if mode == 'both' else []
    p3_template = (PROMPTS_DIR / '03_赛后复盘.txt').read_text(encoding='utf-8')
    for pid in ws_map:
        lines = [p3_template.replace('{编号}', pid).strip()]
        if team_table:
            lines.append('匿名团队赛成绩与全部回放位于 team_results/。')
        if solo_table:
            lines.append('匿名单人赛成绩与全部回放位于 solo_results/。')
        for row in announced:
            if row['player_id'] == pid:
                lines.append(f"综合第 {row['rank']} 名，个人 ELO {row['solo_elo']:+.2f}，"
                             f"最佳团队 {row['best_team']}（{row['team_elo']:+.2f}）。")
        (prompts / f'{pid}.txt').write_text('\n\n'.join(lines) + '\n', encoding='utf-8')

    result = {'format': mode, 'baseline_elo': 0, 'guest_ids': sorted(guests, key=_pid_key), 'combined': combined}
    reports = []
    for (stage, replay_dir, sparring_replay_dir, rows, matches, with_sparring,
         sparring_matches, title, schedule_note, stage_maps, stage_series_games) in stages:
        solo_stage = stage == 'solo'
        named_sparring_matches = _publish_sparring_replays(
            sparring_replay_dir, rows, sparring_matches, roster, solo=solo_stage, title=f'{title}陪练回放索引',
        )
        named_table, named_matches = tournament_results.apply_roster(replay_dir, rows, matches, roster, solo=solo_stage)
        named_with_sparring = tournament_results.apply_roster_table(with_sparring, roster, solo=solo_stage)
        result[f'{stage}_table'] = named_table
        result[f'{stage}_with_sparring_table'] = named_with_sparring
        result[f'{stage}_sparring_table'] = _sparring_rows(named_with_sparring)
        result[f'{stage}_matches'] = named_matches
        result[f'{stage}_maps'] = stage_maps
        result[f'{stage}_series_games'] = stage_series_games
        result[f'{stage}_sparring_replays_dir'] = (
            str(sparring_replay_dir.relative_to(out_dir)) if named_sparring_matches else None
        )
        result[f'{stage}_sparring_matches'] = named_sparring_matches
        reports.append(stage_results_md(title, title, named_table, named_matches, named_with_sparring,
                                        schedule_note=schedule_note))
    if combined:
        reports.append(format_combined(combined))
    report = '\n'.join(reports)
    (fin_dir / 'FINAL_RESULTS.md').write_text(report, encoding='utf-8')
    tournament_results.write_json(fin_dir / 'results.json', result)
    print(report)
    return 0


def cmd_check_source(a):
    if a.live:
        source_root = Path(a.workspaces_dir).resolve()
        player_dirs = discover_workspaces(source_root)
    else:
        snapshots = Path(a.out_dir).resolve() / 'snapshots'
        latest = snapshots / 'second_half'
        first = snapshots / 'first_half'
        source_root = Path(a.snapshot).resolve() if a.snapshot else (
            latest if latest.is_dir() else first if first.is_dir() else snapshots / 'solo')
        if not source_root.is_dir():
            raise SystemExit(f'找不到收卷快照：{source_root}')
        player_dirs = {p.name: p for p in sorted(source_root.iterdir()) if (p / 'submission').is_dir()}
    if not 0 <= a.threshold <= 1:
        raise SystemExit('--threshold 必须在 0 到 1 之间')
    common = [WORKSPACE_TPL / name for name in ('template.cpp', 'hexarena.hpp')]
    for path in map(Path, a.common):
        if not path.exists():
            raise SystemExit(f'找不到公共代码参考：{path}')
        common.append(path)
    submissions = cpp_similarity.load_submissions(player_dirs, common)
    matches = cpp_similarity.find_matches(submissions, a.threshold)
    print(f'查重范围 {source_root}，{len(player_dirs)} 名选手，{len(submissions)} 个 C++ 文件，阈值 {a.threshold:.1%}')
    print(f'高嫌疑文件对 {len(matches)}，交由人工复核。此命令不改动比赛分数。')
    for score, jaccard, left, right, spans in matches:
        print(f'选手 {left.player} {left.filename} ↔ 选手 {right.player} {right.filename}'
              f'｜相似度 {score:.1%}，Jaccard {jaccard:.1%}')
        for (a0, a1), (b0, b1), length in spans:
            print(f'  第 {a0}–{a1} 行 ↔ 第 {b0}–{b1} 行（{length} 个 token）')
    return 0


def main():
    if hasattr(sys.stdout, 'reconfigure'):
        try:
            sys.stdout.reconfigure(encoding='utf-8')
        except Exception:
            pass
    ap = argparse.ArgumentParser(description='HexArena 3v3 宿主机半自动赛务编排工具')
    ap.add_argument('--workspaces-dir', default=str(ROOT / 'match_workspaces'), help='参赛工作区父目录')
    ap.add_argument('--out-dir', default=str(ROOT / 'host' / 'tournament_run'), help='赛务输出目录（快照/榜单/回放）')
    ap.add_argument('--mail-url', default='http://127.0.0.1:18765', help='宿主机 HTTP 邮局地址')
    ap.add_argument('--admin-token', default=None, help='邮局 Admin Token（默认读 host/mail_data/.admin_token）')
    ap.add_argument('--format', choices=ws_clock.FORMATS, help='赛制，默认采用工作区配置')
    ap.add_argument('--model-roster', default=DEFAULT_ROSTER, help='宿主机实名与嘉宾清单')
    ap.add_argument('--team-seed-ranks', type=Path, help='团队赛正式名次文件，单人终场会导出')
    ap.add_argument('--sparring-cache-dir', type=Path, default=DEFAULT_SPARRING_CACHE_DIR, help='宿主机陪练互打缓存目录')
    ap.add_argument('--admin-token-file', default=str(DEFAULT_ADMIN_TOKEN_FILE))

    sub = ap.add_subparsers(dest='cmd', required=True)

    st = sub.add_parser('status', help='检查邮局连接与当前组队互认状态')
    st.add_argument('--offline', action='store_true', help='允许在未起邮局时仅离线检查工作区')

    clk = sub.add_parser('clock', help='同步选手钟表并在阶段结束时收卷')
    clk.add_argument('--phase', choices=['first', 'second'], required=True)
    clk.add_argument('--player', help='单人赛错峰开表并收卷，可填 1 或 1,2')
    clk.add_argument('--minutes', type=float, default=None,
                     help=(f'阶段时长（分钟，默认纯团队上半场 {ws_clock.TEAM_FIRST_MINUTES}、其他赛制上半场 '
                           f'{ws_clock.FIRST_MINUTES}，团队下半场 {ws_clock.SECOND_MINUTES}、单人下半场 {ws_clock.SOLO_SECOND_MINUTES}）'))
    clk.add_argument('--speed', type=float, default=1.0, help='时间倍速（调试可用如 600）')
    clk.add_argument('--no-broadcast', action='store_true', help='离线同步钟表并收卷')

    ft = sub.add_parser('form-teams', help='锁定互认及混编队伍和 0/1/2 号位')
    ft.add_argument('--from-snapshot', default=None, help='指定快照目录（默认 out-dir/snapshots/first_half）')
    ft.add_argument('--use-live', action='store_true', help='直接读取当前工作区而非快照')
    ft.add_argument('--manual-team', action='append', default=[], help='人工编队（格式 "1,2,3" 或 "1,2"，不足 3 人自动以 baseline 补位，可多次）')

    ht = sub.add_parser('halftime', help='运行中场赛并自动分发 halftime/ 到各选手工作区')
    ht.add_argument('--seeds', type=int, default=None,
                    help=f'每张地图每对打几局系列赛（默认团队赛每图 {TEAM_DEFAULT_SEEDS_PER_MAP} 局，单人赛 {SOLO_DEFAULT_SEEDS} 局）')
    ht.add_argument('--maps', default=None,
                    help=f'逗号分隔的地图列表（团队赛默认 {",".join(TEAM_DEFAULT_MAPS)}；单人赛默认内置原图）')
    ht.add_argument('--seed-base', type=int, default=1001)
    ht.add_argument('--steps', type=int, default=3000)
    ht.add_argument('--workers', type=int, default=6)
    ht.add_argument('--sandbox', choices=['none', 'appcontainer'], default='none')
    ht.add_argument('--use-live', action='store_true')
    ht.add_argument('--all-replays', action='store_true', help='分发全部回放而不仅是该选手所在队伍相关场次')

    fn = sub.add_parser('finals', help='按赛制运行终场单循环、生成榜单与回放')
    fn.add_argument('--team-seeds', type=int, default=None,
                    help=f'终场团队赛每张地图每对打几局系列赛（默认每图 {TEAM_DEFAULT_SEEDS_PER_MAP} 局）')
    fn.add_argument('--team-maps', default=None,
                    help=f'终场团队赛地图列表，逗号分隔（默认 {",".join(TEAM_DEFAULT_MAPS)}）')
    fn.add_argument('--solo-seeds', type=int, default=None,
                    help=f'终场单人赛每对打几局系列赛（默认 {SOLO_DEFAULT_SEEDS} 局）')
    fn.add_argument('--solo-maps', default=None, help='终场单人赛地图列表，逗号分隔（默认内置原图）')
    fn.add_argument('--seed-base', type=int, default=2001)
    fn.add_argument('--steps', type=int, default=3000)
    fn.add_argument('--workers', type=int, default=6)
    fn.add_argument('--sandbox', choices=['none', 'appcontainer'], default='none')
    fn.add_argument('--use-live', action='store_true')
    fn.add_argument('--organizer-config', type=Path, help='初始化生成的宿主机参赛配置')

    final = sub.add_parser('final-ranking', help='用单人赛与团队赛终场 ELO 导出最终综合榜')
    final.add_argument('--solo-results', required=True, type=Path)
    final.add_argument('--team-results', required=True, type=Path)
    final.add_argument('--out', required=True, type=Path)
    final.add_argument('--model-roster', default=argparse.SUPPRESS)
    for parser in (st, clk, ft, ht, fn):
        parser.add_argument('--format', choices=ws_clock.FORMATS, default=argparse.SUPPRESS)
        parser.add_argument('--team-seed-ranks', type=Path, default=argparse.SUPPRESS)
    for parser in (ht, fn):
        parser.add_argument('--model-roster', default=argparse.SUPPRESS)
        parser.add_argument('--sparring-cache-dir', type=Path, default=argparse.SUPPRESS)

    cs = sub.add_parser('check-source', help='跨选手比较 C++ 源码并标记高嫌疑文件，供人工复核')
    source = cs.add_mutually_exclusive_group()
    source.add_argument('--snapshot', help='收卷快照目录（默认下半场，若无则上半场）')
    source.add_argument('--live', action='store_true', help='检查 --workspaces-dir 下当前提交')
    cs.add_argument('--threshold', type=float, default=0.70, help='相似度阈值（0–1，默认 0.70）')
    cs.add_argument('--common', action='append', default=[], help='额外排除的公共 C++ 源文件或目录（可多次提供）')

    a = ap.parse_args()
    handlers = {
        'status': cmd_status,
        'clock': cmd_clock,
        'form-teams': cmd_form_teams,
        'halftime': cmd_halftime,
        'finals': cmd_finals,
        'final-ranking': cmd_combined,
        'check-source': cmd_check_source,
    }
    for name in ('seeds', 'team_seeds', 'solo_seeds', 'steps', 'workers'):
        value = getattr(a, name, None)
        if value is not None and value < 1:
            ap.error(f"--{name.replace('_', '-')} 必须为正整数")
    try:
        sys.exit(handlers[a.cmd](a))
    except (OSError, ValueError) as error:
        sys.exit(str(error))


if __name__ == '__main__':
    main()
