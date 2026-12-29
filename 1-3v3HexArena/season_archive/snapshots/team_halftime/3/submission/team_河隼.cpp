// HexArena 3v3 Team Submission - 河隼 [3, 7, 2] (Seat 0 Anchor v2, v3.4 + Dynamic Maps)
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

inline bool in_rect_pad(i64 x, i64 y, const Rect& r, i64 pad) {
    return x >= r.x0 - pad && x <= r.x1 + pad && y >= r.y0 - pad && y <= r.y1 + pad;
}

inline bool is_point_legal(const Config& cfg, i64 x, i64 y, i64 rad, bool allow_water) {
    if (!NavGrid::inside_hex(cfg, x, y, rad)) return false;
    for (const Rect& w : cfg.walls) {
        if (in_rect_pad(x, y, w, rad - 1)) return false;
    }
    if (!allow_water) {
        for (const Rect& wt : cfg.waters) {
            if (in_rect_pad(x, y, wt, rad - 1)) return false;
        }
    }
    return true;
}

inline bool in_any_water_pt(const Config& cfg, i64 x, i64 y, i64 rad) {
    for (const Rect& wt : cfg.waters) {
        if (in_rect_pad(x, y, wt, rad - 1)) return true;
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

inline void sim_move_terrain_pt(const Config& cfg, i64& ux, i64& uy, i64 tx, i64 ty, i64 rad, bool dash) {
    if (ux == tx && uy == ty) return;
    auto legal = [&](i64 x, i64 y) { return is_point_legal(cfg, x, y, rad, dash); };
    if (!legal(ux, uy)) {
        if (legal(tx, ty)) { ux = tx; uy = ty; }
        return;
    }
    auto pass = [&](i64 x, i64 y) {
        return legal(x, y) && !NavGrid::segment_hits_obstacle(cfg, ux, uy, x, y, rad - 1, !dash);
    };
    if (pass(tx, ty)) { ux = tx; uy = ty; return; }
    auto clip = [&](i64 dx, i64 dy) {
        i64 a = 0, b = 1024;
        while (a < b) {
            i64 mid = (a + b + 1) / 2;
            i64 qx = ux + tdiv((dx - ux) * mid, 1024);
            i64 qy = uy + tdiv((dy - uy) * mid, 1024);
            if (pass(qx, qy)) a = mid; else b = mid - 1;
        }
        return std::pair<i64, i64>{ux + tdiv((dx - ux) * a, 1024), uy + tdiv((dy - uy) * a, 1024)};
    };
    auto straight = clip(tx, ty);
    auto side_x = clip(tx, uy);
    auto side_y = clip(ux, ty);
    auto value = [&](std::pair<i64, i64> q) {
        return (q.first - ux) * (tx - ux) + (q.second - uy) * (ty - uy);
    };
    i64 v = value(straight), vx = value(side_x), vy = value(side_y);
    auto best = (vx > v && vx > vy) ? side_x : ((vy > v && vy > vx) ? side_y : straight);
    ux = best.first; uy = best.second;
}

inline bool sim_dash_landing(const Config& cfg, i64 sx, i64 sy, i64 rad, i64 dash_dir, i64& out_x, i64& out_y) {
    const i64 d = norm_mdeg(dash_dir);
    const i64 dx = tdiv(P2_DASH_SPEED * cos_mdeg(d), TRIG_SCALE);
    const i64 dy = tdiv(P2_DASH_SPEED * sin_mdeg(d), TRIG_SCALE);
    i64 ux = sx, uy = sy;
    bool in_water = false;
    i64 entry_x = sx, entry_y = sy;
    for (int t = 0; t < P2_DASH_TICKS; ++t) {
        const i64 px = ux, py = uy;
        sim_move_terrain_pt(cfg, ux, uy, ux + dx, uy + dy, rad, true);
        if (in_any_water_pt(cfg, ux, uy, rad)) {
            if (!in_water && !in_any_water_pt(cfg, px, py, rad)) {
                i64 lo = 0, hi = 1024;
                while (lo < hi) {
                    i64 mid = (lo + hi + 1) >> 1;
                    i64 cx = px + tdiv((ux - px) * mid, 1024);
                    i64 cy = py + tdiv((uy - py) * mid, 1024);
                    if (!in_any_water_pt(cfg, cx, cy, rad)) lo = mid; else hi = mid - 1;
                }
                entry_x = px + tdiv((ux - px) * lo, 1024);
                entry_y = py + tdiv((uy - py) * lo, 1024);
                in_water = true;
            }
        } else {
            in_water = false;
        }
        if (t + 1 == P2_DASH_TICKS && in_any_water_pt(cfg, ux, uy, rad)) {
            i64 wet_x = ux, wet_y = uy;
            bool have = false, tied = false;
            i64 best_x = px, best_y = py;
            std::array<i64, 3> best_key{};
            auto cand = [&](i64 qx, i64 qy) {
                if (!is_point_legal(cfg, qx, qy, rad, false)) return;
                std::array<i64, 3> k{
                    dist2(wet_x, wet_y, qx, qy),
                    dist2(px, py, qx, qy),
                    (qx - wet_x) * dx + (qy - wet_y) * dy
                };
                if (!have || k < best_key) {
                    have = true; tied = false; best_x = qx; best_y = qy; best_key = k;
                } else if (k == best_key && (best_x != qx || best_y != qy)) {
                    tied = true;
                }
            };
            for (const Rect& wt : cfg.waters) {
                if (in_rect_pad(wet_x, wet_y, wt, rad - 1)) {
                    cand(wt.x0 - rad, wet_y);
                    cand(wt.x1 + rad, wet_y);
                    cand(wet_x, wt.y0 - rad);
                    cand(wet_x, wt.y1 + rad);
                }
            }
            if (in_water && is_point_legal(cfg, entry_x, entry_y, rad, false) &&
                (!have || tied || dist2(wet_x, wet_y, entry_x, entry_y) <= 16 * best_key[0])) {
                ux = entry_x; uy = entry_y;
            } else if (!have || tied) {
                if (!is_point_legal(cfg, px, py, rad, false)) return false;
                ux = px; uy = py;
            } else {
                ux = best_x; uy = best_y;
            }
        }
    }
    out_x = ux; out_y = uy;
    return is_point_legal(cfg, out_x, out_y, rad, false);
}

struct FineNav {
    static constexpr int NX = 101;
    static constexpr int NY = 89;
    static constexpr i64 CELL = 2000;
    static constexpr i64 OX = -100000;
    static constexpr i64 OY = -88000;

    bool blocked[3][NY][NX]{};

    void build(const Config& cfg) {
        const i64 rads[3] = {1550, 1050, 650};
        for (int b = 0; b < 3; ++b) {
            const i64 r = rads[b];
            for (int iy = 0; iy < NY; ++iy) {
                for (int ix = 0; ix < NX; ++ix) {
                    const i64 cx = OX + ix * CELL;
                    const i64 cy = OY + iy * CELL;
                    bool blk = !NavGrid::inside_hex(cfg, cx, cy, r);
                    if (!blk) {
                        for (const Rect& w : cfg.walls) {
                            if (in_rect_pad(cx, cy, w, r)) { blk = true; break; }
                        }
                    }
                    if (!blk) {
                        for (const Rect& wt : cfg.waters) {
                            if (in_rect_pad(cx, cy, wt, r)) { blk = true; break; }
                        }
                    }
                    blocked[b][iy][ix] = blk;
                }
            }
        }
    }

    i64 find_next_dir(const Config& cfg, int body, i64 sx, i64 sy, i64 tx, i64 ty, i64* out_nav_dist = nullptr) const {
        const i64 rad = body_radius(body);
        if (!NavGrid::segment_hits_obstacle(cfg, sx, sy, tx, ty, rad, true)) {
            if (out_nav_dist) *out_nav_dist = dist_i(sx, sy, tx, ty);
            return atan2_mdeg(ty - sy, tx - sx);
        }
        const int b = iclamp(body, 0, 2);
        const auto& grid = blocked[b];
        auto to_ix = [&](i64 x) { return int(iclamp((x - OX + CELL / 2) / CELL, 0, NX - 1)); };
        auto to_iy = [&](i64 y) { return int(iclamp((y - OY + CELL / 2) / CELL, 0, NY - 1)); };
        int six = to_ix(sx), siy = to_iy(sy);
        int tix = to_ix(tx), tiy = to_iy(ty);

        auto snap_free = [&](int& ix, int& iy) {
            if (!grid[iy][ix]) return;
            int best_d = 999999, bx = ix, by = iy;
            for (int dy = -3; dy <= 3; ++dy) {
                for (int dx = -3; dx <= 3; ++dx) {
                    int nx = ix + dx, ny = iy + dy;
                    if (nx >= 0 && nx < NX && ny >= 0 && ny < NY && !grid[ny][nx]) {
                        int dd = dx * dx + dy * dy;
                        if (dd < best_d) { best_d = dd; bx = nx; by = ny; }
                    }
                }
            }
            ix = bx; iy = by;
        };
        snap_free(tix, tiy);

        static int dist_arr[NY][NX];
        static int parent_arr[NY][NX];
        for (int y = 0; y < NY; ++y) {
            for (int x = 0; x < NX; ++x) {
                dist_arr[y][x] = -1;
                parent_arr[y][x] = -1;
            }
        }
        struct Node { int x, y; };
        static std::array<Node, NX * NY> q{};
        int head = 0, tail = 0;
        dist_arr[tiy][tix] = 0;
        q[tail++] = {tix, tiy};
        static const int DX[8] = {1, -1, 0, 0, 1, 1, -1, -1};
        static const int DY[8] = {0, 0, 1, -1, 1, -1, 1, -1};
        while (head < tail) {
            const Node cur = q[head++];
            if (cur.x == six && cur.y == siy) break;
            for (int k = 0; k < 8; ++k) {
                const int nx = cur.x + DX[k], ny = cur.y + DY[k];
                if (nx < 0 || nx >= NX || ny < 0 || ny >= NY) continue;
                if (dist_arr[ny][nx] >= 0) continue;
                if (grid[ny][nx] && !(nx == six && ny == siy)) continue;
                if (k >= 4 && (grid[cur.y][nx] || grid[ny][cur.x])) continue;
                dist_arr[ny][nx] = dist_arr[cur.y][cur.x] + (k < 4 ? 10 : 14);
                parent_arr[ny][nx] = cur.y * NX + cur.x;
                q[tail++] = {nx, ny};
            }
        }
        if (dist_arr[siy][six] >= 0) {
            if (out_nav_dist) *out_nav_dist = i64(dist_arr[siy][six]) * CELL / 10;
            int cx = six, cy = siy;
            i64 best_wx = OX + six * CELL, best_wy = OY + siy * CELL;
            bool found_vis = false;
            for (int step = 0; step < 30; ++step) {
                int p = parent_arr[cy][cx];
                if (p < 0) break;
                int px = p % NX, py = p / NX;
                i64 wx = OX + px * CELL, wy = OY + py * CELL;
                if (!NavGrid::segment_hits_obstacle(cfg, sx, sy, wx, wy, rad, true)) {
                    best_wx = wx; best_wy = wy;
                    found_vis = true;
                } else if (found_vis) {
                    break;
                }
                cx = px; cy = py;
            }
            if (found_vis && (best_wx != sx || best_wy != sy)) {
                return atan2_mdeg(best_wy - sy, best_wx - sx);
            }
            int p = parent_arr[siy][six];
            if (p >= 0) {
                i64 wx = OX + (p % NX) * CELL, wy = OY + (p / NX) * CELL;
                if (wx != sx || wy != sy) return atan2_mdeg(wy - sy, wx - sx);
            }
        } else {
            int best_x = six, best_y = siy, best_val = 999999;
            for (int k = 0; k < 8; ++k) {
                int nx = six + DX[k], ny = siy + DY[k];
                if (nx >= 0 && nx < NX && ny >= 0 && ny < NY && dist_arr[ny][nx] >= 0 && dist_arr[ny][nx] < best_val) {
                    best_val = dist_arr[ny][nx]; best_x = nx; best_y = ny;
                }
            }
            if (best_val < 999999) {
                i64 wx = OX + best_x * CELL, wy = OY + best_y * CELL;
                if (out_nav_dist) *out_nav_dist = i64(best_val) * CELL / 10;
                if (wx != sx || wy != sy) return atan2_mdeg(wy - sy, wx - sx);
            }
        }
        if (out_nav_dist) *out_nav_dist = dist_i(sx, sy, tx, ty) + 30000;
        return atan2_mdeg(ty - sy, tx - sx);
    }
};

// ------------------------------------------------------------------ 河隼 BP & Loadouts
// 河隼 [3, 7, 2]: Seat 0 (p3) holds exclusive BP authority; p7 & p2 echo baseline.

Loadout make_init_loadout(int slot_in_team) {
    if (slot_in_team == 0) {
        return {BODY_LARGE, WEP_ENERGY, WEP_STAFF, MOVE_DASH, DEF_GROWTH, ULT_DEATH, true};
    }
    if (slot_in_team == 1) {
        return {BODY_LARGE, WEP_SNIPER, WEP_STAFF, MOVE_HASTE, DEF_GROWTH, ULT_DEATH, true};
    }
    return {BODY_MEDIUM, WEP_ENERGY, WEP_STAFF, MOVE_STEALTH, DEF_GROWTH, ULT_LASER, true};
}

Loadout choose_bp_swap(
    const Config& cfg,
    int slot_in_team,
    i64 round_idx,
    i64 prev_my_score,
    i64 prev_opp_score,
    const Loadout init_los[6]
) {
    if (slot_in_team != 0) return init_los[0];

    const Loadout cur = init_los[0];
    const Loadout* opp_lo = &init_los[3];

    int opp_blades = 0, opp_snipers = 0, opp_energies = 0;
    int opp_smalls = 0, opp_deflects = 0, opp_stealths = 0;
    for (int i = 0; i < 3; ++i) {
        if (opp_lo[i].main_w == WEP_BLADE) ++opp_blades;
        if (opp_lo[i].main_w == WEP_SNIPER) ++opp_snipers;
        if (opp_lo[i].main_w == WEP_ENERGY) ++opp_energies;
        if (opp_lo[i].body == BODY_SMALL) ++opp_smalls;
        if (opp_lo[i].def_s == DEF_DEFLECT) ++opp_deflects;
        if (opp_lo[i].move_s == MOVE_STEALTH) ++opp_stealths;
    }

    const Loadout tank_deflect{BODY_LARGE, WEP_ENERGY, WEP_STAFF, MOVE_DASH, DEF_DEFLECT, ULT_DEATH, true};
    const Loadout tank_deflect_laser{BODY_LARGE, WEP_ENERGY, WEP_STAFF, MOVE_DASH, DEF_DEFLECT, ULT_LASER, true};
    (void)cfg;

    if (opp_stealths >= 2 && cur != tank_deflect_laser) {
        return tank_deflect_laser;
    }
    if ((opp_snipers >= 2 || opp_blades >= 2) && cur.def_s != DEF_DEFLECT) {
        return tank_deflect;
    }
    if (round_idx >= 1 && prev_my_score >= 0 && prev_my_score <= prev_opp_score) {
        if (cur.def_s != DEF_DEFLECT && cur != tank_deflect) {
            return tank_deflect;
        }
        if (opp_blades <= 1 && cur != tank_deflect_laser) {
            return tank_deflect_laser;
        }
    }
    return cur;
}

// ------------------------------------------------------------------ Self Future Projection (3 ticks, v3.4 exact)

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
    FineNav fnav;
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

    bool prev_vis[6]{true, true, true, true, true, true};
    i64 last_stealth_start_t[6]{-10000, -10000, -10000, -10000, -10000, -10000};

    void init(const Config& c, int tm, int sl, const Loadout l[6]) {
        cfg = c;
        team_idx = tm;
        slot_in_team = sl;
        for (int i = 0; i < 6; ++i) los[i] = l[i];
        nav.build(cfg);
        fnav.build(cfg);
    }

    void update_velocities(const Obs& o) {
        for (int i = 0; i < 6; ++i) {
            const UnitObs& u = o.units[i];
            if (i >= 3) {
                if (u.alive && !u.visible && prev_vis[i]) {
                    last_stealth_start_t[i] = o.t;
                }
                prev_vis[i] = (u.alive && u.visible);
            }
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

    bool enemy_stealth_likely_ready(int e, i64 cur_t) const {
        if (los[e].move_s != MOVE_STEALTH) return false;
        if (last_stealth_start_t[e] >= 0 && cur_t - last_stealth_start_t[e] < 415) return false;
        return true;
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
            s.dash_dx = tdiv(P2_DASH_SPEED * cos_mdeg(s.dir), TRIG_SCALE);
            s.dash_dy = tdiv(P2_DASH_SPEED * sin_mdeg(s.dir), TRIG_SCALE);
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
        if (s.double_ready_t > 0) {
            --s.double_ready_t;
            if (s.double_ready_t == 0) s.cd_skill = imax(0LL, s.cd_skill - P3_DOUBLE_ABORT_REFUND);
        }
        if (s.empower_blade_t > 0) --s.empower_blade_t;
        if (s.phantom_t > 0) --s.phantom_t;

        const bool in_stun = s.stun_t > 0;
        const bool in_rec = s.recovery_t > 0;
        if (s.stun_t > 0) --s.stun_t;
        if (s.recovery_t > 0) --s.recovery_t;

        if (s.deflect_delay_t > 0) {
            --s.deflect_delay_t;
            if (s.deflect_delay_t == 0) { s.deflect_t = P3_DEFLECT_ACTIVE_TICKS; s.deflect_dir = s.dir; }
        } else if (s.deflect_t > 0) {
            --s.deflect_t; s.deflect_dir = s.dir;
        }

        if (act.kind == ACT_CANCEL_LASER) {
            if (!in_stun && s.windup_t > 0 && s.windup_kind == 6 &&
                act.arg0 == 0 && act.arg1 == 0 && act.arg2 == 0) {
                s.windup_t = 0; s.windup_kind = 0; s.windup_empowered = false;
                s.sp = imin(cfg.sp_max, s.sp + 60 * UNIT);
                return;
            }
        }

        if (s.laser_t > 0) {
            --s.laser_t;
            if (act.kind == ACT_ULT) {
                const i64 diff = angle_diff_mdeg(s.laser_dir, act.arg0);
                s.laser_dir = norm_mdeg(s.laser_dir + iclamp(diff, -LASER_STEER_MDEG, LASER_STEER_MDEG));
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
                    s.windup_arg0 = norm_mdeg(s.windup_arg0 + iclamp(diff, -10000, 10000));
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
                    const i64 c_cur = 17 - s.windup_t;
                    const i64 refund = tdiv((s.windup_kind == 3 ? 10LL : 20LL) * (16 - imax(8LL, c_cur)), 8LL);
                    if (s.windup_kind == 3) {
                        s.cd_main = imax(0LL, s.cd_main - refund);
                        if (s.windup_empowered) s.cd_skill = imax(0LL, s.cd_skill - P3_DOUBLE_ABORT_REFUND);
                    } else {
                        s.cd_sub = imax(0LL, s.cd_sub - refund);
                    }
                    s.windup_t = 0; s.windup_kind = 0; s.windup_empowered = false;
                    s.recovery_t = SNIPER_CANCEL_RECOVERY;
                    return;
                }
            } else {
                if (s.windup_kind == 1 || s.windup_kind == 2) {
                    const i64 expect_act = (s.windup_kind == 1) ? ACT_PRIMARY : ACT_SECONDARY;
                    if (act.kind == expect_act) {
                        const i64 diff = angle_diff_mdeg(s.windup_arg0, norm_mdeg(act.arg0));
                        s.windup_arg0 = norm_mdeg(s.windup_arg0 + iclamp(diff, -30000, 30000));
                        s.dir = s.windup_arg0;
                        i64 perm = iclamp(act.arg1, 0LL, 1000LL);
                        if (perm > 0) {
                            i64 spd = tdiv(body_base_speed(lo.body) * iclamp(100 + (s.spawn_haste_t > 0 ? 50 : 0) + (s.haste_t > 0 ? 50 : 0) + (s.phantom_t > 0 ? 50 : 0) - (s.slow_t > 0 ? s.slow_pct : 0), 20, 240) * perm, 100000 * (s.deflect_t > 0 ? 4 : 2));
                            s.x += tdiv(spd * cos_mdeg(s.dir), TRIG_SCALE);
                            s.y += tdiv(spd * sin_mdeg(s.dir), TRIG_SCALE);
                            clamp_point(cfg, s.x, s.y, rad, false);
                        }
                    } else if (act.kind == ACT_MOVE) {
                        i64 perm = (act.arg1 > 0 && act.arg1 < 1000) ? act.arg1 : 1000;
                        i64 d = norm_mdeg(act.arg0);
                        i64 spd = tdiv(body_base_speed(lo.body) * iclamp(100 + (s.spawn_haste_t > 0 ? 50 : 0) + (s.haste_t > 0 ? 50 : 0) + (s.phantom_t > 0 ? 50 : 0) - (s.slow_t > 0 ? s.slow_pct : 0), 20, 240) * perm, 100000 * (s.deflect_t > 0 ? 4 : 2));
                        s.x += tdiv(spd * cos_mdeg(d), TRIG_SCALE);
                        s.y += tdiv(spd * sin_mdeg(d), TRIG_SCALE);
                        clamp_point(cfg, s.x, s.y, rad, false);
                    }
                } else if (s.windup_kind == 6 && act.kind == ACT_ULT) {
                    const i64 diff = angle_diff_mdeg(s.windup_arg0, act.arg0);
                    s.windup_arg0 = norm_mdeg(s.windup_arg0 + iclamp(diff, -LASER_STEER_MDEG, LASER_STEER_MDEG));
                    s.dir = s.windup_arg0;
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
                if (!in_stun && s.double_fire_cd > 3) s.cd_skill = imax(0LL, s.cd_skill - P3_DOUBLE_ABORT_REFUND);
                s.double_fire_cd = 0; s.double_armed = false;
            } else {
                const i64 rem = --s.double_fire_cd;
                if (act.kind == ACT_PRIMARY) {
                    s.double_armed = true;
                    const i64 diff = angle_diff_mdeg(s.double_aim_dir, norm_mdeg(act.arg0));
                    s.double_aim_dir = norm_mdeg(s.double_aim_dir + iclamp(diff, -10000, 10000));
                    s.dir = s.double_aim_dir;
                    double_consumed = true;
                    if (rem <= 2 && act.arg1 == 1) s.double_fire_cd = 0;
                } else if (!in_rec && act.kind != ACT_NONE) {
                    if (rem > 2) s.cd_skill = imax(0LL, s.cd_skill - P3_DOUBLE_ABORT_REFUND);
                    s.double_fire_cd = 0; s.double_armed = false;
                    s.recovery_t = SNIPER_CANCEL_RECOVERY;
                    return;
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
        const i64 dash_haste = (act.kind == ACT_MOVE_SKILL && lo.move_s == MOVE_DASH)
            ? ((s.spawn_haste_t > 0 ? 50 : 0) + (s.haste_t > 0 ? 50 : 0) + (s.phantom_t > 0 ? 50 : 0) + (s.empower_blade_t > 0 ? 25 : 0))
            : 0;
        if (act.kind != ACT_MOVE) { s.stealth_t = 0; s.spawn_haste_t = 0; }
        if (act.kind == ACT_MOVE) {
            const i64 d = norm_mdeg(act.arg0);
            s.dir = d;
            const i64 haste = (s.spawn_haste_t > 0 ? 50 : 0) + (s.haste_t > 0 ? 50 : 0) +
                              (s.phantom_t > 0 ? 50 : 0) + (s.empower_blade_t > 0 ? 25 : 0);
            const i64 slow = (s.slow_t > 0 ? s.slow_pct : 0);
            const i64 pct = iclamp(100 + haste - slow, 20, 240);
            const i64 div = (s.deflect_t > 0 ? 2 : 1);
            const i64 perm = (act.arg1 > 0 && act.arg1 < 1000) ? act.arg1 : 1000;
            const i64 spd = tdiv(body_base_speed(lo.body) * pct * perm, 100000 * div);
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
            else if (lo.main_w == WEP_SNIPER) { s.cd_skill = SNIPER_DOUBLE_SKILL_CD; s.double_ready_t = 80; }
            else if (lo.main_w == WEP_BLADE) { s.cd_skill = 160; s.empower_blade_t = 60; }
            else if (lo.main_w == WEP_STAFF) { s.cd_skill = 200; s.windup_t = 10; s.windup_kind = 5; }
        } else if (act.kind == ACT_MOVE_SKILL) {
            if (s.cd_move > 0) return;
            s.slow_t = 0; s.slow_pct = 0;
            if (lo.move_s == MOVE_DASH) {
                const i64 d = norm_mdeg(act.arg0);
                s.dir = d;
                s.cd_move = 240 - tdiv(120 * imin(100LL, dash_haste), 100);
                s.dash_t = P2_DASH_TICKS;
                s.dash_dx = tdiv(P2_DASH_SPEED * cos_mdeg(d), TRIG_SCALE);
                s.dash_dy = tdiv(P2_DASH_SPEED * sin_mdeg(d), TRIG_SCALE);
                s.x += s.dash_dx; s.y += s.dash_dy;
                clamp_point(cfg, s.x, s.y, rad, true);
                --s.dash_t;
            } else if (lo.move_s == MOVE_STEALTH) { s.cd_move = 420; s.stealth_t = 80; }
            else if (lo.move_s == MOVE_HASTE) { s.cd_move = P2_HASTE_CD; s.haste_t = 100; }
        } else if (act.kind == ACT_DEF_SKILL) {
            if (s.cd_def > 0) return;
            if (lo.def_s == DEF_DEFLECT) {
                s.cd_def = 320; s.dir = norm_mdeg(act.arg0); s.deflect_dir = s.dir; s.deflect_delay_t = P2_DEFLECT_DELAY;
            } else if (lo.def_s == DEF_SHIELD) { s.cd_def = 480; }
            else if (lo.def_s == DEF_GROWTH) { s.cd_def = P2_GROWTH_CD; }
        } else if (act.kind == ACT_ULT) {
            if (s.sp < cfg.sp_max) return;
            if (lo.ult_s == ULT_LASER) {
                s.sp = 0; s.windup_t = 20; s.windup_kind = 6;
                s.dir = norm_mdeg(act.arg0); s.windup_arg0 = s.dir;
            } else if (lo.ult_s == ULT_DEATH) { s.sp = 0; s.windup_t = 20; s.windup_kind = 7; }
            else if (lo.ult_s == ULT_PHANTOM) { s.sp = 0; s.windup_t = P2_PHANTOM_WINDUP; s.windup_kind = 8; }
            else if (lo.ult_s == ULT_BLESS) { s.sp = 0; }
        }
    }

    SelfState predict_self_at_exec(const Obs& o) const {
        SelfState s = make_self_from_obs(o);
        const Loadout& lo = los[0];
        if (o.t < 3) {
            for (i64 k = o.t; k < 3; ++k) sim_one_tick_self(s, Action{}, lo);
            for (i64 k = 0; k < o.t; ++k) sim_one_tick_self(s, sent_q[k], lo);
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
            ox += tdiv(P2_DASH_SPEED * d_ticks * cos_mdeg(eu.dir), TRIG_SCALE);
            oy += tdiv(P2_DASH_SPEED * d_ticks * sin_mdeg(eu.dir), TRIG_SCALE);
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
        const i64 away_pad = (is_energy && v_rad_away > 100) ? imin(4200LL, v_rad_away * 12) : 0;
        const i64 est_arrive_d = imax(d, cur_d + (v_rad_away > 0 ? tdiv(v_rad_away * total_dt * (is_energy ? 95 : 80), 100) : 0));
        const i64 rng_margin = is_energy ? 1800 : 1400;
        const i64 reach_cap = my_rad + 100 + max_range + e_rad + proj_rad - 100 - rng_margin - away_pad;
        if (d > reach_cap || est_arrive_d > reach_cap) return false;

        const i64 aim = atan2_mdeg(py - sy, px - sx);
        const i64 bx = sx + tdiv((my_rad + 100) * cos_mdeg(aim), TRIG_SCALE);
        const i64 by = sy + tdiv((my_rad + 100) * sin_mdeg(aim), TRIG_SCALE);
        const i64 los_pad = is_energy ? 240 : 160;
        if (!bullet_path_clear(cfg, sx, sy, px, py, proj_rad + los_pad)) {
            if (!frozen) return false;
            const i64 aim0 = atan2_mdeg(eu.y - sy, eu.x - sx);
            if (!bullet_path_clear(cfg, sx, sy, eu.x, eu.y, proj_rad + los_pad)) return false;
            const i64 est_cur = cur_d + (v_rad_away > 0 ? tdiv(v_rad_away * (launch_delay + tau) * 80, 100) : 0);
            if (cur_d > reach_cap || est_cur > reach_cap) return false;
            out_dir = aim0; out_hit_dist = cur_d; return true;
        }
        if (NavGrid::segment_hits_wall(cfg, sx, sy, bx, by, proj_rad)) return false;
        out_dir = aim; out_hit_dist = d; return true;
    }
};

// ------------------------------------------------------------------ Tactical Decision (河隼)
// 河隼 MSG spec (p7 & p2):
//   low 3 bits (msg & 7): 4..6 -> enemy vis_slot 3..5 (focus)
//   mid 3 bits ((msg >> 3) & 7): 4..6 -> enemy vis_slot 3..5 (ult target)
//   high 2 bits ((msg >> 6) & 3): 1=HP item claim, 2=SP item claim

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
            if (bt.los[e].main_w == WEP_BLADE) {
                if (d <= 22000) sc += 6000;
                for (int a = 1; a <= 2; ++a) {
                    if (o.units[a].alive && dist2(eu.x, eu.y, o.units[a].x, o.units[a].y) <= 15000LL * 15000LL) {
                        sc += 8000;
                    }
                }
            }
            if (eu.stun_t > 0) sc += 6000;
            if (eu.invuln_t > 0 || eu.bless_t > 0) sc -= 14000;
            if (eu.deflect_t > 0) sc -= 3500;
            if (eu.shield <= 0 && iabs(angle_diff_mdeg(eu.dir, atan2_mdeg(eu.y - sy, eu.x - sx))) <= 55000) sc += 2500;
            if (NavGrid::segment_hits_wall(bt.cfg, sx, sy, eu.x, eu.y, 400)) sc -= 6000;
            sc -= d / 6;
            for (int a = 1; a <= 2; ++a) {
                if (!o.units[a].alive) continue;
                int low3 = int(o.units[a].msg & 7);
                if (low3 >= 4 && low3 <= 6 && (low3 - 1) == e) sc += 3500;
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

    bool crosses_ally_laser_seg(const Obs& o, i64 sx, i64 sy, i64 tx, i64 ty) const {
        for (int a = 1; a <= 2; ++a) {
            const UnitObs& au = o.units[a];
            if (au.alive && au.laser_t > 1) {
                const Game::LaserBeam beam(au.x, au.y, body_radius(bt.los[a].body), au.dir);
                if (beam.crosses(sx, sy, tx, ty, bt.cfg.rad_energy)) return true;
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
        const i64 radii[6] = {15200, 12400, 9000, 5200, 19400, 22600};
        const int n_angs[6] = {16, 16, 12, 8, 16, 12};
        i64 best_sc = std::numeric_limits<i64>::min();
        out_x = zx + pref_x_bias;
        out_y = zy + pref_y_bias;
        if (!is_point_legal(bt.cfg, out_x, out_y, my_rad, false)) {
            out_x = zx; out_y = zy - 8500;
            clamp_point(bt.cfg, out_x, out_y, my_rad, false);
        }

        for (int ri = 0; ri < 6; ++ri) {
            const int n_ang = n_angs[ri];
            const i64 R = radii[ri];
            for (int k = 0; k < n_ang; ++k) {
                const i64 ang = (k * MDEG_FULL) / n_ang;
                const i64 cx = zx + tdiv(R * cos_mdeg(ang), TRIG_SCALE);
                const i64 cy = zy + tdiv(R * sin_mdeg(ang), TRIG_SCALE);
                if (!is_point_legal(bt.cfg, cx, cy, my_rad, false)) continue;
                if (ri < 4 && !in_zone_pt(bt.cfg, cx, cy, my_rad, 800)) continue;

                i64 sc = (ri >= 4) ? -8500 : 0;
                int visible_threats = 0;
                for (int e = 3; e < 6; ++e) {
                    const UnitObs& eu = o.units[e];
                    if (!eu.alive || !eu.visible) continue;
                    const i64 d = dist_i(cx, cy, eu.x, eu.y);
                    const bool is_blade = (bt.los[e].main_w == WEP_BLADE);
                    if (is_blade && my_lo.main_w != WEP_BLADE) {
                        const i64 extra_mob = (eu.haste_t > 0 || eu.empower_blade_t > 0 || (bt.los[e].move_s == MOVE_DASH && dist2(cx, cy, eu.x, eu.y) < 16000LL * 16000LL)) ? 1800 : 0;
                        const i64 safe_d = 6000 + body_radius(bt.los[e].body) + my_rad + 1800 + extra_mob;
                        if (d < safe_d) sc -= (safe_d - d) * 8;
                        else sc += imin(7000LL, (d - safe_d));
                    } else if (my_lo.main_w == WEP_ENERGY) {
                        if (d > 21000) sc -= tdiv((d - 21000) * 3, 4);
                        if (d < 7000) sc -= (7000 - d);
                    }
                    if (!NavGrid::segment_hits_wall(bt.cfg, cx, cy, eu.x, eu.y, 350)) {
                        ++visible_threats;
                        if (bt.los[e].main_w == WEP_SNIPER && d <= 75000) sc -= (s.hp < 9500 ? 4500 : 2500);
                    }
                }
                if (visible_threats >= 2 && s.hp < 10500) sc -= visible_threats * 1800;
                for (int a = 1; a <= 2; ++a) {
                    if (!o.units[a].alive) continue;
                    const i64 da = dist_i(cx, cy, o.units[a].x, o.units[a].y);
                    if (da > 32000) sc -= (da - 32000) * 2;
                    if (da < 4500) sc -= (4500 - da) * 2;
                    if (o.units[a].laser_t > 2) {
                        const Game::LaserBeam beam(o.units[a].x, o.units[a].y, body_radius(bt.los[a].body), o.units[a].dir);
                        if (beam.contains(cx, cy, my_rad)) sc += 6000;
                        else if (my_lo.main_w == WEP_ENERGY && focus_e >= 0 && o.units[focus_e].alive && o.units[focus_e].visible) {
                            if (beam.crosses(cx, cy, o.units[focus_e].x, o.units[focus_e].y, bt.cfg.rad_energy)) sc += 5000;
                        }
                    }
                }
                sc -= iabs(cy - (zy + pref_y_bias)) / 2;
                sc -= iabs(cx - (zx + pref_x_bias)) / 4;
                sc -= dist_i(s.x, s.y, cx, cy) / 8;
                if (focus_e >= 0 && o.units[focus_e].alive && o.units[focus_e].visible) {
                    if (!NavGrid::segment_hits_wall(bt.cfg, cx, cy, o.units[focus_e].x, o.units[focus_e].y, 400)) {
                        sc += 4200;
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
                    const bool is_bolt = (pr.kind == 0 || pr.kind == PROJ_OVERLOADED_ENERGY);
                    const i64 base = is_bolt ? bolt_pen : 45000;
                    cost += base + (reach - d) * (is_bolt ? 4 : 15);
                } else {
                    const i64 near_r = reach + 1100;
                    const bool is_bolt = (pr.kind == 0 || pr.kind == PROJ_OVERLOADED_ENERGY);
                    if (d2 <= near_r * near_r) cost += (is_bolt ? bolt_pen / 3 : 10000);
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
                } else if (eu.windup_t > 0 && (eu.windup_kind == 3 || eu.windup_kind == 4 || eu.windup_kind == WINDUP_DOUBLE_SNIPER)) {
                    const i64 ang = eu.windup_arg0;
                    const i64 ex = eu.x + tdiv(78000 * cos_mdeg(ang), TRIG_SCALE);
                    const i64 ey = eu.y + tdiv(78000 * sin_mdeg(ang), TRIG_SCALE);
                    const i64 reach = my_rad + 400 + 1100;
                    const i64 d2 = seg_pt_dist2(eu.x, eu.y, ex, ey, px, py);
                    if (d2 <= reach * reach && !NavGrid::segment_hits_wall(bt.cfg, eu.x, eu.y, px, py, 300)) {
                        cost += (eu.windup_kind == WINDUP_DOUBLE_SNIPER ? 32000 : 24000) + (reach - isqrt(d2)) * 18;
                    }
                }
            }
        }

        for (int e = 3; e < 6; ++e) {
            const UnitObs& eu = o.units[e];
            if (!eu.alive || !eu.visible) continue;
            const bool is_main_blade = (bt.los[e].main_w == WEP_BLADE);
            if (!is_main_blade && bt.los[e].sub_w != WEP_BLADE) continue;
            const i64 e_rad = body_radius(bt.los[e].body);
            const i64 extra_mob = is_main_blade ? ((eu.haste_t > 0 || eu.empower_blade_t > 0 || bt.los[e].move_s == MOVE_DASH) ? 1600 : 0) : -800;
            const i64 blade_reach = 6000 + e_rad + my_rad + (is_main_blade ? 1400 : 200) + extra_mob;
            const i64 d = dist_i(px, py, eu.x, eu.y);
            if (d < blade_reach) {
                const bool i_want_melee = (my_lo.main_w == WEP_BLADE && s.hp > 2500);
                if (!i_want_melee) {
                    cost += (blade_reach - d) * (is_main_blade ? (is_tank ? 24 : 30) : 6);
                    if (is_main_blade && (eu.empower_blade_t > 0 || eu.windup_t > 0)) cost += 14000;
                }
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

    void pick_retreat_anchor(const Obs& o, const SelfState& s, const Loadout& my_lo, i64 my_rad, i64& out_tx, i64& out_ty) const {
        int healer_slot = -1;
        i64 best_hd = 999999;
        for (int a = 1; a <= 2; ++a) {
            if (o.units[a].alive && (bt.los[a].main_w == WEP_STAFF || bt.los[a].sub_w == WEP_STAFF)) {
                i64 d = dist_i(s.x, s.y, o.units[a].x, o.units[a].y);
                if (d < best_hd) { best_hd = d; healer_slot = a; }
            }
        }
        if (healer_slot >= 0) {
            out_tx = o.units[healer_slot].x;
            out_ty = iclamp(o.units[healer_slot].y - 7500, -bt.cfg.hex_h + my_rad + 2000, bt.cfg.zone_y + 18000);
            clamp_point(bt.cfg, out_tx, out_ty, my_rad, false);
            return;
        }
        const i64 zx = bt.cfg.zone_x, zy = bt.cfg.zone_y;
        const std::array<std::pair<i64, i64>, 4> cands{{
            {zx, zy - 30000},
            {0, -bt.cfg.hex_h + bt.cfg.spawn_r + 12000},
            {zx - 15000, zy - 26000},
            {zx + 15000, zy - 26000},
        }};
        i64 best_sc = -1000000000LL;
        out_tx = 0; out_ty = -bt.cfg.hex_h + bt.cfg.spawn_r + 8000;
        for (auto [cx, cy] : cands) {
            clamp_point(bt.cfg, cx, cy, my_rad, false);
            if (!is_point_legal(bt.cfg, cx, cy, my_rad, false)) continue;
            i64 nav_d = 0;
            bt.fnav.find_next_dir(bt.cfg, my_lo.body, s.x, s.y, cx, cy, &nav_d);
            i64 min_ed = 80000;
            for (int e = 3; e < 6; ++e) {
                if (o.units[e].alive && o.units[e].visible) min_ed = imin(min_ed, dist_i(cx, cy, o.units[e].x, o.units[e].y));
            }
            i64 sc = min_ed - nav_d / 2;
            if (sc > best_sc) { best_sc = sc; out_tx = cx; out_ty = cy; }
        }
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

        bool opp_has_sniper = false;
        for (int e = 3; e < 6; ++e) {
            if (o.units[e].alive && bt.los[e].main_w == WEP_SNIPER) opp_has_sniper = true;
        }
        const bool endgame_zone_hold = (o.left <= 180 && iabs(o.my_score - o.opp_score) <= 25);
        const i64 large_low = opp_has_sniper ? 4400 : 3800;
        const bool low_hp = !endgame_zone_hold && can_escape_clean &&
                            (s.hp + s.shield < (my_lo.body == BODY_SMALL ? 2000 : (my_lo.body == BODY_MEDIUM ? 2800 : large_low))) &&
                            s.bless_t <= 6 && s.invuln_t == 0;
        const bool high_bounty_danger = !endgame_zone_hold && can_escape_clean && (o.units[0].bounty >= 9 && s.hp < s.max_hp * 36 / 100 && s.bless_t <= 6);

        out_intent = 0;

        // 1. Tank Death Mark Interception (protect p7 and p2!)
        if (my_lo.body == BODY_LARGE && s.hp + s.shield > 5000) {
            for (const ProjObs& pr : o.projs) {
                if (pr.team == 1 && pr.kind == 3 && (pr.target_slot == 1 || pr.target_slot == 2)) {
                    const UnitObs& ally = o.units[pr.target_slot];
                    if (ally.alive && ally.hp + ally.shield <= 14500) {
                        out_tx = (pr.x * 2 + ally.x) / 3;
                        out_ty = (pr.y * 2 + ally.y) / 3;
                        clamp_point(bt.cfg, out_tx, out_ty, my_rad, false);
                        return;
                    }
                }
            }
        }

        // 2. Item Rotation (respecting p7/p2 high-2-bit claims: 1=HP, 2=SP)
        auto ally_claiming = [&](int item_code) {
            for (int a = 1; a <= 2; ++a) {
                if (!o.units[a].alive) continue;
                if (((o.units[a].msg >> 6) & 3) == item_code) return true;
            }
            return false;
        };

        i64 nav_sp = 0, nav_hp = 0;
        bt.fnav.find_next_dir(bt.cfg, my_lo.body, s.x, s.y, bt.cfg.sp_item_x, 0, &nav_sp);
        bt.fnav.find_next_dir(bt.cfg, my_lo.body, s.x, s.y, bt.cfg.hp_item_x, 0, &nav_hp);
        const i64 sp_eta = nav_sp / imax(1LL, spd);
        const i64 hp_eta = nav_hp / imax(1LL, spd);
        i64 min_e_hp_d = 200000, min_e_sp_d = 200000;
        for (int e = 3; e < 6; ++e) {
            if (!o.units[e].alive || !o.units[e].visible) continue;
            min_e_hp_d = imin(min_e_hp_d, dist_i(o.units[e].x, o.units[e].y, bt.cfg.hp_item_x, 0));
            min_e_sp_d = imin(min_e_sp_d, dist_i(o.units[e].x, o.units[e].y, bt.cfg.sp_item_x, 0));
        }
        const i64 zone_d = dist_i(s.x, s.y, bt.cfg.zone_x, bt.cfg.zone_y);

        bool ally_crit_in_zone = false;
        for (int a = 1; a <= 2; ++a) {
            if (o.units[a].alive && o.units[a].hp <= o.units[a].max_hp * 30 / 100 &&
                dist2(o.units[a].x, o.units[a].y, bt.cfg.zone_x, bt.cfg.zone_y) <= 24000LL * 24000LL) {
                ally_crit_in_zone = true;
            }
        }
        const bool sp_safe = (s.hp >= s.max_hp * 40 / 100 || s.invuln_t > 0);
        const bool sp_worth = (nav_sp <= 28000) ||
                              (s.spawn_haste_t > 12 && nav_sp <= zone_d + 12000 && min_e_sp_d + 7000 > nav_sp && !ally_crit_in_zone) ||
                              (nav_sp <= 38000 && min_e_sp_d > nav_sp + 10000 && !ally_crit_in_zone);
        if ((o.sp_item_on || o.sp_item_timer <= imin(36LL, sp_eta + 4)) &&
            !ally_claiming(2) && sp_worth && s.sp < 8000 && sp_safe && !endgame_zone_hold) {
            out_tx = bt.cfg.sp_item_x; out_ty = 0; out_intent = 2; return;
        }
        const bool hp_worth = (low_hp && nav_hp <= 56000) ||
                              (s.hp < s.max_hp * 60 / 100 && nav_hp <= 46000 && (min_e_hp_d + 8000 > nav_hp || (my_lo.move_s == MOVE_DASH && s.cd_move <= 10)));
        if ((o.hp_item_on || o.hp_item_timer <= imin(32LL, hp_eta + 4)) &&
            (!ally_claiming(1) || low_hp) && hp_worth && !endgame_zone_hold) {
            out_tx = bt.cfg.hp_item_x; out_ty = 0; out_intent = 1; return;
        }

        // 3. Low HP Retreat
        if (low_hp || high_bounty_danger) {
            out_intent = 3;
            if (o.hp_item_on && (!ally_claiming(1) || s.hp < 3800) && nav_hp < 54000) { out_tx = bt.cfg.hp_item_x; out_ty = 0; return; }
            pick_retreat_anchor(o, s, my_lo, my_rad, out_tx, out_ty);
            return;
        }

        const i64 zx = bt.cfg.zone_x, zy = bt.cfg.zone_y;

        // 4. Blade Frontline Bruiser (Never chase kites far outside zone!)
        if (my_lo.main_w == WEP_BLADE) {
            if (focus_e >= 0) {
                const UnitObs& fe = o.units[focus_e];
                if (dist2(fe.x, fe.y, zx, zy) <= 22000LL * 22000LL && (s.hp + s.shield >= 5000 || s.bless_t > 5 || s.shield > 1000)) {
                    bt.predict_enemy_pos(focus_e, 4, out_tx, out_ty, o, 60, 3000);
                    clamp_point(bt.cfg, out_tx, out_ty, my_rad, false);
                    return;
                }
            }
            for (int e = 3; e < 6; ++e) {
                if (o.units[e].alive && o.units[e].visible && dist2(o.units[e].x, o.units[e].y, zx, zy) <= 20000LL * 20000LL) {
                    out_tx = o.units[e].x; out_ty = o.units[e].y;
                    clamp_point(bt.cfg, out_tx, out_ty, my_rad, false);
                    return;
                }
            }
            pick_safe_zone_spot(o, s, my_lo, focus_e, -4200, 0, out_tx, out_ty);
            return;
        }

        // 5. Zone Anchor positioning
        const i64 y_bias = (s.hp < 8000) ? -7000 : -4200;
        pick_safe_zone_spot(o, s, my_lo, focus_e, y_bias, 0, out_tx, out_ty);
    }

    Action pick_best_move(const Obs& o, const SelfState& s, const Loadout& my_lo, i64 tx, i64 ty, int focus_e) const {
        const i64 my_rad = body_radius(my_lo.body);
        const i64 base_nav = bt.fnav.find_next_dir(bt.cfg, my_lo.body, s.x, s.y, tx, ty);
        const i64 haste = (s.spawn_haste_t > 0 ? 50 : 0) + (s.haste_t > 0 ? 50 : 0) +
                          (s.phantom_t > 0 ? 50 : 0) + (s.empower_blade_t > 0 ? 25 : 0);
        const i64 slow = (s.slow_t > 0 ? s.slow_pct : 0);
        const i64 pct = iclamp(100 + haste - slow, 20, 240);
        const i64 div = (s.deflect_t > 0 ? 2 : 1);
        const i64 spd = tdiv(body_base_speed(my_lo.body) * pct, 100 * div);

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
        i64 to_threat = (threat_e >= 0) ? atan2_mdeg(o.units[threat_e].y - s.y, o.units[threat_e].x - s.x) : s.dir;
        for (const ProjObs& pr : o.projs) {
            if (pr.team == 1 && pr.kind == 3 && pr.target_slot == 0 && dist2(s.x, s.y, pr.x, pr.y) < 16000LL * 16000LL) {
                to_threat = atan2_mdeg(pr.y - s.y, pr.x - s.x);
                break;
            }
        }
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
            i64 cx = s.x, cy = s.y;
            sim_move_terrain_pt(bt.cfg, cx, cy, step_x, step_y, my_rad, false);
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
            const i64 ang_err = iabs(angle_diff_mdeg(ang, to_threat));
            if (check_backstab && ang_err > 110000) {
                sc -= (s.hp < s.max_hp * 50 / 100 ? 13500 : 9500);
                if (ang_err > 135000) sc -= 6000;
            } else if (!is_item_run && s.shield == 0 && ang_err > 125000) {
                sc -= 3500;
            }
            if (in_zone_pt(bt.cfg, cx, cy, my_rad)) sc += (want_zone ? 31000 : 3000);
            for (int a = 1; a <= 2; ++a) {
                if (o.units[a].alive && o.units[a].laser_t > 2) {
                    const Game::LaserBeam beam(o.units[a].x, o.units[a].y, body_radius(bt.los[a].body), o.units[a].dir);
                    if (beam.contains(cx, cy, my_rad)) sc += 3800;
                }
            }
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

    int pick_death_ult_target(const Obs& o, const SelfState& s, i64& out_sc) const {
        int ally_ult_tg = -1;
        for (int a = 1; a <= 2; ++a) {
            if (!o.units[a].alive) continue;
            if (o.units[a].windup_t > 0 && o.units[a].windup_kind == 7) {
                ally_ult_tg = int(o.units[a].windup_arg0);
            } else {
                int mid3 = int((o.units[a].msg >> 3) & 7);
                if (mid3 >= 4 && mid3 <= 6 && o.units[a].sp >= 9500) {
                    ally_ult_tg = mid3 - 1;
                }
            }
        }
        int best_e = -1;
        out_sc = 0;
        for (int e = 3; e < 6; ++e) {
            const UnitObs& eu = o.units[e];
            if (!eu.alive || !eu.visible || eu.ult_target_cd[ULT_DEATH] > 0) continue;
            if (dist2(s.x, s.y, eu.x, eu.y) > 80000LL * 80000LL) continue;
            if (eu.invuln_t > 20 || eu.bless_t > 20) continue;
            i64 ehp = eu.hp + eu.shield;
            if (ehp <= 1200 && dist_i(s.x, s.y, eu.x, eu.y) <= 20000) continue;
            i64 sc = (ehp <= 13000) ? 40000 : (15000 - (ehp - 13000));
            sc += eu.bounty * 2200;
            if (e == ally_ult_tg) sc -= 22000;
            if (bt.enemy_stealth_likely_ready(e, o.t)) sc -= 18000;
            else if (bt.los[e].move_s == MOVE_STEALTH) sc -= 4000;
            if (sc > out_sc) { out_sc = sc; best_e = e; }
        }
        return best_e;
    }

    Action decide(const Obs& o) {
        bt.update_velocities(o);
        const Loadout& my_lo = bt.los[0];

        if (!o.units[0].alive) {
            if (o.units[0].respawn_t <= 3 && o.units[0].respawn_t > 0) {
                return {ACT_MOVE, 90000, 1000, 0, 0, true};
            }
            return {ACT_NONE, 0, 0, 0, 0, true};
        }

        const SelfState s = bt.predict_self_at_exec(o);
        const i64 my_rad = body_radius(my_lo.body);

        const int focus_e = pick_focus_enemy(o, s);
        i64 tx = bt.cfg.zone_x, ty = bt.cfg.zone_y;
        int intent = 0;
        choose_macro_goal(o, s, my_lo, focus_e, tx, ty, intent);

        i64 ult_sc = 0;
        int ult_tg = (my_lo.ult_s == ULT_DEATH) ? pick_death_ult_target(o, s, ult_sc) : -1;

        i64 low3 = (focus_e >= 3 && focus_e <= 5) ? (focus_e + 1) : 0;
        i64 mid3 = (ult_tg >= 3 && ult_tg <= 5 && s.sp >= 9000) ? (ult_tg + 1) : 0;
        i64 hi2 = (intent == 1) ? 1 : ((intent == 2) ? 2 : 0);
        i64 msg = low3 | (mid3 << 3) | (hi2 << 6);

        auto ret = [&](Action a) { a.msg = msg; a.ok = true; return a; };

        if (s.dash_t > 0 || s.stun_t > 0) return ret({ACT_NONE, 0, 0, 0, msg, true});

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
        if (s.windup_t > 0 && s.windup_kind == 6) {
            i64 best_ang = s.windup_arg0, best_sc = -1;
            bool any_reachable = false;
            const i64 max_sweep = LASER_STEER_MDEG * (s.windup_t + 58);
            for (int e = 3; e < 6; ++e) {
                const UnitObs& eu = o.units[e];
                if (!eu.alive || !eu.visible || eu.invuln_t > s.windup_t + 20) continue;
                i64 ex = eu.x, ey = eu.y;
                bt.predict_enemy_pos(e, 4, ex, ey, o, 40, 2000);
                i64 ang = atan2_mdeg(ey - s.y, ex - s.x);
                i64 diff = iabs(angle_diff_mdeg(s.windup_arg0, ang));
                if (diff <= max_sweep + 8000 && dist_i(s.x, s.y, ex, ey) <= 135000) any_reachable = true;
                i64 sc = 100000 - diff - (eu.hp + eu.shield) / 2;
                if (sc > best_sc) { best_sc = sc; best_ang = ang; }
            }
            if (!any_reachable && s.windup_t <= 6) return ret({ACT_CANCEL_LASER, 0, 0, 0, msg, true});
            return ret({ACT_ULT, best_ang, 0, 0, msg, true});
        }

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
                if (best_e >= 0) {
                    i64 perm = (best_d > 1600) ? 1000 : 0;
                    return ret({(s.windup_kind == 1) ? ACT_PRIMARY : ACT_SECONDARY, best_ang, perm, 0, msg, true});
                }
            }
            return ret({ACT_NONE, 0, 0, 0, msg, true});
        }

        if (s.recovery_t > 0) return ret({ACT_NONE, 0, 0, 0, msg, true});

        const bool item_sprint = (intent == 1 && (o.hp_item_on || o.hp_item_timer <= 20) && dist_i(s.x, s.y, bt.cfg.hp_item_x, 0) <= 18000) ||
                                 (intent == 2 && (o.sp_item_on || o.sp_item_timer <= 25) && dist_i(s.x, s.y, bt.cfg.sp_item_x, 0) <= 22000);

        if (s.spawn_haste_t > 8 && !in_zone_pt(bt.cfg, s.x, s.y, my_rad, -5000)) {
            bool near_enemy = false;
            for (int e = 3; e < 6; ++e) {
                if (o.units[e].alive && o.units[e].visible && dist2(s.x, s.y, o.units[e].x, o.units[e].y) <= 24000LL * 24000LL) near_enemy = true;
            }
            bool crit_ally = false;
            for (int a = 1; a <= 2; ++a) {
                if (o.units[a].alive && o.units[a].hp <= o.units[a].max_hp * 38 / 100 && dist2(s.x, s.y, o.units[a].x, o.units[a].y) <= 40000LL * 40000LL) crit_ally = true;
            }
            if (!near_enemy && !crit_ally && hazard_cost(o, s.x, s.y, my_rad, my_lo, s, 4) < 30000) {
                return ret(pick_best_move(o, s, my_lo, tx, ty, focus_e));
            }
        }

        // 1. Deflect (v3.4)
        if (my_lo.def_s == DEF_DEFLECT && s.cd_def == 0 && s.deflect_t == 0) {
            i64 threat_dir = -1; int threat_prio = 0;
            for (int e = 3; e < 6; ++e) {
                const UnitObs& eu = o.units[e];
                if (!eu.alive || !eu.visible) continue;
                const i64 d = dist_i(s.x, s.y, eu.x, eu.y);
                const i64 ang_to_e = atan2_mdeg(eu.y - s.y, eu.x - s.x);
                if (eu.windup_t > 0 && (eu.windup_kind == 3 || eu.windup_kind == 4 || eu.windup_kind == WINDUP_DOUBLE_SNIPER) && eu.windup_t <= 10) {
                    const i64 aim_to_me = atan2_mdeg(s.y - eu.y, s.x - eu.x);
                    if (iabs(angle_diff_mdeg(eu.windup_arg0, aim_to_me)) <= 20000 &&
                        bullet_path_clear(bt.cfg, eu.x, eu.y, s.x, s.y, 400)) {
                        threat_dir = ang_to_e; threat_prio = (eu.windup_kind == WINDUP_DOUBLE_SNIPER ? 89 : 100);
                    }
                } else if ((eu.laser_t > 0 || (eu.windup_t > 0 && eu.windup_kind == 6 && eu.windup_t <= 6)) && threat_prio < 90) {
                    const Game::LaserBeam beam(eu.x, eu.y, body_radius(bt.los[e].body), eu.laser_t > 0 ? eu.dir : eu.windup_arg0);
                    if (beam.contains(s.x, s.y, my_rad + 600)) { threat_dir = ang_to_e; threat_prio = 90; }
                } else if (eu.windup_t > 0 && (eu.windup_kind == 1 || eu.windup_kind == 2) &&
                           d <= 6000 + my_rad + body_radius(bt.los[e].body) + 1200 && threat_prio < 92) {
                    threat_dir = ang_to_e; threat_prio = 92;
                } else if ((eu.empower_blade_t > 0 || eu.cd_main <= 2) && bt.los[e].main_w == WEP_BLADE &&
                           d <= 6000 + my_rad + body_radius(bt.los[e].body) + 1400 && threat_prio < 88) {
                    threat_dir = ang_to_e; threat_prio = 88;
                } else if (eu.windup_t > 0 && eu.windup_kind == 5 && eu.windup_t <= 4 &&
                           dist2(s.x, s.y, eu.windup_arg0, eu.windup_arg1) <= (3200 + my_rad + 600) * (3200 + my_rad + 600) && threat_prio < 85) {
                    threat_dir = ang_to_e; threat_prio = 85;
                }
            }
            if (threat_prio == 0) {
                for (const ProjObs& pr : o.projs) {
                    if (pr.team == 1 && (pr.kind == 1 || pr.kind == 2)) {
                        const i64 d = dist_i(s.x, s.y, pr.x, pr.y);
                        if (d >= 8000 && d <= 40000) {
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
                    if (pr.team == 1 && (pr.kind == 0 || pr.kind == PROJ_OVERLOADED_ENERGY) && dist2(s.x, s.y, pr.x, pr.y) < 16000LL * 16000LL) {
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

        // 2. Growth
        if (my_lo.def_s == DEF_GROWTH && s.cd_def == 0 && s.hp <= s.max_hp - 2200) {
            return ret({ACT_DEF_SKILL, 0, 0, 0, msg, true});
        }

        // 3. Ults
        if (s.sp >= bt.cfg.sp_max && !item_sprint) {
            if (my_lo.ult_s == ULT_DEATH) {
                if (ult_tg >= 0 && ult_sc >= 10000) return ret({ACT_ULT, ult_tg, 0, 0, msg, true});
            } else if (my_lo.ult_s == ULT_LASER && s.hp >= s.max_hp * 42 / 100) {
                bool blade_too_close = false;
                for (int e = 3; e < 6; ++e) {
                    if (o.units[e].alive && o.units[e].visible && bt.los[e].main_w == WEP_BLADE &&
                        o.units[e].stun_t <= 6 && dist2(s.x, s.y, o.units[e].x, o.units[e].y) <= 13000LL * 13000LL) {
                        blade_too_close = true;
                    }
                }
                if (!blade_too_close) {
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
                }
            }
        }

        // 4. Sub-Staff Urgent & Maintenance Heal (protect main weapon GCD!)
        auto try_staff_heal = [&](bool is_main, Action& out_act) -> bool {
            if ((is_main ? s.cd_main : s.cd_sub) > 0 || s.cd_gcd > 0) return false;
            int best_a = -1; i64 best_sc = 0;
            bool crit_target = false;
            for (int a = 0; a < 3; ++a) {
                const UnitObs& au = o.units[a];
                if (!au.alive) continue;
                const i64 ax = (a == 0) ? s.x : au.x;
                const i64 ay = (a == 0) ? s.y : au.y;
                const i64 ahp = (a == 0) ? s.hp : au.hp;
                if (a != 0 && dist2(s.x, s.y, ax, ay) > 40000LL * 40000LL) continue;
                if (a == 0 && !is_main && o.units[0].growth_t > 10 && ahp > au.max_hp * 45 / 100) continue;
                const i64 miss = au.max_hp - ahp;
                if (miss < (is_main ? 500 : 2000)) continue;
                if (ahp <= au.max_hp * 42 / 100) crit_target = true;
                const i64 heal_val = imin(miss, staff_base_heal(au.max_hp));
                i64 sc = heal_val;
                if (ahp < au.max_hp * 62 / 100) sc += 3500;
                if (ahp < au.max_hp * 35 / 100) sc += 7500;
                if (au.grievous_t > 0) sc = tdiv(sc * 3, 5);
                if (sc > best_sc) { best_sc = sc; best_a = a; }
            }
            if (!is_main && s.cd_main <= 5 && !crit_target) return false;
            if (best_a >= 0 && best_sc >= 1000) {
                out_act = {is_main ? ACT_PRIMARY : ACT_SECONDARY, best_a, 0, 0, msg, true};
                return true;
            }
            return false;
        };

        if (my_lo.sub_w == WEP_STAFF && !item_sprint) {
            bool urgent_ally = false;
            for (int a = 1; a <= 2; ++a) {
                if (o.units[a].alive && o.units[a].hp <= o.units[a].max_hp * 42 / 100 &&
                    dist2(s.x, s.y, o.units[a].x, o.units[a].y) <= 40000LL * 40000LL) urgent_ally = true;
            }
            if (s.overload_t == 0 || s.hp < s.max_hp * 42 / 100 || urgent_ally) {
                bool need_sub_heal = (s.hp <= s.max_hp * 58 / 100 && (s.cd_main > 5 || s.hp < s.max_hp * 45 / 100));
                for (int a = 1; a <= 2; ++a) {
                    if (o.units[a].alive && o.units[a].hp <= o.units[a].max_hp * 62 / 100) need_sub_heal = true;
                }
                if (need_sub_heal) {
                    Action h_act;
                    if (try_staff_heal(false, h_act)) return ret(h_act);
                }
            }
        }

        // 5. Weapons (Blade + Energy)
        if (my_lo.main_w == WEP_BLADE && s.cd_main == 0 && s.cd_gcd == 0) {
            int best_e = -1; i64 best_sc = -1; i64 best_ang = s.dir;
            i64 min_ed = 999999;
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
                min_ed = imin(min_ed, cur_d);
                if (d <= 6000 + e_rad - 150 || cur_d <= 6000 + my_rad + e_rad - 250) {
                    i64 sc = 10000 - (eu.hp + eu.shield) / 2;
                    if (e == focus_e) sc += 5000;
                    if (sc > best_sc) { best_sc = sc; best_e = e; best_ang = ang; }
                }
            }
            if (best_e >= 0) {
                if (s.cd_skill == 0 && s.empower_blade_t == 0) return ret({ACT_SKILL, 0, 0, 0, msg, true});
                return ret({ACT_PRIMARY, best_ang, 1000, 0, msg, true});
            }
            if (s.cd_skill == 0 && s.empower_blade_t == 0 && min_ed <= 17500 && !item_sprint) {
                return ret({ACT_SKILL, 0, 0, 0, msg, true});
            }
        }

        if (my_lo.main_w == WEP_ENERGY && s.cd_main == 0 && s.cd_gcd == 0 && !item_sprint) {
            const bool inside_zone = in_zone_pt(bt.cfg, s.x, s.y, my_rad, -2000);
            const i64 max_e_rng = 50000;
            int best_e = -1; i64 best_aim = s.dir; i64 best_sc = -1000000; i64 best_hd = 999999;
            for (int e = 3; e < 6; ++e) {
                const UnitObs& eu = o.units[e];
                if (!eu.alive || !eu.visible || eu.invuln_t > 6) continue;
                i64 aim = 0, hd = 0;
                if (bt.solve_proj_aim(e, 3, 2000, max_e_rng, bt.cfg.rad_energy, s.x, s.y, my_rad, o, aim, hd, true)) {
                    const bool enemy_locked = (eu.stun_t > 2 || eu.windup_t > 2 || eu.laser_t > 0 || eu.hp + eu.shield <= 2800);
                    if (!inside_zone && intent != 3 && hd > 34000 && !enemy_locked) continue;
                    const i64 arrive_t = 3 + imax(0LL, (hd - my_rad - body_radius(bt.los[e].body)) / 2000);
                    if (eu.deflect_t > arrive_t && iabs(angle_diff_mdeg(eu.deflect_dir, norm_mdeg(aim + 180000))) <= 75000) {
                        continue;
                    }
                    i64 sc = 52000 - hd - (eu.hp + eu.shield) / 2;
                    if (e == focus_e) sc += 4000;
                    if (eu.slow_t == 0) sc += 3000;
                    if (eu.shield <= 0 && iabs(angle_diff_mdeg(eu.dir, aim)) <= 55000) sc += 4500;
                    if (crosses_ally_laser_seg(o, s.x, s.y, eu.x, eu.y)) sc += 7000;
                    if (sc > best_sc) { best_sc = sc; best_e = e; best_aim = aim; best_hd = hd; }
                }
            }
            if (best_e >= 0) {
                if (s.cd_skill == 0 && s.overload_t == 0 && best_hd <= 35000) {
                    return ret({ACT_SKILL, 0, 0, 0, msg, true});
                }
                return ret({ACT_PRIMARY, best_aim, 0, 0, msg, true});
            }
        }

        if (my_lo.sub_w == WEP_STAFF && !item_sprint && s.overload_t == 0) {
            if (s.cd_main >= 6 || s.hp < s.max_hp * 50 / 100) {
                Action h_act;
                if (try_staff_heal(false, h_act)) return ret(h_act);
            }
        }

        // 6. Dash (Dynamic water crossing + Blade gap-close + hazard escape + rotation)
        if (s.cd_move == 0 && my_lo.move_s == MOVE_DASH) {
            i64 cur_nav_d = 0;
            const i64 nav_d = bt.fnav.find_next_dir(bt.cfg, my_lo.body, s.x, s.y, tx, ty, &cur_nav_d);
            const i64 straight_d = dist_i(s.x, s.y, tx, ty);
            bool should_dash = false;
            i64 dash_dir = nav_d;

            auto path_blocked_by_unit = [&](i64 dx_end, i64 dy_end) {
                for (int p = 1; p < 6; ++p) {
                    if (!o.units[p].alive || (p >= 3 && !o.units[p].visible)) continue;
                    i64 rsum = my_rad + body_radius(bt.los[p].body) + 100;
                    if (seg_pt_dist2(s.x, s.y, dx_end, dy_end, o.units[p].x, o.units[p].y) < rsum * rsum) return true;
                }
                return false;
            };

            const bool water_between = !NavGrid::segment_hits_wall(bt.cfg, s.x, s.y, tx, ty, my_rad) &&
                                       NavGrid::segment_hits_obstacle(bt.cfg, s.x, s.y, tx, ty, my_rad, true);
            if (water_between || cur_nav_d > straight_d + 6000) {
                const i64 aim_goal = atan2_mdeg(ty - s.y, tx - s.x);
                const i64 cand_dirs[9] = {
                    aim_goal, norm_mdeg(aim_goal + 20000), norm_mdeg(aim_goal - 20000),
                    norm_mdeg(aim_goal + 40000), norm_mdeg(aim_goal - 40000),
                    0, 90000, 180000, 270000
                };
                i64 best_gain = 4200;
                for (i64 cd : cand_dirs) {
                    i64 lx = 0, ly = 0;
                    if (!sim_dash_landing(bt.cfg, s.x, s.y, my_rad, cd, lx, ly)) continue;
                    if (dist2(s.x, s.y, lx, ly) < 3500LL * 3500LL) continue;
                    if (path_blocked_by_unit(lx, ly)) continue;
                    i64 post_nav_d = 0;
                    bt.fnav.find_next_dir(bt.cfg, my_lo.body, lx, ly, tx, ty, &post_nav_d);
                    i64 gain = cur_nav_d - post_nav_d;
                    if (gain > best_gain) { best_gain = gain; should_dash = true; dash_dir = cd; }
                }
            }
            if (!should_dash && my_lo.main_w == WEP_BLADE && s.cd_main <= 4 && s.hp + s.shield >= 6500 &&
                focus_e >= 0 && o.units[focus_e].alive && o.units[focus_e].visible) {
                const UnitObs& fe = o.units[focus_e];
                i64 fd = dist_i(s.x, s.y, fe.x, fe.y);
                int near_cnt = 0;
                for (int e = 3; e < 6; ++e) {
                    if (o.units[e].alive && o.units[e].visible && dist2(fe.x, fe.y, o.units[e].x, o.units[e].y) <= 18000LL * 18000LL) ++near_cnt;
                }
                const bool target_in_zone_or_low = (dist2(fe.x, fe.y, bt.cfg.zone_x, bt.cfg.zone_y) <= 22000LL * 22000LL) || (fe.hp + fe.shield <= 5000);
                if (target_in_zone_or_low && (near_cnt <= 2 || fe.hp + fe.shield <= 5000) &&
                    fd >= 8500 && fd <= 14000 && !NavGrid::segment_hits_obstacle(bt.cfg, s.x, s.y, fe.x, fe.y, my_rad, true)) {
                    i64 lx = 0, ly = 0;
                    i64 ad = atan2_mdeg(fe.y - s.y, fe.x - s.x);
                    if (sim_dash_landing(bt.cfg, s.x, s.y, my_rad, ad, lx, ly) &&
                        !path_blocked_by_unit(lx, ly) && dist_i(lx, ly, fe.x, fe.y) <= 6800) {
                        should_dash = true; dash_dir = ad;
                    }
                }
            }
            if (!should_dash && my_lo.main_w == WEP_ENERGY) {
                i64 min_blade_d = 999999; int blade_e = -1;
                for (int e = 3; e < 6; ++e) {
                    if (!o.units[e].alive || !o.units[e].visible || bt.los[e].main_w != WEP_BLADE) continue;
                    i64 bd = dist_i(s.x, s.y, o.units[e].x, o.units[e].y);
                    if (bd < min_blade_d) { min_blade_d = bd; blade_e = e; }
                }
                if (blade_e >= 0 && (min_blade_d <= 8600 || (o.units[blade_e].empower_blade_t > 0 && min_blade_d <= 9800))) {
                    Action mv = pick_best_move(o, s, my_lo, tx, ty, focus_e);
                    const i64 away_e = norm_mdeg(atan2_mdeg(s.y - o.units[blade_e].y, s.x - o.units[blade_e].x));
                    const i64 cand[3] = {mv.arg0, away_e, norm_mdeg(away_e + 45000)};
                    for (i64 cd : cand) {
                        i64 lx = 0, ly = 0;
                        if (sim_dash_landing(bt.cfg, s.x, s.y, my_rad, cd, lx, ly) &&
                            !path_blocked_by_unit(lx, ly) &&
                            dist_i(lx, ly, o.units[blade_e].x, o.units[blade_e].y) >= 10800 &&
                            hazard_cost(o, lx, ly, my_rad, my_lo, s, 4) < 18000) {
                            should_dash = true; dash_dir = cd; break;
                        }
                    }
                }
            }
            if (!should_dash && hazard_cost(o, s.x, s.y, my_rad, my_lo, s, 4) >= 40000) {
                Action mv = pick_best_move(o, s, my_lo, tx, ty, focus_e);
                i64 lx = 0, ly = 0;
                if (sim_dash_landing(bt.cfg, s.x, s.y, my_rad, mv.arg0, lx, ly) &&
                    !path_blocked_by_unit(lx, ly) &&
                    hazard_cost(o, lx, ly, my_rad, my_lo, s, 4) < 15000) {
                    should_dash = true; dash_dir = mv.arg0;
                }
            }
            if (!should_dash && cur_nav_d >= 12000 &&
                (intent == 1 || intent == 2 || intent == 3 || !in_zone_pt(bt.cfg, s.x, s.y, my_rad))) {
                i64 lx = 0, ly = 0;
                if (sim_dash_landing(bt.cfg, s.x, s.y, my_rad, nav_d, lx, ly) &&
                    dist2(s.x, s.y, lx, ly) >= 4200LL * 4200LL &&
                    !path_blocked_by_unit(lx, ly)) {
                    should_dash = true; dash_dir = nav_d;
                }
            }
            if (should_dash) return ret({ACT_MOVE_SKILL, norm_mdeg(dash_dir), 0, 0, msg, true});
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
    std::cout << 0 << std::endl;

    i64 team_msgs[3]{};
    std::cin >> team_msgs[0] >> team_msgs[1] >> team_msgs[2];
    (void)team_msgs;
    Loadout req_lo = choose_bp_swap(cfg, slot_in_team, round_idx, prev_my_score, prev_opp_score, init_los);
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
