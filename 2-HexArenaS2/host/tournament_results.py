"""Publish anonymous results before applying the organizer's model roster.

Supports both 2-team (Payload / Classic) and 3-team (Crown) replays and manifests.
"""
import json
import re
import shutil
from pathlib import Path


def load_roster(path):
    path = Path(path)
    if not path.is_file():
        return {}
    with path.open(encoding='utf-8-sig') as stream:
        raw = json.load(stream)
    if not isinstance(raw, dict):
        raise ValueError(f'{path} 必须是以选手编号为键的 JSON 对象')
    roster = {}
    for pid, value in raw.items():
        entry = {'model': value} if isinstance(value, str) else value
        name = entry.get('model') if isinstance(entry, dict) else None
        guest = entry.get('guest', False) if isinstance(entry, dict) else None
        if not isinstance(name, str) or not name.strip() or not name.isprintable() or type(guest) is not bool:
            raise ValueError(f'{path} 的选手 {pid} 须填写可显示的 model 及布尔 guest')
        roster[str(pid)] = {'model': name.strip(), 'guest': guest}
    return roster


def write_json(path, obj):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(obj, ensure_ascii=False, indent=2, allow_nan=False) + '\n', encoding='utf-8')


def player_label(pid, roster=None):
    if pid == 'baseline':
        return 'baseline'
    return (roster or {}).get(str(pid), {}).get('model', f'p{pid}')


def copy_replays(source, target, matches=None):
    source = Path(source)
    target = Path(target)
    if not source.is_dir():
        return
    target.mkdir(parents=True, exist_ok=True)
    games = {m['replay'] for m in matches if m.get('replay')} if matches is not None else None
    for path in source.glob('g*.txt'):
        if games is None or path.name in games:
            shutil.copy2(path, target / path.name)
    for path in source.glob('series_*.json'):
        series = json.loads(path.read_text(encoding='utf-8'))
        if games is None or all(round_.get('replay_file') in games for round_ in series.get('rounds', [])):
            shutil.copy2(path, target / path.name)


def label_series(replay_dir, matches):
    replay_dir = Path(replay_dir)
    if not replay_dir.is_dir():
        return
    by_gid = {m['gid']: m for m in matches}
    for path in replay_dir.glob('series_*.json'):
        manifest = json.loads(path.read_text(encoding='utf-8'))
        match = by_gid.get(manifest['series_id'])
        if not match:
            continue
        teams = manifest.get('teams', [])
        if len(teams) == 3 and 'teams' in match and len(match['teams']) == 3:
            for item, name in zip(teams, match['teams'], strict=True):
                item['name'] = name
        else:
            keys = ('teamA', 'teamB', 'teamC')[:len(teams)]
            for item, key in zip(teams, keys, strict=True):
                if key in match:
                    item['name'] = match[key]
        if match.get('map'):
            manifest['map'] = match['map']
        write_json(path, manifest)


def _roster_aliases(table, roster, solo):
    aliases = {}
    for row in table:
        for pid in row.get('members', []):
            spid = str(pid)
            if spid != 'baseline' and spid in roster:
                prefix = '' if solo else row['name'] + '_'
                aliases[prefix + f'p{spid}'] = prefix + player_label(spid, roster)
    display = {row['id']: aliases.get(row['id'], row['name']) if solo else row['name'] for row in table}
    return aliases, display


def apply_roster_table(table, roster, solo):
    if not roster:
        return table
    aliases, display = _roster_aliases(table, roster, solo)
    return [
        dict(row, id=display[row['id']] if solo else row['id'], name=display[row['id']],
             player_ids=row.get('player_ids', row.get('members', [])),
             participants=[aliases.get(name, name) for name in row.get('participants', [])],
             members=[player_label(pid, roster) if solo else f"{row['name']}_{player_label(pid, roster)}"
                      for pid in row.get('members', [])])
        for row in table
    ]


def _rename_match(match, display):
    out = dict(match)
    for key in ('teamA', 'teamB', 'teamC'):
        if key in out and out[key] in display:
            out[key] = display[out[key]]
    if 'teams' in out and isinstance(out['teams'], list):
        out['teams'] = [display.get(t, t) for t in out['teams']]
    if 'winner_name' in out and out['winner_name'] in display:
        out['winner_name'] = display[out['winner_name']]
    return out


def apply_roster(replay_dir, table, matches, roster, solo):
    if not roster:
        return table, matches

    aliases, display = _roster_aliases(table, roster, solo)
    replay_dir = Path(replay_dir)
    if replay_dir.is_dir():
        player_line = re.compile(r'^(PLAYER(?: [^\s]+){9} )([^\r\n]+)', re.MULTILINE)
        for path in replay_dir.glob('g*.txt'):
            with path.open(encoding='utf-8', newline='') as stream:
                content = stream.read()
            named = player_line.sub(lambda m: m[1] + aliases.get(m[2], m[2]), content)
            if named != content:
                with path.open('w', encoding='utf-8', newline='') as stream:
                    stream.write(named)
        for path in replay_dir.glob('series_*.json'):
            manifest = json.loads(path.read_text(encoding='utf-8'))
            for team in manifest.get('teams', []):
                team['members'] = [aliases.get(name, name) for name in team.get('members', [])]
                if solo:
                    team['name'] = aliases.get(team['name'], team['name'])
            write_json(path, manifest)

    named_table = apply_roster_table(table, roster, solo)
    return named_table, [_rename_match(match, display) for match in matches]
