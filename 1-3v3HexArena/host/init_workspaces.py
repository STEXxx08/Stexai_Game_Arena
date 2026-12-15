"""从模板 workspace/ 批量生成参赛选手工作区，并写入各自独立有效的 mailbox_config.json。

用法示例：
  python host/init_workspaces.py --dest-dir match_workspaces --players 1:alpha 2:beta 3:gamma
  python host/init_workspaces.py --dest-dir match_workspaces --count 9 --prefix ws_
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
            'mailbox', 'halftime', 'solo_halftime', 'solo_results', 'team_results', 'solo_reference',
            'model_roster.json', 'match_attribution.json', 'START_PROMPT.txt', '.git'}
    return [n for n in names if n in skip]


def read_template_json(path):
    try:
        return ws_clock.read_config(path)
    except (OSError, ValueError) as exc:
        raise SystemExit(f'工作区模板无效：{path}（{exc}）') from exc


def opening_prompt(pid, all_ids, mode, guest, ranks, *, team_reference_dir=None):
    directory = ROOT / 'prompts'
    filename = '01_开赛_单人赛.txt' if mode == 'solo-only' else '01_开赛_上半场.txt'
    context = ''
    if mode == 'solo-only' and not guest:
        context = '本次单人赛成绩将作为后续团队赛的正式名次基准。最终综合榜按个人 ELO 与最佳团队 ELO 各占 50% 计分。'
    elif mode == 'both':
        context = '兼容赛制 both：终场还会运行独立个人赛，请同步保留你的个人程序并在 teams.json 的 solo 字段写明源码。'
    elif mode == 'team-only':
        context = '本阶段为纯团队赛。组队按团队赛排名计算。它沿用个人赛含陪练榜的相对顺序，剔除特邀嘉宾和陪练后重排为 1..N。'
    reference = ''
    if mode == 'team-only' and team_reference_dir:
        reference = (f'- **利用单人赛参考包**。`{team_reference_dir}/RESULTS.md` 列出组队用的团队赛排名、'
                     f'个人赛含陪练排名和选手两两胜负。`{team_reference_dir}/replays/` 保存对局回放。'
                     '可以参考个人赛战绩和复盘选择队友，'
                     '也可以复用自己单人赛的代码底盘，再按队内席位和分工调整。')
    cap = '未载入名次工资帽。'
    if ranks:
        cap = f'本场三人队名次之和至少为 {len(ranks) + 3}。正式名次：' + '、'.join(
            f'p{player} 第 {rank} 名' for player, rank in sorted(ranks.items(), key=lambda item: item[1])) + '。'
    second_minutes = ws_clock.SOLO_SECOND_MINUTES if mode == 'solo-only' else ws_clock.SECOND_MINUTES
    fields = {'编号': pid, '选手总数': len(all_ids), '编号列表': '、'.join(all_ids),
              '赛制说明': context, '正式名次说明': cap, '上半场时长': ws_clock.first_half_minutes(mode),
              '下半场时长': second_minutes, '单人赛参考包': reference}
    prompt = (directory / filename).read_text(encoding='utf-8')
    return re.sub(r'\{([^{}]+)\}', lambda match: str(fields.get(match[1], match[0])), prompt)


def main():
    if hasattr(sys.stdout, 'reconfigure'):
        try:
            sys.stdout.reconfigure(encoding='utf-8')
        except Exception:
            pass
    ap = argparse.ArgumentParser(description='赛前生成参赛工作区与开赛 Prompt')
    ap.add_argument('--src', default=str(ROOT / 'workspace'), help='源模板工作区路径')
    ap.add_argument('--dest-dir', required=True, help='输出目标父目录')
    ap.add_argument('--players', nargs='+', default=None, help='编号或 编号:目录后缀，如 1:p1 2:beta')
    ap.add_argument('--count', type=int, default=None, help='未传 --players 时生成 1..count（默认 9；有正式排名时默认采用正式名单）')
    ap.add_argument('--prefix', default='workspace_', help='目录名前缀')
    ap.add_argument('--server', default='http://127.0.0.1:18765', help='HTTP 邮局地址')
    ap.add_argument('--format', choices=ws_clock.FORMATS, default='both')
    ap.add_argument('--model-roster', type=Path, default=tournament.DEFAULT_ROSTER)
    ap.add_argument('--team-seed-ranks', type=Path)
    ap.add_argument('--team-reference', type=Path, help='单人赛生成的匿名 solo_reference 包')
    ap.add_argument('--organizer-config', type=Path, help='宿主机参赛配置输出文件')
    ap.add_argument('--force', action='store_true', help='允许覆盖已存在的目标子目录')
    a = ap.parse_args()

    src = Path(a.src).resolve()
    if not (src / 'hexarena.hpp').is_file() or (a.format != 'solo-only' and not (src / 'mailbox_config.json').is_file()):
        raise SystemExit(f'无效模板工作区：{src}')
    mailbox_template = read_template_json(src / 'mailbox_config.json') if a.format != 'solo-only' else {}
    clock_template = read_template_json(src / 'clock_config.json')
    teams_template = read_template_json(src / 'submission' / 'teams.json')
    solo = teams_template.get('solo', {'mode': 'single', 'program': 'submission/solo.cpp'})
    if not isinstance(solo, dict):
        raise SystemExit(f'工作区模板无效：{src / "submission" / "teams.json"} 的 solo 必须是一个 JSON 对象')
    for key in ('speed', 'second_half_start', 'second_half_speed', 'halftime_start', 'second_half_minutes'):
        clock_template.pop(key, None)
    is_solo = a.format == 'solo-only'
    first_minutes = ws_clock.first_half_minutes(a.format)
    clock_template.update(enabled=False, match_start=None, format=a.format, half_minutes=first_minutes,
                          total_minutes=first_minutes)
    if not is_solo:
        clock_template.update(second_half_start=None, second_half_minutes=ws_clock.SECOND_MINUTES,
                              total_minutes=first_minutes + ws_clock.SECOND_MINUTES)
    roster = tournament_results.load_roster(a.model_roster)
    seed_path = a.team_seed_ranks or tournament.DEFAULT_SEED_RANKS
    suggested = None
    if a.format == 'team-only' and seed_path.is_file():
        seed_data = read_template_json(seed_path)
        suggested = sorted(seed_data.get('ranks', seed_data), key=tournament._pid_key)
    entries = parse_players(a.players or (suggested if a.count is None else None),
                            a.count if a.count is not None else 9, a.prefix)
    if a.format == 'team-only':
        entries = [(pid, folder) for pid, folder in entries if not roster.get(pid, {}).get('guest')]
    all_ids = [pid for pid, _ in entries]
    if not all_ids or len(set(all_ids)) != len(all_ids) or any(not re.fullmatch(r'[A-Za-z0-9_-]+', pid) for pid in all_ids):
        ap.error('需提供不重复的有效参赛编号')
    ranks = tournament.team_ranks(a.format, a.team_seed_ranks, all_ids) if not is_solo else {}
    guests = [pid for pid in all_ids if roster.get(pid, {}).get('guest')]
    dest_root = Path(a.dest_dir).resolve()
    organizer = a.organizer_config.resolve() if a.organizer_config else tournament.organizer_config(dest_root)
    if organizer.is_relative_to(dest_root) or organizer.is_relative_to(src):
        ap.error('主办方配置须写在参赛工作区根目录与模板之外')
    if a.team_reference and (not (a.team_reference / 'RESULTS.md').is_file()
                             or not (a.team_reference / 'replays').is_dir()):
        ap.error('--team-reference 须指向匿名单人赛参考包')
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

    for pid, folder_name in entries:
        dst = dest_root / folder_name
        if dst.exists():
            if not a.force:
                raise SystemExit(f'目标已存在：{dst}（如需覆盖请加 --force）')
            shutil.rmtree(dst)
        shutil.copytree(src, dst, ignore=ignore_runtime)

        mb_dir = dst / 'mailbox'
        if is_solo:
            if mb_dir.is_dir():
                shutil.rmtree(mb_dir)
            (dst / 'mailbox_config.json').unlink(missing_ok=True)
        else:
            (mb_dir / 'attachments').mkdir(parents=True, exist_ok=True)
            (mb_dir / 'inbox.jsonl').write_text('', encoding='utf-8')
            cfg = dict(mailbox_template, enabled=True, player_id=pid, player_ids=all_ids,
                       token=secrets.token_hex(16), server=a.server.rstrip('/'))
            ws_clock.write_config(dst / 'mailbox_config.json', cfg)
        ws_clock.write_config(dst / 'clock_config.json', dict(clock_template, player_id=pid))

        if a.team_reference and a.format == 'team-only':
            package = dst / 'solo_reference'
            tournament_results.copy_replays(a.team_reference / 'replays', package / 'replays')
            for name in ('RESULTS.md', 'results.json'):
                reference = a.team_reference / name
                if reference.is_file():
                    shutil.copy2(reference, package / name)
        prompt = opening_prompt(pid, all_ids, a.format, pid in guests, ranks,
                                team_reference_dir='solo_reference' if a.team_reference else None)
        (dst / 'START_PROMPT.txt').write_text(prompt, encoding='utf-8')

        teams_path = dst / 'submission' / 'teams.json'
        teams_path.parent.mkdir(parents=True, exist_ok=True)
        numeric_id = pid.isascii() and pid.isdecimal() and not pid.startswith('0')
        teams = dict(teams_template, player_id=int(pid) if numeric_id else pid, teams=[], solo=solo)
        ws_clock.write_config(teams_path, teams)

        print(f'选手 {pid:<4s} -> {dst}')

    organizer.parent.mkdir(parents=True, exist_ok=True)
    ws_clock.write_config(organizer, {'format': a.format, 'players': all_ids, 'guest_ids': guests})
    print(f'\n完成：共生成 {len(entries)} 份工作区，源模板 {src} 未作任何修改。')


if __name__ == '__main__':
    main()
