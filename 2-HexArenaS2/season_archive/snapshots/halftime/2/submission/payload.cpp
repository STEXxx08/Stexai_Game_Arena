// p2 HexArena S2 Payload V3 bot v2 (unified attacker, defender, and independent turret AI).
#include "hexarena.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

using namespace hexarena;

namespace {

constexpr i64 ACT_FACILITY_V3 = 9;
constexpr i64 ACT_REBUILD_V3 = 10;
constexpr int MORTAR_PAD = 2;

static std::string next_line() {
    std::string ln;
    while (std::getline(std::cin, ln)) {
        if (!ln.empty() && ln.back() == '\r') ln.pop_back();
        if (!ln.empty()) return ln;
    }
    return {};
}

static inline i64 dist2_i64(i64 x0, i64 y0, i64 x1, i64 y1) {
    const i64 dx = x1 - x0, dy = y1 - y0;
    return dx * dx + dy * dy;
}

static inline i64 dist_i64(i64 x0, i64 y0, i64 x1, i64 y1) {
    return isqrt(dist2_i64(x0, y0, x1, y1));
}

static int body_radius_val(int body) {
    if (body == BODY_LARGE) return 1500;
    if (body == BODY_SMALL) return 600;
    return 1000;
}

static int body_speed_val(int body) {
    if (body == BODY_LARGE) return 400;
    if (body == BODY_SMALL) return 750;
    return 500;
}

static bool seg_hits_rect_i64(i64 x0, i64 y0, i64 x1, i64 y1, i64 rx0, i64 ry0, i64 rx1, i64 ry1) {
    return NavGrid::segment_hits_rect(x0, y0, x1, y1, rx0, ry0, rx1, ry1);
}

static bool seg_hits_any_wall(const std::vector<std::array<i64, 4>>& walls,
                              i64 x0, i64 y0, i64 x1, i64 y1, i64 rad) {
    for (const auto& w : walls) {
        if (seg_hits_rect_i64(x0, y0, x1, y1, w[0] - rad, w[1] - rad, w[2] + rad, w[3] + rad))
            return true;
    }
    return false;
}

static bool seg_hits_any_ledge(const std::vector<std::array<i64, 5>>& ledges,
                               i64 x0, i64 y0, i64 x1, i64 y1, i64 rad, bool shot_or_dash) {
    if (x0 == x1 && y0 == y1) return false;
    auto ori = [](i64 ax, i64 ay, i64 bx, i64 by, i64 cx, i64 cy) {
        return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
    };
    const i64 r = imax(1LL, rad);
    const i64 r2 = r * r;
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
             (ori(x0, y0, x1, y1, lx, ly) >= 0 && ori(x0, y0, x1, y1, rx, ry) <= 0)))
            return true;
        if (std::min({d0, d1, NavGrid::seg_pt_dist2(x0, y0, x1, y1, lx, ly),
                      NavGrid::seg_pt_dist2(x0, y0, x1, y1, rx, ry)}) < r2)
            return true;
    }
    return false;
}

static bool seg_hits_circle(i64 x0, i64 y0, i64 x1, i64 y1, i64 cx, i64 cy, i64 r) {
    return NavGrid::seg_pt_dist2(x0, y0, x1, y1, cx, cy) < r * r;
}

// ============================================================
// Independent Sentry Turret AI (Defender Y-mirrored coords)
// ============================================================

struct TurretState {
    std::array<i64, 3> px{}, py{}, pt{{-1, -1, -1}};
    std::array<i64, 3> vx{}, vy{};
    i64 est_heading = 0;
    bool heading_init = false;
    i64 held_ticks = 0;
};

static TurretState g_turret;

int decide_turret(const turret::Observation& o) {
    auto& st = g_turret;
    if (!st.heading_init) {
        st.est_heading = norm_mdeg(atan2_mdeg(o.cart_y - o.y, o.cart_x - o.x));
        st.heading_init = true;
    }
    for (int i = 0; i < 3; ++i) {
        const auto& u = o.units[i];
        if (!u.visible || u.hp <= 0) {
            st.pt[i] = -1;
            st.vx[i] = st.vy[i] = 0;
            continue;
        }
        if (st.pt[i] >= 0 && o.t > st.pt[i] && o.t - st.pt[i] <= 4) {
            const i64 dt = o.t - st.pt[i];
            const i64 nvx = (u.x - st.px[i]) / dt;
            const i64 nvy = (u.y - st.py[i]) / dt;
            if (nvx * nvx + nvy * nvy <= 2600LL * 2600LL) {
                st.vx[i] = (st.vx[i] + nvx * 3) / 4;
                st.vy[i] = (st.vy[i] + nvy * 3) / 4;
            } else {
                st.vx[i] = st.vy[i] = 0;
            }
        } else {
            st.vx[i] = st.vy[i] = 0;
        }
        st.px[i] = u.x;
        st.py[i] = u.y;
        st.pt[i] = o.t;
    }

    const bool is_high = (o.burst == 3);
    const i64 proj_spd = is_high ? SENTRY_HIGH_SPEED : 2000;
    const i64 proj_rad = is_high ? SENTRY_HIGH_RADIUS : ENERGY_BOLT_RADIUS;
    constexpr i64 RANGE = 65000;
    constexpr i64 CART_BODY = 3700;

    auto line_clear = [&](i64 tx, i64 ty, bool check_cart) -> bool {
        if (seg_hits_any_wall(o.walls, o.x, o.y, tx, ty, proj_rad)) return false;
        if (seg_hits_any_ledge(o.ledges, o.x, o.y, tx, ty, proj_rad, true)) return false;
        if (check_cart && seg_hits_circle(o.x, o.y, tx, ty, o.cart_x, o.cart_y, CART_BODY + proj_rad))
            return false;
        return true;
    };

    int best_dir = turret::HOLD;
    bool best_fireable = false;
    bool best_clear = false;
    i64 best_score = std::numeric_limits<i64>::min() / 4;

    int best_pre_dir = turret::HOLD;
    i64 best_pre_score = std::numeric_limits<i64>::min() / 4;

    for (int i = 0; i < 3; ++i) {
        const auto& u = o.units[i];
        if (!u.visible || u.hp <= 0 || u.spawn) continue;
        const i64 ur = body_radius_val(u.body);
        const i64 cur_d = dist_i64(o.x, o.y, u.x, u.y);
        if (cur_d > RANGE + ur + 18000) continue;

        i64 px = u.x, py = u.y;
        const i64 damp = (u.stun > 0) ? 0 : (u.deflect > 0 ? 50 : 90);
        for (int it = 0; it < 3; ++it) {
            const i64 d = dist_i64(o.x, o.y, px, py);
            const i64 tof = imin(40LL, (d + proj_spd / 2) / proj_spd);
            px = u.x + st.vx[i] * tof * damp / 100;
            py = u.y + st.vy[i] * tof * damp / 100;
        }
        const i64 lead_d = dist_i64(o.x, o.y, px, py);
        const i64 dir = norm_mdeg(atan2_mdeg(py - o.y, px - o.x));
        const i64 cur_dir = norm_mdeg(atan2_mdeg(u.y - o.y, u.x - o.x));
        const bool in_range_now = (cur_d <= RANGE);
        const bool in_range_lead = (lead_d <= RANGE + ur);
        const bool clear_now = line_clear(u.x, u.y, !is_high);
        const bool clear_lead = line_clear(px, py, !is_high);

        i64 psc = 120000 - cur_d;
        if (u.hp <= (is_high ? 3500 : 2000)) psc += 35000;
        if (dist2_i64(u.x, u.y, o.cart_x, o.cart_y) <= 17000LL * 17000LL) psc += 28000;
        if (u.deflect == 0) psc += 18000;
        if (clear_now || clear_lead) psc += 25000;
        if (psc > best_pre_score) {
            best_pre_score = psc;
            best_pre_dir = int(clear_lead ? dir : cur_dir);
        }

        if (!in_range_now) continue;

        const i64 use_dir = (clear_lead && in_range_lead) ? dir : cur_dir;
        const bool clear = (clear_lead && in_range_lead) || clear_now;
        const bool bad_inv = (u.invulnerable > 2);
        const bool bad_def = (u.deflect > 1 && (!is_high || st.held_ticks < 6));
        const bool fireable = clear && !bad_inv && !bad_def && in_range_lead;

        i64 sc = 60000 - cur_d / 2;
        if (u.invulnerable > 0) sc -= 90000;
        if (u.deflect > 0) sc -= (is_high ? 35000 : 120000);
        if (u.stun > 0) sc += 35000;
        if (u.hp <= (is_high ? 2800 : 1200)) sc += 75000;
        else if (u.hp <= 4500) sc += 30000;
        if (dist2_i64(u.x, u.y, o.cart_x, o.cart_y) <= 16500LL * 16500LL) sc += 32000;
        if (u.body == BODY_SMALL) sc += 8000;
        if (u.main_weapon == WEP_STAFF) sc += 12000;
        if (u.main_weapon == WEP_SNIPER) sc += 10000;

        if (is_high) {
            const i64 ux = cos_mdeg(use_dir), uy = sin_mdeg(use_dir);
            const i64 ex = o.x + tdiv(RANGE * ux, TRIG_SCALE);
            const i64 ey = o.y + tdiv(RANGE * uy, TRIG_SCALE);
            int hits = 0;
            for (int j = 0; j < 3; ++j) {
                const auto& v = o.units[j];
                if (!v.visible || v.hp <= 0 || v.spawn || v.invulnerable > 1) continue;
                if (dist2_i64(o.x, o.y, v.x, v.y) > RANGE * RANGE) continue;
                const i64 vr = body_radius_val(v.body) + proj_rad;
                const i64 tof = imin(22LL, dist_i64(o.x, o.y, v.x, v.y) / proj_spd);
                const i64 vx = v.x + st.vx[j] * tof * 8 / 10;
                const i64 vy = v.y + st.vy[j] * tof * 8 / 10;
                if (seg_hits_circle(o.x, o.y, ex, ey, vx, vy, vr) && line_clear(vx, vy, false)) {
                    ++hits;
                    if (v.hp <= 2500) sc += 40000;
                }
            }
            if (hits >= 2) sc += 55000 * (hits - 1);
        }

        if (fireable && !best_fireable) {
            best_fireable = true; best_clear = true; best_score = sc; best_dir = int(use_dir);
        } else if (fireable == best_fireable) {
            if (clear && !best_clear) {
                best_clear = true; best_score = sc; best_dir = int(use_dir);
            } else if (clear == best_clear && sc > best_score) {
                best_score = sc; best_dir = int(use_dir);
            }
        }
    }

    int out = turret::HOLD;
    if (o.cooldown > 0) {
        st.held_ticks = 0;
        out = (best_dir != turret::HOLD) ? best_dir : best_pre_dir;
    } else if (best_fireable) {
        st.held_ticks = 0;
        out = best_dir;
    } else {
        ++st.held_ticks;
        // Pre-turn if we're far away from target angle (will not fire while |diff| > 10000)
        if (best_pre_dir != turret::HOLD && iabs(angle_diff_mdeg(st.est_heading, best_pre_dir)) > 16000) {
            out = best_pre_dir;
        } else {
            out = turret::HOLD;
        }
    }

    if (out >= 0) {
        const i64 ch = angle_diff_mdeg(st.est_heading, out);
        st.est_heading = norm_mdeg(st.est_heading + iclamp(ch, -10000, 10000));
    }
    return out;
}

// ============================================================
// Payload Character Bot v2
// ============================================================

constexpr bool USE_TURRET_AI = true;

struct PathGrid {
    static constexpr int CELL = 2500;
    static constexpr i64 OX = -100000;
    static constexpr i64 OY = -87500;
    static constexpr int NX = 81;
    static constexpr int NY = 71;

    uint8_t solid[NY][NX]{};
    uint8_t adj[NY][NX]{};

    static inline int to_ix(i64 x) { return int(iclamp((x - OX + CELL / 2) / CELL, 0, NX - 1)); }
    static inline int to_iy(i64 y) { return int(iclamp((y - OY + CELL / 2) / CELL, 0, NY - 1)); }
    static inline i64 to_x(int ix) { return OX + ix * CELL; }
    static inline i64 to_y(int iy) { return OY + iy * CELL; }

    static constexpr int DX[8] = {1, -1, 0, 0, 1, 1, -1, -1};
    static constexpr int DY[8] = {0, 0, 1, -1, 1, -1, 1, -1};

    void build(const Config& cfg, i64 rad,
               const std::vector<std::array<i64, 4>>& walls_v,
               const std::vector<std::array<i64, 5>>& ledges_v,
               const std::array<std::array<i64, 2>, 2>& towers) {
        const i64 r_wall = rad + 60;
        const i64 r_hex = rad + 80;
        for (int y = 0; y < NY; ++y) {
            for (int x = 0; x < NX; ++x) {
                const i64 wx = to_x(x), wy = to_y(y);
                bool blk = !NavGrid::inside_hex(cfg, wx, wy, r_hex);
                if (!blk) {
                    for (const auto& w : walls_v) {
                        if (wx >= w[0] - r_wall && wx <= w[2] + r_wall &&
                            wy >= w[1] - r_wall && wy <= w[3] + r_wall) { blk = true; break; }
                    }
                }
                if (!blk) {
                    for (const auto& wt : cfg.waters) {
                        if (wx >= wt.x0 - r_wall && wx <= wt.x1 + r_wall &&
                            wy >= wt.y0 - r_wall && wy <= wt.y1 + r_wall) { blk = true; break; }
                    }
                }
                if (!blk) {
                    for (int ti = 0; ti < 2; ++ti) {
                        if (dist2_i64(wx, wy, towers[ti][0], towers[ti][1]) < (1800 + r_wall) * (1800 + r_wall)) {
                            blk = true; break;
                        }
                    }
                }
                solid[y][x] = blk ? 1 : 0;
            }
        }
        for (int y = 0; y < NY; ++y) {
            for (int x = 0; x < NX; ++x) {
                uint8_t mask = 0;
                const i64 x0 = to_x(x), y0 = to_y(y);
                for (int k = 0; k < 8; ++k) {
                    const int nx = x + DX[k], ny = y + DY[k];
                    if (nx < 0 || nx >= NX || ny < 0 || ny >= NY) continue;
                    if (solid[ny][nx]) continue;
                    if (k >= 4 && (solid[y][nx] || solid[ny][x])) continue;
                    const i64 x1 = to_x(nx), y1 = to_y(ny);
                    if (seg_hits_any_wall(walls_v, x0, y0, x1, y1, r_wall)) continue;
                    if (seg_hits_any_ledge(ledges_v, x0, y0, x1, y1, rad + 20, false)) continue;
                    bool hit_t = false;
                    for (int ti = 0; ti < 2; ++ti) {
                        if (seg_hits_circle(x0, y0, x1, y1, towers[ti][0], towers[ti][1], 1800 + rad + 20)) {
                            hit_t = true; break;
                        }
                    }
                    if (hit_t) continue;
                    bool hit_wt = false;
                    for (const auto& wt : cfg.waters) {
                        if (seg_hits_rect_i64(x0, y0, x1, y1, wt.x0 - r_wall, wt.y0 - r_wall, wt.x1 + r_wall, wt.y1 + r_wall)) {
                            hit_wt = true; break;
                        }
                    }
                    if (hit_wt) continue;
                    mask |= uint8_t(1u << k);
                }
                adj[y][x] = mask;
            }
        }
    }

    int nearest_open(int ix, int iy) const {
        if (!solid[iy][ix]) return iy * NX + ix;
        int best = -1, bd = 999999;
        for (int r = 1; r <= 7 && best < 0; ++r) {
            for (int dy = -r; dy <= r; ++dy) {
                for (int dx = -r; dx <= r; ++dx) {
                    const int nx = ix + dx, ny = iy + dy;
                    if (nx < 0 || nx >= NX || ny < 0 || ny >= NY) continue;
                    if (!solid[ny][nx]) {
                        const int d = dx * dx + dy * dy;
                        if (d < bd) { bd = d; best = ny * NX + nx; }
                    }
                }
            }
        }
        return best;
    }

    struct DistField {
        int tx = -1, ty = -1;
        i64 built_t = -1000;
        std::array<int, NX * NY> d{};
    };

    void compute_field(DistField& f, i64 tx, i64 ty, i64 now_t) const {
        const int goal_idx = nearest_open(to_ix(tx), to_iy(ty));
        if (goal_idx < 0) return;
        f.tx = goal_idx % NX;
        f.ty = goal_idx / NX;
        f.built_t = now_t;
        f.d.fill(-1);
        static int q[NX * NY];
        int hd = 0, tl = 0;
        f.d[goal_idx] = 0;
        q[tl++] = goal_idx;
        while (hd < tl) {
            const int cur = q[hd++];
            const int cx = cur % NX, cy = cur / NX;
            const int nd = f.d[cur] + 1;
            const uint8_t m = adj[cy][cx];
            for (int k = 0; k < 8; ++k) {
                if (!(m & (1u << k))) continue;
                const int nx = cx + DX[k], ny = cy + DY[k];
                const int ni = ny * NX + nx;
                if (f.d[ni] >= 0) continue;
                f.d[ni] = nd;
                q[tl++] = ni;
            }
        }
    }

    int dist_at(const DistField& f, i64 sx, i64 sy) const {
        const int s = nearest_open(to_ix(sx), to_iy(sy));
        return s >= 0 ? f.d[s] : -1;
    }

    bool next_waypoint(const DistField& f, i64 sx, i64 sy, i64& wx, i64& wy) const {
        const int start = nearest_open(to_ix(sx), to_iy(sy));
        if (start < 0 || f.d[start] < 0) return false;
        if (f.d[start] == 0) {
            wx = to_x(f.tx); wy = to_y(f.ty);
            return true;
        }
        int cur = start;
        for (int step = 0; step < 2; ++step) {
            const int cx = cur % NX, cy = cur / NX;
            int best = cur, bv = f.d[cur];
            const uint8_t m = adj[cy][cx];
            for (int k = 0; k < 8; ++k) {
                if (!(m & (1u << k))) continue;
                const int nx = cx + DX[k], ny = cy + DY[k];
                const int ni = ny * NX + nx;
                if (f.d[ni] >= 0 && f.d[ni] < bv) { bv = f.d[ni]; best = ni; }
            }
            if (best == cur) break;
            cur = best;
        }
        wx = to_x(cur % NX);
        wy = to_y(cur / NX);
        return true;
    }
};

struct SalvoTrack {
    i64 impact_t = 0;
    i64 x = 0, y = 0, r = 25000;
};

struct RepairObs {
    int actor_vis = 0, pad = 0, elapsed = 0, total = 100;
};

struct SiteObs {
    int id = 0, kind = 0;
    i64 hp = 25000, ready = 0;
    int owner_vis = -1;
};

struct PendingCmd {
    i64 t = -100;
    i64 kind = ACT_NONE;
};

struct Bot {
    Config cfg;
    int team_idx = 0;
    int slot_in_team = 0;
    int abs_slot = 0;
    std::string active_mask;
    std::vector<std::array<i64, 4>> walls_v;
    std::vector<std::array<i64, 5>> ledges_v;
    std::vector<std::array<i64, 2>> track_v;
    std::vector<i64> track_arc;
    std::array<std::array<i64, 2>, 2> towers_v{};
    std::array<i64, 2> mortar_v{};
    i64 hp_x = 0, hp_y = 0, sp_x = 0, sp_y = 0;
    Loadout los[6]{};
    i64 unit_rad[6]{1000, 1000, 1000, 1000, 1000, 1000};
    i64 unit_spd[6]{500, 500, 500, 500, 500, 500};

    PathGrid pgrid;
    PathGrid::DistField field_target;

    std::array<i64, 6> pex{}, pey{}, pet{{-1, -1, -1, -1, -1, -1}};
    std::array<i64, 6> evx{}, evy{};

    std::vector<SalvoTrack> active_salvos;
    std::array<PendingCmd, 3> pending{};
    int pend_head = 0;
    i64 last_cart_prog = 0;
    i64 last_prog_change_t = 0;
    i64 stuck_t = 0;
    i64 last_self_x = 0, last_self_y = 0;
    i64 strafe_sign = 1;
    i64 last_out_msg = 0;

    int round_idx = 0;
    i64 prev_my_score = -1, prev_opp_score = -1;
    Loadout prev_los[6]{};

    // v6: double-Blade Large frontline + Medium Staff/Energy (16s Magic Trap stun + ranged poke/slow/tower chip!)
    Loadout choose_init_loadout() const {
        if (team_idx == 0) {
            if (slot_in_team == 0) return {BODY_LARGE, WEP_BLADE, WEP_BLADE, MOVE_DASH, DEF_GROWTH, ULT_BLESS, true};
            if (slot_in_team == 1) return {BODY_LARGE, WEP_BLADE, WEP_BLADE, MOVE_HASTE, DEF_SHIELD, ULT_DEATH, true};
            return {BODY_MEDIUM, WEP_STAFF, WEP_ENERGY, MOVE_DASH, DEF_DEFLECT, ULT_BLESS, true};
        } else {
            if (slot_in_team == 0) return {BODY_LARGE, WEP_BLADE, WEP_BLADE, MOVE_HASTE, DEF_GROWTH, ULT_DEATH, true};
            return {BODY_MEDIUM, WEP_STAFF, WEP_ENERGY, MOVE_DASH, DEF_DEFLECT, ULT_BLESS, true};
        }
    }

    // Track whether we already submitted an action of kind k within the 3-tick input delay window
    bool recently_sent(i64 t, i64 k) const {
        for (const auto& p : pending) {
            if (p.kind == k && p.t >= t - 3 && p.t < t) return true;
        }
        return false;
    }

    bool pending_non_move_weapon(i64 t) const {
        for (const auto& p : pending) {
            if (p.t >= t - 3 && p.t < t &&
                (p.kind == ACT_PRIMARY || p.kind == ACT_SECONDARY ||
                 p.kind == ACT_SKILL || p.kind == ACT_DEF_SKILL ||
                 p.kind == ACT_MOVE_SKILL || p.kind == ACT_ULT ||
                 p.kind == ACT_FACILITY_V3)) {
                return true;
            }
        }
        return false;
    }

    void record_cmd(i64 t, i64 kind) {
        pending[pend_head] = {t, kind};
        pend_head = (pend_head + 1) % 3;
    }

    void parse_map_ext(const std::vector<std::string>& map_ext) {
        walls_v.clear();
        for (const auto& w : cfg.walls) walls_v.push_back({w.x0, w.y0, w.x1, w.y1});
        hp_x = cfg.hp_item_x; hp_y = 0;
        sp_x = cfg.sp_item_x; sp_y = 0;
        for (size_t i = 0; i < map_ext.size(); ++i) {
            std::istringstream iss(map_ext[i]);
            std::string tag;
            iss >> tag;
            if (tag == "ITEM_POS") {
                iss >> hp_x >> hp_y >> sp_x >> sp_y;
            } else if (tag == "TRACK") {
                int n = 0; iss >> n;
                track_v.clear();
                for (int k = 0; k < n && i + 1 < map_ext.size(); ++k) {
                    std::istringstream ps(map_ext[++i]);
                    i64 x = 0, y = 0; ps >> x >> y;
                    track_v.push_back({x, y});
                }
                track_arc.clear();
                if (!track_v.empty()) {
                    track_arc.push_back(0);
                    for (size_t j = 1; j < track_v.size(); ++j) {
                        track_arc.push_back(track_arc.back() + dist_i64(track_v[j - 1][0], track_v[j - 1][1],
                                                                         track_v[j][0], track_v[j][1]));
                    }
                }
            } else if (tag == "LEDGE") {
                int n = 0; iss >> n;
                ledges_v.clear();
                for (int k = 0; k < n && i + 1 < map_ext.size(); ++k) {
                    std::istringstream ps(map_ext[++i]);
                    std::array<i64, 5> e{};
                    ps >> e[0] >> e[1] >> e[2] >> e[3] >> e[4];
                    ledges_v.push_back(e);
                }
            } else if (tag == "SITES") {
                int n = 0; iss >> n;
                for (int k = 0; k < n && i + 1 < map_ext.size(); ++k) {
                    std::istringstream ps(map_ext[++i]);
                    int id = 0, kind = 0; i64 x = 0, y = 0;
                    ps >> id >> x >> y >> kind;
                    if (id == 0 || id == 1) towers_v[id] = {x, y};
                    else if (id == 2) mortar_v = {x, y};
                }
            }
        }
    }

    std::pair<i64, i64> cart_point_at_progress(i64 prog) const {
        if (track_v.empty()) return {0, 0};
        if (track_arc.empty() || track_arc.back() <= 0) return {track_v[0][0], track_v[0][1]};
        const i64 p = iclamp(prog, 0LL, 1600LL);
        const i64 target = track_arc.back() * p / 1600;
        auto it = std::upper_bound(track_arc.begin(), track_arc.end(), target);
        if (it == track_arc.end()) return {track_v.back()[0], track_v.back()[1]};
        const size_t j = size_t(it - track_arc.begin());
        if (j == 0) return {track_v[0][0], track_v[0][1]};
        const i64 den = track_arc[j] - track_arc[j - 1];
        if (den <= 0) return {track_v[j][0], track_v[j][1]};
        const i64 num = target - track_arc[j - 1];
        return {track_v[j - 1][0] + (track_v[j][0] - track_v[j - 1][0]) * num / den,
                track_v[j - 1][1] + (track_v[j][1] - track_v[j - 1][1]) * num / den};
    }

    bool line_clear_shot(i64 x0, i64 y0, i64 x1, i64 y1, i64 rad,
                         i64 cart_x, i64 cart_y, bool check_cart,
                         const SiteObs sites[3], bool check_wrecks = true) const {
        if (seg_hits_any_wall(walls_v, x0, y0, x1, y1, rad)) return false;
        if (seg_hits_any_ledge(ledges_v, x0, y0, x1, y1, rad, true)) return false;
        if (check_cart && seg_hits_circle(x0, y0, x1, y1, cart_x, cart_y, 3700 + rad)) return false;
        if (check_wrecks) {
            for (int id = 0; id < 2; ++id) {
                if (sites[id].hp <= 0 && seg_hits_circle(x0, y0, x1, y1, towers_v[id][0], towers_v[id][1], 1800 + rad))
                    return false;
            }
        }
        return true;
    }

    bool line_clear_site(i64 x0, i64 y0, i64 x1, i64 y1, i64 rad,
                         i64 cart_x, i64 cart_y, bool check_cart, int ignore_id) const {
        if (seg_hits_any_wall(walls_v, x0, y0, x1, y1, rad)) return false;
        if (seg_hits_any_ledge(ledges_v, x0, y0, x1, y1, rad, true)) return false;
        if (check_cart && seg_hits_circle(x0, y0, x1, y1, cart_x, cart_y, 3700 + rad)) return false;
        for (int id = 0; id < 2; ++id) {
            if (id == ignore_id) continue;
            if (seg_hits_circle(x0, y0, x1, y1, towers_v[id][0], towers_v[id][1], 1800 + rad))
                return false;
        }
        return true;
    }

    bool can_interact_pad(const UnitObs& me, int pad_id) const {
        const i64 px = (pad_id == 2) ? mortar_v[0] : towers_v[pad_id][0];
        const i64 py = (pad_id == 2) ? mortar_v[1] : towers_v[pad_id][1];
        if (dist2_i64(me.x, me.y, px, py) > 5900LL * 5900LL) return false;
        if (seg_hits_any_ledge(ledges_v, me.x, me.y, px, py, 1, false)) return false;
        if (seg_hits_any_wall(walls_v, me.x, me.y, px, py, 1)) return false;
        return true;
    }

    bool move_step_legal(i64 x0, i64 y0, i64 x1, i64 y1, i64 rad,
                         i64 cart_x, i64 cart_y, bool allow_water, bool is_dash) const {
        if (!NavGrid::inside_hex(cfg, x1, y1, rad + 20)) return false;
        if (seg_hits_any_wall(walls_v, x0, y0, x1, y1, rad)) return false;
        if (seg_hits_any_ledge(ledges_v, x0, y0, x1, y1, rad, is_dash)) return false;
        if (seg_hits_circle(x0, y0, x1, y1, cart_x, cart_y, 3700 + rad)) return false;
        for (int id = 0; id < 2; ++id) {
            if (seg_hits_circle(x0, y0, x1, y1, towers_v[id][0], towers_v[id][1], 1800 + rad))
                return false;
        }
        if (!allow_water) {
            for (const auto& wt : cfg.waters) {
                if (seg_hits_rect_i64(x0, y0, x1, y1, wt.x0 - rad, wt.y0 - rad, wt.x1 + rad, wt.y1 + rad))
                    return false;
            }
        }
        return true;
    }

    bool move_point_legal(i64 x, i64 y, i64 rad, i64 cart_x, i64 cart_y, bool allow_water) const {
        if (!NavGrid::inside_hex(cfg, x, y, rad + 20)) return false;
        for (const auto& w : walls_v) {
            if (x >= w[0] - rad && x <= w[2] + rad && y >= w[1] - rad && y <= w[3] + rad) return false;
        }
        if (!allow_water) {
            for (const auto& wt : cfg.waters) {
                if (x >= wt.x0 - rad && x <= wt.x1 + rad && y >= wt.y0 - rad && y <= wt.y1 + rad) return false;
            }
        }
        if (dist2_i64(x, y, cart_x, cart_y) < (3700 + rad) * (3700 + rad)) return false;
        for (int id = 0; id < 2; ++id) {
            if (dist2_i64(x, y, towers_v[id][0], towers_v[id][1]) < (1800 + rad) * (1800 + rad)) return false;
        }
        return true;
    }

    i64 steer_dir(const UnitObs& me, i64 desired_dir, i64 cart_x, i64 cart_y,
                  const std::vector<ProjObs>& projs, i64 now_t, bool ignore_proj = false) const {
        const i64 rad = unit_rad[0];
        const i64 step_len = imax(1200LL, unit_spd[0] * 3);
        i64 best_dir = norm_mdeg(desired_dir);
        i64 best_sc = std::numeric_limits<i64>::min() / 4;
        const i64 dx_d = cos_mdeg(desired_dir), dy_d = sin_mdeg(desired_dir);

        static const int OFFSETS[] = {0, 15000, -15000, 30000, -30000, 45000, -45000,
                                      60000, -60000, 75000, -75000, 90000, -90000,
                                      110000, -110000, 135000, -135000, 160000, -160000};
        for (int off : OFFSETS) {
            const i64 a = norm_mdeg(desired_dir + off);
            const i64 nx = me.x + tdiv(step_len * cos_mdeg(a), TRIG_SCALE);
            const i64 ny = me.y + tdiv(step_len * sin_mdeg(a), TRIG_SCALE);
            if (!move_step_legal(me.x, me.y, nx, ny, rad, cart_x, cart_y, false, false)) continue;

            i64 sc = (cos_mdeg(a) * dx_d + sin_mdeg(a) * dy_d) / 10000;
            sc -= iabs(off) / 30;

            if (!ignore_proj) {
                for (const auto& pr : projs) {
                    if (pr.team == me.team) continue;
                    const i64 px1 = pr.x + pr.vx * 8, py1 = pr.y + pr.vy * 8;
                    const i64 hit_r = rad + pr.radius + 450;
                    const i64 d2_now = NavGrid::seg_pt_dist2(pr.x, pr.y, px1, py1, me.x, me.y);
                    const i64 d2_nxt = NavGrid::seg_pt_dist2(pr.x, pr.y, px1, py1, nx, ny);
                    if (d2_nxt < hit_r * hit_r && d2_nxt <= d2_now) sc -= 16000;
                }
            }
            for (const auto& sv : active_salvos) {
                if (sv.impact_t <= now_t) continue;
                const i64 d_now = dist_i64(me.x, me.y, sv.x, sv.y);
                const i64 d_nxt = dist_i64(nx, ny, sv.x, sv.y);
                if (d_nxt < sv.r + rad + 500 && sv.impact_t - now_t <= 45 && d_nxt < d_now) sc -= 12000;
            }
            if (sc > best_sc) { best_sc = sc; best_dir = a; }
        }
        return best_dir;
    }

    i64 nav_to(const UnitObs& me, i64 tx, i64 ty, i64 cart_x, i64 cart_y,
               const std::vector<ProjObs>& projs, i64 now_t) {
        const i64 d = dist_i64(me.x, me.y, tx, ty);
        const i64 direct = atan2_mdeg(ty - me.y, tx - me.x);
        const bool ignore_p = (stuck_t >= 4);
        if (d <= 32000 && move_step_legal(me.x, me.y, tx, ty, unit_rad[0], cart_x, cart_y, false, false)) {
            return steer_dir(me, direct, cart_x, cart_y, projs, now_t, ignore_p);
        }
        const int tix = PathGrid::to_ix(tx), tiy = PathGrid::to_iy(ty);
        if (field_target.built_t < 0 ||
            std::abs(tix - field_target.tx) > 1 ||
            std::abs(tiy - field_target.ty) > 1 ||
            now_t - field_target.built_t > 20) {
            pgrid.compute_field(field_target, tx, ty, now_t);
        }
        i64 wx = tx, wy = ty;
        if (pgrid.next_waypoint(field_target, me.x, me.y, wx, wy)) {
            const i64 wd = atan2_mdeg(wy - me.y, wx - me.x);
            return steer_dir(me, wd, cart_x, cart_y, projs, now_t, ignore_p);
        }
        return steer_dir(me, direct, cart_x, cart_y, projs, now_t, ignore_p);
    }

    i64 lead_angle(const UnitObs& me, const UnitObs& tg, i64 speed, i64 damp_pct = 80) const {
        i64 px = tg.x, py = tg.y;
        const i64 damp = (tg.stun_t > 0) ? 0 : damp_pct;
        for (int it = 0; it < 3; ++it) {
            const i64 d = dist_i64(me.x, me.y, px, py);
            const i64 tof = imin(32LL, 3 + (d + speed / 2) / speed);
            px = tg.x + evx[tg.vis_slot] * tof * damp / 100;
            py = tg.y + evy[tg.vis_slot] * tof * damp / 100;
        }
        return norm_mdeg(atan2_mdeg(py - me.y, px - me.x));
    }

    bool can_attack(const UnitObs& me, i64 t) const {
        return me.stun_t == 0 && me.recovery_t == 0 && !pending_non_move_weapon(t);
    }
    bool weapon_ready_main(const UnitObs& me, i64 t) const {
        return can_attack(me, t) && me.cd_main == 0 && me.cd_gcd == 0 && !recently_sent(t, ACT_PRIMARY);
    }
    bool weapon_ready_sub(const UnitObs& me, i64 t) const {
        return can_attack(me, t) && me.cd_sub == 0 && me.cd_gcd == 0 && !recently_sent(t, ACT_SECONDARY);
    }
    bool is_active_seat(int vis_slot) const {
        return vis_slot >= 0 && vis_slot < int(active_mask.size()) && active_mask[size_t(vis_slot)] == '1';
    }

    bool threat_proj(const UnitObs& me, const std::vector<ProjObs>& projs,
                     i64& dodge_dir, bool& should_deflect, i64& threat_dir, int& threat_kind) const {
        const i64 rad = unit_rad[0];
        i64 min_t = 999999;
        bool found = false;
        dodge_dir = 0; should_deflect = false; threat_dir = 0; threat_kind = -1;
        for (const auto& pr : projs) {
            if (pr.team == me.team) continue;
            const i64 spd = isqrt(pr.vx * pr.vx + pr.vy * pr.vy);
            if (spd <= 0) continue;
            const i64 rx = me.x - pr.x, ry = me.y - pr.y;
            const i64 proj_along = (rx * pr.vx + ry * pr.vy) / spd;
            if (proj_along < -rad - pr.radius) continue;
            const i64 max_look = (pr.kind == 3) ? 28000 : imax(13000LL, spd * 10);
            if (proj_along > max_look) continue;
            const i64 perp = iabs(rx * pr.vy - ry * pr.vx) / spd;
            const i64 hit_r = rad + pr.radius + 320;
            if (perp > hit_r) continue;
            const i64 eta = proj_along / spd;
            if (eta < min_t) {
                min_t = eta; found = true;
                threat_kind = pr.kind;
                threat_dir = norm_mdeg(atan2_mdeg(-pr.vy, -pr.vx));
                const i64 cross = rx * pr.vy - ry * pr.vx;
                dodge_dir = norm_mdeg(atan2_mdeg(pr.vy, pr.vx) + (cross <= 0 ? 90000 : -90000));
                if (pr.kind != 3 &&
                    ((pr.kind == 1 || pr.kind == 2 || pr.kind == 5) && eta <= 9 ||
                     (pr.kind == 4 && eta <= 7) ||
                     (pr.kind == 0 && eta <= 6 && me.hp <= 4500))) {
                    should_deflect = true;
                }
            }
        }
        return found;
    }

    bool enemy_aiming_at_me(const UnitObs& me, const UnitObs u[6], i64& threat_dir, bool& is_sniper) const {
        for (int i = 3; i < 6; ++i) {
            if (!is_active_seat(i) || !u[i].visible || !u[i].alive) continue;
            const auto& e = u[i];
            if (e.windup_t > 0 && e.windup_t <= 6 && (e.windup_kind == 3 || e.windup_kind == 4 || e.windup_kind == 9)) {
                const i64 a = atan2_mdeg(me.y - e.y, me.x - e.x);
                if (iabs(angle_diff_mdeg(e.windup_arg0, a)) <= 12000 &&
                    dist2_i64(me.x, me.y, e.x, e.y) <= 82000LL * 82000LL) {
                    threat_dir = norm_mdeg(atan2_mdeg(e.y - me.y, e.x - me.x));
                    is_sniper = true;
                    return true;
                }
            }
            if (e.windup_t > 0 && e.windup_t <= 5 && (e.windup_kind == 1 || e.windup_kind == 2) &&
                dist2_i64(me.x, me.y, e.x, e.y) <= 9000LL * 9000LL) {
                threat_dir = norm_mdeg(atan2_mdeg(e.y - me.y, e.x - me.x));
                is_sniper = true; // reuse flag to trigger DEF_DEFLECT against Empower Blade!
                return true;
            }
            if (e.laser_t > 0) {
                const i64 a = atan2_mdeg(me.y - e.y, me.x - e.x);
                if (iabs(angle_diff_mdeg(e.dir, a)) <= 6000) {
                    threat_dir = norm_mdeg(atan2_mdeg(e.y - me.y, e.x - me.x));
                    is_sniper = false;
                    return true;
                }
            }
        }
        return false;
    }

    bool pick_mortar_target(i64 now_t, i64 cart_x, i64 cart_y, i64 cart_prog,
                            const UnitObs u[6], const std::vector<RepairObs>& repairs,
                            i64& tx, i64& ty) const {
        const bool cart_stalled = (now_t - last_prog_change_t >= 20);
        if (team_idx == 1) {
            // Defender: bomb cart (lead forward if moving!) or enemy cluster
            i64 lead_prog = cart_stalled ? cart_prog : imin(1600LL, cart_prog + 55);
            auto cp = cart_point_at_progress(lead_prog);
            i64 best_x = cp.first, best_y = cp.second;
            i64 best_sc = 50;
            for (int i = 3; i < 6; ++i) {
                if (!is_active_seat(i) || !u[i].visible || !u[i].alive) continue;
                const i64 d = dist_i64(u[i].x, u[i].y, best_x, best_y);
                if (d <= 24000) best_sc += 45 + (24000 - d) / 700;
            }
            for (int i = 0; i < 2; ++i) {
                if (is_active_seat(i) && u[i].alive && dist2_i64(u[i].x, u[i].y, best_x, best_y) <= 16000LL * 16000LL)
                    best_sc -= 20;
            }
            // Also check directly on cart
            {
                i64 sc = 55;
                for (int i = 3; i < 6; ++i) {
                    if (!is_active_seat(i) || !u[i].visible || !u[i].alive) continue;
                    const i64 d = dist_i64(u[i].x, u[i].y, cart_x, cart_y);
                    if (d <= 23000) sc += 50 + (23000 - d) / 600;
                }
                for (int i = 0; i < 2; ++i) {
                    if (is_active_seat(i) && u[i].alive && dist2_i64(u[i].x, u[i].y, cart_x, cart_y) <= 15000LL * 15000LL)
                        sc -= 25;
                }
                if (sc > best_sc) { best_sc = sc; best_x = cart_x; best_y = cart_y; }
            }
            for (const auto& r : repairs) {
                if (r.actor_vis >= 3 && u[r.actor_vis].visible && u[r.actor_vis].alive) {
                    best_x = u[r.actor_vis].x; best_y = u[r.actor_vis].y; best_sc = 250;
                }
            }
            tx = best_x; ty = best_y;
            return best_sc > 0 && NavGrid::inside_hex(cfg, tx, ty, 0);
        } else {
            // Attacker: bomb defenders away from cart, OR even near cart if stalled and 2 defenders stacked!
            i64 best_sc = 70;
            bool ok = false;
            for (int i = 3; i < 6; ++i) {
                if (!is_active_seat(i) || !u[i].visible || !u[i].alive) continue;
                i64 cx = u[i].x, cy = u[i].y;
                if (!cart_stalled && dist2_i64(cx, cy, cart_x, cart_y) <= 25500LL * 25500LL) {
                    const i64 a = atan2_mdeg(cy - cart_y, cx - cart_x);
                    const i64 nx = cart_x + tdiv(27000 * cos_mdeg(a), TRIG_SCALE);
                    const i64 ny = cart_y + tdiv(27000 * sin_mdeg(a), TRIG_SCALE);
                    if (NavGrid::inside_hex(cfg, nx, ny, 0) &&
                        dist2_i64(nx, ny, u[i].x, u[i].y) <= 18000LL * 18000LL) {
                        cx = nx; cy = ny;
                    } else continue;
                }
                i64 sc = 0;
                for (int j = 3; j < 6; ++j) {
                    if (!is_active_seat(j) || !u[j].visible || !u[j].alive) continue;
                    const i64 d = dist_i64(u[j].x, u[j].y, cx, cy);
                    if (d <= 22000) sc += 80 + (22000 - d) / 400;
                }
                for (int j = 0; j < 3; ++j) {
                    if (is_active_seat(j) && u[j].alive && dist2_i64(u[j].x, u[j].y, cx, cy) <= 18000LL * 18000LL)
                        sc -= 80;
                }
                if (sc > best_sc && NavGrid::inside_hex(cfg, cx, cy, 0)) {
                    best_sc = sc; tx = cx; ty = cy; ok = true;
                }
            }
            return ok;
        }
    }

    Action decide(i64 t, const UnitObs u[6], const std::vector<ProjObs>& projs,
                  i64 cart_x, i64 cart_y, i64 cart_prog, i64 cart_slow_t,
                  const SiteObs sites[3], const std::vector<RepairObs>& repairs,
                  int hp_on, i64 hp_tmr, int sp_on, i64 sp_tmr) {
        (void)cart_slow_t; (void)hp_tmr; (void)sp_tmr;
        const UnitObs& me = u[0];
        if (!me.alive) {
            stuck_t = 0;
            return {ACT_NONE, 0, 0, 0, 0};
        }

        if (cart_prog != last_cart_prog) {
            last_cart_prog = cart_prog;
            last_prog_change_t = t;
        }

        // Update enemy velocities
        for (int i = 3; i < 6; ++i) {
            if (!is_active_seat(i) || !u[i].visible || !u[i].alive) {
                pet[i] = -1; evx[i] = evy[i] = 0;
                continue;
            }
            if (pet[i] >= 0 && t > pet[i] && t - pet[i] <= 4) {
                const i64 dt = t - pet[i];
                const i64 nvx = (u[i].x - pex[i]) / dt;
                const i64 nvy = (u[i].y - pey[i]) / dt;
                if (nvx * nvx + nvy * nvy <= 2600LL * 2600LL) {
                    evx[i] = (evx[i] + nvx * 3) / 4;
                    evy[i] = (evy[i] + nvy * 3) / 4;
                } else {
                    evx[i] = evy[i] = 0;
                }
            } else {
                evx[i] = evy[i] = 0;
            }
            pex[i] = u[i].x; pey[i] = u[i].y; pet[i] = t;
        }

        active_salvos.erase(std::remove_if(active_salvos.begin(), active_salvos.end(),
                            [&](const SalvoTrack& s) { return s.impact_t <= t; }), active_salvos.end());

        if (me.x == last_self_x && me.y == last_self_y && me.windup_t == 0 && me.laser_t == 0) ++stuck_t;
        else stuck_t = 0;
        last_self_x = me.x; last_self_y = me.y;
        if (t % 30 == 0) strafe_sign = -strafe_sign;

        const i64 my_rad = unit_rad[0];
        const i64 my_spd = unit_spd[0];
        const i64 cart_d = dist_i64(me.x, me.y, cart_x, cart_y);

        // 0) Active laser steering
        if (me.laser_t > 0) {
            i64 best_ang = me.dir, best_sc = -1000000000LL;
            for (int i = 3; i < 6; ++i) {
                if (!is_active_seat(i) || !u[i].visible || !u[i].alive) continue;
                const i64 a = atan2_mdeg(u[i].y - me.y, u[i].x - me.x);
                const i64 df = iabs(angle_diff_mdeg(me.dir, a));
                const i64 sc = 100000 - df - dist_i64(me.x, me.y, u[i].x, u[i].y) / 10;
                if (sc > best_sc) { best_sc = sc; best_ang = a; }
            }
            if (team_idx == 0) {
                for (int id = 0; id < 2; ++id) {
                    if (sites[id].hp > 0 && sites[id].owner_vis >= 0) {
                        const i64 a = atan2_mdeg(towers_v[id][1] - me.y, towers_v[id][0] - me.x);
                        const i64 df = iabs(angle_diff_mdeg(me.dir, a));
                        if (df < 15000 && 98000 - df > best_sc) { best_sc = 98000 - df; best_ang = a; }
                    }
                }
            }
            return {ACT_ULT, norm_mdeg(best_ang), 0, 0, 0};
        }

        // 1) Active windups (never accidentally cancel)
        if (me.windup_t > 0) {
            if (me.windup_kind == 3 || me.windup_kind == 4) {
                const i64 act_kind = (me.windup_kind == 3) ? ACT_PRIMARY : ACT_SECONDARY;
                const i64 exec_c = 16 - me.windup_t + 3;
                const i64 cur_r = (exec_c >= 8) ? (48000 + 4000 * imin(8LL, exec_c - 8)) : 80000;
                int tgt = -1;
                i64 best_sc = -1, aim = me.windup_arg0;
                for (int i = 3; i < 6; ++i) {
                    if (!is_active_seat(i) || !u[i].visible || !u[i].alive) continue;
                    const i64 d = dist_i64(me.x, me.y, u[i].x, u[i].y);
                    if (d > cur_r) continue;
                    if (!line_clear_shot(me.x, me.y, u[i].x, u[i].y, 400, cart_x, cart_y, true, sites)) continue;
                    i64 sc = 100000 - d / 2;
                    for (const auto& r : repairs) if (r.actor_vis == i) sc += 50000;
                    if (u[i].hp <= 3500) sc += 45000;
                    if (u[i].deflect_t > 0) sc -= 60000;
                    if (sc > best_sc) { best_sc = sc; tgt = i; aim = lead_angle(me, u[i], 4200, 65); }
                }
                if (tgt < 0 && team_idx == 0) {
                    for (int id = 0; id < 2; ++id) {
                        if (sites[id].hp <= 0) continue;
                        const i64 d = dist_i64(me.x, me.y, towers_v[id][0], towers_v[id][1]);
                        if (d > cur_r + 1800) continue;
                        if (!line_clear_site(me.x, me.y, towers_v[id][0], towers_v[id][1], 400, cart_x, cart_y, true, id)) continue;
                        aim = norm_mdeg(atan2_mdeg(towers_v[id][1] - me.y, towers_v[id][0] - me.x));
                        tgt = 10 + id;
                        break;
                    }
                }
                i64 fire_early = 0;
                if (tgt >= 0 && tgt < 6 && me.windup_t <= 11 && me.windup_t >= 4) {
                    const i64 est = 2100 + 175 * imin(8LL, imax(0LL, exec_c - 8));
                    bool rep = false;
                    for (const auto& r : repairs) if (r.actor_vis == tgt) rep = true;
                    if (iabs(angle_diff_mdeg(me.windup_arg0, aim)) <= 10000 &&
                        (u[tgt].hp <= est || rep || me.double_ready_t > 0)) {
                        fire_early = 1;
                    }
                }
                return {act_kind, aim, fire_early, 0, 0};
            }
            if (me.windup_kind == 9) {
                i64 aim = me.windup_arg0, best_sc = -1;
                for (int i = 3; i < 6; ++i) {
                    if (!is_active_seat(i) || !u[i].visible || !u[i].alive) continue;
                    const i64 d = dist_i64(me.x, me.y, u[i].x, u[i].y);
                    if (d > 80000 || !line_clear_shot(me.x, me.y, u[i].x, u[i].y, 400, cart_x, cart_y, false, sites)) continue;
                    i64 sc = 100000 - d / 2 + (u[i].deflect_t > 0 ? 10000 : 0) + (u[i].hp <= 3000 ? 40000 : 0);
                    if (sc > best_sc) { best_sc = sc; aim = lead_angle(me, u[i], 4500, 65); }
                }
                if (best_sc < 0 && team_idx == 0) {
                    for (int id = 0; id < 2; ++id) {
                        if (sites[id].hp > 0 && dist2_i64(me.x, me.y, towers_v[id][0], towers_v[id][1]) <= 80000LL * 80000LL) {
                            aim = norm_mdeg(atan2_mdeg(towers_v[id][1] - me.y, towers_v[id][0] - me.x));
                            best_sc = 10;
                            break;
                        }
                    }
                }
                // Remember 3-tick delay: windup_t==5 or 4 executes at rem==2 or 1 (early fire window!)
                const i64 fire_early = (best_sc > 0 && (me.windup_t == 5 || me.windup_t == 4)) ? 1 : 0;
                return {ACT_PRIMARY, aim, fire_early, 0, 0};
            }
            if (me.windup_kind == 1 || me.windup_kind == 2) {
                const i64 act_kind = (me.windup_kind == 1) ? ACT_PRIMARY : ACT_SECONDARY;
                i64 best_d = 999999, dir = me.windup_arg0;
                for (int i = 3; i < 6; ++i) {
                    if (!is_active_seat(i) || !u[i].visible || !u[i].alive) continue;
                    const i64 d = dist_i64(me.x, me.y, u[i].x, u[i].y);
                    if (d < best_d) { best_d = d; dir = atan2_mdeg(u[i].y - me.y, u[i].x - me.x); }
                }
                if (best_d > 10000 && team_idx == 0) {
                    for (int id = 0; id < 2; ++id) {
                        if (sites[id].hp > 0) {
                            const i64 d = dist_i64(me.x, me.y, towers_v[id][0], towers_v[id][1]);
                            if (d < best_d) { best_d = d; dir = atan2_mdeg(towers_v[id][1] - me.y, towers_v[id][0] - me.x); }
                        }
                    }
                }
                return {act_kind, norm_mdeg(dir), 1000, 0, 0};
            }
            if (me.windup_kind == 6) return {ACT_ULT, me.windup_arg0, 0, 0, 0};
            return {ACT_NONE, 0, 0, 0, 0};
        }

        // 2) Mortar danger escape (skip if invulnerable or last-second defense stall at 1500+!)
        bool in_mortar_danger = false;
        i64 mortar_esc_dir = 0;
        const bool desperate_hold = (team_idx == 1 && cart_prog >= 1480 && cart_d <= 15500);
        if (!desperate_hold) {
            for (const auto& sv : active_salvos) {
                const i64 rem = sv.impact_t - t;
                if (rem <= 0) continue;
                const i64 d = dist_i64(me.x, me.y, sv.x, sv.y);
                if (d < sv.r + my_rad + 500) {
                    const i64 dist_out = (sv.r + my_rad + 700) - d;
                    const i64 move_spd = imax(200LL, my_spd * (me.slow_t > 0 ? 7 : 10) / 10);
                    const i64 need = (dist_out + move_spd - 1) / move_spd + 5;
                    if (rem <= need + 6 && me.invuln_t < rem) {
                        in_mortar_danger = true;
                        mortar_esc_dir = (d > 50) ? norm_mdeg(atan2_mdeg(me.y - sv.y, me.x - sv.x)) : 90000;
                        if (rem <= 14 && me.cd_move == 0 && !recently_sent(t, ACT_MOVE_SKILL) &&
                            los[0].move_s == MOVE_DASH && d < 18000 && me.hp < 13000) {
                            return {ACT_MOVE_SKILL, steer_dir(me, mortar_esc_dir, cart_x, cart_y, projs, t, true), 0, 0, 0};
                        }
                        break;
                    }
                }
            }
        }
        if (in_mortar_danger && me.invuln_t == 0 && me.bless_t == 0) {
            return {ACT_MOVE, steer_dir(me, mortar_esc_dir, cart_x, cart_y, projs, t, true), 1000, 0, 0};
        }

        // 2b) Dodge visible enemy Magic Trap windup (windup_kind==5, radius 3200, 10t warn, 2s stun!)
        if (me.unstop_t == 0 && me.invuln_t == 0 && !desperate_hold) {
            for (int i = 3; i < 6; ++i) {
                if (!is_active_seat(i) || !u[i].visible || !u[i].alive) continue;
                if (u[i].windup_kind == 5 && u[i].windup_t > 0 && u[i].windup_t <= 10) {
                    const i64 tx = u[i].windup_arg0, ty = u[i].windup_arg1;
                    const i64 d = dist_i64(me.x, me.y, tx, ty);
                    if (d <= 3200 + my_rad + 350) {
                        const i64 esc_a = (d > 20) ? norm_mdeg(atan2_mdeg(me.y - ty, me.x - tx)) : 90000;
                        return {ACT_MOVE, steer_dir(me, esc_a, cart_x, cart_y, projs, t, true), 1000, 0, 0};
                    }
                }
            }
        }

        // 3) Check urgent projectile / enemy sniper threat
        i64 dodge_dir = 0, threat_dir = 0;
        bool want_deflect = false, is_sniper_warn = false;
        int t_kind = -1;
        const bool has_proj = threat_proj(me, projs, dodge_dir, want_deflect, threat_dir, t_kind);
        const bool has_windup = enemy_aiming_at_me(me, u, threat_dir, is_sniper_warn);

        // Scan enemies
        int nearest_e = -1;
        i64 nearest_ed = 999999;
        int vis_enemies = 0;
        for (int i = 3; i < 6; ++i) {
            if (!is_active_seat(i) || !u[i].visible || !u[i].alive) continue;
            ++vis_enemies;
            const i64 d = dist_i64(me.x, me.y, u[i].x, u[i].y);
            if (d < nearest_ed) { nearest_ed = d; nearest_e = i; }
        }

        // Detect incoming Death Mark targeting self or any ally (vis 0..2)
        int dm_target = -1;
        for (const auto& pr : projs) {
            if (pr.kind == 3 && pr.target_slot >= 0 && pr.target_slot < 3 && u[pr.target_slot].alive) {
                dm_target = pr.target_slot;
                break;
            }
        }

        // Defensive skills (respect 3-tick pending queue!)
        if (me.cd_def == 0 && me.recovery_t == 0 && me.stun_t == 0 && !recently_sent(t, ACT_DEF_SKILL)) {
            if ((has_proj && want_deflect) || (has_windup && is_sniper_warn)) {
                if (los[0].def_s == DEF_DEFLECT) return {ACT_DEF_SKILL, norm_mdeg(threat_dir), 0, 0, 0};
                if (los[0].def_s == DEF_SHIELD && me.shield == 0) return {ACT_DEF_SKILL, 0, 0, 0, 0};
            }
            if (los[0].def_s == DEF_GROWTH && me.hp < me.max_hp * 86 / 100 && (nearest_ed < 62000 || in_mortar_danger)) {
                return {ACT_DEF_SKILL, 0, 0, 0, 0};
            }
            if (los[0].def_s == DEF_SHIELD) {
                if (dm_target == 0 && me.shield == 0) return {ACT_DEF_SKILL, 0, 0, 0, 0};
                if (dm_target > 0 && is_active_seat(dm_target) && u[dm_target].shield == 0 &&
                    dist2_i64(me.x, me.y, u[dm_target].x, u[dm_target].y) <= 16000LL * 16000LL) {
                    return {ACT_DEF_SKILL, dm_target, 0, 0, 0};
                }
                if (me.shield == 0 && (nearest_ed < 32000 || (me.hp < me.max_hp * 85 / 100 && (nearest_ed < 56000 || in_mortar_danger)))) {
                    return {ACT_DEF_SKILL, 0, 0, 0, 0};
                }
                for (int i = 1; i < 3; ++i) {
                    if (!is_active_seat(i) || !u[i].alive) continue;
                    if (u[i].hp < u[i].max_hp * 70 / 100 && u[i].shield == 0 &&
                        dist2_i64(me.x, me.y, u[i].x, u[i].y) <= 16000LL * 16000LL) {
                        return {ACT_DEF_SKILL, i, 0, 0, 0};
                    }
                }
            }
        }

        // Keep deflect shield FACING incoming projectile / sniper / blade without leaving cart!
        if (me.deflect_t > 0 && (has_proj || has_windup)) {
            return {ACT_MOVE, norm_mdeg(threat_dir), 1, 0, 0};
        }

        // Dodge lethal / sniper / high-energy bolts (don't blindly abandon spawn-haste rush for weak bolts!)
        const bool rushing_t1 = (team_idx == 1 && sites[0].hp > 0 && sites[0].owner_vis < 0 && slot_in_team == 0);
        if (!rushing_t1 && has_proj && (t_kind == 1 || t_kind == 2 || t_kind == 4 || t_kind == 5 || me.hp < 3200)) {
            return {ACT_MOVE, steer_dir(me, dodge_dir, cart_x, cart_y, projs, t, true), 1000, 0, 0};
        }

        // 4) Ults (respect 3-tick pending queue!)
        if (me.sp >= 10000 && me.stun_t == 0 && me.recovery_t == 0 && !recently_sent(t, ACT_ULT)) {
            if (los[0].ult_s == ULT_DEATH) {
                int dt = -1;
                i64 bsc = -1;
                for (int i = 3; i < 6; ++i) {
                    if (!is_active_seat(i) || !u[i].visible || !u[i].alive) continue;
                    if (u[i].ult_target_cd[ULT_DEATH] > 0 || u[i].invuln_t > 0 || u[i].bless_t > 0) continue;
                    if (dist2_i64(me.x, me.y, u[i].x, u[i].y) > 79000LL * 79000LL) continue;
                    i64 sc = 15000 - u[i].hp;
                    if (u[i].hp <= 13000) sc += 20000;
                    if (los[i].move_s == MOVE_STEALTH) sc -= 12000;
                    if (dist2_i64(u[i].x, u[i].y, cart_x, cart_y) <= 20000LL * 20000LL) sc += 8000;
                    if (sc > bsc) { bsc = sc; dt = i; }
                }
                if (dt >= 0) return {ACT_ULT, dt, 0, 0, 0};
            } else if (los[0].ult_s == ULT_BLESS) {
                int bt = -1;
                if (dm_target >= 0 && u[dm_target].ult_target_cd[ULT_BLESS] == 0 &&
                    dist2_i64(me.x, me.y, u[dm_target].x, u[dm_target].y) <= 60000LL * 60000LL) {
                    bt = dm_target;
                }
                i64 worst_pct = 101;
                if (bt < 0) for (int i = 0; i < 3; ++i) {
                    if (!is_active_seat(i) || !u[i].alive) continue;
                    if (u[i].ult_target_cd[ULT_BLESS] > 0) continue;
                    if (dist2_i64(me.x, me.y, u[i].x, u[i].y) > 60000LL * 60000LL) continue;
                    const i64 pct = u[i].hp * 100 / imax(1LL, u[i].max_hp);
                    if (pct < 55 && pct < worst_pct) { worst_pct = pct; bt = i; }
                }
                if (bt >= 0 && (dm_target >= 0 || vis_enemies >= 1)) return {ACT_ULT, bt, 0, 0, 0};
            } else if (los[0].ult_s == ULT_PHANTOM) {
                int pt = -1;
                i64 bsc = -1;
                for (int i = 3; i < 6; ++i) {
                    if (!is_active_seat(i) || !u[i].visible || !u[i].alive) continue;
                    if (u[i].ult_target_cd[ULT_PHANTOM] > 0 || u[i].unstop_t > 0) continue;
                    if (dist2_i64(me.x, me.y, u[i].x, u[i].y) > 58000LL * 58000LL) continue;
                    i64 sc = 10000 - u[i].hp / 2;
                    for (const auto& r : repairs) if (r.actor_vis == i) sc += 15000;
                    if (sc > bsc) { bsc = sc; pt = i; }
                }
                if (pt >= 0) return {ACT_ULT, pt, 0, 0, 0};
            } else if (los[0].ult_s == ULT_LASER) {
                if (team_idx == 0) {
                    for (int id = 0; id < 2; ++id) {
                        if (sites[id].hp >= 6000 && sites[id].owner_vis >= 0 &&
                            dist2_i64(me.x, me.y, towers_v[id][0], towers_v[id][1]) <= 95000LL * 95000LL) {
                            return {ACT_ULT, norm_mdeg(atan2_mdeg(towers_v[id][1] - me.y, towers_v[id][0] - me.x)), 0, 0, 0};
                        }
                    }
                }
                if (nearest_e >= 0 && nearest_ed <= 85000 && u[nearest_e].hp >= 2500) {
                    return {ACT_ULT, norm_mdeg(atan2_mdeg(u[nearest_e].y - me.y, u[nearest_e].x - me.x)), 0, 0, 0};
                }
            }
        }

        // 5) Keep channeling active rebuild if safe
        for (const auto& r : repairs) {
            if (r.actor_vis == 0 && r.elapsed > 0 && r.elapsed < r.total) {
                const bool danger = (nearest_e >= 0 && nearest_ed < 14000) || has_proj || in_mortar_danger;
                if (!danger) return {ACT_REBUILD_V3, r.pad, 0, 0, 0};
            }
        }

        // 6) DEFENDER: Immediate T1 & T2 deploy FIRST (never delay T2 by running around ledges!)
        if (team_idx == 1) {
            const int pri_pad = (slot_in_team == 0) ? 0 : 1;
            const int sec_pad = 1 - pri_pad;
            const bool pri_un = (sites[pri_pad].hp > 0 && sites[pri_pad].owner_vis < 0);
            const bool sec_un = (sites[sec_pad].hp > 0 && sites[sec_pad].owner_vis < 0);

            // Defender seat 1 early mortar dash shortcut across ledge 1 (aim straight at mortar & dash when cliff is < 55 grids)
            if (slot_in_team == 1 && t < 180 && sites[MORTAR_PAD].hp > 0 && sites[MORTAR_PAD].ready <= t &&
                cart_prog < 400 && los[0].move_s == MOVE_DASH && me.y < -66000) {
                const i64 md = dist_i64(me.x, me.y, mortar_v[0], mortar_v[1]);
                if (can_interact_pad(me, MORTAR_PAD)) {
                    i64 mtx = 0, mty = 0;
                    if (pick_mortar_target(t, cart_x, cart_y, cart_prog, u, repairs, mtx, mty)) {
                        if (!recently_sent(t, ACT_FACILITY_V3)) return {ACT_FACILITY_V3, MORTAR_PAD, mtx, mty, 0};
                        return {ACT_NONE, 0, 0, 0, 0};
                    }
                }
                const i64 raw_a = norm_mdeg(atan2_mdeg(mortar_v[1] - me.y, mortar_v[0] - me.x));
                const i64 dx = me.x + tdiv(6000 * cos_mdeg(raw_a), TRIG_SCALE);
                const i64 dy = me.y + tdiv(6000 * sin_mdeg(raw_a), TRIG_SCALE);
                const bool blocked_walk = seg_hits_any_ledge(ledges_v, me.x, me.y, dx, dy, my_rad, false);
                const bool allowed_dash = !seg_hits_any_ledge(ledges_v, me.x, me.y, dx, dy, my_rad, true);
                if (blocked_walk && allowed_dash && me.cd_move == 0 && !recently_sent(t, ACT_MOVE_SKILL)) {
                    return {ACT_MOVE_SKILL, raw_a, 0, 0, 0};
                }
                if (md < 46000 && me.x < mortar_v[0]) {
                    // Walk directly toward cliff edge without steer_dir deflecting away from the ledge!
                    return {ACT_MOVE, raw_a, 1000, 0, 0};
                }
            }

            // Deploy undeployed primary tower immediately!
            int deploy_pad = -1;
            if (pri_un) deploy_pad = pri_pad;
            else if (sec_un) {
                const i64 d_me = dist2_i64(me.x, me.y, towers_v[sec_pad][0], towers_v[sec_pad][1]);
                const i64 d_al = u[1].alive ? dist2_i64(u[1].x, u[1].y, towers_v[sec_pad][0], towers_v[sec_pad][1]) : (1LL << 62);
                if (d_me <= d_al) deploy_pad = sec_pad;
            }
            if (deploy_pad >= 0) {
                if (can_interact_pad(me, deploy_pad)) {
                    if (!recently_sent(t, ACT_FACILITY_V3)) return {ACT_FACILITY_V3, deploy_pad, 0, 0, 0};
                    return {ACT_NONE, 0, 0, 0, 0};
                }
                const i64 dir = nav_to(me, towers_v[deploy_pad][0], towers_v[deploy_pad][1], cart_x, cart_y, projs, t);
                // Use Haste once spawn haste ends to reach T1 ASAP!
                if (me.spawn_haste_t == 0 && me.cd_move == 0 && !recently_sent(t, ACT_MOVE_SKILL) &&
                    dist2_i64(me.x, me.y, towers_v[deploy_pad][0], towers_v[deploy_pad][1]) > 14000LL * 14000LL) {
                    if (los[0].move_s == MOVE_HASTE) return {ACT_MOVE_SKILL, 0, 0, 0, 0};
                    if (los[0].move_s == MOVE_DASH &&
                        move_step_legal(me.x, me.y,
                            me.x + tdiv(6000 * cos_mdeg(dir), TRIG_SCALE),
                            me.y + tdiv(6000 * sin_mdeg(dir), TRIG_SCALE),
                            my_rad, cart_x, cart_y, true, true)) {
                        return {ACT_MOVE_SKILL, dir, 0, 0, 0};
                    }
                }
                return {ACT_MOVE, dir, 1000, 0, 0};
            }

            // Opportunistic Mortar (only when nearby & cart is far enough from stalling immediately, OR just spawned near it)
            if (sites[MORTAR_PAD].hp > 0 && sites[MORTAR_PAD].ready <= t) {
                const i64 md = dist_i64(me.x, me.y, mortar_v[0], mortar_v[1]);
                if (md <= 26000 && (cart_d > 14000 || md <= 6000)) {
                    i64 mtx = 0, mty = 0;
                    if (pick_mortar_target(t, cart_x, cart_y, cart_prog, u, repairs, mtx, mty)) {
                        if (can_interact_pad(me, MORTAR_PAD)) {
                            if (!recently_sent(t, ACT_FACILITY_V3)) return {ACT_FACILITY_V3, MORTAR_PAD, mtx, mty, 0};
                            return {ACT_NONE, 0, 0, 0, 0};
                        }
                        if (md <= 22000 && cart_prog < 1300) {
                            return {ACT_MOVE, nav_to(me, mortar_v[0], mortar_v[1], cart_x, cart_y, projs, t), 1000, 0, 0};
                        }
                    }
                }
            }

            // Rebuild destroyed relevant tower when safe & not urgently needed on cart
            int rb_pad = -1;
            if (sites[0].hp <= 0 && cart_prog < 850) rb_pad = 0;
            else if (sites[1].hp <= 0 && cart_prog < 1500) rb_pad = 1;
            if (rb_pad >= 0 && (nearest_e < 0 || nearest_ed > 28000) &&
                dist2_i64(me.x, me.y, towers_v[rb_pad][0], towers_v[rb_pad][1]) < 32000LL * 32000LL &&
                !in_mortar_danger) {
                bool ally_rb = false;
                for (const auto& r : repairs) if (r.actor_vis == 1 && r.pad == rb_pad) ally_rb = true;
                if (!ally_rb) {
                    if (can_interact_pad(me, rb_pad)) return {ACT_REBUILD_V3, rb_pad, 0, 0, 0};
                    return {ACT_MOVE, nav_to(me, towers_v[rb_pad][0], towers_v[rb_pad][1], cart_x, cart_y, projs, t), 1000, 0, 0};
                }
            }
        }

        // 7) Attacker mortar (when passing right by it!)
        if (team_idx == 0 && sites[MORTAR_PAD].hp > 0 && sites[MORTAR_PAD].ready <= t &&
            dist2_i64(me.x, me.y, mortar_v[0], mortar_v[1]) <= 16000LL * 16000LL) {
            i64 mtx = 0, mty = 0;
            if (pick_mortar_target(t, cart_x, cart_y, cart_prog, u, repairs, mtx, mty)) {
                if (can_interact_pad(me, MORTAR_PAD)) {
                    if (!recently_sent(t, ACT_FACILITY_V3)) return {ACT_FACILITY_V3, MORTAR_PAD, mtx, mty, 0};
                    return {ACT_NONE, 0, 0, 0, 0};
                }
            }
        }

        // 8a) Magic Trap BEFORE Staff heal so we maximize 2s AOE stun uptime on cart!
        if (los[0].main_w == WEP_STAFF && me.cd_skill == 0 && me.recovery_t == 0 &&
            me.stun_t == 0 && !recently_sent(t, ACT_SKILL)) {
            i64 best_tx = 0, best_ty = 0, best_tsc = 0;
            for (int i = 3; i < 6; ++i) {
                if (!is_active_seat(i) || !u[i].visible || !u[i].alive || u[i].unstop_t > 0) continue;
                const i64 lead = (u[i].windup_t > 0 || u[i].recovery_t > 0) ? 3 : 10;
                const i64 px = u[i].x + evx[i] * lead, py = u[i].y + evy[i] * lead;
                if (dist2_i64(me.x, me.y, px, py) > 59000LL * 59000LL) continue;
                i64 sc = 100;
                for (int j = 3; j < 6; ++j) {
                    if (!is_active_seat(j) || !u[j].visible || !u[j].alive) continue;
                    if (dist2_i64(px, py, u[j].x + evx[j] * 8, u[j].y + evy[j] * 8) <= 3600LL * 3600LL) sc += 95;
                }
                for (int j = 0; j < 3; ++j) {
                    if (!is_active_seat(j) || !u[j].alive) continue;
                    if (dist2_i64(px, py, u[j].x, u[j].y) <= 3600LL * 3600LL) {
                        sc += 50;
                        if (u[j].grievous_t > 20) sc += 60; // Cleanse Sniper's 40% grievous!
                    }
                }
                if (u[i].windup_t > 0 || u[i].recovery_t > 0) sc += 30;
                for (const auto& r : repairs) if (r.actor_vis == i) sc += 140;
                if (sc > best_tsc) { best_tsc = sc; best_tx = px; best_ty = py; }
            }
            if (best_tsc >= 100 && NavGrid::inside_hex(cfg, best_tx, best_ty, 0)) {
                return {ACT_SKILL, best_tx, best_ty, 0, 0};
            }
        }

        // 8b) Enemy & Tower target selection (swing Blade BEFORE heal if enemy is right in range!)
        const bool enemy_in_blade = (los[0].main_w == WEP_BLADE && weapon_ready_main(me, t) &&
                                     nearest_e >= 0 && nearest_ed <= 6000 + unit_rad[nearest_e] - 100);
        if (!enemy_in_blade &&
            ((los[0].main_w == WEP_STAFF && weapon_ready_main(me, t)) ||
             (los[0].sub_w == WEP_STAFF && weapon_ready_sub(me, t)))) {
            int ht = -1;
            i64 worst_pct = 82;
            for (int i = 0; i < 3; ++i) {
                if (!is_active_seat(i) || !u[i].alive) continue;
                if (dist2_i64(me.x, me.y, u[i].x, u[i].y) > 40000LL * 40000LL) continue;
                const i64 pct = u[i].hp * 100 / imax(1LL, u[i].max_hp);
                if (pct < worst_pct) { worst_pct = pct; ht = i; }
            }
            if (ht >= 0 && (nearest_ed > 8500 || ht == 0)) {
                const i64 ak = (los[0].main_w == WEP_STAFF && weapon_ready_main(me, t)) ? ACT_PRIMARY : ACT_SECONDARY;
                return {ak, ht, 0, 0, 0};
            }
        }

        // 9) Enemy & Tower target selection
        // Decode zero-latency ally focus target (tag 0x80)
        int ally_focus = -1;
        for (int i = 1; i < 3; ++i) {
            if (!is_active_seat(i) || !u[i].alive) continue;
            if ((u[i].msg & 0xF8) == 0x80) {
                const int ft = int(u[i].msg & 7);
                if (ft >= 3 && ft < 6 && is_active_seat(ft) && u[ft].visible && u[ft].alive) {
                    ally_focus = ft; break;
                }
            }
        }

        // 9) Enemy & Tower target selection
        int best_e = -1;
        i64 best_esc = -1;
        bool best_e_clear = false;
        const i64 shot_rad = (los[0].main_w == WEP_SNIPER) ? 400 : 500;
        for (int i = 3; i < 6; ++i) {
            if (!is_active_seat(i) || !u[i].visible || !u[i].alive) continue;
            const i64 d = dist_i64(me.x, me.y, u[i].x, u[i].y);
            const bool clr = line_clear_shot(me.x, me.y, u[i].x, u[i].y, shot_rad, cart_x, cart_y, true, sites);
            i64 sc = 100000 - d;
            if (clr) sc += 35000;
            for (const auto& r : repairs) if (r.actor_vis == i) sc += 50000;
            if (i == ally_focus) sc += 20000;
            if (u[i].hp <= 5500) sc += 40000;
            else if (u[i].hp <= 9000) sc += 18000;
            if (u[i].stun_t > 0) sc += 32000; // Pile onto Magic Trap stunned targets!
            sc += (u[i].max_hp - u[i].hp) * 2;
            if (dist2_i64(u[i].x, u[i].y, cart_x, cart_y) <= 16500LL * 16500LL) sc += 25000;
            if (u[i].deflect_t > 0) sc -= 35000;
            if (u[i].invuln_t > 0) sc -= 50000;
            if (sc > best_esc) { best_esc = sc; best_e = i; best_e_clear = clr; }
        }
        const i64 out_msg = (best_e >= 3) ? (0x80 | (best_e & 7)) : 0;
        last_out_msg = out_msg;

        int target_tower = -1;
        if (team_idx == 0) {
            i64 best_td = 999999;
            for (int id = 0; id < 2; ++id) {
                if (sites[id].hp <= 0) continue;
                const i64 d_c = dist_i64(cart_x, cart_y, towers_v[id][0], towers_v[id][1]);
                const bool rel = (id == 0 && (d_c <= 75000 || cart_prog < 900)) ||
                                 (id == 1 && (d_c <= 78000 || cart_prog >= 650));
                if (!rel) continue;
                // Bonus if tower is almost dead!
                const i64 eff = d_c - (sites[id].hp <= 8000 ? 25000 : 0);
                if (eff < best_td) { best_td = eff; target_tower = id; }
            }
        }

        // 10) Weapon Skills (respect 3-tick pending queue!)
        if (me.cd_skill == 0 && me.recovery_t == 0 && me.stun_t == 0 && !recently_sent(t, ACT_SKILL)) {
            const bool have_e = (best_e >= 0 && best_e_clear);
            const i64 ed = best_e >= 0 ? dist_i64(me.x, me.y, u[best_e].x, u[best_e].y) : 999999;
            const i64 td = target_tower >= 0 ? dist_i64(me.x, me.y, towers_v[target_tower][0], towers_v[target_tower][1]) : 999999;
            if (los[0].main_w == WEP_ENERGY && ((have_e && ed <= 51000) || (target_tower >= 0 && td <= 51000))) {
                return {ACT_SKILL, 0, 0, 0, 0};
            }
            if (los[0].main_w == WEP_SNIPER && ((have_e && ed <= 79000) || (target_tower >= 0 && td <= 79000))) {
                return {ACT_SKILL, 0, 0, 0, 0};
            }
            if (los[0].main_w == WEP_BLADE && ((best_e >= 0 && ed <= 26000) || (target_tower >= 0 && td <= 20000))) {
                return {ACT_SKILL, 0, 0, 0, 0};
            }
            if (los[0].main_w == WEP_STAFF) {
                // Magic Trap! Stuns enemies 2s (40t) + heals allies & cleanses grievous inside 32-grid circle!
                i64 best_tx = 0, best_ty = 0, best_tsc = 0;
                for (int i = 3; i < 6; ++i) {
                    if (!is_active_seat(i) || !u[i].visible || !u[i].alive || u[i].unstop_t > 0) continue;
                    const i64 px = u[i].x + evx[i] * 8, py = u[i].y + evy[i] * 8;
                    if (dist2_i64(me.x, me.y, px, py) > 59000LL * 59000LL) continue;
                    i64 sc = 100;
                    for (int j = 3; j < 6; ++j) {
                        if (!is_active_seat(j) || !u[j].visible || !u[j].alive) continue;
                        if (dist2_i64(px, py, u[j].x + evx[j] * 8, u[j].y + evy[j] * 8) <= 3600LL * 3600LL) sc += 90;
                    }
                    for (int j = 0; j < 3; ++j) {
                        if (!is_active_seat(j) || !u[j].alive) continue;
                        if (dist2_i64(px, py, u[j].x, u[j].y) <= 3500LL * 3500LL) sc += 45;
                    }
                    for (const auto& r : repairs) if (r.actor_vis == i) sc += 120;
                    if (sc > best_tsc) { best_tsc = sc; best_tx = px; best_ty = py; }
                }
                if (best_tsc >= 100 && NavGrid::inside_hex(cfg, best_tx, best_ty, 0)) {
                    return {ACT_SKILL, best_tx, best_ty, 0, 0};
                }
            }
        }

        // 11) Attacking (high DPS, low freeze time!)
        // Wait: if attacking and a relevant tower is almost dead and clear, prioritize killing it!
        if (team_idx == 0 && target_tower >= 0 && sites[target_tower].hp > 0 && sites[target_tower].hp <= 6000) {
            const i64 tx = towers_v[target_tower][0], ty = towers_v[target_tower][1];
            const i64 d = dist_i64(me.x, me.y, tx, ty);
            const i64 ta = norm_mdeg(atan2_mdeg(ty - me.y, tx - me.x));
            if (los[0].main_w == WEP_ENERGY && weapon_ready_main(me, t) && d <= 51000 &&
                line_clear_site(me.x, me.y, tx, ty, 500, cart_x, cart_y, true, target_tower)) {
                return {ACT_PRIMARY, ta, 0, 0, 0};
            }
            if (los[0].main_w == WEP_SNIPER && weapon_ready_main(me, t) && d <= 81000 &&
                line_clear_site(me.x, me.y, tx, ty, 400, cart_x, cart_y, true, target_tower)) {
                return {ACT_PRIMARY, ta, 0, 0, 0};
            }
        }

        if (best_e >= 0 && best_e_clear && u[best_e].invuln_t == 0) {
            const auto& tg = u[best_e];
            const i64 d = dist_i64(me.x, me.y, tg.x, tg.y);
            const i64 er = unit_rad[best_e];
            if (los[0].main_w == WEP_BLADE && weapon_ready_main(me, t) && d <= 6000 + er - 100) {
                const i64 px = tg.x + evx[best_e] * (tg.stun_t > 0 ? 0 : 4);
                const i64 py = tg.y + evy[best_e] * (tg.stun_t > 0 ? 0 : 4);
                return {ACT_PRIMARY, norm_mdeg(atan2_mdeg(py - me.y, px - me.x)), 1000, 0, 0};
            }
            if (los[0].sub_w == WEP_BLADE && weapon_ready_sub(me, t) && d <= 6000 + er - 100) {
                const i64 px = tg.x + evx[best_e] * (tg.stun_t > 0 ? 0 : 4);
                const i64 py = tg.y + evy[best_e] * (tg.stun_t > 0 ? 0 : 4);
                return {ACT_SECONDARY, norm_mdeg(atan2_mdeg(py - me.y, px - me.x)), 1000, 0, 0};
            }
            if (tg.deflect_t == 0) {
                if (los[0].main_w == WEP_ENERGY && weapon_ready_main(me, t) && d <= 50000) {
                    const i64 la = lead_angle(me, tg, 2000, 82);
                    const i64 lpx = me.x + tdiv(d * cos_mdeg(la), TRIG_SCALE);
                    const i64 lpy = me.y + tdiv(d * sin_mdeg(la), TRIG_SCALE);
                    if (line_clear_shot(me.x, me.y, lpx, lpy, 500, cart_x, cart_y, true, sites)) {
                        return {ACT_PRIMARY, la, 0, 0, 0};
                    }
                }
                if (los[0].sub_w == WEP_ENERGY && weapon_ready_sub(me, t) && d <= 50000) {
                    const i64 la = lead_angle(me, tg, 2000, 82);
                    const i64 lpx = me.x + tdiv(d * cos_mdeg(la), TRIG_SCALE);
                    const i64 lpy = me.y + tdiv(d * sin_mdeg(la), TRIG_SCALE);
                    if (line_clear_shot(me.x, me.y, lpx, lpy, 500, cart_x, cart_y, true, sites)) {
                        return {ACT_SECONDARY, la, 0, 0, 0};
                    }
                }
                if (los[0].sub_w == WEP_SNIPER && weapon_ready_sub(me, t) && d <= 78000 && d >= 14000 &&
                    line_clear_shot(me.x, me.y, tg.x, tg.y, 400, cart_x, cart_y, true, sites)) {
                    return {ACT_SECONDARY, lead_angle(me, tg, 4200, 65), 0, 0, 0};
                }
                const bool safe_snipe = (nearest_ed > 8500 || me.hp > 4500);
                if (safe_snipe && los[0].main_w == WEP_SNIPER && weapon_ready_main(me, t) && d <= 79000 &&
                    line_clear_shot(me.x, me.y, tg.x, tg.y, 400, cart_x, cart_y, true, sites)) {
                    return {ACT_PRIMARY, lead_angle(me, tg, 4200, 65), 0, 0, 0};
                }
            }
        }

        // Attacker shooting/slashing active tower
        if (team_idx == 0 && target_tower >= 0 && sites[target_tower].hp > 0) {
            const i64 tx = towers_v[target_tower][0], ty = towers_v[target_tower][1];
            const i64 d = dist_i64(me.x, me.y, tx, ty);
            const i64 ta = norm_mdeg(atan2_mdeg(ty - me.y, tx - me.x));
            if (los[0].main_w == WEP_BLADE && weapon_ready_main(me, t) && d <= 6000 + 1800) {
                return {ACT_PRIMARY, ta, 1000, 0, 0};
            }
            if (los[0].sub_w == WEP_BLADE && weapon_ready_sub(me, t) && d <= 6000 + 1800) {
                return {ACT_SECONDARY, ta, 1000, 0, 0};
            }
            if (los[0].main_w == WEP_ENERGY && weapon_ready_main(me, t) && d <= 51000 &&
                line_clear_site(me.x, me.y, tx, ty, 500, cart_x, cart_y, true, target_tower)) {
                return {ACT_PRIMARY, ta, 0, 0, 0};
            }
            if (los[0].sub_w == WEP_ENERGY && weapon_ready_sub(me, t) && d <= 51000 &&
                line_clear_site(me.x, me.y, tx, ty, 500, cart_x, cart_y, true, target_tower)) {
                return {ACT_SECONDARY, ta, 0, 0, 0};
            }
            if (los[0].main_w == WEP_SNIPER && weapon_ready_main(me, t) && d <= 81000 &&
                line_clear_site(me.x, me.y, tx, ty, 400, cart_x, cart_y, true, target_tower)) {
                return {ACT_PRIMARY, ta, 0, 0, 0};
            }
        }

        // 12) Grab nearby HP/SP items if close & safe
        if (hp_on && me.hp < me.max_hp * 60 / 100 && dist2_i64(me.x, me.y, hp_x, hp_y) <= 22000LL * 22000LL) {
            return {ACT_MOVE, nav_to(me, hp_x, hp_y, cart_x, cart_y, projs, t), 1000, 0, 0};
        }
        if (sp_on && me.sp < 7500 && dist2_i64(me.x, me.y, sp_x, sp_y) <= 20000LL * 20000LL) {
            return {ACT_MOVE, nav_to(me, sp_x, sp_y, cart_x, cart_y, projs, t), 1000, 0, 0};
        }

        // 13) Use MOVE_HASTE when heading into a fight or back from spawn (after spawn_haste!)
        if (me.spawn_haste_t == 0 && me.cd_move == 0 && !recently_sent(t, ACT_MOVE_SKILL) &&
            los[0].move_s == MOVE_HASTE && (cart_d > 14000 || (nearest_e >= 0 && nearest_ed < 30000))) {
            return {ACT_MOVE_SKILL, 0, 0, 0, 0};
        }

        // 14) STRATEGIC CART-CENTRIC POSITIONING
        // Both teams fight tightly around the cart circle (radius 15500) using the cart body (3700) as mobile cover!
        i64 goal_x = cart_x, goal_y = cart_y;

        if (team_idx == 0) {
            // Attacker: Blade fighters aggressively chase enemies inside/near cart! Energy stays at rim behind cart!
            if (los[0].main_w == WEP_BLADE && best_e >= 0 &&
                dist2_i64(u[best_e].x, u[best_e].y, cart_x, cart_y) <= 22000LL * 22000LL) {
                goal_x = u[best_e].x;
                goal_y = u[best_e].y;
            } else if (los[0].main_w == WEP_BLADE && target_tower >= 0 && sites[target_tower].hp > 0 &&
                       dist2_i64(cart_x, cart_y, towers_v[target_tower][0], towers_v[target_tower][1]) <= 26000LL * 26000LL) {
                goal_x = towers_v[target_tower][0];
                goal_y = towers_v[target_tower][1];
            } else if (nearest_e >= 0) {
                const i64 e_is_blade = (los[nearest_e].main_w == WEP_BLADE) ? 1 : 0;
                const i64 rad_cov = ((los[0].main_w == WEP_ENERGY || los[0].main_w == WEP_STAFF) && e_is_blade) ? 13200 : 8500;
                const i64 away = norm_mdeg(atan2_mdeg(cart_y - u[nearest_e].y, cart_x - u[nearest_e].x) + (slot_in_team - 1) * 28000);
                const i64 cx = cart_x + tdiv(rad_cov * cos_mdeg(away), TRIG_SCALE);
                const i64 cy = cart_y + tdiv(rad_cov * sin_mdeg(away), TRIG_SCALE);
                if (move_point_legal(cx, cy, my_rad, cart_x, cart_y, false)) { goal_x = cx; goal_y = cy; }
            } else {
                const i64 off_a = norm_mdeg(90000 + (slot_in_team - 1) * 85000);
                const i64 cx = cart_x + tdiv(8000 * cos_mdeg(off_a), TRIG_SCALE);
                const i64 cy = cart_y + tdiv(8000 * sin_mdeg(off_a), TRIG_SCALE);
                if (move_point_legal(cx, cy, my_rad, cart_x, cart_y, false)) { goal_x = cx; goal_y = cy; }
            }
        } else {
            // Defender: Blade duels enemies inside cart circle (stay aggressive if empowered!); Energy uses cart cover!
            const bool emp_ready = (me.empower_blade_t > 0 && me.cd_main <= 4);
            if (los[0].main_w == WEP_BLADE && best_e >= 0 &&
                dist2_i64(u[best_e].x, u[best_e].y, cart_x, cart_y) <= 21000LL * 21000LL &&
                (me.hp >= me.max_hp * 28 / 100 || emp_ready)) {
                goal_x = u[best_e].x;
                goal_y = u[best_e].y;
            } else if (nearest_e >= 0) {
                const i64 away = norm_mdeg(atan2_mdeg(cart_y - u[nearest_e].y, cart_x - u[nearest_e].x) + (slot_in_team ? 25000 : -25000));
                const i64 e_is_blade = (los[nearest_e].main_w == WEP_BLADE) ? 1 : 0;
                const i64 dist_cov = (me.hp < me.max_hp * 35 / 100 || (los[0].main_w == WEP_STAFF && e_is_blade)) ? 13200 : 8500;
                const i64 cx = cart_x + tdiv(dist_cov * cos_mdeg(away), TRIG_SCALE);
                const i64 cy = cart_y + tdiv(dist_cov * sin_mdeg(away), TRIG_SCALE);
                if (move_point_legal(cx, cy, my_rad, cart_x, cart_y, false)) { goal_x = cx; goal_y = cy; }
            } else {
                const i64 cx = cart_x + (slot_in_team ? 6000 : -6000);
                const i64 cy = cart_y - 6000;
                if (move_point_legal(cx, cy, my_rad, cart_x, cart_y, false)) { goal_x = cx; goal_y = cy; }
            }
        }

        // Dash to catch up quickly when far from cart
        if (cart_d > 22000 && me.spawn_haste_t == 0 && me.cd_move == 0 &&
            !recently_sent(t, ACT_MOVE_SKILL) && los[0].move_s == MOVE_DASH) {
            const i64 dd = nav_to(me, goal_x, goal_y, cart_x, cart_y, projs, t);
            if (move_step_legal(me.x, me.y,
                me.x + tdiv(6000 * cos_mdeg(dd), TRIG_SCALE),
                me.y + tdiv(6000 * sin_mdeg(dd), TRIG_SCALE),
                my_rad, cart_x, cart_y, true, true)) {
                return {ACT_MOVE_SKILL, dd, 0, 0, 0};
            }
        }

        if (dist2_i64(me.x, me.y, goal_x, goal_y) <= 1800LL * 1800LL) {
            const i64 sa = norm_mdeg((best_e >= 0 ? atan2_mdeg(u[best_e].y - me.y, u[best_e].x - me.x) : 90000) + strafe_sign * 90000);
            return {ACT_MOVE, steer_dir(me, sa, cart_x, cart_y, projs, t), 1000, 0, 0};
        }

        i64 move_dir = nav_to(me, goal_x, goal_y, cart_x, cart_y, projs, t);
        if (stuck_t >= 6) {
            move_dir = steer_dir(me, norm_mdeg(move_dir + (stuck_t % 12 < 6 ? 75000 : -75000)),
                                 cart_x, cart_y, projs, t, true);
        }
        return {ACT_MOVE, move_dir, 1000, 0, 0};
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
        size_t n_map_ext = 0;
        {
            std::istringstream iss(next_line());
            iss >> n_map_ext;
        }
        std::vector<std::string> map_ext(n_map_ext);
        for (size_t i = 0; i < n_map_ext; ++i) map_ext[i] = next_line();
        parse_map_ext(map_ext);

        {
            std::istringstream iss(next_line());
            int np = 0;
            iss >> round_idx >> np >> prev_my_score >> prev_opp_score;
        }
        for (int i = 0; i < 6; ++i) {
            std::istringstream iss(next_line());
            iss >> prev_los[i].body >> prev_los[i].main_w >> prev_los[i].sub_w
                >> prev_los[i].move_s >> prev_los[i].def_s >> prev_los[i].ult_s;
        }

        Loadout init_lo = choose_init_loadout();
        std::cout << init_lo.body << ' ' << init_lo.main_w << ' ' << init_lo.sub_w << ' '
                  << init_lo.move_s << ' ' << init_lo.def_s << ' ' << init_lo.ult_s
                  << (USE_TURRET_AI && team_idx == 1 ? " TURRET_AI" : "") << std::endl;

        Loadout init_los[6]{};
        for (int i = 0; i < 6; ++i) {
            std::istringstream iss(next_line());
            iss >> init_los[i].body >> init_los[i].main_w >> init_los[i].sub_w
                >> init_los[i].move_s >> init_los[i].def_s >> init_los[i].ult_s;
        }
        std::cout << 0 << std::endl;

        next_line();
        std::cout << init_los[0].body << ' ' << init_los[0].main_w << ' ' << init_los[0].sub_w << ' '
                  << init_los[0].move_s << ' ' << init_los[0].def_s << ' ' << init_los[0].ult_s << std::endl;

        for (int i = 0; i < 6; ++i) {
            std::istringstream iss(next_line());
            iss >> los[i].body >> los[i].main_w >> los[i].sub_w
                >> los[i].move_s >> los[i].def_s >> los[i].ult_s;
            unit_rad[i] = body_radius_val(los[i].body);
            unit_spd[i] = body_speed_val(los[i].body);
        }

        pgrid.build(cfg, unit_rad[0], walls_v, ledges_v, towers_v);

        std::string step_line;
        while (std::getline(std::cin, step_line)) {
            if (!step_line.empty() && step_line.back() == '\r') step_line.pop_back();
            if (step_line.empty()) continue;
            std::istringstream hdr(step_line);
            i64 t = 0, left = 0;
            int nt = 2;
            hdr >> t >> left >> nt;
            std::vector<i64> scores(static_cast<size_t>(nt), 0);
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
            i64 cart_x = 0, cart_y = 0, cart_body = 3700, cart_rad = 15500, cart_prog = 0, cart_best = 0, cart_fin = 0, cart_slow = 0;
            SiteObs sites[3]{};
            std::vector<RepairObs> repairs;
            for (size_t i = 0; i < n_ext; ++i) {
                std::string ln = next_line();
                if (ln.rfind("CART ", 0) == 0) {
                    std::istringstream cs(ln.substr(5));
                    cs >> cart_x >> cart_y >> cart_body >> cart_rad >> cart_prog >> cart_best >> cart_fin >> cart_slow;
                } else if (ln.rfind("SITE ", 0) == 0) {
                    std::istringstream ss(ln.substr(5));
                    SiteObs s; ss >> s.id >> s.kind >> s.hp >> s.ready >> s.owner_vis;
                    if (s.id >= 0 && s.id < 3) sites[s.id] = s;
                } else if (ln.rfind("REPAIR ", 0) == 0) {
                    std::istringstream rs(ln.substr(7));
                    RepairObs r;
                    if (rs >> r.actor_vis >> r.pad >> r.elapsed >> r.total) repairs.push_back(r);
                } else if (ln.rfind("NOTICE ", 0) == 0) {
                    std::istringstream ns(ln.substr(7));
                    i64 ntick = 0, phase = 0, nx = 0, ny = 0, nr = 0; int who = -1;
                    ns >> ntick >> phase >> nx >> ny >> nr >> who;
                    if (phase == 1) {
                        active_salvos.push_back({ntick + Game::MORTAR_FLIGHT, nx, ny, nr > 0 ? nr : Game::MORTAR_RADIUS});
                    }
                }
            }

            const Action a = decide(t, u, projs, cart_x, cart_y, cart_prog, cart_slow, sites, repairs,
                                    hp_on, hp_tmr, sp_on, sp_tmr);
            record_cmd(t, a.kind);
            const i64 emit_msg = a.msg ? a.msg : last_out_msg;
            std::cout << a.kind << ' ' << a.arg0 << ' ' << a.arg1 << ' ' << a.arg2 << ' ' << emit_msg << '\n' << std::flush;
        }
        return 0;
    }
};

} // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);

    const std::string header = next_line();
    if (header == "HEXARENA_TURRET 1") {
        return turret::run(decide_turret);
    }
    std::istringstream iss(header);
    std::string magic, mode;
    int proto = 0, rev = 0;
    if (!(iss >> magic >> proto >> mode >> rev)) return 0;

    static Bot bot;
    return bot.run();
}
