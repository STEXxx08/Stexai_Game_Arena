// HexArena 3v3 Solo Submission - Adaptive Tactician AI (v7)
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

inline i64 dist2(i64 x0, i64 y0, i64 x1, i64 y1) {
    const i64 dx = x1 - x0, dy = y1 - y0;
    return dx * dx + dy * dy;
}

inline i64 dist_i(i64 x0, i64 y0, i64 x1, i64 y1) {
    return isqrt(dist2(x0, y0, x1, y1));
}

inline i64 body_radius(int body) {
    return body == BODY_LARGE ? 1500 : (body == BODY_MEDIUM ? 1000 : 600);
}

inline bool is_point_legal(const Config& cfg, i64 x, i64 y, i64 rad, bool allow_water) {
    if (!NavGrid::inside_hex(cfg, x, y, rad)) return false;
    for (const Rect& w : cfg.walls) {
        if (x >= w.x0 - (rad - 1) && x <= w.x1 + (rad - 1) &&
            y >= w.y0 - (rad - 1) && y <= w.y1 + (rad - 1)) {
            return false;
        }
    }
    if (!allow_water) {
        for (const Rect& wt : cfg.waters) {
            if (x >= wt.x0 - (rad - 1) && x <= wt.x1 + (rad - 1) &&
                y >= wt.y0 - (rad - 1) && y <= wt.y1 + (rad - 1)) {
                return false;
            }
        }
    }
    return true;
}

inline bool in_any_water_pt(const Config& cfg, i64 x, i64 y, i64 rad) {
    for (const Rect& wt : cfg.waters) {
        if (x >= wt.x0 - (rad - 1) && x <= wt.x1 + (rad - 1) &&
            y >= wt.y0 - (rad - 1) && y <= wt.y1 + (rad - 1)) {
            return true;
        }
    }
    return false;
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

inline void clamp_point(const Config& cfg, i64& x, i64& y, i64 rad, bool allow_water) {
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

inline i64 seg_pt_dist2(i64 x0, i64 y0, i64 x1, i64 y1, i64 cx, i64 cy) {
    return Game::seg_circle_dist2(x0, y0, x1, y1, cx, cy);
}

inline bool bullet_path_clear(const Config& cfg, i64 sx, i64 sy, i64 x1, i64 y1, i64 rad) {
    if (!NavGrid::inside_hex(cfg, x1, y1, rad)) return false;
    return !NavGrid::segment_hits_wall(cfg, sx, sy, x1, y1, rad);
}

inline bool in_zone_pt(const Config& cfg, i64 x, i64 y, i64 rad, i64 margin = 0) {
    const i64 reach = imax(0LL, cfg.zone_r + rad - 100 - margin);
    return dist2(x, y, cfg.zone_x, cfg.zone_y) <= reach * reach;
}

// ------------------------------------------------------------------ BP & Loadouts

Loadout make_init_loadout(int slot_in_team) {
    if (slot_in_team == 0) {
        return {BODY_LARGE, WEP_ENERGY, WEP_STAFF, MOVE_DASH, DEF_GROWTH, ULT_DEATH, true};
    }
    if (slot_in_team == 1) {
        return {BODY_MEDIUM, WEP_SNIPER, WEP_ENERGY, MOVE_DASH, DEF_SHIELD, ULT_LASER, true};
    }
    return {BODY_SMALL, WEP_STAFF, WEP_ENERGY, MOVE_DASH, DEF_DEFLECT, ULT_BLESS, true};
}

Loadout choose_bp_swap(
    int slot_in_team,
    i64 round_idx,
    i64 prev_my_score,
    i64 prev_opp_score,
    const Loadout init_los[6],
    const i64 team_msgs[3]
) {
    int vis_to_canon[3] = {slot_in_team, -1, -1};
    bool all_ours = true;
    int seen_mask = (1 << slot_in_team);
    for (int i = 1; i <= 2; ++i) {
        if ((team_msgs[i] & 0xFC) == 0xA0) {
            int s = int(team_msgs[i] & 3);
            if (s >= 0 && s < 3 && !(seen_mask & (1 << s))) {
                vis_to_canon[i] = s;
                seen_mask |= (1 << s);
            } else {
                all_ours = false;
            }
        } else {
            all_ours = false;
        }
    }
    if (!all_ours || seen_mask != 7) {
        return init_los[0];
    }

    Loadout team_lo[3]{};
    for (int i = 0; i < 3; ++i) team_lo[vis_to_canon[i]] = init_los[i];
    const Loadout* opp_lo = &init_los[3];

    int opp_blades = 0, opp_snipers = 0, opp_energies = 0, opp_staffs = 0;
    int opp_smalls = 0, opp_larges = 0, opp_deaths = 0, opp_phantoms = 0, opp_deflects = 0;
    for (int i = 0; i < 3; ++i) {
        if (opp_lo[i].main_w == WEP_BLADE) ++opp_blades;
        if (opp_lo[i].main_w == WEP_SNIPER) ++opp_snipers;
        if (opp_lo[i].main_w == WEP_ENERGY) ++opp_energies;
        if (opp_lo[i].main_w == WEP_STAFF) ++opp_staffs;
        if (opp_lo[i].body == BODY_SMALL) ++opp_smalls;
        if (opp_lo[i].body == BODY_LARGE) ++opp_larges;
        if (opp_lo[i].ult_s == ULT_DEATH) ++opp_deaths;
        if (opp_lo[i].ult_s == ULT_PHANTOM) ++opp_phantoms;
        if (opp_lo[i].def_s == DEF_DEFLECT) ++opp_deflects;
    }

    int swap_slot = -1;
    Loadout target_lo = team_lo[slot_in_team];

    Loadout phantom_killer{BODY_MEDIUM, WEP_BLADE, WEP_ENERGY, MOVE_STEALTH, DEF_SHIELD, ULT_PHANTOM, true};
    Loadout stealth_sniper{BODY_MEDIUM, WEP_SNIPER, WEP_STAFF, MOVE_STEALTH, DEF_SHIELD, ULT_LASER, true};
    Loadout dash_staff_sniper{BODY_MEDIUM, WEP_SNIPER, WEP_STAFF, MOVE_DASH, DEF_SHIELD, ULT_LASER, true};
    Loadout tank_deflect{BODY_LARGE, WEP_ENERGY, WEP_STAFF, MOVE_DASH, DEF_DEFLECT, ULT_DEATH, true};

    // Counter 1: Low-Deflect nimble smalls (strong_ranged) -> Phantom Blade assassin
    if (opp_blades == 0 && opp_smalls >= 2 && opp_energies >= 2 && opp_snipers == 0 && opp_deflects <= 1 && team_lo[1] != phantom_killer) {
        swap_slot = 1;
        target_lo = phantom_killer;
    }
    // Counter 2: Enemy has Sniper, Phantom+Death, or high-Deflect multi-Small comp (p11, p7, p6, strong_sniper, strong_balanced)
    else if ((opp_snipers >= 1 || (opp_phantoms >= 1 && opp_deaths >= 1) || (opp_blades == 0 && opp_smalls >= 2)) &&
             opp_blades <= 1 && team_lo[1] != stealth_sniper) {
        swap_slot = 1;
        target_lo = stealth_sniper;
    }
    // Counter 3: Double+ Blade rushers -> keep Tank Growth + give Sniper Dash+Staff sustain
    else if (opp_blades >= 2 && team_lo[1] != dash_staff_sniper) {
        swap_slot = 1;
        target_lo = dash_staff_sniper;
    }
    // Counter 4: Against multi-Sniper (p11 / p7 / p1), follow up by swapping Tank to Deflect in Round 1+
    else if (opp_snipers >= 2 && team_lo[0].def_s != DEF_DEFLECT) {
        swap_slot = 0;
        target_lo = tank_deflect;
    }
    // Series adaptation on loss
    else if (round_idx >= 1 && prev_my_score >= 0 && prev_my_score <= prev_opp_score) {
        if (opp_snipers >= 2 && team_lo[2].body == BODY_SMALL) {
            swap_slot = 2;
            target_lo = {BODY_LARGE, WEP_SNIPER, WEP_STAFF, MOVE_HASTE, DEF_GROWTH, ULT_BLESS, true};
        } else if (opp_snipers >= 1 && team_lo[0].def_s != DEF_DEFLECT) {
            swap_slot = 0;
            target_lo = tank_deflect;
        } else if (opp_phantoms >= 1 && team_lo[2].def_s != DEF_SHIELD) {
            swap_slot = 2;
            target_lo = {BODY_SMALL, WEP_STAFF, WEP_ENERGY, MOVE_DASH, DEF_SHIELD, ULT_BLESS, true};
        } else if (opp_blades >= 2 && team_lo[0].def_s != DEF_DEFLECT) {
            swap_slot = 0;
            target_lo = tank_deflect;
        }
    }

    if (swap_slot == slot_in_team) return target_lo;
    return init_los[0];
}

// ------------------------------------------------------------------ Self Future Projection (3 ticks)

struct SelfState {
    i64 x = 0, y = 0, dir = 0;
    i64 hp = 0, max_hp = 0, shield = 0, sp = 0;
    i64 stun_t = 0, windup_t = 0, recovery_t = 0, dash_t = 0, laser_t = 0;
    int windup_kind = 0;
    i64 windup_arg0 = 0;
    i64 deflect_t = 0, deflect_dir = 0, deflect_delay_t = 0;
    i64 invuln_t = 0, unstop_t = 0, stealth_t = 0, bless_t = 0;
    i64 cd_main = 0, cd_sub = 0, cd_gcd = 0, cd_skill = 0, cd_move = 0, cd_def = 0;
    i64 slow_t = 0, slow_pct = 0, spawn_haste_t = 0, haste_t = 0, phantom_t = 0;
    i64 overload_t = 0, empower_blade_t = 0, double_ready_t = 0, double_fire_cd = 0;
    bool double_armed = false;
    i64 double_aim_dir = 0;
    i64 dash_dx = 0, dash_dy = 0;
    i64 laser_dir = 0;
    bool windup_empowered = false;
    i64 double_charge_k = 0;
    i64 dash_slow_immune_t = 0;
};

struct BotTracker {
    Config cfg;
    NavGrid nav;
    Loadout los[6]{};
    int slot_in_team = 0;
    int team_idx = 0;

    std::array<Action, INPUT_DELAY> sent_q{};
    int q_head = 0;

    bool has_prev[6]{};
    i64 prev_x[6]{}, prev_y[6]{};
    i64 vx[6]{}, vy[6]{};
    i64 last_seen_t[6]{};
    i64 prev_slow_t = 0;
    i64 est_slow_pct = 0;

    void init(const Config& c, int tm, int sl, const Loadout l[6]) {
        cfg = c;
        team_idx = tm;
        slot_in_team = sl;
        for (int i = 0; i < 6; ++i) los[i] = l[i];
        nav.build(cfg);
    }

    void update_velocities(const Obs& o) {
        for (int i = 0; i < 6; ++i) {
            const UnitObs& u = o.units[i];
            if (!u.alive || !u.visible) {
                has_prev[i] = false;
                vx[i] = vy[i] = 0;
                continue;
            }
            if (has_prev[i] && o.t == last_seen_t[i] + 1) {
                i64 dx = u.x - prev_x[i];
                i64 dy = u.y - prev_y[i];
                if (dx * dx + dy * dy > 3000LL * 3000LL) {
                    vx[i] = vy[i] = 0;
                } else {
                    vx[i] = (vx[i] + dx * 2) / 3;
                    vy[i] = (vy[i] + dy * 2) / 3;
                }
            } else {
                vx[i] = vy[i] = 0;
            }
            prev_x[i] = u.x;
            prev_y[i] = u.y;
            last_seen_t[i] = o.t;
            has_prev[i] = true;
        }
        const UnitObs& me = o.units[0];
        if (me.slow_t == 0) est_slow_pct = 0;
        else if (me.slow_t > prev_slow_t) est_slow_pct = 25;
        prev_slow_t = me.slow_t;
    }

    SelfState make_self_from_obs(const Obs& o) const {
        const UnitObs& me = o.units[0];
        SelfState s;
        s.x = me.x; s.y = me.y; s.dir = me.dir;
        s.hp = me.hp; s.max_hp = me.max_hp; s.shield = me.shield; s.sp = me.sp;
        s.stun_t = me.stun_t; s.windup_t = me.windup_t; s.recovery_t = me.recovery_t;
        s.dash_t = me.dash_t; s.laser_t = me.laser_t;
        s.windup_kind = me.windup_kind; s.windup_arg0 = me.windup_arg0;
        s.deflect_t = me.deflect_t; s.deflect_dir = me.deflect_dir;
        s.invuln_t = me.invuln_t; s.unstop_t = me.unstop_t;
        s.stealth_t = me.stealth_t; s.bless_t = me.bless_t;
        s.cd_main = me.cd_main; s.cd_sub = me.cd_sub; s.cd_gcd = me.cd_gcd;
        s.cd_skill = me.cd_skill; s.cd_move = me.cd_move; s.cd_def = me.cd_def;
        s.slow_t = me.slow_t; s.slow_pct = est_slow_pct;
        s.spawn_haste_t = me.spawn_haste_t; s.haste_t = me.haste_t; s.phantom_t = me.phantom_t;
        s.overload_t = me.overload_t; s.empower_blade_t = me.empower_blade_t;
        s.double_ready_t = me.double_ready_t; s.double_fire_cd = me.double_fire_cd;
        s.laser_dir = me.dir;
        s.double_aim_dir = me.dir;
        if (s.dash_t > 0) {
            s.dash_dx = tdiv(1500 * cos_mdeg(s.dir), TRIG_SCALE);
            s.dash_dy = tdiv(1500 * sin_mdeg(s.dir), TRIG_SCALE);
        }
        return s;
    }

    void sim_one_tick_self(SelfState& s, const Action& act, const Loadout& lo) const {
        if (s.cd_main > 0) --s.cd_main;
        if (s.cd_sub > 0) --s.cd_sub;
        if (s.cd_gcd > 0) --s.cd_gcd;
        if (s.cd_skill > 0) --s.cd_skill;
        if (s.cd_move > 0) --s.cd_move;
        if (s.cd_def > 0) --s.cd_def;

        if (s.slow_t > 0) { --s.slow_t; if (s.slow_t == 0) s.slow_pct = 0; }
        if (s.spawn_haste_t > 0) --s.spawn_haste_t;
        if (s.haste_t > 0) --s.haste_t;
        if (s.stealth_t > 0) --s.stealth_t;
        if (s.invuln_t > 0) --s.invuln_t;
        if (s.unstop_t > 0) --s.unstop_t;
        if (s.dash_slow_immune_t > 0) --s.dash_slow_immune_t;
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
            --s.deflect_delay_t;
            if (s.deflect_delay_t == 0) { s.deflect_t = 12; s.deflect_dir = s.dir; }
        } else if (s.deflect_t > 0) {
            --s.deflect_t; s.deflect_dir = s.dir;
        }

        if (s.laser_t > 0) {
            --s.laser_t;
            if (act.kind == ACT_ULT) {
                const i64 diff = angle_diff_mdeg(s.laser_dir, act.arg0);
                s.laser_dir = norm_mdeg(s.laser_dir + iclamp(diff, -200, 200));
                s.dir = s.laser_dir;
            }
        }

        const i64 rad = body_radius(lo.body);
        if (s.dash_t > 0) {
            s.x += s.dash_dx; s.y += s.dash_dy;
            clamp_point(cfg, s.x, s.y, rad, true);
            --s.dash_t;
            if (s.dash_t == 0) {
                s.dash_slow_immune_t = 11; s.slow_t = 0; s.slow_pct = 0;
                clamp_point(cfg, s.x, s.y, rad, false);
            }
            return;
        }

        if (s.windup_t > 0) {
            if (s.windup_kind == 3 || s.windup_kind == 4) {
                const i64 expect_act = (s.windup_kind == 3) ? ACT_PRIMARY : ACT_SECONDARY;
                if (act.kind == expect_act) {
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
                            s.double_fire_cd = 6; s.double_charge_k = k; s.double_armed = false; s.double_aim_dir = s.dir;
                        }
                        s.windup_t = 0; s.windup_kind = 0; s.windup_empowered = false; s.recovery_t = 4;
                    }
                    return;
                } else if (act.kind == ACT_NONE) {
                    --s.windup_t;
                    if (s.windup_t == 0) {
                        if (s.windup_kind == 3 && s.windup_empowered) {
                            s.double_fire_cd = 6; s.double_charge_k = 8; s.double_armed = false; s.double_aim_dir = s.dir;
                        }
                        s.windup_kind = 0; s.windup_empowered = false; s.recovery_t = 4;
                    }
                    return;
                } else {
                    if (s.windup_kind == 3) s.cd_main = imax(0LL, s.cd_main - 20);
                    else s.cd_sub = imax(0LL, s.cd_sub - 40);
                    s.windup_t = 0; s.windup_kind = 0; s.windup_empowered = false;
                }
            } else {
                if (s.windup_kind == 1 || s.windup_kind == 2) {
                    const i64 expect_act = (s.windup_kind == 1) ? ACT_PRIMARY : ACT_SECONDARY;
                    if (act.kind == expect_act) {
                        const i64 diff = angle_diff_mdeg(s.windup_arg0, norm_mdeg(act.arg0));
                        s.windup_arg0 = norm_mdeg(s.windup_arg0 + iclamp(diff, -60000, 60000));
                        s.dir = s.windup_arg0;
                    }
                }
                --s.windup_t;
                if (s.windup_t == 0) {
                    const int wk = s.windup_kind;
                    s.windup_kind = 0; s.windup_empowered = false;
                    if (wk == 6) { s.laser_t = 60; s.laser_dir = s.windup_arg0; }
                    else if (wk == 1 || wk == 2 || wk == 5) s.recovery_t = 4;
                }
                return;
            }
        }

        bool double_consumed = false;
        if (s.double_fire_cd > 0) {
            if (in_stun || s.laser_t > 0) {
                s.double_fire_cd = 0; s.double_armed = false;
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
                    s.double_fire_cd = 0; s.double_armed = false;
                }
                if (s.double_fire_cd == 0) {
                    if (s.double_armed) {
                        s.stealth_t = 0; s.spawn_haste_t = 0;
                        s.dir = s.double_aim_dir; s.recovery_t = 4;
                        double_consumed = true;
                    }
                    s.double_armed = false;
                }
            }
        }
        if (double_consumed) return;
        if (in_stun || in_rec || s.laser_t > 0) return;

        if (act.kind == ACT_NONE) return;
        if (act.kind != ACT_MOVE) { s.stealth_t = 0; s.spawn_haste_t = 0; }
        if (act.kind == ACT_MOVE) {
            const i64 d = norm_mdeg(act.arg0);
            s.dir = d;
            i64 spd = body_base_speed(lo.body);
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
            clamp_point(cfg, s.x, s.y, rad, false);
        } else if (act.kind == ACT_PRIMARY || act.kind == ACT_SECONDARY) {
            const bool is_main = (act.kind == ACT_PRIMARY);
            const int w = is_main ? lo.main_w : lo.sub_w;
            if ((is_main ? s.cd_main : s.cd_sub) > 0 || s.cd_gcd > 0) return;
            const int mult = is_main ? 1 : 2;
            s.cd_gcd = cfg.weapon_gcd;
            if (w == WEP_ENERGY) {
                const bool over = (is_main && s.overload_t > 0);
                const i64 cd = over ? ENERGY_BOLT_OVERLOAD_CD : ENERGY_BOLT_PRIMARY_CD * mult;
                if (is_main) s.cd_main = cd; else s.cd_sub = cd;
                s.recovery_t = over ? 1 : 2; s.dir = norm_mdeg(act.arg0);
            } else if (w == WEP_SNIPER) {
                if (is_main) s.cd_main = 50; else s.cd_sub = 100;
                s.windup_t = 16; s.windup_kind = is_main ? 3 : 4;
                s.dir = norm_mdeg(act.arg0); s.windup_arg0 = s.dir;
                s.windup_empowered = (is_main && s.double_ready_t > 0);
                if (s.windup_empowered) s.double_ready_t = 0;
            } else if (w == WEP_BLADE) {
                if (is_main) s.cd_main = 36; else s.cd_sub = 72;
                s.windup_t = 4; s.windup_kind = is_main ? 1 : 2;
                s.dir = norm_mdeg(act.arg0); s.windup_arg0 = s.dir;
                s.windup_empowered = (is_main && s.empower_blade_t > 0);
                if (s.windup_empowered) s.empower_blade_t = 0;
            } else if (w == WEP_STAFF) {
                if (is_main) s.cd_main = 50; else s.cd_sub = 100;
                s.recovery_t = 4;
            }
        } else if (act.kind == ACT_SKILL) {
            if (s.cd_skill > 0) return;
            if (lo.main_w == WEP_ENERGY) { s.cd_skill = 240; s.overload_t = ENERGY_OVERLOAD_TICKS; }
            else if (lo.main_w == WEP_SNIPER) { s.cd_skill = 160; s.double_ready_t = 80; }
            else if (lo.main_w == WEP_BLADE) { s.cd_skill = 160; s.empower_blade_t = 60; }
            else if (lo.main_w == WEP_STAFF) { s.cd_skill = 200; s.windup_t = 10; s.windup_kind = 5; }
        } else if (act.kind == ACT_MOVE_SKILL) {
            if (s.cd_move > 0) return;
            s.slow_t = 0; s.slow_pct = 0;
            if (lo.move_s == MOVE_DASH) {
                const i64 d = norm_mdeg(act.arg0);
                s.dir = d; s.cd_move = 240; s.dash_t = 4;
                s.dash_dx = tdiv(1500 * cos_mdeg(d), TRIG_SCALE);
                s.dash_dy = tdiv(1500 * sin_mdeg(d), TRIG_SCALE);
                s.x += s.dash_dx; s.y += s.dash_dy;
                clamp_point(cfg, s.x, s.y, rad, true);
                --s.dash_t;
            } else if (lo.move_s == MOVE_STEALTH) { s.cd_move = 420; s.stealth_t = 80; }
            else if (lo.move_s == MOVE_HASTE) { s.cd_move = 360; s.haste_t = 100; }
        } else if (act.kind == ACT_DEF_SKILL) {
            if (s.cd_def > 0) return;
            if (lo.def_s == DEF_DEFLECT) {
                s.cd_def = 320; s.dir = norm_mdeg(act.arg0); s.deflect_dir = s.dir; s.deflect_delay_t = 2;
            } else if (lo.def_s == DEF_SHIELD) { s.cd_def = 480; }
            else if (lo.def_s == DEF_GROWTH) { s.cd_def = 540; }
        } else if (act.kind == ACT_ULT) {
            if (s.sp < cfg.sp_max) return;
            if (lo.ult_s == ULT_LASER) {
                s.sp = 0; s.windup_t = 20; s.windup_kind = 6;
                s.dir = norm_mdeg(act.arg0); s.windup_arg0 = s.dir;
            } else if (lo.ult_s == ULT_DEATH) { s.sp = 0; s.windup_t = 20; s.windup_kind = 7; }
            else if (lo.ult_s == ULT_PHANTOM) { s.sp = 0; s.windup_t = 15; s.windup_kind = 8; }
            else if (lo.ult_s == ULT_BLESS) { s.sp = 0; }
        }
    }

    SelfState predict_self_at_exec(const Obs& o) const {
        SelfState s = make_self_from_obs(o);
        const Loadout& lo = los[0];
        if (o.t < 3) {
            for (i64 k = 0; k < o.t; ++k) {
                int idx = (q_head - int(o.t - k) + INPUT_DELAY) % INPUT_DELAY;
                sim_one_tick_self(s, sent_q[idx], lo);
            }
            for (i64 k = o.t; k < 3; ++k) sim_one_tick_self(s, Action{}, lo);
        } else {
            for (int k = 0; k < INPUT_DELAY; ++k) {
                int idx = (q_head + k) % INPUT_DELAY;
                sim_one_tick_self(s, sent_q[idx], lo);
            }
        }
        return s;
    }

    void record_sent(const Action& a) {
        sent_q[q_head] = a;
        q_head = (q_head + 1) % INPUT_DELAY;
    }

    void predict_enemy_pos(int vis_slot, i64 dt, i64& ox, i64& oy, const Obs& o, i64 lead_scale_pct = 50, i64 max_lead = 3500) const {
        const UnitObs& eu = o.units[vis_slot];
        ox = eu.x; oy = eu.y;
        if (!eu.alive || !eu.visible) return;
        if (eu.dash_t > 0) {
            const i64 d_ticks = imin(dt, eu.dash_t);
            ox += tdiv(1500 * d_ticks * cos_mdeg(eu.dir), TRIG_SCALE);
            oy += tdiv(1500 * d_ticks * sin_mdeg(eu.dir), TRIG_SCALE);
            clamp_point(cfg, ox, oy, body_radius(los[vis_slot].body), false);
            return;
        }
        const i64 frozen = imax(eu.stun_t, imax(eu.windup_t, imax(eu.recovery_t, eu.laser_t)));
        const i64 move_dt = imax(0LL, dt - frozen);
        if (move_dt > 0) {
            i64 dx = tdiv(vx[vis_slot] * move_dt * lead_scale_pct, 100);
            i64 dy = tdiv(vy[vis_slot] * move_dt * lead_scale_pct, 100);
            clamp_len(dx, dy, max_lead);
            ox += dx;
            oy += dy;
            clamp_point(cfg, ox, oy, body_radius(los[vis_slot].body), false);
        }
    }

    bool solve_proj_aim(int vis_slot, i64 launch_delay, i64 spd, i64 max_range, i64 proj_rad,
                        i64 sx, i64 sy, i64 my_rad, const Obs& o, i64& out_dir, i64& out_hit_dist,
                        bool is_energy = false) const {
        const UnitObs& eu = o.units[vis_slot];
        if (!eu.alive || !eu.visible) return false;
        const i64 e_rad = body_radius(los[vis_slot].body);
        const i64 cur_d = dist_i(sx, sy, eu.x, eu.y);

        if (cur_d > max_range + my_rad + e_rad + 2000) return false;

        const bool frozen = (eu.stun_t > 2 || eu.windup_t > 2 || eu.laser_t > 2);
        const i64 evx = vx[vis_slot], evy = vy[vis_slot];
        const i64 v2 = evx * evx + evy * evy;
        const i64 dx_me = eu.x - sx, dy_me = eu.y - sy;
        const i64 v_rad_away = (cur_d > 0) ? tdiv(evx * dx_me + evy * dy_me, cur_d) : 0;

        // Filter out low-hit long pokes against fast nimble Small dodgers
        if (is_energy && !frozen && los[vis_slot].body == BODY_SMALL && v2 > 360LL * 360LL) {
            const i64 small_cap = (v_rad_away < -150) ? 45000 : 39000;
            if (cur_d > small_cap) return false;
        }

        const i64 lead_pct = frozen ? 100 : (is_energy ? (los[vis_slot].body == BODY_SMALL ? 66 : 90) : 72);
        const i64 max_lead = is_energy ? (los[vis_slot].body == BODY_SMALL ? 7500 : 11500) : 6500;

        i64 px = eu.x, py = eu.y;
        i64 tau = 0;
        for (int it = 0; it < 3; ++it) {
            const i64 total_dt = launch_delay + tau;
            const i64 eff_dt = (!is_energy || total_dt <= 11) ? total_dt : (11 + tdiv((total_dt - 11) * 55, 100));
            predict_enemy_pos(vis_slot, eff_dt, px, py, o, lead_pct, max_lead);
            const i64 d_it = dist_i(sx, sy, px, py);
            tau = imax(0LL, (d_it - my_rad - 100 - e_rad) / imax(1LL, spd));
        }
        const i64 d = dist_i(sx, sy, px, py);
        const i64 total_dt = launch_delay + tau;
        const i64 est_arrive_d = imax(d, cur_d + (v_rad_away > 0 ? tdiv(v_rad_away * total_dt * 75, 100) : 0));
        const i64 reach_cap = my_rad + 100 + max_range + e_rad + proj_rad - 100 - 1200;
        if (d > reach_cap || est_arrive_d > reach_cap) return false;

        const i64 aim = atan2_mdeg(py - sy, px - sx);
        const i64 bx = sx + tdiv((my_rad + 100) * cos_mdeg(aim), TRIG_SCALE);
        const i64 by = sy + tdiv((my_rad + 100) * sin_mdeg(aim), TRIG_SCALE);
        const i64 los_pad = is_energy ? 120 : 150;
        if (!bullet_path_clear(cfg, sx, sy, px, py, proj_rad + los_pad)) {
            if (!frozen) return false;
            const i64 aim0 = atan2_mdeg(eu.y - sy, eu.x - sx);
            if (!bullet_path_clear(cfg, sx, sy, eu.x, eu.y, proj_rad + los_pad)) return false;
            const i64 est_cur = cur_d + (v_rad_away > 0 ? tdiv(v_rad_away * (launch_delay + tau) * 75, 100) : 0);
            if (cur_d > reach_cap || est_cur > reach_cap) return false;
            out_dir = aim0; out_hit_dist = cur_d; return true;
        }
        if (NavGrid::segment_hits_wall(cfg, sx, sy, bx, by, proj_rad)) return false;
        out_dir = aim; out_hit_dist = d; return true;
    }
};

// ------------------------------------------------------------------ Tactical Decision

struct DecisionEngine {
    BotTracker& bt;

    int pick_focus_enemy(const Obs& o, const SelfState& s) const {
        const i64 sx = s.x, sy = s.y;
        int best_e = -1;
        i64 best_score = -1000000000LL;
        for (int e = 3; e < 6; ++e) {
            const UnitObs& eu = o.units[e];
            if (!eu.alive || !eu.visible) continue;
            const i64 d = dist_i(sx, sy, eu.x, eu.y);
            const i64 ehp = eu.hp + eu.shield;
            i64 sc = 0;
            sc += (16000 - imin(16000LL, ehp)) * 3;
            sc += eu.bounty * 2500;
            if (in_zone_pt(bt.cfg, eu.x, eu.y, body_radius(bt.los[e].body))) sc += 5000;
            if (bt.los[e].main_w == WEP_STAFF) sc += 3000;
            if (bt.los[e].main_w == WEP_SNIPER) sc += 2500;
            if (bt.los[e].main_w == WEP_BLADE && d <= 22000) sc += 5500;
            if (eu.stun_t > 0) sc += 6000;
            if (eu.invuln_t > 0 || eu.bless_t > 0) sc -= 14000;
            if (eu.deflect_t > 0) sc -= 3500;
            if (eu.shield <= 0 && iabs(angle_diff_mdeg(eu.dir, atan2_mdeg(eu.y - sy, eu.x - sx))) <= 55000) sc += 2500;
            if (NavGrid::segment_hits_wall(bt.cfg, sx, sy, eu.x, eu.y, 400)) sc -= 6000;
            sc -= d / 6;
            for (int a = 1; a <= 2; ++a) {
                if (!o.units[a].alive) continue;
                int af = int(o.units[a].msg & 3);
                if (af == (e - 3)) sc += 3000;
            }
            if (sc > best_score) { best_score = sc; best_e = e; }
        }
        return best_e;
    }

    bool trapped_at(const Obs& o, i64 px, i64 py, i64 my_rad, const SelfState& s, i64 within_ticks) const {
        if (s.unstop_t > within_ticks || s.deflect_t > within_ticks) return false;
        for (int e = 3; e < 6; ++e) {
            const UnitObs& eu = o.units[e];
            if (eu.alive && eu.visible && eu.windup_t > 0 && eu.windup_kind == 5 && eu.windup_t <= within_ticks) {
                const i64 reach = 3200 + my_rad + 400;
                if (dist2(px, py, eu.windup_arg0, eu.windup_arg1) <= reach * reach) return true;
            }
        }
        return false;
    }

    void pick_safe_zone_spot(
        const Obs& o, const SelfState& s, const Loadout& my_lo,
        int focus_e, i64 pref_y_bias, i64 pref_x_bias,
        i64& out_x, i64& out_y
    ) const {
        const i64 my_rad = body_radius(my_lo.body);
        const i64 zx = bt.cfg.zone_x, zy = bt.cfg.zone_y;
        const i64 radii[3] = {13200, 10800, 7500};
        const int n_angs[3] = {16, 12, 8};
        i64 best_sc = std::numeric_limits<i64>::min();
        out_x = zx + pref_x_bias;
        out_y = zy + pref_y_bias;

        for (int ri = 0; ri < 3; ++ri) {
            const int n_ang = n_angs[ri];
            const i64 R = radii[ri];
            for (int k = 0; k < n_ang; ++k) {
                const i64 ang = (k * MDEG_FULL) / n_ang;
                const i64 cx = zx + tdiv(R * cos_mdeg(ang), TRIG_SCALE);
                const i64 cy = zy + tdiv(R * sin_mdeg(ang), TRIG_SCALE);
                if (!is_point_legal(bt.cfg, cx, cy, my_rad, false)) continue;
                if (!in_zone_pt(bt.cfg, cx, cy, my_rad, 800)) continue;

                i64 sc = 0;
                for (int e = 3; e < 6; ++e) {
                    const UnitObs& eu = o.units[e];
                    if (!eu.alive || !eu.visible) continue;
                    const i64 d = dist_i(cx, cy, eu.x, eu.y);
                    const bool is_blade = (bt.los[e].main_w == WEP_BLADE);
                    if (is_blade) {
                        const i64 extra_mob = (eu.haste_t > 0 || (bt.los[e].move_s == MOVE_DASH && dist2(cx, cy, eu.x, eu.y) < 15000LL * 15000LL)) ? 1400 : 0;
                        const i64 safe_d = 6000 + body_radius(bt.los[e].body) + my_rad + 1600 + extra_mob;
                        if (d < safe_d) sc -= (safe_d - d) * 6;
                        else sc += imin(7000LL, (d - safe_d));
                    } else if (my_lo.main_w == WEP_ENERGY) {
                        // Energy carrier wants optimal mid-close range (~13000-21000) for high hit rate!
                        if (d > 21000) sc -= tdiv((d - 21000) * 3, 4);
                        if (d < 7000) sc -= (7000 - d);
                    }
                }
                for (int a = 1; a <= 2; ++a) {
                    if (!o.units[a].alive) continue;
                    const i64 da = dist_i(cx, cy, o.units[a].x, o.units[a].y);
                    if (da > 28000) sc -= (da - 28000) * 2;
                    if (da < 4500) sc -= (4500 - da) * 2;
                }
                sc -= iabs(cy - (zy + pref_y_bias)) / 2;
                sc -= iabs(cx - (zx + pref_x_bias)) / 4;
                sc -= dist_i(s.x, s.y, cx, cy) / 8;
                if (focus_e >= 0 && o.units[focus_e].alive && o.units[focus_e].visible) {
                    if (!NavGrid::segment_hits_wall(bt.cfg, cx, cy, o.units[focus_e].x, o.units[focus_e].y, 400)) {
                        sc += 4000;
                    }
                }
                if (sc > best_sc) { best_sc = sc; out_x = cx; out_y = cy; }
            }
        }
    }

    i64 hazard_cost(const Obs& o, i64 px, i64 py, i64 my_rad, const Loadout& my_lo, const SelfState& s, i64 horizon_t) const {
        i64 cost = 0;
        const bool is_tank = (my_lo.body == BODY_LARGE);
        const bool invuln = (s.invuln_t > horizon_t);
        const i64 bolt_pen = is_tank ? (s.hp < 5000 ? 6000 : 3200) : (s.hp < 3500 ? 12000 : 5500);

        if (!invuln) {
            for (const ProjObs& pr : o.projs) {
                if (pr.team == 0) continue;
                if (pr.kind == 3) {
                    if (pr.target_slot == 0) {
                        const i64 d2 = dist2(px, py, pr.x, pr.y);
                        if (d2 < 30000LL * 30000LL) cost += 120000 / imax(1000LL, isqrt(d2));
                    }
                    continue;
                }
                const i64 ex = pr.x + pr.vx * horizon_t;
                const i64 ey = pr.y + pr.vy * horizon_t;
                const i64 reach = my_rad + pr.radius - 100 + 350;
                const i64 d2 = seg_pt_dist2(pr.x, pr.y, ex, ey, px, py);
                if (d2 <= reach * reach) {
                    const i64 d = isqrt(d2);
                    const i64 base = (pr.kind == 0 ? bolt_pen : 45000);
                    cost += base + (reach - d) * (pr.kind == 0 ? 4 : 15);
                } else {
                    const i64 near_r = reach + 1100;
                    if (d2 <= near_r * near_r) cost += (pr.kind == 0 ? bolt_pen / 3 : 10000);
                }
            }
        }

        if (!invuln && s.unstop_t <= horizon_t && s.deflect_t <= horizon_t) {
            for (int e = 3; e < 6; ++e) {
                const UnitObs& eu = o.units[e];
                if (eu.alive && eu.visible && eu.windup_t > 0 && eu.windup_kind == 5) {
                    const i64 reach = 3200 + my_rad + 700;
                    const i64 d2 = dist2(px, py, eu.windup_arg0, eu.windup_arg1);
                    if (d2 <= reach * reach) cost += 75000 + (reach - isqrt(d2)) * 12;
                }
            }
        }

        if (!invuln) {
            for (int e = 3; e < 6; ++e) {
                const UnitObs& eu = o.units[e];
                if (!eu.alive || !eu.visible) continue;
                if (eu.laser_t > 0 || (eu.windup_t > 0 && eu.windup_kind == 6)) {
                    const i64 ang = (eu.laser_t > 0) ? eu.dir : eu.windup_arg0;
                    const Game::LaserBeam beam(eu.x, eu.y, body_radius(bt.los[e].body), ang);
                    if (beam.contains(px, py, my_rad + 700)) {
                        const i64 d = seg_pt_dist2(beam.ox, beam.oy,
                                                   beam.ox + tdiv(140000 * beam.ux, TRIG_SCALE),
                                                   beam.oy + tdiv(140000 * beam.uy, TRIG_SCALE), px, py);
                        const i64 pen_edge = imax(0LL, 4000 + my_rad + 700 - isqrt(d));
                        cost += (eu.laser_t > 0 ? 50000 : 32000) + pen_edge * 14;
                    }
                } else if (eu.windup_t > 0 && (eu.windup_kind == 3 || eu.windup_kind == 4)) {
                    const i64 ang = eu.windup_arg0;
                    const i64 ex = eu.x + tdiv(78000 * cos_mdeg(ang), TRIG_SCALE);
                    const i64 ey = eu.y + tdiv(78000 * sin_mdeg(ang), TRIG_SCALE);
                    const i64 reach = my_rad + 400 + 1100;
                    const i64 d2 = seg_pt_dist2(eu.x, eu.y, ex, ey, px, py);
                    if (d2 <= reach * reach) cost += 24000 + (reach - isqrt(d2)) * 18;
                }
            }
        }

        for (int e = 3; e < 6; ++e) {
            const UnitObs& eu = o.units[e];
            if (!eu.alive || !eu.visible) continue;
            const bool is_main_blade = (bt.los[e].main_w == WEP_BLADE);
            if (!is_main_blade && bt.los[e].sub_w != WEP_BLADE) continue;
            const i64 e_rad = body_radius(bt.los[e].body);
            const i64 extra_mob = is_main_blade ? ((eu.haste_t > 0 || bt.los[e].move_s == MOVE_DASH) ? 1100 : 0) : -800;
            const i64 blade_reach = 6000 + e_rad + my_rad + (is_main_blade ? 1200 : 200) + extra_mob;
            const i64 d = dist_i(px, py, eu.x, eu.y);
            if (d < blade_reach) {
                const bool i_want_melee = (my_lo.main_w == WEP_BLADE && s.hp > 2500);
                if (!i_want_melee) cost += (blade_reach - d) * (is_main_blade ? (is_tank ? 12 : 17) : 6);
            }
        }

        for (int a = 1; a <= 2; ++a) {
            const UnitObs& au = o.units[a];
            if (!au.alive) continue;
            const i64 d = dist_i(px, py, au.x, au.y);
            const i64 min_sep = my_rad + body_radius(bt.los[a].body) + 1800;
            if (d < min_sep) cost += (min_sep - d) * 2;
        }

        return cost;
    }

    void choose_macro_goal(
        const Obs& o, const SelfState& s, const Loadout& my_lo,
        int focus_e, i64& out_tx, i64& out_ty, int& out_intent
    ) const {
        const i64 my_rad = body_radius(my_lo.body);
        const i64 spd = body_base_speed(my_lo.body);

        bool enemy_blade_on_me = false;
        for (int e = 3; e < 6; ++e) {
            if (o.units[e].alive && o.units[e].visible &&
                (bt.los[e].main_w == WEP_BLADE || bt.los[e].sub_w == WEP_BLADE) &&
                dist2(s.x, s.y, o.units[e].x, o.units[e].y) <= 10500LL * 10500LL) {
                enemy_blade_on_me = true;
            }
        }
        const bool can_escape_clean = (my_lo.body == BODY_SMALL) ||
                                      (my_lo.move_s == MOVE_DASH && s.cd_move <= 3) ||
                                      !enemy_blade_on_me;

        const bool low_hp = can_escape_clean &&
                            (s.hp + s.shield < (my_lo.body == BODY_SMALL ? 1900 : (my_lo.body == BODY_MEDIUM ? 2600 : 2800))) &&
                            s.bless_t <= 6 && s.invuln_t == 0;
        const bool high_bounty_danger = can_escape_clean && (o.units[0].bounty >= 9 && s.hp < s.max_hp * 32 / 100 && s.bless_t <= 6);

        out_intent = 0;

        // 1. Tank Death Mark Interception
        if (my_lo.body == BODY_LARGE && s.hp + s.shield > 5000) {
            for (const ProjObs& pr : o.projs) {
                if (pr.team == 1 && pr.kind == 3 && (pr.target_slot == 1 || pr.target_slot == 2)) {
                    const UnitObs& ally = o.units[pr.target_slot];
                    if (ally.alive && ally.hp + ally.shield <= 13500) {
                        out_tx = (pr.x * 2 + ally.x) / 3;
                        out_ty = (pr.y * 2 + ally.y) / 3;
                        clamp_point(bt.cfg, out_tx, out_ty, my_rad, false);
                        return;
                    }
                }
            }
        }

        // 2. Item Rotation
        auto ally_claiming = [&](int intent_code) {
            for (int a = 1; a <= 2; ++a) {
                if (!o.units[a].alive) continue;
                if (((o.units[a].msg >> 2) & 3) == intent_code) return true;
            }
            return false;
        };

        const i64 d_sp = dist_i(s.x, s.y, bt.cfg.sp_item_x, 0);
        const i64 d_hp = dist_i(s.x, s.y, bt.cfg.hp_item_x, 0);
        const bool can_water_dash = (my_lo.body != BODY_LARGE && my_lo.move_s == MOVE_DASH && s.cd_move <= 25);
        const i64 dash_save = can_water_dash ? 4500 : 0;
        const i64 detour_pen = (my_lo.move_s == MOVE_DASH && s.cd_move > 40 && s.x < 42000) ? 18 : 0;
        const i64 sp_eta = imax(0LL, d_sp - dash_save) / imax(1LL, spd) + detour_pen;
        const i64 hp_eta = imax(0LL, d_hp - dash_save) / imax(1LL, spd);

        bool i_am_runner = false;
        {
            bool slot2_small_alive = false;
            for (int a = 1; a <= 2; ++a) {
                if (o.units[a].alive && bt.los[a].body == BODY_SMALL && bt.los[a].main_w == WEP_STAFF) slot2_small_alive = true;
            }
            if (my_lo.body == BODY_SMALL && my_lo.main_w == WEP_STAFF) i_am_runner = true;
            else if (!slot2_small_alive && my_lo.body == BODY_SMALL) i_am_runner = true;
            else if (!slot2_small_alive && my_lo.body == BODY_MEDIUM) {
                bool any_small = false;
                for (int a = 1; a <= 2; ++a) if (o.units[a].alive && bt.los[a].body == BODY_SMALL) any_small = true;
                if (!any_small) i_am_runner = true;
            }
        }

        bool sp_safe = (s.hp >= s.max_hp * 32 / 100 || s.invuln_t > 0);
        int alive_allies = 1;
        for (int a = 1; a <= 2; ++a) if (o.units[a].alive) ++alive_allies;
        if ((o.sp_item_on || o.sp_item_timer <= imin(55LL, sp_eta + 5)) &&
            !ally_claiming(2) && (i_am_runner || d_sp < 20000) && s.sp < 9000 && sp_safe &&
            (o.sp_item_on || d_sp < 56000)) {
            if (my_lo.body != BODY_LARGE && my_lo.move_s == MOVE_DASH && s.cd_move <= 18 &&
                s.x >= 20000 && s.x <= 41500 && iabs(s.y) <= 13000) {
                out_tx = 41100; out_ty = 0; out_intent = 2; return;
            }
            out_tx = bt.cfg.sp_item_x; out_ty = 0; out_intent = 2; return;
        }
        if ((o.hp_item_on || o.hp_item_timer <= imin(32LL, hp_eta + 3)) &&
            !ally_claiming(1) &&
            ((low_hp && d_hp < 45000) || (i_am_runner && o.hp_item_on && d_hp < 46000 && alive_allies >= 2))) {
            bool team_needs_hp = (s.hp < s.max_hp * 78 / 100);
            for (int a = 1; a <= 2; ++a) {
                if (o.units[a].alive && o.units[a].hp < o.units[a].max_hp * 75 / 100) team_needs_hp = true;
            }
            if (team_needs_hp) {
                out_tx = bt.cfg.hp_item_x; out_ty = 0; out_intent = 1; return;
            }
        }

        if (my_lo.body != BODY_LARGE && my_lo.move_s == MOVE_DASH && s.cd_move <= 18 &&
            s.x >= 47200 && iabs(s.y) <= 13000) {
            out_tx = 47400; out_ty = 0; out_intent = 0; return;
        }

        // 3. Low HP Retreat (stay within Staff/Growth recovery distance rather than fleeing to spawn)
        if (low_hp || high_bounty_danger) {
            out_intent = 3;
            int healer_slot = -1;
            for (int a = 1; a <= 2; ++a) {
                if (o.units[a].alive && (bt.los[a].main_w == WEP_STAFF || bt.los[a].sub_w == WEP_STAFF)) {
                    healer_slot = a; break;
                }
            }
            if (o.hp_item_on && d_hp < 38000) { out_tx = bt.cfg.hp_item_x; out_ty = 0; return; }
            if (healer_slot >= 0) {
                out_tx = o.units[healer_slot].x;
                out_ty = iclamp(o.units[healer_slot].y - 7500, -34000LL, 20000LL);
                clamp_point(bt.cfg, out_tx, out_ty, my_rad, false);
                return;
            }
            out_tx = (s.x >= 0) ? 14000 : -14000; out_ty = -28000;
            clamp_point(bt.cfg, out_tx, out_ty, my_rad, false);
            return;
        }

        const i64 zx = bt.cfg.zone_x, zy = bt.cfg.zone_y;

        // 4. Support (Main Staff): orbit safe spot INSIDE zone
        if (my_lo.main_w == WEP_STAFF) {
            pick_safe_zone_spot(o, s, my_lo, focus_e, -11000, -5000, out_tx, out_ty);
            return;
        }

        // 5. Sniper Carry: orbit safe rim INSIDE zone
        if (my_lo.main_w == WEP_SNIPER) {
            i64 pref_x = (focus_e >= 0 && o.units[focus_e].x >= zx) ? -6000 : 6000;
            pick_safe_zone_spot(o, s, my_lo, focus_e, -11500, pref_x, out_tx, out_ty);
            return;
        }

        // 6. Blade / Phantom Assassin (used vs strong_ranged!)
        if (my_lo.main_w == WEP_BLADE) {
            bool ally_tank_ready = false;
            for (int a = 1; a <= 2; ++a) {
                if (o.units[a].alive && bt.los[a].body == BODY_LARGE && o.units[a].y >= -19000) ally_tank_ready = true;
            }
            if (focus_e >= 0) {
                const UnitObs& fe = o.units[focus_e];
                const bool ready_to_dive = ally_tank_ready || s.stealth_t > 0 || (my_lo.ult_s == ULT_PHANTOM && s.sp >= bt.cfg.sp_max) ||
                                           (dist2(fe.x, fe.y, zx, zy) <= 21000LL * 21000LL && (o.t >= 235 || fe.hp <= 4000));
                if (ready_to_dive) {
                    bt.predict_enemy_pos(focus_e, 4, out_tx, out_ty, o, 55, 3200);
                    clamp_point(bt.cfg, out_tx, out_ty, my_rad, false);
                    return;
                }
            }
            for (int e = 3; e < 6; ++e) {
                if (o.units[e].alive && o.units[e].visible && dist2(o.units[e].x, o.units[e].y, zx, zy) <= 18000LL * 18000LL &&
                    (ally_tank_ready || o.t >= 235 || s.stealth_t > 0)) {
                    out_tx = o.units[e].x; out_ty = o.units[e].y; return;
                }
            }
            out_tx = zx; out_ty = zy - 9000; return;
        }

        // 7. Energy Bruiser / Anchor: orbit safe spot INSIDE zone near center (-4500)
        i64 pref_x = (bt.slot_in_team == 0) ? 0 : 4000;
        i64 pref_y = (bt.slot_in_team == 0) ? -4500 : -9000;
        pick_safe_zone_spot(o, s, my_lo, focus_e, pref_y, pref_x, out_tx, out_ty);
    }

    Action pick_best_move(const Obs& o, const SelfState& s, const Loadout& my_lo, i64 tx, i64 ty, int focus_e) const {
        const i64 my_rad = body_radius(my_lo.body);
        const i64 base_nav = bt.nav.find_next_dir(bt.cfg, s.x, s.y, tx, ty, my_rad, true);
        i64 spd = body_base_speed(my_lo.body);
        i64 pct = 100;
        if (s.spawn_haste_t > 0) pct += 50;
        if (s.haste_t > 0) pct += 50;
        if (s.phantom_t > 0) pct += 50;
        if (s.deflect_t > 0) pct = tdiv(pct, 2);
        if (s.slow_t > 0) pct = tdiv(pct * (100 - s.slow_pct), 100);
        spd = tdiv(spd * pct, 100);

        const i64 cur_goal_d = dist_i(s.x, s.y, tx, ty);
        const bool already_at_goal = (cur_goal_d <= spd + 500);
        const bool want_zone = in_zone_pt(bt.cfg, tx, ty, my_rad, -3000);
        const bool is_item_run = (dist2(tx, ty, bt.cfg.sp_item_x, 0) < 2500LL * 2500LL ||
                                  dist2(tx, ty, bt.cfg.hp_item_x, 0) < 2500LL * 2500LL);

        int threat_e = -1;
        i64 threat_score = -1000000;
        bool any_blade_close = false;
        bool any_vis_enemy = false;
        for (int e = 3; e < 6; ++e) {
            const UnitObs& eu = o.units[e];
            if (!eu.alive || !eu.visible) continue;
            const i64 d = dist_i(s.x, s.y, eu.x, eu.y);
            if (d <= 56000) any_vis_enemy = true;
            if (d > 48000) continue;
            const bool is_blade = (bt.los[e].main_w == WEP_BLADE);
            if (is_blade && d <= 9800) any_blade_close = true;
            i64 ts = 60000 - d;
            if (ts > threat_score) {
                threat_score = ts; threat_e = e;
            }
        }
        const i64 to_threat = (threat_e >= 0) ? atan2_mdeg(o.units[threat_e].y - s.y, o.units[threat_e].x - s.x) : s.dir;
        // CRITICAL: Never apply anti-backstab rotation penalty when kiting an approaching Blade (we need 100% speed retreat)!
        const bool check_backstab = (threat_e >= 0 && !any_blade_close && !is_item_run && s.shield == 0 && (my_lo.main_w != WEP_BLADE || s.hp < 2600));

        i64 face_ang = (threat_e >= 0) ? to_threat : s.dir;
        if (focus_e >= 0 && o.units[focus_e].alive && o.units[focus_e].visible) {
            face_ang = atan2_mdeg(o.units[focus_e].y - s.y, o.units[focus_e].x - s.x);
        }
        const i64 strafe_side = (((o.t / 14 + bt.slot_in_team) % 2) == 0) ? 90000 : -90000;
        const i64 juke_ang = norm_mdeg(face_ang + strafe_side);

        i64 best_score = std::numeric_limits<i64>::min();
        Action best_act{ACT_MOVE, base_nav, 1000, 0, 0, true};

        {
            i64 hz = hazard_cost(o, s.x, s.y, my_rad, my_lo, s, 4);
            // Never freeze at a pixel when visible enemies exist; only allow standstill when totally out of danger/sight at goal.
            if (!any_vis_enemy && already_at_goal && hz == 0) {
                i64 sc = 1800 + (in_zone_pt(bt.cfg, s.x, s.y, my_rad) ? (want_zone ? 30000 : 3000) : 0);
                if (sc > best_score) {
                    best_score = sc;
                    best_act = {ACT_MOVE, face_ang, 1, 0, 0, true};
                }
            }
        }

        for (int k = 0; k < 24; ++k) {
            const i64 ang = norm_mdeg(base_nav + k * 15000);
            const i64 step_x = s.x + tdiv(spd * cos_mdeg(ang), TRIG_SCALE);
            const i64 step_y = s.y + tdiv(spd * sin_mdeg(ang), TRIG_SCALE);
            i64 cx = step_x, cy = step_y;
            clamp_point(bt.cfg, cx, cy, my_rad, false);
            i64 px4 = s.x + tdiv(4 * spd * cos_mdeg(ang), TRIG_SCALE);
            i64 py4 = s.y + tdiv(4 * spd * sin_mdeg(ang), TRIG_SCALE);
            clamp_point(bt.cfg, px4, py4, my_rad, false);

            const i64 moved = dist_i(s.x, s.y, cx, cy);
            if (moved < spd / 3) continue;

            const i64 diff = iabs(angle_diff_mdeg(base_nav, ang));
            i64 sc = (180000 - diff) / 25;
            if (cur_goal_d < 5000) sc = (cur_goal_d - dist_i(cx, cy, tx, ty)) * 6;
            if (cur_goal_d <= 6000 && any_vis_enemy && !is_item_run) {
                sc += (180000 - iabs(angle_diff_mdeg(juke_ang, ang))) / 45;
            }
            if (check_backstab && iabs(angle_diff_mdeg(ang, to_threat)) > 112000) {
                sc -= (s.hp < s.max_hp * 45 / 100 ? 7500 : 5000);
            } else if (!is_item_run && s.shield == 0 && iabs(angle_diff_mdeg(ang, to_threat)) > 130000) {
                sc -= 1600;
            }
            if (in_zone_pt(bt.cfg, cx, cy, my_rad)) sc += (want_zone ? 31000 : 3000);
            sc -= hazard_cost(o, cx, cy, my_rad, my_lo, s, 2) / 2;
            sc -= hazard_cost(o, px4, py4, my_rad, my_lo, s, 5) / 2;
            if (dist2(step_x, step_y, cx, cy) > 400LL * 400LL) sc -= 4000;

            if (sc > best_score) {
                best_score = sc;
                best_act = {ACT_MOVE, ang, 1000, 0, 0, true};
            }
        }
        return best_act;
    }

    Action decide(const Obs& o) {
        bt.update_velocities(o);
        const Loadout& my_lo = bt.los[0];

        if (!o.units[0].alive) {
            i64 msg = 3 | 0x80;
            if (o.units[0].respawn_t <= 3 && o.units[0].respawn_t > 0) {
                return {ACT_MOVE, 90000, 1000, 0, msg, true};
            }
            return {ACT_NONE, 0, 0, 0, msg, true};
        }

        const SelfState s = bt.predict_self_at_exec(o);
        const i64 my_rad = body_radius(my_lo.body);

        const int focus_e = pick_focus_enemy(o, s);
        i64 tx = bt.cfg.zone_x, ty = bt.cfg.zone_y;
        int intent = 0;
        choose_macro_goal(o, s, my_lo, focus_e, tx, ty, intent);

        i64 fbits = (focus_e >= 3 && focus_e <= 5) ? (focus_e - 3) : 3;
        i64 need_help = (s.hp < s.max_hp * 45 / 100) ? 1 : 0;
        if (s.stun_t > 0 || (s.hp + s.shield < s.max_hp * 25 / 100)) need_help = 2;
        i64 msg = fbits | ((intent & 3) << 2) | ((need_help & 3) << 4) | 0x80;

        auto ret = [&](Action a) { a.msg = msg; a.ok = true; return a; };

        if (s.dash_t > 0 || s.stun_t > 0) return ret({ACT_NONE, 0, 0, 0, msg, true});

        // Laser steering
        if (s.laser_t > 0) {
            i64 best_ang = s.laser_dir, best_sc = -1;
            for (int e = 3; e < 6; ++e) {
                const UnitObs& eu = o.units[e];
                if (!eu.alive || !eu.visible) continue;
                i64 ex = eu.x, ey = eu.y;
                bt.predict_enemy_pos(e, 4, ex, ey, o, 40, 2000);
                i64 ang = atan2_mdeg(ey - s.y, ex - s.x);
                i64 diff = iabs(angle_diff_mdeg(s.laser_dir, ang));
                i64 sc = 100000 - diff - (eu.hp + eu.shield) / 2;
                if (sc > best_sc) { best_sc = sc; best_ang = ang; }
            }
            return ret({ACT_ULT, best_ang, 0, 0, msg, true});
        }

        // Double Fire Second Shot Window
        if (s.double_fire_cd > 0) {
            const i64 rem = s.double_fire_cd - 1;
            const i64 k_eff = imin(8LL, s.double_charge_k + 2 - imin(2LL, rem));
            const i64 rng = 48000 + 4000 * k_eff;
            const i64 spd = 3000 + 250 * k_eff;
            int best_e = -1;
            i64 best_aim = s.double_aim_dir, best_val = -1000000;
            for (int e = 3; e < 6; ++e) {
                i64 aim = 0, hd = 0;
                if (bt.solve_proj_aim(e, 3 + imax(0LL, rem - 2), spd, rng, bt.cfg.rad_sniper, s.x, s.y, my_rad, o, aim, hd)) {
                    i64 diff = iabs(angle_diff_mdeg(s.double_aim_dir, aim));
                    if (diff <= 20000 * imax(1LL, rem + 1)) {
                        i64 val = 50000 - diff - (o.units[e].hp + o.units[e].shield);
                        if (e == focus_e) val += 10000;
                        if (val > best_val) { best_val = val; best_e = e; best_aim = aim; }
                    }
                }
            }
            if (best_e >= 0) {
                i64 diff = iabs(angle_diff_mdeg(s.double_aim_dir, best_aim));
                i64 hd_cur = dist_i(s.x, s.y, o.units[best_e].x, o.units[best_e].y);
                bool safe_early = (hd_cur <= rng - 5000);
                i64 early = (rem <= 2 && diff <= 20000 && safe_early && (rem == 0 || k_eff >= 7 || o.units[best_e].hp + o.units[best_e].shield <= 3500)) ? 1 : 0;
                return ret({ACT_PRIMARY, best_aim, early, 0, msg, true});
            }
            if (rem >= 1 && (trapped_at(o, s.x, s.y, my_rad, s, 4) || hazard_cost(o, s.x, s.y, my_rad, my_lo, s, 4) >= 30000)) {
                return ret(pick_best_move(o, s, my_lo, tx, ty, focus_e));
            }
            if (s.recovery_t == 0 && rem >= 0) return ret({ACT_PRIMARY, s.double_aim_dir, 0, 0, msg, true});
            return ret({ACT_NONE, 0, 0, 0, msg, true});
        }

        // Active Windup
        if (s.windup_t > 0) {
            if (s.windup_kind == 1 || s.windup_kind == 2) {
                int best_e = -1; i64 best_d = 999999; i64 best_ang = s.windup_arg0;
                for (int e = 3; e < 6; ++e) {
                    if (!o.units[e].alive || !o.units[e].visible) continue;
                    i64 ex = 0, ey = 0;
                    bt.predict_enemy_pos(e, s.windup_t + 3, ex, ey, o, 40, 2500);
                    i64 d = dist_i(s.x, s.y, ex, ey);
                    if (d < best_d) { best_d = d; best_e = e; best_ang = atan2_mdeg(ey - s.y, ex - s.x); }
                }
                if (best_e >= 0) return ret({(s.windup_kind == 1) ? ACT_PRIMARY : ACT_SECONDARY, best_ang, 0, 0, msg, true});
                return ret({ACT_NONE, 0, 0, 0, msg, true});
            }
            if (s.windup_kind == 3 || s.windup_kind == 4) {
                const i64 c_exec = 17 - s.windup_t;
                bool urgent_abort = trapped_at(o, s.x, s.y, my_rad, s, s.windup_t + 3);
                if (!urgent_abort && !s.windup_empowered) {
                    for (int e = 3; e < 6; ++e) {
                        const UnitObs& eu = o.units[e];
                        if (!eu.alive || !eu.visible) continue;
                        if (eu.laser_t > 0) {
                            const Game::LaserBeam beam(eu.x, eu.y, body_radius(bt.los[e].body), eu.dir);
                            if (beam.contains(s.x, s.y, my_rad + 200)) { urgent_abort = true; break; }
                        }
                        if (s.hp + s.shield <= 4200 && (eu.windup_kind == 3 || eu.windup_kind == 4) &&
                            eu.windup_t > 0 && eu.windup_t < s.windup_t && eu.windup_t <= 5) {
                            i64 aim_me = atan2_mdeg(s.y - eu.y, s.x - eu.x);
                            if (iabs(angle_diff_mdeg(eu.windup_arg0, aim_me)) <= 16000 &&
                                bullet_path_clear(bt.cfg, eu.x, eu.y, s.x, s.y, 400)) {
                                urgent_abort = true; break;
                            }
                        }
                    }
                }
                if (urgent_abort) {
                    return ret(pick_best_move(o, s, my_lo, tx, ty, focus_e));
                }
                const i64 k = iclamp(c_exec - 8, 0LL, 8LL);
                const i64 rng_now = 48000 + 4000 * k;
                const i64 spd_now = 3000 + 250 * k;
                const i64 dmg_now = 2100 + 175 * k;
                const i64 act_k = (s.windup_kind == 3) ? ACT_PRIMARY : ACT_SECONDARY;

                int best_e = -1; i64 best_aim = s.windup_arg0; i64 best_sc = -1000000;
                for (int e = 3; e < 6; ++e) {
                    const UnitObs& eu = o.units[e];
                    if (!eu.alive || !eu.visible) continue;
                    if (eu.invuln_t > s.windup_t + 3) continue;
                    i64 aim = 0, hd = 0;
                    const i64 remain = imax(0LL, 16 - c_exec);
                    const i64 plan_k = (c_exec >= 8) ? imin(8LL, k + 2) : 8;
                    const i64 plan_rng = 48000 + 4000 * plan_k;
                    const i64 plan_spd = 3000 + 250 * plan_k;
                    if (!bt.solve_proj_aim(e, 3 + (c_exec >= 14 ? 0 : remain / 2), plan_spd, plan_rng, bt.cfg.rad_sniper, s.x, s.y, my_rad, o, aim, hd)) {
                        continue;
                    }
                    const i64 diff = iabs(angle_diff_mdeg(s.windup_arg0, aim));
                    const i64 max_turn = 20000 * imax(1LL, s.windup_t);
                    if (diff > max_turn + (s.windup_t <= 2 ? 4000 : 12000)) continue;
                    if (s.windup_t <= 2) {
                        const i64 actual_ang = norm_mdeg(s.windup_arg0 + iclamp(angle_diff_mdeg(s.windup_arg0, aim), -20000, 20000));
                        const i64 tx_wall = s.x + tdiv(imin(hd, plan_rng - 1000) * cos_mdeg(actual_ang), TRIG_SCALE);
                        const i64 ty_wall = s.y + tdiv(imin(hd, plan_rng - 1000) * sin_mdeg(actual_ang), TRIG_SCALE);
                        if (!bullet_path_clear(bt.cfg, s.x, s.y, tx_wall, ty_wall, bt.cfg.rad_sniper + 100)) continue;
                    }
                    if (eu.deflect_t > s.windup_t + 1 && iabs(angle_diff_mdeg(eu.deflect_dir, norm_mdeg(aim + 180000))) <= 75000 && !s.windup_empowered) {
                        continue;
                    }
                    i64 sc = 40000 - diff - (eu.hp + eu.shield);
                    if (e == focus_e) sc += 12000;
                    if (eu.stun_t > 0 || eu.windup_t > 0 || eu.laser_t > 0) sc += 15000;
                    if (sc > best_sc) { best_sc = sc; best_e = e; best_aim = aim; }
                }
                if (best_e < 0) {
                    if (c_exec >= 11) return ret(pick_best_move(o, s, my_lo, tx, ty, focus_e));
                    return ret({ACT_NONE, 0, 0, 0, msg, true});
                }
                const i64 diff = iabs(angle_diff_mdeg(s.windup_arg0, best_aim));
                const UnitObs& te = o.units[best_e];
                bool fire_early = false;
                if (c_exec >= 8 && c_exec <= 15 && diff <= 20000) {
                    i64 aim_now = 0, hd_now = 0;
                    if (bt.solve_proj_aim(best_e, 3, spd_now, rng_now, bt.cfg.rad_sniper, s.x, s.y, my_rad, o, aim_now, hd_now)) {
                        const i64 ehp = te.hp + te.shield;
                        const bool lethal = (ehp <= dmg_now) || (s.windup_empowered && ehp <= dmg_now + 3500);
                        const bool frozen = (te.stun_t > 4 || te.windup_t > 4 || te.laser_t > 4);
                        const bool very_close = (hd_now <= rng_now - 5000);
                        if (lethal || (s.windup_empowered && very_close && c_exec >= 12) || (frozen && very_close && c_exec >= 12)) {
                            best_aim = aim_now;
                            fire_early = true;
                        }
                    }
                }
                return ret({act_k, best_aim, fire_early ? 1 : 0, 0, msg, true});
            }
            return ret({ACT_NONE, 0, 0, 0, msg, true});
        }

        if (s.recovery_t > 0) return ret({ACT_NONE, 0, 0, 0, msg, true});

        const bool item_sprint = (intent == 1 && (o.hp_item_on || o.hp_item_timer <= 20) && dist_i(s.x, s.y, bt.cfg.hp_item_x, 0) <= 15000) ||
                                 (intent == 2 && (o.sp_item_on || o.sp_item_timer <= 25) && dist_i(s.x, s.y, bt.cfg.sp_item_x, 0) <= 20000);

        // 1a. Stealth vs Death Mark / Phantom + Proactive Assassin Approach / Disengage
        if (my_lo.move_s == MOVE_STEALTH && s.cd_move == 0 && s.stealth_t == 0) {
            bool danger = false;
            i64 min_e_d = 999999;
            i64 min_blade_d = 999999;
            for (const ProjObs& pr : o.projs) {
                if (pr.team == 1 && pr.kind == 3 && pr.target_slot == 0) {
                    if (dist2(s.x, s.y, pr.x, pr.y) < 18000LL * 18000LL && s.hp + s.shield <= 14500) danger = true;
                }
            }
            for (int e = 3; e < 6; ++e) {
                const UnitObs& eu = o.units[e];
                if (!eu.alive || !eu.visible) continue;
                const i64 d = dist_i(s.x, s.y, eu.x, eu.y);
                min_e_d = imin(min_e_d, d);
                if (bt.los[e].main_w == WEP_BLADE || bt.los[e].sub_w == WEP_BLADE) min_blade_d = imin(min_blade_d, d);
                if ((eu.windup_kind == 7 || eu.windup_kind == 8) && eu.windup_arg0 == 0 && eu.windup_t <= 5) {
                    danger = true;
                }
            }
            if (!item_sprint && my_lo.main_w == WEP_BLADE) {
                bool tank_near = false;
                for (int a = 1; a <= 2; ++a) {
                    if (o.units[a].alive && bt.los[a].body == BODY_LARGE && o.units[a].y >= -18000) tank_near = true;
                }
                if (min_e_d >= 8500 && min_e_d <= 28000 && s.hp >= s.max_hp * 35 / 100 && (tank_near || o.t >= 230)) danger = true;
                if (s.hp <= s.max_hp * 48 / 100 && min_e_d <= 29000) danger = true;
            } else if (!item_sprint && my_lo.main_w == WEP_SNIPER) {
                if (s.hp <= s.max_hp * 45 / 100 && min_e_d <= 34000) danger = true;
                if (min_blade_d <= 11500) danger = true;
            }
            if (danger) return ret({ACT_MOVE_SKILL, 0, 0, 0, msg, true});
        }
        if (s.stealth_t > 0) {
            for (const ProjObs& pr : o.projs) {
                if (pr.team == 1 && pr.kind == 3 && pr.target_slot == 0) {
                    return ret(pick_best_move(o, s, my_lo, tx, ty, focus_e));
                }
            }
        }

        // 1b. Deflect
        if (my_lo.def_s == DEF_DEFLECT && s.cd_def == 0 && s.deflect_t == 0) {
            i64 threat_dir = -1; int threat_prio = 0;
            for (int e = 3; e < 6; ++e) {
                const UnitObs& eu = o.units[e];
                if (!eu.alive || !eu.visible) continue;
                const i64 d = dist_i(s.x, s.y, eu.x, eu.y);
                const i64 ang_to_e = atan2_mdeg(eu.y - s.y, eu.x - s.x);
                if (eu.windup_t > 0 && (eu.windup_kind == 3 || eu.windup_kind == 4) && eu.windup_t <= 10) {
                    const i64 aim_to_me = atan2_mdeg(s.y - eu.y, s.x - eu.x);
                    if (iabs(angle_diff_mdeg(eu.windup_arg0, aim_to_me)) <= 22000 &&
                        bullet_path_clear(bt.cfg, eu.x, eu.y, s.x, s.y, 400)) {
                        threat_dir = ang_to_e; threat_prio = 100;
                    }
                } else if ((eu.laser_t > 0 || (eu.windup_t > 0 && eu.windup_kind == 6 && eu.windup_t <= 6)) && threat_prio < 90) {
                    const Game::LaserBeam beam(eu.x, eu.y, body_radius(bt.los[e].body), eu.laser_t > 0 ? eu.dir : eu.windup_arg0);
                    if (beam.contains(s.x, s.y, my_rad + 600)) { threat_dir = ang_to_e; threat_prio = 90; }
                } else if (eu.windup_t > 0 && (eu.windup_kind == 1 || eu.windup_kind == 2) &&
                           d <= 6000 + my_rad + body_radius(bt.los[e].body) + 1200 && threat_prio < 92) {
                    threat_dir = ang_to_e; threat_prio = 92;
                } else if (eu.empower_blade_t > 0 && eu.cd_main == 0 &&
                           d <= 6000 + my_rad + body_radius(bt.los[e].body) + 700 && threat_prio < 88) {
                    threat_dir = ang_to_e; threat_prio = 88;
                } else if (eu.windup_t > 0 && eu.windup_kind == 5 && eu.windup_t <= 5 &&
                           dist2(s.x, s.y, eu.windup_arg0, eu.windup_arg1) <= (3200 + my_rad + 600) * (3200 + my_rad + 600) && threat_prio < 85) {
                    threat_dir = ang_to_e; threat_prio = 85;
                }
            }
            if (threat_prio == 0) {
                for (const ProjObs& pr : o.projs) {
                    if (pr.team == 1 && (pr.kind == 1 || pr.kind == 2)) {
                        const i64 d = dist_i(s.x, s.y, pr.x, pr.y);
                        if (d >= 10000 && d <= 40000) {
                            const i64 px5 = pr.x + pr.vx * 8, py5 = pr.y + pr.vy * 8;
                            const i64 reach = my_rad + pr.radius + 400;
                            if (seg_pt_dist2(pr.x, pr.y, px5, py5, s.x, s.y) <= reach * reach) {
                                threat_dir = atan2_mdeg(-pr.vy, -pr.vx); threat_prio = 95;
                            }
                        }
                    }
                }
            }
            if (threat_prio == 0 && s.hp <= s.max_hp * 60 / 100) {
                int bolts = 0; i64 b_ang = s.dir;
                for (const ProjObs& pr : o.projs) {
                    if (pr.team == 1 && pr.kind == 0 && dist2(s.x, s.y, pr.x, pr.y) < 16000LL * 16000LL) {
                        const i64 px5 = pr.x + pr.vx * 8, py5 = pr.y + pr.vy * 8;
                        const i64 reach = my_rad + pr.radius + 300;
                        if (seg_pt_dist2(pr.x, pr.y, px5, py5, s.x, s.y) <= reach * reach) {
                            ++bolts; b_ang = atan2_mdeg(-pr.vy, -pr.vx);
                        }
                    }
                }
                if (bolts >= 1) { threat_dir = b_ang; threat_prio = 70; }
            }
            if (threat_prio > 0) return ret({ACT_DEF_SKILL, norm_mdeg(threat_dir), 0, 0, msg, true});
        }

        // 1c. Shield
        if (my_lo.def_s == DEF_SHIELD && s.cd_def == 0) {
            int best_shield_tg = -1; i64 best_sc = 0;
            for (int a = 0; a < 3; ++a) {
                const UnitObs& au = o.units[a];
                if (!au.alive) continue;
                if (a != 0 && dist2(s.x, s.y, au.x, au.y) > 16000LL * 16000LL) continue;
                if (au.shield >= 2800 && au.shield_t > 12) continue;
                i64 sc = 0;
                for (int e = 3; e < 6; ++e) {
                    if (o.units[e].alive && o.units[e].visible &&
                        (o.units[e].windup_kind == 7 || o.units[e].windup_kind == 8) &&
                        o.units[e].windup_arg0 == a) sc += 50000;
                }
                for (const ProjObs& pr : o.projs) {
                    if (pr.team == 1 && pr.kind == 3 && pr.target_slot == a) sc += 45000;
                }
                if (au.hp < au.max_hp * 85 / 100) sc += (au.max_hp - au.hp);
                for (int e = 3; e < 6; ++e) {
                    if (o.units[e].alive && o.units[e].visible && dist2(au.x, au.y, o.units[e].x, o.units[e].y) < 35000LL * 35000LL) {
                        sc += 2500;
                    }
                }
                if (sc > 4500 && sc > best_sc) { best_sc = sc; best_shield_tg = a; }
            }
            if (best_shield_tg >= 0) return ret({ACT_DEF_SKILL, best_shield_tg, 0, 0, msg, true});
        }

        // 1d. Growth
        if (my_lo.def_s == DEF_GROWTH && s.cd_def == 0 && s.hp <= s.max_hp - 1800) {
            return ret({ACT_DEF_SKILL, 0, 0, 0, msg, true});
        }

        // 2. ULT_BLESS
        if (my_lo.ult_s == ULT_BLESS && s.sp >= bt.cfg.sp_max) {
            int bless_tg = -1; i64 best_need = 0; i64 team_missing = 0; int alive_cnt = 0;
            for (int a = 0; a < 3; ++a) {
                const UnitObs& au = o.units[a];
                if (!au.alive) continue;
                ++alive_cnt; team_missing += (au.max_hp - au.hp);
                if (au.ult_target_cd[ULT_BLESS] > 0) continue;
                if (a != 0 && dist2(s.x, s.y, au.x, au.y) > BLESS_TARGET_RANGE * BLESS_TARGET_RANGE) continue;
                i64 need = 0;
                if (au.hp <= au.max_hp * 42 / 100) need += 30000;
                if (au.stun_t >= 12) need += 25000;
                if (au.hp + au.shield <= 13000) {
                    for (const ProjObs& pr : o.projs) {
                        if (pr.team == 1 && pr.kind == 3 && pr.target_slot == a && dist2(au.x, au.y, pr.x, pr.y) < 25000LL * 25000LL) need += 40000;
                    }
                }
                need += (au.max_hp - au.hp) / 2;
                if (bt.los[a].body == BODY_LARGE) need += 1500;
                if (need > best_need) { best_need = need; bless_tg = a; }
            }
            if (bless_tg >= 0 && (best_need >= 20000 || (alive_cnt >= 2 && team_missing >= 7500))) {
                return ret({ACT_ULT, bless_tg, 0, 0, msg, true});
            }
        }

        // 3. Other Ults
        if (s.sp >= bt.cfg.sp_max && !item_sprint) {
            if (my_lo.ult_s == ULT_DEATH) {
                int best_e = -1; i64 best_sc = 0;
                for (int e = 3; e < 6; ++e) {
                    const UnitObs& eu = o.units[e];
                    if (!eu.alive || !eu.visible || eu.ult_target_cd[ULT_DEATH] > 0) continue;
                    if (dist2(s.x, s.y, eu.x, eu.y) > 80000LL * 80000LL) continue;
                    if (eu.invuln_t > 20 || eu.bless_t > 20) continue;
                    i64 ehp = eu.hp + eu.shield;
                    i64 sc = (ehp <= 13000) ? 40000 : (15000 - (ehp - 13000));
                    sc += eu.bounty * 2000;
                    if (bt.los[e].move_s == MOVE_STEALTH) sc -= 12000;
                    if (sc > best_sc) { best_sc = sc; best_e = e; }
                }
                if (best_e >= 0 && best_sc >= 10000) return ret({ACT_ULT, best_e, 0, 0, msg, true});
            } else if (my_lo.ult_s == ULT_LASER && s.hp >= s.max_hp * 42 / 100) {
                int best_e = -1; i64 best_sc = 0; i64 best_ang = 0;
                for (int e = 3; e < 6; ++e) {
                    const UnitObs& eu = o.units[e];
                    if (!eu.alive || !eu.visible) continue;
                    i64 d = dist_i(s.x, s.y, eu.x, eu.y);
                    if (d > 95000 || d < 4000) continue;
                    i64 ex = 0, ey = 0;
                    bt.predict_enemy_pos(e, 16, ex, ey, o, 45, 2400);
                    i64 ang = atan2_mdeg(ey - s.y, ex - s.x);
                    const Game::LaserBeam beam(s.x, s.y, my_rad, ang);
                    int hits = 0; i64 sc = 0;
                    for (int k = 3; k < 6; ++k) {
                        const UnitObs& ku = o.units[k];
                        if (!ku.alive || !ku.visible) continue;
                        i64 kx = 0, ky = 0;
                        bt.predict_enemy_pos(k, 16, kx, ky, o, 45, 2400);
                        if (beam.contains(kx, ky, body_radius(bt.los[k].body) + 400)) {
                            ++hits; sc += 10000;
                            if (dist_i(s.x, s.y, kx, ky) <= 40000) sc += 3000;
                            if (ku.stun_t > 0 || ku.slow_t > 0 || ku.windup_t > 0 || ku.laser_t > 0) sc += 7000;
                            if (ku.deflect_t <= 10 && in_zone_pt(bt.cfg, kx, ky, body_radius(bt.los[k].body))) sc += 4000;
                        }
                    }
                    if (hits >= 2 || (hits == 1 && sc >= 13000)) {
                        if (sc > best_sc) { best_sc = sc; best_e = e; best_ang = ang; }
                    }
                }
                if (best_e >= 0) return ret({ACT_ULT, best_ang, 0, 0, msg, true});
            } else if (my_lo.ult_s == ULT_PHANTOM && s.hp >= s.max_hp * 50 / 100) {
                int best_e = -1; i64 best_sc = 0;
                for (int e = 3; e < 6; ++e) {
                    const UnitObs& eu = o.units[e];
                    if (!eu.alive || !eu.visible || eu.ult_target_cd[ULT_PHANTOM] > 0) continue;
                    if (dist2(s.x, s.y, eu.x, eu.y) > 60000LL * 60000LL) continue;
                    if (eu.unstop_t > 15 || eu.invuln_t > 15) continue;
                    i64 sc = 20000 - (eu.hp + eu.shield);
                    if (bt.los[e].main_w == WEP_SNIPER || bt.los[e].main_w == WEP_STAFF) sc += 8000;
                    if (sc > best_sc) { best_sc = sc; best_e = e; }
                }
                if (best_e >= 0 && best_sc >= 12000) return ret({ACT_ULT, best_e, 0, 0, msg, true});
            }
        }

        // 4. Support Trap & Heal
        if (my_lo.main_w == WEP_STAFF && s.cd_skill == 0 && !item_sprint) {
            // 4a. Counter-trap right behind an ally targeted by Enemy Phantom Strike!
            for (int e = 3; e < 6; ++e) {
                const UnitObs& eu = o.units[e];
                if (eu.alive && eu.visible && eu.windup_kind == 8 && eu.windup_t >= 7 && eu.windup_t <= 15) {
                    int tg = int(eu.windup_arg0);
                    if (tg >= 0 && tg <= 2 && o.units[tg].alive) {
                        const UnitObs& au = o.units[tg];
                        const i64 back_ang = norm_mdeg(au.dir + 180000);
                        const i64 sep = body_radius(bt.los[tg].body) + body_radius(bt.los[e].body) + 200;
                        i64 px = au.x + tdiv(sep * cos_mdeg(back_ang), TRIG_SCALE);
                        i64 py = au.y + tdiv(sep * sin_mdeg(back_ang), TRIG_SCALE);
                        if (dist2(s.x, s.y, px, py) <= 60000LL * 60000LL) {
                            return ret({ACT_SKILL, px, py, 0, msg, true});
                        }
                    }
                }
            }
            i64 best_tx = 0, best_ty = 0, best_sc = 0;
            for (int e = 3; e < 6; ++e) {
                const UnitObs& eu = o.units[e];
                if (!eu.alive || !eu.visible) continue;
                if (eu.unstop_t > 13 || eu.deflect_t > 13) continue;
                const bool frozen_target = (eu.windup_t >= 11 || eu.laser_t >= 13 || eu.stun_t >= 10);
                i64 px = 0, py = 0;
                bt.predict_enemy_pos(e, 13, px, py, o, 35, 2500);
                if (dist2(s.x, s.y, px, py) > 60000LL * 60000LL) continue;
                i64 sc = 0;
                if (eu.windup_t >= 11) sc += 32000;
                else if (eu.windup_t >= 6) sc += 16000;
                if (eu.laser_t >= 13) sc += 15000;
                if (eu.slow_t > 0 || bt.los[e].body == BODY_LARGE) sc += 6000;
                int cluster = 1;
                for (int k = 3; k < 6; ++k) {
                    if (k != e && o.units[k].alive && o.units[k].visible &&
                        dist2(px, py, o.units[k].x, o.units[k].y) <= 4000LL * 4000LL) {
                        ++cluster; sc += 18000;
                    }
                }
                if (in_zone_pt(bt.cfg, px, py, body_radius(bt.los[e].body)) && (frozen_target || cluster >= 2 || bt.los[e].body == BODY_LARGE)) {
                    sc += 8000;
                }
                for (int a = 0; a < 3; ++a) {
                    if (o.units[a].alive && o.units[a].unstop_t <= 13 && o.units[a].deflect_t <= 13) {
                        i64 reach = 3200 + body_radius(bt.los[a].body) + 800;
                        if (dist2(px, py, o.units[a].x, o.units[a].y) <= reach * reach) sc -= 28000;
                    }
                }
                if (sc > best_sc) { best_sc = sc; best_tx = px; best_ty = py; }
            }
            if (best_sc >= 16000) return ret({ACT_SKILL, best_tx, best_ty, 0, msg, true});
        }

        auto try_staff_heal = [&](bool is_main, Action& out_act) -> bool {
            if ((is_main ? s.cd_main : s.cd_sub) > 0 || s.cd_gcd > 0) return false;
            int best_a = -1; i64 best_sc = 0;
            for (int a = 0; a < 3; ++a) {
                const UnitObs& au = o.units[a];
                if (!au.alive) continue;
                const i64 ax = (a == 0) ? s.x : au.x;
                const i64 ay = (a == 0) ? s.y : au.y;
                const i64 ahp = (a == 0) ? s.hp : au.hp;
                if (a != 0 && dist2(s.x, s.y, ax, ay) > 40000LL * 40000LL) continue;
                const i64 miss = au.max_hp - ahp;
                const i64 min_miss = is_main ? 500 : 1800;
                if (miss < min_miss) continue;
                const i64 heal_val = imin(miss, staff_base_heal(au.max_hp));
                i64 sc = heal_val;
                if (ahp < au.max_hp * 65 / 100) sc += 3500;
                if (ahp < au.max_hp * 35 / 100) sc += 7000;
                if (au.grievous_t > 0) sc = tdiv(sc * 3, 5);
                if (sc > best_sc) { best_sc = sc; best_a = a; }
            }
            if (best_a >= 0 && best_sc >= 700) {
                out_act = {is_main ? ACT_PRIMARY : ACT_SECONDARY, best_a, 0, 0, msg, true};
                return true;
            }
            return false;
        };

        if (my_lo.main_w == WEP_STAFF && !item_sprint) {
            Action h_act;
            if (try_staff_heal(true, h_act)) return ret(h_act);
        }

        if (my_lo.sub_w == WEP_STAFF && !item_sprint && (s.overload_t == 0 || s.hp < s.max_hp * 50 / 100)) {
            bool need_sub_heal = (s.hp <= s.max_hp - 2000 && (s.cd_main > 0 || s.hp < s.max_hp * 65 / 100));
            for (int a = 1; a <= 2; ++a) {
                if (o.units[a].alive && o.units[a].hp <= o.units[a].max_hp * 62 / 100) need_sub_heal = true;
            }
            if (need_sub_heal) {
                Action h_act;
                if (try_staff_heal(false, h_act)) return ret(h_act);
            }
        }

        // 5. Offensive Weapons
        auto try_blade = [&](bool is_main, Action& out_act) -> bool {
            if ((is_main ? s.cd_main : s.cd_sub) > 0 || s.cd_gcd > 0) return false;
            int best_e = -1; i64 best_sc = -1; i64 best_ang = s.dir;
            for (int e = 3; e < 6; ++e) {
                const UnitObs& eu = o.units[e];
                if (!eu.alive || !eu.visible || eu.invuln_t > 6) continue;
                i64 ex = 0, ey = 0;
                bt.predict_enemy_pos(e, 7, ex, ey, o, 40, 2500);
                const i64 e_rad = body_radius(bt.los[e].body);
                const i64 ang = atan2_mdeg(ey - s.y, ex - s.x);
                const i64 ox = s.x + tdiv(my_rad * cos_mdeg(ang), TRIG_SCALE);
                const i64 oy = s.y + tdiv(my_rad * sin_mdeg(ang), TRIG_SCALE);
                const i64 d = dist_i(ox, oy, ex, ey);
                const i64 cur_d = dist_i(s.x, s.y, eu.x, eu.y);
                if (d <= 6000 + e_rad - 200 || cur_d <= 6000 + my_rad + e_rad - 300) {
                    i64 sc = 10000 - (eu.hp + eu.shield) / 2;
                    if (e == focus_e) sc += 5000;
                    if (sc > best_sc) { best_sc = sc; best_e = e; best_ang = ang; }
                }
            }
            if (best_e >= 0) {
                if (is_main && s.cd_skill == 0 && s.empower_blade_t == 0) {
                    out_act = {ACT_SKILL, 0, 0, 0, msg, true};
                    return true;
                }
                out_act = {is_main ? ACT_PRIMARY : ACT_SECONDARY, best_ang, 0, 0, msg, true};
                return true;
            }
            return false;
        };

        auto try_sniper = [&](bool is_main, Action& out_act) -> bool {
            if ((is_main ? s.cd_main : s.cd_sub) > 0 || s.cd_gcd > 0) return false;
            if (item_sprint) return false;
            if (trapped_at(o, s.x, s.y, my_rad, s, 8)) return false;
            if (s.hp <= s.max_hp * 45 / 100 && hazard_cost(o, s.x, s.y, my_rad, my_lo, s, 5) >= 40000) return false;
            const i64 max_start_rng = (o.t < 95) ? 62000 : 75000;
            int best_e = -1; i64 best_aim = s.dir; i64 best_sc = -1000000;
            for (int e = 3; e < 6; ++e) {
                const UnitObs& eu = o.units[e];
                if (!eu.alive || !eu.visible || eu.invuln_t > 12) continue;
                i64 aim = 0, hd = 0;
                if (bt.solve_proj_aim(e, 14, 4500, max_start_rng, bt.cfg.rad_sniper, s.x, s.y, my_rad, o, aim, hd)) {
                    i64 sc = 40000 - hd / 4 - (eu.hp + eu.shield);
                    if (e == focus_e) sc += 10000;
                    if (eu.stun_t > 0 || eu.windup_t > 0 || eu.laser_t > 0) sc += 15000;
                    if (eu.deflect_t > 4) sc -= 8000;
                    if (sc > best_sc) { best_sc = sc; best_e = e; best_aim = aim; }
                }
            }
            if (best_e >= 0) {
                if (is_main && s.cd_skill == 0 && s.double_ready_t == 0) {
                    out_act = {ACT_SKILL, 0, 0, 0, msg, true};
                    return true;
                }
                out_act = {is_main ? ACT_PRIMARY : ACT_SECONDARY, best_aim, 0, 0, msg, true};
                return true;
            }
            return false;
        };

        auto try_energy = [&](bool is_main, Action& out_act) -> bool {
            if ((is_main ? s.cd_main : s.cd_sub) > 0 || s.cd_gcd > 0) return false;
            if (item_sprint) return false;
            // Don't fire secondary Energy bolt if we are Blade Stealth assassin waiting for close ambush!
            if (!is_main && my_lo.main_w == WEP_BLADE && s.stealth_t > 0) return false;
            const i64 max_e_rng = 50000;
            int best_e = -1; i64 best_aim = s.dir; i64 best_sc = -1000000; i64 best_hd = 999999;
            for (int e = 3; e < 6; ++e) {
                const UnitObs& eu = o.units[e];
                if (!eu.alive || !eu.visible || eu.invuln_t > 6) continue;
                i64 aim = 0, hd = 0;
                if (bt.solve_proj_aim(e, 3, 2000, max_e_rng, bt.cfg.rad_energy, s.x, s.y, my_rad, o, aim, hd, true)) {
                    if (eu.deflect_t > 2 && iabs(angle_diff_mdeg(eu.deflect_dir, norm_mdeg(aim + 180000))) <= 75000) {
                        continue;
                    }
                    // Heavily prefer close high-probability hits and backstab opportunities
                    i64 sc = 52000 - hd - (eu.hp + eu.shield) / 2;
                    if (e == focus_e) sc += 4000;
                    if (eu.slow_t == 0) sc += 3000;
                    if (eu.shield <= 0 && iabs(angle_diff_mdeg(eu.dir, aim)) <= 55000) sc += 4500;
                    if (sc > best_sc) { best_sc = sc; best_e = e; best_aim = aim; best_hd = hd; }
                }
            }
            if (best_e >= 0) {
                if (is_main && s.cd_skill == 0 && s.overload_t == 0 && best_hd <= 35000) {
                    out_act = {ACT_SKILL, 0, 0, 0, msg, true};
                    return true;
                }
                out_act = {is_main ? ACT_PRIMARY : ACT_SECONDARY, best_aim, 0, 0, msg, true};
                return true;
            }
            return false;
        };

        Action w_act;
        if (my_lo.main_w == WEP_BLADE && try_blade(true, w_act)) return ret(w_act);
        if (my_lo.main_w == WEP_SNIPER && try_sniper(true, w_act)) return ret(w_act);
        if (my_lo.main_w == WEP_ENERGY && try_energy(true, w_act)) return ret(w_act);

        if (my_lo.sub_w == WEP_BLADE && try_blade(false, w_act)) return ret(w_act);
        if (my_lo.sub_w == WEP_STAFF && !item_sprint && try_staff_heal(false, w_act)) return ret(w_act);
        if (my_lo.sub_w == WEP_ENERGY && try_energy(false, w_act)) return ret(w_act);
        if (my_lo.sub_w == WEP_SNIPER && try_sniper(false, w_act)) return ret(w_act);

        // 6. Move Skills
        if (s.cd_move == 0) {
            if (my_lo.move_s == MOVE_DASH) {
                const i64 d_goal = dist_i(s.x, s.y, tx, ty);
                const i64 nav_d = bt.nav.find_next_dir(bt.cfg, s.x, s.y, tx, ty, my_rad, true);
                bool should_dash = false;
                i64 dash_dir = nav_d;

                const bool reserve_dash_for_item = (my_lo.body == BODY_SMALL &&
                    ((o.sp_item_timer > 0 && o.sp_item_timer <= 140) ||
                     (o.hp_item_timer > 0 && o.hp_item_timer <= 140)) &&
                    !item_sprint);

                if (my_lo.body != BODY_LARGE && iabs(s.y) <= 13000) {
                    if (intent == 2 && s.x >= 40000 && s.x <= 41600) {
                        should_dash = true; dash_dir = 0;
                    } else if (intent != 2 && s.x >= 46900 && s.x <= 48500) {
                        should_dash = true; dash_dir = 180000;
                    }
                }
                if (!should_dash && my_lo.body != BODY_LARGE && intent == 1 &&
                    s.x >= -27000 && s.x <= -3000 && s.y >= -38200 && s.y <= -36700) {
                    should_dash = true; dash_dir = 90000;
                }
                if (!should_dash && hazard_cost(o, s.x, s.y, my_rad, my_lo, s, 4) >= 40000) {
                    should_dash = true;
                    dash_dir = pick_best_move(o, s, my_lo, tx, ty, focus_e).arg0;
                }
                const bool wait_for_water2 = (intent == 2 && my_lo.body != BODY_LARGE && s.x >= 20000 && s.x < 40000);
                if (!should_dash && !wait_for_water2 && !reserve_dash_for_item && d_goal >= 13000) {
                    i64 lx = s.x + tdiv(6000 * cos_mdeg(nav_d), TRIG_SCALE);
                    i64 ly = s.y + tdiv(6000 * sin_mdeg(nav_d), TRIG_SCALE);
                    if (!NavGrid::segment_hits_wall(bt.cfg, s.x, s.y, lx, ly, my_rad) &&
                        !in_any_water_pt(bt.cfg, lx, ly, my_rad)) {
                        if (intent == 1 || intent == 2 || intent == 3 || my_lo.main_w == WEP_BLADE || !in_zone_pt(bt.cfg, s.x, s.y, my_rad)) {
                            should_dash = true; dash_dir = nav_d;
                        }
                    }
                }
                if (should_dash) return ret({ACT_MOVE_SKILL, norm_mdeg(dash_dir), 0, 0, msg, true});
            } else if (my_lo.move_s == MOVE_HASTE && s.haste_t == 0) {
                if (s.slow_t > 0 || dist_i(s.x, s.y, tx, ty) > 12000) {
                    return ret({ACT_MOVE_SKILL, 0, 0, 0, msg, true});
                }
            }
        }

        // 7. Move
        return ret(pick_best_move(o, s, my_lo, tx, ty, focus_e));
    }
};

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

    i64 round_idx = 0, prev_my_score = -1, prev_opp_score = -1;
    std::cin >> round_idx >> prev_my_score >> prev_opp_score;
    Loadout prev_los[6]{};
    for (int i = 0; i < 6; ++i) {
        std::cin >> prev_los[i].body >> prev_los[i].main_w >> prev_los[i].sub_w
                 >> prev_los[i].move_s >> prev_los[i].def_s >> prev_los[i].ult_s;
    }
    (void)prev_los;

    Loadout init_lo = make_init_loadout(slot_in_team);
    std::cout << init_lo.body << ' ' << init_lo.main_w << ' ' << init_lo.sub_w << ' '
              << init_lo.move_s << ' ' << init_lo.def_s << ' ' << init_lo.ult_s << std::endl;

    Loadout init_los[6]{};
    for (int i = 0; i < 6; ++i) {
        std::cin >> init_los[i].body >> init_los[i].main_w >> init_los[i].sub_w
                 >> init_los[i].move_s >> init_los[i].def_s >> init_los[i].ult_s;
    }
    i64 draft_msg = 0xA0 | (slot_in_team & 3);
    std::cout << draft_msg << std::endl;

    i64 team_msgs[3]{};
    std::cin >> team_msgs[0] >> team_msgs[1] >> team_msgs[2];
    Loadout req_lo = choose_bp_swap(slot_in_team, round_idx, prev_my_score, prev_opp_score, init_los, team_msgs);
    std::cout << req_lo.body << ' ' << req_lo.main_w << ' ' << req_lo.sub_w << ' '
              << req_lo.move_s << ' ' << req_lo.def_s << ' ' << req_lo.ult_s << std::endl;

    Loadout los[6]{};
    for (int i = 0; i < 6; ++i) {
        std::cin >> los[i].body >> los[i].main_w >> los[i].sub_w
                 >> los[i].move_s >> los[i].def_s >> los[i].ult_s;
    }

    BotTracker tracker;
    tracker.init(cfg, team_idx, slot_in_team, los);
    DecisionEngine engine{tracker};

    Obs o;
    size_t n_projs = 0;
    while (std::cin >> o.t >> o.left >> o.my_score >> o.opp_score >> o.zone_owner >> o.zone_prog
                    >> o.hp_item_on >> o.hp_item_timer >> o.sp_item_on >> o.sp_item_timer >> n_projs) {
        for (int i = 0; i < 6; ++i) {
            UnitObs& u = o.units[i];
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
        }
        o.projs.resize(n_projs);
        for (size_t i = 0; i < n_projs; ++i) {
            std::cin >> o.projs[i].kind >> o.projs[i].team >> o.projs[i].x >> o.projs[i].y
                     >> o.projs[i].vx >> o.projs[i].vy >> o.projs[i].radius >> o.projs[i].target_slot;
        }

        Action act = engine.decide(o);
        if (act.msg < 0 || act.msg > 255) act.msg = 0;
        if (act.kind == ACT_MOVE || act.kind == ACT_MOVE_SKILL) {
            if (act.kind == ACT_MOVE || los[0].move_s == MOVE_DASH) act.arg0 = norm_mdeg(act.arg0);
        } else if (act.kind == ACT_PRIMARY || act.kind == ACT_SECONDARY) {
            int w = (act.kind == ACT_PRIMARY) ? los[0].main_w : los[0].sub_w;
            if (w != WEP_STAFF) act.arg0 = norm_mdeg(act.arg0);
        } else if (act.kind == ACT_DEF_SKILL && los[0].def_s == DEF_DEFLECT) {
            act.arg0 = norm_mdeg(act.arg0);
        } else if (act.kind == ACT_ULT && los[0].ult_s == ULT_LASER) {
            act.arg0 = norm_mdeg(act.arg0);
        }

        tracker.record_sent(act);
        std::cout << act.kind << ' ' << act.arg0 << ' ' << act.arg1 << ' ' << act.arg2 << ' ' << act.msg << std::endl;
    }
    return 0;
}
