// p1 Payload V3 bot v2 + independent TURRET_AI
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
// Independent TURRET_AI (Payload Defense)
// ============================================================================
struct TurretState {
    bool inited = false;
    i64 last_t = -100;
    i64 est_heading = 0;
    struct Track {
        bool valid = false;
        i64 x = 0, y = 0, vx = 0, vy = 0, last_t = -100;
    };
    Track tr[3]{};

    static bool ledge_blocks_shot(const std::vector<std::array<i64, 5>>& ledges,
                                  i64 x0, i64 y0, i64 x1, i64 y1, i64 rad) {
        if (x0 == x1 && y0 == y1) return false;
        auto ori = [](i64 ax, i64 ay, i64 bx, i64 by, i64 cx, i64 cy) {
            return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
        };
        const i64 r2 = imax(1LL, rad) * imax(1LL, rad);
        for (const auto& e : ledges) {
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

    static bool wall_blocks(const std::vector<std::array<i64, 4>>& walls,
                            i64 x0, i64 y0, i64 x1, i64 y1, i64 rad) {
        for (const auto& w : walls) {
            if (NavGrid::segment_hits_rect(x0, y0, x1, y1, w[0] - rad, w[1] - rad, w[2] + rad, w[3] + rad))
                return true;
        }
        return false;
    }

    static bool cart_blocks(i64 cx, i64 cy, i64 x0, i64 y0, i64 x1, i64 y1, i64 rad) {
        const i64 r = 3700 + rad;
        return Game::seg_circle_dist2(x0, y0, x1, y1, cx, cy) < r * r;
    }

    int decide(const turret::Observation& o) {
        if (!inited) {
            inited = true;
            est_heading = norm_mdeg(atan2_mdeg(o.cart_y - o.y, o.cart_x - o.x));
        }
        const i64 dt_obs = o.t - last_t;
        last_t = o.t;
        for (int i = 0; i < 3; ++i) {
            const auto& u = o.units[i];
            if (u.visible) {
                if (tr[i].valid && dt_obs > 0 && dt_obs <= 4) {
                    i64 nvx = (u.x - tr[i].x) / dt_obs;
                    i64 nvy = (u.y - tr[i].y) / dt_obs;
                    if (nvx * nvx + nvy * nvy <= 2600LL * 2600LL) {
                        tr[i].vx = (tr[i].vx + nvx * 2) / 3;
                        tr[i].vy = (tr[i].vy + nvy * 2) / 3;
                    } else {
                        tr[i].vx = tr[i].vy = 0;
                    }
                } else {
                    tr[i].vx = tr[i].vy = 0;
                }
                tr[i].x = u.x; tr[i].y = u.y; tr[i].last_t = o.t; tr[i].valid = true;
            } else {
                tr[i].valid = false;
                tr[i].vx = tr[i].vy = 0;
            }
        }

        const bool high = (o.burst == 3);
        const i64 bspeed = high ? SENTRY_HIGH_SPEED : 2000;
        const i64 brad = high ? SENTRY_HIGH_RADIUS : ENERGY_BOLT_RADIUS;
        const i64 range = 65000;

        bool any_legal_in_range = false;
        struct Cand {
            int idx;
            i64 px, py;
            i64 dir;
            i64 dist;
            bool clear_wall;
            bool clear_cart;
            i64 score;
        };
        std::vector<Cand> cands;
        cands.reserve(3);

        for (int i = 0; i < 3; ++i) {
            const auto& u = o.units[i];
            if (!u.visible || u.spawn) continue;
            i64 cur_d = dist_pt(o.x, o.y, u.x, u.y);
            if (cur_d <= range) any_legal_in_range = true;
            if (cur_d > range + 6500) continue;

            // Exact 2-step ballistic intercept (turret has ZERO input delay!)
            i64 flight = cur_d / bspeed;
            i64 lead_t = imin(28LL, imax(0LL, flight + o.cooldown));
            if (u.stun > 0) lead_t = imax(0LL, lead_t - u.stun);
            i64 px = u.x + tr[i].vx * lead_t;
            i64 py = u.y + tr[i].vy * lead_t;
            flight = dist_pt(o.x, o.y, px, py) / bspeed;
            lead_t = imin(26LL, imax(0LL, flight + o.cooldown));
            if (u.stun > 0) lead_t = imax(0LL, lead_t - u.stun);
            px = u.x + tr[i].vx * lead_t;
            py = u.y + tr[i].vy * lead_t;

            if (wall_blocks(o.walls, u.x, u.y, px, py, body_radius(u.body))) {
                px = (u.x + px) / 2; py = (u.y + py) / 2;
                if (wall_blocks(o.walls, u.x, u.y, px, py, body_radius(u.body))) { px = u.x; py = u.y; }
            }

            i64 pd = dist_pt(o.x, o.y, px, py);
            if (pd > range + (o.cooldown > 0 ? 5000 : body_radius(u.body) + brad - 200)) continue;
            i64 dir = norm_mdeg(atan2_mdeg(py - o.y, px - o.x));
            bool cw = !wall_blocks(o.walls, o.x, o.y, px, py, brad) &&
                      !ledge_blocks_shot(o.ledges, o.x, o.y, px, py, brad);
            bool cc = high || !cart_blocks(o.cart_x, o.cart_y, o.x, o.y, px, py, brad);

            i64 sc = 100000 - pd;
            i64 ehp = u.hp + u.shield;
            if (ehp <= (high ? 2800 : 1200)) sc += 70000;
            sc += (16000 - imin(16000LL, ehp)) * 2;
            if (dist2_pt(u.x, u.y, o.cart_x, o.cart_y) <= 16500LL * 16500LL) sc += 26000;
            if (u.body == BODY_SMALL) sc += 14000; // fast squishy kill
            if (u.invulnerable > flight) sc -= 180000;
            if (u.deflect > flight) sc -= (high ? 22000 : 150000);
            if (!cw) sc -= 220000;
            if (!cc) sc -= 95000;
            sc -= iabs(angle_diff_mdeg(est_heading, dir)) / 10;

            cands.push_back({i, px, py, dir, pd, cw, cc, sc});
        }

        int best_dir = turret::HOLD;
        i64 best_score = -INF64;
        bool best_clear = false;

        // Multi-hit search for piercing high-energy bolt (burst == 3)
        if (high && !cands.empty()) {
            std::vector<i64> test_dirs;
            for (const auto& c : cands) if (c.clear_wall) test_dirs.push_back(c.dir);
            for (size_t a = 0; a < cands.size(); ++a) {
                for (size_t b = a + 1; b < cands.size(); ++b) {
                    if (!cands[a].clear_wall || !cands[b].clear_wall) continue;
                    i64 mid = norm_mdeg(cands[a].dir + angle_diff_mdeg(cands[a].dir, cands[b].dir) / 2);
                    test_dirs.push_back(mid);
                }
            }
            for (i64 d : test_dirs) {
                i64 ux = cos_mdeg(d), uy = sin_mdeg(d);
                i64 ex = o.x + tdiv(range * ux, TRIG_SCALE);
                i64 ey = o.y + tdiv(range * uy, TRIG_SCALE);
                i64 total_sc = -iabs(angle_diff_mdeg(est_heading, d)) / 12;
                int hit_cnt = 0;
                for (const auto& c : cands) {
                    if (!c.clear_wall) continue;
                    i64 reach = body_radius(o.units[c.idx].body) + brad - 150;
                    if (Game::seg_circle_dist2(o.x, o.y, ex, ey, c.px, c.py) <= reach * reach) {
                        if (!wall_blocks(o.walls, o.x, o.y, c.px, c.py, brad) &&
                            !ledge_blocks_shot(o.ledges, o.x, o.y, c.px, c.py, brad)) {
                            ++hit_cnt;
                            total_sc += c.score + 60000;
                        }
                    }
                }
                if (hit_cnt > 0 && total_sc > best_score) {
                    best_score = total_sc;
                    best_dir = int(d);
                    best_clear = true;
                }
            }
        }

        for (const auto& c : cands) {
            bool is_clear = c.clear_wall && c.clear_cart;
            if (c.score > best_score) {
                best_score = c.score;
                best_dir = int(c.dir);
                best_clear = is_clear;
            }
        }

        if (cands.empty()) {
            i64 cdir = norm_mdeg(atan2_mdeg(o.cart_y - o.y, o.cart_x - o.x));
            if (o.cooldown > 0 || !any_legal_in_range) {
                est_heading = norm_mdeg(est_heading + iclamp(angle_diff_mdeg(est_heading, cdir), -10000, 10000));
                return int(cdir);
            }
            return turret::HOLD;
        }

        if (o.cooldown > 0) {
            if (best_dir >= 0) {
                est_heading = norm_mdeg(est_heading + iclamp(angle_diff_mdeg(est_heading, best_dir), -10000, 10000));
                return best_dir;
            }
            return turret::HOLD;
        }

        if (high) {
            if (!best_clear || best_score < -30000) {
                if (best_dir >= 0 && iabs(angle_diff_mdeg(est_heading, best_dir)) > 10500) {
                    est_heading = norm_mdeg(est_heading + iclamp(angle_diff_mdeg(est_heading, best_dir), -10000, 10000));
                    return best_dir;
                }
                return turret::HOLD;
            }
            est_heading = norm_mdeg(est_heading + iclamp(angle_diff_mdeg(est_heading, best_dir), -10000, 10000));
            return best_dir;
        } else {
            if (best_clear && best_score > -30000) {
                est_heading = norm_mdeg(est_heading + iclamp(angle_diff_mdeg(est_heading, best_dir), -10000, 10000));
                return best_dir;
            }
            // Cycle burst 0..2 rapidly to burst==3 whenever an enemy hides behind cart nearby (avoid feeding deflect!)
            for (const auto& c : cands) {
                if (c.clear_wall && !c.clear_cart && o.units[c.idx].deflect == 0 && c.dist <= 64000) {
                    est_heading = norm_mdeg(est_heading + iclamp(angle_diff_mdeg(est_heading, c.dir), -10000, 10000));
                    return int(c.dir);
                }
            }
            if (best_dir >= 0 && iabs(angle_diff_mdeg(est_heading, best_dir)) > 10500) {
                est_heading = norm_mdeg(est_heading + iclamp(angle_diff_mdeg(est_heading, best_dir), -10000, 10000));
                return best_dir;
            }
            return turret::HOLD;
        }
    }
};

static TurretState g_turret;
int decide_turret(const turret::Observation& o) {
    return g_turret.decide(o);
}

// ============================================================================
// Payload Navigation Grid
// ============================================================================
struct PayloadNav {
    static constexpr int CELL = 2000;
    static constexpr int NX = 101;
    static constexpr int NY = 89;
    static constexpr i64 OX = -100000;
    static constexpr i64 OY = -88000;

    Config cfg;
    i64 rad = 1000;
    bool blocked[NY][NX]{};
    uint8_t walk_mask[NY][NX]{};
    uint8_t dash_ledge_mask[NY][NX]{};
    std::vector<std::array<i64, 2>> towers;

    static constexpr int DX[8] = {1, -1, 0, 0, 1, 1, -1, -1};
    static constexpr int DY[8] = {0, 0, 1, -1, 1, -1, 1, -1};
    static constexpr int COST[8] = {10, 10, 10, 10, 14, 14, 14, 14};

    static bool ledge_blocks(const std::vector<std::array<i64, 5>>& ledges,
                             i64 x0, i64 y0, i64 x1, i64 y1, i64 r, bool shot_or_dash) {
        if (x0 == x1 && y0 == y1) return false;
        auto ori = [](i64 ax, i64 ay, i64 bx, i64 by, i64 cx, i64 cy) {
            return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
        };
        const i64 r2 = imax(1LL, r) * imax(1LL, r);
        for (const auto& e : ledges) {
            const i64 lx = e[0], ly = e[1], rx = e[2], ry = e[3], side = e[4];
            const i64 da = ori(lx, ly, rx, ry, x0, y0) * side;
            const i64 db = ori(lx, ly, rx, ry, x1, y1) * side;
            if (shot_or_dash && db >= da) continue;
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

    bool sentry_hits(i64 x0, i64 y0, i64 x1, i64 y1, i64 r) const {
        const i64 reach = 1800 + r;
        for (const auto& q : towers) {
            if (Game::seg_circle_dist2(x0, y0, x1, y1, q[0], q[1]) < reach * reach) return true;
        }
        return false;
    }

    bool point_static_legal(i64 x, i64 y, i64 r, bool allow_water) const {
        if (!NavGrid::inside_hex(cfg, x, y, r)) return false;
        if (sentry_hits(x, y, x, y, r)) return false;
        for (const auto& w : cfg.walls) {
            if (x >= w.x0 - (r - 1) && x <= w.x1 + (r - 1) && y >= w.y0 - (r - 1) && y <= w.y1 + (r - 1)) return false;
        }
        if (!allow_water) {
            for (const auto& wt : cfg.waters) {
                if (x >= wt.x0 - (r - 1) && x <= wt.x1 + (r - 1) && y >= wt.y0 - (r - 1) && y <= wt.y1 + (r - 1)) return false;
            }
        }
        return true;
    }

    bool seg_walk_clear(i64 x0, i64 y0, i64 x1, i64 y1, i64 r, i64 cart_x, i64 cart_y, bool check_cart) const {
        if (!point_static_legal(x1, y1, r, false)) return false;
        if (NavGrid::segment_hits_obstacle(cfg, x0, y0, x1, y1, r - 1, true)) return false;
        if (sentry_hits(x0, y0, x1, y1, r)) return false;
        if (ledge_blocks(cfg.payload.ledges, x0, y0, x1, y1, r, false)) return false;
        if (check_cart) {
            i64 cr = 3700 + r;
            if (Game::seg_circle_dist2(x0, y0, x1, y1, cart_x, cart_y) < cr * cr) return false;
        }
        return true;
    }

    bool seg_dash_clear(i64 x0, i64 y0, i64 x1, i64 y1, i64 r, i64 cart_x, i64 cart_y) const {
        if (!point_static_legal(x1, y1, r, false)) return false;
        if (NavGrid::segment_hits_wall(cfg, x0, y0, x1, y1, r - 1)) return false;
        if (sentry_hits(x0, y0, x1, y1, r)) return false;
        if (ledge_blocks(cfg.payload.ledges, x0, y0, x1, y1, r, true)) return false;
        i64 cr = 3700 + r;
        if (Game::seg_circle_dist2(x0, y0, x1, y1, cart_x, cart_y) < cr * cr) return false;
        return true;
    }

    bool seg_crosses_ledge_cleanly(i64 x0, i64 y0, i64 x1, i64 y1, i64 r) const {
        if (!ledge_blocks(cfg.payload.ledges, x0, y0, x1, y1, r, false)) return false;
        if (ledge_blocks(cfg.payload.ledges, x0, y0, x1, y1, r, true)) return false;
        auto ori = [](i64 ax, i64 ay, i64 bx, i64 by, i64 cx, i64 cy) {
            return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
        };
        const i64 clear_r2 = (r + 120) * (r + 120);
        for (const auto& e : cfg.payload.ledges) {
            const i64 lx = e[0], ly = e[1], rx = e[2], ry = e[3], side = e[4];
            const i64 da = ori(lx, ly, rx, ry, x0, y0) * side;
            const i64 db = ori(lx, ly, rx, ry, x1, y1) * side;
            if (da < 0 && db > 0 && NavGrid::seg_pt_dist2(lx, ly, rx, ry, x1, y1) >= clear_r2) {
                return true;
            }
        }
        return false;
    }

    void build(const Config& c, i64 unit_rad) {
        cfg = c;
        rad = unit_rad;
        towers = c.payload.towers;
        for (int iy = 0; iy < NY; ++iy) {
            for (int ix = 0; ix < NX; ++ix) {
                i64 cx = OX + ix * CELL, cy = OY + iy * CELL;
                blocked[iy][ix] = !point_static_legal(cx, cy, rad + 50, false);
                walk_mask[iy][ix] = 0;
                dash_ledge_mask[iy][ix] = 0;
            }
        }
        for (int iy = 0; iy < NY; ++iy) {
            for (int ix = 0; ix < NX; ++ix) {
                if (blocked[iy][ix]) continue;
                i64 x0 = OX + ix * CELL, y0 = OY + iy * CELL;
                uint8_t m = 0, dm = 0;
                for (int k = 0; k < 8; ++k) {
                    int nx = ix + DX[k], ny = iy + DY[k];
                    if (nx < 0 || nx >= NX || ny < 0 || ny >= NY || blocked[ny][nx]) continue;
                    i64 x1 = OX + nx * CELL, y1 = OY + ny * CELL;
                    if (NavGrid::segment_hits_obstacle(cfg, x0, y0, x1, y1, rad, true)) continue;
                    if (sentry_hits(x0, y0, x1, y1, rad)) continue;
                    if (!ledge_blocks(cfg.payload.ledges, x0, y0, x1, y1, rad, false)) {
                        m |= (1u << k);
                    } else if (!ledge_blocks(cfg.payload.ledges, x0, y0, x1, y1, rad, true)) {
                        i64 ddir = norm_mdeg(atan2_mdeg(y1 - y0, x1 - x0));
                        i64 lx = x0 + tdiv(6000 * cos_mdeg(ddir), TRIG_SCALE);
                        i64 ly = y0 + tdiv(6000 * sin_mdeg(ddir), TRIG_SCALE);
                        if (point_static_legal(lx, ly, rad, false) &&
                            !NavGrid::segment_hits_wall(cfg, x0, y0, lx, ly, rad - 1) &&
                            !sentry_hits(x0, y0, lx, ly, rad) &&
                            !ledge_blocks(cfg.payload.ledges, x0, y0, lx, ly, rad, true)) {
                            dm |= (1u << k);
                        }
                    }
                }
                walk_mask[iy][ix] = m;
                dash_ledge_mask[iy][ix] = dm;
            }
        }
    }

    inline int to_ix(i64 x) const { return int(iclamp((x - OX + CELL / 2) / CELL, 0, NX - 1)); }
    inline int to_iy(i64 y) const { return int(iclamp((y - OY + CELL / 2) / CELL, 0, NY - 1)); }

    std::pair<i64, i64> find_dir(i64 sx, i64 sy, i64 tx, i64 ty, i64 cart_x, i64 cart_y,
                                 bool avoid_cart = true, bool allow_ledge_dash = false) const {
        if (sx == tx && sy == ty) return {0, 0};
        if (seg_walk_clear(sx, sy, tx, ty, rad, cart_x, cart_y, avoid_cart)) {
            return {norm_mdeg(atan2_mdeg(ty - sy, tx - sx)), dist_pt(sx, sy, tx, ty)};
        }

        int six = to_ix(sx), siy = to_iy(sy);
        int tix = to_ix(tx), tiy = to_iy(ty);

        auto snap_free = [&](int& ix, int& iy, i64 refx, i64 refy) {
            if (!blocked[iy][ix]) return;
            i64 best_d = INF64;
            int bx = ix, by = iy;
            for (int r = 1; r <= 4 && best_d == INF64; ++r) {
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

        const i64 cart_r2 = (3700 + rad + 600) * (3700 + rad + 600);
        int best_node = start_id;
        int best_h = heur(six, siy);
        int expanded = 0;

        while (!pq.empty() && expanded < 2800) {
            PQ cur = pq.top(); pq.pop();
            if (cur.g > gscore[cur.id]) continue;
            if (cur.id == goal_id) { best_node = goal_id; break; }
            ++expanded;
            int cx = cur.id % NX, cy = cur.id / NX;
            uint8_t wmask = walk_mask[cy][cx];
            uint8_t dmask = allow_ledge_dash ? dash_ledge_mask[cy][cx] : 0;
            uint8_t mask = wmask | dmask;
            for (int k = 0; k < 8; ++k) {
                if (!(mask & (1u << k))) continue;
                int nx = cx + DX[k], ny = cy + DY[k];
                int nid = ny * NX + nx;
                int step_c = COST[k] + ((!(wmask & (1u << k))) ? 22 : 0);
                if (avoid_cart) {
                    i64 wx = OX + nx * CELL, wy = OY + ny * CELL;
                    if (dist2_pt(wx, wy, cart_x, cart_y) < cart_r2) step_c += 180;
                }
                int ng = cur.g + step_c;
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
            if (path.size() > 300) break;
        }
        if (path.empty()) {
            return {norm_mdeg(atan2_mdeg(ty - sy, tx - sx)), dist_pt(sx, sy, tx, ty)};
        }
        i64 approx_dist = i64(gscore[best_node]) * (CELL / 10);
        for (size_t i = 0; i < path.size(); ++i) {
            int id = path[i];
            i64 wx = OX + (id % NX) * CELL, wy = OY + (id / NX) * CELL;
            if (seg_walk_clear(sx, sy, wx, wy, rad, cart_x, cart_y, avoid_cart)) {
                return {norm_mdeg(atan2_mdeg(wy - sy, wx - sx)), approx_dist};
            }
        }
        int nxt = path.back();
        i64 wx = OX + (nxt % NX) * CELL, wy = OY + (nxt / NX) * CELL;
        return {norm_mdeg(atan2_mdeg(wy - sy, wx - sx)), approx_dist};
    }
};

// ============================================================================
// Main Payload Bot v2
// ============================================================================
struct PayloadBot {
    Config cfg;
    int team_idx = 0;       // 0 = Attack, 1 = Defense
    int slot_in_team = 0;
    int abs_slot = 0;
    int variant = 14;
    int mirror = 0;
    std::string active_mask = "111111";

    std::array<i64, 2> site_pos[3]{};
    i64 mortar_radius = 25000;
    i64 mortar_flight = 60;
    i64 mortar_reveal = 0;

    int round_idx = 0;
    i64 prev_scores[2] = {-1, -1};
    Loadout prev_los[6]{};
    Loadout init_los[6]{};
    Loadout los[6]{};

    PayloadNav nav;

    struct UnitTrack {
        bool valid = false;
        i64 x = 0, y = 0, vx = 0, vy = 0, last_t = -100;
    };
    UnitTrack utrack[6]{};

    struct ActiveMortar {
        i64 x, y, radius, impact_t;
        int who_vis;
    };
    std::vector<ActiveMortar> active_mortars;

    Action my_q[INPUT_DELAY]{};
    int my_q_head = 0;
    std::vector<i64> track_arc;

    void build_track_arc() {
        track_arc.clear();
        if (cfg.payload.track.empty()) return;
        track_arc.push_back(0);
        for (size_t i = 1; i < cfg.payload.track.size(); ++i) {
            auto a = cfg.payload.track[i - 1], b = cfg.payload.track[i];
            track_arc.push_back(track_arc.back() + dist_pt(a[0], a[1], b[0], b[1]));
        }
    }

    std::pair<i64, i64> cart_pos_at_progress(i64 prog) const {
        prog = iclamp(prog, 0LL, 1600LL);
        const auto& tr = cfg.payload.track;
        if (tr.empty()) return {0, 0};
        if (track_arc.empty() || track_arc.back() <= 0) return {tr[0][0], tr[0][1]};
        i64 target_s = tdiv(track_arc.back() * prog, 1600);
        auto it = std::upper_bound(track_arc.begin(), track_arc.end(), target_s);
        if (it == track_arc.end()) return {tr.back()[0], tr.back()[1]};
        size_t j = size_t(it - track_arc.begin());
        if (j == 0) return {tr[0][0], tr[0][1]};
        i64 seg = track_arc[j] - track_arc[j - 1];
        if (seg <= 0) return {tr[j][0], tr[j][1]};
        i64 rem = target_s - track_arc[j - 1];
        return {tr[j - 1][0] + tdiv((tr[j][0] - tr[j - 1][0]) * rem, seg),
                tr[j - 1][1] + tdiv((tr[j][1] - tr[j - 1][1]) * rem, seg)};
    }

    Loadout pick_initial_loadout() const {
        if (team_idx == 0) {
            // Attack v8: Triple-Large Cart-Dominator (450 HP + Staff Heal/Trap + Double Phantom + Bless + 3x Haste/Growth!)
            if (slot_in_team == 0) return {BODY_LARGE, WEP_BLADE, WEP_BLADE, MOVE_HASTE, DEF_GROWTH, ULT_PHANTOM, true};
            if (slot_in_team == 1) return {BODY_LARGE, WEP_STAFF, WEP_BLADE, MOVE_HASTE, DEF_GROWTH, ULT_BLESS, true};
            return {BODY_LARGE, WEP_BLADE, WEP_BLADE, MOVE_HASTE, DEF_GROWTH, ULT_PHANTOM, true};
        } else {
            // Defense v11 (BOTH declare TURRET_AI!):
            // 0: Large Blade/Blade, Haste, Growth, Phantom (fast Tower-0 + immortal cart staller + Phantom delete!)
            // 1: Large Blade/Blade, Dash, Shield, Phantom (Ledge-Drop Dash -> t=60 Mortar -> Tower-1 -> cart staller!)
            if (slot_in_team == 0) return {BODY_LARGE, WEP_BLADE, WEP_BLADE, MOVE_HASTE, DEF_GROWTH, ULT_PHANTOM, true};
            return {BODY_LARGE, WEP_BLADE, WEP_BLADE, MOVE_DASH, DEF_SHIELD, ULT_PHANTOM, true};
        }
    }

    Loadout pick_bp_loadout() const {
        Loadout base = init_los[0];
        if (team_idx == 0) {
            int def_stealth = 0, def_energy = 0, def_phantom = 0;
            for (int i = 3; i < 6; ++i) {
                if (active_mask[i] != '1') continue;
                if (init_los[i].move_s == MOVE_STEALTH) ++def_stealth;
                if (init_los[i].main_w == WEP_ENERGY) ++def_energy;
                if (init_los[i].ult_s == ULT_PHANTOM) ++def_phantom;
            }
            if (slot_in_team == 2 && def_stealth >= 2 && base.ult_s == ULT_PHANTOM) {
                Loadout alt = base;
                alt.ult_s = ULT_BLESS;
                return alt;
            }
            if (slot_in_team == 2 && def_energy >= 2 && base.def_s == DEF_GROWTH) {
                Loadout alt = base;
                alt.def_s = DEF_DEFLECT;
                return alt;
            }
            if (slot_in_team == 2 && def_phantom >= 2 && base.def_s == DEF_GROWTH) {
                Loadout alt = base;
                alt.def_s = DEF_SHIELD;
                return alt;
            }
        } else {
            int atk_stealth = 0, atk_energy = 0;
            for (int i = 3; i < 6; ++i) {
                if (active_mask[i] != '1') continue;
                if (init_los[i].move_s == MOVE_STEALTH) ++atk_stealth;
                if (init_los[i].main_w == WEP_ENERGY) ++atk_energy;
            }
            if (slot_in_team == 0 && atk_stealth >= 2 && base.ult_s == ULT_PHANTOM) {
                Loadout alt = base;
                alt.ult_s = ULT_BLESS;
                return alt;
            }
        }
        return base;
    }

    bool shot_clear(i64 x0, i64 y0, i64 x1, i64 y1, i64 rad,
                    i64 cart_x, i64 cart_y, bool piercing,
                    const i64 site_hp[3], int ignore_site = -1) const {
        if (NavGrid::segment_hits_wall(cfg, x0, y0, x1, y1, rad)) return false;
        if (PayloadNav::ledge_blocks(cfg.payload.ledges, x0, y0, x1, y1, rad, true)) return false;
        if (!piercing) {
            i64 cr = 3700 + rad;
            if (Game::seg_circle_dist2(x0, y0, x1, y1, cart_x, cart_y) < cr * cr) return false;
        }
        for (int id = 0; id < 2; ++id) {
            if (id == ignore_site) continue;
            if (site_hp[id] <= 0) {
                i64 wr = 1800 + rad - 100;
                if (Game::seg_circle_dist2(x0, y0, x1, y1, site_pos[id][0], site_pos[id][1]) <= wr * wr) return false;
            }
        }
        return true;
    }

    struct SelfPred {
        i64 x, y, dir;
        i64 cd_main, cd_sub, cd_gcd, cd_skill, cd_move, cd_def;
        i64 stun_t, windup_t, recovery_t, dash_t, laser_t, deflect_t;
        int windup_kind;
        i64 windup_arg0;
        i64 double_fire_cd, double_ready_t, overload_t, empower_blade_t, haste_t;
        i64 sp;
        i64 speed;
        bool double_armed;
    };

    SelfPred predict_self_3ticks(const UnitObs& me, i64 cart_x, i64 cart_y) const {
        SelfPred s{};
        s.x = me.x; s.y = me.y; s.dir = me.dir;
        s.cd_main = me.cd_main; s.cd_sub = me.cd_sub; s.cd_gcd = me.cd_gcd;
        s.cd_skill = me.cd_skill; s.cd_move = me.cd_move; s.cd_def = me.cd_def;
        s.stun_t = me.stun_t; s.windup_t = me.windup_t; s.windup_kind = me.windup_kind;
        s.windup_arg0 = me.windup_arg0;
        s.recovery_t = me.recovery_t; s.dash_t = me.dash_t; s.laser_t = me.laser_t;
        s.deflect_t = me.deflect_t;
        s.double_fire_cd = me.double_fire_cd; s.double_ready_t = me.double_ready_t;
        s.overload_t = me.overload_t; s.empower_blade_t = me.empower_blade_t; s.haste_t = me.haste_t;
        s.sp = me.sp;
        s.double_armed = (me.windup_kind == WINDUP_DOUBLE_SNIPER && me.double_fire_cd > 0);
        if (s.windup_kind == WINDUP_DOUBLE_SNIPER) { s.windup_t = 0; s.windup_kind = 0; }

        const Loadout& lo = los[0];
        const i64 base_spd = body_base_speed(lo.body);
        const i64 rad = body_radius(lo.body);
        i64 haste = (me.spawn_haste_t > 0 ? 50 : 0) + (me.haste_t > 0 ? 50 : 0) +
                    (me.phantom_t > 0 ? 50 : 0) + (me.empower_blade_t > 0 ? 25 : 0);
        i64 slow = (me.slow_t > 0 ? 25 : 0);
        i64 pct = iclamp(100 + haste - slow, 20LL, 240LL);
        s.speed = tdiv(base_spd * pct, 100);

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
                if (nav.point_static_legal(nx, ny, rad, true)) { s.x = nx; s.y = ny; }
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
                    if ((s.windup_kind == 1 || s.windup_kind == 2)) {
                        int exp_act = (s.windup_kind == 1) ? ACT_PRIMARY : ACT_SECONDARY;
                        if (a.kind == exp_act) {
                            s.windup_arg0 = norm_mdeg(s.windup_arg0 + iclamp(angle_diff_mdeg(s.windup_arg0, norm_mdeg(a.arg0)), -30000LL, 30000LL));
                            s.dir = s.windup_arg0;
                            i64 spd = tdiv(s.speed * iclamp(a.arg1, 0LL, 1000LL), 2000);
                            i64 nx = s.x + tdiv(spd * cos_mdeg(s.dir), TRIG_SCALE);
                            i64 ny = s.y + tdiv(spd * sin_mdeg(s.dir), TRIG_SCALE);
                            if (nav.seg_walk_clear(s.x, s.y, nx, ny, rad, cart_x, cart_y, true)) { s.x = nx; s.y = ny; }
                        } else if (a.kind == ACT_MOVE) {
                            i64 spd = s.speed / 2;
                            i64 nx = s.x + tdiv(spd * cos_mdeg(a.arg0), TRIG_SCALE);
                            i64 ny = s.y + tdiv(spd * sin_mdeg(a.arg0), TRIG_SCALE);
                            if (nav.seg_walk_clear(s.x, s.y, nx, ny, rad, cart_x, cart_y, true)) { s.x = nx; s.y = ny; }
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
                if (nav.seg_walk_clear(s.x, s.y, nx, ny, rad, cart_x, cart_y, true)) { s.x = nx; s.y = ny; }
            } else if (a.kind == ACT_PRIMARY && s.cd_main == 0 && s.cd_gcd == 0) {
                s.cd_gcd = 10;
                if (lo.main_w == WEP_ENERGY) { s.cd_main = s.overload_t > 0 ? 12 : 18; s.recovery_t = s.overload_t > 0 ? 1 : 2; }
                else if (lo.main_w == WEP_SNIPER) { s.cd_main = 50; s.windup_t = 16; s.windup_kind = 3; s.windup_arg0 = norm_mdeg(a.arg0); if (s.double_ready_t > 0) s.double_ready_t = 0; }
                else if (lo.main_w == WEP_BLADE) { s.cd_main = 36; s.windup_t = 4; s.windup_kind = 1; s.windup_arg0 = norm_mdeg(a.arg0); }
                else if (lo.main_w == WEP_STAFF) { s.cd_main = 50; s.recovery_t = 4; }
            } else if (a.kind == ACT_SECONDARY && s.cd_sub == 0 && s.cd_gcd == 0) {
                s.cd_gcd = 10;
                if (lo.sub_w == WEP_ENERGY) { s.cd_sub = 36; s.recovery_t = 2; }
                else if (lo.sub_w == WEP_SNIPER) { s.cd_sub = 100; s.windup_t = 16; s.windup_kind = 4; s.windup_arg0 = norm_mdeg(a.arg0); }
                else if (lo.sub_w == WEP_BLADE) { s.cd_sub = 72; s.windup_t = 4; s.windup_kind = 2; s.windup_arg0 = norm_mdeg(a.arg0); }
                else if (lo.sub_w == WEP_STAFF) { s.cd_sub = 100; s.recovery_t = 4; }
            } else if (a.kind == ACT_SKILL && s.cd_skill == 0) {
                if (lo.main_w == WEP_ENERGY) { s.cd_skill = 240; s.overload_t = 80; }
                else if (lo.main_w == WEP_SNIPER) { s.cd_skill = 200; s.double_ready_t = 80; }
                else if (lo.main_w == WEP_BLADE) { s.cd_skill = 160; s.empower_blade_t = 60; s.speed = tdiv(base_spd * 125, 100); }
                else if (lo.main_w == WEP_STAFF) { s.cd_skill = 200; s.windup_t = 10; s.windup_kind = 5; }
            } else if (a.kind == ACT_MOVE_SKILL && s.cd_move == 0) {
                if (lo.move_s == MOVE_DASH) {
                    s.cd_move = 240; s.dash_t = 2; s.dir = norm_mdeg(a.arg0);
                    i64 nx = s.x + tdiv(2000 * cos_mdeg(s.dir), TRIG_SCALE);
                    i64 ny = s.y + tdiv(2000 * sin_mdeg(s.dir), TRIG_SCALE);
                    if (nav.point_static_legal(nx, ny, rad, true)) { s.x = nx; s.y = ny; }
                } else if (lo.move_s == MOVE_HASTE) {
                    s.cd_move = 420; s.haste_t = 100; s.speed = tdiv(base_spd * 150, 100);
                } else { s.cd_move = 420; }
            } else if (a.kind == ACT_DEF_SKILL && s.cd_def == 0) {
                if (lo.def_s == DEF_DEFLECT) { s.cd_def = 320; s.deflect_t = 14; }
                else if (lo.def_s == DEF_SHIELD) { s.cd_def = 480; }
                else { s.cd_def = 600; }
            } else if (a.kind == ACT_ULT && s.sp >= cfg.sp_max) {
                s.sp = 0;
                if (lo.ult_s == ULT_LASER) { s.windup_t = 20; s.windup_kind = 6; s.windup_arg0 = norm_mdeg(a.arg0); }
                else if (lo.ult_s == ULT_DEATH) { s.windup_t = 20; s.windup_kind = 7; }
                else if (lo.ult_s == ULT_PHANTOM) { s.windup_t = 16; s.windup_kind = 8; }
            }
        }
        return s;
    }

    i64 eval_danger(i64 x, i64 y, i64 rad, i64 t_eval,
                    const UnitObs u[6], const std::vector<ProjObs>& projs,
                    i64 cart_x, i64 cart_y, const i64 site_hp[3], const int site_owner[3]) const {
        i64 danger = 0;
        for (const auto& m : active_mortars) {
            i64 rem = m.impact_t - t_eval;
            if (rem < -2 || rem > 52) continue;
            i64 d = dist_pt(x, y, m.x, m.y);
            if (d <= m.radius + 1500) {
                i64 urg = rem <= 15 ? 45 : (rem <= 32 ? 28 : 12);
                danger += (m.radius + 2000 - d) * urg;
            }
        }
        for (const auto& pr : projs) {
            if (pr.team == 0) continue;
            i64 x0 = pr.x + pr.vx * 2, y0 = pr.y + pr.vy * 2;
            i64 x1 = pr.x + pr.vx * 10, y1 = pr.y + pr.vy * 10;
            i64 reach = rad + pr.radius + 700;
            i64 d2 = Game::seg_circle_dist2(x0, y0, x1, y1, x, y);
            if (d2 < reach * reach) {
                i64 w = (pr.kind == 1 || pr.kind == 2) ? 95000 : (pr.kind == PROJ_SENTRY_HIGH_ENERGY ? 90000 : (pr.kind == 3 ? 120000 : 48000));
                danger += w + (reach - isqrt(d2)) * 20;
            }
        }
        for (int i = 3; i < 6; ++i) {
            if (active_mask[i] != '1' || !u[i].alive || !u[i].visible) continue;
            if (u[i].laser_t > 0 || (u[i].windup_t > 0 && u[i].windup_kind == 6 && u[i].windup_t <= 14)) {
                i64 ldir = u[i].laser_t > 0 ? u[i].dir : u[i].windup_arg0;
                Game::LaserBeam beam(u[i].x, u[i].y, body_radius(los[i].body), ldir);
                if (beam.contains(x, y, rad + 1200)) danger += 260000;
            }
            if (u[i].windup_t > 0 && u[i].windup_kind == 5) {
                if (dist_pt(x, y, u[i].windup_arg0, u[i].windup_arg1) <= 3400 + rad) danger += 180000;
            }
            if (u[i].windup_t > 0 && (u[i].windup_kind == 3 || u[i].windup_kind == 4 || u[i].windup_kind == WINDUP_DOUBLE_SNIPER)) {
                i64 adir = u[i].windup_arg0;
                i64 ex = u[i].x + tdiv(80000 * cos_mdeg(adir), TRIG_SCALE);
                i64 ey = u[i].y + tdiv(80000 * sin_mdeg(adir), TRIG_SCALE);
                i64 reach = rad + 950;
                if (Game::seg_circle_dist2(u[i].x, u[i].y, ex, ey, x, y) < reach * reach) {
                    bool pierce = (u[i].windup_kind == WINDUP_DOUBLE_SNIPER);
                    if (shot_clear(u[i].x, u[i].y, x, y, 400, cart_x, cart_y, pierce, site_hp)) danger += 115000;
                }
            }
        }
        if (team_idx == 0) {
            for (int id = 0; id < 2; ++id) {
                if (site_hp[id] > 0 && site_owner[id] >= 0) {
                    i64 sd = dist_pt(x, y, site_pos[id][0], site_pos[id][1]);
                    if (sd <= 65000 && shot_clear(site_pos[id][0], site_pos[id][1], x, y, 500, cart_x, cart_y, false, site_hp, id)) {
                        danger += 14000;
                    }
                }
            }
        }
        return danger;
    }

    // Lead target position accounting for total_ticks from NOW (T_obs)!
    std::pair<i64, i64> predict_enemy(int vis_i, const UnitObs& e, i64 total_ticks) const {
        if (e.stun_t >= total_ticks || e.laser_t >= total_ticks) return {e.x, e.y};
        i64 immobile = imax(e.stun_t, e.recovery_t);
        if (e.windup_t > 0 && (e.windup_kind == 3 || e.windup_kind == 4 || e.windup_kind >= 5)) {
            immobile = imax(immobile, e.windup_t);
        }
        i64 move_t = imax(0LL, imin(total_ticks - immobile, 20LL));
        if (move_t <= 0) return {e.x, e.y};
        i64 vx = utrack[vis_i].valid ? utrack[vis_i].vx : 0;
        i64 vy = utrack[vis_i].valid ? utrack[vis_i].vy : 0;
        // Clamp velocity slightly for long lead to avoid overshoot when enemies turn
        if (move_t > 12) { vx = vx * 4 / 5; vy = vy * 4 / 5; }
        i64 px = e.x + vx * move_t;
        i64 py = e.y + vy * move_t;
        i64 er = body_radius(los[vis_i].body);
        if (!nav.point_static_legal(px, py, er, false)) {
            px = e.x + vx * (move_t / 2);
            py = e.y + vy * (move_t / 2);
            if (!nav.point_static_legal(px, py, er, false)) return {e.x, e.y};
        }
        return {px, py};
    }

    Action move_towards_safely(const SelfPred& sp, i64 gx, i64 gy, i64 t_now,
                               const UnitObs u[6], const std::vector<ProjObs>& projs,
                               i64 cart_x, i64 cart_y, const i64 site_hp[3], const int site_owner[3],
                               i64 msg_out, bool allow_dash_for_escape = true) const {
        const i64 rad = body_radius(los[0].body);
        const bool can_ledge_plan = (team_idx == 1 && los[0].move_s == MOVE_DASH && sp.cd_move <= 65);
        auto [nav_dir, nav_dist] = nav.find_dir(sp.x, sp.y, gx, gy, cart_x, cart_y, true, can_ledge_plan);
        i64 cur_danger = eval_danger(sp.x, sp.y, rad, t_now + 3, u, projs, cart_x, cart_y, site_hp, site_owner);

        // One-way ledge-drop Dash for Defense! (Jumps straight across Mortar/Spawn/Mid ledges!)
        if (team_idx == 1 && los[0].move_s == MOVE_DASH && sp.cd_move == 0 && sp.windup_t == 0 && sp.laser_t == 0 && sp.recovery_t == 0 && cur_danger < 150000) {
            i64 probe_x = sp.x + tdiv(4200 * cos_mdeg(nav_dir), TRIG_SCALE);
            i64 probe_y = sp.y + tdiv(4200 * sin_mdeg(nav_dir), TRIG_SCALE);
            if (PayloadNav::ledge_blocks(cfg.payload.ledges, sp.x, sp.y, probe_x, probe_y, rad, false) &&
                !PayloadNav::ledge_blocks(cfg.payload.ledges, sp.x, sp.y, probe_x, probe_y, rad, true)) {
                i64 walk_dist = nav.find_dir(sp.x, sp.y, gx, gy, cart_x, cart_y, true, false).second;
                i64 best_dd = -1, best_d_rem = walk_dist - 10000;
                for (int off : {0, 15000, -15000, 30000, -30000, 45000, -45000, 60000, -60000}) {
                    i64 d = norm_mdeg(nav_dir + off);
                    i64 lx = sp.x + tdiv(6000 * cos_mdeg(d), TRIG_SCALE);
                    i64 ly = sp.y + tdiv(6000 * sin_mdeg(d), TRIG_SCALE);
                    if (!nav.seg_dash_clear(sp.x, sp.y, lx, ly, rad, cart_x, cart_y)) continue;
                    if (!nav.seg_crosses_ledge_cleanly(sp.x, sp.y, lx, ly, rad)) continue;
                    i64 rem = nav.find_dir(lx, ly, gx, gy, cart_x, cart_y, true, false).second;
                    if (rem < best_d_rem) { best_d_rem = rem; best_dd = d; }
                }
                if (best_dd >= 0) return {ACT_MOVE_SKILL, best_dd, 0, 0, msg_out, true};
            }
        }

        const bool goal_in_cart = (dist2_pt(gx, gy, cart_x, cart_y) <= 15500LL * 15500LL);
        if (cur_danger > 35000) {
            i64 best_dir = nav_dir, best_sc = -INF64;
            i64 step_d = imax(400LL, sp.speed * 3);
            for (int k = 0; k < 16; ++k) {
                i64 d = k * 22500;
                i64 nx = sp.x + tdiv(step_d * cos_mdeg(d), TRIG_SCALE);
                i64 ny = sp.y + tdiv(step_d * sin_mdeg(d), TRIG_SCALE);
                if (!nav.seg_walk_clear(sp.x, sp.y, nx, ny, rad, cart_x, cart_y, true)) continue;
                i64 dn = eval_danger(nx, ny, rad, t_now + 6, u, projs, cart_x, cart_y, site_hp, site_owner);
                i64 align = 180000 - iabs(angle_diff_mdeg(d, nav_dir));
                i64 cart_b = (goal_in_cart && dist2_pt(nx, ny, cart_x, cart_y) <= 14800LL * 14800LL) ? 55000 : 0;
                i64 sc = -dn * 2 + align / 12 + cart_b;
                if (sc > best_sc) { best_sc = sc; best_dir = d; }
            }
            if (allow_dash_for_escape && los[0].move_s == MOVE_DASH && sp.cd_move == 0 && cur_danger >= 150000) {
                i64 best_dd = -1, best_dsc = -INF64;
                for (int k = 0; k < 16; ++k) {
                    i64 d = k * 22500;
                    i64 nx = sp.x + tdiv(6000 * cos_mdeg(d), TRIG_SCALE);
                    i64 ny = sp.y + tdiv(6000 * sin_mdeg(d), TRIG_SCALE);
                    if (!nav.seg_dash_clear(sp.x, sp.y, nx, ny, rad, cart_x, cart_y)) continue;
                    i64 dn = eval_danger(nx, ny, rad, t_now + 6, u, projs, cart_x, cart_y, site_hp, site_owner);
                    if (dn < cur_danger / 3) {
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
        if (eval_danger(nx, ny, rad, t_now + 6, u, projs, cart_x, cart_y, site_hp, site_owner) > 40000) {
            i64 best_dir = nav_dir, best_sc = -INF64;
            for (int off : {0, 30000, -30000, 60000, -60000, 90000, -90000, 135000, -135000, 180000}) {
                i64 d = norm_mdeg(nav_dir + off);
                i64 cx = sp.x + tdiv(step_d * cos_mdeg(d), TRIG_SCALE);
                i64 cy = sp.y + tdiv(step_d * sin_mdeg(d), TRIG_SCALE);
                if (!nav.seg_walk_clear(sp.x, sp.y, cx, cy, rad, cart_x, cart_y, true)) continue;
                i64 dn = eval_danger(cx, cy, rad, t_now + 6, u, projs, cart_x, cart_y, site_hp, site_owner);
                i64 sc = -dn * 2 - iabs(off) / 6;
                if (sc > best_sc) { best_sc = sc; best_dir = d; }
            }
            return {ACT_MOVE, best_dir, 1000, 0, msg_out, true};
        }

        if (dist_pt(sp.x, sp.y, gx, gy) <= 300) return {ACT_NONE, 0, 0, 0, msg_out, true};
        return {ACT_MOVE, nav_dir, 1000, 0, msg_out, true};
    }

    Action try_defense_or_survival(const SelfPred& sp, const UnitObs u[6], const std::vector<ProjObs>& projs,
                                   i64 cart_x, i64 cart_y, const i64 site_hp[3], i64 msg_out) const {
        const UnitObs& me = u[0];
        const Loadout& lo = los[0];
        const i64 rad = body_radius(lo.body);

        // 1. ULT_BLESS: save self or ally during cart contest (especially Large tank!)
        if (lo.ult_s == ULT_BLESS && sp.sp >= cfg.sp_max) {
            int best_tg = -1;
            i64 best_urg = 0;
            int alive_hurt = 0;
            for (int i = 0; i < 3; ++i) {
                if (active_mask[i] != '1' || !u[i].alive) continue;
                if (u[i].hp * 100 < u[i].max_hp * 72) ++alive_hurt;
                if (u[i].ult_target_cd[ULT_BLESS] > 0) continue;
                if (i > 0 && dist2_pt(sp.x, sp.y, u[i].x, u[i].y) > BLESS_TARGET_RANGE * BLESS_TARGET_RANGE) continue;
                bool near_cart = dist2_pt(u[i].x, u[i].y, cart_x, cart_y) <= 20000LL * 20000LL;
                bool incoming_ph = false;
                for (int e = 3; e < 6; ++e) {
                    if (active_mask[e] == '1' && u[e].alive && u[e].visible &&
                        u[e].windup_kind == 8 && u[e].windup_t > 0 && u[e].windup_t <= 8 && u[e].windup_arg0 == i) {
                        incoming_ph = true; break;
                    }
                }
                bool urgent = (u[i].hp * 100 <= u[i].max_hp * 45) ||
                              (u[i].stun_t >= 10 && u[i].hp * 100 <= u[i].max_hp * 78) ||
                              (incoming_ph && u[i].hp * 100 <= u[i].max_hp * 80);
                if (!urgent) continue;
                i64 urg = (100 - u[i].hp * 100 / imax(1LL, u[i].max_hp)) * 100 + (near_cart ? 3500 : 0) + (incoming_ph ? 4000 : 0) + (i == 0 ? 1200 : 0);
                if (urg > best_urg) { best_urg = urg; best_tg = i; }
            }
            if (best_tg >= 0 && (best_urg >= 5800 || alive_hurt >= 2)) {
                return {ACT_ULT, best_tg, 0, 0, msg_out, true};
            }
        }

        // 2. DEF_DEFLECT
        if (lo.def_s == DEF_DEFLECT && sp.cd_def == 0 && sp.deflect_t == 0) {
            i64 incoming_dir = -1, incoming_dmg = 0;
            for (const auto& pr : projs) {
                if (pr.team == 0 || pr.kind == 3) continue;
                i64 x0 = pr.x + pr.vx * 3, y0 = pr.y + pr.vy * 3;
                i64 x1 = pr.x + pr.vx * 16, y1 = pr.y + pr.vy * 16;
                i64 reach = rad + pr.radius + 400;
                if (Game::seg_circle_dist2(x0, y0, x1, y1, sp.x, sp.y) <= reach * reach) {
                    i64 dmg = (pr.kind == 1 ? 3500 : (pr.kind == PROJ_SENTRY_HIGH_ENERGY ? 2500 : (pr.kind == 4 ? 1400 : 1000)));
                    if (dmg > incoming_dmg) { incoming_dmg = dmg; incoming_dir = norm_mdeg(atan2_mdeg(-pr.vy, -pr.vx)); }
                }
            }
            for (int i = 3; i < 6; ++i) {
                if (active_mask[i] != '1' || !u[i].alive || !u[i].visible) continue;
                i64 d = dist_pt(sp.x, sp.y, u[i].x, u[i].y);
                if ((u[i].windup_kind == 3 || u[i].windup_kind == 4) && u[i].windup_t > 0 && u[i].windup_t <= 9) {
                    i64 to_me = norm_mdeg(atan2_mdeg(sp.y - u[i].y, sp.x - u[i].x));
                    if (iabs(angle_diff_mdeg(u[i].windup_arg0, to_me)) <= 12000 &&
                        shot_clear(u[i].x, u[i].y, sp.x, sp.y, 400, cart_x, cart_y, false, site_hp)) {
                        incoming_dmg = imax(incoming_dmg, 3500LL);
                        incoming_dir = norm_mdeg(atan2_mdeg(u[i].y - sp.y, u[i].x - sp.x));
                    }
                }
                if ((u[i].windup_kind == 1 || u[i].windup_kind == 2) && u[i].windup_t > 0 && d <= 8500) {
                    incoming_dmg = imax(incoming_dmg, 4000LL);
                    incoming_dir = norm_mdeg(atan2_mdeg(u[i].y - sp.y, u[i].x - sp.x));
                }
            }
            if (incoming_dir >= 0 && (incoming_dmg >= 2500 || (incoming_dmg >= 1400 && me.hp * 100 < me.max_hp * 65))) {
                return {ACT_DEF_SKILL, incoming_dir, 0, 0, msg_out, true};
            }
        }

        // 3. DEF_SHIELD (tight trigger so 4s 35HP shield + backstab immunity is active DURING the actual clash!)
        if (lo.def_s == DEF_SHIELD && sp.cd_def == 0) {
            int best_tg = -1;
            i64 best_sc = 0;
            for (int i = 0; i < 3; ++i) {
                if (active_mask[i] != '1' || !u[i].alive || u[i].shield >= 2000) continue;
                if (i > 0 && dist2_pt(sp.x, sp.y, u[i].x, u[i].y) > 15500LL * 15500LL) continue;
                bool in_fight = false, incoming_ph = false;
                for (int e = 3; e < 6; ++e) {
                    if (active_mask[e] != '1' || !u[e].alive || !u[e].visible) continue;
                    if (u[e].windup_kind == 8 && u[e].windup_t > 0 && u[e].windup_arg0 == i) incoming_ph = true;
                    if (dist2_pt(u[i].x, u[i].y, u[e].x, u[e].y) <= 38000LL * 38000LL) in_fight = true;
                }
                if (!in_fight && !incoming_ph && u[i].hp * 100 > u[i].max_hp * 72) continue;
                i64 sc = (100 - u[i].hp * 100 / imax(1LL, u[i].max_hp)) * 10 + (incoming_ph ? 900 : 0) + (in_fight ? 540 : 0) + (i == 0 ? 180 : 0);
                if (sc > best_sc) { best_sc = sc; best_tg = i; }
            }
            if (best_tg >= 0 && best_sc >= 540) return {ACT_DEF_SKILL, best_tg, 0, 0, msg_out, true};
        }

        // 4. DEF_GROWTH: pop proactively on Large tank at <= 85% HP!
        if (lo.def_s == DEF_GROWTH && sp.cd_def == 0 && me.hp * 100 <= me.max_hp * 85 && me.grievous_t <= 25) {
            return {ACT_DEF_SKILL, 0, 0, 0, msg_out, true};
        }

        return {ACT_NONE, 0, 0, 0, msg_out, false};
    }

    Action try_combat(const SelfPred& sp, i64 t_now, const UnitObs u[6],
                      i64 cart_x, i64 cart_y, i64 cart_prog,
                      const i64 site_hp[3], const int site_owner[3],
                      const std::vector<std::array<int, 4>>& repairs, i64 msg_out) const {
        (void)cart_prog;
        const UnitObs& me = u[0];
        const Loadout& lo = los[0];
        const i64 my_rad = body_radius(lo.body);

        // --- A. Ongoing Laser / Sniper / Double-fire / Blade windup ---
        if (sp.laser_t > 0 || (sp.windup_t > 0 && sp.windup_kind == 6)) {
            i64 cur_dir = (sp.laser_t > 0) ? sp.dir : sp.windup_arg0;
            i64 best_dir = cur_dir, best_sc = -INF64;
            for (int i = 3; i < 6; ++i) {
                if (active_mask[i] != '1' || !u[i].alive || !u[i].visible) continue;
                i64 d = dist_pt(sp.x, sp.y, u[i].x, u[i].y);
                if (d > 138000) continue;
                i64 td = norm_mdeg(atan2_mdeg(u[i].y - sp.y, u[i].x - sp.x));
                i64 ad = iabs(angle_diff_mdeg(cur_dir, td));
                i64 sc = 100000 - ad * 2 - d / 5 + (u[i].hp <= 4000 ? 30000 : 0);
                if (sc > best_sc) { best_sc = sc; best_dir = td; }
            }
            if (team_idx == 0) {
                for (int id = 0; id < 2; ++id) {
                    if (site_hp[id] <= 0) continue;
                    i64 d = dist_pt(sp.x, sp.y, site_pos[id][0], site_pos[id][1]);
                    if (d > 138000) continue;
                    i64 td = norm_mdeg(atan2_mdeg(site_pos[id][1] - sp.y, site_pos[id][0] - sp.x));
                    i64 ad = iabs(angle_diff_mdeg(cur_dir, td));
                    i64 sc = 90000 - ad * 2 - d / 5;
                    if (sc > best_sc) { best_sc = sc; best_dir = td; }
                }
            }
            if (sp.laser_t == 0 && sp.windup_t > 0 && sp.windup_t <= 6 && best_sc < -150000) {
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
            i64 best_dir = cur_aim, best_sc = -INF64;
            bool best_clear = false;
            i64 best_pd = 999999;
            for (int i = 3; i < 6; ++i) {
                if (active_mask[i] != '1' || !u[i].alive || !u[i].visible) continue;
                i64 d0 = dist_pt(sp.x, sp.y, u[i].x, u[i].y);
                i64 flight = d0 / imax(1LL, cur_spd);
                // If we can fire now (c>=8 or double), lead for immediate shot; otherwise lead for fire tick!
                i64 lead_t = 3 + ((c >= 8 || is_double) ? 0 : rem_w) + flight;
                auto [px, py] = predict_enemy(i, u[i], lead_t);
                i64 d = dist_pt(sp.x, sp.y, px, py);
                if (d > 82000) continue;
                bool clr = shot_clear(sp.x, sp.y, px, py, 400, cart_x, cart_y, is_double, site_hp);
                i64 td = norm_mdeg(atan2_mdeg(py - sp.y, px - sp.x));
                i64 ad = iabs(angle_diff_mdeg(cur_aim, td));
                bool defl = (!is_double && u[i].deflect_t > 2 && iabs(angle_diff_mdeg(u[i].deflect_dir, norm_mdeg(td + 180000))) <= 78000);
                i64 sc = 100000 - ad - d / 4 + (clr ? 65000 : -95000) - (defl ? 150000 : 0) - (u[i].invuln_t > 2 ? 160000 : 0);
                if (u[i].hp + u[i].shield <= 2100 + 175 * k_now) sc += 45000;
                if (u[i].growth_t > 0 || los[i].body == BODY_LARGE) sc += 15000; // apply grievous!
                if (sc > best_sc) { best_sc = sc; best_e = i; best_dir = td; best_pd = d; best_clear = clr && !defl && u[i].invuln_t <= 2; }
            }
            if (team_idx == 0 && !best_clear) {
                for (int id = 0; id < 2; ++id) {
                    if (site_hp[id] <= 0) continue;
                    i64 d = dist_pt(sp.x, sp.y, site_pos[id][0], site_pos[id][1]);
                    if (d <= 80000 && shot_clear(sp.x, sp.y, site_pos[id][0], site_pos[id][1], 400, cart_x, cart_y, is_double, site_hp, id)) {
                        best_dir = norm_mdeg(atan2_mdeg(site_pos[id][1] - sp.y, site_pos[id][0] - sp.x));
                        best_pd = d; best_clear = true; best_e = 6 + id; break;
                    }
                }
            }

            i64 fire_now = 0;
            if (is_double) {
                if (sp.double_fire_cd <= 3 && best_clear && iabs(angle_diff_mdeg(cur_aim, best_dir)) <= 9500 && best_pd <= cur_rng)
                    fire_now = 1;
                return {act_k, best_dir, fire_now, 0, msg_out, true};
            } else {
                if (c >= 8 && best_clear && iabs(angle_diff_mdeg(cur_aim, best_dir)) <= 9500 && best_pd <= cur_rng - 1000) {
                    bool lethal = (best_e >= 3 && best_e < 6 && u[best_e].hp + u[best_e].shield <= 2100 + 175 * k_now);
                    if (lethal || c >= 12 || (c >= 9 && best_e >= 3 && best_e < 6 && u[best_e].hp <= 2800)) fire_now = 1;
                }
                // Cancel only if current position is ALSO obstructed AND late in charge (never self-cancel on 1-tick dip!)
                if (!best_clear && c >= 12 && c <= 14) {
                    bool any_cur_clear = false;
                    for (int i = 3; i < 6; ++i) {
                        if (active_mask[i] == '1' && u[i].alive && u[i].visible &&
                            dist_pt(sp.x, sp.y, u[i].x, u[i].y) <= 78000 &&
                            shot_clear(sp.x, sp.y, u[i].x, u[i].y, 400, cart_x, cart_y, false, site_hp)) {
                            any_cur_clear = true; break;
                        }
                    }
                    if (!any_cur_clear) return {ACT_MOVE, norm_mdeg(cur_aim + 90000), 1000, 0, msg_out, true};
                }
                return {act_k, best_dir, fire_now, 0, msg_out, true};
            }
        }

        if (sp.windup_t > 0 && (sp.windup_kind == 1 || sp.windup_kind == 2)) {
            i64 act_k = (sp.windup_kind == 1) ? ACT_PRIMARY : ACT_SECONDARY;
            int best_e = -1; i64 best_d = INF64;
            for (int i = 3; i < 6; ++i) {
                if (active_mask[i] != '1' || !u[i].alive || !u[i].visible) continue;
                i64 d = dist_pt(sp.x, sp.y, u[i].x, u[i].y);
                if (d < best_d) { best_d = d; best_e = i; }
            }
            if (best_e >= 0 && best_d <= 12500) {
                auto [px, py] = predict_enemy(best_e, u[best_e], 3 + sp.windup_t);
                return {act_k, norm_mdeg(atan2_mdeg(py - sp.y, px - sp.x)), 1000, 0, msg_out, true};
            }
            if (team_idx == 0) {
                for (int id = 0; id < 2; ++id) {
                    if (site_hp[id] > 0 && dist_pt(sp.x, sp.y, site_pos[id][0], site_pos[id][1]) <= 9500) {
                        return {act_k, norm_mdeg(atan2_mdeg(site_pos[id][1] - sp.y, site_pos[id][0] - sp.x)), 1000, 0, msg_out, true};
                    }
                }
            }
            return {act_k, sp.windup_arg0, 1000, 0, msg_out, true};
        }

        if (sp.stun_t > 0 || sp.recovery_t > 0 || sp.dash_t > 0 || sp.windup_t > 0) {
            return {ACT_NONE, 0, 0, 0, msg_out, false};
        }

        // --- B. Offensive Ults ---
        if (sp.sp >= cfg.sp_max) {
            bool in_mortar = false;
            for (const auto& m : active_mortars)
                if (m.impact_t - t_now <= 65 && dist_pt(sp.x, sp.y, m.x, m.y) <= m.radius + 1000) in_mortar = true;

            if (lo.ult_s == ULT_LASER && !in_mortar && me.hp * 100 >= me.max_hp * 35) {
                i64 best_dir = -1, best_sc = 0;
                std::vector<i64> cdirs;
                for (int i = 3; i < 6; ++i) {
                    if (active_mask[i] != '1' || !u[i].alive || !u[i].visible) continue;
                    if (dist_pt(sp.x, sp.y, u[i].x, u[i].y) <= 125000) {
                        auto [px, py] = predict_enemy(i, u[i], 15);
                        cdirs.push_back(norm_mdeg(atan2_mdeg(py - sp.y, px - sp.x)));
                    }
                }
                if (team_idx == 0) {
                    for (int id = 0; id < 2; ++id) {
                        if (site_hp[id] >= 8000 && dist_pt(sp.x, sp.y, site_pos[id][0], site_pos[id][1]) <= 125000) {
                            if (site_owner[id] >= 0 || dist_pt(cart_x, cart_y, site_pos[id][0], site_pos[id][1]) <= 80000) {
                                cdirs.push_back(norm_mdeg(atan2_mdeg(site_pos[id][1] - sp.y, site_pos[id][0] - sp.x)));
                            }
                        }
                    }
                }
                for (i64 d : cdirs) {
                    Game::LaserBeam beam(sp.x, sp.y, my_rad, d);
                    i64 sc = 0; int hit_e = 0;
                    for (int i = 3; i < 6; ++i) {
                        if (active_mask[i] != '1' || !u[i].alive || !u[i].visible) continue;
                        auto [px, py] = predict_enemy(i, u[i], 14);
                        if (beam.contains(px, py, body_radius(los[i].body) + 1200)) {
                            ++hit_e; sc += 40000;
                            if (dist2_pt(u[i].x, u[i].y, cart_x, cart_y) <= 18000LL * 18000LL) sc += 25000;
                            if (u[i].stun_t > 0 || u[i].windup_t > 5) sc += 20000;
                        }
                    }
                    if (team_idx == 0) {
                        for (int id = 0; id < 2; ++id) {
                            if (site_hp[id] >= 5000 && beam.contains(site_pos[id][0], site_pos[id][1], 1800) &&
                                (site_owner[id] >= 0 || dist_pt(cart_x, cart_y, site_pos[id][0], site_pos[id][1]) <= 85000)) {
                                sc += 75000;
                            }
                        }
                        // Bonus if beam also buffs an alive ally on cart (+20% speed + shield + bullet clear!)
                        for (int a = 1; a < 3; ++a) {
                            if (active_mask[a] == '1' && u[a].alive && beam.contains(u[a].x, u[a].y, body_radius(los[a].body))) sc += 15000;
                        }
                    }
                    if (hit_e >= 2) sc += 50000;
                    if (sc > best_sc) { best_sc = sc; best_dir = d; }
                }
                if (best_dir >= 0 && best_sc >= 58000) return {ACT_ULT, best_dir, 0, 0, msg_out, true};
            } else if (lo.ult_s == ULT_PHANTOM && !in_mortar) {
                int best_tg = -1; i64 best_sc = 0;
                for (int i = 3; i < 6; ++i) {
                    if (active_mask[i] != '1' || !u[i].alive || !u[i].visible) continue;
                    if (u[i].ult_target_cd[ULT_PHANTOM] > 0 || u[i].unstop_t > 16 || u[i].invuln_t > 16) continue;
                    bool ally_phantoming = false;
                    for (int a = 1; a < 3; ++a) {
                        if (active_mask[a] == '1' && u[a].alive && u[a].windup_kind == 8 && u[a].windup_arg0 == i) {
                            ally_phantoming = true; break;
                        }
                    }
                    if (ally_phantoming) continue;
                    i64 d = dist_pt(sp.x, sp.y, u[i].x, u[i].y);
                    if (d > 58000) continue;
                    if (dist2_pt(u[i].x, u[i].y, 0, cfg.hex_h) <= cfg.spawn_r * cfg.spawn_r) continue;
                    i64 ehp = u[i].hp + u[i].shield;
                    i64 sc = 55000 - d / 3 + (16000 - imin(16000LL, ehp)) * 2;
                    if (ehp < 2200) sc -= 35000; // avoid blinking onto an enemy dying before 16t windup lands
                    if (los[i].move_s == MOVE_STEALTH) sc -= 18000;
                    if (dist2_pt(u[i].x, u[i].y, cart_x, cart_y) <= 20000LL * 20000LL) sc += 28000;
                    if (los[i].main_w == WEP_STAFF) sc += 44000;
                    else if (los[i].main_w == WEP_SNIPER || los[i].body == BODY_SMALL) sc += 26000;
                    for (const auto& rp : repairs) if (rp[0] == i) sc += 45000;
                    if (sc > best_sc) { best_sc = sc; best_tg = i; }
                }
                if (best_tg >= 0 && (sp.cd_main <= 20 || sp.cd_sub <= 20) && me.hp * 100 >= me.max_hp * 36) {
                    return {ACT_ULT, best_tg, 0, 0, msg_out, true};
                }
            } else if (lo.ult_s == ULT_DEATH && !in_mortar) {
                int best_tg = -1; i64 best_sc = 0;
                for (int i = 3; i < 6; ++i) {
                    if (active_mask[i] != '1' || !u[i].alive || !u[i].visible) continue;
                    if (u[i].ult_target_cd[ULT_DEATH] > 0 || los[i].move_s == MOVE_STEALTH) continue;
                    if (u[i].bless_t > 20 || u[i].invuln_t > 12) continue;
                    if (dist2_pt(u[i].x, u[i].y, 0, cfg.hex_h) <= cfg.spawn_r * cfg.spawn_r) continue;
                    i64 d = dist_pt(sp.x, sp.y, u[i].x, u[i].y);
                    if (d > 78000) continue;
                    i64 ehp = u[i].hp + u[i].shield;
                    // Prefer 1-shot kill (<= 13000 HP -> +50 SP refund!) and active cart contesters!
                    i64 sc = 60000 - d / 5 + (ehp <= 13000 && ehp >= 2200 ? 48000 : 0) + (ehp < 2200 ? -25000 : 0);
                    if (dist2_pt(u[i].x, u[i].y, cart_x, cart_y) <= 22000LL * 22000LL) sc += 20000;
                    if (sc > best_sc) { best_sc = sc; best_tg = i; }
                }
                if (best_tg >= 0 && best_sc >= 50000) return {ACT_ULT, best_tg, 0, 0, msg_out, true};
            }
        }

        // --- C. Weapon Skills ---
        if (sp.cd_skill == 0) {
            if (lo.main_w == WEP_BLADE && sp.empower_blade_t == 0 && sp.cd_main <= 16) {
                bool near_t = false;
                for (int i = 3; i < 6; ++i)
                    if (active_mask[i] == '1' && u[i].alive && u[i].visible && dist_pt(sp.x, sp.y, u[i].x, u[i].y) <= 28000) { near_t = true; break; }
                if (!near_t && team_idx == 0) {
                    for (int id = 0; id < 2; ++id)
                        if (site_hp[id] > 0 && dist_pt(sp.x, sp.y, site_pos[id][0], site_pos[id][1]) <= 15000) { near_t = true; break; }
                }
                if (near_t) return {ACT_SKILL, 0, 0, 0, msg_out, true};
            } else if (lo.main_w == WEP_STAFF) {
                // Magic Trap: 3200 radius, 10t windup -> 40t enemy stun + ally Grievous cleanse + 17.5 HP Large heal + 30% haste!
                bool in_mortar = false;
                for (const auto& m : active_mortars)
                    if (m.impact_t - t_now <= 40 && dist_pt(sp.x, sp.y, m.x, m.y) <= m.radius + 1000) in_mortar = true;
                if (!in_mortar) {
                    std::vector<std::pair<i64, i64>> cands;
                    for (int i = 3; i < 6; ++i) {
                        if (active_mask[i] == '1' && u[i].alive && u[i].visible && dist_pt(sp.x, sp.y, u[i].x, u[i].y) <= 58000) {
                            cands.push_back(predict_enemy(i, u[i], 13));
                            cands.push_back({u[i].x, u[i].y});
                        }
                    }
                    for (int i = 0; i < 3; ++i) {
                        if (active_mask[i] == '1' && u[i].alive && dist_pt(sp.x, sp.y, u[i].x, u[i].y) <= 58000) {
                            cands.push_back({u[i].x, u[i].y});
                        }
                    }
                    i64 best_tx = 0, best_ty = 0, best_tsc = 0;
                    for (auto [tx, ty] : cands) {
                        if (dist2_pt(sp.x, sp.y, tx, ty) > 59000LL * 59000LL) continue;
                        if (!NavGrid::inside_hex(cfg, tx, ty, 300)) continue;
                        i64 sc = 0;
                        int hit_e = 0, hit_a = 0;
                        for (int i = 3; i < 6; ++i) {
                            if (active_mask[i] != '1' || !u[i].alive || !u[i].visible) continue;
                            if (u[i].unstop_t > 12 || u[i].invuln_t > 12) continue;
                            auto [ex, ey] = predict_enemy(i, u[i], 13);
                            i64 reach = 3200 + body_radius(los[i].body) - 100;
                            if (dist2_pt(tx, ty, ex, ey) <= reach * reach) {
                                ++hit_e;
                                sc += 52000;
                                if (dist2_pt(u[i].x, u[i].y, cart_x, cart_y) <= 19000LL * 19000LL) sc += 22000;
                                if (u[i].windup_t > 4 || u[i].stun_t > 4) sc += 18000;
                            }
                        }
                        for (int i = 0; i < 3; ++i) {
                            if (active_mask[i] != '1' || !u[i].alive) continue;
                            i64 reach = 3200 + body_radius(los[i].body) - 100;
                            if (dist2_pt(tx, ty, u[i].x, u[i].y) <= reach * reach) {
                                ++hit_a;
                                if (u[i].hp * 100 < u[i].max_hp * 88) sc += 24000;
                                if (u[i].grievous_t > 5) sc += 22000;
                                if (dist2_pt(u[i].x, u[i].y, cart_x, cart_y) <= 19000LL * 19000LL) sc += 12000;
                            }
                        }
                        if (hit_e >= 2) sc += 40000;
                        if (hit_a >= 2 && hit_e >= 1) sc += 25000;
                        if (sc > best_tsc) { best_tsc = sc; best_tx = tx; best_ty = ty; }
                    }
                    if (best_tsc >= 52000) return {ACT_SKILL, best_tx, best_ty, 0, msg_out, true};
                }
            } else if (lo.main_w == WEP_ENERGY && sp.overload_t == 0 && sp.cd_main <= 6) {
                bool los_t = false;
                for (int i = 3; i < 6; ++i)
                    if (active_mask[i] == '1' && u[i].alive && u[i].visible && dist_pt(sp.x, sp.y, u[i].x, u[i].y) <= 46000 &&
                        shot_clear(sp.x, sp.y, u[i].x, u[i].y, 500, cart_x, cart_y, false, site_hp)) { los_t = true; break; }
                if (!los_t && team_idx == 0) {
                    for (int id = 0; id < 2; ++id)
                        if (site_hp[id] >= 5000 && dist_pt(sp.x, sp.y, site_pos[id][0], site_pos[id][1]) <= 50000 &&
                            shot_clear(sp.x, sp.y, site_pos[id][0], site_pos[id][1], 500, cart_x, cart_y, false, site_hp, id)) { los_t = true; break; }
                }
                if (los_t) return {ACT_SKILL, 0, 0, 0, msg_out, true};
            } else if (lo.main_w == WEP_SNIPER && sp.double_ready_t == 0 && sp.cd_main <= 6) {
                bool los_t = false;
                for (int i = 3; i < 6; ++i)
                    if (active_mask[i] == '1' && u[i].alive && u[i].visible && dist_pt(sp.x, sp.y, u[i].x, u[i].y) <= 78000 &&
                        shot_clear(sp.x, sp.y, u[i].x, u[i].y, 400, cart_x, cart_y, false, site_hp)) { los_t = true; break; }
                if (los_t) return {ACT_SKILL, 0, 0, 0, msg_out, true};
            }
        }

        // --- D. High-Priority Team Staff Heal (2.5s CD on Main Staff -> keep 3x Large topped off!) ---
        if (sp.cd_gcd == 0) {
            for (int is_main : {1, 0}) {
                int w = is_main ? lo.main_w : lo.sub_w;
                i64 cd = is_main ? sp.cd_main : sp.cd_sub;
                if (w != WEP_STAFF || cd > 0) continue;
                int best_a = -1; i64 best_urg = 0;
                for (int i = 0; i < 3; ++i) {
                    if (active_mask[i] != '1' || !u[i].alive) continue;
                    if (i > 0 && dist2_pt(sp.x, sp.y, u[i].x, u[i].y) > 39500LL * 39500LL) continue;
                    i64 miss = u[i].max_hp - u[i].hp;
                    if (miss < 1400) continue;
                    i64 pct_miss = miss * 100 / imax(1LL, u[i].max_hp);
                    if (pct_miss >= (is_main ? 18 : 35) || (los[i].body == BODY_LARGE && miss >= 1800)) {
                        i64 urg = pct_miss * 100 + miss / 16 + (dist2_pt(u[i].x, u[i].y, cart_x, cart_y) <= 18000LL * 18000LL ? 1500 : 0) + (u[i].grievous_t > 0 ? -1000 : 0);
                        if (urg > best_urg) { best_urg = urg; best_a = i; }
                    }
                }
                if (best_a >= 0) return {is_main ? ACT_PRIMARY : ACT_SECONDARY, best_a, 0, 0, msg_out, true};
            }
        }

        // --- E. Interrupt Enemy Repairs ---
        if (sp.cd_gcd == 0) {
            for (const auto& rp : repairs) {
                int ev = rp[0];
                if (ev < 3 || ev >= 6 || active_mask[ev] != '1' || !u[ev].alive || !u[ev].visible) continue;
                i64 d = dist_pt(sp.x, sp.y, u[ev].x, u[ev].y);
                for (int is_main : {1, 0}) {
                    int w = is_main ? lo.main_w : lo.sub_w;
                    i64 cd = is_main ? sp.cd_main : sp.cd_sub;
                    if (cd > 0) continue;
                    i64 act_k = is_main ? ACT_PRIMARY : ACT_SECONDARY;
                    if (w == WEP_BLADE && d <= 6000 + my_rad + body_radius(los[ev].body) + 800) {
                        return {act_k, norm_mdeg(atan2_mdeg(u[ev].y - sp.y, u[ev].x - sp.x)), 1000, 0, msg_out, true};
                    }
                    if (w == WEP_ENERGY && d <= 49500 && shot_clear(sp.x, sp.y, u[ev].x, u[ev].y, 500, cart_x, cart_y, false, site_hp)) {
                        return {act_k, norm_mdeg(atan2_mdeg(u[ev].y - sp.y, u[ev].x - sp.x)), 0, 0, msg_out, true};
                    }
                    if (w == WEP_SNIPER && d <= 79000 && shot_clear(sp.x, sp.y, u[ev].x, u[ev].y, 400, cart_x, cart_y, false, site_hp)) {
                        return {act_k, norm_mdeg(atan2_mdeg(u[ev].y - sp.y, u[ev].x - sp.x)), 0, 0, msg_out, true};
                    }
                }
            }
        }

        // --- F. Standard Weapon Attacks (Main then Sub; accurate +3 delay & range!) ---
        if (sp.cd_gcd == 0) {
            auto try_weapon = [&](bool is_main) -> Action {
                int w = is_main ? lo.main_w : lo.sub_w;
                i64 cd = is_main ? sp.cd_main : sp.cd_sub;
                if (cd > 0) return {ACT_NONE, 0, 0, 0, msg_out, false};
                i64 act_k = is_main ? ACT_PRIMARY : ACT_SECONDARY;

                if (w == WEP_STAFF) {
                    int best_a = -1; i64 best_need = 0;
                    for (int i = 0; i < 3; ++i) {
                        if (active_mask[i] != '1' || !u[i].alive) continue;
                        if (i > 0 && dist2_pt(sp.x, sp.y, u[i].x, u[i].y) > 39000LL * 39000LL) continue;
                        i64 miss = u[i].max_hp - u[i].hp;
                        if (miss >= 1100) {
                            i64 need = miss * 100 / imax(1LL, u[i].max_hp) + (los[i].body == BODY_LARGE ? 15 : 0);
                            if (need > best_need) { best_need = need; best_a = i; }
                        }
                    }
                    if (best_a >= 0) return {act_k, best_a, 0, 0, msg_out, true};
                    return {ACT_NONE, 0, 0, 0, msg_out, false};
                }

                if (w == WEP_BLADE) {
                    int best_e = -1; i64 best_sc = -INF64, best_dir = 0;
                    for (int i = 3; i < 6; ++i) {
                        if (active_mask[i] != '1' || !u[i].alive || !u[i].visible || u[i].invuln_t > 6) continue;
                        i64 d0 = dist_pt(sp.x, sp.y, u[i].x, u[i].y);
                        i64 close_d = imin(1800LL, sp.speed * 2);
                        i64 reach = 6000 + my_rad + body_radius(los[i].body) + close_d;
                        if (d0 > reach + 3200) continue; // prevent long-range whiffs against fast Small/Haste!
                        auto [px, py] = predict_enemy(i, u[i], 6);
                        i64 d = dist_pt(sp.x, sp.y, px, py);
                        if (d > reach && d0 > 6000 + my_rad + body_radius(los[i].body) + 800) continue;
                        if (NavGrid::segment_hits_wall(cfg, sp.x, sp.y, px, py, 200)) continue;
                        i64 td = norm_mdeg(atan2_mdeg(py - sp.y, px - sp.x));
                        bool defl = (u[i].deflect_t > 6 && iabs(angle_diff_mdeg(u[i].deflect_dir, norm_mdeg(td + 180000))) <= 75000);
                        bool backstab = (u[i].shield == 0 && iabs(angle_diff_mdeg(u[i].dir, td)) <= 60000);
                        i64 sc = 100000 - d - (u[i].hp + u[i].shield) - (defl ? 85000 : 0) + (backstab ? 18000 : 0);
                        if (dist2_pt(u[i].x, u[i].y, cart_x, cart_y) <= 17000LL * 17000LL) sc += 25000;
                        if (los[i].main_w == WEP_STAFF) sc += 32000;
                        else if (los[i].body == BODY_SMALL) sc += 16000;
                        if (sc > best_sc) { best_sc = sc; best_e = i; best_dir = td; }
                    }
                    if (best_e >= 0 && best_sc > 0) return {act_k, best_dir, 1000, 0, msg_out, true};
                    if (team_idx == 0) {
                        for (int id = 0; id < 2; ++id) {
                            if (site_hp[id] <= 0) continue;
                            if (dist_pt(sp.x, sp.y, site_pos[id][0], site_pos[id][1]) <= 6000 + my_rad + 1800 + sp.speed) {
                                return {act_k, norm_mdeg(atan2_mdeg(site_pos[id][1] - sp.y, site_pos[id][0] - sp.x)), 1000, 0, msg_out, true};
                            }
                        }
                    }
                    return {ACT_NONE, 0, 0, 0, msg_out, false};
                }

                if (w == WEP_ENERGY) {
                    int best_e = -1; i64 best_sc = -INF64, best_dir = 0;
                    for (int i = 3; i < 6; ++i) {
                        if (active_mask[i] != '1' || !u[i].alive || !u[i].visible) continue;
                        i64 d0 = dist_pt(sp.x, sp.y, u[i].x, u[i].y);
                        if (d0 > 51500) continue;
                        i64 flight = d0 / 2000;
                        auto [px, py] = predict_enemy(i, u[i], 3 + flight);
                        flight = dist_pt(sp.x, sp.y, px, py) / 2000;
                        std::tie(px, py) = predict_enemy(i, u[i], 3 + flight);
                        // If full lead is blocked by wall/cart, fallback to half-lead or current pos!
                        if (!shot_clear(sp.x, sp.y, px, py, 500, cart_x, cart_y, false, site_hp)) {
                            px = (u[i].x + px) / 2; py = (u[i].y + py) / 2;
                            if (!shot_clear(sp.x, sp.y, px, py, 500, cart_x, cart_y, false, site_hp)) {
                                px = u[i].x; py = u[i].y;
                                if (!shot_clear(sp.x, sp.y, px, py, 500, cart_x, cart_y, false, site_hp)) continue;
                            }
                        }
                        i64 d = dist_pt(sp.x, sp.y, px, py);
                        i64 max_eff = 50000 + my_rad + body_radius(los[i].body) - 1600;
                        if (d > max_eff) continue;
                        i64 td = norm_mdeg(atan2_mdeg(py - sp.y, px - sp.x));
                        bool defl = (u[i].deflect_t > 3 + flight && iabs(angle_diff_mdeg(u[i].deflect_dir, norm_mdeg(td + 180000))) <= 78000);
                        if (defl || u[i].invuln_t > 3 + flight) continue;
                        i64 sc = 100000 - d - (u[i].hp + u[i].shield) * 2;
                        if (dist2_pt(u[i].x, u[i].y, cart_x, cart_y) <= 18000LL * 18000LL) sc += 26000;
                        if (u[i].hp + u[i].shield <= 2800) sc += 35000;
                        if (sc > best_sc) { best_sc = sc; best_e = i; best_dir = td; }
                    }
                    if (team_idx == 0) {
                        for (int id = 0; id < 2; ++id) {
                            if (site_hp[id] <= 0) continue;
                            i64 d = dist_pt(sp.x, sp.y, site_pos[id][0], site_pos[id][1]);
                            if (d <= 51500 && shot_clear(sp.x, sp.y, site_pos[id][0], site_pos[id][1], 500, cart_x, cart_y, false, site_hp, id)) {
                                i64 cart_d = dist_pt(cart_x, cart_y, site_pos[id][0], site_pos[id][1]);
                                i64 tsc = (site_owner[id] >= 0 ? 88000 : 62000) - d / 2 + (cart_d <= 72000 ? 25000 : 0);
                                if (site_hp[id] <= 5000) tsc += 35000;
                                if (tsc > best_sc) {
                                    best_sc = tsc; best_e = 6 + id;
                                    best_dir = norm_mdeg(atan2_mdeg(site_pos[id][1] - sp.y, site_pos[id][0] - sp.x));
                                }
                            }
                        }
                    }
                    if (best_e >= 0) return {act_k, best_dir, 0, 0, msg_out, true};
                    return {ACT_NONE, 0, 0, 0, msg_out, false};
                }

                if (w == WEP_SNIPER) {
                    for (const auto& m : active_mortars)
                        if (m.impact_t - t_now <= 40 && dist_pt(sp.x, sp.y, m.x, m.y) <= m.radius + 1000)
                            return {ACT_NONE, 0, 0, 0, msg_out, false};
                    int best_e = -1; i64 best_sc = -INF64, best_dir = 0;
                    for (int i = 3; i < 6; ++i) {
                        if (active_mask[i] != '1' || !u[i].alive || !u[i].visible || u[i].invuln_t > 12) continue;
                        i64 d0 = dist_pt(sp.x, sp.y, u[i].x, u[i].y);
                        if (d0 > 79000 || (los[i].main_w == WEP_BLADE && d0 < 12000 && !is_main)) continue;
                        auto [px, py] = predict_enemy(i, u[i], 13);
                        i64 d = dist_pt(sp.x, sp.y, px, py);
                        if (d > 79000 || !shot_clear(sp.x, sp.y, px, py, 400, cart_x, cart_y, false, site_hp)) continue;
                        i64 td = norm_mdeg(atan2_mdeg(py - sp.y, px - sp.x));
                        i64 sc = 100000 - d / 2 - (u[i].hp + u[i].shield);
                        if (dist2_pt(u[i].x, u[i].y, cart_x, cart_y) <= 18000LL * 18000LL) sc += 22000;
                        if (sc > best_sc) { best_sc = sc; best_e = i; best_dir = td; }
                    }
                    if (team_idx == 0 && best_e < 0) {
                        for (int id = 0; id < 2; ++id) {
                            if (site_hp[id] <= 0) continue;
                            i64 d = dist_pt(sp.x, sp.y, site_pos[id][0], site_pos[id][1]);
                            if (d <= 79000 && shot_clear(sp.x, sp.y, site_pos[id][0], site_pos[id][1], 400, cart_x, cart_y, false, site_hp, id)) {
                                return {act_k, norm_mdeg(atan2_mdeg(site_pos[id][1] - sp.y, site_pos[id][0] - sp.x)), 0, 0, msg_out, true};
                            }
                        }
                    }
                    if (best_e >= 0) return {act_k, best_dir, 0, 0, msg_out, true};
                }
                return {ACT_NONE, 0, 0, 0, msg_out, false};
            };

            // On Energy/Blade, prioritize 35-dmg Sub Blade if an enemy or tower is right in melee range!
            if (lo.main_w == WEP_ENERGY && lo.sub_w == WEP_BLADE && sp.cd_sub == 0) {
                Action sb = try_weapon(false);
                if (sb.ok && sb.kind != ACT_NONE) return sb;
            }
            Action a = try_weapon(true);
            if (a.ok && a.kind != ACT_NONE) return a;
            a = try_weapon(false);
            if (a.ok && a.kind != ACT_NONE) return a;
        }
        return {ACT_NONE, 0, 0, 0, msg_out, false};
    }

    std::pair<i64, i64> cart_cover_spot(const SelfPred& sp, i64 cart_x, i64 cart_y, i64 cart_prog,
                                        const UnitObs u[6], const i64 site_hp[3], const int site_owner[3],
                                        i64 prefer_dist = 8500) const {
        const i64 rad = body_radius(los[0].body);
        auto [fx, fy] = cart_pos_at_progress(imin(1600LL, cart_prog + 45));
        i64 fwd_dir = norm_mdeg(atan2_mdeg(fy - cart_y, fx - cart_x));

        i64 tx = 0, ty = 0; int cnt = 0;
        for (int i = 3; i < 6; ++i) {
            if (active_mask[i] != '1' || !u[i].alive || !u[i].visible) continue;
            i64 d = dist_pt(cart_x, cart_y, u[i].x, u[i].y);
            if (d <= 75000 && d > 0) { tx += tdiv((u[i].x - cart_x) * 10000, d); ty += tdiv((u[i].y - cart_y) * 10000, d); ++cnt; }
        }
        if (team_idx == 0) {
            for (int id = 0; id < 2; ++id) {
                if (site_hp[id] > 0 && site_owner[id] >= 0) {
                    i64 d = dist_pt(cart_x, cart_y, site_pos[id][0], site_pos[id][1]);
                    if (d <= 68000 && d > 0) { tx += tdiv((site_pos[id][0] - cart_x) * 15000, d); ty += tdiv((site_pos[id][1] - cart_y) * 15000, d); ++cnt; }
                }
            }
        }

        i64 best_x = cart_x, best_y = cart_y, best_sc = -INF64;
        const bool is_ranged = (los[0].main_w == WEP_ENERGY || los[0].main_w == WEP_SNIPER);
        for (i64 ring_r : (is_ranged ? std::array<i64, 2>{prefer_dist, 13800} : std::array<i64, 2>{prefer_dist, 9500})) {
            for (int k = 0; k < 12; ++k) {
                i64 a = norm_mdeg(fwd_dir + k * 30000);
                i64 cx = cart_x + tdiv(ring_r * cos_mdeg(a), TRIG_SCALE);
                i64 cy = cart_y + tdiv(ring_r * sin_mdeg(a), TRIG_SCALE);
                if (!nav.point_static_legal(cx, cy, rad + 100, false)) continue;
                if (dist2_pt(cx, cy, cart_x, cart_y) > 14600LL * 14600LL) continue;
                i64 sc = 0;
                if (cnt > 0) sc -= ((cx - cart_x) * tx + (cy - cart_y) * ty) / 800;
                else sc += (180000 - iabs(angle_diff_mdeg(a, fwd_dir))) / 15;
                // Ranged units strongly avoid enemy Blade cleave zones while staying INSIDE the 155-grid cart ring,
                // AND prefer spots with clear Energy LOS to enemies or active Sentry Towers!
                if (is_ranged) {
                    bool has_los = false;
                    for (int i = 3; i < 6; ++i) {
                        if (active_mask[i] != '1' || !u[i].alive || !u[i].visible) continue;
                        bool e_blade = (los[i].main_w == WEP_BLADE || los[i].sub_w == WEP_BLADE);
                        i64 ed = dist_pt(cx, cy, u[i].x, u[i].y);
                        i64 safe_r = e_blade ? 12800 : 7500;
                        if (ed < safe_r) sc -= (safe_r - ed) * (e_blade ? 11 : 4);
                        if (!has_los && ed <= 48000 && shot_clear(cx, cy, u[i].x, u[i].y, 500, cart_x, cart_y, false, site_hp))
                            has_los = true;
                    }
                    if (!has_los && team_idx == 0) {
                        for (int id = 0; id < 2; ++id) {
                            if (site_hp[id] > 0 && dist_pt(cx, cy, site_pos[id][0], site_pos[id][1]) <= 49000 &&
                                shot_clear(cx, cy, site_pos[id][0], site_pos[id][1], 500, cart_x, cart_y, false, site_hp, id))
                                has_los = true;
                        }
                    }
                    if (has_los) sc += 16000;
                }
                sc -= dist_pt(sp.x, sp.y, cx, cy) / 5;
                for (const auto& m : active_mortars)
                    if (dist_pt(cx, cy, m.x, m.y) <= m.radius + 1500) sc -= 500000;
                if (sc > best_sc) { best_sc = sc; best_x = cx; best_y = cy; }
            }
        }
        return {best_x, best_y};
    }

    std::pair<i64, i64> choose_mortar_target(i64 cart_x, i64 cart_y, i64 cart_prog, const UnitObs u[6]) const {
        if (team_idx == 1) {
            int atk_near = 0, def_near = 0;
            for (int i = 3; i < 6; ++i)
                if (active_mask[i] == '1' && u[i].alive && u[i].visible && dist2_pt(u[i].x, u[i].y, cart_x, cart_y) <= 22000LL * 22000LL) ++atk_near;
            for (int i = 0; i < 2; ++i)
                if (active_mask[i] == '1' && u[i].alive && dist2_pt(u[i].x, u[i].y, cart_x, cart_y) <= 18000LL * 18000LL) ++def_near;
            i64 lead_prog = (atk_near >= 2 && def_near == 0) ? 84 : (atk_near > def_near ? 44 : 0);
            auto [tx, ty] = cart_pos_at_progress(imin(1600LL, cart_prog + lead_prog));
            if (!NavGrid::inside_hex(cfg, tx, ty, 500)) return {cart_x, cart_y};
            return {tx, ty};
        } else {
            for (int i = 3; i < 6; ++i) {
                if (active_mask[i] == '1' && u[i].alive && u[i].visible && NavGrid::inside_hex(cfg, u[i].x, u[i].y, 500))
                    return {u[i].x, u[i].y};
            }
            return {0, cfg.hex_h - 25000};
        }
    }

    Action decide_tick(i64 t_now, i64 left, const UnitObs u[6], const std::vector<ProjObs>& projs,
                       int hp_on, i64 hp_tmr, int sp_on, i64 sp_tmr,
                       i64 cart_x, i64 cart_y, i64 cart_prog,
                       const i64 site_hp[3], const i64 site_ready[3], const int site_owner[3],
                       const std::vector<std::array<int, 4>>& repairs) {
        (void)left;
        const UnitObs& me = u[0];
        if (!me.alive) return {ACT_NONE, 0, 0, 0, 0, true};

        const Loadout& lo = los[0];
        const i64 rad = body_radius(lo.body);
        const SelfPred sp = predict_self_3ticks(me, cart_x, cart_y);
        i64 msg_out = 1;

        // 1. Defensive survival / Bless / Shield / Growth
        if (sp.windup_t == 0 && sp.laser_t == 0 && sp.double_fire_cd == 0) {
            Action def_act = try_defense_or_survival(sp, u, projs, cart_x, cart_y, site_hp, msg_out);
            if (def_act.ok && def_act.kind != ACT_NONE) return def_act;
        }

        // 2. Urgent Mortar escape!
        bool in_urgent_mortar = false;
        for (const auto& m : active_mortars) {
            i64 rem = m.impact_t - (t_now + 3);
            if (rem >= -1 && rem <= 38 && dist_pt(sp.x, sp.y, m.x, m.y) <= m.radius + 1200) {
                in_urgent_mortar = true; break;
            }
        }
        if (in_urgent_mortar && sp.laser_t == 0 && me.bless_t <= 10) {
            i64 gx = cart_x, gy = cart_y;
            for (const auto& m : active_mortars) {
                if (dist_pt(sp.x, sp.y, m.x, m.y) <= m.radius + 1200) {
                    i64 out_dir = (sp.x == m.x && sp.y == m.y) ? norm_mdeg(atan2_mdeg(cart_y - m.y, cart_x - m.x))
                                                               : norm_mdeg(atan2_mdeg(sp.y - m.y, sp.x - m.x));
                    gx = m.x + tdiv((m.radius + 5000) * cos_mdeg(out_dir), TRIG_SCALE);
                    gy = m.y + tdiv((m.radius + 5000) * sin_mdeg(out_dir), TRIG_SCALE);
                    break;
                }
            }
            return move_towards_safely(sp, gx, gy, t_now, u, projs, cart_x, cart_y, site_hp, site_owner, msg_out, true);
        }

        // 3. Defense Facility Choreography (Fast Med Defender 1 -> Tower 0; Large Defender 0 -> Mortar + Tower 1 -> Cart Stall!)
        if (team_idx == 1) {
            auto can_interact_site = [&](int id) {
                return dist2_pt(sp.x, sp.y, site_pos[id][0], site_pos[id][1]) <= 5700LL * 5700LL &&
                       !NavGrid::segment_hits_wall(cfg, sp.x, sp.y, site_pos[id][0], site_pos[id][1], 1) &&
                       !PayloadNav::ledge_blocks(cfg.payload.ledges, sp.x, sp.y, site_pos[id][0], site_pos[id][1], 1, false);
            };

            // Instant deploy undeployed tower 0/1 if within reach
            for (int id = 0; id < 2; ++id) {
                if (site_hp[id] > 0 && site_owner[id] < 0 && can_interact_site(id) && sp.windup_t == 0 && sp.laser_t == 0 && sp.recovery_t == 0) {
                    return {9, id, 0, 0, 2 + id, true};
                }
            }
            // Instant fire mortar if within reach & ready
            if (site_hp[2] > 0 && site_ready[2] <= t_now + 3 && can_interact_site(2) && sp.windup_t == 0 && sp.laser_t == 0 && sp.recovery_t == 0) {
                auto [mx, my] = choose_mortar_target(cart_x, cart_y, cart_prog, u);
                return {9, 2, mx, my, 4, true};
            }

            // Continue safe repair channel
            int my_rep_pad = -1, my_rep_elapsed = 0;
            for (const auto& rp : repairs) if (rp[0] == 0) { my_rep_pad = rp[1]; my_rep_elapsed = rp[2]; }
            if (my_rep_pad >= 0 && can_interact_site(my_rep_pad)) {
                i64 dn = eval_danger(sp.x, sp.y, rad, t_now + 3, u, projs, cart_x, cart_y, site_hp, site_owner);
                bool enemy_near = false;
                for (int i = 3; i < 6; ++i)
                    if (active_mask[i] == '1' && u[i].alive && u[i].visible && dist_pt(sp.x, sp.y, u[i].x, u[i].y) <= 22000) enemy_near = true;
                if (dn < 30000 && !enemy_near && me.hp * 100 >= me.max_hp * 40) {
                    bool needed = (site_hp[my_rep_pad] <= 0) || (my_rep_pad < 2 && site_hp[my_rep_pad] < 15000);
                    if (needed || my_rep_elapsed >= 45) return {10, my_rep_pad, 0, 0, 2 + my_rep_pad, true};
                }
            }

            // Opening & Mobility Boost for Defense:
            // Pop Haste / Empowered Blade immediately at t=0 for +75% / +25% sprint (and Dash CD refund!)
            if (t_now < 25 && sp.windup_t == 0 && sp.laser_t == 0 && sp.recovery_t == 0) {
                if (lo.move_s == MOVE_HASTE && sp.cd_move == 0 && sp.haste_t == 0 && me.spawn_haste_t <= 3) {
                    return {ACT_MOVE_SKILL, 0, 0, 0, msg_out, true};
                }
                if (lo.main_w == WEP_BLADE && sp.cd_skill == 0 && sp.empower_blade_t == 0) {
                    return {ACT_SKILL, 0, 0, 0, msg_out, true};
                }
            }

            // Defender 1 (MOVE_DASH Ledge-Drop Specialist!):
            // 1) Fire opening Mortar (~t=60 via Ledge-Drop Dash!) & later respawns near Mortar;
            // 2) Deploy Tower 1 (~t=165) right after Mortar!
            if (slot_in_team == 1) {
                if (site_hp[2] > 0 && site_ready[2] <= t_now + 35) {
                    i64 my_md = dist_pt(sp.x, sp.y, site_pos[2][0], site_pos[2][1]);
                    bool opening_mortar = (t_now < 120);
                    bool respawn_mortar = (my_md <= 44000 && dist_pt(sp.x, sp.y, cart_x, cart_y) >= 28000 && cart_prog < 1340);
                    if (opening_mortar || respawn_mortar) {
                        msg_out = 4;
                        if (can_interact_site(2) && site_ready[2] <= t_now + 3) {
                            auto [mx, my] = choose_mortar_target(cart_x, cart_y, cart_prog, u);
                            return {9, 2, mx, my, msg_out, true};
                        }
                        return move_towards_safely(sp, site_pos[2][0], site_pos[2][1], t_now, u, projs, cart_x, cart_y, site_hp, site_owner, msg_out, false);
                    }
                }
                if (site_hp[1] > 0 && site_owner[1] < 0) {
                    i64 d1 = dist_pt(sp.x, sp.y, site_pos[1][0], site_pos[1][1]);
                    if (t_now < 280 || d1 <= 36000 || (cart_prog >= 350 && d1 <= 56000)) {
                        msg_out = 3;
                        if (can_interact_site(1)) return {9, 1, 0, 0, msg_out, true};
                        return move_towards_safely(sp, site_pos[1][0], site_pos[1][1], t_now, u, projs, cart_x, cart_y, site_hp, site_owner, msg_out, false);
                    }
                }
            }

            // Defender 0 (MOVE_HASTE Large Staller!):
            // Deploy Tower 0 early (~t=180 with +75% Haste+Empowered sprint!), then camp cart!
            if (slot_in_team == 0) {
                if (site_hp[0] > 0 && site_owner[0] < 0 && (cart_prog < 550 || dist_pt(sp.x, sp.y, site_pos[0][0], site_pos[0][1]) <= 34000)) {
                    msg_out = 2;
                    if (can_interact_site(0)) return {9, 0, 0, 0, msg_out, true};
                    return move_towards_safely(sp, site_pos[0][0], site_pos[0][1], t_now, u, projs, cart_x, cart_y, site_hp, site_owner, msg_out, false);
                }
                if (site_hp[1] > 0 && site_owner[1] < 0 && dist_pt(sp.x, sp.y, site_pos[1][0], site_pos[1][1]) <= 24000) {
                    msg_out = 3;
                    if (can_interact_site(1)) return {9, 1, 0, 0, msg_out, true};
                    return move_towards_safely(sp, site_pos[1][0], site_pos[1][1], t_now, u, projs, cart_x, cart_y, site_hp, site_owner, msg_out, false);
                }
            }

            // Grab SP item near Defense spawn ONLY when close enough not to abandon cart!
            if ((sp_on || sp_tmr <= 30) && me.sp <= 8500) {
                i64 my_sd = dist_pt(sp.x, sp.y, cfg.sp_item_x, cfg.sp_item_y);
                i64 ally_sd = (active_mask[1] == '1' && u[1].alive) ? dist_pt(u[1].x, u[1].y, cfg.sp_item_x, cfg.sp_item_y) : INF64;
                bool ally_stalling = (active_mask[1] == '1' && u[1].alive && dist2_pt(u[1].x, u[1].y, cart_x, cart_y) <= 22000LL * 22000LL);
                if (my_sd <= (ally_stalling ? 36000 : 24000) && (my_sd <= ally_sd || u[1].sp >= 9000)) {
                    Action c = try_combat(sp, t_now, u, cart_x, cart_y, cart_prog, site_hp, site_owner, repairs, 5);
                    if (c.ok && c.kind != ACT_NONE) return c;
                    return move_towards_safely(sp, cfg.sp_item_x, cfg.sp_item_y, t_now, u, projs, cart_x, cart_y, site_hp, site_owner, 5, false);
                }
            }

            // Safe rebuild of destroyed relevant tower
            for (int id = 0; id < 2; ++id) {
                bool relevant = (id == 0 && cart_prog < 880) || (id == 1 && cart_prog >= 450);
                if (!relevant || site_hp[id] > 0) continue;
                if (dist_pt(sp.x, sp.y, site_pos[id][0], site_pos[id][1]) > 35000) continue;
                bool safe = true;
                for (int i = 3; i < 6; ++i)
                    if (active_mask[i] == '1' && u[i].alive && u[i].visible && dist_pt(u[i].x, u[i].y, site_pos[id][0], site_pos[id][1]) <= 46000) safe = false;
                if (safe && me.hp * 100 >= me.max_hp * 65) {
                    if (can_interact_site(id)) return {10, id, 0, 0, 2 + id, true};
                    return move_towards_safely(sp, site_pos[id][0], site_pos[id][1], t_now, u, projs, cart_x, cart_y, site_hp, site_owner, 2 + id, false);
                }
            }
        }

        // 4. Combat actions
        {
            i64 nearest_e = INF64;
            for (int i = 3; i < 6; ++i)
                if (active_mask[i] == '1' && u[i].alive && u[i].visible)
                    nearest_e = imin(nearest_e, dist_pt(sp.x, sp.y, u[i].x, u[i].y));
            bool preserve_haste = (me.spawn_haste_t > 5 && nearest_e > 45000 && dist_pt(sp.x, sp.y, cart_x, cart_y) > 35000);
            if (!preserve_haste || sp.windup_t > 0 || sp.laser_t > 0 || sp.double_fire_cd > 0) {
                Action c = try_combat(sp, t_now, u, cart_x, cart_y, cart_prog, site_hp, site_owner, repairs, msg_out);
                if (c.ok && c.kind != ACT_NONE) return c;
            }
        }

        // 4.5. Proactive Mobility Skills (MOVE_HASTE & Empowered Blade +25% sprint!)
        if (sp.windup_t == 0 && sp.laser_t == 0 && sp.recovery_t == 0) {
            i64 my_dc = dist_pt(sp.x, sp.y, cart_x, cart_y);
            i64 nearest_e = INF64;
            for (int i = 3; i < 6; ++i)
                if (active_mask[i] == '1' && u[i].alive && u[i].visible)
                    nearest_e = imin(nearest_e, dist_pt(sp.x, sp.y, u[i].x, u[i].y));
            if (lo.move_s == MOVE_HASTE && sp.cd_move == 0 && sp.haste_t == 0 && me.spawn_haste_t <= 5) {
                if (t_now < 20 || my_dc >= 16000 || me.slow_t >= 10 || nearest_e <= 26000) {
                    return {ACT_MOVE_SKILL, 0, 0, 0, msg_out, true};
                }
            }
            if (lo.main_w == WEP_BLADE && sp.cd_skill == 0 && sp.empower_blade_t == 0 && (t_now < 20 || my_dc >= 20000)) {
                return {ACT_SKILL, 0, 0, 0, msg_out, true};
            }
        }

        // 5. Tactical Movement
        if (team_idx == 0) {
            // === ATTACK MOVEMENT ===
            // Grab HP item if active/soon & near it
            if (hp_on || hp_tmr <= 25) {
                i64 my_hd = dist_pt(sp.x, sp.y, cfg.hp_item_x, cfg.hp_item_y);
                if (my_hd <= 28000 && me.hp * 100 < me.max_hp * 68) {
                    return move_towards_safely(sp, cfg.hp_item_x, cfg.hp_item_y, t_now, u, projs, cart_x, cart_y, site_hp, site_owner, 5, false);
                }
            }
            if (sp_on && dist_pt(sp.x, sp.y, cfg.sp_item_x, cfg.sp_item_y) <= 24000 && me.sp < 9000) {
                return move_towards_safely(sp, cfg.sp_item_x, cfg.sp_item_y, t_now, u, projs, cart_x, cart_y, site_hp, site_owner, 5, false);
            }

            // Late-game Attack Mortar usage (when cart passes top-right near Mortar!)
            if (cart_prog >= 1020 && site_hp[2] > 0 && site_ready[2] <= t_now + 15 && slot_in_team >= 1) {
                i64 md = dist_pt(sp.x, sp.y, site_pos[2][0], site_pos[2][1]);
                if (md <= 5700 && sp.windup_t == 0 && sp.laser_t == 0 && sp.recovery_t == 0 &&
                    !NavGrid::segment_hits_wall(cfg, sp.x, sp.y, site_pos[2][0], site_pos[2][1], 1) &&
                    !PayloadNav::ledge_blocks(cfg.payload.ledges, sp.x, sp.y, site_pos[2][0], site_pos[2][1], 1, false)) {
                    auto [mx, my] = choose_mortar_target(cart_x, cart_y, cart_prog, u);
                    if (dist_pt(mx, my, cart_x, cart_y) > 25500) return {9, 2, mx, my, 4, true};
                }
            }

            // All 3 Large Attackers push cart tightly & collapse on stallers when Blade ready;
            // if 2+ other allies are already on the cart, Seat 2 can roam up to 340 grids to hunt kiting ranged defenders!
            int other_on_cart = 0;
            for (int i = 1; i < 3; ++i)
                if (active_mask[i] == '1' && u[i].alive && dist2_pt(u[i].x, u[i].y, cart_x, cart_y) <= 16500LL * 16500LL) ++other_on_cart;
            bool can_roam_hunt = (slot_in_team == 2 && other_on_cart >= 2);
            if (lo.main_w == WEP_BLADE && (sp.cd_main <= 12 || sp.cd_sub <= 12 || can_roam_hunt)) {
                int target_e = -1; i64 best_sc = -INF64;
                for (int i = 3; i < 6; ++i) {
                    if (active_mask[i] != '1' || !u[i].alive || !u[i].visible) continue;
                    i64 dc = dist_pt(u[i].x, u[i].y, cart_x, cart_y);
                    bool roam_ok = (can_roam_hunt && los[i].main_w == WEP_ENERGY);
                    if (dc > (roam_ok ? 36000 : 18000)) continue;
                    i64 dm = dist_pt(sp.x, sp.y, u[i].x, u[i].y);
                    if (dm > (roam_ok ? 40000 : 24000)) continue;
                    i64 sc = 70000 - dm - (u[i].hp + u[i].shield) + (dc <= 15500 ? 28000 : 0) + (u[i].stun_t > 4 ? 22000 : 0);
                    if (sc > best_sc) { best_sc = sc; target_e = i; }
                }
                if (target_e >= 0) {
                    i64 tx = u[target_e].x, ty = u[target_e].y;
                    if (!(can_roam_hunt && los[target_e].main_w == WEP_ENERGY)) {
                        i64 dtc = dist_pt(tx, ty, cart_x, cart_y);
                        if (dtc > 14500) {
                            tx = cart_x + tdiv((tx - cart_x) * 14400, dtc);
                            ty = cart_y + tdiv((ty - cart_y) * 14400, dtc);
                        }
                    }
                    return move_towards_safely(sp, tx, ty, t_now, u, projs, cart_x, cart_y, site_hp, site_owner, msg_out, true);
                }
            }

            auto [cx, cy] = cart_cover_spot(sp, cart_x, cart_y, cart_prog, u, site_hp, site_owner,
                                            lo.main_w == WEP_STAFF ? 9600 : 7000);
            return move_towards_safely(sp, cx, cy, t_now, u, projs, cart_x, cart_y, site_hp, site_owner, msg_out, true);
        } else {
            // === DEFENSE MOVEMENT (BOTH Large Blade/Blade Cart-Stallers strictly inside 15000 ring!) ===
            int target_e = -1; i64 best_sc = -INF64;
            for (int i = 3; i < 6; ++i) {
                if (active_mask[i] != '1' || !u[i].alive || !u[i].visible) continue;
                i64 dc = dist_pt(u[i].x, u[i].y, cart_x, cart_y);
                if (dc > 18000) continue;
                i64 dm = dist_pt(sp.x, sp.y, u[i].x, u[i].y);
                i64 sc = 65000 - dm - (u[i].hp + u[i].shield) + (los[i].main_w == WEP_STAFF ? 28000 : 0) + (los[i].body == BODY_SMALL ? 24000 : 0) + (dc <= 15500 ? 22000 : 0);
                if (sc > best_sc) { best_sc = sc; target_e = i; }
            }
            i64 my_dc = dist_pt(sp.x, sp.y, cart_x, cart_y);
            if (target_e >= 0 && my_dc <= 26000 && (sp.cd_main <= 14 || sp.cd_sub <= 14)) {
                i64 tx = u[target_e].x, ty = u[target_e].y;
                i64 d = dist_pt(sp.x, sp.y, tx, ty);
                if (lo.move_s == MOVE_DASH && sp.cd_move == 0 && (sp.cd_main <= 6 || sp.cd_sub <= 6) && d > 8000 && d < 15000 && dist_pt(tx, ty, cart_x, cart_y) <= 15000) {
                    i64 dd = norm_mdeg(atan2_mdeg(ty - sp.y, tx - sp.x));
                    i64 nx = sp.x + tdiv(6000 * cos_mdeg(dd), TRIG_SCALE);
                    i64 ny = sp.y + tdiv(6000 * sin_mdeg(dd), TRIG_SCALE);
                    if (nav.seg_dash_clear(sp.x, sp.y, nx, ny, rad, cart_x, cart_y))
                        return {ACT_MOVE_SKILL, dd, 0, 0, msg_out, true};
                }
                i64 dtc = dist_pt(tx, ty, cart_x, cart_y);
                if (dtc > 14500) {
                    tx = cart_x + tdiv((tx - cart_x) * 14400, dtc);
                    ty = cart_y + tdiv((ty - cart_y) * 14400, dtc);
                }
                return move_towards_safely(sp, tx, ty, t_now, u, projs, cart_x, cart_y, site_hp, site_owner, msg_out, true);
            }
            auto [cx, cy] = cart_cover_spot(sp, cart_x, cart_y, cart_prog, u, site_hp, site_owner, slot_in_team == 0 ? 7800 : 8800);
            return move_towards_safely(sp, cx, cy, t_now, u, projs, cart_x, cart_y, site_hp, site_owner, msg_out, true);
        }
    }

    int run() {
        {
            std::istringstream iss(next_line());
            iss >> cfg.steps >> cfg.hex_r >> cfg.hex_h >> cfg.spawn_r
                >> cfg.zone_x >> cfg.zone_y >> cfg.zone_r
                >> cfg.hp_item_x >> cfg.sp_item_x >> cfg.item_r;
        }
        int n_teams = 2, n_active = 5, coord_mode = 0;
        i64 step_ms = 10, first_ms = 1000;
        {
            std::istringstream iss(next_line());
            iss >> team_idx >> slot_in_team >> abs_slot >> n_teams >> n_active >> step_ms >> first_ms >> coord_mode;
        }
        active_mask = next_line();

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

        cfg.payload.enabled = true;
        cfg.payload.v3 = true;
        cfg.payload.use_guns = true;
        cfg.payload.use_mortar = true;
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
            if (tag == "VARIANT") {
                int tm_dummy = 0; iss >> variant >> mirror >> tm_dummy;
            } else if (tag == "ITEM_POS") {
                iss >> cfg.hp_item_x >> cfg.hp_item_y >> cfg.sp_item_x >> cfg.sp_item_y;
            } else if (tag == "TRACK") {
                size_t cnt = 0; iss >> cnt;
                cfg.payload.track.resize(cnt);
                for (size_t k = 0; k < cnt && i + 1 < map_ext.size(); ++k) {
                    std::istringstream pts(map_ext[++i]);
                    pts >> cfg.payload.track[k][0] >> cfg.payload.track[k][1];
                }
            } else if (tag == "LEDGE") {
                size_t cnt = 0; iss >> cnt;
                cfg.payload.ledges.resize(cnt);
                for (size_t k = 0; k < cnt && i + 1 < map_ext.size(); ++k) {
                    std::istringstream ls(map_ext[++i]);
                    ls >> cfg.payload.ledges[k][0] >> cfg.payload.ledges[k][1]
                       >> cfg.payload.ledges[k][2] >> cfg.payload.ledges[k][3] >> cfg.payload.ledges[k][4];
                }
            } else if (tag == "SITES") {
                size_t cnt = 0; iss >> cnt;
                cfg.payload.towers.clear();
                for (size_t k = 0; k < cnt && i + 1 < map_ext.size(); ++k) {
                    std::istringstream ss(map_ext[++i]);
                    int id = 0, kind = 0; i64 sx = 0, sy = 0;
                    ss >> id >> sx >> sy >> kind;
                    if (id >= 0 && id < 3) site_pos[id] = {sx, sy};
                    if (id < 2) cfg.payload.towers.push_back({sx, sy});
                    else cfg.payload.mortar = {sx, sy};
                }
            } else if (tag == "MORTAR_SPEC") {
                iss >> mortar_radius >> mortar_flight >> mortar_reveal;
            }
        }
        build_track_arc();

        {
            std::istringstream iss(next_line());
            int nt_prev = 0; iss >> round_idx >> nt_prev;
            for (int k = 0; k < nt_prev && k < 2; ++k) iss >> prev_scores[k];
        }
        for (int i = 0; i < 6; ++i) {
            std::istringstream iss(next_line());
            iss >> prev_los[i].body >> prev_los[i].main_w >> prev_los[i].sub_w
                >> prev_los[i].move_s >> prev_los[i].def_s >> prev_los[i].ult_s;
        }

        Loadout init_lo = pick_initial_loadout();
        std::cout << init_lo.body << ' ' << init_lo.main_w << ' ' << init_lo.sub_w << ' '
                  << init_lo.move_s << ' ' << init_lo.def_s << ' ' << init_lo.ult_s
                  << (team_idx == 1 ? " TURRET_AI" : "") << '\n' << std::flush;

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

        nav.build(cfg, body_radius(los[0].body));

        std::string step_line;
        while (std::getline(std::cin, step_line)) {
            if (!step_line.empty() && step_line.back() == '\r') step_line.pop_back();
            if (step_line.empty()) continue;

            std::istringstream hdr(step_line);
            i64 t = 0, left = 0; int nt = 0;
            hdr >> t >> left >> nt;
            std::vector<i64> scores(size_t(nt), 0);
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

            i64 cart_x = 0, cart_y = 0, cart_body = 3700, cart_rad = 15500, cart_prog = 0, cart_best = 0, cart_fin = -1, cart_slow = 0;
            i64 site_hp[3] = {25000, 25000, 25000};
            i64 site_ready[3] = {0, 0, 0};
            int site_owner[3] = {-1, -1, -1};
            std::vector<std::array<int, 4>> repairs;

            for (size_t i = 0; i < n_ext; ++i) {
                std::string line = next_line();
                if (line.rfind("CART ", 0) == 0) {
                    std::istringstream cs(line.substr(5));
                    cs >> cart_x >> cart_y >> cart_body >> cart_rad >> cart_prog >> cart_best >> cart_fin >> cart_slow;
                } else if (line.rfind("SITE ", 0) == 0) {
                    std::istringstream ss(line.substr(5));
                    int id = 0, kind = 0, ow = -1; i64 hp = 0, rdy = 0;
                    if (ss >> id >> kind >> hp >> rdy >> ow && id >= 0 && id < 3) {
                        site_hp[id] = hp; site_ready[id] = rdy; site_owner[id] = ow;
                    }
                } else if (line.rfind("REPAIR ", 0) == 0) {
                    std::istringstream rs(line.substr(7));
                    int a = -1, p = -1, el = 0, tot = 100;
                    if (rs >> a >> p >> el >> tot) repairs.push_back({a, p, el, tot});
                } else if (line.rfind("NOTICE ", 0) == 0) {
                    std::istringstream ns(line.substr(7));
                    i64 nt_t = 0, ph = 0, nx = 0, ny = 0, nr = 0; int nw = -1;
                    if (ns >> nt_t >> ph >> nx >> ny >> nr >> nw) {
                        if (ph == 1) {
                            active_mortars.push_back({nx, ny, nr > 0 ? nr : mortar_radius, nt_t + mortar_flight, nw});
                        } else if (ph == 2) {
                            active_mortars.erase(
                                std::remove_if(active_mortars.begin(), active_mortars.end(),
                                               [&](const ActiveMortar& m) {
                                                   return dist2_pt(m.x, m.y, nx, ny) <= 1000LL * 1000LL && iabs(m.impact_t - nt_t) <= 5;
                                               }),
                                active_mortars.end());
                        }
                    }
                }
            }
            active_mortars.erase(
                std::remove_if(active_mortars.begin(), active_mortars.end(),
                               [&](const ActiveMortar& m) { return t > m.impact_t + 2; }),
                active_mortars.end());

            for (int i = 0; i < 6; ++i) {
                if (active_mask[i] == '1' && u[i].alive && u[i].visible) {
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

            if (!u[0].alive) {
                for (int k = 0; k < INPUT_DELAY; ++k) my_q[k] = Action{};
                my_q_head = 0;
            }

            Action act = decide_tick(t, left, u, projs, hp_on, hp_tmr, sp_on, sp_tmr,
                                     cart_x, cart_y, cart_prog, site_hp, site_ready, site_owner, repairs);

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
    if (header == "HEXARENA_TURRET 1") {
        return turret::run(decide_turret);
    }
    std::string magic, mode;
    int proto = 0, rev = 0;
    {
        std::istringstream iss(header);
        if (!(iss >> magic >> proto >> mode >> rev)) return 0;
    }
    (void)proto; (void)rev; (void)mode;

    PayloadBot bot;
    return bot.run();
}
