"""Archive changed player sources and declarations on the tournament host."""
import argparse
import datetime as dt
import difflib
import hashlib
import json
import math
import os
import stat
import sys
import tempfile
import time
from pathlib import Path

if __package__:
    from . import telemetry_common as common
else:
    import telemetry_common as common


TEAMS_FILES = ('submission/teams.json', 'teams.json')
SKIP_DIRS = {'build', 'replays', 'replay', 'mailbox', 'halftime', 'finals', '__pycache__', '_hexarena_box'}
SKIP_SUFFIXES = {'.exe', '.dll', '.so', '.obj', '.o', '.a', '.lib', '.pdb', '.ilk', '.bin', '.tmp', '.bak', '.pyc'}
MAX_FILE_BYTES = 8 * 1024 * 1024


sys.path.insert(0, str(common.ROOT))
from workspace.clock import FIRST_MINUTES, SOLO_SECOND_MINUTES, phase_elapsed  # noqa: E402

def scan_error(error):
    raise error


def collect_files(workspace):
    files = {}
    for directory, dirs, names in os.walk(workspace, onerror=scan_error):
        directory = Path(directory)
        dirs[:] = [name for name in dirs if not name.startswith('.') and name.casefold() not in SKIP_DIRS
                   and not common.is_link(directory / name)]
        for name in names:
            path = directory / name
            rel = path.relative_to(workspace)
            suffix = path.suffix.casefold()
            if suffix in SKIP_SUFFIXES or name.startswith(('.', '~')) or name.endswith('~'):
                continue
            if rel.parts[0] != 'submission' and suffix not in common.SOURCE_SUFFIXES and rel.as_posix() != 'teams.json':
                continue
            if common.is_link(path) or not path.is_file():
                continue
            with path.open('rb') as stream:
                content = stream.read(MAX_FILE_BYTES + 1)
            if len(content) <= MAX_FILE_BYTES and b'\0' not in content and not content.startswith(b'HEXARENA-REPLAY '):
                files[rel.as_posix()] = content
    return files


def fingerprint(files):
    inventory = [(path, hashlib.sha256(data).hexdigest()) for path, data in sorted(files.items())]
    return hashlib.sha256(json.dumps(inventory).encode('utf-8')).hexdigest()


def line_changes(before, after):
    changes = []
    for path in sorted(before.keys() | after.keys()):
        if before.get(path) == after.get(path):
            continue
        old = before.get(path, b'').splitlines()
        new = after.get(path, b'').splitlines()
        matcher = difflib.SequenceMatcher(a=old, b=new, autojunk=False)
        added = deleted = 0
        for operation, i, j, k, end in matcher.get_opcodes():
            if operation != 'equal':
                deleted += j - i
                added += end - k
        status = 'added' if path not in before else 'deleted' if path not in after else 'modified'
        changes.append({'path': path, 'added': added, 'deleted': deleted, 'status': status})
    return changes


def declaration(files, path):
    if path not in files:
        return None
    text = files[path].decode('utf-8-sig', errors='replace')
    try:
        return json.loads(text)
    except ValueError:
        return text


def append_event(path, line):
    with common.file_lock(path), path.open('a+b', buffering=0) as stream:
        if stream.seek(0, os.SEEK_END):
            stream.seek(-1, os.SEEK_END)
            if stream.read(1) != b'\n':
                stream.write(b'\n')
        if stream.write(line) != len(line):
            raise OSError(f'未完整写入快照事件：{path}')


def commit_snapshot(staging, stamp):
    target = staging.parent / stamp
    sequence = 1
    delays = iter((0.05, 0.1, 0.15, 0.2, 0.3))
    while True:
        if not os.path.lexists(target):
            try:
                staging.rename(target)
                return target
            except OSError as error:
                # A destination can appear between the existence check and rename.
                if not isinstance(error, FileExistsError) and not os.path.lexists(target):
                    if not isinstance(error, PermissionError) and getattr(error, 'winerror', None) not in (5, 32):
                        raise
                    delay = next(delays, None)
                    if delay is None:
                        raise
                    time.sleep(delay)
                    continue
        sequence += 1
        target = staging.parent / f'{stamp}_{sequence:02d}'


def archive_snapshot(parent, stamp, files):
    with tempfile.TemporaryDirectory(dir=parent, prefix='.pending-', ignore_cleanup_errors=True) as staging_name:
        staging = Path(staging_name)
        for path, data in files.items():
            dest = staging / path
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(data)
        for directory, _, names in os.walk(staging, onerror=scan_error):
            directory = Path(directory)
            directory.chmod(directory.stat().st_mode | stat.S_IWUSR)
            for name in names:
                dest = directory / name
                dest.chmod(dest.stat().st_mode | stat.S_IWUSR)
        return commit_snapshot(staging, stamp)


class SnapshotWatcher:
    def __init__(self, workspaces_dir, session_dir, *, player=None, clock_config=None):
        self.workspaces = workspaces_dir.resolve()
        self.player = player
        self.clock_config = clock_config
        self.session = session_dir.resolve()
        if self.session.is_relative_to(self.workspaces):
            raise ValueError('快照输出目录必须位于选手工作区根目录之外')
        self.events_path = self.session / 'snapshot_events.jsonl'
        if not self.events_path.resolve().is_relative_to(self.session):
            raise ValueError('快照事件文件必须位于宿主机遥测会话目录内')
        self.latest = {row['player_id']: row for row in common.read_jsonl(self.events_path)
                       if all(isinstance(row.get(field), str) for field in ('player_id', 'snapshot_dir', 'sha256'))}

    def scan(self):
        workspaces = common.select_players(common.discover_workspaces(self.workspaces), self.player)
        host_clock = common.read_object(self.clock_config) if self.clock_config else {}
        for player_id, workspace in workspaces.items():
            now = dt.datetime.now(dt.timezone.utc)
            local_clock = common.read_object(workspace / 'clock_config.json')
            clock = common.player_clock(player_id, local_clock, host_clock)
            try:
                if clock.get('format') == 'solo-only':
                    phase, elapsed, label = common.solo_elapsed(now, clock, FIRST_MINUTES, SOLO_SECOND_MINUTES)
                else:
                    phase, elapsed, label = phase_elapsed(now, clock)
            except (ValueError, TypeError, OverflowError, ZeroDivisionError):
                phase = elapsed = label = None
            try:
                files = collect_files(workspace)
            except OSError:
                # A compiler or editor may briefly move or lock a file during this scan.
                continue
            digest = fingerprint(files)
            previous = self.latest.get(player_id)
            previous_dir = (self.session / previous['snapshot_dir']).resolve() if previous else None
            if previous_dir and previous_dir.is_relative_to(self.session) and previous_dir.is_dir():
                entering_solo = phase in ('S', 'S2') and previous.get('phase') != phase
                if previous['sha256'] == digest and not entering_solo:
                    continue
                if entering_solo and previous.get('phase') is None:
                    before, previous = {}, None
                else:
                    before = collect_files(previous_dir)
            else:
                before = {}
                previous = None

            if elapsed is None:
                prefix = 'prestart'
                start = common.parse_timestamp(clock.get('match_start'), local=True)
                if clock.get('format') == 'solo-only' and start and now >= start:
                    prefix = 'postfinish'
                stamp = now.strftime(f'{prefix}-%Y%m%dT%H%M%S%fZ')
            else:
                stamp = f'{phase}+{elapsed // 60:02d}m{elapsed % 60:02d}s'
            parent = (self.session / 'snapshots' / common.path_component(player_id)).resolve()
            if not parent.is_relative_to(self.session) or parent.is_relative_to(self.workspaces):
                raise ValueError(f'无效的选手快照目录：{parent}')
            parent.mkdir(parents=True, exist_ok=True)

            changes = line_changes(before, files)
            changed_paths = {change['path'] for change in changes}
            teams = {path: declaration(files, path) for path in TEAMS_FILES if path in changed_paths}
            target = archive_snapshot(parent, stamp, files)
            event = {
                'ts': now.isoformat(), 'phase': phase, 'elapsed_sec': elapsed, 'elapsed_label': label, 'player_id': player_id,
                'changed_files': changes, 'teams_json_snapshot': next(iter(teams.values()), None),
                'teams_json_changes': teams, 'initial': previous is None, 'sha256': digest,
                'snapshot_dir': target.relative_to(self.session).as_posix(),
            }
            line = (json.dumps(event, ensure_ascii=False) + '\n').encode('utf-8')
            append_event(self.events_path, line)
            self.latest[player_id] = event


def main():
    parser = argparse.ArgumentParser(description='在宿主机定期归档选手工作区的源码与组队申报')
    parser.add_argument('--workspaces-dir', type=Path, default=common.DEFAULT_WORKSPACES)
    parser.add_argument('--telemetry-dir', type=Path, default=common.DEFAULT_TELEMETRY)
    parser.add_argument('--session-id', required=True)
    parser.add_argument('--player', help='仅归档指定选手，支持逗号分隔的编号')
    parser.add_argument('--clock-config', type=Path, help='工作区钟表未开表时备用的宿主机赛务钟表')
    parser.add_argument('--interval', type=float, default=120, help='扫描间隔秒数，默认 120')
    parser.add_argument('--once', action='store_true')
    args = parser.parse_args()
    if not math.isfinite(args.interval) or args.interval <= 0:
        parser.error('--interval 必须是有限正数')
    try:
        watcher = SnapshotWatcher(args.workspaces_dir, common.session_directory(args.telemetry_dir, args.session_id),
                                  player=args.player, clock_config=args.clock_config)
        while True:
            watcher.scan()
            if args.once:
                break
            time.sleep(args.interval)
    except KeyboardInterrupt:
        pass
    except (OSError, ValueError) as error:
        print(f'快照归档失败：{error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
