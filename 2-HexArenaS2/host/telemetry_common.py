"""Filesystem and timestamp helpers for host-side replay telemetry."""
import datetime as dt
import errno
import json
import math
import os
import time
from contextlib import contextmanager
from pathlib import Path
from urllib.parse import quote


ROOT = Path(__file__).resolve().parents[1]
DEFAULT_WORKSPACES = ROOT / 'live_workspaces'
DEFAULT_TELEMETRY = ROOT / 'host' / 'telemetry'
SOURCE_SUFFIXES = {'.cpp', '.hpp', '.cc', '.cxx', '.h', '.hxx'}


def read_object(path):
    try:
        value = json.loads(path.read_text(encoding='utf-8-sig'))
    except (OSError, ValueError):
        return {}
    return value if isinstance(value, dict) else {}


def read_jsonl(path):
    try:
        stream = path.open(encoding='utf-8-sig', errors='replace')
    except FileNotFoundError:
        return
    with stream:
        for line in stream:
            try:
                value = json.loads(line)
            except ValueError:
                continue
            if isinstance(value, dict):
                yield value


def is_link(path):
    return path.is_symlink() or (hasattr(path, 'is_junction') and path.is_junction())


def discover_workspaces(root):
    def is_workspace(path):
        return any((path / marker).exists() for marker in (
            'mailbox_config.json', 'clock_config.json', 'submission', '.telemetry', 'match_history.jsonl',
        ))

    candidates = [root] if is_workspace(root) else sorted(root.iterdir())
    workspaces = {}
    for path in candidates:
        if is_link(path) or not path.is_dir() or not is_workspace(path):
            continue
        for config in ('clock_config.json', 'mailbox_config.json', 'submission/teams.json', 'teams.json'):
            value = read_object(path / config).get('player_id')
            if isinstance(value, (str, int)):
                player_id = str(value).strip()
                if player_id.upper() not in ('', 'TEMPLATE', '__TEMPLATE__', 'DISABLED', 'NONE', 'NULL', '0'):
                    break
        else:
            player_id = path.name
        if player_id in workspaces:
            raise ValueError(f'工作区存在重复选手编号 {player_id}：{workspaces[player_id]}、{path}')
        workspaces[player_id] = path
    return workspaces


def select_players(workspaces, selection):
    if selection is None:
        return workspaces
    ids = list(dict.fromkeys(value.strip() for value in selection.split(',')))
    if not all(ids):
        raise ValueError('--player 须填写一个选手编号，或以逗号分隔的多个编号')
    missing = [pid for pid in ids if pid not in workspaces]
    if missing:
        raise ValueError(f'找不到选手工作区：{", ".join(missing)}')
    return {pid: workspaces[pid] for pid in ids}


@contextmanager
def file_lock(path):
    """Serialize host processes that share a mutable clock or event log."""
    lock_path = path.with_name(f'.{path.name}.lock')
    with lock_path.open('a+b') as stream:
        if os.name == 'nt':
            import msvcrt

            deadline = time.monotonic() + 10
            while True:
                stream.seek(0)
                try:
                    msvcrt.locking(stream.fileno(), msvcrt.LK_NBLCK, 1)
                    break
                except OSError as error:
                    if error.errno not in (errno.EACCES, errno.EAGAIN) or time.monotonic() >= deadline:
                        raise
                    time.sleep(0.05)
            try:
                yield
            finally:
                stream.seek(0)
                msvcrt.locking(stream.fileno(), msvcrt.LK_UNLCK, 1)
        else:
            import fcntl

            fcntl.flock(stream, fcntl.LOCK_EX)
            yield


def path_component(value):
    """Use normal player IDs as filenames and escape unsafe path characters."""
    name = quote(value, safe='')
    stem = name.split('.')[0].upper()
    reserved = {'CON', 'PRN', 'AUX', 'NUL', *(f'{p}{n}' for p in ('COM', 'LPT') for n in range(1, 10))}
    if name in ('.', '..') or stem in reserved:
        name = f'%{ord(name[0]):02X}' + name[1:]
    if name.endswith('.'):
        name = name[:-1] + '%2E'
    return name


def session_directory(root, session_id):
    if not session_id or path_component(session_id) != session_id:
        raise ValueError('--session-id 必须是有效的单级目录名')
    return root.resolve() / session_id


def parse_timestamp(value, *, local=False, timezone=None):
    if not isinstance(value, str):
        return None
    try:
        timestamp = dt.datetime.fromisoformat(value.strip().replace('Z', '+00:00'))
        if timestamp.tzinfo is not None:
            return timestamp
        if timezone is not None:
            return timestamp.replace(tzinfo=timezone)
        if local:
            return timestamp.astimezone()
    except (ValueError, OSError, OverflowError):
        pass
    return None


def workspace_start(path):
    config = read_object(path / 'clock_config.json')
    if config.get('enabled') is True:
        return parse_timestamp(config.get('match_start'), local=True)
    return None


def player_clock(player_id, workspace_clock, host_clock, *, host_first=False):
    global_clock = {key: value for key, value in host_clock.items() if key != 'per_player'}
    per_player = host_clock.get('per_player', {})
    if not isinstance(per_player, dict):
        raise ValueError('赛务钟表的 per_player 须为 JSON 对象')
    if per_player:
        global_clock.setdefault('format', 'solo-only')
    specific = per_player.get(player_id, {})
    if not isinstance(specific, dict):
        raise ValueError(f'选手 {player_id} 的赛务钟表须为 JSON 对象')
    configured = dict(global_clock, **specific)
    configured['match_start'] = specific.get('match_start')
    configured['enabled'] = specific.get('enabled', True)
    if per_player:
        for key in ('halftime_start', 'second_half_start', 'second_half_minutes', 'second_half_speed'):
            if key in specific:
                configured[key] = specific[key]
            else:
                configured.pop(key, None)
    local = dict(global_clock, **workspace_clock)
    local['match_start'] = workspace_clock.get('match_start')
    local['enabled'] = workspace_clock.get('enabled', False)
    candidates = (configured, local) if host_first else (local, configured)
    for cfg in (*candidates, global_clock):
        if cfg.get('enabled', True) is True and parse_timestamp(cfg.get('match_start'), local=True):
            return dict(cfg, enabled=True)
    return {}


def solo_window(cfg, default_minutes):
    start = parse_timestamp(cfg.get('match_start'), local=True)
    minutes = float(cfg.get('half_minutes', default_minutes))
    speed = float(cfg.get('speed', 1))
    if not math.isfinite(minutes) or minutes <= 0 or not math.isfinite(speed) or speed <= 0:
        raise ValueError('单人赛钟表的时长与倍速必须为有限正数')
    return start, minutes * 60, speed


def solo_second_window(cfg, default_minutes):
    start = parse_timestamp(cfg.get('second_half_start'), local=True)
    if start is None:
        return None
    minutes = float(cfg.get('second_half_minutes', default_minutes))
    speed = float(cfg.get('second_half_speed', 1))
    if not math.isfinite(minutes) or minutes <= 0 or not math.isfinite(speed) or speed <= 0:
        raise ValueError('单人赛下半场钟表的时长与倍速必须为有限正数')
    return start, minutes * 60, speed


def solo_elapsed(timestamp, cfg, default_minutes, second_default_minutes=None):
    if not cfg:
        return None, None, None
    second = solo_second_window(cfg, default_minutes if second_default_minutes is None else second_default_minutes)
    if second is not None and timestamp >= second[0]:
        s2_start, s2_duration, s2_speed = second
        elapsed = (timestamp - s2_start).total_seconds() * s2_speed
        finish = s2_start + dt.timedelta(seconds=s2_duration / s2_speed)
        if elapsed < 0 or timestamp > finish:
            return None, None, None
        if timestamp == finish:
            elapsed = s2_duration
        minutes, seconds = divmod(int(elapsed), 60)
        return 'S2', int(elapsed), f'S2+{minutes:02d}:{seconds:02d}'
    start, duration, speed = solo_window(cfg, default_minutes)
    elapsed = (timestamp - start).total_seconds() * speed
    finish = start + dt.timedelta(seconds=duration / speed)
    # The exact closing anchor can differ by half a microsecond after wall-clock rounding.
    if elapsed < 0 or timestamp > finish:
        return None, None, None
    if timestamp == finish:
        elapsed = duration
    minutes, seconds = divmod(int(elapsed), 60)
    return 'S', int(elapsed), f'S+{minutes:02d}:{seconds:02d}'
