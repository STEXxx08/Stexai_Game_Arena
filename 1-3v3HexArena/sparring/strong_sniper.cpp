// strong_sniper.cpp - v3.4 rules, role-specific lineup
//   Slot 0: Large Blade/Blade Dash Growth Death
//   Slot 1: Medium Sniper/Staff Stealth Shield Laser
//   Slot 2: Small Staff/Energy Dash Deflect Blessing
// Blade frontline with charged Sniper pressure and piercing Double Shot.
// Matchup-based BP, three-tick action prediction, and NavGrid steering.
// Reactive defense, item coordination, and focus fire are shared across all three slots.

#include "hexarena.hpp"
#include "tactics.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <vector>

using namespace hexarena;

namespace {

inline i64 dist2_ll(i64 x0, i64 y0, i64 x1, i64 y1) {
    const i64 dx = x1 - x0, dy = y1 - y0;
    return dx * dx + dy * dy;
}

inline i64 dist_ll(i64 x0, i64 y0, i64 x1, i64 y1) {
    return isqrt(dist2_ll(x0, y0, x1, y1));
}

inline i64 body_radius(int body) {
    if (body == BODY_LARGE) return 1500;
    if (body == BODY_MEDIUM) return 1000;
    return 600;
}

inline i64 body_speed(int body) {
    return body_base_speed(body);
}

inline i64 body_max_hp(int body) {
    if (body == BODY_LARGE) return 15000;
    if (body == BODY_MEDIUM) return 10000;
    return 6000;
}

// Check if point is strictly legal for walking (or dashing if allow_water)
bool point_legal(const Config& cfg, i64 x, i64 y, i64 rad, bool allow_water) {
    if (!NavGrid::inside_hex(cfg, x, y, rad)) return false;
    for (const Rect& w : cfg.walls) {
        if (x >= w.x0 - rad + 1 && x <= w.x1 + rad - 1 &&
            y >= w.y0 - rad + 1 && y <= w.y1 + rad - 1) return false;
    }
    if (!allow_water) {
        for (const Rect& wt : cfg.waters) {
            if (x >= wt.x0 - rad + 1 && x <= wt.x1 + rad - 1 &&
                y >= wt.y0 - rad + 1 && y <= wt.y1 + rad - 1) return false;
        }
    }
    return true;
}

void push_out_rect_local(i64& x, i64& y, const Rect& r, i64 rad) {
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

void clamp_pos(const Config& cfg, i64& x, i64& y, i64 rad, bool allow_water) {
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

bool in_water(const Config& cfg, i64 x, i64 y, i64 rad) {
    for (const Rect& wt : cfg.waters) {
        if (x >= wt.x0 - rad + 1 && x <= wt.x1 + rad - 1 &&
            y >= wt.y0 - rad + 1 && y <= wt.y1 + rad - 1) return true;
    }
    return false;
}

// Simulate a 4-tick dash from (sx, sy) in dir d, returning final (ex, ey) and whether it snapped back
bool sim_dash_endpoint(const Config& cfg, i64 sx, i64 sy, i64 rad, i64 d, i64& ex, i64& ey) {
    i64 x = sx, y = sy;
    const i64 dx = tdiv(P2_DASH_SPEED * cos_mdeg(d), TRIG_SCALE);
    const i64 dy = tdiv(P2_DASH_SPEED * sin_mdeg(d), TRIG_SCALE);
    bool dash_in_w = false;
    i64 entry_x = sx, entry_y = sy;
    for (int step = 0; step < P2_DASH_TICKS; ++step) {
        const i64 px = x, py = y;
        x += dx;
        y += dy;
        clamp_pos(cfg, x, y, rad, true);
        if (in_water(cfg, x, y, rad)) {
            if (!dash_in_w && !in_water(cfg, px, py, rad)) {
                i64 lo = 0, hi = 1024;
                while (lo < hi) {
                    const i64 mid = (lo + hi + 1) >> 1;
                    const i64 cx = px + tdiv((x - px) * mid, 1024);
                    const i64 cy = py + tdiv((y - py) * mid, 1024);
                    if (!in_water(cfg, cx, cy, rad)) lo = mid;
                    else hi = mid - 1;
                }
                entry_x = px + tdiv((x - px) * lo, 1024);
                entry_y = py + tdiv((y - py) * lo, 1024);
                dash_in_w = true;
            }
        } else {
            dash_in_w = false;
        }
    }
    bool snapped_back = false;
    if (in_water(cfg, x, y, rad)) {
        i64 bx = x, by = y;
        clamp_pos(cfg, bx, by, rad, false);
        i64 best_d2 = dist2_ll(x, y, bx, by);
        for (const Rect& wt : cfg.waters) {
            if (!(x >= wt.x0 - rad + 1 && x <= wt.x1 + rad - 1 &&
                  y >= wt.y0 - rad + 1 && y <= wt.y1 + rad - 1)) continue;
            const i64 cands[4][2] = {
                {wt.x0 - rad, y}, {wt.x1 + rad, y},
                {x, wt.y0 - rad}, {x, wt.y1 + rad}
            };
            for (int k = 0; k < 4; ++k) {
                i64 cx = cands[k][0], cy = cands[k][1];
                clamp_pos(cfg, cx, cy, rad, false);
                if (in_water(cfg, cx, cy, rad)) continue;
                i64 cd2 = dist2_ll(x, y, cx, cy);
                if (cd2 < best_d2) { best_d2 = cd2; bx = cx; by = cy; }
            }
        }
        i64 d_entry2 = dist2_ll(x, y, entry_x, entry_y);
        if (dash_in_w && d_entry2 <= 16 * best_d2) {
            x = entry_x; y = entry_y;
            snapped_back = true;
        } else {
            x = bx; y = by;
        }
        clamp_pos(cfg, x, y, rad, false);
    }
    ex = x; ey = y;
    return !snapped_back;
}

// Check if point (px, py, pr) is inside a laser beam from (ux, uy, urad) along dir d
bool in_laser_beam_geom(i64 ux, i64 uy, i64 urad, i64 d, i64 px, i64 py, i64 prad, i64 extra_pad = 0) {
    const i64 ox = ux + tdiv(urad * cos_mdeg(d), TRIG_SCALE);
    const i64 oy = uy + tdiv(urad * sin_mdeg(d), TRIG_SCALE);
    const i64 cx = cos_mdeg(d), sy = sin_mdeg(d);
    const i64 dx = px - ox, dy = py - oy;
    const i64 along = tdiv(dx * cx + dy * sy, TRIG_SCALE);
    const i64 perp = iabs(tdiv(-dx * sy + dy * cx, TRIG_SCALE));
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

bool in_own_spawn_pos(const Config& cfg, i64 x, i64 y) {
    const i64 dy = y + cfg.hex_h;
    return x * x + dy * dy <= cfg.spawn_r * cfg.spawn_r;
}

bool in_enemy_spawn_pos(const Config& cfg, i64 x, i64 y) {
    const i64 dy = y - cfg.hex_h;
    return x * x + dy * dy <= cfg.spawn_r * cfg.spawn_r;
}

bool in_zone_pos(const Config& cfg, i64 x, i64 y, i64 rad, i64 shrink = 0) {
    const i64 reach = cfg.zone_r + rad - 100 - shrink;
    return dist2_ll(x, y, cfg.zone_x, cfg.zone_y) <= reach * reach;
}

// ------------------------------------------------------------------ BP & Loadout Selection

Loadout default_loadout_for_slot(int slot_in_team) {
    static const Loadout preset[3] = {{1,2,2,0,0,0,true}, {2,1,3,2,1,1,true}, {1,3,3,0,1,3,true}};
    return preset[slot_in_team];
}

struct DraftDecision {
    int swap_slot = -1;
    Loadout new_lo{};
};

DraftDecision decide_bp_swap(const Loadout init_opp[3]) {
    int opp_energy = 0;
    int opp_blades = 0, opp_stealth = 0, opp_large = 0, opp_dash = 0;
    for (int i = 0; i < 3; ++i) {
        if (init_opp[i].main_w == WEP_BLADE) ++opp_blades;
        if (init_opp[i].main_w == WEP_ENERGY) ++opp_energy;
        if (init_opp[i].move_s == MOVE_STEALTH) ++opp_stealth;
        if (init_opp[i].move_s == MOVE_DASH) ++opp_dash;
        if (init_opp[i].body == BODY_LARGE) ++opp_large;
    }

    // Keep Death Sentence's burst against sustain, and use Shield for confirmed light Blade dives.
    if (opp_blades >= 2 && opp_large == 0) {
        return {0, Loadout{BODY_LARGE, WEP_BLADE, WEP_BLADE, MOVE_DASH, DEF_SHIELD, ULT_DEATH, true}};
    }
    // Rotate Staff heals to keep the screening Blade alive during repeated heavy dives.
    if (opp_blades >= 2) {
        Loadout support = default_loadout_for_slot(2);
        support.sub_w = WEP_STAFF;
        return {2, support};
    }
    // Reserve a second beam for heavy lineups without immediate lateral escapes.
    if (opp_large == 3 && opp_dash == 0 && opp_stealth == 0) {
        return {0, Loadout{BODY_LARGE, WEP_BLADE, WEP_BLADE, MOVE_DASH, DEF_GROWTH, ULT_LASER, true}};
    }

    // Keep the Blade screen when several Energy shooters can pressure the Sniper together.
    if (opp_blades == 0 && opp_energy >= 2) {
        Loadout support = default_loadout_for_slot(2);
        support.sub_w = WEP_STAFF;
        return {2, support};    }
    // Anchor the zone with Energy/Staff + Growth while Sniper applies long-range Grievous Wounds vs pure ranged.
    if (opp_blades == 0 && opp_stealth < 2) {
        return {0, Loadout{BODY_LARGE, WEP_ENERGY, WEP_STAFF, MOVE_DASH, DEF_GROWTH, ULT_DEATH, true}};
    }
    return {0, default_loadout_for_slot(0)};
}

// ------------------------------------------------------------------ Self Delay-Queue Predictor

struct SelfHidden {
    i64 overload_t = 0;
    i64 empower_blade_t = 0;
    i64 double_ready_t = 0;
    i64 double_charge_k = 0, prev_sniper_windup = 0;
    sparring::SlowEstimate slow;
    bool sniper_empowered = false;
    sparring::TrapHaste trap_haste;
    i64 double_fire_cd = 0;
    bool windup_empowered = false;
    bool double_armed = false;
    i64 double_aim_dir = 0;
    i64 deflect_delay_t = 0;
    i64 shield_pending_t = 0;
    i64 haste_t = 0;
    i64 spawn_haste_t = 0;
    i64 phantom_t = 0;
    i64 growth_t = 0;
    bool prev_alive = true;
};

struct PredSelf {
    i64 x = 0, y = 0, dir = 90000;
    i64 sp = 0;
    i64 cd_main = 0, cd_sub = 0, cd_gcd = 0, cd_skill = 0, cd_move = 0, cd_def = 0;
    i64 stun_t = 0, windup_t = 0, recovery_t = 0, dash_t = 0, laser_t = 0;
    int windup_kind = 0;
    bool windup_empowered = false;
    i64 deflect_t = 0, deflect_delay_t = 0;
    i64 slow_t = 0, slow_pct = 30;
    i64 blade_slow_t = 0, energy_slow_t = 0, trap_haste_t = 0;
    i64 elapsed = 0;
    i64 double_charge_k = 0;
    i64 overload_t = 0, empower_blade_t = 0, double_ready_t = 0, double_fire_cd = 0;
    bool double_armed = false;
    i64 haste_t = 0, spawn_haste_t = 0, phantom_t = 0;
    i64 laser_dir = 90000;
    i64 stealth_t = 0;
    bool in_stun_t3 = false;
    bool in_rec_t3 = false;
};

i64 predicted_haste(const PredSelf& s, const UnitObs* units, i64 rad) {
    return 50 * ((s.spawn_haste_t > 0) + (s.haste_t > 0) + (s.phantom_t > 0)) +
        (s.empower_blade_t > 0 ? 25 : 0) + (s.trap_haste_t > 0 ? 30 : 0) +
        (sparring::allied_laser_at(units, s.x, s.y, rad, s.elapsed) ? 20 : 0);
}

i64 predicted_slow(const PredSelf& s) {
    return (s.blade_slow_t > 0 ? 30 : 0) + (s.energy_slow_t > 0 ? s.slow_pct : 0);
}

void sim_one_self_tick(const Config& cfg, const Loadout& lo, PredSelf& s, const Action& a,
                       const UnitObs* units) {
    const i64 rad = body_radius(lo.body);
    const auto walk = [&](i64 dir, i64 permille, bool blade) {
        const i64 stride = sparring::walking_speed(lo.body, predicted_haste(s, units, rad),
                                                  predicted_slow(s), s.deflect_t > 0, blade, permille);
        s.x += stride * cos_mdeg(dir) / TRIG_SCALE;
        s.y += stride * sin_mdeg(dir) / TRIG_SCALE;
        clamp_pos(cfg, s.x, s.y, rad, false);
    };
    if (s.cd_main > 0) --s.cd_main;
    if (s.cd_sub > 0) --s.cd_sub;
    if (s.cd_gcd > 0) --s.cd_gcd;
    if (s.cd_skill > 0) --s.cd_skill;
    if (s.cd_move > 0) --s.cd_move;
    if (s.cd_def > 0) --s.cd_def;
    if (s.slow_t > 0) --s.slow_t;
    if (s.blade_slow_t > 0) --s.blade_slow_t;
    if (s.energy_slow_t > 0) --s.energy_slow_t;
    if (s.trap_haste_t > 0) --s.trap_haste_t;
    if (s.stealth_t > 0) --s.stealth_t;
    if (s.overload_t > 0) --s.overload_t;
    if (s.empower_blade_t > 0) --s.empower_blade_t;
    if (s.double_ready_t > 0) --s.double_ready_t;
    if (s.haste_t > 0) --s.haste_t;
    if (s.spawn_haste_t > 0) --s.spawn_haste_t;
    if (s.phantom_t > 0) --s.phantom_t;

    const bool in_stun = s.stun_t > 0;
    const bool in_rec = s.recovery_t > 0;
    if (s.stun_t > 0) --s.stun_t;
    if (s.recovery_t > 0) --s.recovery_t;

    if (s.deflect_delay_t > 0) {
        --s.deflect_delay_t;
        if (s.deflect_delay_t == 0) s.deflect_t = 12;
    } else if (s.deflect_t > 0) {
        --s.deflect_t;
    }

    if (s.laser_t > 0) {
        --s.laser_t;
        if (a.kind == ACT_ULT) {
            i64 diff = angle_diff_mdeg(s.laser_dir, a.arg0);
            s.laser_dir = norm_mdeg(s.laser_dir + iclamp(diff, -200, 200));
            s.dir = s.laser_dir;
        }
    }

    if (s.dash_t > 0) {
        --s.dash_t;
        s.sp = imin(cfg.sp_max, s.sp + cfg.sp_regen_per_tick);
        return;
    }

    if (s.windup_t > 0) {
        bool canceled_sniper = false;
        if ((s.windup_kind == 3 || s.windup_kind == 4) && !in_stun) {
            const i64 expect_act = (s.windup_kind == 3) ? ACT_PRIMARY : ACT_SECONDARY;
            if (a.kind != expect_act && a.kind != ACT_NONE) {
                const bool main = s.windup_kind == 3;
                i64& cd = main ? s.cd_main : s.cd_sub;
                cd = imax(0LL, cd - Game::sniper_cd_refund(main, 17 - s.windup_t));
                s.windup_t = 0;
                s.windup_kind = 0;
                s.windup_empowered = false;
                s.windup_empowered = false;
                canceled_sniper = true;
            }
        }
        if (!canceled_sniper) {
            const bool is_sniper = (s.windup_kind == 3 || s.windup_kind == 4);
            const i64 expect_act = (s.windup_kind == 3) ? ACT_PRIMARY : ACT_SECONDARY;
            if (is_sniper && a.kind == expect_act) {
                const i64 diff = angle_diff_mdeg(s.dir, norm_mdeg(a.arg0));
                s.dir = norm_mdeg(s.dir + iclamp(diff, -sparring::SNIPER_TURN, sparring::SNIPER_TURN));
            }
            if (sparring::blade_windup(s.windup_kind)) {
                const i64 blade_act = s.windup_kind == 1 ? ACT_PRIMARY : ACT_SECONDARY;
                if (a.kind == blade_act) {
                    const i64 turn = iclamp(angle_diff_mdeg(s.dir, norm_mdeg(a.arg0)),
                                            -sparring::BLADE_TURN, sparring::BLADE_TURN);
                    s.dir = norm_mdeg(s.dir + turn);
                    walk(s.dir, iclamp(a.arg1, 0, 1000), true);
                } else if (a.kind == ACT_MOVE) {
                    walk(norm_mdeg(a.arg0), Game::move_input_speed(a.arg1), true);
                }
            }
            --s.windup_t;
            const i64 c_chg = 16 - s.windup_t;
            const bool early_fire = (is_sniper && a.kind == expect_act && c_chg >= 8 && a.arg1 == 1);
            if (s.windup_t == 0 || early_fire) {
                int wk = s.windup_kind;
                if (is_sniper && c_chg >= 8 && c_chg < 16) {
                    if (wk == 3) s.cd_main = imax(0LL, s.cd_main - tdiv(10 * (16 - c_chg), 8));
                    else s.cd_sub = imax(0LL, s.cd_sub - tdiv(20 * (16 - c_chg), 8));
                }
                s.windup_t = 0;
                s.windup_kind = 0;
                if (wk == 1 || wk == 2 || wk == 5) {
                    if (wk == 1 && s.windup_empowered) s.empower_blade_t = 0;
                    s.recovery_t = 4;
                } else if (wk == 3 || wk == 4) {
                    if (wk == 3 && s.windup_empowered) {
                        s.double_fire_cd = 6;
                        s.double_charge_k = iclamp(c_chg - 8, 0LL, 8LL);
                        s.double_armed = false;
                    }
                    s.recovery_t = 4;
                } else if (wk == 6) {
                    s.laser_t = 60;
                    s.laser_dir = s.dir;
                } else if (wk == 8) {
                    s.phantom_t = 80;
                }
            }
            s.sp = imin(cfg.sp_max, s.sp + cfg.sp_regen_per_tick);
            return;
        }
        s.recovery_t = SNIPER_CANCEL_RECOVERY;
        s.sp = imin(cfg.sp_max, s.sp + cfg.sp_regen_per_tick);
        return;
    }

    bool double_consumed = false;
    if (s.double_fire_cd > 0) {
        if (in_stun || s.laser_t > 0) {
            s.double_fire_cd = 0;
            s.double_armed = false;
        } else {
            --s.double_fire_cd;
            if (a.kind == ACT_PRIMARY) {
                s.double_armed = true;
                const i64 diff = angle_diff_mdeg(s.dir, norm_mdeg(a.arg0));
                s.dir = norm_mdeg(s.dir + iclamp(diff, -sparring::SNIPER_TURN, sparring::SNIPER_TURN));
                double_consumed = true;
                if (s.double_fire_cd <= 2 && a.arg1 == 1) s.double_fire_cd = 0;
            } else if (!in_rec && a.kind != ACT_NONE) {
                s.double_fire_cd = 0;
                s.double_armed = false;
                s.recovery_t = SNIPER_CANCEL_RECOVERY;
                double_consumed = true;
            }
            if (s.double_fire_cd == 0 && s.double_armed) {
                s.double_armed = false;
                s.recovery_t = 4;
                double_consumed = true;
            }
        }
    }
    if (s.double_fire_cd == 0) s.double_charge_k = 0;
    if (double_consumed || in_stun || in_rec || s.laser_t > 0) {
        s.sp = imin(cfg.sp_max, s.sp + cfg.sp_regen_per_tick);
        return;
    }

    const i64 haste_before_action = predicted_haste(s, units, rad);
    if (a.kind != ACT_NONE && a.kind != ACT_MOVE) {
        s.spawn_haste_t = 0;
        s.stealth_t = 0;
    }
    if (a.kind == ACT_MOVE) {
        const i64 d = norm_mdeg(a.arg0);
        s.dir = d;
        walk(d, Game::move_input_speed(a.arg1), false);
    } else if (a.kind == ACT_PRIMARY || a.kind == ACT_SECONDARY) {
        const bool is_main = (a.kind == ACT_PRIMARY);
        const int w = is_main ? lo.main_w : lo.sub_w;
        if ((is_main ? s.cd_main : s.cd_sub) == 0 && s.cd_gcd == 0) {
            const int mult = is_main ? 1 : 2;
            s.cd_gcd = cfg.weapon_gcd;
            if (w == WEP_ENERGY) {
                s.dir = norm_mdeg(a.arg0);
                bool over = (is_main && s.overload_t > 0);
                i64 cd = over ? ENERGY_BOLT_OVERLOAD_CD : ENERGY_BOLT_PRIMARY_CD * mult;
                if (is_main) s.cd_main = cd; else s.cd_sub = cd;
                s.recovery_t = over ? 1 : 2;
            } else if (w == WEP_SNIPER) {
                s.dir = norm_mdeg(a.arg0);
                if (is_main) s.cd_main = 50; else s.cd_sub = 100;
                s.windup_t = 16;
                s.windup_kind = is_main ? 3 : 4;
                s.windup_empowered = (is_main && s.double_ready_t > 0);
                if (s.windup_empowered) s.double_ready_t = 0;
            } else if (w == WEP_BLADE) {
                s.dir = norm_mdeg(a.arg0);
                if (is_main) s.cd_main = 36; else s.cd_sub = 72;
                s.windup_t = 4;
                s.windup_kind = is_main ? 1 : 2;
                s.windup_empowered = (is_main && s.empower_blade_t > 0);
            } else if (w == WEP_STAFF) {
                if (is_main) s.cd_main = 50; else s.cd_sub = 100;
                s.recovery_t = 4;
            }
        }
    } else if (a.kind == ACT_SKILL && s.cd_skill == 0) {
        if (lo.main_w == WEP_ENERGY) { s.cd_skill = 240; s.overload_t = ENERGY_OVERLOAD_TICKS; }
        else if (lo.main_w == WEP_SNIPER) { s.cd_skill = SNIPER_DOUBLE_SKILL_CD; s.double_ready_t = 80; }
        else if (lo.main_w == WEP_BLADE) { s.cd_skill = 160; s.empower_blade_t = 60; }
        else if (lo.main_w == WEP_STAFF) { s.cd_skill = 200; s.windup_t = 10; s.windup_kind = 5; }
    } else if (a.kind == ACT_MOVE_SKILL && s.cd_move == 0) {
        if (lo.move_s == MOVE_DASH) {
            s.cd_move = 240 - 120 * imin(100, haste_before_action) / 100;
            s.slow_t = s.blade_slow_t = s.energy_slow_t = 0;
            s.dir = norm_mdeg(a.arg0);
            i64 ex, ey;
            sim_dash_endpoint(cfg, s.x, s.y, rad, s.dir, ex, ey);
            s.x = ex; s.y = ey;
            s.dash_t = P2_DASH_TICKS - 1; // one step runs immediately
        } else if (lo.move_s == MOVE_STEALTH) {
            s.cd_move = 420;
            s.slow_t = s.blade_slow_t = s.energy_slow_t = 0;
            s.stealth_t = 80;
        } else if (lo.move_s == MOVE_HASTE) {
            s.cd_move = P2_HASTE_CD;
            s.haste_t = 100;
            s.slow_t = s.blade_slow_t = s.energy_slow_t = 0;
        }
    } else if (a.kind == ACT_DEF_SKILL && s.cd_def == 0) {
        if (lo.def_s == DEF_DEFLECT) {
            s.cd_def = 320;
            s.dir = norm_mdeg(a.arg0);
            s.deflect_delay_t = P2_DEFLECT_DELAY;
        } else if (lo.def_s == DEF_SHIELD) {
            s.cd_def = 480;
        } else if (lo.def_s == DEF_GROWTH) {
            s.cd_def = P2_GROWTH_CD;
        }
    } else if (a.kind == ACT_ULT && s.sp >= cfg.sp_max) {
        if (lo.ult_s == ULT_LASER) {
            s.sp = 0; s.dir = norm_mdeg(a.arg0); s.windup_t = 20; s.windup_kind = 6;
        } else if (lo.ult_s == ULT_DEATH) {
            s.sp = 0; s.windup_t = 20; s.windup_kind = 7;
        } else if (lo.ult_s == ULT_PHANTOM) {
            s.sp = 0; s.windup_t = P2_PHANTOM_WINDUP; s.windup_kind = 8;
        } else if (lo.ult_s == ULT_BLESS) {
            s.sp = 0;
        }
    }
    s.sp = imin(cfg.sp_max, s.sp + cfg.sp_regen_per_tick);
}

PredSelf predict_self_at_t3(const Config& cfg, const Loadout& lo, const UnitObs& me,
                            const SelfHidden& h, const std::array<Action, 3>& q, const UnitObs* units) {
    PredSelf s;
    s.x = me.x; s.y = me.y; s.dir = me.dir;
    s.sp = me.sp;
    s.cd_main = me.cd_main; s.cd_sub = me.cd_sub; s.cd_gcd = me.cd_gcd;
    s.cd_skill = me.cd_skill; s.cd_move = me.cd_move; s.cd_def = me.cd_def;
    s.stun_t = me.stun_t;
    const bool second_shot = me.windup_kind == WINDUP_DOUBLE_SNIPER;
    s.windup_t = second_shot ? 0 : me.windup_t;
    s.windup_kind = second_shot ? 0 : me.windup_kind;
    if (second_shot) s.dir = me.windup_arg0;
    if (s.windup_kind == 1) s.windup_empowered = me.empower_blade_t > 0;
    if (s.windup_kind == 3) s.windup_empowered = h.sniper_empowered;
    s.recovery_t = me.recovery_t; s.dash_t = me.dash_t; s.laser_t = me.laser_t;
    s.deflect_t = me.deflect_t;
    s.deflect_delay_t = h.deflect_delay_t;
    s.slow_t = me.slow_t;
    s.stealth_t = me.stealth_t;
    s.slow_pct = h.slow.energy_pct;
    s.blade_slow_t = h.slow.blade_t;
    s.energy_slow_t = h.slow.energy_t;
    s.trap_haste_t = h.trap_haste.remaining;
    s.overload_t = me.overload_t;
    s.empower_blade_t = me.empower_blade_t;
    s.double_ready_t = h.double_ready_t;
    s.double_fire_cd = me.double_fire_cd;
    s.double_charge_k = h.double_charge_k;
    s.windup_empowered = h.windup_empowered;
    s.double_armed = h.double_armed;
    s.haste_t = h.haste_t;
    s.spawn_haste_t = me.spawn_haste_t;
    s.phantom_t = h.phantom_t;
    s.laser_dir = me.dir;

    for (int k = 0; k < 3; ++k) {
        s.elapsed = k;
        sim_one_self_tick(cfg, lo, s, q[k], units);
    }
    s.elapsed = INPUT_DELAY;
    // Start of step t+3 countdown before execute_action
    if (s.cd_main > 0) --s.cd_main;
    if (s.cd_sub > 0) --s.cd_sub;
    if (s.cd_gcd > 0) --s.cd_gcd;
    if (s.cd_skill > 0) --s.cd_skill;
    if (s.cd_move > 0) --s.cd_move;
    if (s.cd_def > 0) --s.cd_def;
    if (s.slow_t > 0) --s.slow_t;
    if (s.blade_slow_t > 0) --s.blade_slow_t;
    if (s.energy_slow_t > 0) --s.energy_slow_t;
    if (s.trap_haste_t > 0) --s.trap_haste_t;
    if (s.stealth_t > 0) --s.stealth_t;
    if (s.overload_t > 0) --s.overload_t;
    if (s.empower_blade_t > 0) --s.empower_blade_t;
    if (s.double_ready_t > 0) --s.double_ready_t;
    if (s.haste_t > 0) --s.haste_t;
    if (s.spawn_haste_t > 0) --s.spawn_haste_t;
    if (s.phantom_t > 0) --s.phantom_t;

    s.in_stun_t3 = (s.stun_t > 0);
    s.in_rec_t3 = (s.recovery_t > 0);
    if (s.deflect_delay_t > 0) {
        --s.deflect_delay_t;
        if (s.deflect_delay_t == 0) s.deflect_t = 12;
    } else if (s.deflect_t > 0) {
        --s.deflect_t;
    }
    return s;
}

// ------------------------------------------------------------------ Tracking Enemies & Velocities

struct TrackedUnit {
    bool has_prev = false;
    i64 px = 0, py = 0;
    i64 vx = 0, vy = 0; // smoothed velocity per tick
    i64 hx[6]{}, hy[6]{};
    int hlen = 0;
    bool oscillating = false;
    i64 cx = 0, cy = 0; // centroid when oscillating / jittering
    i64 last_seen_t = -1000;
    i64 last_x = 0, last_y = 0;
};

// Check if enemy at (ex, ey) with velocity (vx, vy) will be hit by bullet from (sx, sy)
// Returns optimal aim direction and whether path is clear of walls
bool compute_lead_aim(const Config& cfg, const UnitObs units[6], i64 sx, i64 sy, i64 my_rad,
                      const UnitObs& tg, const TrackedUnit& tr,
                      i64 bullet_speed, i64 bullet_rad, i64 bullet_range,
                      i64 extra_windup, i64& out_dir, i64& out_flight_t, bool use_center_range = false,
                      i64 shot_windup = -1) {
    const i64 max_reach = use_center_range ? bullet_range :
        my_rad + 100 + bullet_range + body_radius(tg.body) + bullet_rad - 300;
    // Aim at oscillation centroid when enemy jitters/strafes back and forth
    if (tr.oscillating && tg.stun_t <= 2 && tg.laser_t <= 2 && tg.windup_t <= 2) {
        i64 tx = (tr.cx * 3 + tg.x) / 4;
        i64 ty = (tr.cy * 3 + tg.y) / 4;
        clamp_pos(cfg, tx, ty, body_radius(tg.body), false);
        const i64 final_d = dist_ll(sx, sy, tx, ty);
        if (final_d <= max_reach) {
            const i64 ang = atan2_mdeg(ty - sy, tx - sx);
            const i64 bx = sx + tdiv((my_rad + 100) * cos_mdeg(ang), TRIG_SCALE);
            const i64 by = sy + tdiv((my_rad + 100) * sin_mdeg(ang), TRIG_SCALE);
            if (!NavGrid::segment_hits_wall(cfg, bx, by, tx, ty, bullet_rad)) {
                out_dir = ang;
                out_flight_t = final_d / imax(1LL, bullet_speed);
                return true;
            }
        }
    }
    // Stationary during windup, laser, or stun
    i64 vx = tr.vx, vy = tr.vy;
    if (tg.stun_t > 3 || tg.laser_t > 3 || tg.windup_t > 3) {
        vx = 0; vy = 0;
    }
    const i64 d0 = dist_ll(sx, sy, tg.x, tg.y);
    i64 t_est = 3 + extra_windup + (bullet_speed > 0 ? d0 / bullet_speed : 0);
    if (t_est > 18) t_est = 18;
    // Cap lead distance so erratic movement doesn't cause wild overshoot
    i64 lead_t = imin(t_est, 12LL);
    if (tg.stun_t > 0) lead_t = 0;
    i64 tx = tg.x + vx * lead_t;
    i64 ty = tg.y + vy * lead_t;
    clamp_pos(cfg, tx, ty, body_radius(tg.body), false);
    // Refine once
    const i64 d1 = dist_ll(sx, sy, tx, ty);
    lead_t = imin(3 + extra_windup + (bullet_speed > 0 ? d1 / bullet_speed : 0), 12LL);
    if (tg.stun_t > 0 || tg.laser_t > 2 || sparring::stationary_windup(tg) > 2) lead_t = 0;
    tx = tg.x + vx * lead_t;
    ty = tg.y + vy * lead_t;
    clamp_pos(cfg, tx, ty, body_radius(tg.body), false);

    const i64 final_d = dist_ll(sx, sy, tx, ty);
    if (final_d > max_reach) return false;

    const i64 ang = atan2_mdeg(ty - sy, tx - sx);
    const i64 bx = sx + tdiv((my_rad + 100) * cos_mdeg(ang), TRIG_SCALE);
    const i64 by = sy + tdiv((my_rad + 100) * sin_mdeg(ang), TRIG_SCALE);
    const i64 launch_delay = INPUT_DELAY + (shot_windup < 0 ? extra_windup : shot_windup);
    const i64 target_radius = body_radius(tg.body);
    if (NavGrid::segment_hits_wall(cfg, bx, by, tx, ty, bullet_rad) ||
        sparring::shot_blocked_by_laser(units, sx, sy, my_rad, ang, bullet_speed, bullet_rad,
                                        final_d, target_radius, launch_delay)) {
        // Fallback: try direct current position without lead
        const i64 ang0 = atan2_mdeg(tg.y - sy, tg.x - sx);
        const i64 bx0 = sx + tdiv((my_rad + 100) * cos_mdeg(ang0), TRIG_SCALE);
        const i64 by0 = sy + tdiv((my_rad + 100) * sin_mdeg(ang0), TRIG_SCALE);
        if (d0 > max_reach || NavGrid::segment_hits_wall(cfg, bx0, by0, tg.x, tg.y, bullet_rad) ||
            sparring::shot_blocked_by_laser(units, sx, sy, my_rad, ang0, bullet_speed, bullet_rad,
                                            d0, target_radius, launch_delay)) {
            return false;
        }
        out_dir = ang0;
        out_flight_t = d0 / imax(1LL, bullet_speed);
        return true;
    }
    out_dir = ang;
    out_flight_t = final_d / imax(1LL, bullet_speed);
    return true;
}

// Check if firing a bullet along atk_dir at enemy tg will hit their active Deflect shield
bool will_hit_enemy_deflect(const UnitObs& tg, i64 atk_dir, i64 ticks_until_impact) {
    if (tg.deflect_t <= ticks_until_impact) return false;
    return iabs(angle_diff_mdeg(tg.deflect_dir, norm_mdeg(atk_dir + 180000))) <= 80000;
}

// Evaluate safety penalty of standing at (x, y) over next ~10 ticks (non-bullet hazards + optional static bullet check)
// Predict impact from the observed windup, including the muzzle offset and the release tick.
i64 sniper_windup_impact_ticks(const Config& cfg, const UnitObs& sniper,
                               i64 distance, i64 target_radius, i64 min_charge = 8) {
    const i64 travel = imax(1LL, distance - body_radius(sniper.body) - 100 -
                               target_radius - cfg.rad_sniper);
    if (sniper.windup_kind == WINDUP_DOUBLE_SNIPER) {
        // Enemy charge is private. Use the earliest eligible release and the maximum speed for defense.
        return travel <= 80000 ? imax(1, sniper.windup_t - 2) + (travel - 1) / 5000 : 100;
    }
    const i64 first_charge = imax(min_charge, 17 - sniper.windup_t);
    i64 impact = 100;
    for (i64 c = first_charge; c <= 16; ++c) {
        const i64 k = c - 8;
        if (travel > 48000 + 4000 * k) continue;
        const i64 release = sniper.windup_t - (16 - c);
        impact = imin(impact, release + (travel - 1) / (3000 + 250 * k));
    }
    return impact;
}

bool sniper_aims_at(const Config& cfg, const UnitObs& sniper, i64 x, i64 y, i64 cone) {
    if (sniper.windup_t <= 0 || !sparring::sniper_windup(sniper.windup_kind)) {
        return false;
    }
    const i64 aim = atan2_mdeg(y - sniper.y, x - sniper.x);
    return iabs(angle_diff_mdeg(sniper.windup_arg0, aim)) <= cone &&
           !NavGrid::segment_hits_wall(cfg, sniper.x, sniper.y, x, y, cfg.rad_sniper);
}

i64 eval_position_danger(const Config& cfg, i64 x, i64 y, i64 my_rad, int my_body,
                         const UnitObs u[6], const std::vector<ProjObs>& projs,
                         i64 move_dir, bool ignore_melee, bool include_bullets = true) {
    i64 danger = 0;

    // 1. Incoming enemy projectiles
    if (include_bullets) for (const ProjObs& pr : projs) {
        if (pr.team == 0) continue;
        if (pr.kind == 3) {
            // Death sentence: only dangerous to target (huge) or non-target (moderate)
            if (pr.target_slot == 0) {
                i64 d = dist_ll(x, y, pr.x, pr.y);
                if (d < 15000) danger += (15000 - d) * 3;
            }
            continue;
        }
        // Linear bullet: predict path over next 14 ticks (only check wall occlusion up to closest approach!)
        const i64 px0 = pr.x, py0 = pr.y;
        const i64 px1 = pr.x + pr.vx * 14, py1 = pr.y + pr.vy * 14;
        const i64 hit_r = my_rad + pr.radius + 600;
        if (Game::seg_circle_hit(px0, py0, px1, py1, x, y, hit_r)) {
            const i64 dx = px1 - px0, dy = py1 - py0;
            const i64 len2 = dx * dx + dy * dy;
            i64 cx = px0, cy = py0;
            if (len2 > 0) {
                i64 dot = (x - px0) * dx + (y - py0) * dy;
                dot = iclamp(dot, 0LL, len2);
                cx = px0 + tdiv(dx * dot, len2);
                cy = py0 + tdiv(dy * dot, len2);
            }
            if (NavGrid::segment_hits_wall(cfg, px0, py0, cx, cy, pr.radius)) continue;
            const i64 perp = dist_ll(x, y, cx, cy);
            const bool sniper = pr.kind == 1 || pr.kind == 2;
            const i64 w = sniper ? 95000 : pr.kind == PROJ_OVERLOADED_ENERGY ? 44000 : 30000;
            if (perp < hit_r) {
                danger += w + (hit_r - perp) * (sniper ? 20 : 6);
            }
        }
    }

    // 2. Enemy magic traps. Allied traps heal and cleanse.
    for (int i = 3; i < 6; ++i) {
        if (!u[i].alive || !u[i].visible) continue;
        if (u[i].windup_t > 0 && u[i].windup_kind == 5) {
            const i64 tx = u[i].windup_arg0, ty = u[i].windup_arg1;
            const i64 reach = 3200 + my_rad + 600;
            const i64 d = dist_ll(x, y, tx, ty);
            if (d <= reach) {
                danger += 220000 + (reach - d) * 40;
            }
        }
    }

    // 3. Enemy Lasers (active or winding up) & Sniper windups
    for (int i = 3; i < 6; ++i) {
        if (!u[i].alive || !u[i].visible) continue;
        const i64 erad = body_radius(u[i].body);
        if (u[i].laser_t > 0) {
            if (in_laser_beam_geom(u[i].x, u[i].y, erad, u[i].dir, x, y, my_rad, 1200)) {
                danger += 350000;
            }
        } else if (u[i].windup_t > 0 && u[i].windup_kind == 6) {
            if (in_laser_beam_geom(u[i].x, u[i].y, erad, u[i].windup_arg0, x, y, my_rad, 1400)) {
                danger += 260000;
            }
        } else if (u[i].windup_t > 0 && (sparring::sniper_windup(u[i].windup_kind))) {
            const i64 d = dist_ll(u[i].x, u[i].y, x, y);
            const i64 impact = sniper_windup_impact_ticks(cfg, u[i], d, my_rad);
            if (impact <= 29 && sniper_aims_at(cfg, u[i], x, y, 17000)) {
                const i64 aim = atan2_mdeg(y - u[i].y, x - u[i].x);
                const i64 diff = iabs(angle_diff_mdeg(u[i].windup_arg0, aim));
                danger += 85000 + (impact <= 14 ? 35000 : 0) + (17000 - diff) * 9;
            }
        }

        // 4. Enemy Blade spacing & backstab protection
        // Large 400-spd tanks cannot outrun Blades: never turn back to flee out of the zone (prevents 1.5x backstabs & zone loss)!
        if (!ignore_melee && (u[i].main_w == WEP_BLADE || u[i].sub_w == WEP_BLADE)) {
            const i64 d = dist_ll(u[i].x, u[i].y, x, y);
            const i64 blade_threat_r = (my_body == BODY_SMALL) ? 15000 : ((my_body == BODY_MEDIUM) ? 12000 : 7200);
            if (d < blade_threat_r) {
                danger += (blade_threat_r - d) * (my_body == BODY_SMALL ? 14 : (my_body == BODY_MEDIUM ? 10 : 4));
            }
        }
        // Avoid exposing back when close to enemy (especially Large tanks vs Blades!)
        if (move_dir >= 0) {
            const i64 d = dist_ll(u[i].x, u[i].y, x, y);
            if (d < 16000 && u[i].stun_t == 0) {
                const i64 atk_dir = atan2_mdeg(y - u[i].y, x - u[i].x);
                if (iabs(angle_diff_mdeg(move_dir, atk_dir)) <= 58000) {
                    const i64 bs_pen = (u[i].main_w == WEP_BLADE) ? (my_body == BODY_LARGE ? 34000 : 18000) : 4500;
                    danger += bs_pen;
                }
            }
        }
    }

    // 5. Avoid standing in enemy spawn (they have 50% dmg reduction & heal!)
    if (in_enemy_spawn_pos(cfg, x, y)) danger += 80000;

    return danger;
}

// Compute best movement direction toward (goal_x, goal_y) combining NavGrid + 16-dir local safety
i64 choose_best_move_dir(const Config& cfg, const NavGrid& nav,
                         const PredSelf& ps, i64 my_rad, int my_body,
                         const UnitObs u[6], const std::vector<ProjObs>& projs,
                         i64 goal_x, i64 goal_y, bool ignore_melee, i64& out_speed_pm) {
    out_speed_pm = 1000;
    const i64 nav_dir = nav.find_next_dir(cfg, ps.x, ps.y, goal_x, goal_y, my_rad, true);
    const i64 dist_to_goal = dist_ll(ps.x, ps.y, goal_x, goal_y);
    const i64 eff_spd = sparring::walking_speed(my_body, predicted_haste(ps, u, my_rad),
                                                predicted_slow(ps), ps.deflect_t > 0);
    const i64 step_dist = eff_spd * 3; // lookahead 3 ticks of movement

    i64 deflect_face_dir = -1;
    if (ps.deflect_t > 0 || ps.deflect_delay_t > 0) {
        i64 bd = 1000000000LL;
        for (int e = 3; e < 6; ++e) {
            if (!u[e].alive || !u[e].visible) continue;
            i64 d = dist_ll(ps.x, ps.y, u[e].x, u[e].y);
            if (d < bd) { bd = d; deflect_face_dir = atan2_mdeg(u[e].y - ps.y, u[e].x - ps.x); }
        }
    }

    i64 best_dir = nav_dir;
    i64 best_score = std::numeric_limits<i64>::min();

    // Add precise lateral escapes from the most imminent aimed sniper.
    i64 sniper_aim = -1;
    i64 sniper_impact = 30;
    for (int e = 3; e < 6; ++e) {
        if (!u[e].alive || !u[e].visible || !sniper_aims_at(cfg, u[e], ps.x, ps.y, 17000)) continue;
        const i64 distance = dist_ll(u[e].x, u[e].y, ps.x, ps.y);
        const i64 impact = sniper_windup_impact_ticks(cfg, u[e], distance, my_rad);
        if (impact < sniper_impact) {
            sniper_impact = impact;
            sniper_aim = u[e].windup_arg0;
        }
    }

    i64 cands[19];
    int nc = 0;
    cands[nc++] = nav_dir;
    for (int k = 0; k < 16; ++k) cands[nc++] = k * 22500;
    if (sniper_aim >= 0) {
        cands[nc++] = norm_mdeg(sniper_aim + 90000);
        cands[nc++] = norm_mdeg(sniper_aim - 90000);
    }

    // Also add current position danger to check if staying still is much better
    const i64 stay_danger = eval_position_danger(cfg, ps.x, ps.y, my_rad, my_body, u, projs, -1, ignore_melee);

    for (int i = 0; i < nc; ++i) {
        const i64 d = norm_mdeg(cands[i]);
        i64 nx = ps.x + tdiv(step_dist * cos_mdeg(d), TRIG_SCALE);
        i64 ny = ps.y + tdiv(step_dist * sin_mdeg(d), TRIG_SCALE);
        i64 raw_nx = nx, raw_ny = ny;
        clamp_pos(cfg, nx, ny, my_rad, false);

        // Penalize bumping into walls/water
        const i64 actual_move = dist_ll(ps.x, ps.y, nx, ny);
        const i64 blocked_pen = (dist_ll(raw_nx, raw_ny, nx, ny) > 300) ? 25000 : 0;

        // Progress toward nav_dir
        const i64 ang_err = iabs(angle_diff_mdeg(nav_dir, d));
        i64 prog_score = 0;
        if (dist_to_goal > 2000) {
            // cos(ang_err) in [-10000, 10000]
            prog_score = tdiv(cos_mdeg(ang_err) * imin(dist_to_goal, 12000LL), 2500);
        } else {
            prog_score = -dist_ll(nx, ny, goal_x, goal_y) * 4;
        }
        // Penalize getting stuck
        if (actual_move < step_dist / 3 && dist_to_goal > 2500) prog_score -= 35000;

        // Check ally overlap crowding
        i64 crowd_pen = 0;
        for (int a = 1; a <= 2; ++a) {
            if (!u[a].alive) continue;
            i64 ad = dist_ll(nx, ny, u[a].x, u[a].y);
            i64 min_sep = my_rad + body_radius(u[a].body) + 1200;
            if (ad < min_sep) crowd_pen += (min_sep - ad) * 6;
        }

        // Time-synchronized 7-tick trajectory check for bullets & traps
        i64 traj_danger = 0;
        {
            i64 tx = ps.x, ty = ps.y;
            const i64 ux = cos_mdeg(d), uy = sin_mdeg(d);
            for (int step = 0; step < 7; ++step) {
                const i64 sim_t = 3 + step;
                tx += tdiv(eff_spd * ux, TRIG_SCALE);
                ty += tdiv(eff_spd * uy, TRIG_SCALE);
                clamp_pos(cfg, tx, ty, my_rad, false);
                for (const ProjObs& pr : projs) {
                    if (pr.team == 0 || pr.kind == 3) continue;
                    const i64 q0x = pr.x + pr.vx * sim_t, q0y = pr.y + pr.vy * sim_t;
                    const i64 q1x = q0x + pr.vx, q1y = q0y + pr.vy;
                    const i64 hr = my_rad + pr.radius + 200;
                    if (Game::seg_circle_hit(q0x, q0y, q1x, q1y, tx, ty, hr)) {
                        if (!NavGrid::segment_hits_wall(cfg, pr.x, pr.y, q1x, q1y, pr.radius)) {
                            traj_danger += (pr.kind == 1 || pr.kind == 2) ? 95000 : 32000;
                        }
                    }
                }
            }
        }
        const i64 danger = eval_position_danger(cfg, nx, ny, my_rad, my_body, u, projs, d, ignore_melee, false) + traj_danger;
        i64 zone_bonus = (dist_to_goal < 22000 && in_zone_pos(cfg, nx, ny, my_rad))
                         ? (my_body == BODY_SMALL ? 4000 : (my_body == BODY_LARGE ? 24000 : 12000)) : 0;
        i64 deflect_pen = 0;
        if (deflect_face_dir >= 0 && iabs(angle_diff_mdeg(deflect_face_dir, d)) > 60000) {
            deflect_pen = 18000;
        }
        const i64 strafe_bonus = (sniper_aim >= 0 && actual_move >= step_dist / 2)
            ? tdiv(55000 * iabs(sin_mdeg(d - sniper_aim)), TRIG_SCALE) : 0;
        const i64 total = prog_score + zone_bonus + strafe_bonus - danger - blocked_pen - crowd_pen - deflect_pen;
        if (total > best_score) {
            best_score = total;
            best_dir = d;
        }
    }

    // If very close to goal and no danger, slow down smoothly
    if (dist_to_goal < body_speed(my_body) && stay_danger < 5000) {
        out_speed_pm = iclamp(tdiv(dist_to_goal * 1000, imax(1LL, body_speed(my_body))), 200LL, 1000LL);
    }
    return best_dir;
}

}  // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);

    std::string magic;
    i64 ver = 0;
    if (!(std::cin >> magic >> ver)) return 0;

    Config cfg;
    i64 steps, hex_r, hex_h, spawn_r, zx, zy, zr, hpx, spx, item_r;
    std::cin >> steps >> hex_r >> hex_h >> spawn_r >> zx >> zy >> zr >> hpx >> spx >> item_r;
    cfg.steps = steps; cfg.hex_r = hex_r; cfg.hex_h = hex_h; cfg.spawn_r = spawn_r;
    cfg.zone_x = zx; cfg.zone_y = zy; cfg.zone_r = zr;
    cfg.hp_item_x = hpx; cfg.sp_item_x = spx; cfg.item_r = item_r;

    int team_idx = 0, slot_in_team = 0;
    i64 step_ms = 10, first_ms = 1000;
    std::cin >> team_idx >> slot_in_team >> step_ms >> first_ms;

    size_t n_walls = 0, n_waters = 0;
    std::cin >> n_walls >> n_waters;
    cfg.walls.clear();
    cfg.waters.clear();
    for (size_t i = 0; i < n_walls; ++i) {
        Rect r{};
        std::cin >> r.x0 >> r.y0 >> r.x1 >> r.y1;
        cfg.walls.push_back(r);
    }
    for (size_t i = 0; i < n_waters; ++i) {
        Rect r{};
        std::cin >> r.x0 >> r.y0 >> r.x1 >> r.y1;
        cfg.waters.push_back(r);
    }

    NavGrid nav;
    nav.build(cfg);

    // 0) Consume series history (7 lines). BP uses the current initial loadouts.
    i64 round_idx = 0, prev_my_score = -1, prev_opp_score = -1;
    std::cin >> round_idx >> prev_my_score >> prev_opp_score;
    Loadout prev_los[6]{};
    for (int i = 0; i < 6; ++i) {
        std::cin >> prev_los[i].body >> prev_los[i].main_w >> prev_los[i].sub_w
                 >> prev_los[i].move_s >> prev_los[i].def_s >> prev_los[i].ult_s;
    }

    // 1) Initial loadout
    Loadout init_lo = default_loadout_for_slot(slot_in_team);
    std::cout << init_lo.body << ' ' << init_lo.main_w << ' ' << init_lo.sub_w << ' '
              << init_lo.move_s << ' ' << init_lo.def_s << ' ' << init_lo.ult_s << std::endl;

    // 2) Read 6 initial loadouts, decide BP swap deterministically
    Loadout init_los[6]{};
    for (int i = 0; i < 6; ++i) {
        std::cin >> init_los[i].body >> init_los[i].main_w >> init_los[i].sub_w
                 >> init_los[i].move_s >> init_los[i].def_s >> init_los[i].ult_s;
    }
    Loadout init_opp[3] = {init_los[3], init_los[4], init_los[5]};
    DraftDecision bp = decide_bp_swap(init_opp);
    if (bp.new_lo == init_los[slot_in_team == 0 ? 0 : 1]) bp.swap_slot = -1;

    i64 draft_msg = (bp.swap_slot >= 0) ? (10 + bp.swap_slot) : 0;
    std::cout << draft_msg << std::endl;

    // 3) Read team draft msgs, output final desired loadout
    i64 team_msgs[3]{};
    std::cin >> team_msgs[0] >> team_msgs[1] >> team_msgs[2];
    Loadout req_lo = init_los[0];
    if (bp.swap_slot == slot_in_team) {
        req_lo = bp.new_lo;
    }
    std::cout << req_lo.body << ' ' << req_lo.main_w << ' ' << req_lo.sub_w << ' '
              << req_lo.move_s << ' ' << req_lo.def_s << ' ' << req_lo.ult_s << std::endl;

    // 4) Read final 6 effective loadouts
    Loadout los[6]{};
    for (int i = 0; i < 6; ++i) {
        std::cin >> los[i].body >> los[i].main_w >> los[i].sub_w
                 >> los[i].move_s >> los[i].def_s >> los[i].ult_s;
    }
    const Loadout my_lo = los[0];
    const i64 my_rad = body_radius(my_lo.body);

    // Persistent tracking state across ticks
    std::array<Action, 3> delay_q{};
    i64 last_executed_kind = ACT_NONE;
    SelfHidden hidden{};
    TrackedUnit tracked[6]{};
    i64 ult_target_cd_until[4][6]{}; // [ult_type][vis_slot]
    i64 prev_bless_t[3]{};
    int last_focus_enemy = -1;

    i64 t, left, my_sc, opp_sc, zone_prog, hp_tmr, sp_tmr;
    int zone_owner, hp_on, sp_on;
    size_t n_projs;

    while (std::cin >> t >> left >> my_sc >> opp_sc >> zone_owner >> zone_prog
                    >> hp_on >> hp_tmr >> sp_on >> sp_tmr >> n_projs) {
        UnitObs u[6];
        for (int i = 0; i < 6; ++i) {
            u[i].body = los[i].body;
            u[i].main_w = los[i].main_w;
            u[i].sub_w = los[i].sub_w;
            u[i].move_s = los[i].move_s;
            u[i].def_s = los[i].def_s;
            u[i].ult_s = los[i].ult_s;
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
            std::cin >> projs[i].kind >> projs[i].team >> projs[i].x >> projs[i].y
                     >> projs[i].vx >> projs[i].vy >> projs[i].radius >> projs[i].target_slot;
        }

        const UnitObs& me = u[0];

        // --- Sync hidden self timers (directly read v2.5 exact fields where available) ---
        if (!me.alive) {
            hidden = SelfHidden{};
            hidden.prev_alive = false;
        } else {
            if (me.windup_kind != 3) hidden.sniper_empowered = false;
            else if (me.windup_t == 16) hidden.sniper_empowered = hidden.double_ready_t > 1;
            if (!hidden.prev_alive) {
                hidden = SelfHidden{};
                hidden.prev_alive = true;
            } else if (t > 0) {
                if (hidden.double_ready_t > 0) --hidden.double_ready_t;
                if (hidden.deflect_delay_t > 0) --hidden.deflect_delay_t;
                if (hidden.shield_pending_t > 0) --hidden.shield_pending_t;
                if (hidden.haste_t > 0) --hidden.haste_t;
                if (hidden.phantom_t > 0) --hidden.phantom_t;
                if (hidden.growth_t > 0) --hidden.growth_t;
                if (me.deflect_t > 0) hidden.deflect_delay_t = 0;
                if (me.stun_t > 0) {
                    hidden.double_armed = false;
                    hidden.windup_empowered = false;
                }
                if (me.cd_skill == SNIPER_DOUBLE_SKILL_CD && my_lo.main_w == WEP_SNIPER) hidden.double_ready_t = 80;
                if (me.cd_def == 320 && my_lo.def_s == DEF_DEFLECT && me.deflect_t == 0) hidden.deflect_delay_t = P2_DEFLECT_DELAY;
                if (me.cd_def == 480 && my_lo.def_s == DEF_SHIELD) hidden.shield_pending_t = 12;
                if (me.cd_def == P2_GROWTH_CD && my_lo.def_s == DEF_GROWTH) hidden.growth_t = 100;
                if (me.cd_move == P2_HASTE_CD && my_lo.move_s == MOVE_HASTE) hidden.haste_t = 100;
                if (me.windup_kind == 3 && me.windup_t == 16 && hidden.double_ready_t > 0) {
                    hidden.windup_empowered = true;
                    hidden.double_ready_t = 0;
                }
                if (me.windup_kind != 3) {
                    hidden.windup_empowered = false;
                }
            }
            hidden.overload_t = me.overload_t;
            hidden.empower_blade_t = me.empower_blade_t;
            if (me.double_fire_cd == 6) {
                hidden.double_charge_k = iclamp(9 - hidden.prev_sniper_windup, 0LL, 8LL);
                hidden.double_armed = false;
            } else if (me.double_fire_cd == 0) {
                hidden.double_charge_k = 0;
                hidden.double_armed = false;
            } else if (hidden.double_fire_cd == me.double_fire_cd + 1 && last_executed_kind == ACT_PRIMARY) {
                hidden.double_armed = true;
            }
            hidden.prev_sniper_windup = me.windup_kind == 3 ? me.windup_t : 0;
            hidden.double_fire_cd = me.double_fire_cd;
            hidden.spawn_haste_t = me.spawn_haste_t;
            hidden.haste_t = me.haste_t;
            hidden.phantom_t = me.phantom_t;
            hidden.double_ready_t = me.double_ready_t;
            hidden.growth_t = me.growth_t;
        }

        hidden.trap_haste.observe(u, my_rad);
        hidden.slow.observe(me, projs, my_rad);

        // --- Update velocity & exact v2.5 ult_target_cd tracking ---
        for (int i = 0; i < 6; ++i) {
            if (u[i].alive && u[i].visible) {
                if (tracked[i].has_prev && tracked[i].last_seen_t == t - 1) {
                    i64 dvx = u[i].x - tracked[i].px;
                    i64 dvy = u[i].y - tracked[i].py;
                    if (dvx * dvx + dvy * dvy <= 2000LL * 2000LL) {
                        tracked[i].vx = (dvx * 2 + tracked[i].vx) / 3;
                        tracked[i].vy = (dvy * 2 + tracked[i].vy) / 3;
                    } else {
                        tracked[i].vx = 0;
                        tracked[i].vy = 0;
                    }
                } else {
                    tracked[i].vx = 0;
                    tracked[i].vy = 0;
                }
                if (tracked[i].has_prev && tracked[i].last_seen_t == t - 1 &&
                    dist2_ll(u[i].x, u[i].y, tracked[i].px, tracked[i].py) <= 2000LL * 2000LL) {
                    if (tracked[i].hlen < 6) {
                        tracked[i].hx[tracked[i].hlen] = u[i].x;
                        tracked[i].hy[tracked[i].hlen] = u[i].y;
                        tracked[i].hlen++;
                    } else {
                        for (int hk = 0; hk < 5; ++hk) {
                            tracked[i].hx[hk] = tracked[i].hx[hk + 1];
                            tracked[i].hy[hk] = tracked[i].hy[hk + 1];
                        }
                        tracked[i].hx[5] = u[i].x;
                        tracked[i].hy[5] = u[i].y;
                    }
                } else {
                    tracked[i].hx[0] = u[i].x;
                    tracked[i].hy[0] = u[i].y;
                    tracked[i].hlen = 1;
                }
                tracked[i].oscillating = false;
                if (tracked[i].hlen >= 5) {
                    i64 path = 0, sx = 0, sy = 0;
                    for (int hk = 0; hk < tracked[i].hlen; ++hk) {
                        sx += tracked[i].hx[hk];
                        sy += tracked[i].hy[hk];
                        if (hk > 0) path += dist_ll(tracked[i].hx[hk], tracked[i].hy[hk], tracked[i].hx[hk - 1], tracked[i].hy[hk - 1]);
                    }
                    const i64 net = dist_ll(tracked[i].hx[tracked[i].hlen - 1], tracked[i].hy[tracked[i].hlen - 1],
                                            tracked[i].hx[0], tracked[i].hy[0]);
                    if (path >= 1400 && net * 2 < path) {
                        tracked[i].oscillating = true;
                        tracked[i].cx = sx / tracked[i].hlen;
                        tracked[i].cy = sy / tracked[i].hlen;
                    }
                }
                tracked[i].px = u[i].x;
                tracked[i].py = u[i].y;
                tracked[i].last_x = u[i].x;
                tracked[i].last_y = u[i].y;
                tracked[i].last_seen_t = t;
                tracked[i].has_prev = true;

                // Use exact v2.5 ult_target_cd[0..3] (accounting for 3-tick delay queue)
                for (int c = 0; c < 4; ++c) {
                    ult_target_cd_until[c][i] = t + u[i].ult_target_cd[c];
                }
            } else {
                tracked[i].has_prev = false;
                tracked[i].hlen = 0;
                tracked[i].oscillating = false;
                tracked[i].vx = 0;
                tracked[i].vy = 0;
            }
        }
        // Account for our own queued targeted ults in delay_q so we never double-cast within 3 ticks
        for (int k = 0; k < 3; ++k) {
            if (delay_q[k].kind == ACT_ULT && (my_lo.ult_s == ULT_DEATH || my_lo.ult_s == ULT_PHANTOM || my_lo.ult_s == ULT_BLESS)) {
                int tg = int(delay_q[k].arg0);
                if (tg >= 0 && tg < 6) ult_target_cd_until[my_lo.ult_s][tg] = imax(ult_target_cd_until[my_lo.ult_s][tg], t + 404);
            }
        }

        // Dead: output idle
        if (!me.alive) {
            Action out{};
            last_executed_kind = delay_q[0].kind;
            delay_q[0] = delay_q[1]; delay_q[1] = delay_q[2]; delay_q[2] = out;
            std::cout << "0 0 0 0 0\n" << std::flush;
            continue;
        }

        // Predict our exact state at t+3 (when our action will execute!)
        PredSelf ps = predict_self_at_t3(cfg, my_lo, me, hidden, delay_q, u);

        // Read teammate MSG flags
        int mate_focus_cnt[6]{};
        bool mate_going_hp = false, mate_going_sp = false;
        bool mate_sos[3]{};
        for (int a = 1; a <= 2; ++a) {
            if (!u[a].alive) continue;
            i64 m = u[a].msg;
            int mf = int(m & 3);
            if (mf >= 1 && mf <= 3) mate_focus_cnt[mf + 2]++;
            int mc = int((m >> 2) & 3);
            if (mc == 1) mate_going_hp = true;
            if (mc == 2) mate_going_sp = true;
            if (m & 16) mate_sos[a] = true;
        }

        // --- Identify threats & incoming Death Sentences ---
        int death_missile_idx = -1;
        int death_missile_target = -1;
        i64 death_missile_dist = 1000000000LL;
        for (size_t i = 0; i < projs.size(); ++i) {
            if (projs[i].team == 1 && projs[i].kind == 3 && projs[i].target_slot >= 0 && projs[i].target_slot <= 2) {
                int tg = projs[i].target_slot;
                i64 d = dist_ll(projs[i].x, projs[i].y, u[tg].x, u[tg].y);
                if (d < death_missile_dist) {
                    death_missile_dist = d;
                    death_missile_idx = int(i);
                    death_missile_target = tg;
                }
            }
        }
        // Also detect enemy winding up Death Sentence
        int death_windup_caster = -1;
        int death_windup_target = -1;
        for (int e = 3; e < 6; ++e) {
            if (u[e].alive && u[e].visible && u[e].windup_t > 0 && u[e].windup_kind == 7) {
                int tg = int(u[e].windup_arg0);
                if (tg >= 0 && tg <= 2) {
                    death_windup_caster = e;
                    death_windup_target = tg;
                }
            }
        }

        // Pick a reachable focus target before applying the softer coordination votes.
        const bool contest = in_zone_pos(cfg, ps.x, ps.y, my_rad) ||
            std::any_of(u, u + 3, [&](const UnitObs& ally) {
                return ally.alive && in_zone_pos(cfg, ally.x, ally.y, body_radius(ally.body));
            });
        const int focus_weapon = my_lo.main_w == WEP_STAFF ? my_lo.sub_w : my_lo.main_w;
        int best_e = -1;
        i64 best_e_score = std::numeric_limits<i64>::min();
        for (int e = 3; e < 6; ++e) {
            const UnitObs& target = u[e];
            if (!sparring::visible_enemy(target)) continue;
            const i64 d = dist_ll(ps.x, ps.y, target.x, target.y);
            i64 aim = 0, flight = 0;
            const bool sniper = focus_weapon == WEP_SNIPER;
            const i64 shot_radius = sniper ? cfg.rad_sniper : cfg.rad_energy;
            i64 chance = 0;
            if (focus_weapon == WEP_BLADE) {
                if (d <= my_rad + 6200 + body_radius(target.body) &&
                    !NavGrid::segment_hits_wall(cfg, ps.x, ps.y, target.x, target.y, 0)) {
                    chance = sparring::hit_chance(target, focus_weapon, 4, 0, 0);
                }
            } else if (compute_lead_aim(cfg, u, ps.x, ps.y, my_rad, target, tracked[e], sniper ? 5000 : 2000,
                                        shot_radius, sniper ? 80000 : 50000, 0, aim, flight)) {
                chance = sparring::hit_chance(target, focus_weapon, flight, sniper ? 8 : 0, shot_radius);
                if (will_hit_enemy_deflect(target, aim, 3 + flight)) chance /= 4;
            }
            i64 score = sparring::attack_value(cfg, target, focus_weapon, d, chance,
                                                mate_focus_cnt[e] + (e == last_focus_enemy), contest, false);
            if (chance == 0 && in_zone_pos(cfg, target.x, target.y, body_radius(target.body))) score += 9000;
            if (target.invuln_t > 6 || in_enemy_spawn_pos(cfg, target.x, target.y)) score -= 25000;
            if (score > best_e_score) {
                best_e_score = score;
                best_e = e;
            }
        }
        last_focus_enemy = best_e;

        // Helper: find best enemy in range for a specific weapon
        auto pick_best_weapon_target = [&](int wep, i64 extra_windup, i64& out_dir, i64& out_ft,
                                           bool ignore_deflect = false, i64 sniper_k = 8,
                                           i64 sniper_margin = 0, i64 turn_limit = 180000) -> int {
            int chosen = -1;
            i64 best_val = std::numeric_limits<i64>::min();
            for (int e = 3; e < 6; ++e) {
                if (!u[e].alive || !u[e].visible) continue;
                if (u[e].invuln_t > 4) continue;
                i64 dir = 0, ft = 0;
                if (wep == WEP_BLADE) {
                    const i64 erad = body_radius(u[e].body);
                    // Predict enemy position at impact (t+3 + 4 windup = t+7)
                    i64 ex = tracked[e].oscillating ? (tracked[e].cx * 2 + u[e].x) / 3 : (u[e].x + tracked[e].vx * 5);
                    i64 ey = tracked[e].oscillating ? (tracked[e].cy * 2 + u[e].y) / 3 : (u[e].y + tracked[e].vy * 5);
                    clamp_pos(cfg, ex, ey, erad, false);
                    const i64 d_now = dist_ll(ps.x, ps.y, u[e].x, u[e].y);
                    const i64 d_pred = dist_ll(ps.x, ps.y, ex, ey);
                    const i64 reach = my_rad + 6000 + erad - 250;
                    if (d_pred > reach && d_now > reach) continue;
                    dir = (d_pred <= reach) ? atan2_mdeg(ey - ps.y, ex - ps.x) : atan2_mdeg(u[e].y - ps.y, u[e].x - ps.x);
                    ft = 4;
                    // Don't swing blindly into enemy Deflect unless another target isn't deflecting or they're low
                    if (will_hit_enemy_deflect(u[e], dir, 7) && u[e].hp > 1500) continue;
                } else if (wep == WEP_ENERGY) {
                    if (!compute_lead_aim(cfg, u, ps.x, ps.y, my_rad, u[e], tracked[e], 2000, cfg.rad_energy, 50000, 0, dir, ft)) continue;
                    if (will_hit_enemy_deflect(u[e], dir, 3 + ft)) continue;
                } else if (wep == WEP_SNIPER) {
                    if (!compute_lead_aim(cfg, u, ps.x, ps.y, my_rad, u[e], tracked[e],
                                          3000 + 250 * sniper_k, cfg.rad_sniper,
                                          48000 + 4000 * sniper_k - sniper_margin,
                                          imin(extra_windup, 5LL), dir, ft, sniper_margin > 0, extra_windup)) continue;
                    if (iabs(angle_diff_mdeg(ps.dir, dir)) > turn_limit) continue;
                    if (!ignore_deflect && will_hit_enemy_deflect(u[e], dir, 3 + extra_windup + ft)) continue;
                } else {
                    continue;
                }
                const i64 range = dist_ll(ps.x, ps.y, u[e].x, u[e].y);
                const i64 shot_radius = wep == WEP_SNIPER ? cfg.rad_sniper : wep == WEP_ENERGY ? cfg.rad_energy : 0;
                const i64 chance = sparring::hit_chance(u[e], wep, ft, extra_windup, shot_radius);
                const bool backstab = u[e].shield <= 0 && iabs(angle_diff_mdeg(u[e].dir, dir)) <= 60000;
                i64 damage = 0;
                if (wep == WEP_SNIPER) damage = sparring::sniper_damage(sniper_k);
                if (wep == WEP_ENERGY && ((my_lo.main_w == WEP_ENERGY && ps.overload_t > 0) ||
                    sparring::allied_laser_upgrades(u, ps.x, ps.y, my_rad, dir,
                        imax(0, range - my_rad - body_radius(u[e].body) - cfg.rad_energy), cfg.rad_energy))) {
                    damage = OVERLOADED_ENERGY_DAMAGE;
                }
                const i64 val = sparring::attack_value(cfg, u[e], wep, range, chance,
                                                      mate_focus_cnt[e] + (e == best_e), contest, backstab, damage);
                if (val > best_val) {
                    best_val = val;
                    chosen = e;
                    out_dir = dir;
                    out_ft = ft;
                }
            }
            return chosen;
        };

        // =====================================================================
        // DECISION PIPELINE (Priority ordered)
        // =====================================================================
        Action chosen{};
        bool decided = false;
        bool canceling_sniper = false;
        int my_item_claim = 0; // 1=HP, 2=SP, 3=zone
        bool my_sos = (me.hp < me.max_hp * 40 / 100) || (death_missile_target == 0) || (death_windup_target == 0);
        bool my_ulting = false;

        // Compute item and Death Sentence goals before selecting a movement skill.
        i64 goal_x = cfg.zone_x, goal_y = cfg.zone_y;
        // High-Priority Macro 1: BODYBLOCK enemy Death Sentence for vulnerable ally!
        bool intercepting_death = false;
        if (death_missile_idx >= 0 && death_missile_target != 0 && death_missile_target >= 1) {
            const UnitObs& ally = u[death_missile_target];
            const ProjObs& dm = projs[size_t(death_missile_idx)];
            if (ally.alive && ally.hp + ally.shield <= 13500 && ally.invuln_t == 0 && ally.bless_t == 0 &&
                me.hp + me.shield > 5500 && (my_lo.body == BODY_LARGE || (my_lo.body == BODY_MEDIUM && ally.body == BODY_SMALL))) {
                // Intercept point: midpoint between missile and ally (closer to ally)
                i64 ix = (dm.x + ally.x * 2) / 3;
                i64 iy = (dm.y + ally.y * 2) / 3;
                if (dist_ll(ps.x, ps.y, ix, iy) < dist_ll(dm.x, dm.y, ally.x, ally.y) + 12000) {
                    goal_x = ix;
                    goal_y = iy;
                    intercepting_death = true;
                }
            }
        }

        // High-Priority Macro 2: If WE are targeted by Death Sentence & would die, run behind Tank or into Spawn/HP item!
        bool fleeing_death = false;
        if (!intercepting_death && (death_missile_target == 0 || death_windup_target == 0) &&
            me.hp + me.shield <= 13500 && me.invuln_t == 0 && me.bless_t == 0) {
            // Find healthy ally to put between us and the missile/caster
            i64 threat_x = (death_missile_idx >= 0) ? projs[size_t(death_missile_idx)].x
                                                    : u[death_windup_caster].x;
            i64 threat_y = (death_missile_idx >= 0) ? projs[size_t(death_missile_idx)].y
                                                    : u[death_windup_caster].y;
            int best_tank = -1;
            i64 best_td = 1000000000LL;
            for (int a = 1; a <= 2; ++a) {
                if (!u[a].alive || u[a].hp + u[a].shield < 5500) continue;
                i64 d = dist_ll(ps.x, ps.y, u[a].x, u[a].y);
                if (d < best_td) { best_td = d; best_tank = a; }
            }
            if (best_tank >= 0 && best_td < 45000) {
                // Stand just behind the tank relative to threat!
                i64 ang = atan2_mdeg(u[best_tank].y - threat_y, u[best_tank].x - threat_x);
                goal_x = u[best_tank].x + tdiv(4500 * cos_mdeg(ang), TRIG_SCALE);
                goal_y = u[best_tank].y + tdiv(4500 * sin_mdeg(ang), TRIG_SCALE);
                clamp_pos(cfg, goal_x, goal_y, my_rad, false);
                fleeing_death = true;
            } else if (hp_on && dist_ll(ps.x, ps.y, cfg.hp_item_x, cfg.hp_item_y) < 35000) {
                goal_x = cfg.hp_item_x; goal_y = cfg.hp_item_y;
                fleeing_death = true;
            } else if (dist_ll(ps.x, ps.y, 0, -cfg.hex_h) < 42000) {
                // Run into own spawn (50% dmg reduction!)
                goal_x = 0; goal_y = -cfg.hex_h + 6000;
                fleeing_death = true;
            }
        }

        // Item Control: SP Item (+54000, 0) & HP Item (-54000, 0)
        bool going_item = false;
        const bool close_contest = in_zone_pos(cfg, ps.x, ps.y, my_rad) &&
            std::any_of(u + 3, u + 6, [&](const UnitObs& enemy) {
                return sparring::visible_enemy(enemy) && in_zone_pos(cfg, enemy.x, enemy.y, body_radius(enemy.body));
            });
        const bool healing_frontline = my_lo.main_w == WEP_STAFF &&
            std::any_of(u + 1, u + 3, [&](const UnitObs& ally) {
                return ally.alive && ally.main_w == WEP_BLADE && ally.hp * 5 <= ally.max_hp * 4 &&
                       dist_ll(ally.x, ally.y, cfg.zone_x, cfg.zone_y) < cfg.zone_r + 10000 &&
                       dist_ll(ps.x, ps.y, ally.x, ally.y) < 40000;
            });
        if (!intercepting_death && !fleeing_death && !close_contest && !healing_frontline) {
            i64 my_spd = body_speed(my_lo.body);
            // SP Item: super valuable (+50 team SP + 80t Unstoppable!). Dedicated to Small (slot 2), or closest if slot 2 dead/far
            i64 d_sp = dist_ll(ps.x, ps.y, cfg.sp_item_x, cfg.sp_item_y);
            i64 sp_detour = (sparring::water_on_path(cfg, ps.x, ps.y, cfg.sp_item_x, cfg.sp_item_y, my_rad) && !(my_lo.move_s == MOVE_DASH && ps.cd_move <= 35)) ? 14000 : 0;
            i64 sp_eta = (d_sp + sp_detour) / imax(1LL, my_spd);
            bool sp_soon = (sp_on == 1) || (sp_tmr <= sp_eta + 36);
            bool enemy_already_on_sp = false;
            for (int e = 3; e < 6; ++e) {
                if (u[e].alive && u[e].visible) {
                    i64 ed = dist_ll(u[e].x, u[e].y, cfg.sp_item_x, cfg.sp_item_y);
                    if (ed / imax(1LL, body_speed(u[e].body)) + 15 < sp_eta && sp_on == 1) {
                        enemy_already_on_sp = true;
                    }
                }
            }
            bool i_am_sp_runner = (slot_in_team == 2) ||
                                  (!mate_going_sp && my_lo.body == BODY_SMALL && d_sp < 36000) ||
                                  (!mate_going_sp && d_sp < 32000 && (!u[2].alive || dist_ll(u[2].x, u[2].y, cfg.sp_item_x, cfg.sp_item_y) > d_sp + 15000));
            if (sp_soon && !enemy_already_on_sp && i_am_sp_runner && !mate_going_sp) {
                goal_x = cfg.sp_item_x;
                goal_y = cfg.sp_item_y;
                going_item = true;
                my_item_claim = 2;
            }

            // HP Item (-54000, 0): huge full heal + 40t invuln + 30% team heal!
            // Always contest/deny HP item! Small support grabs BOTH SP (300/900/1500..) & HP (600/1200/1800..)!
            if (!going_item) {
                i64 d_hp = dist_ll(ps.x, ps.y, cfg.hp_item_x, cfg.hp_item_y);
                i64 hp_eta = d_hp / imax(1LL, my_spd);
                bool hp_soon = (hp_on == 1) || (hp_tmr <= hp_eta + 12);
                bool enemy_already_on_hp = false;
                for (int e = 3; e < 6; ++e) {
                    if (u[e].alive && u[e].visible) {
                        i64 ed = dist_ll(u[e].x, u[e].y, cfg.hp_item_x, cfg.hp_item_y);
                        if (ed / imax(1LL, body_speed(u[e].body)) + 15 < hp_eta && hp_on == 1) {
                            enemy_already_on_hp = true;
                        }
                    }
                }
                i64 team_missing = 0;
                for (int a = 0; a < 3; ++a) if (u[a].alive) team_missing += (u[a].max_hp - u[a].hp);
                bool i_am_hp_runner = (!mate_going_hp) &&
                                      (my_lo.body == BODY_SMALL ||
                                       (me.hp < me.max_hp * 65 / 100 && d_hp < 48000) ||
                                       (team_missing >= 4000 && d_hp < 36000));
                if (hp_soon && !enemy_already_on_hp && i_am_hp_runner) {
                    goal_x = cfg.hp_item_x;
                    goal_y = cfg.hp_item_y;
                    going_item = true;
                    my_item_claim = 1;
                }
            }
        }

        // Start the 12-tick shield deployment as soon as a Phantom lock is visible.
        int phantom_shield_target = -1;
        if (my_lo.def_s == DEF_SHIELD && ps.cd_def == 0) {
            for (int e = 3; e < 6; ++e) {
                const UnitObs& enemy = u[e];
                if (!enemy.alive || !enemy.visible || enemy.windup_kind != 8 || enemy.windup_t <= 0) continue;
                const int a = int(enemy.windup_arg0);
                if (a < 0 || a >= 3 || !u[a].alive || u[a].stealth_t > enemy.windup_t ||
                    u[a].invuln_t > enemy.windup_t + 4) continue;
                if (u[a].shield > 0 && u[a].shield_t > enemy.windup_t + 4) continue;
                if (a == 0 && my_lo.move_s == MOVE_STEALTH && ps.cd_move == 0 && enemy.windup_t >= 4) continue;
                if (a != 0 && dist_ll(ps.x, ps.y, u[a].x, u[a].y) > 16000) continue;
                if (phantom_shield_target < 0 || u[a].hp < u[phantom_shield_target].hp) {
                    phantom_shield_target = a;
                }
            }
        }

        const bool charging_sniper = ps.windup_t > 0 && (ps.windup_kind == 3 || ps.windup_kind == 4);
        bool sniper_threat = false;
        if (charging_sniper || ps.double_fire_cd > 0) {
            sniper_threat = death_missile_target == 0 && death_missile_dist < 22000;
            for (int i = 3; i < 6 && !sniper_threat; ++i) {
                if (!u[i].alive || !u[i].visible) continue;
                if (me.unstop_t == 0 && u[i].windup_kind == 5 && u[i].windup_t >= 4 &&
                    dist_ll(ps.x, ps.y, u[i].windup_arg0, u[i].windup_arg1) <= 3200 + my_rad + 300) {
                    sniper_threat = true;
                }
                if (i < 3) continue;
                const i64 erad = body_radius(u[i].body);
                if ((u[i].laser_t > 3 &&
                     in_laser_beam_geom(u[i].x, u[i].y, erad, u[i].dir, ps.x, ps.y, my_rad, 500)) ||
                    (u[i].windup_kind == 6 && u[i].windup_t > 0 && u[i].windup_t <= 7 &&
                     in_laser_beam_geom(u[i].x, u[i].y, erad, u[i].windup_arg0, ps.x, ps.y, my_rad, 600)) ||
                    (u[i].windup_kind == 8 && u[i].windup_arg0 == 0 &&
                     u[i].windup_t >= 4 && u[i].windup_t <= 10) ||
                    (u[i].main_w == WEP_BLADE && u[i].stun_t == 0 &&
                     dist_ll(ps.x, ps.y, u[i].x, u[i].y) < my_rad + erad + 7200 &&
                     (ps.windup_t >= 11 || (me.hp * 100 < me.max_hp * 65 && ps.cd_def == 0)))) {
                    sniper_threat = true;
                }
            }
        }

        // -----------------------------------------------------------------
        // 0. Mandatory Continuation States at t+3 (Windup aim tracking / Laser sweep / Double shot)
        // -----------------------------------------------------------------
        const bool can_escape_laser = ps.stun_t == 0 && ps.recovery_t == 0 && ps.dash_t == 0 &&
                                      ps.laser_t == 0 && (ps.windup_t == 0 || charging_sniper);
        if (can_escape_laser && me.invuln_t <= 5) {
            i64 walk = body_speed(my_lo.body) *
                (100 + 50 * ((ps.haste_t > 0) + (ps.spawn_haste_t > 0) + (ps.phantom_t > 0))) / 100;
            if (ps.slow_t > 0) walk = walk * 7 / 10;
            if (ps.deflect_t > 0) walk /= 2;
            chosen = sparring::laser_escape(cfg, u, ps.x, ps.y, my_rad, walk,
                                            my_lo.move_s == MOVE_DASH && ps.cd_move == 0);
            decided = chosen.kind != ACT_NONE;
        }
        // Escape takes priority over releasing a cancellable sniper charge.
        if (!decided && ps.laser_t > 0) {
            // Sweep Laser toward best enemy closest to current laser_dir
            int ltg = -1;
            i64 best_ld = 1000000000LL;
            for (int e = 3; e < 6; ++e) {
                if (!u[e].alive || !u[e].visible) continue;
                i64 ang = atan2_mdeg(u[e].y - ps.y, u[e].x - ps.x);
                i64 ad = iabs(angle_diff_mdeg(ps.laser_dir, ang));
                if (ad < best_ld) { best_ld = ad; ltg = e; }
            }
            chosen.kind = ACT_ULT;
            chosen.arg0 = (ltg >= 0) ? atan2_mdeg(u[ltg].y - ps.y, u[ltg].x - ps.x) : ps.laser_dir;
            decided = true;
        } else if (!decided && ps.windup_t > 0) {
            // Track target during Blade or Sniper windup (v3.0 Sniper windup is cancellable with up to 20% CD refund)
            if (ps.windup_kind == 1 || ps.windup_kind == 2) {
                i64 dir = ps.dir, ft = 0;
                int tg = pick_best_weapon_target(WEP_BLADE, 0, dir, ft);
                if (tg < 0 && best_e >= 0) dir = atan2_mdeg(u[best_e].y - ps.y, u[best_e].x - ps.x);
                chosen.kind = (ps.windup_kind == 1) ? ACT_PRIMARY : ACT_SECONDARY;
                chosen.arg0 = dir;
                const int target = tg >= 0 ? tg : best_e;
                if (target >= 0) {
                    chosen.arg1 = sparring::blade_advance(cfg, ps.x, ps.y, ps.dir, dir, my_lo.body, u[target], 1000);
                }
                decided = true;
            } else if (charging_sniper) {
                i64 dir = ps.dir, ft = 0;
                int tg = pick_best_weapon_target(WEP_SNIPER, ps.windup_t - 1, dir, ft, false, 8, 0,
                                                 imin(180000LL, sparring::SNIPER_TURN * ps.windup_t));
                if (tg < 0 && ps.windup_t > 1) tg = pick_best_weapon_target(WEP_SNIPER, 0, dir, ft, true);

                const i64 c_exec = 17 - ps.windup_t;
                const bool main_double = ps.windup_kind == 3 && ps.windup_empowered;
                const bool threat_cancel = sniper_threat;
                i64 early_dir = dir;
                i64 best_early_score = std::numeric_limits<i64>::min();
                if (c_exec >= 8 && c_exec <= 15) {
                    const i64 k = c_exec - 8;
                    const i64 double_range = 48000 + 4000 * imin(8LL, k + 2) - 3500;
                    for (int e = 3; e < 6; ++e) {
                        const UnitObs& enemy = u[e];
                        if (!enemy.alive || !enemy.visible) continue;
                        i64 aim = 0, flight = 0;
                        if (!compute_lead_aim(cfg, u, ps.x, ps.y, my_rad, enemy, tracked[e],
                                              3000 + 250 * k, cfg.rad_sniper, 48000 + 4000 * k - 2500,
                                              0, aim, flight, true)) continue;
                        if (iabs(angle_diff_mdeg(ps.dir, aim)) > sparring::SNIPER_TURN ||
                            enemy.invuln_t > 3 + flight ||
                            will_hit_enemy_deflect(enemy, aim, 3 + flight)) continue;

                        const i64 distance = dist_ll(ps.x, ps.y, enemy.x, enemy.y);
                        const i64 ehp = enemy.hp + enemy.shield;
                        i64 eff_dmg = sparring::sniper_damage(k);
                        if (in_enemy_spawn_pos(cfg, enemy.x, enemy.y)) eff_dmg /= 2;
                        if (enemy.shield == 0 && iabs(angle_diff_mdeg(enemy.dir, aim)) <= 60000) {
                            eff_dmg = eff_dmg * 3 / 2;
                        }
                        const bool lethal_now = ehp <= eff_dmg && enemy.bless_t <= 3 + flight;
                        const bool double_lethal = main_double && distance <= double_range &&
                            (ehp <= eff_dmg + sparring::sniper_damage(imin(8, k + 2)));
                        const i64 approach = tracked[e].vx * (ps.x - enemy.x) +
                                             tracked[e].vy * (ps.y - enemy.y);
                        const bool close_snap = enemy.main_w == WEP_BLADE && distance <= 16000 && approach >= 0;
                        const bool stun_ending = enemy.stun_t >= 1 && enemy.stun_t <= 5;
                        const bool dodge_deflect = enemy.def_s == DEF_DEFLECT && c_exec >= 12 + (t / 9) % 3;
                        if (!lethal_now && !double_lethal && !close_snap && !stun_ending &&
                            !dodge_deflect && !threat_cancel) continue;
                        const i64 score = (lethal_now ? 90000 : 0) + (double_lethal ? 35000 : 0) +
                                          (close_snap ? 12000 : 0) + enemy.bounty * 3000 -
                                          distance - imin(ehp, 16000LL);
                        if (score > best_early_score) {
                            best_early_score = score;
                            early_dir = aim;
                        }
                    }
                }
                if (best_early_score != std::numeric_limits<i64>::min()) {
                    chosen.kind = (ps.windup_kind == 3) ? ACT_PRIMARY : ACT_SECONDARY;
                    chosen.arg0 = early_dir;
                    chosen.arg1 = 1;
                    decided = true;
                } else if (sniper_threat || phantom_shield_target >= 0 || tg < 0) {
                    canceling_sniper = true;
                } else {
                    chosen.kind = (ps.windup_kind == 3) ? ACT_PRIMARY : ACT_SECONDARY;
                    chosen.arg0 = dir;
                    decided = true;
                }
            } else {
                // Other windup (Laser/Death/Phantom/Trap): cannot act at t+3
                chosen.kind = ACT_NONE;
                decided = true;
            }
        } else if (!decided && ps.double_fire_cd > 0 && my_lo.main_w == WEP_SNIPER &&
                   !ps.in_stun_t3 && ps.dash_t == 0) {
            i64 dir = ps.dir, ft = 0;
            const i64 dcd = ps.double_fire_cd;
            // The engine decrements dcd on execution: dcd 3/2/1 means rem 2/1/0.
            const bool emergency = sniper_threat || phantom_shield_target >= 0;
            const i64 final_k = imin(8LL, ps.double_charge_k + 2);
            const bool track_final = !emergency &&
                pick_best_weapon_target(WEP_SNIPER, dcd - 1, dir, ft, true,
                                        final_k, 2000, imin(180000LL, sparring::SNIPER_TURN * dcd)) >= 0;
            bool fire_early = false;
            if (dcd == 3 || dcd == 2) {
                const i64 early_k = imin(8LL, ps.double_charge_k + 3 - dcd);
                i64 early_dir = ps.dir, early_ft = 0;
                const int target = pick_best_weapon_target(WEP_SNIPER, 0, early_dir, early_ft, true,
                                                           early_k, 2000, sparring::SNIPER_TURN);
                if (target >= 0) {
                    const UnitObs& enemy = u[target];
                    i64 damage = sparring::sniper_damage(early_k);
                    if (in_enemy_spawn_pos(cfg, enemy.x, enemy.y)) damage /= 2;
                    if (will_hit_enemy_deflect(enemy, early_dir, INPUT_DELAY + early_ft)) damage = damage * 4 / 5;
                    if (enemy.shield == 0 && iabs(angle_diff_mdeg(enemy.dir, early_dir)) <= 60000) damage = damage * 3 / 2;
                    const bool lethal = enemy.hp + enemy.shield <= damage && enemy.bless_t <= INPUT_DELAY + early_ft;
                    fire_early = lethal || !track_final || early_k == final_k;
                    if (fire_early) dir = early_dir;
                }
            }
            if (fire_early || track_final) {
                chosen.kind = ACT_PRIMARY;
                chosen.arg0 = dir;
                chosen.arg1 = fire_early ? 1 : 0;
                decided = true;
            } else if (ps.in_rec_t3) {
                chosen.kind = ACT_NONE;
                decided = true;
            } else {
                canceling_sniper = true;
            }
        } else if (ps.dash_t > 0 || ps.in_stun_t3 || ps.in_rec_t3) {
            chosen.kind = ACT_NONE;
            decided = true;
        }

        // -----------------------------------------------------------------
        // 1. Reactive Survival & Deflect / Shield / Blessing / Stealth / Dash
        // -----------------------------------------------------------------
        if (!decided && sparring::preserve_stealth(ps.stealth_t, u, ps.x, ps.y)) {
            i64 escape_x = goal_x, escape_y = goal_y;
            if (best_e >= 0 && dist_ll(ps.x, ps.y, u[best_e].x, u[best_e].y) < 17000) {
                escape_x = 2 * ps.x - u[best_e].x;
                escape_y = 2 * ps.y - u[best_e].y;
            }
            chosen.kind = ACT_MOVE;
            chosen.arg1 = 1000;
            chosen.arg0 = choose_best_move_dir(cfg, nav, ps, my_rad, my_lo.body, u, projs,
                                              escape_x, escape_y, false, chosen.arg1);
            decided = true;
        }
        if (!decided && phantom_shield_target >= 0) {
            chosen.kind = ACT_DEF_SKILL;
            chosen.arg0 = phantom_shield_target;
            decided = true;
        }
        if (!decided) {
            // 1a. ULT_BLESS (Instant, 0 windup! Check for emergency save OR teamfight value; prevent double-bless overlap!)
            if (my_lo.ult_s == ULT_BLESS && ps.sp >= cfg.sp_max) {
                bool ally_blessing_now = false;
                for (int a = 1; a <= 2; ++a) {
                    if (u[a].alive && u[a].ult_s == ULT_BLESS && ((u[a].msg & 32) != 0)) {
                        ally_blessing_now = true;
                    }
                }
                bool higher_priority_bless_ready = false;
                for (int a = 1; a <= 2; ++a) {
                    if (u[a].alive && u[a].ult_s == ULT_BLESS && u[a].sp >= cfg.sp_max &&
                        (u[a].body == BODY_SMALL && my_lo.body != BODY_SMALL)) {
                        higher_priority_bless_ready = true;
                    }
                }
                int save_ally = -1;
                i64 save_prio = 0;
                int alive_allies = 0;
                i64 total_heal = 0;
                for (int a = 0; a < 3; ++a) {
                    if (!u[a].alive) continue;
                    alive_allies++;
                    const i64 heal = u[a].max_hp * 3 / 10;
                    total_heal += imin(u[a].max_hp - u[a].hp, u[a].grievous_t > 3 ? heal * 3 / 5 : heal);
                    if (t + 4 < ult_target_cd_until[ULT_BLESS][a]) continue;
                    if (dist_ll(ps.x, ps.y, u[a].x, u[a].y) > BLESS_TARGET_RANGE - 1000) continue;

                    i64 prio = 0;
                    if (death_missile_target == a && death_missile_dist <= 26000 &&
                        u[a].hp + u[a].shield <= 13500 && u[a].invuln_t == 0 && u[a].bless_t == 0) {
                        prio += 100000 + u[a].bounty * 4000;
                    }
                    if (!in_own_spawn_pos(cfg, u[a].x, u[a].y) && u[a].invuln_t == 0 && u[a].bless_t == 0) {
                        i64 crit_thresh = (u[a].body == BODY_SMALL) ? 3800 : ((u[a].body == BODY_MEDIUM) ? 5000 : 6800);
                        if (u[a].hp <= crit_thresh) {
                            bool threatened = (u[a].stun_t > 0);
                            for (int e = 3; e < 6; ++e) {
                                if (u[e].alive && u[e].visible && dist_ll(u[a].x, u[a].y, u[e].x, u[e].y) < 55000) threatened = true;
                            }
                            if (threatened) prio += 65000 + (crit_thresh - u[a].hp) * 5 + u[a].bounty * 3500;
                        }
                    }
                    for (int e = 3; e < 6; ++e) {
                        if (u[e].alive && u[e].visible && u[e].windup_kind == 8 &&
                            u[e].windup_arg0 == a && u[e].windup_t > 3 && u[a].unstop_t <= u[e].windup_t) {
                            prio += 85000;
                            break;
                        }
                    }
                    if (u[a].stun_t >= 12 && u[a].hp < u[a].max_hp * 80 / 100) {
                        prio += 50000 + u[a].bounty * 2000;
                    }
                    if (prio > save_prio) {
                        save_prio = prio;
                        save_ally = a;
                    }
                }
                if (save_ally < 0 && !higher_priority_bless_ready && alive_allies >= 2 && total_heal >= 7500) {
                    int best_a = -1;
                    i64 best_a_sc = -1;
                    for (int a = 0; a < 3; ++a) {
                        if (!u[a].alive || t + 4 < ult_target_cd_until[ULT_BLESS][a]) continue;
                        if (dist_ll(ps.x, ps.y, u[a].x, u[a].y) > BLESS_TARGET_RANGE - 1000) continue;
                        i64 sc = (u[a].max_hp - u[a].hp) + u[a].bounty * 1500 + (u[a].main_w == WEP_BLADE ? 4000 : 0);
                        if (sc > best_a_sc) { best_a_sc = sc; best_a = a; }
                    }
                    if (best_a >= 0) save_ally = best_a;
                }
                if (save_ally >= 0 && (!ally_blessing_now || save_prio >= 95000)) {
                    chosen.kind = ACT_ULT;
                    chosen.arg0 = save_ally;
                    my_ulting = true;
                    decided = true;
                }
            }
        }

        // 1b. Reactive DEF_DEFLECT (1t delay + 3t input, lasts 12t)
        if (!decided && my_lo.def_s == DEF_DEFLECT && ps.cd_def == 0 && ps.deflect_t == 0 && ps.deflect_delay_t == 0) {
            i64 threat_dir = -1;
            i64 threat_prio = 0;

            // Check incoming Sniper / Energy bullets at the start and end of the Deflect window.
            for (const ProjObs& pr : projs) {
                if (pr.team == 0 || pr.kind == 3 || pr.kind == 2) continue; // kind 2 pierces, kind 3 ignores deflect
                i64 spd = isqrt(pr.vx * pr.vx + pr.vy * pr.vy);
                if (spd <= 0) continue;
                i64 px0 = pr.x + pr.vx * 4, py0 = pr.y + pr.vy * 4;
                i64 px1 = pr.x + pr.vx * 16, py1 = pr.y + pr.vy * 16;
                if (Game::seg_circle_hit(px0, py0, px1, py1, ps.x, ps.y, my_rad + pr.radius + 400)) {
                    i64 p = (pr.kind == 1) ? 110000 : (me.hp < me.max_hp * 55 / 100 ? 35000 : 0);
                    if (p > threat_prio) {
                        threat_prio = p;
                        threat_dir = atan2_mdeg(-pr.vy, -pr.vx);
                    }
                }
            }
            // Phantom ignores Deflect. React to Laser, Sniper, Blade, and Trap.
            for (int e = 3; e < 6; ++e) {
                if (!u[e].alive || !u[e].visible) continue;
                i64 erad = body_radius(u[e].body);
                i64 d = dist_ll(ps.x, ps.y, u[e].x, u[e].y);
                // Enemy Laser hitting us
                if ((u[e].laser_t > 3 && in_laser_beam_geom(u[e].x, u[e].y, erad, u[e].dir, ps.x, ps.y, my_rad, 600)) ||
                    (u[e].windup_kind == 6 && u[e].windup_t > 0 && u[e].windup_t <= 7 &&
                     in_laser_beam_geom(u[e].x, u[e].y, erad, u[e].windup_arg0, ps.x, ps.y, my_rad, 900))) {
                    if (95000 > threat_prio) {
                        threat_prio = 95000;
                        threat_dir = atan2_mdeg(u[e].y - ps.y, u[e].x - ps.x);
                    }
                }
                // Deflect activates in 4 ticks; line up with the projected impact window.
                if (sniper_aims_at(cfg, u[e], ps.x, ps.y, 17000)) {
                    const i64 min_charge = (d <= 28000) ? 8 : 13;
                    const i64 impact = sniper_windup_impact_ticks(cfg, u[e], d, my_rad, min_charge);
                    if (impact >= INPUT_DELAY + P2_DEFLECT_DELAY && impact <= INPUT_DELAY + P2_DEFLECT_DELAY + 11 && threat_prio < 100000) {
                        threat_prio = 100000;
                        threat_dir = atan2_mdeg(u[e].y - ps.y, u[e].x - ps.x);
                    }
                }
                // Enemy Blade in melee range (especially Empowered or duel!)
                if ((u[e].windup_kind == 1 || u[e].windup_kind == 2) && d < my_rad + erad + 6800) {
                    if (88000 > threat_prio) {
                        threat_prio = 88000;
                        threat_dir = atan2_mdeg(u[e].y - ps.y, u[e].x - ps.x);
                    }
                } else if (u[e].main_w == WEP_BLADE && d < my_rad + erad + 6500 && u[e].stun_t == 0 && me.hp < me.max_hp * 75 / 100) {
                    if (60000 > threat_prio) {
                        threat_prio = 60000;
                        threat_dir = atan2_mdeg(u[e].y - ps.y, u[e].x - ps.x);
                    }
                }
                // Magic Trap about to detonate on us (Deflect gives stun immunity!)
                if (u[e].windup_kind == 5 && u[e].windup_t >= INPUT_DELAY + P2_DEFLECT_DELAY && u[e].windup_t <= 10) {
                    if (dist_ll(ps.x, ps.y, u[e].windup_arg0, u[e].windup_arg1) <= 3200 + my_rad + 200) {
                        if (82000 > threat_prio) {
                            threat_prio = 82000;
                            threat_dir = (best_e >= 0) ? atan2_mdeg(u[best_e].y - ps.y, u[best_e].x - ps.x) : ps.dir;
                        }
                    }
                }
            }
            if (threat_dir >= 0 && threat_prio >= 60000) {
                chosen.kind = ACT_DEF_SKILL;
                chosen.arg0 = threat_dir;
                decided = true;
            }
        }

        // 1c. Reactive DEF_SHIELD (v3.1: 12t delay + 3t input = 15t, lasts 58t / 2.9s, 50% DR vs Energy, 100% vs Blade/Sniper) or DEF_GROWTH
        if (!decided && ps.cd_def == 0) {
            if (my_lo.def_s == DEF_SHIELD) {
                int sh_ally = -1;
                i64 sh_prio = 0;
                for (int a = 0; a < 3; ++a) {
                    if (!u[a].alive || u[a].shield > 1500) continue;
                    if (dist_ll(ps.x, ps.y, u[a].x, u[a].y) > 15500) continue;
                    i64 p = 0;
                    // Death Sentence coming -> shield can save Med (105+35 > 130)!
                    if ((death_missile_target == a && death_missile_dist > 14000) || death_windup_target == a) {
                        p += 90000;
                    }
                    // Ally under heavy fire, Sniper aim, or melee dive (v3.1 58t duration makes proactive shielding super strong!)
                    bool danger_near = false;
                    bool blade_diving_ally = false;
                    for (int e = 3; e < 6; ++e) {
                        if (!u[e].alive || !u[e].visible) continue;
                        i64 ed = dist_ll(u[a].x, u[a].y, u[e].x, u[e].y);
                        if (ed < 44000) danger_near = true;
                        if (u[e].main_w == WEP_BLADE && u[e].stun_t == 0 && ed < 15500) blade_diving_ally = true;
                        if (sniper_aims_at(cfg, u[e], u[a].x, u[a].y, 20000)) {
                            const i64 impact = sniper_windup_impact_ticks(cfg, u[e], ed, body_radius(u[a].body), 13);
                            if (impact <= 36) p += (impact >= 15) ? 80000 : 65000;
                        }
                    }
                    if (blade_diving_ally) {
                        p += (u[a].body == BODY_SMALL ? 72000 : 58000);
                    }
                    if (danger_near && u[a].hp < u[a].max_hp * 88 / 100) {
                        p += 48000 + (u[a].max_hp - u[a].hp) * 2 + u[a].bounty * 2000;
                    }
                    if (a == 0 && danger_near && my_lo.body == BODY_SMALL && u[0].hp < 5200) p += 30000;
                    if (p > sh_prio) { sh_prio = p; sh_ally = a; }
                }
                if (sh_ally >= 0 && sh_prio >= 45000) {
                    chosen.kind = ACT_DEF_SKILL;
                    chosen.arg0 = sh_ally;
                    decided = true;
                }
            } else if (my_lo.def_s == DEF_GROWTH) {
                if (me.hp <= me.max_hp - 2200 || me.hp * 100 <= me.max_hp * 82) {
                    chosen.kind = ACT_DEF_SKILL;
                    decided = true;
                }
            }
        }

        // 1d. Reactive MOVE_STEALTH (cancels Death Sentence / Phantom, escapes Blade, v3.0 clears slow on cast!)
        if (!decided && my_lo.move_s == MOVE_STEALTH && ps.cd_move == 0 && ps.stealth_t == 0) {
            bool phantom_on_me = false;
            bool blade_diving_me = false;
            for (int e = 3; e < 6; ++e) {
                if (!u[e].alive || !u[e].visible) continue;
                if (u[e].windup_kind == 8 && u[e].windup_arg0 == 0 && u[e].windup_t >= 4 && u[e].windup_t <= 9) {
                    phantom_on_me = true;
                }
                if (u[e].main_w == WEP_BLADE && u[e].stun_t == 0 && me.hp < me.max_hp * 70 / 100 &&
                    dist_ll(ps.x, ps.y, u[e].x, u[e].y) < 12500) {
                    blade_diving_me = true;
                }
            }
            bool slow_escape = (ps.slow_t >= 16 && me.hp < me.max_hp * 70 / 100 && best_e >= 0 &&
                                dist_ll(ps.x, ps.y, u[best_e].x, u[best_e].y) < 18000);
            if ((death_missile_target == 0 && death_missile_dist < 18000) ||
                (death_windup_target == 0 && death_windup_caster >= 0 && u[death_windup_caster].windup_t <= 6) ||
                phantom_on_me || blade_diving_me || slow_escape) {
                chosen.kind = ACT_MOVE_SKILL;
                decided = true;
            }
        }

        // 1e. Emergency Dash / Haste (v3.0 Haste clears slow + 5s speed) out of Laser / Trap / Lethal melee
        const bool can_haste = my_lo.move_s == MOVE_HASTE && ps.cd_move == 0 &&
                               ps.haste_t == 0 && ps.deflect_t == 0 && ps.deflect_delay_t == 0;
        if (!decided && can_haste) {
            bool need_haste_escape = false;
            if (me.unstop_t == 0) {
                for (int i = 3; i < 6; ++i) {
                    if (!u[i].alive || !u[i].visible) continue;
                    if (u[i].windup_kind == 5 && u[i].windup_t >= 5 && u[i].windup_t <= 10) {
                        i64 d = dist_ll(ps.x, ps.y, u[i].windup_arg0, u[i].windup_arg1);
                        i64 need = 3200 + my_rad - d;
                        const i64 cur_w = sparring::walking_speed(my_lo.body, predicted_haste(ps, u, my_rad),
                                                                     predicted_slow(ps), ps.deflect_t > 0);
                        const i64 haste_w = sparring::walking_speed(my_lo.body,
                            predicted_haste(ps, u, my_rad) + (ps.haste_t > 0 ? 0 : 50), 0, ps.deflect_t > 0);
                        if (need > cur_w * (u[i].windup_t - 3) && need <= haste_w * (u[i].windup_t - 3)) {
                            need_haste_escape = true;
                            break;
                        }
                    }
                }
            }
            if (!need_haste_escape && ps.slow_t >= 16) {
                for (int e = 3; e < 6; ++e) {
                    if (!u[e].alive || !u[e].visible) continue;
                    i64 erad = body_radius(u[e].body);
                    if ((u[e].laser_t > 4 && in_laser_beam_geom(u[e].x, u[e].y, erad, u[e].dir, ps.x, ps.y, my_rad, 400)) ||
                        (u[e].windup_kind == 6 && u[e].windup_t > 0 && u[e].windup_t <= 7 &&
                         in_laser_beam_geom(u[e].x, u[e].y, erad, u[e].windup_arg0, ps.x, ps.y, my_rad, 500))) {
                        need_haste_escape = true;
                        break;
                    }
                }
            }
            if (need_haste_escape) {
                chosen.kind = ACT_MOVE_SKILL;
                decided = true;
            }
        }
        // 1f. Active Haste: clear slows, close on foot, kite, or race a claimed item.
        if (!decided && can_haste) {
            i64 nearest_enemy = std::numeric_limits<i64>::max();
            bool enemy_in_engage_range = false;
            bool blade_closing = false;
            for (int e = 3; e < 6; ++e) {
                if (!u[e].alive || !u[e].visible) continue;
                const i64 d = dist_ll(ps.x, ps.y, u[e].x, u[e].y);
                nearest_enemy = imin(nearest_enemy, d);
                enemy_in_engage_range |= d >= 10000 && d <= 30000;
                if (d <= 22000 && u[e].stun_t <= 3 &&
                    (u[e].main_w == WEP_BLADE || u[e].sub_w == WEP_BLADE)) {
                    const i64 approach = tracked[e].vx * (ps.x - u[e].x) +
                                         tracked[e].vy * (ps.y - u[e].y);
                    blade_closing |= approach >= 0;
                }
            }
            const bool clear_slow = ps.slow_t >= 10 && nearest_enemy <= 42000;
            const bool melee_engage = my_lo.main_w == WEP_BLADE && enemy_in_engage_range &&
                                      me.hp * 100 >= me.max_hp * 45;
            const bool ranged_main = my_lo.main_w == WEP_ENERGY || my_lo.main_w == WEP_SNIPER;
            const bool kite = ranged_main && (blade_closing ||
                              (nearest_enemy <= 36000 && me.hp * 100 >= me.max_hp * 40));
            const i64 item_distance = going_item ? dist_ll(ps.x, ps.y, goal_x, goal_y) : 0;
            if (clear_slow || melee_engage || kite || (item_distance >= 14000 && item_distance <= 42000)) {
                chosen.kind = ACT_MOVE_SKILL;
                decided = true;
            }
        }
        if (!decided && my_lo.move_s == MOVE_DASH && ps.cd_move == 0 && ps.deflect_t == 0 && ps.deflect_delay_t == 0) {
            bool must_dash_escape = false;
            i64 esc_x = 0, esc_y = 0;
            // Check active/imminent Laser hitting us
            for (int e = 3; e < 6; ++e) {
                if (!u[e].alive || !u[e].visible) continue;
                i64 erad = body_radius(u[e].body);
                if (u[e].laser_t > 4 && in_laser_beam_geom(u[e].x, u[e].y, erad, u[e].dir, ps.x, ps.y, my_rad, 400)) {
                    must_dash_escape = true;
                    // Perpendicular to laser
                    i64 lx = cos_mdeg(u[e].dir), ly = sin_mdeg(u[e].dir);
                    i64 side = (-(ps.x - u[e].x) * ly + (ps.y - u[e].y) * lx) >= 0 ? 1 : -1;
                    esc_x = -ly * side; esc_y = lx * side;
                    break;
                }
                if (u[e].windup_kind == 6 && u[e].windup_t > 0 && u[e].windup_t <= 6 &&
                    in_laser_beam_geom(u[e].x, u[e].y, erad, u[e].windup_arg0, ps.x, ps.y, my_rad, 500)) {
                    must_dash_escape = true;
                    i64 lx = cos_mdeg(u[e].windup_arg0), ly = sin_mdeg(u[e].windup_arg0);
                    i64 side = (-(ps.x - u[e].x) * ly + (ps.y - u[e].y) * lx) >= 0 ? 1 : -1;
                    esc_x = -ly * side; esc_y = lx * side;
                    break;
                }
            }
            // Check Trap about to stun us (can't walk out in time)
            if (!must_dash_escape && me.unstop_t == 0) {
                for (int i = 3; i < 6; ++i) {
                    if (!u[i].alive || !u[i].visible) continue;
                    if (u[i].windup_kind == 5 && u[i].windup_t >= 4 && u[i].windup_t <= 9) {
                        i64 d = dist_ll(ps.x, ps.y, u[i].windup_arg0, u[i].windup_arg1);
                        i64 need = 3200 + my_rad - d;
                        const i64 eff_walk = sparring::walking_speed(my_lo.body, predicted_haste(ps, u, my_rad),
                                                                        predicted_slow(ps), ps.deflect_t > 0);
                        if (need > eff_walk * (u[i].windup_t - 3)) {
                            must_dash_escape = true;
                            esc_x = ps.x - u[i].windup_arg0;
                            esc_y = ps.y - u[i].windup_arg1;
                            if (esc_x == 0 && esc_y == 0) esc_y = -1000;
                            break;
                        }
                    }
                }
            }
            // Small support critically threatened by close Blade
            if (!must_dash_escape && my_lo.body == BODY_SMALL && me.hp < 4500) {
                for (int e = 3; e < 6; ++e) {
                    if (u[e].alive && u[e].visible && u[e].main_w == WEP_BLADE && u[e].stun_t == 0 &&
                        dist_ll(ps.x, ps.y, u[e].x, u[e].y) < 10500) {
                        must_dash_escape = true;
                        esc_x = ps.x - u[e].x;
                        esc_y = ps.y - u[e].y;
                        break;
                    }
                }
            }
            if (must_dash_escape) {
                i64 base_d = atan2_mdeg(esc_y, esc_x);
                i64 best_dd = base_d;
                i64 best_val = std::numeric_limits<i64>::min();
                for (int k = 0; k < 8; ++k) {
                    i64 dd = norm_mdeg(base_d + (k % 2 == 0 ? 1 : -1) * (k / 2) * 30000);
                    i64 ex, ey;
                    if (!sim_dash_endpoint(cfg, ps.x, ps.y, my_rad, dd, ex, ey)) continue;
                    if (dist_ll(ps.x, ps.y, ex, ey) < 2500) continue;
                    i64 val = -eval_position_danger(cfg, ex, ey, my_rad, my_lo.body, u, projs, dd, true)
                              - iabs(angle_diff_mdeg(base_d, dd)) / 2;
                    if (val > best_val) { best_val = val; best_dd = dd; }
                }
                chosen.kind = ACT_MOVE_SKILL;
                chosen.arg0 = best_dd;
                decided = true;
            }
        }

        // -----------------------------------------------------------------
        // 1f. URGENT WALK-OUT of Magic Trap / Enemy Laser (HIGHER PRIORITY than attacking!)
        //     Never stop to shoot/swing when standing inside an incoming 2s stun trap or laser beam!
        // -----------------------------------------------------------------
        if (!decided && me.unstop_t == 0 && ps.deflect_t == 0 && ps.deflect_delay_t == 0) {
            i64 run_x = 0, run_y = 0;
            bool urgent_walk_out = false;
            // Inside an enemy magic trap
            for (int i = 3; i < 6; ++i) {
                if (!u[i].alive || !u[i].visible) continue;
                if (u[i].windup_kind == 5 && u[i].windup_t > 0) {
                    i64 tx = u[i].windup_arg0, ty = u[i].windup_arg1;
                    i64 safe_r = 3200 + my_rad + 450;
                    if (dist_ll(ps.x, ps.y, tx, ty) < safe_r) {
                        urgent_walk_out = true;
                        run_x = ps.x - tx;
                        run_y = ps.y - ty;
                        if (run_x == 0 && run_y == 0) run_y = -1000;
                        break;
                    }
                }
            }
            // Inside Enemy Laser (active or winding up!)
            if (!urgent_walk_out) {
                for (int e = 3; e < 6; ++e) {
                    if (!u[e].alive || !u[e].visible) continue;
                    i64 erad = body_radius(u[e].body);
                    if (u[e].laser_t > 2 && in_laser_beam_geom(u[e].x, u[e].y, erad, u[e].dir, ps.x, ps.y, my_rad, 800)) {
                        urgent_walk_out = true;
                        i64 lx = cos_mdeg(u[e].dir), ly = sin_mdeg(u[e].dir);
                        i64 side = (-(ps.x - u[e].x) * ly + (ps.y - u[e].y) * lx) >= 0 ? 1 : -1;
                        run_x = -ly * side; run_y = lx * side;
                        break;
                    }
                    if (u[e].windup_kind == 6 && u[e].windup_t > 0 && u[e].windup_t <= 14 &&
                        in_laser_beam_geom(u[e].x, u[e].y, erad, u[e].windup_arg0, ps.x, ps.y, my_rad, 900)) {
                        urgent_walk_out = true;
                        i64 lx = cos_mdeg(u[e].windup_arg0), ly = sin_mdeg(u[e].windup_arg0);
                        i64 side = (-(ps.x - u[e].x) * ly + (ps.y - u[e].y) * lx) >= 0 ? 1 : -1;
                        run_x = -ly * side; run_y = lx * side;
                        break;
                    }
                }
            }
            if (urgent_walk_out) {
                i64 esc_goal_x = ps.x + tdiv(12000 * cos_mdeg(atan2_mdeg(run_y, run_x)), TRIG_SCALE);
                i64 esc_goal_y = ps.y + tdiv(12000 * sin_mdeg(atan2_mdeg(run_y, run_x)), TRIG_SCALE);
                clamp_pos(cfg, esc_goal_x, esc_goal_y, my_rad, false);
                i64 spd_pm = 1000;
                chosen.kind = ACT_MOVE;
                chosen.arg0 = choose_best_move_dir(cfg, nav, ps, my_rad, my_lo.body, u, projs,
                                                   esc_goal_x, esc_goal_y, true, spd_pm);
                chosen.arg1 = 1000;
                decided = true;
            }
        }

        // -----------------------------------------------------------------
        // 2. Active Deflect orientation is now handled smoothly inside choose_best_move_dir
        // -----------------------------------------------------------------

        // -----------------------------------------------------------------
        // 3. Offensive Ultimates (ULT_DEATH, ULT_LASER, ULT_PHANTOM)
        //    Never sit capped at 100 SP! Cast aggressively on high-value openings!
        // -----------------------------------------------------------------
        if (!decided && ps.sp >= cfg.sp_max) {
            if (my_lo.ult_s == ULT_DEATH) {
                int dtg = -1;
                i64 dsc = std::numeric_limits<i64>::min();
                for (int e = 3; e < 6; ++e) {
                    if (!u[e].alive || !u[e].visible) continue;
                    if (t + 4 < ult_target_cd_until[ULT_DEATH][e]) continue;
                    i64 d = dist_ll(ps.x, ps.y, u[e].x, u[e].y);
                    if (d > 77000) continue;
                    if (u[e].invuln_t > 18 || u[e].bless_t > 24) continue;
                    if (in_enemy_spawn_pos(cfg, u[e].x, u[e].y)) continue;

                    i64 ehp = u[e].hp + u[e].shield;
                    bool lethal = (ehp <= 13000);
                    bool ally_near = false;
                    for (int a = 0; a < 3; ++a) {
                        if (u[a].alive && dist_ll(u[a].x, u[a].y, u[e].x, u[e].y) < 38000) ally_near = true;
                    }
                    i64 sc = 0;
                    if (lethal) sc = 95000 + u[e].bounty * 5000;
                    else if (ehp <= 17000 && (ally_near || d < 52000)) sc = 42000 + u[e].bounty * 2500;
                    else continue;
                    if (u[e].main_w == WEP_STAFF) sc += 18000;
                    if (u[e].body == BODY_SMALL) sc += 14000;
                    if (u[e].move_s == MOVE_STEALTH && u[e].stun_t < 15) sc -= 14000;
                    sc -= d / 10;
                    if (sc > dsc) { dsc = sc; dtg = e; }
                }
                if (dtg >= 0 && dsc >= 30000) {
                    chosen.kind = ACT_ULT;
                    chosen.arg0 = dtg;
                    my_ulting = true;
                    decided = true;
                }
            } else if (my_lo.ult_s == ULT_LASER) {
                // Hold Laser if an unstunned enemy Blade is close or we are heavily exposed to melee dive
                bool too_exposed = false;
                int close_enemies = 0;
                for (int e = 3; e < 6; ++e) {
                    if (!u[e].alive || !u[e].visible) continue;
                    i64 ed = dist_ll(ps.x, ps.y, u[e].x, u[e].y);
                    if (ed < 18000 && u[e].stun_t == 0) close_enemies++;
                    if (u[e].stun_t == 0 && u[e].main_w == WEP_BLADE && ed < 15500 && me.hp < 12000) {
                        too_exposed = true;
                    }
                }
                if (close_enemies >= 2 && me.hp < 11000) too_exposed = true;
                if (!too_exposed) {
                    i64 best_ang = 0;
                    i64 best_lscore = 0;
                    std::vector<i64> cand_dirs;
                    for (int e = 3; e < 6; ++e) {
                        if (!u[e].alive || !u[e].visible) continue;
                        i64 ex = u[e].x + (u[e].stun_t > 8 ? 0 : tracked[e].vx * 10);
                        i64 ey = u[e].y + (u[e].stun_t > 8 ? 0 : tracked[e].vy * 10);
                        clamp_pos(cfg, ex, ey, body_radius(u[e].body), false);
                        cand_dirs.push_back(atan2_mdeg(ey - ps.y, ex - ps.x));
                        cand_dirs.push_back(atan2_mdeg(u[e].y - ps.y, u[e].x - ps.x));
                    }
                    for (int e1 = 3; e1 < 6; ++e1) {
                        for (int e2 = e1 + 1; e2 < 6; ++e2) {
                            if (u[e1].alive && u[e1].visible && u[e2].alive && u[e2].visible) {
                                i64 mx = (u[e1].x + u[e2].x) / 2, my = (u[e1].y + u[e2].y) / 2;
                                cand_dirs.push_back(atan2_mdeg(my - ps.y, mx - ps.x));
                            }
                        }
                    }
                    for (i64 ang : cand_dirs) {
                        i64 lsc = 0;
                        int hits = 0;
                        for (int e = 3; e < 6; ++e) {
                            if (!u[e].alive || !u[e].visible || u[e].invuln_t > 25) continue;
                            i64 d = dist_ll(ps.x, ps.y, u[e].x, u[e].y);
                            if (d > 125000) continue;
                            i64 erad = body_radius(u[e].body);
                            i64 ex = u[e].x + (u[e].stun_t > 8 ? 0 : tracked[e].vx * 8);
                            i64 ey = u[e].y + (u[e].stun_t > 8 ? 0 : tracked[e].vy * 8);
                            clamp_pos(cfg, ex, ey, erad, false);
                            if (in_laser_beam_geom(ps.x, ps.y, my_rad, ang, ex, ey, erad, 0)) {
                                hits++;
                                i64 val = 38000;
                                if (u[e].stun_t >= 14) val += 55000;
                                if (u[e].windup_t >= 6 || u[e].laser_t >= 12) val += 35000;
                                if (u[e].body == BODY_LARGE) val += 14000;
                                if (u[e].body == BODY_MEDIUM) val += 10000;
                                if (in_zone_pos(cfg, u[e].x, u[e].y, erad)) val += 15000;
                                val += u[e].bounty * 2500;
                                if (d < 65000) val += 10000;
                                if (in_enemy_spawn_pos(cfg, u[e].x, u[e].y)) val -= 35000;
                                lsc += val;
                            }
                        }
                        if (hits >= 2) lsc += 45000;
                        const Game::LaserBeam beam(ps.x, ps.y, my_rad, ang);
                        for (int a = 1; a < 3; ++a) {
                            if (!u[a].alive) continue;
                            if (beam.contains(u[a].x + tracked[a].vx * 8, u[a].y + tracked[a].vy * 8,
                                              body_radius(u[a].body))) {
                                lsc += 6000 + (u[a].shield < 1000 ? 4000 : 0) +
                                       (u[a].main_w == WEP_ENERGY || u[a].sub_w == WEP_ENERGY ? 5000 : 0);
                            }
                        }
                        if (lsc > best_lscore) { best_lscore = lsc; best_ang = ang; }
                    }
                    if (best_lscore >= 38000) {
                        chosen.kind = ACT_ULT;
                        chosen.arg0 = best_ang;
                        my_ulting = true;
                        decided = true;
                    }
                }
            } else if (my_lo.ult_s == ULT_PHANTOM) {
                int ptg = -1;
                i64 psc = 0;
                for (int e = 3; e < 6; ++e) {
                    if (!u[e].alive || !u[e].visible) continue;
                    if (t + 4 < ult_target_cd_until[ULT_PHANTOM][e]) continue;
                    i64 d = dist_ll(ps.x, ps.y, u[e].x, u[e].y);
                    if (d > 58000 || u[e].invuln_t > 14 || in_enemy_spawn_pos(cfg, u[e].x, u[e].y)) continue;
                    if (u[e].unstop_t > 15 || u[e].stealth_t > 0) continue;
                    i64 sc = 45000 + u[e].bounty * 3500;
                    if (u[e].main_w == WEP_STAFF) sc += 25000;
                    if (u[e].main_w == WEP_SNIPER) sc += 20000;
                    if (u[e].body == BODY_SMALL) sc += 14000;
                    if (u[e].windup_kind == 6 || u[e].windup_kind == 7 || sparring::sniper_windup(u[e].windup_kind)) sc += 45000;
                    if (u[e].move_s == MOVE_STEALTH) sc -= 24000;
                    if (u[e].hp <= 9000) sc += 14000;
                    if (sc > psc) { psc = sc; ptg = e; }
                }
                if (ptg >= 0 && psc >= 45000 && ps.cd_main <= 16) {
                    if (my_lo.main_w == WEP_BLADE && ps.cd_skill == 0 && ps.empower_blade_t == 0 && u[ptg].windup_kind < 6) {
                        chosen.kind = ACT_SKILL;
                        decided = true;
                    } else {
                        chosen.kind = ACT_ULT;
                        chosen.arg0 = ptg;
                        my_ulting = true;
                        decided = true;
                    }
                }
            }
        }

        // Respect the lockout when committing to or canceling a charge under Blade pressure.
        const bool blade_can_close = my_lo.main_w == WEP_SNIPER &&
            std::any_of(u + 3, u + 6, [&](const UnitObs& enemy) {
                if (!sparring::visible_enemy(enemy) || enemy.main_w != WEP_BLADE || enemy.stun_t >= 8) return false;
                const i64 melee_reach = my_rad + body_radius(enemy.body) + 6000;
                const i64 distance = dist_ll(ps.x, ps.y, enemy.x, enemy.y);
                if (distance <= melee_reach + 2500) return true;
                if (distance >= melee_reach + 8500 || ps.cd_def == 0 || me.shield >= 1800) return false;
                return std::none_of(u + 1, u + 3, [&](const UnitObs& ally) {
                    return ally.alive && ally.main_w == WEP_BLADE && ally.hp * 3 > ally.max_hp &&
                           dist_ll(ally.x, ally.y, enemy.x, enemy.y) + 3000 < distance;
                });
            });

        // -----------------------------------------------------------------
        // 4. Main Weapon Skills (Staff Trap Interrupt/Combo, Energy Overload, Blade Empower, Sniper Double)
        // -----------------------------------------------------------------
        if (!decided && ps.cd_skill == 0) {
            if (my_lo.main_w == WEP_STAFF) {
                // Magic Trap interrupts enemies and cleanses, heals and speeds up allies.
                i64 trap_x = 0, trap_y = 0;
                i64 trap_prio = 0;
                auto support_value = [&](i64 tx, i64 ty) {
                    i64 score = 0;
                    for (int a = 0; a < 3; ++a) {
                        if (!u[a].alive) continue;
                        const i64 ax = a == 0 ? ps.x : u[a].x + tracked[a].vx * 10;
                        const i64 ay = a == 0 ? ps.y : u[a].y + tracked[a].vy * 10;
                        if (dist_ll(ax, ay, tx, ty) <= 3200 + body_radius(u[a].body) - 100) {
                            score += sparring::trap_support_value(u[a], INPUT_DELAY + 10) * 18;
                        }
                    }
                    return score;
                };

                // Priority A: INTERRUPT enemy Laser / Death / Phantom / Sniper windup!
                for (int e = 3; e < 6; ++e) {
                    if (!u[e].alive || !u[e].visible || u[e].unstop_t > 13) continue;
                    i64 d = dist_ll(ps.x, ps.y, u[e].x, u[e].y);
                    if (d > 59500) continue;
                    if ((u[e].windup_kind == 6 || u[e].windup_kind == 7) && u[e].windup_t >= 14) {
                        const i64 value = 150000 + support_value(u[e].x, u[e].y);
                        if (value > trap_prio) { trap_prio = value; trap_x = u[e].x; trap_y = u[e].y; }
                    } else if (u[e].windup_kind == 8 && u[e].windup_t >= 14) {
                        const i64 value = 130000 + support_value(u[e].x, u[e].y);
                        if (value > trap_prio) { trap_prio = value; trap_x = u[e].x; trap_y = u[e].y; }
                    } else if ((u[e].windup_kind == 3 || u[e].windup_kind == 4) && u[e].windup_t >= 14) {
                        const i64 value = 95000 + support_value(u[e].x, u[e].y);
                        if (value > trap_prio) { trap_prio = value; trap_x = u[e].x; trap_y = u[e].y; }
                    }
                }
                // Hold trap for interrupting enemy Laser/Death/Phantom if an enemy ult is nearly full!
                bool hold_trap_for_ult = false;
                for (int e = 3; e < 6; ++e) {
                    if (!u[e].alive || !u[e].visible) continue;
                    if ((u[e].ult_s == ULT_LASER || u[e].ult_s == ULT_DEATH || u[e].ult_s == ULT_PHANTOM) &&
                        u[e].sp >= 8600 && dist_ll(ps.x, ps.y, u[e].x, u[e].y) <= 65000) {
                        hold_trap_for_ult = true;
                    }
                }
                // Priority B: Stun active threat / slow Large/Med / clustered enemies in zone
                if (trap_prio < 90000) {
                    for (int e = 3; e < 6; ++e) {
                        if (!u[e].alive || !u[e].visible || u[e].unstop_t > 13 || u[e].deflect_t > 13 || u[e].stun_t > 15) continue;
                        // Small body walks out unless slowed/windup/diving an ally
                        bool diving_ally = false;
                        for (int a = 0; a < 3; ++a) {
                            if (u[a].alive && dist_ll(u[e].x, u[e].y, u[a].x, u[a].y) < 14000) diving_ally = true;
                        }
                        if (u[e].body == BODY_SMALL && u[e].windup_t < 6 && u[e].slow_t < 10 && !diving_ally) continue;
                        i64 lead = (u[e].windup_t > 6 || u[e].laser_t > 10) ? 0 : 9;
                        i64 tx = u[e].x + tracked[e].vx * lead;
                        i64 ty = u[e].y + tracked[e].vy * lead;
                        clamp_pos(cfg, tx, ty, 500, false);
                        if (dist_ll(ps.x, ps.y, tx, ty) > 59500) continue;
                        i64 p = 50000 + u[e].bounty * 2500 + support_value(tx, ty);
                        if (u[e].body == BODY_LARGE) p += 20000;
                        if (in_zone_pos(cfg, tx, ty, body_radius(u[e].body))) p += 15000;
                        if (u[e].main_w == WEP_BLADE) p += 14000;
                        // Bonus if hits multiple enemies
                        for (int e2 = 3; e2 < 6; ++e2) {
                            if (e2 == e || !u[e2].alive || !u[e2].visible) continue;
                            if (dist_ll(u[e2].x + tracked[e2].vx * 8, u[e2].y + tracked[e2].vy * 8, tx, ty) <= 3200 + body_radius(u[e2].body)) {
                                p += 35000;
                            }
                        }
                        if (p > trap_prio) { trap_prio = p; trap_x = tx; trap_y = ty; }
                    }
                }
                for (int a = 0; a < 3; ++a) {
                    if (!u[a].alive || sparring::trap_support_value(u[a], INPUT_DELAY + 10) < 2450) continue;
                    const i64 tx = a == 0 ? ps.x : u[a].x + tracked[a].vx * 10;
                    const i64 ty = a == 0 ? ps.y : u[a].y + tracked[a].vy * 10;
                    if (dist_ll(ps.x, ps.y, tx, ty) > 59000) continue;
                    const i64 value = support_value(tx, ty) + (u[a].hp * 2 <= u[a].max_hp ? 18000 : 0);
                    if (value > trap_prio) { trap_prio = value; trap_x = tx; trap_y = ty; }
                }
                if (trap_prio >= (hold_trap_for_ult ? 95000 : 65000)) {
                    chosen.kind = ACT_SKILL;
                    chosen.arg0 = trap_x;
                    chosen.arg1 = trap_y;
                    my_ulting = true;
                    decided = true;
                }
            } else if (my_lo.main_w == WEP_ENERGY) {
                // Activate Overload whenever an enemy is in LOS & range <= 48000!
                i64 dir = 0, ft = 0;
                int tg = pick_best_weapon_target(WEP_ENERGY, 0, dir, ft);
                if (tg >= 0 && ps.cd_main <= ENERGY_BOLT_OVERLOAD_CD && dist_ll(ps.x, ps.y, u[tg].x, u[tg].y) <= 46000) {
                    chosen.kind = ACT_SKILL;
                    decided = true;
                }
            } else if (my_lo.main_w == WEP_BLADE && ps.empower_blade_t == 0) {
                i64 engage_r = (my_lo.body == BODY_LARGE) ? 24000 : ((my_lo.move_s == MOVE_DASH && ps.cd_move <= 5) ? 18000 : 12500);
                int nearest_be = -1; i64 nearest_bd = 1000000000LL;
                for (int e = 3; e < 6; ++e) {
                    if (u[e].alive && u[e].visible) {
                        i64 d = dist_ll(ps.x, ps.y, u[e].x, u[e].y);
                        if (d < nearest_bd) { nearest_bd = d; nearest_be = e; }
                    }
                }
                if (nearest_be >= 0 && nearest_bd <= engage_r && ps.cd_main <= 14) {
                    chosen.kind = ACT_SKILL;
                    decided = true;
                }
            } else if (my_lo.main_w == WEP_SNIPER && !blade_can_close && ps.double_ready_t == 0 && ps.cd_main <= 10) {
                i64 dir = 0, ft = 0;
                if (pick_best_weapon_target(WEP_SNIPER, 4, dir, ft) >= 0) {
                    chosen.kind = ACT_SKILL;
                    decided = true;
                }
            }
        }

        // -----------------------------------------------------------------
        // 5. Staff Healing (Primary for Support, Secondary for Tank)
        // -----------------------------------------------------------------
        auto try_staff_heal = [&](bool is_main) -> bool {
            if (is_main && (my_lo.main_w != WEP_STAFF || ps.cd_main > 0 || ps.cd_gcd > 0)) return false;
            if (!is_main && (my_lo.sub_w != WEP_STAFF || ps.cd_sub > 0 || ps.cd_gcd > 0)) return false;

            // Rank allies in 40000 range who need healing
            struct HItem { int a; i64 need; i64 score; };
            std::vector<HItem> cands;
            for (int a = 0; a < 3; ++a) {
                if (!u[a].alive) continue;
                i64 ax = (a == 0) ? ps.x : u[a].x;
                i64 ay = (a == 0) ? ps.y : u[a].y;
                if (dist_ll(ps.x, ps.y, ax, ay) > 38800) continue; // safety margin for 3t movement
                i64 missing = u[a].max_hp - u[a].hp;
                if (missing < 700) continue;
                i64 heal = staff_base_heal(u[a].max_hp);
                if (u[a].grievous_t > 3) heal = heal * 3 / 5;
                i64 sc = imin(heal, missing) * 2 + (100 - u[a].hp * 100 / imax(1LL, u[a].max_hp)) * 120 + u[a].bounty * 600;
                if (u[a].hp < u[a].max_hp * 50 / 100) sc += 15000;
                if (u[a].grievous_t == 0) sc += 2200;
                if (a == 0 && my_lo.body == BODY_SMALL && u[0].hp < 4500) sc += 12000;
                cands.push_back({a, missing, sc});
            }
            if (cands.empty()) return false;
            std::sort(cands.begin(), cands.end(), [](const HItem& x, const HItem& y) { return x.score > y.score; });

            // For sub-staff on Energy Tank, heal urgently before firing normal pokes when ally/self is hurt!
            if (!is_main) {
                if (ps.overload_t > 0 && cands[0].need < 2600 && u[cands[0].a].hp * 100 > u[cands[0].a].max_hp * 62) return false;
                if (cands[0].need < 1600) return false;
            }

            chosen.kind = is_main ? ACT_PRIMARY : ACT_SECONDARY;
            chosen.arg0 = cands[0].a;
            chosen.arg1 = 0;
            return true;
        };

        // Main Staff Support & urgent Sub-Staff healing prioritize keeping teammates alive!
        if (!decided && my_lo.main_w == WEP_STAFF) {
            if (try_staff_heal(true)) decided = true;
        }
        if (!decided && !canceling_sniper && my_lo.sub_w == WEP_STAFF) {
            bool urgent_sub_heal = false;
            for (int a = 0; a < 3; ++a) {
                if (!u[a].alive) continue;
                i64 ax = (a == 0) ? ps.x : u[a].x, ay = (a == 0) ? ps.y : u[a].y;
                if (dist_ll(ps.x, ps.y, ax, ay) > 38800) continue;
                if (ps.overload_t > 0) {
                    if (u[a].hp * 100 <= u[a].max_hp * 50) urgent_sub_heal = true;
                } else {
                    if (u[a].max_hp - u[a].hp >= 2000 || u[a].hp * 100 <= u[a].max_hp * 80) urgent_sub_heal = true;
                }
            }
            if (urgent_sub_heal && try_staff_heal(false)) decided = true;
        }

        // -----------------------------------------------------------------
        // 6. Primary & Secondary Weapon Attacks (Frame-perfect on t+3!)
        //    Preserve Stealth while escaping a close Blade at low HP!
        // -----------------------------------------------------------------
        if (!decided && !canceling_sniper && ps.cd_gcd == 0) {
            // Sub-Blade anti-dive counter-slash for Energy Tanks (1600 cleave > 1000 energy bolt!)
            if (my_lo.main_w == WEP_ENERGY && my_lo.sub_w == WEP_BLADE && ps.cd_sub == 0 && ps.overload_t == 0) {
                i64 bdir = 0, bft = 0;
                int btg = pick_best_weapon_target(WEP_BLADE, 0, bdir, bft);
                if (btg >= 0) {
                    chosen.kind = ACT_SECONDARY;
                    chosen.arg0 = bdir;
                    decided = true;
                }
            }
            if (!decided && ps.cd_main == 0 && my_lo.main_w != WEP_STAFF && !blade_can_close) {
                i64 dir = 0, ft = 0;
                int tg = pick_best_weapon_target(my_lo.main_w, my_lo.main_w == WEP_SNIPER ? 16 : 0, dir, ft, my_lo.main_w == WEP_SNIPER);
                if (tg >= 0) {
                    chosen.kind = ACT_PRIMARY;
                    chosen.arg0 = dir;
                    decided = true;
                }
            }
            if (!decided && ps.cd_sub == 0 && my_lo.sub_w != WEP_STAFF) {
                bool allow_sub = (ps.cd_main > 0 || my_lo.main_w == WEP_STAFF || my_lo.main_w == WEP_BLADE || my_lo.sub_w == WEP_BLADE);
                // Don't self-root with Sub-Sniper if a Blade is close or we're about to sprint for an item!
                if (allow_sub && my_lo.sub_w == WEP_SNIPER) {
                    if (my_lo.body == BODY_SMALL && ((sp_on == 1 || sp_tmr <= 70) || (hp_on == 1 || hp_tmr <= 65))) allow_sub = false;
                    for (int e = 3; e < 6; ++e) {
                        if (u[e].alive && u[e].visible && u[e].main_w == WEP_BLADE && u[e].stun_t == 0 &&
                            dist_ll(ps.x, ps.y, u[e].x, u[e].y) < 18000) allow_sub = false;
                    }
                }
                if (allow_sub) {
                    i64 dir = 0, ft = 0;
                    int tg = pick_best_weapon_target(my_lo.sub_w, my_lo.sub_w == WEP_SNIPER ? 16 : 0, dir, ft);
                    if (tg >= 0) {
                        chosen.kind = ACT_SECONDARY;
                        chosen.arg0 = dir;
                        decided = true;
                    }
                }
            }
            // Sub Staff heal (for Tank when not currently shooting)
            if (!decided && my_lo.sub_w == WEP_STAFF) {
                if (try_staff_heal(false)) decided = true;
            }
        }

        // -----------------------------------------------------------------
        // 7. Macro Positioning & Tactical Goals (Retreat / Zone / Kiting / Dive)
        // -----------------------------------------------------------------
        bool want_dash_engage = false;
        i64 dash_target_dir = 0;
        bool ignore_melee_spacing = (my_lo.main_w == WEP_BLADE);

        // 7d. High-Bounty / Critical-HP Tactical Retreat & Endgame Lock-in
        bool retreating = false;
        const i64 max_opp_zone_pts = (left * 15 + 239) / 240;
        const bool endgame_seal = (left <= 300 && (my_sc - opp_sc) > max_opp_zone_pts + 6);
        if (!intercepting_death && !fleeing_death && endgame_seal) {
            goal_x = 0; goal_y = -cfg.hex_h + 7000;
            clamp_pos(cfg, goal_x, goal_y, my_rad, false);
            retreating = true;
        } else if (!intercepting_death && !fleeing_death && !going_item && me.invuln_t == 0 && me.bless_t == 0) {
            i64 retreat_hp = (me.bounty >= 8) ? (me.max_hp * 48 / 100) : (me.max_hp * 26 / 100);
            if (me.hp < retreat_hp) {
                if (hp_on && dist_ll(ps.x, ps.y, cfg.hp_item_x, cfg.hp_item_y) < 55000) {
                    goal_x = cfg.hp_item_x; goal_y = cfg.hp_item_y;
                } else {
                    goal_x = cfg.zone_x;
                    goal_y = -58000;
                    for (int a = 1; a <= 2; ++a) {
                        if (u[a].alive && u[a].main_w == WEP_STAFF && dist_ll(ps.x, ps.y, u[a].x, u[a].y) < 50000) {
                            goal_x = u[a].x;
                            goal_y = u[a].y - 5000;
                            break;
                        }
                    }
                }
                clamp_pos(cfg, goal_x, goal_y, my_rad, false);
                retreating = true;
            }
        }

        // 7e. Role-Specific Combat & Zone Positioning
        if (!intercepting_death && !fleeing_death && !going_item && !retreating) {
            if (my_lo.main_w == WEP_BLADE) {
                // JUGGERNAUT BLADE BRUISER:
                // Fight around Capture Zone & support allies; avoid diving 1v3 deep into enemy half!
                int alive_mates = 0;
                for (int a = 1; a <= 2; ++a) if (u[a].alive) alive_mates++;
                if (best_e >= 0) {
                    const UnitObs& tg = u[best_e];
                    i64 d_e = dist_ll(ps.x, ps.y, tg.x, tg.y);
                    i64 d_e_zone = dist_ll(tg.x, tg.y, cfg.zone_x, cfg.zone_y);
                    int ally_blades = 0;
                    for (int a = 1; a <= 2; ++a) if (u[a].alive && u[a].main_w == WEP_BLADE) ally_blades++;
                    const bool solo_blade = (ally_blades == 0);
                    bool deep_enemy = (tg.y > (solo_blade ? 22000 : 42000)) && (alive_mates == 0 || tg.hp > 4200);
                    bool should_chase = !deep_enemy && !in_enemy_spawn_pos(cfg, tg.x, tg.y) &&
                                        ((d_e_zone < (solo_blade ? 30000 : 48000)) || (d_e < (solo_blade ? 17500 : 26000)) || (tg.hp <= 4000));
                    if (should_chase) {
                        i64 back_dir = norm_mdeg(tg.dir + 180000);
                        i64 lead_x = tg.x + tracked[best_e].vx * 4 + tdiv(2200 * cos_mdeg(back_dir), TRIG_SCALE);
                        i64 lead_y = tg.y + tracked[best_e].vy * 4 + tdiv(2200 * sin_mdeg(back_dir), TRIG_SCALE);
                        clamp_pos(cfg, lead_x, lead_y, my_rad, false);
                        goal_x = lead_x;
                        goal_y = lead_y;

                        if (my_lo.move_s == MOVE_DASH && ps.cd_move == 0 && d_e >= 8800 &&
                            (ps.cd_main <= 8 || ps.cd_sub <= 8 || ps.slow_t >= 16) && me.hp >= 4500) {
                            i64 dd = atan2_mdeg(lead_y - ps.y, lead_x - ps.x);
                            i64 ex, ey;
                            if (sim_dash_endpoint(cfg, ps.x, ps.y, my_rad, dd, ex, ey) &&
                                ((d_e <= 17500 && dist_ll(ex, ey, tg.x, tg.y) <= my_rad + 6000 + body_radius(tg.body) + 1800) ||
                                 (ps.slow_t >= 16 && d_e <= 24000 && dist_ll(ex, ey, tg.x, tg.y) + 4200 < d_e))) {
                                want_dash_engage = true;
                                dash_target_dir = dd;
                            }
                        }
                    } else {
                        goal_x = cfg.zone_x + 4000;
                        goal_y = cfg.zone_y + 1000;
                        my_item_claim = 3;
                    }
                } else {
                    goal_x = cfg.zone_x;
                    goal_y = cfg.zone_y;
                    my_item_claim = 3;
                }
            } else if (my_lo.main_w == WEP_STAFF) {
                // MOBILE PLAYMAKER SUPPORT:
                int nearest_e = -1;
                i64 nearest_ed = 1000000000LL;
                for (int e = 3; e < 6; ++e) {
                    if (!u[e].alive || !u[e].visible) continue;
                    i64 d = dist_ll(ps.x, ps.y, u[e].x, u[e].y);
                    if (d < nearest_ed) { nearest_ed = d; nearest_e = e; }
                }
                i64 anchor_x = cfg.zone_x, anchor_y = cfg.zone_y - 12000;
                int alive_mates = 0;
                i64 sx = 0, sy = 0;
                for (int a = 1; a <= 2; ++a) {
                    if (u[a].alive) { sx += u[a].x; sy += u[a].y; alive_mates++; }
                }
                if (alive_mates > 0) {
                    anchor_x = sx / alive_mates;
                    anchor_y = sy / alive_mates;
                }
                bool zone_safe = true;
                for (int e = 3; e < 6; ++e) {
                    if (u[e].alive && u[e].visible && dist_ll(u[e].x, u[e].y, cfg.zone_x, cfg.zone_y) < 26000) {
                        zone_safe = false;
                    }
                }
                // Step onto the rear rim while an ally screens and no enemy is threatening the healer.
                const bool safe_rear_rim = alive_mates > 0 && nearest_ed >= 19000 &&
                    dist_ll(anchor_x, anchor_y, cfg.zone_x, cfg.zone_y) < 22000;
                if ((zone_safe || safe_rear_rim) && dist_ll(anchor_x, anchor_y, cfg.zone_x, cfg.zone_y) < 34000) {
                    goal_x = cfg.zone_x;
                    goal_y = cfg.zone_y - (zone_safe ? 5000 : 11500);
                    my_item_claim = 3;
                } else if (nearest_e >= 0 && nearest_ed < 22000) {
                    i64 away = atan2_mdeg(ps.y - u[nearest_e].y, ps.x - u[nearest_e].x);
                    goal_x = ps.x + tdiv(18000 * cos_mdeg(away), TRIG_SCALE);
                    goal_y = ps.y + tdiv(18000 * sin_mdeg(away), TRIG_SCALE);
                    goal_x = (goal_x * 2 + anchor_x) / 3;
                    goal_y = (goal_y * 2 + imin(anchor_y, -10000LL)) / 3;
                    clamp_pos(cfg, goal_x, goal_y, my_rad, false);
                } else {
                    i64 gx = (anchor_x + cfg.zone_x) / 2;
                    i64 gy = imin(anchor_y - 16000, cfg.zone_y - 11000);
                    if (nearest_e >= 0) {
                        i64 away = atan2_mdeg(anchor_y - u[nearest_e].y, anchor_x - u[nearest_e].x);
                        gx = anchor_x + tdiv(18000 * cos_mdeg(away), TRIG_SCALE);
                        gy = anchor_y + tdiv(18000 * sin_mdeg(away), TRIG_SCALE);
                    }
                    clamp_pos(cfg, gx, gy, my_rad, false);
                    goal_x = gx; goal_y = gy;
                }
            } else if (my_lo.main_w == WEP_SNIPER) {
                // Hold a firing lane on the zone rim when the frontline can screen the dive.
                int closest_blade = -1; i64 closest_bd = 1000000000LL;
                int nearest_e = -1; i64 nearest_ed = 1000000000LL;
                for (int e = 3; e < 6; ++e) {
                    if (u[e].alive && u[e].visible) {
                        i64 d = dist_ll(ps.x, ps.y, u[e].x, u[e].y);
                        if (d < nearest_ed) { nearest_ed = d; nearest_e = e; }
                        if (u[e].main_w == WEP_BLADE && u[e].stun_t == 0 && d < closest_bd) { closest_bd = d; closest_blade = e; }
                    }
                }
                const bool screened = closest_blade >= 0 && std::any_of(u + 1, u + 3, [&](const UnitObs& ally) {
                    const UnitObs& blade = u[closest_blade];
                    return ally.alive && ally.main_w == WEP_BLADE && ally.hp * 3 >= ally.max_hp &&
                           dist_ll(ally.x, ally.y, blade.x, blade.y) < closest_bd &&
                           dist_ll(ally.x, ally.y, ps.x, ps.y) <= 22000;
                });
                const i64 blade_retreat_r = (screened || my_lo.body == BODY_LARGE) ? 11500 : 20000;
                if (closest_blade >= 0 && closest_bd < blade_retreat_r) {
                    i64 away = atan2_mdeg(ps.y - u[closest_blade].y, ps.x - u[closest_blade].x);
                    if ((screened || my_lo.body == BODY_LARGE) && me.hp >= 4800) {
                        // Hold inside the Capture Zone on opposite rim from enemy Blade (never flee outside zone & feed backstabs!)
                        i64 z_away = atan2_mdeg(cfg.zone_y - u[closest_blade].y, cfg.zone_x - u[closest_blade].x);
                        goal_x = cfg.zone_x + tdiv(12500 * cos_mdeg(z_away), TRIG_SCALE);
                        goal_y = cfg.zone_y + tdiv(12500 * sin_mdeg(z_away), TRIG_SCALE);
                        my_item_claim = 3;
                    } else {
                        i64 kx = ps.x + tdiv(16000 * cos_mdeg(away), TRIG_SCALE);
                        i64 ky = ps.y + tdiv(16000 * sin_mdeg(away), TRIG_SCALE);
                        goal_x = (kx * 3 + cfg.zone_x) / 4;
                        goal_y = (ky * 3 + (cfg.zone_y - 11000)) / 4;
                    }
                    clamp_pos(cfg, goal_x, goal_y, my_rad, false);
                    if (my_lo.move_s == MOVE_DASH && ps.cd_move == 0 && closest_bd < 8500 && me.hp < me.max_hp * 58 / 100) {
                        i64 ex, ey;
                        if (sim_dash_endpoint(cfg, ps.x, ps.y, my_rad, away, ex, ey) &&
                            dist_ll(ex, ey, u[closest_blade].x, u[closest_blade].y) > closest_bd + 3500) {
                            want_dash_engage = true; dash_target_dir = away;
                        }
                    }
                } else if (best_e >= 0) {
                    const UnitObs& tg = u[best_e];
                    i64 d = dist_ll(ps.x, ps.y, tg.x, tg.y);
                    bool clear_los = !NavGrid::segment_hits_wall(cfg, ps.x, ps.y, tg.x, tg.y, cfg.rad_sniper);
                    if (d > 74000) {
                        goal_x = tg.x; goal_y = tg.y;
                    } else if (!clear_los) {
                        i64 ang = atan2_mdeg(tg.y - ps.y, tg.x - ps.x);
                        i64 p1 = norm_mdeg(ang + 90000), p2 = norm_mdeg(ang - 90000);
                        i64 x1 = ps.x + tdiv(12000 * cos_mdeg(p1), TRIG_SCALE), y1 = ps.y + tdiv(12000 * sin_mdeg(p1), TRIG_SCALE);
                        i64 x2 = ps.x + tdiv(12000 * cos_mdeg(p2), TRIG_SCALE), y2 = ps.y + tdiv(12000 * sin_mdeg(p2), TRIG_SCALE);
                        clamp_pos(cfg, x1, y1, my_rad, false);
                        clamp_pos(cfg, x2, y2, my_rad, false);
                        if (!NavGrid::segment_hits_wall(cfg, x1, y1, tg.x, tg.y, cfg.rad_sniper)) {
                            goal_x = x1; goal_y = y1;
                        } else if (!NavGrid::segment_hits_wall(cfg, x2, y2, tg.x, tg.y, cfg.rad_sniper)) {
                            goal_x = x2; goal_y = y2;
                        } else {
                            goal_x = cfg.zone_x + 6500;
                            goal_y = cfg.zone_y - 4500;
                        }
                    } else if (my_lo.body == BODY_LARGE) {
                        // Large Sniper holds right flank inside Capture Zone
                        goal_x = cfg.zone_x + (slot_in_team == 0 ? -6500 : 6500);
                        goal_y = cfg.zone_y - 5000;
                        clamp_pos(cfg, goal_x, goal_y, my_rad, false);
                        my_item_claim = 3;
                    } else {
                        // Use the nearer rim to contest or shoot behind cover from the screening Blade.
                        if (zone_owner != 0 || screened || closest_bd > 23000) {
                            goal_x = cfg.zone_x + (slot_in_team == 0 ? -9500 : 9500);
                            goal_y = cfg.zone_y - 9500;
                            my_item_claim = 3;
                        } else {
                            goal_x = cfg.zone_x + (slot_in_team == 0 ? -11500 : 11500);
                            goal_y = cfg.zone_y - 13500;
                        }
                        clamp_pos(cfg, goal_x, goal_y, my_rad, false);
                    }
                } else {
                    if (my_lo.body == BODY_LARGE) {
                        goal_x = cfg.zone_x + 5500; goal_y = cfg.zone_y - 4000; my_item_claim = 3;
                    } else {
                        goal_x = cfg.zone_x + 9500; goal_y = cfg.zone_y - 10500; my_item_claim = 3;
                    }
                }
            } else {
                // CROSSFIRE DUAL-OVERLOAD IN-ZONE FORMATION:
                // Both Energy cannons stand INSIDE Capture Zone on opposite left/right flanks (13000 apart — zero AOE clumping,
                // double capture speed!) and kite enemy Blades cleanly when approached!
                const bool is_right_flank = (slot_in_team == 1);
                my_item_claim = 3;
                goal_x = is_right_flank ? (cfg.zone_x + 6500) : (cfg.zone_x - 6500);
                goal_y = cfg.zone_y - 3000;
                clamp_pos(cfg, goal_x, goal_y, my_rad, false);

                int closest_blade = -1;
                int close_blade_cnt = 0;
                i64 closest_bd = 1000000000LL;
                for (int e = 3; e < 6; ++e) {
                    if (u[e].alive && u[e].visible && u[e].main_w == WEP_BLADE && u[e].stun_t == 0) {
                        i64 d = dist_ll(ps.x, ps.y, u[e].x, u[e].y);
                        if (d < 26000) close_blade_cnt++;
                        if (d < closest_bd) { closest_bd = d; closest_blade = e; }
                    }
                }
                const i64 blade_kite_r = (my_lo.body == BODY_MEDIUM) ? 22000 : 13500;
                if (closest_blade >= 0 && closest_bd < blade_kite_r) {
                    i64 p_away = atan2_mdeg(ps.y - u[closest_blade].y, ps.x - u[closest_blade].x);
                    if (my_lo.body == BODY_LARGE && me.hp >= 5000) {
                        // Large 150-HP Shield Overload Anchor NEVER flees outside Capture Zone vs Blades (stops 1.5x backstab & zone loss!)
                        i64 z_away = atan2_mdeg(cfg.zone_y - u[closest_blade].y, cfg.zone_x - u[closest_blade].x);
                        goal_x = cfg.zone_x + tdiv(13000 * cos_mdeg(z_away), TRIG_SCALE);
                        goal_y = cfg.zone_y + tdiv(13000 * sin_mdeg(z_away), TRIG_SCALE);
                        my_item_claim = 3;
                    } else {
                        i64 kx = ps.x + tdiv(18000 * cos_mdeg(p_away), TRIG_SCALE);
                        i64 ky = ps.y + tdiv(18000 * sin_mdeg(p_away), TRIG_SCALE);
                        goal_x = kx; goal_y = ky;
                    }
                    clamp_pos(cfg, goal_x, goal_y, my_rad, false);
                    if (my_lo.move_s == MOVE_DASH && ps.cd_move == 0 && closest_bd < 8500 && me.hp < me.max_hp * 58 / 100) {
                        i64 ex, ey;
                        if (sim_dash_endpoint(cfg, ps.x, ps.y, my_rad, p_away, ex, ey) &&
                            dist_ll(ex, ey, u[closest_blade].x, u[closest_blade].y) > closest_bd + 3500) {
                            want_dash_engage = true;
                            dash_target_dir = p_away;
                        }
                    }
                } else if (best_e >= 0) {
                    const UnitObs& tg = u[best_e];
                    i64 d = dist_ll(ps.x, ps.y, tg.x, tg.y);
                    if (d > 42000 && in_zone_pos(cfg, ps.x, ps.y, my_rad)) {
                        i64 ang = atan2_mdeg(tg.y - cfg.zone_y, tg.x - cfg.zone_x);
                        goal_x = cfg.zone_x + tdiv(15500 * cos_mdeg(ang), TRIG_SCALE);
                        goal_y = cfg.zone_y + tdiv(15500 * sin_mdeg(ang), TRIG_SCALE);
                        clamp_pos(cfg, goal_x, goal_y, my_rad, false);
                    } else if (d <= 46000 && NavGrid::segment_hits_wall(cfg, ps.x, ps.y, tg.x, tg.y, cfg.rad_energy)) {
                        i64 ang = atan2_mdeg(tg.y - cfg.zone_y, tg.x - cfg.zone_x);
                        i64 perp1 = norm_mdeg(ang + 60000);
                        i64 perp2 = norm_mdeg(ang - 60000);
                        i64 x1 = cfg.zone_x + tdiv(14000 * cos_mdeg(perp1), TRIG_SCALE);
                        i64 y1 = cfg.zone_y + tdiv(14000 * sin_mdeg(perp1), TRIG_SCALE);
                        i64 x2 = cfg.zone_x + tdiv(14000 * cos_mdeg(perp2), TRIG_SCALE);
                        i64 y2 = cfg.zone_y + tdiv(14000 * sin_mdeg(perp2), TRIG_SCALE);
                        if (!NavGrid::segment_hits_wall(cfg, x1, y1, tg.x, tg.y, cfg.rad_energy)) {
                            goal_x = x1; goal_y = y1;
                        } else if (!NavGrid::segment_hits_wall(cfg, x2, y2, tg.x, tg.y, cfg.rad_energy)) {
                            goal_x = x2; goal_y = y2;
                        }
                        clamp_pos(cfg, goal_x, goal_y, my_rad, false);
                    }
                }
            }
        }

        if (!going_item && !intercepting_death && !fleeing_death)
            sparring::repair_zone_anchor(cfg, my_rad, goal_x, goal_y);

        // -----------------------------------------------------------------
        // 8. Water-Crossing / Rollout / Engage Dash
        // -----------------------------------------------------------------
        if (!decided && ps.cd_move == 0) {
            if (my_lo.move_s == MOVE_DASH) {
                if (want_dash_engage) {
                    chosen.kind = ACT_MOVE_SKILL;
                    chosen.arg0 = dash_target_dir;
                    decided = true;
                } else if (my_lo.body != BODY_LARGE) {
                    // Check if dashing directly toward goal crosses water cleanly (huge shortcut for SP/HP items & mid rollout!)
                    i64 d_goal = dist_ll(ps.x, ps.y, goal_x, goal_y);
                    if (!decided && d_goal >= 12000 && (going_item || t < 150 || intercepting_death)) {
                        i64 direct_d = atan2_mdeg(goal_y - ps.y, goal_x - ps.x);
                        i64 ex, ey;
                        // Check if midpoint hits water and endpoint lands across!
                        i64 mx = ps.x + tdiv(3000 * cos_mdeg(direct_d), TRIG_SCALE);
                        i64 my = ps.y + tdiv(3000 * sin_mdeg(direct_d), TRIG_SCALE);
                        bool crosses_water = in_water(cfg, mx, my, my_rad) &&
                                             !NavGrid::segment_hits_wall(cfg, ps.x, ps.y, ps.x + tdiv(6000 * cos_mdeg(direct_d), TRIG_SCALE),
                                                                         ps.y + tdiv(6000 * sin_mdeg(direct_d), TRIG_SCALE), my_rad);
                        if (crosses_water && sim_dash_endpoint(cfg, ps.x, ps.y, my_rad, direct_d, ex, ey) &&
                            dist_ll(ex, ey, goal_x, goal_y) + 4200 < d_goal) {
                            chosen.kind = ACT_MOVE_SKILL;
                            chosen.arg0 = direct_d;
                            decided = true;
                        } else if (t < 80 && d_goal > 35000 && ps.spawn_haste_t == 0) {
                            // Fast rollout at start of match (don't break spawn haste after respawn!)
                            i64 nd = nav.find_next_dir(cfg, ps.x, ps.y, goal_x, goal_y, my_rad, true);
                            if (sim_dash_endpoint(cfg, ps.x, ps.y, my_rad, nd, ex, ey) &&
                                dist_ll(ps.x, ps.y, ex, ey) >= 4800) {
                                chosen.kind = ACT_MOVE_SKILL;
                                chosen.arg0 = nd;
                                decided = true;
                            }
                        }
                    }
                } else if (t < 60 && dist_ll(ps.x, ps.y, goal_x, goal_y) > 40000 && ps.spawn_haste_t == 0) {
                    // Large Tank opening rollout dash to reach zone first!
                    i64 nd = nav.find_next_dir(cfg, ps.x, ps.y, goal_x, goal_y, my_rad, true);
                    i64 ex, ey;
                    if (sim_dash_endpoint(cfg, ps.x, ps.y, my_rad, nd, ex, ey) &&
                        dist_ll(ps.x, ps.y, ex, ey) >= 4800) {
                        chosen.kind = ACT_MOVE_SKILL;
                        chosen.arg0 = nd;
                        decided = true;
                    }
                }
            }
        }

        // -----------------------------------------------------------------
        // 9. Movement with NavGrid + 16-Dir Safety Steering
        // -----------------------------------------------------------------
        if (!decided) {
            i64 spd_pm = 1000;
            i64 mdir = choose_best_move_dir(cfg, nav, ps, my_rad, my_lo.body, u, projs,
                                            goal_x, goal_y, ignore_melee_spacing, spd_pm);
            chosen.kind = ACT_MOVE;
            chosen.arg0 = mdir;
            chosen.arg1 = spd_pm;
            decided = true;
        }

        // Pack zero-delay team MSG (0..255)
        i64 out_msg = 0;
        if (best_e >= 3 && best_e <= 5) out_msg |= (best_e - 2); // 1..3
        out_msg |= (my_item_claim & 3) << 2;
        if (my_sos) out_msg |= 16;
        if (my_ulting) out_msg |= 32;
        chosen.msg = out_msg;

        // Shift our 3-tick delay queue
        last_executed_kind = delay_q[0].kind;
        delay_q[0] = delay_q[1];
        delay_q[1] = delay_q[2];
        delay_q[2] = chosen;

        std::cout << chosen.kind << ' ' << chosen.arg0 << ' ' << chosen.arg1 << ' '
                  << chosen.arg2 << ' ' << chosen.msg << '\n' << std::flush;
    }
    return 0;
}
