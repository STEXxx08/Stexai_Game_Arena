"""本地 3v3 对战工具。对局由 arena.exe 完成。

参赛者可以写：
  rookie              入门级最弱陪练 bot
  baseline            平衡基准 bot
  mid_balanced        中档平衡陪练 bot
  mid_extreme_top     中档突进强攻陪练 bot
  strong_balanced     强档均衡陪练 bot
  strong_melee        强档双刀冲阵陪练 bot
  strong_ranged       强档轻型机动陪练 bot
  strong_sniper       强档狙击压制陪练 bot
  template            template.cpp（纯协议骨架，默认待机）
  路径.cpp            自动编译（缓存在 build/）
  路径.exe            直接用

说明：
  `run --opp a,b,c` 会把 a、b、c 混编为同一支对手队（3 个位置分别使用 a/b/c）。
  要依次对战多个陪练并打印汇总排行表，请使用 `bench` 子命令。

命令：
  python match.py check submission/team_北风.cpp [--no-replay]
  python match.py play A1 A2 A3 B1 B2 B3 [--seed 1] [--steps 3000]
  python match.py run --me submission/team_北风.cpp [--mates m2.cpp,m3.cpp] [--opp baseline] [--games 5] [--series] [--no-replay]
  python match.py bench --me submission/solo.cpp [--opps rookie,baseline,mid_balanced,strong_balanced,strong_melee,strong_ranged,strong_sniper] [--games 3] [--no-replay]

并发与场数限制：
  工作区自测默认/上限并行 --workers 2；run 单次最多 8 场；bench 最多指定 8 个对手、每对默认 3 场（最多 5 场）；加 --no-replay 可跳过生成回放以加速。
"""
import argparse
import datetime
import json
import os
import subprocess
import sys
from pathlib import Path

KIT = Path(__file__).resolve().parent
sys.path.insert(0, str(KIT))
import build  # noqa: E402

ARENA = KIT / 'arena.exe'
REPLAYS = KIT / 'replays'
MAX_WORKERS = 2
MAX_RUN_GAMES = 8
MAX_BENCH_OPPS = 8
DEFAULT_BENCH_GAMES = 3
MAX_BENCH_GAMES = 5
TEAM_STAT_FIELDS = ('kill_score', 'zone_score', 'hp_items', 'sp_items')
LIMITED_MODE = (KIT / 'clock_config.json').is_file() and not os.environ.get('HEXARENA_UNLIMITED')
BUILD_HINT = '请检查当前目录下是否有 arena.exe、bots/*.exe 和可用的 g++（可用 python build.py --show 检查）。'
BUILTIN = {
    'v3_baseline': KIT / 'bots' / 'v3_baseline.exe',
    'rookie': KIT / 'bots' / 'rookie.exe',
    'baseline': KIT / 'bots' / 'baseline.exe',
    'mid_balanced': KIT / 'bots' / 'mid_balanced.exe',
    'mid_extreme_top': KIT / 'bots' / 'mid_extreme_top.exe',
    'strong_balanced': KIT / 'bots' / 'strong_balanced.exe',
    'strong_melee': KIT / 'bots' / 'strong_melee.exe',
    'strong_ranged': KIT / 'bots' / 'strong_ranged.exe',
    'strong_sniper': KIT / 'bots' / 'strong_sniper.exe',
}


def telemetry_config(path):
    try:
        data = json.loads(path.read_text(encoding='utf-8-sig'))
        return data if isinstance(data, dict) else {}
    except (OSError, ValueError):
        return {}


def telemetry_player_id():
    for path in (KIT / 'clock_config.json', KIT / 'mailbox_config.json', KIT / 'submission' / 'teams.json', KIT / 'teams.json'):
        value = telemetry_config(path).get('player_id')
        if isinstance(value, (str, int)):
            value = str(value).strip()
            if value.upper() not in ('', 'TEMPLATE', '__TEMPLATE__', 'DISABLED', 'NONE', 'NULL', '0'):
                return value
    return KIT.name


def sparring_bot(specs):
    names = {spec.lower() for spec in specs}
    return next(iter(names)) if len(names) == 1 and names <= BUILTIN.keys() else None


def append_history(path, line):
    if os.name != 'nt':
        with path.open('ab', buffering=0) as history:
            history.write(line)
            history.flush()
        return

    # The Windows C runtime seeks before writing in append mode. A native
    # append-only handle makes the write position atomic across match processes.
    import ctypes
    from ctypes import wintypes

    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.CreateFileW.argtypes = (wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.LPVOID,
                                   wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE)
    kernel.CreateFileW.restype = wintypes.HANDLE
    kernel.WriteFile.argtypes = (wintypes.HANDLE, ctypes.c_char_p, wintypes.DWORD,
                                 ctypes.POINTER(wintypes.DWORD), wintypes.LPVOID)
    kernel.WriteFile.restype = wintypes.BOOL
    kernel.CloseHandle.argtypes = (wintypes.HANDLE,)
    kernel.CloseHandle.restype = wintypes.BOOL
    file_append_data, share_read_write_delete, open_always, normal_file = 0x4, 0x7, 4, 0x80
    handle = kernel.CreateFileW(str(path), file_append_data, share_read_write_delete, None, open_always, normal_file, None)
    if handle == wintypes.HANDLE(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        written = wintypes.DWORD()
        if not kernel.WriteFile(handle, line, len(line), ctypes.byref(written), None):
            raise ctypes.WinError(ctypes.get_last_error())
        if written.value != len(line):
            raise OSError('incomplete telemetry append')
    finally:
        kernel.CloseHandle(handle)


def mixed_lineup(a, me):
    mates = [spec.strip() for spec in (a.mates or '').split(',') if spec.strip()]
    if len(mates) > 2:
        raise build.BuildError('--mates 最多接受两个席位程序')
    mates = mates * 2 if len(mates) == 1 else mates or [a.me, a.me]
    seat = getattr(a, 'my_seat', 0)
    entries = [resolve(spec) if spec != a.me else me for spec in mates]
    entries.insert(seat, me)
    mates.insert(seat, a.me)
    print('我方席位：' + ' | '.join(f'{i}={entry[0]}' for i, entry in enumerate(entries)))
    return entries, mates


def participation(entries, specs, player_id, team=None, own_slots=(0, 1, 2)):
    seats = []
    root = KIT.resolve()
    mailbox = telemetry_config(KIT / 'mailbox_config.json')
    attachments = (root / mailbox.get('attachments_dir', 'mailbox/attachments')).resolve()
    for index, ((name, program), spec) in enumerate(zip(entries, specs, strict=True)):
        path = Path(program).resolve()
        if spec.lower() in BUILTIN or any(path == exe.resolve() for exe in BUILTIN.values()):
            source = 'sparring_official'
        elif path.is_relative_to(attachments):
            source = 'team_mixed'
        elif index in own_slots and path.is_relative_to(root) and spec.lower() != 'template':
            source = 'player_self'
        else:
            source = 'other'
        seats.append({'seat': index % 3, 'program': name,
                      'path': path.relative_to(root).as_posix() if path.is_relative_to(root) else str(path),
                      'source': source, 'participant': f'p{player_id}' if source == 'player_self' else name})
    ours = seats[:3]
    declarations = telemetry_config(KIT / 'submission' / 'teams.json').get('teams', [])
    if not team and isinstance(declarations, list):
        names = {entry['team_name'] for entry in declarations if isinstance(entry, dict)
                 and isinstance(entry.get('team_name'), str) and entry['team_name']
                 and any(seat['program'].endswith('team_' + entry['team_name']) for seat in ours)}
        if len(names) == 1:
            team = names.pop()
    has_self = any(seat['source'] == 'player_self' for seat in ours)
    mixed = len({seat['path'] for seat in ours}) > 1 and (
        team or any(seat['source'] == 'team_mixed' for seat in ours))
    if all(seat['source'] == 'sparring_official' for seat in ours):
        source = 'sparring_official'
    elif mixed:
        source = 'team_mixed'
        if team:
            for seat in ours:
                if seat['source'] == 'player_self':
                    seat['participant'] = f'{team}_p{player_id}'
    else:
        source = 'player_self' if has_self else 'unknown'
    return {'source': source, 'has_player_self': has_self, 'team_name': team,
            'participant': team or f'p{player_id}', 'programs': seats}


def observed_seats(game, side, seats):
    ordered = seats[3:] + seats[:3] if side else seats
    players = game.get('players', [])
    observed = [dict(seat, status=players[i].get('status') if i < len(players) else None)
                for i, seat in enumerate(ordered)]
    return {'game_id': game.get('id'), 'A': observed[:3], 'B': observed[3:]}


def record_match(mode, our_bot, opponent, rounds, replay_dir, *, benchmark=None, replay_file=None, entries=None, specs=None, team=None, own_slots=(0, 1, 2)):
    # A round contains the engine result, our side index, and the actual seed.
    if not rounds:
        return
    try:
        now = datetime.datetime.now(datetime.timezone.utc)
        cfg = telemetry_config(KIT / 'clock_config.json')
        phase = elapsed = label = None
        if cfg.get('enabled') is True and cfg.get('match_start'):
            try:
                from clock import phase_elapsed
                phase, elapsed, label = phase_elapsed(now, cfg)
            except (ImportError, ValueError, OSError, TypeError, OverflowError, ZeroDivisionError):
                pass
        player_id = telemetry_player_id()
        attribution = participation(entries, specs, player_id, team, own_slots) if entries is not None else {}
        seats = attribution.get('programs', [])
        round_seats = [observed_seats(game, side, seats) for game, side, _ in rounds] if seats else []
        if round_seats:
            started = [[seat for seat in result['AB'[side]] if seat['status'] not in (None, 'start_fail')]
                       for result, (_, side, _) in zip(round_seats, rounds, strict=True)]
            attribution['has_player_self'] = all(
                any(seat['source'] == 'player_self' for seat in lineup) for lineup in started)
            if attribution['source'] == 'team_mixed':
                attribution['has_team_lineup'] = all(len(lineup) == 3 for lineup in started)
        own = sum(game['score'][side] for game, side, _ in rounds)
        opp = sum(game['score'][1 - side] for game, side, _ in rounds)
        team_rows = [game['team_stats'][side] for game, side, _ in rounds if game.get('team_stats')]
        record = {
            'ts': now.isoformat(), 'phase': phase, 'elapsed_sec': elapsed, 'elapsed_label': label,
            'player_id': player_id, **attribution,
            'round_seats': round_seats, 'mode': mode, 'our_bot': our_bot, 'opponent': opponent,
            'side_order': ''.join('AB'[side] for _, side, _ in rounds),
            'seed_list': [seed for _, _, seed in rounds], 'n_games': len(rounds),
            'our_score': own, 'opp_score': opp, 'win': own > opp,
            **{key: sum(row[key] for row in team_rows) if len(team_rows) == len(rounds) else None
               for key in TEAM_STAT_FIELDS},
            'replay_dir': replay_dir.relative_to(KIT).as_posix() if replay_dir else None,
            'replay_file': replay_file, 'sparring_bot': benchmark,
            'replay_files': [replay_file] if replay_file else
                            [f"g{game['id']}.txt" for game, _, _ in rounds] if replay_dir else [],
        }
        directory = KIT / (os.environ.get('HEXARENA_TELEMETRY_DIR') or '.telemetry')
        directory.mkdir(parents=True, exist_ok=True)
        line = (json.dumps(record, ensure_ascii=False) + '\n').encode('utf-8')
        append_history(directory / 'match_history.jsonl', line)
    except (OSError, ValueError, TypeError, KeyError, IndexError, OverflowError):
        # Telemetry is best effort and must never alter the match CLI result.
        pass


def arena_exe():
    arena_src = KIT / 'arena.cpp'
    if ARENA.is_file():
        if not arena_src.is_file():
            return ARENA
        sources = [p for p in [arena_src, KIT / 'hexarena.hpp', *KIT.glob('*.inc')] if p.is_file()]
        if ARENA.stat().st_mtime_ns >= max(p.stat().st_mtime_ns for p in sources):
            return ARENA
    if not arena_src.is_file():
        raise build.BuildError('找不到 arena.exe。' + BUILD_HINT)
    cxx = build.find_compiler()
    if not cxx:
        raise build.BuildError('没有 arena.exe，也没有找到 g++。' + BUILD_HINT)
    env = dict(os.environ)
    env['PATH'] = str(Path(cxx).resolve().parent) + os.pathsep + env.get('PATH', '')
    r = subprocess.run([cxx, '-std=c++17', '-O2', '-static', '-municode', 'arena.cpp', '-o', 'arena.exe'],
                       cwd=KIT, capture_output=True, text=True, encoding='utf-8', errors='replace', env=env)
    if r.returncode:
        raise build.BuildError('编译 arena.cpp 失败：\n' + r.stderr[-3000:])
    return ARENA


def default_baseline_spec(mode):
    if mode == 'crown' and (KIT / 'bots' / 'crown' / 'baseline_basic.exe').is_file():
        return 'crown/baseline_basic'
    if mode == 'payload' and (KIT / 'bots' / 'payload' / 'baseline_stock.exe').is_file():
        return 'payload/baseline_stock'
    if mode == 'classic' and BUILTIN['baseline'].is_file():
        return 'baseline'
    return 'v3_baseline'


def resolve(spec):
    low = spec.lower()
    # Explicit mode prefix avoids collisions with classic and identically named teams.
    group, sep, stem = low.partition('/')
    if sep and group in ('payload', 'crown') and stem.replace('_', '').isalnum():
        source = KIT / 'bots' / group / (stem + '.cpp')
        binary = source.with_suffix('.exe')
        if binary.is_file():
            return stem, binary
        if source.is_file():
            return stem, build.compile_cpp(source)
    if low in BUILTIN:
        exe = BUILTIN[low]
        if not exe.is_file() and low == 'baseline' and BUILTIN['v3_baseline'].is_file():
            exe = BUILTIN['v3_baseline']
        if not exe.is_file():
            raise build.BuildError(f'找不到参考 bot {low}：{exe}\n' + BUILD_HINT)
        return low, exe
    if low == 'template':
        return 'template', build.compile_cpp(KIT / 'template.cpp')
    p = Path(spec)
    if not p.is_file():
        raise build.BuildError(f'找不到：{spec}')
    name = p.stem if p.stem not in ('bot', 'player', 'main') else f'{p.parent.name}-{p.stem}'
    name = name.replace(' ', '_') or 'bot'
    if p.suffix.lower() in ('.cpp', '.cc', '.cxx'):
        return name, build.compile_cpp(p)
    return name, p.resolve()


def limit_args(a):
    mode = getattr(a, 'mode', 'classic') or 'classic'
    args = ['--mode', mode, '--step-ms', str(a.step_ms), '--sandbox', getattr(a, 'sandbox', 'none')]
    if getattr(a, 'legacy_proto', False):
        args += ['--legacy-proto']
    if getattr(a, 'steps', None):
        args += ['--steps', str(a.steps)]
    if mode == 'payload':
        args += ['--variant', str(getattr(a, 'variant', 14)), '--mirror', str(getattr(a, 'mirror', 0))]
    elif mode == 'crown':
        args += ['--gate', str(getattr(a, 'gate', 1))]
    map_name = getattr(a, 'map', None)
    if map_name is None and mode == 'crown':
        default_crown = KIT / 'maps' / 'lake-v3b.map'
        if default_crown.is_file():
            map_name = str(default_crown)
    elif map_name is None and mode == 'payload':
        default_payload = KIT / 'maps' / 'payload-v3.json'
        if default_payload.is_file():
            map_name = str(default_payload)
    if map_name is not None:
        args += ['--map', map_name]
    return args


def with_sandbox(extra):
    return list(extra) if '--sandbox' in extra else [*extra, '--sandbox', 'none']


def show_game(g):
    mode = g.get('mode', 'classic')
    if mode == 'crown':
        sc = g['score']
        cr = g.get('crown', {})
        hold = cr.get('hold', [0, 0, 0])
        ranks = cr.get('ranks', [1, 1, 1])
        print(f"皇冠比分  A {sc[0]} : B {sc[1]} : C {sc[2]}  | 持冠 {hold[0]/20:.1f}s / {hold[1]/20:.1f}s / {hold[2]/20:.1f}s  | 排名 {ranks}  （{g['steps']} 刻，digest {g['digest']}）")
    elif mode == 'payload' and 'payload' in g:
        pld = g['payload']
        if pld.get('two_half'):
            best = pld.get('best', [0, 0])
            fin = pld.get('finish_tick', [-1, -1])
            ds = pld.get('def_score', g['score'])
            win_txt = {0: '蓝方A胜', 1: '红方B胜', -1: '平局'}.get(pld.get('winner', -1), '平局')
            print(f"攻防两半场  峰值进度 A {best[0]}/1600 (fin={fin[0]}) vs B {best[1]}/1600 (fin={fin[1]})  | 防守击杀分 {ds[0]}:{ds[1]}  | 结果 {win_txt}  （{g['steps']} 刻）")
        else:
            print(f"攻防单半场  峰值进度 {pld.get('best', 0)}/1600 (fin={pld.get('finish_tick', -1)})  | 防守击杀分 {g['score'][1]}  （{g['steps']} 刻）")
    else:
        print(f"比分  A {g['score'][0]} : {g['score'][1]} B    （{g['steps']} 刻，digest {g['digest']}）")
    for p, pl in enumerate(g['players']):
        tag = f"{'ABC'[p // 2]}{p % 2 + 1}" if mode == 'crown' else f"{'AB'[p // 3]}{p % 3 + 1}"
        first_ms = pl.get('first_ms', 0.0)
        line = (f"  {tag} {pl['name']:<18s} K/D {pl['kills']:2d}/{pl['deaths']:2d}  伤害 {pl['dmg_dealt'] / 100:6.1f}  "
                f"CPU 平均 {pl['avg_ms']:.3f} ms  最大 {pl['max_ms']:.3f} ms  首步 {first_ms:.1f} ms")
        bad = []
        if pl['timeouts']:
            bad.append(f"超时 {pl['timeouts']} 次")
        if pl['invalid']:
            bad.append(f"非法输出 {pl['invalid']} 次")
        if pl['status'] != 'ok':
            bad.append(f"异常 {pl['status']}（第 {pl.get('dead_step', -1)} 刻）")
        if bad:
            line += '  ！' + '，'.join(bad)
        print(line)


def replay_complete(path):
    try:
        with open(path, 'rb') as f:
            f.seek(0, os.SEEK_END)
            n = f.tell()
            f.seek(max(0, n - 4096))
            tail = f.read().decode('utf-8', errors='replace').rstrip().splitlines()
    except OSError:
        return False
    return bool(tail) and tail[-1].startswith('END ')


class ArenaError(Exception):
    def __init__(self, msg, partial=None):
        super().__init__(msg)
        self.partial = partial or []


def run_batch(entries, games, workers, extra, replay_dir=None, stderr_dir=None, series_tasks=None):
    lines = [f'BOT {i} {n} {p}' for i, (n, p) in enumerate(entries)]
    lines += [f'GAME {gid} {seed} ' + ' '.join(str(x) for x in seats) for gid, seed, seats in games]
    expected_ids = [g[0] for g in games]
    for start_gid, seeds_list, a_seats, b_seats, swap_sides in (series_tasks or []):
        sw = 1 if swap_sides else 0
        seats_str = ' '.join(str(x) for x in [*a_seats, *b_seats])
        seeds_str = ' '.join(str(x) for x in seeds_list)
        lines.append(f'SERIES {start_gid} {len(seeds_list)} {sw} {seats_str} {seeds_str}')
        expected_ids.extend(range(start_gid, start_gid + len(seeds_list)))
    cmd = [str(arena_exe()), 'batch', '--workers', str(workers), *with_sandbox(extra)]
    if replay_dir:
        cmd += ['--replay-dir', str(replay_dir)]
    if stderr_dir:
        cmd += ['--stderr-dir', str(stderr_dir)]
    r = subprocess.run(cmd, input='\n'.join(lines) + '\n', capture_output=True, text=True, encoding='utf-8', errors='replace')
    out = []
    for ln in r.stdout.splitlines():
        if ln.startswith('{'):
            out.append(json.loads(ln))
        elif ln.strip():
            print(ln)
    if r.returncode:
        raise ArenaError(f'arena 出错（退出码 {r.returncode}）：{r.stderr[-2000:]}', out)
    if replay_dir:
        broken = [gid for gid in expected_ids if not replay_complete(Path(replay_dir) / f'g{gid}.txt')]
        if broken:
            raise ArenaError(f'回放没写完整：{broken}', out)
    return out


def cmd_play(a):
    mode = getattr(a, 'mode', 'classic') or 'classic'
    if mode == 'payload' and len(a.players) in (5, 6):
        pass
    elif len(a.players) != 6:
        print('play 需要 6 个参赛者（Payload 单半场可传 5 个）：A1 A2 A3 B1 B2 B3（皇冠为 A1 A2 B1 B2 C1 C2）')
        return 2
    rs = [resolve(s) for s in a.players]
    REPLAYS.mkdir(exist_ok=True)
    stamp = datetime.datetime.now().strftime('%m%d-%H%M%S')
    opp_idx = min(3, len(rs) - 1)
    stem = f"{stamp}-{os.getpid()}_{mode}_{rs[0][0]}_vs_{rs[opp_idx][0]}_s{a.seed}"
    rep = REPLAYS / f'{stem}.txt'
    js = REPLAYS / f'{stem}.json'
    cmd = [str(arena_exe()), 'play', *[str(r[1]) for r in rs], '--seed', str(a.seed),
           '--names', ','.join(r[0] for r in rs), '--replay', str(rep), '--json', str(js), *limit_args(a)]
    if not a.no_stderr:
        cmd += ['--stderr-dir', str(REPLAYS / f'{stem}_stderr')]
    r = subprocess.run(cmd, capture_output=True, text=True, encoding='utf-8', errors='replace')
    if r.returncode or not js.is_file():
        print(f'arena 出错（退出码 {r.returncode}）：', r.stdout, r.stderr)
        return 1
    g = json.loads(js.read_text(encoding='utf-8', errors='replace'))
    if not replay_complete(rep):
        print(f'回放没写完整：{rep}')
        return 1
    show_game(g)
    print(f'回放：{rep}')
    print(f'文本复盘：python replay.py info "{rep}"')
    if mode == 'classic' and len(rs) == 6:
        side = 0
        player_id = telemetry_player_id()
        if (not participation(rs, a.players, player_id)['has_player_self']
                and participation(rs[3:] + rs[:3], a.players[3:] + a.players[:3], player_id)['has_player_self']):
            side = 1
        offset = side * 3
        own = rs[offset:offset + 3]
        opp = rs[3 - offset:6 - offset]
        specs = a.players[offset:offset + 3] + a.players[3 - offset:6 - offset]
        record_match('single', ','.join(r[0] for r in own), ','.join(r[0] for r in opp),
                     [(g, side, a.seed)], REPLAYS, benchmark=sparring_bot(specs[3:]), replay_file=rep.name,
                     entries=own + opp, specs=specs)
    return 0


def _run_multi_mode(a):
    """Unified S2 runner for payload (continuous 2-half by default) and crown (single games, or 3-edge cyclic rotation + continuous BP with --series)."""
    from concurrent.futures import ThreadPoolExecutor

    mode = a.mode
    me = resolve(a.me)
    mates = [spec.strip() for spec in (a.mates or '').split(',') if spec.strip()]
    no_replay = getattr(a, 'no_replay', False)
    rdir = None
    sdir = None
    if not no_replay:
        stamp = datetime.datetime.now().strftime('%m%d-%H%M%S')
        rdir = REPLAYS / f'run-{mode}-{stamp}-{os.getpid()}'
        rdir.mkdir(parents=True, exist_ok=True)
        if not a.no_stderr:
            sdir = rdir / 'stderr'

    if mode == 'crown':
        if len(mates) > 1:
            raise build.BuildError('Crown 模式每队 2 人，--mates 最多指定 1 个队友程序')
        if a.my_seat not in (0, 1):
            raise build.BuildError('Crown 模式每队 2 人，--my-seat 须为 0 或 1')
        mate_spec = mates[0] if mates else a.me
        mate_entry = resolve(mate_spec) if mate_spec != a.me else me
        own = [me, mate_entry] if a.my_seat == 0 else [mate_entry, me]
        default_opp = default_baseline_spec('crown')
        opp_b_specs = [s.strip() for s in (a.opp or default_opp).split(',') if s.strip()]
        opp_c_specs = [s.strip() for s in (getattr(a, 'opp2', None) or a.opp or default_opp).split(',') if s.strip()]
        team_b = [resolve(s) for s in (opp_b_specs * 2)[:2]]
        team_c = [resolve(s) for s in (opp_c_specs * 2)[:2]]
        entries = [*own, *team_b, *team_c]

        if a.series:
            # 皇冠 --series：三边循环轮换 + 局间连续 BP（沿用上一局最终配装作为基底，每队每局至多换 1 人）
            if a.seeds is not None:
                seeds_seq = [a.seed_base + k for k in range(max(1, a.seeds)) for _ in range(3)]
            else:
                n_rounds = max(3, a.games) if a.games == 5 else max(1, a.games)
                seeds_seq = [a.seed_base + k for k in range(n_rounds)]
            print(f"Crown 三边循环系列赛（连续 BP）  我方：{' + '.join(x[0] for x in own)} | B 队：{' + '.join(x[0] for x in team_b)} | C 队：{' + '.join(x[0] for x in team_c)}  共 {len(seeds_seq)} 小局")
            res = run_batch(entries, [], 1, limit_args(a), rdir, sdir,
                            series_tasks=[(0, seeds_seq, [0, 1, 2], [3, 4, 5], True)])
            results = [(g['id'], g['seed'], g['id'] % 3, g) for g in sorted(res, key=lambda x: x['id'])]
        else:
            # 皇冠非 series：独立单局（每局重新 BP，不强制三边循环）
            count = max(1, a.seeds) if a.seeds is not None else max(1, a.games)
            tasks = [(k, a.seed_base + k, 0, entries) for k in range(count)]
            print(f"Crown 独立单局  我方：{' + '.join(x[0] for x in own)} | B 队：{' + '.join(x[0] for x in team_b)} | C 队：{' + '.join(x[0] for x in team_c)}  共 {len(tasks)} 局")
            base_args = limit_args(a)
            workers = max(1, a.workers if a.workers > 0 else min(len(tasks), MAX_WORKERS if LIMITED_MODE else max(1, (os.cpu_count() or 2) // 2)))
            def run_one_crown(task):
                gid, seed, pos, lineup = task
                cmd = [str(arena_exe()), 'play', *[str(x[1]) for x in lineup],
                       '--seed', str(seed), '--names', ','.join(x[0] for x in lineup), *base_args]
                if rdir:
                    cmd += ['--replay', str(rdir / f'g{gid}.txt')]
                r = subprocess.run(cmd, capture_output=True, text=True, encoding='utf-8', errors='replace')
                g = next((json.loads(ln) for ln in r.stdout.splitlines() if ln.startswith('{')), None)
                if r.returncode or not g:
                    raise ArenaError(f'g{gid} 出错（退出码 {r.returncode}）：{r.stderr[-1500:]}')
                return gid, seed, pos, g
            with ThreadPoolExecutor(max_workers=workers) as ex:
                results = list(ex.map(run_one_crown, tasks))

        rank_cnt = [0, 0, 0]
        my_sc_tot = 0
        my_hold_tot = 0
        faults = 0
        for gid, seed, edge, g in sorted(results, key=lambda x: x[0]):
            sc = g['score']
            cr = g.get('crown', {})
            ranks = cr.get('ranks', [1, 1, 1])
            hold = cr.get('hold', [0, 0, 0])
            rk = ranks[edge]
            rank_cnt[min(2, max(0, rk - 1))] += 1
            my_sc_tot += sc[edge]
            my_hold_tot += hold[edge]
            for s in (edge * 2, edge * 2 + 1):
                pl = g['players'][s]
                if pl['timeouts'] or pl['invalid'] or pl['status'] != 'ok':
                    faults += 1
            edge_lbl = ('A/西北', 'B/东北', 'C/正南')[edge]
            rtag = f" R{g.get('round_idx', gid)}" if a.series else ""
            print(f"  g{gid:<3d}{rtag} 种子 {seed:<4d} 我方[{edge_lbl}]  得分 {sc[edge]:3d} (全场 {sc[0]}:{sc[1]}:{sc[2]})  持冠 {hold[edge]/20:4.1f}s  第 {rk} 名")
        n = max(1, len(results))
        print(f"合计 {len(results)} 局：第1/第2/第3名 = {rank_cnt[0]}/{rank_cnt[1]}/{rank_cnt[2]}  场均得分 {my_sc_tot/n:.1f}  场均持冠 {my_hold_tot/(20*n):.1f}s  故障 {faults}")
        print(f"回放目录：{rdir}" if rdir else "已启用 --no-replay：本次未保存回放文件")
        return 0

    # Payload 攻防：支持独立单局或 --series（2 局红蓝换边连续 BP 系列赛，与正式赛制一致）
    own, _ = mixed_lineup(a, me)
    opps = [s.strip() for s in (a.opp or default_baseline_spec('payload')).split(',') if s.strip()]
    opp_team = [resolve(s) for s in (opps * 3)[:3]]
    base_args = limit_args(a)

    if a.series:
        entries = [*own, *opp_team]
        series_tasks = []
        meta_side = {}
        gid = 0
        if a.seeds is not None:
            n_series = max(1, a.seeds)
            for s_idx in range(n_series):
                sd0 = a.seed_base + s_idx * 10
                seeds_seq = [sd0, sd0 + 1]
                series_tasks.append((gid, seeds_seq, [0, 1, 2], [3, 4, 5], True))
                meta_side[gid] = (sd0, 0, 0)
                meta_side[gid + 1] = (sd0 + 1, 1, 1)
                gid += 2
        else:
            n_games = max(2, a.games)
            seeds_seq = [a.seed_base + k for k in range(n_games)]
            series_tasks.append((0, seeds_seq, [0, 1, 2], [3, 4, 5], True))
            for k, sd in enumerate(seeds_seq):
                meta_side[k] = (sd, k % 2, k)
            gid = n_games
        workers = max(1, a.workers if a.workers > 0 else min(len(series_tasks), MAX_WORKERS if LIMITED_MODE else max(1, (os.cpu_count() or 2) // 2)))
        print(f"Payload 红蓝换边系列赛（连续 BP）  我方：{' + '.join(x[0] for x in own)} | 对手：{' + '.join(x[0] for x in opp_team)}  共 {gid} 局")
        res = run_batch(entries, [], workers, base_args, rdir, sdir, series_tasks=series_tasks)
        results = [(g['id'], meta_side[g['id']][0], meta_side[g['id']][1], g) for g in sorted(res, key=lambda x: x['id'])]
    else:
        tasks = []
        count = max(1, a.seeds) if a.seeds is not None else max(1, a.games)
        for k in range(count):
            seed = a.seed_base + k
            lineup = [*own, *opp_team]
            tasks.append((k, seed, 0, lineup))
        print(f"Payload 连续上下半场对战  我方：{' + '.join(x[0] for x in own)} | 对手：{' + '.join(x[0] for x in opp_team)}  共 {len(tasks)} 场")
        workers = max(1, a.workers if a.workers > 0 else min(len(tasks), MAX_WORKERS if LIMITED_MODE else max(1, (os.cpu_count() or 2) // 2)))

        def run_one_payload(task):
            gid, seed, pos, lineup = task
            cmd = [str(arena_exe()), 'play', *[str(x[1]) for x in lineup],
                   '--seed', str(seed), '--names', ','.join(x[0] for x in lineup), *base_args]
            if rdir:
                cmd += ['--replay', str(rdir / f'g{gid}.txt')]
            r = subprocess.run(cmd, capture_output=True, text=True, encoding='utf-8', errors='replace')
            g = next((json.loads(ln) for ln in r.stdout.splitlines() if ln.startswith('{')), None)
            if r.returncode or not g:
                raise ArenaError(f'g{gid} 出错（退出码 {r.returncode}）：{r.stderr[-1500:]}')
            return gid, seed, pos, g

        with ThreadPoolExecutor(max_workers=workers) as ex:
            results = list(ex.map(run_one_payload, tasks))

    w = d = l = faults = 0
    my_best_tot = op_best_tot = 0
    for gid, seed, side, g in sorted(results, key=lambda x: x[0]):
        pld = g.get('payload', {})
        best = pld.get('best', [0, 0])
        fin = pld.get('finish_tick', [-1, -1])
        ds = pld.get('def_score', g['score'])
        winner = pld.get('winner', -1)
        for key in ('half1', 'half2'):
            half = pld.get(key, {})
            if half.get('turret_faults'):
                print(f"  g{gid} {key} 炮塔故障 {half['turret_faults']} 次，已回退默认瞄准")
        my_b, op_b = (best[0], best[1]) if side == 0 else (best[1], best[0])
        my_f, op_f = (fin[0], fin[1]) if side == 0 else (fin[1], fin[0])
        my_d, op_d = (ds[0], ds[1]) if side == 0 else (ds[1], ds[0])
        my_best_tot += my_b
        op_best_tot += op_b
        if winner == -1:
            d += 1; res_txt = '平'
        elif winner == side:
            w += 1; res_txt = '胜'
        else:
            l += 1; res_txt = '负'
        for s in ((0, 1, 2) if side == 0 else (3, 4, 5)):
            pl = g['players'][s]
            if pl['timeouts'] or pl['invalid'] or pl['status'] != 'ok':
                faults += 1
        print(f"  g{gid:<3d} 种子 {seed:<4d} 峰值进度 {my_b}:{op_b} (fin {my_f}:{op_f})  防守分 {my_d}:{op_d}  {res_txt}")
    n = max(1, len(results))
    print(f"合计 {len(results)} 场：胜平负 {w}/{d}/{l}  场均峰值进度 {my_best_tot/n:.1f} : {op_best_tot/n:.1f}  故障 {faults}")
    print(f"回放目录：{rdir}" if rdir else "已启用 --no-replay：本次未保存回放文件")
    return 0


def cmd_run(a):
    if getattr(a, 'mode', 'classic') in ('payload', 'crown'):
        return _run_multi_mode(a)
    me = resolve(a.me)
    own, own_specs = mixed_lineup(a, me)
    opps = [spec.strip() for spec in a.opp.split(',') if spec.strip()]
    if not 1 <= len(opps) <= 3:
        raise build.BuildError('--opp 须指定一至三个对手席位程序')
    opponent_specs = (opps * 3)[:3]
    opponents = [resolve(spec) for spec in opponent_specs]
    entries = [*own, *opponents]
    telemetry = {'entries': entries, 'specs': [*own_specs, *opponent_specs], 'team': getattr(a, 'team', None),
                 'own_slots': tuple(i for i, spec in enumerate(own_specs) if spec == a.me)}
    games = []
    meta = {}
    gid = 0
    if a.seeds is not None:
        seeds_n = max(1, a.seeds)
        if LIMITED_MODE and seeds_n * 2 > MAX_RUN_GAMES:
            seeds_n = MAX_RUN_GAMES // 2
            print(f'[提示] 工作区自测单次最多 {MAX_RUN_GAMES} 场，已将 --seeds 截断为 {seeds_n}（换边共 {seeds_n * 2} 场）。')
        for k in range(seeds_n):
            seed = a.seed_base + k
            for side in (0, 1):
                seats = [0, 1, 2, 3, 4, 5] if side == 0 else [3, 4, 5, 0, 1, 2]
                games.append((gid, seed, seats))
                meta[gid] = (side, seed)
                gid += 1
    else:
        games_n = max(1, a.games)
        if LIMITED_MODE and games_n > MAX_RUN_GAMES:
            games_n = MAX_RUN_GAMES
            print(f'[提示] 工作区自测单次最多 {MAX_RUN_GAMES} 场，已将 --games 截断为 {games_n}。')
        for k in range(games_n):
            seed = a.seed_base + k
            side = k % 2
            seats = [0, 1, 2, 3, 4, 5] if side == 0 else [3, 4, 5, 0, 1, 2]
            games.append((gid, seed, seats))
            meta[gid] = (side, seed)
            gid += 1
    no_replay = getattr(a, 'no_replay', False)
    rdir = None
    sdir = None
    if not no_replay:
        stamp = datetime.datetime.now().strftime('%m%d-%H%M%S')
        rdir = REPLAYS / f'run-{stamp}-{os.getpid()}'
        rdir.mkdir(parents=True, exist_ok=True)
        if not a.no_stderr:
            sdir = rdir / 'stderr'
    if a.series:
        seeds_seq = [meta[i][1] for i in range(len(games))]
        workers = 1
        print(f"我方：{' + '.join(entry[0] for entry in own)}   对手：{' + '.join(entry[0] for entry in opponents)}   系列赛 {len(seeds_seq)} 小局顺序连打（含局间历史）")
        res = run_batch(entries, [], workers, limit_args(a), rdir, sdir,
                        series_tasks=[(0, seeds_seq, [0, 1, 2], [3, 4, 5], True)])
    else:
        def_workers = min(len(games), MAX_WORKERS if LIMITED_MODE else max(1, (os.cpu_count() or 2) // 2))
        workers = a.workers if a.workers > 0 else max(1, def_workers)
        if LIMITED_MODE and workers > MAX_WORKERS:
            print(f'[提示] 工作区自测并行数上限为 {MAX_WORKERS}，已将 --workers {workers} 调整为 {MAX_WORKERS}。')
            workers = MAX_WORKERS
        print(f"我方：{' + '.join(entry[0] for entry in own)}   对手：{' + '.join(entry[0] for entry in opponents)}   {len(games)} 局，并行 {workers}")
        res = run_batch(entries, games, workers, limit_args(a), rdir, sdir)
    w = d = l = 0
    my_tot = op_tot = 0
    rounds = []
    bench_name = sparring_bot(opps)
    opp_name = bench_name or ','.join(entry[0] for entry in opponents)
    for g in sorted(res, key=lambda x: x['id']):
        side, seed = meta[g['id']]
        my, op = (g['score'][0], g['score'][1]) if side == 0 else (g['score'][1], g['score'][0])
        w += my > op
        d += my == op
        l += my < op
        my_tot += my
        op_tot += op
        rtag = f" R{g['round_idx']}" if a.series and 'round_idx' in g else ""
        print(f"  g{g['id']:<3d}{rtag} 种子 {seed:<4d} 我方{'A' if side == 0 else 'B'}队  {my}:{op}  {'胜' if my > op else '平' if my == op else '负'}")
        rounds.append((g, side, seed))
    n = len(res)
    print(f"合计 {n} 局：胜平负 {w}/{d}/{l}  总分 {my_tot}:{op_tot}")
    print(f"回放目录：{rdir}" if rdir else "已启用 --no-replay：本次未保存回放文件")
    if a.series:
        record_match('series', me[0], opp_name, rounds, rdir, benchmark=bench_name,
                     replay_file='series_0.json' if rdir else None, **telemetry)
    else:
        for game, side, seed in rounds:
            record_match('single', me[0], opp_name, [(game, side, seed)], rdir, benchmark=bench_name,
                         replay_file=f"g{game['id']}.txt" if rdir else None, **telemetry)
    return 0


def parse_seed_list(value):
    try:
        seeds = [int(s) for s in value.split(',')]
        if all(0 <= seed < 2**64 for seed in seeds):
            return seeds
    except ValueError:
        pass
    raise argparse.ArgumentTypeError('种子列表须为以逗号分隔的 64 位无符号整数')


def bench_team_stats(game, manifest_round, replay_dir):
    if manifest_round is not None and 'team_stats' in manifest_round:
        return manifest_round['team_stats']
    if replay_dir:
        rows = {}
        with (replay_dir / f"g{game['id']}.txt").open(encoding='utf-8') as replay:
            for line in replay:
                if line.startswith('TEAM_STAT '):
                    _, team, *values = line.split()
                    rows[int(team)] = dict(zip(TEAM_STAT_FIELDS, map(int, values)))
        if 0 in rows and 1 in rows:
            return [rows[0], rows[1]]
    return game.get('team_stats')


def format_team_stats(values):
    return ' / '.join(str(values[key]) for key in TEAM_STAT_FIELDS)


def _default_bench_opps(mode):
    if mode == 'payload':
        return ('payload/rookie_follow,payload/baseline_stock,payload/mid_balanced,payload/mid_energy,'
                'payload/strong_balanced,payload/strong_melee,payload/strong_ranged,payload/strong_sniper')
    if mode == 'crown':
        return ('crown/rookie_follow,crown/baseline_basic,crown/mid_melee,crown/mid_mixed,'
                'crown/strong_control,crown/strong_energy,crown/strong_melee,crown/strong_sniper')
    return 'rookie,baseline,mid_balanced,mid_extreme_top,strong_balanced,strong_melee,strong_ranged,strong_sniper'


def _bench_multi_mode(a):
    mode = a.mode
    me = resolve(a.me)
    opps_raw = a.opps or _default_bench_opps(mode)
    opp_specs = [s.strip() for s in opps_raw.split(',') if s.strip()]
    if not opp_specs:
        print('请用 --opps 指定至少一个陪练/程序')
        return 2
    if LIMITED_MODE and len(opp_specs) > MAX_BENCH_OPPS:
        print(f'[提示] bench 最多支持 {MAX_BENCH_OPPS} 个对手，已截断前 {MAX_BENCH_OPPS} 个。')
        opp_specs = opp_specs[:MAX_BENCH_OPPS]
    opp_entries = [resolve(sp) for sp in opp_specs]

    no_replay = getattr(a, 'no_replay', False)
    rdir = None
    sdir = None
    if not no_replay:
        stamp = datetime.datetime.now().strftime('%m%d-%H%M%S')
        rdir = REPLAYS / f'bench-{mode}-{stamp}-{os.getpid()}'
        rdir.mkdir(parents=True, exist_ok=True)
        if not a.no_stderr:
            sdir = rdir / 'stderr'

    if mode == 'payload':
        own_entries, _ = mixed_lineup(a, me)
        entries = [*own_entries, *opp_entries]
        games_per_opp = (len(a.seed_list) if a.seed_list else
                         max(2, a.seeds * 2) if a.seeds is not None else max(1, a.games))
        if LIMITED_MODE and games_per_opp > MAX_BENCH_GAMES:
            print(f'[提示] bench 每组上限为 {MAX_BENCH_GAMES} 局，已截断。')
            games_per_opp = MAX_BENCH_GAMES
        seeds = a.seed_list if a.seed_list else [a.seed_base + k for k in range(games_per_opp)]
        series_tasks, games, meta = [], [], {}
        gid = 0
        for oi, (oname, _) in enumerate(opp_entries):
            o_idx = 3 + oi
            if a.series:
                series_tasks.append((gid, seeds, [0, 1, 2], [o_idx, o_idx, o_idx], True))
                for k, sd in enumerate(seeds):
                    meta[gid + k] = (oi, oname, k % 2, sd)
                gid += len(seeds)
            else:
                for k, sd in enumerate(seeds):
                    side = k % 2 if a.side_order == 'ab' else (1 - k % 2 if a.side_order == 'ba' else 0)
                    lineup = [0, 1, 2, o_idx, o_idx, o_idx] if side == 0 else [o_idx, o_idx, o_idx, 0, 1, 2]
                    games.append((gid, sd, lineup))
                    meta[gid] = (oi, oname, side, sd)
                    gid += 1
        def_w = min(len(series_tasks) or len(games), MAX_WORKERS if LIMITED_MODE else max(1, (os.cpu_count() or 2) // 2))
        workers = a.workers if a.workers > 0 else max(1, def_w)
        if LIMITED_MODE and workers > MAX_WORKERS:
            workers = MAX_WORKERS
        print(f"Payload 基准测评：{' + '.join(e[0] for e in own_entries)} 对阵 {len(opp_entries)} 组陪练（每组 {len(seeds)} 局，{'红蓝换边系列赛' if a.series else '独立对局'}），并行 {workers}")
        res = run_batch(entries, games, workers, limit_args(a), rdir, sdir, series_tasks=series_tasks)
        stats = [{'name': oname, 'w': 0, 'd': 0, 'l': 0, 'pts': 0, 'my_b': 0, 'op_b': 0, 'faults': 0} for oname, _ in opp_entries]
        for g in sorted(res, key=lambda x: x['id']):
            oi, _, side, _ = meta[g['id']]
            pld = g.get('payload', {})
            best = pld.get('best', [0, 0])
            winner = pld.get('winner', -1)
            st = stats[oi]
            st['my_b'] += best[side]
            st['op_b'] += best[1 - side]
            if winner == -1:
                st['d'] += 1; st['pts'] += 1
            elif winner == side:
                st['w'] += 1; st['pts'] += 3
            else:
                st['l'] += 1
            for s in ((0, 1, 2) if side == 0 else (3, 4, 5)):
                pl = g['players'][s]
                if pl['timeouts'] or pl['invalid'] or pl['status'] != 'ok':
                    st['faults'] += 1
        print(f"\n{'对手':<24s} {'胜/平/负':<10s} {'积分':>5s} {'胜点率':>7s} {'均推进(我:敌)':>15s} {'故障':>5s}")
        tw = td = tl = tpts = tmb = tob = tf = 0
        for st in stats:
            n = max(1, st['w'] + st['d'] + st['l'])
            rate = st['pts'] / (n * 3) * 100.0
            wdl_s = f"{st['w']}/{st['d']}/{st['l']}"
            prog_s = f"{st['my_b']/n:.0f}:{st['op_b']/n:.0f}"
            print(f"{st['name']:<24s} {wdl_s:<10s} {st['pts']:5d} {rate:6.1f}% {prog_s:>15s} {st['faults']:5d}")
            tw += st['w']; td += st['d']; tl += st['l']; tpts += st['pts']; tmb += st['my_b']; tob += st['op_b']; tf += st['faults']
        tn = max(1, tw + td + tl)
        print('-' * 72)
        print(f"{'总计':<24s} {f'{tw}/{td}/{tl}':<10s} {tpts:5d} {tpts/(tn*3)*100:6.1f}% {f'{tmb/tn:.0f}:{tob/tn:.0f}':>15s} {tf:5d}")
        print(f"回放目录：{rdir}" if rdir else "已启用 --no-replay：本次未保存回放文件")
        return 0

    # Crown 基准测评（三边旋转系列赛或独立局）
    mates = [spec.strip() for spec in (a.mates or '').split(',') if spec.strip()]
    if len(mates) > 1:
        raise build.BuildError('Crown 模式每队 2 人，--mates 最多指定 1 个队友程序')
    if a.my_seat not in (0, 1):
        raise build.BuildError('Crown 模式每队 2 人，--my-seat 须为 0 或 1')
    mate_spec = mates[0] if mates else a.me
    mate_entry = resolve(mate_spec) if mate_spec != a.me else me
    own = [me, mate_entry] if a.my_seat == 0 else [mate_entry, me]
    opp2_entry = resolve(a.opp2) if getattr(a, 'opp2', None) else None
    entries = [*own, *opp_entries, *([opp2_entry] if opp2_entry else [])]
    opp2_idx = (2 + len(opp_entries)) if opp2_entry else None

    games_per_opp = (len(a.seed_list) if a.seed_list else
                     max(3, a.seeds * 3) if a.seeds is not None else max(3 if a.series else 1, a.games))
    if LIMITED_MODE and games_per_opp > MAX_BENCH_GAMES:
        games_per_opp = MAX_BENCH_GAMES
    seeds = a.seed_list if a.seed_list else [a.seed_base + k for k in range(games_per_opp)]
    series_tasks, games, meta = [], [], {}
    gid = 0
    for oi, (oname, _) in enumerate(opp_entries):
        o_idx = 2 + oi
        c_idx = opp2_idx if opp2_idx is not None else o_idx
        if a.series:
            series_tasks.append((gid, seeds, [0, 1, o_idx], [o_idx, c_idx, c_idx], True))
            for k, sd in enumerate(seeds):
                meta[gid + k] = (oi, oname, k % 3, sd)
            gid += len(seeds)
        else:
            for k, sd in enumerate(seeds):
                edge = k % 3
                if edge == 0:
                    lineup = [0, 1, o_idx, o_idx, c_idx, c_idx]
                elif edge == 1:
                    lineup = [c_idx, c_idx, 0, 1, o_idx, o_idx]
                else:
                    lineup = [o_idx, o_idx, c_idx, c_idx, 0, 1]
                games.append((gid, sd, lineup))
                meta[gid] = (oi, oname, edge, sd)
                gid += 1
    def_w = min(len(series_tasks) or len(games), MAX_WORKERS if LIMITED_MODE else max(1, (os.cpu_count() or 2) // 2))
    workers = a.workers if a.workers > 0 else max(1, def_w)
    if LIMITED_MODE and workers > MAX_WORKERS:
        workers = MAX_WORKERS
    c_lbl = opp2_entry[0] if opp2_entry else '同对手镜像'
    print(f"Crown 基准测评：{' + '.join(e[0] for e in own)} 对阵 {len(opp_entries)} 组陪练（第3队：{c_lbl}，每组 {len(seeds)} 局），并行 {workers}")
    res = run_batch(entries, games, workers, limit_args(a), rdir, sdir, series_tasks=series_tasks)
    stats = [{'name': oname, 'w': 0, 'd': 0, 'l': 0, 'pts': 0, 'sc': 0, 'hold': 0, 'faults': 0} for oname, _ in opp_entries]
    for g in sorted(res, key=lambda x: x['id']):
        oi, _, edge, _ = meta[g['id']]
        cr = g.get('crown', {})
        winner = cr.get('winner', -1)
        ranks = cr.get('ranks', [1, 1, 1])
        hold = cr.get('hold', [0, 0, 0])
        sc = g.get('score', [0, 0, 0])
        st = stats[oi]
        st['sc'] += sc[edge]
        st['hold'] += hold[edge]
        if winner == edge:
            st['w'] += 1; st['pts'] += 3
        elif winner == -1 and ranks[edge] == 1:
            st['d'] += 1; st['pts'] += 1
        else:
            st['l'] += 1
        for s in (edge * 2, edge * 2 + 1):
            pl = g['players'][s]
            if pl['timeouts'] or pl['invalid'] or pl['status'] != 'ok':
                st['faults'] += 1
    print(f"\n{'对手':<24s} {'胜/平/负':<10s} {'积分':>5s} {'胜点率':>7s} {'场均分':>8s} {'场均持冠':>8s} {'故障':>5s}")
    tw = td = tl = tpts = tsc = thold = tf = 0
    for st in stats:
        n = max(1, st['w'] + st['d'] + st['l'])
        rate = st['pts'] / (n * 3) * 100.0
        wdl_s = f"{st['w']}/{st['d']}/{st['l']}"
        print(f"{st['name']:<24s} {wdl_s:<10s} {st['pts']:5d} {rate:6.1f}% {st['sc']/n:8.1f} {st['hold']/(20*n):7.1f}s {st['faults']:5d}")
        tw += st['w']; td += st['d']; tl += st['l']; tpts += st['pts']; tsc += st['sc']; thold += st['hold']; tf += st['faults']
    tn = max(1, tw + td + tl)
    print('-' * 76)
    print(f"{'总计':<24s} {f'{tw}/{td}/{tl}':<10s} {tpts:5d} {tpts/(tn*3)*100:6.1f}% {tsc/tn:8.1f} {thold/(20*tn):7.1f}s {tf:5d}")
    print(f"回放目录：{rdir}" if rdir else "已启用 --no-replay：本次未保存回放文件")
    return 0


def cmd_bench(a):
    if getattr(a, 'mode', 'classic') in ('payload', 'crown'):
        return _bench_multi_mode(a)
    if not a.opps:
        a.opps = _default_bench_opps('classic')
    if a.series and a.side_order == 'ba':
        print('--series 的首局固定为原边，请使用 --side-order ab 或 a')
        return 2
    me = resolve(a.me)
    own_entries, own_specs = mixed_lineup(a, me)
    opp_specs = [s.strip() for s in a.opps.split(',') if s.strip()]
    if not opp_specs:
        print('请用 --opps 指定至少一个陪练/程序')
        return 2
    if LIMITED_MODE and len(opp_specs) > MAX_BENCH_OPPS:
        print(f'[提示] bench 最多支持 {MAX_BENCH_OPPS} 个对手，已截断前 {MAX_BENCH_OPPS} 个。')
        opp_specs = opp_specs[:MAX_BENCH_OPPS]
    opp_entries = [resolve(sp) for sp in opp_specs]
    entries = [*own_entries, *opp_entries]

    games_per_opp = len(a.seed_list) if a.seed_list else (max(1, a.seeds * 2) if a.seeds is not None else max(1, a.games))
    if LIMITED_MODE and games_per_opp > MAX_BENCH_GAMES:
        if a.seed_list:
            print(f'--seed-list 最多支持 {MAX_BENCH_GAMES} 个种子')
            return 2
        print(f'[提示] bench 每组对局上限为 {MAX_BENCH_GAMES} 场，已将每组场数截断为 {MAX_BENCH_GAMES}。')
        games_per_opp = MAX_BENCH_GAMES

    if a.seed_list:
        seeds = a.seed_list
    else:
        paired = a.seeds is not None or (not a.series and a.side_order != 'a')
        seeds = [a.seed_base + (k // 2 if paired else k) for k in range(games_per_opp)]
    if any(not 0 <= seed < 2**64 for seed in seeds):
        print('种子必须在 0..2^64-1 范围内')
        return 2
    side_pattern = {'ab': (0, 1), 'ba': (1, 0), 'a': (0,)}[a.side_order]
    games = []
    series_tasks = []
    meta = {}
    gid = 0
    for oi, (oname, _op) in enumerate(opp_entries):
        o_idx = 3 + oi
        own_ids, opp_ids = [0, 1, 2], [o_idx] * 3
        if a.series:
            series_tasks.append((gid, seeds, own_ids, opp_ids, a.side_order == 'ab'))
        for k, seed in enumerate(seeds):
            side = side_pattern[k % len(side_pattern)]
            if not a.series:
                games.append((gid, seed, own_ids + opp_ids if side == 0 else opp_ids + own_ids))
            meta[gid] = (oi, oname, side, seed, k + 1)
            gid += 1

    no_replay = getattr(a, 'no_replay', False)
    rdir = None
    sdir = None
    if not no_replay:
        stamp = datetime.datetime.now().strftime('%m%d-%H%M%S')
        rdir = REPLAYS / f'bench-{stamp}-{os.getpid()}'
        rdir.mkdir(parents=True, exist_ok=True)
        if not a.no_stderr:
            sdir = rdir / 'stderr'
    def_workers = min(len(series_tasks) or len(games), MAX_WORKERS if LIMITED_MODE else max(1, (os.cpu_count() or 2) // 2))
    workers = a.workers if a.workers > 0 else max(1, def_workers)
    if LIMITED_MODE and workers > MAX_WORKERS:
        print(f'[提示] 工作区自测并行数上限为 {MAX_WORKERS}，已将 --workers {workers} 调整为 {MAX_WORKERS}。')
        workers = MAX_WORKERS
    print(f"基准测评：{' + '.join(entry[0] for entry in own_entries)}  对阵 {len(opp_entries)} 组陪练（每组 {games_per_opp} 局），共 {len(meta)} 局，并行 {workers}")
    print(f"种子顺序 {','.join(map(str, seeds))} · 我方边序 {a.side_order.upper()} · {'系列赛' if a.series else '独立对局'}")
    res = run_batch(entries, games, workers, limit_args(a), rdir, sdir, series_tasks=series_tasks)
    if sorted(g['id'] for g in res) != sorted(meta):
        raise ArenaError('基准测评结果的对局编号与计划不一致', res)
    manifest_rounds = {}
    if rdir:
        for start_gid, *_ in series_tasks:
            manifest = rdir / f'series_{start_gid}.json'
            if manifest.is_file():
                rounds = json.loads(manifest.read_text(encoding='utf-8'))['rounds']
                manifest_rounds.update((rd['game_id'], rd) for rd in rounds)

    stats = [{'name': oname, 'w': 0, 'd': 0, 'l': 0, 'my': 0, 'op': 0, 'faults': 0} for oname, _ in opp_entries]
    telemetry_rounds = [[] for _ in stats]
    team_totals = [[dict.fromkeys(TEAM_STAT_FIELDS, 0) for _ in range(2)] for _ in stats]
    team_counts = [0] * len(stats)
    print('\n逐局明细（每组均按我方 / 对手归属）')
    print('对手 | 局号 | 种子 | 我方边 | 比分 (我:敌) | 我方 击杀/控区/HP/SP | 对手 击杀/控区/HP/SP | digest')
    for g in sorted(res, key=lambda g: g['id']):
        oi, oname, side, seed, round_no = meta[g['id']]
        rd = manifest_rounds.get(g['id'])
        if g.get('seed', seed) != seed or (rd and (rd['seed'] != seed or rd['sides_swapped'] != bool(side))):
            raise ArenaError(f"第 {g['id']} 局的种子或换边状态与计划不一致", res)
        my, op = (g['score'][0], g['score'][1]) if side == 0 else (g['score'][1], g['score'][0])
        rows = bench_team_stats(g, rd, rdir)
        telemetry_rounds[oi].append((dict(g, team_stats=rows), side, seed))
        detail = ['缺少数据', '缺少数据']
        if rows:
            for tm, row in enumerate((rows[side], rows[1 - side])):
                detail[tm] = format_team_stats(row)
                for key in TEAM_STAT_FIELDS:
                    team_totals[oi][tm][key] += row[key]
            team_counts[oi] += 1
        print(f"{oname} | {round_no} | {seed} | {'AB'[side]} | {my}:{op} | "
              f"{detail[0]} | {detail[1]} | {g['digest']}")
        st = stats[oi]
        st['w'] += my > op
        st['d'] += my == op
        st['l'] += my < op
        st['my'] += my
        st['op'] += op
        my_slots = (0, 1, 2) if side == 0 else (3, 4, 5)
        for p in my_slots:
            pl = g['players'][p]
            if pl['timeouts'] or pl['invalid'] or pl['status'] != 'ok':
                st['faults'] += 1

    print(f"\n{'对手':<22s} {'胜/平/负':<10s} {'得分率':>7s} {'总分(我:敌)':>13s} {'场均净胜':>9s} {'故障':>5s}")
    tot_w = tot_d = tot_l = tot_my = tot_op = tot_f = 0
    for st in stats:
        n = st['w'] + st['d'] + st['l']
        rate = ((st['w'] + 0.5 * st['d']) / max(1, n)) * 100.0
        diff = (st['my'] - st['op']) / max(1, n)
        wdl_s = f"{st['w']}/{st['d']}/{st['l']}"
        sc_s = f"{st['my']}:{st['op']}"
        print(f"{st['name']:<22s} {wdl_s:<10s} {rate:6.1f}% {sc_s:>13s} {diff:+9.1f} {st['faults']:5d}")
        tot_w += st['w']; tot_d += st['d']; tot_l += st['l']
        tot_my += st['my']; tot_op += st['op']; tot_f += st['faults']
    tot_n = max(1, tot_w + tot_d + tot_l)
    tot_rate = ((tot_w + 0.5 * tot_d) / tot_n) * 100.0
    tot_diff = (tot_my - tot_op) / tot_n
    print('-' * 72)
    print(f"{'总计':<22s} {f'{tot_w}/{tot_d}/{tot_l}':<10s} {tot_rate:6.1f}% {f'{tot_my}:{tot_op}':>13s} {tot_diff:+9.1f} {tot_f:5d}")
    print('\n队伍汇总（击杀分 / 控区分 / HP 道具数 / SP 道具数）')
    grand = [dict.fromkeys(TEAM_STAT_FIELDS, 0) for _ in range(2)]
    for (oname, _), pair, count in zip(opp_entries, team_totals, team_counts):
        own, opp = [format_team_stats(row) for row in pair] if count else ['缺少数据'] * 2
        print(f'{oname} | 我方 {own} | 对手 {opp} | 数据 {count}/{games_per_opp} 局')
        for total, row in zip(grand, pair):
            for key in TEAM_STAT_FIELDS:
                total[key] += row[key]
    own, opp = [format_team_stats(row) for row in grand] if sum(team_counts) else ['缺少数据'] * 2
    print(f'总计 | 我方 {own} | 对手 {opp} | 数据 {sum(team_counts)}/{len(meta)} 局')
    print(f"回放目录：{rdir}" if rdir else "已启用 --no-replay：本次未保存回放文件")
    for i, ((oname, _), rounds) in enumerate(zip(opp_entries, telemetry_rounds)):
        record_match('bench', me[0], oname, rounds, rdir, benchmark=sparring_bot([opp_specs[i]]),
                     replay_file=f'series_{series_tasks[i][0]}.json' if a.series and rdir else None,
                     entries=[*own_entries, *([opp_entries[i]] * 3)], specs=[*own_specs, *([opp_specs[i]] * 3)],
                     team=getattr(a, 'team', None), own_slots=tuple(j for j, spec in enumerate(own_specs) if spec == a.me))
    return 0


def cmd_check(a):
    if getattr(a, 'check_all', False):
        tj_path = KIT / 'submission' / 'teams.json'
        if not tj_path.is_file():
            print(f'找不到 {tj_path}，无法执行 --all 检查')
            return 1
        data = telemetry_config(tj_path)
        targets = []
        for mode_key, arena_mode in (('payload', 'payload'), ('crown', 'crown'), ('team_crown', 'crown')):
            cfg = data.get(mode_key)
            if not isinstance(cfg, dict):
                continue
            sub_mode = str(cfg.get('mode') or 'single').lower()
            rels = []
            if mode_key == 'payload' and sub_mode == 'triple' and isinstance(cfg.get('programs'), list):
                rels = [str(x) for x in cfg['programs'][:3]]
            elif mode_key == 'crown' and sub_mode in ('double', 'dual', 'pair', 'split') and isinstance(cfg.get('programs'), list):
                rels = [str(x) for x in cfg['programs'][:2]]
            elif cfg.get('program'):
                rels = [str(cfg['program'])]
            for rel in dict.fromkeys(rels):
                if (KIT / rel).is_file():
                    targets.append((mode_key, arena_mode, rel))
        if not targets:
            print('submission/teams.json 中尚未找到已存在的源码文件（例如 submission/payload.cpp、submission/crown.cpp）')
            return 1
        all_ok = True
        for label, arena_mode, rel in targets:
            print(f'\n=== [{label}] 检查 {rel} (--mode {arena_mode}) ===')
            sub_a = argparse.Namespace(**vars(a))
            sub_a.check_all = False
            sub_a.prog = rel
            sub_a.mode = arena_mode
            if cmd_check(sub_a) != 0:
                all_ok = False
        print('\n全部登记源码检查通过！' if all_ok else '\n存在未通过的源码，请检查上方日志！')
        return 0 if all_ok else 1
    if not a.prog:
        print('请提供待检查的源码路径，或传入 --all 一键检查 submission/teams.json 中的全部提交')
        return 2
    mode = getattr(a, 'mode', 'classic') or 'classic'
    me = resolve(a.prog)
    opp_key = default_baseline_spec(mode)
    try:
        opp_name, opp_exe = resolve(opp_key)
    except build.BuildError as exc:
        print(f"找不到基准程序：{opp_key}（{exc}）")
        return 1
    print(f'编译 / 找到程序：{me[1]}（模式：{mode}，基准对手：{opp_key}）')
    if mode in ('payload', 'crown'):
        REPLAYS.mkdir(exist_ok=True)
        stamp = datetime.datetime.now().strftime('%m%d-%H%M%S')
        rdir = None if getattr(a, 'no_replay', False) else (REPLAYS / f'check-{mode}-{stamp}-{os.getpid()}')
        if rdir:
            rdir.mkdir(parents=True, exist_ok=True)
        if mode == 'payload':
            plans = [
                ('攻防连续上下半场（种子 1）', 1, [me[1], me[1], me[1], opp_exe, opp_exe, opp_exe],
                 [me[0], me[0], me[0], opp_name, opp_name, opp_name], (0, 1, 2)),
            ]
        else:
            plans = [
                ('皇冠 A 队（种子 1）', 1, [me[1], me[1], opp_exe, opp_exe, opp_exe, opp_exe],
                 [me[0], me[0], opp_name, opp_name, opp_name, opp_name], (0, 1)),
                ('皇冠 C 队（种子 2）', 2, [opp_exe, opp_exe, opp_exe, opp_exe, me[1], me[1]],
                 [opp_name, opp_name, opp_name, opp_name, me[0], me[0]], (4, 5)),
            ]
        ok = True
        for idx, (label, seed, bots, names, my_slots) in enumerate(plans):
            cmd = [str(arena_exe()), 'play', *[str(b) for b in bots], '--seed', str(seed),
                   '--names', ','.join(names), *limit_args(a)]
            if rdir:
                cmd += ['--replay', str(rdir / f'g{idx}.txt')]
            r = subprocess.run(cmd, capture_output=True, text=True, encoding='utf-8', errors='replace')
            g = next((json.loads(ln) for ln in r.stdout.splitlines() if ln.startswith('{')), None)
            if r.returncode or not g:
                print(f'{label} 出错（退出码 {r.returncode}）：{r.stderr[-1500:]}')
                return 1
            print(f'{label}：')
            show_game(g)
            for p in my_slots:
                pl = g['players'][p]
                if pl['timeouts'] or pl['invalid'] or pl['status'] != 'ok':
                    ok = False
        print('检查通过：没有超时、非法输出、崩溃。' if ok else '存在故障，见上方详情')
        print(f'回放：{rdir}' if rdir else '已启用 --no-replay：本次未保存回放文件')
        return 0 if ok else 1
    entries = [me, (opp_key, BUILTIN[opp_key])]
    no_replay = getattr(a, 'no_replay', False)
    rdir = None
    sdir = None
    if not no_replay:
        REPLAYS.mkdir(exist_ok=True)
        stamp = datetime.datetime.now().strftime('%m%d-%H%M%S')
        rdir = REPLAYS / f'check-{stamp}-{os.getpid()}'
        sdir = rdir / 'stderr'
    planned = [(0, 1, [0, 0, 0, 1, 1, 1]), (1, 2, [1, 1, 1, 0, 0, 0])]
    res = run_batch(entries, planned, 2, limit_args(a), rdir, sdir)
    ok = True
    for g in sorted(res, key=lambda x: x['id']):
        print(f"第 {g['id'] + 1} 局（你在 {'A' if g['id'] == 0 else 'B'} 队）：")
        show_game(g)
        for p in ((0, 1, 2) if g['id'] == 0 else (3, 4, 5)):
            pl = g['players'][p]
            if pl['timeouts'] or pl['invalid'] or pl['status'] != 'ok':
                ok = False
    print('检查通过：没有超时、非法输出、崩溃。' if ok else '存在故障，见上方详情')
    print(f'回放：{rdir}' if rdir else '已启用 --no-replay：本次未保存回放文件')
    for game in sorted(res, key=lambda g: g['id']):
        gid = game['id']
        if gid in (0, 1):
            record_match('single', me[0], 'baseline', [(game, gid, planned[gid][1])], rdir, benchmark='baseline',
                         replay_file=f'g{gid}.txt' if rdir else None,
                         entries=[me] * 3 + entries[1:] * 3, specs=[a.prog] * 3 + ['baseline'] * 3)
    return 0 if ok else 1


def main():
    if hasattr(sys.stdout, 'reconfigure'):
        try:
            sys.stdout.reconfigure(encoding='utf-8')
        except Exception:
            pass
    ap = argparse.ArgumentParser(description='3v3 AI 竞技场本地对战工具')
    sub = ap.add_subparsers(dest='cmd', required=True)
    p = sub.add_parser('play')
    p.add_argument('players', nargs='+')
    p.add_argument('--seed', type=int, default=1)
    r = sub.add_parser('run')
    r.add_argument('--me', required=True)
    r.add_argument('--mates')
    r.add_argument('--opp', default='baseline')
    r.add_argument('--opp2', default=None, help='Crown 模式第 3 队对手（省略则与 --opp 相同）')
    r.add_argument('--games', type=int, default=5)
    r.add_argument('--seeds', type=int, default=None, help='每个种子打完整换边/三边轮换（Classic 2 局/种子，Payload 1 场两半场/种子，Crown 3 局三边轮换/种子）')
    r.add_argument('--seed-base', type=int, default=1)
    r.add_argument('--workers', type=int, default=0)
    r.add_argument('--series', action='store_true', help='按系列赛顺序连打并传递上一小局历史配装与比分')
    b = sub.add_parser('bench')
    b.add_argument('--me', required=True)
    b.add_argument('--mates')
    b.add_argument('--opps', default=None, help='逗号分隔对手列表（留空则按 --mode 自动选该模式全部 8 个官方陪练）')
    b.add_argument('--opp2', default=None, help='Crown bench 第 3 队对手（留空则与第 2 队相同）')
    count = b.add_mutually_exclusive_group()
    count.add_argument('--games', type=int, default=DEFAULT_BENCH_GAMES, help='每组对手打几局（默认 3，受限工作区上限 5）')
    count.add_argument('--seeds', type=int, default=None, help='每个连续种子打两局，从 --seed-base 开始')
    count.add_argument('--seed-list', type=parse_seed_list, help='逐局指定种子，如 11,11,12,12；每组对手复用同一顺序')
    b.add_argument('--seed-base', type=int, default=1)
    b.add_argument('--side-order', choices=('ab', 'ba', 'a'), default='ab', help='我方边序循环，默认 ab')
    b.add_argument('--series', action='store_true', help='使用系列赛规则，继承上局配装与比分')
    b.add_argument('--workers', type=int, default=0)
    c = sub.add_parser('check')
    c.add_argument('prog', nargs='?', default=None, help='待检查的程序源码或 EXE（使用 --all 时可省略）')
    c.add_argument('--all', dest='check_all', action='store_true', help='按 submission/teams.json 一键检查全部已登记源码')
    for s in (r, b):
        s.add_argument('--my-seat', type=int, choices=(0, 1, 2), default=0, help='--me 所占的我方席位')
        s.add_argument('--team', help='实席联调队名，用于遥测归属')
    for s in (r, b, c):
        s.add_argument('--no-replay', action='store_true', help='跳过写入回放与 stderr 文件以加速测速')
    for s in (p, r, b, c):
        s.add_argument('--mode', choices=['classic', 'payload', 'crown'], default='classic', help='对战模式：classic / payload / crown')
        s.add_argument('--legacy-proto', action='store_true', help='仅 classic 模式有效：使用第一期 HEXARENA3V3 2 旧协议')
        s.add_argument('--variant', type=int, default=14, help='Payload 变体号（默认 14）')
        s.add_argument('--mirror', type=int, choices=[0, 1], default=0, help='Payload 镜像翻转（0/1）')
        s.add_argument('--gate', type=int, choices=[0, 1], default=1, help='Crown 出生门模式（默认 1）')
        s.add_argument('--step-ms', type=float, default=10)
        s.add_argument('--steps', type=int, default=None)
        s.add_argument('--no-stderr', action='store_true')
        s.add_argument('--sandbox', choices=['none', 'appcontainer'], default='none')
        s.add_argument('--map', help='地图名或路径（classic 为 .json，crown 默认 maps/lake-v3b.map）')
    a = ap.parse_args()
    try:
        sys.exit({'play': cmd_play, 'run': cmd_run, 'bench': cmd_bench, 'check': cmd_check}[a.cmd](a))
    except (build.BuildError, ArenaError) as e:
        print(e)
        sys.exit(1)


if __name__ == '__main__':
    main()
