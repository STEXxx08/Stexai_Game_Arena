// baseline.cpp —— 平衡标准基准陪练队（大刀激光 + 中狙击死宣 + 小法杖祝福）
// 基础档使用直接瞄准与独立选敌，保留弹道闪避、治疗和占区。
#include "hexarena.hpp"
#include "tactics.hpp"
#include <iostream>
#include <vector>

using namespace hexarena;

namespace {

inline i64 d2(i64 x0, i64 y0, i64 x1, i64 y1) {
    const i64 dx = x1 - x0, dy = y1 - y0;
    return dx * dx + dy * dy;
}

inline i64 unit_rad(int body) {
    return body == BODY_LARGE ? 1500 : (body == BODY_MEDIUM ? 1000 : 600);
}

inline i64 body_spd(int body) {
    return body_base_speed(body);
}

bool is_legal(const Config& cfg, i64 x, i64 y, i64 rad, bool allow_water) {
    if (!NavGrid::inside_hex(cfg, x, y, rad)) return false;
    for (const Rect& w : cfg.walls) {
        if (x >= w.x0 - rad && x <= w.x1 + rad && y >= w.y0 - rad && y <= w.y1 + rad) return false;
    }
    if (!allow_water) {
        for (const Rect& w : cfg.waters) {
            if (x >= w.x0 - rad && x <= w.x1 + rad && y >= w.y0 - rad && y <= w.y1 + rad) return false;
        }
    }
    return true;
}

bool los_clear(const Config& cfg, i64 x0, i64 y0, i64 x1, i64 y1, i64 rad = 250) {
    return !NavGrid::segment_hits_wall(cfg, x0, y0, x1, y1, rad);
}

i64 safe_move_dir(const Config& cfg, i64 x, i64 y, i64 want_d, i64 rad, i64 step_len, bool dash = false) {
    static const i64 offs[] = {0, 22000, -22000, 45000, -45000, 75000, -75000, 110000, -110000, 150000, -150000};
    for (i64 off : offs) {
        const i64 d = norm_mdeg(want_d + off);
        const i64 nx = x + tdiv(step_len * cos_mdeg(d), TRIG_SCALE);
        const i64 ny = y + tdiv(step_len * sin_mdeg(d), TRIG_SCALE);
        if (is_legal(cfg, nx, ny, rad, dash)) return d;
    }
    return norm_mdeg(want_d);
}

i64 staff_heal_amount(i64 max_hp, i64 grievous_t) {
    const i64 amount = staff_base_heal(max_hp);
    return grievous_t > INPUT_DELAY ? amount * 3 / 5 : amount;
}

int pick_staff_heal(const UnitObs u[6], const UnitObs& me, i64& target) {
    i64 sc[3] = {-1, -1, -1};
    for (int i = 0; i < 3; ++i) {
        if (!u[i].alive || d2(me.x, me.y, u[i].x, u[i].y) > 40000LL * 40000LL) continue;
        const i64 miss = u[i].max_hp - u[i].hp;
        if (miss >= 400) sc[i] = imin(miss, staff_heal_amount(u[i].max_hp, u[i].grievous_t)) + (u[i].hp * 3 < u[i].max_hp ? 4500 : 0);
    }
    int b0 = -1;
    for (int i = 0; i < 3; ++i) if (sc[i] > 0 && (b0 < 0 || sc[i] > sc[b0])) b0 = i;
    if (b0 < 0) return 0;
    target = b0;
    return int(imin(staff_heal_amount(u[b0].max_hp, u[b0].grievous_t), u[b0].max_hp - u[b0].hp));
}

}  // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::string magic;
    i64 ver = 0;
    if (!(std::cin >> magic >> ver)) return 0;

    Config cfg;
    i64 steps, hpx, spx;
    std::cin >> steps >> cfg.hex_r >> cfg.hex_h >> cfg.spawn_r
             >> cfg.zone_x >> cfg.zone_y >> cfg.zone_r >> hpx >> spx >> cfg.item_r;
    cfg.steps = steps; cfg.hp_item_x = hpx; cfg.sp_item_x = spx;

    int team_idx, slot_in_team;
    i64 step_ms, first_ms;
    std::cin >> team_idx >> slot_in_team >> step_ms >> first_ms;

    size_t nw, nwa;
    std::cin >> nw >> nwa;
    cfg.walls.resize(nw);
    cfg.waters.resize(nwa);
    for (size_t i = 0; i < nw; ++i) std::cin >> cfg.walls[i].x0 >> cfg.walls[i].y0 >> cfg.walls[i].x1 >> cfg.walls[i].y1;
    for (size_t i = 0; i < nwa; ++i) std::cin >> cfg.waters[i].x0 >> cfg.waters[i].y0 >> cfg.waters[i].x1 >> cfg.waters[i].y1;

    i64 round_idx = 0, prev_my = -1, prev_op = -1;
    std::cin >> round_idx >> prev_my >> prev_op;
    for (int i = 0; i < 6; ++i) {
        int b, mw, sw, mv, df, ul;
        std::cin >> b >> mw >> sw >> mv >> df >> ul;
    }

    NavGrid nav;
    nav.build(cfg);

    Loadout my_lo;
    if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_BLADE,  WEP_ENERGY, MOVE_DASH,    DEF_DEFLECT, ULT_LASER, true};
    else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_SNIPER, WEP_ENERGY, MOVE_HASTE,   DEF_SHIELD,  ULT_DEATH, true};
    else                        my_lo = {BODY_SMALL,  WEP_STAFF,  WEP_ENERGY, MOVE_DASH,    DEF_GROWTH,  ULT_BLESS, true};

    static const Loadout preset[3] = {{0,2,0,0,0,0,true}, {1,1,0,2,1,1,true}, {2,3,3,0,2,3,true}};
    my_lo=preset[slot_in_team];
    std::cout << my_lo.body << ' ' << my_lo.main_w << ' ' << my_lo.sub_w << ' '
              << my_lo.move_s << ' ' << my_lo.def_s << ' ' << my_lo.ult_s << std::endl;

    Loadout init_los[6]{};
    for (int i = 0; i < 6; ++i) {
        std::cin >> init_los[i].body >> init_los[i].main_w >> init_los[i].sub_w
                 >> init_los[i].move_s >> init_los[i].def_s >> init_los[i].ult_s;
    }
    std::cout << 0 << std::endl;
    i64 tm0 = 0, tm1 = 0, tm2 = 0;
    std::cin >> tm0 >> tm1 >> tm2;
    std::cout << init_los[0].body << ' ' << init_los[0].main_w << ' ' << init_los[0].sub_w << ' '
              << init_los[0].move_s << ' ' << init_los[0].def_s << ' ' << init_los[0].ult_s << std::endl;

    Loadout los[6]{};
    for (int i = 0; i < 6; ++i) {
        std::cin >> los[i].body >> los[i].main_w >> los[i].sub_w >> los[i].move_s >> los[i].def_s >> los[i].ult_s;
    }
    my_lo = los[0];

    const i64 my_rad = unit_rad(my_lo.body);
    const i64 my_spd = body_spd(my_lo.body);
    i64 prev_sniper_windup = 0, double_charge_k = 0;

    i64 t, left, my_sc, opp_sc, zone_prog, hp_tmr, sp_tmr;
    int zone_owner, hp_on, sp_on;
    size_t n_projs;
    while (std::cin >> t >> left >> my_sc >> opp_sc >> zone_owner >> zone_prog >> hp_on >> hp_tmr >> sp_on >> sp_tmr >> n_projs) {
        UnitObs u[6];
        for (int i = 0; i < 6; ++i) {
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
        }
        std::vector<ProjObs> projs(n_projs);
        for (size_t i = 0; i < n_projs; ++i) {
            std::cin >> projs[i].kind >> projs[i].team >> projs[i].x >> projs[i].y >> projs[i].vx >> projs[i].vy >> projs[i].radius >> projs[i].target_slot;
        }

        const UnitObs& me = u[0];
        if (!me.alive) {
            prev_sniper_windup = double_charge_k = 0;
            std::cout << "0 0 0 0 0" << std::endl;
            continue;
        }

        if (me.double_fire_cd == 6) double_charge_k = iclamp(9 - prev_sniper_windup, 0LL, 8LL);
        else if (me.double_fire_cd == 0) double_charge_k = 0;
        prev_sniper_windup = me.windup_kind == 3 ? me.windup_t : 0;

        int near_e = -1, pri_e = -1;
        i64 near_d2 = 0, best_score = -1000000000LL;
        for (int i = 3; i < 6; ++i) {
            if (!u[i].alive || !u[i].visible) continue;
            const i64 dist_sq = d2(me.x, me.y, u[i].x, u[i].y);
            const i64 d = isqrt(dist_sq);
            if (near_e < 0 || dist_sq < near_d2) { near_e = i; near_d2 = dist_sq; }
            i64 sc = (u[i].max_hp - u[i].hp) * 2 - d / 5 + (u[i].invuln_t > 0 ? -25000 : 0);
            if (los_clear(cfg, me.x, me.y, u[i].x, u[i].y)) sc += 5000;
            if (pri_e < 0 || sc > best_score) { pri_e = i; best_score = sc; }
        }
        const i64 my_msg = 0;

        if (me.laser_t > 0) {
            const int tg = (near_e >= 0) ? near_e : pri_e;
            if (tg >= 0) {
                std::cout << ACT_ULT << ' ' << atan2_mdeg(u[tg].y - me.y, u[tg].x - me.x) << " 0 0 " << my_msg << std::endl;
            } else {
                std::cout << "0 0 0 0 " << my_msg << std::endl;
            }
            continue;
        }

        bool dodge_proj = false, dodge_non_death = false;
        i64 threat_dir = 0, dodge_vec_d = 0;
        i64 min_t_hit = 999;
        for (const auto& pr : projs) {
            if (pr.team == 0) continue;
            const i64 spd2 = pr.vx * pr.vx + pr.vy * pr.vy;
            if (spd2 <= 0) continue;
            const i64 rx = me.x - pr.x, ry = me.y - pr.y;
            const i64 dot = rx * pr.vx + ry * pr.vy;
            if (dot < -pr.radius * isqrt(spd2)) continue;
            const i64 t_hit = imin(14, imax(0, tdiv(dot, spd2)));
            if (t_hit > 3) continue;
            const i64 cx = pr.x + pr.vx * t_hit, cy = pr.y + pr.vy * t_hit;
            const i64 hit_r = my_rad + pr.radius + 350;
            if (d2(me.x, me.y, cx, cy) <= hit_r * hit_r && t_hit < min_t_hit) {
                min_t_hit = t_hit;
                dodge_proj = true;
                if (pr.kind != 3) dodge_non_death = true;
                threat_dir = atan2_mdeg(-pr.vy, -pr.vx);
                const i64 p1 = norm_mdeg(atan2_mdeg(pr.vy, pr.vx) + 90000);
                const i64 p2 = norm_mdeg(atan2_mdeg(pr.vy, pr.vx) - 90000);
                const i64 x1 = me.x + tdiv(my_spd * 3 * cos_mdeg(p1), TRIG_SCALE);
                const i64 y1 = me.y + tdiv(my_spd * 3 * sin_mdeg(p1), TRIG_SCALE);
                const i64 x2 = me.x + tdiv(my_spd * 3 * cos_mdeg(p2), TRIG_SCALE);
                const i64 y2 = me.y + tdiv(my_spd * 3 * sin_mdeg(p2), TRIG_SCALE);
                bool ok1 = is_legal(cfg, x1, y1, my_rad, false);
                bool ok2 = is_legal(cfg, x2, y2, my_rad, false);
                if (ok1 && !ok2) dodge_vec_d = p1;
                else if (ok2 && !ok1) dodge_vec_d = p2;
                else dodge_vec_d = (d2(x1, y1, cfg.zone_x, cfg.zone_y) <= d2(x2, y2, cfg.zone_x, cfg.zone_y)) ? p1 : p2;
            }
        }

        int wind_threat = -1, phantom_target = -1;
        for (int i = 3; i < 6; ++i) {
            if (!u[i].alive || !u[i].visible) continue;
            const int a = int(u[i].windup_arg0);
            if (u[i].windup_kind == 8 && u[i].windup_t > INPUT_DELAY &&
                a >= 0 && a < 3 && u[a].alive && u[a].stealth_t == 0 && u[a].unstop_t <= u[i].windup_t) {
                phantom_target = a;
            }
            const i64 dist = isqrt(d2(me.x, me.y, u[i].x, u[i].y));
            const i64 to_me = atan2_mdeg(me.y - u[i].y, me.x - u[i].x);
            if (sparring::sniper_windup(u[i].windup_kind) && u[i].windup_t > 0 && u[i].windup_t <= 10 &&
                iabs(angle_diff_mdeg(u[i].dir, to_me)) <= 22000 && los_clear(cfg, u[i].x, u[i].y, me.x, me.y)) {
                wind_threat = i;
                threat_dir = atan2_mdeg(u[i].y - me.y, u[i].x - me.x);
                if (!dodge_proj) dodge_vec_d = norm_mdeg(to_me + (slot_in_team == 1 ? 90000 : -90000));
            } else if ((u[i].windup_kind == 1 || u[i].windup_kind == 2) && dist <= 7800) {
                wind_threat = i;
                threat_dir = atan2_mdeg(u[i].y - me.y, u[i].x - me.x);
            } else if (u[i].laser_t > 0 && dist <= 95000 && iabs(angle_diff_mdeg(u[i].dir, to_me)) <= 22000) {
                wind_threat = i;
                dodge_proj = true;
                dodge_vec_d = norm_mdeg(to_me + 90000);
            }
        }

        if (phantom_target == 0 && my_lo.move_s == MOVE_STEALTH && me.cd_move == 0) {
            std::cout << ACT_MOVE_SKILL << " 0 0 0 " << my_msg << std::endl;
            continue;
        }
        if (phantom_target >= 0 && my_lo.ult_s == ULT_BLESS && me.sp >= cfg.sp_max &&
            u[phantom_target].ult_target_cd[ULT_BLESS] == 0 &&
            d2(me.x, me.y, u[phantom_target].x, u[phantom_target].y) <= (BLESS_TARGET_RANGE - 2000) * (BLESS_TARGET_RANGE - 2000)) {
            std::cout << ACT_ULT << ' ' << phantom_target << " 0 0 " << my_msg << std::endl;
            continue;
        }
        if (phantom_target >= 0 && my_lo.def_s == DEF_SHIELD && me.cd_def == 0 &&
            u[phantom_target].shield == 0 &&
            d2(me.x, me.y, u[phantom_target].x, u[phantom_target].y) <= 15500LL * 15500LL) {
            std::cout << ACT_DEF_SKILL << ' ' << phantom_target << " 0 0 " << my_msg << std::endl;
            continue;
        }

        if (sparring::blade_windup(me.windup_kind) && me.windup_t > INPUT_DELAY && near_e >= 0) {
            UnitObs target = u[near_e];
            target.body = los[near_e].body;
            const i64 aim = atan2_mdeg(target.y - me.y, target.x - me.x);
            const i64 advance = sparring::blade_advance(cfg, me.x, me.y, me.dir, aim, my_lo.body, target, 1000);
            std::cout << (me.windup_kind == 1 ? ACT_PRIMARY : ACT_SECONDARY) << ' '
                      << aim << ' ' << advance << " 0 " << my_msg << std::endl;
            continue;
        }

        // 1. 狙击前摇与第二枪窗口追瞄，保留满蓄式打法。
        if (my_lo.main_w == WEP_SNIPER && (me.windup_kind == 3 || me.double_fire_cd >= 4) &&
            pri_e >= 0 && los_clear(cfg, me.x, me.y, u[pri_e].x, u[pri_e].y)) {
            const i64 k = me.windup_kind == 3 ? 8 : imin(8LL, double_charge_k + 2);
            const i64 range = 48000 + 4000 * k;
            if (d2(me.x, me.y, u[pri_e].x, u[pri_e].y) <= range * range) {
                const i64 aim = atan2_mdeg(u[pri_e].y - me.y, u[pri_e].x - me.x);
                std::cout << ACT_PRIMARY << ' ' << aim << " 0 0 " << my_msg << std::endl;
                continue;
            }
        }

        // 2. 防御技能及时响应
        if (me.cd_def == 0) {
            if (my_lo.def_s == DEF_DEFLECT && dodge_non_death && min_t_hit <= 5) {
                std::cout << ACT_DEF_SKILL << ' ' << threat_dir << " 0 0 " << my_msg << std::endl;
                continue;
            }
            if (my_lo.def_s == DEF_SHIELD) {
                int sh_tg = -1;
                if ((dodge_proj && min_t_hit <= 9) || me.hp * 10 <= me.max_hp * 6) sh_tg = 0;
                else {
                    for (int k = 1; k <= 2; ++k) {
                        if (u[k].alive && u[k].hp * 10 <= u[k].max_hp * 5 && d2(me.x, me.y, u[k].x, u[k].y) <= 15500LL * 15500LL) sh_tg = k;
                    }
                }
                if (sh_tg >= 0) {
                    std::cout << ACT_DEF_SKILL << ' ' << sh_tg << " 0 0 " << my_msg << std::endl;
                    continue;
                }
            }
            if (my_lo.def_s == DEF_GROWTH && ((me.hp * 10 <= me.max_hp * 8 && (near_e >= 0 || dodge_proj)) || (dodge_proj && min_t_hit <= 8))) {
                std::cout << ACT_DEF_SKILL << " 0 0 0 " << my_msg << std::endl;
                continue;
            }
        }

        // 3. 大招时机
        if (me.sp >= 10000) {
            if (my_lo.ult_s == ULT_BLESS) {
                int bl_tg = -1;
                for (int k = 0; k < 3; ++k) {
                    if (u[k].alive && u[k].ult_target_cd[ULT_BLESS] == 0 && u[k].hp * 10 <= u[k].max_hp * 5 && d2(me.x, me.y, u[k].x, u[k].y) <= BLESS_TARGET_RANGE * BLESS_TARGET_RANGE) bl_tg = k;
                }
                if (bl_tg >= 0) {
                    std::cout << ACT_ULT << ' ' << bl_tg << " 0 0 " << my_msg << std::endl;
                    continue;
                }
            } else if (my_lo.ult_s == ULT_DEATH && pri_e >= 0 && u[pri_e].ult_target_cd[ULT_DEATH] == 0) {
                if (u[pri_e].hp <= 6500 || d2(me.x, me.y, u[pri_e].x, u[pri_e].y) <= 75000LL * 75000LL) {
                    std::cout << ACT_ULT << ' ' << pri_e << " 0 0 " << my_msg << std::endl;
                    continue;
                }
            } else if (my_lo.ult_s == ULT_LASER && near_e >= 0 && near_d2 >= 11000LL * 11000LL && near_d2 <= 65000LL * 65000LL && me.hp * 10 >= me.max_hp * 4) {
                std::cout << ACT_ULT << ' ' << atan2_mdeg(u[near_e].y - me.y, u[near_e].x - me.x) << " 0 0 " << my_msg << std::endl;
                continue;
            }
        }

        // 4. 位移技能
        if (me.cd_move == 0) {
            if (my_lo.move_s == MOVE_DASH) {
                if ((dodge_proj && min_t_hit <= 8 && me.hp * 2 <= me.max_hp) || wind_threat >= 0) {
                    const i64 dd = safe_move_dir(cfg, me.x, me.y, dodge_vec_d, my_rad, 6000, true);
                    std::cout << ACT_MOVE_SKILL << ' ' << dd << " 0 0 " << my_msg << std::endl;
                    continue;
                }
                if (my_lo.main_w == WEP_BLADE && near_e >= 0) {
                    const i64 ed = isqrt(near_d2);
                    if (ed >= 8500 && ed <= 18500 && los_clear(cfg, me.x, me.y, u[near_e].x, u[near_e].y)) {
                        const i64 dd = safe_move_dir(cfg, me.x, me.y, atan2_mdeg(u[near_e].y - me.y, u[near_e].x - me.x), my_rad, 6000, true);
                        std::cout << ACT_MOVE_SKILL << ' ' << dd << " 0 0 " << my_msg << std::endl;
                        continue;
                    }
                }
            } else if (my_lo.move_s == MOVE_STEALTH && (me.hp * 10 <= me.max_hp * 4 || (dodge_proj && min_t_hit <= 9))) {
                std::cout << ACT_MOVE_SKILL << " 0 0 0 " << my_msg << std::endl;
                continue;
            } else if (my_lo.move_s == MOVE_HASTE && ((near_e >= 0 && near_d2 < 18000LL * 18000LL) || me.slow_t >= 16) && my_lo.main_w == WEP_SNIPER) {
                std::cout << ACT_MOVE_SKILL << " 0 0 0 " << my_msg << std::endl;
                continue;
            }
        }

        // 5. 高收益法杖治疗
        i64 heal_target = 0;
        const int miss_hp = (my_lo.main_w == WEP_STAFF) ? pick_staff_heal(u, me, heal_target) : 0;
        if (my_lo.main_w == WEP_STAFF && me.cd_main == 0 && me.cd_gcd == 0 && miss_hp >= 800) {
            std::cout << ACT_PRIMARY << ' ' << heal_target << " 0 0 " << my_msg << std::endl;
            continue;
        }
        if (my_lo.sub_w == WEP_STAFF && me.cd_main > 0 && me.cd_sub == 0 && me.cd_gcd == 0 && miss_hp >= 1000) {
            std::cout << ACT_SECONDARY << ' ' << heal_target << " 0 0 " << my_msg << std::endl;
            continue;
        }
        if (my_lo.main_w == WEP_STAFF && me.cd_skill == 0 && !dodge_proj) {
            int support = -1;
            i64 value = 2400;
            for (int a = 0; a < 3; ++a) {
                if (!u[a].alive || d2(me.x, me.y, u[a].x, u[a].y) > 58000LL * 58000LL) continue;
                const i64 gain = sparring::trap_support_value(u[a], INPUT_DELAY + 10);
                if (gain > value) { support = a; value = gain; }
            }
            if (support >= 0) {
                std::cout << ACT_SKILL << ' ' << u[support].x << ' ' << u[support].y
                          << " 0 " << my_msg << std::endl;
                continue;
            }
        }

        // 6. 主副武器输出与小技能
        const bool urgent_dodge = (dodge_proj && min_t_hit <= 5);
        if (!urgent_dodge && pri_e >= 0) {
            const i64 dist = isqrt(d2(me.x, me.y, u[pri_e].x, u[pri_e].y));
            const bool has_los = los_clear(cfg, me.x, me.y, u[pri_e].x, u[pri_e].y);
            const i64 b_reach = my_rad + 6000 + unit_rad(los[pri_e].body) - 300;

            if (my_lo.main_w == WEP_BLADE) {
                if (me.cd_skill == 0 && ((near_e >= 0 && isqrt(near_d2) <= b_reach + 2800) || (dodge_proj && min_t_hit <= 11))) {
                    std::cout << ACT_SKILL << " 0 0 0 " << my_msg << std::endl;
                    continue;
                }
                if (near_e >= 0 && isqrt(near_d2) <= b_reach && me.cd_main == 0 && me.cd_gcd == 0) {
                    const i64 aim = atan2_mdeg(u[near_e].y - me.y, u[near_e].x - me.x);
                    std::cout << ACT_PRIMARY << ' ' << aim << " 0 0 " << my_msg << std::endl;
                    continue;
                }
            } else if (my_lo.main_w == WEP_SNIPER && has_los && dist <= 78000) {
                if (me.cd_skill == 0 && me.cd_main <= 5 && u[pri_e].hp > 4000) {
                    std::cout << ACT_SKILL << " 0 0 0 " << my_msg << std::endl;
                    continue;
                }
                if (me.cd_main == 0 && me.cd_gcd == 0) {
                    const i64 aim = atan2_mdeg(u[pri_e].y - me.y, u[pri_e].x - me.x);
                    std::cout << ACT_PRIMARY << ' ' << aim << " 0 0 " << my_msg << std::endl;
                    continue;
                }
            } else if (my_lo.main_w == WEP_STAFF && me.cd_skill == 0 && dist <= 58000) {
                std::cout << ACT_SKILL << ' ' << u[pri_e].x << ' ' << u[pri_e].y
                          << " 0 " << my_msg << std::endl;
                continue;
            }

            if (my_lo.sub_w == WEP_ENERGY && dist <= 48000 && me.cd_sub == 0 && me.cd_gcd == 0 &&
                los_clear(cfg, me.x, me.y, u[pri_e].x, u[pri_e].y, cfg.rad_energy)) {
                const i64 aim = atan2_mdeg(u[pri_e].y - me.y, u[pri_e].x - me.x);
                std::cout << ACT_SECONDARY << ' ' << aim << " 0 0 " << my_msg << std::endl;
                continue;
            }
        }
        if (my_lo.main_w == WEP_STAFF && me.cd_main == 0 && me.cd_gcd == 0 && miss_hp >= 400) {
            std::cout << ACT_PRIMARY << ' ' << heal_target << " 0 0 " << my_msg << std::endl;
            continue;
        }

        // 7. 走位：躲弹道 -> 抢道具 -> 占区与拉扯距离
        if (dodge_proj) {
            const i64 md = safe_move_dir(cfg, me.x, me.y, dodge_vec_d, my_rad, my_spd * 2, false);
            std::cout << ACT_MOVE << ' ' << md << " 1000 0 " << my_msg << std::endl;
            continue;
        }

        i64 gx = cfg.zone_x, gy = cfg.zone_y;
        if (slot_in_team == 1) { gx -= 8000; gy -= 12000; }
        else if (slot_in_team == 2) { gx += 5000; gy -= 9000; }
        sparring::repair_zone_anchor(cfg, my_rad, gx, gy);

        if ((hp_on || hp_tmr <= 40) && me.hp * 10 <= me.max_hp * 7 && d2(me.x, me.y, hpx, 0) < 70000LL * 70000LL) {
            gx = hpx; gy = 0;
        } else if ((sp_on || sp_tmr <= 35) && me.sp < 8500 && slot_in_team != 0 && d2(me.x, me.y, spx, 0) < 65000LL * 65000LL) {
            gx = spx; gy = 0;
        } else if (my_lo.main_w == WEP_BLADE && near_e >= 0 && (zone_owner == 0 || near_d2 <= 26000LL * 26000LL)) {
            gx = u[near_e].x; gy = u[near_e].y;
        } else if (my_lo.main_w == WEP_SNIPER && near_e >= 0) {
            const i64 ed = isqrt(near_d2);
            const i64 away = atan2_mdeg(me.y - u[near_e].y, me.x - u[near_e].x);
            if (ed < 28000) {
                gx = me.x + tdiv(16000 * cos_mdeg(away), TRIG_SCALE);
                gy = me.y + tdiv(16000 * sin_mdeg(away), TRIG_SCALE);
            }
        } else if (my_lo.main_w == WEP_STAFF) {
            if (near_e >= 0 && near_d2 < 16000LL * 16000LL && (los[near_e].main_w == WEP_BLADE || los[near_e].sub_w == WEP_BLADE)) {
                const i64 away = atan2_mdeg(me.y - u[near_e].y, me.x - u[near_e].x);
                gx = me.x + tdiv(16000 * cos_mdeg(away), TRIG_SCALE);
                gy = me.y + tdiv(16000 * sin_mdeg(away), TRIG_SCALE);
            } else {
                const int anchor = u[0].alive && u[1].alive && u[0].hp <= u[1].hp ? 0 : (u[1].alive ? 1 : 0);
                if (anchor > 0 && d2(me.x, me.y, u[anchor].x, u[anchor].y) > 22000LL * 22000LL) {
                    gx = u[anchor].x; gy = u[anchor].y - 8000;
                }
            }
        }

        if (d2(me.x, me.y, gx, gy) <= 2200LL * 2200LL) {
            std::cout << "0 0 0 0 " << my_msg << std::endl;
        } else {
            const i64 raw_d = nav.find_next_dir(cfg, me.x, me.y, gx, gy, my_rad, true);
            const i64 md = safe_move_dir(cfg, me.x, me.y, raw_d, my_rad, my_spd * 2, false);
            std::cout << ACT_MOVE << ' ' << md << " 1000 0 " << my_msg << std::endl;
        }
    }
    return 0;
}
