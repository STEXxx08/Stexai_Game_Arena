// p9 solo.cpp v4 —— 0 前排重装刀 / 1 中程能量 / 2 法杖辅助。
// 目标锁定共享、提前量瞄准、编队占区、续航配装。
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

    Loadout init_lo;
    if (slot_in_team == 0)
        init_lo = Loadout{BODY_LARGE, WEP_BLADE, WEP_ENERGY, MOVE_DASH, DEF_GROWTH, ULT_PHANTOM, true};
    else if (slot_in_team == 1)
        init_lo = Loadout{BODY_MEDIUM, WEP_ENERGY, WEP_SNIPER, MOVE_DASH, DEF_DEFLECT, ULT_LASER, true};
    else
        init_lo = Loadout{BODY_MEDIUM, WEP_STAFF, WEP_ENERGY, MOVE_HASTE, DEF_GROWTH, ULT_BLESS, true};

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

    const bool is_tank = slot_in_team == 0;
    const bool is_sup = slot_in_team == 2;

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

        // 共享锁定目标（队友广播，扫描两名队友槽位）
        int shared = -1;
        if (!is_tank) {
            for (int ti = 1; ti <= 2; ++ti) {
                int m = u[ti].msg;
                if (m >= 3 && m <= 5 && u[m].alive && u[m].visible) shared = m;
            }
        }

        if (lock >= 0 && !(u[lock].alive && u[lock].visible)) lock = -1;
        if (lock < 0) {
            i64 best_hp = 0, best_d2 = 0;
            for (int i = 3; i <= 5; ++i) {
                if (!u[i].alive || !u[i].visible) continue;
                i64 d2v = dd(me, u[i]);
                if (lock < 0 || u[i].hp < best_hp || (u[i].hp == best_hp && d2v < best_d2)) {
                    lock = i; best_hp = u[i].hp; best_d2 = d2v;
                }
            }
        }
        int tgt = lock;
        if (shared >= 0) tgt = shared;

        const i64 maxhp = me.max_hp > 0 ? me.max_hp : 10000;
        const i64 hp_frac = me.hp * 100 / maxhp;
        const bool melee = my_lo.main_w == WEP_BLADE;
        const bool support = my_lo.main_w == WEP_STAFF;
        const bool ranged = !melee && !support;
        const i64 d_tgt = tgt >= 0 ? dist(me, u[tgt]) : 1000000;
        const i64 retreat_line = is_tank ? 45 : (is_sup ? 35 : 35);
        const bool need_flee = hp_frac < retreat_line && d_tgt < 8000;

        i64 d_nearest = 1000000;
        for (int i = 3; i <= 5; ++i) if (u[i].alive && u[i].visible) d_nearest = imin(d_nearest, dist(me, u[i]));

        if (me.alive) {
            if (me.stun_t <= 0 && me.recovery_t <= 0 && me.dash_t <= 0 && me.laser_t <= 0) {
                if (me.windup_t > 0) {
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
                    // 大招
                    if (me.sp >= 10000) {
                        if (my_lo.ult_s == ULT_BLESS) {
                            int ally = 0; i64 best = me.hp * 100 / maxhp;
                            for (int i = 1; i <= 2; ++i) {
                                if (!u[i].alive) continue;
                                i64 f = u[i].hp * 100 / (u[i].max_hp > 0 ? u[i].max_hp : 10000);
                                if (f < best) { best = f; ally = i; }
                            }
                            act = ACT_ULT; a0 = ally;
                        } else if (my_lo.ult_s == ULT_DEATH) {
                            if (tgt >= 0 && d_tgt <= 80000) { act = ACT_ULT; a0 = tgt; }
                        } else if (my_lo.ult_s == ULT_PHANTOM) {
                            if (tgt >= 0 && d_tgt <= 60000) { act = ACT_ULT; a0 = tgt; }
                        } else {
                            a0 = tgt >= 0 ? angTo(me, u[tgt]) : 90000;
                            act = ACT_ULT;
                        }
                    }

                    // 防御技能
                    if (act == ACT_NONE && me.cd_def <= 0) {
                        if (my_lo.def_s == DEF_SHIELD) {
                            if (hp_frac < 70) { act = ACT_DEF_SKILL; a0 = 0; }
                            else {
                                int ally = -1; i64 best = 65;
                                for (int i = 1; i <= 2; ++i) {
                                    if (!u[i].alive) continue;
                                    if (dist(me, u[i]) > 16000) continue;
                                    i64 f = u[i].hp * 100 / (u[i].max_hp > 0 ? u[i].max_hp : 10000);
                                    if (f < best) { best = f; ally = i; }
                                }
                                if (ally >= 0) { act = ACT_DEF_SKILL; a0 = ally; }
                            }
                        } else if (my_lo.def_s == DEF_GROWTH) {
                            if (hp_frac < 85 && me.growth_t <= 0) { act = ACT_DEF_SKILL; a0 = 0; }
                        } else if (my_lo.def_s == DEF_DEFLECT) {
                            bool pressure = (d_nearest < 14000);
                            for (int i = 3; i <= 5; ++i) {
                                if (u[i].alive && u[i].visible && u[i].windup_t > 0 &&
                                    (u[i].windup_kind == 3 || u[i].windup_kind == 4) && dist(me, u[i]) <= 30000)
                                    pressure = true;
                            }
                            if ((hp_frac < 60 || pressure) && tgt >= 0 && d_tgt <= 26000) {
                                act = ACT_DEF_SKILL; a0 = angTo(me, u[tgt]);
                            }
                        }
                    }

                    // 主武器小技能
                    if (act == ACT_NONE && !need_flee && me.cd_skill <= 0 && tgt >= 0) {
                        if (my_lo.main_w == WEP_ENERGY && d_tgt <= 35000) { act = ACT_SKILL; a0 = 0; a1 = 0; }
                        else if (my_lo.main_w == WEP_BLADE && d_tgt <= 9000) { act = ACT_SKILL; a0 = 0; a1 = 0; }
                    }

                    // 主武器普攻（带提前量）
                    if (act == ACT_NONE && !need_flee && me.cd_main <= 0 && me.cd_gcd <= 0) {
                        if (my_lo.main_w == WEP_STAFF) {
                            int ally = -1; i64 best = 92;
                            for (int i = 0; i <= 2; ++i) {
                                if (!u[i].alive) continue;
                                if (dist(me, u[i]) > 40000) continue;
                                i64 f = u[i].hp * 100 / (u[i].max_hp > 0 ? u[i].max_hp : 10000);
                                if (f < best) { best = f; ally = i; }
                            }
                            if (ally >= 0) { act = ACT_PRIMARY; a0 = ally; }
                        } else if (tgt >= 0) {
                            i64 spd = my_lo.main_w == WEP_SNIPER ? 4000 : 2000;
                            i64 k = d_tgt / spd;
                            i64 px = u[tgt].x + vx[tgt] * k / 2;
                            i64 py = u[tgt].y + vy[tgt] * k / 2;
                            i64 aim = atan2_mdeg(py - me.y, px - me.x);
                            if (my_lo.main_w == WEP_BLADE && d_tgt <= 7000) { act = ACT_PRIMARY; a0 = aim; }
                            else if (my_lo.main_w == WEP_ENERGY && d_tgt <= 38000) { act = ACT_PRIMARY; a0 = aim; }
                            else if (my_lo.main_w == WEP_SNIPER && d_tgt <= 70000) { act = ACT_PRIMARY; a0 = aim; }
                            else if (my_lo.sub_w == WEP_ENERGY && me.cd_sub <= 0 && d_tgt <= 38000) {
                                act = ACT_SECONDARY; a0 = aim;
                            }
                        }
                    }

                    // 位移技能
                    if (act == ACT_NONE && me.cd_move <= 0) {
                        if (my_lo.move_s == MOVE_DASH) {
                            if (melee && !need_flee && tgt >= 0 && d_tgt >= 8000 && d_tgt <= 24000) { act = ACT_MOVE_SKILL; a0 = angTo(me, u[tgt]); }
                            else if (ranged && tgt >= 0 && d_tgt < 10000) { act = ACT_MOVE_SKILL; a0 = angTo(u[tgt], me); }
                        } else if (my_lo.move_s == MOVE_HASTE) {
                            i64 dz = isqrt((me.x - cfg.zone_x) * (me.x - cfg.zone_x) + (me.y - cfg.zone_y) * (me.y - cfg.zone_y));
                            if (dz > 20000) { act = ACT_MOVE_SKILL; a0 = 0; }
                        }
                    }

                    // 移动决策：编队锚定占区，有限追击
                    if (act == ACT_NONE) {
                        bool hold = false;
                        i64 gx = cfg.zone_x, gy = cfg.zone_y;
                        if (hp_frac < 20) { gx = 0; gy = -86600; }
                        else if (hp_frac < retreat_line) { gx = 0; gy = -12000; }
                        else if (hp_on && hp_frac < 55 && d_nearest > 14000) { gx = cfg.hp_item_x; gy = 0; }
                        else if (sp_on && me.sp < 4000 && d_nearest > 16000 && (is_tank || is_sup)) { gx = cfg.sp_item_x; gy = 0; }
                        else if (tgt >= 0) {
                            if (melee) {
                                if (d_tgt <= 5500 && !need_flee) { hold = true; }
                                else if (d_tgt <= 16000 && u[tgt].y < 20000) { gx = u[tgt].x; gy = u[tgt].y; }
                            } else if (support) {
                                i64 ne = -1, ndn = 1000000;
                                for (int i = 3; i <= 5; ++i) {
                                    if (!u[i].alive || !u[i].visible) continue;
                                    i64 dn = dist(me, u[i]);
                                    if (dn < ndn) { ndn = dn; ne = i; }
                                }
                                if (ne >= 0 && ndn < 13000) {
                                    gx = me.x - (u[ne].x - me.x);
                                    gy = -15000;
                                } else {
                                    gx = cfg.zone_x; gy = cfg.zone_y - 4000;
                                }
                            } else {
                                gx = cfg.zone_x; gy = cfg.zone_y - 8000;
                                if (d_tgt < 15000) {
                                    // 切线环绕，避免直线后退把后背交给刀
                                    i64 base = angTo(me, u[tgt]);
                                    i64 tan = base + 90000;
                                    if (sin_mdeg(tan) > 0) tan = base - 90000;
                                    gx = me.x + tdiv(6000 * cos_mdeg(tan), TRIG_SCALE);
                                    gy = me.y + tdiv(6000 * sin_mdeg(tan), TRIG_SCALE);
                                    if (gy < -15000) gy = -15000;
                                } else if (d_tgt > 30000) { gx = u[tgt].x; gy = u[tgt].y; }
                            }
                        }
                        if (!hold) {
                            if (gy > 20000) gy = 20000;
                            if (gy < -40000) gy = -40000;
                            if (gx > 80000) gx = 80000;
                            if (gx < -80000) gx = -80000;
                            act = ACT_MOVE; a0 = nav.find_next_dir(cfg, me.x, me.y, gx, gy, my_rad, true); a1 = 1000;
                        }
                    }
                }
            }
        }

        if (tgt >= 0) msg = tgt;
        std::cout << act << ' ' << a0 << ' ' << a1 << ' ' << a2 << ' ' << msg << std::endl;
    }
    return 0;
}
