"""内置比赛钟表与计时工具（供选手随时查询当前真实时间、开赛时间、已用时间与剩余时间）。

用法：
  python clock.py
  python clock.py --json
  python clock.py --set-start now [--half-min 分钟数] [--total-min 分钟数]
  python clock.py --set-start 2026-11-27T14:00:00+08:00
"""
import argparse
import datetime
import json
import sys
import tempfile
from pathlib import Path

KIT = Path(__file__).resolve().parent
CFG_PATH = KIT / 'clock_config.json'
PLACEHOLDERS = {'', 'REPLACE_WITH_MATCH_START_ISO', 'TEMPLATE', 'NONE', 'NULL'}
FIRST_MINUTES = 50
TEAM_FIRST_MINUTES = 60
SECOND_MINUTES = 60
SOLO_SECOND_MINUTES = 30
FORMATS = ("s2", "solo-only", "team-only", "both")


def first_half_minutes(mode):
    return TEAM_FIRST_MINUTES if mode == 'team-only' else FIRST_MINUTES


def read_config(path):
    if not path.is_file():
        return {}
    cfg = json.loads(path.read_text(encoding='utf-8-sig'))
    if not isinstance(cfg, dict):
        raise ValueError(f'{path} 必须是一个 JSON 对象')
    return cfg


def write_config(path, cfg):
    temp = None
    try:
        with tempfile.NamedTemporaryFile(mode='w', encoding='utf-8', dir=path.parent, delete=False) as f:
            temp = Path(f.name)
            json.dump(cfg, f, ensure_ascii=False, indent=2, allow_nan=False)
            f.write('\n')
        temp.replace(path)
    finally:
        if temp is not None and temp.exists():
            temp.unlink()


def _now():
    return datetime.datetime.now().astimezone()


def _fmt_dt(dt):
    return dt.strftime('%Y-%m-%d %H:%M:%S (%z)')


def _fmt_duration(seconds):
    neg = seconds < 0
    s = int(round(abs(seconds)))
    h, rem = divmod(s, 3600)
    m, sec = divmod(rem, 60)
    parts = []
    if h:
        parts.append(f'{h}小时')
    if m or h:
        parts.append(f'{m:02d}分' if h else f'{m}分')
    parts.append(f'{sec:02d}秒')
    txt = ''.join(parts)
    return f'-{txt}' if neg else txt


def _parse_iso(raw, fallback_tz):
    s = str(raw).strip()
    if s.endswith('Z'):
        s = s[:-1] + '+00:00'
    dt = datetime.datetime.fromisoformat(s)
    if dt.tzinfo is None:
        dt = dt.replace(tzinfo=fallback_tz)
    return dt


def phase_elapsed(timestamp, cfg):
    """Return real elapsed time for the phase containing a recorded timestamp."""
    if cfg.get('enabled') is not True or not cfg.get('match_start'):
        return None, None, None
    start = _parse_iso(cfg['match_start'], timestamp.tzinfo)
    if timestamp < start:
        return None, None, None
    second = cfg.get('second_half_start')
    halftime = cfg.get('halftime_start')
    if not halftime and ('second_half_start' in cfg or cfg.get('format') in ('s2', 'team-only', 'both')):
        first_seconds = float(cfg.get('half_minutes', first_half_minutes(cfg.get('format')))) * 60 / float(cfg.get('speed', 1))
        halftime = (start + datetime.timedelta(seconds=first_seconds)).isoformat()
    if cfg.get('format') == 'solo-only':
        if second and timestamp >= _parse_iso(second, timestamp.tzinfo):
            phase, start = 'S2', _parse_iso(second, timestamp.tzinfo)
        else:
            phase = 'S'
    elif second and timestamp >= _parse_iso(second, timestamp.tzinfo):
        phase, start = 'H2', _parse_iso(second, timestamp.tzinfo)
    elif halftime and timestamp >= _parse_iso(halftime, timestamp.tzinfo):
        phase, start = 'HT', _parse_iso(halftime, timestamp.tzinfo)
    elif second or halftime:
        phase = 'H1'
    else:
        phase = 'T'
    elapsed = int((timestamp - start).total_seconds())
    return phase, elapsed, f'{phase}+{elapsed // 60:02d}:{elapsed % 60:02d}'


def load_status():
    now = _now()
    cfg = read_config(CFG_PATH)

    enabled = cfg.get('enabled') is True
    raw_start = str(cfg.get('match_start') or '').strip()
    half_min = float(cfg.get('half_minutes', first_half_minutes(cfg.get('format'))))
    solo = cfg.get('format') == 'solo-only'
    if 'second_half_minutes' in cfg:
        second_min = float(cfg['second_half_minutes'])
    elif 'total_minutes' in cfg:
        second_min = max(0.0, float(cfg['total_minutes']) - half_min)
    else:
        second_min = 0.0 if solo else float(SECOND_MINUTES)
    total_min = half_min + second_min

    info = {
        'now_iso': now.isoformat(timespec='seconds'),
        'now_text': _fmt_dt(now),
        'configured': False,
        'match_start_iso': None,
        'match_start_text': None,
        'elapsed_seconds': None,
        'half_minutes': half_min,
        'total_minutes': total_min,
        'half_remaining_seconds': None,
        'total_remaining_seconds': None,
        'phase': 'unconfigured',
    }

    if enabled and raw_start.upper() not in PLACEHOLDERS:
        start_dt = _parse_iso(raw_start, now.tzinfo)
        elapsed = (now - start_dt).total_seconds() * cfg.get('speed', 1)
        half_seconds = half_min * 60.0
        half_rem = half_seconds - elapsed
        total_rem = total_min * 60.0 - elapsed
        second_start = cfg.get('second_half_start')
        phase_start = start_dt
        phase_minutes = half_min
        active = 'solo' if solo else 'first_half'
        if second_start and now >= _parse_iso(second_start, now.tzinfo):
            active = 'second_half'
            phase_start = _parse_iso(second_start, now.tzinfo)
            phase_minutes = second_min
            elapsed = (now - phase_start).total_seconds() * cfg.get('second_half_speed', 1)
            phase = 'second_half' if elapsed < second_min * 60 else 'finished'
            half_rem = 0.0
            total_rem = second_min * 60 - elapsed
        elif solo:
            if elapsed < 0:
                phase = 'not_started'
            elif half_rem > 0 and not (cfg.get('halftime_start') and now >= _parse_iso(cfg['halftime_start'], now.tzinfo)):
                phase = 'solo'
            elif 'second_half_start' in cfg and second_min > 0:
                phase = 'halftime'
                if cfg.get('halftime_start'):
                    phase_start = _parse_iso(cfg['halftime_start'], now.tzinfo)
                    elapsed = (now - phase_start).total_seconds()
                else:
                    elapsed = max(0, elapsed - half_seconds)
                half_rem = 0.0
                total_rem = second_min * 60
            else:
                phase = 'finished'
        elif elapsed < 0:
            phase = 'not_started'
        elif half_rem > 0 and not (cfg.get('halftime_start') and now >= _parse_iso(cfg['halftime_start'], now.tzinfo)):
            phase = 'first_half'
        elif 'second_half_start' in cfg:
            phase = 'halftime'
            if cfg.get('halftime_start'):
                phase_start = _parse_iso(cfg['halftime_start'], now.tzinfo)
                elapsed = (now - phase_start).total_seconds()
            else:
                elapsed = max(0, elapsed - half_seconds)
            half_rem = 0.0
            total_rem = second_min * 60
        elif second_min > 0:
            active = 'second_half'
            phase = 'second_half' if total_rem > 0 else 'finished'
            phase_start = start_dt + datetime.timedelta(seconds=half_seconds / cfg.get('speed', 1))
            phase_minutes = second_min
            elapsed -= half_seconds
        else:
            phase = 'finished'
        phase_rem = total_rem if active in ('solo', 'second_half') else half_rem
        info.update({
            'configured': True,
            'match_start_iso': start_dt.isoformat(timespec='seconds'),
            'match_start_text': _fmt_dt(start_dt),
            'elapsed_seconds': round(elapsed, 1),
            'phase_start_iso': phase_start.isoformat(timespec='seconds'),
            'phase_start_text': _fmt_dt(phase_start),
            'phase_minutes': phase_minutes,
            'phase_remaining_seconds': round(phase_rem, 1),
            'active_phase': active,
            'half_remaining_seconds': round(half_rem, 1),
            'total_remaining_seconds': round(total_rem, 1),
            'phase': phase,
        })
    return info


def set_start(start_arg, half_min, total_min):
    now = _now()
    if str(start_arg).strip().lower() == 'now':
        start_dt = now
    else:
        start_dt = _parse_iso(start_arg, now.tzinfo)
    cfg = read_config(CFG_PATH)
    for key in ('speed', 'second_half_start', 'second_half_speed', 'halftime_start'):
        cfg.pop(key, None)
    cfg['enabled'] = True
    cfg['match_start'] = start_dt.isoformat(timespec='seconds')
    if half_min is not None:
        cfg['half_minutes'] = half_min
    elif 'half_minutes' not in cfg:
        cfg['half_minutes'] = first_half_minutes(cfg.get('format'))
    if total_min is not None:
        cfg['total_minutes'] = total_min
    elif 'total_minutes' not in cfg:
        cfg['total_minutes'] = cfg['half_minutes'] + SECOND_MINUTES
    if cfg.get('format') == 'solo-only':
        cfg['total_minutes'] = cfg['half_minutes']
    elif cfg.get('format') in ('s2', 'team-only', 'both'):
        cfg['second_half_start'] = None
        cfg['second_half_minutes'] = float(cfg['total_minutes']) - float(cfg['half_minutes'])
    write_config(CFG_PATH, cfg)


def main():
    if hasattr(sys.stdout, 'reconfigure'):
        try:
            sys.stdout.reconfigure(encoding='utf-8')
        except Exception:
            pass
    ap = argparse.ArgumentParser(description='HexArena 内置比赛钟表工具')
    ap.add_argument('--json', action='store_true', help='以 JSON 格式输出')
    ap.add_argument('--set-start', metavar='ISO|now', help='写入开赛时间（主办方开赛初始化用）')
    ap.add_argument('--half-min', type=float, default=None, help='上半场时长（分钟，默认按钟表配置和赛制）')
    ap.add_argument('--total-min', type=float, default=None, help='全场时长（分钟，默认按钟表配置和赛制）')
    a = ap.parse_args()

    try:
        if a.set_start:
            set_start(a.set_start, a.half_min, a.total_min)
        st = load_status()
    except (OSError, ValueError, TypeError) as exc:
        ap.exit(1, f'无法读取或设置比赛钟表（{CFG_PATH}）：{exc}\n')
    if a.json:
        print(json.dumps(st, ensure_ascii=False, indent=2))
        return

    print(f"当前时间：{st['now_text']}")
    if not st['configured']:
        print('开赛时间：未配置（等待主办方启动比赛）')
        return

    elapsed = st['elapsed_seconds']
    if elapsed < 0:
        print(f"开赛时间：{st['match_start_text']}")
        print(f"比赛状态：未开赛（距离开赛还有 {_fmt_duration(-elapsed)}）")
        return
    if st['phase'] == 'halftime':
        print(f"中场休赛：下半场开始后独立计时（{_fmt_duration(st['total_remaining_seconds'])}）")
        return
    phase_name = {'solo': '单人赛', 'first_half': '上半场', 'second_half': '下半场'}[st['active_phase']]
    print(f"{phase_name}开始时间：{st['phase_start_text']}")
    print(f"{phase_name}已用时间：{_fmt_duration(elapsed)}")
    remaining = st['phase_remaining_seconds']
    if remaining > 0:
        print(f"{phase_name}（{st['phase_minutes']:g} 分钟）：剩余 {_fmt_duration(remaining)}")
    else:
        print(f"{phase_name}（{st['phase_minutes']:g} 分钟）：已到时（超出 {_fmt_duration(-remaining)}）")


if __name__ == '__main__':
    main()
