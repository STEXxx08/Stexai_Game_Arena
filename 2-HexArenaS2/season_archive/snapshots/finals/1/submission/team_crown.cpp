// p1 Crown Lake V3b bot v2
#include "hexarena.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <queue>
#include <sstream>
#include <string>
#include <vector>

using namespace hexarena;

namespace {

static std::string next_line() {
    std::string ln;
    while (std::getline(std::cin, ln)) {
        if (!ln.empty() && ln.back() == '\r') ln.pop_back();
        if (!ln.empty()) return ln;
    }
    return {};
}

constexpr i64 INF64 = (1LL << 60);

inline i64 dist2_pt(i64 x0, i64 y0, i64 x1, i64 y1) {
    i64 dx = x1 - x0, dy = y1 - y0;
    return dx * dx + dy * dy;
}
inline i64 dist_pt(i64 x0, i64 y0, i64 x1, i64 y1) {
    return isqrt(dist2_pt(x0, y0, x1, y1));
}
inline i64 body_radius(int body) {
    return body == BODY_LARGE ? 1500 : (body == BODY_MEDIUM ? 1000 : 600);
}

// ============================================================================
// Crown Lake Navigation Grid
// ============================================================================
struct CrownNav {
    static constexpr int CELL = 2500;
    static constexpr int NX = 81;
    static constexpr int NY = 71;
    static constexpr i64 OX = -100000;
    static constexpr i64 OY = -87500;

    Config cfg;
    i64 rad = 600;
    bool blocked[NY][NX]{};
    uint8_t walk_mask[NY][NX]{};

    static constexpr int DX[8] = {1, -1, 0, 0, 1, 1, -1, -1};
    static constexpr int DY[8] = {0, 0, 1, -1, 1, -1, 1, -1};
    static constexpr int COST[8] = {10, 10, 10, 10, 14, 14, 14, 14};

    bool gate_blocks_move(i64 ax, i64 ay, i64 bx, i64 by, i64 r) const {
        if (ax == bx && ay == by) return false;
        for (const auto& g : cfg.crown_gates) {
            const i64 dx = ax - g.x, dy = ay - g.y;
            const i64 a = dx * dx + dy * dy;
            const i64 center2 = g.r * g.r;
            const i64 outer = g.r + r;
            if (a < center2) continue;
            if (a <= outer * outer) {
                if (dx * (bx - ax) + dy * (by - ay) < 0) return true;
            } else if (Game::seg_circle_dist2(ax, ay, bx, by, g.x, g.y) < outer * outer) {
                return true;
            }
        }
        return false;
    }

    bool gate_blocks_shot(i64 ax, i64 ay, i64 bx, i64 by, i64 r) const {
        if (ax == bx && ay == by) return false;
        for (const auto& g : cfg.crown_gates) {
            if (g.projectile_out) continue;
            const i64 dx = ax - g.x, dy = ay - g.y;
            const i64 ex = bx - g.x, ey = by - g.y;
            const i64 a = dx * dx + dy * dy, b = ex * ex + ey * ey;
            const i64 center2 = g.r * g.r;
            const i64 outer = g.r + r;
            if (a < center2) {
                const i64 inner = imax(1LL, g.r - r);
                if (b >= inner * inner && (b > a || a < inner * inner)) return true;
                continue;
            }
            if (a <= outer * outer) {
                if (dx * (bx - ax) + dy * (by - ay) < 0) return true;
            } else if (Game::seg_circle_dist2(ax, ay, bx, by, g.x, g.y) < outer * outer) {
                return true;
            }
        }
        return false;
    }

    bool in_any_gate(i64 x, i64 y, i64 r) const {
        for (const auto& g : cfg.crown_gates) {
            i64 reach = g.r + r;
            if (dist2_pt(x, y, g.x, g.y) < reach * reach) return true;
        }
        return false;
    }

    bool point_legal(i64 x, i64 y, i64 r, bool allow_water, bool allow_in_gate = false) const {
        if (!NavGrid::inside_hex(cfg, x, y, r)) return false;
        for (const auto& w : cfg.walls) {
            if (x >= w.x0 - (r - 1) && x <= w.x1 + (r - 1) && y >= w.y0 - (r - 1) && y <= w.y1 + (r - 1)) return false;
        }
        if (!allow_water && cfg.lake.wet(x, y, r)) return false;
        if (!allow_in_gate && in_any_gate(x, y, r)) return false;
        return true;
    }

    bool seg_walk_clear(i64 x0, i64 y0, i64 x1, i64 y1, i64 r) const {
        if (!point_legal(x1, y1, r, false, true)) return false;
        if (NavGrid::segment_hits_obstacle(cfg, x0, y0, x1, y1, r - 1, true)) return false;
        if (gate_blocks_move(x0, y0, x1, y1, r)) return false;
        return true;
    }

    bool seg_dash_clear(i64 x0, i64 y0, i64 x1, i64 y1, i64 r) const {
        if (!point_legal(x1, y1, r, false, false)) return false;
        if (NavGrid::segment_hits_wall(cfg, x0, y0, x1, y1, r - 1)) return false;
        if (gate_blocks_move(x0, y0, x1, y1, r)) return false;
        return true;
    }

    bool shot_clear(i64 x0, i64 y0, i64 x1, i64 y1, i64 r) const {
        if (NavGrid::segment_hits_wall(cfg, x0, y0, x1, y1, r)) return false;
        if (gate_blocks_shot(x0, y0, x1, y1, r)) return false;
        return true;
    }

    void build(const Config& c, i64 unit_rad) {
        cfg = c;
        rad = unit_rad;
        for (int iy = 0; iy < NY; ++iy) {
            for (int ix = 0; ix < NX; ++ix) {
                i64 cx = OX + ix * CELL, cy = OY + iy * CELL;
                blocked[iy][ix] = !point_legal(cx, cy, rad + 100, false, false);
                walk_mask[iy][ix] = 0;
            }
        }
        for (int iy = 0; iy < NY; ++iy) {
            for (int ix = 0; ix < NX; ++ix) {
                if (blocked[iy][ix]) continue;
                i64 x0 = OX + ix * CELL, y0 = OY + iy * CELL;
                uint8_t m = 0;
                for (int k = 0; k < 8; ++k) {
                    int nx = ix + DX[k], ny = iy + DY[k];
                    if (nx < 0 || nx >= NX || ny < 0 || ny >= NY || blocked[ny][nx]) continue;
                    i64 x1 = OX + nx * CELL, y1 = OY + ny * CELL;
                    if (!NavGrid::segment_hits_obstacle(cfg, x0, y0, x1, y1, rad, true) &&
                        !gate_blocks_move(x0, y0, x1, y1, rad)) {
                        m |= (1u << k);
                    }
                }
                walk_mask[iy][ix] = m;
            }
        }
    }

    inline int to_ix(i64 x) const { return int(iclamp((x - OX + CELL / 2) / CELL, 0, NX - 1)); }
    inline int to_iy(i64 y) const { return int(iclamp((y - OY + CELL / 2) / CELL, 0, NY - 1)); }

    std::pair<i64, i64> find_dir(i64 sx, i64 sy, i64 tx, i64 ty, bool allow_gate_search = true) const {
        if (sx == tx && sy == ty) return {0, 0};
        if (seg_walk_clear(sx, sy, tx, ty, rad)) {
            return {norm_mdeg(atan2_mdeg(ty - sy, tx - sx)), dist_pt(sx, sy, tx, ty)};
        }

        if (allow_gate_search) {
            for (const auto& g : cfg.crown_gates) {
                if (dist2_pt(sx, sy, g.x, g.y) < g.r * g.r) {
                    i64 exit_dir = norm_mdeg(atan2_mdeg(-g.y, -g.x));
                    i64 best_dir = exit_dir, best_tot = INF64;
                    for (int off : {-60000, -40000, -20000, 0, 20000, 40000, 60000}) {
                        i64 d = norm_mdeg(exit_dir + off);
                        i64 rx = g.x + tdiv((g.r + rad + 1800) * cos_mdeg(d), TRIG_SCALE);
                        i64 ry = g.y + tdiv((g.r + rad + 1800) * sin_mdeg(d), TRIG_SCALE);
                        if (!point_legal(rx, ry, rad + 100, false, false)) continue;
                        if (NavGrid::segment_hits_obstacle(cfg, sx, sy, rx, ry, rad, true)) continue;
                        auto [rd, rdist] = find_dir(rx, ry, tx, ty, false);
                        (void)rd;
                        i64 tot = dist_pt(sx, sy, rx, ry) + rdist;
                        if (tot < best_tot) {
                            best_tot = tot;
                            best_dir = norm_mdeg(atan2_mdeg(ry - sy, rx - sx));
                        }
                    }
                    return {best_dir, best_tot < INF64 ? best_tot : dist_pt(sx, sy, tx, ty)};
                }
            }
        }

        int six = to_ix(sx), siy = to_iy(sy);
        int tix = to_ix(tx), tiy = to_iy(ty);

        auto snap_free = [&](int& ix, int& iy, i64 refx, i64 refy) {
            if (!blocked[iy][ix]) return;
            i64 best_d = INF64;
            int bx = ix, by = iy;
            for (int r = 1; r <= 5 && best_d == INF64; ++r) {
                for (int dy = -r; dy <= r; ++dy) {
                    for (int dx = -r; dx <= r; ++dx) {
                        int nx = ix + dx, ny = iy + dy;
                        if (nx < 0 || nx >= NX || ny < 0 || ny >= NY || blocked[ny][nx]) continue;
                        i64 wx = OX + nx * CELL, wy = OY + ny * CELL;
                        i64 d = dist2_pt(refx, refy, wx, wy);
                        if (d < best_d) { best_d = d; bx = nx; by = ny; }
                    }
                }
            }
            ix = bx; iy = by;
        };
        snap_free(six, siy, sx, sy);
        snap_free(tix, tiy, tx, ty);

        static int gscore[NY * NX];
        static int parent[NY * NX];
        static int stamp[NY * NX];
        static int cur_stamp = 0;
        ++cur_stamp;
        if (cur_stamp > 1000000000) {
            std::fill(std::begin(stamp), std::end(stamp), 0);
            cur_stamp = 1;
        }

        const int start_id = siy * NX + six;
        const int goal_id = tiy * NX + tix;
        if (start_id == goal_id) {
            return {norm_mdeg(atan2_mdeg(ty - sy, tx - sx)), dist_pt(sx, sy, tx, ty)};
        }

        auto heur = [&](int ix, int iy) {
            int dx = std::abs(ix - tix), dy = std::abs(iy - tiy);
            int mn = dx < dy ? dx : dy, mx = dx > dy ? dx : dy;
            return 14 * mn + 10 * (mx - mn);
        };

        struct PQ {
            int f, g, id;
            bool operator>(const PQ& o) const { return f > o.f; }
        };
        std::priority_queue<PQ, std::vector<PQ>, std::greater<PQ>> pq;
        stamp[start_id] = cur_stamp;
        gscore[start_id] = 0;
        parent[start_id] = -1;
        pq.push({heur(six, siy), 0, start_id});

        int best_node = start_id;
        int best_h = heur(six, siy);
        int expanded = 0;

        while (!pq.empty() && expanded < 2600) {
            PQ cur = pq.top(); pq.pop();
            if (cur.g > gscore[cur.id]) continue;
            if (cur.id == goal_id) { best_node = goal_id; break; }
            ++expanded;
            int cx = cur.id % NX, cy = cur.id / NX;
            uint8_t mask = walk_mask[cy][cx];
            for (int k = 0; k < 8; ++k) {
                if (!(mask & (1u << k))) continue;
                int nx = cx + DX[k], ny = cy + DY[k];
                int nid = ny * NX + nx;
                int ng = cur.g + COST[k];
                if (stamp[nid] != cur_stamp || ng < gscore[nid]) {
                    stamp[nid] = cur_stamp;
                    gscore[nid] = ng;
                    parent[nid] = cur.id;
                    int h = heur(nx, ny);
                    if (h < best_h) { best_h = h; best_node = nid; }
                    pq.push({ng + h, ng, nid});
                }
            }
        }

        std::vector<int> path;
        for (int v = best_node; v >= 0 && v != start_id; v = parent[v]) {
            path.push_back(v);
            if (path.size() > 250) break;
        }
        if (path.empty()) {
            return {norm_mdeg(atan2_mdeg(ty - sy, tx - sx)), dist_pt(sx, sy, tx, ty)};
        }
        i64 approx_dist = i64(gscore[best_node]) * (CELL / 10);
        for (size_t i = 0; i < path.size(); ++i) {
            int id = path[i];
            i64 wx = OX + (id % NX) * CELL, wy = OY + (id / NX) * CELL;
            if (seg_walk_clear(sx, sy, wx, wy, rad)) {
                return {norm_mdeg(atan2_mdeg(wy - sy, wx - sx)), approx_dist};
            }
        }
        int nxt = path.back();
        i64 wx = OX + (nxt % NX) * CELL, wy = OY + (nxt / NX) * CELL;
        return {norm_mdeg(atan2_mdeg(wy - sy, wx - sx)), approx_dist};
    }
};

// ============================================================================
// Crown Lake Bot v2
// ============================================================================
struct CrownBot {
    Config cfg;
    int team_idx = 0;
    int slot_in_team = 0;
    int abs_slot = 0;
    int mate_slot = 1;

    i64 mortar_radius = 25000;
    i64 mortar_flight = 60;
    i64 mortar_lead = 0;

    int round_idx = 0;
    i64 prev_scores[3] = {-1, -1, -1};
    Loadout prev_los[6]{};
    Loadout init_los[6]{};
    Loadout los[6]{};

    CrownNav nav;

    struct UnitTrack {
        bool valid = false;
        i64 x = 0, y = 0, vx = 0, vy = 0, last_t = -100;
    };
    UnitTrack utrack[6]{};

    i64 prev_hold[3] = {0, 0, 0};
    i64 prev_crown_x = 0, prev_crown_y = 0;
    i64 crown_vx = 0, crown_vy = 0;
    int inferred_holder_team = -1;

    int prev_mortar_state = 0;
    i64 mortar_impact_t = -1000;

    Action my_q[INPUT_DELAY]{};
    int my_q_head = 0;

    Loadout pick_initial_loadout() const {
        // v10a Championship Crown Comp: Double Small Blade/Blade + Haste + Double Shield + Double Phantom!
        return {BODY_SMALL, WEP_BLADE, WEP_BLADE, MOVE_HASTE, DEF_SHIELD, ULT_PHANTOM, true};
    }

    Loadout pick_bp_loadout() const {
        Loadout base = init_los[abs_slot];
        return base;
    }

    struct SelfPred {
        i64 x, y, dir;
        i64 cd_main, cd_sub, cd_gcd, cd_skill, cd_move, cd_def;
        i64 stun_t, windup_t, recovery_t, dash_t, laser_t, deflect_t, stealth_t;
        int windup_kind;
        i64 windup_arg0;
        i64 double_fire_cd, double_ready_t, overload_t, empower_blade_t, haste_t;
        i64 sp;
        i64 speed;
        bool double_armed;
    };

    SelfPred predict_self_3ticks(const UnitObs u[6], bool i_hold_crown) const {
        const UnitObs& me = u[abs_slot];
        SelfPred s{};
        s.x = me.x; s.y = me.y; s.dir = me.dir;
        s.cd_main = me.cd_main; s.cd_sub = me.cd_sub; s.cd_gcd = me.cd_gcd;
        s.cd_skill = me.cd_skill; s.cd_move = me.cd_move; s.cd_def = me.cd_def;
        s.stun_t = me.stun_t; s.windup_t = me.windup_t; s.windup_kind = me.windup_kind;
        s.windup_arg0 = me.windup_arg0;
        s.recovery_t = me.recovery_t; s.dash_t = me.dash_t; s.laser_t = me.laser_t;
        s.deflect_t = me.deflect_t; s.stealth_t = me.stealth_t;
        s.double_fire_cd = me.double_fire_cd; s.double_ready_t = me.double_ready_t;
        s.overload_t = me.overload_t; s.empower_blade_t = me.empower_blade_t; s.haste_t = me.haste_t;
        s.sp = me.sp;
        s.double_armed = (me.windup_kind == WINDUP_DOUBLE_SNIPER && me.double_fire_cd > 0);
        if (s.windup_kind == WINDUP_DOUBLE_SNIPER) { s.windup_t = 0; s.windup_kind = 0; }

        const Loadout& lo = los[abs_slot];
        const i64 base_spd = body_base_speed(lo.body);
        const i64 rad = body_radius(lo.body);
        i64 haste = (me.spawn_haste_t > 0 ? 50 : 0) + (me.haste_t > 0 ? 50 : 0) +
                    (me.phantom_t > 0 ? 50 : 0) + (me.empower_blade_t > 0 ? 25 : 0);
        i64 slow = (me.slow_t > 0 ? 25 : 0);
        i64 pct = iclamp(100 + haste - slow, 20LL, 240LL);
        s.speed = tdiv(base_spd * pct, 100);
        auto ccd = [&](i64 d) { return i_hold_crown ? (d * 4 + 2) / 5 : d; };

        for (int k = 0; k < INPUT_DELAY; ++k) {
            const Action& a = my_q[(my_q_head + k) % INPUT_DELAY];
            if (s.cd_main > 0) --s.cd_main;
            if (s.cd_sub > 0) --s.cd_sub;
            if (s.cd_gcd > 0) --s.cd_gcd;
            if (s.cd_skill > 0) --s.cd_skill;
            if (s.cd_move > 0) --s.cd_move;
            if (s.cd_def > 0) --s.cd_def;
            if (s.overload_t > 0) --s.overload_t;
            if (s.empower_blade_t > 0) --s.empower_blade_t;
            if (s.double_ready_t > 0) --s.double_ready_t;
            if (s.haste_t > 0) --s.haste_t;
            if (s.stealth_t > 0) --s.stealth_t;
            s.sp = imin(cfg.sp_max, s.sp + cfg.sp_regen_per_tick);

            bool in_stun = s.stun_t > 0;
            bool in_rec = s.recovery_t > 0;
            if (s.stun_t > 0) --s.stun_t;
            if (s.recovery_t > 0) --s.recovery_t;
            if (s.deflect_t > 0) --s.deflect_t;

            if (s.laser_t > 0) {
                --s.laser_t;
                if (a.kind == ACT_ULT) s.dir = norm_mdeg(s.dir + iclamp(angle_diff_mdeg(s.dir, a.arg0), -200LL, 200LL));
                continue;
            }
            if (s.dash_t > 0) {
                i64 nx = s.x + tdiv(2000 * cos_mdeg(s.dir), TRIG_SCALE);
                i64 ny = s.y + tdiv(2000 * sin_mdeg(s.dir), TRIG_SCALE);
                if (nav.point_legal(nx, ny, rad, true, true)) { s.x = nx; s.y = ny; }
                --s.dash_t;
                continue;
            }
            if (s.windup_t > 0) {
                if (s.windup_kind == 3 || s.windup_kind == 4) {
                    int exp_act = (s.windup_kind == 3) ? ACT_PRIMARY : ACT_SECONDARY;
                    if (a.kind == exp_act) {
                        s.windup_arg0 = norm_mdeg(s.windup_arg0 + iclamp(angle_diff_mdeg(s.windup_arg0, norm_mdeg(a.arg0)), -10000LL, 10000LL));
                        s.dir = s.windup_arg0;
                        --s.windup_t;
                        i64 c = 16 - s.windup_t;
                        if (s.windup_t == 0 || (c >= 8 && a.arg1 == 1)) { s.windup_t = 0; s.windup_kind = 0; s.recovery_t = 4; }
                    } else if (a.kind == ACT_NONE) {
                        --s.windup_t;
                        if (s.windup_t == 0) { s.windup_kind = 0; s.recovery_t = 4; }
                    } else {
                        s.windup_t = 0; s.windup_kind = 0; s.recovery_t = 2;
                    }
                } else {
                    if (s.windup_kind == 1 || s.windup_kind == 2) {
                        int exp_act = (s.windup_kind == 1) ? ACT_PRIMARY : ACT_SECONDARY;
                        if (a.kind == exp_act) {
                            s.windup_arg0 = norm_mdeg(s.windup_arg0 + iclamp(angle_diff_mdeg(s.windup_arg0, norm_mdeg(a.arg0)), -30000LL, 30000LL));
                            s.dir = s.windup_arg0;
                            i64 spd = tdiv(s.speed * iclamp(a.arg1, 0LL, 1000LL), 2000);
                            i64 nx = s.x + tdiv(spd * cos_mdeg(s.dir), TRIG_SCALE);
                            i64 ny = s.y + tdiv(spd * sin_mdeg(s.dir), TRIG_SCALE);
                            if (nav.seg_walk_clear(s.x, s.y, nx, ny, rad)) { s.x = nx; s.y = ny; }
                        } else if (a.kind == ACT_MOVE) {
                            i64 spd = s.speed / 2;
                            i64 nx = s.x + tdiv(spd * cos_mdeg(a.arg0), TRIG_SCALE);
                            i64 ny = s.y + tdiv(spd * sin_mdeg(a.arg0), TRIG_SCALE);
                            if (nav.seg_walk_clear(s.x, s.y, nx, ny, rad)) { s.x = nx; s.y = ny; }
                        }
                    }
                    --s.windup_t;
                    if (s.windup_t == 0) {
                        if (s.windup_kind == 1 || s.windup_kind == 2 || s.windup_kind == 5) s.recovery_t = 4;
                        else if (s.windup_kind == 6) s.laser_t = 60;
                        s.windup_kind = 0;
                    }
                }
                continue;
            }
            if (s.double_fire_cd > 0) {
                --s.double_fire_cd;
                if (a.kind == ACT_PRIMARY) {
                    s.double_armed = true;
                    s.dir = norm_mdeg(s.dir + iclamp(angle_diff_mdeg(s.dir, norm_mdeg(a.arg0)), -10000LL, 10000LL));
                    if (s.double_fire_cd <= 2 && a.arg1 == 1) { s.double_fire_cd = 0; s.recovery_t = 4; s.double_armed = false; }
                } else if (!in_rec && a.kind != ACT_NONE) {
                    s.double_fire_cd = 0; s.double_armed = false; s.recovery_t = 2; continue;
                }
                if (s.double_fire_cd == 0 && s.double_armed) { s.recovery_t = 4; s.double_armed = false; }
                continue;
            }
            if (in_stun || in_rec) continue;

            if (a.kind == ACT_MOVE) {
                i64 spd = s.speed / (s.deflect_t > 0 ? 2 : 1);
                i64 ratio = (a.arg1 > 0 && a.arg1 < 1000) ? a.arg1 : 1000;
                spd = tdiv(spd * ratio, 1000);
                s.dir = norm_mdeg(a.arg0);
                i64 nx = s.x + tdiv(spd * cos_mdeg(s.dir), TRIG_SCALE);
                i64 ny = s.y + tdiv(spd * sin_mdeg(s.dir), TRIG_SCALE);
                if (nav.seg_walk_clear(s.x, s.y, nx, ny, rad)) { s.x = nx; s.y = ny; }
            } else if (a.kind == ACT_PRIMARY && s.cd_main == 0 && s.cd_gcd == 0) {
                s.cd_gcd = 10; s.stealth_t = 0;
                if (lo.main_w == WEP_ENERGY) { s.cd_main = ccd(s.overload_t > 0 ? 12 : 18); s.recovery_t = s.overload_t > 0 ? 1 : 2; }
                else if (lo.main_w == WEP_SNIPER) { s.cd_main = ccd(50); s.windup_t = 16; s.windup_kind = 3; s.windup_arg0 = norm_mdeg(a.arg0); }
                else if (lo.main_w == WEP_BLADE) { s.cd_main = ccd(36); s.windup_t = 4; s.windup_kind = 1; s.windup_arg0 = norm_mdeg(a.arg0); }
                else if (lo.main_w == WEP_STAFF) { s.cd_main = ccd(50); s.recovery_t = 4; }
            } else if (a.kind == ACT_SECONDARY && s.cd_sub == 0 && s.cd_gcd == 0) {
                s.cd_gcd = 10; s.stealth_t = 0;
                if (lo.sub_w == WEP_ENERGY) { s.cd_sub = ccd(36); s.recovery_t = 2; }
                else if (lo.sub_w == WEP_SNIPER) { s.cd_sub = ccd(100); s.windup_t = 16; s.windup_kind = 4; s.windup_arg0 = norm_mdeg(a.arg0); }
                else if (lo.sub_w == WEP_BLADE) { s.cd_sub = ccd(72); s.windup_t = 4; s.windup_kind = 2; s.windup_arg0 = norm_mdeg(a.arg0); }
                else if (lo.sub_w == WEP_STAFF) { s.cd_sub = ccd(100); s.recovery_t = 4; }
            } else if (a.kind == ACT_SKILL && s.cd_skill == 0) {
                s.stealth_t = 0;
                if (lo.main_w == WEP_ENERGY) { s.cd_skill = ccd(240); s.overload_t = 80; }
                else if (lo.main_w == WEP_SNIPER) { s.cd_skill = ccd(200); s.double_ready_t = 80; }
                else if (lo.main_w == WEP_BLADE) { s.cd_skill = ccd(160); s.empower_blade_t = 60; }
                else if (lo.main_w == WEP_STAFF) { s.cd_skill = ccd(200); s.windup_t = 10; s.windup_kind = 5; }
            } else if (a.kind == ACT_MOVE_SKILL && s.cd_move == 0) {
                if (lo.move_s == MOVE_DASH) {
                    s.cd_move = ccd(240); s.dash_t = 2; s.dir = norm_mdeg(a.arg0);
                    i64 nx = s.x + tdiv(2000 * cos_mdeg(s.dir), TRIG_SCALE);
                    i64 ny = s.y + tdiv(2000 * sin_mdeg(s.dir), TRIG_SCALE);
                    if (nav.point_legal(nx, ny, rad, true, true)) { s.x = nx; s.y = ny; }
                } else if (lo.move_s == MOVE_HASTE) {
                    s.cd_move = ccd(420); s.haste_t = 100; s.speed = tdiv(base_spd * 150, 100);
                } else {
                    s.cd_move = ccd(420); s.stealth_t = 80;
                }
            } else if (a.kind == ACT_DEF_SKILL && s.cd_def == 0) {
                s.stealth_t = 0;
                if (lo.def_s == DEF_DEFLECT) { s.cd_def = ccd(320); s.deflect_t = 14; }
                else if (lo.def_s == DEF_SHIELD) { s.cd_def = ccd(480); }
                else { s.cd_def = ccd(600); }
            } else if (a.kind == ACT_ULT && s.sp >= cfg.sp_max) {
                s.sp = 0; s.stealth_t = 0;
                if (lo.ult_s == ULT_LASER) { s.windup_t = 20; s.windup_kind = 6; s.windup_arg0 = norm_mdeg(a.arg0); }
                else if (lo.ult_s == ULT_DEATH) { s.windup_t = 20; s.windup_kind = 7; }
                else if (lo.ult_s == ULT_PHANTOM) { s.windup_t = 16; s.windup_kind = 8; }
            }
        }
        return s;
    }

    std::pair<i64, i64> predict_enemy(int p, const UnitObs& e, i64 total_ticks) const {
        if (e.stun_t >= total_ticks || e.laser_t >= total_ticks) return {e.x, e.y};
        i64 immobile = imax(e.stun_t, e.recovery_t);
        if (e.windup_t > 0 && (e.windup_kind == 3 || e.windup_kind == 4 || e.windup_kind >= 5)) {
            immobile = imax(immobile, e.windup_t);
        }
        i64 move_t = imax(0LL, imin(total_ticks - immobile, 18LL));
        if (move_t <= 0) return {e.x, e.y};
        i64 vx = utrack[p].valid ? utrack[p].vx : 0;
        i64 vy = utrack[p].valid ? utrack[p].vy : 0;
        if (move_t > 12) { vx = vx * 4 / 5; vy = vy * 4 / 5; }
        i64 px = e.x + vx * move_t;
        i64 py = e.y + vy * move_t;
        i64 er = body_radius(los[p].body);
        if (!nav.point_legal(px, py, er, false, true)) {
            px = e.x + vx * (move_t / 2);
            py = e.y + vy * (move_t / 2);
            if (!nav.point_legal(px, py, er, false, true)) return {e.x, e.y};
        }
        return {px, py};
    }

    i64 eval_danger(i64 x, i64 y, i64 rad, i64 t_eval, const UnitObs u[6],
                    const std::vector<ProjObs>& projs,
                    int m_state, i64 mx, i64 my, i64 mr) const {
        i64 danger = 0;
        if (m_state == 2 && mr > 0) {
            i64 rem = mortar_impact_t - t_eval;
            if (rem >= -2 && rem <= 52) {
                i64 d = dist_pt(x, y, mx, my);
                if (d <= mr + 1500) {
                    i64 urg = rem <= 15 ? 45 : (rem <= 32 ? 28 : 12);
                    danger += (mr + 2000 - d) * urg;
                }
            }
        }
        for (const auto& pr : projs) {
            if (pr.team == team_idx) continue;
            bool fast = (pr.kind == 1 || pr.kind == 2);
            i64 x0 = pr.x + pr.vx * (fast ? 1 : 2), y0 = pr.y + pr.vy * (fast ? 1 : 2);
            i64 x1 = pr.x + pr.vx * (fast ? 7 : 10), y1 = pr.y + pr.vy * (fast ? 7 : 10);
            i64 reach = rad + pr.radius + 750;
            i64 d2 = Game::seg_circle_dist2(x0, y0, x1, y1, x, y);
            if (d2 < reach * reach) {
                i64 w = fast ? 105000 : (pr.kind == 3 ? 130000 : 50000);
                danger += w + (reach - isqrt(d2)) * 20;
            }
        }
        for (int p = 0; p < 6; ++p) {
            if (p / 2 == team_idx || !u[p].alive || !u[p].visible) continue;
            if (u[p].laser_t > 0 || (u[p].windup_t > 0 && u[p].windup_kind == 6 && u[p].windup_t <= 14)) {
                i64 ldir = u[p].laser_t > 0 ? u[p].dir : u[p].windup_arg0;
                Game::LaserBeam beam(u[p].x, u[p].y, body_radius(los[p].body), ldir);
                if (beam.contains(x, y, rad + 1200)) danger += 260000;
            }
            if (u[p].windup_t > 0 && u[p].windup_kind == 5) {
                if (dist_pt(x, y, u[p].windup_arg0, u[p].windup_arg1) <= 3400 + rad) danger += 180000;
            }
            if (u[p].windup_t > 0 && (u[p].windup_kind == 3 || u[p].windup_kind == 4 || u[p].windup_kind == WINDUP_DOUBLE_SNIPER)) {
                i64 adir = u[p].windup_arg0;
                i64 ex = u[p].x + tdiv(80000 * cos_mdeg(adir), TRIG_SCALE);
                i64 ey = u[p].y + tdiv(80000 * sin_mdeg(adir), TRIG_SCALE);
                i64 reach = rad + 950;
                if (Game::seg_circle_dist2(u[p].x, u[p].y, ex, ey, x, y) < reach * reach &&
                    nav.shot_clear(u[p].x, u[p].y, x, y, 400)) danger += 65000;
            }
        }
        return danger;
    }

    i64 enemy_priority(int p, const UnitObs& e, int pub_holder, const i64 scores[3], i64 left, const UnitObs u[6]) const {
        i64 pri = 0;
        int etm = p / 2;
        if (p == pub_holder) pri += 78000;
        else if (etm == inferred_holder_team) pri += 32000;
        i64 max_enemy_sc = -1;
        int leader_tm = -1;
        for (int tm = 0; tm < 3; ++tm) {
            if (tm != team_idx && scores[tm] > max_enemy_sc) { max_enemy_sc = scores[tm]; leader_tm = tm; }
        }
        if (etm == leader_tm && max_enemy_sc >= scores[team_idx] - 15) pri += 20000;
        // Team4 msg focus-fire synergy: if teammate calls 10+p, pile onto enemy p!
        if (u[mate_slot].alive && u[mate_slot].msg >= 10 && u[mate_slot].msg <= 15 && int(u[mate_slot].msg - 10) == p) {
            pri += 42000;
        }
        i64 ehp = e.hp + e.shield;
        if (ehp <= 3800) pri += 68000;
        else if (ehp <= 6500) pri += 32000;
        pri += (16000 - imin(16000LL, ehp)) * 2;
        if (e.stun_t > 4) pri += 30000;
        return pri;
    }

    Action move_towards_safely(const SelfPred& sp, i64 gx, i64 gy, i64 t_now,
                               const UnitObs u[6], const std::vector<ProjObs>& projs,
                               int m_state, i64 mx, i64 my, i64 mr,
                               i64 msg_out, bool allow_dash = true) const {
        const i64 rad = body_radius(los[abs_slot].body);
        auto [nav_dir, nav_dist] = nav.find_dir(sp.x, sp.y, gx, gy);
        i64 cur_dn = eval_danger(sp.x, sp.y, rad, t_now + 3, u, projs, m_state, mx, my, mr);

        if (cur_dn > 35000) {
            i64 best_dir = nav_dir, best_sc = -INF64;
            i64 step_d = imax(400LL, sp.speed * 3);
            for (int k = 0; k < 16; ++k) {
                i64 d = k * 22500;
                i64 nx = sp.x + tdiv(step_d * cos_mdeg(d), TRIG_SCALE);
                i64 ny = sp.y + tdiv(step_d * sin_mdeg(d), TRIG_SCALE);
                if (!nav.seg_walk_clear(sp.x, sp.y, nx, ny, rad)) continue;
                i64 dn = eval_danger(nx, ny, rad, t_now + 6, u, projs, m_state, mx, my, mr);
                i64 align = 180000 - iabs(angle_diff_mdeg(d, nav_dir));
                i64 sc = -dn * 2 + align / 12;
                if (sc > best_sc) { best_sc = sc; best_dir = d; }
            }
            if (allow_dash && los[abs_slot].move_s == MOVE_DASH && sp.cd_move == 0 && cur_dn >= 150000) {
                i64 best_dd = -1, best_dsc = -INF64;
                for (int k = 0; k < 16; ++k) {
                    i64 d = k * 22500;
                    i64 nx = sp.x + tdiv(6000 * cos_mdeg(d), TRIG_SCALE);
                    i64 ny = sp.y + tdiv(6000 * sin_mdeg(d), TRIG_SCALE);
                    if (!nav.seg_dash_clear(sp.x, sp.y, nx, ny, rad)) continue;
                    i64 dn = eval_danger(nx, ny, rad, t_now + 6, u, projs, m_state, mx, my, mr);
                    if (dn < cur_dn / 3) {
                        i64 align = 180000 - iabs(angle_diff_mdeg(d, nav_dir));
                        i64 sc = -dn * 2 + align / 10;
                        if (sc > best_dsc) { best_dsc = sc; best_dd = d; }
                    }
                }
                if (best_dd >= 0) return {ACT_MOVE_SKILL, best_dd, 0, 0, msg_out, true};
            }
            return {ACT_MOVE, best_dir, 1000, 0, msg_out, true};
        }

        i64 step_d = imax(400LL, sp.speed * 3);
        i64 nx = sp.x + tdiv(step_d * cos_mdeg(nav_dir), TRIG_SCALE);
        i64 ny = sp.y + tdiv(step_d * sin_mdeg(nav_dir), TRIG_SCALE);
        if (eval_danger(nx, ny, rad, t_now + 6, u, projs, m_state, mx, my, mr) > 40000) {
            i64 best_dir = nav_dir, best_sc = -INF64;
            for (int off : {0, 30000, -30000, 60000, -60000, 90000, -90000, 135000, -135000, 180000}) {
                i64 d = norm_mdeg(nav_dir + off);
                i64 cx = sp.x + tdiv(step_d * cos_mdeg(d), TRIG_SCALE);
                i64 cy = sp.y + tdiv(step_d * sin_mdeg(d), TRIG_SCALE);
                if (!nav.seg_walk_clear(sp.x, sp.y, cx, cy, rad)) continue;
                i64 dn = eval_danger(cx, cy, rad, t_now + 6, u, projs, m_state, mx, my, mr);
                i64 sc = -dn * 2 - iabs(off) / 6;
                if (sc > best_sc) { best_sc = sc; best_dir = d; }
            }
            return {ACT_MOVE, best_dir, 1000, 0, msg_out, true};
        }

        if (dist_pt(sp.x, sp.y, gx, gy) <= 300) return {ACT_NONE, 0, 0, 0, msg_out, true};
        return {ACT_MOVE, nav_dir, 1000, 0, msg_out, true};
    }

    Action try_defense(const SelfPred& sp, const UnitObs u[6], const std::vector<ProjObs>& projs,
                       int pub_holder, i64 msg_out) const {
        const UnitObs& me = u[abs_slot];
        const Loadout& lo = los[abs_slot];
        const i64 rad = body_radius(lo.body);
        bool i_hold = (pub_holder == abs_slot);

        // 0. MOVE_STEALTH counter against targeted Phantom / Death Mark!
        if (lo.move_s == MOVE_STEALTH && sp.cd_move == 0 && sp.stealth_t == 0) {
            for (int p = 0; p < 6; ++p) {
                if (p / 2 == team_idx || !u[p].alive || !u[p].visible) continue;
                if ((u[p].windup_kind == 7 || u[p].windup_kind == 8) && u[p].windup_t > 0 && u[p].windup_t <= 11 &&
                    u[p].windup_arg0 == abs_slot) {
                    return {ACT_MOVE_SKILL, 0, 0, 0, msg_out, true};
                }
            }
            for (const auto& pr : projs) {
                if (pr.kind == 3 && pr.target_slot == abs_slot && dist_pt(sp.x, sp.y, pr.x, pr.y) <= 28000) {
                    return {ACT_MOVE_SKILL, 0, 0, 0, msg_out, true};
                }
            }
        }

        // 1. ULT_BLESS
        if (lo.ult_s == ULT_BLESS && sp.sp >= cfg.sp_max) {
            for (int p : {abs_slot, mate_slot}) {
                if (!u[p].alive || u[p].ult_target_cd[ULT_BLESS] > 0) continue;
                if (p != abs_slot && dist2_pt(sp.x, sp.y, u[p].x, u[p].y) > BLESS_TARGET_RANGE * BLESS_TARGET_RANGE) continue;
                bool holds = (p == pub_holder);
                if ((u[p].hp * 100 <= u[p].max_hp * (holds ? 52 : 40)) || (u[p].stun_t >= 10 && holds)) {
                    return {ACT_ULT, p, 0, 0, msg_out, true};
                }
            }
        }

        // 2. DEF_SHIELD: proactively shield self or holder BEFORE enemy melee/Phantom lands! (BACKSTAB IMMUNITY!)
        if (lo.def_s == DEF_SHIELD && sp.cd_def == 0) {
            // Check incoming Phantom on self or nearby mate -> pop Shield immediately!
            for (int p = 0; p < 6; ++p) {
                if (p / 2 == team_idx || !u[p].alive || !u[p].visible) continue;
                if (u[p].windup_kind == 8 && u[p].windup_t > 0) {
                    int tg = int(u[p].windup_arg0);
                    if (tg == abs_slot && me.shield < 2000) return {ACT_DEF_SKILL, abs_slot, 0, 0, msg_out, true};
                    if (tg == mate_slot && u[mate_slot].alive && u[mate_slot].shield < 2000 &&
                        dist2_pt(sp.x, sp.y, u[mate_slot].x, u[mate_slot].y) <= 15500LL * 15500LL) {
                        return {ACT_DEF_SKILL, mate_slot, 0, 0, msg_out, true};
                    }
                }
            }
            // Shield our Crown Holder teammate if in range & enemy within 360 grids — avoid only the 12-tick beacon overlap!
            bool mate_beacon_in_flight = (u[mate_slot].cd_def >= 462);
            if (u[mate_slot].alive && pub_holder == mate_slot && u[mate_slot].shield < 1800 && !mate_beacon_in_flight &&
                dist2_pt(sp.x, sp.y, u[mate_slot].x, u[mate_slot].y) <= 15500LL * 15500LL) {
                for (int p = 0; p < 6; ++p) {
                    if (p / 2 != team_idx && u[p].alive && u[p].visible &&
                        dist_pt(u[mate_slot].x, u[mate_slot].y, u[p].x, u[p].y) <= 38000) {
                        return {ACT_DEF_SKILL, mate_slot, 0, 0, msg_out, true};
                    }
                }
            }
            // Shield self whenever fighting within 240 grids or holding crown under threat within 360 grids!
            bool mate_just_shielded_me = (i_hold && u[mate_slot].alive && u[mate_slot].cd_def >= 462 &&
                                          dist2_pt(sp.x, sp.y, u[mate_slot].x, u[mate_slot].y) <= 18000LL * 18000LL);
            if (me.shield < 1800 && !mate_just_shielded_me) {
                bool enemy_close = false;
                for (int p = 0; p < 6; ++p) {
                    if (p / 2 != team_idx && u[p].alive && u[p].visible &&
                        dist_pt(sp.x, sp.y, u[p].x, u[p].y) <= (i_hold ? 36000 : 24000)) {
                        enemy_close = true; break;
                    }
                }
                if (enemy_close) return {ACT_DEF_SKILL, abs_slot, 0, 0, msg_out, true};
            }
        }

        // 3. DEF_DEFLECT
        if (lo.def_s == DEF_DEFLECT && sp.cd_def == 0 && sp.deflect_t == 0) {
            i64 in_dir = -1, in_dmg = 0;
            for (const auto& pr : projs) {
                if (pr.team == team_idx || pr.kind == 3) continue;
                i64 x0 = pr.x + pr.vx * 3, y0 = pr.y + pr.vy * 3;
                i64 x1 = pr.x + pr.vx * 16, y1 = pr.y + pr.vy * 16;
                i64 reach = rad + pr.radius + 400;
                if (Game::seg_circle_dist2(x0, y0, x1, y1, sp.x, sp.y) <= reach * reach) {
                    i64 dmg = (pr.kind == 1 ? 3500 : (pr.kind == 4 ? 1400 : 1000));
                    if (dmg > in_dmg) { in_dmg = dmg; in_dir = norm_mdeg(atan2_mdeg(-pr.vy, -pr.vx)); }
                }
            }
            for (int p = 0; p < 6; ++p) {
                if (p / 2 == team_idx || !u[p].alive || !u[p].visible) continue;
                i64 d = dist_pt(sp.x, sp.y, u[p].x, u[p].y);
                if ((u[p].windup_kind == 3 || u[p].windup_kind == 4) && u[p].windup_t > 0 && u[p].windup_t <= 9) {
                    i64 to_me = norm_mdeg(atan2_mdeg(sp.y - u[p].y, sp.x - u[p].x));
                    if (iabs(angle_diff_mdeg(u[p].windup_arg0, to_me)) <= 12000 && nav.shot_clear(u[p].x, u[p].y, sp.x, sp.y, 400)) {
                        in_dmg = imax(in_dmg, 3500LL);
                        in_dir = norm_mdeg(atan2_mdeg(u[p].y - sp.y, u[p].x - sp.x));
                    }
                }
                if ((u[p].windup_kind == 1 || u[p].windup_kind == 2) && u[p].windup_t > 0 && d <= 9600) {
                    in_dmg = imax(in_dmg, 4000LL);
                    in_dir = norm_mdeg(atan2_mdeg(u[p].y - sp.y, u[p].x - sp.x));
                }
                if (los[p].main_w == WEP_BLADE && d <= 8000 && sp.cd_main > 8 && sp.cd_sub > 8 && me.hp * 100 < me.max_hp * 75) {
                    in_dmg = imax(in_dmg, 2800LL);
                    in_dir = norm_mdeg(atan2_mdeg(u[p].y - sp.y, u[p].x - sp.x));
                }
            }
            if (in_dir >= 0 && (in_dmg >= 2500 || (in_dmg >= 1400 && (i_hold || me.hp * 100 < me.max_hp * 65)))) {
                return {ACT_DEF_SKILL, in_dir, 0, 0, msg_out, true};
            }
        }

        // 4. DEF_GROWTH
        if (lo.def_s == DEF_GROWTH && sp.cd_def == 0 && me.hp * 100 <= me.max_hp * 78 && me.grievous_t <= 20) {
            return {ACT_DEF_SKILL, 0, 0, 0, msg_out, true};
        }

        return {ACT_NONE, 0, 0, 0, msg_out, false};
    }

    Action try_combat(const SelfPred& sp, i64 t_now, i64 left, const UnitObs u[6], const i64 scores[3],
                      i64 crown_x, i64 crown_y, int pub_holder,
                      int m_state, i64 mx, i64 my, i64 mr, i64 msg_out) const {
        const UnitObs& me = u[abs_slot];
        const Loadout& lo = los[abs_slot];
        const i64 my_rad = body_radius(lo.body);
        bool hidden_enemy_holds = (pub_holder == -1 && inferred_holder_team >= 0 && inferred_holder_team != team_idx);

        // --- A. Ongoing windup / laser / double-fire ---
        if (sp.laser_t > 0 || (sp.windup_t > 0 && sp.windup_kind == 6)) {
            i64 cur_dir = (sp.laser_t > 0) ? sp.dir : sp.windup_arg0;
            i64 best_dir = cur_dir, best_sc = -INF64;
            for (int p = 0; p < 6; ++p) {
                if (p / 2 == team_idx || !u[p].alive || !u[p].visible) continue;
                i64 d = dist_pt(sp.x, sp.y, u[p].x, u[p].y);
                if (d > 138000) continue;
                i64 td = norm_mdeg(atan2_mdeg(u[p].y - sp.y, u[p].x - sp.x));
                i64 ad = iabs(angle_diff_mdeg(cur_dir, td));
                i64 sc = enemy_priority(p, u[p], pub_holder, scores, left, u) - ad * 2 - d / 5;
                if (sc > best_sc) { best_sc = sc; best_dir = td; }
            }
            if (hidden_enemy_holds && dist_pt(sp.x, sp.y, crown_x, crown_y) <= 138000) {
                i64 td = norm_mdeg(atan2_mdeg(crown_y - sp.y, crown_x - sp.x));
                i64 sc = 80000 - iabs(angle_diff_mdeg(cur_dir, td)) * 2;
                if (sc > best_sc) { best_sc = sc; best_dir = td; }
            }
            if (sp.laser_t == 0 && sp.windup_t > 0 && sp.windup_t <= 6 && best_sc < -120000) {
                return {ACT_CANCEL_LASER, 0, 0, 0, msg_out, true};
            }
            return {ACT_ULT, best_dir, 0, 0, msg_out, true};
        }

        if ((sp.windup_t > 0 && (sp.windup_kind == 3 || sp.windup_kind == 4)) || sp.double_fire_cd > 0) {
            const bool is_double = (sp.windup_t == 0 && sp.double_fire_cd > 0);
            const i64 act_k = is_double ? ACT_PRIMARY : (sp.windup_kind == 3 ? ACT_PRIMARY : ACT_SECONDARY);
            const i64 c = is_double ? 12 : (16 - sp.windup_t);
            const i64 cur_aim = is_double ? sp.dir : sp.windup_arg0;
            const i64 k_now = iclamp(c - 8, 0LL, 8LL);
            const i64 cur_spd = 3000 + 250 * k_now;
            const i64 cur_rng = 48000 + 4000 * k_now;
            const i64 rem_w = is_double ? 0 : imax(0LL, sp.windup_t - 1);

            int best_e = -1;
            i64 best_dir = cur_aim, best_sc = -INF64, best_pd = 999999;
            bool best_clear = false;
            for (int p = 0; p < 6; ++p) {
                if (p / 2 == team_idx || !u[p].alive || !u[p].visible) continue;
                i64 d0 = dist_pt(sp.x, sp.y, u[p].x, u[p].y);
                i64 lead_t = 3 + ((c >= 8 || is_double) ? 0 : rem_w) + d0 / imax(1LL, cur_spd);
                auto [px, py] = predict_enemy(p, u[p], lead_t);
                i64 d = dist_pt(sp.x, sp.y, px, py);
                if (d > 82000) continue;
                bool clr = nav.shot_clear(sp.x, sp.y, px, py, 400);
                i64 td = norm_mdeg(atan2_mdeg(py - sp.y, px - sp.x));
                i64 ad = iabs(angle_diff_mdeg(cur_aim, td));
                bool defl = (!is_double && u[p].deflect_t > 2 && iabs(angle_diff_mdeg(u[p].deflect_dir, norm_mdeg(td + 180000))) <= 78000);
                i64 sc = enemy_priority(p, u[p], pub_holder, scores, left, u) - ad - d / 4 + (clr ? 60000 : -90000) - (defl ? 140000 : 0) - (u[p].invuln_t > 2 ? 150000 : 0);
                if (sc > best_sc) { best_sc = sc; best_e = p; best_dir = td; best_pd = d; best_clear = clr && !defl && u[p].invuln_t <= 2; }
            }
            if (hidden_enemy_holds && !best_clear) {
                i64 d = dist_pt(sp.x, sp.y, crown_x, crown_y);
                if (d <= 80000 && nav.shot_clear(sp.x, sp.y, crown_x, crown_y, 400)) {
                    best_dir = norm_mdeg(atan2_mdeg(crown_y - sp.y, crown_x - sp.x)); best_pd = d; best_clear = true;
                }
            }
            i64 fire_now = 0;
            if (is_double) {
                if (sp.double_fire_cd <= 3 && best_clear && iabs(angle_diff_mdeg(cur_aim, best_dir)) <= 9500 && best_pd <= cur_rng) fire_now = 1;
                return {act_k, best_dir, fire_now, 0, msg_out, true};
            } else {
                if (c >= 8 && best_clear && iabs(angle_diff_mdeg(cur_aim, best_dir)) <= 9500 && best_pd <= cur_rng - 1000) {
                    bool lethal = (best_e >= 0 && u[best_e].hp + u[best_e].shield <= 2100 + 175 * k_now);
                    if (lethal || c >= 12) fire_now = 1;
                }
                if (!best_clear && c >= 7 && c <= 14) return {ACT_MOVE, norm_mdeg(cur_aim + 90000), 1000, 0, msg_out, true};
                return {act_k, best_dir, fire_now, 0, msg_out, true};
            }
        }

        if (sp.windup_t > 0 && (sp.windup_kind == 1 || sp.windup_kind == 2)) {
            i64 act_k = (sp.windup_kind == 1) ? ACT_PRIMARY : ACT_SECONDARY;
            int best_e = -1; i64 best_d = INF64;
            for (int p = 0; p < 6; ++p) {
                if (p / 2 == team_idx || !u[p].alive || !u[p].visible) continue;
                i64 d = dist_pt(sp.x, sp.y, u[p].x, u[p].y);
                if (d < best_d) { best_d = d; best_e = p; }
            }
            if (best_e >= 0 && best_d <= 13500) {
                auto [px, py] = predict_enemy(best_e, u[best_e], 3 + sp.windup_t);
                return {act_k, norm_mdeg(atan2_mdeg(py - sp.y, px - sp.x)), 1000, 0, msg_out, true};
            }
            if (hidden_enemy_holds && dist_pt(sp.x, sp.y, crown_x, crown_y) <= 10500) {
                return {act_k, norm_mdeg(atan2_mdeg(crown_y - sp.y, crown_x - sp.x)), 1000, 0, msg_out, true};
            }
            return {act_k, sp.windup_arg0, 1000, 0, msg_out, true};
        }

        if (sp.stun_t > 0 || sp.recovery_t > 0 || sp.dash_t > 0 || sp.windup_t > 0) {
            return {ACT_NONE, 0, 0, 0, msg_out, false};
        }

        // --- B. Offensive Ults ---
        if (sp.sp >= cfg.sp_max) {
            bool in_mortar = (m_state == 2 && mr > 0 && mortar_impact_t - t_now <= 65 && dist_pt(sp.x, sp.y, mx, my) <= mr + 1000);
            if (lo.ult_s == ULT_PHANTOM && !in_mortar) {
                int best_tg = -1; i64 best_sc = 0;
                for (int p = 0; p < 6; ++p) {
                    if (p / 2 == team_idx || !u[p].alive || !u[p].visible) continue;
                    if (u[p].ult_target_cd[ULT_PHANTOM] > 0 || u[p].unstop_t > 16 || u[p].invuln_t > 16) continue;
                    if (u[mate_slot].alive && u[mate_slot].windup_kind == 8 && u[mate_slot].windup_arg0 == p) continue;
                    if (nav.in_any_gate(u[p].x, u[p].y, my_rad)) continue;
                    i64 d = dist_pt(sp.x, sp.y, u[p].x, u[p].y);
                    if (d > 58000) continue;
                    if (pub_holder == abs_slot && me.hp * 100 < me.max_hp * 52 && u[p].hp > 6000) continue;
                    i64 sc = enemy_priority(p, u[p], pub_holder, scores, left, u) - d / 4;
                    if (p == pub_holder) sc += 62000;
                    if (sc > best_sc) { best_sc = sc; best_tg = p; }
                }
                if (best_tg >= 0 && (sp.cd_main <= 20 || sp.cd_sub <= 20) && best_sc >= 32000) {
                    return {ACT_ULT, best_tg, 0, 0, 10 + best_tg, true};
                }
            } else if (lo.ult_s == ULT_LASER && !in_mortar && me.hp * 100 >= me.max_hp * 38) {
                i64 best_dir = -1, best_sc = 0;
                std::vector<i64> cdirs;
                for (int p = 0; p < 6; ++p) {
                    if (p / 2 == team_idx || !u[p].alive || !u[p].visible) continue;
                    if (dist_pt(sp.x, sp.y, u[p].x, u[p].y) <= 125000) {
                        auto [px, py] = predict_enemy(p, u[p], 15);
                        cdirs.push_back(norm_mdeg(atan2_mdeg(py - sp.y, px - sp.x)));
                    }
                }
                if (hidden_enemy_holds && dist_pt(sp.x, sp.y, crown_x, crown_y) <= 125000)
                    cdirs.push_back(norm_mdeg(atan2_mdeg(crown_y - sp.y, crown_x - sp.x)));
                for (i64 d : cdirs) {
                    Game::LaserBeam beam(sp.x, sp.y, my_rad, d);
                    i64 sc = 0; int hits = 0;
                    for (int p = 0; p < 6; ++p) {
                        if (p / 2 == team_idx || !u[p].alive || !u[p].visible) continue;
                        auto [px, py] = predict_enemy(p, u[p], 14);
                        if (beam.contains(px, py, body_radius(los[p].body) + 1000)) {
                            ++hits; sc += 35000 + enemy_priority(p, u[p], pub_holder, scores, left, u) / 2;
                            if (u[p].stun_t > 6 || u[p].windup_t > 5) sc += 30000;
                        }
                    }
                    if (hidden_enemy_holds && beam.contains(crown_x, crown_y, 1500)) { ++hits; sc += 70000; }
                    if (hits >= 2) sc += 55000;
                    if (sc > best_sc) { best_sc = sc; best_dir = d; }
                }
                if (best_dir >= 0 && best_sc >= 75000) return {ACT_ULT, best_dir, 0, 0, msg_out, true};
            } else if (lo.ult_s == ULT_DEATH && !in_mortar) {
                int best_tg = -1; i64 best_sc = 0;
                for (int p = 0; p < 6; ++p) {
                    if (p / 2 == team_idx || !u[p].alive || !u[p].visible) continue;
                    if (u[p].ult_target_cd[ULT_DEATH] > 0 || los[p].move_s == MOVE_STEALTH) continue;
                    i64 d = dist_pt(sp.x, sp.y, u[p].x, u[p].y);
                    if (d > 78000) continue;
                    i64 sc = enemy_priority(p, u[p], pub_holder, scores, left, u) - d / 5;
                    if (u[p].hp + u[p].shield <= (p == pub_holder ? 10400 : 13000)) sc += 55000;
                    if (sc > best_sc) { best_sc = sc; best_tg = p; }
                }
                if (best_tg >= 0 && best_sc >= 45000) return {ACT_ULT, best_tg, 0, 0, msg_out, true};
            }
        }

        // --- C. Weapon Skills (Pop Empowered Blade for +25% speed + 55 dmg + lifesteal + stun!) ---
        if (sp.cd_skill == 0) {
            if (lo.main_w == WEP_BLADE && sp.empower_blade_t == 0 && sp.cd_main <= 14) {
                bool near_e = hidden_enemy_holds && dist_pt(sp.x, sp.y, crown_x, crown_y) <= 24000;
                for (int p = 0; p < 6 && !near_e; ++p) {
                    if (p / 2 != team_idx && u[p].alive && u[p].visible && dist_pt(sp.x, sp.y, u[p].x, u[p].y) <= 24000)
                        near_e = true;
                }
                if (near_e) return {ACT_SKILL, 0, 0, 0, msg_out, true};
            } else if (lo.main_w == WEP_ENERGY && sp.overload_t == 0 && sp.cd_main <= 6) {
                bool los_e = hidden_enemy_holds && dist_pt(sp.x, sp.y, crown_x, crown_y) <= 46000 && nav.shot_clear(sp.x, sp.y, crown_x, crown_y, 500);
                for (int p = 0; p < 6 && !los_e; ++p) {
                    if (p / 2 != team_idx && u[p].alive && u[p].visible && dist_pt(sp.x, sp.y, u[p].x, u[p].y) <= 45000 &&
                        nav.shot_clear(sp.x, sp.y, u[p].x, u[p].y, 500)) los_e = true;
                }
                if (los_e) return {ACT_SKILL, 0, 0, 0, msg_out, true};
            } else if (lo.main_w == WEP_SNIPER && sp.double_ready_t == 0 && sp.cd_main <= 6) {
                bool los_e = false;
                for (int p = 0; p < 6; ++p)
                    if (p / 2 != team_idx && u[p].alive && u[p].visible && dist_pt(sp.x, sp.y, u[p].x, u[p].y) <= 76000 &&
                        nav.shot_clear(sp.x, sp.y, u[p].x, u[p].y, 400)) { los_e = true; break; }
                if (los_e) return {ACT_SKILL, 0, 0, 0, msg_out, true};
            }
        }

        // --- D. Weapons (Prioritize Blade at close range even on Energy/Blade!) ---
        if (sp.cd_gcd == 0) {
            auto try_wep = [&](bool is_main) -> Action {
                int w = is_main ? lo.main_w : lo.sub_w;
                i64 cd = is_main ? sp.cd_main : sp.cd_sub;
                if (cd > 0) return {ACT_NONE, 0, 0, 0, msg_out, false};
                i64 act_k = is_main ? ACT_PRIMARY : ACT_SECONDARY;

                if (w == WEP_BLADE) {
                    int best_e = -1; i64 best_sc = -INF64, best_dir = 0;
                    for (int p = 0; p < 6; ++p) {
                        if (p / 2 == team_idx || !u[p].alive || !u[p].visible || u[p].invuln_t > 6) continue;
                        i64 d0 = dist_pt(sp.x, sp.y, u[p].x, u[p].y);
                        i64 close_d = imin(2100LL, sp.speed * 2);
                        i64 reach = 6000 + my_rad + body_radius(los[p].body) + close_d;
                        if (d0 > reach + 3200) continue; // prevent 15000+ range whiffs!
                        auto [px, py] = predict_enemy(p, u[p], 6);
                        i64 d = dist_pt(sp.x, sp.y, px, py);
                        if (d > reach && d0 > 6000 + my_rad + body_radius(los[p].body) + 800) continue;
                        if (NavGrid::segment_hits_wall(cfg, sp.x, sp.y, px, py, 200)) continue;
                        i64 td = norm_mdeg(atan2_mdeg(py - sp.y, px - sp.x));
                        bool defl = (u[p].deflect_t > 6 && iabs(angle_diff_mdeg(u[p].deflect_dir, norm_mdeg(td + 180000))) <= 75000);
                        bool backstab = (u[p].shield == 0 && iabs(angle_diff_mdeg(u[p].dir, td)) <= 60000);
                        i64 sc = 65000 + enemy_priority(p, u[p], pub_holder, scores, left, u) - d - (defl ? 85000 : 0) + (backstab ? 22000 : 0);
                        if (sc > best_sc) { best_sc = sc; best_e = p; best_dir = td; }
                    }
                    if (best_e >= 0 && best_sc > 0) return {act_k, best_dir, 1000, 0, msg_out, true};
                    if (hidden_enemy_holds && dist_pt(sp.x, sp.y, crown_x, crown_y) <= 6000 + my_rad + 1400) {
                        return {act_k, norm_mdeg(atan2_mdeg(crown_y - sp.y, crown_x - sp.x)), 1000, 0, msg_out, true};
                    }
                    return {ACT_NONE, 0, 0, 0, msg_out, false};
                }

                if (w == WEP_ENERGY) {
                    int best_e = -1; i64 best_sc = -INF64, best_dir = 0;
                    for (int p = 0; p < 6; ++p) {
                        if (p / 2 == team_idx || !u[p].alive || !u[p].visible) continue;
                        i64 d0 = dist_pt(sp.x, sp.y, u[p].x, u[p].y);
                        if (d0 > 50500) continue;
                        i64 flight = d0 / 2000;
                        auto [px, py] = predict_enemy(p, u[p], 3 + flight);
                        flight = dist_pt(sp.x, sp.y, px, py) / 2000;
                        std::tie(px, py) = predict_enemy(p, u[p], 3 + flight);
                        i64 d = dist_pt(sp.x, sp.y, px, py);
                        i64 max_eff = 50000 + my_rad + body_radius(los[p].body) - 2200;
                        if (d > max_eff) continue;
                        if (!nav.shot_clear(sp.x, sp.y, px, py, 500)) continue;
                        i64 td = norm_mdeg(atan2_mdeg(py - sp.y, px - sp.x));
                        bool defl = (u[p].deflect_t > 3 + flight && iabs(angle_diff_mdeg(u[p].deflect_dir, norm_mdeg(td + 180000))) <= 78000);
                        if (defl || u[p].invuln_t > 3 + flight) continue;
                        i64 sc = 60000 + enemy_priority(p, u[p], pub_holder, scores, left, u) - d;
                        if (sc > best_sc) { best_sc = sc; best_e = p; best_dir = td; }
                    }
                    if (best_e >= 0) return {act_k, best_dir, 0, 0, msg_out, true};
                    if (hidden_enemy_holds) {
                        i64 d0 = dist_pt(sp.x, sp.y, crown_x, crown_y);
                        if (d0 <= 46000) {
                            i64 lt = 3 + d0 / 2000;
                            i64 px = crown_x + crown_vx * imin(14LL, lt);
                            i64 py = crown_y + crown_vy * imin(14LL, lt);
                            if (dist_pt(sp.x, sp.y, px, py) <= 48500 && nav.shot_clear(sp.x, sp.y, px, py, 500)) {
                                return {act_k, norm_mdeg(atan2_mdeg(py - sp.y, px - sp.x)), 0, 0, msg_out, true};
                            }
                        }
                    }
                    return {ACT_NONE, 0, 0, 0, msg_out, false};
                }

                if (w == WEP_SNIPER) {
                    if (m_state == 2 && mr > 0 && mortar_impact_t - t_now <= 42 && dist_pt(sp.x, sp.y, mx, my) <= mr + 1000)
                        return {ACT_NONE, 0, 0, 0, msg_out, false};
                    int best_e = -1; i64 best_sc = -INF64, best_dir = 0;
                    for (int p = 0; p < 6; ++p) {
                        if (p / 2 == team_idx || !u[p].alive || !u[p].visible || u[p].invuln_t > 12) continue;
                        i64 d0 = dist_pt(sp.x, sp.y, u[p].x, u[p].y);
                        if (d0 > 78000 || (los[p].main_w == WEP_BLADE && d0 < 13000 && !is_main)) continue;
                        auto [px, py] = predict_enemy(p, u[p], 13);
                        i64 d = dist_pt(sp.x, sp.y, px, py);
                        if (d > 78000 || !nav.shot_clear(sp.x, sp.y, px, py, 400)) continue;
                        i64 td = norm_mdeg(atan2_mdeg(py - sp.y, px - sp.x));
                        i64 sc = 60000 + enemy_priority(p, u[p], pub_holder, scores, left, u) - d / 2;
                        if (sc > best_sc) { best_sc = sc; best_e = p; best_dir = td; }
                    }
                    if (best_e >= 0) return {act_k, best_dir, 0, 0, msg_out, true};
                }
                return {ACT_NONE, 0, 0, 0, msg_out, false};
            };

            // On Energy/Blade, if an enemy is ALREADY inside Blade reach, prioritize 35-dmg Sub Blade over 10-dmg Energy!
            if (lo.main_w == WEP_ENERGY && lo.sub_w == WEP_BLADE && sp.cd_sub == 0) {
                Action sb = try_wep(false);
                if (sb.ok && sb.kind != ACT_NONE) return sb;
            }
            Action a = try_wep(true);
            if (a.ok && a.kind != ACT_NONE) return a;
            a = try_wep(false);
            if (a.ok && a.kind != ACT_NONE) return a;
        }
        return {ACT_NONE, 0, 0, 0, msg_out, false};
    }

    std::pair<i64, i64> choose_kite_spot(const SelfPred& sp, const UnitObs u[6],
                                         int boost_on, i64 boost_tmr, i64 bx, i64 by,
                                         int m_state, i64 mx, i64 my, i64 mr) const {
        const i64 rad = body_radius(los[abs_slot].body);
        std::vector<std::pair<i64, i64>> pts;
        for (const auto& gr : cfg.lake.grass) pts.push_back({gr.x, gr.y});
        if (boost_on || boost_tmr <= 40) pts.push_back({bx, by});
        for (int k = 0; k < 12; ++k) {
            i64 a = k * 30000;
            pts.push_back({tdiv(58000 * cos_mdeg(a), TRIG_SCALE), tdiv(58000 * sin_mdeg(a), TRIG_SCALE)});
        }
        for (int k = 0; k < 6; ++k) {
            i64 a = k * 60000 + 30000;
            pts.push_back({tdiv(14500 * cos_mdeg(a), TRIG_SCALE), tdiv(14500 * sin_mdeg(a), TRIG_SCALE)});
        }

        i64 best_x = sp.x, best_y = sp.y, best_sc = -INF64;
        for (auto [gx, gy] : pts) {
            if (!nav.point_legal(gx, gy, rad + 200, false, false)) continue;
            if (m_state == 2 && mr > 0 && dist_pt(gx, gy, mx, my) <= mr + 3000) continue;
            i64 min_ed = INF64, enemy_threat = 0;
            for (int p = 0; p < 6; ++p) {
                if (p / 2 == team_idx || !u[p].alive || !u[p].visible) continue;
                i64 ed = dist_pt(gx, gy, u[p].x, u[p].y);
                min_ed = imin(min_ed, ed);
                if (ed < 48000) enemy_threat += (48000 - ed) * (los[p].main_w == WEP_BLADE ? 2 : 1);
            }
            i64 my_d = dist_pt(sp.x, sp.y, gx, gy);
            i64 sc = imin(min_ed, 68000LL) * 3 - enemy_threat * 2 - my_d / 2;
            if (cfg.lake.bush(gx, gy) >= 0 && min_ed >= 26000) sc += 28000;
            if (u[mate_slot].alive) {
                i64 md = dist_pt(gx, gy, u[mate_slot].x, u[mate_slot].y);
                if (md <= 34000) sc += 18000;
                if (los[mate_slot].ult_s == ULT_BLESS && u[mate_slot].sp >= 8000 && md <= 54000) sc += 24000;
                if (los[mate_slot].def_s == DEF_SHIELD && u[mate_slot].cd_def <= 50 && md <= 26000) sc += 16000;
            }
            if ((boost_on || boost_tmr <= 25) && gx == bx && gy == by && min_ed >= 20000) sc += 55000;
            if (sc > best_sc) { best_sc = sc; best_x = gx; best_y = gy; }
        }
        return {best_x, best_y};
    }

    Action decide_tick(i64 t_now, i64 left, const i64 scores[3], const UnitObs u[6],
                       const std::vector<ProjObs>& projs,
                       i64 crown_x, i64 crown_y, int pub_holder,
                       int m_state, i64 m_hp, i64 m_cd, i64 m_x, i64 m_y, i64 m_r,
                       int boost_on, i64 boost_tmr, i64 bx, i64 by) {
        (void)left;
        const UnitObs& me = u[abs_slot];
        if (!me.alive) return {ACT_NONE, 0, 0, 0, 0, true};

        const Loadout& lo = los[abs_slot];
        const i64 rad = body_radius(lo.body);
        const bool i_hold = (pub_holder == abs_slot);
        const bool mate_holds = (pub_holder == mate_slot) || (pub_holder == -1 && u[mate_slot].alive && u[mate_slot].msg == 1);
        const bool our_team_holds = (i_hold || mate_holds || inferred_holder_team == team_idx);
        const bool crown_on_ground = (pub_holder == -1 && inferred_holder_team == -1 && !mate_holds);
        const SelfPred sp = predict_self_3ticks(u, i_hold);
        // Team4 msg protocol: 1=I hold Crown, 2=mate holds Crown, 3=contest Crown/Boost, 10+p=focus enemy p!
        i64 msg_out = i_hold ? 1 : (mate_holds ? 2 : 3);
        if (me.windup_kind == 8 && me.windup_t > 0 && me.windup_arg0 >= 0 && me.windup_arg0 < 6) {
            msg_out = 10 + me.windup_arg0;
        } else if (!i_hold) {
            int focus_e = -1; i64 best_fd = 17000;
            for (int p = 0; p < 6; ++p) {
                if (p / 2 == team_idx || !u[p].alive || !u[p].visible) continue;
                i64 d = dist_pt(sp.x, sp.y, u[p].x, u[p].y);
                if (p == pub_holder && d <= 26000) { focus_e = p; break; }
                if (d < best_fd) { best_fd = d; focus_e = p; }
            }
            if (focus_e >= 0) msg_out = 10 + focus_e;
        }

        // 2. Urgent Mortar escape! (Use Haste if slowed/trapped!)
        if (m_state == 2 && m_r > 0 && mortar_impact_t - (t_now + 3) <= 36 && mortar_impact_t - (t_now + 3) >= -1 &&
            dist_pt(sp.x, sp.y, m_x, m_y) <= m_r + 1200 && sp.laser_t == 0) {
            if (lo.move_s == MOVE_HASTE && sp.cd_move == 0 && sp.haste_t == 0 &&
                (me.slow_t > 0 || dist_pt(sp.x, sp.y, m_x, m_y) <= m_r - 6000)) {
                return {ACT_MOVE_SKILL, 0, 0, 0, msg_out, true};
            }
            i64 out_dir = (sp.x == m_x && sp.y == m_y) ? norm_mdeg(atan2_mdeg(-m_y, -m_x))
                                                       : norm_mdeg(atan2_mdeg(sp.y - m_y, sp.x - m_x));
            i64 gx = m_x + tdiv((m_r + 5000) * cos_mdeg(out_dir), TRIG_SCALE);
            i64 gy = m_y + tdiv((m_r + 5000) * sin_mdeg(out_dir), TRIG_SCALE);
            return move_towards_safely(sp, gx, gy, t_now, u, projs, m_state, m_x, m_y, m_r, msg_out, true);
        }

        // 3. Fire Mortar if right next to it, alive, ready, and strong target!
        if (cfg.lake.on && cfg.lake.mortar && m_hp > 0 && m_cd <= 3 && sp.windup_t == 0 && sp.laser_t == 0 && sp.recovery_t == 0 &&
            dist2_pt(sp.x, sp.y, cfg.lake.mx, cfg.lake.my) <= 5200LL * 5200LL) {
            i64 tx = 0, ty = 0, best_msc = 0;
            auto score_m = [&](i64 cx, i64 cy) {
                if (!NavGrid::inside_hex(cfg, cx, cy, 500)) return -INF64;
                i64 sc = 0;
                for (int p = 0; p < 6; ++p) {
                    if (!u[p].alive || !u[p].visible) continue;
                    i64 d = dist_pt(cx, cy, u[p].x, u[p].y);
                    if (d > 24000) continue;
                    if (p / 2 == team_idx) sc -= (p == pub_holder ? 220000 : 80000);
                    else sc += (p == pub_holder ? 75000 : 35000) + (25000 - d);
                }
                if (pub_holder == -1 && inferred_holder_team >= 0 && inferred_holder_team != team_idx &&
                    dist_pt(cx, cy, crown_x, crown_y) <= 22000) sc += 70000;
                return sc;
            };
            for (int p = 0; p < 6; ++p) {
                if (p / 2 == team_idx || !u[p].alive || !u[p].visible) continue;
                auto [px, py] = predict_enemy(p, u[p], 16);
                i64 sc = score_m(px, py);
                if (sc > best_msc) { best_msc = sc; tx = px; ty = py; }
            }
            if (pub_holder == -1 && inferred_holder_team >= 0 && inferred_holder_team != team_idx) {
                i64 sc = score_m(crown_x, crown_y);
                if (sc > best_msc) { best_msc = sc; tx = crown_x; ty = crown_y; }
            }
            if (best_msc >= 45000) return {9, 2, tx, ty, msg_out, true};
        }

        // 4. Opening Crown Rush (t < 105): Haste at t=0 + Empowered Blade at t>=34 (+75% = 1312 speed!) straight over shortest bridge to (0,0)!
        if (t_now < 105 && crown_on_ground && dist_pt(crown_x, crown_y, 0, 0) < 3000) {
            i64 d_cr = dist_pt(sp.x, sp.y, crown_x, crown_y);
            if (lo.move_s == MOVE_HASTE && sp.cd_move == 0 && sp.haste_t == 0 && me.spawn_haste_t == 0 && d_cr > 8000) {
                return {ACT_MOVE_SKILL, 0, 0, 0, msg_out, true};
            }
            if (lo.main_w == WEP_BLADE && sp.cd_skill == 0 && sp.empower_blade_t == 0 && t_now >= 34 && d_cr <= 72000 && d_cr > 3000) {
                return {ACT_SKILL, 0, 0, 0, msg_out, true};
            }
            // Keep sprinting nonstop onto (0,0) without stopping early to slash!
            if (d_cr > (slot_in_team == 0 ? 2200 : 12000)) {
                return move_towards_safely(sp, crown_x, crown_y, t_now, u, projs, m_state, m_x, m_y, m_r, msg_out, false);
            }
        }

        // 1. Defensive survival / Shield / Deflect / Stealth counter (AFTER opening sprint check so Seat 0 doesn't stall at t=59!)
        if (sp.windup_t == 0 && sp.laser_t == 0 && sp.double_fire_cd == 0) {
            Action da = try_defense(sp, u, projs, pub_holder, msg_out);
            if (da.ok && da.kind != ACT_NONE) return da;
        }

        // 5. Combat actions!
        //    When holding Crown, fight back normally when healthy (20% DR + 20% CD + Shield + +30 HP kill heal!),
        //    and focus on pure escape ONLY when low HP (< 46%, or < 56% when comfortably leading late!)
        i64 min_ed = INF64;
        bool easy_finish_in_reach = false;
        for (int p = 0; p < 6; ++p) {
            if (p / 2 != team_idx && u[p].alive && u[p].visible) {
                i64 d = dist_pt(sp.x, sp.y, u[p].x, u[p].y);
                min_ed = imin(min_ed, d);
                if (d <= 8500 && u[p].hp + u[p].shield <= 4800) easy_finish_in_reach = true;
            }
        }
        bool bush_stealth_hold = (i_hold && cfg.lake.bush(sp.x, sp.y) >= 0 && min_ed > 22000);
        bool holder_flee_only = (i_hold && !easy_finish_in_reach && me.bless_t <= 8 &&
                                 me.hp * 100 < me.max_hp * 46 && min_ed < 28000 &&
                                 sp.windup_t == 0 && sp.laser_t == 0 && sp.double_fire_cd == 0);
        bool preserve_haste = (me.spawn_haste_t > 4 && min_ed > 40000 && dist_pt(sp.x, sp.y, crown_x, crown_y) > 22000);
        if (!bush_stealth_hold && !holder_flee_only && (!preserve_haste || sp.windup_t > 0 || sp.laser_t > 0 || sp.double_fire_cd > 0)) {
            Action c = try_combat(sp, t_now, left, u, scores, crown_x, crown_y, pub_holder, m_state, m_x, m_y, m_r, msg_out);
            if (c.ok && c.kind != ACT_NONE) return c;
        }

        // 6. Proactive MOVE_HASTE & Empowered Blade (+25% speed!) mobility triggers!
        if (sp.windup_t == 0 && sp.laser_t == 0 && sp.recovery_t == 0) {
            if (lo.move_s == MOVE_HASTE && sp.cd_move == 0 && sp.haste_t == 0 && me.spawn_haste_t <= 5) {
                bool want_haste = false;
                if (crown_on_ground && dist_pt(sp.x, sp.y, crown_x, crown_y) >= 8000) want_haste = true;
                else if (i_hold && (min_ed <= 36000 || me.slow_t > 0)) want_haste = true;
                else if ((boost_on || boost_tmr <= 40) && dist_pt(sp.x, sp.y, bx, by) <= 52000 && dist_pt(sp.x, sp.y, bx, by) >= 6000) want_haste = true;
                else if (!our_team_holds && dist_pt(sp.x, sp.y, crown_x, crown_y) >= 10000 && dist_pt(sp.x, sp.y, crown_x, crown_y) <= 60000) want_haste = true;
                else if (me.slow_t >= 12 && min_ed <= 32000) want_haste = true;
                if (want_haste) return {ACT_MOVE_SKILL, 0, 0, 0, msg_out, true};
            }
            if (lo.main_w == WEP_BLADE && sp.cd_skill == 0 && sp.empower_blade_t == 0 && !bush_stealth_hold) {
                bool want_emp = false;
                if (i_hold && (min_ed <= 45000 || me.slow_t > 0)) want_emp = true;
                else if (crown_on_ground && dist_pt(sp.x, sp.y, crown_x, crown_y) >= 10000) want_emp = true;
                else if ((boost_on || boost_tmr <= 40) && dist_pt(sp.x, sp.y, bx, by) <= 56000) want_emp = true;
                else if (!our_team_holds && dist_pt(sp.x, sp.y, crown_x, crown_y) <= 54000) want_emp = true;
                else if (min_ed <= 28000) want_emp = true;
                if (want_emp) return {ACT_SKILL, 0, 0, 0, msg_out, true};
            }
        }

        // 7. Role-Based Movement & Objectives!

        // A. Crown ON THE GROUND -> Grab for +25!
        if (crown_on_ground) {
            i64 my_cd = dist_pt(sp.x, sp.y, crown_x, crown_y);
            i64 mate_cd = u[mate_slot].alive ? dist_pt(u[mate_slot].x, u[mate_slot].y, crown_x, crown_y) : INF64;
            if (lo.move_s == MOVE_DASH && sp.cd_move == 0 && my_cd <= 9000 && my_cd >= 2200) {
                i64 dd = norm_mdeg(atan2_mdeg(crown_y - sp.y, crown_x - sp.x));
                i64 nx = sp.x + tdiv(6000 * cos_mdeg(dd), TRIG_SCALE);
                i64 ny = sp.y + tdiv(6000 * sin_mdeg(dd), TRIG_SCALE);
                if (nav.seg_dash_clear(sp.x, sp.y, nx, ny, rad)) return {ACT_MOVE_SKILL, dd, 0, 0, msg_out, true};
            }
            if (my_cd <= mate_cd + 10000 || slot_in_team == 0) {
                return move_towards_safely(sp, crown_x, crown_y, t_now, u, projs, m_state, m_x, m_y, m_r, msg_out, true);
            }
        }

        // B. I AM THE CROWN HOLDER -> High-speed Kiting + Aggressive Chaser Deletion (+30 HP kill heal + 20% DR + 20% CD!)
        // B. I AM THE CROWN HOLDER -> Aggressive Chaser Deletion (+30 HP kill heal + Bless berserker!)
        if (i_hold) {
            if (lo.main_w == WEP_BLADE && (sp.cd_main <= 8 || sp.cd_sub <= 8) &&
                (me.bless_t > 8 || me.hp * 100 >= me.max_hp * 52 || me.shield >= 1800)) {
                int near_cnt = 0, easy_e = -1; i64 best_sc = -INF64;
                for (int p = 0; p < 6; ++p) {
                    if (p / 2 == team_idx || !u[p].alive || !u[p].visible) continue;
                    i64 d = dist_pt(sp.x, sp.y, u[p].x, u[p].y);
                    if (d <= 24000) ++near_cnt;
                    i64 ehp = u[p].hp + u[p].shield;
                    bool killable = (me.bless_t > 8) || (ehp <= (sp.empower_blade_t > 0 ? 8500 : 6200)) || (u[p].stun_t > 6 && ehp <= 9000);
                    if (d <= (me.bless_t > 8 ? 22000 : 16500) && killable) {
                        i64 sc = 40000 - d - ehp * 2;
                        if (sc > best_sc) { best_sc = sc; easy_e = p; }
                    }
                }
                if (easy_e >= 0 && (me.bless_t > 8 || near_cnt <= 2 || me.hp + me.shield >= 6500)) {
                    return move_towards_safely(sp, u[easy_e].x, u[easy_e].y, t_now, u, projs, m_state, m_x, m_y, m_r, msg_out, false);
                }
            }
            auto [kx, ky] = choose_kite_spot(sp, u, boost_on, boost_tmr, bx, by, m_state, m_x, m_y, m_r);
            return move_towards_safely(sp, kx, ky, t_now, u, projs, m_state, m_x, m_y, m_r, msg_out, true);
        }

        // C. Center Boost Opportunity (t=900, 1500, 2100, 2700 -> FULL CD RESET + 6s/3s +50% HASTE!)
        if ((boost_on || boost_tmr <= 42) && dist_pt(sp.x, sp.y, bx, by) <= 56000) {
            return move_towards_safely(sp, bx, by, t_now, u, projs, m_state, m_x, m_y, m_r, msg_out, false);
        }

        // D. Teammate Holds Crown -> Peel chasers & control Mortar / Boost!
        if (our_team_holds && u[mate_slot].alive) {
            int chaser = -1; i64 chaser_d = 46000;
            for (int p = 0; p < 6; ++p) {
                if (p / 2 == team_idx || !u[p].alive || !u[p].visible) continue;
                i64 d = dist_pt(u[mate_slot].x, u[mate_slot].y, u[p].x, u[p].y);
                if (d < chaser_d) { chaser_d = d; chaser = p; }
            }
            if (chaser >= 0) {
                if (lo.main_w == WEP_BLADE || u[chaser].hp + u[chaser].shield <= 5000) {
                    return move_towards_safely(sp, u[chaser].x, u[chaser].y, t_now, u, projs, m_state, m_x, m_y, m_r, msg_out, true);
                }
                i64 mx_mid = (u[mate_slot].x * 2 + u[chaser].x) / 3;
                i64 my_mid = (u[mate_slot].y * 2 + u[chaser].y) / 3;
                if (!nav.point_legal(mx_mid, my_mid, rad, false, false)) { mx_mid = u[mate_slot].x; my_mid = u[mate_slot].y; }
                return move_towards_safely(sp, mx_mid, my_mid, t_now, u, projs, m_state, m_x, m_y, m_r, msg_out, true);
            }
            if (cfg.lake.on && cfg.lake.mortar && m_hp > 0 && m_cd <= 25 && dist_pt(sp.x, sp.y, cfg.lake.mx, cfg.lake.my) <= 30000) {
                return move_towards_safely(sp, cfg.lake.mx, cfg.lake.my, t_now, u, projs, m_state, m_x, m_y, m_r, msg_out, false);
            }
            return move_towards_safely(sp, u[mate_slot].x, u[mate_slot].y, t_now, u, projs, m_state, m_x, m_y, m_r, msg_out, false);
        }

        // E. Enemy Holds Crown -> Hunt Crown Holder & Snipe Low-HP Kills!
        i64 tx = crown_x, ty = crown_y;
        i64 d_holder = dist_pt(sp.x, sp.y, tx, ty);

        // Opportunistic nearby kill (+10 pts + SP!)
        for (int p = 0; p < 6; ++p) {
            if (p / 2 != team_idx && u[p].alive && u[p].visible && u[p].hp + u[p].shield <= 4200) {
                i64 d = dist_pt(sp.x, sp.y, u[p].x, u[p].y);
                if (d < 22000 && d < d_holder - 6000) { tx = u[p].x; ty = u[p].y; d_holder = d; }
            }
        }

        if (lo.main_w == WEP_BLADE) {
            return move_towards_safely(sp, tx, ty, t_now, u, projs, m_state, m_x, m_y, m_r, msg_out, true);
        } else {
            // Energy/Blade: if target is low HP (<= 4500) and Blade ready, rush in for 35-dmg Blade finish!
            if (lo.sub_w == WEP_BLADE && sp.cd_sub <= 6 && pub_holder >= 0 && u[pub_holder].hp + u[pub_holder].shield <= 4800 && d_holder <= 22000) {
                return move_towards_safely(sp, tx, ty, t_now, u, projs, m_state, m_x, m_y, m_r, msg_out, true);
            }
            // Kite healthy enemy blades while keeping Energy range (~260-360 grids)!
            for (int p = 0; p < 6; ++p) {
                if (p / 2 != team_idx && u[p].alive && u[p].visible && los[p].main_w == WEP_BLADE && u[p].hp > 4200) {
                    i64 d = dist_pt(sp.x, sp.y, u[p].x, u[p].y);
                    if (d < 15000 && (sp.cd_sub > 10 || me.hp * 100 < me.max_hp * 60)) {
                        i64 away = norm_mdeg(atan2_mdeg(sp.y - u[p].y, sp.x - u[p].x));
                        return move_towards_safely(sp, sp.x + tdiv(20000 * cos_mdeg(away), TRIG_SCALE),
                                                   sp.y + tdiv(20000 * sin_mdeg(away), TRIG_SCALE),
                                                   t_now, u, projs, m_state, m_x, m_y, m_r, msg_out, true);
                    }
                }
            }
            if (d_holder < 21000 && nav.shot_clear(sp.x, sp.y, tx, ty, 500) && (lo.sub_w != WEP_BLADE || sp.cd_sub > 8)) {
                i64 away = norm_mdeg(atan2_mdeg(sp.y - ty, sp.x - tx));
                i64 strafe = norm_mdeg(away + ((t_now / 25) % 2 ? 65000 : -65000));
                return move_towards_safely(sp, sp.x + tdiv(14000 * cos_mdeg(strafe), TRIG_SCALE),
                                           sp.y + tdiv(14000 * sin_mdeg(strafe), TRIG_SCALE),
                                           t_now, u, projs, m_state, m_x, m_y, m_r, msg_out, true);
            }
            return move_towards_safely(sp, tx, ty, t_now, u, projs, m_state, m_x, m_y, m_r, msg_out, true);
        }
    }

    int run() {
        {
            std::istringstream iss(next_line());
            iss >> cfg.steps >> cfg.hex_r >> cfg.hex_h >> cfg.spawn_r
                >> cfg.zone_x >> cfg.zone_y >> cfg.zone_r
                >> cfg.hp_item_x >> cfg.sp_item_x >> cfg.item_r;
        }
        int n_teams = 3, n_active = 6, coord_mode = 1;
        i64 step_ms = 10, first_ms = 1000;
        {
            std::istringstream iss(next_line());
            iss >> team_idx >> slot_in_team >> abs_slot >> n_teams >> n_active >> step_ms >> first_ms >> coord_mode;
        }
        mate_slot = abs_slot ^ 1;
        next_line();

        size_t n_walls = 0, n_waters = 0;
        {
            std::istringstream iss(next_line());
            iss >> n_walls >> n_waters;
        }
        cfg.walls.resize(n_walls);
        cfg.waters.resize(n_waters);
        for (size_t i = 0; i < n_walls; ++i) {
            std::istringstream iss(next_line());
            iss >> cfg.walls[i].x0 >> cfg.walls[i].y0 >> cfg.walls[i].x1 >> cfg.walls[i].y1;
        }
        for (size_t i = 0; i < n_waters; ++i) {
            std::istringstream iss(next_line());
            iss >> cfg.waters[i].x0 >> cfg.waters[i].y0 >> cfg.waters[i].x1 >> cfg.waters[i].y1;
        }

        cfg.crown = true;
        size_t n_map_ext = 0;
        {
            std::istringstream iss(next_line());
            iss >> n_map_ext;
        }
        std::vector<std::string> map_ext(n_map_ext);
        for (size_t i = 0; i < n_map_ext; ++i) map_ext[i] = next_line();

        for (size_t i = 0; i < map_ext.size(); ++i) {
            std::istringstream iss(map_ext[i]);
            std::string tag;
            iss >> tag;
            if (tag == "LAKE") {
                i64 a0 = 90000, a1 = 210000, a2 = 330000;
                iss >> cfg.lake.cx >> cfg.lake.cy >> cfg.lake.inner >> cfg.lake.outer >> cfg.lake.bridge_half
                    >> a0 >> a1 >> a2;
                cfg.lake.on = true;
                cfg.lake.bridges(a0, a1, a2);
            } else if (tag == "GATES") {
                size_t cnt = 0; iss >> cnt;
                cfg.crown_gates.clear();
                for (size_t k = 0; k < cnt && i + 1 < map_ext.size(); ++k) {
                    std::istringstream gs(map_ext[++i]);
                    i64 gx = 0, gy = 0, gr = 0; int po = 0;
                    gs >> gx >> gy >> gr >> po;
                    cfg.crown_gates.push_back({gx, gy, gr, po != 0});
                }
            } else if (tag == "GRASS") {
                size_t cnt = 0; iss >> cnt;
                cfg.lake.grass.clear();
                for (size_t k = 0; k < cnt && i + 1 < map_ext.size(); ++k) {
                    std::istringstream gs(map_ext[++i]);
                    i64 gx = 0, gy = 0, rx = 0, ry = 0;
                    gs >> gx >> gy >> rx >> ry;
                    cfg.lake.grass.push_back({gx, gy, rx, ry});
                }
            } else if (tag == "MORTAR") {
                iss >> cfg.lake.mx >> cfg.lake.my >> mortar_radius >> mortar_flight >> mortar_lead;
                cfg.lake.mortar = true;
            } else if (tag == "BOOST_POS") {
                iss >> cfg.crown_boost_x >> cfg.crown_boost_y >> cfg.item_r >> cfg.crown_boost_first >> cfg.crown_boost_respawn;
                cfg.crown_boost_enabled = true;
            }
        }

        {
            std::istringstream iss(next_line());
            int nt_prev = 0; iss >> round_idx >> nt_prev;
            for (int k = 0; k < nt_prev && k < 3; ++k) iss >> prev_scores[k];
        }
        for (int i = 0; i < 6; ++i) {
            std::istringstream iss(next_line());
            iss >> prev_los[i].body >> prev_los[i].main_w >> prev_los[i].sub_w
                >> prev_los[i].move_s >> prev_los[i].def_s >> prev_los[i].ult_s;
        }

        Loadout init_lo = pick_initial_loadout();
        std::cout << init_lo.body << ' ' << init_lo.main_w << ' ' << init_lo.sub_w << ' '
                  << init_lo.move_s << ' ' << init_lo.def_s << ' ' << init_lo.ult_s << '\n' << std::flush;

        for (int i = 0; i < 6; ++i) {
            std::istringstream iss(next_line());
            iss >> init_los[i].body >> init_los[i].main_w >> init_los[i].sub_w
                >> init_los[i].move_s >> init_los[i].def_s >> init_los[i].ult_s;
        }
        std::cout << 0 << '\n' << std::flush;

        next_line();
        Loadout bp_lo = pick_bp_loadout();
        std::cout << bp_lo.body << ' ' << bp_lo.main_w << ' ' << bp_lo.sub_w << ' '
                  << bp_lo.move_s << ' ' << bp_lo.def_s << ' ' << bp_lo.ult_s << '\n' << std::flush;

        for (int i = 0; i < 6; ++i) {
            std::istringstream iss(next_line());
            iss >> los[i].body >> los[i].main_w >> los[i].sub_w
                >> los[i].move_s >> los[i].def_s >> los[i].ult_s;
        }

        nav.build(cfg, body_radius(los[abs_slot].body));

        std::string step_line;
        while (std::getline(std::cin, step_line)) {
            if (!step_line.empty() && step_line.back() == '\r') step_line.pop_back();
            if (step_line.empty()) continue;

            std::istringstream hdr(step_line);
            i64 t = 0, left = 0; int nt = 3;
            hdr >> t >> left >> nt;
            i64 scores[3] = {0, 0, 0};
            for (int i = 0; i < nt && i < 3; ++i) hdr >> scores[i];
            int zone_owner = -1, hp_on = 0, sp_on = 0;
            i64 zone_prog = 0, hp_tmr = 0, sp_tmr = 0;
            size_t n_projs = 0, n_ext = 0;
            hdr >> zone_owner >> zone_prog >> hp_on >> hp_tmr >> sp_on >> sp_tmr >> n_projs >> n_ext;

            UnitObs u[6]{};
            for (int i = 0; i < 6; ++i) {
                std::istringstream us(next_line());
                us >> u[i].vis_slot >> u[i].team >> u[i].visible >> u[i].alive >> u[i].x >> u[i].y >> u[i].dir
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
                std::istringstream ps(next_line());
                ps >> projs[i].kind >> projs[i].team >> projs[i].x >> projs[i].y
                   >> projs[i].vx >> projs[i].vy >> projs[i].radius >> projs[i].target_slot;
            }

            i64 crown_x = 0, crown_y = 0;
            int pub_holder = -1;
            i64 hold[3] = {0, 0, 0};
            int m_state = 0, m_owner = -1;
            i64 m_hp = 25000, m_cd = 0, m_x = 0, m_y = 0, m_r = 0;
            int boost_on = 0;
            i64 boost_tmr = 900, bx = 0, by = 0;

            for (size_t i = 0; i < n_ext; ++i) {
                std::string line = next_line();
                if (line.rfind("CROWN ", 0) == 0) {
                    std::istringstream cs(line.substr(6));
                    cs >> crown_x >> crown_y >> pub_holder >> hold[0] >> hold[1] >> hold[2];
                } else if (line.rfind("MORTAR ", 0) == 0) {
                    std::istringstream ms(line.substr(7));
                    ms >> m_state >> m_hp >> m_cd >> m_owner >> m_x >> m_y >> m_r;
                } else if (line.rfind("BOOST ", 0) == 0) {
                    std::istringstream bs(line.substr(6));
                    bs >> boost_on >> boost_tmr >> bx >> by;
                }
            }

            if (m_state == 2 && prev_mortar_state != 2) mortar_impact_t = t + mortar_flight;
            else if (m_state != 2) mortar_impact_t = -1000;
            prev_mortar_state = m_state;

            if (pub_holder >= 0 && pub_holder < 6) {
                inferred_holder_team = pub_holder / 2;
            } else {
                int inc_tm = -1;
                for (int tm = 0; tm < 3; ++tm) if (hold[tm] > prev_hold[tm]) { inc_tm = tm; break; }
                inferred_holder_team = inc_tm;
            }
            if (t > 0) {
                i64 cvx = crown_x - prev_crown_x, cvy = crown_y - prev_crown_y;
                if (cvx * cvx + cvy * cvy <= 2600LL * 2600LL) {
                    crown_vx = (crown_vx + cvx * 2) / 3;
                    crown_vy = (crown_vy + cvy * 2) / 3;
                } else { crown_vx = crown_vy = 0; }
            }
            prev_crown_x = crown_x; prev_crown_y = crown_y;
            for (int tm = 0; tm < 3; ++tm) prev_hold[tm] = hold[tm];

            for (int i = 0; i < 6; ++i) {
                if (u[i].alive && u[i].visible) {
                    i64 dt = t - utrack[i].last_t;
                    if (utrack[i].valid && dt > 0 && dt <= 3) {
                        i64 nvx = (u[i].x - utrack[i].x) / dt;
                        i64 nvy = (u[i].y - utrack[i].y) / dt;
                        if (nvx * nvx + nvy * nvy <= 2600LL * 2600LL) {
                            utrack[i].vx = (utrack[i].vx + nvx * 2) / 3;
                            utrack[i].vy = (utrack[i].vy + nvy * 2) / 3;
                        } else { utrack[i].vx = utrack[i].vy = 0; }
                    } else { utrack[i].vx = utrack[i].vy = 0; }
                    utrack[i].x = u[i].x; utrack[i].y = u[i].y; utrack[i].last_t = t; utrack[i].valid = true;
                } else {
                    utrack[i].valid = false; utrack[i].vx = utrack[i].vy = 0;
                }
            }

            if (!u[abs_slot].alive) {
                for (int k = 0; k < INPUT_DELAY; ++k) my_q[k] = Action{};
                my_q_head = 0;
            }

            Action act = decide_tick(t, left, scores, u, projs, crown_x, crown_y, pub_holder,
                                     m_state, m_hp, m_cd, m_x, m_y, m_r, boost_on, boost_tmr, bx, by);
            if (act.msg < 0 || act.msg > 255) act.msg = 0;
            my_q[my_q_head] = act;
            my_q_head = (my_q_head + 1) % INPUT_DELAY;

            std::cout << act.kind << ' ' << act.arg0 << ' ' << act.arg1 << ' '
                      << act.arg2 << ' ' << act.msg << '\n' << std::flush;
        }
        return 0;
    }
};

} // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);

    const auto header = next_line();
    std::string magic, mode;
    int proto = 0, rev = 0;
    {
        std::istringstream iss(header);
        if (!(iss >> magic >> proto >> mode >> rev)) return 0;
    }
    (void)proto; (void)rev; (void)mode;

    CrownBot bot;
    return bot.run();
}
