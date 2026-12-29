"""Export a tournament session as JSON and Markdown for video production."""
import argparse
import datetime as dt
import json
import os
import re
import sys
from fractions import Fraction
from pathlib import Path
from zoneinfo import ZoneInfo, ZoneInfoNotFoundError

if __package__:
    from . import telemetry_common as common
else:
    import telemetry_common as common

sys.path.insert(0, str(common.ROOT))
from workspace.clock import FIRST_MINUTES, SOLO_SECOND_MINUTES, first_half_minutes, phase_elapsed  # noqa: E402


SPARRING = ('rookie', 'baseline', 'mid_balanced', 'mid_extreme_top', 'strong_balanced',
            'strong_melee', 'strong_ranged', 'strong_sniper')
MAJOR_CODE_LINES = 40
HISTORY = 'match_history.jsonl'


def mail_timezone(value):
    if value in ('UTC', 'Z'):
        return dt.timezone.utc
    offset = re.fullmatch(r'([+-])(\d{2}):(\d{2})', value)
    if offset:
        sign, hours, minutes = offset.groups()
        if int(hours) < 24 and int(minutes) < 60:
            delta = dt.timedelta(hours=int(hours), minutes=int(minutes))
            return dt.timezone(delta if sign == '+' else -delta)
    else:
        try:
            return ZoneInfo(value)
        except (ValueError, ZoneInfoNotFoundError):
            pass
    raise argparse.ArgumentTypeError('邮件时区应为 +08:00 等 UTC 偏移量或有效时区名称')


def session_start(workspaces, override):
    if override:
        start = common.parse_timestamp(override)
        if start is None:
            raise ValueError('--start-time 需要带时区的 ISO-8601 时间戳')
        return start.astimezone(dt.timezone.utc)
    starts = {common.workspace_start(path) for path in workspaces.values()} - {None}
    if len(starts) != 1:
        raise ValueError('无法从工作区钟表确定同一个 match_start，请提供 --start-time')
    return starts.pop().astimezone(dt.timezone.utc)


def match_sources(workspaces, override, sessions=()):
    sources = {(session / HISTORY).resolve(): None for session in sessions}
    override = Path(override) if override else None
    if override is not None and override.is_absolute():
        sources[override.resolve() / HISTORY] = None
    for player_id, workspace in workspaces.items():
        for path in (workspace / '.telemetry' / HISTORY, workspace / HISTORY):
            sources[path.resolve()] = player_id
        if override is not None and not override.is_absolute():
            path = (workspace / override / HISTORY).resolve()
            sources[path] = player_id if path not in sources or sources[path] == player_id else None
    seen = set()
    for path, fallback in sources.items():
        for row in common.read_jsonl(path):
            player_id = row.get('player_id') or fallback
            if player_id:
                record = dict(row, player_id=str(player_id))
                key = json.dumps(record, sort_keys=True, ensure_ascii=False)
                if key not in seen:
                    seen.add(key)
                    yield record


def session_clock(workspaces, start, overrides, clock_file=None):
    if clock_file is not None:
        config = common.read_object(clock_file)
        if not config:
            raise ValueError(f'无法读取赛务时钟配置：{clock_file}')
    else:
        candidates = [common.read_object(path / 'clock_config.json') for path in workspaces.values()]
        candidates = [cfg for cfg in candidates if cfg.get('enabled') is True]
        config = {}
        for key, override in (('format', None), ('half_minutes', None), ('speed', None),
                              ('second_half_start', overrides['second_half_start']),
                              ('halftime_start', overrides['halftime_start'])):
            values = {cfg[key] for cfg in candidates if key in cfg and isinstance(cfg[key], (str, int, float, type(None)))}
            if override is None and len(values) > 1:
                raise ValueError(f'工作区时钟的 {key} 不一致，请通过 CLI 或 --clock-config 指定')
            if len(values) == 1:
                config[key] = values.pop()
    config.update(enabled=True, match_start=start.isoformat())
    for key, value in overrides.items():
        if value is not None:
            timestamp = common.parse_timestamp(value)
            if timestamp is None:
                raise ValueError(f'{key} 覆盖值须为带时区的 ISO-8601 时间戳')
            config[key] = timestamp.isoformat()
    if config.get('format') != 'solo-only' and ('second_half_start' in config or config.get('halftime_start') or
                                               config.get('format') in ('team-only', 'both')):
        if not config.get('halftime_start'):
            elapsed = float(config.get('half_minutes', first_half_minutes(config.get('format')))) * 60 / float(config.get('speed', 1))
            config['halftime_start'] = (start + dt.timedelta(seconds=elapsed)).isoformat()
        halftime = common.parse_timestamp(config['halftime_start'], local=True)
        second = common.parse_timestamp(config.get('second_half_start'), local=True)
        if halftime < start or (second and second < halftime):
            raise ValueError('开赛、中场开始、下半场开始时间须按先后顺序填写')
    return config


def solo_schedule(workspace_clocks, host_clock, override, h2_override=None):
    clocks = {}
    per_player = host_clock.get('per_player', {})
    if not isinstance(per_player, dict):
        raise ValueError('赛务钟表的 per_player 须为 JSON 对象')
    for pid in workspace_clocks.keys() | per_player.keys():
        cfg = common.player_clock(pid, workspace_clocks.get(pid, {}), host_clock, host_first=True)
        if cfg:
            clocks[pid] = dict(cfg, format='solo-only')
    global_clock = common.player_clock('', {}, host_clock, host_first=True)
    starts = {common.parse_timestamp(cfg['match_start'], local=True) for cfg in clocks.values()}
    staggered = bool(per_player) or len(starts) > 1 or 0 < len(clocks) < len(workspace_clocks)
    if override:
        explicit_start = session_start({}, override)
        global_clock.update(enabled=True, match_start=explicit_start.isoformat())
        if not staggered:
            for cfg in clocks.values():
                cfg['match_start'] = explicit_start.isoformat()
    if h2_override:
        explicit_h2 = common.parse_timestamp(h2_override)
        if explicit_h2 is None:
            raise ValueError('--h2-start 覆盖值须为带时区的 ISO-8601 时间戳')
        global_clock['second_half_start'] = explicit_h2.isoformat()
        if not staggered:
            for cfg in clocks.values():
                cfg['second_half_start'] = explicit_h2.isoformat()
    if clocks and not staggered and not override:
        global_clock = next(iter(clocks.values())).copy()
        if h2_override:
            global_clock['second_half_start'] = common.parse_timestamp(h2_override).isoformat()
    if not global_clock and not clocks:
        raise ValueError('缺少单人赛开表时间，请指定 --clock-config 或 --start-time')
    if global_clock:
        for pid in workspace_clocks.keys() - clocks.keys():
            clocks[pid] = dict(global_clock, format='solo-only')
    shared_start = common.parse_timestamp(global_clock.get('match_start'), local=True) if not staggered else None
    return shared_start, dict(global_clock, format='solo-only'), clocks, staggered


def collect_events(start, workspaces, session, mail_dir, mail_zone, match_dir, series_dirs, *,
                   clock=None, audit=None, solo_clocks=None, staggered=False):
    events = []
    clock = clock or session_clock(workspaces, start, {'second_half_start': None, 'halftime_start': None})
    solo = clock.get('format') == 'solo-only'
    solo_clocks = solo_clocks or {}
    sessions = (session,) if isinstance(session, Path) else session
    audit = audit or {}
    active_audit = {(str(row['player_id']), row['ts']): row for row in audit.get('matches', [])}

    def add(kind, timestamp, row, *, clock_override=None):
        if timestamp is None:
            return
        if solo and kind == 'series':
            is_halftime = 'halftime' in Path(row.get('series_path', '')).parts
            phase, elapsed, label = ('HT', None, '中场') if is_halftime else (None, None, '赛后')
        elif solo:
            cfg = clock_override or solo_clocks.get(row.get('player_id'), clock if not staggered else {})
            phase, elapsed, label = common.solo_elapsed(timestamp, cfg if cfg.get('match_start') else {},
                                                        FIRST_MINUTES, SOLO_SECOND_MINUTES)
        else:
            phase, elapsed, label = phase_elapsed(timestamp, clock)
        if label is not None:
            raw = row.get('ts')
            original = raw if common.parse_timestamp(raw) else timestamp.isoformat()
            events.append(dict(row, type=kind, ts=timestamp.astimezone(dt.timezone.utc).isoformat(),
                               original_ts=original, raw_ts=raw, phase=phase,
                               elapsed_sec=elapsed, elapsed_label=label))

    if solo:
        anchors = solo_clocks.items() if staggered else [(None, clock)]
        for pid, cfg in anchors:
            began, duration, speed = common.solo_window(cfg, FIRST_MINUTES)
            who = {'player_id': pid} if pid is not None else {}
            second = common.solo_second_window(cfg, SOLO_SECOND_MINUTES)
            add('tournament', began, dict(who, title='单人赛上半场开赛' if second else '单人赛开赛'), clock_override=cfg)
            add('tournament', began + dt.timedelta(seconds=duration / speed),
                dict(who, title='单人赛上半场收卷' if second else '单人赛收卷'), clock_override=cfg)
            if second is not None:
                s2_began, s2_duration, s2_speed = second
                add('tournament', s2_began, dict(who, title='单人赛下半场开赛'), clock_override=cfg)
                add('tournament', s2_began + dt.timedelta(seconds=s2_duration / s2_speed),
                    dict(who, title='单人赛下半场收卷'), clock_override=cfg)
    else:
        add('tournament', start, {'title': '开赛'})
        add('tournament', common.parse_timestamp(clock.get('halftime_start'), local=True),
            {'title': '上半场收卷，进入中场'})
        add('tournament', common.parse_timestamp(clock.get('second_half_start'), local=True),
            {'title': '下半场开赛'})
    for row in common.read_jsonl(mail_dir / 'all_mail.jsonl') if mail_dir and not solo else ():
        if row.get('kind') not in ('private', 'public'):
            continue
        summary = ' '.join(str(row.get('body') or row.get('preview') or '').split())
        if len(summary) > 140:
            summary = summary[:139] + '…'
        attachment = row.get('attachment')
        audit_file = None
        if isinstance(attachment, dict) and isinstance(attachment.get('filename'), str):
            audit_file = f"audit_attachments/{row.get('id', '')}_{attachment['filename']}"
        add('mail', common.parse_timestamp(row.get('ts'), local=True, timezone=mail_zone),
            dict(row, channel='公共频道' if row['kind'] == 'public' else row.get('to'),
                 body_summary=summary, audit_attachment=audit_file))
    for row in match_sources(workspaces, match_dir, sessions):
        confirmation = active_audit.get((row['player_id'], row.get('ts')))
        if 'source' not in row:
            # Legacy first-seat labels establish official-only challenges, but do not prove ownership.
            source = 'sparring_official' if set(str(row.get('our_bot', '')).split(',')) <= set(SPARRING) else 'unknown'
            row = dict(row, source=source, has_player_self=False)
            if confirmation and (row.get('our_bot'), row.get('opponent')) == (confirmation.get('our_bot'), confirmation.get('opponent')):
                row.update(source=confirmation['source'], has_player_self=confirmation['has_player_self'],
                           team_name=confirmation.get('team_name'), attribution_evidence=confirmation.get('evidence'))
        add('match', common.parse_timestamp(row.get('ts')), row)
    for folder in sessions:
        for row in common.read_jsonl(folder / 'snapshot_events.jsonl'):
            if row.get('player_id'):
                add('snapshot', common.parse_timestamp(row.get('ts')),
                    dict(row, player_id=str(row['player_id']), session_id=folder.name))
    manifests = sorted({path.resolve() for folder in series_dirs for path in folder.rglob('series_*.json')})
    for path in manifests:
        manifest = common.read_object(path)
        if not manifest:
            continue
        timestamp = common.parse_timestamp(manifest.get('ts'))
        source = 'manifest'
        if timestamp is None:
            timestamp = dt.datetime.fromtimestamp(path.stat().st_mtime, dt.timezone.utc)
            source = 'mtime'
        add('series', timestamp, {'series_path': str(path), 'timestamp_source': source,
                                  'manifest': manifest, 'ts': manifest.get('ts')})
    if solo:
        phase_order = {'S': 0, 'HT': 1, 'S2': 2}
        return sorted(events, key=lambda event: (phase_order.get(event['phase'], 3), event['elapsed_sec'] is None,
                                                  event['elapsed_sec'] or 0, dt.datetime.fromisoformat(event['ts'])))
    return sorted(events, key=lambda event: dt.datetime.fromisoformat(event['ts']))


def annotate_sparring(events):
    milestones = {}
    for event in events:
        if event['type'] != 'match':
            continue
        if event.get('source') == 'team_mixed' and event.get('win') is True and event.get('has_team_lineup', True):
            event['team_win'] = True
        if event.get('source') not in ('player_self', 'team_mixed') or event.get('has_player_self') is not True:
            continue
        opponent = event.get('sparring_bot', event.get('opponent'))
        if opponent not in SPARRING:
            continue
        key = (event['player_id'], opponent)
        score, n_games = event.get('our_score'), event.get('n_games', 1)
        if type(score) is not int or type(n_games) is not int or n_games < 1:
            continue
        row = {field: event.get(field) for field in ('ts', 'original_ts', 'phase', 'elapsed_label', 'our_score', 'opp_score', 'replay_dir', 'replay_file', 'team_win', 'team_name')}
        row.update(n_games=n_games, score_per_game=score / n_games)
        marks = event['milestones'] = []
        if key not in milestones:
            milestones[key] = {'first_attempt': row, 'first_win': None, 'best': row}
            marks.append('first_attempt')
        result = milestones[key]
        best = result['best']
        if Fraction(score, n_games) > Fraction(best['our_score'], best['n_games']):
            result['best'] = row
            marks.append('personal_best')
        if event.get('win') is True and result['first_win'] is None:
            result['first_win'] = row
            marks.append('first_win')
    return milestones


def player_ids(workspaces, events):
    players = set(workspaces)
    for event in events:
        if event.get('player_id'):
            players.add(event['player_id'])
        if event['type'] == 'mail':
            players.update(str(event[key]) for key in ('from', 'to') if event.get(key) not in (None, '', 'HOST'))
    return sorted(players, key=lambda name: (0, int(name), name) if name.isascii() and name.isdecimal() else (1, name, name))


def cell(value):
    value = ' '.join(str(value).split())
    return re.sub(r'([\\|`*_<>\[\]&])', r'\\\1', value)


def table(headers, rows):
    def render(values):
        return '| ' + ' | '.join(values) + ' |'

    return [render(headers), render(['---'] * len(headers)), *(render(row) for row in rows)]


def score_text(row):
    return f"{row.get('our_score', '—')}:{row.get('opp_score', '—')}"


def mail_text(event):
    target = event.get('channel') or '—'
    text = f"{cell(event.get('from', '—'))} → {cell(target)} · {cell(event.get('subject', ''))}"
    if event['body_summary']:
        text += f" · {cell(event['body_summary'])}"
    attachment = event.get('attachment')
    if isinstance(attachment, dict):
        tags = attachment.get('tags') or {}
        tag_text = ', '.join(f'{key}={tags[key]}' for key in ('player_id', 'team', 'seat', 'ver') if key in tags)
        text += f" · 附件 {cell(attachment.get('filename', ''))}"
        if tag_text:
            text += f'（{cell(tag_text)}）'
    return text


def team_changes(event):
    if 'teams_json_changes' in event:
        return event['teams_json_changes']
    return {file['path']: event.get('teams_json_snapshot') for file in event.get('changed_files', [])
            if Path(file['path']).name == 'teams.json'}


def snapshot_text(event):
    files = '、'.join(f"{cell(file['path'])} +{file['added']}/-{file['deleted']}"
                     for file in event.get('changed_files', []))
    teams = '；'.join(f"{cell(path)} {cell(json.dumps(value, ensure_ascii=False)) if value is not None else '已删除'}"
                    for path, value in team_changes(event).items())
    path = '/'.join(part for part in (event.get('session_id'), event.get('snapshot_dir')) if part)
    return ' · '.join(part for part in (files, f'组队申报 {teams}' if teams else '', cell(path)) if part)


def event_time(event):
    return f"{event['elapsed_label']} / {event['original_ts']}"


def win_label(event):
    team = f" [团队:{cell(event.get('team_name') or '未命名')}]" if event.get('team_win') else ''
    return event['elapsed_label'] + team


def match_text(event):
    labels = {'first_attempt': '首次挑战', 'first_win': 'First Win 首胜', 'personal_best': '刷新最高场均分'}
    marks = '、'.join(f'**{labels[mark]}**' for mark in event.get('milestones', []))
    result = '胜' if event.get('win') else '平' if event.get('our_score') == event.get('opp_score') else '负'
    replay = event.get('replay_dir')
    if replay:
        files = event.get('replay_files') or ([event['replay_file']] if event.get('replay_file') else [])
        if len(files) == 1:
            replay = f'{replay}/{files[0]}'
        elif files:
            replay = f"{replay}（{'、'.join(files)}）"
    team = f" [团队:{cell(event.get('team_name') or '未命名')}]" if event.get('team_win') else ''
    detail = f"{cell(event.get('opponent', '—'))} · {score_text(event)}（{event.get('n_games', 1)} 局，{result}）{team}"
    return ' · '.join(part for part in (marks, detail, cell(replay) if replay else '') if part)


def global_row(event):
    when = event_time(event)
    kind = event['type']
    if kind == 'tournament':
        player = cell(event['player_id']) if event.get('player_id') else None
        return when, f'选手 {player} · 赛务' if player else '赛务', event['title']
    if kind == 'match' and (event.get('milestones') or event.get('team_win')):
        return when, cell(event['player_id']), match_text(event)
    if kind == 'mail' and (event.get('attachment') or event['kind'] == 'public' or event.get('from') != 'HOST'):
        return when, '邮件', mail_text(event)
    if kind == 'snapshot':
        source_lines = sum(row['added'] + row['deleted'] for row in event['changed_files']
                           if Path(row['path']).suffix.casefold() in common.SOURCE_SUFFIXES)
        if team_changes(event) or (source_lines >= MAJOR_CODE_LINES and not event.get('initial')):
            note = '初始归档' if event.get('initial') else '代码与组队'
            return when, f"{cell(event['player_id'])} · {note}", snapshot_text(event)
    if kind == 'series':
        manifest = event['manifest']
        timing = '（文件修改时间）' if event['timestamp_source'] == 'mtime' else ''
        return when, '官方系列赛', f"{cell(event['series_path'])} · 比分 {cell(manifest.get('score', '—'))}{timing}"
    return None


def best_text(result):
    best = result['best']
    return f"{score_text(best)}（{best['n_games']} 局，场均 {best['score_per_game']:.2f}）"


def player_card(player, events, milestones):
    overview = []
    mail = []
    matches = []
    code = []
    for event in events:
        kind, when = event['type'], event_time(event)
        if kind == 'mail' and (event['kind'] == 'public' or player in (event.get('from'), event.get('to'))):
            mail.append((when, mail_text(event)))
            overview.append((when, '邮件', cell(event.get('subject', ''))))
        elif event.get('player_id') == player and kind == 'match':
            text = match_text(event)
            matches.append((when, cell(event.get('mode', '')), text))
            if (event.get('milestones') or event.get('team_win')):
                overview.append((when, '陪练', text))
        elif event.get('player_id') == player and kind == 'snapshot':
            text = snapshot_text(event)
            code.append((when, text))
            overview.append((when, '初始归档' if event.get('initial') else '代码与组队', text))
    summary = []
    for opponent in SPARRING:
        result = milestones.get((player, opponent))
        if result:
            win = result['first_win']
            summary.append((opponent, result['first_attempt']['elapsed_label'], win_label(win) if win else '未首胜', best_text(result)))
    lines = [f'# 选手 {cell(player)} · 开发复盘', '', '## 时间线', '', *table(('赛时', '类型', '事件'), overview),
             '', '## 陪练通关', '', *table(('陪练', '首次挑战', 'First Win 首胜', '最高场均分对应比分'), summary),
             '', '## 对战流水', '', *table(('赛时', '模式', '比分与回放'), matches),
             '', '## 邮件往来', '', *table(('赛时', '邮件'), mail),
             '', '## 代码与组队演进', '', *table(('赛时', '变化与快照'), code)]
    return '\n'.join(lines) + '\n'


def write_outputs(out, start, events, players, milestones, *, sessions=(), solo_clocks=None):
    out.mkdir(parents=True, exist_ok=True)
    cards = out / 'players'
    cards.mkdir(exist_ok=True)
    payload = {'start_time': start.isoformat() if start else None, 'players': players, 'events': events,
               'session_ids': [folder.name for folder in sessions],
               'player_start_times': {pid: cfg['match_start'] for pid, cfg in sorted((solo_clocks or {}).items())},
               'player_second_half_start_times': {
                   pid: cfg['second_half_start']
                   for pid, cfg in sorted((solo_clocks or {}).items())
                   if cfg.get('second_half_start')
               },
               'sparring_milestones': [{'player_id': player, 'opponent': opponent, **record}
                                       for (player, opponent), record in milestones.items()]}
    (out / 'timeline.json').write_text(json.dumps(payload, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    rows = [row for event in events if (row := global_row(event)) is not None]
    lines = ['# HexArena · 视频复盘总时间轴', '', *table(('赛时', '类型 / 选手', '事件'), rows)]
    (out / 'timeline_global.md').write_text('\n'.join(lines) + '\n', encoding='utf-8')

    matrix = []
    for player in players:
        row = [cell(player)]
        for opponent in SPARRING:
            result = milestones.get((player, opponent))
            if result:
                win = result['first_win']
                first_win = f"**{win_label(win)}**" if win else '未首胜'
                first_ts = f" · 首胜 {win['original_ts']}" if win else ''
                row.append(f"{first_win} · {best_text(result)}{first_ts} · 最高分 {result['best']['original_ts']}")
            else:
                row.append('—')
        matrix.append(row)
        (cards / f'{common.path_component(player)}.md').write_text(player_card(player, events, milestones), encoding='utf-8')
    lines = ['# 陪练首胜矩阵', '', '每格显示首胜时刻及最高场均我方分数对应的原始比分。— 表示没有挑战记录。', '',
             *table(('选手', *SPARRING), matrix)]
    (out / 'sparring_milestones.md').write_text('\n'.join(lines) + '\n', encoding='utf-8')


def main():
    parser = argparse.ArgumentParser(description='导出 HexArena 视频复盘时间轴')
    parser.add_argument('--workspaces-dir', type=Path, default=common.DEFAULT_WORKSPACES)
    parser.add_argument('--telemetry-dir', type=Path, default=common.DEFAULT_TELEMETRY)
    parser.add_argument('--session-id', required=True, action='extend', nargs='+',
                        help='遥测会话，可提供多个编号或重复传此选项')
    parser.add_argument('--mail-data-dir', type=Path, default=common.ROOT / 'host' / 'mail_data')
    parser.add_argument('--mail-timezone', type=mail_timezone, help='旧邮局时间戳的源宿主机时区，默认当前本地时区')
    parser.add_argument('--match-telemetry-dir', default=os.environ.get('HEXARENA_TELEMETRY_DIR'),
                        help='额外的战绩目录，支持绝对路径或每个工作区内的相对路径')
    parser.add_argument('--h1-start', '--start-time', dest='h1_start', help='覆盖开赛时间，使用带时区的 ISO-8601')
    parser.add_argument('--h2-start', help='覆盖下半场开赛时间')
    parser.add_argument('--halftime-start', help='覆盖中场开始时间')
    parser.add_argument('--clock-config', type=Path, help='宿主机赛务钟表 JSON')
    parser.add_argument('--match-attribution', type=Path, help='已核实的历史战绩归属 JSON，默认读遥测会话的 match_attribution.json')
    parser.add_argument('--series-dir', type=Path, action='append', default=[], help='可重复指定，递归读取 series_*.json')
    parser.add_argument('--out', required=True, type=Path)
    args = parser.parse_args()
    try:
        root = args.workspaces_dir.resolve()
        workspaces = common.discover_workspaces(root) if root.exists() else {}
        host_clock = common.read_object(args.clock_config) if args.clock_config else {}
        if args.clock_config and not host_clock:
            raise ValueError(f'无法读取赛务时钟配置：{args.clock_config}')
        local_clocks = {pid: common.read_object(path / 'clock_config.json') for pid, path in workspaces.items()}
        formats = {cfg.get('format') for cfg in local_clocks.values()} - {None}
        solo = host_clock.get('format') == 'solo-only' or (
            not host_clock.get('format') and (bool(host_clock.get('per_player')) or formats == {'solo-only'}))
        solo_clocks, staggered = {}, False
        if solo:
            start, clock, solo_clocks, staggered = solo_schedule(local_clocks, host_clock, args.h1_start, args.h2_start)
        else:
            start = session_start(workspaces, args.h1_start or host_clock.get('match_start'))
            clock = session_clock(workspaces, start, {'second_half_start': args.h2_start,
                                                     'halftime_start': args.halftime_start}, args.clock_config)
        session_ids = dict.fromkeys(item for value in args.session_id for item in value.split(','))
        sessions = [common.session_directory(args.telemetry_dir, session_id) for session_id in session_ids]
        audit = {'matches': []}
        audit_paths = [args.match_attribution] if args.match_attribution else [folder / 'match_attribution.json' for folder in sessions]
        for path in audit_paths:
            source = common.read_object(path)
            if args.match_attribution and not source:
                raise ValueError(f'无法读取历史战绩归属：{path}')
            audit['matches'].extend(source.get('matches', []))
        events = collect_events(start, workspaces, sessions, args.mail_data_dir, args.mail_timezone,
                                args.match_telemetry_dir, args.series_dir, clock=clock, audit=audit,
                                solo_clocks=solo_clocks, staggered=staggered)
        players = player_ids(workspaces, events)
        milestones = annotate_sparring(events)
        write_outputs(args.out, start, events, players, milestones, sessions=sessions, solo_clocks=solo_clocks)
    except (OSError, ValueError, OverflowError) as error:
        print(f'复盘导出失败：{error}', file=sys.stderr)
        return 1
    print(f'已导出 {len(events)} 条事件、{len(players)} 份选手复盘到 {args.out.resolve()}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
