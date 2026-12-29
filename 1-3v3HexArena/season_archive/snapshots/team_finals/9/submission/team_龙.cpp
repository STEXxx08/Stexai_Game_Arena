// p9 团队赛通用底盘 —— 按最终生效配装自适应：法杖辅助 / 远程 DPS / 近战。
// 核心：编队占区锚定、全队集火共享、跟团奶与祝福锁血、防前压防背刺。
// 坐标全部从开局握手动态读取，不写死地图。
#include "hexarena.hpp"
#include <iostream>
#include <string>
#include <vector>

using namespace hexarena;

static inline i64 dd(const UnitObs& a, const UnitObs& b) {
    i64 dx = b.x - a.x, dy = b.y - a.y; return dx * dx + dy * dy;
}
static inline i64 dist(const UnitObs& a, const UnitObs& b) { return isqrt(dd(a, b)); }
static inline i64 angTo(const UnitObs& a, const UnitObs& b) { return atan2_mdeg(b.y - a.y, b.x - a.x); }
static inline i64 distPt(i64 x, i64 y, i64 tx, i64 ty) { i64 dx = tx - x, dy = ty - y; return isqrt(dx*dx + dy*dy); }

int main() {
    std::ios::sync_with_stdio(false);
    std::string magic;
    i64 ver = 0;
    if (!(std::cin >> magic >> ver)) return 0;

    Config cfg;
    std::cin >> cfg.steps >> cfg.hex_r >> cfg.hex_h >> cfg.spawn_r
             >> cfg.zone_x >> cfg.zone_y >> cfg.zone_r
             >> cfg.hp_item_x >> cfg.sp_item_x >> cfg.item_r;

    int team_idx = 0, slot_in_team = 0;
    i64 step_ms = 0, first_ms = 0;
    std::cin >> team_idx >> slot_in_team >> step_ms >> first_ms;

    size_t n_walls = 0, n_waters = 0;
    std::cin >> n_walls >> n_waters;
    cfg.walls.resize(n_walls);
    cfg.waters.resize(n_waters);
    for (size_t i = 0; i < n_walls; ++i)
        std::cin >> cfg.walls[i].x0 >> cfg.walls[i].y0 >> cfg.walls[i].x1 >> cfg.walls[i].y1;
    for (size_t i = 0; i < n_waters; ++i)
        std::cin >> cfg.waters[i].x0 >> cfg.waters[i].y0 >> cfg.waters[i].x1 >> cfg.waters[i].y1;

    i64 round_idx = 0, prev_my_score = -1, prev_opp_score = -1;
    std::cin >> round_idx >> prev_my_score >> prev_opp_score;
    Loadout prev_los[6]{};
    for (int i = 0; i < 6; ++i)
        std::cin >> prev_los[i].body >> prev_los[i].main_w >> prev_los[i].sub_w
                 >> prev_los[i].move_s >> prev_los[i].def_s >> prev_los[i].ult_s;

    // 开局预设：槽0 小能量/狙击 冲刺 偏转 死宣；槽1 小能量/狙击 冲刺 护盾 死宣；槽2 小法杖/能量 疾行 护盾 祝福。
    Loadout init_lo;
    if (slot_in_team == 0)
        init_lo = Loadout{BODY_SMALL, WEP_ENERGY, WEP_SNIPER, MOVE_DASH, DEF_DEFLECT, ULT_DEATH, true};
    else if (slot_in_team == 1)
        init_lo = Loadout{BODY_SMALL, WEP_ENERGY, WEP_SNIPER, MOVE_DASH, DEF_SHIELD, ULT_DEATH, true};
    else
        init_lo = Loadout{BODY_SMALL, WEP_STAFF, WEP_ENERGY, MOVE_HASTE, DEF_SHIELD, ULT_BLESS, true};

    std::cout << init_lo.body << ' ' << init_lo.main_w << ' ' << init_lo.sub_w << ' '
              << init_lo.move_s << ' ' << init_lo.def_s << ' ' << init_lo.ult_s << std::endl;

    Loadout init_los[6]{};
    for (int i = 0; i < 6; ++i)
        std::cin >> init_los[i].body >> init_los[i].main_w >> init_los[i].sub_w
                 >> init_los[i].move_s >> init_los[i].def_s >> init_los[i].ult_s;
    std::cout << 0 << std::endl;

    i64 team_msgs[3]{};
    std::cin >> team_msgs[0] >> team_msgs[1] >> team_msgs[2];
    std::cout << init_los[0].body << ' ' << init_los[0].main_w << ' ' << init_los[0].sub_w << ' '
              << init_los[0].move_s << ' ' << init_los[0].def_s << ' ' << init_los[0].ult_s << std::endl;

    Loadout los[6]{};
    for (int i = 0; i < 6; ++i)
        std::cin >> los[i].body >> los[i].main_w >> los[i].sub_w
                 >> los[i].move_s >> los[i].def_s >> los[i].ult_s;
    const Loadout my_lo = los[0];

    NavGrid nav;
    nav.build(cfg);
    const i64 my_rad = my_lo.body == BODY_LARGE ? 1500 : (my_lo.body == BODY_MEDIUM ? 1000 : 600);

    static i64 lx[6] = {}, ly[6] = {};
    static bool seen[6] = {};
    i64 vx[6] = {}, vy[6] = {};
    static int lock = -1;

    i64 t, left, my_sc, opp_sc, zone_prog, hp_tmr, sp_tmr;
    int zone_owner, hp_on, sp_on;
    size_t n_projs;
    while (std::cin >> t >> left >> my_sc >> opp_sc >> zone_owner >> zone_prog >> hp_on >> hp_tmr >> sp_on >> sp_tmr >> n_projs) {
        UnitObs u[6];
        for (int i = 0; i < 6; ++i)
            std::cin >> u[i].vis_slot >> u[i].team >> u[i].visible >> u[i].alive >> u[i].x >> u[i].y >> u[i].dir
                     >> u[i].hp >> u[i].max_hp >> u[i].shield >> u[i].sp
                     >> u[i].stun_t >> u[i].windup_t >> u[i].windup_kind >> u[i].recovery_t >> u[i].dash_t >> u[i].laser_t
                     >> u[i].deflect_t >> u[i].invuln_t >> u[i].unstop_t >> u[i].stealth_t >> u[i].respawn_t >> u[i].bless_t
                     >> u[i].cd_main >> u[i].cd_sub >> u[i].cd_gcd >> u[i].cd_skill >> u[i].cd_move >> u[i].cd_def
                     >> u[i].bounty >> u[i].msg >> u[i].deflect_dir >> u[i].windup_arg0 >> u[i].windup_arg1
                     >> u[i].slow_t >> u[i].spawn_haste_t >> u[i].overload_t >> u[i].empower_blade_t >> u[i].double_fire_cd
                     >> u[i].ult_target_cd[0] >> u[i].ult_target_cd[1] >> u[i].ult_target_cd[2] >> u[i].ult_target_cd[3]
                     >> u[i].haste_t >> u[i].phantom_t >> u[i].double_ready_t
                     >> u[i].shield_t >> u[i].growth_t >> u[i].grievous_t;
        std::vector<ProjObs> projs(n_projs);
        for (size_t i = 0; i < n_projs; ++i)
            std::cin >> projs[i].kind >> projs[i].team >> projs[i].x >> projs[i].y
                     >> projs[i].vx >> projs[i].vy >> projs[i].radius >> projs[i].target_slot;

        for (int i = 0; i < 6; ++i) {
            if (u[i].alive && u[i].visible) {
                if (seen[i]) {
                    vx[i] = iclamp(u[i].x - lx[i], -1000, 1000);
                    vy[i] = iclamp(u[i].y - ly[i], -1000, 1000);
                }
                lx[i] = u[i].x; ly[i] = u[i].y; seen[i] = true;
            } else { seen[i] = false; vx[i] = vy[i] = 0; }
        }

        const UnitObs& me = u[0];
        i64 act = ACT_NONE, a0 = 0, a1 = 0, a2 = 0, msg = 0;

        const bool support = my_lo.main_w == WEP_STAFF;
        const bool melee = my_lo.main_w == WEP_BLADE;
        const i64 maxhp = me.max_hp > 0 ? me.max_hp : 10000;
        const i64 hp_frac = me.hp * 100 / maxhp;

        // 共享锁定目标（队友广播）
        int shared = -1;
        for (int ti = 1; ti <= 2; ++ti) {
            int m = u[ti].msg;
            if (m >= 3 && m <= 5 && u[m].alive && u[m].visible && u[m].stealth_t <= 0) shared = m;
        }

        if (lock >= 0 && !(u[lock].alive && u[lock].visible && u[lock].stealth_t <= 0)) lock = -1;
        if (lock < 0) {
            i64 best_hp = 0, best_bounty = -1, best_d2 = 0;
            for (int i = 3; i <= 5; ++i) {
                if (!u[i].alive || !u[i].visible || u[i].stealth_t > 0) continue;
                i64 d2v = dd(me, u[i]);
                if (lock < 0 || u[i].hp < best_hp ||
                    (u[i].hp == best_hp && u[i].bounty > best_bounty) ||
                    (u[i].hp == best_hp && u[i].bounty == best_bounty && d2v < best_d2)) {
                    lock = i; best_hp = u[i].hp; best_bounty = u[i].bounty; best_d2 = d2v;
                }
            }
        }
        int tgt = lock;
        if (shared >= 0) tgt = shared;

        // 最近可见敌人
        i64 d_nearest = 1000000;
        int near_enemy = -1, vis_enemies = 0;
        for (int i = 3; i <= 5; ++i) {
            if (u[i].alive && u[i].visible) {
                ++vis_enemies;
                i64 dn = dist(me, u[i]);
                if (dn < d_nearest) { d_nearest = dn; near_enemy = i; }
            }
        }
        const i64 d_tgt = tgt >= 0 ? dist(me, u[tgt]) : 1000000;

        // 占区在场计数（己方存活 vs 敌方可见，均在占区半径内）
        int allies_zone = 0, enemies_zone = 0;
        for (int i = 0; i <= 2; ++i)
            if (u[i].alive && distPt(u[i].x, u[i].y, cfg.zone_x, cfg.zone_y) <= cfg.zone_r) ++allies_zone;
        for (int i = 3; i <= 5; ++i)
            if (u[i].alive && u[i].visible && distPt(u[i].x, u[i].y, cfg.zone_x, cfg.zone_y) <= cfg.zone_r) ++enemies_zone;

        // 最低血量队友（含自己），返回槽位与百分比
        int low_ally = 0; i64 low_frac = me.hp * 100 / maxhp;
        for (int i = 1; i <= 2; ++i) {
            if (!u[i].alive) continue;
            i64 f = u[i].hp * 100 / (u[i].max_hp > 0 ? u[i].max_hp : 10000);
            if (f < low_frac) { low_frac = f; low_ally = i; }
        }

        // 存活队友数与最近队友
        int allies_alive = 0;
        i64 d_ally = 1000000; int near_ally = -1;
        for (int i = 1; i <= 2; ++i) {
            if (u[i].alive) {
                ++allies_alive;
                i64 da = dist(me, u[i]);
                if (da < d_ally) { d_ally = da; near_ally = i; }
            }
        }

        // 己方出生侧（team 0 在下 y=-，team 1 在上 y=+）
        const i64 spawn_sy = (me.team == 0) ? -86600 : 86600;

        const i64 retreat_line = 35;
        // 被人数压制且敌人贴身时主动脱离，不1v3硬接
        const bool outnumbered = vis_enemies > allies_alive && d_nearest < 22000;
        const bool need_flee = (hp_frac < retreat_line && d_nearest < 12000) || outnumbered;

        if (me.alive) {
            if (me.stun_t <= 0 && me.recovery_t <= 0 && me.dash_t <= 0 && me.laser_t <= 0) {
                if (me.windup_t > 0) {
                    // 读条中：狙击跟踪准心，第8刻后可提前击发；其余读条保持
                    int k = me.windup_kind;
                    if ((k == 3 || k == 4) && tgt >= 0) {
                        act = (k == 3) ? ACT_PRIMARY : ACT_SECONDARY;
                        a0 = angTo(me, u[tgt]);
                        a1 = (me.windup_t <= 8) ? 1 : 0;
                    } else if ((k == 1 || k == 2) && tgt >= 0) {
                        act = (k == 1) ? ACT_PRIMARY : ACT_SECONDARY;
                        a0 = angTo(me, u[tgt]);
                    }
                } else {
                    // ===== 大招 =====
                    if (me.sp >= 10000) {
                        if (my_lo.ult_s == ULT_BLESS) {
                            // 仅在最低血队友低于65%时锁血祝福，否则保留SP
                            if (low_frac < 65) { act = ACT_ULT; a0 = low_ally; }
                        } else if (my_lo.ult_s == ULT_DEATH) {
                            // 仅对低血或高赏金目标释放死宣，保SP打收割/赏金
                            if (tgt >= 0 && d_tgt <= 80000 && u[tgt].stealth_t <= 0) {
                                i64 tf = u[tgt].hp * 100 / (u[tgt].max_hp > 0 ? u[tgt].max_hp : 10000);
                                if (tf <= 55 || u[tgt].bounty >= 6) { act = ACT_ULT; a0 = tgt; }
                            }
                        } else if (my_lo.ult_s == ULT_PHANTOM) {
                            if (tgt >= 0 && d_tgt <= 60000 && u[tgt].stealth_t <= 0) { act = ACT_ULT; a0 = tgt; }
                        } else { // 致命激光：朝目标方向
                            a0 = tgt >= 0 ? angTo(me, u[tgt]) : 90000;
                            act = ACT_ULT;
                        }
                    }

                    // ===== 防御技能 =====
                    if (act == ACT_NONE && me.cd_def <= 0) {
                        if (my_lo.def_s == DEF_SHIELD) {
                            if (hp_frac < 70) { act = ACT_DEF_SKILL; a0 = 0; }
                            else if (low_ally != 0 && low_frac < 72 && d_ally <= 16000) { act = ACT_DEF_SKILL; a0 = low_ally; }
                        } else if (my_lo.def_s == DEF_DEFLECT) {
                            bool pressure = (d_nearest < 14000);
                            for (int i = 3; i <= 5; ++i) {
                                if (u[i].alive && u[i].visible && u[i].windup_t > 0 &&
                                    (u[i].windup_kind == 1 || u[i].windup_kind == 2 ||
                                     u[i].windup_kind == 3 || u[i].windup_kind == 4) &&
                                    dist(me, u[i]) <= 30000)
                                    pressure = true;
                            }
                            if ((hp_frac < 60 || pressure) && near_enemy >= 0) {
                                act = ACT_DEF_SKILL; a0 = angTo(me, u[near_enemy]);
                            }
                        }
                    }

                    // ===== 法杖治疗 =====
                    if (act == ACT_NONE && support && me.cd_main <= 0 && me.cd_gcd <= 0) {
                        int ally = -1; i64 best = 95;
                        for (int i = 0; i <= 2; ++i) {
                            if (!u[i].alive) continue;
                            if (dist(me, u[i]) > 40000) continue;
                            i64 f = u[i].hp * 100 / (u[i].max_hp > 0 ? u[i].max_hp : 10000);
                            if (f < best) { best = f; ally = i; }
                        }
                        if (ally >= 0) { act = ACT_PRIMARY; a0 = ally; }
                    }

                    // ===== 主武器小技能（能量过载）=====
                    if (act == ACT_NONE && !need_flee && me.cd_skill <= 0 && tgt >= 0 &&
                        my_lo.main_w == WEP_ENERGY && d_tgt <= 35000) {
                        act = ACT_SKILL; a0 = 0; a1 = 0;
                    }

                    // ===== 主/副武器普攻（带半提前量）=====
                    if (act == ACT_NONE && !need_flee && me.cd_main <= 0 && me.cd_gcd <= 0 && tgt >= 0) {
                        i64 spd = my_lo.main_w == WEP_SNIPER ? 4000 : 2000;
                        i64 k = d_tgt / spd;
                        i64 px = u[tgt].x + vx[tgt] * k / 2;
                        i64 py = u[tgt].y + vy[tgt] * k / 2;
                        i64 aim = atan2_mdeg(py - me.y, px - me.x);
                        if (my_lo.main_w == WEP_ENERGY && d_tgt <= 38000) { act = ACT_PRIMARY; a0 = aim; }
                        else if (my_lo.main_w == WEP_SNIPER && d_tgt <= 70000) { act = ACT_PRIMARY; a0 = aim; }
                        else if (my_lo.main_w == WEP_BLADE && d_tgt <= 9000) { act = ACT_PRIMARY; a0 = angTo(me, u[tgt]); }
                        else if (my_lo.sub_w == WEP_ENERGY && me.cd_sub <= 0 && d_tgt <= 38000) {
                            act = ACT_SECONDARY; a0 = aim;
                        } else if (my_lo.sub_w == WEP_SNIPER && me.cd_sub <= 0 && d_tgt <= 70000) {
                            // 狙击副武拉满射程远距离poke，避免贴身进入近战范围
                            act = ACT_SECONDARY; a0 = aim;
                        }
                    }

                    // ===== 位移技能 =====
                    if (act == ACT_NONE && me.cd_move <= 0) {
                        if (my_lo.move_s == MOVE_DASH) {
                            // 贴身近战冲刺靠近；残血向反方向撤离
                            if (melee && tgt >= 0 && d_tgt < 9000 && !need_flee) {
                                act = ACT_MOVE_SKILL; a0 = angTo(me, u[tgt]);
                            } else if (need_flee && near_enemy >= 0) {
                                act = ACT_MOVE_SKILL; a0 = angTo(u[near_enemy], me); // 背离敌人
                            }
                        } else if (my_lo.move_s == MOVE_HASTE) {
                            i64 dz = distPt(me.x, me.y, cfg.zone_x, cfg.zone_y);
                            if (need_flee) { act = ACT_MOVE_SKILL; a0 = 0; } // 残血疾行撤离
                            else if (dz > 16000 || (d_nearest < 9000 && support)) { act = ACT_MOVE_SKILL; a0 = 0; }
                        } else if (my_lo.move_s == MOVE_STEALTH) {
                            if (need_flee || (allies_alive == 0 && d_nearest < 20000)) { act = ACT_MOVE_SKILL; a0 = 0; }
                        }
                    }

                    // ===== 移动决策：编队锚定占区，远程切线风筝，不远离区 =====
                    if (act == ACT_NONE) {
                        i64 gx = cfg.zone_x, gy = cfg.zone_y;
                        i64 dz = distPt(me.x, me.y, cfg.zone_x, cfg.zone_y);

                        if (dz > cfg.zone_r + 8000 && d_nearest > 15000 && hp_frac >= retreat_line && !outnumbered) {
                            // 健康且无贴身威胁即回占区集结（含复活回防），避免在区外游荡不占点
                            gx = cfg.zone_x; gy = cfg.zone_y;
                        } else if (outnumbered) {
                            // 被人数压制：退到占区靠出生侧口袋并贴近队友，不硬接
                            i64 sdir = (me.team == 0) ? -1 : 1;
                            gx = cfg.zone_x; gy = cfg.zone_y + sdir * 11000;
                            if (near_ally >= 0 && d_ally < 24000) { gx = u[near_ally].x; gy = u[near_ally].y; }
                        } else if (hp_frac < 20) {
                            // 大残：撤到占区与出生点之间的安全口袋，并贴近最近队友，不直线回出生点
                            i64 sdir = (me.team == 0) ? -1 : 1;
                            gx = cfg.zone_x; gy = cfg.zone_y + sdir * 14000;
                            if (near_ally >= 0 && d_ally < 26000) { gx = u[near_ally].x; gy = u[near_ally].y; }
                        } else if (hp_frac < retreat_line) {
                            // 低血：退到占区靠出生侧的口袋
                            i64 sdir = (me.team == 0) ? -1 : 1;
                            gx = cfg.zone_x; gy = cfg.zone_y + sdir * 10000;
                        } else if (hp_on && hp_frac < 55 && d_nearest > 14000) {
                            gx = cfg.hp_item_x; gy = 0;
                        } else if (sp_on && me.sp < 4000 && d_nearest > 16000 && support) {
                            gx = cfg.sp_item_x; gy = 0;
                        } else if (support) {
                            // 辅助：贴占区、站队友身后，不单独前压
                            if (near_enemy >= 0 && d_nearest < 13000) {
                                // 与敌人保持距离，退向占区靠出生侧
                                gx = cfg.zone_x; gy = (me.team == 0) ? cfg.zone_y - 10000 : cfg.zone_y + 10000;
                            } else if (near_ally >= 0 && d_ally > 14000) {
                                gx = u[near_ally].x; gy = u[near_ally].y;
                            } else {
                                gx = cfg.zone_x; gy = (me.team == 0) ? cfg.zone_y - 8000 : cfg.zone_y + 8000;
                            }
                        } else if (melee) {
                            // 近战：有队友协同才接敌，否则回占区
                            if (tgt >= 0 && allies_alive > 0 && d_tgt < 22000) { gx = u[tgt].x; gy = u[tgt].y; }
                            else { gx = cfg.zone_x; gy = cfg.zone_y; }
                        } else {
                            // 远程：以占区为锚，敌人贴脸则切线风筝，敌人远则守区不追
                            if (near_enemy >= 0 && d_nearest < 20000 && dz <= cfg.zone_r + 12000) {
                                // 敌人逼近至20000即切线风筝，保持距离不被近战贴脸
                                i64 base = angTo(me, u[near_enemy]);
                                i64 tan = base + 90000;
                                if (sin_mdeg(tan) > 0) tan = base - 90000;
                                gx = me.x + tdiv(6000 * cos_mdeg(tan), TRIG_SCALE);
                                gy = me.y + tdiv(6000 * sin_mdeg(tan), TRIG_SCALE);
                            } else if (tgt >= 0 && d_tgt > 30000 && allies_alive > 0 && enemies_zone > 0 && near_ally >= 0 && d_ally < 20000) {
                                // 仅当身边有队友且敌人在区内才推进接战，不单独前压送命
                                gx = u[tgt].x; gy = u[tgt].y;
                            } else {
                                // 守在占区内
                                gx = cfg.zone_x; gy = cfg.zone_y;
                            }
                        }

                        // 边界与水路约束
                        if (gy > 20000) gy = 20000;
                        if (gy < -20000) gy = -20000;
                        if (gx > 85000) gx = 85000;
                        if (gx < -85000) gx = -85000;
                        act = ACT_MOVE; a0 = nav.find_next_dir(cfg, me.x, me.y, gx, gy, my_rad, true); a1 = 1000;
                    }
                }
            }
        }

        if (tgt >= 0) msg = tgt;
        std::cout << act << ' ' << a0 << ' ' << a1 << ' ' << a2 << ' ' << msg << std::endl;
    }
    return 0;
}
