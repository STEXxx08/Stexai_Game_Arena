"""HexArena 3v3 文本回放复盘工具（只列事实，不做分析或建议）。仅依赖 Python 标准库。

用法：
  python replay.py info   FILE
  python replay.py events FILE [-t 类型,...] [--unit A1|B2|A|B|0..5] [--from N] [--to M] [--page K] [--all]
  python replay.py state  FILE T
  python replay.py around FILE TARGET [--tick] [-b 15] [-a 5]
  python replay.py unit   FILE P [--from N] [--to M] [--every K] [--page K]
  python replay.py series SERIES_JSON
  python replay.py commands FILE [--slot P] [--from N] [--to M] [--cmd-type N] [--result N] [--reason CODE]
  python replay.py stats FILE [--view basic|advanced]
"""
import argparse
import json
import sys
from pathlib import Path

PAGE = 40
BODY_NAMES = {0: '大', 1: '中', 2: '小'}
WEP_NAMES = {0: '能量弹', 1: '狙击', 2: '刀', 3: '法杖'}
MOVE_NAMES = {0: '冲刺', 1: '隐匿', 2: '疾行'}
DEF_NAMES = {0: '偏转', 1: '护盾', 2: '生长'}
ULT_NAMES = {0: '激光', 1: '死宣', 2: '鬼魅', 3: '祝福'}
WINDUP_NAMES = {
    0: '无', 1: '刀主', 2: '刀副', 3: '狙击主', 4: '狙击副',
    5: '陷阱', 6: '激光', 7: '死宣', 8: '鬼魅', 9: '双重射击二枪',
}
PROJ_NAMES = {0: '能量弹', 1: '狙击弹', 2: '穿透狙击', 3: '死亡宣告', 4: '过载能量弹', 5: '高能能量弹'}
FLAG_NAMES = [
    (0, '晕'), (1, '蓄'), (2, '僵'), (3, '冲'), (4, '偏'),
    (5, '隐'), (6, '无敌'), (7, '霸体'), (8, '锁血'), (9, '生长'),
    (10, '鬼魅'), (11, '加速'), (12, '过载'), (13, '双枪'), (14, '强击'), (15, '缓'),
]
DEFAULT_EV_TYPES = {'kill', 'wiped', 'ult', 'item', 'trap', 'phantom', 'score', 'fault'}

# Column order follows dev/arena.cpp and DamageSource in dev/hexarena.hpp.
DAMAGE_LABELS = ('能量弹', '狙击', '利刃', '陷阱', '致命激光', '死亡宣告', '其他')
HIT_LABELS = ('武器/死宣命中', '弹道被偏转', '弹道撞墙', '弹道超程', '技能落空', '前摇规避（防守方）')
ADV_FIELDS = ('grievous_heal_blocked', 'slow_weighted_t', 'potential_dmg_evaded', 'zone_hold_t',
              'zone_suppress_dmg', 'zone_suppress_kills', 'hp_item_picks', 'sp_item_picks', 'item_value_gained',
              'death_intercept_saved', 'ally_shield_absorbed', 'bless_dmg_saved', 'bless_lethal_saves')
STAT_COLUMNS = {'DMG_SRC': ('damage_sources', 7, 7), 'HIT_STAT': ('hit_stats', 6, 6), 'ADV_STAT': ('advanced_stats', 9, 13)}
COMMANDS = ('none', 'move', 'primary', 'secondary', 'skill', 'move_skill', 'def_skill', 'ult')
COMMAND_LABELS = ('空操作', '移动', '主武器', '副武器', '武器技能', '位移技能', '防御技能', '大招')
RESULTS = ('executed', 'canceled', 'whiffed', 'rejected')
RESULT_LABELS = ('执行成功', '取消', '落空', '拒绝')
REASON_LABELS = {
    'cancel_by_move': '移动取消前摇', 'cancel_by_stun': '眩晕取消前摇',
    'cancel_by_action': '其他动作取消', 'cancel_by_death': '死亡取消',
    'heal_target_full': '治疗目标已满血', 'heal_target_dead': '治疗目标已阵亡',
    'heal_out_of_range': '治疗目标超出射程', 'out_of_range': '超出射程',
    'wall_hit': '弹道撞墙', 'deflected': '弹道被偏转', 'whiff_no_hit': '未命中',
}
LOADOUT_FIELDS = '体型/主武器/副武器/位移/防御/大招'


def pname(p):
    if p < 0 or p > 5:
        return str(p)
    return f"{'AB'[p // 3]}{p % 3 + 1}"


def parse_unit_arg(s):
    s = str(s).strip().upper()
    if s in ('A1', 'A2', 'A3', 'B1', 'B2', 'B3'):
        return ('A', 'B').index(s[0]) * 3 + int(s[1]) - 1
    p = int(s)
    if 0 <= p <= 5:
        return p
    raise ValueError(f'无效角色编号：{s}（可用 A1..A3, B1..B3 或 0..5）')


def parse_unit_filter(s):
    u = str(s).strip().upper()
    if u == 'A':
        return {0, 1, 2}
    if u == 'B':
        return {3, 4, 5}
    return {parse_unit_arg(u)}


def fmt_loadout(lo):
    b, mw, sw, mv, df, ul = lo
    return (f"{BODY_NAMES.get(b, b)} "
            f"{WEP_NAMES.get(mw, mw)}/{WEP_NAMES.get(sw, sw)} "
            f"{MOVE_NAMES.get(mv, mv)} {DEF_NAMES.get(df, df)} {ULT_NAMES.get(ul, ul)}")


def fmt_flags(fl):
    tags = [name for bit, name in FLAG_NAMES if fl & (1 << bit)]
    return ','.join(tags) if tags else '-'


def fmt_deg(mdeg):
    return f"{mdeg / 1000:.1f}°"


def fmt_event(ev):
    t, kind, a, b, c, d = ev
    if kind == 'kill':
        kstr = f"{pname(a)}({a})" if a >= 0 else "环境/未知"
        return f"t={t:4d} [击杀] {kstr} 击杀 {pname(b)} | 赏金+{c} 团队+{d}分"
    if kind == 'wiped':
        return f"t={t:4d} [团灭] {'A' if a == 0 else 'B'}队全灭，全队 +15 SP"
    if kind == 'item':
        it = '生命道具' if b == 0 else '充能道具'
        return f"t={t:4d} [道具] {pname(a)} 拾取 {it}"
    if kind == 'ult':
        uname = ULT_NAMES.get(b, str(b))
        detail = f"朝向 {fmt_deg(c)}" if b == 0 else f"目标 {pname(c)}"
        return f"t={t:4d} [大招] {pname(a)} 释放 {uname} ({detail})"
    if kind == 'trap':
        return f"t={t:4d} [陷阱] {pname(a)} 陷阱引爆于 ({b},{c}) 命中 {d} 人"
    if kind == 'slice':
        emp = '强力击' if c else '普通挥刀'
        return f"t={t:4d} [挥刀] {pname(a)} {emp} 朝向 {fmt_deg(b)}"
    if kind == 'heal':
        return f"t={t:4d} [治疗] {pname(a)} -> {pname(b)} +{c / 100:.1f} HP"
    if kind == 'phantom':
        res = '成功' if c else '失败(返还60SP)'
        return f"t={t:4d} [鬼魅] {pname(a)} -> {pname(b)} {res}"
    if kind == 'deflect':
        return f"t={t:4d} [偏转] {pname(a)} 偏转 {PROJ_NAMES.get(b, b)}"
    if kind == 'score':
        return f"t={t:4d} [占点得分] {'A' if a == 0 else 'B'}队总分 -> {b}"
    if kind == 'skill':
        return f"t={t:4d} [小技能] {pname(a)} {WEP_NAMES.get(b, b)}小技能"
    if kind == 'move_s':
        return f"t={t:4d} [位移] {pname(a)} {MOVE_NAMES.get(b, b)} dir={fmt_deg(c)}"
    if kind == 'def_s':
        return f"t={t:4d} [防御] {pname(a)} {DEF_NAMES.get(b, b)} arg={c}"
    if kind == 'shot':
        slot = '主' if d else '副'
        return f"t={t:4d} [射击] {pname(a)} {slot}武器 {PROJ_NAMES.get(b, b)} 朝向 {fmt_deg(c)}"
    if kind == 'windup':
        wn = WINDUP_NAMES.get(b, str(b))
        if b == 5:
            extra = f"落点({c},{d})"
        elif b in (7, 8):
            extra = f"目标 {pname(c)}"
        else:
            extra = f"朝向 {fmt_deg(c)}"
        return f"t={t:4d} [前摇] {pname(a)} {wn} {extra}"
    if kind == 'crit':
        return f"t={t:4d} [背刺] {pname(a)} -> {pname(b)} 实伤 {c / 100:.1f}"
    if kind == 'fault':
        return f"t={t:4d} [故障] {pname(a)} {b}: {c}"
    return f"t={t:4d} [{kind}] {a} {b} {c} {d}"


class Replay:
    def __init__(self, path):
        self.path = Path(path)
        self.version = 1
        self.version = 1
        self.mode = 'classic'
        self.seed = 0
        self.steps = 0
        self.cfg = {}
        self.map_data = {}
        self.limits = ''
        self.init_players = [None] * 6
        self.draft_swap = (-1, -1)
        self.series_meta = None
        self.draft_details = {}
        self.players = [{'name': pname(p), 'loadout': [1, 0, 1, 0, 1, 0]} for p in range(6)]
        self.states = {}
        self.projs = {}
        self.events = []
        self.faults = []
        self.stats = {}
        self.damage_sources = {}
        self.hit_stats = {}
        self.advanced_stats = {}
        self.commands = []
        self.team_stats = {}
        self.end = None
        self.carts = {}
        self.half_players = [{}, {}]
        self.half_tick = 0
        self.payload_result = None
        self.sites = {}
        self.repairs = {}
        self.notices = []
        self.crowns = {}
        self.mortars = {}

        raw = self.path.read_bytes()
        for bl in raw.split(b'\n'):
            line = bl.decode('utf-8', errors='replace').rstrip('\r')
            if not line:
                continue
            self._parse_line(line)

    def _parse_line(self, line):
        if line.startswith('HEXARENA-REPLAY'):
            ps = line.split()
            self.version = int(ps[1])
            self.mode = ps[2] if len(ps) > 2 else 'classic'
        elif line.startswith('CFG '):
            for kv in line[4:].split():
                if '=' in kv:
                    k, v = kv.split('=', 1)
                    self.cfg[k] = int(v)
        elif line.startswith('SEED '):
            self.seed = int(line.split()[1])
        elif line.startswith('STEPS '):
            self.steps = int(line.split()[1])
        elif line.startswith('MAP_JSON '):
            self.map_data = json.loads(line[9:])
        elif line.startswith('INIT_PLAYER '):
            ps = line.split()
            slot = int(ps[1])
            self.init_players[slot] = [int(x) for x in ps[4:10]]
        elif line.startswith('DRAFT_SWAP '):
            ps = line.split()
            self.draft_swap = tuple(int(x) for x in ps[1:])
        elif line.startswith('SERIES_META '):
            _, series_id, round_idx, n_games, swap_sides, prev_a, prev_b = line.split()
            self.series_meta = dict(series_id=int(series_id), round_idx=int(round_idx), n_games=int(n_games),
                                    swap_sides=bool(int(swap_sides)), prev_score=(int(prev_a), int(prev_b)))
        elif line.startswith('DRAFT_DETAIL '):
            _, team, slot, ruling, candidates, requests = line.split(maxsplit=5)
            self.draft_details[int(team)] = dict(
                swapped_slot=int(slot), adjudication=ruling,
                candidates=[] if candidates == '-' else [int(p) for p in candidates.split(',')],
                requests=json.loads(requests),
            )
        elif line.startswith('PLAYER '):
            ps = line.split(maxsplit=10)
            slot = int(ps[1])
            self.players[slot] = {
                'name': ps[10] if len(ps) > 10 else pname(slot),
                'loadout': [int(x) for x in ps[4:10]],
            }
        elif line.startswith('LIMITS '):
            self.limits = line[7:].strip()
        elif line.startswith('S '):
            segs = line.split(' | ')
            hdr = [int(x) for x in segs[0].split()[1:]]
            t = hdr[0]
            units = []
            for p in range(6):
                v = [int(x) for x in segs[p + 1].split()]
                units.append({
                    'x': v[0], 'y': v[1], 'dir': v[2], 'hp': v[3], 'max_hp': v[4],
                    'shield': v[5], 'sp': v[6], 'alive': v[7], 'respawn_t': v[8],
                    'flags': v[9], 'laser_t': v[10], 'laser_dir': v[11], 'bounty': v[12],
                    'deflect_dir': v[13] if len(v) > 13 else v[2],
                })
                optional = ('windup_kind', 'windup_t', 'recovery_t', 'cd_main', 'cd_sub', 'cd_skill',
                            'cd_move', 'cd_def', 'windup_arg0', 'kills', 'deaths', 'assists')
                units[-1].update(dict.fromkeys(optional, 0))
                units[-1].update(zip(optional, v[14:]))
            self.states[t] = {
                't': t, 'score': (hdr[1], hdr[2]), 'zone_owner': hdr[3], 'zone_prog': hdr[4],
                'hp_on': hdr[5], 'hp_timer': hdr[6], 'sp_on': hdr[7], 'sp_timer': hdr[8],
                'units': units,
            }
        elif line.startswith('P '):
            ps = line.split()
            t = int(ps[1])
            self.projs.setdefault(t, []).append({
                'id': int(ps[2]), 'owner': int(ps[3]), 'team': int(ps[4]),
                'kind': int(ps[5]), 'x': int(ps[6]), 'y': int(ps[7]),
                'vx': int(ps[8]), 'vy': int(ps[9]), 'radius': int(ps[10]),
            })
        elif line.startswith('EV '):
            ps = line.split()
            self.events.append((int(ps[1]), ps[2], int(ps[3]), int(ps[4]), int(ps[5]), int(ps[6])))
        elif line.startswith('F '):
            ps = line.split(maxsplit=4)
            self.faults.append((int(ps[1]), int(ps[2]), ps[3], ps[4] if len(ps) > 4 else ''))
        elif line.startswith('C '):
            ps = line.split(maxsplit=8)
            self.commands.append((*map(int, ps[1:8]), ps[8]))
        elif line.startswith('STAT '):
            ps = line.split()
            p = int(ps[1])
            self.stats[p] = {
                'dmg_dealt': int(ps[2]), 'dmg_taken': int(ps[3]), 'heal_done': int(ps[4]),
                'stun_t': int(ps[5]), 'slow_t': int(ps[6]),
                'kills': int(ps[7]), 'deaths': int(ps[8]), 'assists': int(ps[9]),
            }
        elif line.partition(' ')[0] in STAT_COLUMNS:
            tag, slot, *values = line.split()
            attr, min_count, full_count = STAT_COLUMNS[tag]
            if not (min_count <= len(values) <= full_count):
                raise ValueError(f'{tag} 席位 {slot} 应有 {min_count}..{full_count} 个指标')
            parsed = [int(v) for v in values] + [0] * (full_count - len(values))
            getattr(self, attr)[int(slot)] = tuple(parsed)
        elif line.startswith('TEAM_STAT '):
            ps = line.split()
            tm = int(ps[1])
            self.team_stats[tm] = {
                'kill_score': int(ps[2]), 'zone_score': int(ps[3]),
                'hp_items': int(ps[4]), 'sp_items': int(ps[5]),
            }
        elif line.startswith('HALF_PLAYER '):
            half, slot, *lo = map(int, line.split()[1:])
            self.half_players[half][slot] = lo
        elif line.startswith('HALF_SWAP '):
            self.half_tick = int(line.split()[1])
        elif line.startswith('PAYLOAD_RESULT '):
            self.payload_result = tuple(map(int, line.split()[1:]))
            self.half_tick = self.payload_result[-1]
        elif line.startswith('CART '):
            ps = line.split()
            t = int(ps[1])
            self.carts[t] = {
                'x': int(ps[2]), 'y': int(ps[3]), 'progress': int(ps[4]), 'best': int(ps[5]),
                'atk_cnt': int(ps[6]), 'def_cnt': int(ps[7]), 'finished': int(ps[8]), 'slow_t': int(ps[11]) if len(ps)>11 else 0,
            }
        elif line.startswith('REPAIR '):
            tick, actor, pad, elapsed, total = map(int, line.split()[1:])
            self.repairs.setdefault(tick, {})[actor] = dict(pad=pad, elapsed=elapsed, total=total)
        elif line.startswith('SITE '):
            ps = line.split()
            t, sid = int(ps[1]), int(ps[2])
            self.sites.setdefault(t, {})[sid] = {'hp': int(ps[3]), 'ready': int(ps[4]), 'owner': int(ps[5]), 'heading': int(ps[7]) if len(ps)>7 else None, 'generation': int(ps[8]) if len(ps)>8 else None}
        elif line.startswith('NOTICE '):
            ps = line.split()
            self.notices.append({
                'tick': int(ps[1]), 'phase': int(ps[2]), 'x': int(ps[3]), 'y': int(ps[4]),
                'radius': int(ps[5]), 'who': int(ps[6]),
            })
        elif line.startswith('CROWN '):
            ps = line.split()
            t = int(ps[1])
            self.crowns[t] = {
                'x': int(ps[2]), 'y': int(ps[3]), 'holder': int(ps[4]),
                'scores': (int(ps[5]), int(ps[6]), int(ps[7])),
                'hold': (int(ps[8]), int(ps[9]), int(ps[10])),
            }
        elif line.startswith('MORTAR '):
            ps = line.split()
            t = int(ps[1])
            self.mortars[t] = {
                'state': int(ps[2]), 'hp': int(ps[3]), 'cd_left': int(ps[4]),
                'owner': int(ps[5]), 'x': int(ps[6]), 'y': int(ps[7]), 'radius': int(ps[8]),
            }
        elif line.startswith('END '):
            ps = line.split()
            if self.mode == 'crown' and len(ps) >= 5:
                self.end = (int(ps[1]), int(ps[2]), int(ps[3]), ps[4])
            else:
                self.end = (int(ps[1]), int(ps[2]), ps[3] if len(ps) > 3 else '')

    def get_team_stats(self):
        if 0 in self.team_stats and 1 in self.team_stats:
            return self.team_stats
        ts = {
            0: {'kill_score': 0, 'zone_score': 0, 'hp_items': 0, 'sp_items': 0},
            1: {'kill_score': 0, 'zone_score': 0, 'hp_items': 0, 'sp_items': 0},
        }
        for _t, kind, a, b, _c, d in self.events:
            if kind == 'kill':
                atk_team = 1 - (b // 3)
                ts[atk_team]['kill_score'] += d
            elif kind == 'score' and a in (0, 1):
                ts[a]['zone_score'] += 1
            elif kind == 'item':
                tm = 0 if a < 3 else 1
                if b == 0:
                    ts[tm]['hp_items'] += 1
                else:
                    ts[tm]['sp_items'] += 1
        return ts


def inside_hex(x, y, hex_h=86600):
    if abs(y) > hex_h:
        return False
    return (866 * abs(x) + 500 * abs(y)) <= 86600000


def render_minimap(rep, st):
    W, H = 47, 23
    hex_r = rep.map_data.get('hex_r', 100000)
    hex_h = rep.map_data.get('hex_h', 86600)
    zone = rep.map_data.get('zone', {'x': 0, 'y': 0, 'r': 18000})
    walls = rep.map_data.get('walls', [])
    waters = rep.map_data.get('waters', [])
    items = rep.map_data.get('items', [{'kind': 0, 'x': -54000, 'y': 0}, {'kind': 1, 'x': 54000, 'y': 0}])

    grid = []
    for row in range(H):
        wy = hex_h - (row + 0.5) * (2 * hex_h / H)
        line = []
        for col in range(W):
            wx = -hex_r + (col + 0.5) * (2 * hex_r / W)
            if not inside_hex(wx, wy, hex_h):
                line.append(' ')
                continue
            ch = '.'
            dxz = wx - zone['x']
            dyz = wy - zone['y']
            if dxz * dxz + dyz * dyz <= zone['r'] * zone['r']:
                ch = 'o'
            for wt in waters:
                if wt[0] <= wx <= wt[2] and wt[1] <= wy <= wt[3]:
                    ch = '~'
                    break
            for wl in walls:
                if wl[0] <= wx <= wl[2] and wl[1] <= wy <= wl[3]:
                    ch = '#'
                    break
            line.append(ch)
        grid.append(line)

    def to_rc(x, y):
        c = int((x + hex_r) / (2 * hex_r) * W)
        r = int((hex_h - y) / (2 * hex_h) * H)
        return max(0, min(H - 1, r)), max(0, min(W - 1, c))

    for it in items:
        r, c = to_rc(it['x'], it['y'])
        active = st['hp_on'] if it['kind'] == 0 else st['sp_on']
        grid[r][c] = ('H' if active else 'h') if it['kind'] == 0 else ('S' if active else 's')

    for p, u in enumerate(st['units']):
        if not u['alive']:
            continue
        r, c = to_rc(u['x'], u['y'])
        grid[r][c] = str(p + 1)

    lines = ['  [俯视小地图: 上=B(+Y) 下=A(-Y) | 1..3=A1..A3 4..6=B1..B3 | #墙 ~水 o占区 H/S道具]']
    for row in grid:
        lines.append('  ' + ''.join(row))
    return '\n'.join(lines)


def cmd_info(rep, _a):
    s0, s1 = (rep.end[0], rep.end[1]) if rep.end else rep.states.get(max(rep.states), {}).get('score', (0, 0))
    dig = rep.end[2] if rep.end else '-'
    max_t = max(rep.states) if rep.states else rep.steps
    print(f"回放: {rep.path}  |  种子: {rep.seed}  |  总刻数: {max_t}/{rep.steps}  |  限额: {rep.limits or '-'}")
    if rep.payload_result:
        winner, ba, fa, sa, bb, fb, sb, _ = rep.payload_result
        print(f"峰值进度 A {ba} : {bb} B  |  防守分 A {sa} : {sb} B  |  结果 { {-1:'平局',0:'A 胜',1:'B 胜'}[winner]}  |  digest: {dig}")
        for half, finish in enumerate((fa, fb)):
            print(('上半场 A 攻 B 守' if not half else '下半场 B 攻 A 守') +
                  (f'  到站 {finish / 20:.2f}s' if finish >= 0 else '  未到站'))
            for p, lo in sorted(rep.half_players[half].items()):
                print(f"  {pname(p)} {rep.players[p]['name']}  {fmt_loadout(lo)}")
        for tm, stats in rep.team_stats.items():
            print(f"{'AB'[tm]}队  生命道具 {stats['hp_items']} 次  充能道具 {stats['sp_items']} 次")
    else:
        print(f"终局比分: A {s0} : {s1} B  |  digest: {dig}")
        print(f"BP换人: A队={pname(rep.draft_swap[0]) if rep.draft_swap[0] >= 0 else '无'}  "
              f"B队={pname(rep.draft_swap[1]) if rep.draft_swap[1] >= 0 else '无'}")

        ts = rep.get_team_stats()
        print('\n双方得分结构与道具拾取:')
        for tm, tot in ((0, s0), (1, s1)):
            t = ts[tm]
            ks, zs = t['kill_score'], t['zone_score']
            denom = max(1, ks + zs)
            print(f"  {'A' if tm == 0 else 'B'}队 (总 {tot:3d}): 击杀得分 {ks:3d} ({ks * 100.0 / denom:4.1f}%)  "
                  f"占点得分 {zs:3d} ({zs * 100.0 / denom:4.1f}%)  |  生命道具 {t['hp_items']:2d} 次  充能道具 {t['sp_items']:2d} 次")

    act_cnt = [{k: 0 for k in ('shot', 'slice', 'skill', 'ult', 'crit')} for _ in range(6)]
    for _t, kind, a, _b, _c, _d in rep.events:
        if 0 <= a < 6:
            if kind in act_cnt[a]:
                act_cnt[a][kind] += 1
            elif kind == 'trap':
                act_cnt[a]['skill'] += 1

    print('\n整局累计（两半场合计）' if rep.payload_result else '\n角色配装与数据统计:')
    print(f"{'槽位':<4s} {'名称':<18s} {'上场半场' if rep.payload_result else '最终配装':<28s} {'K/D/A':<9s} {'伤害':>7s} {'承伤':>7s} {'治疗':>6s} {'射/刀/技/大/背刺':<17s} {'故障':>4s}")
    for p in range(6):
        pl = rep.players[p]
        st = rep.stats.get(p, {})
        kda = f"{st.get('kills', 0)}/{st.get('deaths', 0)}/{st.get('assists', 0)}"
        fcnt = sum(1 for f in rep.faults if f[1] == p)
        ac = act_cnt[p]
        acts_s = f"{ac['shot']}/{ac['slice']}/{ac['skill']}/{ac['ult']}/{ac['crit']}"
        init_tag = ''
        if rep.mode == 'payload' and not rep.payload_result and p == 5:
            continue
        if not rep.payload_result and rep.init_players[p] and rep.init_players[p] != pl['loadout']:
            init_tag = f" (初:{fmt_loadout(rep.init_players[p])})"
        field = ('、'.join('上下'[h] for h in range(2) if p in rep.half_players[h])
                 if rep.payload_result else fmt_loadout(pl['loadout']))
        print(f"{pname(p):<4s} {pl['name']:<18s} {field:<28s} "
              f"{kda:<9s} {st.get('dmg_dealt', 0) / 100:7.1f} {st.get('dmg_taken', 0) / 100:7.1f} "
              f"{st.get('heal_done', 0) / 100:6.1f} {acts_s:<17s} {fcnt:4d}{init_tag}")

    if rep.faults:
        print(f"\n故障记录 ({len(rep.faults)} 条):")
        for t, p, kind, detail in rep.faults[:30]:
            print(f"  t={t:4d} {pname(p)} [{kind}] {detail}")
        if len(rep.faults) > 30:
            print(f"  ... 共 {len(rep.faults)} 条，可用 events -t fault --all 查看")

    key_evs = [e for e in rep.events if e[1] in ('kill', 'wiped')]
    print(f"\n击杀/团灭摘要 ({len(key_evs)} 条):")
    for e in key_evs[:30]:
        print('  ' + fmt_event(e))
    if len(key_evs) > 30:
        print(f"  ... 共 {len(key_evs)} 条，可用 events -t kill,wiped --all 查看")


def cmd_events(rep, a):
    all_evs = list(rep.events) + [(t, 'fault', p, kind, detail, 0) for (t, p, kind, detail) in rep.faults]
    all_evs.sort(key=lambda x: x[0])

    if a.types:
        ts = {x.strip().lower() for x in a.types.split(',') if x.strip()}
        want_all = 'all' in ts
    else:
        ts = DEFAULT_EV_TYPES
        want_all = False

    unit_filter = parse_unit_filter(a.player) if a.player is not None else None
    filtered = []
    for ev in all_evs:
        t, kind, x0, x1, _x2, _x3 = ev
        if not want_all and kind not in ts:
            continue
        if a.from_t is not None and t < a.from_t:
            continue
        if a.to_t is not None and t > a.to_t:
            continue
        if unit_filter is not None:
            involved = {x0}
            if kind in ('kill', 'heal', 'phantom', 'crit') and isinstance(x1, int):
                involved.add(x1)
            if not (involved & unit_filter):
                continue
        filtered.append(ev)

    total = len(filtered)
    if a.all_items:
        lo, hi, page, pages = 0, total, 1, 1
    else:
        pages = max(1, (total + PAGE - 1) // PAGE)
        page = max(1, min(pages, a.page))
        lo = (page - 1) * PAGE
        hi = min(total, lo + PAGE)
    print(f"事件列表：共 {total} 条，第 {page}/{pages} 页（显示 {lo + 1 if total else 0}..{hi}）")
    for ev in filtered[lo:hi]:
        print('  ' + fmt_event(ev))
    if not a.all_items and page < pages:
        print(f"下一页：python replay.py events \"{rep.path}\" --page {page + 1}（或加 --all 查看全部）")


def cmd_state(rep, a):
    if a.tick not in rep.states:
        avail = sorted(rep.states)
        print(f"找不到第 {a.tick} 刻（范围 {avail[0]}..{avail[-1]}）")
        return 1
    st = rep.states[a.tick]
    zo = '中立' if st['zone_owner'] < 0 else ('A队' if st['zone_owner'] == 0 else 'B队')
    if a.tick in rep.carts:
        cart = rep.carts[a.tick]
        second = rep.half_tick and a.tick >= rep.half_tick
        first = rep.carts.get(rep.half_tick - 1, {}) if second else cart
        print(f"t={a.tick}  {'下半场 B 攻 A 守' if second else '上半场 A 攻 B 守'}  "
              f"当前进度 {cart['progress']}  峰值 A {first.get('best', 0)} : {cart['best'] if second else 0} B  "
              f"防守分 A {st['score'][0]} : {st['score'][1]} B")
    else:
        print(f"t={st['t']}  比分 A {st['score'][0]} : {st['score'][1]} B  "
          f"占领区={zo}(prog={st['zone_prog']})  "
          f"HP道具={'在场' if st['hp_on'] else st['hp_timer']}  SP道具={'在场' if st['sp_on'] else st['sp_timer']}")
    print(f"{'槽位':<4s} {'位置(x,y)':<17s} {'朝向':>7s} {'HP/Max':>13s} {'盾':>5s} {'SP':>6s} "
          f"{'CD(主/副/技/移/防)':<18s} {'前摇/激光':<16s} {'状态'}")
    for p, u in enumerate(st['units']):
        if rep.mode == 'payload' and p == (2 if rep.half_tick and a.tick >= rep.half_tick else 5):
            continue
        if u['alive']:
            pos = f"({u['x']},{u['y']})"
            hp_s = f"{u['hp']/100:.1f}/{u['max_hp']/100:.1f}"
        else:
            pos = f"[复活:{u['respawn_t']}t]"
            hp_s = f"0/{u['max_hp']/100:.1f}"
        cds = f"{u['cd_main']}/{u['cd_sub']}/{u['cd_skill']}/{u['cd_move']}/{u['cd_def']}"
        wk = '-'
        if u['windup_t'] > 0:
            wk = f"{WINDUP_NAMES.get(u['windup_kind'], u['windup_kind'])}({u['windup_t']}t)"
        elif u['laser_t'] > 0:
            wk = f"激光({u['laser_t']}t@{fmt_deg(u['laser_dir'])})"
        print(f"{pname(p):<4s} {pos:<17s} {fmt_deg(u['dir']):>7s} {hp_s:>13s} {u['shield']/100:5.1f} "
              f"{u['sp']/100:6.2f} {cds:<18s} {wk:<16s} {fmt_flags(u['flags'])}")

    plist = rep.projs.get(a.tick, [])
    if plist:
        print(f"\n场上弹道 ({len(plist)} 枚):")
        for pr in plist:
            print(f"  #{pr['id']} {pname(pr['owner'])} {PROJ_NAMES.get(pr['kind'], pr['kind'])} "
                  f"pos=({pr['x']},{pr['y']}) v=({pr['vx']},{pr['vy']}) r={pr['radius']}")
    print('\n' + render_minimap(rep, st))
    return 0


def cmd_around(rep, a):
    if a.tick:
        t0 = a.target
        title = f"指定刻 t={t0}"
    else:
        kills = [e for e in rep.events if e[1] == 'kill']
        if a.target < 1 or a.target > len(kills):
            print(f"击杀序号越界：{a.target}（本局共 {len(kills)} 次击杀）")
            return 1
        ev = kills[a.target - 1]
        t0 = ev[0]
        title = f"第 {a.target} 次击杀：" + fmt_event(ev)

    lo = max(0, t0 - a.before)
    hi = min(max(rep.states) if rep.states else t0, t0 + a.after)
    print(f"{title}  （窗口 t={lo}..{hi}）")
    ev_by_t = {}
    for ev in rep.events:
        ev_by_t.setdefault(ev[0], []).append(fmt_event(ev))
    for f in rep.faults:
        ev_by_t.setdefault(f[0], []).append(fmt_event((f[0], 'fault', f[1], f[2], f[3], 0)))

    for t in range(lo, hi + 1):
        st = rep.states.get(t)
        if not st:
            continue
        mark = ' >>>' if t == t0 else '    '
        parts = []
        for p, u in enumerate(st['units']):
            if not u['alive']:
                parts.append(f"{pname(p)}:DEAD({u['respawn_t']})")
            else:
                sh = f"+{u['shield']/100:.0f}" if u['shield'] > 0 else ''
                parts.append(f"{pname(p)}:{u['hp']/100:.0f}{sh}@({u['x']//100},{u['y']//100})")
        print(f"{mark} t={t:4d} [{st['score'][0]}:{st['score'][1]}] " + ' '.join(parts))
        for es in ev_by_t.get(t, []):
            print(f"         * {es}")
    return 0


def cmd_unit(rep, a):
    p = parse_unit_arg(a.player)
    max_t = max(rep.states) if rep.states else 0
    lo = 0 if a.from_t is None else max(0, a.from_t)
    hi = max_t if a.to_t is None else min(max_t, a.to_t)
    every = max(1, a.every)
    ticks = [t for t in range(lo, hi + 1, every) if t in rep.states]

    ev_by_t = {}
    for ev in rep.events:
        if ev[2] == p or (ev[1] in ('kill', 'heal', 'phantom', 'crit') and ev[3] == p):
            ev_by_t.setdefault(ev[0], []).append(fmt_event(ev))

    total = len(ticks)
    pages = max(1, (total + PAGE - 1) // PAGE)
    page = max(1, min(pages, a.page))
    s_idx = (page - 1) * PAGE
    e_idx = min(total, s_idx + PAGE)
    print(f"{pname(p)} ({rep.players[p]['name']}) 轨迹 t={lo}..{hi} 步长={every}  第 {page}/{pages} 页")
    for t in ticks[s_idx:e_idx]:
        st = rep.states[t]
        u = st['units'][p]
        act_str = ''
        if u['windup_t'] > 0:
            act_str = f" 前摇:{WINDUP_NAMES.get(u['windup_kind'], u['windup_kind'])}({u['windup_t']})"
        elif u['laser_t'] > 0:
            act_str = f" 激光({u['laser_t']}@{fmt_deg(u['laser_dir'])})"
        print(f"  t={t:4d} {'活' if u['alive'] else '死'} pos=({u['x']:7d},{u['y']:7d}) dir={fmt_deg(u['dir']):>6s} "
              f"HP={u['hp']/100:5.1f} 盾={u['shield']/100:4.1f} SP={u['sp']/100:5.1f} "
              f"[{fmt_flags(u['flags'])}]{act_str}")
        for es in ev_by_t.get(t, []):
            print(f"         -> {es}")
    if page < pages:
        print(f"下一页：python replay.py unit \"{rep.path}\" {pname(p)} --from {lo} --to {hi} --every {every} --page {page + 1}")
    return 0


def score_text(score):
    return f'{score[0]}:{score[1]}' if min(score) >= 0 else '—'


def loadout_codes(lo):
    return '/'.join(map(str, lo))


def cmd_series(path):
    series = json.loads(Path(path).read_text(encoding='utf-8-sig'))
    teams = [' / '.join(team['members']) for team in series['teams']]
    map_tag = f" · 地图 {series['map']}" if series.get('map') else ''
    print(f"系列赛 {series['series_id']}{map_tag} · {series['n_games']} 局 · 累计总分（初始 A/B）{score_text(series['score'])}")
    print(f'初始 A {teams[0]} | 初始 B {teams[1]}')
    print(f'配装按引擎配置编号显示，顺序为 {LOADOUT_FIELDS}')
    print('局号 | 种子 | 当局→初始队伍 | 上局比分（当局视角） | 当局比分 | 回放文件')
    for rd in series['rounds']:
        sides = ('B', 'A') if rd['sides_swapped'] else ('A', 'B')
        swap = '换边' if rd['sides_swapped'] else '原边'
        print(f"第 {rd['round_idx'] + 1} 局 (g{rd['game_id']}) | {rd['seed']} | "
              f"{swap} A→{sides[0]} B→{sides[1]} | {score_text(rd['prev_score'])} | "
              f"{score_text(rd['score'])} | {rd['replay_file']}")
        print('  当局席位 | 初始队伍席位 | 初始配装 | 申请配装 | 最终配装 | 生效/裁决')
        for p, (initial, requested, final) in enumerate(zip(rd['init_loadouts'], rd['req_loadouts'], rd['final_loadouts'])):
            tm = p // 3
            draft = rd['draft'][tm]
            request = loadout_codes(requested) if p in draft['candidates'] else '—'
            applied = '生效' if p == draft['swapped_slot'] else '—'
            print(f'  {pname(p)} | {sides[tm]}{p % 3 + 1} | {loadout_codes(initial)} | {request} | '
                  f"{loadout_codes(final)} | {applied} / {draft['adjudication']}")
    return 0


def command_description(kind, arg1, arg2, loadout):
    _, main, sub, move, defense, ult = loadout
    name = COMMAND_LABELS[kind] if 0 <= kind < len(COMMAND_LABELS) else f'指令 {kind}'
    if kind in (2, 3):
        weapon = main if kind == 2 else sub
        target = f'目标 {pname(arg1)}' if weapon == 3 else f'朝向 {fmt_deg(arg1)}'
        return f'{name}·{WEP_NAMES.get(weapon, weapon)} {target}'
    if kind == 4:
        return f'武器技能·{WEP_NAMES.get(main, main)}' + (f' 落点 ({arg1}, {arg2})' if main == 3 else '')
    if kind == 5:
        return f'{name}·{MOVE_NAMES.get(move, move)}' + (f' 朝向 {fmt_deg(arg1)}' if move == 0 else '')
    if kind == 6:
        target = {0: f' 朝向 {fmt_deg(arg1)}', 1: f' 请求目标 {pname(arg1)}'}.get(defense, '')
        return f'{name}·{DEF_NAMES.get(defense, defense)}{target}'
    if kind == 7:
        target = f'朝向 {fmt_deg(arg1)}' if ult == 0 else f'目标 {pname(arg1)}'
        return f'{name}·{ULT_NAMES.get(ult, ult)} {target}'
    return name


def code_filter(value, names):
    if value.lower() in names:
        return names.index(value.lower())
    try:
        return int(value)
    except ValueError:
        raise argparse.ArgumentTypeError('使用整数或 ' + ', '.join(names)) from None


def cmd_commands(rep, a):
    if not rep.commands:
        print('本局没有指令追踪记录。')
        return 0
    if a.from_t is not None and a.to_t is not None and a.from_t > a.to_t:
        raise ValueError('--from 不能大于 --to')
    slots = parse_unit_filter(a.slot) if a.slot is not None else range(6)
    matches = []
    for row in rep.commands:
        submit, execute, slot, kind, _arg1, _arg2, result, reason = row
        tick = submit if a.tick_field == 'submit' else execute
        if (slot in slots and (a.from_t is None or tick >= a.from_t) and (a.to_t is None or tick <= a.to_t)
                and (a.cmd_type is None or kind == a.cmd_type) and (a.result is None or result == a.result)
                and (a.reason is None or a.reason.lower() in reason.lower())):
            matches.append(row)
    matches.sort(key=lambda row: (row[0], row[1], row[2]))
    pages = max(1, (len(matches) + PAGE - 1) // PAGE)
    page = min(pages, max(1, a.page))
    rows = matches if a.all_items else matches[(page - 1) * PAGE:page * PAGE]
    print(f'指令追踪 · 匹配 {len(matches)} 条' + ('' if a.all_items else f' · 第 {page}/{pages} 页'))
    print('提交刻 | 执行刻（出队） | 席位 | 指令与目标 | 原始参数 | 实际结果 | 原因')
    for submit, execute, slot, kind, arg1, arg2, result, reason in rows:
        action = command_description(kind, arg1, arg2, rep.players[slot]['loadout'])
        outcome = RESULT_LABELS[result] if 0 <= result < len(RESULT_LABELS) else str(result)
        cause = f'{reason}（{REASON_LABELS[reason]}）' if reason in REASON_LABELS else reason
        print(f"{submit} | {execute if execute >= 0 else '—'} | {pname(slot)} | {action} [{kind}] | "
              f'{arg1}, {arg2} | {outcome} [{result}] | {cause}')
    return 0


def contribution_scores(stat, adv):
    def fraction(value, target):
        return min(1, max(0, value / target))

    weighted_cc = (stat['stun_t'] + adv['slow_weighted_t'] / 100) / 20
    support_hp = (
        stat['heal_done'] + adv['grievous_heal_blocked'] + adv.get('ally_shield_absorbed', 0)
        + adv.get('death_intercept_saved', 0) + adv.get('bless_dmg_saved', 0)
        + adv.get('bless_lethal_saves', 0) * 7500
    )
    return (
        25 * fraction(stat['dmg_dealt'] / 100, 500),
        15 * fraction(support_hp / 100, 300),
        15 * fraction(weighted_cc, 10),
        10 * fraction(adv['potential_dmg_evaded'] / 100, 250),
        25 * (0.5 * fraction(adv['zone_hold_t'] / 20, 20)
              + 0.3 * fraction(adv['zone_suppress_dmg'] / 100, 250)
              + 0.2 * fraction(adv['zone_suppress_kills'], 2)),
        10 * fraction(adv['hp_item_picks'] + adv['sp_item_picks'], 5),
    )


def cmd_stats(rep, a):
    if a.view == 'basic':
        return cmd_info(rep, a)
    if not (rep.advanced_stats or rep.damage_sources or rep.hit_stats):
        print('本局没有高级统计、命中或分源伤害记录。')
        return 0
    print('综合评分（满分 100，各指标达到标尺即封顶）')
    print('  伤害 25/500 HP · 支援 15/300 HP（治疗+减疗） · 控制 15/10 秒（眩晕+按强度加权减速）')
    print('  规避 10/250 HP · 占点 25（驻点 50%/20 秒、压制伤害 30%/250 HP、压制击杀 20%/2 次） · 道具 10/5 次')
    print('  HP、SP 道具收益共用一个原始计数，不纳入评分。')
    for p, player in enumerate(rep.players):
        print(f"\n{pname(p)} {player['name']}")
        stat = rep.stats.get(p)
        if p in rep.advanced_stats:
            adv = dict(zip(ADV_FIELDS, rep.advanced_stats[p]))
            print(f"  状态与控制 | 重伤减疗 {adv['grievous_heal_blocked'] / 100:.2f} HP · "
                  f"眩晕 {stat['stun_t'] / 20 if stat else '—'} 秒 · 加权减速 {adv['slow_weighted_t'] / 2000:.2f} 秒"
                  f"（{adv['slow_weighted_t']} 刻×百分数）")
            print(f"  攻防 | 规避潜在伤害 {adv['potential_dmg_evaded'] / 100:.2f} HP")
            print(f"  战术 | 驻点 {adv['zone_hold_t'] / 20:.2f} 秒 · "
                  f"对占点敌人压制 {adv['zone_suppress_dmg'] / 100:.2f} HP / {adv['zone_suppress_kills']} 击杀 · "
                  f"道具 HP {adv['hp_item_picks']} / SP {adv['sp_item_picks']} · 总收益原值 {adv['item_value_gained']}")
            if adv['death_intercept_saved'] or adv['ally_shield_absorbed'] or adv['bless_dmg_saved'] or adv['bless_lethal_saves']:
                print(f"  保护 | 帮挡死宣 {adv['death_intercept_saved'] / 100:.2f} HP · "
                      f"队友盾承伤 {adv['ally_shield_absorbed'] / 100:.2f} HP · "
                      f"祝福有效不死 {adv['bless_lethal_saves']} 次 / {adv['bless_dmg_saved'] / 100:.2f} HP")
            if stat:
                parts = contribution_scores(stat, adv)
                scores = ' · '.join(f'{label} {value:.1f}' for label, value in
                                    zip(('伤害', '支援', '控制', '规避', '占点', '道具'), parts))
                print(f'  综合 {sum(parts):.1f}/100 | {scores}')
            else:
                print('  综合评分缺少 STAT 记录')
        if p in rep.hit_stats:
            print('  命中 | ' + ' · '.join(f'{label} {n}' for label, n in zip(HIT_LABELS, rep.hit_stats[p])))
        if p in rep.damage_sources:
            sources = rep.damage_sources[p]
            total = sum(sources)
            print('  实伤 | ' + ' · '.join(f'{label} {n / 100:.2f} HP ({n * 100 / total if total else 0:.1f}%)'
                                         for label, n in zip(DAMAGE_LABELS, sources)))
            expected = stat['dmg_dealt'] if stat else None
            check = ('通过' if total == expected else '警告：分源总和与 STAT 不一致') if stat else '缺少 STAT，无法核对'
            print(f'  核对 | DMG_SRC 合计 {total} / STAT {expected if stat else "—"} · {check}')
    return 0


def main():
    if hasattr(sys.stdout, 'reconfigure'):
        try:
            sys.stdout.reconfigure(encoding='utf-8')
        except Exception:
            pass
    ap = argparse.ArgumentParser(description='HexArena 3v3 回放复盘工具')
    sub = ap.add_subparsers(dest='cmd', required=True)

    p_info = sub.add_parser('info', help='查看比赛概况、得分结构、道具统计、配装与击杀/故障摘要')
    p_info.add_argument('file')

    p_series = sub.add_parser('series', help='查看系列赛逐局换边、配装与裁决表')
    p_series.add_argument('file')
    p_stats = sub.add_parser('stats', help='切换基础统计与高级统计')
    p_stats.add_argument('file')
    p_stats.add_argument('--view', choices=('basic', 'advanced'), default='basic')
    p_commands = sub.add_parser('commands', help='按席位、刻、指令、结果与原因查询指令追踪')
    p_commands.add_argument('file')
    p_commands.add_argument('--slot', help='A1..B3、整队 A/B 或 0..5')
    p_commands.add_argument('--from', dest='from_t', type=int)
    p_commands.add_argument('--to', dest='to_t', type=int)
    p_commands.add_argument('--tick-field', choices=('submit', 'exec'), default='exec', help='区间按提交刻或执行刻筛选，默认执行刻')
    p_commands.add_argument('--cmd-type', type=lambda value: code_filter(value, COMMANDS), help='指令编号或英文名，如 primary')
    p_commands.add_argument('--result', type=lambda value: code_filter(value, RESULTS), help='结果编号或英文名，如 canceled')
    p_commands.add_argument('--reason', help='原因代码或其子串')
    p_commands.add_argument('--page', type=int, default=1)
    p_commands.add_argument('--all', dest='all_items', action='store_true')

    p_ev = sub.add_parser('events', help='按条件查看事件流')
    p_ev.add_argument('file')
    p_ev.add_argument('-t', '--types', default=None, help='事件类型逗号分隔，或 all')
    p_ev.add_argument('-p', '--player', '--unit', dest='player', default=None, help='角色 A1..B3、整队 A/B 或 0..5')
    p_ev.add_argument('--from', dest='from_t', type=int, default=None)
    p_ev.add_argument('--to', dest='to_t', type=int, default=None)
    p_ev.add_argument('--page', type=int, default=1)
    p_ev.add_argument('--all', dest='all_items', action='store_true', help='跳过分页，一次性输出全部匹配事件')

    p_st = sub.add_parser('state', help='查看指定刻全场状态与 ASCII 小地图')
    p_st.add_argument('file')
    p_st.add_argument('tick', type=int)

    p_ar = sub.add_parser('around', help='查看第 N 次击杀或指定刻前后逐刻状态')
    p_ar.add_argument('file')
    p_ar.add_argument('target', type=int)
    p_ar.add_argument('--tick', action='store_true', help='将 target 视为刻号而非第 N 次击杀')
    p_ar.add_argument('-b', '--before', type=int, default=15)
    p_ar.add_argument('-a', '--after', type=int, default=5)

    p_un = sub.add_parser('unit', help='查看单个角色在区间内的逐刻轨迹')
    p_un.add_argument('file')
    p_un.add_argument('player', help='A1..B3 或 0..5')
    p_un.add_argument('--from', dest='from_t', type=int, default=None)
    p_un.add_argument('--to', dest='to_t', type=int, default=None)
    p_un.add_argument('--every', type=int, default=1)
    p_un.add_argument('--page', type=int, default=1)

    a = ap.parse_args()
    try:
        if a.cmd == 'series':
            sys.exit(cmd_series(a.file))
        rep = Replay(a.file)
        fn = {'info': cmd_info, 'events': cmd_events, 'state': cmd_state, 'around': cmd_around, 'unit': cmd_unit,
              'commands': cmd_commands, 'stats': cmd_stats}[a.cmd]
        rc = fn(rep, a)
        sys.exit(rc or 0)
    except (OSError, ValueError, KeyError) as e:
        print(f'错误：{e}', file=sys.stderr)
        sys.exit(1)


if __name__ == '__main__':
    main()
