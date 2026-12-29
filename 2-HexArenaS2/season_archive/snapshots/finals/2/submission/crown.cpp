#define CROWN_SLOT1_BLESS
// p2 HexArena S2 Crown Lake V3b bot v12 (Team5 v3: 0xC0 mate-hold escort, legal backstab, tuned opening Empower) (Blade/Haste/Phantom aggro engine, exact 3-tick queue).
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

static bool seg_hits_walls(const Config& cfg, i64 x0, i64 y0, i64 x1, i64 y1, i64 rad) {
    for (const auto& w : cfg.walls) {
        if (seg_hits_rect_i64(x0, y0, x1, y1, w.x0 - rad, w.y0 - rad, w.x1 + rad, w.y1 + rad))
            return true;
    }
    return false;
}

static bool seg_hits_gate(const Config& cfg, i64 x0, i64 y0, i64 x1, i64 y1, i64 rad, bool projectile) {
    for (const auto& g : cfg.crown_gates) {
        const i64 dx = x0 - g.x, dy = y0 - g.y;
        const i64 ex = x1 - g.x, ey = y1 - g.y;
        const i64 a = dx * dx + dy * dy;
        const i64 b = ex * ex + ey * ey;
        const i64 c2 = g.r * g.r;
        const i64 outer = g.r + rad;
        if (a < c2) {
            if (projectile && !g.projectile_out) {
                const i64 inner = imax(1LL, g.r - rad);
                if (b >= inner * inner && (b > a || a < inner * inner)) return true;
            }
            continue;
        }
        if (a <= outer * outer) {
            if (dx * (x1 - x0) + dy * (y1 - y0) < 0) return true;
        } else if (NavGrid::seg_pt_dist2(x0, y0, x1, y1, g.x, g.y) < outer * outer) {
            return true;
        }
    }
    return false;
}

static bool seg_hits_lake(const Config& cfg, i64 x0, i64 y0, i64 x1, i64 y1, i64 rad) {
    if (!cfg.lake.on) return false;
    const i64 steps = imax(1LL, (imax(iabs(x1 - x0), iabs(y1 - y0)) + 499) / 500);
    for (i64 i = 0; i <= steps; ++i) {
        const i64 px = x0 + (x1 - x0) * i / steps;
        const i64 py = y0 + (y1 - y0) * i / steps;
        if (cfg.lake.wet(px, py, rad)) return true;
    }
    return false;
}

struct CrownGrid {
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
    static constexpr int REV[8] = {1, 0, 3, 2, 7, 6, 5, 4};

    void build(const Config& cfg, i64 rad) {
        const i64 r_wall = rad + 60;
        const i64 r_hex = rad + 80;
        for (int y = 0; y < NY; ++y) {
            for (int x = 0; x < NX; ++x) {
                const i64 wx = to_x(x), wy = to_y(y);
                bool blk = !NavGrid::inside_hex(cfg, wx, wy, r_hex);
                if (!blk) {
                    for (const auto& w : cfg.walls) {
                        if (wx >= w.x0 - r_wall && wx <= w.x1 + r_wall &&
                            wy >= w.y0 - r_wall && wy <= w.y1 + r_wall) { blk = true; break; }
                    }
                }
                if (!blk && cfg.lake.wet(wx, wy, rad + 80)) blk = true;
                if (!blk && cfg.lake.on && cfg.lake.mortar) {
                    if (dist2_i64(wx, wy, cfg.lake.mx, cfg.lake.my) < (1200 + r_wall) * (1200 + r_wall))
                        blk = true;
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
                    if (seg_hits_walls(cfg, x0, y0, x1, y1, r_wall)) continue;
                    if (seg_hits_lake(cfg, x0, y0, x1, y1, rad + 60)) continue;
                    if (seg_hits_gate(cfg, x0, y0, x1, y1, rad, false)) continue;
                    if (cfg.lake.on && cfg.lake.mortar &&
                        NavGrid::seg_pt_dist2(x0, y0, x1, y1, cfg.lake.mx, cfg.lake.my) < (1200 + rad + 40) * (1200 + rad + 40))
                        continue;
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
        const int goal = nearest_open(to_ix(tx), to_iy(ty));
        if (goal < 0) return;
        f.tx = goal % NX;
        f.ty = goal / NX;
        f.built_t = now_t;
        f.d.fill(-1);
        // 0-10-14 weighted Dijkstra (Dial bucketed via simple min-heap) for exact Euclidean bridge paths!
        struct Node { int d, idx; };
        static Node heap[NX * NY * 8];
        int hsz = 0;
        auto push = [&](int d, int idx) {
            int i = hsz++; heap[i] = {d, idx};
            while (i > 0) {
                int p = (i - 1) >> 1;
                if (heap[p].d <= heap[i].d) break;
                std::swap(heap[p], heap[i]); i = p;
            }
        };
        auto pop = [&]() -> Node {
            Node r = heap[0]; heap[0] = heap[--hsz];
            int i = 0;
            while (true) {
                int l = i * 2 + 1, ri = l + 1, s = i;
                if (l < hsz && heap[l].d < heap[s].d) s = l;
                if (ri < hsz && heap[ri].d < heap[s].d) s = ri;
                if (s == i) break;
                std::swap(heap[i], heap[s]); i = s;
            }
            return r;
        };
        f.d[goal] = 0; push(0, goal);
        while (hsz > 0) {
            Node top = pop();
            const int cur = top.idx;
            if (top.d != f.d[cur]) continue;
            const int cx = cur % NX, cy = cur / NX;
            for (int k = 0; k < 8; ++k) {
                const int nx = cx + DX[k], ny = cy + DY[k];
                if (nx < 0 || nx >= NX || ny < 0 || ny >= NY) continue;
                const int ni = ny * NX + nx;
                if (solid[ny][nx] || !(adj[ny][nx] & (1u << REV[k]))) continue;
                const int nd = top.d + (k < 4 ? 10 : 14);
                if (f.d[ni] < 0 || nd < f.d[ni]) { f.d[ni] = nd; push(nd, ni); }
            }
        }
    }

    bool next_waypoint(const DistField& f, i64 sx, i64 sy, i64& wx, i64& wy) const {
        const int start = nearest_open(to_ix(sx), to_iy(sy));
        if (start < 0 || f.d[start] < 0) return false;
        if (f.d[start] == 0) { wx = to_x(f.tx); wy = to_y(f.ty); return true; }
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

    int grid_dist(const DistField& f, i64 sx, i64 sy) const {
        const int start = nearest_open(to_ix(sx), to_iy(sy));
        if (start < 0) return 999999;
        return f.d[start] >= 0 ? f.d[start] : 999999;
    }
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
    int mate_slot = 1;
    i64 mortar_radius = 25000;
    i64 mortar_flight = 60;
    i64 boost_x = 0, boost_y = 0, boost_r = 2500;
    Loadout los[6]{};
    i64 unit_rad[6]{1000, 1000, 1000, 1000, 1000, 1000};
    i64 unit_spd[6]{500, 500, 500, 500, 500, 500};

    CrownGrid grid;
    CrownGrid::DistField field_target;

    std::array<i64, 6> pex{}, pey{}, pet{{-1, -1, -1, -1, -1, -1}};
    std::array<i64, 6> evx{}, evy{};
    std::array<PendingCmd, 4> pending{};
    int pend_head = 0;

    int prev_mstate = 0;
    i64 mortar_impact_t = -1000;
    i64 strafe_sign = 1;
    i64 last_x = 0, last_y = 0;
    i64 stuck_t = 0;

    int round_idx = 0;
    i64 prev_scores[3]{-1, -1, -1};
    Loadout prev_los[6]{};

    Loadout choose_init_loadout() const {
#ifdef CROWN_SLOT1_BLESS
        if (slot_in_team == 1) {
            return {BODY_SMALL, WEP_BLADE, WEP_BLADE, MOVE_HASTE, DEF_SHIELD, ULT_BLESS, true};
        }
#elif defined(CROWN_SLOT1_SHIELD_PH)
        if (slot_in_team == 1) {
            return {BODY_SMALL, WEP_BLADE, WEP_BLADE, MOVE_HASTE, DEF_SHIELD, ULT_PHANTOM, true};
        }
#elif defined(CROWN_DUAL_MED)
        if (slot_in_team == 0) {
            return {BODY_MEDIUM, WEP_BLADE, WEP_BLADE, MOVE_HASTE, DEF_SHIELD, ULT_PHANTOM, true};
        }
        return {BODY_SMALL, WEP_BLADE, WEP_BLADE, MOVE_HASTE, DEF_DEFLECT, ULT_PHANTOM, true};
#else
        if (slot_in_team == 1) {
            return {BODY_SMALL, WEP_BLADE, WEP_BLADE, MOVE_HASTE, DEF_DEFLECT, ULT_PHANTOM, true};
        }
#endif
        return {BODY_SMALL, WEP_BLADE, WEP_BLADE, MOVE_HASTE, DEF_SHIELD, ULT_PHANTOM, true};
    }

    bool recently_sent(i64 t, i64 k) const {
        for (const auto& p : pending) {
            if (p.kind == k && p.t >= t - 3 && p.t < t) return true;
        }
        return false;
    }

    // Only actions that create gcd/windup/recovery/delay block subsequent weapons.
    // ACT_SKILL (Empower Blade), MOVE_HASTE, DEF_SHIELD, DEF_GROWTH chain cleanly with 1t offset!
    bool pending_weapon_lock(i64 t) const {
        const auto& lo = los[abs_slot];
        for (const auto& p : pending) {
            if (p.t < t - 3 || p.t >= t) continue;
            if (p.kind == ACT_PRIMARY || p.kind == ACT_SECONDARY || p.kind == ACT_FACILITY_V3) return true;
            if (p.kind == ACT_ULT && lo.ult_s != ULT_BLESS) return true;
            if (p.kind == ACT_SKILL && (lo.main_w == WEP_STAFF)) return true;
            if (p.kind == ACT_DEF_SKILL && lo.def_s == DEF_DEFLECT) return true;
        }
        return false;
    }

    bool pending_empower(i64 t) const {
        if (los[abs_slot].main_w != WEP_BLADE) return false;
        return recently_sent(t, ACT_SKILL);
    }

    void record_cmd(i64 t, i64 kind) {
        pending[pend_head] = {t, kind};
        pend_head = (pend_head + 1) % int(pending.size());
    }

    void parse_map_ext(const std::vector<std::string>& map_ext) {
        cfg.crown = true;
        cfg.crown_gates.clear();
        cfg.lake.grass.clear();
        cfg.lake.mortar = false;
        for (size_t i = 0; i < map_ext.size(); ++i) {
            std::istringstream iss(map_ext[i]);
            std::string tag;
            iss >> tag;
            if (tag == "LAKE") {
                i64 a0 = 90000, a1 = 210000, a2 = 330000;
                iss >> cfg.lake.cx >> cfg.lake.cy >> cfg.lake.inner >> cfg.lake.outer >> cfg.lake.bridge_half
                    >> a0 >> a1 >> a2;
                cfg.lake.bridges(a0, a1, a2);
                cfg.lake.on = true;
            } else if (tag == "GATES") {
                int n = 0; iss >> n;
                for (int k = 0; k < n && i + 1 < map_ext.size(); ++k) {
                    std::istringstream gs(map_ext[++i]);
                    CrownGate g; int po = 0;
                    gs >> g.x >> g.y >> g.r >> po;
                    g.projectile_out = (po != 0);
                    cfg.crown_gates.push_back(g);
                }
            } else if (tag == "GRASS") {
                int n = 0; iss >> n;
                for (int k = 0; k < n && i + 1 < map_ext.size(); ++k) {
                    std::istringstream gs(map_ext[++i]);
                    LakeGrass gr{};
                    gs >> gr.x >> gr.y >> gr.rx >> gr.ry;
                    cfg.lake.grass.push_back(gr);
                }
            } else if (tag == "MORTAR") {
                i64 lead = 0;
                iss >> cfg.lake.mx >> cfg.lake.my >> mortar_radius >> mortar_flight >> lead;
                cfg.lake.mortar = true;
                cfg.lake.mortar_lead = int(lead);
            } else if (tag == "BOOST_POS") {
                i64 first = 900, resp = 600;
                iss >> boost_x >> boost_y >> boost_r >> first >> resp;
                cfg.crown_boost_enabled = true;
                cfg.crown_boost_x = boost_x;
                cfg.crown_boost_y = boost_y;
            }
        }
    }

    bool move_step_legal(i64 x0, i64 y0, i64 x1, i64 y1, i64 rad, bool allow_water) const {
        if (!NavGrid::inside_hex(cfg, x1, y1, rad + 20)) return false;
        if (seg_hits_walls(cfg, x0, y0, x1, y1, rad)) return false;
        if (!allow_water && seg_hits_lake(cfg, x0, y0, x1, y1, rad)) return false;
        if (seg_hits_gate(cfg, x0, y0, x1, y1, rad, false)) return false;
        if (cfg.lake.on && cfg.lake.mortar &&
            NavGrid::seg_pt_dist2(x0, y0, x1, y1, cfg.lake.mx, cfg.lake.my) < (1200 + rad) * (1200 + rad))
            return false;
        return true;
    }

    bool point_open(i64 x, i64 y, i64 rad) const {
        if (!NavGrid::inside_hex(cfg, x, y, rad + 400)) return false;
        if (cfg.lake.wet(x, y, rad + 200)) return false;
        for (const auto& w : cfg.walls) {
            if (x >= w.x0 - rad - 100 && x <= w.x1 + rad + 100 &&
                y >= w.y0 - rad - 100 && y <= w.y1 + rad + 100) return false;
        }
        for (const auto& g : cfg.crown_gates) {
            if (dist2_i64(x, y, g.x, g.y) <= (g.r + rad + 200) * (g.r + rad + 200)) return false;
        }
        return true;
    }

    i64 eff_speed(const UnitObs& me) const {
        i64 pct = 100 +
                  (me.spawn_haste_t > 0 ? 50 : 0) +
                  (me.haste_t > 0 ? 50 : 0) +
                  (me.phantom_t > 0 ? 50 : 0) +
                  (me.empower_blade_t > 0 ? 25 : 0) -
                  (me.slow_t > 0 ? 25 : 0);
        pct = iclamp(pct, 25LL, 250LL);
        return unit_spd[abs_slot] * pct / 100;
    }

    // Exact reach from unit center to target center (matches hexarena.hpp in_blade_arc).
    i64 blade_center_reach(int target_slot) const {
        return unit_rad[abs_slot] + 6000 + unit_rad[target_slot] - 120;
    }

    // Pick smart kite/orbit destination when carrying crown low HP or retreating out of 1v3.
    std::pair<i64, i64> pick_safe_point(const UnitObs& me, const UnitObs u[6],
                                        int boost_on, i64 mstate, i64 mx, i64 my, i64 mr) const {
        const i64 my_rad = unit_rad[abs_slot];
        const UnitObs& mate = u[mate_slot];
        i64 best_x = me.x, best_y = me.y;
        i64 best_sc = std::numeric_limits<i64>::min() / 4;

        auto eval_pt = [&](i64 cx, i64 cy) {
            if (!point_open(cx, cy, my_rad)) return;
            if (!move_step_legal(me.x, me.y, cx, cy, my_rad, false) &&
                grid.solid[CrownGrid::to_iy(cy)][CrownGrid::to_ix(cx)]) return;
            i64 min_ed = 200000;
            i64 sum_ed = 0;
            int cnt = 0;
            for (int i = 0; i < 6; ++i) {
                if (i / 2 == team_idx || !u[i].visible || !u[i].alive) continue;
                const i64 d = dist_i64(cx, cy, u[i].x, u[i].y);
                const i64 eff_d = (los[i].main_w == WEP_BLADE) ? (d - 6000) : d;
                min_ed = imin(min_ed, eff_d);
                sum_ed += imin(eff_d, 65000LL);
                ++cnt;
            }
            i64 sc = imin(min_ed, 55000LL) * 3 + (cnt > 0 ? (sum_ed / cnt) : 0);
            if (!NavGrid::inside_hex(cfg, cx, cy, 12000)) sc -= 18000;
            if (mstate == 2 && dist2_i64(cx, cy, mx, my) <= (mr + 2000) * (mr + 2000)) sc -= 80000;
            if (mate.alive) {
                const i64 dm = dist_i64(cx, cy, mate.x, mate.y);
                if (dm < 26000) sc += (26000 - dm) / 2;
                else sc -= (dm - 26000) / 4;
            }
            if (boost_on && dist2_i64(cx, cy, boost_x, boost_y) < 22000LL * 22000LL && min_ed > 12000) {
                sc += 36000;
            }
            if (min_ed > 18000) {
                for (const auto& gr : cfg.lake.grass) {
                    if (dist2_i64(cx, cy, gr.x, gr.y) < 12000LL * 12000LL) sc += 18000;
                }
            }
            if (sc > best_sc) { best_sc = sc; best_x = cx; best_y = cy; }
        };

        for (int k = 0; k < 16; ++k) {
            const i64 a = k * 22500;
            eval_pt(me.x + tdiv(18000 * cos_mdeg(a), TRIG_SCALE),
                    me.y + tdiv(18000 * sin_mdeg(a), TRIG_SCALE));
        }
        for (int k = 0; k < 6; ++k) {
            const i64 a = k * 60000;
            eval_pt(tdiv(13500 * cos_mdeg(a), TRIG_SCALE),
                    tdiv(13500 * sin_mdeg(a), TRIG_SCALE));
        }
        if (boost_on && dist2_i64(me.x, me.y, boost_x, boost_y) < 34000LL * 34000LL) eval_pt(boost_x, boost_y);
        return {best_x, best_y};
    }

    i64 steer_dir(const UnitObs& me, i64 desired_dir, const std::vector<ProjObs>& projs,
                  int mstate, i64 mx, i64 my, i64 mr, i64 now_t, bool ignore_proj = false) const {
        const i64 rad = unit_rad[abs_slot];
        const i64 step_len = imax(1400LL, unit_spd[abs_slot] * 3);
        const i64 dx_d = cos_mdeg(desired_dir), dy_d = sin_mdeg(desired_dir);
        i64 best_dir = norm_mdeg(desired_dir);
        i64 best_sc = std::numeric_limits<i64>::min() / 4;

        static const int OFFSETS[] = {0, 15000, -15000, 30000, -30000, 45000, -45000,
                                      60000, -60000, 75000, -75000, 90000, -90000,
                                      110000, -110000, 135000, -135000, 160000, -160000};
        for (int off : OFFSETS) {
            const i64 a = norm_mdeg(desired_dir + off);
            const i64 nx = me.x + tdiv(step_len * cos_mdeg(a), TRIG_SCALE);
            const i64 ny = me.y + tdiv(step_len * sin_mdeg(a), TRIG_SCALE);
            if (!move_step_legal(me.x, me.y, nx, ny, rad, false)) continue;

            i64 sc = (cos_mdeg(a) * dx_d + sin_mdeg(a) * dy_d) / 10000;
            sc -= iabs(off) / 28;

            if (!ignore_proj) {
                for (const auto& pr : projs) {
                    if (pr.team == me.team) continue;
                    const i64 px1 = pr.x + pr.vx * 8, py1 = pr.y + pr.vy * 8;
                    const i64 hit_r = rad + pr.radius + 450;
                    const i64 d2_now = NavGrid::seg_pt_dist2(pr.x, pr.y, px1, py1, me.x, me.y);
                    const i64 d2_nxt = NavGrid::seg_pt_dist2(pr.x, pr.y, px1, py1, nx, ny);
                    if (d2_nxt < hit_r * hit_r && d2_nxt <= d2_now) sc -= 18000;
                }
            }
            if (mstate == 2 && mortar_impact_t > now_t) {
                const i64 d_now = dist_i64(me.x, me.y, mx, my);
                const i64 d_nxt = dist_i64(nx, ny, mx, my);
                if (d_nxt < mr + rad + 500 && d_nxt < d_now) sc -= 16000;
            }
            if (sc > best_sc) { best_sc = sc; best_dir = a; }
        }
        return best_dir;
    }

    i64 nav_to(const UnitObs& me, i64 tx, i64 ty, const std::vector<ProjObs>& projs,
               int mstate, i64 mx, i64 my, i64 mr, i64 now_t, bool ignore_proj = false) {
        const i64 d = dist_i64(me.x, me.y, tx, ty);
        const i64 direct = atan2_mdeg(ty - me.y, tx - me.x);
        const bool ig = ignore_proj || (stuck_t >= 4);
        if (d <= 28000 && move_step_legal(me.x, me.y, tx, ty, unit_rad[abs_slot], false)) {
            return steer_dir(me, direct, projs, mstate, mx, my, mr, now_t, ig);
        }
        const int tix = CrownGrid::to_ix(tx), tiy = CrownGrid::to_iy(ty);
        if (field_target.built_t < 0 ||
            std::abs(tix - field_target.tx) > 1 ||
            std::abs(tiy - field_target.ty) > 1 ||
            now_t - field_target.built_t > 14) {
            grid.compute_field(field_target, tx, ty, now_t);
        }
        i64 wx = tx, wy = ty;
        if (grid.next_waypoint(field_target, me.x, me.y, wx, wy)) {
            const i64 wd = atan2_mdeg(wy - me.y, wx - me.x);
            return steer_dir(me, wd, projs, mstate, mx, my, mr, now_t, ig);
        }
        return steer_dir(me, direct, projs, mstate, mx, my, mr, now_t, ig);
    }

    bool weapon_ready_main(const UnitObs& me, i64 t) const {
        return me.stun_t == 0 && me.recovery_t == 0 && !pending_weapon_lock(t) &&
               me.cd_main == 0 && me.cd_gcd == 0 && !recently_sent(t, ACT_PRIMARY);
    }
    bool weapon_ready_sub(const UnitObs& me, i64 t) const {
        return me.stun_t == 0 && me.recovery_t == 0 && !pending_weapon_lock(t) &&
               me.cd_sub == 0 && me.cd_gcd == 0 && !recently_sent(t, ACT_SECONDARY);
    }

    // Predict blade aim & check whether target will be in blade cone after lead ticks.
    bool blade_can_hit(const UnitObs& me, const UnitObs& tg, i64 lead_ticks, i64& out_dir, i64 margin = 150) const {
        const i64 damp = (tg.stun_t > 0) ? 0 : 75;
        const i64 px = tg.x + evx[tg.vis_slot] * lead_ticks * damp / 100;
        const i64 py = tg.y + evy[tg.vis_slot] * lead_ticks * damp / 100;
        const i64 dir = norm_mdeg(atan2_mdeg(py - me.y, px - me.x));
        const i64 my_step = eff_speed(me) * lead_ticks / 2;
        const i64 mx_p = me.x + tdiv(my_step * cos_mdeg(dir), TRIG_SCALE);
        const i64 my_p = me.y + tdiv(my_step * sin_mdeg(dir), TRIG_SCALE);
        const i64 d_now = dist_i64(me.x, me.y, tg.x, tg.y);
        const i64 d_pred = dist_i64(mx_p, my_p, px, py);
        const i64 reach = unit_rad[abs_slot] + 6000 + unit_rad[tg.vis_slot] - 100 - margin;
        // Require either predicted position in reach OR current position solidly in reach (avoid whiffs on retreaters)
        const bool ok_pred = (d_pred <= reach);
        const bool ok_now = (d_now <= reach + 250);
        if (!ok_pred && !ok_now) return false;
        if (d_pred > reach + 900) return false;
        out_dir = dir;
        return true;
    }

    bool enemy_blade_windup_threat(const UnitObs& me, const UnitObs u[6], i64& face_dir, bool& is_emp) const {
        i64 best_d = 999999;
        bool found = false;
        is_emp = false;
        face_dir = me.dir;
        for (int i = 0; i < 6; ++i) {
            if (i / 2 == team_idx || !u[i].visible || !u[i].alive) continue;
            if (u[i].windup_t > 0 && (u[i].windup_kind == 1 || u[i].windup_kind == 2)) {
                const i64 d = dist_i64(me.x, me.y, u[i].x, u[i].y);
                const i64 reach = unit_rad[i] + 6000 + unit_rad[abs_slot] + 1800;
                if (d <= reach && d < best_d) {
                    const i64 ang = atan2_mdeg(me.y - u[i].y, me.x - u[i].x);
                    if (iabs(angle_diff_mdeg(u[i].windup_arg0, ang)) <= 88000 || d <= unit_rad[i] + unit_rad[abs_slot] + 2200) {
                        best_d = d;
                        found = true;
                        is_emp = (u[i].windup_kind == 1 && u[i].empower_blade_t > 0);
                        face_dir = norm_mdeg(atan2_mdeg(u[i].y - me.y, u[i].x - me.x));
                    }
                }
            }
        }
        return found;
    }

    bool threat_proj(const UnitObs& me, const std::vector<ProjObs>& projs,
                     i64& dodge_dir, bool& should_deflect, i64& threat_dir, int& threat_kind) const {
        const i64 rad = unit_rad[abs_slot];
        i64 min_t = 999999;
        bool found = false;
        dodge_dir = 0; should_deflect = false; threat_dir = 0; threat_kind = -1;
        for (const auto& pr : projs) {
            if (pr.team == me.team) continue;
            const i64 spd = isqrt(pr.vx * pr.vx + pr.vy * pr.vy);
            if (spd <= 0) continue;
            const i64 rx = me.x - pr.x, ry = me.y - pr.y;
            const i64 along = (rx * pr.vx + ry * pr.vy) / spd;
            if (along < -rad - pr.radius) continue;
            const i64 max_look = (pr.kind == 3) ? 35000 : imax(14000LL, spd * 11);
            if (along > max_look) continue;
            const i64 perp = iabs(rx * pr.vy - ry * pr.vx) / spd;
            const i64 hit_r = rad + pr.radius + 350;
            if (perp > hit_r) continue;
            const i64 eta = along / spd;
            if (eta < min_t) {
                min_t = eta; found = true;
                threat_kind = pr.kind;
                threat_dir = norm_mdeg(atan2_mdeg(-pr.vy, -pr.vx));
                const i64 cross = rx * pr.vy - ry * pr.vx;
                dodge_dir = norm_mdeg(atan2_mdeg(pr.vy, pr.vx) + (cross <= 0 ? 90000 : -90000));
                if (pr.kind != 3 && eta <= 8 &&
                    (pr.kind == 1 || pr.kind == 2 || pr.kind == 4 || (pr.kind == 0 && me.hp <= 2800))) {
                    should_deflect = true;
                }
            }
        }
        return found;
    }

    bool death_mark_coming(const std::vector<ProjObs>& projs, int target_abs) const {
        for (const auto& pr : projs) {
            if (pr.kind == 3 && pr.target_slot == target_abs) return true;
        }
        return false;
    }

    bool pick_mortar_target(const UnitObs u[6], int holder, i64& tx, i64& ty) const {
        i64 best_sc = 80;
        bool ok = false;
        for (int i = 0; i < 6; ++i) {
            if (i / 2 == team_idx || !u[i].visible || !u[i].alive) continue;
            const i64 cx = u[i].x + evx[i] * 25;
            const i64 cy = u[i].y + evy[i] * 25;
            if (!NavGrid::inside_hex(cfg, cx, cy, 0)) continue;
            i64 sc = 0;
            for (int j = 0; j < 6; ++j) {
                if (j / 2 == team_idx || !u[j].visible || !u[j].alive) continue;
                const i64 px = u[j].x + evx[j] * 25, py = u[j].y + evy[j] * 25;
                const i64 d = dist_i64(px, py, cx, cy);
                if (d <= mortar_radius - 1500) {
                    sc += 65 + (mortar_radius - d) / 400;
                    if (j == holder) sc += 85;
                    if (u[j].hp <= 6000) sc += 35;
                }
            }
            for (int j = 0; j < 6; ++j) {
                if (j / 2 != team_idx || !u[j].alive) continue;
                const i64 d = dist_i64(u[j].x, u[j].y, cx, cy);
                if (d <= mortar_radius) sc -= (j == holder ? 260 : 140);
            }
            if (sc > best_sc) { best_sc = sc; tx = cx; ty = cy; ok = true; }
        }
        return ok;
    }

    Action decide(i64 t, const UnitObs u[6], const std::vector<ProjObs>& projs,
                  const std::vector<i64>& scores,
                  i64 crown_x, i64 crown_y, int holder,
                  int mstate, i64 mhp, i64 mcd, i64 mx, i64 my, i64 mr,
                  int boost_on, i64 boost_tmr) {
        const UnitObs& me = u[abs_slot];
        const UnitObs& mate = u[mate_slot];
        if (!me.alive) { stuck_t = 0; return {ACT_NONE, 0, 0, 0, 0}; }

        if (mstate == 2 && prev_mstate != 2) mortar_impact_t = t + mortar_flight;
        if (mstate != 2) mortar_impact_t = -1000;
        prev_mstate = mstate;

        for (int i = 0; i < 6; ++i) {
            if (i / 2 == team_idx) continue;
            if (!u[i].visible || !u[i].alive) { pet[i] = -1; evx[i] = evy[i] = 0; continue; }
            if (pet[i] >= 0 && t > pet[i] && t - pet[i] <= 4) {
                const i64 dt = t - pet[i];
                const i64 nvx = (u[i].x - pex[i]) / dt;
                const i64 nvy = (u[i].y - pey[i]) / dt;
                if (nvx * nvx + nvy * nvy <= 2600LL * 2600LL) {
                    evx[i] = (evx[i] + nvx * 3) / 4;
                    evy[i] = (evy[i] + nvy * 3) / 4;
                } else { evx[i] = evy[i] = 0; }
            } else { evx[i] = evy[i] = 0; }
            pex[i] = u[i].x; pey[i] = u[i].y; pet[i] = t;
        }

        if (me.x == last_x && me.y == last_y && me.windup_t == 0 && me.deflect_t == 0) ++stuck_t;
        else stuck_t = 0;
        last_x = me.x; last_y = me.y;
        if (t % 26 == 0) strafe_sign = -strafe_sign;

        const bool i_hold = (holder == abs_slot);
        const bool mate_hold = (holder == mate_slot);
        const bool enemy_hold = (holder >= 0 && holder / 2 != team_idx);
        const i64 my_rad = unit_rad[abs_slot];
        const i64 my_spd = eff_speed(me);
        const bool emp_ready = (me.empower_blade_t > 0 || pending_empower(t));

        int mate_focus = -1;
        bool mate_msg_hold = false;
        if (mate.alive) {
            if ((mate.msg & 0xF8) == 0x80) {
                const int ft = int(mate.msg & 7);
                if (ft >= 0 && ft < 6 && ft / 2 != team_idx && u[ft].visible && u[ft].alive) mate_focus = ft;
            } else if ((mate.msg & 0xF8) == 0xC0) {
                mate_msg_hold = true;
            }
        }
        const bool mate_hold_eff = mate_hold || mate_msg_hold;

        int lead_enemy_team = -1;
        i64 lead_sc = -1;
        for (int tm = 0; tm < 3; ++tm) {
            if (tm == team_idx || tm >= int(scores.size())) continue;
            if (scores[tm] > lead_sc) { lead_sc = scores[tm]; lead_enemy_team = tm; }
        }

        // Scan enemies & pick highest-value brawl target
        int nearest_e = -1;
        i64 nearest_ed = 999999;
        int best_e = -1;
        i64 best_esc = -1000000000LL;
        int close_enemies = 0;
        int very_close_enemies = 0;
        for (int i = 0; i < 6; ++i) {
            if (i / 2 == team_idx || !u[i].visible || !u[i].alive) continue;
            const i64 d = dist_i64(me.x, me.y, u[i].x, u[i].y);
            if (d < nearest_ed) { nearest_ed = d; nearest_e = i; }
            if (d <= 26000) ++close_enemies;
            if (d <= 14000) ++very_close_enemies;

            i64 sc = 120000 - d;
            if (i == holder) sc += 32000;
            if (i == mate_focus) sc += 18000;
            if (i / 2 == lead_enemy_team) sc += 6000;
            const i64 ehp = u[i].hp + u[i].shield;
            if (ehp <= 3500) sc += 58000;
            else if (ehp <= 5500) sc += 34000;
            else if (ehp <= 7500) sc += 16000;
            if (u[i].stun_t > 0) sc += 26000;
            if (u[i].shield == 0) sc += 6000;
            if (u[i].deflect_t > 0) sc -= 28000;
            if (u[i].invuln_t > 0) sc -= 80000;
            if (u[i].bless_t > 0 && u[i].hp <= 200) sc -= 35000;
            // Favor targets near dropped crown
            if (holder == -1 && dist_i64(u[i].x, u[i].y, crown_x, crown_y) < 18000) sc += 14000;
            // Favor easy non-shielded backstabs right in reach
            if (d <= blade_center_reach(i) + 4000 && u[i].shield == 0) {
                const i64 atk = atan2_mdeg(u[i].y - me.y, u[i].x - me.x);
                if (iabs(angle_diff_mdeg(u[i].dir, atk)) <= 60000) sc += 15000;
            }
            if (sc > best_esc) { best_esc = sc; best_e = i; }
        }
        const i64 out_msg = (best_e >= 0) ? (0x80 | (best_e & 7)) : 0;
        auto emit = [&](i64 kind, i64 a0, i64 a1 = 0, i64 a2 = 0) -> Action {
            return {kind, a0, a1, a2, out_msg};
        };

        // 0) Maintain active blade windup / phantom windup — track target & move at full permille!
        if (me.windup_t > 0) {
            if (me.windup_kind == 1 || me.windup_kind == 2) {
                const i64 act_kind = (me.windup_kind == 1) ? ACT_PRIMARY : ACT_SECONDARY;
                i64 best_sc = -1000000000LL;
                i64 dir = me.windup_arg0;
                const i64 lead = imax(0LL, me.windup_t - 1);
                for (int i = 0; i < 6; ++i) {
                    if (i / 2 == team_idx || !u[i].visible || !u[i].alive || u[i].invuln_t > 0) continue;
                    const i64 damp = (u[i].stun_t > 0) ? 0 : 75;
                    const i64 px = u[i].x + evx[i] * lead * damp / 100;
                    const i64 py = u[i].y + evy[i] * lead * damp / 100;
                    const i64 d = dist_i64(me.x, me.y, px, py);
                    i64 sc = 100000 - d;
                    if (d <= blade_center_reach(i) + 1200) sc += 40000;
                    if (i == holder) sc += 15000;
                    if (u[i].hp + u[i].shield <= 5500) sc += 25000;
                    if (u[i].stun_t > 0) sc += 18000;
                    if (sc > best_sc) {
                        best_sc = sc;
                        dir = atan2_mdeg(py - me.y, px - me.x);
                    }
                }
                return emit(act_kind, norm_mdeg(dir), 1000);
            }
            return emit(ACT_NONE, 0);
        }

        // 0b) If DEF_DEFLECT is active, stay facing closest dangerous threat so shield blocks ±75°!
        if (me.deflect_t > 0) {
            i64 b_face = me.dir; bool b_emp = false;
            if (enemy_blade_windup_threat(me, u, b_face, b_emp)) {
                return emit(ACT_MOVE, b_face, 1);
            }
            i64 d_dir = 0, t_dir = 0; bool want_df = false; int tk = -1;
            if (threat_proj(me, projs, d_dir, want_df, t_dir, tk)) {
                return emit(ACT_MOVE, t_dir, 1);
            }
            if (nearest_e >= 0) {
                return emit(ACT_MOVE, norm_mdeg(atan2_mdeg(u[nearest_e].y - me.y, u[nearest_e].x - me.x)), 1);
            }
            return emit(ACT_NONE, 0);
        }

        // 1) Mortar escape (only step out when truly threatened)
        if (mstate == 2 && me.invuln_t == 0 && me.bless_t == 0) {
            const i64 d = dist_i64(me.x, me.y, mx, my);
            if (d < mr + my_rad + 600) {
                const i64 rem = (mortar_impact_t > t) ? (mortar_impact_t - t) : 15;
                const i64 dist_out = (mr + my_rad + 800) - d;
                const i64 move_spd = imax(250LL, my_spd);
                const i64 need = (dist_out + move_spd - 1) / move_spd + 5;
                if (rem <= need + 6) {
                    const i64 out_a = (d > 50) ? norm_mdeg(atan2_mdeg(me.y - my, me.x - mx)) : 90000;
                    if (los[abs_slot].move_s == MOVE_HASTE && me.cd_move == 0 && me.haste_t == 0 &&
                        !recently_sent(t, ACT_MOVE_SKILL)) {
                        return emit(ACT_MOVE_SKILL, 0);
                    }
                    return emit(ACT_MOVE, steer_dir(me, out_a, projs, mstate, mx, my, mr, t, true), 1000);
                }
            }
        }

        // 2) Threat checks
        const bool dm_self = death_mark_coming(projs, abs_slot);
        const bool dm_mate = mate.alive && death_mark_coming(projs, mate_slot);
        i64 blade_face = me.dir; bool blade_emp_threat = false;
        const bool blade_threat = enemy_blade_windup_threat(me, u, blade_face, blade_emp_threat);
        i64 dodge_dir = 0, threat_dir = 0; bool want_deflect = false; int t_kind = -1;
        const bool has_proj = threat_proj(me, projs, dodge_dir, want_deflect, threat_dir, t_kind);

        // 3) Defensive skills (proactive Shield for 12t delay! Reactive Deflect vs Blade/Sniper!)
        if (me.cd_def == 0 && me.recovery_t == 0 && me.stun_t == 0 && !recently_sent(t, ACT_DEF_SKILL)) {
            if (los[abs_slot].def_s == DEF_DEFLECT) {
                if (blade_threat && (blade_emp_threat || me.hp <= 4200 || very_close_enemies >= 2)) {
                    return emit(ACT_DEF_SKILL, blade_face);
                }
                if (has_proj && want_deflect) {
                    return emit(ACT_DEF_SKILL, threat_dir);
                }
                if (blade_threat && !emp_ready && !weapon_ready_main(me, t)) {
                    return emit(ACT_DEF_SKILL, blade_face);
                }
            } else if (los[abs_slot].def_s == DEF_SHIELD) {
                if (mate.alive && (dm_mate || (mate_hold_eff && mate.hp < mate.max_hp * 85 / 100)) &&
                    mate.shield == 0 && dist2_i64(me.x, me.y, mate.x, mate.y) <= 16000LL * 16000LL) {
                    return emit(ACT_DEF_SKILL, mate_slot);
                }
                const bool enemy_phantom_windup = [&]() {
                    for (int i = 0; i < 6; ++i) {
                        if (i / 2 != team_idx && u[i].visible && u[i].alive &&
                            u[i].windup_t > 0 && u[i].windup_kind == 8 && u[i].windup_arg0 == abs_slot) return true;
                    }
                    return false;
                }();
                if (mate.alive && mate.hp < mate.max_hp * 70 / 100 && mate.shield == 0 && nearest_ed > 14000 &&
                    dist2_i64(me.x, me.y, mate.x, mate.y) <= 16000LL * 16000LL) {
                    return emit(ACT_DEF_SKILL, mate_slot);
                }
                if (me.shield == 0 && (dm_self || enemy_phantom_windup ||
                    nearest_ed <= 22000 || (i_hold && nearest_ed <= 36000) ||
                    (me.hp < me.max_hp * 80 / 100 && nearest_ed <= 42000))) {
                    return emit(ACT_DEF_SKILL, abs_slot);
                }
            }
        }

        // 4) ULT_PHANTOM / ULT_BLESS
        if (me.sp >= 10000 && me.stun_t == 0 && me.recovery_t == 0 && !recently_sent(t, ACT_ULT) &&
            !pending_weapon_lock(t)) {
            if (los[abs_slot].ult_s == ULT_PHANTOM) {
                int pt = -1;
                i64 bsc = -1;
                for (int i = 0; i < 6; ++i) {
                    if (i / 2 == team_idx || !u[i].visible || !u[i].alive) continue;
                    if (u[i].ult_target_cd[ULT_PHANTOM] > 0 || u[i].invuln_t > 0) continue;
                    const i64 d = dist_i64(me.x, me.y, u[i].x, u[i].y);
                    if (d > 58500) continue;
                    // Avoid wasting Phantom on tiny-distance target we can already kill right now without ult
                    if (d <= blade_center_reach(i) && u[i].hp + u[i].shield <= 3200 && me.hp >= 3000) continue;
                    // Avoid leaping straight into a 1v3 if we're super low AND target has Bless/huge HP
                    const i64 ehp = u[i].hp + u[i].shield;
                    if (ehp > 11000 && i != holder && me.hp < 2200) continue;
                    // Don't leap blindly onto wet edge/cliff-locked enemy? (engine checks landing, refunds 60 SP if blocked)
                    i64 sc = 12000 - ehp / 2;
                    if (i == holder) sc += 38000;
                    if (ehp <= 7500) sc += 30000;
                    else if (ehp <= 10000) sc += 14000;
                    if (u[i].unstop_t == 0) sc += 10000;
                    if (u[i].shield == 0) sc += 6000;
                    if (u[i].bless_t > 0 && u[i].hp <= 200) sc -= 35000;
                    if (i == mate_focus) sc += 14000;
                    if (i / 2 == lead_enemy_team) sc += 5000;
                    // Great panic sustain when low HP in duel
                    if (me.hp < me.max_hp * 50 / 100) sc += 18000;
                    // Bonus when Empower Blade is ready/soon so we execute the 90+ dmg combo during 2s stun!
                    if (emp_ready || me.cd_skill <= 18) sc += 10000;
                    // Bonus when chasing mid-range target (instant gap closer!)
                    if (d >= 14000) sc += 12000;
                    if (sc > bsc) { bsc = sc; pt = i; }
                }
                if (pt >= 0) return emit(ACT_ULT, pt);
            } else if (los[abs_slot].ult_s == ULT_BLESS) {
                int bt = -1;
                const bool mate_in = mate.alive && mate.ult_target_cd[ULT_BLESS] == 0 &&
                                     dist2_i64(me.x, me.y, mate.x, mate.y) <= 60000LL * 60000LL;
                const bool self_in = (me.ult_target_cd[ULT_BLESS] == 0);
                if (dm_mate && mate_in) bt = mate_slot;
                else if (dm_self && self_in) bt = abs_slot;
                else if (mate_in && mate.hp < mate.max_hp * (mate_hold ? 62 : 48) / 100) bt = mate_slot;
                else if (self_in && me.hp < me.max_hp * (i_hold ? 62 : 48) / 100 && nearest_ed < 50000) bt = abs_slot;
                if (bt >= 0) return emit(ACT_ULT, bt);
            }
        }

        // 5) MOVE_HASTE FIRST on opening (replaces fragile spawn_haste with 100t persistent haste!)
        if (los[abs_slot].move_s == MOVE_HASTE && me.cd_move == 0 && me.haste_t == 0 &&
            !recently_sent(t, ACT_MOVE_SKILL) && me.stun_t == 0 && me.recovery_t == 0) {
            const bool want_haste = (t < 80) ||
                                    (me.slow_t > 0 && nearest_ed < 55000) ||
                                    (nearest_e >= 0 && nearest_ed < 50000) ||
                                    (holder == -1 && dist2_i64(me.x, me.y, crown_x, crown_y) > 7000LL * 7000LL) ||
                                    (boost_on && dist2_i64(me.x, me.y, boost_x, boost_y) < 42000LL * 42000LL) ||
                                    (i_hold && nearest_ed < 55000);
            if (want_haste) return emit(ACT_MOVE_SKILL, 0);
        }
        // 6) Empower Blade (ZERO recovery, 175% sprint on opening crown race!)
        if (los[abs_slot].main_w == WEP_BLADE && me.cd_skill == 0 && me.empower_blade_t == 0 &&
            !recently_sent(t, ACT_SKILL) && me.stun_t == 0 && me.recovery_t == 0) {
            const i64 d_cr = dist_i64(me.x, me.y, crown_x, crown_y);
            const bool spawn_ok = (me.spawn_haste_t == 0 || me.haste_t > 0 || d_cr <= 60000 || nearest_ed <= 35000);
            const bool want_emp = spawn_ok && (
                (nearest_e >= 0 && nearest_ed <= 30000 && me.cd_main <= 16) ||
                (holder == -1 && !mate_msg_hold && d_cr <= 54000 && d_cr >= 9000) ||
                (me.phantom_t > 0 && nearest_e >= 0 && nearest_ed <= 35000) ||
                (i_hold && nearest_ed <= 32000 && me.hp < me.max_hp * 75 / 100)
            );
            if (want_emp) return emit(ACT_SKILL, 0);
        }

        // 7) Blade swings (prefer Main Blade -> 10t -> Sub Blade; chain right after Empower!)
        const bool main_rdy = (los[abs_slot].main_w == WEP_BLADE && weapon_ready_main(me, t));
        const bool sub_rdy = (los[abs_slot].sub_w == WEP_BLADE && weapon_ready_sub(me, t));
        if (main_rdy || sub_rdy) {
            // Evaluate all visible enemies inside blade cone reach
            int swing_t = -1;
            i64 swing_dir = 0;
            i64 swing_sc = -1000000000LL;
            for (int i = 0; i < 6; ++i) {
                if (i / 2 == team_idx || !u[i].visible || !u[i].alive || u[i].invuln_t > 0) continue;
                i64 dir = 0;
                const i64 d = dist_i64(me.x, me.y, u[i].x, u[i].y);
                if (!blade_can_hit(me, u[i], 5, dir, (u[i].stun_t > 0 ? 0 : 180))) continue;
                i64 sc = 100000 - d;
                if (i == holder) sc += 32000;
                if (u[i].hp + u[i].shield <= (emp_ready ? 5500 : 3500)) sc += 55000;
                if (u[i].stun_t > 0) sc += 25000;
                if (u[i].deflect_t > 0 && iabs(angle_diff_mdeg(u[i].dir, norm_mdeg(dir + 180000))) <= 75000) sc -= 35000;
                if (u[i].shield == 0 && iabs(angle_diff_mdeg(u[i].dir, dir)) <= 60000) sc += 22000; // backstab!
                if (i == mate_focus) sc += 12000;
                if (sc > swing_sc) { swing_sc = sc; swing_t = i; swing_dir = dir; }
            }
            if (swing_t >= 0) {
                // Wait 1-2 ticks only if Empower is literally coming off CD right now and target isn't 1-shot
                if (main_rdy) {
                    const bool hold_for_emp = (!emp_ready && me.cd_skill > 0 && me.cd_skill <= 2 &&
                                               u[swing_t].hp + u[swing_t].shield > 3600 && me.hp > 2200);
                    if (!hold_for_emp) {
                        return emit(ACT_PRIMARY, swing_dir, 1000);
                    }
                } else if (sub_rdy) {
                    const bool hold_for_emp_main = (emp_ready && los[abs_slot].main_w == WEP_BLADE &&
                                                    me.cd_main > 0 && me.cd_main <= 2 &&
                                                    u[swing_t].hp + u[swing_t].shield > 3600 && me.hp > 2400);
                    if (!hold_for_emp_main) return emit(ACT_SECONDARY, swing_dir, 1000);
                }
            }
            // Blind-slash hidden crown carrier sitting inside grass!
            if (holder == -1 && !mate_msg_hold && dist_i64(me.x, me.y, crown_x, crown_y) <= my_rad + 6400) {
                bool any_hidden = false;
                for (int i = 0; i < 6; ++i) if (i / 2 != team_idx && u[i].alive && !u[i].visible) any_hidden = true;
                if (any_hidden) {
                    const i64 ang = norm_mdeg(atan2_mdeg(crown_y - me.y, crown_x - me.x));
                    return emit(main_rdy ? ACT_PRIMARY : ACT_SECONDARY, ang, 1000);
                }
            }
        }

        // 8) Dodge Sniper/Overload bolts cleanly if not in blade commit range
        if (has_proj && (t_kind == 1 || t_kind == 2) && (nearest_ed > 11000 || me.hp < 3200)) {
            return emit(ACT_MOVE, steer_dir(me, dodge_dir, projs, mstate, mx, my, mr, t, true), 1000);
        }

        // 9) Mortar ONLY if standing practically on top of pad with no close enemies
        if (cfg.lake.on && cfg.lake.mortar && mhp > 0 && mcd == 0 && !i_hold) {
            const i64 md = dist_i64(me.x, me.y, cfg.lake.mx, cfg.lake.my);
            if (md <= 5400 && (nearest_e < 0 || nearest_ed > 16000)) {
                i64 mtx = 0, mty = 0;
                if (pick_mortar_target(u, holder, mtx, mty)) {
                    if (!recently_sent(t, ACT_FACILITY_V3)) return emit(ACT_FACILITY_V3, MORTAR_PAD, mtx, mty);
                    return emit(ACT_NONE, 0);
                }
            }
        }

        // 10) Aggressive Macro Positioning (win crown, refresh boost, collapse & execute!)
        i64 goal_x = crown_x, goal_y = crown_y;
        const bool boost_soon = (!boost_on && boost_tmr > 0 && boost_tmr <= 25);
        const i64 d_crown = dist_i64(me.x, me.y, crown_x, crown_y);
        const i64 d_boost = dist_i64(me.x, me.y, boost_x, boost_y);
        const bool boost_hot = (boost_on || boost_soon) && d_boost <= 28000;

        // Only disengage/kite when genuinely low HP and outnumbered without Phantom/Empower
        const bool panic_kite = (me.hp < 2400 && close_enemies >= 2 && me.phantom_t == 0 && !emp_ready && !i_hold) ||
                                (i_hold && me.hp < 3000 && close_enemies >= 2 && me.phantom_t == 0);

        const bool phantom_on_me = [&]() {
            for (int i = 0; i < 6; ++i) {
                if (i / 2 != team_idx && u[i].visible && u[i].alive &&
                    u[i].windup_t > 0 && u[i].windup_kind == 8 && u[i].windup_arg0 == abs_slot) return true;
            }
            return false;
        }();
        bool duck_grass = false;
        if (i_hold && phantom_on_me) {
            i64 bgd = 19000LL * 19000LL;
            for (const auto& gr : cfg.lake.grass) {
                const i64 d2 = dist2_i64(me.x, me.y, gr.x, gr.y);
                if (d2 < bgd) { bgd = d2; goal_x = gr.x; goal_y = gr.y; duck_grass = true; }
            }
        }
        if (duck_grass) {
        } else if (panic_kite) {
            auto sp = pick_safe_point(me, u, boost_on, mstate, mx, my, mr);
            goal_x = sp.first; goal_y = sp.second;
        } else if (i_hold) {
            // Active crown-holder: grab nearby boost, duel isolated threats, otherwise orbit smoothly!
            if (boost_hot && (nearest_ed > 10000 || d_boost < 12000)) {
                goal_x = boost_x; goal_y = boost_y;
            } else if (best_e >= 0 && close_enemies == 1 && dist_i64(me.x, me.y, u[best_e].x, u[best_e].y) <= 22000 &&
                       (me.hp >= 3600 || u[best_e].hp + u[best_e].shield <= 5500 || me.phantom_t > 0 || emp_ready)) {
                // Chase down isolated aggressor instead of letting them poke us to death!
                goal_x = u[best_e].x + evx[best_e] * 4;
                goal_y = u[best_e].y + evy[best_e] * 4;
            } else {
                auto sp = pick_safe_point(me, u, boost_on, mstate, mx, my, mr);
                goal_x = sp.first; goal_y = sp.second;
            }
        } else if (mate_hold_eff) {
            // Escort mate (including grass-hidden 0xC0 mate!): take nearby boost, else cut down threats!
            if (boost_hot && d_boost < 18000) {
                goal_x = boost_x; goal_y = boost_y;
            } else if (best_e >= 0 && dist_i64(u[best_e].x, u[best_e].y, mate.x, mate.y) <= 48000) {
                goal_x = u[best_e].x + evx[best_e] * 4;
                goal_y = u[best_e].y + evy[best_e] * 4;
            } else {
                goal_x = mate.x; goal_y = mate.y;
            }
        } else if (holder == -1) {
            // Dropped crown: race straight for it unless boost is practically under our feet!
            if (boost_hot && d_boost + 10000 < d_crown) {
                goal_x = boost_x; goal_y = boost_y;
            } else {
                goal_x = crown_x; goal_y = crown_y;
            }
        } else {
            // Enemy holds crown: prioritize boost only if very close, else rush best_e / crown holder!
            if (boost_hot && d_boost < 16000 && (!u[holder].visible || dist_i64(me.x, me.y, crown_x, crown_y) > 15000)) {
                goal_x = boost_x; goal_y = boost_y;
            } else if (best_e >= 0) {
                // Close straight onto best_e (which already heavily weights holder + low HP + mate_focus!)
                goal_x = u[best_e].x + evx[best_e] * 4;
                goal_y = u[best_e].y + evy[best_e] * 4;
                // Slightly step toward enemy's back when in close range and they aren't facing away already
                const i64 de = dist_i64(me.x, me.y, u[best_e].x, u[best_e].y);
                if (de > 5500 && de < 16000 && u[best_e].shield == 0) {
                    const i64 behind = norm_mdeg(u[best_e].dir + 180000);
                    const i64 bx = u[best_e].x + tdiv(4500 * cos_mdeg(behind), TRIG_SCALE);
                    const i64 by = u[best_e].y + tdiv(4500 * sin_mdeg(behind), TRIG_SCALE);
                    if (point_open(bx, by, my_rad)) { goal_x = bx; goal_y = by; }
                }
            } else {
                goal_x = crown_x; goal_y = crown_y;
            }
        }

        const bool aggressive_ignore_proj = (best_e >= 0 && dist_i64(me.x, me.y, u[best_e].x, u[best_e].y) <= 13000 && me.hp >= 3500);
        i64 move_dir = nav_to(me, goal_x, goal_y, projs, mstate, mx, my, mr, t, aggressive_ignore_proj);
        if (stuck_t >= 5) {
            move_dir = steer_dir(me, norm_mdeg(move_dir + (stuck_t % 10 < 5 ? 75000 : -75000)),
                                 projs, mstate, mx, my, mr, t, true);
        }
        return emit(ACT_MOVE, move_dir, 1000);
    }

    int run() {
        {
            std::istringstream iss(next_line());
            iss >> cfg.steps >> cfg.hex_r >> cfg.hex_h >> cfg.spawn_r
                >> cfg.zone_x >> cfg.zone_y >> cfg.zone_r
                >> cfg.hp_item_x >> cfg.sp_item_x >> cfg.item_r;
        }
        int n_teams = 3, n_active = 6, coord_mode = 1;
        i64 step_ms = 0, first_ms = 0;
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
            iss >> round_idx >> np;
            for (int i = 0; i < np && i < 3; ++i) iss >> prev_scores[i];
        }
        for (int i = 0; i < 6; ++i) {
            std::istringstream iss(next_line());
            iss >> prev_los[i].body >> prev_los[i].main_w >> prev_los[i].sub_w
                >> prev_los[i].move_s >> prev_los[i].def_s >> prev_los[i].ult_s;
        }

        Loadout init_lo = choose_init_loadout();
        std::cout << init_lo.body << ' ' << init_lo.main_w << ' ' << init_lo.sub_w << ' '
                  << init_lo.move_s << ' ' << init_lo.def_s << ' ' << init_lo.ult_s << std::endl;

        Loadout init_los[6]{};
        for (int i = 0; i < 6; ++i) {
            std::istringstream iss(next_line());
            iss >> init_los[i].body >> init_los[i].main_w >> init_los[i].sub_w
                >> init_los[i].move_s >> init_los[i].def_s >> init_los[i].ult_s;
        }
        std::cout << 0 << std::endl;

        next_line();
        Loadout keep = init_los[abs_slot];
        std::cout << keep.body << ' ' << keep.main_w << ' ' << keep.sub_w << ' '
                  << keep.move_s << ' ' << keep.def_s << ' ' << keep.ult_s << std::endl;

        for (int i = 0; i < 6; ++i) {
            std::istringstream iss(next_line());
            iss >> los[i].body >> los[i].main_w >> los[i].sub_w
                >> los[i].move_s >> los[i].def_s >> los[i].ult_s;
            unit_rad[i] = body_radius_val(los[i].body);
            unit_spd[i] = body_speed_val(los[i].body);
        }

        grid.build(cfg, unit_rad[abs_slot]);

        std::string step_line;
        while (std::getline(std::cin, step_line)) {
            if (!step_line.empty() && step_line.back() == '\r') step_line.pop_back();
            if (step_line.empty()) continue;
            std::istringstream hdr(step_line);
            i64 t = 0, left = 0;
            int nt = 3;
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
            i64 crown_x = 0, crown_y = 0, hold0 = 0, hold1 = 0, hold2 = 0;
            int holder = -1, mstate = 0, mowner = -1;
            i64 mhp = 25000, mcd = 0, mx = 0, my = 0, mr = 25000;
            int boost_on = 0;
            i64 boost_tmr = 0;
            for (size_t i = 0; i < n_ext; ++i) {
                std::string ln = next_line();
                if (ln.rfind("CROWN ", 0) == 0) {
                    std::istringstream cs(ln.substr(6));
                    cs >> crown_x >> crown_y >> holder >> hold0 >> hold1 >> hold2;
                } else if (ln.rfind("MORTAR ", 0) == 0) {
                    std::istringstream ms(ln.substr(7));
                    ms >> mstate >> mhp >> mcd >> mowner >> mx >> my >> mr;
                } else if (ln.rfind("BOOST ", 0) == 0) {
                    std::istringstream bs(ln.substr(6));
                    bs >> boost_on >> boost_tmr >> boost_x >> boost_y;
                }
            }
            (void)mowner;

            const Action a = decide(t, u, projs, scores, crown_x, crown_y, holder,
                                    mstate, mhp, mcd, mx, my, mr, boost_on, boost_tmr);
            record_cmd(t, a.kind);
            std::cout << a.kind << ' ' << a.arg0 << ' ' << a.arg1 << ' ' << a.arg2 << ' ' << a.msg << '\n' << std::flush;
        }
        return 0;
    }
};

} // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    const std::string header = next_line();
    std::istringstream iss(header);
    std::string magic, mode;
    int proto = 0, rev = 0;
    if (!(iss >> magic >> proto >> mode >> rev)) return 0;

    static Bot bot;
    return bot.run();
}
