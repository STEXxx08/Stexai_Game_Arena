// HexArena S2 unified entry. HEXARENA 3 payload / crown; independent turret process.
#include "hexarena.hpp"
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
#include <array>
#include <cmath>
#include <algorithm>
#include <queue>

using namespace hexarena;

namespace {

constexpr double PI_D = 3.14159265358979323846;

inline i64 d2(i64 dx, i64 dy) { return dx * dx + dy * dy; }
inline double distf(i64 dx, i64 dy) { return std::sqrt((double)d2(dx, dy)); }
inline i64 ang_mdeg(double dy, double dx) {
    double a = std::atan2(dy, dx) * 180.0 / PI_D;
    while (a < 0) a += 360.0;
    while (a >= 360.0) a -= 360.0;
    return (i64)(a * 1000.0);
}
inline i64 clampi(i64 v, i64 lo, i64 hi) { return v < lo ? lo : (v > hi ? hi : v); }

struct Grid {
    static constexpr int N = 101;
    static constexpr i64 CELL = 2000;
    static constexpr i64 OX = -100000, OY = -100000;
    std::array<unsigned char, N * N> blk{};
    bool lake = false;
    i64 cx = 0, cy = 0, inner = 0, outer = 0, bhalf = 0;
    std::array<i64, 3> ang{90000, 210000, 330000};

    static bool hex_in(i64 x, i64 y, i64 margin) {
        if (y < -86600 + margin || y > 86600 - margin) return false;
        const i64 rhs = 86600000LL - 1000LL * margin;
        if (866LL * x + 500LL * y > rhs) return false;
        if (866LL * x - 500LL * y > rhs) return false;
        if (-866LL * x + 500LL * y > rhs) return false;
        if (-866LL * x - 500LL * y > rhs) return false;
        return true;
    }
    bool bridge(i64 x, i64 y, i64 r) const {
        if (!lake) return false;
        const double dx = (double)(x - cx), dy = (double)(y - cy);
        for (int k = 0; k < 3; ++k) {
            double a = ang[k] * PI_D / 180000.0;
            double ux = std::cos(a), uy = std::sin(a);
            double proj = dx * ux + dy * uy;
            double lat = std::fabs(-dx * uy + dy * ux);
            if (proj >= 0 && lat <= (double)(bhalf - r)) return true;
        }
        return false;
    }
    bool wet(i64 x, i64 y, i64 r) const {
        if (!lake) return false;
        i64 dd = d2(x - cx, y - cy);
        i64 ri = inner - r, ro = outer + r;
        if (dd > ri * ri && dd < ro * ro && !bridge(x, y, r)) return true;
        return false;
    }
    bool in_rect(i64 x, i64 y, const Rect& w, i64 pad) const {
        return x >= w.x0 - pad && x <= w.x1 + pad && y >= w.y0 - pad && y <= w.y1 + pad;
    }
    void build(const std::vector<Rect>& walls, const std::vector<Rect>& waters,
               int body_r, bool lake_on) {
        lake = lake_on;
        const i64 pad = body_r + 300;
        for (int iy = 0; iy < N; ++iy) {
            for (int ix = 0; ix < N; ++ix) {
                i64 x = OX + ix * CELL, y = OY + iy * CELL;
                bool b = !hex_in(x, y, 1200);
                if (!b) {
                    for (const auto& w : walls) if (in_rect(x, y, w, pad)) { b = true; break; }
                }
                if (!b) {
                    for (const auto& w : waters) if (in_rect(x, y, w, pad)) { b = true; break; }
                }
                if (!b && lake) b = wet(x, y, body_r);
                blk[iy * N + ix] = b ? 1 : 0;
            }
        }
    }
    int cx_of(i64 x) const { return (int)clampi((x - OX) / CELL, 0, N - 1); }
    int cy_of(i64 y) const { return (int)clampi((y - OY) / CELL, 0, N - 1); }
    i64 wx(int ix) const { return OX + ix * CELL; }
    i64 wy(int iy) const { return OY + iy * CELL; }
    bool cell_ok(int ix, int iy) const {
        return ix >= 0 && ix < N && iy >= 0 && iy < N && !blk[iy * N + ix];
    }
    bool point_ok(i64 x, i64 y, i64 r) const {
        if (!hex_in(x, y, r)) return false;
        int ix = cx_of(x), iy = cy_of(y);
        if (blk[iy * N + ix]) return false;
        if (lake && wet(x, y, r)) return false;
        return true;
    }
    bool segment_ok(i64 x0, i64 y0, i64 x1, i64 y1, i64 r) const {
        double dd = distf(x1 - x0, y1 - y0);
        int n = (int)(dd / 900.0) + 1;
        for (int i = 0; i <= n; ++i) {
            double f = (double)i / n;
            i64 x = (i64)(x0 + (x1 - x0) * f), y = (i64)(y0 + (y1 - y0) * f);
            if (!point_ok(x, y, r)) return false;
        }
        return true;
    }
    // BFS from start to the reachable cell nearest goal; returns world waypoints.
    std::vector<std::pair<i64, i64>> path(i64 sx, i64 sy, i64 gx, i64 gy) const {
        std::vector<std::pair<i64, i64>> out;
        int sxi = cx_of(sx), syi = cy_of(sy);
        int gxi = cx_of(gx), gyi = cy_of(gy);
        if (!cell_ok(sxi, syi)) {
            // find nearest free cell around start
            bool found = false;
            for (int rad = 1; rad < 12 && !found; ++rad)
                for (int dy = -rad; dy <= rad && !found; ++dy)
                    for (int dx = -rad; dx <= rad && !found; ++dx) {
                        int x = sxi + dx, y = syi + dy;
                        if (cell_ok(x, y)) { sxi = x; syi = y; found = true; }
                    }
            if (!found) return out;
        }
        int target = gyi * N + gxi;
        if (blk[target]) {
            i64 best = (i64)4e18; int bc = -1;
            for (int y = 0; y < N; ++y) for (int x = 0; x < N; ++x) {
                if (blk[y * N + x]) continue;
                i64 v = d2(wx(x) - gx, wy(y) - gy);
                if (v < best) { best = v; bc = y * N + x; }
            }
            if (bc < 0) return out;
            target = bc;
        }
        const int SZ = N * N;
        std::vector<int> prev(SZ, -2);
        std::queue<int> q;
        int s = syi * N + sxi;
        prev[s] = -1; q.push(s);
        const int dx8[8] = {1, -1, 0, 0, 1, 1, -1, -1};
        const int dy8[8] = {0, 0, 1, -1, 1, -1, 1, -1};
        while (!q.empty()) {
            int c = q.front(); q.pop();
            if (c == target) break;
            int cx = c % N, cy = c / N;
            for (int k = 0; k < 8; ++k) {
                int nx = cx + dx8[k], ny = cy + dy8[k];
                if (!cell_ok(nx, ny)) continue;
                if (k >= 4) {
                    if (!cell_ok(cx + dx8[k], cy) || !cell_ok(cx, cy + dy8[k])) continue;
                }
                int ni = ny * N + nx;
                if (prev[ni] != -2) continue;
                prev[ni] = c;
                q.push(ni);
            }
        }
        if (prev[target] == -2) return out;
        std::vector<int> cells;
        for (int c = target; c != -1; c = prev[c]) cells.push_back(c);
        std::reverse(cells.begin(), cells.end());
        for (int c : cells) out.push_back({wx(c % N), wy(c / N)});
        return out;
    }
};

struct Pad { i64 x = 0, y = 0; int kind = 0; i64 hp = 0, ready = 0; bool known = false; };

int decide_turret(const turret::Observation& o);

struct Bot {
    std::string mode;
    int team = 0, sit = 0, abs_slot = 0, self_idx = 0;
    int my_main = WEP_ENERGY, my_sub = WEP_STAFF, my_ult = ULT_DEATH;
    bool crown = false;
    bool guard = false;       // Team2 seat1: melee bodyguard for the seat0 carrier
    int mate_idx = -1;
    int comm = 0;             // action msg: low3 attack target+1, bits3-5 shield target+1
    int shield_reserve = -1;
    i64 shield_until = -1;
    bool shield_proto = false;
    i64 tick = 0;

    std::vector<Rect> walls, waters;
    int body_r = 1000;
    Grid grid;

    // payload map
    bool has_items = false;
    i64 item_hx = 0, item_hy = 0, item_sx = 0, item_sy = 0;
    std::array<Pad, 3> pads{};
    i64 cart_x = 0, cart_y = 0, cart_prog = 0, cart_best = 0, cart_finish = 0, cart_slow = 0;
    bool cart_seen = false;
    i64 prev_cart_x = 0, prev_cart_y = 0;
    double cart_vx = 0, cart_vy = 0;
    i64 last_mortar = -1000;

    // crown map / state
    i64 cr_x = 0, cr_y = 0;
    int holder = -2;
    bool boost_known = false;
    i64 boost_x = 0, boost_y = 0;
    int boost_active = 0;

    // enemy velocity memory (unit array index == action slot)
    std::array<i64, 6> px{}, py{};
    std::array<double, 6> vx{}, vy{};
    std::array<bool, 6> have_p{};

    // path following
    std::vector<std::pair<i64, i64>> path;
    i64 path_gx = 0, path_gy = 0;
    int replan_in = 0;
    i64 stuck_x = 0, stuck_y = 0;
    int stuck_t = 0;
    int cast_guard = 0;

    std::string nl() {
        std::string ln;
        while (std::getline(std::cin, ln)) {
            if (!ln.empty() && ln.back() == '\r') ln.pop_back();
            if (!ln.empty()) return ln;
        }
        return {};
    }

    void send(i64 k, i64 a0 = 0, i64 a1 = 0, i64 a2 = 0) {
        std::cout << k << ' ' << a0 << ' ' << a1 << ' ' << a2 << ' ' << comm << "\n" << std::flush;
    }

    bool enemy_team(int tm) const { return crown ? (tm != team) : (tm != 0); }
    bool ally_team(int tm) const { return crown ? (tm == team) : (tm == 0); }

    void parse_map_ext(const std::vector<std::string>& ext) {
        for (size_t i = 0; i < ext.size(); ++i) {
            std::istringstream ss(ext[i]);
            std::string tag;
            ss >> tag;
            if (tag == "ITEM_POS") {
                ss >> item_hx >> item_hy >> item_sx >> item_sy;
                has_items = true;
            } else if (tag == "TRACK") {
                int n = 0; ss >> n;
                for (int k = 0; k < n && i + 1 < ext.size(); ++k) {
                    ++i;
                    i64 x, y; std::istringstream q(ext[i]); q >> x >> y;
                }
            } else if (tag == "LEDGE") {
                int n = 0; ss >> n;
                i += n;
            } else if (tag == "GATES") {
                int n = 0; ss >> n; i += n;
            } else if (tag == "GRASS") {
                int n = 0; ss >> n; i += n;
            } else if (tag == "SITES") {
                int n = 0; ss >> n;
                for (int k = 0; k < n && i + 1 < ext.size(); ++k) {
                    ++i;
                    std::istringstream q(ext[i]);
                    int id, kind; i64 x, y;
                    if (q >> id >> x >> y >> kind && id >= 0 && id < 3) {
                        pads[id].x = x; pads[id].y = y; pads[id].kind = kind; pads[id].known = true;
                    }
                }
            } else if (tag == "LAKE") {
                i64 cx, cy, inner, outer, bh, a0, a1, a2;
                if (ss >> cx >> cy >> inner >> outer >> bh >> a0 >> a1 >> a2) {
                    grid.lake = true;
                    grid.cx = cx; grid.cy = cy; grid.inner = inner; grid.outer = outer;
                    grid.bhalf = bh; grid.ang = {a0, a1, a2};
                }
            } else if (tag == "MORTAR") {
                // crown handshake map line: x y radius flight lead
                i64 x, y, rad, flight, lead;
                if (ss >> x >> y >> rad >> flight >> lead) {
                    pads[2].x = x; pads[2].y = y; pads[2].kind = 1; pads[2].known = true;
                }
            } else if (tag == "BOOST_POS") {
                i64 x, y, r, first, resp;
                if (ss >> x >> y >> r >> first >> resp) {
                    boost_x = x; boost_y = y; boost_known = true;
                }
            }
        }
    }

    void parse_live_ext(const std::vector<std::string>& ext) {
        for (const auto& line : ext) {
            std::istringstream ss(line);
            std::string tag;
            ss >> tag;
            if (tag == "CART") {
                i64 x, y, body, radius, prog, best, finish, slow = 0;
                ss >> x >> y >> body >> radius >> prog >> best >> finish >> slow;
                if (cart_seen) {
                    double nvx = (double)(x - prev_cart_x);
                    double nvy = (double)(y - prev_cart_y);
                    cart_vx = cart_vx * 0.6 + nvx * 0.4;
                    cart_vy = cart_vy * 0.6 + nvy * 0.4;
                }
                prev_cart_x = cart_x; prev_cart_y = cart_y;
                cart_x = x; cart_y = y; cart_prog = prog; cart_best = best;
                cart_finish = finish; cart_slow = slow; cart_seen = true;
            } else if (tag == "SITE") {
                int id, kind, owner; i64 hp, ready;
                if (ss >> id >> kind >> hp >> ready >> owner && id >= 0 && id < 3) {
                    pads[id].hp = hp; pads[id].ready = ready; pads[id].kind = kind;
                }
            } else if (tag == "CROWN") {
                i64 x, y; int h;
                if (ss >> x >> y >> h) {
                    cr_x = x; cr_y = y; holder = h;
                }
            } else if (tag == "BOOST") {
                int active; i64 timer, x, y;
                if (ss >> active >> timer >> x >> y) {
                    boost_active = active;
                    if (active) { boost_x = x; boost_y = y; boost_known = true; }
                }
            }
        }
    }

    void update_velocity(int i, const UnitObs& u) {
        if (u.visible && u.alive) {
            if (have_p[i]) {
                double nvx = (double)(u.x - px[i]);
                double nvy = (double)(u.y - py[i]);
                // reject teleport-ish spikes
                if (std::fabs(nvx) < 4000 && std::fabs(nvy) < 4000) {
                    vx[i] = vx[i] * 0.55 + nvx * 0.45;
                    vy[i] = vy[i] * 0.55 + nvy * 0.45;
                }
            }
            px[i] = u.x; py[i] = u.y; have_p[i] = true;
        } else {
            have_p[i] = false; vx[i] = vy[i] = 0;
        }
    }

    bool shot_los(i64 x0, i64 y0, i64 x1, i64 y1) const {
        // walls block; water does not; cart body and facility bases block bolts.
        double dd = distf(x1 - x0, y1 - y0);
        int n = (int)(dd / 700.0) + 1;
        for (int i = 1; i < n; ++i) {
            double f = (double)i / n;
            i64 x = (i64)(x0 + (x1 - x0) * f), y = (i64)(y0 + (y1 - y0) * f);
            for (const auto& w : walls) {
                if (x >= w.x0 - 450 && x <= w.x1 + 450 && y >= w.y0 - 450 && y <= w.y1 + 450)
                    return false;
            }
            if (!crown && cart_seen) {
                if (d2(x - cart_x, y - cart_y) < (3700 + 300) * (3700 + 300)) return false;
            }
            for (int k = 0; k < 3; ++k) {
                if (!pads[k].known) continue;
                i64 rr = 1800 + 250;
                if (d2(x - pads[k].x, y - pads[k].y) < rr * rr) return false;
            }
        }
        return true;
    }

    int pick_target(const UnitObs* u, const UnitObs& s, bool holder_pref) {
        int best = -1; double bs = 1e30;
        for (int i = 0; i < 6; ++i) {
            if (i == self_idx) continue;
            const UnitObs& e = u[i];
            if (!e.visible || !e.alive || !enemy_team(e.team)) continue;
            if (e.invuln_t > 0) continue;
            double d = distf(e.x - s.x, e.y - s.y);
            double sc = d;
            if (crown) {
                if (holder_pref && holder == i) sc -= 6000;
                if (e.hp < e.max_hp * 0.35) sc -= 800;
            } else if (cart_seen) {
                double dc = distf(e.x - cart_x, e.y - cart_y);
                if (dc > 17000) sc += (dc - 17000) * 1.4;
                if (e.hp < e.max_hp * 0.3) sc -= 600;
            }
            if (sc < bs) { bs = sc; best = i; }
        }
        return best;
    }

    int pick_heal(const UnitObs* u, const UnitObs& s) {
        int best = -1; double worst = 0.62;
        for (int i = 0; i < 6; ++i) {
            if (i != self_idx) {
                const UnitObs& a = u[i];
                if (!a.alive || !ally_team(a.team)) continue;
                if (a.visible == 0 && i != self_idx) continue;
                if (d2(a.x - s.x, a.y - s.y) > 40000 * 40000) continue;
                double frac = (double)a.hp / std::max<i64>(1, a.max_hp);
                if (frac < worst) { worst = frac; best = i; }
            } else {
                double frac = (double)s.hp / std::max<i64>(1, s.max_hp);
                if (frac < worst) { worst = frac; best = i; }
            }
        }
        return best;
    }

    int pick_ult(const UnitObs* u, const UnitObs& s) {
        int best = -1; double bd = 1e30;
        for (int i = 0; i < 6; ++i) {
            if (i == self_idx) continue;
            const UnitObs& e = u[i];
            if (!e.visible || !e.alive || !enemy_team(e.team)) continue;
            if (e.invuln_t > 0) continue;
            if (e.ult_target_cd[1] > 0) continue;
            double d = distf(e.x - s.x, e.y - s.y);
            if (d > 78000) continue;
            double sc = d;
            if (crown && holder == i) sc -= 20000;
            if (e.hp < 4500) sc -= 6000;
            if (sc < bd) { bd = sc; best = i; }
        }
        return best;
    }

    int pick_bless(const UnitObs* u, const UnitObs& s) {
        int best = -1;
        double worst = 0.90;
        for (int i = 0; i < 6; ++i) {
            if (i != self_idx && (!u[i].alive || !ally_team(u[i].team))) continue;
            if (i != self_idx && u[i].visible == 0) continue;
            if (d2(u[i].x - s.x, u[i].y - s.y) > 58000 * 58000) continue;
            double frac = (double)u[i].hp / std::max<i64>(1, u[i].max_hp);
            // Prefer the seat0 carrier when its bless threshold is close.
            if (i == mate_idx) frac -= 0.08;
            if (frac < worst) { worst = frac; best = i; }
        }
        return best;
    }

    bool enemy_near(i64 x, i64 y, const UnitObs* u, i64 radius) {
        i64 r2 = radius * radius;
        for (int i = 0; i < 6; ++i) {
            if (i == self_idx) continue;
            const UnitObs& e = u[i];
            if (!e.visible || !e.alive || !enemy_team(e.team)) continue;
            if (d2(e.x - x, e.y - y) < r2) return true;
        }
        return false;
    }

    // Steer toward a world goal using grid pathing; returns desired move angle, or -1.
    i64 steer(i64 gx, i64 gy, const UnitObs& s) {
        double gd = distf(gx - s.x, gy - s.y);
        if (gd < 1200) return -1;
        bool direct = grid.segment_ok(s.x, s.y, gx, gy, body_r + 200);
        if (!direct || replan_in <= 0 || path.empty()) {
            if (replan_in <= 0 || path.empty() ||
                d2(path_gx - gx, path_gy - gy) > 3000 * 3000) {
                path = grid.path(s.x, s.y, gx, gy);
                path_gx = gx; path_gy = gy;
                replan_in = 8;
            }
        }
        --replan_in;
        i64 tx = gx, ty = gy;
        if (!direct && path.size() >= 2) {
            // drop reached waypoints, look a couple ahead
            size_t k = 1;
            while (k + 1 < path.size() &&
                   d2(path[k].first - s.x, path[k].second - s.y) < 2200 * 2200)
                ++k;
            size_t look = std::min(k + 2, path.size() - 1);
            tx = path[look].first; ty = path[look].second;
        }
        return ang_mdeg((double)(ty - s.y), (double)(tx - s.x));
    }

    void decide(const UnitObs* u) {
        const UnitObs& s = u[self_idx];
        if (!s.alive || s.respawn_t > 0 || s.stun_t > 0) { send(0); return; }

        // cast guard for targeted ult windup
        if (cast_guard > 0) { --cast_guard; send(0); return; }

        int ti = pick_target(u, s, true);

        // Team2 seat1: bodyguard target priority.
        // 1) visible crown holder in engage range; 2) p5's msg focus; 3) enemy diving p5.
        if (guard) {
            auto valid_enemy = [&](int q) {
                return q >= 0 && q < 6 && q != self_idx && u[q].visible && u[q].alive &&
                       enemy_team(u[q].team) && u[q].invuln_t <= 0;
            };
            int gt = -1;
            if (holder >= 0 && holder != abs_slot && valid_enemy(holder) &&
                d2(u[holder].x - s.x, u[holder].y - s.y) < 16000 * 16000)
                gt = holder;

            int mt = -1;
            if (mate_idx >= 0 && u[mate_idx].alive && ally_team(u[mate_idx].team)) {
                int code = (int)(u[mate_idx].msg & 7);
                if (code >= 1 && code <= 6) {
                    int q = code - 1;
                    if (valid_enemy(q)) mt = q;
                }
            }

            int peel = -1;
            if (mate_idx >= 0 && u[mate_idx].alive) {
                double bd = 7800.0 * 7800.0;
                for (int i = 0; i < 6; ++i) {
                    if (!valid_enemy(i)) continue;
                    if (d2(u[i].x - u[mate_idx].x, u[i].y - u[mate_idx].y) < 7800 * 7800) {
                    double dd = d2(u[i].x - u[mate_idx].x, u[i].y - u[mate_idx].y);
                    if (holder == i) dd -= 3000 * 3000;
                    if (u[i].hp < u[i].max_hp * 0.38) dd -= 3200 * 3200;
                    if (dd < bd) { bd = dd; peel = i; }
                }
                }
            }

            if (gt >= 0) ti = gt;
            else if (mt >= 0) ti = mt;
            else if (peel >= 0) ti = peel;
        }
        int attack_code = (ti >= 0) ? (ti + 1) : 0;
        int shield_code = 0;
        if (shield_proto && shield_reserve >= 0 && tick <= shield_until)
            shield_code = (shield_reserve + 1) << 3;
        else if (tick > shield_until)
            shield_reserve = -1;
        comm = attack_code | shield_code;

        // Defensive shield; avoid duplicating a shield p5 just reserved.
        int mate_reserved_shield = -1;
        if (mate_idx >= 0 && u[mate_idx].alive && ally_team(u[mate_idx].team)) {
            int rc = (int)((u[mate_idx].msg >> 3) & 7);
            if (rc >= 1 && rc <= 6) {
                mate_reserved_shield = rc - 1;
                shield_proto = true;
            }
        }
        if (s.cd_def <= 0) {
            int shield_to = self_idx;
            bool cast_shield = false;
            if (guard && mate_idx >= 0 && u[mate_idx].alive &&
                ally_team(u[mate_idx].team) &&
                s.hp >= s.max_hp * 35 / 100 &&
                u[mate_idx].hp < u[mate_idx].max_hp * 55 / 100 &&
                u[mate_idx].shield_t <= 0 &&
                d2(u[mate_idx].x - s.x, u[mate_idx].y - s.y) < 40000 * 40000) {
                shield_to = mate_idx;
                cast_shield = true;
            } else if (s.shield_t <= 0 &&
                       (s.hp < s.max_hp * 65 / 100 ||
                        (!crown && enemy_near(s.x, s.y, u, 3200)) ||
                        (guard && (enemy_near(s.x, s.y, u, 5200) ||
                                  (cr_x != 0 && cr_y != 0 &&
                                   d2(cr_x - s.x, cr_y - s.y) < 6500 * 6500 &&
                                   enemy_near(cr_x, cr_y, u, 8500)))))) {
                cast_shield = true;
            }
            if (cast_shield && shield_to == mate_reserved_shield)
                cast_shield = false;
            if (cast_shield) {
                shield_reserve = shield_to;
                shield_until = tick + 16;
                comm = attack_code |
                       (shield_proto ? ((shield_to + 1) << 3) : 0);
                send(6, shield_to);
                return;
            }
        }
        // healing staff
        if (my_sub == WEP_STAFF) {
            int heal = pick_heal(u, s);
            if (heal >= 0 && s.cd_sub <= 3 && s.cd_gcd <= 3) {
                send(3, heal);
                return;
            }
        }
        // ultimate: phantom dive for the melee guard, or protective bless build
        if (s.sp >= 10000) {
            if (my_ult == ULT_BLESS) {
                int a = pick_bless(u, s);
                if (a >= 0) { send(7, a); cast_guard = 24; return; }
            } else {
                int t = pick_ult(u, s);
                if (t >= 0) { send(7, t); cast_guard = 24; return; }
            }
        }

        // main / sub weapon fire (energy ranged + optional blade close burst)
        if (ti >= 0 && s.cd_gcd <= 3) {
            const UnitObs& e = u[ti];
            double dx = e.x - s.x, dy = e.y - s.y;
            double dd = distf(dx, dy);
            bool los = (dd <= 48000 && shot_los(s.x, s.y, e.x, e.y));

            // main-weapon buff skills
            if (s.windup_t == 0 && s.cd_skill <= 0) {
                if (my_main == WEP_BLADE && dd <= 7800 && s.empower_blade_t <= 0) {
                    send(4, 0, 0); return;
                }
                if (my_main == WEP_ENERGY && dd <= 42000 && s.overload_t <= 0) {
                    send(4, 0, 0); return;
                }
            }

            auto aim_at = [&](double lead_ticks) {
                double ax = e.x + vx[ti] * lead_ticks;
                double ay = e.y + vy[ti] * lead_ticks;
                return ang_mdeg(ay - s.y, ax - s.x);
            };

            if (my_main == WEP_BLADE && dd <= 6200 && s.cd_main <= 3) {
                send(2, aim_at(4.0)); return;
            }
            if (my_main == WEP_ENERGY && los && s.cd_main <= 3) {
                double ttc = clampi((i64)(dd / 2000.0), 3, 26);
                send(2, aim_at((double)ttc)); return;
            }
            if (my_sub == WEP_BLADE && dd <= 6200 && s.cd_sub <= 3) {
                send(3, aim_at(4.0)); return;
            }
            if (my_sub == WEP_ENERGY && los && s.cd_sub <= 3) {
                double ttc = clampi((i64)(dd / 2000.0), 3, 26);
                send(3, aim_at((double)ttc)); return;
            }
        }

        // -------- movement --------
        i64 gx = s.x, gy = s.y;
        bool have_goal = false;
        bool want_dash = false;
        double mvx = 0, mvy = 0;

        double hp_frac = (double)s.hp / std::max<i64>(1, s.max_hp);
        bool low = hp_frac < 0.32;

        if (crown) {
            bool i_hold = (holder == abs_slot);
            if (i_hold) {
                // evade nearest enemy, otherwise drift to center
                int ne = -1; double nd = 1e30;
                for (int i = 0; i < 6; ++i) {
                    if (i == self_idx) continue;
                    const UnitObs& e = u[i];
                    if (!e.visible || !e.alive || !enemy_team(e.team)) continue;
                    double dd = d2(e.x - s.x, e.y - s.y);
                    if (dd < nd) { nd = dd; ne = i; }
                }
                if (ne >= 0 && nd < 30000 * 30000) {
                    double d = std::sqrt(nd);
                    mvx = (s.x - u[ne].x) / d; mvy = (s.y - u[ne].y) / d;
                    have_goal = true;
                    if (low && d < 4000) want_dash = true;
                } else {
                    gx = 0; gy = 0; have_goal = true;
                }
            } else {
                gx = cr_x; gy = cr_y; have_goal = true;
                // detour to boost when safe
                if (boost_active == 1 && boost_known &&
                    d2(boost_x - s.x, boost_y - s.y) < 32000 * 32000 &&
                    !enemy_near(s.x, s.y, u, 3200)) {
                    gx = boost_x; gy = boost_y;
                }
                // close brawling: kite around the target
                if (ti >= 0) {
                    const UnitObs& e = u[ti];
                    double dd = distf(e.x - s.x, e.y - s.y);
                    if (dd < 6500) {
                        double ux = (s.x - e.x) / std::max(1.0, dd);
                        double uy = (s.y - e.y) / std::max(1.0, dd);
                        double rx = -uy, ry = ux;
                        double phase = std::sin(tick / 260.0 + sit * 2.1);
                        double radial = 0;
                        if (dd > 3600) radial = -0.9;       // approach (toward enemy)
                        else if (dd < 2000) radial = 0.9;  // back away
                        mvx = ux * radial + rx * phase * 0.8;
                        mvy = uy * radial + ry * phase * 0.8;
                        have_goal = true;
                        if (s.cd_move <= 0 && dd > 3200 && dd < 12000 && radial < 0)
                            want_dash = true;
                    }
                }
            }
            if (guard && holder != abs_slot && mate_idx >= 0 &&
                u[mate_idx].alive && ally_team(u[mate_idx].team)) {
                const UnitObs& m = u[mate_idx];
                double dm = distf(m.x - s.x, m.y - s.y);
                if (ti >= 0) {
                    const UnitObs& e = u[ti];
                    double de = distf(e.x - s.x, e.y - s.y);
                    if (de > 5200) {
                        mvx = (e.x - s.x) / std::max(1.0, de);
                        mvy = (e.y - s.y) / std::max(1.0, de);
                        have_goal = true;
                        if (s.cd_move <= 0 && de < 15000) want_dash = true;
                    } else if (de > 1) {
                        double ux = (s.x - e.x) / de, uy = (s.y - e.y) / de;
                        double rx = -uy, ry = ux;
                        double phase = std::sin(tick / 220.0 + sit * 2.1);
                        double radial = de > 3400 ? -1.0 : (de < 1900 ? 0.7 : 0.0);
                        mvx = ux * radial + rx * phase * 0.9;
                        mvy = uy * radial + ry * phase * 0.9;
                        have_goal = true;
                        if (de > 3000 && de < 9000 && s.cd_move <= 0) want_dash = true;
                    }
                } else if (dm > 4300) {
                    gx = m.x; gy = m.y; have_goal = true; mvx = mvy = 0;
                    if (dm > 7200 && s.cd_move <= 0) want_dash = true;
                } else {
                    double ux = (s.x - m.x) / std::max(1.0, dm);
                    double uy = (s.y - m.y) / std::max(1.0, dm);
                    double tx = -uy, ty = ux;
                    double phase = std::sin(tick / 300.0 + sit);
                    double radial = dm < 2400 ? 0.8 : (dm > 3600 ? -0.6 : 0.0);
                    mvx = ux * radial + tx * phase * 0.5;
                    mvy = uy * radial + ty * phase * 0.5;
                    have_goal = true;
                }
            }
            if (low && enemy_near(s.x, s.y, u, 3200)) {
                int ne = ti;
                if (ne >= 0) {
                    double dd = distf(u[ne].x - s.x, u[ne].y - s.y);
                    if (dd > 1) {
                        mvx = (s.x - u[ne].x) / dd; mvy = (s.y - u[ne].y) / dd;
                        have_goal = true; want_dash = true;
                    }
                }
            }
        } else {
            // payload: stick to the cart circle; defenders also mind their pads
            bool defender = (team == 1);
            double dc = cart_seen ? distf(cart_x - s.x, cart_y - s.y) : 1e9;

            bool cart_threat = cart_seen && enemy_near(cart_x, cart_y, u, 18000);
            bool self_threat = enemy_near(s.x, s.y, u, 11000);

            // defender facility actions / approach
            bool pad_duty = false;
            if (defender && sit >= 0 && sit <= 1 && pads[sit].known) {
                Pad& p = pads[sit];
                double dp = distf(p.x - s.x, p.y - s.y);
                bool need_act = (p.hp > 0 && p.ready == 0);
                bool need_reb = (p.hp <= 0);
                if (need_act && dp < 5800) { send(9, sit, p.x, p.y); return; }
                if (need_reb && dp < 5800 && !cart_threat && !self_threat) {
                    send(10, sit, 0, 0); return;
                }
                if ((need_act || need_reb) && !cart_threat && !self_threat && dp > 5200) {
                    gx = p.x; gy = p.y; have_goal = true; pad_duty = true;
                }
                // opportunistic mortar shot at the contested cart
                if (!pad_duty && pads[2].known && pads[2].hp > 0 &&
                    tick - last_mortar > 520 &&
                    distf(pads[2].x - s.x, pads[2].y - s.y) < 5200 && cart_seen &&
                    cart_threat) {
                    i64 ax = cart_x + (i64)(cart_vx * 55);
                    i64 ay = cart_y + (i64)(cart_vy * 55);
                    send(9, 2, ax, ay);
                    last_mortar = tick;
                    return;
                }
            }

            // low hp: disengage from a close enemy
            if (low && ti >= 0) {
                const UnitObs& e = u[ti];
                double dd = distf(e.x - s.x, e.y - s.y);
                if (dd < 4200) {
                    double ux = (s.x - e.x) / std::max(1.0, dd);
                    double uy = (s.y - e.y) / std::max(1.0, dd);
                    mvx = ux; mvy = uy;
                    gx = s.x + (i64)(ux * 3000); gy = s.y + (i64)(uy * 3000);
                    have_goal = true; want_dash = true;
                }
            }

            // otherwise follow the cart and hold inside its push radius
            if (!have_goal && cart_seen && dc > 8500) {
                gx = cart_x; gy = cart_y; have_goal = true;
            }
        }

        // dash clears slows / engaged reposition
        if (s.slow_t >= 30 && s.cd_move <= 0 && (mvx != 0 || mvy != 0)) want_dash = true;

        if (!have_goal) { send(0); return; }

        i64 goalx, goaly;
        if (mvx != 0 || mvy != 0) {
            double m = std::sqrt(mvx * mvx + mvy * mvy);
            if (m < 0.05) { goalx = gx; goaly = gy; }
            else {
                goalx = s.x + (i64)(mvx / m * 2600);
                goaly = s.y + (i64)(mvy / m * 2600);
            }
        } else {
            goalx = gx; goaly = gy;
        }

        i64 ang = steer(goalx, goaly, s);
        if (ang < 0) { send(0); return; }

        if (want_dash && s.cd_move <= 0 && s.dash_t <= 0) {
            send(5, ang);
        } else {
            send(1, ang, 1000);
        }
    }

    int run() {
        std::ios::sync_with_stdio(false);
        std::string first = nl();
        if (first == "HEXARENA_TURRET 1") return turret::run(decide_turret);
        {
            std::istringstream iss(first);
            std::string magic, proto;
            int rev = 0;
            if (!(iss >> magic >> proto >> mode >> rev)) return 0;
        }
        crown = (mode == "crown");

        nl(); // world config line (not needed beyond map rects / ext)

        int n_teams = 2, n_active = 6, coord = 0;
        i64 step_ms = 0, first_ms = 0;
        {
            std::istringstream iss(nl());
            iss >> team >> sit >> abs_slot >> n_teams >> n_active >> step_ms >> first_ms >> coord;
        }
        self_idx = crown ? abs_slot : 0;
        nl(); // active mask

        size_t nw = 0, nwat = 0;
        {
            std::istringstream iss(nl());
            iss >> nw >> nwat;
        }
        walls.resize(nw); waters.resize(nwat);
        for (size_t i = 0; i < nw; ++i) {
            std::istringstream q(nl());
            q >> walls[i].x0 >> walls[i].y0 >> walls[i].x1 >> walls[i].y1;
        }
        for (size_t i = 0; i < nwat; ++i) {
            std::istringstream q(nl());
            q >> waters[i].x0 >> waters[i].y0 >> waters[i].x1 >> waters[i].y1;
        }

        size_t n_ext = 0;
        {
            std::istringstream iss(nl());
            iss >> n_ext;
        }
        std::vector<std::string> map_ext(n_ext);
        for (size_t i = 0; i < n_ext; ++i) map_ext[i] = nl();
        parse_map_ext(map_ext);

        // history block
        nl();
        for (int i = 0; i < 6; ++i) nl();

        // initial loadout
        // crown keeps ranged + staff sustain; payload mixes energy uptime with a blade sidearm
        int main_w = WEP_ENERGY;
        int sub_w = crown ? WEP_STAFF : WEP_BLADE;
        Loadout lo{BODY_MEDIUM, main_w, sub_w, MOVE_DASH, DEF_SHIELD, ULT_DEATH};
        if (crown && sit == 1) {
            // Team2 seat1: small dual blades, haste, shield, phantom dive.
            lo = Loadout{BODY_SMALL, WEP_BLADE, WEP_BLADE,
                         MOVE_HASTE, DEF_SHIELD, ULT_PHANTOM};
            guard = true;
            mate_idx = abs_slot - 1;
        }
        my_main = lo.main_w; my_sub = lo.sub_w; my_ult = lo.ult_s;
        body_r = lo.body == BODY_LARGE ? 1500 : (lo.body == BODY_SMALL ? 600 : 1000);
        bool turret_ai = (!crown && team == 1);
        std::cout << lo.body << ' ' << lo.main_w << ' ' << lo.sub_w << ' '
                  << lo.move_s << ' ' << lo.def_s << ' ' << lo.ult_s
                  << (turret_ai ? " TURRET_AI" : "") << std::endl;

        Loadout base[6]{};
        for (int i = 0; i < 6; ++i) {
            std::istringstream q(nl());
            q >> base[i].body >> base[i].main_w >> base[i].sub_w
              >> base[i].move_s >> base[i].def_s >> base[i].ult_s;
        }
        std::cout << 0 << std::endl;

        nl(); // own draft messages
        std::cout << lo.body << ' ' << lo.main_w << ' ' << lo.sub_w << ' '
                  << lo.move_s << ' ' << lo.def_s << ' ' << lo.ult_s << std::endl;

        Loadout final_lo[6]{};
        for (int i = 0; i < 6; ++i) {
            std::istringstream q(nl());
            q >> final_lo[i].body >> final_lo[i].main_w >> final_lo[i].sub_w
              >> final_lo[i].move_s >> final_lo[i].def_s >> final_lo[i].ult_s;
        }
        if (self_idx >= 0 && self_idx < 6) {
            int b = final_lo[self_idx].body;
            body_r = b == BODY_LARGE ? 1500 : (b == BODY_SMALL ? 600 : 1000);
            my_main = final_lo[self_idx].main_w;
            my_sub = final_lo[self_idx].sub_w;
            my_ult = final_lo[self_idx].ult_s;
        }
        grid.build(walls, waters, body_r, grid.lake);

        std::string line;
        while (std::getline(std::cin, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            std::istringstream hdr(line);
            i64 t = 0, left = 0; int nt = 0;
            hdr >> t >> left >> nt;
            std::vector<i64> scores(std::max(1, nt));
            for (int i = 0; i < nt; ++i) hdr >> scores[i];
            int zone_owner = 0, hp_on = 0, sp_on = 0;
            i64 zone_prog = 0, hp_tmr = 0, sp_tmr = 0;
            size_t n_projs = 0, n_live_ext = 0;
            hdr >> zone_owner >> zone_prog >> hp_on >> hp_tmr >> sp_on >> sp_tmr
                >> n_projs >> n_live_ext;
            tick = t;

            UnitObs u[6]{};
            for (int i = 0; i < 6; ++i) {
                std::istringstream us(nl());
                us >> u[i].vis_slot >> u[i].team >> u[i].visible >> u[i].alive
                   >> u[i].x >> u[i].y >> u[i].dir
                   >> u[i].hp >> u[i].max_hp >> u[i].shield >> u[i].sp
                   >> u[i].stun_t >> u[i].windup_t >> u[i].windup_kind
                   >> u[i].recovery_t >> u[i].dash_t >> u[i].laser_t
                   >> u[i].deflect_t >> u[i].invuln_t >> u[i].unstop_t
                   >> u[i].stealth_t >> u[i].respawn_t >> u[i].bless_t
                   >> u[i].cd_main >> u[i].cd_sub >> u[i].cd_gcd
                   >> u[i].cd_skill >> u[i].cd_move >> u[i].cd_def
                   >> u[i].bounty >> u[i].msg >> u[i].deflect_dir
                   >> u[i].windup_arg0 >> u[i].windup_arg1
                   >> u[i].slow_t >> u[i].spawn_haste_t >> u[i].overload_t
                   >> u[i].empower_blade_t >> u[i].double_fire_cd
                   >> u[i].ult_target_cd[0] >> u[i].ult_target_cd[1]
                   >> u[i].ult_target_cd[2] >> u[i].ult_target_cd[3]
                   >> u[i].haste_t >> u[i].phantom_t >> u[i].double_ready_t
                   >> u[i].shield_t >> u[i].growth_t >> u[i].grievous_t;
            }
            for (size_t i = 0; i < n_projs; ++i) nl();
            std::vector<std::string> live(n_live_ext);
            for (size_t i = 0; i < n_live_ext; ++i) live[i] = nl();
            parse_live_ext(live);

            for (int i = 0; i < 6; ++i) update_velocity(i, u[i]);

            decide(u);
        }
        return 0;
    }
};

// Independent sentry process policy.
int decide_turret(const turret::Observation& o) {
    static double lx[5], ly[5], tvx[5], tvy[5];
    static bool has[5] = {false, false, false, false, false};
    int best = -1;
    double bs = 1e30;
    for (int i = 0; i < 3; ++i) {
        const auto& e = o.units[i];
        if (!e.visible || e.spawn || e.invulnerable) { has[i] = false; continue; }
        if (has[i]) {
            double nvx = (double)(e.x - lx[i]);
            double nvy = (double)(e.y - ly[i]);
            if (std::fabs(nvx) < 4000 && std::fabs(nvy) < 4000) {
                tvx[i] = tvx[i] * 0.5 + nvx * 0.5;
                tvy[i] = tvy[i] * 0.5 + nvy * 0.5;
            }
        }
        lx[i] = e.x; ly[i] = e.y; has[i] = true;
        double dx = e.x - o.x, dy = e.y - o.y;
        double dd = std::sqrt(dx * dx + dy * dy);
        if (dd > 64000) continue;
        double sc = dd + (e.deflect ? 5000 : 0) + (e.stun ? -1500 : 0);
        if (sc < bs) { bs = sc; best = i; }
    }
    if (best < 0) return turret::HOLD;
    const auto& e = o.units[best];
    double dd = std::sqrt((double)d2(e.x - o.x, e.y - o.y));
    double speed = (o.burst == 3) ? 3000.0 : 2100.0;
    double ttc = clampi((i64)(dd / speed), 2, 30);
    double ax = e.x + tvx[best] * ttc;
    double ay = e.y + tvy[best] * ttc;
    return (int)ang_mdeg(ay - o.y, ax - o.x);
}

} // namespace

int main() {
    static Bot bot;
    return bot.run();
}
