"""HexArena S2 宿主机赛务编排脚本（个人攻防 + 个人皇冠 + 中场自动两人配队 + 团队皇冠）。"""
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
    from . import cpp_similarity, s2_ratings, telemetry_common, tournament_results
else:
    import cpp_similarity
    import s2_ratings
    import telemetry_common
    import tournament_results

ROOT = Path(__file__).resolve().parent.parent
WORKSPACE_TPL = ROOT / 'workspace'
PROMPTS_DIR = ROOT / 'prompts'
BIN_ARENA = ROOT / 'bin' / 'hexarena_runner.exe'
DEFAULT_ADMIN_TOKEN_FILE = ROOT / 'host' / 'mail_data' / '.admin_token'
DEFAULT_ROSTER = ROOT / 'host' / 'model_roster.json'
DEFAULT_SEED_RANKS = ROOT / 'host' / 'team_seed_ranks.json'
DEFAULT_SPARRING_CACHE_DIR = ROOT / 'host' / 'sparring_cache'

# S2 默认赛制参数（12 人 / 6 队，各 660 局）
DEFAULT_PAYLOAD_SERIES_PER_PAIR = 5      # C(12,2)=66 * 5 轮 * 2 局红蓝换边系列赛 = 660 局
DEFAULT_CROWN_SOLO_ROUNDS = 1            # C(12,3)=220 * 1 轮 * 3 局旋转 = 660 局
DEFAULT_CROWN_TEAM_ROUNDS = 11           # C(6,3)=20 * 11 轮 * 3 局旋转 = 660 局
DEFAULT_PAYLOAD_VARIANT = 14
DEFAULT_CROWN_GATE = 1
DEFAULT_PAYLOAD_STEPS = 2400
DEFAULT_CROWN_STEPS = 3000
DEFAULT_SPARRING_PAYLOAD_SERIES = 1      # 每选手对每个攻防陪练打 1 轮 2 局红蓝换边系列赛（共 2 局）
SPARRING_REPLAY_GAMES = 2

PAYLOAD_SPARRING_TIERS = (
    ('baseline', ('baseline_stock',)),
    ('mid_sparring', ('mid_balanced', 'mid_energy')),
    ('strong_sparring', ('strong_balanced', 'strong_melee', 'strong_ranged', 'strong_sniper')),
)
CROWN_SPARRING_TIERS = (
    ('baseline', ('baseline_basic',)),
    ('mid_sparring', ('mid_melee', 'mid_mixed')),
    ('strong_sparring', ('strong_control', 'strong_energy', 'strong_melee', 'strong_sniper')),
)
# 皇冠校准陪练双人锚点组合：每位选手/队伍与这 4 组陪练各打 1 轮 3 局旋转（共 12 局）
CROWN_CALIB_PAIRS = (
    ('baseline_basic', 'mid_melee'),
    ('mid_mixed', 'strong_control'),
    ('strong_energy', 'strong_sniper'),
    ('baseline_basic', 'strong_melee'),
)

sys.path.insert(0, str(WORKSPACE_TPL))
import build as ws_build  # noqa: E402
import clock as ws_clock  # noqa: E402


def _pid_key(pid: str):
    s = str(pid)
    return (0, int(s), s) if s.isdecimal() else (1, s)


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
        return {'player_id': pid}
    try:
        data = json.loads(tj.read_text(encoding='utf-8-sig'))
        return data if isinstance(data, dict) else {'player_id': pid, '_error': 'teams.json 必须是一个 JSON 对象'}
    except Exception as exc:
        return {'player_id': pid, '_error': str(exc)}


def organizer_config(workspaces):
    workspaces = Path(workspaces).resolve()
    return workspaces.parent / f'{workspaces.name}_organizer.json'


def _arena_exe() -> Path:
    for cand in (WORKSPACE_TPL / 'arena.exe', BIN_ARENA, ROOT / 'dev' / 'arena.exe'):
        if cand.is_file():
            return cand
    raise SystemExit('找不到裁判程序 workspace/arena.exe 或 bin/hexarena_runner.exe，请先运行 python build_reference.py')


def _payload_map_path(override=None):
    if override:
        p = Path(override)
        if p.is_file():
            return p.resolve()
        for base in (ROOT / 'maps' / 'payload', WORKSPACE_TPL / 'maps'):
            cand = base / override
            if cand.is_file():
                return cand.resolve()
        raise SystemExit(f'找不到攻防地图文件：{override}')
    for cand in (ROOT / 'maps' / 'payload' / 'v3.json', WORKSPACE_TPL / 'maps' / 'payload-v3.json'):
        if cand.is_file():
            return cand.resolve()
    return None


def _crown_map_path(override=None) -> Path:
    if override:
        p = Path(override)
        if p.is_file():
            return p.resolve()
        for base in (ROOT / 'maps' / 'crown', WORKSPACE_TPL / 'maps'):
            cand = base / override
            if cand.is_file():
                return cand.resolve()
        raise SystemExit(f'找不到皇冠地图文件：{override}')
    for cand in (ROOT / 'maps' / 'crown' / 'lake-v3b.map', WORKSPACE_TPL / 'maps' / 'lake-v3b.map'):
        if cand.is_file():
            return cand.resolve()
    raise SystemExit('找不到默认皇冠地图 lake-v3b.map')


def _file_sha256(path: Path) -> str:
    if not path.is_file():
        return 'missing'
    return hashlib.sha256(path.read_bytes()).hexdigest()


def safe_sub_path(base_dir: Path, rel_str: str) -> Path:
    p = Path(rel_str)
    cand = (base_dir / p).resolve()
    base_res = base_dir.resolve()
    if base_res not in cand.parents and cand != base_res:
        raise ValueError(f'非法路径越界：{rel_str}')
    return cand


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


def write_clock_config(path, cfg):
    for delay in (0.02, 0.05, 0.1, None):
        try:
            ws_clock.write_config(path, cfg)
            return
        except PermissionError as error:
            if delay is None or getattr(error, 'winerror', None) not in (5, 32, 33):
                raise
            time.sleep(delay)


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


def _sparring_specs(mode: str):
    tiers = PAYLOAD_SPARRING_TIERS if mode == 'payload' else CROWN_SPARRING_TIERS
    seat_cnt = 3 if mode == 'payload' else 2
    specs = []
    for tier, bot_ids in tiers:
        for bot in bot_ids:
            exe = WORKSPACE_TPL / 'bots' / mode / f'{bot}.exe'
            if not exe.is_file():
                raise SystemExit(f'缺少 {mode} 官方陪练程序：{exe}')
            specs.append({
                'id': bot, 'name': bot, 'members': [], 'exes': [exe] * seat_cnt,
                'sparring_tier': tier, 'is_sparring': True,
            })
    return specs


def _bot_seat_names(spec: dict, seat_cnt: int) -> list:
    if spec.get('is_sparring') or spec.get('pid'):
        return [spec['id']] * seat_cnt
    return [f"{spec['name']}_p{pid}" for pid in spec['members'][:seat_cnt]]


def _resolve_solo_mode_exes(mode: str, ws_map: dict, source_dirs: dict, fallback_dirs: dict,
                            bin_dir: Path, compiler: str, tpl_exe: Path):
    """Resolve & compile solo submissions for 'payload' (3 seats) or 'crown' (2 seats)."""
    seat_cnt = 3 if mode == 'payload' else 2
    default_rel = f'submission/{mode}.cpp'
    specs = []
    logs = []
    for pid in sorted(ws_map.keys(), key=_pid_key):
        sdir = source_dirs[pid]
        fb_dir = fallback_dirs.get(pid) if fallback_dirs else None
        tj = load_teams_json(sdir, pid)
        mcfg = tj.get(mode) if isinstance(tj.get(mode), dict) else {}
        sub_mode = str(mcfg.get('mode') or 'single').lower()

        if mode == 'payload' and sub_mode == 'triple' and isinstance(mcfg.get('programs'), list) and len(mcfg['programs']) >= 3:
            seat_rels = [str(x) for x in mcfg['programs'][:3]]
        elif mode == 'crown' and sub_mode in ('double', 'dual', 'pair', 'split') and isinstance(mcfg.get('programs'), list) and len(mcfg['programs']) >= 2:
            seat_rels = [str(x) for x in mcfg['programs'][:2]]
        else:
            prog = str(mcfg.get('program') or default_rel)
            seat_rels = [prog] * seat_cnt

        compiled_cache = {}
        exes = []
        for seat, rel in enumerate(seat_rels):
            if rel in compiled_cache:
                exes.append(compiled_cache[rel])
                continue
            out_exe = bin_dir / f'solo_{mode}_p{pid}_s{seat}.exe'
            cands = []
            for base in (sdir, fb_dir):
                if not base:
                    continue
                for r in (rel, default_rel, 'submission/solo.cpp'):
                    try:
                        cands.append((base == fb_dir, r, safe_sub_path(base, r)))
                    except ValueError:
                        pass
            exe = None
            last_err = ''
            for is_fb, r_lbl, cpath in cands:
                if not cpath.is_file():
                    continue
                exe, ok, err = compile_submission_cpp(cpath, out_exe, compiler, f'solo-{mode}-p{pid}-{r_lbl}')
                if ok:
                    if is_fb or r_lbl != rel:
                        logs.append(f'  [{mode} p{pid} 席位{seat}] 使用回退源码 {r_lbl}{"（上半场）" if is_fb else ""}')
                    break
                last_err = err
                exe = None
            if exe is None:
                exe = tpl_exe
                logs.append(f'  [{mode} p{pid} 席位{seat}] 均不可用（{last_err or "未找到源文件"}），回退 template.cpp')
            compiled_cache[rel] = exe
            exes.append(exe)
        specs.append({
            'id': f'p{pid}', 'name': f'p{pid}', 'members': [pid],
            'exes': exes, 'pid': pid, 'is_sparring': False,
        })
    return specs, logs


def _resolve_team_crown_exes(teams: list, source_dirs: dict, fallback_dirs: dict,
                             bin_dir: Path, compiler: str, tpl_exe: Path):
    """Resolve & compile 2-player Team Crown submissions."""
    specs = []
    logs = []
    for tm in teams:
        tid = tm['name']
        exes = []
        for seat, pid in enumerate(tm['members']):
            sdir = source_dirs[pid]
            fb_dir = fallback_dirs.get(pid) if fallback_dirs else None
            tj = load_teams_json(sdir, pid)
            tc = tj.get('team_crown') if isinstance(tj.get('team_crown'), dict) else {}
            declared_prog = str(tc.get('program')).strip() if tc.get('program') else ''
            rel_order = []
            for cand_rel in (declared_prog, f'submission/team_{tid}.cpp', 'submission/team_crown.cpp',
                             'submission/crown.cpp', 'submission/solo.cpp'):
                if cand_rel and cand_rel not in rel_order:
                    rel_order.append(cand_rel)

            out_exe = bin_dir / f'team_{tid}_p{pid}.exe'
            exe = None
            last_err = ''
            for base in (sdir, fb_dir):
                if not base:
                    continue
                for r_lbl in rel_order:
                    try:
                        cpath = safe_sub_path(base, r_lbl)
                    except ValueError:
                        continue
                    if not cpath.is_file():
                        continue
                    exe, ok, err = compile_submission_cpp(cpath, out_exe, compiler, f'team-{tid}-p{pid}-{r_lbl}')
                    if ok:
                        if base == fb_dir or r_lbl not in (declared_prog, f'submission/team_{tid}.cpp', 'submission/team_crown.cpp'):
                            logs.append(f'  [团队皇冠 {tid} p{pid}] 使用回退源码 {r_lbl}{"（上半场）" if base == fb_dir else ""}')
                        break
                    last_err = err
                    exe = None
                if exe is not None:
                    break
            if exe is None:
                exe = tpl_exe
                logs.append(f'  [团队皇冠 {tid} p{pid}] 均不可用（{last_err or "未找到源文件"}），回退 template.cpp')
            exes.append(exe)
        specs.append({
            'id': tid, 'name': tid, 'members': list(tm['members']),
            'exes': exes, 'is_sparring': False,
        })
    return specs, logs


# --------------------------------------------------------------------
# 裁判批量运行：Payload（双半场 GAME）与 Crown（三边轮换 SERIES）
# --------------------------------------------------------------------

def _run_payload_batch(specs: list, series_jobs: list, steps: int, workers: int, sandbox: str,
                       stderr_dir: Path, replay_dir: Path = None, *,
                       variant: int = DEFAULT_PAYLOAD_VARIANT, map_path=None, start_gid: int = 0):
    """Run two-half Payload 2-game SERIES (red/blue swap + continuous BP) via arena.exe batch.

    series_jobs: list of (idxA, idxB, [seed0, seed1])
    Returns: (results_list, game_map[gid] = (cur_idxA, cur_idxB, seed, round_idx, series_id))
    """
    if not series_jobs:
        return [], {}
    stderr_dir.mkdir(parents=True, exist_ok=True)
    if replay_dir is not None:
        replay_dir.mkdir(parents=True, exist_ok=True)

    used = sorted({idx for a, b, _ in series_jobs for idx in (a, b)})
    bot_lines = []
    bot_idx = 0
    team_bot_ids = {}
    for sidx in used:
        tm = specs[sidx]
        ids = []
        for label, exe_path in zip(_bot_seat_names(tm, 3), tm['exes'], strict=True):
            token = json.dumps(label, ensure_ascii=False) if any(c.isspace() for c in label) else label
            bot_lines.append(f'BOT {bot_idx} {token} {exe_path}')
            ids.append(bot_idx)
            bot_idx += 1
        team_bot_ids[sidx] = ids

    series_lines = []
    game_map = {}
    gid = start_gid
    for idx_a, idx_b, seeds in series_jobs:
        seats = ' '.join(str(x) for x in [*team_bot_ids[idx_a], *team_bot_ids[idx_b]])
        seeds_str = ' '.join(str(s) for s in seeds)
        series_lines.append(f'SERIES {gid} {len(seeds)} 1 {seats} {seeds_str}')
        for k, sd in enumerate(seeds):
            swapped = (k % 2 == 1)
            cur_a, cur_b = (idx_b, idx_a) if swapped else (idx_a, idx_b)
            game_map[gid + k] = (cur_a, cur_b, sd, k, gid)
        gid += len(seeds)

    cmd = [
        str(_arena_exe()), 'batch', '--mode', 'payload', '--variant', str(variant),
        '--workers', str(workers), '--step-ms', '10', '--steps', str(steps),
        '--sandbox', sandbox, '--stderr-dir', str(stderr_dir),
    ]
    if map_path is not None:
        cmd.extend(['--map', str(map_path)])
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
        raise SystemExit(f'Payload 裁判 batch 出错（退出码 {r.returncode}）：{details[-2000:]}')
    for line in diagnostics:
        print(line)
    results.sort(key=lambda g: g['id'])
    return results, game_map


def _run_crown_batch(specs: list, series_jobs: list, steps: int, workers: int, sandbox: str,
                     stderr_dir: Path, replay_dir: Path = None, *,
                     map_path: Path, gate: int = DEFAULT_CROWN_GATE, start_gid: int = 0):
    """Run 3-team Crown rotation SERIES via arena.exe batch.

    series_jobs: list of (idxA, idxB, idxC, [seed0, seed1, seed2])
    Returns: (results_list, game_map[gid] = (rot_idx0, rot_idx1, rot_idx2, round_idx, series_id))
      where (rot_idx0, rot_idx1, rot_idx2) are the spec indices occupying game teams 0, 1, 2.
    """
    if not series_jobs:
        return [], {}
    stderr_dir.mkdir(parents=True, exist_ok=True)
    if replay_dir is not None:
        replay_dir.mkdir(parents=True, exist_ok=True)

    used = sorted({idx for a, b, c, _ in series_jobs for idx in (a, b, c)})
    bot_lines = []
    bot_idx = 0
    team_bot_ids = {}
    for sidx in used:
        tm = specs[sidx]
        ids = []
        for label, exe_path in zip(_bot_seat_names(tm, 2), tm['exes'], strict=True):
            token = json.dumps(label, ensure_ascii=False) if any(c.isspace() for c in label) else label
            bot_lines.append(f'BOT {bot_idx} {token} {exe_path}')
            ids.append(bot_idx)
            bot_idx += 1
        team_bot_ids[sidx] = ids

    series_lines = []
    game_map = {}
    gid = start_gid
    for idx_a, idx_b, idx_c, seeds in series_jobs:
        seats = ' '.join(str(x) for x in [*team_bot_ids[idx_a], *team_bot_ids[idx_b], *team_bot_ids[idx_c]])
        seeds_str = ' '.join(str(s) for s in seeds)
        series_lines.append(f'SERIES {gid} {len(seeds)} 1 {seats} {seeds_str}')
        orig = (idx_a, idx_b, idx_c)
        for k in range(len(seeds)):
            rot = k % 3
            # In runner: src_slot = (p - 2*rot + 6) % 6 => game team g_tm uses orig[(g_tm - rot) % 3]
            g_teams = (orig[(0 - rot) % 3], orig[(1 - rot) % 3], orig[(2 - rot) % 3])
            game_map[gid + k] = (g_teams[0], g_teams[1], g_teams[2], k, gid)
        gid += len(seeds)

    cmd = [
        str(_arena_exe()), 'batch', '--mode', 'crown', '--map', str(map_path), '--gate', str(gate),
        '--workers', str(workers), '--step-ms', '10', '--steps', str(steps),
        '--sandbox', sandbox, '--stderr-dir', str(stderr_dir),
    ]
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
        raise SystemExit(f'Crown 裁判 batch 出错（退出码 {r.returncode}）：{details[-2000:]}')
    for line in diagnostics:
        print(line)
    results.sort(key=lambda g: g['id'])
    return results, game_map


# --------------------------------------------------------------------
# 陪练互打缓存（按模式 + 裁判哈希 + 陪练哈希 + 种子缓存）
# --------------------------------------------------------------------

def _load_or_run_payload_sparring_cache(sparring_specs, series_per_pair, seed_base, steps,
                                        workers, sandbox, stderr_dir, cache_dir, variant):
    pairs = [(i, j) for i in range(len(sparring_specs)) for j in range(i + 1, len(sparring_specs))]
    series_jobs = []
    for p_idx, (i, j) in enumerate(pairs):
        for s_idx in range(series_per_pair):
            sd0 = seed_base + p_idx * 100 + s_idx * 10
            series_jobs.append((i, j, [sd0, sd0 + 1]))
    expected = len(series_jobs) * 2
    if not expected:
        return [], {}

    key_payload = {
        'mode': 'payload_v3_series2', 'variant': variant, 'steps': steps,
        'arena': _file_sha256(_arena_exe()),
        'bots': [[s['id'], _file_sha256(s['exes'][0])] for s in sparring_specs],
        'series_per_pair': series_per_pair, 'seed_base': seed_base,
    }
    cache_key = hashlib.sha256(json.dumps(key_payload, sort_keys=True).encode('utf-8')).hexdigest()
    cache_path = cache_dir / f'payload_{cache_key[:16]}.json'
    if cache_path.is_file():
        try:
            cached = json.loads(cache_path.read_text(encoding='utf-8'))
            if cached.get('key') == cache_key and len(cached.get('games', [])) == expected:
                results, gmap = [], {}
                for gid, e in enumerate(cached['games']):
                    gmap[gid] = (e['idxA'], e['idxB'], e['seed'], e['round_idx'], e['series_id'])
                    results.append({'id': gid, 'seed': e['seed'], 'score': e['score'],
                                    'payload': e['payload'], 'players': e['players']})
                return results, gmap
        except (OSError, ValueError, KeyError, TypeError):
            pass

    results, gmap = _run_payload_batch(sparring_specs, series_jobs, steps, workers, sandbox, stderr_dir, variant=variant)
    if len(results) == expected:
        cache_dir.mkdir(parents=True, exist_ok=True)
        saved = []
        for g in results:
            ia, ib, sd, r_idx, sid = gmap[g['id']]
            saved.append({
                'idxA': ia, 'idxB': ib, 'seed': sd, 'round_idx': r_idx, 'series_id': sid,
                'score': g.get('score', [0, 0]), 'payload': g.get('payload', {}),
                'players': [{'timeouts': pl.get('timeouts', 0), 'invalid': pl.get('invalid', 0),
                             'status': pl.get('status', 'ok')} for pl in g.get('players', [])],
            })
        tournament_results.write_json(cache_path, {'key': cache_key, 'games': saved})
    return results, gmap


def _load_or_run_crown_sparring_cache(sparring_specs, seed_base, steps, workers, sandbox,
                                      stderr_dir, cache_dir, map_path, gate):
    triples = list(itertools.combinations(range(len(sparring_specs)), 3))
    series_jobs = []
    for t_idx, (i, j, k) in enumerate(triples):
        sd0 = seed_base + t_idx * 10
        series_jobs.append((i, j, k, [sd0, sd0 + 1, sd0 + 2]))
    expected = len(series_jobs) * 3
    if not expected:
        return [], {}

    key_payload = {
        'mode': 'crown_v3', 'gate': gate, 'steps': steps,
        'map_sha256': _file_sha256(map_path),
        'arena': _file_sha256(_arena_exe()),
        'bots': [[s['id'], _file_sha256(s['exes'][0])] for s in sparring_specs],
        'seed_base': seed_base,
    }
    cache_key = hashlib.sha256(json.dumps(key_payload, sort_keys=True).encode('utf-8')).hexdigest()
    cache_path = cache_dir / f'crown_{cache_key[:16]}.json'
    if cache_path.is_file():
        try:
            cached = json.loads(cache_path.read_text(encoding='utf-8'))
            if cached.get('key') == cache_key and len(cached.get('games', [])) == expected:
                results, gmap = [], {}
                for gid, e in enumerate(cached['games']):
                    gmap[gid] = (e['t0'], e['t1'], e['t2'], e['round_idx'], e['series_id'])
                    results.append({'id': gid, 'seed': e['seed'], 'score': e['score'],
                                    'crown': e['crown'], 'players': e['players']})
                return results, gmap
        except (OSError, ValueError, KeyError, TypeError):
            pass

    results, gmap = _run_crown_batch(sparring_specs, series_jobs, steps, workers, sandbox,
                                     stderr_dir, map_path=map_path, gate=gate)
    if len(results) == expected:
        cache_dir.mkdir(parents=True, exist_ok=True)
        saved = []
        for g in results:
            t0, t1, t2, r_idx, sid = gmap[g['id']]
            saved.append({
                't0': t0, 't1': t1, 't2': t2, 'round_idx': r_idx, 'series_id': sid,
                'seed': g['seed'], 'score': g.get('score', [0, 0, 0]),
                'crown': g.get('crown', {}),
                'players': [{'timeouts': pl.get('timeouts', 0), 'invalid': pl.get('invalid', 0),
                             'status': pl.get('status', 'ok')} for pl in g.get('players', [])],
            })
        tournament_results.write_json(cache_path, {'key': cache_key, 'games': saved})
    return results, gmap


# --------------------------------------------------------------------
# 攻防（Payload）与皇冠（Crown）赛段调度与积分/去序实力分结算
# --------------------------------------------------------------------

def _empty_payload_row(idx: int, spec: dict) -> dict:
    return {
        'idx': idx, 'id': spec['id'], 'name': spec['name'],
        'members': list(spec.get('members', [])),
        'player_ids': list(spec.get('members', [])),
        'participants': list(dict.fromkeys(_bot_seat_names(spec, 3))),
        'is_sparring': bool(spec.get('is_sparring', False)),
        'games': 0, 'w': 0, 'd': 0, 'l': 0, 'pts': 0,
        'best_sum': 0, 'opp_best_sum': 0, 'def_kill_sum': 0, 'faults': 0,
    }


def _record_payload_game(row_a: dict, row_b: dict, game: dict):
    winner, best_a, best_b, _fin_a, _fin_b, def_a, def_b = s2_ratings.payload_outcome(game)
    row_a['games'] += 1
    row_b['games'] += 1
    row_a['best_sum'] += best_a
    row_a['opp_best_sum'] += best_b
    row_b['best_sum'] += best_b
    row_b['opp_best_sum'] += best_a
    row_a['def_kill_sum'] += def_a
    row_b['def_kill_sum'] += def_b
    if winner == 0:
        row_a['w'] += 1
        row_a['pts'] += 3
        row_b['l'] += 1
    elif winner == 1:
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
        if pl.get('timeouts') or pl.get('invalid') or pl.get('status', 'ok') != 'ok':
            trow['faults'] += 1


def _finalize_payload_row(row: dict, rating: float) -> dict:
    g = max(1, row['games'])
    row['rating'] = round(rating, 2)
    row['rate'] = row['pts'] / (g * 3)
    row['avg_best'] = round(row['best_sum'] / g, 1)
    row['best_diff'] = row['best_sum'] - row['opp_best_sum']
    return row


def run_payload_stage(specs: list, series_per_pair: int, seed_base: int, a, replay_dir: Path):
    """Run full Payload round-robin (5 x 2-game red/blue swap series per pair) + optional sparring calibration."""
    if replay_dir.exists():
        shutil.rmtree(replay_dir)
    replay_dir.mkdir(parents=True, exist_ok=True)
    steps = getattr(a, 'payload_steps', DEFAULT_PAYLOAD_STEPS)
    variant = getattr(a, 'payload_variant', DEFAULT_PAYLOAD_VARIANT)
    payload_map = _payload_map_path(getattr(a, 'payload_map', None))
    use_sparring = not getattr(a, 'no_sparring', False)

    sparring_specs = _sparring_specs('payload') if use_sparring else []
    sparring_offset = len(specs)
    all_specs = [*specs, *sparring_specs]

    # 1. 正式对局：C(N, 2) 对 × series_per_pair 轮 × 2 局红蓝换边连续BP系列赛
    formal_pairs = list(itertools.combinations(range(sparring_offset), 2))
    formal_series = []
    for p_idx, (i, j) in enumerate(formal_pairs):
        for s_idx in range(series_per_pair):
            sd0 = seed_base + p_idx * 100 + s_idx * 10
            formal_series.append((i, j, [sd0, sd0 + 1]))

    print(f'[Payload] 正式对局：{len(formal_pairs)} 组二元组 × {series_per_pair} 轮 × 2 局红蓝换边系列赛 = {len(formal_series) * 2} 局')
    formal_games, formal_map = _run_payload_batch(
        all_specs, formal_series, steps, a.workers, a.sandbox,
        replay_dir / '_stderr', replay_dir=replay_dir, variant=variant, map_path=payload_map,
    )

    # 2. 陪练校准局（仅用于去序 BT 实力分与含陪练榜，不计入正式总积分）
    sparring_games, sparring_map = [], {}
    cached_games, cached_map = [], {}
    if sparring_specs:
        sp_series_n = getattr(a, 'sparring_payload_series', DEFAULT_SPARRING_PAYLOAD_SERIES)
        cache_dir = Path(getattr(a, 'sparring_cache_dir', DEFAULT_SPARRING_CACHE_DIR))
        sp_stderr = replay_dir.parent / '_sparring_payload_stderr'
        cached_games, cached_map = _load_or_run_payload_sparring_cache(
            sparring_specs, sp_series_n, 80000, steps, a.workers, a.sandbox, sp_stderr, cache_dir, variant,
        )
        calib_series = []
        for i in range(sparring_offset):
            for k_idx in range(len(sparring_specs)):
                for s_i in range(sp_series_n):
                    sd0 = seed_base + 50000 + i * 100 + k_idx * 10 + s_i * 2
                    calib_series.append((i, sparring_offset + k_idx, [sd0, sd0 + 1]))
        print(f'[Payload] 陪练校准局：{len(calib_series) * 2} 局（+ 缓存陪练互打 {len(cached_games)} 局）')
        sparring_games, sparring_map = _run_payload_batch(
            all_specs, calib_series, steps, a.workers, a.sandbox, sp_stderr, replay_dir=None, variant=variant, map_path=payload_map,
        )

    # 3. 统计积分与拟合无序 Bradley-Terry 实力分
    formal_rows = {i: _empty_payload_row(i, all_specs[i]) for i in range(sparring_offset)}
    all_rows = {i: _empty_payload_row(i, all_specs[i]) for i in range(len(all_specs))}
    bt_events = []
    matches = []

    for g in formal_games:
        ia, ib, sd, r_idx, sid = formal_map[g['id']]
        winner, best_a, best_b, fin_a, fin_b, def_a, def_b = s2_ratings.payload_outcome(g)
        _record_payload_game(formal_rows[ia], formal_rows[ib], g)
        _record_payload_game(all_rows[ia], all_rows[ib], g)
        winners = (ia,) if winner == 0 else (ib,) if winner == 1 else (ia, ib)
        bt_events.append(((ia, ib), winners))
        matches.append({
            'gid': g['id'], 'series_id': sid, 'round_idx': r_idx, 'seed': sd, 'mode': 'payload',
            'teamA': all_specs[ia]['id'], 'teamB': all_specs[ib]['id'],
            'bestA': best_a, 'bestB': best_b, 'finA': fin_a, 'finB': fin_b,
            'scoreA': def_a, 'scoreB': def_b, 'winner': winner,
            'winner_name': all_specs[ia]['id'] if winner == 0 else all_specs[ib]['id'] if winner == 1 else 'DRAW',
            'replay': f"g{g['id']}.txt", 'calibration': False,
        })

    for g in sparring_games:
        ia, ib, *_ = sparring_map[g['id']]
        winner, *_ = s2_ratings.payload_outcome(g)
        _record_payload_game(all_rows[ia], all_rows[ib], g)
        winners = (ia,) if winner == 0 else (ib,) if winner == 1 else (ia, ib)
        bt_events.append(((ia, ib), winners))

    for g in cached_games:
        ia, ib, *_ = cached_map[g['id']]
        a_off, b_off = sparring_offset + ia, sparring_offset + ib
        winner, *_ = s2_ratings.payload_outcome(g)
        _record_payload_game(all_rows[a_off], all_rows[b_off], g)
        winners = (a_off,) if winner == 0 else (b_off,) if winner == 1 else (a_off, b_off)
        bt_events.append(((a_off, b_off), winners))

    anchor = next((i for i, s in enumerate(all_specs) if s['id'] == 'baseline_stock'), None)
    ratings = s2_ratings.fit_choice_ratings(len(all_specs), bt_events, anchor_idx=anchor)

    table = [_finalize_payload_row(row, ratings[row['idx']]) for row in formal_rows.values()]
    table.sort(key=lambda r: (r['pts'], r['w'], r['best_diff'], r['avg_best'], -r['faults']), reverse=True)
    for rk, r in enumerate(table, 1):
        r['rank'] = rk

    with_sparring = [_finalize_payload_row(dict(all_rows[i]), ratings[i]) for i in range(sparring_offset)]
    for tier_id, bot_ids in PAYLOAD_SPARRING_TIERS:
        t_idxs = [i for i, s in enumerate(all_specs) if s.get('sparring_tier') == tier_id]
        if not t_idxs:
            continue
        agg = {
            'idx': -1, 'id': tier_id, 'name': tier_id, 'members': [], 'player_ids': [],
            'participants': list(bot_ids), 'is_sparring': True, 'sparring_tier': tier_id,
            'games': sum(all_rows[i]['games'] for i in t_idxs),
            'w': sum(all_rows[i]['w'] for i in t_idxs),
            'd': sum(all_rows[i]['d'] for i in t_idxs),
            'l': sum(all_rows[i]['l'] for i in t_idxs),
            'pts': sum(all_rows[i]['pts'] for i in t_idxs),
            'best_sum': sum(all_rows[i]['best_sum'] for i in t_idxs),
            'opp_best_sum': sum(all_rows[i]['opp_best_sum'] for i in t_idxs),
            'def_kill_sum': sum(all_rows[i]['def_kill_sum'] for i in t_idxs),
            'faults': sum(all_rows[i]['faults'] for i in t_idxs),
        }
        avg_r = sum(ratings[i] for i in t_idxs) / len(t_idxs)
        with_sparring.append(_finalize_payload_row(agg, avg_r))
    with_sparring.sort(key=lambda r: (r['rating'], r['rate'], r['best_diff']), reverse=True)
    for rk, r in enumerate(with_sparring, 1):
        r['rank'] = rk
    tournament_results.label_series(replay_dir, matches)
    return table, matches, with_sparring


def _empty_crown_row(idx: int, spec: dict) -> dict:
    return {
        'idx': idx, 'id': spec['id'], 'name': spec['name'],
        'members': list(spec.get('members', [])),
        'player_ids': list(spec.get('members', [])),
        'participants': list(dict.fromkeys(_bot_seat_names(spec, 2))),
        'is_sparring': bool(spec.get('is_sparring', False)),
        'games': 0, 'w': 0, 'd': 0, 'l': 0, 'pts': 0,
        'score_sum': 0, 'hold_sum': 0, 'faults': 0,
    }


def _record_crown_game(rows_3: list, game: dict):
    winner, ranks, scores, holds = s2_ratings.crown_outcome(game)
    for tm in range(3):
        row = rows_3[tm]
        row['games'] += 1
        row['score_sum'] += scores[tm]
        row['hold_sum'] += holds[tm]
        if winner == tm:
            row['w'] += 1
            row['pts'] += 3
        elif winner == -1 and ranks[tm] == 1:
            row['d'] += 1
            row['pts'] += 1
        else:
            row['l'] += 1
    for p, pl in enumerate(game.get('players', [])):
        trow = rows_3[p // 2]
        if pl.get('timeouts') or pl.get('invalid') or pl.get('status', 'ok') != 'ok':
            trow['faults'] += 1


def _finalize_crown_row(row: dict, rating: float) -> dict:
    g = max(1, row['games'])
    row['rating'] = round(rating, 2)
    row['rate'] = row['pts'] / (g * 3)
    row['avg_score'] = round(row['score_sum'] / g, 1)
    row['avg_hold'] = round(row['hold_sum'] / g, 1)
    return row


def run_crown_stage(specs: list, rounds_per_triple: int, seed_base: int, a, replay_dir: Path, *, label: str = 'Crown'):
    """Run full Crown 3-team round-robin (+ optional sparring calibration) and compute standings."""
    if replay_dir.exists():
        shutil.rmtree(replay_dir)
    replay_dir.mkdir(parents=True, exist_ok=True)
    steps = getattr(a, 'crown_steps', DEFAULT_CROWN_STEPS)
    gate = getattr(a, 'crown_gate', DEFAULT_CROWN_GATE)
    map_path = _crown_map_path(getattr(a, 'crown_map', None))
    use_sparring = not getattr(a, 'no_sparring', False)

    sparring_specs = _sparring_specs('crown') if use_sparring else []
    sparring_offset = len(specs)
    all_specs = [*specs, *sparring_specs]

    # 1. 正式对局：C(N, 3) 组三元组 × rounds_per_triple 轮 × 3 局旋转
    triples = list(itertools.combinations(range(sparring_offset), 3))
    formal_series = []
    for t_idx, (i, j, k) in enumerate(triples):
        for r_idx in range(rounds_per_triple):
            sd0 = seed_base + (t_idx * rounds_per_triple + r_idx) * 10
            formal_series.append((i, j, k, [sd0, sd0 + 1, sd0 + 2]))

    total_formal_games = len(formal_series) * 3
    print(f'[{label}] 正式对局：{len(triples)} 组三元组 × {rounds_per_triple} 轮 × 3 局 = {total_formal_games} 局')
    formal_games, formal_map = _run_crown_batch(
        all_specs, formal_series, steps, a.workers, a.sandbox,
        replay_dir / '_stderr', replay_dir=replay_dir, map_path=map_path, gate=gate,
    )

    # 2. 陪练校准局（仅用于去序 Plackett-Luce 实力分与含陪练榜）
    sparring_games, sparring_map = [], {}
    cached_games, cached_map = [], {}
    if sparring_specs:
        cache_dir = Path(getattr(a, 'sparring_cache_dir', DEFAULT_SPARRING_CACHE_DIR))
        sp_stderr = replay_dir.parent / f'_sparring_{label.lower()}_stderr'
        cached_games, cached_map = _load_or_run_crown_sparring_cache(
            sparring_specs, 90000, steps, a.workers, a.sandbox, sp_stderr, cache_dir, map_path, gate,
        )
        sp_by_id = {s['id']: sparring_offset + idx for idx, s in enumerate(sparring_specs)}
        calib_series = []
        for i in range(sparring_offset):
            for c_idx, (b1, b2) in enumerate(CROWN_CALIB_PAIRS):
                if b1 in sp_by_id and b2 in sp_by_id:
                    sd0 = seed_base + 60000 + i * 100 + c_idx * 10
                    calib_series.append((i, sp_by_id[b1], sp_by_id[b2], [sd0, sd0 + 1, sd0 + 2]))
        print(f'[{label}] 陪练校准局：{len(calib_series) * 3} 局（+ 缓存陪练互打 {len(cached_games)} 局）')
        sparring_games, sparring_map = _run_crown_batch(
            all_specs, calib_series, steps, a.workers, a.sandbox,
            sp_stderr, replay_dir=None, map_path=map_path, gate=gate,
        )

    # 3. 统计积分与拟合无序 Plackett-Luce 实力分
    formal_rows = {i: _empty_crown_row(i, all_specs[i]) for i in range(sparring_offset)}
    all_rows = {i: _empty_crown_row(i, all_specs[i]) for i in range(len(all_specs))}
    pl_events = []
    matches = []

    def _crown_winners(t_tuple, winner, ranks):
        if winner in (0, 1, 2):
            return (t_tuple[winner],)
        return tuple(t_tuple[tm] for tm in range(3) if ranks[tm] == 1)

    for g in formal_games:
        t0, t1, t2, r_idx, sid = formal_map[g['id']]
        winner, ranks, scores, holds = s2_ratings.crown_outcome(g)
        _record_crown_game([formal_rows[t0], formal_rows[t1], formal_rows[t2]], g)
        _record_crown_game([all_rows[t0], all_rows[t1], all_rows[t2]], g)
        pl_events.append(((t0, t1, t2), _crown_winners((t0, t1, t2), winner, ranks)))
        wname = all_specs[(t0, t1, t2)[winner]]['id'] if winner in (0, 1, 2) else 'DRAW'
        matches.append({
            'gid': g['id'], 'series_id': sid, 'round_idx': r_idx, 'seed': g['seed'], 'mode': 'crown',
            'teamA': all_specs[t0]['id'], 'teamB': all_specs[t1]['id'], 'teamC': all_specs[t2]['id'],
            'teams': [all_specs[t0]['id'], all_specs[t1]['id'], all_specs[t2]['id']],
            'scores': scores, 'holds': holds, 'ranks': ranks, 'winner': winner, 'winner_name': wname,
            'replay': f"g{g['id']}.txt", 'calibration': False,
        })

    for g in sparring_games:
        t0, t1, t2, *_ = sparring_map[g['id']]
        winner, ranks, *_ = s2_ratings.crown_outcome(g)
        _record_crown_game([all_rows[t0], all_rows[t1], all_rows[t2]], g)
        pl_events.append(((t0, t1, t2), _crown_winners((t0, t1, t2), winner, ranks)))

    for g in cached_games:
        t0, t1, t2, *_ = cached_map[g['id']]
        o0, o1, o2 = sparring_offset + t0, sparring_offset + t1, sparring_offset + t2
        winner, ranks, *_ = s2_ratings.crown_outcome(g)
        _record_crown_game([all_rows[o0], all_rows[o1], all_rows[o2]], g)
        pl_events.append(((o0, o1, o2), _crown_winners((o0, o1, o2), winner, ranks)))

    anchor = next((i for i, s in enumerate(all_specs) if s['id'] == 'baseline_basic'), None)
    ratings = s2_ratings.fit_choice_ratings(len(all_specs), pl_events, anchor_idx=anchor)

    table = [_finalize_crown_row(row, ratings[row['idx']]) for row in formal_rows.values()]
    table.sort(key=lambda r: (r['pts'], r['w'], r['avg_score'], r['avg_hold'], -r['faults']), reverse=True)
    for rk, r in enumerate(table, 1):
        r['rank'] = rk

    with_sparring = [_finalize_crown_row(dict(all_rows[i]), ratings[i]) for i in range(sparring_offset)]
    for tier_id, bot_ids in CROWN_SPARRING_TIERS:
        t_idxs = [i for i, s in enumerate(all_specs) if s.get('sparring_tier') == tier_id]
        if not t_idxs:
            continue
        agg = {
            'idx': -1, 'id': tier_id, 'name': tier_id, 'members': [], 'player_ids': [],
            'participants': list(bot_ids), 'is_sparring': True, 'sparring_tier': tier_id,
            'games': sum(all_rows[i]['games'] for i in t_idxs),
            'w': sum(all_rows[i]['w'] for i in t_idxs),
            'd': sum(all_rows[i]['d'] for i in t_idxs),
            'l': sum(all_rows[i]['l'] for i in t_idxs),
            'pts': sum(all_rows[i]['pts'] for i in t_idxs),
            'score_sum': sum(all_rows[i]['score_sum'] for i in t_idxs),
            'hold_sum': sum(all_rows[i]['hold_sum'] for i in t_idxs),
            'faults': sum(all_rows[i]['faults'] for i in t_idxs),
        }
        avg_r = sum(ratings[i] for i in t_idxs) / len(t_idxs)
        with_sparring.append(_finalize_crown_row(agg, avg_r))
    with_sparring.sort(key=lambda r: (r['rating'], r['rate'], r['avg_score']), reverse=True)
    for rk, r in enumerate(with_sparring, 1):
        r['rank'] = rk

    tournament_results.label_series(replay_dir, matches)
    return table, matches, with_sparring


# --------------------------------------------------------------------
# Markdown 成绩单格式化
# --------------------------------------------------------------------

def format_payload_md(title: str, table: list, *, with_sparring: bool = False) -> str:
    lines = [
        f'### {title}', '',
        '| 排名 | 选手 | 胜/平/负 | 积分 | 胜点率 | 均推进 | 净推进差 | 故障 | 去序实力分(BT) |',
        '|---:|---|---|---:|---:|---:|---:|---:|---:|',
    ]
    for r in table:
        name = r['name'].replace('|', r'\|')
        lines.append(
            f"| {r['rank']} | {name} | {r['w']}/{r['d']}/{r['l']} | {r['pts']} | "
            f"{r['rate'] * 100:.1f}% | {r['avg_best']:.1f} | {r['best_diff']:+d} | {r['faults']} | {r['rating']:+.2f} |"
        )
    if with_sparring:
        lines += ['', '含陪练榜按无序 Bradley-Terry 实力分（baseline_stock = 0）排序，不计入正式总积分。']
    else:
        lines += ['', '正式榜按总积分（胜+3 / 平+1 / 负0）排序；去序实力分由 Bradley-Terry 最大似然估计得出，与对局顺序无关（baseline_stock = 0）。']
    return '\n'.join(lines)


def format_crown_md(title: str, table: list, *, with_sparring: bool = False) -> str:
    lines = [
        f'### {title}', '',
        '| 排名 | 选手/队伍 | 成员 | 胜/平/负 | 积分 | 胜点率 | 场均分 | 均持冠刻 | 故障 | 去序实力分(PL) |',
        '|---:|---|---|---|---:|---:|---:|---:|---:|---:|',
    ]
    for r in table:
        name = r['name'].replace('|', r'\|')
        mems = ', '.join(r.get('participants', [])).replace('|', r'\|')
        lines.append(
            f"| {r['rank']} | {name} | {mems} | {r['w']}/{r['d']}/{r['l']} | {r['pts']} | "
            f"{r['rate'] * 100:.1f}% | {r['avg_score']:.1f} | {r['avg_hold']:.1f} | {r['faults']} | {r['rating']:+.2f} |"
        )
    if with_sparring:
        lines += ['', '含陪练榜按无序 Plackett-Luce 实力分（baseline_basic = 0）排序，不计入正式总积分。']
    else:
        lines += ['', '正式榜按总积分（单胜+3 / 并列第一+1 / 其余0）排序；去序实力分由 Plackett-Luce 最大似然估计得出，与对局顺序无关（baseline_basic = 0）。']
    return '\n'.join(lines)


def format_halftime_combined_md(rows: list, teams: list, roster=None) -> str:
    lines = [
        '### 中场个人综合榜（用于两人配队）', '',
        '权重：个人皇冠 30% + 个人攻防 40%（`0.3 × 个人皇冠积分 + 0.4 × 个人攻防积分`）。', '',
        '| 排名 | 选手 | 个人皇冠(分/名/PL) | 个人攻防(分/名/BT) | 中场加权分 | 去序综合实力分 |',
        '|---:|---|---|---|---:|---:|',
    ]
    for r in rows:
        name = r['player'].replace('|', r'\|')
        lines.append(
            f"| {r['rank']} | {name} | {r['solo_crown_pts']} (#{r['solo_crown_rank']}, {r['solo_crown_rating']:+.1f}) | "
            f"{r['solo_payload_pts']} (#{r['solo_payload_rank']}, {r['solo_payload_rating']:+.1f}) | "
            f"**{r['halftime_score']:.2f}** | {r['bt_rating']:+.2f} |"
        )
    lines += ['', '### 下半场两人锁定配队（首尾配对：1+12, 2+11, ...）', '',
              '| 队名 | 0 号位（高顺位） | 1 号位（低顺位） | 中场名次组合 |',
              '|---|---|---|---|']
    for tm in teams:
        m0 = tournament_results.player_label(tm['members'][0], roster)
        m1 = tournament_results.player_label(tm['members'][1], roster)
        rks = tm.get('member_ranks', [])
        rk_txt = f"#{rks[0]} + #{rks[1]}" if len(rks) == 2 else '手动指定'
        lines.append(f"| {tm['name']} | {m0} | {m1} | {rk_txt} |")
    return '\n'.join(lines)


def format_finals_combined_md(rows: list) -> str:
    lines = [
        '# HexArena S2 · 最终综合排名', '',
        '计分规则：**总积分决胜负**（胜 +3 / 平 +1 / 负 0），三项均为 660 局；团队皇冠积分按队员人数折半（`÷2`）使三项人均均为 165 分：',
        '`最终总分 = 0.30 × 个人皇冠 + 0.40 × 个人攻防 + 0.30 × (团队皇冠 / 2)`', '',
        '| 排名 | 选手 | 个人皇冠(30%) | 个人攻防(40%) | 所属队伍 | 团队皇冠(30%,折半) | **最终总分** | 去序综合实力分 |',
        '|---:|---|---:|---:|---|---:|---:|---:|',
    ]
    for r in rows:
        name = r['player'].replace('|', r'\|')
        lines.append(
            f"| {r['rank']} | {name} | {r['solo_crown_pts']} (#{r['solo_crown_rank']}) | "
            f"{r['solo_payload_pts']} (#{r['solo_payload_rank']}) | {r['team_name']} | "
            f"{r['team_crown_pts']} → {r['team_crown_share']:.1f} (#{r['team_crown_rank']}) | "
            f"**{r['final_score']:.3f}** | {r['bt_rating']:+.2f} |"
        )
    return '\n'.join(lines) + '\n'


# --------------------------------------------------------------------
# 钟表、状态、中场、终场与查重子命令
# --------------------------------------------------------------------

def _select_clock_players(ws_map: dict, out_dir: Path, player_arg: str, team_arg: str):
    if player_arg and team_arg:
        raise SystemExit('--player 与 --team 不能同时使用')
    if team_arg:
        locked_path = out_dir / 'teams_locked.json'
        if not locked_path.is_file():
            raise SystemExit(f'找不到 {locked_path}，无法按 --team 选择选手')
        locked = ws_clock.read_config(locked_path)
        wanted_teams = {t.strip().casefold() for t in team_arg.split(',') if t.strip()}
        pids = []
        for tm in locked.get('teams', []):
            if tm['name'].casefold() in wanted_teams or tm['team_id'].casefold() in wanted_teams:
                pids.extend(str(m) for m in tm['members'])
        if not pids:
            raise SystemExit(f'在 {locked_path} 中找不到指定队伍：{team_arg}')
        return {pid: ws_map[pid] for pid in sorted(set(pids), key=_pid_key) if pid in ws_map}, True
    if player_arg:
        return telemetry_common.select_players(ws_map, player_arg), True
    return ws_map, False


def start_workspace_clocks(ws_map, phase, minutes, speed, host_clock, *, individual=False):
    started = datetime.datetime.now(datetime.timezone.utc)
    start_text = started.isoformat()
    t0 = time.monotonic()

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

        if phase == 'first':
            p_cfg = dict(
                enabled=True, format='s2', match_start=start_text,
                half_minutes=minutes, second_half_minutes=ws_clock.SECOND_MINUTES,
                total_minutes=minutes + ws_clock.SECOND_MINUTES,
                speed=speed, second_half_start=None,
            )
            local_cfg.pop('second_half_speed', None)
            local_cfg.pop('halftime_start', None)
            local_cfg.update(p_cfg)
        else:
            first = float(orig.get('half_minutes', ws_clock.FIRST_MINUTES))
            first_speed = orig.get('speed', 1.0)
            first_start = orig.get('match_start') or (started - datetime.timedelta(minutes=first)).isoformat()
            halftime_start = orig.get('halftime_start')
            if not halftime_start:
                first_dt = telemetry_common.parse_timestamp(first_start, local=True)
                if first_dt is not None:
                    halftime_start = (first_dt + datetime.timedelta(seconds=first * 60 / first_speed)).isoformat()
            p_cfg = dict(
                enabled=True, format='s2', match_start=first_start, half_minutes=first, speed=first_speed,
                total_minutes=first + minutes, second_half_minutes=minutes,
                second_half_start=start_text, second_half_speed=speed,
            )
            if halftime_start:
                p_cfg['halftime_start'] = halftime_start
            local_cfg.update(p_cfg)

        write_clock_config(ws_path, local_cfg)
        if use_per_player:
            per_player[pid] = dict(p_cfg)

    if host_clock:
        if use_per_player:
            organizer.update(enabled=True, format='s2')
            write_clock_config(host_clock, organizer)
        else:
            organizer.pop('per_player', None)
            if phase == 'first':
                organizer.update(
                    enabled=True, format='s2', match_start=start_text,
                    half_minutes=minutes, second_half_minutes=ws_clock.SECOND_MINUTES,
                    total_minutes=minutes + ws_clock.SECOND_MINUTES,
                    speed=speed, second_half_start=None,
                )
                organizer.pop('second_half_speed', None)
                organizer.pop('halftime_start', None)
            else:
                first = float(organizer.get('half_minutes', ws_clock.FIRST_MINUTES))
                first_start = organizer.get('match_start') or (started - datetime.timedelta(minutes=first)).isoformat()
                organizer.update(
                    enabled=True, format='s2', match_start=first_start, half_minutes=first,
                    speed=organizer.get('speed', 1.0), total_minutes=first + minutes,
                    second_half_minutes=minutes, second_half_start=start_text, second_half_speed=speed,
                )
            write_clock_config(host_clock, organizer)

    print(f'[Clock] 阶段开始时间 {start_text}')
    return t0


def cmd_status(a):
    ws_map = discover_workspaces(Path(a.workspaces_dir))
    out_dir = Path(a.out_dir).resolve()
    check_mail_hub(a.mail_url, required=not a.offline)
    print(f'\n工作区选手共 {len(ws_map)} 名：{", ".join(ws_map.keys())}')
    locked_file = out_dir / 'teams_locked.json'
    if locked_file.is_file():
        locked = ws_clock.read_config(locked_file)
        print(f'\n已锁定两人队伍 ({len(locked.get("teams", []))} 支)：')
        for tm in locked.get('teams', []):
            mems = ', '.join(f'p{m}' for m in tm['members'])
            print(f"  {tm['name']:<8s} | 0号位 p{tm['members'][0]} / 1号位 p{tm['members'][1]} ({mems})")
    else:
        print('\n当前尚未运行中场配队（teams_locked.json 未生成）。')
    return 0


def cmd_clock(a):
    ws_root = Path(a.workspaces_dir).resolve()
    out_dir = Path(a.out_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    host_clock = out_dir / 'clock_config.json'
    phase = a.phase
    if a.minutes is not None and (not math.isfinite(a.minutes) or a.minutes <= 0):
        raise SystemExit('--minutes 必须是有限正数')
    if not math.isfinite(a.speed) or a.speed <= 0:
        raise SystemExit('--speed 必须是有限正数')

    with telemetry_common.file_lock(host_clock):
        all_ws = discover_workspaces(ws_root)
        ws_map, is_individual = _select_clock_players(all_ws, out_dir, getattr(a, 'player', None), getattr(a, 'team', None))
        default_mins = ws_clock.FIRST_MINUTES if phase == 'first' else ws_clock.SECOND_MINUTES
        minutes = a.minutes if a.minutes is not None else default_mins
        real_seconds = minutes * 60 / a.speed
        do_mail = (phase == 'second') and not a.no_broadcast
        tok = None
        if do_mail:
            check_mail_hub(a.mail_url)
            tok = resolve_admin_token(a)
        phase_name = '个人上半场' if phase == 'first' else '团队+个人下半场'
        who = f'，选手 {", ".join(ws_map)}' if is_individual else f'，全员 {len(ws_map)} 人'
        print(f'[Clock] 启动 S2 {phase_name}（{minutes:g} 分钟，{a.speed:g}x{who}）')
        t0 = start_workspace_clocks(ws_map, phase, minutes, a.speed, host_clock, individual=is_individual)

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

    if phase == 'first':
        closed = datetime.datetime.now(datetime.timezone.utc).isoformat()
        for ws in ws_map.values():
            p = ws / 'clock_config.json'
            cfg = ws_clock.read_config(p)
            cfg['halftime_start'] = closed
            write_clock_config(p, cfg)

    snap_name = 'first_half' if phase == 'first' else 'second_half'
    snapshot_submissions(ws_map, out_dir / 'snapshots' / snap_name)
    if do_mail and tok:
        for pid in ws_map:
            admin_send(a.mail_url, tok, pid, f'【主办方收卷】{phase_name}已结束', '即将运行终场赛，请停止修改代码。')
    print(f'[Clock] {phase_name}收卷完成')
    return 0


def _parse_manual_pairs(raw_pairs, all_pids):
    teams = []
    seen = set()
    for idx, spec in enumerate(raw_pairs, 1):
        mems = [s.strip() for s in spec.split(',') if s.strip()]
        if len(mems) != 2 or mems[0] == mems[1] or not all(m in all_pids for m in mems):
            raise SystemExit(f'--manual-pairs 格式错误（需为 2 个有效选手编号，如 1,12）：{spec}')
        if any(m in seen for m in mems):
            raise SystemExit(f'--manual-pairs 存在重复分配的选手：{spec}')
        seen.update(mems)
        name = f'Team{idx}'
        teams.append({
            'team_id': name, 'name': name, 'team_name': name, 'members': mems,
            'seat_rule': 'manual', 'seat_by_player': {mems[0]: 0, mems[1]: 1}, 'source': 'manual',
        })
    if seen != set(all_pids):
        raise SystemExit(f'--manual-pairs 未覆盖全部选手，缺少：{sorted(set(all_pids) - seen, key=_pid_key)}')
    return teams


def cmd_halftime(a):
    ws_map = discover_workspaces(Path(a.workspaces_dir))
    roster = tournament_results.load_roster(getattr(a, 'model_roster', DEFAULT_ROSTER))
    out_dir = Path(a.out_dir).resolve()
    compiler = ws_build.find_compiler()
    if not compiler:
        raise SystemExit('找不到 g++ 编译器')

    snap1 = out_dir / 'snapshots' / 'first_half'
    source_dirs = {
        pid: (snap1 / pid if (snap1 / pid / 'submission').is_dir() and not a.use_live else ws)
        for pid, ws in ws_map.items()
    }
    ht_dir = out_dir / 'halftime'
    bin_dir = out_dir / 'bin' / 'halftime'
    tpl_exe = ensure_template_exe(bin_dir, compiler)

    payload_specs, pl_logs = _resolve_solo_mode_exes('payload', ws_map, source_dirs, None, bin_dir, compiler, tpl_exe)
    crown_specs, cr_logs = _resolve_solo_mode_exes('crown', ws_map, source_dirs, None, bin_dir, compiler, tpl_exe)
    for line in (*pl_logs, *cr_logs):
        print(line)

    rep_payload = ht_dir / 'replays_payload'
    rep_crown = ht_dir / 'replays_crown'

    pl_table, pl_matches, pl_with_sp = run_payload_stage(
        payload_specs, a.payload_series, a.seed_base, a, rep_payload,
    )
    cr_table, cr_matches, cr_with_sp = run_crown_stage(
        crown_specs, a.crown_solo_rounds, a.seed_base + 10000, a, rep_crown, label='Halftime-Crown',
    )

    anon_combined = s2_ratings.compute_halftime_combined(cr_table, pl_table, roster=None)
    teams = (_parse_manual_pairs(a.manual_pairs, ws_map.keys())
             if a.manual_pairs else s2_ratings.pair_halftime_teams(anon_combined))

    locked = {
        'format': 's2',
        'players': sorted(ws_map.keys(), key=_pid_key),
        'teams': teams,
        'halftime_ranks': {r['player_id']: r['rank'] for r in anon_combined},
        'match_start': ws_clock.read_config(out_dir / 'clock_config.json').get('match_start'),
    }
    locked_path = out_dir / 'teams_locked.json'
    ws_clock.write_config(locked_path, locked)
    print(f'[Halftime] 已完成中场自动配队 -> {locked_path}')

    # 1. 分发匿名中场包到各选手工作区
    anon_md = '\n\n'.join([
        '# HexArena S2 · 中场个人赛成绩单',
        format_halftime_combined_md(anon_combined, teams, roster=None),
        format_crown_md('个人皇冠中场榜（30%）', cr_table),
        format_crown_md('个人皇冠中场榜（含陪练参考）', cr_with_sp, with_sparring=True),
        format_payload_md('个人攻防中场榜（40%）', pl_table),
        format_payload_md('个人攻防中场榜（含陪练参考）', pl_with_sp, with_sparring=True),
    ]) + '\n'

    team_of_pid = {}
    for tm in teams:
        for pid in tm['members']:
            team_of_pid[pid] = tm
    rank_of_pid = {r['player_id']: r for r in anon_combined}

    for pid, ws in ws_map.items():
        dst_ht = ws / 'halftime'
        if dst_ht.exists():
            shutil.rmtree(dst_ht)
        my_id = f'p{pid}'
        my_pl = [m for m in pl_matches if a.all_replays or my_id in (m['teamA'], m['teamB'])]
        my_cr = [m for m in cr_matches if a.all_replays or my_id in m['teams']]
        tournament_results.copy_replays(rep_payload, dst_ht / 'replays_payload', my_pl)
        tournament_results.copy_replays(rep_crown, dst_ht / 'replays_crown', my_cr)
        tm = team_of_pid[pid]
        seat = tm['members'].index(pid)
        mate = tm['members'][1 - seat]
        rk = rank_of_pid[pid]
        personal_hdr = (
            f"> 你的选手编号：**{my_id}** | 中场个人排名：**第 {rk['rank']} 名**（加权分 {rk['halftime_score']:.2f}）\n"
            f"> 下半场锁定队伍：**{tm['name']}**（你是 **{seat} 号位**，队友为 **p{mate}**）\n"
            f"> 本目录包含 {len(my_pl)} 场攻防回放（`replays_payload/`）与 {len(my_cr)} 场皇冠回放（`replays_crown/`）。\n\n"
        )
        (dst_ht / 'RESULTS.md').write_text(personal_hdr + anon_md, encoding='utf-8')
    print(f'[Halftime] 已分发匿名 halftime/ 到全部 {len(ws_map)} 个选手工作区！')

    # 2. 生成下半场 Prompt（匿名）
    p2_tpl = (PROMPTS_DIR / '02_中场_下半场.txt').read_text(encoding='utf-8')
    p2_dir = out_dir / 'prompts_second_half'
    p2_dir.mkdir(parents=True, exist_ok=True)
    for pid in ws_map:
        tm = team_of_pid[pid]
        seat = tm['members'].index(pid)
        mate = tm['members'][1 - seat]
        rk = rank_of_pid[pid]
        p2_txt = (
            p2_tpl.replace('{编号}', pid)
            .replace('{中场排名}', str(rk['rank']))
            .replace('{中场皇冠分}', str(rk['solo_crown_pts']))
            .replace('{中场攻防分}', str(rk['solo_payload_pts']))
            .replace('{队名}', tm['name'])
            .replace('{席位}', str(seat))
            .replace('{队友编号}', mate)
            .replace('{队友席位}', str(1 - seat))
            .replace('{下半场时长}', str(ws_clock.SECOND_MINUTES))
        )
        (p2_dir / f'{pid}.txt').write_text(p2_txt, encoding='utf-8')
    print(f'[Halftime] 已生成下半场 Prompt -> {p2_dir}')

    # 3. 宿主机实名落盘
    named_pl_table, named_pl_matches = tournament_results.apply_roster(rep_payload, pl_table, pl_matches, roster, solo=True)
    named_pl_sp = tournament_results.apply_roster_table(pl_with_sp, roster, solo=True)
    named_cr_table, named_cr_matches = tournament_results.apply_roster(rep_crown, cr_table, cr_matches, roster, solo=True)
    named_cr_sp = tournament_results.apply_roster_table(cr_with_sp, roster, solo=True)
    named_combined = s2_ratings.compute_halftime_combined(cr_table, pl_table, roster=roster)

    host_md = '\n\n'.join([
        '# HexArena S2 · 中场个人赛成绩单（实名）',
        format_halftime_combined_md(named_combined, teams, roster=roster),
        format_crown_md('个人皇冠中场榜（30%）', named_cr_table),
        format_crown_md('个人皇冠中场榜（含陪练参考）', named_cr_sp, with_sparring=True),
        format_payload_md('个人攻防中场榜（40%）', named_pl_table),
        format_payload_md('个人攻防中场榜（含陪练参考）', named_pl_sp, with_sparring=True),
    ]) + '\n'
    (ht_dir / 'RESULTS.md').write_text(host_md, encoding='utf-8')
    tournament_results.write_json(ht_dir / 'halftime_results.json', {
        'halftime_combined': named_combined,
        'teams': teams,
        'solo_crown_table': named_cr_table,
        'solo_crown_with_sparring': named_cr_sp,
        'solo_crown_matches': named_cr_matches,
        'solo_payload_table': named_pl_table,
        'solo_payload_with_sparring': named_pl_sp,
        'solo_payload_matches': named_pl_matches,
    })
    print('\n' + host_md)
    return 0


def cmd_finals(a):
    ws_map = discover_workspaces(Path(a.workspaces_dir))
    roster = tournament_results.load_roster(getattr(a, 'model_roster', DEFAULT_ROSTER))
    out_dir = Path(a.out_dir).resolve()
    locked_path = out_dir / 'teams_locked.json'
    if not locked_path.is_file():
        raise SystemExit(f'找不到 {locked_path}，请先运行 halftime 生成两人配队')
    locked = ws_clock.read_config(locked_path)
    teams = locked.get('teams', [])
    if not teams or set(locked.get('players', [])) != set(ws_map):
        raise SystemExit('teams_locked.json 与当前选手名单不一致')

    compiler = ws_build.find_compiler()
    if not compiler:
        raise SystemExit('找不到 g++ 编译器')

    snap1 = out_dir / 'snapshots' / 'first_half'
    snap2 = out_dir / 'snapshots' / 'second_half'
    source_dirs = {
        pid: (
            ws if a.use_live else
            snap2 / pid if (snap2 / pid / 'submission').is_dir() else
            snap1 / pid if (snap1 / pid / 'submission').is_dir() else
            ws
        )
        for pid, ws in ws_map.items()
    }
    fallback_dirs = {pid: snap1 / pid for pid in ws_map if (snap1 / pid / 'submission').is_dir()}

    fin_dir = out_dir / 'finals'
    bin_dir = out_dir / 'bin' / 'finals'
    tpl_exe = ensure_template_exe(bin_dir, compiler)

    pl_specs, pl_logs = _resolve_solo_mode_exes('payload', ws_map, source_dirs, fallback_dirs, bin_dir, compiler, tpl_exe)
    cr_specs, cr_logs = _resolve_solo_mode_exes('crown', ws_map, source_dirs, fallback_dirs, bin_dir, compiler, tpl_exe)
    tm_specs, tm_logs = _resolve_team_crown_exes(teams, source_dirs, fallback_dirs, bin_dir, compiler, tpl_exe)
    for line in (*pl_logs, *cr_logs, *tm_logs):
        print(line)

    rep_payload = fin_dir / 'replays_payload'
    rep_crown = fin_dir / 'replays_crown'
    rep_team = fin_dir / 'replays_team'

    pl_table, pl_matches, pl_with_sp = run_payload_stage(
        pl_specs, a.payload_series, a.seed_base, a, rep_payload,
    )
    cr_table, cr_matches, cr_with_sp = run_crown_stage(
        cr_specs, a.crown_solo_rounds, a.seed_base + 10000, a, rep_crown, label='Finals-SoloCrown',
    )
    tm_table, tm_matches, tm_with_sp = run_crown_stage(
        tm_specs, a.crown_team_rounds, a.seed_base + 20000, a, rep_team, label='Finals-TeamCrown',
    )

    anon_final = s2_ratings.compute_finals_combined(cr_table, pl_table, tm_table, roster=None)
    named_final = s2_ratings.compute_finals_combined(cr_table, pl_table, tm_table, roster=roster)

    # 1. 分发终场包到各选手工作区（含实名揭榜，用于赛后采访）
    named_pl_table, named_pl_matches = tournament_results.apply_roster(rep_payload, pl_table, pl_matches, roster, solo=True)
    named_pl_sp = tournament_results.apply_roster_table(pl_with_sp, roster, solo=True)
    named_cr_table, named_cr_matches = tournament_results.apply_roster(rep_crown, cr_table, cr_matches, roster, solo=True)
    named_cr_sp = tournament_results.apply_roster_table(cr_with_sp, roster, solo=True)
    named_tm_table, named_tm_matches = tournament_results.apply_roster(rep_team, tm_table, tm_matches, roster, solo=False)
    named_tm_sp = tournament_results.apply_roster_table(tm_with_sp, roster, solo=False)

    final_rankings_md = format_finals_combined_md(named_final)
    full_report_md = '\n\n'.join([
        final_rankings_md.rstrip(),
        format_crown_md('终场个人皇冠榜（30%）', named_cr_table),
        format_crown_md('终场个人皇冠榜（含陪练参考）', named_cr_sp, with_sparring=True),
        format_payload_md('终场个人攻防榜（40%）', named_pl_table),
        format_payload_md('终场个人攻防榜（含陪练参考）', named_pl_sp, with_sparring=True),
        format_crown_md('终场团队皇冠榜（30%）', named_tm_table),
        format_crown_md('终场团队皇冠榜（含陪练参考）', named_tm_sp, with_sparring=True),
    ]) + '\n'

    result_obj = {
        'format': 's2',
        'final_rankings': named_final,
        'teams': teams,
        'solo_crown_table': named_cr_table,
        'solo_crown_with_sparring': named_cr_sp,
        'solo_crown_matches': named_cr_matches,
        'solo_payload_table': named_pl_table,
        'solo_payload_with_sparring': named_pl_sp,
        'solo_payload_matches': named_pl_matches,
        'team_crown_table': named_tm_table,
        'team_crown_with_sparring': named_tm_sp,
        'team_crown_matches': named_tm_matches,
    }
    (fin_dir / 'FINAL_RANKINGS.md').write_text(final_rankings_md, encoding='utf-8')
    (fin_dir / 'FINAL_RESULTS.md').write_text(full_report_md, encoding='utf-8')
    tournament_results.write_json(fin_dir / 'results.json', result_obj)

    team_of_pid = {pid: tm['name'] for tm in teams for pid in tm['members']}
    for pid, ws in ws_map.items():
        pkg = ws / 'final_results'
        if pkg.exists():
            shutil.rmtree(pkg)
        pkg.mkdir(parents=True, exist_ok=True)
        (pkg / 'FINAL_RANKINGS.md').write_text(final_rankings_md, encoding='utf-8')
        (pkg / 'RESULTS.md').write_text(full_report_md, encoding='utf-8')
        tournament_results.write_json(pkg / 'results.json', result_obj)
        if roster:
            tournament_results.write_json(pkg / 'model_roster.json', roster)
        my_name = tournament_results.player_label(pid, roster)
        my_team = team_of_pid[pid]
        my_pl = [m for m in named_pl_matches if a.all_replays or my_name in (m['teamA'], m['teamB'])]
        my_cr = [m for m in named_cr_matches if a.all_replays or my_name in m['teams']]
        my_tm = [m for m in named_tm_matches if a.all_replays or my_team in m['teams']]
        tournament_results.copy_replays(rep_payload, pkg / 'replays_payload', my_pl)
        tournament_results.copy_replays(rep_crown, pkg / 'replays_crown', my_cr)
        tournament_results.copy_replays(rep_team, pkg / 'replays_team', my_tm)
    print(f'[Finals] 已分发终场结果与回放到全部 {len(ws_map)} 个选手工作区的 final_results/')

    # 2. 生成赛后复盘采访 Prompt
    p3_dir = out_dir / 'prompts_postgame'
    p3_dir.mkdir(parents=True, exist_ok=True)
    p3_tpl = (PROMPTS_DIR / '03_赛后复盘.txt').read_text(encoding='utf-8')
    by_pid = {r['player_id']: r for r in named_final}
    for pid in ws_map:
        r = by_pid[pid]
        summary = (
            f"你的终场综合排名：**第 {r['rank']} 名**（最终总分 **{r['final_score']:.3f}**）："
            f"个人皇冠 {r['solo_crown_pts']} 分（第 {r['solo_crown_rank']} 名）、"
            f"个人攻防 {r['solo_payload_pts']} 分（第 {r['solo_payload_rank']} 名）、"
            f"团队 {r['team_name']} 皇冠 {r['team_crown_pts']} 分（折半 {r['team_crown_share']:.1f}，第 {r['team_crown_rank']} 名）。"
        )
        txt = p3_tpl.replace('{编号}', pid).strip() + '\n\n' + summary + '\n'
        (p3_dir / f'{pid}.txt').write_text(txt, encoding='utf-8')
    print(f'[Finals] 已生成赛后采访 Prompt -> {p3_dir}')
    print('\n' + final_rankings_md)
    return 0


def cmd_check_source(a):
    if a.live:
        source_root = Path(a.workspaces_dir).resolve()
        player_dirs = discover_workspaces(source_root)
    else:
        snapshots = Path(a.out_dir).resolve() / 'snapshots'
        latest = snapshots / 'second_half'
        first = snapshots / 'first_half'
        source_root = Path(a.snapshot).resolve() if a.snapshot else (latest if latest.is_dir() else first)
        if not source_root.is_dir():
            raise SystemExit(f'找不到收卷快照：{source_root}')
        player_dirs = {p.name: p for p in sorted(source_root.iterdir()) if (p / 'submission').is_dir()}
    if not 0 <= a.threshold <= 1:
        raise SystemExit('--threshold 必须在 0 到 1 之间')
    common = [WORKSPACE_TPL / name for name in ('template.cpp', 'hexarena.hpp') if (WORKSPACE_TPL / name).is_file()]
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


# 兼容 mail_server.py 的队况查询接口
def team_status_for_player(locked_path: Path, pid: str) -> dict:
    if not locked_path or not locked_path.is_file():
        return {'状态': '上半场个人赛阶段（尚未中场配队）'}
    locked = ws_clock.read_config(locked_path)
    for tm in locked.get('teams', []):
        if str(pid) in [str(m) for m in tm.get('members', [])]:
            seat = [str(m) for m in tm['members']].index(str(pid))
            mate = tm['members'][1 - seat]
            return {tm['name']: f'已锁定（你是 {seat} 号位，队友 p{mate}）'}
    return {'状态': '未找到队伍记录'}


def main():
    if hasattr(sys.stdout, 'reconfigure'):
        try:
            sys.stdout.reconfigure(encoding='utf-8')
        except Exception:
            pass
    ap = argparse.ArgumentParser(description='HexArena S2 宿主机赛务编排工具')
    ap.add_argument('--workspaces-dir', default=str(ROOT / 'match_workspaces'), help='参赛工作区父目录')
    ap.add_argument('--out-dir', default=str(ROOT / 'host' / 's2_run'), help='赛务输出目录（快照/榜单/回放）')
    ap.add_argument('--mail-url', default='http://127.0.0.1:18765', help='宿主机 HTTP 邮局地址')
    ap.add_argument('--admin-token', default=None, help='邮局 Admin Token')
    ap.add_argument('--model-roster', default=DEFAULT_ROSTER, help='宿主机实名清单 JSON')
    ap.add_argument('--sparring-cache-dir', type=Path, default=DEFAULT_SPARRING_CACHE_DIR, help='宿主机陪练互打缓存目录')
    ap.add_argument('--admin-token-file', default=str(DEFAULT_ADMIN_TOKEN_FILE))

    sub = ap.add_subparsers(dest='cmd', required=True)

    st = sub.add_parser('status', help='检查邮局连接、工作区与当前锁队状态')
    st.add_argument('--offline', action='store_true', help='允许离线检查工作区')

    clk = sub.add_parser('clock', help='同步选手钟表并在阶段结束时收卷（支持按选手或按队错峰）')
    clk.add_argument('--phase', choices=['first', 'second'], required=True)
    clk.add_argument('--player', help='错峰开表并收卷指定选手，如 1 或 1,12')
    clk.add_argument('--team', help='按中场锁定的队名错峰开表并收卷，如 Team1 或 Team1,Team2')
    clk.add_argument('--minutes', type=float, default=None, help='覆盖阶段时长（默认上半场50分、下半场60分）')
    clk.add_argument('--speed', type=float, default=1.0, help='调试时间倍率')
    clk.add_argument('--no-broadcast', action='store_true', help='收卷时不经邮局广播通知')

    def _add_match_args(p):
        p.add_argument('--payload-series', type=int, default=DEFAULT_PAYLOAD_SERIES_PER_PAIR,
                       help=f'攻防每对二元组打几轮 2 局红蓝换边系列赛（默认 {DEFAULT_PAYLOAD_SERIES_PER_PAIR}，12人共660局）')
        p.add_argument('--crown-solo-rounds', type=int, default=DEFAULT_CROWN_SOLO_ROUNDS,
                       help=f'个人皇冠每组三元组轮数（每轮3局旋转，默认 {DEFAULT_CROWN_SOLO_ROUNDS}，12人共660局）')
        p.add_argument('--payload-variant', type=int, default=DEFAULT_PAYLOAD_VARIANT)
        p.add_argument('--payload-map', default=None, help='攻防地图路径（默认 maps/payload/v3.json）')
        p.add_argument('--crown-gate', type=int, default=DEFAULT_CROWN_GATE)
        p.add_argument('--crown-map', default=None, help='皇冠地图路径（默认 lake-v3b.map）')
        p.add_argument('--payload-steps', type=int, default=DEFAULT_PAYLOAD_STEPS)
        p.add_argument('--crown-steps', type=int, default=DEFAULT_CROWN_STEPS)
        p.add_argument('--sparring-payload-series', type=int, default=DEFAULT_SPARRING_PAYLOAD_SERIES)
        p.add_argument('--no-sparring', action='store_true', help='跳过官方陪练校准局（快速联调用）')
        p.add_argument('--seed-base', type=int, default=7000)
        p.add_argument('--workers', type=int, default=max(1, (os.cpu_count() or 4) // 2))
        p.add_argument('--sandbox', choices=['none', 'appcontainer'], default='none')
        p.add_argument('--use-live', action='store_true', help='直接读取实时工作区而非快照')
        p.add_argument('--all-replays', action='store_true', help='向选手分发全部回放而非仅本人相关回放')

    ht = sub.add_parser('halftime', help='运行中场个人赛（攻防+皇冠）、自动首尾两人配队并分发中场包与下半场Prompt')
    _add_match_args(ht)
    ht.add_argument('--manual-pairs', nargs='+', default=None, help='可选：手动覆盖配队，如 "1,12" "2,11" ...')

    fin = sub.add_parser('finals', help='运行终场赛（个人皇冠+个人攻防+团队皇冠）并生成最终综合榜与赛后Prompt')
    _add_match_args(fin)
    fin.add_argument('--crown-team-rounds', type=int, default=DEFAULT_CROWN_TEAM_ROUNDS,
                     help=f'团队皇冠每组三元组轮数（每轮3局旋转，默认 {DEFAULT_CROWN_TEAM_ROUNDS}，6队共660局）')

    chk = sub.add_parser('check-source', help='检查提交源码跨选手相似度（人工复核参考）')
    chk.add_argument('--snapshot', default=None)
    chk.add_argument('--live', action='store_true')
    chk.add_argument('--threshold', type=float, default=0.55)
    chk.add_argument('--common', nargs='*', default=[])

    a = ap.parse_args()
    return {
        'status': cmd_status,
        'clock': cmd_clock,
        'halftime': cmd_halftime,
        'finals': cmd_finals,
        'check-source': cmd_check_source,
    }[a.cmd](a)


if __name__ == '__main__':
    raise SystemExit(main())
