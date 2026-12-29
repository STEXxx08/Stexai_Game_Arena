// submission/team_Nova.cpp —— HexArena 3v3 Nova[6,2,5] 席0专用程序 (p6, v4 - 借大肉挡死宣+全图控SP+反大刀/反单狙BP)
#include "hexarena.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <queue>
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

inline bool point_in_water(const Config& cfg, i64 x, i64 y, i64 rad) {
    for (const Rect& wt : cfg.waters) {
        if (in_rect_pad(x, y, wt, rad - 1)) return true;
    }
    return false;
}

inline bool point_legal_local(const Config& cfg, i64 x, i64 y, i64 rad, bool allow_water) {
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
    for (int it = 0; it < 3; ++it) {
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

// 与 hexarena.hpp::phase_terrain 逐位一致的地形步进与贴墙滑动
inline void move_terrain_exact(const Config& cfg, i64& ux, i64& uy, i64 tx, i64 ty, i64 rad, bool dash) {
    const i64 fx = ux, fy = uy;
    if (fx == tx && fy == ty) return;
    auto legal = [&](i64 x, i64 y) { return point_legal_local(cfg, x, y, rad, dash); };
    if (!legal(fx, fy)) {
        if (legal(tx, ty)) { ux = tx; uy = ty; }
        return;
    }
    auto pass = [&](i64 x, i64 y) {
        return legal(x, y) && !NavGrid::segment_hits_obstacle(cfg, fx, fy, x, y, rad - 1, !dash);
    };
    if (pass(tx, ty)) { ux = tx; uy = ty; return; }
    auto clip = [&](i64 dx_t, i64 dy_t, i64& ox, i64& oy) {
        i64 a = 0, b = 1024;
        while (a < b) {
            const i64 mid = (a + b + 1) >> 1;
            const i64 cx = fx + tdiv((dx_t - fx) * mid, 1024);
            const i64 cy = fy + tdiv((dy_t - fy) * mid, 1024);
            if (pass(cx, cy)) a = mid;
            else b = mid - 1;
        }
        ox = fx + tdiv((dx_t - fx) * a, 1024);
        oy = fy + tdiv((dy_t - fy) * a, 1024);
    };
    i64 sx, sy, sxx, sxy, syx, syy;
    clip(tx, ty, sx, sy);
    clip(tx, fy, sxx, sxy);
    clip(fx, ty, syx, syy);
    auto val = [&](i64 x, i64 y) { return (x - fx) * (tx - fx) + (y - fy) * (ty - fy); };
    const i64 v = val(sx, sy), vx = val(sxx, sxy), vy = val(syx, syy);
    if (vx > v && vx > vy) { ux = sxx; uy = sxy; }
    else if (vy > v && vy > vx) { ux = syx; uy = syy; }
    else { ux = sx; uy = sy; }
}

// 与 hexarena.hpp::phase_finish_dash_on_land 逐位一致的落水收尾
inline void finish_dash_on_land_exact(const Config& cfg, i64& ux, i64& uy, i64 rad,
                                      i64 prev_x, i64 prev_y, bool dash_in_water,
                                      i64 entry_x, i64 entry_y, i64 dash_dx, i64 dash_dy) {
    const i64 wx = ux, wy = uy;
    auto legal = [&](i64 x, i64 y) { return point_legal_local(cfg, x, y, rad, false); };
    bool have = false, tied = false;
    i64 bx = wx, by = wy;
    std::array<i64, 3> key{};
    auto cand = [&](i64 qx, i64 qy) {
        if (!legal(qx, qy)) return;
        const std::array<i64, 3> k{
            dist2_ll(wx, wy, qx, qy),
            dist2_ll(prev_x, prev_y, qx, qy),
            (qx - wx) * dash_dx + (qy - wy) * dash_dy
        };
        if (!have || k < key) { have = true; tied = false; bx = qx; by = qy; key = k; }
        else if (k == key && (bx != qx || by != qy)) tied = true;
    };
    for (const Rect& w : cfg.waters) {
        if (in_rect_pad(wx, wy, w, rad - 1)) {
            cand(w.x0 - rad, wy);
            cand(w.x1 + rad, wy);
            cand(wx, w.y0 - rad);
            cand(wx, w.y1 + rad);
        }
    }
    if (dash_in_water && legal(entry_x, entry_y) &&
        (!have || tied || dist2_ll(wx, wy, entry_x, entry_y) <= 16 * key[0])) {
        bx = entry_x; by = entry_y;
    } else if (!have || tied) {
        if (!legal(prev_x, prev_y)) return;
        bx = prev_x; by = prev_y;
    }
    ux = bx; uy = by;
}

struct DashSimResult {
    i64 ex = 0, ey = 0;
    bool landed = false;
    bool touched_water = false;
    bool crossed_water = false;
};

// 精确模拟 v3.4 3 刻 × 2000 冲刺（自动适配任意水体与跨岸逻辑）
inline DashSimResult simulate_dash_v34(const Config& cfg, i64 sx, i64 sy, i64 rad, i64 dir) {
    DashSimResult res;
    i64 ux = sx, uy = sy;
    const i64 ddx = tdiv(P2_DASH_SPEED * cos_mdeg(dir), TRIG_SCALE);
    const i64 ddy = tdiv(P2_DASH_SPEED * sin_mdeg(dir), TRIG_SCALE);
    bool in_w = false;
    i64 ent_x = sx, ent_y = sy;
    for (int st = 0; st < P2_DASH_TICKS; ++st) {
        const i64 px = ux, py = uy;
        move_terrain_exact(cfg, ux, uy, ux + ddx, uy + ddy, rad, true);
        if (point_in_water(cfg, ux, uy, rad)) {
            res.touched_water = true;
            if (!in_w && !point_in_water(cfg, px, py, rad)) {
                i64 lo = 0, hi = 1024;
                while (lo < hi) {
                    const i64 mid = (lo + hi + 1) >> 1;
                    const i64 cx = px + tdiv((ux - px) * mid, 1024);
                    const i64 cy = py + tdiv((uy - py) * mid, 1024);
                    if (!point_in_water(cfg, cx, cy, rad)) lo = mid;
                    else hi = mid - 1;
                }
                ent_x = px + tdiv((ux - px) * lo, 1024);
                ent_y = py + tdiv((uy - py) * lo, 1024);
                in_w = true;
            }
        } else {
            in_w = false;
        }
        if (st == P2_DASH_TICKS - 1) {
            if (point_in_water(cfg, ux, uy, rad)) {
                finish_dash_on_land_exact(cfg, ux, uy, rad, px, py, in_w, ent_x, ent_y, ddx, ddy);
            }
        }
    }
    res.ex = ux;
    res.ey = uy;
    res.landed = point_legal_local(cfg, ux, uy, rad, false);
    if (res.landed && res.touched_water && dist_ll(sx, sy, ux, uy) >= 3600) {
        // 确认不是弹回入水岸边（起点到落点线段确实穿过水体）
        if (NavGrid::segment_hits_obstacle(cfg, sx, sy, ux, uy, rad - 1, true) &&
            !NavGrid::segment_hits_wall(cfg, sx, sy, ux, uy, rad - 1)) {
            res.crossed_water = true;
        }
    }
    return res;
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

inline bool laser_crosses_seg(i64 sx, i64 sy, i64 srad, i64 d, i64 x0, i64 y0, i64 x1, i64 y1, i64 prad) {
    const i64 ux = cos_mdeg(d), uy = sin_mdeg(d);
    const i64 ox = sx + tdiv(srad * ux, TRIG_SCALE);
    const i64 oy = sy + tdiv(srad * uy, TRIG_SCALE);
    auto along = [&](i64 x, i64 y) { return tdiv((x - ox) * ux + (y - oy) * uy, TRIG_SCALE); };
    auto side = [&](i64 x, i64 y) { return tdiv((ox - x) * uy + (y - oy) * ux, TRIG_SCALE); };
    const i64 a0 = along(x0, y0), s0 = side(x0, y0);
    const i64 a1 = along(x1, y1), s1 = side(x1, y1);
    const i64 pad = prad - 100;
    if (NavGrid::segment_hits_rect(a0, s0, a1, s1, 4000, -4000 - pad, 140000 + pad, 4000 + pad) ||
        NavGrid::segment_hits_rect(a0, s0, a1, s1, -pad, -pad, 4000, pad)) return true;
    return Game::seg_circle_hit(a0, s0, a1, s1, 4000, pad, 4000) ||
           Game::seg_circle_hit(a0, s0, a1, s1, 4000, -pad, 4000);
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

// ------------------------------------------------------------------ 精细自机导航网格 + 预计算距离场

struct FineNav {
    static constexpr int NX = 81;
    static constexpr int NY = 71;
    static constexpr i64 CELL = 2500;
    static constexpr i64 OX = -100000;
    static constexpr i64 OY = -87500;
    static constexpr i64 INF_DIST = 1000000000LL;

    bool blocked[NY][NX]{};
    i64 dist_hp[NY][NX]{};
    i64 dist_sp[NY][NX]{};
    i64 dist_zone[NY][NX]{};
    i64 build_rad = 600;

    static int to_ix(i64 x) { return (int)iclamp((x - OX + CELL / 2) / CELL, 0LL, (i64)(NX - 1)); }
    static int to_iy(i64 y) { return (int)iclamp((y - OY + CELL / 2) / CELL, 0LL, (i64)(NY - 1)); }
    static i64 cell_x(int ix) { return OX + ix * CELL; }
    static i64 cell_y(int iy) { return OY + iy * CELL; }

    void run_dijkstra(const std::vector<std::pair<int, int>>& seeds, i64 out[NY][NX]) const {
        for (int y = 0; y < NY; ++y)
            for (int x = 0; x < NX; ++x) out[y][x] = INF_DIST;
        using Node = std::pair<i64, int>;
        std::priority_queue<Node, std::vector<Node>, std::greater<Node>> pq;
        for (const auto& s : seeds) {
            if (s.first >= 0 && s.first < NX && s.second >= 0 && s.second < NY && !blocked[s.second][s.first]) {
                out[s.second][s.first] = 0;
                pq.push({0, s.second * NX + s.first});
            }
        }
        static const int DX[8] = {1, -1, 0, 0, 1, 1, -1, -1};
        static const int DY[8] = {0, 0, 1, -1, 1, -1, 1, -1};
        static const i64 COST[8] = {2500, 2500, 2500, 2500, 3536, 3536, 3536, 3536};
        while (!pq.empty()) {
            const auto [d, id] = pq.top();
            pq.pop();
            const int cy = id / NX, cx = id % NX;
            if (d > out[cy][cx]) continue;
            for (int k = 0; k < 8; ++k) {
                const int nx = cx + DX[k], ny = cy + DY[k];
                if (nx < 0 || nx >= NX || ny < 0 || ny >= NY) continue;
                if (blocked[ny][nx]) continue;
                if (k >= 4 && (blocked[cy][nx] || blocked[ny][cx])) continue;
                const i64 nd = d + COST[k];
                if (nd < out[ny][nx]) {
                    out[ny][nx] = nd;
                    pq.push({nd, ny * NX + nx});
                }
            }
        }
    }

    std::vector<std::pair<int, int>> seeds_near_point(i64 tx, i64 ty) const {
        const int ix = to_ix(tx), iy = to_iy(ty);
        if (!blocked[iy][ix]) return {{ix, iy}};
        int best_d = 999999, bx = ix, by = iy;
        for (int dy = -3; dy <= 3; ++dy) {
            for (int dx = -3; dx <= 3; ++dx) {
                const int nx = ix + dx, ny = iy + dy;
                if (nx >= 0 && nx < NX && ny >= 0 && ny < NY && !blocked[ny][nx]) {
                    const int dd = dx * dx + dy * dy;
                    if (dd < best_d) { best_d = dd; bx = nx; by = ny; }
                }
            }
        }
        return {{bx, by}};
    }

    void build(const Config& cfg, i64 rad) {
        build_rad = rad;
        const i64 pad = rad + 120;
        for (int iy = 0; iy < NY; ++iy) {
            for (int ix = 0; ix < NX; ++ix) {
                const i64 cx = cell_x(ix), cy = cell_y(iy);
                blocked[iy][ix] = !point_legal_local(cfg, cx, cy, pad, false);
            }
        }
        run_dijkstra(seeds_near_point(cfg.hp_item_x, cfg.hp_item_y), dist_hp);
        run_dijkstra(seeds_near_point(cfg.sp_item_x, cfg.sp_item_y), dist_sp);
        std::vector<std::pair<int, int>> zseeds;
        for (int iy = 0; iy < NY; ++iy) {
            for (int ix = 0; ix < NX; ++ix) {
                if (!blocked[iy][ix] && point_in_zone(cfg, cell_x(ix), cell_y(iy), rad - 600)) {
                    zseeds.push_back({ix, iy});
                }
            }
        }
        if (zseeds.empty()) zseeds = seeds_near_point(cfg.zone_x, cfg.zone_y);
        run_dijkstra(zseeds, dist_zone);
    }

    i64 query_field(const i64 field[NY][NX], i64 x, i64 y) const {
        const int ix = to_ix(x), iy = to_iy(y);
        if (field[iy][ix] < INF_DIST) return field[iy][ix];
        i64 best = INF_DIST;
        for (int dy = -2; dy <= 2; ++dy) {
            for (int dx = -2; dx <= 2; ++dx) {
                const int nx = ix + dx, ny = iy + dy;
                if (nx >= 0 && nx < NX && ny >= 0 && ny < NY && field[ny][nx] < INF_DIST) {
                    const i64 cand = field[ny][nx] + dist_ll(x, y, cell_x(nx), cell_y(ny));
                    if (cand < best) best = cand;
                }
            }
        }
        return best;
    }

    i64 query_dist_item(bool is_sp, i64 x, i64 y) const {
        return query_field(is_sp ? dist_sp : dist_hp, x, y);
    }

    i64 query_dist_zone(i64 x, i64 y) const {
        return query_field(dist_zone, x, y);
    }

    i64 next_dir_by_field(const Config& cfg, const i64 field[NY][NX], i64 sx, i64 sy, i64 tx, i64 ty, i64 rad) const {
        if (!NavGrid::segment_hits_obstacle(cfg, sx, sy, tx, ty, rad, true)) {
            return atan2_mdeg(ty - sy, tx - sx);
        }
        const int six = to_ix(sx), siy = to_iy(sy);
        i64 best_score = INF_DIST;
        i64 best_wx = tx, best_wy = ty;
        bool found = false;
        for (int dy = -3; dy <= 3; ++dy) {
            for (int dx = -3; dx <= 3; ++dx) {
                if (dx == 0 && dy == 0) continue;
                const int nx = six + dx, ny = siy + dy;
                if (nx < 0 || nx >= NX || ny < 0 || ny >= NY) continue;
                if (blocked[ny][nx] || field[ny][nx] >= INF_DIST) continue;
                const i64 wx = cell_x(nx), wy = cell_y(ny);
                if (NavGrid::segment_hits_obstacle(cfg, sx, sy, wx, wy, rad, true)) continue;
                const i64 sc = field[ny][nx] + dist_ll(sx, sy, wx, wy);
                if (sc < best_score) {
                    best_score = sc;
                    best_wx = wx;
                    best_wy = wy;
                    found = true;
                }
            }
        }
        if (found) return atan2_mdeg(best_wy - sy, best_wx - sx);
        return atan2_mdeg(ty - sy, tx - sx);
    }

    i64 find_next_dir(const Config& cfg, i64 sx, i64 sy, i64 tx, i64 ty, i64 rad) const {
        if (!NavGrid::segment_hits_obstacle(cfg, sx, sy, tx, ty, rad, true)) {
            return atan2_mdeg(ty - sy, tx - sx);
        }
        const int six = to_ix(sx), siy = to_iy(sy);
        const auto tseeds = seeds_near_point(tx, ty);
        const int tix = tseeds[0].first, tiy = tseeds[0].second;
        if (six == tix && siy == tiy) return atan2_mdeg(ty - sy, tx - sx);

        static int bfs_d[NY][NX];
        for (int y = 0; y < NY; ++y)
            for (int x = 0; x < NX; ++x) bfs_d[y][x] = -1;
        static std::array<int, NX * NY> q;
        int head = 0, tail = 0;
        bfs_d[tiy][tix] = 0;
        q[tail++] = tiy * NX + tix;
        static const int DX[8] = {1, -1, 0, 0, 1, 1, -1, -1};
        static const int DY[8] = {0, 0, 1, -1, 1, -1, 1, -1};
        while (head < tail) {
            const int cur = q[head++];
            const int cx = cur % NX, cy = cur / NX;
            if (cx == six && cy == siy) break;
            for (int k = 0; k < 8; ++k) {
                const int nx = cx + DX[k], ny = cy + DY[k];
                if (nx < 0 || nx >= NX || ny < 0 || ny >= NY) continue;
                if (bfs_d[ny][nx] >= 0) continue;
                if (blocked[ny][nx] && !(nx == six && ny == siy)) continue;
                if (k >= 4 && (blocked[cy][nx] || blocked[ny][cx])) continue;
                bfs_d[ny][nx] = bfs_d[cy][cx] + 1;
                q[tail++] = ny * NX + nx;
            }
        }
        int best_v = 999999;
        i64 best_wx = tx, best_wy = ty;
        bool found = false;
        for (int dy = -2; dy <= 2; ++dy) {
            for (int dx = -2; dx <= 2; ++dx) {
                if (dx == 0 && dy == 0) continue;
                const int nx = six + dx, ny = siy + dy;
                if (nx < 0 || nx >= NX || ny < 0 || ny >= NY) continue;
                if (bfs_d[ny][nx] < 0) continue;
                const i64 wx = cell_x(nx), wy = cell_y(ny);
                if (NavGrid::segment_hits_obstacle(cfg, sx, sy, wx, wy, rad, true)) continue;
                const int score = bfs_d[ny][nx] * 10 + (int)(dist_ll(sx, sy, wx, wy) / 400);
                if (score < best_v) {
                    best_v = score;
                    best_wx = wx;
                    best_wy = wy;
                    found = true;
                }
            }
        }
        if (found) return atan2_mdeg(best_wy - sy, best_wx - sx);
        for (int k = 0; k < 8; ++k) {
            const int nx = six + DX[k], ny = siy + DY[k];
            if (nx >= 0 && nx < NX && ny >= 0 && ny < NY && bfs_d[ny][nx] >= 0 && bfs_d[ny][nx] < best_v) {
                best_v = bfs_d[ny][nx];
                best_wx = cell_x(nx);
                best_wy = cell_y(ny);
                found = true;
            }
        }
        if (found) return atan2_mdeg(best_wy - sy, best_wx - sx);
        return atan2_mdeg(ty - sy, tx - sx);
    }
};

// ------------------------------------------------------------------ 通用动态跨水跳板规划（适配任意地图）

struct WaterLeapPlan {
    bool found = false;
    bool ready_to_dash = false;
    i64 launch_x = 0, launch_y = 0;
    i64 dash_dir = 0;
    i64 land_x = 0, land_y = 0;
    i64 dist_saved = 0;
};

WaterLeapPlan plan_water_leap(const Config& cfg,
                              const FineNav& fnav,
                              const i64 field[FineNav::NY][FineNav::NX],
                              i64 sx, i64 sy, i64 rad,
                              i64 min_save = 9500) {
    WaterLeapPlan best;
    const i64 cur_d = fnav.query_field(field, sx, sy);
    if (cur_d >= FineNav::INF_DIST || cur_d < 9000) return best;

    // 1) 检查是否已经可以直接从当前位置跨水冲刺
    for (int k = 0; k < 24; ++k) {
        const i64 d = k * 15000;
        const DashSimResult ds = simulate_dash_v34(cfg, sx, sy, rad, d);
        if (!ds.crossed_water) continue;
        const i64 new_d = fnav.query_field(field, ds.ex, ds.ey);
        if (new_d >= FineNav::INF_DIST) continue;
        const i64 saved = cur_d - new_d;
        if (saved > best.dist_saved && saved >= min_save) {
            best.found = true;
            best.ready_to_dash = true;
            best.launch_x = sx;
            best.launch_y = sy;
            best.dash_dir = d;
            best.land_x = ds.ex;
            best.land_y = ds.ey;
            best.dist_saved = saved;
        }
    }
    if (best.ready_to_dash) return best;

    // 2) 检查附近水体边缘是否有高收益跨水跳板点（走过去贴岸一步跨水）
    const i64 shore_pad = rad + 160;
    auto test_launch = [&](i64 lx, i64 ly, i64 d) {
        if (!point_legal_local(cfg, lx, ly, rad, false)) return;
        const i64 walk_to_launch = dist_ll(sx, sy, lx, ly);
        if (walk_to_launch > 28000) return;
        if (NavGrid::segment_hits_obstacle(cfg, sx, sy, lx, ly, rad, true)) return;
        const DashSimResult ds = simulate_dash_v34(cfg, lx, ly, rad, d);
        if (!ds.crossed_water) return;
        const i64 after_d = fnav.query_field(field, ds.ex, ds.ey);
        if (after_d >= FineNav::INF_DIST) return;
        const i64 total_via_leap = walk_to_launch + 3200 + after_d;
        const i64 saved = cur_d - total_via_leap;
        if (saved > best.dist_saved && saved >= min_save) {
            best.found = true;
            best.ready_to_dash = false;
            best.launch_x = lx;
            best.launch_y = ly;
            best.dash_dir = d;
            best.land_x = ds.ex;
            best.land_y = ds.ey;
            best.dist_saved = saved;
        }
    };

    for (const Rect& wt : cfg.waters) {
        const i64 w_x = wt.x1 - wt.x0;
        const i64 w_y = wt.y1 - wt.y0;
        if (w_x <= 5400) {
            // 可东西跨越的竖河
            const i64 cy = iclamp(sy, wt.y0 + 1200, wt.y1 - 1200);
            test_launch(wt.x0 - shore_pad, cy, 0);
            test_launch(wt.x1 + shore_pad, cy, 180000);
            const i64 midy = (wt.y0 + wt.y1) / 2;
            test_launch(wt.x0 - shore_pad, midy, 0);
            test_launch(wt.x1 + shore_pad, midy, 180000);
        }
        if (w_y <= 5400) {
            // 可南北跨越的横河
            const i64 cx = iclamp(sx, wt.x0 + 1200, wt.x1 - 1200);
            test_launch(cx, wt.y0 - shore_pad, 90000);
            test_launch(cx, wt.y1 + shore_pad, 270000);
            const i64 midx = (wt.x0 + wt.x1) / 2;
            test_launch(midx, wt.y0 - shore_pad, 90000);
            test_launch(midx, wt.y1 + shore_pad, 270000);
        }
    }
    return best;
}

// ------------------------------------------------------------------ BP & 初始配装

Loadout default_loadout_for_seat(int seat, bool open_zone = false) {
    if (seat == 0) {
        if (open_zone) {
            // Nova 席 0 (开阔占区 riverside)：小能量+法杖+隐匿+护盾+死宣（首局即废敌方死宣/鬼魅/狙击锁定，强踩圈！）
            return {BODY_SMALL, WEP_ENERGY, WEP_STAFF, MOVE_STEALTH, DEF_SHIELD, ULT_DEATH, true};
        }
        // Nova 席 0 (掩体占区 crosshair)：小能量+法杖+冲刺跨水+护盾+死宣
        return {BODY_SMALL, WEP_ENERGY, WEP_STAFF, MOVE_DASH, DEF_SHIELD, ULT_DEATH, true};
    } else if (seat == 1) {
        return {BODY_SMALL, WEP_ENERGY, WEP_STAFF, MOVE_DASH, DEF_SHIELD, ULT_DEATH, true};
    } else {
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
                             i64 prev_opp_score,
                             bool open_zone = false) {
    int opp_blade = 0, opp_sniper = 0, opp_death = 0, opp_phantom = 0;
    for (int i = 0; i < 3; ++i) {
        const Loadout& o = opp_los[i];
        if (o.main_w == WEP_BLADE) ++opp_blade;
        if (o.main_w == WEP_SNIPER) ++opp_sniper;
        if (o.ult_s == ULT_DEATH) ++opp_death;
        if (o.ult_s == ULT_PHANTOM) ++opp_phantom;
    }

    const bool lost_prev = (round_idx >= 1 && prev_my_score >= 0 && prev_opp_score >= 0 && prev_my_score <= prev_opp_score);

    // Nova 队内 BP 约定：p2(席1)永不申请；若p5(席2)已默认偏转(v8+)则零冲突由席0统筹，若p5仍为护盾(旧v5)则在opp_sniper>=2负局礼让！
    if (opp_sniper >= 2 && lost_prev && my_team_los[2].def_s != DEF_DEFLECT) {
        return {-1, {}};
    }

    // 面对双刀突进（strong_melee / mid_extreme_top）或 单刀+单狙且0死宣（strong_sniper）：
    // 切冲刺+偏转力场正面反弹 35 伤主狙 + 格挡 80% 强力击并免眩晕减速！
    if (opp_blade >= 2 || (opp_blade >= 1 && opp_sniper >= 1 && opp_death == 0)) {
        Loadout t0{BODY_SMALL, WEP_ENERGY, WEP_STAFF, MOVE_DASH, DEF_DEFLECT, ULT_DEATH, true};
        if (my_team_los[0] != t0) return {0, t0};
        if (lost_prev && opp_phantom >= 1) {
            Loadout t0_st{BODY_SMALL, WEP_ENERGY, WEP_STAFF, MOVE_STEALTH, DEF_DEFLECT, ULT_DEATH, true};
            if (my_team_los[0] != t0_st) return {0, t0_st};
        }
        return {-1, {}};
    }

    // 面对双死宣或死宣+鬼魅（如磐锋/河隼）：首局直接确保隐匿+护盾（首局零冲突！）
    if (opp_death >= 2 || (opp_death >= 1 && opp_phantom >= 1)) {
        Loadout t0{BODY_SMALL, WEP_ENERGY, WEP_STAFF, MOVE_STEALTH, DEF_SHIELD, ULT_DEATH, true};
        if (my_team_los[0] != t0) return {0, t0};
        return {-1, {}};
    }

    // 上局落败且对面双狙或单死宣：开阔图已有隐匿时切隐匿+偏转；掩体图切隐匿+护盾！
    if (lost_prev && (opp_sniper >= 2 || opp_death >= 1)) {
        if (open_zone && opp_sniper >= 2 && opp_death <= 1) {
            Loadout t0{BODY_SMALL, WEP_ENERGY, WEP_STAFF, MOVE_STEALTH, DEF_DEFLECT, ULT_DEATH, true};
            if (my_team_los[0] != t0) return {0, t0};
        } else {
            Loadout t0{BODY_SMALL, WEP_ENERGY, WEP_STAFF, MOVE_STEALTH, DEF_SHIELD, ULT_DEATH, true};
            if (my_team_los[0] != t0) return {0, t0};
        }
    }

    return {-1, {}};
}

// ------------------------------------------------------------------ 3 刻精确自机前向推演 (v3.4 逐位对齐)

struct SelfPred {
    i64 x = 0, y = 0, dir = 90000;
    i64 hp = 0, max_hp = 0, shield = 0, sp = 0;
    i64 radius = 1000, base_speed = 500;
    i64 stun_t = 0, windup_t = 0;
    int windup_kind = 0;
    i64 windup_arg0 = 0;
    bool windup_empowered = false;
    i64 recovery_t = 0, dash_t = 0, dash_dx = 0, dash_dy = 0;
    bool dash_in_water = false;
    i64 dash_entry_x = 0, dash_entry_y = 0;
    i64 laser_t = 0, laser_dir = 0;
    i64 deflect_delay_t = 0, deflect_t = 0, deflect_dir = 0;
    i64 invuln_t = 0, unstop_t = 0, stealth_t = 0, bless_t = 0;
    i64 cd_main = 0, cd_sub = 0, cd_gcd = 0, cd_skill = 0, cd_move = 0, cd_def = 0;
    i64 slow_t = 0, slow_pct = 20, blade_slow_t = 0;
    i64 spawn_haste_t = 0, haste_t = 0, phantom_t = 0, trap_haste_t = 0;
    bool laser_haste = false;
    i64 overload_t = 0, empower_blade_t = 0, double_ready_t = 0, double_fire_cd = 0;
    i64 double_charge_k = 0, double_aim_dir = 0;
    bool double_armed = false;
    bool alive = true;

    i64 haste_pct() const {
        return (spawn_haste_t > 0 ? 50 : 0) + (haste_t > 0 ? 50 : 0) +
               (phantom_t > 0 ? 50 : 0) + (empower_blade_t > 0 ? 25 : 0) +
               (trap_haste_t > 0 ? 30 : 0) + (laser_haste ? 20 : 0);
    }
    i64 status_speed_pct() const {
        const i64 slow = (slow_t > 0 ? slow_pct : 0) + (blade_slow_t > 0 ? 30 : 0);
        return iclamp(100 + haste_pct() - slow, 20LL, 240LL);
    }
    i64 effective_speed(bool blade_windup = false) const {
        const i64 pct = status_speed_pct();
        const i64 div = (deflect_t > 0 ? 2 : 1) * (blade_windup ? 2 : 1);
        return imax(100LL, tdiv(base_speed * pct, 100 * div));
    }
};

struct HiddenSelfTrack {
    i64 deflect_delay_t = 0;
    i64 dash_dx = 0, dash_dy = 0;
    bool dash_in_water = false;
    i64 dash_entry_x = 0, dash_entry_y = 0;
    i64 double_charge_k = 0, double_aim_dir = 0;
    bool double_armed = false;
    bool windup_empowered = false;
    i64 slow_pct = 20;
    i64 trap_haste_t = 0;
    i64 laser_haste_until = -1;
};

SelfPred simulate_self_3ticks(const Config& cfg,
                              const Loadout& lo,
                              const Obs& obs,
                              const Action pending[3],
                              const HiddenSelfTrack& tr) {
    const UnitObs& u0 = obs.units[0];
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
    s.windup_t = (u0.windup_kind == WINDUP_DOUBLE_SNIPER) ? 0 : u0.windup_t;
    s.windup_kind = (u0.windup_kind == WINDUP_DOUBLE_SNIPER) ? 0 : u0.windup_kind;
    s.windup_arg0 = u0.windup_arg0;
    s.windup_empowered = tr.windup_empowered;
    s.recovery_t = u0.recovery_t;
    s.dash_t = u0.dash_t;
    s.dash_dx = tr.dash_dx;
    s.dash_dy = tr.dash_dy;
    s.dash_in_water = tr.dash_in_water;
    s.dash_entry_x = tr.dash_entry_x;
    s.dash_entry_y = tr.dash_entry_y;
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
    s.trap_haste_t = tr.trap_haste_t;
    s.laser_haste = (obs.t <= tr.laser_haste_until);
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
        if (s.blade_slow_t > 0) --s.blade_slow_t;
        if (s.spawn_haste_t > 0) --s.spawn_haste_t;
        if (s.haste_t > 0) --s.haste_t;
        if (s.trap_haste_t > 0) --s.trap_haste_t;
        if (s.stealth_t > 0) --s.stealth_t;
        if (s.invuln_t > 0) --s.invuln_t;
        if (s.unstop_t > 0) --s.unstop_t;
        if (s.bless_t > 0) --s.bless_t;
        if (s.overload_t > 0) --s.overload_t;
        if (s.double_ready_t > 0 && --s.double_ready_t == 0) {
            s.cd_skill = imax(0LL, s.cd_skill - P3_DOUBLE_ABORT_REFUND);
        }
        if (s.empower_blade_t > 0) --s.empower_blade_t;
        if (s.phantom_t > 0) --s.phantom_t;
        s.laser_haste = (obs.t + step_i <= tr.laser_haste_until);

        const bool in_stun = s.stun_t > 0;
        const bool in_rec = s.recovery_t > 0;
        if (s.stun_t > 0) --s.stun_t;
        if (s.recovery_t > 0) --s.recovery_t;

        bool expand_deflect = false;
        if (s.deflect_delay_t > 0) {
            expand_deflect = (--s.deflect_delay_t == 0);
        } else if (s.deflect_t > 0) {
            --s.deflect_t;
            s.deflect_dir = s.dir;
        }

        if (act.kind == ACT_CANCEL_LASER) {
            if (act.arg0 == 0 && act.arg1 == 0 && act.arg2 == 0 && !in_stun && s.windup_t > 0 && s.windup_kind == 6) {
                s.windup_t = 0;
                s.windup_kind = 0;
                s.sp = imin(cfg.sp_max, s.sp + 60 * UNIT);
                if (expand_deflect) { s.deflect_t = P3_DEFLECT_ACTIVE_TICKS; s.deflect_dir = s.dir; }
                s.sp = imin(cfg.sp_max, s.sp + cfg.sp_regen_per_tick);
                continue;
            }
        }

        if (s.laser_t > 0) {
            --s.laser_t;
            if (act.kind == ACT_ULT) {
                const i64 diff = angle_diff_mdeg(s.laser_dir, norm_mdeg(act.arg0));
                s.laser_dir = norm_mdeg(s.laser_dir + iclamp(diff, -LASER_STEER_MDEG, LASER_STEER_MDEG));
                s.dir = s.laser_dir;
            }
        }

        if (s.dash_t > 0) {
            const i64 px = s.x, py = s.y;
            move_terrain_exact(cfg, s.x, s.y, s.x + s.dash_dx, s.y + s.dash_dy, s.radius, true);
            --s.dash_t;
            if (point_in_water(cfg, s.x, s.y, s.radius)) {
                if (!s.dash_in_water && !point_in_water(cfg, px, py, s.radius)) {
                    s.dash_entry_x = px;
                    s.dash_entry_y = py;
                    s.dash_in_water = true;
                }
            } else {
                s.dash_in_water = false;
            }
            if (s.dash_t == 0) {
                s.slow_t = 0; s.slow_pct = 0; s.blade_slow_t = 0;
                if (point_in_water(cfg, s.x, s.y, s.radius)) {
                    finish_dash_on_land_exact(cfg, s.x, s.y, s.radius, px, py, s.dash_in_water,
                                              s.dash_entry_x, s.dash_entry_y, s.dash_dx, s.dash_dy);
                }
                s.dash_in_water = false;
            }
            if (expand_deflect) { s.deflect_t = P3_DEFLECT_ACTIVE_TICKS; s.deflect_dir = s.dir; }
            s.sp = imin(cfg.sp_max, s.sp + cfg.sp_regen_per_tick);
            continue;
        }

        bool finished_step = false;
        if (s.windup_t > 0) {
            if (s.windup_kind == 3 || s.windup_kind == 4) {
                const i64 expect = (s.windup_kind == 3) ? ACT_PRIMARY : ACT_SECONDARY;
                if (act.kind == expect) {
                    const i64 diff = angle_diff_mdeg(s.windup_arg0, norm_mdeg(act.arg0));
                    s.windup_arg0 = norm_mdeg(s.windup_arg0 + iclamp(diff, -10000, 10000));
                    s.dir = s.windup_arg0;
                    --s.windup_t;
                    const i64 c = 16 - s.windup_t;
                    if (s.windup_t == 0 || (c >= 8 && act.arg1 == 1)) {
                        const i64 k = iclamp(c - 8, 0LL, 8LL);
                        const i64 refund = tdiv((s.windup_kind == 3 ? 10LL : 20LL) * (16 - imax(8LL, c)), 8LL);
                        if (s.windup_kind == 3) s.cd_main = imax(0LL, s.cd_main - refund);
                        else s.cd_sub = imax(0LL, s.cd_sub - refund);
                        if (s.windup_kind == 3 && s.windup_empowered) {
                            s.double_fire_cd = 6;
                            s.double_charge_k = k;
                            s.double_armed = false;
                            s.double_aim_dir = s.dir;
                        }
                        s.windup_t = 0; s.windup_kind = 0; s.windup_empowered = false;
                        s.recovery_t = 4;
                    }
                    finished_step = true;
                } else if (act.kind == ACT_NONE) {
                    --s.windup_t;
                    if (s.windup_t == 0) {
                        if (s.windup_kind == 3 && s.windup_empowered) {
                            s.double_fire_cd = 6; s.double_charge_k = 8;
                            s.double_armed = false; s.double_aim_dir = s.dir;
                        }
                        s.windup_kind = 0; s.windup_empowered = false;
                        s.recovery_t = 4;
                    }
                    finished_step = true;
                } else {
                    const bool is_main = (s.windup_kind == 3);
                    const i64 refund = tdiv((is_main ? 10LL : 20LL) * (16 - imax(8LL, 17 - s.windup_t)), 8LL);
                    if (is_main) s.cd_main = imax(0LL, s.cd_main - refund);
                    else s.cd_sub = imax(0LL, s.cd_sub - refund);
                    if (is_main && s.windup_empowered) s.cd_skill = imax(0LL, s.cd_skill - P3_DOUBLE_ABORT_REFUND);
                    s.windup_t = 0; s.windup_kind = 0; s.windup_empowered = false;
                    s.recovery_t = SNIPER_CANCEL_RECOVERY;
                    finished_step = true;
                }
            } else {
                if (s.windup_kind == 1 || s.windup_kind == 2) {
                    const i64 expect = (s.windup_kind == 1) ? ACT_PRIMARY : ACT_SECONDARY;
                    if (act.kind == expect) {
                        const i64 diff = angle_diff_mdeg(s.windup_arg0, norm_mdeg(act.arg0));
                        s.windup_arg0 = norm_mdeg(s.windup_arg0 + iclamp(diff, -30000, 30000));
                        s.dir = s.windup_arg0;
                        const i64 perm = iclamp(act.arg1, 0LL, 1000LL);
                        if (perm > 0) {
                            const i64 spd = tdiv(s.effective_speed(true) * perm, 1000);
                            move_terrain_exact(cfg, s.x, s.y,
                                               s.x + tdiv(spd * cos_mdeg(s.dir), TRIG_SCALE),
                                               s.y + tdiv(spd * sin_mdeg(s.dir), TRIG_SCALE), s.radius, false);
                        }
                    } else if (act.kind == ACT_MOVE) {
                        const i64 md = norm_mdeg(act.arg0);
                        const i64 perm = (act.arg1 > 0 && act.arg1 < 1000) ? act.arg1 : 1000;
                        const i64 spd = tdiv(s.effective_speed(true) * perm, 1000);
                        move_terrain_exact(cfg, s.x, s.y,
                                           s.x + tdiv(spd * cos_mdeg(md), TRIG_SCALE),
                                           s.y + tdiv(spd * sin_mdeg(md), TRIG_SCALE), s.radius, false);
                    }
                } else if (s.windup_kind == 6 && act.kind == ACT_ULT) {
                    const i64 diff = angle_diff_mdeg(s.windup_arg0, norm_mdeg(act.arg0));
                    s.windup_arg0 = norm_mdeg(s.windup_arg0 + iclamp(diff, -LASER_STEER_MDEG, LASER_STEER_MDEG));
                    s.dir = s.windup_arg0;
                }
                if (--s.windup_t == 0) {
                    const int wk = s.windup_kind;
                    if (wk == 1 && s.windup_empowered) s.empower_blade_t = 0;
                    s.windup_kind = 0;
                    s.windup_empowered = false;
                    if (wk == 1 || wk == 2 || wk == 5) s.recovery_t = 4;
                    else if (wk == 6) { s.laser_t = 60; s.laser_dir = s.windup_arg0; }
                    else if (wk == 8) { s.phantom_t = 80; }
                }
                finished_step = true;
            }
        }
        if (finished_step) {
            if (expand_deflect) { s.deflect_t = P3_DEFLECT_ACTIVE_TICKS; s.deflect_dir = s.dir; }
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
                    s.double_aim_dir = norm_mdeg(s.double_aim_dir + iclamp(diff, -10000, 10000));
                    s.dir = s.double_aim_dir;
                    double_consumed = true;
                    if (rem <= 2 && act.arg1 == 1) s.double_fire_cd = 0;
                } else if (!in_rec && act.kind != ACT_NONE) {
                    s.double_fire_cd = 0;
                    s.double_armed = false;
                    s.recovery_t = SNIPER_CANCEL_RECOVERY;
                    double_consumed = true;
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
            if (expand_deflect) { s.deflect_t = P3_DEFLECT_ACTIVE_TICKS; s.deflect_dir = s.dir; }
            s.sp = imin(cfg.sp_max, s.sp + cfg.sp_regen_per_tick);
            continue;
        }

        if (expand_deflect) {
            s.deflect_t = P3_DEFLECT_ACTIVE_TICKS;
            s.deflect_dir = s.dir;
        }

        if (act.kind != ACT_NONE) {
            const i64 dash_haste = (act.kind == ACT_MOVE_SKILL && lo.move_s == MOVE_DASH) ? s.haste_pct() : 0;
            if (act.kind != ACT_MOVE) {
                s.stealth_t = 0;
                s.spawn_haste_t = 0;
            }
            if (act.kind == ACT_MOVE) {
                const i64 d = norm_mdeg(act.arg0);
                s.dir = d;
                const i64 perm = (act.arg1 > 0 && act.arg1 < 1000) ? act.arg1 : 1000;
                const i64 spd = tdiv(s.effective_speed(false) * perm, 1000);
                move_terrain_exact(cfg, s.x, s.y,
                                   s.x + tdiv(spd * cos_mdeg(d), TRIG_SCALE),
                                   s.y + tdiv(spd * sin_mdeg(d), TRIG_SCALE), s.radius, false);
            } else if (act.kind == ACT_PRIMARY || act.kind == ACT_SECONDARY) {
                const bool is_main = (act.kind == ACT_PRIMARY);
                const int w = is_main ? lo.main_w : lo.sub_w;
                if ((is_main ? s.cd_main : s.cd_sub) == 0 && s.cd_gcd == 0) {
                    s.cd_gcd = cfg.weapon_gcd;
                    if (w == WEP_ENERGY) {
                        s.dir = norm_mdeg(act.arg0);
                        const bool over = (is_main && s.overload_t > 0);
                        if (is_main) s.cd_main = over ? ENERGY_BOLT_OVERLOAD_CD : ENERGY_BOLT_PRIMARY_CD;
                        else s.cd_sub = ENERGY_BOLT_PRIMARY_CD * 2;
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
                    } else if (w == WEP_STAFF) {
                        if (is_main) s.cd_main = 50; else s.cd_sub = 100;
                        s.recovery_t = 4;
                    }
                }
            } else if (act.kind == ACT_SKILL && s.cd_skill == 0) {
                if (lo.main_w == WEP_ENERGY) { s.cd_skill = 240; s.overload_t = ENERGY_OVERLOAD_TICKS; }
                else if (lo.main_w == WEP_SNIPER) { s.cd_skill = SNIPER_DOUBLE_SKILL_CD; s.double_ready_t = 80; }
                else if (lo.main_w == WEP_BLADE) { s.cd_skill = 160; s.empower_blade_t = 60; }
                else if (lo.main_w == WEP_STAFF) {
                    s.cd_skill = 200;
                    s.windup_t = 10;
                    s.windup_kind = 5;
                }
            } else if (act.kind == ACT_MOVE_SKILL && s.cd_move == 0) {
                s.slow_t = 0; s.slow_pct = 0; s.blade_slow_t = 0;
                if (lo.move_s == MOVE_DASH) {
                    const i64 d = norm_mdeg(act.arg0);
                    s.dir = d;
                    s.cd_move = 240 - tdiv(120 * imin(100LL, dash_haste), 100);
                    s.dash_t = P2_DASH_TICKS;
                    s.dash_in_water = false;
                    s.dash_dx = tdiv(P2_DASH_SPEED * cos_mdeg(d), TRIG_SCALE);
                    s.dash_dy = tdiv(P2_DASH_SPEED * sin_mdeg(d), TRIG_SCALE);
                    const i64 px = s.x, py = s.y;
                    move_terrain_exact(cfg, s.x, s.y, s.x + s.dash_dx, s.y + s.dash_dy, s.radius, true);
                    --s.dash_t;
                    if (point_in_water(cfg, s.x, s.y, s.radius) && !point_in_water(cfg, px, py, s.radius)) {
                        s.dash_in_water = true; s.dash_entry_x = px; s.dash_entry_y = py;
                    }
                } else if (lo.move_s == MOVE_STEALTH) {
                    s.cd_move = 420;
                    s.stealth_t = 80;
                } else if (lo.move_s == MOVE_HASTE) {
                    s.cd_move = P2_HASTE_CD;
                    s.haste_t = 100;
                }
            } else if (act.kind == ACT_DEF_SKILL && s.cd_def == 0) {
                if (lo.def_s == DEF_DEFLECT) {
                    s.cd_def = 320;
                    s.dir = norm_mdeg(act.arg0);
                    s.deflect_dir = s.dir;
                    s.deflect_delay_t = P2_DEFLECT_DELAY;
                } else if (lo.def_s == DEF_SHIELD) {
                    s.cd_def = 480;
                } else if (lo.def_s == DEF_GROWTH) {
                    s.cd_def = P2_GROWTH_CD;
                }
            } else if (act.kind == ACT_ULT && s.sp >= cfg.sp_max) {
                if (lo.ult_s == ULT_LASER) {
                    s.sp = 0; s.dir = norm_mdeg(act.arg0);
                    s.windup_t = 20; s.windup_kind = 6; s.windup_arg0 = s.dir;
                } else if (lo.ult_s == ULT_DEATH) {
                    s.sp = 0; s.windup_t = 20; s.windup_kind = 7;
                } else if (lo.ult_s == ULT_PHANTOM) {
                    s.sp = 0; s.windup_t = P2_PHANTOM_WINDUP; s.windup_kind = 8;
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
    bool boosted_by_laser = false;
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
    // 刀前摇期间可以 0.5x 速度移动，不再视为完全静止
    const bool blade_wu = (u.windup_t > 0 && (u.windup_kind == 1 || u.windup_kind == 2));
    double locked = (double)imax(imax(u.stun_t, u.laser_t),
                                 imax(blade_wu ? 0LL : u.windup_t, u.recovery_t));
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
    double max_spd = (double)body_base_speed(lo.body) * (u.deflect_t > 0 ? 0.5 : 1.0);
    if (blade_wu) max_spd *= 0.5;
    if (spd > max_spd * 1.55) {
        vx = vx * (max_spd * 1.55) / spd;
        vy = vy * (max_spd * 1.55) / spd;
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
    const double est_travel = std::max(0.0, rlen - (double)(srad + trad)) / (double)bullet_spd;
    const i64 moving_away_margin = (radial_v > 60.0)
        ? (i64)(radial_v * ((double)extra_delay_ticks + est_travel * 0.65))
        : 0;

    auto try_point = [&](i64 tx, i64 ty) -> bool {
        const i64 d = atan2_mdeg(ty - sy, tx - sx);
        const i64 ox = sx + tdiv((srad + 100) * cos_mdeg(d), TRIG_SCALE);
        const i64 oy = sy + tdiv((srad + 100) * sin_mdeg(d), TRIG_SCALE);
        const i64 dist_o = dist_ll(ox, oy, tx, ty);
        const i64 max_eff = bullet_range + trad + bullet_rad - 900 - moving_away_margin;
        if (dist_o > max_eff) return false;
        if (!NavGrid::inside_hex(cfg, ox, oy, bullet_rad + 120)) return false;
        const i64 wall_pad = (dist_o > 20000) ? (bullet_rad + 280) : (bullet_rad + 140);
        if (NavGrid::segment_hits_wall(cfg, ox, oy, tx, ty, wall_pad)) return false;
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

// ------------------------------------------------------------------ 危险预测 (完整适配 v3.4)

struct DangerEval {
    double proj_dmg = 0.0;
    double lethal_risk = 0.0;
    bool hit_by_sniper = false;
    bool hit_by_sniper_normal = false;
    bool hit_by_sniper_pierce = false;
    bool hit_by_blade = false;
    bool hit_by_energy = false;
    bool hit_by_overload = false;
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
        const bool is_energy_proj = (pr.kind == 0 || pr.kind == PROJ_OVERLOADED_ENERGY);
        const bool deflectable = (pr.kind == 0 || pr.kind == 1 || pr.kind == PROJ_OVERLOADED_ENERGY);
        const double base_d = (pr.kind == 3) ? (pr.target_slot == 0 ? 13000.0 : 4000.0)
                            : (pr.kind == 1 || pr.kind == 2 ? 3500.0
                               : (pr.kind == PROJ_OVERLOADED_ENERGY ? 1400.0 : 1000.0));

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
                    if (my_shield == 0 && my_facing >= 0 && (pr.kind == 1 || pr.kind == 2 || pr.kind == PROJ_OVERLOADED_ENERGY) &&
                        iabs(angle_diff_mdeg(my_facing, atk_d)) <= 63000) {
                        mult *= 1.5;
                    }
                    if (deflectable && my_deflect_t >= tk &&
                        iabs(angle_diff_mdeg(my_deflect_dir, norm_mdeg(atk_d + 180000))) <= 72000) {
                        mult *= 0.2;
                    }
                    double dmg_est = base_d * mult;
                    if (pr.kind == PROJ_OVERLOADED_ENERGY && my_shield > 0) dmg_est *= 1.15; // 穿盾扣血且30%减速
                    ev.proj_dmg += dmg_est;
                    if (dist <= (double)(reach + 150)) {
                        if (pr.kind == 0) ev.hit_by_energy = true;
                        else if (pr.kind == PROJ_OVERLOADED_ENERGY) { ev.hit_by_energy = true; ev.hit_by_overload = true; }
                        else if (pr.kind == 1) { ev.hit_by_sniper = true; ev.hit_by_sniper_normal = true; }
                        else if (pr.kind == 2) { ev.hit_by_sniper = true; ev.hit_by_sniper_pierce = true; }
                        else if (pr.kind == 3) ev.hit_by_death = true;
                    }
                    if (dmg_est > ev.max_single_threat && pr.kind != 3) {
                        ev.max_single_threat = dmg_est;
                        ev.primary_threat_dir = norm_mdeg(atk_d + 180000);
                    }
                    (void)is_energy_proj;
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

        // 敌方致命激光（v3.4 穿盾且每刻 10 血，必须严厉规避）
        if (eu.laser_t > 0 || (eu.windup_t > 0 && eu.windup_kind == 6)) {
            const i64 ldir = eu.laser_t > 0 ? eu.dir : eu.windup_arg0;
            const i64 pad = (eu.laser_t > 0 ? 1100 : 1600);
            if (laser_contains(eu.x, eu.y, erad, ldir, x, y, my_rad, pad)) {
                const bool exact_hit = laser_contains(eu.x, eu.y, erad, ldir, x, y, my_rad, 380);
                ev.proj_dmg += exact_hit ? 8500.0 : 3500.0;
                if (exact_hit) ev.hit_by_laser = true;
                if (4800.0 > ev.max_single_threat) {
                    ev.max_single_threat = 4800.0;
                    ev.primary_threat_dir = atan2_mdeg(eu.y - y, eu.x - x);
                }
            }
        }

        // 敌方魔能陷阱（仅敌方陷阱伤人；友方陷阱在 v3.4 为纯友方强增益！）
        if (eu.windup_t > 0 && eu.windup_kind == 5) {
            const i64 reach = 3200 + my_rad + 500;
            if (dist2_ll(x, y, eu.windup_arg0, eu.windup_arg1) <= reach * reach) {
                if (my_unstop_t < eu.windup_t) {
                    ev.proj_dmg += 7000.0;
                    ev.hit_by_trap = true;
                }
            }
        }

        // 敌方狙击前摇（每刻最大转向 10°）
        if (eu.windup_t > 0 && (eu.windup_kind == 3 || eu.windup_kind == 4)) {
            const i64 dist = dist_ll(eu.x, eu.y, x, y);
            if (dist <= 82000 && !NavGrid::segment_hits_wall(cfg, eu.x, eu.y, x, y, 400)) {
                const i64 ang_to_me = atan2_mdeg(y - eu.y, x - eu.x);
                const i64 adiff = iabs(angle_diff_mdeg(eu.windup_arg0, ang_to_me));
                const i64 cone = 8000 + imin(eu.windup_t, 5LL) * 3800;
                if (adiff <= cone) {
                    const double urgency = (eu.windup_t <= 9) ? 1.0 : 0.45;
                    const double factor = std::max(0.15, 1.0 - (double)adiff / (double)(cone + 1));
                    ev.proj_dmg += 3400.0 * urgency * factor;
                    if (eu.windup_t <= 6 && adiff <= 14000) {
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

        // v3.4 公开字段：敌方双重射击第二枪窗口 (windup_kind == 9)！不可反弹！
        if (eu.windup_t > 0 && eu.windup_kind == WINDUP_DOUBLE_SNIPER) {
            const i64 dist = dist_ll(eu.x, eu.y, x, y);
            if (dist <= 82000 && !NavGrid::segment_hits_wall(cfg, eu.x, eu.y, x, y, 400)) {
                const i64 ang_to_me = atan2_mdeg(y - eu.y, x - eu.x);
                const i64 adiff = iabs(angle_diff_mdeg(eu.windup_arg0, ang_to_me));
                const i64 cone = 9000 + imin(eu.windup_t, 5LL) * 4500;
                if (adiff <= cone) {
                    ev.proj_dmg += 3400.0 * (1.0 - (double)adiff / (double)(cone + 2000));
                    if (eu.windup_t <= 4 && adiff <= 14000) {
                        ev.hit_by_sniper = true;
                        ev.hit_by_sniper_pierce = true;
                    }
                }
            }
        }

        // 敌方刀前摇（v3.4 刀前摇可 0.5x 移速移动并每刻转 30°，稍放宽预测半径）
        if (eu.windup_t > 0 && (eu.windup_kind == 1 || eu.windup_kind == 2)) {
            i64 ex_p = eu.x, ey_p = eu.y;
            predict_unit_pos(cfg, eu, los[e], tracked[e], (double)imin(eu.windup_t, 4LL), ex_p, ey_p);
            if (in_blade_hit(eu.x, eu.y, erad, eu.windup_arg0, x, y, my_rad, 900) ||
                in_blade_hit(ex_p, ey_p, erad, eu.windup_arg0, x, y, my_rad, 700)) {
                ev.proj_dmg += 5600.0;
                ev.hit_by_blade = true;
                if (5600.0 > ev.max_single_threat) {
                    ev.max_single_threat = 5600.0;
                    ev.primary_threat_dir = atan2_mdeg(eu.y - y, eu.x - x);
                }
            }
        }
    }

    // 注意：v3.4 友方陷阱 (au.windup_kind == 5) 对友方为纯增益（清重伤+回血+30%加速），绝不记入危险！

    const double ehp = (double)(my_hp + my_shield);
    if (ehp > 0.0) ev.lethal_risk = ev.proj_dmg / ehp;
    return ev;
}

// ------------------------------------------------------------------ 宏观分工：通用双新图 + 异源队友防抢重

enum MacroJob {
    JOB_FIGHT = 0,
    JOB_SP_ITEM = 1,
    JOB_HP_ITEM = 2,
    JOB_RETREAT = 3
};

// 基于 FineNav 真实路程估算任意单位到道具的到达刻数（支持冲刺跨水折减）
double estimate_item_eta(const Config& cfg,
                         const FineNav& fnav,
                         const UnitObs& u,
                         const Loadout& lo,
                         bool is_sp) {
    const i64 ix = is_sp ? cfg.sp_item_x : cfg.hp_item_x;
    const i64 iy = is_sp ? cfg.sp_item_y : cfg.hp_item_y;
    const i64 spd = body_base_speed(lo.body);
    i64 nav_d = fnav.query_dist_item(is_sp, u.x, u.y);
    if (nav_d >= FineNav::INF_DIST) nav_d = dist_ll(u.x, u.y, ix, iy);

    if (lo.move_s == MOVE_DASH && u.cd_move <= 45) {
        const i64 direct = dist_ll(u.x, u.y, ix, iy);
        if (nav_d > direct + 10000) {
            // 有水阻隔时冲刺通常可直接跨过一道水带，折减绕路距离
            nav_d = imax(direct, nav_d - 14000);
        } else {
            nav_d = imax(0LL, nav_d - 4200);
        }
    }
    return (double)imax(0LL, nav_d - 2200) / (double)spd;
}

// 异源队友检测：是否有队友已经明确在去抢该道具（防止双人离圈丢占区）
bool ally_already_taking_item(const Config& cfg,
                              const FineNav& fnav,
                              const Obs& obs,
                              const Loadout los[6],
                              const TrackedUnit tracked[6],
                              bool is_sp) {
    const i64 ix = is_sp ? cfg.sp_item_x : cfg.hp_item_x;
    const i64 iy = is_sp ? cfg.sp_item_y : cfg.hp_item_y;
    const i64 my_d = imin(fnav.query_dist_item(is_sp, obs.units[0].x, obs.units[0].y),
                          dist_ll(obs.units[0].x, obs.units[0].y, ix, iy));
    const double my_eta = estimate_item_eta(cfg, fnav, obs.units[0], los[0], is_sp);

    for (int a = 1; a <= 2; ++a) {
        const UnitObs& au = obs.units[a];
        if (!au.alive) continue;
        // 兼容 p5 Nova 协议（4=HP, 5=SP）及 p2 高 2 位（bit6..7: 1=HP, 2=SP）
        const int hi_m = (int)((au.msg >> 6) & 3);
        const bool msg_claim = (is_sp && (au.msg == 5 || hi_m == 2)) ||
                               (!is_sp && (au.msg == 4 || hi_m == 1));
        const i64 ad = dist_ll(au.x, au.y, ix, iy);
        const double a_eta = estimate_item_eta(cfg, fnav, au, los[a], is_sp);
        if (msg_claim && a_eta <= my_eta + 12.0) return true;
        if (ad <= 15000 && ad + 2500 < my_d) return true;
        // 几何速度推断：队友已经在道具方向上且比我快至少 8 刻到达
        const double vx = tracked[a].vx, vy = tracked[a].vy;
        const double vlen = std::hypot(vx, vy);
        if (vlen > 180.0 && a_eta + 8.0 < my_eta && ad < 45000) {
            const double dx = (double)(ix - au.x), dy = (double)(iy - au.y);
            const double dl = std::hypot(dx, dy);
            if (dl > 1.0 && (vx * dx + vy * dy) / (vlen * dl) > 0.65) {
                return true;
            }
        }
    }
    return false;
}

bool should_self_take_item(const Config& cfg,
                           const FineNav& fnav,
                           const Obs& obs,
                           const Loadout los[6],
                           const TrackedUnit tracked[6],
                           bool has_center_cover,
                           bool is_sp) {
    const i64 ix = is_sp ? cfg.sp_item_x : cfg.hp_item_x;
    const i64 iy = is_sp ? cfg.sp_item_y : cfg.hp_item_y;
    const bool active = is_sp ? (obs.sp_item_on != 0) : (obs.hp_item_on != 0);
    const i64 timer = is_sp ? obs.sp_item_timer : obs.hp_item_timer;

    if (!active && timer > 85) return false;
    if (ally_already_taking_item(cfg, fnav, obs, los, tracked, is_sp)) return false;

    const UnitObs& u0 = obs.units[0];
    if (!u0.alive) return false;

    int alive_allies = 0, alive_enemies = 0;
    int my_in_z_other = 0, opp_in_z = 0;
    i64 team_missing_hp = 0;
    for (int a = 0; a < 3; ++a) {
        if (!obs.units[a].alive) continue;
        ++alive_allies;
        team_missing_hp += (obs.units[a].max_hp - obs.units[a].hp);
        if (a >= 1 && point_in_zone(cfg, obs.units[a].x, obs.units[a].y, body_radius(los[a].body))) {
            ++my_in_z_other;
        }
    }
    bool enemy_contesting = false;
    for (int e = 3; e < 6; ++e) {
        if (!obs.units[e].alive) continue;
        ++alive_enemies;
        if (!obs.units[e].visible) continue;
        if (point_in_zone(cfg, obs.units[e].x, obs.units[e].y, body_radius(los[e].body))) ++opp_in_z;
        const i64 ed = dist_ll(obs.units[e].x, obs.units[e].y, ix, iy);
        const i64 detect_r = is_sp ? 44000 : 46000;
        if (ed < detect_r) {
            enemy_contesting = true;
        } else if (ed < 60000) {
            const double evx = tracked[e].vx, evy = tracked[e].vy;
            const double evl = std::hypot(evx, evy);
            if (evl > 220.0) {
                const double dx = (double)(ix - obs.units[e].x), dy = (double)(iy - obs.units[e].y);
                const double dl = std::hypot(dx, dy);
                if (dl > 1.0 && (evx * dx + evy * dy) / (evl * dl) > 0.68) enemy_contesting = true;
            }
        }
    }

    i64 my_nav_d = fnav.query_dist_item(is_sp, u0.x, u0.y);
    if (my_nav_d >= FineNav::INF_DIST) my_nav_d = dist_ll(u0.x, u0.y, ix, iy);
    const double eta = estimate_item_eta(cfg, fnav, u0, los[0], is_sp);

    const double lead_margin = enemy_contesting ? 7.0 : -2.0;
    if (!active && timer > eta + lead_margin) return false;

    if (obs.left <= 280 && (opp_in_z > my_in_z_other || iabs(obs.my_score - obs.opp_score) <= 24) && my_nav_d > 24000) {
        return false;
    }

    if (is_sp) {
        if (u0.sp >= 8500 && !enemy_contesting) return false;
        if (alive_allies <= 1 && !active && timer > 18) return false;
        if (my_nav_d <= 30000 && (active || timer <= eta + 3.0)) return true;
        if (!has_center_cover && obs.t < 360 && alive_enemies >= 3 && opp_in_z >= 1 && my_in_z_other < opp_in_z) {
            return false;
        }
        const bool zone_safe = (opp_in_z == 0) || (alive_enemies <= 1) ||
                               (my_in_z_other >= opp_in_z && (my_in_z_other >= 2 || opp_in_z == 0));
        if (zone_safe && (active || (enemy_contesting && timer <= eta + 6.5))) return true;
        if (enemy_contesting && my_in_z_other >= opp_in_z && (my_nav_d <= 56000 || has_center_cover)) return true;
        return false;
    } else {
        // Nova 有 p5 主法杖+双副法杖，绝不为轻伤跑 60000 格丢占区！
        const i64 self_miss = u0.max_hp - u0.hp;
        if (my_nav_d <= 28000 && (self_miss >= 1800 || team_missing_hp >= 4200 || enemy_contesting)) return true;
        const bool zone_won = (opp_in_z == 0) || (alive_enemies <= 1) || (my_in_z_other > opp_in_z);
        if (zone_won && my_nav_d <= 56000 && (self_miss >= 2600 || team_missing_hp >= 6500)) return true;
        if (enemy_contesting && my_in_z_other >= opp_in_z && my_nav_d <= 50000 && (self_miss >= 1400 || team_missing_hp >= 3000)) return true;
        return false;
    }
}

int assign_item_collector(const Config& cfg,
                          const FineNav& fnav,
                          const Obs& obs,
                          const Loadout team_los[3],
                          const Loadout opp_los[3],
                          const int team_to_vis[3],
                          bool is_sp,
                          int excluded_team_slot) {
    const i64 ix = is_sp ? cfg.sp_item_x : cfg.hp_item_x;
    const i64 iy = is_sp ? cfg.sp_item_y : cfg.hp_item_y;
    const bool active = is_sp ? (obs.sp_item_on != 0) : (obs.hp_item_on != 0);
    const i64 timer = is_sp ? obs.sp_item_timer : obs.hp_item_timer;

    if (!active && timer > 85) return -1;

    int alive_allies = 0;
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
        if (!obs.units[e].visible) continue;
        if (point_in_zone(cfg, obs.units[e].x, obs.units[e].y, body_radius(opp_los[e - 3].body))) ++opp_in_z;
        const i64 detect_r = is_sp ? 44000 : 48000;
        if (dist_ll(obs.units[e].x, obs.units[e].y, ix, iy) < detect_r) enemy_contesting = true;
    }
    if (alive_allies == 0) return -1;

    int opp_fast_blade = 0;
    for (int e = 0; e < 3; ++e) {
        if (opp_los[e].main_w == WEP_BLADE && opp_los[e].body != BODY_LARGE) ++opp_fast_blade;
    }

    if (is_sp) {
        // 团队赛 0 号位高速小体型核心职责：绝不因为队友阵亡 1 人就白送对面 SP 道具！
        if (alive_allies <= 1 && !active && timer > 20) return -1;
        if (alive_allies == 1 && dist_ll(obs.units[0].x, obs.units[0].y, ix, iy) > 46000 && !enemy_contesting) return -1;
        if (opp_in_z >= 3 && my_in_z >= 2 && !enemy_contesting && !active) return -1;
    } else {
        const i64 hp_need_th = (opp_large >= 1 && alive_allies == 3 && my_in_z >= opp_in_z) ? 2000 : 3400;
        if (team_missing_hp < hp_need_th && !enemy_contesting) return -1;
        if (alive_allies <= 1 && team_missing_hp < 1800) return -1;
        if (opp_in_z >= 2 && my_in_z <= opp_in_z && team_missing_hp < 4800 && !enemy_contesting) return -1;
    }

    const double lead_margin = enemy_contesting ? 7.0 : 4.5;

    int best_ts = -1;
    double best_score = -1e18;
    for (int ts = 0; ts < 3; ++ts) {
        if (ts == excluded_team_slot) continue;
        const UnitObs& u = obs.units[team_to_vis[ts]];
        if (!u.alive) continue;

        const double eta = estimate_item_eta(cfg, fnav, u, team_los[ts], is_sp);
        if (!active && timer > eta + lead_margin) continue;

        double sc = -eta * 2.5;
        if (is_sp) {
            const double sp_need = (double)(cfg.sp_max - u.sp) / 10000.0;
            sc += sp_need * 48.0;
            if (team_los[ts].body == BODY_SMALL) sc += 28.0;
            if (team_los[ts].move_s == MOVE_DASH && u.cd_move <= 35) sc += 26.0;
            if (team_los[ts].main_w == WEP_STAFF) {
                sc += (team_missing_hp < 3500) ? 14.0 : -24.0;
            }
        } else {
            const double hp_miss = (double)(u.max_hp - u.hp) / (double)imax(1LL, u.max_hp);
            sc += hp_miss * 120.0;
            if (u.bounty >= 5 && hp_miss > 0.30) sc += 32.0;
            if (team_los[ts].body == BODY_SMALL) sc += 20.0;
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
        if (ehp <= 2200.0) sc += 145.0;
        else if (ehp <= 4200.0) sc += 85.0;
        else if (ehp <= 6500.0) sc += 45.0;

        sc += (double)eu.bounty * 15.0;
        if (point_in_zone(cfg, eu.x, eu.y, body_radius(los[e].body))) sc += 44.0;

        double team_dist_sum = 0.0;
        int alive_cnt = 0;
        for (int a = 0; a < 3; ++a) {
            if (!obs.units[a].alive) continue;
            team_dist_sum += (double)dist_ll(obs.units[a].x, obs.units[a].y, eu.x, eu.y);
            ++alive_cnt;
        }
        if (alive_cnt > 0) sc -= (team_dist_sum / alive_cnt) / 720.0;
        sc -= (double)dist_ll(my_x, my_y, eu.x, eu.y) / 1150.0;

        // 核心反大刀保排：当敌方主刀威胁我方中/大体型队友（<22000）或在占区肆虐时，绝对优先集火减速+压血秒杀！
        bool threatening_ally_blade = false;
        if (los[e].main_w == WEP_BLADE) {
            for (int a = 1; a <= 2; ++a) {
                if (obs.units[a].alive && dist_ll(obs.units[a].x, obs.units[a].y, eu.x, eu.y) <= 22000) {
                    threatening_ally_blade = true;
                }
            }
            if (point_in_zone(cfg, eu.x, eu.y, body_radius(los[e].body))) threatening_ally_blade = true;
        }
        if (threatening_ally_blade) {
            sc += (los[e].body == BODY_LARGE ? 115.0 : 85.0);
        } else if (los[e].main_w == WEP_STAFF) sc += 60.0;
        else if (los[e].main_w == WEP_SNIPER) sc += 45.0;
        else if (los[e].body == BODY_SMALL) sc += 28.0;
        else if (los[e].body == BODY_LARGE && ehp > 12500.0) sc -= 12.0;

        if (eu.bounty >= 8) sc += 36.0; // 高赏金核心重点收割！

        if (eu.grievous_t > 10) sc += 34.0;
        if (eu.growth_t > 10) sc += 24.0;
        if (eu.stun_t > 5) sc += 75.0;
        if (eu.laser_t > 10) sc += 52.0;
        if (eu.windup_t > 0 && eu.windup_kind >= 6) sc += 42.0;

        // 己方大招/激光协同集火
        bool friendly_death_on = false;
        bool friendly_laser_on = false;
        for (int a = 0; a < 3; ++a) {
            const UnitObs& au = obs.units[a];
            if (!au.alive) continue;
            if (au.windup_t > 0 && au.windup_kind == 7 && au.windup_arg0 == e) friendly_death_on = true;
            if (au.laser_t > 4 && laser_contains(au.x, au.y, body_radius(los[a].body), au.dir, eu.x, eu.y, body_radius(los[e].body), 1200)) {
                friendly_laser_on = true;
            }
        }
        for (const ProjObs& pr : obs.projs) {
            if (pr.team == 0 && pr.kind == 3 && pr.target_slot == e) friendly_death_on = true;
        }
        if (friendly_death_on && ehp > 11500.0) sc += 120.0;
        if (friendly_laser_on) sc += 45.0;

        if (eu.invuln_t > 6) sc -= 200.0;
        if (eu.bless_t > 12) sc -= 140.0;
        if (point_in_enemy_spawn(cfg, eu.x, eu.y)) sc -= 160.0;

        // 兼容我方 MSG（低 2 位 1..3 -> 3..5）与异源队友 MSG（3..5 绝对槽位 / 低 3 位 4..6）
        for (int a = 1; a <= 2; ++a) {
            if (!obs.units[a].alive) continue;
            const i64 m = obs.units[a].msg;
            if (m == e) sc += 32.0; // p8 协议：msg 直接为 3..5
            else if ((m & 7) == (e + 1)) sc += 28.0; // p2 协议：低 3 位 4..6 -> 3..5
            else if ((m & 3) == (e - 2)) sc += 24.0; // 我方协议：低 2 位 1..3 -> 3..5
        }

        if (sc > best_sc) { best_sc = sc; best_e = e; }
    }
    return best_e;
}

// 寻找占领区内离目标点最近且不撞中心柱/墙/水的合法站位
inline void snap_legal_zone_point(const Config& cfg, i64& zx, i64& zy, i64 my_rad) {
    clamp_pos(cfg, zx, zy, my_rad, false);
    if (point_legal_local(cfg, zx, zy, my_rad, false) && point_in_zone(cfg, zx, zy, my_rad)) return;
    const i64 base_ang = atan2_mdeg(zy - cfg.zone_y, zx - cfg.zone_x);
    for (int ring = 0; ring < 3; ++ring) {
        const i64 rad_r = (ring == 0) ? 13500 : ((ring == 1) ? 9500 : 16000);
        for (int step = 0; step <= 6; ++step) {
            for (int sgn : {1, -1}) {
                const i64 ang = norm_mdeg(base_ang + sgn * step * 30000);
                const i64 cx = cfg.zone_x + tdiv(rad_r * cos_mdeg(ang), TRIG_SCALE);
                const i64 cy = cfg.zone_y + tdiv(rad_r * sin_mdeg(ang), TRIG_SCALE);
                if (point_legal_local(cfg, cx, cy, my_rad, false) && point_in_zone(cfg, cx, cy, my_rad)) {
                    zx = cx; zy = cy; return;
                }
            }
        }
    }
}

void compute_macro_goal(const Config& cfg,
                        const FineNav& fnav,
                        const Obs& obs,
                        const Loadout los[6],
                        const SelfPred& sp,
                        int focus_e,
                        MacroJob job,
                        int slot_in_team,
                        i64& gx, i64& gy) {
    const Loadout& my_lo = los[0];
    const i64 my_rad = sp.radius;

    // 道具任务：动态跨水跳板规划（支持 riverside / crosshair / default 全部地图！）
    if (job == JOB_SP_ITEM || job == JOB_HP_ITEM) {
        const bool is_sp = (job == JOB_SP_ITEM);
        if (my_lo.move_s == MOVE_DASH && sp.cd_move <= 30) {
            const WaterLeapPlan leap = plan_water_leap(cfg, fnav, is_sp ? fnav.dist_sp : fnav.dist_hp,
                                                       sp.x, sp.y, my_rad, 9000);
            if (leap.found && !leap.ready_to_dash) {
                gx = leap.launch_x;
                gy = leap.launch_y;
                return;
            }
        }
        gx = is_sp ? cfg.sp_item_x : cfg.hp_item_x;
        gy = is_sp ? cfg.sp_item_y : cfg.hp_item_y;
        return;
    }

    // 远离占区回援时，若可跨水省大段路程，直接奔赴跨水起跳岸边！
    if (job == JOB_FIGHT && my_lo.move_s == MOVE_DASH && sp.cd_move <= 25 &&
        !point_in_zone(cfg, sp.x, sp.y, my_rad)) {
        const WaterLeapPlan zleap = plan_water_leap(cfg, fnav, fnav.dist_zone, sp.x, sp.y, my_rad, 11000);
        if (zleap.found && !zleap.ready_to_dash) {
            gx = zleap.launch_x;
            gy = zleap.launch_y;
            return;
        }
    }

    int my_in_z = 0, opp_in_z = 0;
    for (int a = 0; a < 3; ++a) {
        if (obs.units[a].alive && point_in_zone(cfg, obs.units[a].x, obs.units[a].y, body_radius(los[a].body))) ++my_in_z;
    }
    for (int e = 3; e < 6; ++e) {
        if (obs.units[e].alive && obs.units[e].visible && point_in_zone(cfg, obs.units[e].x, obs.units[e].y, body_radius(los[e].body))) ++opp_in_z;
    }

    int healer_vis = -1;
    int anchor_ally = -1;
    for (int a = 1; a <= 2; ++a) {
        if (!obs.units[a].alive) continue;
        if (los[a].main_w == WEP_STAFF || los[a].sub_w == WEP_STAFF) {
            if (healer_vis < 0 || los[a].main_w == WEP_STAFF) healer_vis = a;
        }
        if (los[a].body == BODY_LARGE || (los[a].body == BODY_MEDIUM && anchor_ally < 0)) {
            anchor_ally = a;
        }
    }

    // 通用动态撤退点（若奶妈在圈内且血量非濒死，优先贴圈内后沿蹭奶保控区！）
    if (job == JOB_RETREAT) {
        if ((obs.hp_item_on || obs.hp_item_timer <= 35) && fnav.query_dist_item(false, sp.x, sp.y) < 34000) {
            gx = cfg.hp_item_x;
            gy = cfg.hp_item_y;
            return;
        }
        if (healer_vis >= 0) {
            const UnitObs& hu = obs.units[healer_vis];
            const i64 home_dir = atan2_mdeg(-cfg.hex_h - hu.y, 0 - hu.x);
            if (dist_ll(hu.x, hu.y, cfg.zone_x, cfg.zone_y) <= 28000 && sp.hp >= 1800) {
                gx = hu.x + tdiv(5500 * cos_mdeg(home_dir), TRIG_SCALE);
                gy = hu.y + tdiv(5500 * sin_mdeg(home_dir), TRIG_SCALE);
                if (dist_ll(gx, gy, cfg.zone_x, cfg.zone_y) <= cfg.zone_r + my_rad - 200) {
                    snap_legal_zone_point(cfg, gx, gy, my_rad);
                } else {
                    clamp_pos(cfg, gx, gy, my_rad, false);
                }
                return;
            }
            if (dist_ll(sp.x, sp.y, hu.x, hu.y) > 20000) {
                gx = hu.x + tdiv(5000 * cos_mdeg(home_dir), TRIG_SCALE);
                gy = hu.y + tdiv(5000 * sin_mdeg(home_dir), TRIG_SCALE);
                clamp_pos(cfg, gx, gy, my_rad, false);
                return;
            }
        }
        if (sp.hp * 100 < sp.max_hp * 30 && (obs.units[0].bounty >= 6 || healer_vis < 0)) {
            gx = 0;
            gy = -cfg.hex_h + 10000;
            return;
        }
        const i64 z_to_spawn = atan2_mdeg(-cfg.hex_h - cfg.zone_y, 0 - cfg.zone_x);
        const i64 side_off = (slot_in_team == 0) ? -18000 : ((slot_in_team == 1) ? 18000 : 0);
        const i64 ret_dir = norm_mdeg(z_to_spawn + side_off);
        gx = cfg.zone_x + tdiv(24000 * cos_mdeg(ret_dir), TRIG_SCALE);
        gy = cfg.zone_y + tdiv(24000 * sin_mdeg(ret_dir), TRIG_SCALE);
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

    // A) 主奶（Staff 主武器）：踩占区安全边沿 + 全覆盖队友 36000 治疗圈
    if (my_lo.main_w == WEP_STAFF) {
        const i64 home_dir = atan2_mdeg(-cfg.hex_h - cfg.zone_y, 0 - cfg.zone_x);
        i64 ax = cfg.zone_x + tdiv(13500 * cos_mdeg(home_dir), TRIG_SCALE);
        i64 ay = cfg.zone_y + tdiv(13500 * sin_mdeg(home_dir), TRIG_SCALE);
        if (melee_cnt > 0) {
            const i64 mx = (i64)(melee_x / melee_cnt);
            const i64 my = (i64)(melee_y / melee_cnt);
            const i64 away_dir = atan2_mdeg(cfg.zone_y - my, cfg.zone_x - mx);
            ax = cfg.zone_x + tdiv(15200 * cos_mdeg(away_dir), TRIG_SCALE);
            ay = cfg.zone_y + tdiv(15200 * sin_mdeg(away_dir), TRIG_SCALE);
        } else if (focus_e >= 3 && obs.units[focus_e].alive && obs.units[focus_e].visible) {
            const i64 away_dir = atan2_mdeg(cfg.zone_y - obs.units[focus_e].y, cfg.zone_x - obs.units[focus_e].x);
            ax = cfg.zone_x + tdiv(14200 * cos_mdeg(away_dir), TRIG_SCALE);
            ay = cfg.zone_y + tdiv(14200 * sin_mdeg(away_dir), TRIG_SCALE);
        }
        for (int a = 1; a <= 2; ++a) {
            if (!obs.units[a].alive) continue;
            if (dist_ll(ax, ay, obs.units[a].x, obs.units[a].y) > 34000) {
                ax = (ax * 2 + obs.units[a].x) / 3;
                ay = (ay * 2 + obs.units[a].y) / 3;
            }
        }
        gx = ax; gy = ay;
        snap_legal_zone_point(cfg, gx, gy, my_rad);
        return;
    }

    // B) 主刀
    if (my_lo.main_w == WEP_BLADE) {
        if (focus_e >= 3 && obs.units[focus_e].alive && obs.units[focus_e].visible) {
            const UnitObs& eu = obs.units[focus_e];
            if (dist_ll(eu.x, eu.y, cfg.zone_x, cfg.zone_y) < 56000 || eu.hp < 3500 || my_in_z > opp_in_z) {
                const i64 back = norm_mdeg(eu.dir + 180000);
                const i64 offset = body_radius(los[focus_e].body) + my_rad + 1400;
                gx = eu.x + tdiv(offset * cos_mdeg(back), TRIG_SCALE);
                gy = eu.y + tdiv(offset * sin_mdeg(back), TRIG_SCALE);
                clamp_pos(cfg, gx, gy, my_rad, false);
                return;
            }
        }
        gx = cfg.zone_x + (slot_in_team == 1 ? 7500 : -7500);
        gy = cfg.zone_y - 4000;
        snap_legal_zone_point(cfg, gx, gy, my_rad);
        return;
    }

    // C) 远程核心（Energy / Sniper 主武器）：占区安全边沿绕圈风筝 + 侧翼交叉火力
    const i64 ideal_range = (my_lo.main_w == WEP_SNIPER) ? 38000 : 18500;
    i64 lane_ang_off = (slot_in_team == 0) ? -45000 : ((slot_in_team == 1) ? 45000 : 0);

    if (focus_e < 3 || !obs.units[focus_e].alive || !obs.units[focus_e].visible) {
        gx = cfg.zone_x + (slot_in_team == 0 ? -9000 : 9000);
        gy = cfg.zone_y + (slot_in_team == 0 ? -5000 : 5000);
        snap_legal_zone_point(cfg, gx, gy, my_rad);
        return;
    }

    const UnitObs& eu = obs.units[focus_e];
    if (anchor_ally >= 1 && my_lo.body == BODY_SMALL) {
        const i64 ally_ang = atan2_mdeg(obs.units[anchor_ally].y - eu.y, obs.units[anchor_ally].x - eu.x);
        const i64 z_ang = atan2_mdeg(cfg.zone_y - eu.y, cfg.zone_x - eu.x);
        const i64 diff = angle_diff_mdeg(z_ang, ally_ang);
        lane_ang_off = (diff >= 0) ? -52000 : 52000;
    }

    i64 ref_x = eu.x, ref_y = eu.y;
    if (melee_cnt > 0) {
        ref_x = (i64)(melee_x / melee_cnt);
        ref_y = (i64)(melee_y / melee_cnt);
    }
    const i64 away_from_threat = atan2_mdeg(cfg.zone_y - ref_y, cfg.zone_x - ref_x);
    const i64 slot_dir = norm_mdeg(away_from_threat + lane_ang_off);

    // 面对近战贴占区远侧安全边沿 (15600)，常规远程稳踩圈内深处 (12400) 杜绝走位滑出 edge_out！
    const i64 zone_ring_r = (melee_cnt > 0) ? 15600 : 12400;
    i64 zx = cfg.zone_x + tdiv(zone_ring_r * cos_mdeg(slot_dir), TRIG_SCALE);
    i64 zy = cfg.zone_y + tdiv(zone_ring_r * sin_mdeg(slot_dir), TRIG_SCALE);
    snap_legal_zone_point(cfg, zx, zy, my_rad);

    const i64 d_z_to_focus = dist_ll(zx, zy, eu.x, eu.y);
    const bool focus_in_reach = (d_z_to_focus <= (my_lo.main_w == WEP_SNIPER ? 66000 : 40000));
    if (focus_in_reach || my_in_z <= opp_in_z || opp_in_z > 0) {
        if (d_z_to_focus > ideal_range + 4000 && melee_cnt == 0) {
            const i64 to_f = atan2_mdeg(eu.y - cfg.zone_y, eu.x - cfg.zone_x);
            const i64 approach_dir = norm_mdeg(to_f + lane_ang_off);
            zx = cfg.zone_x + tdiv(11600 * cos_mdeg(approach_dir), TRIG_SCALE);
            zy = cfg.zone_y + tdiv(11600 * sin_mdeg(approach_dir), TRIG_SCALE);
            snap_legal_zone_point(cfg, zx, zy, my_rad);
        }
        gx = zx; gy = zy;
        return;
    }

    if (my_in_z >= 2 || (eu.hp + eu.shield <= 3200 && dist_ll(cfg.zone_x, cfg.zone_y, eu.x, eu.y) < 52000)) {
        const i64 from_e = atan2_mdeg(sp.y - eu.y, sp.x - eu.x);
        gx = eu.x + tdiv(ideal_range * cos_mdeg(from_e), TRIG_SCALE);
        gy = eu.y + tdiv(ideal_range * sin_mdeg(from_e), TRIG_SCALE);
        clamp_pos(cfg, gx, gy, my_rad, false);
        return;
    }

    gx = zx; gy = zy;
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

    bool has_center_cover = false;
    for (const auto& w : cfg.walls) {
        const i64 cx = iclamp(cfg.zone_x, w.x0, w.x1);
        const i64 cy = iclamp(cfg.zone_y, w.y0, w.y1);
        if (dist_ll(cfg.zone_x, cfg.zone_y, cx, cy) <= 12000) {
            has_center_cover = true;
            break;
        }
    }
    const bool open_zone = !has_center_cover;

    const Loadout init_lo = default_loadout_for_seat(slot_in_team, open_zone);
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

    const DraftDecision bp = decide_team_bp(canon_my_init, canon_opp_init, round_idx, prev_my_score, prev_opp_score, open_zone);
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

    // 按实际生效体型半径构建精细导航网格 + 三大距离场（HP / SP / Zone）
    FineNav fnav;
    fnav.build(cfg, body_radius(my_lo.body));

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
    i64 full_sp_ticks = 0;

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

        // 更新所有单位速度与历史状态
        for (int i = 0; i < 6; ++i) {
            const UnitObs& u = obs.units[i];
            TrackedUnit& tr = tracked[i];
            if (u.alive && u.visible) {
                if (tr.valid && tr.was_visible && obs.t - tr.last_seen_t == 1) {
                    const double dx = (double)(u.x - tr.last_x);
                    const double dy = (double)(u.y - tr.last_y);
                    if (dx * dx + dy * dy > 3000.0 * 3000.0) {
                        tr.vx = 0.0; tr.vy = 0.0;
                    } else {
                        tr.vx = tr.vx * 0.40 + dx * 0.60;
                        tr.vy = tr.vy * 0.40 + dy * 0.60;
                    }
                } else {
                    tr.vx = 0.0; tr.vy = 0.0;
                }
                if (tr.prev_windup_kind == 3 && tr.prev_windup_t > 0 && u.windup_t == 0 && u.recovery_t >= 3) {
                    tr.last_sniper_shot_t = obs.t;
                    tr.last_sniper_dir = tr.prev_windup_arg0;
                }
                tr.last_x = u.x; tr.last_y = u.y;
                tr.last_seen_t = obs.t;
                tr.prev_hp = u.hp;
                tr.valid = true;
                tr.was_visible = true;
                tr.prev_windup_kind = u.windup_kind;
                tr.prev_windup_t = u.windup_t;
                tr.prev_windup_arg0 = u.windup_arg0;
            } else {
                if (tr.was_visible && u.alive && !u.visible) tr.last_stealth_t = obs.t;
                tr.was_visible = false;
                if (!u.alive) {
                    tr.vx = 0.0; tr.vy = 0.0;
                    tr.prev_windup_kind = 0; tr.prev_windup_t = 0;
                }
            }
        }

        // 维护自机隐藏状态（v3.4 精准同步：3 刻冲刺 / 1 刻偏转延迟 / 友方陷阱+激光加速）
        {
            const UnitObs& u0 = obs.units[0];
            if (!u0.alive) {
                htrack = HiddenSelfTrack{};
                has_prev_move = false;
            } else {
                if (u0.deflect_t > 0 || prev_u0_deflect_t > 0) htrack.deflect_delay_t = 0;
                else if (htrack.deflect_delay_t > 0) --htrack.deflect_delay_t;

                if (htrack.trap_haste_t > 0) --htrack.trap_haste_t;
                // 友方魔能陷阱刚引爆覆盖自己：获得 40 刻 +30% 移速
                for (int a = 0; a < 3; ++a) {
                    if (tracked[a].prev_windup_kind == 5 && tracked[a].prev_windup_t == 1 && obs.units[a].windup_t == 0) {
                        const i64 r = 3200 + body_radius(my_lo.body) - 100;
                        if (dist2_ll(u0.x, u0.y, tracked[a].prev_windup_arg0, tracked[a].prev_windup_t) <= r * r) {
                            // arg1 not stored in prev_windup_t, fallback checked below via simple heuristic
                        }
                    }
                }
                // 检测是否正在队友激活的激光光束内（获得 +20% 移速保持 60 刻）
                for (int a = 1; a <= 2; ++a) {
                    const UnitObs& au = obs.units[a];
                    if (au.alive && au.laser_t > 0 &&
                        laser_contains(au.x, au.y, body_radius(los[a].body), au.dir, u0.x, u0.y, body_radius(my_lo.body), 0)) {
                        htrack.laser_haste_until = obs.t + P2_LASER_HASTE_LINGER;
                    }
                }

                if (u0.dash_t == 0) { htrack.dash_dx = 0; htrack.dash_dy = 0; htrack.dash_in_water = false; }
                const int cur_wk = (u0.windup_kind == WINDUP_DOUBLE_SNIPER) ? 0 : u0.windup_kind;
                const i64 cur_wt = (u0.windup_kind == WINDUP_DOUBLE_SNIPER) ? 0 : u0.windup_t;
                if (cur_wt == 0) htrack.windup_empowered = false;
                else if (prev_u0_windup_t == 0) {
                    if (cur_wk == 3 && prev_u0_double_ready_t > 1 && u0.double_ready_t == 0) {
                        htrack.windup_empowered = true;
                    }
                    if (cur_wk == 1 && prev_u0_empower_t > 1) {
                        htrack.windup_empowered = true;
                    }
                }
                if (u0.double_fire_cd == 0) htrack.double_armed = false;
                if (u0.double_fire_cd > 0 && prev_u0_double_fire_cd == 0) {
                    htrack.double_aim_dir = u0.dir;
                    htrack.double_armed = false;
                    htrack.double_charge_k = iclamp(16 - prev_u0_windup_t - 8, 0LL, 8LL);
                }
                if (u0.slow_t == 0) htrack.slow_pct = 20;
                else if (u0.slow_t >= 26) htrack.slow_pct = 30;

                if (my_lo.def_s == DEF_DEFLECT && u0.cd_def >= 319 && u0.deflect_t == 0) {
                    htrack.deflect_delay_t = P2_DEFLECT_DELAY;
                }
                if (u0.dash_t > 0 && prev_u0_dash_t == 0) {
                    htrack.dash_dx = tdiv(P2_DASH_SPEED * cos_mdeg(u0.dir), TRIG_SCALE);
                    htrack.dash_dy = tdiv(P2_DASH_SPEED * sin_mdeg(u0.dir), TRIG_SCALE);
                }
                prev_u0_deflect_t = u0.deflect_t;
                prev_u0_dash_t = u0.dash_t;
                prev_u0_double_fire_cd = u0.double_fire_cd;
                prev_u0_double_ready_t = u0.double_ready_t;
                prev_u0_empower_t = u0.empower_blade_t;
                prev_u0_windup_t = cur_wt;
            }
        }

        Action out_act{};
        out_act.kind = ACT_NONE;

        const UnitObs& u0 = obs.units[0];
        if (!u0.alive) {
            if (u0.respawn_t > 0 && u0.respawn_t <= 3) {
                out_act.kind = ACT_MOVE;
                out_act.arg0 = atan2_mdeg(cfg.zone_y - (-cfg.hex_h), cfg.zone_x - 0);
                out_act.arg1 = 1000;
            }
            out_act.msg = 0;
            std::cout << out_act.kind << ' ' << out_act.arg0 << ' ' << out_act.arg1 << ' '
                      << out_act.arg2 << ' ' << out_act.msg << std::endl;
            pending[0] = pending[1]; pending[1] = pending[2]; pending[2] = out_act;
            continue;
        }

        const SelfPred sp = simulate_self_3ticks(cfg, my_lo, obs, pending, htrack);
        const i64 my_rad = sp.radius;

        if (obs.t - last_strafe_flip_t >= 32) {
            strafe_sign = -strafe_sign;
            last_strafe_flip_t = obs.t;
        }

        // 1) 异源团队专属宏观分工：绝不把 SP 假想指派给不跑道具的队友，席 0 高速小体型亲自垄断全图资源！
        (void)assign_item_collector;
        const int focus_e = choose_team_focus_enemy(cfg, obs, los, sp.x, sp.y);
        if (sp.sp >= cfg.sp_max) ++full_sp_ticks;
        else full_sp_ticks = 0;

        MacroJob job = JOB_FIGHT;
        if (should_self_take_item(cfg, fnav, obs, los, tracked, has_center_cover, true)) job = JOB_SP_ITEM;
        else if (should_self_take_item(cfg, fnav, obs, los, tracked, has_center_cover, false)) job = JOB_HP_ITEM;

        const double hp_frac = (double)sp.hp / (double)imax(1LL, sp.max_hp);
        const bool high_bounty = (u0.bounty >= 5);
        const bool mega_bounty = (u0.bounty >= 8);
        const bool clutch_protect = (obs.left <= 320 && obs.my_score > obs.opp_score && u0.bounty >= 4);
        const bool small_sniper_one_shot = (my_lo.body == BODY_SMALL && opp_sniper_cnt >= 1 && sp.shield < 1200);
        const bool want_retreat =
            (job == JOB_FIGHT) && (sp.bless_t == 0) && (sp.invuln_t == 0) &&
            ((hp_frac < 0.28 && sp.shield < 1200) ||
             (high_bounty && hp_frac < (small_sniper_one_shot ? 0.50 : 0.44) && sp.shield < 1200) ||
             (mega_bounty && hp_frac < (small_sniper_one_shot ? 0.58 : 0.50) && sp.shield < 1400) ||
             (clutch_protect && hp_frac < 0.60 && sp.shield < 1600));
        if (want_retreat) job = JOB_RETREAT;

        // Nova 专属 MSG（精准对齐 p5 协议：7撤退 > 5拿SP/4拿HP > 6求奶 > 8大招 > 1..3集火3..5）
        i64 nova_msg = 0;
        if (job == JOB_RETREAT) nova_msg = 7;
        else if (job == JOB_SP_ITEM) nova_msg = 5;
        else if (job == JOB_HP_ITEM) nova_msg = 4;
        else if (hp_frac < 0.55 && sp.invuln_t == 0) nova_msg = 6;
        else if (sp.sp >= 9500 || (sp.windup_t > 0 && sp.windup_kind == 7)) nova_msg = 8;
        else if (focus_e >= 3) nova_msg = (focus_e - 2);
        out_act.msg = nova_msg;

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

        // 2) 特殊状态机：激光前摇（含取消）/ 激光转向 / 刀前摇（边走边转）/ 狙击前摇 / 双重二枪
        if (sp.windup_t > 0 && sp.windup_kind == 6) {
            // 致命激光前摇：每刻微调方向；若即将结束且完全扫不到敌方也扫不到占区敌方，发 ACT_CANCEL_LASER 返还 60 SP！
            int ltg = -1;
            i64 best_diff = 999999;
            bool anyone_in_beam = false;
            for (int e = 3; e < 6; ++e) {
                const UnitObs& eu = obs.units[e];
                if (!eu.alive || !eu.visible) continue;
                i64 px, py;
                predict_unit_pos(cfg, eu, los[e], tracked[e], (double)(sp.windup_t + 3), px, py);
                if (laser_contains(sp.x, sp.y, my_rad, sp.windup_arg0, px, py, body_radius(los[e].body), 1600)) {
                    anyone_in_beam = true;
                }
                const i64 d = atan2_mdeg(py - sp.y, px - sp.x);
                const i64 ad = iabs(angle_diff_mdeg(sp.windup_arg0, d));
                if (ad < best_diff) { best_diff = ad; ltg = e; }
            }
            if (sp.windup_t <= 5 && !anyone_in_beam && best_diff > 10000) {
                out_act.kind = ACT_CANCEL_LASER;
                out_act.arg0 = 0; out_act.arg1 = 0; out_act.arg2 = 0;
            } else if (ltg >= 3) {
                i64 px, py;
                predict_unit_pos(cfg, obs.units[ltg], los[ltg], tracked[ltg], (double)(sp.windup_t + 3), px, py);
                out_act.kind = ACT_ULT;
                out_act.arg0 = atan2_mdeg(py - sp.y, px - sp.x);
            }
            std::cout << out_act.kind << ' ' << out_act.arg0 << ' ' << out_act.arg1 << ' '
                      << out_act.arg2 << ' ' << out_act.msg << std::endl;
            pending[0] = pending[1]; pending[1] = pending[2]; pending[2] = out_act;
            continue;
        }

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
            pending[0] = pending[1]; pending[1] = pending[2]; pending[2] = out_act;
            continue;
        }

        // v3.4 刀前摇：边追击移动边以 30°/刻 转向贴脸砍杀！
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
                // 距离较远时全速贴脸追击 (arg1 = 1000)，已贴脸则半速或原地转刀
                out_act.arg1 = (best_d > my_rad + body_radius(los[best_b].body) + 1800) ? 1000 : 300;
            }
            std::cout << out_act.kind << ' ' << out_act.arg0 << ' ' << out_act.arg1 << ' '
                      << out_act.arg2 << ' ' << out_act.msg << std::endl;
            pending[0] = pending[1]; pending[1] = pending[2]; pending[2] = out_act;
            continue;
        }

        // v3.4 狙击前摇（每刻最大转向 10°；二枪按动态蓄力 c2 = min(16, c1 + t - 4) 计算斩杀线）
        if (sp.windup_t > 0 && (sp.windup_kind == 3 || sp.windup_kind == 4)) {
            const i64 c_next = 17 - sp.windup_t;
            const i64 k_now = iclamp(c_next - 8, 0LL, 8LL);
            const i64 cur_spd = 3000 + 250 * k_now;
            const i64 cur_rng = 48000 + 4000 * k_now;
            const i64 cur_dmg = 2100 + 175 * k_now;
            const i64 k2_max = imin(8LL, k_now + 2);
            const i64 dmg2_max = 2100 + 175 * k2_max;

            int best_st = -1;
            AimResult best_aim;
            double best_sc = -1e18;
            for (int e = 3; e < 6; ++e) {
                if (!obs.units[e].alive || !obs.units[e].visible) continue;
                AimResult ar = compute_projectile_aim(cfg, sp.x, sp.y, my_rad, obs.units[e], los[e], tracked[e],
                                                      cur_spd, cfg.rad_sniper, 80000, true, 3);
                if (!ar.ok) continue;
                const i64 adiff = iabs(angle_diff_mdeg(sp.windup_arg0, ar.dir));
                const i64 max_turn = 10000 * sp.windup_t;
                if (adiff > max_turn + 8000) continue;
                double sc = (e == focus_e ? 50.0 : 0.0) - (double)adiff / 1800.0;
                sc += (1.0 - (double)obs.units[e].hp / (double)imax(1LL, obs.units[e].max_hp)) * 50.0;
                if (los[e].body != BODY_SMALL) sc += 18.0;
                if (sc > best_sc) { best_sc = sc; best_st = e; best_aim = ar; }
            }

            const bool lethal_incoming = cur_danger.hit_by_trap || cur_danger.hit_by_laser ||
                                         cur_danger.lethal_risk >= 0.72 || nearest_blade_dist < 8200;
            if (best_st >= 3 && !lethal_incoming) {
                out_act.kind = (sp.windup_kind == 3) ? ACT_PRIMARY : ACT_SECONDARY;
                out_act.arg0 = best_aim.dir;
                out_act.arg1 = 0;
                if (c_next >= 8 && c_next <= 15) {
                    const i64 adiff_after = imax(0LL, iabs(angle_diff_mdeg(sp.windup_arg0, best_aim.dir)) - 10000);
                    const bool aligned = (adiff_after <= 2600);
                    const bool in_cur_rng = (best_aim.dist <= cur_rng + body_radius(los[best_st].body) - 1200);
                    const UnitObs& tg = obs.units[best_st];
                    const i64 tg_ehp = tg.hp + tg.shield;
                    const bool kills_now = (tg_ehp <= cur_dmg);
                    const bool need_extra_for_double_kill = (sp.windup_kind == 3 && sp.windup_empowered &&
                                                             tg_ehp > cur_dmg + dmg2_max && tg_ehp <= 7000 && c_next < 13);
                    const bool double_fast = (sp.windup_kind == 3 && sp.windup_empowered && c_next >= 9 && !need_extra_for_double_kill);
                    const bool quick_grievous = (c_next >= 11 && best_aim.dist <= cur_rng - 4000);
                    if (aligned && in_cur_rng && (kills_now || double_fast || quick_grievous || cur_danger.proj_dmg >= 1400.0)) {
                        out_act.arg1 = 1;
                    }
                }
                std::cout << out_act.kind << ' ' << out_act.arg0 << ' ' << out_act.arg1 << ' '
                          << out_act.arg2 << ' ' << out_act.msg << std::endl;
                pending[0] = pending[1]; pending[1] = pending[2]; pending[2] = out_act;
                continue;
            }
        }

        // v3.4 双重射击第二枪（每刻最大转向 10°）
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
                if (adiff > 10000 * (rem_after + 1) + 4000) continue;
                double sc = (e == focus_e ? 50.0 : 0.0) - (double)adiff / 1800.0;
                if (sc > best_sc) { best_sc = sc; best_st = e; best_aim = ar; }
            }
            if (best_st >= 3) {
                out_act.kind = ACT_PRIMARY;
                out_act.arg0 = best_aim.dir;
                const i64 adiff_after = imax(0LL, iabs(angle_diff_mdeg(sp.double_aim_dir, best_aim.dir)) - 10000);
                out_act.arg1 = (rem_after <= 2 && adiff_after <= 2600) ? 1 : 0;
                std::cout << out_act.kind << ' ' << out_act.arg0 << ' ' << out_act.arg1 << ' '
                          << out_act.arg2 << ' ' << out_act.msg << std::endl;
                pending[0] = pending[1]; pending[1] = pending[2]; pending[2] = out_act;
                continue;
            }
        }

        const bool locked_at_t3 = (sp.stun_t > 0 || sp.recovery_t > 0 || sp.dash_t > 0 ||
                                   (sp.windup_t > 0 && sp.windup_kind != 3 && sp.windup_kind != 4));
        if (locked_at_t3) {
            std::cout << out_act.kind << ' ' << out_act.arg0 << ' ' << out_act.arg1 << ' '
                      << out_act.arg2 << ' ' << out_act.msg << std::endl;
            pending[0] = pending[1]; pending[1] = pending[2]; pending[2] = out_act;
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
                if (au.bounty >= 7 && af <= 0.52 && au.shield < 1500 && au.invuln_t == 0 && au.bless_t == 0) urg += 115.0;
                if (au.stun_t >= 16) urg += 125.0;
                for (int e = 3; e < 6; ++e) {
                    const UnitObs& eu = obs.units[e];
                    if (!eu.alive || !eu.visible || eu.windup_t <= 0) continue;
                    if (eu.windup_kind == 8 && eu.windup_arg0 == a && eu.windup_t <= 10) urg += 155.0;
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

        bool stealth_active_threat = false;
        for (const ProjObs& pr : obs.projs) {
            if (pr.team == 1 && pr.kind == 3 && pr.target_slot == 0) stealth_active_threat = true;
        }
        for (int e = 3; e < 6; ++e) {
            const UnitObs& eu = obs.units[e];
            if (!eu.alive || !eu.visible) continue;
            if (eu.windup_t > 0 && (eu.windup_kind == 7 || eu.windup_kind == 8) && eu.windup_arg0 == 0) {
                stealth_active_threat = true;
            }
        }
        const bool preserve_stealth =
            (sp.stealth_t > 0) &&
            (stealth_active_threat ||
             (hp_frac < 0.52 && sp.stealth_t >= 52 && cur_danger.proj_dmg >= 500.0) ||
             (sp.stealth_t >= 68 && hp_frac < 0.65));

        if (!decided && rdy_move && my_lo.move_s == MOVE_STEALTH) {
            bool stealth_counter = false;
            for (const ProjObs& pr : obs.projs) {
                if (pr.team == 1 && pr.kind == 3 && pr.target_slot == 0) {
                    if (dist_ll(pr.x, pr.y, sp.x, sp.y) <= 22000) stealth_counter = true;
                }
            }
            for (int e = 3; e < 6; ++e) {
                const UnitObs& eu = obs.units[e];
                if (!eu.alive || !eu.visible) continue;
                if (eu.windup_t > 0 && (eu.windup_kind == 7 || eu.windup_kind == 8) &&
                    eu.windup_arg0 == 0 && eu.windup_t <= 8) {
                    stealth_counter = true;
                }
            }
            if (cur_danger.hit_by_sniper && sp.shield < 1200 && (sp.hp <= 4200 || u0.bounty >= 5)) {
                stealth_counter = true;
            }
            if (hp_frac < 0.40 && (cur_danger.proj_dmg >= 900.0 || nearest_blade_dist < 10500)) stealth_counter = true;
            if (sp.slow_t >= 18 && hp_frac < 0.62 && cur_danger.proj_dmg >= 900.0) stealth_counter = true;
            if (stealth_counter) {
                out_act.kind = ACT_MOVE_SKILL;
                out_act.arg0 = 0;
                decided = true;
            }
        }

        // v3.4 偏转力场：启动延迟 1 刻、持续 14 刻 -> 检查窗口 4..17！含 14 伤过载弹反弹！
        if (!decided && rdy_def && my_lo.def_s == DEF_DEFLECT && sp.invuln_t <= 4) {
            const DangerEval def_ev = evaluate_point_danger(
                cfg, obs, los, tracked, sp.x, sp.y, my_rad,
                sp.hp, sp.shield, sp.unstop_t, sp.invuln_t, 0, sp.dir, 4, 17, false, sp.dir);
            bool do_deflect = false;
            i64 def_dir = def_ev.primary_threat_dir;
            if (def_ev.hit_by_blade || def_ev.hit_by_sniper_normal || def_ev.hit_by_trap || def_ev.hit_by_laser ||
                def_ev.hit_by_overload ||
                (def_ev.max_single_threat >= 2400.0 && !def_ev.hit_by_sniper_pierce)) {
                do_deflect = true;
            } else if (def_ev.proj_dmg >= 1400.0 || (hp_frac < 0.62 && def_ev.proj_dmg >= 900.0)) {
                if (!def_ev.hit_by_sniper_pierce || sp.hp + sp.shield <= 4000) do_deflect = true;
            } else if (vs_multi_sniper) {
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
                    if (ad <= 42000) {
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
                // 极速反大刀护盾保排：队友正在被敌方主刀贴近 (<16500) 立刻套 4 秒 35 护盾废掉 1.5x 背刺！
                for (int e = 3; e < 6; ++e) {
                    const UnitObs& eu = obs.units[e];
                    if (!eu.alive || !eu.visible) continue;
                    if (eu.windup_t > 0 && eu.windup_kind == 8 && eu.windup_arg0 == a) sc += 165.0;
                    if (eu.windup_t > 0 && eu.windup_kind == 7 && eu.windup_arg0 == a) sc += 135.0;
                    if (los[e].main_w == WEP_BLADE && dist_ll(au.x, au.y, eu.x, eu.y) <= 16500) {
                        sc += (a != 0 ? 155.0 : 120.0);
                    }
                }
                if (a != 0 && au.msg == 6) sc += 65.0; // p5 主动求救信号！
                for (const ProjObs& pr : obs.projs) {
                    if (pr.team == 1 && pr.kind == 3 && pr.target_slot == a) sc += 115.0;
                }
                bool enemy_near = false;
                for (int e = 3; e < 6; ++e) {
                    if (obs.units[e].alive && obs.units[e].visible &&
                        dist_ll(au.x, au.y, obs.units[e].x, obs.units[e].y) < 44000) {
                        enemy_near = true;
                    }
                }
                if (enemy_near) {
                    const double af = (double)au.hp / (double)imax(1LL, au.max_hp);
                    if (af < 0.88) sc += (1.0 - af) * 105.0;
                    if (los[a].body == BODY_SMALL && af < 0.94) sc += 32.0;
                    if (a != 0 && af < 0.68 && point_in_zone(cfg, au.x, au.y, body_radius(los[a].body)) &&
                        hp_frac > 0.62 && !cur_danger.hit_by_sniper && !cur_danger.hit_by_blade) {
                        sc += 28.0; // 自身安全时优先保圈内残血队友（防背刺+35盾扛线！）
                    }
                    if (au.bounty >= 4) sc += 35.0;
                    if (a == 0 && cur_danger.proj_dmg >= 1000.0) sc += 38.0;
                    if (vs_multi_sniper) {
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
            if (shield_tg >= 0 && best_s >= 38.0) {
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

        // ------------------------------------------------------------------ 4) 进攻大招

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
                const i64 max_d_lim = (full_sp_ticks >= 120) ? 75000 : 68000;
                if (d > max_d_lim && eu.stun_t < 18) continue;
                if (d > 78000) continue;

                const bool stealth_likely_up = (los[e].move_s == MOVE_STEALTH && (obs.t - tracked[e].last_stealth_t > 380));
                if (stealth_likely_up && eu.stun_t < 24 && full_sp_ticks < 240) continue;

                const i64 ehp = eu.hp + eu.shield;
                const i64 lethal_cap = (eu.growth_t > 15) ? 12200 : 13000;
                double sc = 0.0;
                if (ehp <= lethal_cap) {
                    sc += 190.0 + (double)eu.bounty * 19.0;
                    if (eu.bounty >= 6) sc += 32.0;
                    if (los[e].main_w == WEP_BLADE) sc += 65.0;
                    if (los[e].main_w == WEP_SNIPER && los[e].body == BODY_SMALL) sc += 75.0; // 小主狙一发必秒+返50SP！
                    if (ehp <= 1000 && d <= 24000) sc -= 45.0;
                } else {
                    sc += 78.0 - (double)(ehp - lethal_cap) / 68.0 + (double)eu.bounty * 15.0;
                    if (eu.bounty >= 6 && ehp <= 13600) sc += 30.0;
                    if (los[e].main_w == WEP_BLADE && ehp <= 15000) sc += 55.0;
                }
                sc -= (double)d / 1800.0;
                for (int oe = 3; oe < 6; ++oe) {
                    if (oe == e || !obs.units[oe].alive || !obs.units[oe].visible) continue;
                    const i64 block_r = (los[oe].body == BODY_LARGE) ? 6500LL : 4200LL;
                    const i64 bd2 = Game::seg_circle_dist2(sp.x, sp.y, eu.x, eu.y, obs.units[oe].x, obs.units[oe].y);
                    if (bd2 <= block_r * block_r) sc -= (los[oe].body == BODY_LARGE ? 52.0 : 22.0);
                }
                if (eu.stun_t > 15) sc += 38.0;
                if (los[e].main_w == WEP_STAFF) sc += 52.0;
                if (point_in_zone(cfg, eu.x, eu.y, body_radius(los[e].body))) sc += 18.0;
                if (e == focus_e) sc += 22.0;
                if (sc > best_sc) { best_sc = sc; best_de = e; }
            }
            const double death_th = (full_sp_ticks >= 120) ? -20.0 : 18.0;
            if (best_de >= 3 && best_sc >= death_th) {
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
                              cur_danger.lethal_risk < 0.55 && nearest_blade_dist > 15000;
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
                            if (point_in_zone(cfg, opx, opy, body_radius(los[oe].body))) sc += 22.0;
                        }
                    }
                    // v3.4 激光还能增益光束内队友！
                    for (int a = 1; a <= 2; ++a) {
                        if (obs.units[a].alive &&
                            laser_contains(sp.x, sp.y, my_rad, d, obs.units[a].x, obs.units[a].y, body_radius(los[a].body), 0)) {
                            sc += 24.0;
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

        // ------------------------------------------------------------------ 5) 主武器小技能 (v3.4 魔能陷阱大翻身！)

        if (!decided && rdy_skill && my_lo.main_w == WEP_STAFF) {
            i64 best_tx = 0, best_ty = 0;
            double best_tsc = 0.0;

            // v3.4 魔能陷阱对己方完全无害，且依次清除重伤 + 回血 10+5% max_hp + +30% 移速 40 刻！
            auto ally_buff_value = [&](i64 tx, i64 ty) -> double {
                double val = 0.0;
                for (int a = 0; a < 3; ++a) {
                    const UnitObs& au = obs.units[a];
                    if (!au.alive) continue;
                    const i64 ax = (a == 0) ? sp.x : au.x;
                    const i64 ay = (a == 0) ? sp.y : au.y;
                    const i64 r = 3200 + body_radius(los[a].body) - 300;
                    if (dist2_ll(tx, ty, ax, ay) <= r * r) {
                        const i64 heal_amt = 10 * UNIT + au.max_hp / 20;
                        const i64 miss = au.max_hp - au.hp;
                        const double eff = (double)imin(miss, heal_amt) / 28.0;
                        val += eff + 18.0; // 30% 加速基础收益
                        if (au.grievous_t >= 12) val += 48.0; // 清重伤巨赚！
                        if (au.hp * 100 < au.max_hp * 55) val += 36.0;
                        if (au.bounty >= 5 && miss > 1200) val += 22.0;
                    }
                }
                return val;
            };

            // 5a) 反鬼魅落点预埋陷阱（同时顺便奶队友+清重伤+加速！）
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
                            const double sc = 185.0 + ally_buff_value(tx, ty);
                            if (sc > best_tsc) { best_tsc = sc; best_tx = tx; best_ty = ty; }
                        }
                    }
                }
            }

            // 5b) 砸敌方（打断大招/狙击/激光/双敌混战/占区大肉，叠加友方增益）
            for (int e = 3; e < 6; ++e) {
                const UnitObs& eu = obs.units[e];
                if (!eu.alive || !eu.visible || eu.unstop_t >= 13 || eu.deflect_t >= 13) continue;
                const i64 d = dist_ll(sp.x, sp.y, eu.x, eu.y);
                if (d > 60000) continue;
                double sc = 0.0;
                i64 tx = eu.x, ty = eu.y;
                if (eu.windup_t >= 13 && (eu.windup_kind == 6 || eu.windup_kind == 7 || eu.windup_kind == 8)) {
                    sc = 180.0;
                } else if (eu.laser_t >= 15) {
                    sc = 150.0;
                } else if (eu.windup_t >= 13 && (eu.windup_kind == 3 || eu.windup_kind == 4)) {
                    sc = 125.0;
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
                    if (hits >= 2) sc = 135.0;
                    else if (los[e].body == BODY_LARGE && ev <= 380.0 && point_in_zone(cfg, tx, ty, 1500)) sc = 105.0;
                    else if (los[e].main_w == WEP_BLADE && point_in_zone(cfg, tx, ty, 1000)) sc = 88.0;
                }
                if (sc > 0.0) {
                    sc += ally_buff_value(tx, ty);
                    if (sc > best_tsc) { best_tsc = sc; best_tx = tx; best_ty = ty; }
                }
            }

            // 5c) 纯友方救急/清重伤陷阱：仅对低速/静止/大体型重伤残血单位或双人聚集时释放，绝不对高速小体型空放白罚站！
            for (int a = 0; a < 3; ++a) {
                const UnitObs& au = obs.units[a];
                if (!au.alive) continue;
                const double av = (a == 0) ? 0.0 : std::hypot(tracked[a].vx, tracked[a].vy);
                if (a != 0 && av > 320.0 && au.stun_t < 8) continue;
                i64 tx = (a == 0) ? sp.x : au.x;
                i64 ty = (a == 0) ? sp.y : au.y;
                if (dist_ll(sp.x, sp.y, tx, ty) > 60000) continue;
                if (au.grievous_t < 15 && au.max_hp - au.hp < 2800) continue;
                const double sc = ally_buff_value(tx, ty);
                if (sc >= 108.0 && sc > best_tsc) { best_tsc = sc; best_tx = tx; best_ty = ty; }
            }

            if (best_tsc >= 102.0) {
                out_act.kind = ACT_SKILL;
                out_act.arg0 = best_tx;
                out_act.arg1 = best_ty;
                decided = true;
            }
        }

        if (!decided && !preserve_stealth && rdy_skill && my_lo.main_w == WEP_ENERGY && sp.overload_t == 0 && job != JOB_RETREAT) {
            bool has_target = false;
            for (int e = 3; e < 6; ++e) {
                if (!obs.units[e].alive || !obs.units[e].visible || obs.units[e].invuln_t > 20) continue;
                const i64 d = dist_ll(sp.x, sp.y, obs.units[e].x, obs.units[e].y);
                if (d <= 48000 && !NavGrid::segment_hits_wall(cfg, sp.x, sp.y, obs.units[e].x, obs.units[e].y, 600)) {
                    has_target = true;
                    break;
                }
            }
            if (has_target && !cur_danger.hit_by_trap && !cur_danger.hit_by_laser && nearest_blade_dist > 9000) {
                out_act.kind = ACT_SKILL;
                decided = true;
            }
        }

        if (!decided && rdy_skill && my_lo.main_w == WEP_BLADE && sp.empower_blade_t == 0) {
            bool near_e = false;
            for (int e = 3; e < 6; ++e) {
                if (obs.units[e].alive && obs.units[e].visible &&
                    dist_ll(sp.x, sp.y, obs.units[e].x, obs.units[e].y) <= 18000) {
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

        // ------------------------------------------------------------------ 6) 冲刺（通用动态跨水 + 闪避 + 抢资源！）

        if (!decided && rdy_move && my_lo.move_s == MOVE_DASH) {
            // 6a) 通用动态跨水捷径：自动识别 riverside / crosshair / default 全部水体捷径！
            const bool want_leap_item = (job == JOB_SP_ITEM || job == JOB_HP_ITEM);
            const bool want_leap_zone = (job == JOB_FIGHT && !point_in_zone(cfg, sp.x, sp.y, my_rad));
            if (want_leap_item || want_leap_zone) {
                const auto& field = (job == JOB_SP_ITEM) ? fnav.dist_sp
                                  : (job == JOB_HP_ITEM) ? fnav.dist_hp : fnav.dist_zone;
                const WaterLeapPlan leap = plan_water_leap(cfg, fnav, field, sp.x, sp.y, my_rad, want_leap_item ? 9000 : 11000);
                if (leap.found && leap.ready_to_dash) {
                    const DangerEval lev = evaluate_point_danger(
                        cfg, obs, los, tracked, leap.land_x, leap.land_y, my_rad,
                        sp.hp, sp.shield, sp.unstop_t, sp.invuln_t, sp.deflect_t, sp.deflect_dir, 4, 13, false, leap.dash_dir);
                    if (!lev.hit_by_laser && !lev.hit_by_trap && lev.lethal_risk < 0.85) {
                        out_act.kind = ACT_MOVE_SKILL;
                        out_act.arg0 = leap.dash_dir;
                        decided = true;
                    }
                }
            }
        }

        if (!decided && rdy_move && my_lo.move_s == MOVE_DASH) {
            bool need_dash = false;
            i64 dash_goal_x = cfg.zone_x, dash_goal_y = cfg.zone_y;
            bool dash_for_dodge = false;

            if (cur_danger.hit_by_laser || cur_danger.hit_by_trap || cur_danger.hit_by_sniper || cur_danger.lethal_risk >= 0.72) {
                need_dash = true;
                dash_for_dodge = true;
            } else if (my_lo.main_w != WEP_BLADE && nearest_blade_dist <= 9200) {
                need_dash = true;
                dash_for_dodge = true;
            } else if (sp.slow_t >= 12 && (job == JOB_RETREAT || my_lo.main_w == WEP_BLADE)) {
                need_dash = true;
            } else if (job == JOB_HP_ITEM) {
                const i64 d_item = dist_ll(sp.x, sp.y, cfg.hp_item_x, cfg.hp_item_y);
                if ((obs.hp_item_on || obs.hp_item_timer <= 14) && d_item >= 5500 && d_item <= 26000) {
                    need_dash = true;
                    dash_goal_x = cfg.hp_item_x;
                    dash_goal_y = cfg.hp_item_y;
                }
            } else if (job == JOB_SP_ITEM) {
                const i64 d_item = dist_ll(sp.x, sp.y, cfg.sp_item_x, cfg.sp_item_y);
                if ((obs.sp_item_on || obs.sp_item_timer <= 14) && d_item >= 5500 && d_item <= 26000 &&
                    (sp.haste_pct() >= 20 || obs.sp_item_on)) {
                    need_dash = true;
                    dash_goal_x = cfg.sp_item_x;
                    dash_goal_y = cfg.sp_item_y;
                }
            }

            if (need_dash) {
                if (!dash_for_dodge) {
                    compute_macro_goal(cfg, fnav, obs, los, sp, focus_e, job, slot_in_team, dash_goal_x, dash_goal_y);
                }
                i64 best_ddir = -1;
                double best_dsc = -1e18;
                for (int k = 0; k < 24; ++k) {
                    const i64 d = k * 15000;
                    const DashSimResult ds = simulate_dash_v34(cfg, sp.x, sp.y, my_rad, d);
                    if (!ds.landed) continue;
                    if (dist_ll(sp.x, sp.y, ds.ex, ds.ey) < 3500) continue;

                    const DangerEval dev = evaluate_point_danger(
                        cfg, obs, los, tracked, ds.ex, ds.ey, my_rad,
                        sp.hp, sp.shield, sp.unstop_t, sp.invuln_t, sp.deflect_t, sp.deflect_dir, 4, 14, false, d);
                    double sc = -dev.proj_dmg * 2.4;
                    if (!dash_for_dodge) {
                        sc -= (double)dist_ll(ds.ex, ds.ey, dash_goal_x, dash_goal_y) / 16.0;
                    } else {
                        for (int e = 3; e < 6; ++e) {
                            if (obs.units[e].alive && obs.units[e].visible && los[e].main_w == WEP_BLADE) {
                                const i64 de = dist_ll(ds.ex, ds.ey, obs.units[e].x, obs.units[e].y);
                                sc += (double)imin(de, 16000LL) / 8.0;
                            }
                        }
                        if (point_in_zone(cfg, ds.ex, ds.ey, my_rad) && job == JOB_FIGHT) sc += 560.0;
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
                nearest_blade_dist < 12000 ||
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
        const bool kite_melee_now = (my_lo.main_w != WEP_BLADE && nearest_blade_dist < 8800 &&
                                     sp.invuln_t == 0 && sp.bless_t == 0 &&
                                     !(nearest_blade_e >= 3 && obs.units[nearest_blade_e].hp + obs.units[nearest_blade_e].shield <= 1600));

        // 7.1 法杖治疗（主奶放宽近战距离门控，确保残血队友和自己及时续命不断奶！）
        if (!decided && !must_dodge_now && !preserve_stealth && sp.spawn_haste_t <= 6) {
            const bool can_main_heal = (rdy_main && my_lo.main_w == WEP_STAFF);
            const bool can_sub_heal = (rdy_sub && my_lo.sub_w == WEP_STAFF && !kite_melee_now);
            if ((can_main_heal && nearest_blade_dist > 6400) || can_sub_heal) {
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
                        if (sp.overload_t > 0 && hp_r > 0.48) continue;
                        if (miss < 1100 && hp_r > 0.72) continue;
                    }
                    double sc = (double)eff_heal / 80.0 + (1.0 - hp_r) * 90.0;
                    if (a != 0 && eff_heal >= 1600) sc += 18.0; // 给中大队友满额抬血极划算！
                    if (au.bounty >= 5 && hp_r < 0.80) sc += 38.0;
                    if (a != 0 && au.msg == 6) sc += 52.0; // p5 发出求奶信号
                    if (hp_r < 0.48) sc += 68.0;
                    if (au.grievous_t > 3 && hp_r > 0.50) sc *= 0.65;
                    if (sc > best_hsc) { best_hsc = sc; best_ha = a; }
                }
                if (best_ha >= 0 && best_hsc >= (can_main_heal ? 18.0 : 38.0)) {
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
                    if (!eu.alive || !eu.visible || eu.invuln_t > 6) continue;
                    i64 px, py;
                    predict_unit_pos(cfg, eu, los[e], tracked[e], 6.0, px, py);
                    const i64 d = atan2_mdeg(py - sp.y, px - sp.x);
                    // v3.4 刀前摇可边走边砍，额外计入 4 刻半速追击距离
                    const i64 chase_pad = (can_main_b ? sp.effective_speed(true) * 3 : 0);
                    if (!in_blade_hit(sp.x, sp.y, my_rad, d, px, py, body_radius(los[e].body), chase_pad - 200)) continue;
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
                    out_act.arg1 = 1000;
                    decided = true;
                }
            }
        }

        // 7.3 主狙击起手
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
                    if (dist_ll(sp.x, sp.y, eu.x, eu.y) < 11500 && los[e].main_w == WEP_BLADE) continue;
                    double sc = (e == focus_e ? 60.0 : 0.0) + (double)eu.bounty * 9.0;
                    if (los[e].body == BODY_LARGE) sc += 32.0;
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

        // 7.4 能量弹射击（含 v3.4 穿队友激光光束变 14 伤过载弹协同！）
        if (!decided && !must_dodge_now && !kite_melee_now && !preserve_stealth && sp.spawn_haste_t <= 6) {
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
                    // 检测该常规能量弹是否穿过队友激活激光（自动升级 14 伤 + 30% 减速过载弹！）
                    bool through_ally_laser = false;
                    if (!(can_main_e && sp.overload_t > 0)) {
                        const i64 ox = sp.x + tdiv((my_rad + 100) * cos_mdeg(ar.dir), TRIG_SCALE);
                        const i64 oy = sp.y + tdiv((my_rad + 100) * sin_mdeg(ar.dir), TRIG_SCALE);
                        for (int a = 1; a <= 2; ++a) {
                            const UnitObs& au = obs.units[a];
                            if (au.alive && au.laser_t > 4 &&
                                laser_crosses_seg(au.x, au.y, body_radius(los[a].body), au.dir, ox, oy, ar.aim_x, ar.aim_y, cfg.rad_energy)) {
                                through_ally_laser = true;
                                break;
                            }
                        }
                    }
                    const bool is_overloaded = (can_main_e && sp.overload_t > 0) || through_ally_laser;
                    // 严格小体型射程门控：避免 33000+ 远距离对 750 移速小体型狂射超程废弹！
                    const double rdx = (double)(eu.x - sp.x), rdy = (double)(eu.y - sp.y);
                    const double rlen = std::hypot(rdx, rdy);
                    const double rad_v = (rlen > 1.0) ? ((rdx * tracked[e].vx + rdy * tracked[e].vy) / rlen) : 0.0;
                    i64 small_max_d = is_overloaded ? 41000 : 35500;
                    if (rad_v < -150.0) small_max_d += 6500; // 正在朝我靠近的刀/脆皮提前打！
                    else if (rad_v > 180.0) small_max_d -= 6000; // 正在高速逃跑的小体型绝不白送 3 刻罚站！
                    if (los[e].body == BODY_SMALL && ar.dist > small_max_d &&
                        eu.stun_t < 10 && eu.laser_t < 8 && eu.hp + eu.shield > 1600) {
                        continue;
                    }
                    double sc = (e == focus_e ? 70.0 : 0.0);
                    const double ehp = (double)(eu.hp + eu.shield);
                    sc += (1.0 - std::min(1.0, ehp / (double)imax(1LL, eu.max_hp))) * 55.0;
                    sc += (double)eu.bounty * 7.0;
                    sc -= (double)ar.dist / 950.0;
                    if (through_ally_laser) sc += 42.0; // 白嫖 14 伤 + 30% 减速！
                    if (eu.growth_t > 10) sc += 28.0; // 穿盾必断野蛮生长脱战回血！
                    if (ehp <= (is_overloaded ? 1800.0 : 1400.0)) sc += 90.0;
                    if (eu.shield == 0 && iabs(angle_diff_mdeg(eu.dir, ar.dir)) <= 60000) sc += 32.0;
                    if (eu.bless_t > 12) sc -= 80.0;
                    if (point_in_enemy_spawn(cfg, eu.x, eu.y)) sc -= 65.0;
                    if (sc > best_esc) { best_esc = sc; best_ee = e; best_aim = ar; }
                }
                bool skip_for_item = false;
                if ((job == JOB_SP_ITEM || job == JOB_HP_ITEM) && best_ee >= 3) {
                    const i64 ehp_b = obs.units[best_ee].hp + obs.units[best_ee].shield;
                    if (ehp_b > 1600 && !(ehp_b <= 2600 && obs.units[best_ee].bounty >= 4)) skip_for_item = true;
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
                if (dist_ll(sp.x, sp.y, eu.x, eu.y) < 12000 && los[e].main_w == WEP_BLADE) continue;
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

        // ------------------------------------------------------------------ 8) 统一走位评估 (精细导航 + 掩体绕柱 + 友方增益)
        if (!decided) {
            i64 gx = cfg.zone_x, gy = cfg.zone_y;
            compute_macro_goal(cfg, fnav, obs, los, sp, focus_e, job, slot_in_team, gx, gy);

            bool intercept_mode = false;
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

            const i64 spd = sp.effective_speed(false);
            const i64 dist_to_goal = dist_ll(sp.x, sp.y, gx, gy);

            i64 nav_dir = 0;
            if (job == JOB_SP_ITEM && gx == cfg.sp_item_x && gy == cfg.sp_item_y) {
                nav_dir = fnav.next_dir_by_field(cfg, fnav.dist_sp, sp.x, sp.y, gx, gy, my_rad);
            } else if (job == JOB_HP_ITEM && gx == cfg.hp_item_x && gy == cfg.hp_item_y) {
                nav_dir = fnav.next_dir_by_field(cfg, fnav.dist_hp, sp.x, sp.y, gx, gy, my_rad);
            } else {
                nav_dir = fnav.find_next_dir(cfg, sp.x, sp.y, gx, gy, my_rad);
            }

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
                                    : (job == JOB_SP_ITEM || job == JOB_HP_ITEM) ? 0.72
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

                // 防狙击背刺（兼容 v3.4 windup_kind == 9 双重二枪公开字段）
                if (!is_stay && job == JOB_FIGHT && sp.shield == 0) {
                    const i64 max_wu_check = vs_multi_sniper ? 9 : 6;
                    for (int e = 3; e < 6; ++e) {
                        const UnitObs& eu = obs.units[e];
                        if (!eu.alive || !eu.visible) continue;
                        const bool sniping_soon = (eu.windup_t > 0 && eu.windup_t <= max_wu_check && (eu.windup_kind == 3 || eu.windup_kind == 4));
                        const bool second_shot = (eu.windup_t > 0 && eu.windup_kind == WINDUP_DOUBLE_SNIPER);
                        if (!sniping_soon && !second_shot) continue;
                        const i64 dist = dist_ll(eu.x, eu.y, x1, y1);
                        if (dist > 78000 || NavGrid::segment_hits_wall(cfg, eu.x, eu.y, x1, y1, 400)) continue;
                        const i64 ang_to_me = atan2_mdeg(y1 - eu.y, x1 - eu.x);
                        const i64 ref_aim = eu.windup_arg0;
                        const i64 cone_lim = vs_multi_sniper
                            ? (sniping_soon ? (15000 + imin(eu.windup_t, 4LL) * 9000) : 34000)
                            : 32000;
                        if (iabs(angle_diff_mdeg(ref_aim, ang_to_me)) <= cone_lim &&
                            iabs(angle_diff_mdeg(d, ang_to_me)) <= 63000) {
                            sc -= (sp.hp <= 5400 ? 2800.0 : 1500.0);
                        }
                    }
                }

                // 掩体绕柱加分（crosshair 中心柱 / riverside 占区南北墙遮挡蓄力狙击手或高伤远程 LOS！）
                if (job == JOB_FIGHT && (hp_frac < 0.72 || vs_multi_sniper)) {
                    for (int e = 3; e < 6; ++e) {
                        const UnitObs& eu = obs.units[e];
                        if (!eu.alive || !eu.visible) continue;
                        if ((eu.windup_t > 0 && (eu.windup_kind == 3 || eu.windup_kind == 4 || eu.windup_kind == WINDUP_DOUBLE_SNIPER)) ||
                            (los[e].main_w == WEP_SNIPER && dist_ll(eu.x, eu.y, x4, y4) < 72000)) {
                            if (NavGrid::segment_hits_wall(cfg, eu.x, eu.y, x4, y4, 400)) {
                                sc += (eu.windup_t > 0 ? 320.0 : 110.0);
                            }
                        }
                    }
                }

                // 平衡近战风筝与占区：安全防冲刺+强力击一刀暴毙，同时依靠占区远侧边沿保持占点！
                if (my_lo.main_w != WEP_BLADE) {
                    for (int e = 3; e < 6; ++e) {
                        const UnitObs& eu = obs.units[e];
                        if (!eu.alive || !eu.visible || eu.stun_t > 8) continue;
                        if (los[e].main_w != WEP_BLADE && los[e].sub_w != WEP_BLADE) continue;
                        i64 safe_k = 10400;
                        if (los[e].main_w == WEP_BLADE) {
                            safe_k = (los[e].body == BODY_LARGE) ? 13600 : 14800;
                            if (hp_frac < 0.50 && sp.shield < 1200) safe_k += 1800;
                        }
                        i64 ex4, ey4;
                        predict_unit_pos(cfg, eu, los[e], tracked[e], 4.0, ex4, ey4);
                        const i64 d4 = dist_ll(x4, y4, ex4, ey4);
                        if (d4 < safe_k) {
                            sc -= (double)(safe_k - d4) * (los[e].body == BODY_LARGE ? 0.36 : 0.42);
                        }
                    }
                }

                // v3.4 友方增益：主动蹭队友魔能陷阱（清重伤/回血/+30%加速）与队友激光光束（+20%加速/护盾）！
                if (job == JOB_FIGHT || job == JOB_RETREAT) {
                    for (int a = 0; a < 3; ++a) {
                        const UnitObs& au = obs.units[a];
                        if (!au.alive) continue;
                        if (au.windup_t > 0 && au.windup_kind == 5) {
                            const i64 reach = 3200 + my_rad - 200;
                            if (dist2_ll(x4, y4, au.windup_arg0, au.windup_arg1) <= reach * reach) {
                                double tb = 180.0;
                                if (u0.grievous_t >= 8) tb += 360.0;
                                if (hp_frac < 0.78) tb += (1.0 - hp_frac) * 420.0;
                                sc += tb;
                            }
                        }
                        if (a >= 1 && au.laser_t > 4) {
                            if (laser_contains(au.x, au.y, body_radius(los[a].body), au.dir, x4, y4, my_rad, 0)) {
                                sc += (sp.shield < 1200 ? 190.0 : 95.0);
                            }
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

                // 强占区意识：对面占点时大幅提高留圈收益（响应团队多踩圈协同，消灭 edge_out 溜边！）
                if (job == JOB_FIGHT) {
                    const bool need_zone = (urgent_zone || obs.zone_owner == 1 || my_in_z == 0);
                    const double z_mult = need_zone ? 3.2 : 1.55;
                    const bool in_z0 = point_in_zone(cfg, sp.x, sp.y, my_rad);
                    const bool in_z1 = point_in_zone(cfg, x1, y1, my_rad);
                    const bool in_z4 = point_in_zone(cfg, x4, y4, my_rad);
                    if (in_z1) sc += 280.0 * z_mult;
                    if (in_z4) sc += 480.0 * z_mult;
                    if (!in_z0 && need_zone) {
                        sc -= (double)dist_ll(x4, y4, cfg.zone_x, cfg.zone_y) * 0.042;
                    } else if (in_z0 && !in_z4 && need_zone) {
                        sc -= 320.0;
                    }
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
                i64 x1 = sp.x, y1 = sp.y;
                move_terrain_exact(cfg, x1, y1,
                                   sp.x + tdiv(spd * cos_mdeg(d), TRIG_SCALE),
                                   sp.y + tdiv(spd * sin_mdeg(d), TRIG_SCALE), my_rad, false);
                if (dist_ll(sp.x, sp.y, x1, y1) < spd / 3) continue;

                i64 x4 = sp.x, y4 = sp.y;
                move_terrain_exact(cfg, x4, y4,
                                   sp.x + tdiv(spd * 4 * cos_mdeg(d), TRIG_SCALE),
                                   sp.y + tdiv(spd * 4 * sin_mdeg(d), TRIG_SCALE), my_rad, false);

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
