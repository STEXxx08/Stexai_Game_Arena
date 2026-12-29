// HexArena S2 Payload V3 Bot + Custom Turret AI (p3)
#include "hexarena.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <memory>
#include <queue>
#include <sstream>
#include <string>
#include <vector>

using namespace hexarena;

namespace {

constexpr i64 ACT_FACILITY = 9;
constexpr i64 ACT_REBUILD = 10;

static std::string next_line() {
    std::string ln;
    while (std::getline(std::cin, ln)) {
        if (!ln.empty() && ln.back() == '\r') ln.pop_back();
        if (!ln.empty()) return ln;
    }
    return {};
}

static i64 dist2(i64 x0, i64 y0, i64 x1, i64 y1) {
    const i64 dx = x1 - x0, dy = y1 - y0;
    return dx * dx + dy * dy;
}

static bool point_hits_ledge_buffer(const Config& cfg, i64 x, i64 y, i64 rad) {
    const i64 r2 = imax(1LL, rad) * imax(1LL, rad);
    for (const auto& e : cfg.payload.ledges) {
        if (NavGrid::seg_pt_dist2(e[0], e[1], e[2], e[3], x, y) < r2) return true;
    }
    return false;
}

// =========================================================================
// Turret AI (Defender perspective, independent per-deployment process)
// =========================================================================
struct TurretAI {
    struct Track {
        bool valid = false;
        i64 last_t = -100;
        i64 last_x = 0, last_y = 0;
        i64 vx = 0, vy = 0;
    };
    std::array<Track, 3> tracks{};
    i64 cur_heading = 0;
    bool heading_init = false;

    static bool seg_hits_wall_or_ledge(const turret::Observation& o, i64 x0, i64 y0, i64 x1, i64 y1, i64 rad) {
        for (const auto& w : o.walls) {
            if (NavGrid::segment_hits_rect(x0, y0, x1, y1, w[0] - rad, w[1] - rad, w[2] + rad, w[3] + rad))
                return true;
        }
        auto ori = [](i64 ax, i64 ay, i64 bx, i64 by, i64 cx, i64 cy) {
            return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
        };
        const i64 r2 = imax(1LL, rad) * imax(1LL, rad);
        for (const auto& e : o.ledges) {
            const i64 lx = e[0], ly = e[1], rx = e[2], ry = e[3], side = e[4];
            const i64 da = ori(lx, ly, rx, ry, x0, y0) * side;
            const i64 db = ori(lx, ly, rx, ry, x1, y1) * side;
            if (db >= da) continue;
            const i64 d0 = NavGrid::seg_pt_dist2(lx, ly, rx, ry, x0, y0);
            const i64 d1 = NavGrid::seg_pt_dist2(lx, ly, rx, ry, x1, y1);
            if (d0 < r2 && d1 >= d0 && ((da == 0) || (db == 0) || ((da > 0) == (db > 0)))) continue;
            if (da == db && d0 == d1) continue;
            if (((da > 0 && db <= 0) || (da < 0 && db >= 0)) &&
                ((ori(x0, y0, x1, y1, lx, ly) <= 0 && ori(x0, y0, x1, y1, rx, ry) >= 0) ||
                 (ori(x0, y0, x1, y1, lx, ly) >= 0 && ori(x0, y0, x1, y1, rx, ry) <= 0))) return true;
            if (std::min({d0, d1, NavGrid::seg_pt_dist2(x0, y0, x1, y1, lx, ly),
                          NavGrid::seg_pt_dist2(x0, y0, x1, y1, rx, ry)}) < r2) return true;
        }
        return false;
    }

    static bool cart_blocks(const turret::Observation& o, i64 x0, i64 y0, i64 x1, i64 y1, i64 rad) {
        const i64 reach = 3700 + rad;
        return Game::seg_circle_dist2(x0, y0, x1, y1, o.cart_x, o.cart_y) < reach * reach;
    }

    int operator()(const turret::Observation& o) {
        if (!heading_init) {
            cur_heading = norm_mdeg(atan2_mdeg(o.cart_y - o.y, o.cart_x - o.x));
            heading_init = true;
        }

        for (int i = 0; i < 3; ++i) {
            const auto& u = o.units[i];
            if (u.visible && u.hp > 0) {
                if (tracks[i].valid && tracks[i].last_t == o.t - 1) {
                    const i64 nvx = u.x - tracks[i].last_x;
                    const i64 nvy = u.y - tracks[i].last_y;
                    tracks[i].vx = (tracks[i].vx + nvx * 2) / 3;
                    tracks[i].vy = (tracks[i].vy + nvy * 2) / 3;
                } else {
                    tracks[i].vx = 0;
                    tracks[i].vy = 0;
                }
                tracks[i].valid = true;
                tracks[i].last_t = o.t;
                tracks[i].last_x = u.x;
                tracks[i].last_y = u.y;
            } else {
                tracks[i].valid = false;
                tracks[i].vx = tracks[i].vy = 0;
            }
        }

        const bool is_high = (o.burst == 3);
        const i64 speed = is_high ? SENTRY_HIGH_SPEED : 2000;
        const i64 rad = is_high ? SENTRY_HIGH_RADIUS : ENERGY_BOLT_RADIUS;
        const i64 range2 = 65000LL * 65000LL;

        int any_in_range = 0;
        int best_idx = -1;
        i64 best_score = -1000000000LL;
        i64 best_dir = cur_heading;

        int pre_idx = -1;
        i64 pre_dist2 = (1LL << 60);
        i64 pre_dir = cur_heading;

        for (int i = 0; i < 3; ++i) {
            const auto& u = o.units[i];
            if (!u.visible || u.hp <= 0 || u.spawn) continue;
            const i64 d2 = dist2(o.x, o.y, u.x, u.y);
            if (d2 < pre_dist2) {
                pre_dist2 = d2;
                pre_idx = i;
                pre_dir = norm_mdeg(atan2_mdeg(u.y - o.y, u.x - o.x));
            }
            if (d2 > range2) continue;
            ++any_in_range;
            if (u.invulnerable > 1) continue;

            const i64 d = isqrt(d2);
            const i64 dt = iclamp(tdiv(d, speed), 0LL, 28LL);
            i64 px = iclamp(u.x + tracks[i].vx * dt, -98000LL, 98000LL);
            i64 py = iclamp(u.y + tracks[i].vy * dt, -84000LL, 84000LL);
            if (seg_hits_wall_or_ledge(o, o.x, o.y, px, py, rad) ||
                (!is_high && cart_blocks(o, o.x, o.y, px, py, rad))) {
                const i64 hx = (u.x + px) / 2, hy = (u.y + py) / 2;
                if (!seg_hits_wall_or_ledge(o, o.x, o.y, hx, hy, rad) &&
                    (is_high || !cart_blocks(o, o.x, o.y, hx, hy, rad))) {
                    px = hx; py = hy;
                } else {
                    px = u.x; py = u.y;
                }
            }
            const i64 aim = norm_mdeg(atan2_mdeg(py - o.y, px - o.x));

            const i64 shot_end_x = o.x + tdiv(imin(65000LL, d + 3000) * cos_mdeg(aim), TRIG_SCALE);
            const i64 shot_end_y = o.y + tdiv(imin(65000LL, d + 3000) * sin_mdeg(aim), TRIG_SCALE);
            if (seg_hits_wall_or_ledge(o, o.x, o.y, px, py, rad)) continue;
            if (!is_high && cart_blocks(o, o.x, o.y, px, py, rad)) continue;

            const bool will_deflect = (u.deflect > 0 && u.deflect >= dt);
            if (will_deflect && o.cooldown == 0) continue;

            i64 sc = 100000 - d / 10 + (18000 - imin(18000LL, u.hp + u.shield)) * 4;
            if (dist2(u.x, u.y, o.cart_x, o.cart_y) <= 15500LL * 15500LL) sc += 18000;
            if (u.stun > 0) sc += 8000;
            if (will_deflect) sc -= 50000;
            if (is_high) {
                for (int j = 0; j < 3; ++j) {
                    if (j == i) continue;
                    const auto& v = o.units[j];
                    if (!v.visible || v.hp <= 0 || v.spawn || v.invulnerable > 1) continue;
                    const i64 vx_p = v.x + tracks[j].vx * dt;
                    const i64 vy_p = v.y + tracks[j].vy * dt;
                    if (Game::seg_circle_dist2(o.x, o.y, shot_end_x, shot_end_y, vx_p, vy_p) <= (1000 + rad) * (1000 + rad)) {
                        sc += 28000;
                    }
                }
            }
            sc -= iabs(angle_diff_mdeg(cur_heading, aim)) / 20;
            if (sc > best_score) {
                best_score = sc;
                best_idx = i;
                best_dir = aim;
            }
        }

        if (best_idx >= 0) {
            const i64 diff = angle_diff_mdeg(cur_heading, best_dir);
            cur_heading = norm_mdeg(cur_heading + iclamp(diff, -10000LL, 10000LL));
            return int(best_dir);
        }
        if (o.cooldown > 0 || any_in_range == 0) {
            if (pre_idx >= 0) {
                const i64 diff = angle_diff_mdeg(cur_heading, pre_dir);
                cur_heading = norm_mdeg(cur_heading + iclamp(diff, -10000LL, 10000LL));
                return int(pre_dir);
            }
        }
        return turret::HOLD;
    }
};

// =========================================================================
// Fast Walk Navigation Grid + Downhill Ledge/Water Dash Edges
// =========================================================================
struct DashPortal {
    int to_ix = 0, to_iy = 0;
    i64 dash_dir = 0;
    i64 to_x = 0, to_y = 0;
};

struct WalkNav {
    static constexpr int NX = 67;
    static constexpr int NY = 59;
    static constexpr i64 CELL = 3000;
    static constexpr i64 OX = -99000;
    static constexpr i64 OY = -87000;

    bool node_ok[3][NY][NX]{};
    uint8_t edge_mask[3][NY][NX]{};
    std::vector<DashPortal> dash_edges[3][NY][NX];

    static constexpr int DX[8] = {1, -1, 0, 0, 1, 1, -1, -1};
    static constexpr int DY[8] = {0, 0, 1, -1, 1, -1, 1, -1};
    static constexpr int COST[8] = {10, 10, 10, 10, 14, 14, 14, 14};

    static i64 rad_for_body(int b) { return b == 0 ? 1500 : (b == 1 ? 1000 : 600); }

    bool static_point_ok(const Config& cfg, i64 x, i64 y, i64 rad) const {
        if (!NavGrid::inside_hex(cfg, x, y, rad)) return false;
        for (const Rect& w : cfg.walls) {
            if (Game::in_rect(x, y, w, rad - 1)) return false;
        }
        for (const Rect& wt : cfg.waters) {
            if (Game::in_rect(x, y, wt, rad - 1)) return false;
        }
        for (const auto& q : cfg.payload.towers) {
            if (dist2(x, y, q[0], q[1]) < (1800 + rad) * (1800 + rad)) return false;
        }
        if (point_hits_ledge_buffer(cfg, x, y, rad)) return false;
        return true;
    }

    bool static_seg_ok(const Game& g, i64 x0, i64 y0, i64 x1, i64 y1, i64 rad) const {
        if (NavGrid::segment_hits_obstacle(g.cfg, x0, y0, x1, y1, rad - 1, true)) return false;
        if (g.sentry_crosses({x0, y0}, {x1, y1}, rad)) return false;
        if (g.payload_gate_blocks({x0, y0}, {x1, y1}, rad, false, false)) return false;
        return true;
    }

    static bool can_dash_direct(const Game& g, i64 x0, i64 y0, i64 x1, i64 y1, i64 rad) {
        if (!g.point_legal_for_unit(x1, y1, rad, false)) return false;
        if (NavGrid::segment_hits_wall(g.cfg, x0, y0, x1, y1, rad - 1)) return false;
        if (g.sentry_crosses({x0, y0}, {x1, y1}, rad)) return false;
        if (g.payload_gate_blocks({x0, y0}, {x1, y1}, rad, false, true)) return false;
        return true;
    }

    void build(const Game& g) {
        for (int b = 0; b < 3; ++b) {
            const i64 rad = rad_for_body(b);
            for (int iy = 0; iy < NY; ++iy) {
                for (int ix = 0; ix < NX; ++ix) {
                    const i64 x = OX + ix * CELL, y = OY + iy * CELL;
                    node_ok[b][iy][ix] = static_point_ok(g.cfg, x, y, rad);
                }
            }
            for (int iy = 0; iy < NY; ++iy) {
                for (int ix = 0; ix < NX; ++ix) {
                    if (!node_ok[b][iy][ix]) continue;
                    const i64 x0 = OX + ix * CELL, y0 = OY + iy * CELL;
                    uint8_t m = 0;
                    for (int k = 0; k < 8; ++k) {
                        const int nx = ix + DX[k], ny = iy + DY[k];
                        if (nx < 0 || nx >= NX || ny < 0 || ny >= NY) continue;
                        if (!node_ok[b][ny][nx]) continue;
                        if (k >= 4 && (!node_ok[b][iy][nx] || !node_ok[b][ny][ix])) continue;
                        const i64 x1 = OX + nx * CELL, y1 = OY + ny * CELL;
                        if (static_seg_ok(g, x0, y0, x1, y1, rad)) m |= (1u << k);
                    }
                    edge_mask[b][iy][ix] = m;

                    // Precompute downhill-ledge & water-crossing 6000-unit Dash edges
                    for (int ang_i = 0; ang_i < 16; ++ang_i) {
                        const i64 d = ang_i * 22500;
                        const i64 tx = x0 + tdiv(6000 * cos_mdeg(d), TRIG_SCALE);
                        const i64 ty = y0 + tdiv(6000 * sin_mdeg(d), TRIG_SCALE);
                        const int tx_i = int(iclamp((tx - OX + CELL / 2) / CELL, 0, NX - 1));
                        const int ty_i = int(iclamp((ty - OY + CELL / 2) / CELL, 0, NY - 1));
                        if (!node_ok[b][ty_i][tx_i]) continue;
                        const i64 gx = OX + tx_i * CELL, gy = OY + ty_i * CELL;
                        // Only keep dash edges that actually cross a ledge or water (cannot walk direct!)
                        if (static_seg_ok(g, x0, y0, tx, ty, rad)) continue;
                        if (!can_dash_direct(g, x0, y0, tx, ty, rad)) continue;
                        if (!static_seg_ok(g, tx, ty, gx, gy, rad) && dist2(tx, ty, gx, gy) > 100) continue;
                        dash_edges[b][iy][ix].push_back({tx_i, ty_i, d, tx, ty});
                    }
                }
            }
        }
    }

    static bool can_walk_direct(const Game& g, i64 x0, i64 y0, i64 x1, i64 y1, i64 rad) {
        if (!g.point_legal_for_unit(x1, y1, rad, false)) return false;
        if (NavGrid::segment_hits_obstacle(g.cfg, x0, y0, x1, y1, rad - 1, true)) return false;
        if (g.payload_crosses({x0, y0}, {x1, y1}, rad)) return false;
        if (g.sentry_crosses({x0, y0}, {x1, y1}, rad)) return false;
        if (g.payload_gate_blocks({x0, y0}, {x1, y1}, rad, false, false)) return false;
        return true;
    }

    struct NavResult {
        i64 dir = 0;
        i64 est_len = 0;
        bool want_dash_now = false;
        i64 dash_dir = 0;
        bool has_dash_portal = false;
    };

    NavResult find_dir(const Game& g, int body, i64 sx, i64 sy, i64 tx, i64 ty, bool dash_ready) const {
        const i64 rad = rad_for_body(body);
        if (can_walk_direct(g, sx, sy, tx, ty, rad)) {
            return {norm_mdeg(atan2_mdeg(ty - sy, tx - sx)), isqrt(dist2(sx, sy, tx, ty)), false, 0};
        }

        auto to_ix = [&](i64 x) { return int(iclamp((x - OX + CELL / 2) / CELL, 0, NX - 1)); };
        auto to_iy = [&](i64 y) { return int(iclamp((y - OY + CELL / 2) / CELL, 0, NY - 1)); };

        int six = to_ix(sx), siy = to_iy(sy);
        int tix = to_ix(tx), tiy = to_iy(ty);

        auto nearest_ok = [&](int cx, int cy, i64 wx, i64 wy) -> std::pair<int, int> {
            if (node_ok[body][cy][cx] && !g.payload_inside(OX + cx * CELL, OY + cy * CELL, rad))
                return {cx, cy};
            i64 bd = (1LL << 60);
            int bx = cx, by = cy;
            for (int r = 1; r <= 4; ++r) {
                for (int dy = -r; dy <= r; ++dy) {
                    for (int dx = -r; dx <= r; ++dx) {
                        const int nx = cx + dx, ny = cy + dy;
                        if (nx < 0 || nx >= NX || ny < 0 || ny >= NY) continue;
                        if (!node_ok[body][ny][nx]) continue;
                        const i64 px = OX + nx * CELL, py = OY + ny * CELL;
                        if (g.payload_inside(px, py, rad)) continue;
                        const i64 dd = dist2(wx, wy, px, py);
                        if (dd < bd) { bd = dd; bx = nx; by = ny; }
                    }
                }
                if (bd < (1LL << 60)) return {bx, by};
            }
            return {cx, cy};
        };

        std::tie(six, siy) = nearest_ok(six, siy, sx, sy);
        std::tie(tix, tiy) = nearest_ok(tix, tiy, tx, ty);

        // Compute pure-walk distance from target (reverse Dijkstra)
        static int walk_d[NY][NX];
        static int walk_par[NY][NX];
        for (int y = 0; y < NY; ++y)
            for (int x = 0; x < NX; ++x) { walk_d[y][x] = 1e9; walk_par[y][x] = -1; }

        struct QN {
            int d, x, y;
            bool operator>(const QN& o) const { return d > o.d; }
        };
        std::priority_queue<QN, std::vector<QN>, std::greater<QN>> pq;
        walk_d[tiy][tix] = 0;
        pq.push({0, tix, tiy});

        const i64 cart_r2 = (g.cfg.payload.body + rad + 100) * (g.cfg.payload.body + rad + 100);
        while (!pq.empty()) {
            auto cur = pq.top(); pq.pop();
            if (cur.d > walk_d[cur.y][cur.x]) continue;
            const uint8_t em = edge_mask[body][cur.y][cur.x];
            for (int k = 0; k < 8; ++k) {
                if (!(em & (1u << k))) continue;
                const int nx = cur.x + DX[k], ny = cur.y + DY[k];
                const i64 wx = OX + nx * CELL, wy = OY + ny * CELL;
                if (dist2(wx, wy, g.cart_x, g.cart_y) < cart_r2 && !(nx == six && ny == siy)) continue;
                const int nd = cur.d + COST[k];
                if (nd < walk_d[ny][nx]) {
                    walk_d[ny][nx] = nd;
                    walk_par[ny][nx] = cur.y * NX + cur.x;
                    pq.push({nd, nx, ny});
                }
            }
        }

        // Check if walking to a Dash portal and dashing across a ledge/water saves >= 180 grids!
        const int pure_cost = walk_d[siy][six];
        if (dash_ready) {
            // Forward Dijkstra from start (six, siy) to find best Dash portal entry
            static int fwd_d[NY][NX];
            static int fwd_par[NY][NX];
            for (int y = 0; y < NY; ++y)
                for (int x = 0; x < NX; ++x) { fwd_d[y][x] = 1e9; fwd_par[y][x] = -1; }
            fwd_d[siy][six] = 0;
            pq.push({0, six, siy});
            int best_total = pure_cost;
            int best_px = -1, best_py = -1;
            DashPortal best_dp{};

            while (!pq.empty()) {
                auto cur = pq.top(); pq.pop();
                if (cur.d > fwd_d[cur.y][cur.x] || cur.d >= best_total) continue;
                for (const auto& dp : dash_edges[body][cur.y][cur.x]) {
                    if (walk_d[dp.to_iy][dp.to_ix] >= 1e9) continue;
                    // Dash of 6000 takes ~3 ticks (~15 units equivalent -> cost 12)
                    const int tot = cur.d + 12 + walk_d[dp.to_iy][dp.to_ix];
                    if (tot + 55 < best_total) { // saves at least ~165 grids
                        best_total = tot;
                        best_px = cur.x; best_py = cur.y;
                        best_dp = dp;
                    }
                }
                const uint8_t em = edge_mask[body][cur.y][cur.x];
                for (int k = 0; k < 8; ++k) {
                    if (!(em & (1u << k))) continue;
                    const int nx = cur.x + DX[k], ny = cur.y + DY[k];
                    const i64 wx = OX + nx * CELL, wy = OY + ny * CELL;
                    if (dist2(wx, wy, g.cart_x, g.cart_y) < cart_r2 && !(nx == tix && ny == tiy)) continue;
                    const int nd = cur.d + COST[k];
                    if (nd < fwd_d[ny][nx] && nd < best_total) {
                        fwd_d[ny][nx] = nd;
                        fwd_par[ny][nx] = cur.y * NX + cur.x;
                        pq.push({nd, nx, ny});
                    }
                }
            }

            if (best_px >= 0) {
                const i64 px = OX + best_px * CELL, py = OY + best_py * CELL;
                // Only dash NOW if the dash actually crosses the ledge/water AND lands on the destination side!
                const i64 ex = sx + tdiv(6000 * cos_mdeg(best_dp.dash_dir), TRIG_SCALE);
                const i64 ey = sy + tdiv(6000 * sin_mdeg(best_dp.dash_dir), TRIG_SCALE);
                const int eix = to_ix(ex), eiy = to_iy(ey);
                if (dist2(sx, sy, px, py) <= 3200LL * 3200LL &&
                    !static_seg_ok(g, sx, sy, ex, ey, rad) &&
                    can_dash_direct(g, sx, sy, ex, ey, rad) &&
                    !g.payload_crosses({sx, sy}, {ex, ey}, rad) &&
                    node_ok[body][eiy][eix] &&
                    walk_d[eiy][eix] <= walk_d[best_dp.to_iy][best_dp.to_ix] + 15) {
                    return {best_dp.dash_dir, i64(best_total) * (CELL / 10), true, best_dp.dash_dir, true};
                }
                // Otherwise walk smoothly toward (px, py) along fwd_par!
                std::vector<std::pair<i64, i64>> pts;
                int cx = best_px, cy = best_py;
                for (int step = 0; step < 200; ++step) {
                    pts.push_back({OX + cx * CELL, OY + cy * CELL});
                    int p = fwd_par[cy][cx];
                    if (p < 0) break;
                    cx = p % NX; cy = p / NX;
                }
                std::reverse(pts.begin(), pts.end());
                std::pair<i64, i64> best_wp = pts.size() > 1 ? pts[1] : std::make_pair(px, py);
                for (int idx = int(pts.size()) - 1; idx >= 0; --idx) {
                    if (can_walk_direct(g, sx, sy, pts[idx].first, pts[idx].second, rad)) {
                        best_wp = pts[idx];
                        break;
                    }
                }
                const bool hold_for_portal = (fwd_d[best_py][best_px] <= 240);
                return {norm_mdeg(atan2_mdeg(best_wp.second - sy, best_wp.first - sx)), i64(best_total) * (CELL / 10), false, 0, hold_for_portal};
            }
        }

        if (pure_cost >= 1e9) {
            return {norm_mdeg(atan2_mdeg(ty - sy, tx - sx)), isqrt(dist2(sx, sy, tx, ty)), false, 0};
        }

        std::vector<std::pair<i64, i64>> pts;
        int cx = six, cy = siy;
        for (int step = 0; step < 200; ++step) {
            pts.push_back({OX + cx * CELL, OY + cy * CELL});
            int p = walk_par[cy][cx];
            if (p < 0) break;
            cx = p % NX; cy = p / NX;
        }
        pts.push_back({tx, ty});

        std::pair<i64, i64> best_wp = pts.back();
        for (int idx = int(pts.size()) - 1; idx >= 1; --idx) {
            if (can_walk_direct(g, sx, sy, pts[idx].first, pts[idx].second, rad)) {
                best_wp = pts[idx];
                break;
            }
        }
        if (best_wp.first == pts.back().first && best_wp.second == pts.back().second &&
            !can_walk_direct(g, sx, sy, best_wp.first, best_wp.second, rad) && pts.size() > 1) {
            best_wp = pts[1];
        }
        return {norm_mdeg(atan2_mdeg(best_wp.second - sy, best_wp.first - sx)), i64(pure_cost) * (CELL / 10), false, 0, false};
    }
};

struct EnemyTrack {
    bool valid = false;
    i64 last_t = -100;
    i64 lx = 0, ly = 0;
    i64 vx = 0, vy = 0;
};

struct ActiveMortar {
    i64 fire_tick = 0;
    i64 impact_tick = 0;
    i64 x = 0, y = 0;
    i64 radius = 25000;
    int who_vis = -1;
};

struct SelfPred {
    i64 x = 0, y = 0, dir = 0;
    i64 hp = 0, max_hp = 0, shield = 0, sp = 0;
    i64 radius = 1000, base_speed = 500;
    i64 stun_t = 0, recovery_t = 0, dash_t = 0, laser_t = 0, laser_dir = 0;
    i64 windup_t = 0, windup_kind = 0, windup_arg0 = 0;
    bool windup_empowered = false;
    i64 deflect_t = 0, deflect_delay_t = 0, deflect_dir = 0;
    i64 invuln_t = 0, unstop_t = 0, stealth_t = 0, bless_t = 0;
    i64 cd_main = 0, cd_sub = 0, cd_gcd = 0, cd_skill = 0, cd_move = 0, cd_def = 0;
    i64 slow_t = 0, slow_pct = 0, spawn_haste_t = 0, overload_t = 0, empower_blade_t = 0;
    i64 haste_t = 0, phantom_t = 0, double_ready_t = 0, double_fire_cd = 0;
    bool double_armed = false;
    i64 double_aim_dir = 0;
    bool alive = true;
};

struct Bot {
    Config cfg;
    Game sim;
    WalkNav wnav;
    int team_idx = 0;
    int slot_in_team = 0;
    int abs_slot = 0;
    int variant = 14;
    bool mirror = false;
    std::string active_mask;

    Loadout los[6]{};
    Loadout my_lo{};

    std::array<Action, 3> sent_q{};
    bool double_armed_shadow = false;
    i64 double_aim_shadow = 0;
    i64 last_double_fire_cd = 0;
    bool last_empowered_sniper_windup = false;

    std::array<EnemyTrack, 6> etracks{};
    std::vector<ActiveMortar> mortars;
    i64 site_hp[3]{25000, 25000, 25000};
    i64 site_ready[3]{0, 0, 0};
    int site_owner[3]{-1, -1, -1};
    i64 cart_x = 0, cart_y = 0, cart_prog = 0, cart_best = 0, cart_fin = -1, cart_slow = 0;
    int my_repair_pad = -1, my_repair_elapsed = 0;
    i64 prev_cart_prog = 0;
    i64 cart_vel_prog = 0;

    i64 round_idx = 0;
    i64 prev_scores[2]{-1, -1};
    Loadout prev_los[6]{};

    static Loadout default_loadout(int team, int seat) {
        (void)team;
        if (seat == 0) {
            // Frontline Bruiser / Cart Anchor: Blade/Blade wins melee brawls & keeps crucial Bless sustain
            return {BODY_LARGE, WEP_BLADE, WEP_BLADE, MOVE_DASH, DEF_GROWTH, ULT_BLESS, true};
        }
        if (seat == 1) {
            // Versatile Mid Carry: Energy/Blade + Deflect + Death (high pressure, no self-root channel)
            return {BODY_MEDIUM, WEP_ENERGY, WEP_BLADE, MOVE_DASH, DEF_DEFLECT, ULT_DEATH, true};
        }
        // Seat 2 (Attacker only): Fast Energy/Staff + Shield + Bless (high mobility + team sustain + 5s unkillable push)
        return {BODY_SMALL, WEP_ENERGY, WEP_STAFF, MOVE_DASH, DEF_SHIELD, ULT_BLESS, true};
    }

    bool can_shot_hit(i64 x0, i64 y0, i64 x1, i64 y1, i64 rad, bool piercing_cart) const {
        if (!NavGrid::inside_hex(cfg, x1, y1, 0)) return false;
        if (NavGrid::segment_hits_wall(cfg, x0, y0, x1, y1, rad)) return false;
        if (sim.payload_gate_blocks({x0, y0}, {x1, y1}, rad, true, false)) return false;
        if (!piercing_cart && sim.payload_crosses({x0, y0}, {x1, y1}, rad)) return false;
        for (int id = 0; id < 2; ++id) {
            const auto& q = cfg.payload.towers[id];
            const i64 reach = 1800 + rad - 100;
            if (dist2(x1, y1, q[0], q[1]) > reach * reach &&
                Game::seg_circle_dist2(x0, y0, x1, y1, q[0], q[1]) <= reach * reach) {
                return false;
            }
        }
        return true;
    }

    bool can_interact_site(i64 x, i64 y, int id) const {
        const auto q = sim.site_xy(id);
        if (dist2(x, y, q[0], q[1]) > 6000LL * 6000LL) return false;
        if (sim.payload_gate_blocks({x, y}, {q[0], q[1]}, 1, false, false)) return false;
        if (NavGrid::segment_hits_wall(cfg, x, y, q[0], q[1], 1)) return false;
        return true;
    }

    SelfPred predict_self_3ticks(const UnitObs& u0) const {
        SelfPred s;
        s.alive = (u0.alive != 0);
        if (!s.alive) return s;
        s.x = u0.x; s.y = u0.y; s.dir = u0.dir;
        s.hp = u0.hp; s.max_hp = u0.max_hp; s.shield = u0.shield; s.sp = u0.sp;
        s.radius = WalkNav::rad_for_body(my_lo.body);
        s.base_speed = body_base_speed(my_lo.body);
        s.stun_t = u0.stun_t; s.recovery_t = u0.recovery_t;
        s.dash_t = u0.dash_t; s.laser_t = u0.laser_t; s.laser_dir = u0.dir;
        s.windup_t = u0.windup_t; s.windup_kind = u0.windup_kind; s.windup_arg0 = u0.windup_arg0;
        s.windup_empowered = last_empowered_sniper_windup;
        s.deflect_t = u0.deflect_t; s.deflect_dir = u0.deflect_dir;
        s.invuln_t = u0.invuln_t; s.unstop_t = u0.unstop_t;
        s.stealth_t = u0.stealth_t; s.bless_t = u0.bless_t;
        s.cd_main = u0.cd_main; s.cd_sub = u0.cd_sub; s.cd_gcd = u0.cd_gcd;
        s.cd_skill = u0.cd_skill; s.cd_move = u0.cd_move; s.cd_def = u0.cd_def;
        s.slow_t = u0.slow_t; s.slow_pct = (u0.slow_t > 0 ? 25 : 0);
        s.spawn_haste_t = u0.spawn_haste_t; s.overload_t = u0.overload_t;
        s.empower_blade_t = u0.empower_blade_t; s.haste_t = u0.haste_t;
        s.phantom_t = u0.phantom_t; s.double_ready_t = u0.double_ready_t;
        s.double_fire_cd = u0.double_fire_cd;
        s.double_armed = double_armed_shadow;
        s.double_aim_dir = double_aim_shadow;
        if (s.windup_kind == 9) { s.windup_t = 0; s.windup_kind = 0; }

        i64 dash_dx = tdiv(P2_DASH_SPEED * cos_mdeg(s.dir), TRIG_SCALE);
        i64 dash_dy = tdiv(P2_DASH_SPEED * sin_mdeg(s.dir), TRIG_SCALE);

        for (int k = 0; k < 3; ++k) {
            const Action& a = sent_q[k];
            if (s.cd_main > 0) --s.cd_main;
            if (s.cd_sub > 0) --s.cd_sub;
            if (s.cd_gcd > 0) --s.cd_gcd;
            if (s.cd_skill > 0) --s.cd_skill;
            if (s.cd_move > 0) --s.cd_move;
            if (s.cd_def > 0) --s.cd_def;
            if (s.slow_t > 0 && --s.slow_t == 0) s.slow_pct = 0;
            if (s.spawn_haste_t > 0) --s.spawn_haste_t;
            if (s.haste_t > 0) --s.haste_t;
            if (s.invuln_t > 0) --s.invuln_t;
            if (s.unstop_t > 0) --s.unstop_t;
            if (s.overload_t > 0) --s.overload_t;
            if (s.double_ready_t > 0) --s.double_ready_t;
            if (s.empower_blade_t > 0) --s.empower_blade_t;
            s.sp = imin(cfg.sp_max, s.sp + cfg.sp_regen_per_tick);

            const bool in_stun = s.stun_t > 0;
            const bool in_rec = s.recovery_t > 0;
            if (s.stun_t > 0) --s.stun_t;
            if (s.recovery_t > 0) --s.recovery_t;
            if (s.deflect_delay_t > 0) {
                if (--s.deflect_delay_t == 0) { s.deflect_t = P3_DEFLECT_ACTIVE_TICKS; s.deflect_dir = s.dir; }
            } else if (s.deflect_t > 0) {
                --s.deflect_t; s.deflect_dir = s.dir;
            }
            if (a.kind == ACT_CANCEL_LASER && !in_stun && s.windup_t > 0 && s.windup_kind == 6) {
                s.windup_t = 0; s.windup_kind = 0; s.sp = imin(cfg.sp_max, s.sp + 6000);
                continue;
            }
            if (s.laser_t > 0) {
                --s.laser_t;
                if (a.kind == ACT_ULT) {
                    s.laser_dir = norm_mdeg(s.laser_dir + iclamp(angle_diff_mdeg(s.laser_dir, a.arg0), -200LL, 200LL));
                    s.dir = s.laser_dir;
                }
            }
            if (s.dash_t > 0) {
                auto np = sim.phase_terrain({s.x, s.y}, {s.x + dash_dx, s.y + dash_dy}, s.radius, true);
                s.x = np.x; s.y = np.y;
                --s.dash_t;
                continue;
            }
            if (s.windup_t > 0) {
                if (s.windup_kind == 3 || s.windup_kind == 4) {
                    const i64 exp_act = (s.windup_kind == 3) ? ACT_PRIMARY : ACT_SECONDARY;
                    if (a.kind == exp_act) {
                        s.windup_arg0 = norm_mdeg(s.windup_arg0 + iclamp(angle_diff_mdeg(s.windup_arg0, norm_mdeg(a.arg0)), -10000LL, 10000LL));
                        s.dir = s.windup_arg0;
                        --s.windup_t;
                        const i64 c = 16 - s.windup_t;
                        if (s.windup_t == 0 || (c >= 8 && a.arg1 == 1)) {
                            s.windup_t = 0; s.windup_kind = 0; s.recovery_t = 4;
                            if (exp_act == ACT_PRIMARY && s.windup_empowered) {
                                s.double_fire_cd = 6; s.double_armed = false; s.double_aim_dir = s.dir;
                            }
                            s.windup_empowered = false;
                        }
                        continue;
                    } else if (a.kind == ACT_NONE) {
                        if (--s.windup_t == 0) {
                            s.windup_kind = 0; s.recovery_t = 4;
                            if (exp_act == ACT_PRIMARY && s.windup_empowered) {
                                s.double_fire_cd = 6; s.double_armed = false; s.double_aim_dir = s.dir;
                            }
                            s.windup_empowered = false;
                        }
                        continue;
                    } else {
                        s.windup_t = 0; s.windup_kind = 0; s.windup_empowered = false;
                        s.recovery_t = SNIPER_CANCEL_RECOVERY;
                        continue;
                    }
                } else {
                    if (s.windup_kind == 1 || s.windup_kind == 2) {
                        const i64 exp_act = (s.windup_kind == 1) ? ACT_PRIMARY : ACT_SECONDARY;
                        if (a.kind == exp_act) {
                            s.windup_arg0 = norm_mdeg(s.windup_arg0 + iclamp(angle_diff_mdeg(s.windup_arg0, norm_mdeg(a.arg0)), -30000LL, 30000LL));
                            s.dir = s.windup_arg0;
                            const i64 pm = iclamp(a.arg1, 0LL, 1000LL);
                            const i64 spd = tdiv(s.base_speed * 100 * pm, 200000LL);
                            auto np = sim.phase_terrain({s.x, s.y}, {s.x + tdiv(spd * cos_mdeg(s.dir), TRIG_SCALE), s.y + tdiv(spd * sin_mdeg(s.dir), TRIG_SCALE)}, s.radius, false);
                            s.x = np.x; s.y = np.y;
                        } else if (a.kind == ACT_MOVE) {
                            const i64 pm = (a.arg1 > 0 && a.arg1 < 1000) ? a.arg1 : 1000;
                            const i64 spd = tdiv(s.base_speed * 100 * pm, 200000LL);
                            auto np = sim.phase_terrain({s.x, s.y}, {s.x + tdiv(spd * cos_mdeg(a.arg0), TRIG_SCALE), s.y + tdiv(spd * sin_mdeg(a.arg0), TRIG_SCALE)}, s.radius, false);
                            s.x = np.x; s.y = np.y;
                        }
                    } else if (s.windup_kind == 6 && a.kind == ACT_ULT) {
                        s.windup_arg0 = norm_mdeg(s.windup_arg0 + iclamp(angle_diff_mdeg(s.windup_arg0, a.arg0), -200LL, 200LL));
                        s.dir = s.windup_arg0;
                    }
                    if (--s.windup_t == 0) {
                        if (s.windup_kind == 6) { s.laser_t = 60; s.laser_dir = s.windup_arg0; }
                        else { s.recovery_t = 4; }
                        s.windup_kind = 0;
                    }
                    continue;
                }
            }
            if (s.double_fire_cd > 0) {
                if (in_stun || s.laser_t > 0) {
                    s.double_fire_cd = 0; s.double_armed = false;
                } else {
                    const i64 rem = --s.double_fire_cd;
                    if (a.kind == ACT_PRIMARY) {
                        s.double_armed = true;
                        s.double_aim_dir = norm_mdeg(s.double_aim_dir + iclamp(angle_diff_mdeg(s.double_aim_dir, norm_mdeg(a.arg0)), -10000LL, 10000LL));
                        s.dir = s.double_aim_dir;
                        if (rem <= 2 && a.arg1 == 1) s.double_fire_cd = 0;
                        if (s.double_fire_cd == 0) { s.recovery_t = 4; s.double_armed = false; }
                        continue;
                    } else if (!in_rec && a.kind != ACT_NONE) {
                        s.double_fire_cd = 0; s.double_armed = false;
                        s.recovery_t = SNIPER_CANCEL_RECOVERY;
                        continue;
                    }
                    if (s.double_fire_cd == 0 && s.double_armed) {
                        s.recovery_t = 4; s.double_armed = false;
                    }
                }
            }
            if (in_stun || in_rec || s.laser_t > 0) continue;

            if (a.kind == ACT_MOVE) {
                s.dir = norm_mdeg(a.arg0);
                const i64 h = (s.spawn_haste_t > 0 ? 50 : 0) + (s.haste_t > 0 ? 50 : 0) + (s.empower_blade_t > 0 ? 25 : 0);
                const i64 pct = iclamp(100 + h - s.slow_pct, 20LL, 240LL);
                const i64 pm = (a.arg1 > 0 && a.arg1 < 1000) ? a.arg1 : 1000;
                const i64 div = s.deflect_t > 0 ? 2 : 1;
                const i64 spd = tdiv(s.base_speed * pct * pm, 100000LL * div);
                auto np = sim.phase_terrain({s.x, s.y}, {s.x + tdiv(spd * cos_mdeg(s.dir), TRIG_SCALE), s.y + tdiv(spd * sin_mdeg(s.dir), TRIG_SCALE)}, s.radius, false);
                s.x = np.x; s.y = np.y;
            } else if (a.kind == ACT_PRIMARY || a.kind == ACT_SECONDARY) {
                s.spawn_haste_t = 0;
                const bool main = (a.kind == ACT_PRIMARY);
                const int w = main ? my_lo.main_w : my_lo.sub_w;
                if ((main ? s.cd_main : s.cd_sub) == 0 && s.cd_gcd == 0) {
                    s.cd_gcd = 10;
                    if (w == WEP_ENERGY) {
                        const bool over = (main && s.overload_t > 0);
                        if (main) s.cd_main = over ? 12 : 18; else s.cd_sub = 36;
                        s.recovery_t = over ? 1 : 2;
                    } else if (w == WEP_SNIPER) {
                        if (main) s.cd_main = 50; else s.cd_sub = 100;
                        s.windup_t = 16; s.windup_kind = main ? 3 : 4; s.windup_arg0 = norm_mdeg(a.arg0);
                        s.windup_empowered = (main && s.double_ready_t > 0);
                        if (s.windup_empowered) s.double_ready_t = 0;
                    } else if (w == WEP_BLADE) {
                        if (main) s.cd_main = 36; else s.cd_sub = 72;
                        s.windup_t = 4; s.windup_kind = main ? 1 : 2; s.windup_arg0 = norm_mdeg(a.arg0);
                        if (main && s.empower_blade_t > 0) s.empower_blade_t = 0;
                    } else if (w == WEP_STAFF) {
                        if (main) s.cd_main = 50; else s.cd_sub = 100;
                        s.recovery_t = 4;
                    }
                }
            } else if (a.kind == ACT_SKILL && s.cd_skill == 0) {
                s.spawn_haste_t = 0;
                if (my_lo.main_w == WEP_ENERGY) { s.cd_skill = 240; s.overload_t = 80; }
                else if (my_lo.main_w == WEP_SNIPER) { s.cd_skill = 200; s.double_ready_t = 80; }
                else if (my_lo.main_w == WEP_BLADE) { s.cd_skill = 160; s.empower_blade_t = 60; }
                else if (my_lo.main_w == WEP_STAFF) { s.cd_skill = 200; s.windup_t = 10; s.windup_kind = 5; }
            } else if (a.kind == ACT_MOVE_SKILL && s.cd_move == 0) {
                s.spawn_haste_t = 0; s.slow_t = 0; s.slow_pct = 0;
                if (my_lo.move_s == MOVE_DASH) {
                    s.cd_move = 240;
                    s.dir = norm_mdeg(a.arg0);
                    dash_dx = tdiv(P2_DASH_SPEED * cos_mdeg(s.dir), TRIG_SCALE);
                    dash_dy = tdiv(P2_DASH_SPEED * sin_mdeg(s.dir), TRIG_SCALE);
                    s.dash_t = 2;
                    auto np = sim.phase_terrain({s.x, s.y}, {s.x + dash_dx, s.y + dash_dy}, s.radius, true);
                    s.x = np.x; s.y = np.y;
                } else if (my_lo.move_s == MOVE_HASTE) {
                    s.cd_move = 420; s.haste_t = 100;
                } else if (my_lo.move_s == MOVE_STEALTH) {
                    s.cd_move = 420; s.stealth_t = 80;
                }
            } else if (a.kind == ACT_DEF_SKILL && s.cd_def == 0) {
                s.spawn_haste_t = 0;
                if (my_lo.def_s == DEF_DEFLECT) {
                    s.cd_def = 320; s.deflect_dir = norm_mdeg(a.arg0); s.dir = s.deflect_dir; s.deflect_delay_t = 1;
                } else if (my_lo.def_s == DEF_SHIELD) {
                    s.cd_def = 480;
                } else if (my_lo.def_s == DEF_GROWTH) {
                    s.cd_def = 600;
                }
            } else if (a.kind == ACT_ULT && s.sp >= cfg.sp_max) {
                s.spawn_haste_t = 0; s.sp = 0;
                if (my_lo.ult_s == ULT_LASER) { s.windup_t = 20; s.windup_kind = 6; s.windup_arg0 = norm_mdeg(a.arg0); }
                else if (my_lo.ult_s == ULT_DEATH) { s.windup_t = 20; s.windup_kind = 7; }
                else if (my_lo.ult_s == ULT_PHANTOM) { s.windup_t = 16; s.windup_kind = 8; }
            }
        }
        return s;
    }

    i64 point_danger(i64 x, i64 y, i64 rad, const std::vector<ProjObs>& projs, const UnitObs (&u)[6], i64 t) const {
        i64 d = 0;
        for (const auto& pr : projs) {
            if (pr.team == 0) continue;
            if (pr.kind == 3) {
                if (dist2(x, y, pr.x, pr.y) < 10000LL * 10000LL) d += 6000;
                continue;
            }
            const i64 reach = rad + pr.radius - 100;
            const i64 ex = pr.x + pr.vx * 12, ey = pr.y + pr.vy * 12;
            if (Game::seg_circle_dist2(pr.x, pr.y, ex, ey, x, y) <= reach * reach) {
                if (!NavGrid::segment_hits_wall(cfg, pr.x, pr.y, x, y, pr.radius) &&
                    (pr.kind == 2 || pr.kind == 5 || !sim.payload_crosses({pr.x, pr.y}, {x, y}, pr.radius))) {
                    d += (pr.kind == 1 || pr.kind == 2) ? 4000 : (pr.kind == 5 ? 3200 : 1600);
                }
            }
        }
        for (const auto& m : mortars) {
            const i64 rem = m.impact_tick - t;
            if (rem < 0 || rem > 58) continue;
            const i64 dd = isqrt(dist2(x, y, m.x, m.y));
            if (dd <= m.radius + 1000) {
                const i64 urg = rem <= 25 ? 120 : (rem <= 42 ? 60 : 25);
                d += (270 - dd / 110) * urg;
            }
        }
        for (int i = 3; i < 6; ++i) {
            if (active_mask[i] == '0' || !u[i].alive || !u[i].visible) continue;
            if (u[i].laser_t > 0) {
                Game::LaserBeam beam(u[i].x, u[i].y, WalkNav::rad_for_body(los[i].body), u[i].dir);
                if (beam.contains(x, y, rad)) d += 6000;
            }
            // Ranged units keep distance from hostile Blade users
            if (my_lo.main_w != WEP_BLADE && los[i].main_w == WEP_BLADE) {
                const i64 ed = isqrt(dist2(x, y, u[i].x, u[i].y));
                if (ed < 13000) d += (13000 - ed) / 3;
            }
        }
        return d;
    }

    bool must_evade_mortar(const SelfPred& sp, i64 t, i64& esc_x, i64& esc_y, i64& urgent_rem) const {
        if (sp.invuln_t > 2 || sp.bless_t > 5) return false;
        const i64 cur_spd = imax(350LL, sp.base_speed);
        for (const auto& m : mortars) {
            const i64 rem = m.impact_tick - t;
            if (rem < 0 || rem > 55) continue;
            const i64 dd = isqrt(dist2(sp.x, sp.y, m.x, m.y));
            if (dd > m.radius + 400) continue;
            // Estimate expected damage at current distance
            const i64 exp_dmg = 20000 - (16000 * dd + 12500) / m.radius;
            // Tanky high-HP hero at the low-damage rim (>190 grids, <80 dmg) shouldn't abandon cart if winning push!
            if (sp.hp > exp_dmg + 4500 && dd >= 19500 && team_idx == 0) continue;
            const i64 need_ticks = (m.radius + 900 - dd) / cur_spd + 3;
            const bool dash_escape = (my_lo.move_s == MOVE_DASH && sp.cd_move == 0 && sp.spawn_haste_t == 0 && dd >= 19000);
            const i64 trigger_rem = dash_escape ? 11 : (need_ticks + 4);
            if (rem <= trigger_rem) {
                urgent_rem = rem;
                i64 best_ex = sp.x, best_ey = sp.y;
                i64 best_sc = -1e15;
                const i64 base_away = atan2_mdeg(sp.y - m.y, sp.x - m.x);
                for (int k = 0; k < 16; ++k) {
                    const i64 ang = norm_mdeg(base_away + (k - 8) * 15000);
                    const i64 cx = m.x + tdiv((m.radius + 1800) * cos_mdeg(ang), TRIG_SCALE);
                    const i64 cy = m.y + tdiv((m.radius + 1800) * sin_mdeg(ang), TRIG_SCALE);
                    if (!sim.point_legal_for_unit(cx, cy, sp.radius, false)) continue;
                    if (!WalkNav::can_walk_direct(sim, sp.x, sp.y, cx, cy, sp.radius)) continue;
                    const i64 dc = isqrt(dist2(cx, cy, cart_x, cart_y));
                    i64 sc = -isqrt(dist2(sp.x, sp.y, cx, cy)) - dc / 2;
                    if (dc <= 15000) sc += 25000; // Huge bonus if staying INSIDE cart circle while dodging mortar!
                    if (sc > best_sc) { best_sc = sc; best_ex = cx; best_ey = cy; }
                }
                if (best_sc <= -1e14) {
                    best_ex = iclamp(m.x + tdiv((m.radius + 2000) * cos_mdeg(base_away), TRIG_SCALE), -94000LL, 94000LL);
                    best_ey = iclamp(m.y + tdiv((m.radius + 2000) * sin_mdeg(base_away), TRIG_SCALE), -82000LL, 82000LL);
                }
                esc_x = best_ex; esc_y = best_ey;
                return true;
            }
        }
        return false;
    }

    Action smart_move(const SelfPred& sp, i64 tx, i64 ty, const std::vector<ProjObs>& projs, const UnitObs (&u)[6], i64 t, i64 msg, bool allow_dash = true) const {
        const bool dash_avail = (allow_dash && my_lo.move_s == MOVE_DASH && sp.cd_move == 0 && sp.spawn_haste_t == 0 && sp.windup_t == 0 && sp.dash_t == 0);
        auto nav = wnav.find_dir(sim, my_lo.body, sp.x, sp.y, tx, ty, dash_avail);
        if (dash_avail && nav.want_dash_now) {
            return {ACT_MOVE_SKILL, nav.dash_dir, 0, 0, msg, true};
        }

        // Dash to escape urgent mortar when walking cannot escape in time, or clear slow / close long gap!
        if (dash_avail) {
            for (const auto& m : mortars) {
                const i64 rem = m.impact_tick - t;
                const i64 dd = isqrt(dist2(sp.x, sp.y, m.x, m.y));
                if (rem >= 1 && rem <= 14 && dd <= m.radius - 500) {
                    const i64 esc_dir = norm_mdeg(atan2_mdeg(sp.y - m.y, sp.x - m.x));
                    const i64 ex = sp.x + tdiv(6000 * cos_mdeg(esc_dir), TRIG_SCALE);
                    const i64 ey = sp.y + tdiv(6000 * sin_mdeg(esc_dir), TRIG_SCALE);
                    if (WalkNav::can_dash_direct(sim, sp.x, sp.y, ex, ey, sp.radius) &&
                        !sim.payload_crosses({sp.x, sp.y}, {ex, ey}, sp.radius)) {
                        return {ACT_MOVE_SKILL, esc_dir, 0, 0, msg, true};
                    }
                }
            }
            bool melee_engage = false;
            if (my_lo.main_w == WEP_BLADE && sp.cd_main <= 4 && sp.hp > (sp.max_hp * 62) / 100 && mortars.empty() &&
                dist2(sp.x, sp.y, tx, ty) >= 9500LL * 9500LL && dist2(sp.x, sp.y, tx, ty) <= 15500LL * 15500LL) {
                for (int i = 3; i < 6; ++i) {
                    if (active_mask[i] == '0' || !u[i].alive || !u[i].visible) continue;
                    if (dist2(u[i].x, u[i].y, tx, ty) > 2800LL * 2800LL) continue;
                    if (u[i].deflect_t == 0 && u[i].invuln_t == 0 &&
                        (los[i].main_w == WEP_BLADE || los[i].main_w == WEP_SNIPER ||
                         u[i].hp * 100 <= u[i].max_hp * 68 || u[i].stun_t > 0)) {
                        melee_engage = true; break;
                    }
                }
            }
            if (!nav.has_dash_portal && ((sp.slow_t > 8 && dist2(sp.x, sp.y, tx, ty) > 10000LL * 10000LL) ||
                (nav.est_len > 26000 && mortars.empty()) || melee_engage)) {
                const i64 ex = sp.x + tdiv(6000 * cos_mdeg(nav.dir), TRIG_SCALE);
                const i64 ey = sp.y + tdiv(6000 * sin_mdeg(nav.dir), TRIG_SCALE);
                if (WalkNav::can_dash_direct(sim, sp.x, sp.y, ex, ey, sp.radius) &&
                    !sim.payload_crosses({sp.x, sp.y}, {ex, ey}, sp.radius) &&
                    point_danger(ex, ey, sp.radius, projs, u, t) <= point_danger(sp.x, sp.y, sp.radius, projs, u, t)) {
                    return {ACT_MOVE_SKILL, nav.dir, 0, 0, msg, true};
                }
            }
        }

        const i64 cur_danger = point_danger(sp.x, sp.y, sp.radius, projs, u, t);
        i64 best_dir = nav.dir;
        i64 best_score = -1e15;
        const i64 step_d = imax(600LL, sp.base_speed * 2);
        for (int k = 0; k < 16; ++k) {
            const i64 d = norm_mdeg(nav.dir + k * 22500);
            const i64 nx = sp.x + tdiv(step_d * cos_mdeg(d), TRIG_SCALE);
            const i64 ny = sp.y + tdiv(step_d * sin_mdeg(d), TRIG_SCALE);
            if (!WalkNav::can_walk_direct(sim, sp.x, sp.y, nx, ny, sp.radius)) continue;
            bool bump = false;
            for (int j = 1; j < 3; ++j) {
                if (active_mask[j] == '0' || !sim.units[j].alive) continue;
                const i64 rr = sp.radius + sim.units[j].radius;
                if (dist2(nx, ny, sim.units[j].x, sim.units[j].y) < rr * rr) { bump = true; break; }
            }
            if (bump) continue;
            const i64 dang = point_danger(nx, ny, sp.radius, projs, u, t);
            const i64 align = (180000 - iabs(angle_diff_mdeg(d, nav.dir))) / 120;
            const i64 sc = align - dang;
            if (sc > best_score) { best_score = sc; best_dir = d; }
        }
        if (dist2(sp.x, sp.y, tx, ty) < 2200LL * 2200LL && cur_danger < -best_score) {
            return {ACT_NONE, 0, 0, 0, msg, true};
        }
        return {ACT_MOVE, best_dir, 1000, 0, msg, true};
    }

    std::pair<i64, i64> cart_pos_at_progress(i64 prog) const {
        return sim.payload_point(iclamp(prog, 0LL, 1600LL));
    }

    i64 predict_aim_dir(const SelfPred& sp, const UnitObs& target, int et_idx, i64 proj_speed) const {
        const i64 d = isqrt(dist2(sp.x, sp.y, target.x, target.y));
        const i64 dt = iclamp(tdiv(d, imax(1LL, proj_speed)) + 1, 0LL, 25LL);
        i64 px = iclamp(target.x + etracks[et_idx].vx * dt, -98000LL, 98000LL);
        i64 py = iclamp(target.y + etracks[et_idx].vy * dt, -84000LL, 84000LL);
        return norm_mdeg(atan2_mdeg(py - sp.y, px - sp.x));
    }

    Action decide(i64 t, i64 left, int hp_on, i64 hp_tmr, int sp_on, i64 sp_tmr,
                  const UnitObs (&u)[6], const std::vector<ProjObs>& projs,
                  const std::vector<std::string>& ext) {
        (void)left; (void)hp_tmr; (void)sp_tmr;
        my_repair_pad = -1; my_repair_elapsed = 0;
        int enemy_repair_vis = -1;
        std::array<int, 3> ally_repair_pad{{-1, -1, -1}};
        for (const auto& line : ext) {
            if (line.rfind("CART ", 0) == 0) {
                std::istringstream ss(line.substr(5));
                i64 b, r;
                ss >> cart_x >> cart_y >> b >> r >> cart_prog >> cart_best >> cart_fin >> cart_slow;
                sim.cart_x = cart_x; sim.cart_y = cart_y;
            } else if (line.rfind("SITE ", 0) == 0) {
                std::istringstream ss(line.substr(5));
                int id = 0, kind = 0, owner = -1; i64 hp = 0, rdy = 0;
                ss >> id >> kind >> hp >> rdy >> owner;
                if (id >= 0 && id < 3) {
                    site_hp[id] = hp; site_ready[id] = rdy; site_owner[id] = owner;
                }
            } else if (line.rfind("REPAIR ", 0) == 0) {
                std::istringstream ss(line.substr(7));
                int av = -1, pad = -1, el = 0, tot = 100;
                ss >> av >> pad >> el >> tot;
                if (av == 0) { my_repair_pad = pad; my_repair_elapsed = el; }
                else if (av >= 1 && av <= 2) ally_repair_pad[av] = pad;
                else if (av >= 3 && av <= 5) enemy_repair_vis = av;
            } else if (line.rfind("NOTICE ", 0) == 0) {
                std::istringstream ss(line.substr(7));
                i64 nt = 0, phase = 0, nx = 0, ny = 0, nrad = 25000; int who = -1;
                ss >> nt >> phase >> nx >> ny >> nrad >> who;
                if (phase == 1) {
                    mortars.push_back({nt, nt + Game::MORTAR_FLIGHT, nx, ny, nrad, who});
                }
            }
        }
        mortars.erase(std::remove_if(mortars.begin(), mortars.end(), [&](const ActiveMortar& m) {
            return t > m.impact_tick;
        }), mortars.end());

        cart_vel_prog = (cart_vel_prog * 3 + (cart_prog - prev_cart_prog) * 10) / 4;
        prev_cart_prog = cart_prog;

        for (int i = 0; i < 6; ++i) {
            if (active_mask[i] == '0' || !u[i].alive || !u[i].visible) {
                sim.units[i].alive = false;
                etracks[i].valid = false;
                etracks[i].vx = etracks[i].vy = 0;
                continue;
            }
            sim.units[i].alive = true;
            sim.units[i].x = u[i].x; sim.units[i].y = u[i].y; sim.units[i].dir = u[i].dir;
            sim.units[i].hp = u[i].hp; sim.units[i].shield = u[i].shield;
            sim.units[i].radius = WalkNav::rad_for_body(los[i].body);
            if (etracks[i].valid && etracks[i].last_t == t - 1) {
                etracks[i].vx = (etracks[i].vx + (u[i].x - etracks[i].lx) * 2) / 3;
                etracks[i].vy = (etracks[i].vy + (u[i].y - etracks[i].ly) * 2) / 3;
            } else {
                etracks[i].vx = etracks[i].vy = 0;
            }
            etracks[i].valid = true; etracks[i].last_t = t;
            etracks[i].lx = u[i].x; etracks[i].ly = u[i].y;
        }

        if (u[0].double_fire_cd == 0 && last_double_fire_cd > 0) double_armed_shadow = false;
        last_double_fire_cd = u[0].double_fire_cd;
        if (u[0].windup_t == 0) last_empowered_sniper_windup = false;

        if (!u[0].alive) {
            sent_q = {};
            return {ACT_NONE, 0, 0, 0, 0, true};
        }

        const SelfPred sp = predict_self_3ticks(u[0]);
        i64 msg_out = 0;

        auto emit = [&](Action a) -> Action {
            sent_q[0] = sent_q[1];
            sent_q[1] = sent_q[2];
            sent_q[2] = a;
            if (a.kind == ACT_PRIMARY && my_lo.main_w == WEP_SNIPER && sp.double_ready_t > 0) {
                last_empowered_sniper_windup = true;
            }
            if (a.kind == ACT_PRIMARY && sp.double_fire_cd > 0) {
                double_armed_shadow = true;
                double_aim_shadow = norm_mdeg(a.arg0);
            }
            return a;
        };

        // ---- 1. Active Laser / Windup continuations ----
        if (sp.laser_t > 0 || (sp.windup_t > 0 && sp.windup_kind == 6)) {
            i64 best_ang = sp.windup_t > 0 ? sp.windup_arg0 : sp.laser_dir;
            i64 best_val = -1;
            const i64 cur_ang = best_ang;
            for (int i = 3; i < 6; ++i) {
                if (active_mask[i] == '0' || !u[i].alive || !u[i].visible) continue;
                const i64 d = isqrt(dist2(sp.x, sp.y, u[i].x, u[i].y));
                if (d > 140000) continue;
                const i64 ang = predict_aim_dir(sp, u[i], i, 50000);
                i64 val = 20000 - (u[i].hp + u[i].shield) - iabs(angle_diff_mdeg(cur_ang, ang)) / 5;
                if (val > best_val) { best_val = val; best_ang = ang; }
            }
            if (sp.windup_t > 0 && sp.windup_kind == 6 && best_val < 0 && sp.hp < sp.max_hp / 4) {
                return emit({ACT_CANCEL_LASER, 0, 0, 0, msg_out, true});
            }
            return emit({ACT_ULT, best_ang, 0, 0, msg_out, true});
        }

        if (sp.dash_t > 0 || sp.stun_t > 0 || sp.recovery_t > 0 ||
            (sp.windup_t > 0 && (sp.windup_kind == 5 || sp.windup_kind == 7 || sp.windup_kind == 8))) {
            return emit({ACT_NONE, 0, 0, 0, msg_out, true});
        }

        // Select best visible enemy
        int best_enemy = -1;
        i64 best_enemy_sc = -1e15;
        i64 nearest_enemy_d = 1e9;
        for (int i = 3; i < 6; ++i) {
            if (active_mask[i] == '0' || !u[i].alive || !u[i].visible) continue;
            const i64 d = isqrt(dist2(sp.x, sp.y, u[i].x, u[i].y));
            nearest_enemy_d = imin(nearest_enemy_d, d);
            i64 sc = 50000 - d / 2 - (u[i].hp + u[i].shield);
            if (dist2(u[i].x, u[i].y, cart_x, cart_y) <= 16000LL * 16000LL) sc += 15000;
            if (i == enemy_repair_vis) sc += 18000;
            if (u[i].invuln_t > 2) sc -= 40000;
            if (u[i].stun_t > 0 || u[i].laser_t > 0) sc += 8000;
            if (sc > best_enemy_sc) { best_enemy_sc = sc; best_enemy = i; }
        }

        // Sniper windup & Double Sniper 2nd shot continuation
        if (sp.windup_t > 0 && (sp.windup_kind == 3 || sp.windup_kind == 4)) {
            const bool is_main = (sp.windup_kind == 3);
            const i64 act = is_main ? ACT_PRIMARY : ACT_SECONDARY;
            const i64 c = iclamp(17 - sp.windup_t, 1LL, 16LL);
            const i64 k = imax(0LL, c - 8);
            const i64 speed = 3000 + 250 * k;
            const i64 range = 48000 + 4000 * k;
            int sn_tg = -1;
            i64 sn_aim = sp.windup_arg0;
            i64 sn_sc = -1e15;
            bool sn_clear = false;
            for (int i = 3; i < 6; ++i) {
                if (active_mask[i] == '0' || !u[i].alive || !u[i].visible || u[i].invuln_t > 2) continue;
                const i64 d = isqrt(dist2(sp.x, sp.y, u[i].x, u[i].y));
                if (d > 79000) continue;
                const i64 dt = iclamp(tdiv(d, speed), 0LL, 20LL);
                const i64 erad = WalkNav::rad_for_body(los[i].body);
                auto pp = sim.phase_terrain({u[i].x, u[i].y}, {u[i].x + etracks[i].vx * dt, u[i].y + etracks[i].vy * dt}, erad, false);
                const i64 aim = norm_mdeg(atan2_mdeg(pp.y - sp.y, pp.x - sp.x));
                const i64 ox = sp.x + tdiv((sp.radius + 100) * cos_mdeg(aim), TRIG_SCALE);
                const i64 oy = sp.y + tdiv((sp.radius + 100) * sin_mdeg(aim), TRIG_SCALE);
                if (!can_shot_hit(ox, oy, pp.x, pp.y, 400, false)) continue;
                const bool def_blk = (u[i].deflect_t > dt && iabs(angle_diff_mdeg(u[i].deflect_dir, norm_mdeg(aim + 180000))) <= 78000);
                i64 sc = 60000 - d / 2 - (u[i].hp + u[i].shield) - iabs(angle_diff_mdeg(sp.windup_arg0, aim)) / 3 - (def_blk ? 40000 : 0);
                if (i == enemy_repair_vis) sc += 25000;
                if (sc > sn_sc) { sn_sc = sc; sn_tg = i; sn_aim = aim; sn_clear = !def_blk && d <= range - 1000; }
            }
            // Cancel if target gone/blocked or urgent danger!
            i64 ex_m = 0, ey_m = 0, rem_m = 100;
            const bool mort_m = must_evade_mortar(sp, t, ex_m, ey_m, rem_m);
            if ((mort_m && rem_m <= 16) || (sn_tg < 0 && c >= 4) || (nearest_enemy_d <= 7500 && c < 8)) {
                return emit(smart_move(sp, mort_m ? ex_m : cart_x, mort_m ? ey_m : cart_y, projs, u, t, msg_out, true));
            }
            const bool aligned = (iabs(angle_diff_mdeg(sp.windup_arg0, sn_aim)) <= 10000);
            const i64 fire_now = (c >= 8 && sn_tg >= 0 && sn_clear && aligned && (c >= 12 || u[sn_tg].hp + u[sn_tg].shield <= 2100 + 175 * k)) ? 1 : 0;
            return emit({act, sn_aim, fire_now, 0, msg_out, true});
        }
        if (sp.double_fire_cd > 0) {
            const i64 rem_after = sp.double_fire_cd - 1;
            int sn_tg = -1;
            i64 sn_aim = sp.double_aim_dir;
            i64 sn_sc = -1e15;
            for (int i = 3; i < 6; ++i) {
                if (active_mask[i] == '0' || !u[i].alive || !u[i].visible || u[i].invuln_t > 2) continue;
                const i64 d = isqrt(dist2(sp.x, sp.y, u[i].x, u[i].y));
                if (d > 75000) continue;
                const i64 dt = iclamp(tdiv(d, 4000), 0LL, 20LL);
                const i64 erad = WalkNav::rad_for_body(los[i].body);
                auto pp = sim.phase_terrain({u[i].x, u[i].y}, {u[i].x + etracks[i].vx * dt, u[i].y + etracks[i].vy * dt}, erad, false);
                const i64 aim = norm_mdeg(atan2_mdeg(pp.y - sp.y, pp.x - sp.x));
                const i64 ox = sp.x + tdiv((sp.radius + 100) * cos_mdeg(aim), TRIG_SCALE);
                const i64 oy = sp.y + tdiv((sp.radius + 100) * sin_mdeg(aim), TRIG_SCALE);
                if (!can_shot_hit(ox, oy, pp.x, pp.y, 400, true)) continue; // 2nd shot pierces cart!
                i64 sc = 60000 - d / 2 - (u[i].hp + u[i].shield) - iabs(angle_diff_mdeg(sp.double_aim_dir, aim)) / 3;
                if (sc > sn_sc) { sn_sc = sc; sn_tg = i; sn_aim = aim; }
            }
            const bool aligned = (iabs(angle_diff_mdeg(sp.double_aim_dir, sn_aim)) <= 10000);
            const i64 fire_now = (rem_after <= 2 && sn_tg >= 0 && aligned) ? 1 : 0;
            return emit({ACT_PRIMARY, sn_aim, fire_now, 0, msg_out, true});
        }

        // Blade windup continuation
        if (sp.windup_t > 0 && (sp.windup_kind == 1 || sp.windup_kind == 2)) {
            const i64 act = (sp.windup_kind == 1) ? ACT_PRIMARY : ACT_SECONDARY;
            if (best_enemy >= 0) {
                const auto& tg = u[best_enemy];
                const i64 d = isqrt(dist2(sp.x, sp.y, tg.x, tg.y));
                const i64 aim = predict_aim_dir(sp, tg, best_enemy, 100000);
                return emit({act, aim, (d > 4200 && d < 12000) ? 1000LL : 0LL, 0, msg_out, true});
            }
            return emit({act, sp.windup_arg0, 0, 0, msg_out, true});
        }

        // Urgent mortar evasion check (highest priority movement override!)
        i64 esc_x = 0, esc_y = 0, urgent_rem = 100;
        const bool evading_mortar = must_evade_mortar(sp, t, esc_x, esc_y, urgent_rem);

        // ---- 2. Macro Goal & Facility Logic ----
        i64 goal_x = cart_x, goal_y = cart_y;
        bool want_attack_site = false;
        int target_site_id = -1;

        if (team_idx == 1) {
            bool ally_on_cart = false;
            for (int j = 1; j < 3; ++j) {
                if (active_mask[j] == '0' || !u[j].alive) continue;
                if (dist2(u[j].x, u[j].y, cart_x, cart_y) <= 15500LL * 15500LL) ally_on_cart = true;
            }
            const bool cart_urgent = (cart_prog >= 1150) || (cart_vel_prog > 0 && dist2(sp.x, sp.y, cart_x, cart_y) <= 38000LL * 38000LL);

            const auto mq = sim.site_xy(2);
            const i64 dist_m = isqrt(dist2(sp.x, sp.y, mq[0], mq[1]));
            bool mortar_task = (cfg.payload.use_mortar && site_hp[2] > 0 && site_ready[2] <= t + imax(20LL, dist_m / 450) &&
                                (slot_in_team == 1 || dist_m <= 22000) && !cart_urgent && !evading_mortar);

            int undeployed_pad = -1;
            if (cfg.payload.use_guns) {
                if (site_hp[0] > 0 && site_owner[0] < 0 && (slot_in_team == 0 || !u[1].alive) && cart_prog < 950) undeployed_pad = 0;
                else if (site_hp[1] > 0 && site_owner[1] < 0 && (slot_in_team == 1 || !u[1].alive) && !mortar_task) undeployed_pad = 1;
            }

            int rebuild_pad = -1;
            if (!cart_urgent && nearest_enemy_d > 58000 && !evading_mortar) {
                for (int id : {2, 0, 1}) {
                    if (id < 2 && !cfg.payload.use_guns) continue;
                    if (id == 2 && !cfg.payload.use_mortar) continue;
                    if (site_hp[id] <= 0 && ally_repair_pad[1] != id && ally_repair_pad[2] != id) {
                        const auto sq = sim.site_xy(id);
                        if (dist2(sp.x, sp.y, sq[0], sq[1]) <= 45000LL * 45000LL) {
                            rebuild_pad = id; break;
                        }
                    }
                }
            }

            // Execute Facility Actions in interaction range
            if (!evading_mortar && cfg.payload.use_mortar && site_hp[2] > 0 && site_ready[2] <= t &&
                can_interact_site(sp.x, sp.y, 2) && my_repair_pad != 2) {
                // Aim mortar to slow cart & hit attackers WITHOUT blowing up healthy ally on cart!
                auto [cx, cy] = cart_pos_at_progress(cart_prog + (cart_vel_prog > 0 ? 55 : 15));
                i64 best_mx = cx, best_my = cy, best_msc = -1e12;
                std::vector<std::pair<i64, i64>> cands{{cx, cy}};
                for (int i = 3; i < 6; ++i) {
                    if (u[i].alive && u[i].visible) {
                        cands.push_back({iclamp(u[i].x + etracks[i].vx * 30, -94000LL, 94000LL),
                                         iclamp(u[i].y + etracks[i].vy * 30, -82000LL, 82000LL)});
                    }
                }
                for (const auto& c : cands) {
                    if (!NavGrid::inside_hex(cfg, c.first, c.second, 0)) continue;
                    i64 sc = 0;
                    if (dist2(c.first, c.second, cx, cy) <= 24000LL * 24000LL) sc += 1500;
                    for (int i = 3; i < 6; ++i) {
                        if (!u[i].alive || !u[i].visible) continue;
                        const i64 d = isqrt(dist2(c.first, c.second, u[i].x + etracks[i].vx * 30, u[i].y + etracks[i].vy * 30));
                        if (d <= 24000) sc += (25000 - d) / 10;
                    }
                    for (int j = 0; j < 3; ++j) {
                        if (active_mask[j] == '0' || !u[j].alive) continue;
                        const i64 d = isqrt(dist2(c.first, c.second, u[j].x, u[j].y));
                        if (d <= 22000) sc -= (24000 - d) / 6;
                    }
                    if (sc > best_msc) { best_msc = sc; best_mx = c.first; best_my = c.second; }
                }
                if (NavGrid::inside_hex(cfg, best_mx, best_my, 0)) {
                    return emit({ACT_FACILITY, 2, best_mx, best_my, msg_out, true});
                }
            }
            for (int id = 0; id < 2; ++id) {
                if (cfg.payload.use_guns && site_hp[id] > 0 && site_owner[id] < 0 && can_interact_site(sp.x, sp.y, id)) {
                    return emit({ACT_FACILITY, id, 0, 0, msg_out, true});
                }
            }
            if (!evading_mortar && my_repair_pad >= 0 && my_repair_elapsed > 0 && my_repair_elapsed < 97 && nearest_enemy_d > 35000) {
                return emit({ACT_REBUILD, my_repair_pad, 0, 0, msg_out, true});
            }
            if (!evading_mortar && !(my_repair_pad == 2 && my_repair_elapsed >= 97) &&
                rebuild_pad >= 0 && can_interact_site(sp.x, sp.y, rebuild_pad) && nearest_enemy_d > 52000) {
                return emit({ACT_REBUILD, rebuild_pad, 0, 0, msg_out, true});
            }

            auto sentry_approach_pt = [&](int id) -> std::pair<i64, i64> {
                const auto sq = sim.site_xy(id);
                if (id == 2) return {sq[0], sq[1]};
                const i64 dir_to_me = atan2_mdeg(sp.y - sq[1], sp.x - sq[0]);
                return {sq[0] + tdiv(4200 * cos_mdeg(dir_to_me), TRIG_SCALE),
                        sq[1] + tdiv(4200 * sin_mdeg(dir_to_me), TRIG_SCALE)};
            };

            bool def_grab_hp = (hp_on && sp.hp < (sp.max_hp * 60) / 100 && !cart_urgent &&
                                dist2(sp.x, sp.y, cfg.hp_item_x, cfg.hp_item_y) <= 26000LL * 26000LL);
            bool def_grab_sp = (sp_on && sp.sp < 8500 && !cart_urgent && nearest_enemy_d > 14000 &&
                                (ally_on_cart || slot_in_team == 1) &&
                                dist2(sp.x, sp.y, cfg.sp_item_x, cfg.sp_item_y) <= 26000LL * 26000LL);

            if (evading_mortar) {
                goal_x = esc_x; goal_y = esc_y;
            } else if (mortar_task) {
                goal_x = mq[0]; goal_y = mq[1];
            } else if (undeployed_pad >= 0) {
                std::tie(goal_x, goal_y) = sentry_approach_pt(undeployed_pad);
            } else if (rebuild_pad >= 0) {
                std::tie(goal_x, goal_y) = sentry_approach_pt(rebuild_pad);
            } else if (def_grab_hp) {
                goal_x = cfg.hp_item_x; goal_y = cfg.hp_item_y;
            } else if (def_grab_sp) {
                goal_x = cfg.sp_item_x; goal_y = cfg.sp_item_y;
            } else if (my_lo.main_w == WEP_BLADE) {
                if (best_enemy >= 0 && dist2(u[best_enemy].x, u[best_enemy].y, cart_x, cart_y) <= 18000LL * 18000LL) {
                    goal_x = u[best_enemy].x; goal_y = u[best_enemy].y;
                } else {
                    goal_x = cart_x; goal_y = cart_y;
                }
            } else {
                // Ranged defender: hold inside cart if nobody else contesting, else kite from defender side
                if (!ally_on_cart && sp.hp > sp.max_hp / 2) {
                    goal_x = cart_x; goal_y = cart_y;
                } else if (best_enemy >= 0) {
                    const i64 away = atan2_mdeg(sp.y - u[best_enemy].y, sp.x - u[best_enemy].x);
                    goal_x = iclamp(cart_x + tdiv(19000 * cos_mdeg(away), TRIG_SCALE), -93000LL, 93000LL);
                    goal_y = iclamp(cart_y + tdiv(19000 * sin_mdeg(away), TRIG_SCALE), -81000LL, 81000LL);
                } else {
                    goal_x = cart_x; goal_y = cart_y;
                }
            }
        } else {
            // ATTACKER MACRO
            int atk_near_cart = 0;
            for (int j = 0; j < 3; ++j) {
                if (active_mask[j] == '0' || !u[j].alive) continue;
                if (dist2(u[j].x, u[j].y, cart_x, cart_y) <= 15500LL * 15500LL) ++atk_near_cart;
            }
            bool grab_hp = (hp_on && (slot_in_team == 2 || sp.hp < (sp.max_hp * 58) / 100) &&
                            dist2(sp.x, sp.y, cfg.hp_item_x, cfg.hp_item_y) <= 32000LL * 32000LL);
            bool grab_sp = (sp_on && ((slot_in_team == 2 && sp.sp < 8500) || (slot_in_team == 1 && sp.sp < 7500 && atk_near_cart >= 1)) &&
                            dist2(sp.x, sp.y, cfg.sp_item_x, cfg.sp_item_y) <= 32000LL * 32000LL);

            for (int id = 0; id < 2; ++id) {
                if (!cfg.payload.use_guns || site_hp[id] <= 0) continue;
                const auto sq = sim.site_xy(id);
                if (dist2(sq[0], sq[1], cart_x, cart_y) <= 65000LL * 65000LL &&
                    (site_owner[id] >= 0 || (cart_prog < 400 && id == 0 && slot_in_team != 0)) &&
                    dist2(sp.x, sp.y, sq[0], sq[1]) <= 52000LL * 52000LL) {
                    want_attack_site = true; target_site_id = id; break;
                }
            }

            if (evading_mortar) {
                goal_x = esc_x; goal_y = esc_y;
            } else if (grab_hp) {
                goal_x = cfg.hp_item_x; goal_y = cfg.hp_item_y;
            } else if (grab_sp) {
                goal_x = cfg.sp_item_x; goal_y = cfg.sp_item_y;
            } else if (my_lo.main_w == WEP_BLADE) {
                if (best_enemy >= 0 && dist2(u[best_enemy].x, u[best_enemy].y, cart_x, cart_y) <= 13500LL * 13500LL) {
                    goal_x = u[best_enemy].x; goal_y = u[best_enemy].y;
                } else {
                    const i64 threat_x = (best_enemy >= 0) ? u[best_enemy].x : 0;
                    const i64 threat_y = (best_enemy >= 0) ? u[best_enemy].y : 60000;
                    const i64 hide_dir = atan2_mdeg(cart_y - threat_y, cart_x - threat_x);
                    goal_x = iclamp(cart_x + tdiv(7000 * cos_mdeg(hide_dir), TRIG_SCALE), -93000LL, 93000LL);
                    goal_y = iclamp(cart_y + tdiv(7000 * sin_mdeg(hide_dir), TRIG_SCALE), -81000LL, 81000LL);
                }
            } else {
                // Ranged Attacker: stay inside safe back edge of cart circle, kite away from approaching enemy Blades!
                if (best_enemy >= 0 && los[best_enemy].main_w == WEP_BLADE &&
                    dist2(sp.x, sp.y, u[best_enemy].x, u[best_enemy].y) <= 15000LL * 15000LL) {
                    const i64 away = atan2_mdeg(sp.y - u[best_enemy].y, sp.x - u[best_enemy].x);
                    goal_x = iclamp(cart_x + tdiv(12000 * cos_mdeg(away), TRIG_SCALE), -93000LL, 93000LL);
                    goal_y = iclamp(cart_y + tdiv(12000 * sin_mdeg(away), TRIG_SCALE), -81000LL, 81000LL);
                } else if (atk_near_cart < 2 || dist2(sp.x, sp.y, cart_x, cart_y) > 13500LL * 13500LL) {
                    const i64 threat_x = (best_enemy >= 0) ? u[best_enemy].x : 0;
                    const i64 threat_y = (best_enemy >= 0) ? u[best_enemy].y : 60000;
                    const i64 hide_dir = atan2_mdeg(cart_y - threat_y, cart_x - threat_x);
                    goal_x = iclamp(cart_x + tdiv(8000 * cos_mdeg(hide_dir), TRIG_SCALE), -93000LL, 93000LL);
                    goal_y = iclamp(cart_y + tdiv(8000 * sin_mdeg(hide_dir), TRIG_SCALE), -81000LL, 81000LL);
                } else {
                    goal_x = cart_x; goal_y = cart_y;
                }
            }
        }

        // ---- 3. Defensive Skills (Proactive Deflect vs Blades & Incoming Shots, Shield) ----
        if (my_lo.def_s == DEF_SHIELD && sp.cd_def == 0) {
            int sh_tg = -1;
            i64 lowest_pct = (nearest_enemy_d <= 24000) ? 102 : 88;
            for (int j = 0; j < 3; ++j) {
                if (active_mask[j] == '0' || !u[j].alive) continue;
                if (dist2(sp.x, sp.y, u[j].x, u[j].y) > 16000LL * 16000LL) continue;
                const i64 pct = (u[j].hp * 100) / imax(1LL, u[j].max_hp) - (j == 0 ? 5 : 0);
                if (u[j].shield < 1000 && pct < lowest_pct) { lowest_pct = pct; sh_tg = j; }
            }
            if (sh_tg >= 0 && (nearest_enemy_d <= 55000 || evading_mortar)) {
                return emit({ACT_DEF_SKILL, sh_tg, 0, 0, msg_out, true});
            }
        }
        if (my_lo.def_s == DEF_DEFLECT && sp.cd_def == 0 && sp.deflect_t == 0 && sp.deflect_delay_t == 0) {
            i64 threat_dir = -1;
            i64 threat_val = 0;
            for (const auto& pr : projs) {
                if (pr.team == 0 || pr.kind == 3) continue;
                const i64 reach = sp.radius + pr.radius - 100;
                const i64 ex = pr.x + pr.vx * 10, ey = pr.y + pr.vy * 10;
                if (Game::seg_circle_dist2(pr.x, pr.y, ex, ey, sp.x, sp.y) <= reach * reach &&
                    !NavGrid::segment_hits_wall(cfg, pr.x, pr.y, sp.x, sp.y, pr.radius)) {
                    const i64 v = (pr.kind == 1 || pr.kind == 2) ? 35 : (pr.kind == 4 ? 14 : (pr.kind == 5 ? (sp.hp <= 4500 ? 30 : 8) : 10));
                    if (v > threat_val) {
                        threat_val = v;
                        threat_dir = norm_mdeg(atan2_mdeg(pr.y - sp.y, pr.x - sp.x));
                    }
                }
            }
            // Proactive Deflect against enemy Blade approaching within 10500 (since Deflect takes 4 ticks to expand!)
            for (int i = 3; i < 6; ++i) {
                if (active_mask[i] == '0' || !u[i].alive || !u[i].visible) continue;
                if (los[i].main_w == WEP_BLADE || los[i].sub_w == WEP_BLADE) {
                    const i64 d2 = dist2(sp.x, sp.y, u[i].x, u[i].y);
                    if (d2 <= 10200LL * 10200LL && u[i].stun_t == 0 && u[i].recovery_t == 0) {
                        threat_val = 45;
                        threat_dir = norm_mdeg(atan2_mdeg(u[i].y - sp.y, u[i].x - sp.x));
                    }
                }
                // Or active Sniper windup aimed near us
                if ((u[i].windup_kind == 3 || u[i].windup_kind == 4) && u[i].windup_t > 0 && u[i].windup_t <= 6) {
                    const i64 aim_to_me = atan2_mdeg(sp.y - u[i].y, sp.x - u[i].x);
                    if (iabs(angle_diff_mdeg(u[i].windup_arg0, aim_to_me)) <= 12000 &&
                        can_shot_hit(u[i].x, u[i].y, sp.x, sp.y, 400, false)) {
                        threat_val = 40;
                        threat_dir = norm_mdeg(atan2_mdeg(u[i].y - sp.y, u[i].x - sp.x));
                    }
                }
            }
            if (threat_val >= 14 && threat_dir >= 0) {
                return emit({ACT_DEF_SKILL, threat_dir, 0, 0, msg_out, true});
            }
        }

        if (my_lo.def_s == DEF_GROWTH && sp.cd_def == 0 && sp.hp < (sp.max_hp * 78) / 100) {
            return emit({ACT_DEF_SKILL, 0, 0, 0, msg_out, true});
        }

        // ---- 4. Ultimates ----
        if (sp.sp >= cfg.sp_max) {
            if (my_lo.ult_s == ULT_BLESS) {
                int bless_tg = -1;
                bool need_bless = false;
                i64 worst_pct = 100;
                for (int j = 0; j < 3; ++j) {
                    if (active_mask[j] == '0' || !u[j].alive) continue;
                    const i64 pct = (u[j].hp * 100) / imax(1LL, u[j].max_hp);
                    if (pct < 55) need_bless = true;
                    if (u[j].ult_target_cd[ULT_BLESS] == 0 && dist2(sp.x, sp.y, u[j].x, u[j].y) <= BLESS_TARGET_RANGE * BLESS_TARGET_RANGE) {
                        if (pct < worst_pct) { worst_pct = pct; bless_tg = j; }
                    }
                }
                // Also Bless if trapped inside urgent mortar!
                if (evading_mortar && urgent_rem <= 8 && u[0].ult_target_cd[ULT_BLESS] == 0) {
                    bless_tg = 0; need_bless = true;
                }
                if (bless_tg >= 0 && (need_bless || (team_idx == 0 && cart_prog >= 1480))) {
                    return emit({ACT_ULT, bless_tg, 0, 0, msg_out, true});
                }
            } else if (my_lo.ult_s == ULT_LASER) {
                // Fire Laser only when high-value hit is likely (target close/slowed/stunned/sniper-windup or aligned with sentry)
                int l_target = -1;
                i64 l_ang = 0;
                i64 l_best = 0;
                for (int i = 3; i < 6; ++i) {
                    if (active_mask[i] == '0' || !u[i].alive || !u[i].visible) continue;
                    const i64 d = isqrt(dist2(sp.x, sp.y, u[i].x, u[i].y));
                    if (d > 65000 || u[i].invuln_t > 15) continue;
                    const bool immobile = (u[i].stun_t > 0 || u[i].windup_kind == 3 || u[i].windup_kind == 4 || u[i].laser_t > 0 || i == enemy_repair_vis);
                    if (d > 42000 && !immobile && dist2(u[i].x, u[i].y, cart_x, cart_y) > 16000LL * 16000LL) continue;
                    const i64 ang = predict_aim_dir(sp, u[i], i, 50000);
                    i64 sc = 12000 - d / 15 + (immobile ? 8000 : 0);
                    if (dist2(u[i].x, u[i].y, cart_x, cart_y) <= 16000LL * 16000LL) sc += 5000;
                    if (sc > l_best) { l_best = sc; l_target = i; l_ang = ang; }
                }
                if (l_target >= 0) return emit({ACT_ULT, l_ang, 0, 0, msg_out, true});
            } else if (my_lo.ult_s == ULT_DEATH) {
                int dtg = -1;
                i64 dbest = -1;
                for (int i = 3; i < 6; ++i) {
                    if (active_mask[i] == '0' || !u[i].alive || !u[i].visible) continue;
                    if (u[i].ult_target_cd[ULT_DEATH] > 0 || u[i].invuln_t > 15 || u[i].bless_t > 10) continue;
                    if (dist2(sp.x, sp.y, u[i].x, u[i].y) > 78000LL * 78000LL) continue;
                    const i64 ehp = u[i].hp + u[i].shield;
                    i64 sc = 22000 - ehp;
                    if (ehp <= 13500) sc += 14000;
                    else if (u[i].hp * 100 <= u[i].max_hp * 75) sc += 4000;
                    if (dist2(u[i].x, u[i].y, cart_x, cart_y) <= 16000LL * 16000LL) sc += 2500;
                    if (sc > dbest) { dbest = sc; dtg = i; }
                }
                if (dtg >= 0) return emit({ACT_ULT, dtg, 0, 0, msg_out, true});
            } else if (my_lo.ult_s == ULT_PHANTOM) {
                int ptg = -1;
                i64 psc = -1;
                const i64 sp_guard2 = (cfg.spawn_r + 2000) * (cfg.spawn_r + 2000);
                if (sp.hp >= (sp.max_hp * 45) / 100 && (sp.cd_main <= 18 || sp.cd_sub <= 18 || sp.cd_skill == 0)) {
                    for (int i = 3; i < 6; ++i) {
                        if (active_mask[i] == '0' || !u[i].alive || !u[i].visible) continue;
                        if (u[i].ult_target_cd[ULT_PHANTOM] > 0 || u[i].invuln_t > 12) continue;
                        if (dist2(u[i].x, u[i].y, 0LL, cfg.hex_h) <= sp_guard2) continue;
                        const i64 d2 = dist2(sp.x, sp.y, u[i].x, u[i].y);
                        if (d2 > 58000LL * 58000LL) continue;
                        i64 sc = 20000 - (u[i].hp + u[i].shield);
                        if (i == enemy_repair_vis) sc += 20000;
                        if (los[i].main_w == WEP_SNIPER || los[i].main_w == WEP_STAFF) sc += 8000;
                        if (dist2(u[i].x, u[i].y, cart_x, cart_y) <= 16500LL * 16500LL) sc += 8000;
                        if (u[i].hp + u[i].shield <= 10000) sc += 10000;
                        if (sc > psc) { psc = sc; ptg = i; }
                    }
                }
                if (ptg >= 0) return emit({ACT_ULT, ptg, 0, 0, msg_out, true});
            }
        }

        // ---- 5. Evade Mortar if critically urgent (allow moving or dashing out immediately!) ----
        if (evading_mortar && urgent_rem <= 15) {
            return emit(smart_move(sp, goal_x, goal_y, projs, u, t, msg_out, true));
        }

        // ---- 6. Combat Attacks & Healing ----
        const bool can_main = (sp.cd_main == 0 && sp.cd_gcd == 0);
        const bool can_sub = (sp.cd_sub == 0 && sp.cd_gcd == 0);

        if (sp.cd_skill == 0) {
            if (my_lo.main_w == WEP_BLADE && best_enemy >= 0 && dist2(sp.x, sp.y, u[best_enemy].x, u[best_enemy].y) <= 10500LL * 10500LL) {
                return emit({ACT_SKILL, 0, 0, 0, msg_out, true});
            }
            if (my_lo.main_w == WEP_STAFF) {
                std::vector<std::pair<i64, i64>> tcands;
                for (int i = 3; i < 6; ++i) {
                    if (active_mask[i] == '0' || !u[i].alive || !u[i].visible) continue;
                    const i64 erad = WalkNav::rad_for_body(los[i].body);
                    auto pp = sim.phase_terrain({u[i].x, u[i].y}, {u[i].x + etracks[i].vx * 11, u[i].y + etracks[i].vy * 11}, erad, false);
                    tcands.push_back({pp.x, pp.y});
                }
                for (int j = 0; j < 3; ++j) {
                    if (active_mask[j] == '0' || !u[j].alive) continue;
                    tcands.push_back({u[j].x, u[j].y});
                }
                tcands.push_back({cart_x, cart_y});
                i64 best_tx = 0, best_ty = 0, best_tsc = 0;
                for (const auto& c : tcands) {
                    if (!NavGrid::inside_hex(cfg, c.first, c.second, 0)) continue;
                    if (dist2(sp.x, sp.y, c.first, c.second) > 60000LL * 60000LL) continue;
                    i64 sc = 0;
                    for (int i = 3; i < 6; ++i) {
                        if (active_mask[i] == '0' || !u[i].alive || !u[i].visible) continue;
                        if (u[i].unstop_t > 8 || u[i].deflect_t > 8 || u[i].invuln_t > 8) continue;
                        const i64 erad = WalkNav::rad_for_body(los[i].body);
                        auto pp = sim.phase_terrain({u[i].x, u[i].y}, {u[i].x + etracks[i].vx * 11, u[i].y + etracks[i].vy * 11}, erad, false);
                        const i64 rr = 3200 + erad - 150;
                        if (dist2(c.first, c.second, pp.x, pp.y) <= rr * rr) {
                            sc += 260;
                            if (dist2(pp.x, pp.y, cart_x, cart_y) <= 16000LL * 16000LL || u[i].windup_t > 0 || i == enemy_repair_vis) sc += 100;
                        }
                    }
                    for (int j = 0; j < 3; ++j) {
                        if (active_mask[j] == '0' || !u[j].alive) continue;
                        const i64 rr = 3200 + WalkNav::rad_for_body(los[j].body) - 150;
                        if (dist2(c.first, c.second, u[j].x, u[j].y) <= rr * rr) {
                            if (u[j].hp < (u[j].max_hp * 90) / 100 || dist2(u[j].x, u[j].y, cart_x, cart_y) <= 16000LL * 16000LL) sc += 120;
                        }
                    }
                    if (sc > best_tsc) { best_tsc = sc; best_tx = c.first; best_ty = c.second; }
                }
                if (best_tsc >= 240) {
                    return emit({ACT_SKILL, best_tx, best_ty, 0, msg_out, true});
                }
            }
            if (my_lo.main_w == WEP_SNIPER && sp.double_ready_t == 0 && best_enemy >= 0 &&
                dist2(sp.x, sp.y, u[best_enemy].x, u[best_enemy].y) <= 75000LL * 75000LL &&
                can_shot_hit(sp.x, sp.y, u[best_enemy].x, u[best_enemy].y, 400, false)) {
                return emit({ACT_SKILL, 0, 0, 0, msg_out, true});
            }
            if (my_lo.main_w == WEP_ENERGY && sp.overload_t == 0) {
                bool shootable_now = false;
                if (best_enemy >= 0 && dist2(sp.x, sp.y, u[best_enemy].x, u[best_enemy].y) <= 49000LL * 49000LL &&
                    can_shot_hit(sp.x, sp.y, u[best_enemy].x, u[best_enemy].y, ENERGY_BOLT_RADIUS, false)) {
                    shootable_now = true;
                } else if (team_idx == 0 && target_site_id >= 0 &&
                           dist2(sp.x, sp.y, sim.site_xy(target_site_id)[0], sim.site_xy(target_site_id)[1]) <= 49000LL * 49000LL) {
                    shootable_now = true;
                }
                if (shootable_now) return emit({ACT_SKILL, 0, 0, 0, msg_out, true});
            }
        }

        // Blade attack (tight reach check so we don't whiff!)
        for (int is_main : {1, 0}) {
            const int w = is_main ? my_lo.main_w : my_lo.sub_w;
            if (w != WEP_BLADE) continue;
            if (!(is_main ? can_main : can_sub)) continue;
            const i64 act = is_main ? ACT_PRIMARY : ACT_SECONDARY;
            if (best_enemy >= 0) {
                const auto& tg = u[best_enemy];
                const i64 rad = WalkNav::rad_for_body(los[best_enemy].body);
                const i64 reach = sp.radius + 6000 + rad - 100;
                const i64 pred_x = tg.x + etracks[best_enemy].vx * 3;
                const i64 pred_y = tg.y + etracks[best_enemy].vy * 3;
                // Strict reach check (no +1200 overshoot unless enemy is slowed/stunned/walking into us)
                const i64 margin = (tg.stun_t > 0 || tg.laser_t > 0 || tg.recovery_t > 0) ? 500 : 300;
                if (dist2(sp.x, sp.y, pred_x, pred_y) <= (reach + margin) * (reach + margin) &&
                    dist2(sp.x, sp.y, tg.x, tg.y) <= (reach + 700) * (reach + 700)) {
                    const i64 aim = norm_mdeg(atan2_mdeg(pred_y - sp.y, pred_x - sp.x));
                    return emit({act, aim, 0, 0, msg_out, true});
                }
            }
            if (team_idx == 0) {
                for (int id = 0; id < 3; ++id) {
                    if (site_hp[id] <= 0 || (id < 2 && !cfg.payload.use_guns)) continue;
                    const auto q = sim.site_xy(id);
                    const i64 r = sp.radius + 6000 + 1600;
                    if (dist2(sp.x, sp.y, q[0], q[1]) <= r * r) {
                        return emit({act, norm_mdeg(atan2_mdeg(q[1] - sp.y, q[0] - sp.x)), 0, 0, msg_out, true});
                    }
                }
            }
        }

        // Staff heal (NEVER interrupt Empower Blade or close melee finish!)
        if (((my_lo.main_w == WEP_STAFF && can_main) || (my_lo.sub_w == WEP_STAFF && can_sub)) && sp.empower_blade_t == 0) {
            int heal_tg = -1;
            i64 max_missing = 1200;
            for (int j = 0; j < 3; ++j) {
                if (active_mask[j] == '0' || !u[j].alive) continue;
                if (dist2(sp.x, sp.y, u[j].x, u[j].y) > 39500LL * 39500LL) continue;
                const i64 miss = u[j].max_hp - u[j].hp;
                if (miss > max_missing) { max_missing = miss; heal_tg = j; }
            }
            const bool urgent_ally = (heal_tg >= 0 && u[heal_tg].hp * 100 / imax(1LL, u[heal_tg].max_hp) < 60);
            if (heal_tg >= 0 && (urgent_ally || nearest_enemy_d > 14000)) {
                const i64 act = (my_lo.main_w == WEP_STAFF && can_main) ? ACT_PRIMARY : ACT_SECONDARY;
                return emit({act, heal_tg, 0, 0, msg_out, true});
            }
        }

        // Sniper attack (start windup!)
        for (int is_main : {1, 0}) {
            const int w = is_main ? my_lo.main_w : my_lo.sub_w;
            if (w != WEP_SNIPER) continue;
            if (!(is_main ? can_main : can_sub)) continue;
            const i64 act = is_main ? ACT_PRIMARY : ACT_SECONDARY;
            int sn_tg = -1;
            i64 sn_aim = 0;
            i64 sn_sc = -1e15;
            for (int i = 3; i < 6; ++i) {
                if (active_mask[i] == '0' || !u[i].alive || !u[i].visible || u[i].invuln_t > 8) continue;
                const i64 d2 = dist2(sp.x, sp.y, u[i].x, u[i].y);
                if (d2 > 76000LL * 76000LL) continue;
                const i64 d = isqrt(d2);
                const i64 dt = iclamp(tdiv(d, 4000) + 8, 0LL, 24LL);
                const i64 erad = WalkNav::rad_for_body(los[i].body);
                auto pp = sim.phase_terrain({u[i].x, u[i].y}, {u[i].x + etracks[i].vx * dt, u[i].y + etracks[i].vy * dt}, erad, false);
                const i64 aim = norm_mdeg(atan2_mdeg(pp.y - sp.y, pp.x - sp.x));
                const i64 ox = sp.x + tdiv((sp.radius + 100) * cos_mdeg(aim), TRIG_SCALE);
                const i64 oy = sp.y + tdiv((sp.radius + 100) * sin_mdeg(aim), TRIG_SCALE);
                if (!can_shot_hit(ox, oy, pp.x, pp.y, 400, false)) continue;
                i64 sc = 60000 - d / 2 - (u[i].hp + u[i].shield);
                if (i == enemy_repair_vis) sc += 25000;
                if (dist2(u[i].x, u[i].y, cart_x, cart_y) <= 16000LL * 16000LL) sc += 12000;
                if (sc > sn_sc) { sn_sc = sc; sn_tg = i; sn_aim = aim; }
            }
            if (sn_tg >= 0) return emit({act, sn_aim, 0, 0, msg_out, true});
        }

        // Energy Bolt attack (validate terrain-clamped predicted target + actual spawn offset!)
        for (int is_main : {1, 0}) {
            const int w = is_main ? my_lo.main_w : my_lo.sub_w;
            if (w != WEP_ENERGY) continue;
            if (!(is_main ? can_main : can_sub)) continue;
            const i64 act = is_main ? ACT_PRIMARY : ACT_SECONDARY;
            int shoot_tg = -1;
            i64 shoot_aim = 0;
            i64 shoot_sc = -1e15;
            for (int i = 3; i < 6; ++i) {
                if (active_mask[i] == '0' || !u[i].alive || !u[i].visible) continue;
                const i64 d2 = dist2(sp.x, sp.y, u[i].x, u[i].y);
                if (d2 > 50000LL * 50000LL || u[i].invuln_t > 2) continue;
                const i64 d = isqrt(d2);
                const i64 dt = iclamp(tdiv(d, 2000), 0LL, 24LL);
                const i64 erad = WalkNav::rad_for_body(los[i].body);
                auto pred_pos = sim.phase_terrain({u[i].x, u[i].y}, {u[i].x + etracks[i].vx * dt, u[i].y + etracks[i].vy * dt}, erad, false);
                const i64 aim = norm_mdeg(atan2_mdeg(pred_pos.y - sp.y, pred_pos.x - sp.x));
                if (u[i].deflect_t > dt && iabs(angle_diff_mdeg(u[i].deflect_dir, norm_mdeg(aim + 180000))) <= 78000) continue;
                const i64 ox = sp.x + tdiv((sp.radius + 100) * cos_mdeg(aim), TRIG_SCALE);
                const i64 oy = sp.y + tdiv((sp.radius + 100) * sin_mdeg(aim), TRIG_SCALE);
                if (!can_shot_hit(ox, oy, pred_pos.x, pred_pos.y, ENERGY_BOLT_RADIUS + 100, false)) continue;
                if (!can_shot_hit(ox, oy, u[i].x, u[i].y, ENERGY_BOLT_RADIUS, false) && d > 20000) continue;
                i64 sc = 50000 - d / 2 - (u[i].hp + u[i].shield);
                if (i == enemy_repair_vis) sc += 22000;
                if (dist2(u[i].x, u[i].y, cart_x, cart_y) <= 16000LL * 16000LL) sc += 10000;
                if (sc > shoot_sc) { shoot_sc = sc; shoot_tg = i; shoot_aim = aim; }
            }
            // Prefer destroying threatening Sentry when no low-HP or repairing enemy is open
            if (team_idx == 0 && (shoot_tg < 0 || (shoot_sc < 38000 && target_site_id >= 0))) {
                for (int id = 0; id < 2; ++id) {
                    if (!cfg.payload.use_guns || site_hp[id] <= 0) continue;
                    const auto q = sim.site_xy(id);
                    if (dist2(sp.x, sp.y, q[0], q[1]) <= 49500LL * 49500LL &&
                        can_shot_hit(sp.x, sp.y, q[0], q[1], ENERGY_BOLT_RADIUS, false)) {
                        return emit({act, norm_mdeg(atan2_mdeg(q[1] - sp.y, q[0] - sp.x)), 0, 0, msg_out, true});
                    }
                }
            }
            if (shoot_tg >= 0) return emit({act, shoot_aim, 0, 0, msg_out, true});
        }

        // ---- 7. Move toward macro goal ----
        if (my_lo.move_s == MOVE_HASTE && sp.cd_move == 0 && sp.spawn_haste_t == 0) {
            if (dist2(sp.x, sp.y, goal_x, goal_y) > 15000LL * 15000LL) {
                return emit({ACT_MOVE_SKILL, 0, 0, 0, msg_out, true});
            }
        }
        return emit(smart_move(sp, goal_x, goal_y, projs, u, t, msg_out, true));
    }

    int run() {
        {
            std::istringstream iss(next_line());
            iss >> cfg.steps >> cfg.hex_r >> cfg.hex_h >> cfg.spawn_r
                >> cfg.zone_x >> cfg.zone_y >> cfg.zone_r
                >> cfg.hp_item_x >> cfg.sp_item_x >> cfg.item_r;
        }
        int n_teams = 2, n_active = 5, coord_mode = 0;
        i64 step_ms = 0, first_ms = 0;
        {
            std::istringstream iss(next_line());
            iss >> team_idx >> slot_in_team >> abs_slot >> n_teams >> n_active >> step_ms >> first_ms >> coord_mode;
        }
        active_mask = next_line();

        size_t nw = 0, nwt = 0;
        {
            std::istringstream iss(next_line());
            iss >> nw >> nwt;
        }
        cfg.walls.resize(nw);
        cfg.waters.resize(nwt);
        for (size_t i = 0; i < nw; ++i) {
            std::istringstream iss(next_line());
            iss >> cfg.walls[i].x0 >> cfg.walls[i].y0 >> cfg.walls[i].x1 >> cfg.walls[i].y1;
        }
        for (size_t i = 0; i < nwt; ++i) {
            std::istringstream iss(next_line());
            iss >> cfg.waters[i].x0 >> cfg.waters[i].y0 >> cfg.waters[i].x1 >> cfg.waters[i].y1;
        }

        cfg.payload.enabled = true;
        cfg.payload.v3 = true;
        size_t n_ext_hdr = 0;
        {
            std::istringstream iss(next_line());
            iss >> n_ext_hdr;
        }
        std::vector<std::string> map_ext(n_ext_hdr);
        for (size_t i = 0; i < n_ext_hdr; ++i) map_ext[i] = next_line();
        for (size_t i = 0; i < map_ext.size(); ++i) {
            std::istringstream iss(map_ext[i]);
            std::string tag; iss >> tag;
            if (tag == "VARIANT") {
                int mir = 0, tm = 0;
                iss >> variant >> mir >> tm;
                mirror = (mir != 0);
                cfg.payload.variant = variant;
                cfg.payload.mirror = mirror;
                cfg.payload.use_mortar = (variant != 15 && variant != 16);
                cfg.payload.use_guns = (variant != 16);
                cfg.payload.mortar_reveal_delay = (variant == 21 ? 20 : 0);
            } else if (tag == "ITEM_POS") {
                iss >> cfg.hp_item_x >> cfg.hp_item_y >> cfg.sp_item_x >> cfg.sp_item_y;
            } else if (tag == "TRACK") {
                size_t cnt = 0; iss >> cnt;
                cfg.payload.track.clear();
                for (size_t k = 0; k < cnt && i + 1 < map_ext.size(); ++k) {
                    std::istringstream ps(map_ext[++i]);
                    i64 x = 0, y = 0; ps >> x >> y;
                    cfg.payload.track.push_back({x, y});
                }
            } else if (tag == "LEDGE") {
                size_t cnt = 0; iss >> cnt;
                cfg.payload.ledges.clear();
                for (size_t k = 0; k < cnt && i + 1 < map_ext.size(); ++k) {
                    std::istringstream ls(map_ext[++i]);
                    std::array<i64, 5> e{};
                    ls >> e[0] >> e[1] >> e[2] >> e[3] >> e[4];
                    cfg.payload.ledges.push_back(e);
                }
            } else if (tag == "SITES") {
                size_t cnt = 0; iss >> cnt;
                cfg.payload.towers.resize(2);
                for (size_t k = 0; k < cnt && i + 1 < map_ext.size(); ++k) {
                    std::istringstream ss(map_ext[++i]);
                    int id = 0, kind = 0; i64 x = 0, y = 0;
                    ss >> id >> x >> y >> kind;
                    if (id >= 0 && id < 2) cfg.payload.towers[id] = {x, y};
                    else if (id == 2) cfg.payload.mortar = {x, y};
                }
            }
        }

        {
            std::istringstream iss(next_line());
            int nprev = 2;
            iss >> round_idx >> nprev;
            for (int k = 0; k < nprev; ++k) {
                i64 sc = -1; iss >> sc;
                if (k < 2) prev_scores[k] = sc;
            }
            for (int i = 0; i < 6; ++i) {
                std::istringstream ls(next_line());
                ls >> prev_los[i].body >> prev_los[i].main_w >> prev_los[i].sub_w
                   >> prev_los[i].move_s >> prev_los[i].def_s >> prev_los[i].ult_s;
            }
        }

        sim = Game(cfg, 1, false);
        wnav.build(sim);

        Loadout init_lo = default_loadout(team_idx, slot_in_team);
        std::cout << init_lo.body << ' ' << init_lo.main_w << ' ' << init_lo.sub_w << ' '
                  << init_lo.move_s << ' ' << init_lo.def_s << ' ' << init_lo.ult_s
                  << (team_idx == 1 ? " TURRET_AI" : "") << std::endl;

        Loadout init_los[6]{};
        for (int i = 0; i < 6; ++i) {
            std::istringstream iss(next_line());
            iss >> init_los[i].body >> init_los[i].main_w >> init_los[i].sub_w
                >> init_los[i].move_s >> init_los[i].def_s >> init_los[i].ult_s;
        }
        std::cout << 0 << std::endl;

        next_line();
        Loadout req_lo = init_los[0];
        if (req_lo.body < 0 || req_lo.body > 2) req_lo = init_lo;
        if (round_idx >= 1 && slot_in_team == 2 && init_los[0] != default_loadout(team_idx, 2)) {
            req_lo = default_loadout(team_idx, 2);
        }
        std::cout << req_lo.body << ' ' << req_lo.main_w << ' ' << req_lo.sub_w << ' '
                  << req_lo.move_s << ' ' << req_lo.def_s << ' ' << req_lo.ult_s << std::endl;

        for (int i = 0; i < 6; ++i) {
            std::istringstream iss(next_line());
            iss >> los[i].body >> los[i].main_w >> los[i].sub_w
                >> los[i].move_s >> los[i].def_s >> los[i].ult_s;
        }
        my_lo = los[0];

        std::string step_line;
        while (std::getline(std::cin, step_line)) {
            if (!step_line.empty() && step_line.back() == '\r') step_line.pop_back();
            if (step_line.empty()) continue;
            std::istringstream hdr(step_line);
            i64 t = 0, left = 0;
            int nt = 0;
            hdr >> t >> left >> nt;
            std::vector<i64> scores(static_cast<size_t>(nt));
            for (int i = 0; i < nt; ++i) hdr >> scores[size_t(i)];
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
            std::vector<std::string> ext(n_ext);
            for (size_t i = 0; i < n_ext; ++i) ext[i] = next_line();

            Action act = decide(t, left, hp_on, hp_tmr, sp_on, sp_tmr, u, projs, ext);
            std::cout << act.kind << ' ' << act.arg0 << ' ' << act.arg1 << ' ' << act.arg2 << ' ' << act.msg << '\n' << std::flush;
        }
        return 0;
    }
};

} // namespace

int main() {
    std::ios::sync_with_stdio(false);
    const std::string header = next_line();
    if (header == "HEXARENA_TURRET 1") {
        return turret::run(TurretAI{});
    }
    std::string magic, mode;
    int proto = 0, rev = 0;
    {
        std::istringstream iss(header);
        if (!(iss >> magic >> proto >> mode >> rev)) return 0;
    }
    auto bot = std::make_unique<Bot>();
    return bot->run();
}
