// HexArena S2 Team3 Crown Lake V3b Bot - Seat 0 (p3)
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

// =========================================================================
// Crown Walk Navigation Grid (hex + walls + lake + bridges + spawn gates)
// =========================================================================
struct CrownNav {
    static constexpr int NX = 67;
    static constexpr int NY = 59;
    static constexpr i64 CELL = 3000;
    static constexpr i64 OX = -99000;
    static constexpr i64 OY = -87000;

    bool node_ok[3][NY][NX]{};
    uint8_t edge_mask[3][NY][NX]{};

    static constexpr int DX[8] = {1, -1, 0, 0, 1, 1, -1, -1};
    static constexpr int DY[8] = {0, 0, 1, -1, 1, -1, 1, -1};
    static constexpr int COST[8] = {10, 10, 10, 10, 14, 14, 14, 14};

    static i64 rad_for_body(int b) { return b == 0 ? 1500 : (b == 1 ? 1000 : 600); }

    static bool point_outside_gates(const Config& cfg, i64 x, i64 y, i64 rad) {
        for (const auto& g : cfg.crown_gates) {
            if (dist2(x, y, g.x, g.y) < (g.r + rad) * (g.r + rad)) return false;
        }
        return true;
    }

    static bool static_point_ok(const Game& g, i64 x, i64 y, i64 rad) {
        if (!g.point_legal_for_unit(x, y, rad, false)) return false;
        if (!point_outside_gates(g.cfg, x, y, rad)) return false;
        return true;
    }

    static bool can_walk_direct(const Game& g, i64 x0, i64 y0, i64 x1, i64 y1, i64 rad) {
        if (!g.point_legal_for_unit(x1, y1, rad, false)) return false;
        if (NavGrid::segment_hits_obstacle(g.cfg, x0, y0, x1, y1, rad - 1, true)) return false;
        if (g.crown_blocks(x0, y0, x1, y1, rad, false)) return false;
        return true;
    }

    void build(const Game& g) {
        for (int b = 0; b < 3; ++b) {
            const i64 rad = rad_for_body(b);
            for (int iy = 0; iy < NY; ++iy) {
                for (int ix = 0; ix < NX; ++ix) {
                    const i64 x = OX + ix * CELL, y = OY + iy * CELL;
                    node_ok[b][iy][ix] = static_point_ok(g, x, y, rad);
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
                        if (can_walk_direct(g, x0, y0, x1, y1, rad)) m |= (1u << k);
                    }
                    edge_mask[b][iy][ix] = m;
                }
            }
        }
    }

    std::pair<i64, i64> find_dir(const Game& g, int body, i64 sx, i64 sy, i64 tx, i64 ty) const {
        const i64 rad = rad_for_body(body);
        if (can_walk_direct(g, sx, sy, tx, ty, rad)) {
            return {norm_mdeg(atan2_mdeg(ty - sy, tx - sx)), isqrt(dist2(sx, sy, tx, ty))};
        }

        auto to_ix = [&](i64 x) { return int(iclamp((x - OX + CELL / 2) / CELL, 0, NX - 1)); };
        auto to_iy = [&](i64 y) { return int(iclamp((y - OY + CELL / 2) / CELL, 0, NY - 1)); };

        int six = to_ix(sx), siy = to_iy(sy);
        int tix = to_ix(tx), tiy = to_iy(ty);

        auto nearest_ok = [&](int cx, int cy, i64 wx, i64 wy) -> std::pair<int, int> {
            if (node_ok[body][cy][cx]) return {cx, cy};
            i64 bd = (1LL << 60);
            int bx = cx, by = cy;
            for (int r = 1; r <= 8; ++r) {
                for (int dy = -r; dy <= r; ++dy) {
                    for (int dx = -r; dx <= r; ++dx) {
                        const int nx = cx + dx, ny = cy + dy;
                        if (nx < 0 || nx >= NX || ny < 0 || ny >= NY) continue;
                        if (!node_ok[body][ny][nx]) continue;
                        const i64 px = OX + nx * CELL, py = OY + ny * CELL;
                        if (!can_walk_direct(g, wx, wy, px, py, rad) && r <= 2) {
                            // still allow if just exiting gate
                        }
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

        static int dist_arr[NY][NX];
        static int parent[NY][NX];
        for (int y = 0; y < NY; ++y)
            for (int x = 0; x < NX; ++x) { dist_arr[y][x] = 1e9; parent[y][x] = -1; }

        struct QN {
            int d, x, y;
            bool operator>(const QN& o) const { return d > o.d; }
        };
        std::priority_queue<QN, std::vector<QN>, std::greater<QN>> pq;
        dist_arr[tiy][tix] = 0;
        pq.push({0, tix, tiy});

        while (!pq.empty()) {
            auto cur = pq.top(); pq.pop();
            if (cur.d > dist_arr[cur.y][cur.x]) continue;
            if (cur.x == six && cur.y == siy) break;
            const uint8_t em = edge_mask[body][cur.y][cur.x];
            for (int k = 0; k < 8; ++k) {
                if (!(em & (1u << k))) continue;
                const int nx = cur.x + DX[k], ny = cur.y + DY[k];
                const int nd = cur.d + COST[k];
                if (nd < dist_arr[ny][nx]) {
                    dist_arr[ny][nx] = nd;
                    parent[ny][nx] = cur.y * NX + cur.x;
                    pq.push({nd, nx, ny});
                }
            }
        }

        if (dist_arr[siy][six] >= 1e9) {
            return {norm_mdeg(atan2_mdeg(ty - sy, tx - sx)), isqrt(dist2(sx, sy, tx, ty))};
        }

        std::vector<std::pair<i64, i64>> pts;
        int cx = six, cy = siy;
        for (int step = 0; step < 200; ++step) {
            pts.push_back({OX + cx * CELL, OY + cy * CELL});
            int p = parent[cy][cx];
            if (p < 0) break;
            cx = p % NX;
            cy = p / NX;
        }
        pts.push_back({tx, ty});

        std::pair<i64, i64> best_wp = pts.size() > 1 ? pts[1] : pts[0];
        for (int idx = int(pts.size()) - 1; idx >= 1; --idx) {
            if (can_walk_direct(g, sx, sy, pts[idx].first, pts[idx].second, rad)) {
                best_wp = pts[idx];
                break;
            }
        }
        const i64 est_len = i64(dist_arr[siy][six]) * (CELL / 10);
        return {norm_mdeg(atan2_mdeg(best_wp.second - sy, best_wp.first - sx)), est_len};
    }
};

struct EnemyTrack {
    bool valid = false;
    i64 last_t = -100;
    i64 lx = 0, ly = 0;
    i64 vx = 0, vy = 0;
};

struct SelfPred {
    i64 x = 0, y = 0, dir = 0;
    i64 hp = 0, max_hp = 0, shield = 0, sp = 0;
    i64 radius = 600, base_speed = 750;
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

struct CrownBot {
    Config cfg;
    Game sim;
    CrownNav cnav;
    int team_idx = 0;
    int slot_in_team = 0;
    int abs_slot = 0;
    int mate_slot = 1;

    Loadout los[6]{};
    Loadout my_lo{};

    std::array<Action, 3> sent_q{};
    bool double_armed_shadow = false;
    i64 double_aim_shadow = 0;
    i64 last_double_fire_cd = 0;
    bool last_empowered_sniper_windup = false;

    std::array<EnemyTrack, 6> etracks{};

    // Crown extensions
    i64 crown_x = 0, crown_y = 0;
    int crown_holder = -1;
    i64 hold_ticks[3]{0, 0, 0};
    i64 scores[3]{0, 0, 0};
    int m_state = 0, m_owner = -1;
    i64 m_hp = 25000, m_cd = 0, m_x = 0, m_y = 0, m_rad = 25000;
    i64 m_warn_start_t = -1000;
    int last_m_state = 0;
    int boost_on = 0;
    i64 boost_tmr = 900, boost_x = 0, boost_y = 0;

    i64 round_idx = 0;
    i64 prev_scores[3]{-1, -1, -1};
    Loadout prev_los[6]{};

    static Loadout default_loadout(int seat) {
        if (seat == 0) {
            // Durable Med Blade/Blade Brawler & Assassin with Growth sustain (best synergy with p9 v4)
            return {BODY_MEDIUM, WEP_BLADE, WEP_BLADE, MOVE_HASTE, DEF_GROWTH, ULT_PHANTOM, true};
        }
        // Fast Small Skirmisher / Crown & Boost Grabber / Support
        return {BODY_SMALL, WEP_ENERGY, WEP_BLADE, MOVE_HASTE, DEF_SHIELD, ULT_BLESS, true};
    }

    bool can_shot_hit(i64 x0, i64 y0, i64 x1, i64 y1, i64 rad) const {
        if (!NavGrid::inside_hex(cfg, x1, y1, 0)) return false;
        if (NavGrid::segment_hits_wall(cfg, x0, y0, x1, y1, rad)) return false;
        if (sim.crown_blocks(x0, y0, x1, y1, rad, true)) return false;
        return true;
    }

    bool inside_own_gate(i64 x, i64 y) const {
        if (team_idx < 0 || team_idx >= int(cfg.crown_gates.size())) return false;
        const auto& g = cfg.crown_gates[team_idx];
        return dist2(x, y, g.x, g.y) < g.r * g.r;
    }

    SelfPred predict_self_3ticks(const UnitObs& u0, bool holding_crown) const {
        SelfPred s;
        s.alive = (u0.alive != 0);
        if (!s.alive) return s;
        s.x = u0.x; s.y = u0.y; s.dir = u0.dir;
        s.hp = u0.hp; s.max_hp = u0.max_hp; s.shield = u0.shield; s.sp = u0.sp;
        s.radius = CrownNav::rad_for_body(my_lo.body);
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

        auto c_cd = [&](i64 base) { return holding_crown ? (base * 4 + 2) / 5 : base; };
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
            if (s.empower_blade_t > 0) --s.empower_blade_t;
            if (s.phantom_t > 0) --s.phantom_t;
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
            if (s.laser_t > 0) {
                --s.laser_t;
                if (a.kind == ACT_ULT) {
                    s.laser_dir = norm_mdeg(s.laser_dir + iclamp(angle_diff_mdeg(s.laser_dir, a.arg0), -200LL, 200LL));
                    s.dir = s.laser_dir;
                }
            }
            if (s.windup_t > 0) {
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
            if (in_stun || in_rec || s.laser_t > 0) continue;

            if (a.kind == ACT_MOVE) {
                s.dir = norm_mdeg(a.arg0);
                const i64 h = (s.spawn_haste_t > 0 ? 50 : 0) + (s.haste_t > 0 ? 50 : 0) +
                              (s.phantom_t > 0 ? 50 : 0) + (s.empower_blade_t > 0 ? 25 : 0);
                const i64 pct = iclamp(100 + h - s.slow_pct, 20LL, 240LL);
                const i64 pm = (a.arg1 > 0 && a.arg1 < 1000) ? a.arg1 : 1000;
                const i64 spd = tdiv(s.base_speed * pct * pm, 100000LL);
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
                        if (main) s.cd_main = c_cd(over ? 12 : 18); else s.cd_sub = c_cd(36);
                        s.recovery_t = over ? 1 : 2;
                    } else if (w == WEP_BLADE) {
                        if (main) s.cd_main = c_cd(36); else s.cd_sub = c_cd(72);
                        s.windup_t = 4; s.windup_kind = main ? 1 : 2; s.windup_arg0 = norm_mdeg(a.arg0);
                        if (main && s.empower_blade_t > 0) s.empower_blade_t = 0;
                    } else if (w == WEP_STAFF) {
                        if (main) s.cd_main = c_cd(50); else s.cd_sub = c_cd(100);
                        s.recovery_t = 4;
                    }
                }
            } else if (a.kind == ACT_SKILL && s.cd_skill == 0) {
                s.spawn_haste_t = 0;
                if (my_lo.main_w == WEP_ENERGY) { s.cd_skill = c_cd(240); s.overload_t = 80; }
                else if (my_lo.main_w == WEP_BLADE) { s.cd_skill = c_cd(160); s.empower_blade_t = 60; }
            } else if (a.kind == ACT_MOVE_SKILL && s.cd_move == 0) {
                s.spawn_haste_t = 0; s.slow_t = 0; s.slow_pct = 0;
                if (my_lo.move_s == MOVE_HASTE) { s.cd_move = 420; s.haste_t = 100; }
                else if (my_lo.move_s == MOVE_STEALTH) { s.cd_move = 420; s.stealth_t = 80; }
            } else if (a.kind == ACT_DEF_SKILL && s.cd_def == 0) {
                s.spawn_haste_t = 0;
                if (my_lo.def_s == DEF_SHIELD) s.cd_def = c_cd(480);
                else if (my_lo.def_s == DEF_GROWTH) s.cd_def = c_cd(600);
                else if (my_lo.def_s == DEF_DEFLECT) { s.cd_def = c_cd(320); s.deflect_delay_t = 1; }
            } else if (a.kind == ACT_ULT && s.sp >= cfg.sp_max) {
                s.spawn_haste_t = 0; s.sp = 0;
                if (my_lo.ult_s == ULT_PHANTOM) { s.windup_t = 16; s.windup_kind = 8; }
                else if (my_lo.ult_s == ULT_DEATH) { s.windup_t = 20; s.windup_kind = 7; }
                else if (my_lo.ult_s == ULT_LASER) { s.windup_t = 20; s.windup_kind = 6; s.windup_arg0 = norm_mdeg(a.arg0); }
            } else if (a.kind == ACT_FACILITY) {
                s.spawn_haste_t = 0;
                s.recovery_t = imax(s.recovery_t, 6LL);
            }
        }
        return s;
    }

    i64 point_danger(i64 x, i64 y, i64 rad, const std::vector<ProjObs>& projs, const UnitObs (&u)[6], i64 t) const {
        i64 d = 0;
        for (const auto& pr : projs) {
            if (pr.team == team_idx) continue;
            if (pr.kind == 3) {
                if (dist2(x, y, pr.x, pr.y) < 10000LL * 10000LL) d += 6000;
                continue;
            }
            const i64 reach = rad + pr.radius - 100;
            const i64 ex = pr.x + pr.vx * 12, ey = pr.y + pr.vy * 12;
            if (Game::seg_circle_dist2(pr.x, pr.y, ex, ey, x, y) <= reach * reach) {
                if (!NavGrid::segment_hits_wall(cfg, pr.x, pr.y, x, y, pr.radius)) {
                    d += (pr.kind == 1 || pr.kind == 2) ? 3500 : 1600;
                }
            }
        }
        if (m_state == 2) {
            const i64 rem = (m_warn_start_t + Game::MORTAR_FLIGHT) - t;
            if (rem >= 0 && rem <= 50) {
                const i64 dd = isqrt(dist2(x, y, m_x, m_y));
                if (dd <= m_rad + 1000) {
                    const i64 urg = rem <= 24 ? 90 : 25;
                    d += (220 - dd / 150) * urg;
                }
            }
        }
        for (int i = 0; i < 6; ++i) {
            if (i / 2 == team_idx || !u[i].alive || !u[i].visible) continue;
            if (u[i].laser_t > 0) {
                Game::LaserBeam beam(u[i].x, u[i].y, CrownNav::rad_for_body(los[i].body), u[i].dir);
                if (beam.contains(x, y, rad)) d += 5000;
            }
            // Respect threatening enemy blade windup when kiting / carrying crown
            if ((u[i].windup_kind == 1 || u[i].windup_kind == 2) && u[i].windup_t > 0) {
                if (dist2(x, y, u[i].x, u[i].y) <= 8500LL * 8500LL) d += 2500;
            }
            // Sidestep Sniper windup & double-shot rays before release
            if (((u[i].windup_kind == 3 || u[i].windup_kind == 4) && u[i].windup_t > 0 && u[i].windup_t <= 10) ||
                u[i].windup_kind == 9) {
                const i64 aim_a = (u[i].windup_kind == 9) ? u[i].dir : u[i].windup_arg0;
                const i64 ex = u[i].x + tdiv(78000LL * cos_mdeg(aim_a), TRIG_SCALE);
                const i64 ey = u[i].y + tdiv(78000LL * sin_mdeg(aim_a), TRIG_SCALE);
                const i64 sreach = rad + 1300;
                const i64 sd2 = Game::seg_circle_dist2(u[i].x, u[i].y, ex, ey, x, y);
                if (sd2 <= sreach * sreach && !NavGrid::segment_hits_wall(cfg, u[i].x, u[i].y, x, y, 400)) {
                    const i64 bonus = (u[i].windup_kind == 9) ? 800LL : 0LL;
                    d += imax(800LL, 5600LL - isqrt(sd2) * 2) + bonus;
                }
            }
        }
        return d;
    }

    Action smart_move(const SelfPred& sp, i64 tx, i64 ty, const std::vector<ProjObs>& projs, const UnitObs (&u)[6], i64 t) const {
        auto [nav_dir, nav_len] = cnav.find_dir(sim, my_lo.body, sp.x, sp.y, tx, ty);
        (void)nav_len;
        const i64 cur_danger = point_danger(sp.x, sp.y, sp.radius, projs, u, t);
        i64 best_dir = nav_dir;
        i64 best_score = -1e15;
        const i64 step_d = imax(700LL, sp.base_speed * 2);
        for (int k = 0; k < 16; ++k) {
            const i64 d = norm_mdeg(nav_dir + k * 22500);
            const i64 nx = sp.x + tdiv(step_d * cos_mdeg(d), TRIG_SCALE);
            const i64 ny = sp.y + tdiv(step_d * sin_mdeg(d), TRIG_SCALE);
            if (!CrownNav::can_walk_direct(sim, sp.x, sp.y, nx, ny, sp.radius)) continue;
            if (u[mate_slot].alive) {
                const i64 rr = sp.radius + CrownNav::rad_for_body(los[mate_slot].body);
                if (dist2(nx, ny, u[mate_slot].x, u[mate_slot].y) < rr * rr) continue;
            }
            const i64 dang = point_danger(nx, ny, sp.radius, projs, u, t);
            const i64 align = (180000 - iabs(angle_diff_mdeg(d, nav_dir))) / 120;
            const i64 sc = align - dang;
            if (sc > best_score) { best_score = sc; best_dir = d; }
        }
        if (dist2(sp.x, sp.y, tx, ty) < 2000LL * 2000LL && cur_danger < -best_score) {
            return {ACT_NONE, 0, 0, 0, 0, true};
        }
        return {ACT_MOVE, best_dir, 1000, 0, 0, true};
    }

    i64 predict_aim_dir(const SelfPred& sp, const UnitObs& target, int idx, i64 proj_speed) const {
        const i64 d = isqrt(dist2(sp.x, sp.y, target.x, target.y));
        const i64 dt = iclamp(tdiv(d, imax(1LL, proj_speed)) + 1, 0LL, 25LL);
        i64 px = iclamp(target.x + etracks[idx].vx * dt, -98000LL, 98000LL);
        i64 py = iclamp(target.y + etracks[idx].vy * dt, -84000LL, 84000LL);
        return norm_mdeg(atan2_mdeg(py - sp.y, px - sp.x));
    }

    Action decide(i64 t, const UnitObs (&u)[6], const std::vector<ProjObs>& projs) {
        for (int i = 0; i < 6; ++i) {
            if (!u[i].alive || !u[i].visible) {
                sim.units[i].alive = false;
                etracks[i].valid = false;
                etracks[i].vx = etracks[i].vy = 0;
                continue;
            }
            sim.units[i].alive = true;
            sim.units[i].x = u[i].x; sim.units[i].y = u[i].y; sim.units[i].dir = u[i].dir;
            sim.units[i].hp = u[i].hp; sim.units[i].shield = u[i].shield;
            sim.units[i].radius = CrownNav::rad_for_body(los[i].body);
            if (etracks[i].valid && etracks[i].last_t == t - 1) {
                etracks[i].vx = (etracks[i].vx + (u[i].x - etracks[i].lx) * 2) / 3;
                etracks[i].vy = (etracks[i].vy + (u[i].y - etracks[i].ly) * 2) / 3;
            } else {
                etracks[i].vx = etracks[i].vy = 0;
            }
            etracks[i].valid = true; etracks[i].last_t = t;
            etracks[i].lx = u[i].x; etracks[i].ly = u[i].y;
        }

        if (!u[abs_slot].alive) {
            sent_q = {};
            return {ACT_NONE, 0, 0, 0, 0, true};
        }

        const bool i_hold = (crown_holder == abs_slot);
        const bool mate_holds = (crown_holder == mate_slot);
        const bool team_holds = i_hold || mate_holds;
        const SelfPred sp = predict_self_3ticks(u[abs_slot], i_hold);

        i64 msg_out = 0; // Team3 msg: 1..6=focus(slot+1), 10=need shield/help, 11=boost, 12=mortar, 0=none
        auto emit = [&](Action a) -> Action {
            a.msg = msg_out;
            sent_q[0] = sent_q[1];
            sent_q[1] = sent_q[2];
            sent_q[2] = a;
            return a;
        };

        if (sp.dash_t > 0 || sp.stun_t > 0 || sp.recovery_t > 0) {
            return emit({ACT_NONE, 0, 0, 0, 0, true});
        }

        // Decode teammate msg (1..6=focus target slot+1, 10=need shield/help, 11=taking boost, 12=firing mortar)
        int mate_tgt = -1;
        bool mate_need_help = false, mate_doing_boost = false, mate_doing_mortar = false;
        if (u[mate_slot].alive) {
            const int mm = int(u[mate_slot].msg);
            if (mm >= 1 && mm <= 6) {
                const int mt = mm - 1;
                if (mt / 2 != team_idx && u[mt].alive && u[mt].visible) mate_tgt = mt;
            } else if (mm == 10) {
                mate_need_help = true;
            } else if (mm == 11) {
                mate_doing_boost = true;
            } else if (mm == 12) {
                mate_doing_mortar = true;
            }
        }

        // Identify leading enemy team
        int lead_enemy_team = -1;
        i64 lead_enemy_sc = -1;
        for (int tm = 0; tm < 3; ++tm) {
            if (tm == team_idx) continue;
            if (scores[tm] > lead_enemy_sc) { lead_enemy_sc = scores[tm]; lead_enemy_team = tm; }
        }

        // Choose best visible enemy target
        int best_enemy = -1;
        i64 best_sc = -1e15;
        i64 nearest_enemy_d = 1e9;
        int enemy_cluster_cnt = 0;
        for (int i = 0; i < 6; ++i) {
            if (i / 2 == team_idx || !u[i].alive || !u[i].visible) continue;
            const i64 d = isqrt(dist2(sp.x, sp.y, u[i].x, u[i].y));
            nearest_enemy_d = imin(nearest_enemy_d, d);
            if (d <= 35000) ++enemy_cluster_cnt;
            i64 sc = 60000 - d - (u[i].hp + u[i].shield) * 2;
            if (i == crown_holder) sc += 32000;
            if (i / 2 == lead_enemy_team) sc += 8000;
            if (i == mate_tgt) sc += 15000;
            if (u[mate_slot].alive && dist2(u[i].x, u[i].y, u[mate_slot].x, u[mate_slot].y) <= 13000LL * 13000LL &&
                (mate_holds || u[mate_slot].hp * 100 <= u[mate_slot].max_hp * 65 || mate_need_help)) {
                sc += 18000; // Intercept threat attacking crown-holding or distressed teammate!
            }
            if (u[i].invuln_t > 2) sc -= 45000;
            if (u[i].stun_t > 0) sc += 10000;
            if (u[i].hp + u[i].shield <= 5500) sc += 16000; // kill steal!
            if (sc > best_sc) { best_sc = sc; best_enemy = i; }
        }
        const bool i_need_help = ((i_hold && (sp.hp * 100 <= sp.max_hp * 72 || nearest_enemy_d <= 14000)) ||
                                  (sp.hp * 100 <= sp.max_hp * 50 && nearest_enemy_d <= 18000));
        if (i_need_help) msg_out = 10;
        else if (best_enemy >= 0) msg_out = best_enemy + 1;

        // Blade windup continuation
        if (sp.windup_t > 0 && (sp.windup_kind == 1 || sp.windup_kind == 2)) {
            const i64 act = (sp.windup_kind == 1) ? ACT_PRIMARY : ACT_SECONDARY;
            if (best_enemy >= 0) {
                const auto& tg = u[best_enemy];
                const i64 d = isqrt(dist2(sp.x, sp.y, tg.x, tg.y));
                const i64 aim = predict_aim_dir(sp, tg, best_enemy, 100000);
                if (i_hold && sp.hp < sp.max_hp / 2 && d > 5000) {
                    return emit({act, aim, 0, 0, 0, true});
                }
                return emit({act, aim, (d > 4000 && d < 12000) ? 1000LL : 0LL, 0, 0, true});
            }
            return emit({act, sp.windup_arg0, 0, 0, 0, true});
        }

        if (sp.laser_t > 0 || (sp.windup_t > 0 && sp.windup_kind == 6)) {
            i64 ang = sp.windup_t > 0 ? sp.windup_arg0 : sp.laser_dir;
            if (best_enemy >= 0) ang = predict_aim_dir(sp, u[best_enemy], best_enemy, 50000);
            return emit({ACT_ULT, ang, 0, 0, 0, true});
        }

        // Urgent mortar dodge check (trigger slightly earlier only if trapped in lethal core)
        bool mortar_urgent = false;
        if (m_state == 2) {
            const i64 rem = (m_warn_start_t + Game::MORTAR_FLIGHT) - t;
            const i64 dd = isqrt(dist2(sp.x, sp.y, m_x, m_y));
            const i64 lim = (dd <= 13000 && sp.hp + sp.shield <= 7000) ? 28 : 24;
            if (rem >= 0 && rem <= lim && dd <= m_rad + 1500) {
                mortar_urgent = true;
            }
        }

        // ---- Macro Goal Selection ----
        i64 goal_x = crown_x, goal_y = crown_y;

        // 1) Boost item priority when active or spawning very soon nearby (defer if teammate announced boost run)
        bool want_boost = (!mate_doing_boost) && (boost_on || boost_tmr <= 25) &&
                          dist2(sp.x, sp.y, boost_x, boost_y) <= 35000LL * 35000LL &&
                          !(crown_holder < 0 && dist2(sp.x, sp.y, crown_x, crown_y) < dist2(sp.x, sp.y, boost_x, boost_y));

        // 2) Mortar firing check (within inner island & mortar ready & enemies clustered)
        bool want_mortar = false;
        i64 mortar_aim_x = crown_x, mortar_aim_y = crown_y;
        if (cfg.lake.on && cfg.lake.mortar && !mate_doing_mortar && m_hp > 0 && m_cd == 0 && !i_hold) {
            // Find best target spot for mortar (prefer crown holder or 2+ enemies)
            i64 best_ms = 0;
            std::vector<std::pair<i64, i64>> cands;
            for (int i = 0; i < 6; ++i) {
                if (i / 2 == team_idx || !u[i].alive || !u[i].visible) continue;
                cands.push_back({iclamp(u[i].x + etracks[i].vx * 35, -95000LL, 95000LL),
                                 iclamp(u[i].y + etracks[i].vy * 35, -82000LL, 82000LL)});
            }
            if (crown_holder < 0 && !team_holds) cands.push_back({crown_x, crown_y});
            for (const auto& c : cands) {
                i64 ms = 0;
                for (int i = 0; i < 6; ++i) {
                    if (!u[i].alive || !u[i].visible) continue;
                    const i64 d = isqrt(dist2(c.first, c.second, u[i].x + etracks[i].vx * 35, u[i].y + etracks[i].vy * 35));
                    if (d <= 24000) {
                        const i64 val = (25000 - d) / 100;
                        if (i / 2 == team_idx) ms -= val * 2;
                        else ms += val + (i == crown_holder ? 200 : 0);
                    }
                }
                if (ms > best_ms) { best_ms = ms; mortar_aim_x = c.first; mortar_aim_y = c.second; }
            }
            const i64 d_to_m = isqrt(dist2(sp.x, sp.y, cfg.lake.mx, cfg.lake.my));
            const i64 max_m_dist = (my_lo.main_w == WEP_BLADE) ? 13000LL : 26000LL;
            const i64 min_m_score = (my_lo.main_w == WEP_BLADE) ? 240LL : 175LL;
            if (best_ms >= min_m_score && d_to_m <= max_m_dist && !mortar_urgent &&
                nearest_enemy_d > 11000 &&
                !(crown_holder < 0 && dist2(sp.x, sp.y, crown_x, crown_y) <= 18000LL * 18000LL)) {
                want_mortar = true;
            }
        }
        if (!i_need_help) {
            if (want_boost) msg_out = 11;
            else if (want_mortar) msg_out = 12;
        }

        if (mortar_urgent) {
            const i64 away = atan2_mdeg(sp.y - m_y, sp.x - m_x);
            goal_x = iclamp(m_x + tdiv(32000 * cos_mdeg(away), TRIG_SCALE), -92000LL, 92000LL);
            goal_y = iclamp(m_y + tdiv(32000 * sin_mdeg(away), TRIG_SCALE), -80000LL, 80000LL);
        } else if (want_boost) {
            goal_x = boost_x; goal_y = boost_y;
        } else if (want_mortar) {
            if (dist2(sp.x, sp.y, cfg.lake.mx, cfg.lake.my) <= 5300LL * 5300LL &&
                NavGrid::inside_hex(cfg, mortar_aim_x, mortar_aim_y, 0)) {
                return emit({ACT_FACILITY, 2, mortar_aim_x, mortar_aim_y, 0, true});
            }
            goal_x = cfg.lake.mx; goal_y = cfg.lake.my;
        } else if (i_hold) {
            // Holding Crown! Sample legal walkable destinations on inner island / bridges to kite cleanly without aiming into lake water!
            if (best_enemy >= 0 && nearest_enemy_d <= 22000) {
                i64 best_kx = 0, best_ky = 0, best_ksc = -1e15;
                for (int r_step : {9000, 16000, 26000}) {
                    for (int k = 0; k < 12; ++k) {
                        const i64 ang = k * 30000;
                        const i64 cx = sp.x + tdiv(r_step * cos_mdeg(ang), TRIG_SCALE);
                        const i64 cy = sp.y + tdiv(r_step * sin_mdeg(ang), TRIG_SCALE);
                        if (!CrownNav::static_point_ok(sim, cx, cy, sp.radius)) continue;
                        i64 min_ed = 1e9;
                        for (int i = 0; i < 6; ++i) {
                            if (i / 2 == team_idx || !u[i].alive || !u[i].visible) continue;
                            min_ed = imin(min_ed, isqrt(dist2(cx, cy, u[i].x, u[i].y)));
                        }
                        const i64 mate_d = u[mate_slot].alive ? isqrt(dist2(cx, cy, u[mate_slot].x, u[mate_slot].y)) : 0;
                        const i64 self_d = isqrt(dist2(sp.x, sp.y, cx, cy));
                        const i64 center_d = isqrt(dist2(0, 0, cx, cy));
                        i64 sc = min_ed * 3 - mate_d / 3 - self_d / 4 - center_d / 8;
                        if (sc > best_ksc) { best_ksc = sc; best_kx = cx; best_ky = cy; }
                    }
                }
                if (best_ksc > -1e14) { goal_x = best_kx; goal_y = best_ky; }
            } else {
                if (u[mate_slot].alive) {
                    goal_x = (u[mate_slot].x * 2) / 3;
                    goal_y = (u[mate_slot].y * 2) / 3;
                } else {
                    goal_x = 0; goal_y = 0;
                }
            }
        } else if (mate_holds) {
            if (best_enemy >= 0 && dist2(u[best_enemy].x, u[best_enemy].y, u[mate_slot].x, u[mate_slot].y) <= 28000LL * 28000LL) {
                goal_x = u[best_enemy].x; goal_y = u[best_enemy].y;
            } else if (best_enemy >= 0 && dist2(sp.x, sp.y, u[best_enemy].x, u[best_enemy].y) <= 22000LL * 22000LL) {
                goal_x = u[best_enemy].x; goal_y = u[best_enemy].y;
            } else {
                goal_x = u[mate_slot].x; goal_y = u[mate_slot].y;
            }
        } else if (crown_holder < 0) {
            // Dropped crown (+25 pts!) or hidden holder: prioritize instant kill if right next to us, else rush crown!
            if (best_enemy >= 0 && u[best_enemy].hp + u[best_enemy].shield <= 4500 &&
                dist2(sp.x, sp.y, u[best_enemy].x, u[best_enemy].y) <= 11000LL * 11000LL) {
                goal_x = u[best_enemy].x; goal_y = u[best_enemy].y;
            } else {
                goal_x = crown_x; goal_y = crown_y;
            }
        } else {
            // Visible enemy holds the crown -> hunt crown holder or steal nearby low-HP kill!
            if (best_enemy >= 0 && best_enemy != crown_holder &&
                u[best_enemy].hp + u[best_enemy].shield <= 4500 &&
                dist2(sp.x, sp.y, u[best_enemy].x, u[best_enemy].y) <= 20000LL * 20000LL) {
                goal_x = u[best_enemy].x; goal_y = u[best_enemy].y;
            } else {
                goal_x = crown_x; goal_y = crown_y;
            }
        }

        // ---- Defensive Skills ----
        if (my_lo.def_s == DEF_SHIELD && sp.cd_def == 0) {
            int sh_tg = -1;
            bool mate_in_danger = false;
            if (mate_holds && u[mate_slot].alive) {
                for (int i = 0; i < 6; ++i) {
                    if (i / 2 != team_idx && u[i].alive && u[i].visible &&
                        dist2(u[mate_slot].x, u[mate_slot].y, u[i].x, u[i].y) <= 22000LL * 22000LL) {
                        mate_in_danger = true; break;
                    }
                }
            }
            if ((mate_holds || mate_need_help) && u[mate_slot].alive && u[mate_slot].shield < 1200 &&
                dist2(sp.x, sp.y, u[mate_slot].x, u[mate_slot].y) <= 16000LL * 16000LL &&
                (mate_in_danger || u[mate_slot].hp < u[mate_slot].max_hp || mate_need_help)) {
                sh_tg = mate_slot;
            } else if (u[mate_slot].alive && u[mate_slot].shield < 800 &&
                       u[mate_slot].hp * 100 / imax(1LL, u[mate_slot].max_hp) < 65 &&
                       dist2(sp.x, sp.y, u[mate_slot].x, u[mate_slot].y) <= 16000LL * 16000LL) {
                sh_tg = mate_slot;
            } else if (sp.shield < 800 && !inside_own_gate(sp.x, sp.y) &&
                       (nearest_enemy_d <= 35000 || mortar_urgent || sp.hp < sp.max_hp * 85 / 100)) {
                sh_tg = abs_slot;
            }
            if (sh_tg >= 0) return emit({ACT_DEF_SKILL, sh_tg, 0, 0, 0, true});
        }
        if (my_lo.def_s == DEF_GROWTH && sp.cd_def == 0 && sp.hp < sp.max_hp * 80 / 100) {
            return emit({ACT_DEF_SKILL, 0, 0, 0, 0, true});
        }

        // ---- Ultimates (SP == 10000) ----
        if (sp.sp >= cfg.sp_max) {
            if (my_lo.ult_s == ULT_BLESS) {
                int btg = -1;
                bool need = false;
                if (mate_holds && u[mate_slot].alive && u[mate_slot].ult_target_cd[ULT_BLESS] == 0 &&
                    dist2(sp.x, sp.y, u[mate_slot].x, u[mate_slot].y) <= BLESS_TARGET_RANGE * BLESS_TARGET_RANGE &&
                    u[mate_slot].hp < u[mate_slot].max_hp * 65 / 100) {
                    btg = mate_slot; need = true;
                } else if (sp.hp < sp.max_hp * 55 / 100 || mortar_urgent || (i_hold && nearest_enemy_d < 10000 && sp.hp < sp.max_hp * 80 / 100)) {
                    if (u[abs_slot].ult_target_cd[ULT_BLESS] == 0) { btg = abs_slot; need = true; }
                } else if (u[mate_slot].alive && u[mate_slot].hp < u[mate_slot].max_hp * 45 / 100 &&
                           u[mate_slot].ult_target_cd[ULT_BLESS] == 0 &&
                           dist2(sp.x, sp.y, u[mate_slot].x, u[mate_slot].y) <= BLESS_TARGET_RANGE * BLESS_TARGET_RANGE) {
                    btg = mate_slot; need = true;
                }
                if (btg >= 0 && need) return emit({ACT_ULT, btg, 0, 0, 0, true});
            } else if (my_lo.ult_s == ULT_PHANTOM) {
                int ptg = -1;
                i64 psc = -1;
                for (int i = 0; i < 6; ++i) {
                    if (i / 2 == team_idx || !u[i].alive || !u[i].visible) continue;
                    if (u[i].ult_target_cd[ULT_PHANTOM] > 0 || u[i].invuln_t > 12) continue;
                    if (u[i].bless_t > 12 && i != crown_holder) continue;
                    const i64 d2 = dist2(sp.x, sp.y, u[i].x, u[i].y);
                    if (d2 > 58000LL * 58000LL) continue;
                    // Don't phantom into a closed spawn gate!
                    bool in_enemy_gate = false;
                    for (const auto& g : cfg.crown_gates) {
                        if (dist2(u[i].x, u[i].y, g.x, g.y) <= (g.r + 1200) * (g.r + 1200)) in_enemy_gate = true;
                    }
                    if (in_enemy_gate) continue;
                    i64 sc = 15000 - (u[i].hp + u[i].shield);
                    if (i == crown_holder) sc += 28000;
                    if (u[i].hp + u[i].shield <= 7000) sc += 12000;
                    if ((los[i].main_w == WEP_SNIPER || los[i].sub_w == WEP_SNIPER) &&
                        sp.hp >= sp.max_hp * 45 / 100) sc += 22000;
                    if (i == mate_tgt && sp.hp >= sp.max_hp * 55 / 100) sc += 12000;
                    if (sc > psc) { psc = sc; ptg = i; }
                }
                // Don't blink into 4 enemies if WE are holding the crown unless finishing a kill safely
                if (ptg >= 0 && (!i_hold || u[ptg].hp + u[ptg].shield <= 5500)) {
                    return emit({ACT_ULT, ptg, 0, 0, 0, true});
                }
            } else if (my_lo.ult_s == ULT_DEATH) {
                int dtg = -1;
                i64 dsc = -1;
                for (int i = 0; i < 6; ++i) {
                    if (i / 2 == team_idx || !u[i].alive || !u[i].visible) continue;
                    if (u[i].ult_target_cd[ULT_DEATH] > 0 || u[i].invuln_t > 15) continue;
                    if (dist2(sp.x, sp.y, u[i].x, u[i].y) > 76000LL * 76000LL) continue;
                    i64 sc = 15000 - (u[i].hp + u[i].shield);
                    if (i == crown_holder) sc += 30000;
                    if (sc > dsc) { dsc = sc; dtg = i; }
                }
                if (dtg >= 0 && !inside_own_gate(sp.x, sp.y)) return emit({ACT_ULT, dtg, 0, 0, 0, true});
            }
        }

        // ---- Weapon Skills & Combat ----
        const bool can_main = (sp.cd_main == 0 && sp.cd_gcd == 0);
        const bool can_sub = (sp.cd_sub == 0 && sp.cd_gcd == 0);

        if (sp.cd_skill == 0 && !mortar_urgent) {
            if (my_lo.main_w == WEP_BLADE && best_enemy >= 0 &&
                dist2(sp.x, sp.y, u[best_enemy].x, u[best_enemy].y) <= 18000LL * 18000LL &&
                !(sp.cd_main == 0 && sp.cd_gcd == 0 && u[best_enemy].hp + u[best_enemy].shield <= 3500 &&
                  dist2(sp.x, sp.y, u[best_enemy].x, u[best_enemy].y) <= 7500LL * 7500LL) &&
                (!i_hold || dist2(sp.x, sp.y, u[best_enemy].x, u[best_enemy].y) <= 10000LL * 10000LL)) {
                return emit({ACT_SKILL, 0, 0, 0, 0, true});
            }
            if (my_lo.main_w == WEP_ENERGY && sp.overload_t == 0 && !inside_own_gate(sp.x, sp.y) &&
                best_enemy >= 0 && dist2(sp.x, sp.y, u[best_enemy].x, u[best_enemy].y) <= 48000LL * 48000LL &&
                can_shot_hit(sp.x, sp.y, u[best_enemy].x, u[best_enemy].y, ENERGY_BOLT_RADIUS)) {
                return emit({ACT_SKILL, 0, 0, 0, 0, true});
            }
        }

        // Blade attack
        for (int is_main : {1, 0}) {
            const int w = is_main ? my_lo.main_w : my_lo.sub_w;
            if (w != WEP_BLADE) continue;
            if (!(is_main ? can_main : can_sub)) continue;
            const i64 act = is_main ? ACT_PRIMARY : ACT_SECONDARY;
            if (best_enemy >= 0) {
                const auto& tg = u[best_enemy];
                const i64 rad = CrownNav::rad_for_body(los[best_enemy].body);
                const i64 reach = sp.radius + 6000 + rad - 100;
                const i64 px = tg.x + etracks[best_enemy].vx * 3;
                const i64 py = tg.y + etracks[best_enemy].vy * 3;
                const i64 margin = (tg.stun_t > 0 || tg.laser_t > 0 || tg.recovery_t > 0) ? 500 : 300;
                if (dist2(sp.x, sp.y, px, py) <= (reach + margin) * (reach + margin) &&
                    dist2(sp.x, sp.y, tg.x, tg.y) <= (reach + 700) * (reach + 700)) {
                    return emit({act, norm_mdeg(atan2_mdeg(py - sp.y, px - sp.x)), 0, 0, 0, true});
                }
            }
            if (!team_holds && crown_holder < 0 && dist2(sp.x, sp.y, crown_x, crown_y) <= 6800LL * 6800LL &&
                cfg.lake.bush(crown_x, crown_y) >= 0) {
                return emit({act, norm_mdeg(atan2_mdeg(crown_y - sp.y, crown_x - sp.x)), 0, 0, 0, true});
            }
        }

        // Energy attack (never shoot while inside own gate, use terrain-clamped prediction!)
        if (!inside_own_gate(sp.x, sp.y) && !mortar_urgent) {
            for (int is_main : {1, 0}) {
                const int w = is_main ? my_lo.main_w : my_lo.sub_w;
                if (w != WEP_ENERGY) continue;
                if (!(is_main ? can_main : can_sub)) continue;
                const i64 act = is_main ? ACT_PRIMARY : ACT_SECONDARY;
                int shoot_tg = -1;
                i64 shoot_aim = 0;
                i64 shoot_sc = -1e15;
                for (int i = 0; i < 6; ++i) {
                    if (i / 2 == team_idx || !u[i].alive || !u[i].visible) continue;
                    const i64 d2 = dist2(sp.x, sp.y, u[i].x, u[i].y);
                    if (d2 > 50000LL * 50000LL || u[i].invuln_t > 2) continue;
                    const i64 d = isqrt(d2);
                    const i64 dt = iclamp(tdiv(d, 2000), 0LL, 24LL);
                    const i64 erad = CrownNav::rad_for_body(los[i].body);
                    auto pred_pos = sim.phase_terrain({u[i].x, u[i].y}, {u[i].x + etracks[i].vx * dt, u[i].y + etracks[i].vy * dt}, erad, false);
                    const i64 aim = norm_mdeg(atan2_mdeg(pred_pos.y - sp.y, pred_pos.x - sp.x));
                    if (u[i].deflect_t > dt && iabs(angle_diff_mdeg(u[i].deflect_dir, norm_mdeg(aim + 180000))) <= 78000) continue;
                    const i64 ox = sp.x + tdiv((sp.radius + 100) * cos_mdeg(aim), TRIG_SCALE);
                    const i64 oy = sp.y + tdiv((sp.radius + 100) * sin_mdeg(aim), TRIG_SCALE);
                    if (!can_shot_hit(ox, oy, pred_pos.x, pred_pos.y, ENERGY_BOLT_RADIUS + 100)) continue;
                    if (!can_shot_hit(ox, oy, u[i].x, u[i].y, ENERGY_BOLT_RADIUS) && d > 20000) continue;
                    i64 sc = 50000 - d / 2 - (u[i].hp + u[i].shield);
                    if (i == crown_holder) sc += 25000;
                    if (u[i].hp + u[i].shield <= 4000) sc += 14000;
                    if (sc > shoot_sc) { shoot_sc = sc; shoot_tg = i; shoot_aim = aim; }
                }
                if (shoot_tg >= 0) return emit({act, shoot_aim, 0, 0, 0, true});
                if (!team_holds && crown_holder < 0 && cfg.lake.bush(crown_x, crown_y) >= 0 &&
                    dist2(sp.x, sp.y, crown_x, crown_y) <= 49000LL * 49000LL &&
                    can_shot_hit(sp.x, sp.y, crown_x, crown_y, ENERGY_BOLT_RADIUS)) {
                    return emit({act, norm_mdeg(atan2_mdeg(crown_y - sp.y, crown_x - sp.x)), 0, 0, 0, true});
                }
            }
        }

        // Haste activation when moving out of gate or chasing/kiting
        if (my_lo.move_s == MOVE_HASTE && sp.cd_move == 0 && sp.spawn_haste_t == 0 && !inside_own_gate(sp.x, sp.y)) {
            if (dist2(sp.x, sp.y, goal_x, goal_y) > 10000LL * 10000LL || i_hold || mortar_urgent) {
                return emit({ACT_MOVE_SKILL, 0, 0, 0, 0, true});
            }
        }

        return emit(smart_move(sp, goal_x, goal_y, projs, u, t));
    }

    int run() {
        cfg.crown = true;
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
        mate_slot = team_idx * 2 + (1 - slot_in_team);
        next_line(); // active_mask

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
                    CrownGate gt; int po = 0;
                    gs >> gt.x >> gt.y >> gt.r >> po;
                    gt.projectile_out = (po != 0);
                    cfg.crown_gates.push_back(gt);
                }
            } else if (tag == "GRASS") {
                size_t cnt = 0; iss >> cnt;
                cfg.lake.grass.clear();
                for (size_t k = 0; k < cnt && i + 1 < map_ext.size(); ++k) {
                    std::istringstream gs(map_ext[++i]);
                    LakeGrass gr{};
                    gs >> gr.x >> gr.y >> gr.rx >> gr.ry;
                    cfg.lake.grass.push_back(gr);
                }
                cfg.lake.bushes = !cfg.lake.grass.empty();
            } else if (tag == "MORTAR") {
                i64 r = 25000, f = 60, ld = 0;
                iss >> cfg.lake.mx >> cfg.lake.my >> r >> f >> ld;
                cfg.lake.mortar = true;
                cfg.lake.mortar_lead = int(ld);
            } else if (tag == "BOOST_POS") {
                cfg.crown_boost_enabled = true;
                iss >> cfg.crown_boost_x >> cfg.crown_boost_y >> cfg.item_r >> cfg.crown_boost_first >> cfg.crown_boost_respawn;
                boost_x = cfg.crown_boost_x; boost_y = cfg.crown_boost_y;
            }
        }

        // History block
        {
            std::istringstream iss(next_line());
            int nprev = 3;
            iss >> round_idx >> nprev;
            for (int k = 0; k < nprev; ++k) {
                i64 sc = -1; iss >> sc;
                if (k < 3) prev_scores[k] = sc;
            }
            for (int i = 0; i < 6; ++i) {
                std::istringstream ls(next_line());
                ls >> prev_los[i].body >> prev_los[i].main_w >> prev_los[i].sub_w
                   >> prev_los[i].move_s >> prev_los[i].def_s >> prev_los[i].ult_s;
            }
        }

        sim = Game(cfg, 1, false);
        cnav.build(sim);

        // BP Step 1
        Loadout init_lo = default_loadout(slot_in_team);
        std::cout << init_lo.body << ' ' << init_lo.main_w << ' ' << init_lo.sub_w << ' '
                  << init_lo.move_s << ' ' << init_lo.def_s << ' ' << init_lo.ult_s << std::endl;

        // BP Step 2
        Loadout init_los[6]{};
        for (int i = 0; i < 6; ++i) {
            std::istringstream iss(next_line());
            iss >> init_los[i].body >> init_los[i].main_w >> init_los[i].sub_w
                >> init_los[i].move_s >> init_los[i].def_s >> init_los[i].ult_s;
        }
        std::cout << 0 << std::endl;

        // BP Step 3
        next_line();
        Loadout req_lo = init_los[abs_slot];
        if (req_lo.body < 0 || req_lo.body > 2) req_lo = init_lo;
        std::cout << req_lo.body << ' ' << req_lo.main_w << ' ' << req_lo.sub_w << ' '
                  << req_lo.move_s << ' ' << req_lo.def_s << ' ' << req_lo.ult_s << std::endl;

        // BP Step 4
        for (int i = 0; i < 6; ++i) {
            std::istringstream iss(next_line());
            iss >> los[i].body >> los[i].main_w >> los[i].sub_w
                >> los[i].move_s >> los[i].def_s >> los[i].ult_s;
        }
        my_lo = los[abs_slot];

        std::string step_line;
        while (std::getline(std::cin, step_line)) {
            if (!step_line.empty() && step_line.back() == '\r') step_line.pop_back();
            if (step_line.empty()) continue;
            std::istringstream hdr(step_line);
            i64 t = 0, left = 0;
            int nt = 3;
            hdr >> t >> left >> nt;
            for (int i = 0; i < nt; ++i) {
                i64 sc = 0; hdr >> sc;
                if (i < 3) scores[i] = sc;
            }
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
            for (size_t i = 0; i < n_ext; ++i) {
                const std::string ln = next_line();
                if (ln.rfind("CROWN ", 0) == 0) {
                    std::istringstream cs(ln.substr(6));
                    cs >> crown_x >> crown_y >> crown_holder >> hold_ticks[0] >> hold_ticks[1] >> hold_ticks[2];
                } else if (ln.rfind("MORTAR ", 0) == 0) {
                    std::istringstream ms(ln.substr(7));
                    last_m_state = m_state;
                    ms >> m_state >> m_hp >> m_cd >> m_owner >> m_x >> m_y >> m_rad;
                    if (m_state == 2 && last_m_state != 2) m_warn_start_t = t;
                } else if (ln.rfind("BOOST ", 0) == 0) {
                    std::istringstream bs(ln.substr(6));
                    bs >> boost_on >> boost_tmr >> boost_x >> boost_y;
                }
            }

            Action act = decide(t, u, projs);
            std::cout << act.kind << ' ' << act.arg0 << ' ' << act.arg1 << ' ' << act.arg2 << ' ' << act.msg << '\n' << std::flush;
        }
        return 0;
    }
};

} // namespace

int main() {
    std::ios::sync_with_stdio(false);
    const std::string header = next_line();
    std::string magic, mode;
    int proto = 0, rev = 0;
    {
        std::istringstream iss(header);
        if (!(iss >> magic >> proto >> mode >> rev)) return 0;
    }
    auto bot = std::make_unique<CrownBot>();
    return bot->run();
}
