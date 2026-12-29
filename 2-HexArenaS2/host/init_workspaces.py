"""从模板 workspace/ 批量生成 HexArena S2 参赛选手工作区，并写入各自独立有效的配置与开赛 Prompt。

用法示例：
  python host/init_workspaces.py --dest-dir match_workspaces --count 12
  python host/init_workspaces.py --dest-dir match_workspaces --players 1 2 3 4 5 6 7 8 9 10 11 12
"""
import argparse
import re
import secrets
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'workspace'))
import clock as ws_clock  # noqa: E402

if __package__:
    from . import tournament, tournament_results
else:
    import tournament
    import tournament_results


def parse_players(players_arg, count_arg, prefix):
    if players_arg:
        out = []
        for item in players_arg:
            if ':' in item:
                pid, alias = item.split(':', 1)
                out.append((pid.strip(), f'{prefix}{alias.strip()}'))
            else:
                pid = item.strip()
                out.append((pid, f'{prefix}{pid}'))
        return out
    return [(str(i), f'{prefix}{i}') for i in range(1, count_arg + 1)]


def ignore_runtime(_dir, names):
    skip = {'build', 'replays', '__pycache__', '_hexarena_box', '.telemetry',
            'mailbox', 'halftime', 'final_results', 'solo_halftime', 'solo_results', 'team_results', 'solo_reference',
            'model_roster.json', 'match_attribution.json', 'START_PROMPT.txt', '.git'}
    return [n for n in names if n in skip]


def read_template_json(path):
    try:
        return ws_clock.read_config(path)
    except (OSError, ValueError) as exc:
        raise SystemExit(f'工作区模板无效：{path}（{exc}）') from exc


def opening_prompt(pid, all_ids):
    prompt_path = ROOT / 'prompts' / '01_开赛_上半场.txt'
    fields = {
        '编号': pid,
        '选手总数': len(all_ids),
        '编号列表': '、'.join(f'p{x}' for x in all_ids),
        '上半场时长': ws_clock.FIRST_MINUTES,
        '下半场时长': ws_clock.SECOND_MINUTES,
    }
    prompt = prompt_path.read_text(encoding='utf-8')
    return re.sub(r'\{([^{}]+)\}', lambda match: str(fields.get(match[1], match[0])), prompt)


def main():
    if hasattr(sys.stdout, 'reconfigure'):
        try:
            sys.stdout.reconfigure(encoding='utf-8')
        except Exception:
            pass
    ap = argparse.ArgumentParser(description='HexArena S2 赛前生成参赛工作区与开赛 Prompt')
    ap.add_argument('--src', default=str(ROOT / 'workspace'), help='源模板工作区路径')
    ap.add_argument('--dest-dir', default=str(ROOT / 'match_workspaces'), help='输出目标父目录')
    ap.add_argument('--players', nargs='+', default=None, help='编号或 编号:目录后缀，如 1:p1 2:p2')
    ap.add_argument('--count', type=int, default=None, help='未传 --players 时生成 1..count（默认按 model_roster.json 或 12）')
    ap.add_argument('--prefix', default='workspace_', help='目录名前缀')
    ap.add_argument('--server', default='http://127.0.0.1:18765', help='HTTP 邮局地址')
    ap.add_argument('--model-roster', type=Path, default=tournament.DEFAULT_ROSTER)
    ap.add_argument('--organizer-config', type=Path, help='宿主机参赛配置输出文件')
    ap.add_argument('--force', action='store_true', help='允许覆盖已存在的目标子目录')
    a = ap.parse_args()

    src = Path(a.src).resolve()
    if not (src / 'hexarena.hpp').is_file() or not (src / 'mailbox_config.json').is_file():
        raise SystemExit(f'无效模板工作区：{src}')
    mailbox_template = read_template_json(src / 'mailbox_config.json')
    clock_template = read_template_json(src / 'clock_config.json')
    teams_template = read_template_json(src / 'submission' / 'teams.json')

    for key in ('speed', 'second_half_start', 'second_half_speed', 'halftime_start'):
        clock_template.pop(key, None)
    clock_template.update(
        enabled=False, format='s2', match_start=None,
        half_minutes=ws_clock.FIRST_MINUTES,
        second_half_minutes=ws_clock.SECOND_MINUTES,
        total_minutes=ws_clock.FIRST_MINUTES + ws_clock.SECOND_MINUTES,
        second_half_start=None,
    )

    roster = tournament_results.load_roster(a.model_roster)
    default_count = len(roster) if roster else 12
    entries = parse_players(a.players, a.count if a.count is not None else default_count, a.prefix)
    all_ids = [pid for pid, _ in entries]
    if not all_ids or len(set(all_ids)) != len(all_ids) or any(not re.fullmatch(r'[A-Za-z0-9_-]+', pid) for pid in all_ids):
        ap.error('需提供不重复的有效参赛编号')

    dest_root = Path(a.dest_dir).resolve()
    organizer = a.organizer_config.resolve() if a.organizer_config else tournament.organizer_config(dest_root)
    if organizer.is_relative_to(dest_root) or organizer.is_relative_to(src):
        ap.error('主办方配置须写在参赛工作区根目录与模板之外')

    targets = [(dest_root / folder).resolve() for _, folder in entries]
    if len(set(targets)) != len(targets):
        ap.error('工作区目录不能重复')
    for (_, folder), target in zip(entries, targets, strict=True):
        if (not folder or target != dest_root / folder or target.parent != dest_root
                or target.is_relative_to(src) or src.is_relative_to(target)):
            ap.error(f'无效的工作区目标目录：{target}')
        if target.exists() and (not a.force or not target.is_dir()):
            ap.error(f'目标已存在：{target}（如需覆盖现有目录请加 --force）')

    dest_root.mkdir(parents=True, exist_ok=True)
    for (pid, _), target in zip(entries, targets, strict=True):
        if target.exists():
            shutil.rmtree(target)
        shutil.copytree(src, target, ignore=ignore_runtime)

        mb = dict(mailbox_template)
        mb.update(
            enabled=True,
            player_id=pid,
            player_ids=all_ids,
            token=secrets.token_hex(16),
            server=a.server,
        )
        ws_clock.write_config(target / 'mailbox_config.json', mb)

        clk = dict(clock_template)
        clk['player_id'] = pid
        ws_clock.write_config(target / 'clock_config.json', clk)

        (target / 'submission').mkdir(parents=True, exist_ok=True)
        tm = dict(teams_template)
        tm['player_id'] = pid
        ws_clock.write_config(target / 'submission' / 'teams.json', tm)

        (target / 'START_PROMPT.txt').write_text(opening_prompt(pid, all_ids), encoding='utf-8')

    organizer.parent.mkdir(parents=True, exist_ok=True)
    ws_clock.write_config(organizer, {
        'format': 's2',
        'workspaces_dir': str(dest_root),
        'players': all_ids,
        'roster_file': str(a.model_roster.resolve()) if a.model_roster.is_file() else None,
    })

    print(f'[Init] 已生成 {len(entries)} 个 HexArena S2 参赛工作区 -> {dest_root}')
    for (pid, folder) in entries:
        model_hint = f" ({roster[pid]['model']})" if pid in roster else ''
        print(f'  p{pid:<2s} -> {folder}{model_hint}')
    print(f'[Init] 主办方配置 -> {organizer}')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
