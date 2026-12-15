// rookie.cpp —— 入门级最弱陪练队（约 -1000 分档：有基础寻路、道具拾取与简单技能衔接，无弹道躲避与速度预判）
#include "hexarena.hpp"
#include "tactics.hpp"
#include <iostream>
#include <string>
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

inline bool los_clear(const Config& cfg, i64 x0, i64 y0, i64 x1, i64 y1, i64 rad = 250) {
    return !NavGrid::segment_hits_wall(cfg, x0, y0, x1, y1, rad);
}

i64 staff_heal_amount(i64 max_hp, i64 grievous_t) {
    const i64 amount = staff_base_heal(max_hp);
    return grievous_t > INPUT_DELAY ? amount * 3 / 5 : amount;
}

}  // namespace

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
    for (size_t i = 0; i < n_walls; ++i) {
        std::cin >> cfg.walls[i].x0 >> cfg.walls[i].y0 >> cfg.walls[i].x1 >> cfg.walls[i].y1;
    }
    for (size_t i = 0; i < n_waters; ++i) {
        std::cin >> cfg.waters[i].x0 >> cfg.waters[i].y0 >> cfg.waters[i].x1 >> cfg.waters[i].y1;
    }

    i64 round_idx = 0, prev_my = -1, prev_op = -1;
    std::cin >> round_idx >> prev_my >> prev_op;
    for (int i = 0; i < 6; ++i) {
        int b, mw, sw, mv, df, ul;
        std::cin >> b >> mw >> sw >> mv >> df >> ul;
    }

    NavGrid nav;
    nav.build(cfg);

    Loadout init_lo{BODY_MEDIUM, WEP_ENERGY, WEP_SNIPER, MOVE_DASH, DEF_SHIELD, ULT_LASER, true};
    if (slot_in_team == 0)      init_lo = {BODY_LARGE,  WEP_BLADE,  WEP_ENERGY, MOVE_DASH, DEF_GROWTH, ULT_LASER, true};
    else if (slot_in_team == 1) init_lo = {BODY_MEDIUM, WEP_ENERGY, WEP_SNIPER, MOVE_DASH, DEF_SHIELD, ULT_LASER, true};
    else                        init_lo = {BODY_MEDIUM, WEP_STAFF,  WEP_ENERGY, MOVE_DASH, DEF_SHIELD, ULT_BLESS, true};

    std::cout << init_lo.body << ' ' << init_lo.main_w << ' ' << init_lo.sub_w << ' '
              << init_lo.move_s << ' ' << init_lo.def_s << ' ' << init_lo.ult_s << std::endl;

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
        std::cin >> los[i].body >> los[i].main_w >> los[i].sub_w
                 >> los[i].move_s >> los[i].def_s >> los[i].ult_s;
    }
    const Loadout my_lo = los[0];
    const i64 my_rad = unit_rad(my_lo.body);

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
        for (size_t i = 0; i < n_projs; ++i) {
            i64 k, tm, px, py, vx, vy, rad;
            int tg;
            std::cin >> k >> tm >> px >> py >> vx >> vy >> rad >> tg;
        }

        const UnitObs& me = u[0];
        if (!me.alive) {
            std::cout << "0 0 0 0 0" << std::endl;
            continue;
        }

        int best_e = -1;
        i64 best_d2 = 0;
        for (int i = 3; i < 6; ++i) {
            if (!u[i].alive || !u[i].visible) continue;
            const i64 dist_sq = d2(me.x, me.y, u[i].x, u[i].y);
            if (best_e < 0 || dist_sq < best_d2) { best_e = i; best_d2 = dist_sq; }
        }

        int hurt_ally = -1;
        i64 best_heal = 0;
        for (int i = 0; i < 3; ++i) {
            if (!u[i].alive || d2(me.x, me.y, u[i].x, u[i].y) > 40000LL * 40000LL) continue;
            const i64 miss = u[i].max_hp - u[i].hp;
            const i64 heal = staff_heal_amount(u[i].max_hp, u[i].grievous_t);
            if (miss >= heal && heal > best_heal) { best_heal = heal; hurt_ally = i; }
        }

        int phantom_target = -1;
        for (int e = 3; e < 6; ++e) {
            const int a = int(u[e].windup_arg0);
            if (u[e].alive && u[e].visible && u[e].windup_kind == 8 && u[e].windup_t > INPUT_DELAY &&
                a >= 0 && a < 3 && u[a].alive && u[a].stealth_t == 0 && u[a].unstop_t <= u[e].windup_t) {
                phantom_target = a;
                break;
            }
        }

        i64 act = ACT_NONE, a0 = 0, a1 = 0, a2 = 0;
        const i64 dist = (best_e >= 0) ? isqrt(best_d2) : 0;
        const bool has_los = (best_e >= 0) && los_clear(cfg, me.x, me.y, u[best_e].x, u[best_e].y);
        const bool energy_los = (best_e >= 0) && los_clear(cfg, me.x, me.y, u[best_e].x, u[best_e].y, cfg.rad_energy);
        const i64 aim = (best_e >= 0) ? atan2_mdeg(u[best_e].y - me.y, u[best_e].x - me.x) : 0;

        if (me.laser_t > 0 && best_e >= 0) {
            act = ACT_ULT;
            a0 = aim;
        } else if (best_e >= 0 && sparring::sniper_windup(me.windup_kind)) {
            act = me.windup_kind == 4 ? ACT_SECONDARY : ACT_PRIMARY;
            a0 = aim;
        } else if (best_e >= 0 && sparring::blade_windup(me.windup_kind) && me.windup_t > INPUT_DELAY) {
            UnitObs target = u[best_e];
            target.body = los[best_e].body;
            act = me.windup_kind == 1 ? ACT_PRIMARY : ACT_SECONDARY;
            a0 = aim;
            a1 = sparring::blade_advance(cfg, me.x, me.y, me.dir, aim, my_lo.body, target, 500);
        } else if (me.sp >= 10000 && my_lo.ult_s == ULT_BLESS && phantom_target >= 0 &&
                   u[phantom_target].ult_target_cd[ULT_BLESS] == 0 &&
                   d2(me.x, me.y, u[phantom_target].x, u[phantom_target].y) <= BLESS_TARGET_RANGE * BLESS_TARGET_RANGE) {
            act = ACT_ULT;
            a0 = phantom_target;
        } else if (me.cd_def == 0 && my_lo.def_s == DEF_SHIELD && phantom_target >= 0 &&
                   u[phantom_target].shield == 0 &&
                   d2(me.x, me.y, u[phantom_target].x, u[phantom_target].y) <= 15500LL * 15500LL) {
            act = ACT_DEF_SKILL;
            a0 = phantom_target;
        } else if (me.sp >= 10000 && my_lo.ult_s == ULT_BLESS && hurt_ally >= 0 && u[hurt_ally].ult_target_cd[ULT_BLESS] == 0 && u[hurt_ally].hp * 2 <= u[hurt_ally].max_hp) {
            act = ACT_ULT;
            a0 = hurt_ally;
        } else if (me.sp >= 10000 && my_lo.ult_s == ULT_LASER && best_e >= 0 && dist <= 38000) {
            act = ACT_ULT;
            a0 = aim;
        } else if (me.cd_def == 0 && me.hp * 2 <= me.max_hp) {
            act = ACT_DEF_SKILL;
            a0 = 0;
        } else if (me.cd_move == 0 && my_lo.move_s == MOVE_DASH && my_lo.main_w == WEP_BLADE && best_e >= 0 && dist >= 8500 && dist <= 18000) {
            act = ACT_MOVE_SKILL;
            a0 = aim;
        } else if (my_lo.main_w == WEP_STAFF && me.cd_main == 0 && me.cd_gcd == 0 && hurt_ally >= 0) {
            act = ACT_PRIMARY;
            a0 = hurt_ally;
        } else if (my_lo.main_w == WEP_STAFF && me.cd_skill == 0 && hurt_ally >= 0 &&
                   u[hurt_ally].grievous_t > INPUT_DELAY + 10) {
            act = ACT_SKILL;
            a0 = u[hurt_ally].x;
            a1 = u[hurt_ally].y;
        } else if (best_e >= 0 && my_lo.main_w == WEP_BLADE && me.cd_skill == 0 && dist <= 9000) {
            act = ACT_SKILL;
        } else if (best_e >= 0 && my_lo.main_w == WEP_ENERGY && me.cd_skill == 0 &&
                   me.cd_main <= ENERGY_BOLT_OVERLOAD_CD && energy_los && dist <= 42000) {
            act = ACT_SKILL;
        } else if (best_e >= 0 && my_lo.main_w == WEP_BLADE && dist <= my_rad + 5200 && me.cd_main == 0 && me.cd_gcd == 0) {
            act = ACT_PRIMARY;
            a0 = aim;
        } else if (best_e >= 0 && my_lo.main_w == WEP_ENERGY && energy_los && dist <= 45000 && me.cd_main == 0 && me.cd_gcd == 0) {
            act = ACT_PRIMARY;
            a0 = aim;
        } else if (best_e >= 0 && my_lo.sub_w == WEP_SNIPER && has_los && dist <= 65000 && me.cd_sub == 0 && me.cd_gcd == 0) {
            act = ACT_SECONDARY;
            a0 = aim;
        } else if (best_e >= 0 && my_lo.sub_w == WEP_ENERGY && energy_los && dist <= 45000 && me.cd_sub == 0 && me.cd_gcd == 0) {
            act = ACT_SECONDARY;
            a0 = aim;
        } else {
            i64 gx = cfg.zone_x + (slot_in_team == 0 ? 0 : (slot_in_team == 1 ? -6000 : 6000));
            i64 gy = cfg.zone_y;
            if (hp_on && me.hp * 2 <= me.max_hp && d2(me.x, me.y, cfg.hp_item_x, 0) < 60000LL * 60000LL) {
                gx = cfg.hp_item_x; gy = 0;
            } else if (sp_on && me.sp < 8000 && slot_in_team != 0 && d2(me.x, me.y, cfg.sp_item_x, 0) < 60000LL * 60000LL) {
                gx = cfg.sp_item_x; gy = 0;
            } else if (my_lo.main_w == WEP_BLADE && best_e >= 0 && dist <= 24000) {
                gx = u[best_e].x; gy = u[best_e].y;
            }
            if (d2(me.x, me.y, gx, gy) > 3500LL * 3500LL) {
                act = ACT_MOVE;
                a0 = nav.find_next_dir(cfg, me.x, me.y, gx, gy, my_rad, true);
                a1 = 1000;
            }
        }
        std::cout << act << ' ' << a0 << ' ' << a1 << ' ' << a2 << " 0" << std::endl;
    }
    return 0;
}
