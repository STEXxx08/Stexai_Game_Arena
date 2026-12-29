// submission/solo.cpp —— HexArena 3v3 参赛程序 (p6, v12 - 补丁适配 + 反多狙专属强化)
#include "hexarena.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

using namespace hexarena;

namespace {

inline i64 dist2_ll(i64 x0, i64 y0, i64 x1, i64 y1) {
    const i64 dx = x1 - x0;
    const i64 dy = y1 - y0;
    return dx * dx + dy * dy;
}

inline i64 dist_ll(i64 x0, i64 y0, i64 x1, i64 y1) {
    return isqrt(dist2_ll(x0, y0, x1, y1));
}

inline i64 body_radius(int body) {
    return body == BODY_LARGE ? 1500 : (body == BODY_MEDIUM ? 1000 : 600);
}

inline i64 body_max_hp(int body) {
    return body == BODY_LARGE ? 15000 : (body == BODY_MEDIUM ? 10000 : 6000);
}

inline bool in_rect_pad(i64 x, i64 y, const Rect& r, i64 pad) {
    return x >= r.x0 - pad && x <= r.x1 + pad && y >= r.y0 - pad && y <= r.y1 + pad;
}

inline void push_out_rect_local(i64& x, i64& y, const Rect& r, i64 rad) {
    const i64 rx0 = r.x0 - rad, rx1 = r.x1 + rad;
    const i64 ry0 = r.y0 - rad, ry1 = r.y1 + rad;
    if (x > rx0 && x < rx1 && y > ry0 && y < ry1) {
        const i64 dl = x - rx0, dr = rx1 - x, db = y - ry0, dt = ry1 - y;
        const i64 m = imin(imin(dl, dr), imin(db, dt));
        if (m == dl) x = rx0;
        else if (m == dr) x = rx1;
        else if (m == db) y = ry0;
        else y = ry1;
    }
}

inline void clamp_pos(const Config& cfg, i64& x, i64& y, i64 rad, bool allow_water) {
    for (int it = 0; it < 2; ++it) {
        if (y < -cfg.hex_h + rad) y = -cfg.hex_h + rad;
        if (y > cfg.hex_h - rad) y = cfg.hex_h - rad;
        const i64 rhs = 86600000LL - 1000LL * rad;
        auto fix_half = [&](i64 a, i64 b) {
            const i64 val = a * x + b * y;
            if (val > rhs) {
                const i64 excess = val - rhs;
                x -= tdiv(excess * a, 1000000LL);
                y -= tdiv(excess * b, 1000000LL);
            }
        };
        fix_half(866, 500);
        fix_half(866, -500);
        fix_half(-866, 500);
        fix_half(-866, -500);
        for (const Rect& w : cfg.walls) push_out_rect_local(x, y, w, rad);
        if (!allow_water) {
            for (const Rect& wt : cfg.waters) push_out_rect_local(x, y, wt, rad);
        }
    }
}

inline bool point_in_water(const Config& cfg, i64 x, i64 y, i64 rad) {
    for (const Rect& wt : cfg.waters) {
        if (in_rect_pad(x, y, wt, rad - 1)) return true;
    }
    return false;
}

inline bool point_in_zone(const Config& cfg, i64 x, i64 y, i64 rad) {
    const i64 reach = cfg.zone_r + rad - 100;
    return dist2_ll(x, y, cfg.zone_x, cfg.zone_y) <= reach * reach;
}

inline bool point_in_own_spawn(const Config& cfg, i64 x, i64 y) {
    return dist2_ll(x, y, 0, -cfg.hex_h) <= cfg.spawn_r * cfg.spawn_r;
}

inline bool point_in_enemy_spawn(const Config& cfg, i64 x, i64 y) {
    return dist2_ll(x, y, 0, cfg.hex_h) <= cfg.spawn_r * cfg.spawn_r;
}

inline bool laser_contains(i64 sx, i64 sy, i64 srad, i64 d, i64 px, i64 py, i64 prad, i64 extra_pad = 0) {
    const i64 ux = cos_mdeg(d);
    const i64 uy = sin_mdeg(d);
    const i64 ox = sx + tdiv(srad * ux, TRIG_SCALE);
    const i64 oy = sy + tdiv(srad * uy, TRIG_SCALE);
    const i64 dx = px - ox, dy = py - oy;
    const i64 along = tdiv(dx * ux + dy * uy, TRIG_SCALE);
    const i64 perp = iabs(tdiv(-dx * uy + dy * ux, TRIG_SCALE));
    if (along < -prad + 100 - extra_pad || along > 140000 + prad - 100 + extra_pad) return false;
    i64 half_w = 4000;
    if (along < 4000) {
        if (along <= 0) half_w = 0;
        else {
            const i64 dr = 4000 - along;
            half_w = isqrt(4000LL * 4000LL - dr * dr);
        }
    }
    return perp <= half_w + prad - 100 + extra_pad;
}

inline bool in_blade_hit(i64 sx, i64 sy, i64 srad, i64 d, i64 px, i64 py, i64 prad, i64 extra_pad = 0) {
    const i64 ox = sx + tdiv(srad * cos_mdeg(d), TRIG_SCALE);
    const i64 oy = sy + tdiv(srad * sin_mdeg(d), TRIG_SCALE);
    const i64 dx = px - ox, dy = py - oy;
    const i64 dist = isqrt(dx * dx + dy * dy);
    const i64 reach = 6000 + prad - 100 + extra_pad;
    if (dist > reach) return false;
    return dist <= prad + extra_pad || iabs(angle_diff_mdeg(d, atan2_mdeg(dy, dx))) <= 75000;
}

// ------------------------------------------------------------------ BP & 初始配装

Loadout default_loadout_for_seat(int seat) {
    if (seat == 0) {
        // 机动能量核心 + 副法杖续航 + 冲刺过河抢资源 + 偏转 + 死宣
        return {BODY_SMALL, WEP_ENERGY, WEP_STAFF, MOVE_DASH, DEF_DEFLECT, ULT_DEATH, true};
    } else if (seat == 1) {
        // 机动能量/狙击双核位：默认主能量副刀，BP 按对手类型精准切重伤狙/三奶/双能
        return {BODY_SMALL, WEP_ENERGY, WEP_BLADE, MOVE_DASH, DEF_SHIELD, ULT_DEATH, true};
    } else {
        // 高速主奶 + 副能量 + 冲刺 + 护盾防鬼魅 + 祝福保命
        return {BODY_SMALL, WEP_STAFF, WEP_ENERGY, MOVE_DASH, DEF_SHIELD, ULT_BLESS, true};
    }
}

struct DraftDecision {
    int swap_team_slot = -1;
    Loadout new_lo{};
};

DraftDecision decide_team_bp(const Loadout my_team_los[3],
                             const Loadout opp_los[3],
                             i64 round_idx,
                             i64 prev_my_score,
                             i64 prev_opp_score) {
    int opp_small = 0, opp_large = 0, opp_blade = 0, opp_sniper = 0, opp_staff = 0;
    int opp_phantom = 0, opp_death = 0, opp_energy = 0;
    for (int i = 0; i < 3; ++i) {
        const Loadout& o = opp_los[i];
        if (o.body == BODY_SMALL) ++opp_small;
        if (o.body == BODY_LARGE) ++opp_large;
        if (o.main_w == WEP_BLADE) ++opp_blade;
        if (o.main_w == WEP_SNIPER) ++opp_sniper;
        if (o.main_w == WEP_STAFF || o.sub_w == WEP_STAFF) ++opp_staff;
        if (o.main_w == WEP_ENERGY) ++opp_energy;
        if (o.ult_s == ULT_PHANTOM) ++opp_phantom;
        if (o.ult_s == ULT_DEATH) ++opp_death;
    }

    const bool lost_prev = (round_idx >= 1 && prev_my_score >= 0 && prev_opp_score >= 0 && prev_my_score <= prev_opp_score);

    // 0) 对面多狙击阵（>=2 主狙，如 p11/p7/p1 三大狙杖生长）：
    //    绝不出 60HP 站桩小狙送人头！首局换小能量/法杖+双护盾全机动零站桩+三冲刺控图+双过载断生长！
    if (opp_sniper >= 2) {
        Loadout target1_fast{BODY_SMALL, WEP_ENERGY, WEP_STAFF, MOVE_DASH, DEF_SHIELD, ULT_DEATH, true};
        if (round_idx == 0) {
            if (my_team_los[1] != target1_fast) return {1, target1_fast};
            return {-1, {}};
        }
        if (lost_prev) {
            // 落败后若对面多大肉/多奶续航太厚，1 号位升级为中体型 狙击/法杖+护盾+死宣（100+35=135 有效血量不惧35伤狙击，重伤废三奶+生长！）
            if (opp_large >= 2 || opp_staff >= 2) {
                Loadout target1_med{BODY_MEDIUM, WEP_SNIPER, WEP_STAFF, MOVE_DASH, DEF_SHIELD, ULT_DEATH, true};
                if (my_team_los[1] != target1_med) return {1, target1_med};
            } else {
                Loadout target1_def{BODY_SMALL, WEP_ENERGY, WEP_STAFF, MOVE_DASH, DEF_DEFLECT, ULT_DEATH, true};
                if (my_team_los[1] != target1_def) return {1, target1_def};
            }
            if (opp_phantom >= 1) {
                Loadout target0_sh{BODY_SMALL, WEP_ENERGY, WEP_STAFF, MOVE_DASH, DEF_SHIELD, ULT_DEATH, true};
                if (my_team_los[0] != target0_sh) return {0, target0_sh};
            }
        }
        if (my_team_los[1].sub_w == WEP_BLADE) return {1, target1_fast};
        return {-1, {}};
    }

    // 1) 对面 3 小体型远程镜像（如 strong_ranged）：三小双能三奶+双死宣+冲刺控资源压死对面！
    if (opp_small >= 3 && opp_blade == 0) {
        Loadout target1{BODY_SMALL, WEP_ENERGY, WEP_STAFF, MOVE_DASH, DEF_SHIELD, ULT_DEATH, true};
        if (my_team_los[1] != target1) return {1, target1};
        if (lost_prev) {
            Loadout target0{BODY_SMALL, WEP_SNIPER, WEP_ENERGY, MOVE_DASH, DEF_DEFLECT, ULT_DEATH, true};
            if (my_team_los[0] != target0) return {0, target0};
        }
        return {-1, {}};
    }

    // 2) 对面多刀强突进（>=2 主刀，如 strong_melee / mid_extreme_top）：绝不出站桩狙击！
    if (opp_blade >= 2) {
        if (opp_large >= 1) {
            // 对面重装双刀（如 strong_melee）：1 号位换 能量/法杖+护盾+死宣（双护盾可安全挡死宣 + 三奶续航 + 双过载风筝！）
            Loadout target1{BODY_SMALL, WEP_ENERGY, WEP_STAFF, MOVE_DASH, DEF_SHIELD, ULT_DEATH, true};
            if (my_team_los[1] != target1) return {1, target1};
            if (lost_prev) {
                // 落败后 0 号位切隐匿直接废掉对面死宣！
                Loadout target0{BODY_SMALL, WEP_ENERGY, WEP_STAFF, MOVE_STEALTH, DEF_DEFLECT, ULT_DEATH, true};
                if (my_team_los[0] != target0) return {0, target0};
            }
            return {-1, {}};
        } else {
            // 对面轻中多刀快攻（如 mid_extreme_top）：保留默认 0 号偏转(格挡80%强力击+防减速) + 1 号能量/刀+护盾反切！
            if (lost_prev) {
                Loadout target1{BODY_SMALL, WEP_ENERGY, WEP_STAFF, MOVE_DASH, DEF_SHIELD, ULT_DEATH, true};
                if (my_team_los[1] != target1) return {1, target1};
            }
            return {-1, {}};
        }
    }

    // 3) 对面有主狙击 + 重装前排（如 strong_sniper）：
    //    1 号位用小体型 狙击/能量 + 偏转 + 死宣（重伤压奶 + 反弹敌狙 + 双死宣！）
    if (opp_sniper >= 1) {
        Loadout target1{BODY_SMALL, WEP_SNIPER, WEP_ENERGY, MOVE_DASH, DEF_DEFLECT, ULT_DEATH, true};
        if (my_team_los[1] != target1) return {1, target1};
        if (lost_prev) {
            Loadout target0{BODY_SMALL, WEP_ENERGY, WEP_STAFF, MOVE_STEALTH, DEF_DEFLECT, ULT_DEATH, true};
            if (my_team_los[0] != target0) return {0, target0};
        }
        return {-1, {}};
    }

    // 4) 对面单核/重装高回血阵（大体型 >= 1 且有法杖，或双法杖，覆盖 strong_balanced / mid_balanced）：
    //    1 号位切 小体型 狙击/能量 + 护盾 + 死宣！重伤 -40% 减疗 + 64~80 爆发直接打穿大肉+奶妈体系！
    if ((opp_large >= 1 && opp_staff >= 1) || opp_staff >= 2) {
        Loadout target1{BODY_SMALL, WEP_SNIPER, WEP_ENERGY, MOVE_DASH, DEF_SHIELD, ULT_DEATH, true};
        if (my_team_los[1] != target1) return {1, target1};
        if (lost_prev) {
            if (opp_phantom >= 1 || opp_death >= 1) {
                Loadout target0{BODY_SMALL, WEP_ENERGY, WEP_STAFF, MOVE_STEALTH, DEF_DEFLECT, ULT_DEATH, true};
                if (my_team_los[0] != target0) return {0, target0};
            } else {
                Loadout target0{BODY_SMALL, WEP_ENERGY, WEP_ENERGY, MOVE_DASH, DEF_DEFLECT, ULT_DEATH, true};
                if (my_team_los[0] != target0) return {0, target0};
            }
        }
        return {-1, {}};
    }

    // 5) 系列赛落败兜底自适应
    if (lost_prev) {
        if (my_team_los[1].main_w != WEP_SNIPER) {
            Loadout target1{BODY_SMALL, WEP_SNIPER, WEP_ENERGY, MOVE_DASH, DEF_SHIELD, ULT_DEATH, true};
            return {1, target1};
        }
        if (opp_death >= 1 && my_team_los[0].move_s != MOVE_STEALTH) {
            Loadout target0{BODY_SMALL, WEP_ENERGY, WEP_STAFF, MOVE_STEALTH, DEF_DEFLECT, ULT_DEATH, true};
            return {0, target0};
        }
        if (round_idx >= 2 && my_team_los[2].def_s != DEF_DEFLECT) {
            Loadout target2{BODY_SMALL, WEP_STAFF, WEP_ENERGY, MOVE_DASH, DEF_DEFLECT, ULT_BLESS, true};
            return {2, target2};
        }
    }

    return {-1, {}};
}

// ------------------------------------------------------------------ 3 刻精确自机前向推演

struct SelfPred {
    i64 x = 0, y = 0, dir = 90000;
    i64 hp = 0, max_hp = 0, shield = 0, sp = 0;
    i64 radius = 1000, base_speed = 500;
    i64 stun_t = 0, windup_t = 0;
    int windup_kind = 0;
    i64 windup_arg0 = 0;
    bool windup_empowered = false;
    i64 recovery_t = 0, dash_t = 0, dash_dx = 0, dash_dy = 0;
    i64 laser_t = 0, laser_dir = 0;
    i64 deflect_delay_t = 0, deflect_t = 0, deflect_dir = 0;
    i64 invuln_t = 0, unstop_t = 0, stealth_t = 0, bless_t = 0;
    i64 cd_main = 0, cd_sub = 0, cd_gcd = 0, cd_skill = 0, cd_move = 0, cd_def = 0;
    i64 slow_t = 0, slow_pct = 20, spawn_haste_t = 0, haste_t = 0, phantom_t = 0;
    i64 overload_t = 0, empower_blade_t = 0, double_ready_t = 0, double_fire_cd = 0;
    i64 double_charge_k = 0, double_aim_dir = 0;
    bool double_armed = false;
    bool alive = true;
};

struct HiddenSelfTrack {
    i64 deflect_delay_t = 0;
    i64 dash_dx = 0, dash_dy = 0;
    i64 double_charge_k = 0, double_aim_dir = 0;
    bool double_armed = false;
    bool windup_empowered = false;
    i64 slow_pct = 20;
};

SelfPred simulate_self_3ticks(const Config& cfg,
                              const Loadout& lo,
                              const UnitObs& u0,
                              const Action pending[3],
                              const HiddenSelfTrack& tr) {
    SelfPred s;
    s.alive = (u0.alive != 0);
    s.x = u0.x;
    s.y = u0.y;
    s.dir = u0.dir;
    s.hp = u0.hp;
    s.max_hp = u0.max_hp;
    s.shield = u0.shield;
    s.sp = u0.sp;
    s.radius = body_radius(lo.body);
    s.base_speed = body_base_speed(lo.body);
    s.stun_t = u0.stun_t;
    s.windup_t = u0.windup_t;
    s.windup_kind = u0.windup_kind;
    s.windup_arg0 = u0.windup_arg0;
    s.windup_empowered = tr.windup_empowered;
    s.recovery_t = u0.recovery_t;
    s.dash_t = u0.dash_t;
    s.dash_dx = tr.dash_dx;
    s.dash_dy = tr.dash_dy;
    s.laser_t = u0.laser_t;
    s.laser_dir = u0.dir;
    s.deflect_delay_t = tr.deflect_delay_t;
    s.deflect_t = u0.deflect_t;
    s.deflect_dir = u0.deflect_t > 0 ? u0.deflect_dir : u0.dir;
    s.invuln_t = u0.invuln_t;
    s.unstop_t = u0.unstop_t;
    s.stealth_t = u0.stealth_t;
    s.bless_t = u0.bless_t;
    s.cd_main = u0.cd_main;
    s.cd_sub = u0.cd_sub;
    s.cd_gcd = u0.cd_gcd;
    s.cd_skill = u0.cd_skill;
    s.cd_move = u0.cd_move;
    s.cd_def = u0.cd_def;
    s.slow_t = u0.slow_t;
    s.slow_pct = u0.slow_t > 0 ? tr.slow_pct : 0;
    s.spawn_haste_t = u0.spawn_haste_t;
    s.haste_t = u0.haste_t;
    s.phantom_t = u0.phantom_t;
    s.overload_t = u0.overload_t;
    s.empower_blade_t = u0.empower_blade_t;
    s.double_ready_t = u0.double_ready_t;
    s.double_fire_cd = u0.double_fire_cd;
    s.double_charge_k = tr.double_charge_k;
    s.double_aim_dir = u0.double_fire_cd > 0 ? tr.double_aim_dir : u0.dir;
    s.double_armed = (u0.double_fire_cd > 0) && tr.double_armed;

    if (!s.alive) return s;

    for (int step_i = 0; step_i < INPUT_DELAY; ++step_i) {
        const Action& act = pending[step_i];
        if (s.cd_main > 0) --s.cd_main;
        if (s.cd_sub > 0) --s.cd_sub;
        if (s.cd_gcd > 0) --s.cd_gcd;
        if (s.cd_skill > 0) --s.cd_skill;
        if (s.cd_move > 0) --s.cd_move;
        if (s.cd_def > 0) --s.cd_def;
        if (s.slow_t > 0 && --s.slow_t == 0) s.slow_pct = 0;
        if (s.spawn_haste_t > 0) --s.spawn_haste_t;
        if (s.haste_t > 0) --s.haste_t;
        if (s.stealth_t > 0) --s.stealth_t;
        if (s.invuln_t > 0) --s.invuln_t;
        if (s.unstop_t > 0) --s.unstop_t;
        if (s.bless_t > 0) --s.bless_t;
        if (s.overload_t > 0) --s.overload_t;
        if (s.double_ready_t > 0) --s.double_ready_t;
        if (s.empower_blade_t > 0) --s.empower_blade_t;
        if (s.phantom_t > 0) --s.phantom_t;

        const bool in_stun = s.stun_t > 0;
        const bool in_rec = s.recovery_t > 0;
        if (s.stun_t > 0) --s.stun_t;
        if (s.recovery_t > 0) --s.recovery_t;

        if (s.deflect_delay_t > 0) {
            if (--s.deflect_delay_t == 0) {
                s.deflect_t = 12;
                s.deflect_dir = s.dir;
            }
        } else if (s.deflect_t > 0) {
            --s.deflect_t;
            s.deflect_dir = s.dir;
        }

        if (s.laser_t > 0) {
            --s.laser_t;
            if (act.kind == ACT_ULT) {
                const i64 diff = angle_diff_mdeg(s.laser_dir, norm_mdeg(act.arg0));
                s.laser_dir = norm_mdeg(s.laser_dir + iclamp(diff, -200, 200));
                s.dir = s.laser_dir;
            }
        }

        if (s.dash_t > 0) {
            s.x += s.dash_dx;
            s.y += s.dash_dy;
            clamp_pos(cfg, s.x, s.y, s.radius, true);
            if (--s.dash_t == 0) {
                s.slow_t = 0;
                s.slow_pct = 0;
                clamp_pos(cfg, s.x, s.y, s.radius, false);
            }
            s.sp = imin(cfg.sp_max, s.sp + cfg.sp_regen_per_tick);
            continue;
        }

        bool finished_step = false;
        if (s.windup_t > 0) {
            if (s.windup_kind == 3 || s.windup_kind == 4) {
                const i64 expect = (s.windup_kind == 3) ? ACT_PRIMARY : ACT_SECONDARY;
                if (act.kind == expect) {
                    const i64 diff = angle_diff_mdeg(s.windup_arg0, norm_mdeg(act.arg0));
                    s.windup_arg0 = norm_mdeg(s.windup_arg0 + iclamp(diff, -20000, 20000));
                    s.dir = s.windup_arg0;
                    --s.windup_t;
                    const i64 c = 16 - s.windup_t;
                    if (s.windup_t == 0 || (c >= 8 && act.arg1 == 1)) {
                        const i64 k = iclamp(c - 8, 0LL, 8LL);
                        const i64 refund = tdiv((s.windup_kind == 3 ? 10LL : 20LL) * (16 - (8 + k)), 8LL);
                        if (s.windup_kind == 3) s.cd_main = imax(0LL, s.cd_main - refund);
                        else s.cd_sub = imax(0LL, s.cd_sub - refund);
                        if (s.windup_kind == 3 && s.windup_empowered) {
                            s.double_fire_cd = 6;
                            s.double_charge_k = k;
                            s.double_armed = false;
                            s.double_aim_dir = s.dir;
                        }
                        s.windup_t = 0;
                        s.windup_kind = 0;
                        s.windup_empowered = false;
                        s.recovery_t = 4;
                    }
                    finished_step = true;
                } else if (act.kind == ACT_NONE) {
                    --s.windup_t;
                    if (s.windup_t == 0) {
                        if (s.windup_kind == 3 && s.windup_empowered) {
                            s.double_fire_cd = 6;
                            s.double_charge_k = 8;
                            s.double_armed = false;
                            s.double_aim_dir = s.dir;
                        }
                        s.windup_kind = 0;
                        s.windup_empowered = false;
                        s.recovery_t = 4;
                    }
                    finished_step = true;
                } else {
                    if (s.windup_kind == 3) s.cd_main = imax(0LL, s.cd_main - 20);
                    else s.cd_sub = imax(0LL, s.cd_sub - 40);
                    s.windup_t = 0;
                    s.windup_kind = 0;
                    s.windup_empowered = false;
                }
            } else {
                if (s.windup_kind == 1 || s.windup_kind == 2) {
                    const i64 expect = (s.windup_kind == 1) ? ACT_PRIMARY : ACT_SECONDARY;
                    if (act.kind == expect) {
                        const i64 diff = angle_diff_mdeg(s.windup_arg0, norm_mdeg(act.arg0));
                        s.windup_arg0 = norm_mdeg(s.windup_arg0 + iclamp(diff, -60000, 60000));
                        s.dir = s.windup_arg0;
                    }
                }
                if (--s.windup_t == 0) {
                    const int wk = s.windup_kind;
                    s.windup_kind = 0;
                    s.windup_empowered = false;
                    if (wk == 1 || wk == 2 || wk == 5) s.recovery_t = 4;
                    else if (wk == 6) { s.laser_t = 60; s.laser_dir = s.windup_arg0; }
                    else if (wk == 8) { s.phantom_t = 60; }
                }
                finished_step = true;
            }
        }
        if (finished_step) {
            s.sp = imin(cfg.sp_max, s.sp + cfg.sp_regen_per_tick);
            continue;
        }

        bool double_consumed = false;
        if (s.double_fire_cd > 0) {
            if (in_stun || s.laser_t > 0) {
                s.double_fire_cd = 0;
                s.double_armed = false;
            } else {
                const i64 rem = --s.double_fire_cd;
                if (act.kind == ACT_PRIMARY) {
                    s.double_armed = true;
                    const i64 diff = angle_diff_mdeg(s.double_aim_dir, norm_mdeg(act.arg0));
                    s.double_aim_dir = norm_mdeg(s.double_aim_dir + iclamp(diff, -20000, 20000));
                    s.dir = s.double_aim_dir;
                    double_consumed = true;
                    if (rem <= 2 && act.arg1 == 1) s.double_fire_cd = 0;
                } else if (!in_rec && act.kind != ACT_NONE) {
                    s.double_fire_cd = 0;
                    s.double_armed = false;
                }
                if (s.double_fire_cd == 0) {
                    if (s.double_armed) {
                        s.stealth_t = 0;
                        s.spawn_haste_t = 0;
                        s.dir = s.double_aim_dir;
                        s.recovery_t = 4;
                        double_consumed = true;
                    }
                    s.double_armed = false;
                }
            }
        }
        if (double_consumed || in_stun || in_rec || s.laser_t > 0) {
            s.sp = imin(cfg.sp_max, s.sp + cfg.sp_regen_per_tick);
            continue;
        }

        if (act.kind != ACT_NONE) {
            if (act.kind != ACT_MOVE) {
                s.stealth_t = 0;
                s.spawn_haste_t = 0;
            }
            if (act.kind == ACT_MOVE) {
                const i64 d = norm_mdeg(act.arg0);
                s.dir = d;
                i64 spd = s.base_speed;
                i64 pct = 100;
                if (s.spawn_haste_t > 0) pct += 50;
                if (s.haste_t > 0) pct += 50;
                if (s.phantom_t > 0) pct += 50;
                if (s.deflect_t > 0) pct = tdiv(pct, 2);
                if (s.slow_t > 0) pct = tdiv(pct * (100 - s.slow_pct), 100);
                spd = tdiv(spd * pct, 100);
                if (act.arg1 > 0 && act.arg1 < 1000) spd = tdiv(spd * act.arg1, 1000);
                s.x += tdiv(spd * cos_mdeg(d), TRIG_SCALE);
                s.y += tdiv(spd * sin_mdeg(d), TRIG_SCALE);
                clamp_pos(cfg, s.x, s.y, s.radius, false);
            } else if (act.kind == ACT_PRIMARY || act.kind == ACT_SECONDARY) {
                const bool is_main = (act.kind == ACT_PRIMARY);
                const int w = is_main ? lo.main_w : lo.sub_w;
                if ((is_main ? s.cd_main : s.cd_sub) == 0 && s.cd_gcd == 0) {
                    s.cd_gcd = cfg.weapon_gcd;
                    if (w == WEP_ENERGY) {
                        s.dir = norm_mdeg(act.arg0);
                        const bool over = (is_main && s.overload_t > 0);
                        if (is_main) s.cd_main = over ? 10 : 18;
                        else s.cd_sub = 36;
                        s.recovery_t = over ? 1 : 2;
                    } else if (w == WEP_SNIPER) {
                        s.dir = norm_mdeg(act.arg0);
                        if (is_main) s.cd_main = 50; else s.cd_sub = 100;
                        s.windup_t = 16;
                        s.windup_kind = is_main ? 3 : 4;
                        s.windup_arg0 = s.dir;
                        s.windup_empowered = (is_main && s.double_ready_t > 0);
                        if (s.windup_empowered) s.double_ready_t = 0;
                    } else if (w == WEP_BLADE) {
                        s.dir = norm_mdeg(act.arg0);
                        if (is_main) s.cd_main = 36; else s.cd_sub = 72;
                        s.windup_t = 4;
                        s.windup_kind = is_main ? 1 : 2;
                        s.windup_arg0 = s.dir;
                        s.windup_empowered = (is_main && s.empower_blade_t > 0);
                        if (s.windup_empowered) s.empower_blade_t = 0;
                    } else if (w == WEP_STAFF) {
                        if (is_main) s.cd_main = 50; else s.cd_sub = 100;
                        s.recovery_t = 4;
                    }
                }
            } else if (act.kind == ACT_SKILL && s.cd_skill == 0) {
                if (lo.main_w == WEP_ENERGY) { s.cd_skill = 240; s.overload_t = 80; }
                else if (lo.main_w == WEP_SNIPER) { s.cd_skill = 160; s.double_ready_t = 80; }
                else if (lo.main_w == WEP_BLADE) { s.cd_skill = 160; s.empower_blade_t = 60; }
                else if (lo.main_w == WEP_STAFF) {
                    s.cd_skill = 200;
                    s.windup_t = 10;
                    s.windup_kind = 5;
                }
            } else if (act.kind == ACT_MOVE_SKILL && s.cd_move == 0) {
                s.slow_t = 0;
                s.slow_pct = 0;
                if (lo.move_s == MOVE_DASH) {
                    const i64 d = norm_mdeg(act.arg0);
                    s.dir = d;
                    s.cd_move = 240;
                    s.dash_t = 4;
                    s.dash_dx = tdiv(1500 * cos_mdeg(d), TRIG_SCALE);
                    s.dash_dy = tdiv(1500 * sin_mdeg(d), TRIG_SCALE);
                    s.x += s.dash_dx;
                    s.y += s.dash_dy;
                    clamp_pos(cfg, s.x, s.y, s.radius, true);
                    --s.dash_t;
                } else if (lo.move_s == MOVE_STEALTH) {
                    s.cd_move = 420;
                    s.stealth_t = 80;
                } else if (lo.move_s == MOVE_HASTE) {
                    s.cd_move = 360;
                    s.haste_t = 100;
                }
            } else if (act.kind == ACT_DEF_SKILL && s.cd_def == 0) {
                if (lo.def_s == DEF_DEFLECT) {
                    s.cd_def = 320;
                    s.dir = norm_mdeg(act.arg0);
                    s.deflect_dir = s.dir;
                    s.deflect_delay_t = 2;
                } else if (lo.def_s == DEF_SHIELD) {
                    s.cd_def = 480;
                } else if (lo.def_s == DEF_GROWTH) {
                    s.cd_def = 540;
                }
            } else if (act.kind == ACT_ULT && s.sp >= cfg.sp_max) {
                if (lo.ult_s == ULT_LASER) {
                    s.sp = 0;
                    s.dir = norm_mdeg(act.arg0);
                    s.windup_t = 20;
                    s.windup_kind = 6;
                    s.windup_arg0 = s.dir;
                } else if (lo.ult_s == ULT_DEATH) {
                    s.sp = 0;
                    s.windup_t = 20;
                    s.windup_kind = 7;
                } else if (lo.ult_s == ULT_PHANTOM) {
                    s.sp = 0;
                    s.windup_t = 15;
                    s.windup_kind = 8;
                } else if (lo.ult_s == ULT_BLESS) {
                    s.sp = 0;
                }
            }
            if (s.deflect_t > 0) s.deflect_dir = s.dir;
        }
        s.sp = imin(cfg.sp_max, s.sp + cfg.sp_regen_per_tick);
    }

    return s;
}

// ------------------------------------------------------------------ 敌方追踪与预判瞄准

struct TrackedUnit {
    bool valid = false;
    i64 last_x = 0, last_y = 0, last_seen_t = -1000;
    double vx = 0.0, vy = 0.0;
    i64 prev_hp = 0;
    i64 last_stealth_t = -1000;
    i64 last_sniper_shot_t = -1000;
    i64 last_sniper_dir = 0;
    bool was_visible = false;
    int prev_windup_kind = 0;
    i64 prev_windup_t = 0;
    i64 prev_windup_arg0 = 0;
};

struct AimResult {
    bool ok = false;
    bool blocked_by_deflect = false;
    i64 dir = 0;
    i64 aim_x = 0, aim_y = 0;
    double flight_t = 0.0;
    i64 dist = 0;
};

void predict_unit_pos(const Config& cfg,
                      const UnitObs& u,
                      const Loadout& lo,
                      const TrackedUnit& tr,
                      double dt,
                      i64& out_x,
                      i64& out_y) {
    if (!u.alive || !u.visible) {
        out_x = tr.last_x;
        out_y = tr.last_y;
        return;
    }
    double locked = (double)imax(imax(u.stun_t, u.laser_t), imax(u.windup_t, u.recovery_t));
    double move_dt = dt - locked;
    if (move_dt <= 0.0) {
        out_x = u.x;
        out_y = u.y;
        return;
    }
    double eff_dt = move_dt;
    if (eff_dt > 9.0) eff_dt = 9.0 + (eff_dt - 9.0) * 0.40;
    if (eff_dt > 16.0) eff_dt = 16.0;

    double vx = tr.vx, vy = tr.vy;
    const double spd = std::hypot(vx, vy);
    const double max_spd = (double)body_base_speed(lo.body) * (u.deflect_t > 0 ? 0.5 : 1.0);
    if (spd > max_spd * 1.5) {
        vx = vx * (max_spd * 1.5) / spd;
        vy = vy * (max_spd * 1.5) / spd;
    }
    i64 px = u.x + (i64)std::llround(vx * eff_dt);
    i64 py = u.y + (i64)std::llround(vy * eff_dt);
    clamp_pos(cfg, px, py, body_radius(lo.body), false);
    out_x = px;
    out_y = py;
}

AimResult compute_projectile_aim(const Config& cfg,
                                 i64 sx, i64 sy, i64 srad,
                                 const UnitObs& tg,
                                 const Loadout& tg_lo,
                                 const TrackedUnit& tg_tr,
                                 i64 bullet_spd,
                                 i64 bullet_rad,
                                 i64 bullet_range,
                                 bool check_deflect,
                                 i64 extra_delay_ticks) {
    AimResult res;
    if (!tg.alive || !tg.visible) return res;
    const i64 trad = body_radius(tg_lo.body);

    double total_t = (double)extra_delay_ticks;
    i64 px = tg.x, py = tg.y;
    for (int it = 0; it < 4; ++it) {
        predict_unit_pos(cfg, tg, tg_lo, tg_tr, total_t, px, py);
        const double d = std::hypot((double)(px - sx), (double)(py - sy));
        const double travel = std::max(0.0, d - (double)(srad + 100 + trad)) / (double)bullet_spd;
        total_t = (double)extra_delay_ticks + travel;
    }

    const double rdx = (double)(tg.x - sx), rdy = (double)(tg.y - sy);
    const double rlen = std::hypot(rdx, rdy);
    const double radial_v = (rlen > 1.0) ? ((rdx * tg_tr.vx + rdy * tg_tr.vy) / rlen) : 0.0;
    const i64 moving_away_margin = (radial_v > 120.0) ? (i64)(radial_v * 5.0) : 0;

    auto try_point = [&](i64 tx, i64 ty) -> bool {
        const i64 d = atan2_mdeg(ty - sy, tx - sx);
        const i64 ox = sx + tdiv((srad + 100) * cos_mdeg(d), TRIG_SCALE);
        const i64 oy = sy + tdiv((srad + 100) * sin_mdeg(d), TRIG_SCALE);
        const i64 dist_o = dist_ll(ox, oy, tx, ty);
        const i64 max_eff = bullet_range + trad + bullet_rad - 900 - moving_away_margin;
        if (dist_o > max_eff) return false;
        if (!NavGrid::inside_hex(cfg, ox, oy, bullet_rad + 120)) return false;
        if (NavGrid::segment_hits_wall(cfg, ox, oy, tx, ty, bullet_rad + 180)) return false;
        const double flight = (double)dist_o / (double)bullet_spd;

        if (check_deflect && tg.deflect_t > (i64)(extra_delay_ticks + flight - 1.0)) {
            if (iabs(angle_diff_mdeg(tg.deflect_dir, norm_mdeg(d + 180000))) <= 78000) {
                res.blocked_by_deflect = true;
                return false;
            }
        }
        res.ok = true;
        res.dir = d;
        res.aim_x = tx;
        res.aim_y = ty;
        res.flight_t = flight;
        res.dist = dist_o;
        return true;
    };

    if (try_point(px, py)) return res;
    i64 p3x = tg.x, p3y = tg.y;
    predict_unit_pos(cfg, tg, tg_lo, tg_tr, (double)extra_delay_ticks, p3x, p3y);
    if (try_point(p3x, p3y)) return res;
    try_point(tg.x, tg.y);
    return res;
}

// ------------------------------------------------------------------ 危险预测

struct DangerEval {
    double proj_dmg = 0.0;
    double lethal_risk = 0.0;
    bool hit_by_sniper = false;
    bool hit_by_sniper_normal = false;
    bool hit_by_sniper_pierce = false;
    bool hit_by_blade = false;
    bool hit_by_energy = false;
    bool hit_by_death = false;
    bool hit_by_trap = false;
    bool hit_by_laser = false;
    i64 primary_threat_dir = 0;
    double max_single_threat = 0.0;
};

DangerEval evaluate_point_danger(const Config& cfg,
                                 const Obs& obs,
                                 const Loadout los[6],
                                 const TrackedUnit tracked[6],
                                 i64 x, i64 y, i64 my_rad,
                                 i64 my_hp, i64 my_shield,
                                 i64 my_unstop_t, i64 my_invuln_t, i64 my_deflect_t, i64 my_deflect_dir,
                                 int look_start, int look_end,
                                 bool ignore_ally_death = false,
                                 i64 my_facing = -1) {
    DangerEval ev;
    if (my_invuln_t >= look_end) return ev;

    for (const ProjObs& pr : obs.projs) {
        if (pr.team == 0) continue;
        if (ignore_ally_death && pr.kind == 3 && pr.target_slot != 0) continue;
        const i64 reach = my_rad + pr.radius - 100;
        const i64 safe_r = reach + 460;
        const double base_d = (pr.kind == 3) ? (pr.target_slot == 0 ? 13000.0 : 4000.0)
                            : (pr.kind == 1 || pr.kind == 2 ? 3500.0 : 1000.0);

        i64 px = pr.x, py = pr.y;
        i64 vx = pr.vx, vy = pr.vy;
        bool alive_p = true;
        for (int tk = 1; tk <= look_end && alive_p; ++tk) {
            i64 nx = px + vx, ny = py + vy;
            if (pr.kind == 3 && pr.target_slot == 0) {
                const i64 d = atan2_mdeg(y - py, x - px);
                vx = tdiv(2000 * cos_mdeg(d), TRIG_SCALE);
                vy = tdiv(2000 * sin_mdeg(d), TRIG_SCALE);
                nx = px + vx;
                ny = py + vy;
            }
            if (!NavGrid::inside_hex(cfg, nx, ny, pr.radius)) { alive_p = false; break; }
            if (pr.kind != 3 && NavGrid::segment_hits_wall(cfg, px, py, nx, ny, pr.radius)) {
                alive_p = false;
                break;
            }
            if (tk >= look_start) {
                const i64 d2 = Game::seg_circle_dist2(px, py, nx, ny, x, y);
                if (d2 <= safe_r * safe_r) {
                    const double dist = std::sqrt((double)d2);
                    double mult = (dist <= (double)reach) ? 1.0 : std::max(0.0, 1.0 - (dist - reach) / 460.0);
                    const i64 atk_d = atan2_mdeg(vy, vx);
                    // 仅对飞行中的敌方狙击弹计入无护盾 1.5x 背刺！
                    if (my_shield == 0 && my_facing >= 0 && (pr.kind == 1 || pr.kind == 2) &&
                        iabs(angle_diff_mdeg(my_facing, atk_d)) <= 63000) {
                        mult *= 1.5;
                    }
                    if (pr.kind <= 1 && my_deflect_t >= tk &&
                        iabs(angle_diff_mdeg(my_deflect_dir, norm_mdeg(atk_d + 180000))) <= 72000) {
                        mult *= 0.2;
                    }
                    const double dmg_est = base_d * mult;
                    ev.proj_dmg += dmg_est;
                    if (dist <= (double)(reach + 150)) {
                        if (pr.kind == 0) ev.hit_by_energy = true;
                        else if (pr.kind == 1) { ev.hit_by_sniper = true; ev.hit_by_sniper_normal = true; }
                        else if (pr.kind == 2) { ev.hit_by_sniper = true; ev.hit_by_sniper_pierce = true; }
                        else if (pr.kind == 3) ev.hit_by_death = true;
                    }
                    if (dmg_est > ev.max_single_threat && pr.kind != 3) {
                        ev.max_single_threat = dmg_est;
                        ev.primary_threat_dir = norm_mdeg(atk_d + 180000);
                    }
                    break;
                }
            }
            px = nx;
            py = ny;
        }
    }

    for (int e = 3; e < 6; ++e) {
        const UnitObs& eu = obs.units[e];
        if (!eu.alive || !eu.visible) continue;
        const i64 erad = body_radius(los[e].body);

        if (eu.laser_t > 0 || (eu.windup_t > 0 && eu.windup_kind == 6)) {
            const i64 ldir = eu.laser_t > 0 ? eu.dir : eu.windup_arg0;
            const i64 pad = (eu.laser_t > 0 ? 1000 : 1500);
            if (laser_contains(eu.x, eu.y, erad, ldir, x, y, my_rad, pad)) {
                const bool exact_hit = laser_contains(eu.x, eu.y, erad, ldir, x, y, my_rad, 350);
                ev.proj_dmg += exact_hit ? 7500.0 : 3200.0;
                if (exact_hit) ev.hit_by_laser = true;
                if (4500.0 > ev.max_single_threat) {
                    ev.max_single_threat = 4500.0;
                    ev.primary_threat_dir = atan2_mdeg(eu.y - y, eu.x - x);
                }
            }
        }

        if (eu.windup_t > 0 && eu.windup_kind == 5) {
            const i64 reach = 3200 + my_rad + 500;
            if (dist2_ll(x, y, eu.windup_arg0, eu.windup_arg1) <= reach * reach) {
                if (my_unstop_t < eu.windup_t) {
                    ev.proj_dmg += 7000.0;
                    ev.hit_by_trap = true;
                }
            }
        }

        if (eu.windup_t > 0 && (eu.windup_kind == 3 || eu.windup_kind == 4)) {
            const i64 dist = dist_ll(eu.x, eu.y, x, y);
            if (dist <= 82000 && !NavGrid::segment_hits_wall(cfg, eu.x, eu.y, x, y, 400)) {
                const i64 ang_to_me = atan2_mdeg(y - eu.y, x - eu.x);
                const i64 adiff = iabs(angle_diff_mdeg(eu.windup_arg0, ang_to_me));
                const i64 cone = 10000 + imin(eu.windup_t, 5LL) * 5000;
                if (adiff <= cone) {
                    const double urgency = (eu.windup_t <= 9) ? 1.0 : 0.45;
                    const double factor = std::max(0.15, 1.0 - (double)adiff / (double)(cone + 1));
                    ev.proj_dmg += 3400.0 * urgency * factor;
                    if (eu.windup_t <= 6 && adiff <= 16000) {
                        ev.hit_by_sniper = true;
                        ev.hit_by_sniper_normal = true;
                        if (3500.0 > ev.max_single_threat) {
                            ev.max_single_threat = 3500.0;
                            ev.primary_threat_dir = atan2_mdeg(eu.y - y, eu.x - x);
                        }
                    }
                }
            }
        }

        if (los[e].main_w == WEP_SNIPER && obs.t - tracked[e].last_sniper_shot_t <= 7) {
            const i64 dist = dist_ll(eu.x, eu.y, x, y);
            if (dist <= 82000 && !NavGrid::segment_hits_wall(cfg, eu.x, eu.y, x, y, 400)) {
                const i64 ang_to_me = atan2_mdeg(y - eu.y, x - eu.x);
                const i64 adiff = iabs(angle_diff_mdeg(tracked[e].last_sniper_dir, ang_to_me));
                if (adiff <= 18000) {
                    ev.proj_dmg += 3000.0 * (1.0 - (double)adiff / 20000.0);
                }
            }
        }

        if (eu.windup_t > 0 && (eu.windup_kind == 1 || eu.windup_kind == 2)) {
            if (in_blade_hit(eu.x, eu.y, erad, eu.windup_arg0, x, y, my_rad, 800)) {
                ev.proj_dmg += 5600.0;
                ev.hit_by_blade = true;
                if (5600.0 > ev.max_single_threat) {
                    ev.max_single_threat = 5600.0;
                    ev.primary_threat_dir = atan2_mdeg(eu.y - y, eu.x - x);
                }
            }
        }
    }

    for (int a = 1; a <= 2; ++a) {
        const UnitObs& au = obs.units[a];
        if (!au.alive) continue;
        if (au.windup_t > 0 && au.windup_kind == 5) {
            const i64 reach = 3200 + my_rad + 450;
            if (dist2_ll(x, y, au.windup_arg0, au.windup_arg1) <= reach * reach && my_unstop_t < au.windup_t) {
                ev.proj_dmg += 6000.0;
                ev.hit_by_trap = true;
            }
        }
    }

    const double ehp = (double)(my_hp + my_shield);
    if (ehp > 0.0) ev.lethal_risk = ev.proj_dmg / ehp;
    return ev;
}

// ------------------------------------------------------------------ 宏观分工：精准卡点跨水抢 SP + 理性抢 HP

enum MacroJob {
    JOB_FIGHT = 0,
    JOB_SP_ITEM = 1,
    JOB_HP_ITEM = 2,
    JOB_RETREAT = 3
};

// 估算到道具的精准到达刻数（考虑冲刺直跨右侧水体！）
double estimate_item_eta(const Config& cfg, const UnitObs& u, const Loadout& lo, bool is_sp) {
    const i64 ix = is_sp ? cfg.sp_item_x : cfg.hp_item_x;
    const i64 spd = body_base_speed(lo.body);
    const i64 direct = dist_ll(u.x, u.y, ix, 0);
    const bool has_dash = (lo.move_s == MOVE_DASH && u.cd_move <= 50);
    if (is_sp && u.x < 42000) {
        if (has_dash) {
            // 直奔河岸 (41200, 0) 然后一发冲刺过河！几乎直线距离！
            const i64 d_eff = imax(0LL, direct - 6000 - 2000);
            return (double)d_eff / (double)spd + 5.0;
        }
        // 无冲刺绕水多走约 16000
        return (double)(direct + 15000) / (double)spd;
    }
    return (double)imax(0LL, direct - 2200) / (double)spd;
}

int assign_item_collector(const Config& cfg,
                          const Obs& obs,
                          const Loadout team_los[3],
                          const Loadout opp_los[3],
                          const int team_to_vis[3],
                          bool is_sp,
                          int excluded_team_slot) {
    const i64 ix = is_sp ? cfg.sp_item_x : cfg.hp_item_x;
    const bool active = is_sp ? (obs.sp_item_on != 0) : (obs.hp_item_on != 0);
    const i64 timer = is_sp ? obs.sp_item_timer : obs.hp_item_timer;

    if (!active && timer > 75) return -1;

    int alive_allies = 0, alive_enemies = 0;
    int my_in_z = 0, opp_in_z = 0;
    i64 team_missing_hp = 0;
    for (int ts = 0; ts < 3; ++ts) {
        const UnitObs& u = obs.units[team_to_vis[ts]];
        if (!u.alive) continue;
        ++alive_allies;
        team_missing_hp += (u.max_hp - u.hp);
        if (point_in_zone(cfg, u.x, u.y, body_radius(team_los[ts].body))) ++my_in_z;
    }
    bool enemy_contesting = false;
    int opp_large = 0;
    for (int e = 3; e < 6; ++e) {
        if (opp_los[e - 3].body == BODY_LARGE) ++opp_large;
        if (!obs.units[e].alive) continue;
        ++alive_enemies;
        if (!obs.units[e].visible) continue;
        if (point_in_zone(cfg, obs.units[e].x, obs.units[e].y, body_radius(opp_los[e - 3].body))) ++opp_in_z;
        const i64 detect_r = is_sp ? 42000 : 48000;
        if (dist_ll(obs.units[e].x, obs.units[e].y, ix, 0) < detect_r) enemy_contesting = true;
    }
    if (alive_allies == 0) return -1;

    int opp_fast_blade = 0;
    for (int e = 0; e < 3; ++e) {
        if (opp_los[e].main_w == WEP_BLADE && opp_los[e].body != BODY_LARGE) ++opp_fast_blade;
    }

    // 通用占区优先原则：
    //   - 当敌人也在争抢道具 (enemy_contesting) 时，形成 1v1 争道具 + 2v2 占区，必须果断抢！
    //   - 当对手全员抱团死守占区 (opp_in_z >= 2 && !enemy_contesting) 时，绝不为了轻伤 HP 或无冲刺长途跑去拿 SP 而白送 3v2 控区分！
    if (is_sp) {
        if (alive_allies <= 1) return -1;
        if (alive_allies == 2 && opp_in_z >= 2 && !enemy_contesting) return -1;
        if (opp_in_z >= 3 && my_in_z <= opp_in_z && !enemy_contesting) return -1;
        if (opp_fast_blade >= 2 && my_in_z <= opp_in_z && opp_in_z >= 2 && !enemy_contesting) return -1;
    } else {
        const i64 hp_need_th = (opp_large >= 1 && alive_allies == 3 && my_in_z >= opp_in_z) ? 2200 : 3800;
        if (team_missing_hp < hp_need_th && !enemy_contesting) return -1;
        if (alive_allies <= 1 && team_missing_hp < 2200) return -1;
        if (opp_in_z >= 2 && my_in_z <= opp_in_z && team_missing_hp < 5500 && !enemy_contesting) return -1;
    }

    // 敌方明显来抢时提前 6.5 刻卡中心位，常规严格卡点 4.5 刻不白丢占区
    const double lead_margin = enemy_contesting ? 6.5 : 4.5;

    int best_ts = -1;
    double best_score = -1e18;
    for (int ts = 0; ts < 3; ++ts) {
        if (ts == excluded_team_slot) continue;
        const UnitObs& u = obs.units[team_to_vis[ts]];
        if (!u.alive) continue;

        const double eta = estimate_item_eta(cfg, u, team_los[ts], is_sp);
        if (!active && timer > eta + lead_margin) continue;

        // SP 优先派小体型带冲刺的 0 号位或辅助位（辅助位离队拿完只需 4 秒还能给全队+50 SP，若全队健康优先辅助/副核）
        double sc = -eta * 2.5;
        if (is_sp) {
            const double sp_need = (double)(cfg.sp_max - u.sp) / 10000.0;
            sc += sp_need * 48.0;
            if (team_los[ts].body == BODY_SMALL) sc += 24.0;
            if (team_los[ts].move_s == MOVE_DASH && u.cd_move <= 35) sc += 26.0;
            // 全队较健康时，辅助(主法杖)去拿 SP 极其划算（祝福冲刺快充，且双输出继续压制占区！）
            if (team_los[ts].main_w == WEP_STAFF) {
                sc += (team_missing_hp < 3500) ? 16.0 : -22.0;
            }
        } else {
            const double hp_miss = (double)(u.max_hp - u.hp) / (double)imax(1LL, u.max_hp);
            sc += hp_miss * 120.0;
            if (u.bounty >= 5 && hp_miss > 0.30) sc += 32.0;
            if (team_los[ts].body == BODY_SMALL) sc += 16.0;
        }
        if (sc > best_score) {
            best_score = sc;
            best_ts = ts;
        }
    }
    return best_ts;
}

int choose_team_focus_enemy(const Config& cfg,
                            const Obs& obs,
                            const Loadout los[6],
                            i64 my_x, i64 my_y) {
    int best_e = -1;
    double best_sc = -1e18;
    for (int e = 3; e < 6; ++e) {
        const UnitObs& eu = obs.units[e];
        if (!eu.alive || !eu.visible) continue;
        double sc = 0.0;
        const double ehp = (double)(eu.hp + eu.shield);
        const double max_hp = (double)imax(1LL, eu.max_hp);
        const double hp_ratio = ehp / max_hp;

        sc += (1.0 - std::min(1.2, hp_ratio)) * 120.0;
        if (ehp <= 2200.0) sc += 140.0;
        else if (ehp <= 4200.0) sc += 85.0;
        else if (ehp <= 6500.0) sc += 45.0;

        sc += (double)eu.bounty * 15.0;
        if (point_in_zone(cfg, eu.x, eu.y, body_radius(los[e].body))) sc += 42.0;

        double team_dist_sum = 0.0;
        int alive_cnt = 0;
        for (int a = 0; a < 3; ++a) {
            if (!obs.units[a].alive) continue;
            team_dist_sum += (double)dist_ll(obs.units[a].x, obs.units[a].y, eu.x, eu.y);
            ++alive_cnt;
        }
        if (alive_cnt > 0) sc -= (team_dist_sum / alive_cnt) / 720.0;
        sc -= (double)dist_ll(my_x, my_y, eu.x, eu.y) / 1150.0;

        // 强切敌方主奶、狙击手与脆皮！
        if (los[e].main_w == WEP_STAFF) sc += 65.0;
        else if (los[e].main_w == WEP_SNIPER) sc += 45.0;
        else if (los[e].body == BODY_SMALL) sc += 28.0;
        else if (los[e].body == BODY_LARGE && ehp > 9500.0) sc -= 24.0;

        if (eu.grievous_t > 10) sc += 32.0; // 已挂重伤的目标集火打穿！
        if (eu.growth_t > 10 && eu.shield == 0) sc += 14.0; // 顺手点破脱战 16/s 生长！
        if (eu.stun_t > 5) sc += 75.0;
        if (eu.laser_t > 10) sc += 50.0;
        if (eu.windup_t > 0 && eu.windup_kind >= 6) sc += 40.0;

        // 己方死亡宣告协同：正在锁定或飞向血量 > 12500 目标时，全队立刻压低血线保斩杀 + 返还 50 SP！
        bool friendly_death_on = false;
        for (int a = 0; a < 3; ++a) {
            if (obs.units[a].alive && obs.units[a].windup_t > 0 &&
                obs.units[a].windup_kind == 7 && obs.units[a].windup_arg0 == e) {
                friendly_death_on = true;
            }
        }
        for (const ProjObs& pr : obs.projs) {
            if (pr.team == 0 && pr.kind == 3 && pr.target_slot == e) friendly_death_on = true;
        }
        if (friendly_death_on && ehp > 11500.0) sc += 115.0;

        if (eu.invuln_t > 6) sc -= 200.0;
        if (eu.bless_t > 12) sc -= 140.0;
        if (point_in_enemy_spawn(cfg, eu.x, eu.y)) sc -= 160.0;

        for (int a = 1; a <= 2; ++a) {
            if (!obs.units[a].alive) continue;
            if (int(obs.units[a].msg & 3) == (e - 2)) sc += 24.0;
        }

        if (sc > best_sc) { best_sc = sc; best_e = e; }
    }
    return best_e;
}

void compute_macro_goal(const Config& cfg,
                        const Obs& obs,
                        const Loadout los[6],
                        const SelfPred& sp,
                        int focus_e,
                        MacroJob job,
                        int slot_in_team,
                        i64& gx, i64& gy) {
    const Loadout& my_lo = los[0];
    const i64 my_rad = sp.radius;

    // 去拿 SP 道具且带有冲刺（就绪或快就绪）且在河西：先直奔过河点 (41200, 0)！
    if (job == JOB_SP_ITEM) {
        if (my_lo.move_s == MOVE_DASH && sp.cd_move <= 35 && sp.x < 42000 && iabs(sp.y) < 18000) {
            gx = 41200;
            gy = iclamp(sp.y, -9000LL, 9000LL);
            return;
        }
        gx = cfg.sp_item_x;
        gy = 0;
        return;
    }
    if (job == JOB_HP_ITEM) { gx = cfg.hp_item_x; gy = 0; return; }

    // 刚拿完 SP 道具在河东且带冲刺：先直奔东岸 (47200, 0) 准备冲刺跨河回圈！
    if (my_lo.move_s == MOVE_DASH && sp.cd_move <= 20 && sp.x > 46500 && iabs(sp.y) < 16000) {
        gx = 47200;
        gy = iclamp(sp.y, -9000LL, 9000LL);
        return;
    }

    int my_in_z = 0, opp_in_z = 0;
    for (int a = 0; a < 3; ++a) {
        if (obs.units[a].alive && point_in_zone(cfg, obs.units[a].x, obs.units[a].y, body_radius(los[a].body))) ++my_in_z;
    }
    for (int e = 3; e < 6; ++e) {
        if (obs.units[e].alive && obs.units[e].visible && point_in_zone(cfg, obs.units[e].x, obs.units[e].y, body_radius(los[e].body))) ++opp_in_z;
    }

    int healer_vis = -1;
    for (int a = 1; a <= 2; ++a) {
        if (obs.units[a].alive && (los[a].main_w == WEP_STAFF || los[a].sub_w == WEP_STAFF)) {
            if (healer_vis < 0 || los[a].main_w == WEP_STAFF) healer_vis = a;
        }
    }

    if (job == JOB_RETREAT) {
        if ((obs.hp_item_on || obs.hp_item_timer <= 40) && dist_ll(sp.x, sp.y, cfg.hp_item_x, 0) < 42000) {
            gx = cfg.hp_item_x;
            gy = 0;
            return;
        }
        if (healer_vis >= 0) {
            const UnitObs& hu = obs.units[healer_vis];
            if (dist_ll(sp.x, sp.y, hu.x, hu.y) > 22000) {
                gx = hu.x;
                gy = iclamp(hu.y - 6000, -76000LL, 40000LL);
                clamp_pos(cfg, gx, gy, my_rad, false);
                return;
            }
        }
        if (sp.hp * 100 < sp.max_hp * 35 && (obs.units[0].bounty >= 6 || healer_vis < 0)) {
            gx = 0;
            gy = -cfg.hex_h + 10000;
            return;
        }
        // 退到远离所有可见敌人的方向或下方掩体
        gx = cfg.zone_x + (slot_in_team == 0 ? -12000 : 12000);
        gy = -28000;
        clamp_pos(cfg, gx, gy, my_rad, false);
        return;
    }

    double melee_x = 0, melee_y = 0;
    int melee_cnt = 0;
    for (int e = 3; e < 6; ++e) {
        if (!obs.units[e].alive || !obs.units[e].visible) continue;
        if (los[e].main_w == WEP_BLADE) {
            melee_x += obs.units[e].x;
            melee_y += obs.units[e].y;
            ++melee_cnt;
        }
    }

    // A) 主奶（Staff 主武器）：积极踩占区安全边沿 + 全覆盖队友 36000 治疗圈
    if (my_lo.main_w == WEP_STAFF) {
        i64 ax = cfg.zone_x, ay = -13000;
        if (melee_cnt > 0) {
            const i64 mx = (i64)(melee_x / melee_cnt);
            const i64 my = (i64)(melee_y / melee_cnt);
            const i64 away_dir = atan2_mdeg(cfg.zone_y - my, cfg.zone_x - mx);
            ax = cfg.zone_x + tdiv(15500 * cos_mdeg(away_dir), TRIG_SCALE);
            ay = cfg.zone_y + tdiv(15500 * sin_mdeg(away_dir), TRIG_SCALE);
        } else if (focus_e >= 3 && obs.units[focus_e].alive && obs.units[focus_e].visible) {
            const i64 away_dir = atan2_mdeg(cfg.zone_y - obs.units[focus_e].y, cfg.zone_x - obs.units[focus_e].x);
            ax = cfg.zone_x + tdiv(14500 * cos_mdeg(away_dir), TRIG_SCALE);
            ay = cfg.zone_y + tdiv(14500 * sin_mdeg(away_dir), TRIG_SCALE);
        }
        for (int a = 1; a <= 2; ++a) {
            if (!obs.units[a].alive) continue;
            if (dist_ll(ax, ay, obs.units[a].x, obs.units[a].y) > 34000) {
                ax = (ax * 2 + obs.units[a].x) / 3;
                ay = (ay * 2 + obs.units[a].y) / 3;
            }
        }
        gx = ax;
        gy = ay;
        clamp_pos(cfg, gx, gy, my_rad, false);
        return;
    }

    // B) 主刀
    if (my_lo.main_w == WEP_BLADE) {
        if (focus_e >= 3 && obs.units[focus_e].alive && obs.units[focus_e].visible) {
            const UnitObs& eu = obs.units[focus_e];
            if (dist_ll(eu.x, eu.y, cfg.zone_x, 0) < 56000 || eu.hp < 3500 || my_in_z > opp_in_z) {
                const i64 back = norm_mdeg(eu.dir + 180000);
                const i64 offset = body_radius(los[focus_e].body) + my_rad + 1400;
                gx = eu.x + tdiv(offset * cos_mdeg(back), TRIG_SCALE);
                gy = eu.y + tdiv(offset * sin_mdeg(back), TRIG_SCALE);
                clamp_pos(cfg, gx, gy, my_rad, false);
                return;
            }
        }
        gx = cfg.zone_x + (slot_in_team == 1 ? 5000 : -5000);
        gy = 0;
        clamp_pos(cfg, gx, gy, my_rad, false);
        return;
    }

    // C) 远程核心（Energy / Sniper 主武器）：占区边缘绕圈风筝（稳稳踩圈 + 高命中中近程交火！）
    const i64 ideal_range = (my_lo.main_w == WEP_SNIPER) ? 38000 : 21000;
    const i64 lane_ang_off = (slot_in_team == 0) ? -42000 : ((slot_in_team == 1) ? 42000 : 0);

    if (focus_e < 3 || !obs.units[focus_e].alive || !obs.units[focus_e].visible) {
        gx = cfg.zone_x + (slot_in_team == 0 ? -7000 : 7000);
        gy = (slot_in_team == 0) ? -3000 : 3000;
        clamp_pos(cfg, gx, gy, my_rad, false);
        return;
    }

    const UnitObs& eu = obs.units[focus_e];
    i64 ref_x = eu.x, ref_y = eu.y;
    if (melee_cnt > 0) {
        ref_x = (i64)(melee_x / melee_cnt);
        ref_y = (i64)(melee_y / melee_cnt);
    }
    const i64 away_from_threat = atan2_mdeg(cfg.zone_y - ref_y, cfg.zone_x - ref_x);
    const i64 slot_dir = norm_mdeg(away_from_threat + lane_ang_off);

    // 占区内 15000 半径圆周站位（小体型有效占区半径 = 18500，站在 15000 处完全在圈内且离圆心对面近战超 22000+！）
    i64 zx = cfg.zone_x + tdiv(15000 * cos_mdeg(slot_dir), TRIG_SCALE);
    i64 zy = cfg.zone_y + tdiv(15000 * sin_mdeg(slot_dir), TRIG_SCALE);
    clamp_pos(cfg, zx, zy, my_rad, false);

    const i64 d_z_to_focus = dist_ll(zx, zy, eu.x, eu.y);
    const bool focus_in_reach = (d_z_to_focus <= (my_lo.main_w == WEP_SNIPER ? 66000 : 38000));
    if (focus_in_reach || my_in_z <= opp_in_z || opp_in_z > 0) {
        if (d_z_to_focus > ideal_range + 4000 && melee_cnt == 0) {
            const i64 to_f = atan2_mdeg(eu.y - cfg.zone_y, eu.x - cfg.zone_x);
            const i64 approach_dir = norm_mdeg(to_f + lane_ang_off);
            zx = cfg.zone_x + tdiv(12000 * cos_mdeg(approach_dir), TRIG_SCALE);
            zy = cfg.zone_y + tdiv(12000 * sin_mdeg(approach_dir), TRIG_SCALE);
            clamp_pos(cfg, zx, zy, my_rad, false);
        }
        gx = zx;
        gy = zy;
        return;
    }

    if (my_in_z >= 2 || (eu.hp + eu.shield <= 3200 && dist_ll(cfg.zone_x, 0, eu.x, eu.y) < 52000)) {
        const i64 from_e = atan2_mdeg(sp.y - eu.y, sp.x - eu.x);
        gx = eu.x + tdiv(ideal_range * cos_mdeg(from_e), TRIG_SCALE);
        gy = eu.y + tdiv(ideal_range * sin_mdeg(from_e), TRIG_SCALE);
        clamp_pos(cfg, gx, gy, my_rad, false);
        return;
    }

    gx = zx;
    gy = zy;
}

}  // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);

    std::string magic;
    i64 ver = 0;
    if (!(std::cin >> magic >> ver)) return 0;

    Config cfg;
    std::cin >> cfg.steps >> cfg.hex_r >> cfg.hex_h >> cfg.spawn_r
             >> cfg.zone_x >> cfg.zone_y >> cfg.zone_r
             >> cfg.hp_item_x >> cfg.sp_item_x >> cfg.item_r;
    cfg.hp_item_y = 0;
    cfg.sp_item_y = 0;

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

    NavGrid nav;
    nav.build(cfg);

    int vis_to_team[3]{};
    int team_to_vis[3]{};
    vis_to_team[0] = slot_in_team;
    team_to_vis[slot_in_team] = 0;
    {
        int k = 1;
        for (int s = 0; s < 3; ++s) {
            if (s != slot_in_team) {
                vis_to_team[k] = s;
                team_to_vis[s] = k;
                ++k;
            }
        }
    }

    i64 round_idx = 0, prev_my_score = -1, prev_opp_score = -1;
    std::cin >> round_idx >> prev_my_score >> prev_opp_score;
    Loadout prev_los[6]{};
    for (int i = 0; i < 6; ++i) {
        std::cin >> prev_los[i].body >> prev_los[i].main_w >> prev_los[i].sub_w
                 >> prev_los[i].move_s >> prev_los[i].def_s >> prev_los[i].ult_s;
    }

    const Loadout init_lo = default_loadout_for_seat(slot_in_team);
    std::cout << init_lo.body << ' ' << init_lo.main_w << ' ' << init_lo.sub_w << ' '
              << init_lo.move_s << ' ' << init_lo.def_s << ' ' << init_lo.ult_s << std::endl;

    Loadout init_los[6]{};
    for (int i = 0; i < 6; ++i) {
        std::cin >> init_los[i].body >> init_los[i].main_w >> init_los[i].sub_w
                 >> init_los[i].move_s >> init_los[i].def_s >> init_los[i].ult_s;
    }

    Loadout canon_my_init[3]{};
    Loadout canon_opp_init[3]{};
    for (int v = 0; v < 3; ++v) canon_my_init[vis_to_team[v]] = init_los[v];
    for (int e = 0; e < 3; ++e) canon_opp_init[e] = init_los[3 + e];

    const DraftDecision bp = decide_team_bp(canon_my_init, canon_opp_init, round_idx, prev_my_score, prev_opp_score);
    const i64 draft_msg = (bp.swap_team_slot == slot_in_team) ? (1 + slot_in_team) : 0;
    std::cout << draft_msg << std::endl;

    i64 team_msgs[3]{};
    std::cin >> team_msgs[0] >> team_msgs[1] >> team_msgs[2];
    (void)team_msgs;
    Loadout req_lo = init_los[0];
    if (bp.swap_team_slot == slot_in_team) {
        req_lo = bp.new_lo;
    }
    std::cout << req_lo.body << ' ' << req_lo.main_w << ' ' << req_lo.sub_w << ' '
              << req_lo.move_s << ' ' << req_lo.def_s << ' ' << req_lo.ult_s << std::endl;

    Loadout los[6]{};
    for (int i = 0; i < 6; ++i) {
        std::cin >> los[i].body >> los[i].main_w >> los[i].sub_w
                 >> los[i].move_s >> los[i].def_s >> los[i].ult_s;
    }
    const Loadout my_lo = los[0];
    Loadout canon_my_los[3]{};
    Loadout canon_opp_los[3]{};
    int opp_sniper_cnt = 0;
    for (int v = 0; v < 3; ++v) canon_my_los[vis_to_team[v]] = los[v];
    for (int e = 0; e < 3; ++e) {
        canon_opp_los[e] = los[3 + e];
        if (los[3 + e].main_w == WEP_SNIPER) ++opp_sniper_cnt;
    }
    const bool vs_multi_sniper = (opp_sniper_cnt >= 2);

    Action pending[3]{};
    HiddenSelfTrack htrack;
    TrackedUnit tracked[6]{};
    i64 prev_u0_deflect_t = 0;
    i64 prev_u0_dash_t = 0;
    i64 prev_u0_double_fire_cd = 0;
    i64 prev_u0_double_ready_t = 0;
    i64 prev_u0_empower_t = 0;
    i64 prev_u0_windup_t = 0;
    i64 prev_move_dir = 90000;
    bool has_prev_move = false;
    i64 strafe_sign = (slot_in_team % 2 == 0) ? 1 : -1;
    i64 last_strafe_flip_t = 0;

    Obs obs;
    size_t n_projs = 0;
    while (std::cin >> obs.t >> obs.left >> obs.my_score >> obs.opp_score
                    >> obs.zone_owner >> obs.zone_prog
                    >> obs.hp_item_on >> obs.hp_item_timer
                    >> obs.sp_item_on >> obs.sp_item_timer >> n_projs) {
        for (int i = 0; i < 6; ++i) {
            UnitObs& u = obs.units[i];
            std::cin >> u.vis_slot >> u.team >> u.visible >> u.alive >> u.x >> u.y >> u.dir
                     >> u.hp >> u.max_hp >> u.shield >> u.sp
                     >> u.stun_t >> u.windup_t >> u.windup_kind >> u.recovery_t >> u.dash_t >> u.laser_t
                     >> u.deflect_t >> u.invuln_t >> u.unstop_t >> u.stealth_t >> u.respawn_t >> u.bless_t
                     >> u.cd_main >> u.cd_sub >> u.cd_gcd >> u.cd_skill >> u.cd_move >> u.cd_def
                     >> u.bounty >> u.msg >> u.deflect_dir >> u.windup_arg0 >> u.windup_arg1
                     >> u.slow_t >> u.spawn_haste_t >> u.overload_t >> u.empower_blade_t >> u.double_fire_cd
                     >> u.ult_target_cd[0] >> u.ult_target_cd[1] >> u.ult_target_cd[2] >> u.ult_target_cd[3]
                     >> u.haste_t >> u.phantom_t >> u.double_ready_t
                     >> u.shield_t >> u.growth_t >> u.grievous_t;
            u.body = los[i].body;
            u.main_w = los[i].main_w;
            u.sub_w = los[i].sub_w;
            u.move_s = los[i].move_s;
            u.def_s = los[i].def_s;
            u.ult_s = los[i].ult_s;
        }
        obs.projs.resize(n_projs);
        for (size_t i = 0; i < n_projs; ++i) {
            ProjObs& p = obs.projs[i];
            std::cin >> p.kind >> p.team >> p.x >> p.y >> p.vx >> p.vy >> p.radius >> p.target_slot;
        }

        // 更新所有单位速度与隐藏状态
        for (int i = 0; i < 6; ++i) {
            const UnitObs& u = obs.units[i];
            TrackedUnit& tr = tracked[i];
            if (u.alive && u.visible) {
                if (tr.valid && tr.was_visible && obs.t - tr.last_seen_t == 1) {
                    const double dx = (double)(u.x - tr.last_x);
                    const double dy = (double)(u.y - tr.last_y);
                    if (dx * dx + dy * dy > 3000.0 * 3000.0) {
                        tr.vx = 0.0;
                        tr.vy = 0.0;
                    } else {
                        tr.vx = tr.vx * 0.40 + dx * 0.60;
                        tr.vy = tr.vy * 0.40 + dy * 0.60;
                    }
                } else {
                    tr.vx = 0.0;
                    tr.vy = 0.0;
                }
                if (tr.prev_windup_kind == 3 && tr.prev_windup_t > 0 && u.windup_t == 0 && u.recovery_t >= 3) {
                    tr.last_sniper_shot_t = obs.t;
                    tr.last_sniper_dir = tr.prev_windup_arg0;
                }
                tr.last_x = u.x;
                tr.last_y = u.y;
                tr.last_seen_t = obs.t;
                tr.prev_hp = u.hp;
                tr.valid = true;
                tr.was_visible = true;
                tr.prev_windup_kind = u.windup_kind;
                tr.prev_windup_t = u.windup_t;
                tr.prev_windup_arg0 = u.windup_arg0;
            } else {
                if (tr.was_visible && u.alive && !u.visible) {
                    tr.last_stealth_t = obs.t;
                }
                tr.was_visible = false;
                if (!u.alive) {
                    tr.vx = 0.0;
                    tr.vy = 0.0;
                    tr.prev_windup_kind = 0;
                    tr.prev_windup_t = 0;
                }
            }
        }

        // 维护自机隐藏状态（精确追踪 windup_empowered / double_fire / dash / deflect_delay！）
        {
            const UnitObs& u0 = obs.units[0];
            if (!u0.alive) {
                htrack = HiddenSelfTrack{};
                has_prev_move = false;
            } else {
                if (u0.deflect_t > 0 || prev_u0_deflect_t > 0) htrack.deflect_delay_t = 0;
                else if (htrack.deflect_delay_t > 0) --htrack.deflect_delay_t;

                if (u0.dash_t == 0) { htrack.dash_dx = 0; htrack.dash_dy = 0; }
                if (u0.windup_t == 0) htrack.windup_empowered = false;
                else if (prev_u0_windup_t == 0) {
                    if (u0.windup_kind == 3 && prev_u0_double_ready_t > 1 && u0.double_ready_t == 0) {
                        htrack.windup_empowered = true;
                    }
                    if (u0.windup_kind == 1 && prev_u0_empower_t > 1 && u0.empower_blade_t == 0) {
                        htrack.windup_empowered = true;
                    }
                }
                if (u0.double_fire_cd == 0) htrack.double_armed = false;
                if (u0.double_fire_cd > 0 && prev_u0_double_fire_cd == 0) {
                    htrack.double_aim_dir = u0.dir;
                    htrack.double_armed = false;
                    // 根据上刻狙击蓄力推算 k1
                    htrack.double_charge_k = iclamp(16 - prev_u0_windup_t - 8, 0LL, 8LL);
                }
                if (u0.slow_t == 0) htrack.slow_pct = 20;
                else if (u0.slow_t >= 26) htrack.slow_pct = 30;

                const Action& exec_prev = pending[0];
                if (exec_prev.kind == ACT_DEF_SKILL && my_lo.def_s == DEF_DEFLECT && u0.cd_def >= 318 && u0.deflect_t == 0) {
                    htrack.deflect_delay_t = 1;
                }
                if (u0.dash_t > 0 && prev_u0_dash_t == 0) {
                    htrack.dash_dx = tdiv(1500 * cos_mdeg(u0.dir), TRIG_SCALE);
                    htrack.dash_dy = tdiv(1500 * sin_mdeg(u0.dir), TRIG_SCALE);
                }
                prev_u0_deflect_t = u0.deflect_t;
                prev_u0_dash_t = u0.dash_t;
                prev_u0_double_fire_cd = u0.double_fire_cd;
                prev_u0_double_ready_t = u0.double_ready_t;
                prev_u0_empower_t = u0.empower_blade_t;
                prev_u0_windup_t = u0.windup_t;
            }
        }

        Action out_act{};
        out_act.kind = ACT_NONE;

        const UnitObs& u0 = obs.units[0];
        if (!u0.alive) {
            if (u0.respawn_t > 0 && u0.respawn_t <= 3) {
                out_act.kind = ACT_MOVE;
                out_act.arg0 = 90000;
                out_act.arg1 = 1000;
            }
            out_act.msg = 0;
            std::cout << out_act.kind << ' ' << out_act.arg0 << ' ' << out_act.arg1 << ' '
                      << out_act.arg2 << ' ' << out_act.msg << std::endl;
            pending[0] = pending[1];
            pending[1] = pending[2];
            pending[2] = out_act;
            continue;
        }

        const SelfPred sp = simulate_self_3ticks(cfg, my_lo, u0, pending, htrack);
        const i64 my_rad = sp.radius;

        if (obs.t - last_strafe_flip_t >= 32) {
            strafe_sign = -strafe_sign;
            last_strafe_flip_t = obs.t;
        }

        // 1) 宏观分工
        const int sp_collector = assign_item_collector(cfg, obs, canon_my_los, canon_opp_los, team_to_vis, true, -1);
        const int hp_collector = assign_item_collector(cfg, obs, canon_my_los, canon_opp_los, team_to_vis, false, sp_collector);
        const int focus_e = choose_team_focus_enemy(cfg, obs, los, sp.x, sp.y);

        MacroJob job = JOB_FIGHT;
        if (sp_collector == slot_in_team) job = JOB_SP_ITEM;
        else if (hp_collector == slot_in_team) job = JOB_HP_ITEM;

        const double hp_frac = (double)sp.hp / (double)imax(1LL, sp.max_hp);
        const bool high_bounty = (u0.bounty >= 6);
        const bool mega_bounty = (u0.bounty >= 9);
        const bool clutch_protect = (obs.left <= 320 && obs.my_score > obs.opp_score && u0.bounty >= 5);
        const bool want_retreat =
            (job == JOB_FIGHT) && (sp.bless_t == 0) && (sp.invuln_t == 0) &&
            ((hp_frac < 0.30 && sp.shield < 1200) ||
             (high_bounty && hp_frac < 0.48 && sp.shield < 1400) ||
             (mega_bounty && hp_frac < 0.58 && sp.shield < 1800) ||
             (clutch_protect && hp_frac < 0.64 && sp.shield < 1800));
        if (want_retreat) job = JOB_RETREAT;

        i64 msg_bits = 0;
        if (focus_e >= 3) msg_bits |= (focus_e - 2) & 3;
        msg_bits |= ((i64)job & 3) << 2;
        if (hp_frac < 0.45) msg_bits |= (1 << 4);
        if (sp.sp >= 9500) msg_bits |= (1 << 5);
        out_act.msg = msg_bits;

        const DangerEval cur_danger = evaluate_point_danger(
            cfg, obs, los, tracked, sp.x, sp.y, my_rad,
            sp.hp, sp.shield, sp.unstop_t, sp.invuln_t, sp.deflect_t, sp.deflect_dir, 3, 14);

        i64 nearest_blade_dist = 999999;
        int nearest_blade_e = -1;
        for (int e = 3; e < 6; ++e) {
            const UnitObs& eu = obs.units[e];
            if (!eu.alive || !eu.visible || eu.stun_t > 6) continue;
            if (los[e].main_w != WEP_BLADE && los[e].sub_w != WEP_BLADE) continue;
            const i64 d = dist_ll(sp.x, sp.y, eu.x, eu.y);
            const i64 eff_d = (los[e].main_w == WEP_BLADE) ? d : (d + 2500);
            if (eff_d < nearest_blade_dist) { nearest_blade_dist = eff_d; nearest_blade_e = e; }
        }

        // 2) 特殊状态机：激光转向、刀前摇、狙击前摇、双重二枪
        if (sp.laser_t > 1) {
            int ltg = focus_e;
            i64 best_diff = 999999;
            for (int e = 3; e < 6; ++e) {
                if (!obs.units[e].alive || !obs.units[e].visible) continue;
                const i64 d = atan2_mdeg(obs.units[e].y - sp.y, obs.units[e].x - sp.x);
                const i64 ad = iabs(angle_diff_mdeg(sp.laser_dir, d));
                if (ad < best_diff) { best_diff = ad; ltg = e; }
            }
            if (ltg >= 3 && obs.units[ltg].alive && obs.units[ltg].visible) {
                i64 px, py;
                predict_unit_pos(cfg, obs.units[ltg], los[ltg], tracked[ltg], 4.0, px, py);
                out_act.kind = ACT_ULT;
                out_act.arg0 = atan2_mdeg(py - sp.y, px - sp.x);
            }
            std::cout << out_act.kind << ' ' << out_act.arg0 << ' ' << out_act.arg1 << ' '
                      << out_act.arg2 << ' ' << out_act.msg << std::endl;
            pending[0] = pending[1];
            pending[1] = pending[2];
            pending[2] = out_act;
            continue;
        }

        if (sp.windup_t > 0 && (sp.windup_kind == 1 || sp.windup_kind == 2)) {
            int best_b = -1;
            i64 best_d = 999999;
            for (int e = 3; e < 6; ++e) {
                if (!obs.units[e].alive || !obs.units[e].visible) continue;
                i64 px, py;
                predict_unit_pos(cfg, obs.units[e], los[e], tracked[e], (double)(3 + sp.windup_t), px, py);
                const i64 d = dist_ll(sp.x, sp.y, px, py);
                if (d < best_d) { best_d = d; best_b = e; }
            }
            if (best_b >= 3) {
                i64 px, py;
                predict_unit_pos(cfg, obs.units[best_b], los[best_b], tracked[best_b], (double)(3 + sp.windup_t), px, py);
                out_act.kind = (sp.windup_kind == 1) ? ACT_PRIMARY : ACT_SECONDARY;
                out_act.arg0 = atan2_mdeg(py - sp.y, px - sp.x);
            }
            std::cout << out_act.kind << ' ' << out_act.arg0 << ' ' << out_act.arg1 << ' '
                      << out_act.arg2 << ' ' << out_act.msg << std::endl;
            pending[0] = pending[1];
            pending[1] = pending[2];
            pending[2] = out_act;
            continue;
        }

        // 狙击前摇：同步下半场补丁（2100 + 175*k，穿透二枪 3500）：满血小体型需 c>=11 (2625+3500=6125) 稳杀，其余快放！
        if (sp.windup_t > 0 && (sp.windup_kind == 3 || sp.windup_kind == 4)) {
            const i64 c_next = 17 - sp.windup_t;
            const i64 k_now = iclamp(c_next - 8, 0LL, 8LL);
            const i64 cur_spd = 3000 + 250 * k_now;
            const i64 cur_rng = 48000 + 4000 * k_now;
            const i64 cur_dmg = 2100 + 175 * k_now;

            int best_st = -1;
            AimResult best_aim;
            double best_sc = -1e18;
            for (int e = 3; e < 6; ++e) {
                if (!obs.units[e].alive || !obs.units[e].visible) continue;
                AimResult ar = compute_projectile_aim(cfg, sp.x, sp.y, my_rad, obs.units[e], los[e], tracked[e],
                                                      cur_spd, cfg.rad_sniper, 80000, true, 3);
                if (!ar.ok) continue;
                const i64 adiff = iabs(angle_diff_mdeg(sp.windup_arg0, ar.dir));
                const i64 max_turn = 20000 * sp.windup_t;
                if (adiff > max_turn + 15000) continue;
                double sc = (e == focus_e ? 50.0 : 0.0) - (double)adiff / 2000.0;
                sc += (1.0 - (double)obs.units[e].hp / (double)imax(1LL, obs.units[e].max_hp)) * 50.0;
                if (los[e].body != BODY_SMALL) sc += 18.0;
                if (sc > best_sc) { best_sc = sc; best_st = e; best_aim = ar; }
            }

            const bool lethal_incoming = cur_danger.hit_by_trap || cur_danger.hit_by_laser ||
                                         cur_danger.lethal_risk >= 0.72 || nearest_blade_dist < 8500;
            if (best_st >= 3 && !lethal_incoming) {
                out_act.kind = (sp.windup_kind == 3) ? ACT_PRIMARY : ACT_SECONDARY;
                out_act.arg0 = best_aim.dir;
                out_act.arg1 = 0;
                if (c_next >= 8 && c_next <= 15) {
                    const i64 adiff_after = imax(0LL, iabs(angle_diff_mdeg(sp.windup_arg0, best_aim.dir)) - 20000);
                    const bool aligned = (adiff_after <= 2800);
                    const bool in_cur_rng = (best_aim.dist <= cur_rng + body_radius(los[best_st].body) - 1200);
                    const UnitObs& tg = obs.units[best_st];
                    const i64 tg_ehp = tg.hp + tg.shield;
                    const bool kills_now = (tg_ehp <= cur_dmg);
                    const bool need_extra_charge_for_kill = (tg_ehp > cur_dmg + 3500 && tg_ehp <= 6350 && c_next < 11);
                    const bool double_fast = (sp.windup_kind == 3 && sp.windup_empowered && c_next >= 8 && !need_extra_charge_for_kill);
                    const bool quick_grievous = (c_next >= 10 && best_aim.dist <= cur_rng - 4000);
                    if (aligned && in_cur_rng && (kills_now || double_fast || quick_grievous || cur_danger.proj_dmg >= 1400.0)) {
                        out_act.arg1 = 1;
                    }
                }
                std::cout << out_act.kind << ' ' << out_act.arg0 << ' ' << out_act.arg1 << ' '
                          << out_act.arg2 << ' ' << out_act.msg << std::endl;
                pending[0] = pending[1];
                pending[1] = pending[2];
                pending[2] = out_act;
                continue;
            }
        }

        if (sp.double_fire_cd > 0 && sp.stun_t == 0 && sp.laser_t <= 1) {
            const i64 rem_after = sp.double_fire_cd - 1;
            const i64 k2 = imin(8LL, sp.double_charge_k + imax(0LL, 2 - rem_after));
            const i64 spd2 = 3000 + 250 * k2;
            const i64 rng2 = 48000 + 4000 * k2;
            int best_st = -1;
            AimResult best_aim;
            double best_sc = -1e18;
            for (int e = 3; e < 6; ++e) {
                if (!obs.units[e].alive || !obs.units[e].visible) continue;
                AimResult ar = compute_projectile_aim(cfg, sp.x, sp.y, my_rad, obs.units[e], los[e], tracked[e],
                                                      spd2, cfg.rad_sniper, rng2, false, 3);
                if (!ar.ok) continue;
                const i64 adiff = iabs(angle_diff_mdeg(sp.double_aim_dir, ar.dir));
                if (adiff > 20000 * (rem_after + 1) + 5000) continue;
                double sc = (e == focus_e ? 50.0 : 0.0) - (double)adiff / 2000.0;
                if (sc > best_sc) { best_sc = sc; best_st = e; best_aim = ar; }
            }
            if (best_st >= 3) {
                out_act.kind = ACT_PRIMARY;
                out_act.arg0 = best_aim.dir;
                const i64 adiff_after = imax(0LL, iabs(angle_diff_mdeg(sp.double_aim_dir, best_aim.dir)) - 20000);
                out_act.arg1 = (rem_after <= 2 && adiff_after <= 2800) ? 1 : 0;
                std::cout << out_act.kind << ' ' << out_act.arg0 << ' ' << out_act.arg1 << ' '
                          << out_act.arg2 << ' ' << out_act.msg << std::endl;
                pending[0] = pending[1];
                pending[1] = pending[2];
                pending[2] = out_act;
                continue;
            }
        }

        const bool locked_at_t3 = (sp.stun_t > 0 || sp.recovery_t > 0 || sp.dash_t > 0 ||
                                   (sp.windup_t > 0 && sp.windup_kind != 3 && sp.windup_kind != 4));
        if (locked_at_t3) {
            std::cout << out_act.kind << ' ' << out_act.arg0 << ' ' << out_act.arg1 << ' '
                      << out_act.arg2 << ' ' << out_act.msg << std::endl;
            pending[0] = pending[1];
            pending[1] = pending[2];
            pending[2] = out_act;
            continue;
        }

        const bool rdy_main = (sp.cd_main <= 1 && sp.cd_gcd <= 1);
        const bool rdy_sub = (sp.cd_sub <= 1 && sp.cd_gcd <= 1);
        const bool rdy_skill = (sp.cd_skill <= 1);
        const bool rdy_move = (sp.cd_move <= 1);
        const bool rdy_def = (sp.cd_def <= 1);
        const bool rdy_ult = (sp.sp >= cfg.sp_max);

        bool decided = false;

        // ------------------------------------------------------------------ 3) 保命大招与防秒杀

        if (!decided && rdy_ult && my_lo.ult_s == ULT_BLESS) {
            int save_vis = -1;
            double best_urg = 0.0;
            double total_miss_frac = 0.0;
            int alive_cnt = 0;

            // 检查敌方是否手握高危秒杀大招（死宣 / 鬼魅 SP >= 8500）
            bool enemy_kill_ult_ready = false;
            for (int e = 3; e < 6; ++e) {
                const UnitObs& eu = obs.units[e];
                if (!eu.alive) continue;
                if ((los[e].ult_s == ULT_DEATH || los[e].ult_s == ULT_PHANTOM) &&
                    (!eu.visible || eu.sp >= 8500 || (eu.windup_t > 0 && (eu.windup_kind == 7 || eu.windup_kind == 8)))) {
                    enemy_kill_ult_ready = true;
                }
            }

            for (int a = 0; a < 3; ++a) {
                const UnitObs& au = obs.units[a];
                if (!au.alive) continue;
                ++alive_cnt;
                total_miss_frac += (double)(au.max_hp - au.hp) / (double)imax(1LL, au.max_hp);
                if (au.ult_target_cd[ULT_BLESS] > 3) continue;
                const i64 d = (a == 0) ? 0 : dist_ll(sp.x, sp.y, au.x, au.y);
                if (d > BLESS_TARGET_RANGE - 1500) continue;

                double urg = 0.0;
                const double af = (double)au.hp / (double)imax(1LL, au.max_hp);
                if (af <= 0.40 && au.invuln_t == 0 && au.bless_t == 0) urg += 120.0 + (0.45 - af) * 200.0;
                if (au.bounty >= 8 && af <= 0.52 && au.shield < 1500 && au.invuln_t == 0 && au.bless_t == 0) urg += 115.0;
                if (au.stun_t >= 16) urg += 125.0;
                for (int e = 3; e < 6; ++e) {
                    const UnitObs& eu = obs.units[e];
                    if (!eu.alive || !eu.visible || eu.windup_t <= 0) continue;
                    // 提前给不可阻挡防鬼魅眩晕与秒杀（100 刻祝福轻松覆盖整个过程！）
                    if (eu.windup_kind == 8 && eu.windup_arg0 == a && eu.windup_t <= 10) {
                        urg += 155.0;
                    }
                    // 敌方死亡宣告前摇快结束且会秒杀队友（绝不放走 20-25 分赏金！）
                    if (eu.windup_kind == 7 && eu.windup_arg0 == a && eu.windup_t <= 7 &&
                        au.hp + au.shield <= 13500 && au.stealth_t == 0 && au.invuln_t == 0 && au.bless_t == 0) {
                        urg += 165.0;
                    }
                }
                for (const ProjObs& pr : obs.projs) {
                    if (pr.team == 1 && pr.kind == 3 && pr.target_slot == a) {
                        if (dist_ll(pr.x, pr.y, au.x, au.y) <= 30000 && au.hp + au.shield <= 13500 &&
                            au.stealth_t == 0 && au.invuln_t == 0 && au.bless_t == 0) {
                            urg += 185.0;
                        }
                    }
                }
                if (au.bounty >= 5 && urg > 0.0) urg += 40.0;
                if (urg > best_urg) { best_urg = urg; save_vis = a; }
            }
            if (save_vis >= 0 && best_urg >= 95.0) {
                out_act.kind = ACT_ULT;
                out_act.arg0 = save_vis;
                decided = true;
            } else if (alive_cnt >= 2 && total_miss_frac >= (enemy_kill_ult_ready ? 1.45 : 1.05)) {
                int low_a = -1;
                double low_f = 2.0;
                for (int a = 0; a < 3; ++a) {
                    const UnitObs& au = obs.units[a];
                    if (!au.alive || au.ult_target_cd[ULT_BLESS] > 3) continue;
                    if (a != 0 && dist_ll(sp.x, sp.y, au.x, au.y) > BLESS_TARGET_RANGE - 1500) continue;
                    const double f = (double)au.hp / (double)imax(1LL, au.max_hp);
                    if (f < low_f) { low_f = f; low_a = a; }
                }
                if (low_a >= 0) {
                    out_act.kind = ACT_ULT;
                    out_act.arg0 = low_a;
                    decided = true;
                }
            }
        }

        if (!decided && rdy_move && my_lo.move_s == MOVE_STEALTH) {
            bool stealth_counter = false;
            for (const ProjObs& pr : obs.projs) {
                if (pr.team == 1 && pr.kind == 3 && pr.target_slot == 0) {
                    if (dist_ll(pr.x, pr.y, sp.x, sp.y) <= 18000) stealth_counter = true;
                }
            }
            for (int e = 3; e < 6; ++e) {
                const UnitObs& eu = obs.units[e];
                if (!eu.alive || !eu.visible) continue;
                if (eu.windup_t > 0 && (eu.windup_kind == 7 || eu.windup_kind == 8) &&
                    eu.windup_arg0 == 0 && eu.windup_t <= 7) {
                    stealth_counter = true;
                }
            }
            if (hp_frac < 0.36 && (cur_danger.proj_dmg >= 900.0 || nearest_blade_dist < 10000)) stealth_counter = true;
            if (stealth_counter) {
                out_act.kind = ACT_MOVE_SKILL;
                out_act.arg0 = 0;
                decided = true;
            }
        }

        if (!decided && rdy_def && my_lo.def_s == DEF_DEFLECT && sp.invuln_t <= 4) {
            const DangerEval def_ev = evaluate_point_danger(
                cfg, obs, los, tracked, sp.x, sp.y, my_rad,
                sp.hp, sp.shield, sp.unstop_t, sp.invuln_t, 0, sp.dir, 5, 16, false, sp.dir);
            bool do_deflect = false;
            i64 def_dir = def_ev.primary_threat_dir;
            if (def_ev.hit_by_blade || def_ev.hit_by_sniper_normal || def_ev.hit_by_trap || def_ev.hit_by_laser ||
                (def_ev.max_single_threat >= 2800.0 && !def_ev.hit_by_sniper_pierce)) {
                do_deflect = true;
            } else if (def_ev.proj_dmg >= 1700.0 || (hp_frac < 0.60 && def_ev.proj_dmg >= 950.0)) {
                if (!def_ev.hit_by_sniper_pierce || sp.hp + sp.shield <= 4000) do_deflect = true;
            } else if (vs_multi_sniper) {
                // 反多狙甩枪偏转：敌方多狙同时蓄力或瞄准近身时提前开偏转反弹 35 伤 + 重伤！
                int sw_cnt = 0;
                i64 best_sw_dir = sp.dir;
                i64 best_sw_ad = 999999;
                for (int e = 3; e < 6; ++e) {
                    const UnitObs& eu = obs.units[e];
                    if (!eu.alive || !eu.visible || eu.windup_t <= 0 || eu.windup_t > 7) continue;
                    if (eu.windup_kind != 3 && eu.windup_kind != 4) continue;
                    if (dist_ll(eu.x, eu.y, sp.x, sp.y) > 76000) continue;
                    if (NavGrid::segment_hits_wall(cfg, eu.x, eu.y, sp.x, sp.y, 400)) continue;
                    const i64 ang_to_me = atan2_mdeg(sp.y - eu.y, sp.x - eu.x);
                    const i64 ad = iabs(angle_diff_mdeg(eu.windup_arg0, ang_to_me));
                    if (ad <= 48000) {
                        ++sw_cnt;
                        if (ad < best_sw_ad) {
                            best_sw_ad = ad;
                            best_sw_dir = atan2_mdeg(eu.y - sp.y, eu.x - sp.x);
                        }
                    }
                }
                if (sw_cnt >= 2 || (sw_cnt >= 1 && (sp.hp + sp.shield <= 5400 || u0.bounty >= 5))) {
                    do_deflect = true;
                    def_dir = best_sw_dir;
                }
            }
            if (do_deflect) {
                out_act.kind = ACT_DEF_SKILL;
                out_act.arg0 = norm_mdeg(def_dir);
                decided = true;
            }
        }

        if (!decided && rdy_def && my_lo.def_s == DEF_SHIELD) {
            int shield_tg = -1;
            double best_s = 0.0;
            for (int a = 0; a < 3; ++a) {
                const UnitObs& au = obs.units[a];
                if (!au.alive || au.shield >= 2200 || au.invuln_t > 12) continue;
                const i64 d = (a == 0) ? 0 : dist_ll(sp.x, sp.y, au.x, au.y);
                if (d > 15200) continue;

                double sc = 0.0;
                for (int e = 3; e < 6; ++e) {
                    const UnitObs& eu = obs.units[e];
                    if (eu.alive && eu.visible && eu.windup_t > 0 && eu.windup_kind == 8 && eu.windup_arg0 == a) sc += 165.0;
                    if (eu.alive && eu.visible && eu.windup_t > 0 && eu.windup_kind == 7 && eu.windup_arg0 == a) sc += 135.0;
                }
                for (const ProjObs& pr : obs.projs) {
                    if (pr.team == 1 && pr.kind == 3 && pr.target_slot == a) sc += 115.0;
                }
                bool enemy_near = false;
                for (int e = 3; e < 6; ++e) {
                    if (obs.units[e].alive && obs.units[e].visible &&
                        dist_ll(au.x, au.y, obs.units[e].x, obs.units[e].y) < 42000) {
                        enemy_near = true;
                    }
                }
                if (enemy_near) {
                    const double af = (double)au.hp / (double)imax(1LL, au.max_hp);
                    if (af < 0.85) sc += (1.0 - af) * 105.0;
                    if (los[a].body == BODY_SMALL && af < 0.92) sc += 32.0;
                    if (au.bounty >= 4) sc += 32.0;
                    if (a == 0 && cur_danger.proj_dmg >= 1000.0) sc += 38.0;
                    if (vs_multi_sniper) {
                        // 面对多狙阵（p11/p7），暴露在蓄力敌狙视线下的脆皮提前套盾废除 1.5x 背刺！
                        for (int e = 3; e < 6; ++e) {
                            const UnitObs& eu = obs.units[e];
                            if (eu.alive && eu.visible && eu.windup_t > 0 && eu.windup_t <= 12 &&
                                (eu.windup_kind == 3 || eu.windup_kind == 4) &&
                                dist_ll(eu.x, eu.y, au.x, au.y) <= 78000 &&
                                !NavGrid::segment_hits_wall(cfg, eu.x, eu.y, au.x, au.y, 400)) {
                                sc += (los[a].body == BODY_SMALL ? 46.0 : 28.0);
                            }
                        }
                    }
                }
                if (sc > best_s) { best_s = sc; shield_tg = a; }
            }
            if (shield_tg >= 0 && best_s >= 40.0) {
                out_act.kind = ACT_DEF_SKILL;
                out_act.arg0 = shield_tg;
                decided = true;
            }
        }

        if (!decided && rdy_def && my_lo.def_s == DEF_GROWTH) {
            if ((sp.hp <= sp.max_hp - 3000 && u0.grievous_t <= 10) || hp_frac < 0.55) {
                out_act.kind = ACT_DEF_SKILL;
                out_act.arg0 = 0;
                decided = true;
            }
        }

        // ------------------------------------------------------------------ 4) 进攻大招：绝不在出生点加速或吃激光/陷阱时原地读条，精准斩杀拿 50 SP 返还！

        const bool no_hard_channel_kill =
            !(cur_danger.hit_by_laser && sp.invuln_t < 15 && sp.bless_t < 15) &&
            !(cur_danger.hit_by_trap && sp.unstop_t < 12);

        if (!decided && rdy_ult && my_lo.ult_s == ULT_DEATH && sp.spawn_haste_t <= 6 && no_hard_channel_kill) {
            int best_de = -1;
            double best_sc = -1e18;
            for (int e = 3; e < 6; ++e) {
                const UnitObs& eu = obs.units[e];
                if (!eu.alive || !eu.visible) continue;
                if (eu.ult_target_cd[ULT_DEATH] > 3) continue;
                if (eu.invuln_t > 16 || eu.bless_t > 24) continue;
                if (point_in_enemy_spawn(cfg, eu.x, eu.y)) continue;
                const i64 d = dist_ll(sp.x, sp.y, eu.x, eu.y);
                if (d > 62000 && eu.stun_t < 20) continue; // 太远容易被隐匿/拦截
                if (d > 78000) continue;

                const bool stealth_likely_up = (los[e].move_s == MOVE_STEALTH && (obs.t - tracked[e].last_stealth_t > 380));
                // 绝不白送死宣给手握隐匿且未被控的敌人！
                if (stealth_likely_up && eu.stun_t < 24) continue;

                const i64 ehp = eu.hp + eu.shield;
                double sc = 0.0;
                if (ehp <= 13000) {
                    sc += 165.0 + (double)eu.bounty * 16.0;
                    if (ehp <= 1000 && d <= 26000) sc -= 45.0;
                } else {
                    // 大体型满血只有被集火（残到 <= 13800 或队友正在打）时才砸死宣，避免刚好剩 20 血丢 50 SP 返还！
                    sc += 75.0 - (double)(ehp - 13000) / 80.0 + (double)eu.bounty * 12.0;
                }
                sc -= (double)d / 1600.0;
                for (int oe = 3; oe < 6; ++oe) {
                    if (oe == e || !obs.units[oe].alive || !obs.units[oe].visible) continue;
                    const i64 bd2 = Game::seg_circle_dist2(sp.x, sp.y, eu.x, eu.y, obs.units[oe].x, obs.units[oe].y);
                    if (bd2 <= 4800LL * 4800LL) sc -= 30.0;
                }
                if (eu.stun_t > 15) sc += 38.0;
                if (los[e].main_w == WEP_STAFF) sc += 50.0;
                if (e == focus_e) sc += 22.0;
                if (sc > best_sc) { best_sc = sc; best_de = e; }
            }
            if (best_de >= 3 && best_sc >= 35.0) {
                out_act.kind = ACT_ULT;
                out_act.arg0 = best_de;
                decided = true;
            }
        }

        if (!decided && rdy_ult && my_lo.ult_s == ULT_PHANTOM && hp_frac >= 0.40 && sp.spawn_haste_t <= 6 && no_hard_channel_kill) {
            int best_pe = -1;
            double best_sc = -1e18;
            for (int e = 3; e < 6; ++e) {
                const UnitObs& eu = obs.units[e];
                if (!eu.alive || !eu.visible) continue;
                if (eu.ult_target_cd[ULT_PHANTOM] > 3) continue;
                if (eu.unstop_t > 18 || eu.invuln_t > 18 || eu.bless_t > 28) continue;
                if (point_in_enemy_spawn(cfg, eu.x, eu.y)) continue;
                const i64 d = dist_ll(sp.x, sp.y, eu.x, eu.y);
                if (d > 58500) continue;
                const bool stealth_likely_up = (los[e].move_s == MOVE_STEALTH && (obs.t - tracked[e].last_stealth_t > 380));
                if (stealth_likely_up && eu.stun_t < 15) continue;

                double sc = 65.0 + (double)eu.bounty * 12.0;
                if (los[e].body == BODY_SMALL) sc += 55.0;
                else if (los[e].body == BODY_MEDIUM) sc += 30.0;
                if (los[e].main_w == WEP_STAFF || los[e].main_w == WEP_SNIPER) sc += 45.0;
                if (eu.hp + eu.shield <= 8500) sc += 45.0;
                if (eu.windup_t >= 16 && eu.windup_kind >= 6) sc += 50.0;
                if (sc > best_sc) { best_sc = sc; best_pe = e; }
            }
            if (best_pe >= 3 && best_sc >= 60.0) {
                out_act.kind = ACT_ULT;
                out_act.arg0 = best_pe;
                decided = true;
            }
        }

        if (!decided && rdy_ult && my_lo.ult_s == ULT_LASER && sp.spawn_haste_t <= 6) {
            bool safe_laser = !cur_danger.hit_by_trap && !cur_danger.hit_by_laser &&
                              cur_danger.lethal_risk < 0.55 && nearest_blade_dist > 16000;
            if (safe_laser) {
                i64 best_dir = 0;
                double best_lsc = 0.0;
                for (int e = 3; e < 6; ++e) {
                    const UnitObs& eu = obs.units[e];
                    if (!eu.alive || !eu.visible) continue;
                    i64 px, py;
                    predict_unit_pos(cfg, eu, los[e], tracked[e], 14.0, px, py);
                    const i64 d = atan2_mdeg(py - sp.y, px - sp.x);
                    double sc = 0.0;
                    int hit_cnt = 0;
                    for (int oe = 3; oe < 6; ++oe) {
                        const UnitObs& oeu = obs.units[oe];
                        if (!oeu.alive || !oeu.visible) continue;
                        i64 opx, opy;
                        predict_unit_pos(cfg, oeu, los[oe], tracked[oe], 14.0, opx, opy);
                        if (laser_contains(sp.x, sp.y, my_rad, d, opx, opy, body_radius(los[oe].body), -200)) {
                            ++hit_cnt;
                            sc += 48.0;
                            if (oeu.stun_t >= 20) sc += 65.0;
                            if (oeu.laser_t >= 25 || oeu.windup_t >= 10) sc += 45.0;
                            if (los[oe].body == BODY_LARGE) sc += 25.0;
                            if (oeu.hp <= 4500) sc += 30.0;
                            if (point_in_zone(cfg, opx, opy, body_radius(los[oe].body))) sc += 20.0;
                        }
                    }
                    if (hit_cnt >= 2) sc += 55.0;
                    if (sc > best_lsc) { best_lsc = sc; best_dir = d; }
                }
                if (best_lsc >= 80.0) {
                    out_act.kind = ACT_ULT;
                    out_act.arg0 = best_dir;
                    decided = true;
                }
            }
        }

        // ------------------------------------------------------------------ 5) 主武器小技能

        if (!decided && rdy_skill && my_lo.main_w == WEP_STAFF) {
            i64 best_tx = 0, best_ty = 0;
            double best_tsc = 0.0;

            auto ally_hit_penalty = [&](i64 tx, i64 ty, int ignore_stunned_ally) -> double {
                double pen = 0.0;
                for (int a = 0; a < 3; ++a) {
                    const UnitObs& au = obs.units[a];
                    if (!au.alive || au.unstop_t >= 13 || au.deflect_t >= 13) continue;
                    if (a == ignore_stunned_ally) continue;
                    const i64 ax = (a == 0) ? sp.x : au.x;
                    const i64 ay = (a == 0) ? sp.y : au.y;
                    const i64 r = 3200 + body_radius(los[a].body) + 400;
                    if (dist2_ll(tx, ty, ax, ay) <= r * r) pen += 200.0;
                }
                return pen;
            };

            for (int e = 3; e < 6; ++e) {
                const UnitObs& eu = obs.units[e];
                if (!eu.alive || !eu.visible) continue;
                if (eu.windup_t > 0 && eu.windup_kind == 8 && eu.windup_t >= 5 && eu.windup_t <= 14) {
                    const int tg_a = (int)eu.windup_arg0;
                    if (tg_a >= 0 && tg_a < 3 && obs.units[tg_a].alive) {
                        const UnitObs& au = obs.units[tg_a];
                        const i64 back = norm_mdeg(au.dir + 180000);
                        const i64 wd = body_radius(los[tg_a].body) + body_radius(los[e].body) + 200;
                        i64 tx = au.x + tdiv(wd * cos_mdeg(back), TRIG_SCALE);
                        i64 ty = au.y + tdiv(wd * sin_mdeg(back), TRIG_SCALE);
                        clamp_pos(cfg, tx, ty, 600, false);
                        if (dist_ll(sp.x, sp.y, tx, ty) <= 60000) {
                            const double sc = 180.0 - ally_hit_penalty(tx, ty, tg_a);
                            if (sc > best_tsc) { best_tsc = sc; best_tx = tx; best_ty = ty; }
                        }
                    }
                }
            }

            for (int e = 3; e < 6; ++e) {
                const UnitObs& eu = obs.units[e];
                if (!eu.alive || !eu.visible || eu.unstop_t >= 13 || eu.deflect_t >= 13) continue;
                const i64 d = dist_ll(sp.x, sp.y, eu.x, eu.y);
                if (d > 60000) continue;
                double sc = 0.0;
                i64 tx = eu.x, ty = eu.y;
                if (eu.windup_t >= 13 && (eu.windup_kind == 6 || eu.windup_kind == 7 || eu.windup_kind == 8)) {
                    sc = 175.0;
                } else if (eu.laser_t >= 15) {
                    sc = 145.0;
                } else if (eu.windup_t >= 13 && (eu.windup_kind == 3 || eu.windup_kind == 4)) {
                    sc = 120.0;
                } else if (eu.stun_t >= 10 && eu.stun_t <= 16) {
                    sc = 115.0;
                } else {
                    const double ev = std::hypot(tracked[e].vx, tracked[e].vy);
                    predict_unit_pos(cfg, eu, los[e], tracked[e], 11.0, tx, ty);
                    if (dist_ll(sp.x, sp.y, tx, ty) > 60000) continue;
                    int hits = 0;
                    for (int oe = 3; oe < 6; ++oe) {
                        if (!obs.units[oe].alive || !obs.units[oe].visible) continue;
                        i64 opx, opy;
                        predict_unit_pos(cfg, obs.units[oe], los[oe], tracked[oe], 11.0, opx, opy);
                        const i64 r = 3200 + body_radius(los[oe].body) - 400;
                        if (dist2_ll(tx, ty, opx, opy) <= r * r) ++hits;
                    }
                    if (hits >= 2) sc = 130.0;
                    else if (los[e].body == BODY_LARGE && ev <= 350.0 && point_in_zone(cfg, tx, ty, 1500)) sc = 105.0;
                }
                if (sc > 0.0) {
                    sc -= ally_hit_penalty(tx, ty, -1);
                    if (sc > best_tsc) { best_tsc = sc; best_tx = tx; best_ty = ty; }
                }
            }

            if (best_tsc >= 100.0) {
                out_act.kind = ACT_SKILL;
                out_act.arg0 = best_tx;
                out_act.arg1 = best_ty;
                decided = true;
            }
        }

        if (!decided && rdy_skill && my_lo.main_w == WEP_ENERGY && sp.overload_t == 0 && job != JOB_RETREAT) {
            bool has_target = false;
            for (int e = 3; e < 6; ++e) {
                if (!obs.units[e].alive || !obs.units[e].visible || obs.units[e].invuln_t > 20) continue;
                const i64 d = dist_ll(sp.x, sp.y, obs.units[e].x, obs.units[e].y);
                if (d <= 48000 && !NavGrid::segment_hits_wall(cfg, sp.x, sp.y, obs.units[e].x, obs.units[e].y, 600)) {
                    has_target = true;
                    break;
                }
            }
            if (has_target && !cur_danger.hit_by_trap && !cur_danger.hit_by_laser && nearest_blade_dist > 9500) {
                out_act.kind = ACT_SKILL;
                decided = true;
            }
        }

        if (!decided && rdy_skill && my_lo.main_w == WEP_BLADE && sp.empower_blade_t == 0) {
            bool near_e = false;
            for (int e = 3; e < 6; ++e) {
                if (obs.units[e].alive && obs.units[e].visible &&
                    dist_ll(sp.x, sp.y, obs.units[e].x, obs.units[e].y) <= 16000) {
                    near_e = true;
                    break;
                }
            }
            if (near_e) {
                out_act.kind = ACT_SKILL;
                decided = true;
            }
        }

        if (!decided && rdy_skill && my_lo.main_w == WEP_SNIPER && sp.double_ready_t == 0 && sp.cd_main <= 10) {
            bool has_s = false;
            for (int e = 3; e < 6; ++e) {
                if (!obs.units[e].alive || !obs.units[e].visible) continue;
                const i64 d = dist_ll(sp.x, sp.y, obs.units[e].x, obs.units[e].y);
                if (d <= 76000 && !NavGrid::segment_hits_wall(cfg, sp.x, sp.y, obs.units[e].x, obs.units[e].y, 500)) {
                    has_s = true;
                    break;
                }
            }
            if (has_s) {
                out_act.kind = ACT_SKILL;
                decided = true;
            }
        }

        // ------------------------------------------------------------------ 6) 冲刺（含精准直跨右侧水体抢 SP 与返回！）

        if (!decided && rdy_move && my_lo.move_s == MOVE_DASH) {
            // 特殊高速通道：直接跨过右侧水体 [42000..46500, -14000..14000]！
            if (job == JOB_SP_ITEM && sp.x >= 40600 && sp.x <= 42000 && iabs(sp.y) <= 13000) {
                // 向正东 0° 冲刺 6000 -> 落点 x >= 46600+600，精准跨河！
                i64 ex = sp.x + 6000, ey = sp.y;
                clamp_pos(cfg, ex, ey, my_rad, true);
                if (!point_in_water(cfg, ex, ey, my_rad)) {
                    out_act.kind = ACT_MOVE_SKILL;
                    out_act.arg0 = 0;
                    decided = true;
                }
            } else if (job == JOB_FIGHT && sp.x >= 46600 && sp.x <= 48000 && iabs(sp.y) <= 13000) {
                // 拿完 SP 道具，向正西 180° 冲刺 6000 跨河秒回占区！
                i64 ex = sp.x - 6000, ey = sp.y;
                clamp_pos(cfg, ex, ey, my_rad, true);
                if (!point_in_water(cfg, ex, ey, my_rad)) {
                    out_act.kind = ACT_MOVE_SKILL;
                    out_act.arg0 = 180000;
                    decided = true;
                }
            }
        }

        if (!decided && rdy_move && my_lo.move_s == MOVE_DASH) {
            bool need_dash = false;
            i64 dash_goal_x = cfg.zone_x, dash_goal_y = 0;
            bool dash_for_dodge = false;

            if (cur_danger.hit_by_laser || cur_danger.hit_by_trap || cur_danger.hit_by_sniper || cur_danger.lethal_risk >= 0.72) {
                need_dash = true;
                dash_for_dodge = true;
            } else if (my_lo.main_w != WEP_BLADE && nearest_blade_dist <= 9500) {
                need_dash = true;
                dash_for_dodge = true;
            } else if (sp.slow_t >= 12 && (job == JOB_RETREAT || my_lo.main_w == WEP_BLADE)) {
                need_dash = true;
            } else if (job == JOB_HP_ITEM) {
                const i64 d_item = dist_ll(sp.x, sp.y, cfg.hp_item_x, 0);
                if ((obs.hp_item_on || obs.hp_item_timer <= 14) && d_item >= 5500 && d_item <= 26000) {
                    need_dash = true;
                    dash_goal_x = cfg.hp_item_x;
                    dash_goal_y = 0;
                }
            }

            if (need_dash) {
                if (!dash_for_dodge) {
                    compute_macro_goal(cfg, obs, los, sp, focus_e, job, slot_in_team, dash_goal_x, dash_goal_y);
                }
                i64 best_ddir = -1;
                double best_dsc = -1e18;
                for (int k = 0; k < 24; ++k) {
                    const i64 d = k * 15000;
                    i64 ex = sp.x, ey = sp.y;
                    const i64 ddx = tdiv(1500 * cos_mdeg(d), TRIG_SCALE);
                    const i64 ddy = tdiv(1500 * sin_mdeg(d), TRIG_SCALE);
                    for (int st = 0; st < 4; ++st) {
                        ex += ddx;
                        ey += ddy;
                        clamp_pos(cfg, ex, ey, my_rad, true);
                    }
                    if (point_in_water(cfg, ex, ey, my_rad)) continue;
                    if (dist_ll(sp.x, sp.y, ex, ey) < 3500) continue;

                    const DangerEval dev = evaluate_point_danger(
                        cfg, obs, los, tracked, ex, ey, my_rad,
                        sp.hp, sp.shield, sp.unstop_t, sp.invuln_t, sp.deflect_t, sp.deflect_dir, 4, 14, false, d);
                    double sc = -dev.proj_dmg * 2.4;
                    if (!dash_for_dodge) {
                        sc -= (double)dist_ll(ex, ey, dash_goal_x, dash_goal_y) / 16.0;
                    } else {
                        for (int e = 3; e < 6; ++e) {
                            if (obs.units[e].alive && obs.units[e].visible && los[e].main_w == WEP_BLADE) {
                                const i64 de = dist_ll(ex, ey, obs.units[e].x, obs.units[e].y);
                                sc += (double)imin(de, 18000LL) / 8.0;
                            }
                        }
                        if (point_in_zone(cfg, ex, ey, my_rad) && job == JOB_FIGHT) sc += 480.0;
                    }
                    if (sc > best_dsc) { best_dsc = sc; best_ddir = d; }
                }
                if (best_ddir >= 0 && (!dash_for_dodge || best_dsc > -cur_danger.proj_dmg * 1.4)) {
                    out_act.kind = ACT_MOVE_SKILL;
                    out_act.arg0 = best_ddir;
                    decided = true;
                }
            }
        }

        if (!decided && rdy_move && my_lo.move_s == MOVE_HASTE) {
            if (sp.slow_t >= 10 || job == JOB_SP_ITEM || job == JOB_HP_ITEM || job == JOB_RETREAT ||
                nearest_blade_dist < 13000 ||
                (my_lo.main_w == WEP_BLADE && focus_e >= 3 && obs.units[focus_e].visible &&
                 dist_ll(sp.x, sp.y, obs.units[focus_e].x, obs.units[focus_e].y) < 36000)) {
                out_act.kind = ACT_MOVE_SKILL;
                decided = true;
            }
        }

        // ------------------------------------------------------------------ 7) 武器行动

        const bool must_dodge_now = (cur_danger.hit_by_trap || cur_danger.hit_by_laser ||
                                     (cur_danger.hit_by_sniper && sp.deflect_t == 0 && sp.invuln_t == 0) ||
                                     cur_danger.lethal_risk >= 0.85);
        const bool kite_melee_now = (my_lo.main_w != WEP_BLADE && nearest_blade_dist < 9600 &&
                                     sp.invuln_t == 0 && sp.bless_t == 0 &&
                                     !(nearest_blade_e >= 3 && obs.units[nearest_blade_e].hp + obs.units[nearest_blade_e].shield <= 1400));

        // 7.1 法杖治疗（复活出征加速期间不因为轻伤打断 50% 加速）
        if (!decided && !must_dodge_now && !kite_melee_now && sp.spawn_haste_t <= 6) {
            const bool can_main_heal = (rdy_main && my_lo.main_w == WEP_STAFF);
            const bool can_sub_heal = (rdy_sub && my_lo.sub_w == WEP_STAFF);
            if (can_main_heal || can_sub_heal) {
                int best_ha = -1;
                double best_hsc = 0.0;
                for (int a = 0; a < 3; ++a) {
                    const UnitObs& au = obs.units[a];
                    if (!au.alive) continue;
                    const i64 d = (a == 0) ? 0 : dist_ll(sp.x, sp.y, au.x, au.y);
                    if (d > 39200) continue;
                    const i64 miss = au.max_hp - au.hp;
                    if (miss < 600) continue;
                    const i64 heal_amt = (au.grievous_t > 3) ? tdiv(staff_base_heal(au.max_hp) * 3, 5) : staff_base_heal(au.max_hp);
                    const i64 eff_heal = imin(miss, heal_amt);
                    const double hp_r = (double)au.hp / (double)imax(1LL, au.max_hp);
                    if (!can_main_heal) {
                        if (sp.overload_t > 0 && hp_r > 0.55) continue;
                        if (miss < 1100 && hp_r > 0.72) continue;
                    }
                    double sc = (double)eff_heal / 90.0 + (1.0 - hp_r) * 85.0;
                    if (au.bounty >= 5 && hp_r < 0.75) sc += 32.0;
                    if (hp_r < 0.48) sc += 60.0;
                    if (au.grievous_t > 3 && hp_r > 0.5) sc *= 0.65;
                    if (sc > best_hsc) { best_hsc = sc; best_ha = a; }
                }
                if (best_ha >= 0 && best_hsc >= (can_main_heal ? 18.0 : 44.0)) {
                    out_act.kind = can_main_heal ? ACT_PRIMARY : ACT_SECONDARY;
                    out_act.arg0 = best_ha;
                    decided = true;
                }
            }
        }

        // 7.2 刀斩击
        if (!decided && !must_dodge_now) {
            const bool can_main_b = (rdy_main && my_lo.main_w == WEP_BLADE);
            const bool can_sub_b = (rdy_sub && my_lo.sub_w == WEP_BLADE);
            if (can_main_b || can_sub_b) {
                int best_be = -1;
                i64 best_bdir = 0;
                double best_bsc = -1e18;
                for (int e = 3; e < 6; ++e) {
                    const UnitObs& eu = obs.units[e];
                    if (!eu.alive || !eu.visible || eu.invuln_t > 7) continue;
                    i64 px, py;
                    predict_unit_pos(cfg, eu, los[e], tracked[e], 6.0, px, py);
                    const i64 d = atan2_mdeg(py - sp.y, px - sp.x);
                    if (!in_blade_hit(sp.x, sp.y, my_rad, d, px, py, body_radius(los[e].body), -150)) continue;
                    if (eu.deflect_t > 7 && iabs(angle_diff_mdeg(eu.deflect_dir, norm_mdeg(d + 180000))) <= 72000 &&
                        eu.hp > 1200) {
                        continue;
                    }
                    double sc = (e == focus_e ? 45.0 : 0.0) + (1.0 - (double)eu.hp / (double)imax(1LL, eu.max_hp)) * 65.0;
                    if (eu.shield == 0 && iabs(angle_diff_mdeg(eu.dir, d)) <= 60000) sc += 40.0;
                    if (can_main_b && sp.empower_blade_t > 0) {
                        if (eu.windup_t >= 5 && eu.windup_kind >= 3) sc += 75.0;
                        int extra_hits = 0;
                        for (int oe = 3; oe < 6; ++oe) {
                            if (oe == e || !obs.units[oe].alive || !obs.units[oe].visible) continue;
                            if (in_blade_hit(sp.x, sp.y, my_rad, d, obs.units[oe].x, obs.units[oe].y, body_radius(los[oe].body), -100)) ++extra_hits;
                        }
                        sc += (double)extra_hits * 55.0;
                    }
                    if (sc > best_bsc) { best_bsc = sc; best_be = e; best_bdir = d; }
                }
                if (best_be >= 3) {
                    out_act.kind = can_main_b ? ACT_PRIMARY : ACT_SECONDARY;
                    out_act.arg0 = best_bdir;
                    decided = true;
                }
            }
        }

        // 7.3 主狙击起手（优先于副能量弹，稳定挂重伤 + 双重爆发！）
        if (!decided && !must_dodge_now && !kite_melee_now && sp.spawn_haste_t <= 6 &&
            job != JOB_RETREAT && job != JOB_SP_ITEM && job != JOB_HP_ITEM) {
            const bool can_main_s = (rdy_main && my_lo.main_w == WEP_SNIPER);
            if (can_main_s) {
                int best_se = -1;
                AimResult best_aim;
                double best_ssc = -1e18;
                for (int e = 3; e < 6; ++e) {
                    const UnitObs& eu = obs.units[e];
                    if (!eu.alive || !eu.visible || eu.invuln_t > 12) continue;
                    AimResult ar = compute_projectile_aim(cfg, sp.x, sp.y, my_rad, eu, los[e], tracked[e],
                                                          3600, cfg.rad_sniper, 76000, true, 10);
                    if (!ar.ok) continue;
                    if (dist_ll(sp.x, sp.y, eu.x, eu.y) < 12000 && los[e].main_w == WEP_BLADE) continue;
                    double sc = (e == focus_e ? 60.0 : 0.0) + (double)eu.bounty * 9.0;
                    if (los[e].body == BODY_LARGE) sc += 32.0; // 大肉极易命中且最怕重伤！
                    else if (los[e].body == BODY_MEDIUM) sc += 18.0;
                    if (los[e].main_w == WEP_STAFF) sc += 30.0;
                    if (eu.stun_t >= 10 || eu.laser_t >= 15) sc += 65.0;
                    if (sc > best_ssc) { best_ssc = sc; best_se = e; best_aim = ar; }
                }
                if (best_se >= 3) {
                    out_act.kind = ACT_PRIMARY;
                    out_act.arg0 = best_aim.dir;
                    decided = true;
                }
            }
        }

        // 7.4 能量弹射击（主/副武器）
        if (!decided && !must_dodge_now && !kite_melee_now && sp.spawn_haste_t <= 6) {
            const bool can_main_e = (rdy_main && my_lo.main_w == WEP_ENERGY);
            const bool can_sub_e = (rdy_sub && my_lo.sub_w == WEP_ENERGY);
            if (can_main_e || can_sub_e) {
                int best_ee = -1;
                AimResult best_aim;
                double best_esc = -1e18;
                for (int e = 3; e < 6; ++e) {
                    const UnitObs& eu = obs.units[e];
                    if (!eu.alive || !eu.visible || eu.invuln_t > 6) continue;
                    AimResult ar = compute_projectile_aim(cfg, sp.x, sp.y, my_rad, eu, los[e], tracked[e],
                                                          2000, cfg.rad_energy, 50000, true, 3);
                    if (!ar.ok) continue;
                    if (los[e].body == BODY_SMALL && ar.dist > (sp.overload_t > 0 ? 44000 : 39000) &&
                        eu.stun_t < 10 && eu.hp > 1800) {
                        continue;
                    }
                    double sc = (e == focus_e ? 70.0 : 0.0);
                    const double ehp = (double)(eu.hp + eu.shield);
                    sc += (1.0 - std::min(1.0, ehp / (double)imax(1LL, eu.max_hp))) * 55.0;
                    sc += (double)eu.bounty * 7.0;
                    sc -= (double)ar.dist / 950.0;
                    if (ehp <= 1500.0) sc += 90.0;
                    if (eu.shield == 0 && iabs(angle_diff_mdeg(eu.dir, ar.dir)) <= 60000) sc += 30.0;
                    if (eu.bless_t > 12) sc -= 80.0;
                    if (point_in_enemy_spawn(cfg, eu.x, eu.y)) sc -= 65.0;
                    if (sc > best_esc) { best_esc = sc; best_ee = e; best_aim = ar; }
                }
                bool skip_for_item = false;
                if ((job == JOB_SP_ITEM || job == JOB_HP_ITEM) && best_ee >= 3) {
                    if (obs.units[best_ee].hp + obs.units[best_ee].shield > 1600) skip_for_item = true;
                }
                if (best_ee >= 3 && !skip_for_item && best_esc > -45.0) {
                    out_act.kind = can_main_e ? ACT_PRIMARY : ACT_SECONDARY;
                    out_act.arg0 = best_aim.dir;
                    decided = true;
                }
            }
        }

        // 7.5 副狙击起手
        if (!decided && !must_dodge_now && !kite_melee_now && sp.spawn_haste_t <= 6 &&
            job != JOB_RETREAT && job != JOB_SP_ITEM && job != JOB_HP_ITEM &&
            rdy_sub && my_lo.sub_w == WEP_SNIPER) {
            int best_se = -1;
            AimResult best_aim;
            double best_ssc = -1e18;
            for (int e = 3; e < 6; ++e) {
                const UnitObs& eu = obs.units[e];
                if (!eu.alive || !eu.visible || eu.invuln_t > 12) continue;
                AimResult ar = compute_projectile_aim(cfg, sp.x, sp.y, my_rad, eu, los[e], tracked[e],
                                                      3600, cfg.rad_sniper, 76000, true, 10);
                if (!ar.ok) continue;
                if (dist_ll(sp.x, sp.y, eu.x, eu.y) < 13000 && los[e].main_w == WEP_BLADE) continue;
                double sc = (e == focus_e ? 55.0 : 0.0) + (double)eu.bounty * 9.0;
                if (los[e].body != BODY_SMALL) sc += 25.0;
                if (sc > best_ssc) { best_ssc = sc; best_se = e; best_aim = ar; }
            }
            if (best_se >= 3) {
                out_act.kind = ACT_SECONDARY;
                out_act.arg0 = best_aim.dir;
                decided = true;
            }
        }

        // ------------------------------------------------------------------ 8) 统一走位评估
        if (!decided) {
            i64 gx = cfg.zone_x, gy = 0;
            compute_macro_goal(cfg, obs, los, sp, focus_e, job, slot_in_team, gx, gy);

            bool intercept_mode = false;
            // 仅在有护盾/中大体型（挡完仍健康 >= 3500 HP）或无敌/祝福锁血时主动帮挡队友死宣！严禁裸身 60 血小体型自杀挡弹！
            if (sp.hp + sp.shield >= 7500 || sp.invuln_t > 6 || sp.bless_t > 6) {
                for (const ProjObs& pr : obs.projs) {
                    if (pr.team != 1 || pr.kind != 3) continue;
                    if (pr.target_slot != 1 && pr.target_slot != 2) continue;
                    const UnitObs& ally = obs.units[pr.target_slot];
                    if (!ally.alive || ally.stealth_t > 0 || ally.invuln_t > 8 || ally.bless_t > 8) continue;
                    if (ally.hp + ally.shield > 14000) continue;
                    const i64 mx = (pr.x + ally.x) / 2;
                    const i64 my = (pr.y + ally.y) / 2;
                    if (dist_ll(sp.x, sp.y, mx, my) < 22000 && dist_ll(pr.x, pr.y, ally.x, ally.y) > 4000) {
                        intercept_mode = true;
                        gx = pr.x + pr.vx * 4;
                        gy = pr.y + pr.vy * 4;
                        clamp_pos(cfg, gx, gy, my_rad, false);
                        break;
                    }
                }
            }

            int my_in_z = 0, opp_in_z = 0;
            for (int a = 0; a < 3; ++a) {
                if (obs.units[a].alive && point_in_zone(cfg, obs.units[a].x, obs.units[a].y, body_radius(los[a].body))) ++my_in_z;
            }
            for (int e = 3; e < 6; ++e) {
                if (obs.units[e].alive && obs.units[e].visible && point_in_zone(cfg, obs.units[e].x, obs.units[e].y, body_radius(los[e].body))) ++opp_in_z;
            }
            const bool urgent_zone = (job == JOB_FIGHT && opp_in_z > 0 && my_in_z <= opp_in_z);

            i64 spd = sp.base_speed;
            i64 pct = 100;
            if (sp.spawn_haste_t > 1) pct += 50;
            if (sp.haste_t > 1) pct += 50;
            if (sp.phantom_t > 1) pct += 50;
            if (sp.deflect_t > 1) pct = tdiv(pct, 2);
            if (sp.slow_t > 1) pct = tdiv(pct * (100 - sp.slow_pct), 100);
            spd = imax(100LL, tdiv(spd * pct, 100));

            const i64 dist_to_goal = dist_ll(sp.x, sp.y, gx, gy);
            const i64 nav_dir = nav.find_next_dir(cfg, sp.x, sp.y, gx, gy, my_rad, true);

            int near_e = -1;
            i64 near_ed = 999999;
            for (int e = 3; e < 6; ++e) {
                if (!obs.units[e].alive || !obs.units[e].visible) continue;
                const i64 d = dist_ll(sp.x, sp.y, obs.units[e].x, obs.units[e].y);
                if (d < near_ed) { near_ed = d; near_e = e; }
            }

            auto eval_candidate = [&](i64 x1, i64 y1, i64 x4, i64 y4, i64 d, bool is_stay) -> double {
                const i64 facing = is_stay ? sp.dir : d;
                const i64 eff_def_dir = is_stay ? sp.deflect_dir : (sp.deflect_t > 0 ? d : sp.deflect_dir);
                const DangerEval ev1 = evaluate_point_danger(
                    cfg, obs, los, tracked, x1, y1, my_rad,
                    sp.hp, sp.shield, sp.unstop_t, sp.invuln_t, sp.deflect_t, eff_def_dir, 3, 8, intercept_mode, facing);
                const DangerEval ev4 = evaluate_point_danger(
                    cfg, obs, los, tracked, x4, y4, my_rad,
                    sp.hp, sp.shield, sp.unstop_t, sp.invuln_t, sp.deflect_t, eff_def_dir, 5, 14, intercept_mode, facing);

                double sc = -(ev1.proj_dmg * 2.3 + ev4.proj_dmg * 1.5);

                const double goal_w = intercept_mode ? 1.15
                                    : (job == JOB_SP_ITEM || job == JOB_HP_ITEM) ? 0.68
                                    : (dist_to_goal > 5000 ? 0.25 : 0.09);
                if (!is_stay) {
                    const double nav_align = (double)cos_mdeg(angle_diff_mdeg(d, nav_dir)) / 10000.0;
                    sc += nav_align * (double)spd * goal_w * 2.3;
                }
                sc -= (double)dist_ll(x4, y4, gx, gy) * goal_w * 0.14;

                if (sp.deflect_t > 2) {
                    i64 hold_dir = -1;
                    if (cur_danger.max_single_threat > 0.0) hold_dir = cur_danger.primary_threat_dir;
                    else if (near_e >= 3) hold_dir = atan2_mdeg(obs.units[near_e].y - sp.y, obs.units[near_e].x - sp.x);
                    if (hold_dir >= 0 && iabs(angle_diff_mdeg(facing, hold_dir)) > 68000) sc -= 2200.0;
                }

                // 纯战斗姿态防狙击背刺（绝不干扰抢道具跑图！）：快开枪的敌狙瞄向我且无盾时，严禁背对送 5250 背刺！
                if (!is_stay && job == JOB_FIGHT && sp.shield == 0) {
                    const i64 max_wu_check = vs_multi_sniper ? 9 : 6;
                    for (int e = 3; e < 6; ++e) {
                        const UnitObs& eu = obs.units[e];
                        if (!eu.alive || !eu.visible) continue;
                        const bool sniping_soon = (eu.windup_t > 0 && eu.windup_t <= max_wu_check && (eu.windup_kind == 3 || eu.windup_kind == 4));
                        const bool second_shot = (los[e].main_w == WEP_SNIPER && obs.t - tracked[e].last_sniper_shot_t <= 7);
                        if (!sniping_soon && !second_shot) continue;
                        const i64 dist = dist_ll(eu.x, eu.y, x1, y1);
                        if (dist > 78000 || NavGrid::segment_hits_wall(cfg, eu.x, eu.y, x1, y1, 400)) continue;
                        const i64 ang_to_me = atan2_mdeg(y1 - eu.y, x1 - eu.x);
                        const i64 ref_aim = sniping_soon ? eu.windup_arg0 : tracked[e].last_sniper_dir;
                        const i64 cone_lim = vs_multi_sniper
                            ? (sniping_soon ? (18000 + imin(eu.windup_t, 4LL) * 16000) : 46000)
                            : 38000;
                        if (iabs(angle_diff_mdeg(ref_aim, ang_to_me)) <= cone_lim &&
                            iabs(angle_diff_mdeg(d, ang_to_me)) <= 63000) {
                            sc -= (sp.hp <= 5400 ? 2800.0 : 1500.0);
                        }
                    }
                }

                // 保持在敌方 冲刺+刀 威胁圈（14100）之外，同时在大体型附近可沿占区外沿绕圈！
                if (my_lo.main_w != WEP_BLADE) {
                    for (int e = 3; e < 6; ++e) {
                        const UnitObs& eu = obs.units[e];
                        if (!eu.alive || !eu.visible || eu.stun_t > 8) continue;
                        if (los[e].main_w != WEP_BLADE && los[e].sub_w != WEP_BLADE) continue;
                        i64 safe_k = 10800;
                        if (los[e].main_w == WEP_BLADE) {
                            safe_k = (los[e].body == BODY_LARGE) ? 14800 : 16200;
                        }
                        i64 ex4, ey4;
                        predict_unit_pos(cfg, eu, los[e], tracked[e], 4.0, ex4, ey4);
                        const i64 d4 = dist_ll(x4, y4, ex4, ey4);
                        if (d4 < safe_k) {
                            sc -= (double)(safe_k - d4) * (los[e].body == BODY_LARGE ? 0.38 : 0.48);
                        }
                    }
                }

                if (!is_stay && near_e >= 3 && near_ed < 50000 && job == JOB_FIGHT && my_lo.main_w != WEP_BLADE) {
                    const i64 to_e = atan2_mdeg(obs.units[near_e].y - sp.y, obs.units[near_e].x - sp.x);
                    const i64 pref_strafe = norm_mdeg(to_e + strafe_sign * 90000);
                    const double sa = (double)cos_mdeg(angle_diff_mdeg(d, pref_strafe)) / 10000.0;
                    sc += sa * 145.0;
                }
                if (!is_stay && has_prev_move) {
                    const double mom = (double)cos_mdeg(angle_diff_mdeg(d, prev_move_dir)) / 10000.0;
                    sc += mom * 45.0;
                }

                if (!is_stay && sp.shield == 0 && near_e >= 3 && near_ed < 32000 && job == JOB_FIGHT) {
                    const i64 e_to_me = atan2_mdeg(sp.y - obs.units[near_e].y, sp.x - obs.units[near_e].x);
                    if (iabs(angle_diff_mdeg(d, e_to_me)) <= 55000 && ev1.proj_dmg > 200.0) {
                        sc -= 240.0;
                    }
                }

                for (int a = 1; a <= 2; ++a) {
                    if (!obs.units[a].alive) continue;
                    const i64 da = dist_ll(x4, y4, obs.units[a].x, obs.units[a].y);
                    if (da < 5200) sc -= (double)(5200 - da) * 0.12;
                }

                // 强占区意识：对面占点时大幅提高留在圈内的收益！
                if (job == JOB_FIGHT) {
                    const double z_mult = urgent_zone ? 2.1 : 1.0;
                    if (point_in_zone(cfg, x1, y1, my_rad)) sc += 160.0 * z_mult;
                    if (point_in_zone(cfg, x4, y4, my_rad)) sc += 260.0 * z_mult;
                }

                if (is_stay && sp.deflect_t <= 2) {
                    sc -= (near_e >= 3 && near_ed < 55000) ? 260.0 : 80.0;
                }

                if (point_in_enemy_spawn(cfg, x4, y4)) sc -= 1200.0;
                return sc;
            };

            i64 cands[30];
            int nc = 0;
            cands[nc++] = nav_dir;
            for (int k = 0; k < 24; ++k) cands[nc++] = k * 15000;
            if (near_e >= 3) {
                const i64 to_e = atan2_mdeg(obs.units[near_e].y - sp.y, obs.units[near_e].x - sp.x);
                cands[nc++] = norm_mdeg(to_e + strafe_sign * 90000);
                cands[nc++] = norm_mdeg(to_e - strafe_sign * 90000);
                cands[nc++] = norm_mdeg(to_e + 180000);
            }

            double best_sc = eval_candidate(sp.x, sp.y, sp.x, sp.y, sp.dir, true);
            i64 best_dir = nav_dir;
            bool best_stay = true;

            for (int ci = 0; ci < nc; ++ci) {
                const i64 d = cands[ci];
                i64 x1 = sp.x + tdiv(spd * cos_mdeg(d), TRIG_SCALE);
                i64 y1 = sp.y + tdiv(spd * sin_mdeg(d), TRIG_SCALE);
                clamp_pos(cfg, x1, y1, my_rad, false);
                if (dist_ll(sp.x, sp.y, x1, y1) < spd / 3) continue;

                i64 x4 = sp.x + tdiv(spd * 4 * cos_mdeg(d), TRIG_SCALE);
                i64 y4 = sp.y + tdiv(spd * 4 * sin_mdeg(d), TRIG_SCALE);
                clamp_pos(cfg, x4, y4, my_rad, false);

                const double sc = eval_candidate(x1, y1, x4, y4, d, false);
                if (sc > best_sc) {
                    best_sc = sc;
                    best_dir = d;
                    best_stay = false;
                }
            }

            if (!best_stay) {
                out_act.kind = ACT_MOVE;
                out_act.arg0 = best_dir;
                out_act.arg1 = 1000;
                prev_move_dir = best_dir;
                has_prev_move = true;
            }
        }

        std::cout << out_act.kind << ' ' << out_act.arg0 << ' ' << out_act.arg1 << ' '
                  << out_act.arg2 << ' ' << out_act.msg << std::endl;
        pending[0] = pending[1];
        pending[1] = pending[2];
        pending[2] = out_act;
    }

    return 0;
}
