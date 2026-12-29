// p12 unified HexArena S2 bot (payload + crown + turret AI)
#include "hexarena.hpp"
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
#include <queue>

using namespace hexarena;
#ifdef P12DBG
#include <fstream>
#define P12LOG(x) do { std::ofstream df("p12_trace.txt", std::ios::app); df << x << "\n"; } while (0)
#else
#define P12LOG(x)
#endif

static std::string next_line() {
    std::string ln;
    while (std::getline(std::cin, ln)) {
        if (!ln.empty() && ln.back() == '\r') ln.pop_back();
        if (!ln.empty()) {
#ifdef P12DBG
            { std::ofstream df("p12_trace.txt", std::ios::app); df << "IN " << ln << "\n"; }
#endif
            return ln;
        }
    }
#ifdef P12DBG
    { std::ofstream df("p12_trace.txt", std::ios::app); df << "EOF\n"; }
#endif
    return {};
}
static std::vector<i64> nums(std::string s) {
    { size_t k = s.find(' '); if (k != std::string::npos) { bool num = !s.empty() && (isdigit((unsigned char)s[0]) || s[0]=='-' || s[0]=='+'); if (!num) s = s.substr(k + 1); } }
    std::vector<i64> v; std::istringstream is(s); i64 x;
    while (is >> x) v.push_back(x);
    return v;
}

// ---------------------------------------------------------------- geometry helpers
struct Geo {
    Config cfg;
    Game* g = nullptr;
    static constexpr int NX = 101, NY = 89;
    static constexpr i64 CELL = 2000, OX = -100000, OY = -88000;
    bool walk[NY][NX]{};
    Geo() { g = new Game(cfg, 1, false); }
    void finish() {
        delete g; g = new Game(cfg, 1, false);
        for (int iy = 0; iy < NY; ++iy) for (int ix = 0; ix < NX; ++ix) {
            i64 cx = OX + ix * CELL, cy = OY + iy * CELL;
            walk[iy][ix] = g->point_legal_for_unit(cx, cy, 1500, false);
        }
    }
    i64 dist_cell(int ix, int iy, i64 x, i64 y) const {
        i64 cx = OX + ix * CELL, cy = OY + iy * CELL; return (cx-x)*(cx-x)+(cy-y)*(cy-y);
    }
    void cell_of(i64 x, i64 y, int& ix, int& iy) const {
        ix = iclamp(int((x - OX) / CELL), 0, NX - 1); iy = iclamp(int((y - OY) / CELL), 0, NY - 1);
    }
    bool seg_ok(i64 x0, i64 y0, i64 x1, i64 y1, i64 rad) const {
        return !NavGrid::segment_hits_obstacle(cfg, x0, y0, x1, y1, rad, true);
    }
    bool fire_ok(i64 x0, i64 y0, i64 x1, i64 y1) const {
        return !NavGrid::segment_hits_wall(cfg, x0, y0, x1, y1, 300);
    }
    // BFS distance field from goal cell
    i64 distf[NY][NX];
    int goal_ix = -1, goal_iy = -1;
    void bfs(i64 gx, i64 gy) {
        for (auto& r : distf) for (i64& v : r) v = -1;
        int gx_i, gy_i; cell_of(gx, gy, gx_i, gy_i);
        // nearest walkable cell to the goal
        int best = -1; i64 bd = 1e18;
        for (int iy = 0; iy < NY; ++iy) for (int ix = 0; ix < NX; ++ix) if (walk[iy][ix]) {
            i64 d = dist_cell(ix, iy, gx, gy); if (d < bd) { bd = d; best = iy * NX + ix; }
        }
        if (best < 0) { goal_ix = -1; return; }
        std::queue<int> q; q.push(best); distf[best / NX][best % NX] = 0;
        static const int dx8[8] = {1, -1, 0, 0, 1, 1, -1, -1}, dy8[8] = {0, 0, 1, -1, 1, -1, 1, -1};
        while (!q.empty()) {
            int c = q.front(); q.pop(); int cy = c / NX, cx = c % NX;
            for (int k = 0; k < 8; ++k) {
                int nx = cx + dx8[k], ny = cy + dy8[k];
                if (nx < 0 || ny < 0 || nx >= NX || ny >= NY || !walk[ny][nx]) continue;
                if (k >= 4 && (!walk[cy][nx] || !walk[ny][cx])) continue; // no diagonal corner cutting
                if (distf[ny][nx] >= 0) continue;
                distf[ny][nx] = distf[cy][cx] + 1; q.push(ny * NX + nx);
            }
        }
        goal_ix = gx_i; goal_iy = gy_i;
    }
    // direction toward goal, or -1 if unreachable
    i64 nav_dir(i64 sx, i64 sy, i64 rad) const {
        if (goal_ix < 0) return -1;
        int ix, iy; cell_of(sx, sy, ix, iy);
        i64 bestd = -1; int bx = -1, by = -1;
        // start search from my cell; if my cell is blocked look around
        for (int oy = -2; oy <= 2; ++oy) for (int ox = -2; ox <= 2; ++ox) {
            int nx = ix + ox, ny = iy + oy;
            if (nx < 0 || ny < 0 || nx >= NX || ny >= NY) continue;
            if (distf[ny][nx] < 0) continue;
            if (!seg_ok(sx, sy, OX + nx * CELL, OY + ny * CELL, rad)) continue;
            // prefer lower distance; among ties prefer straighter
            i64 d = distf[ny][nx] * 1000;
            i64 cx = OX + nx * CELL, cy = OY + ny * CELL;
            i64 dd = (cx - sx) * (cx - sx) + (cy - sy) * (cy - sy);
            d += dd / (CELL * CELL); // small penalty for farther neighbor
            if (bestd < 0 || d < bestd) { bestd = d; bx = nx; by = ny; }
        }
        if (bx < 0) return -1;
        return atan2_mdeg(OY + by * CELL - sy, OX + bx * CELL - sx);
    }
};

// ---------------------------------------------------------------- bot state
struct Bot {
    std::string mode;
    int team_idx = 0, slot_in_team = 0, abs_slot = 0, n_teams = 2, self = 0;
    Loadout los[6];
    bool crown = false, payload = false;
    Geo geo;
    // payload map data (view coords)
    std::vector<std::array<i64, 2>> track, towers;
    std::array<i64, 2> mortar{0, 0}, mortar_pos{0, 0}, boost_pos{0, 0};
    std::vector<std::array<i64, 5>> ledges;
    i64 cart_x = 0, cart_y = 0, cart_prog = 0, cart_best = 0, cart_slow = 0;
    i64 site_hp[3]{25000, 25000, 25000}, site_ready[3]{0, 0, 0}; int site_owner[3]{-1, -1, -1};
    // crown data
    i64 crown_x = 0, crown_y = 0; int crown_holder = -1;
    i64 m_state = 0, m_hp = 0, m_cd = 0, m_owner = -1, m_x = 0, m_y = 0;
    i64 boost_on = 0, boost_x = 0, boost_y = 0;
    std::vector<std::array<i64, 4>> grass;
    // units
    UnitObs u[6];
    std::vector<ProjObs> projs;
    i64 t = 0, left = 0;
    std::array<i64, 3> scores{};
    std::array<i64, 6> px{}, py{}, vx{}, vy{}; bool have_prev = false;
    int deploy_try = 0;
    int reserve_ticks = 0, reserve_target = -1;
    int pend[8]{}; // ticks until a submitted skill/ult of this kind executes; avoid re-submitting (wasted ticks)
    bool phantom_submitted = false; int last_phantom_target = -1;

    i64 dist2(int i, i64 x, i64 y) const { i64 dx = u[i].x - x, dy = u[i].y - y; return dx*dx + dy*dy; }
    bool enemy(int i) const { return u[i].alive && u[i].team != u[self].team; }
    bool vis_enemy(int i) const { return enemy(i) && u[i].visible; }
    const Loadout& me_lo() const { return los[self]; }
    const UnitObs& me() const { return u[self]; }
    i64 my_radius() const { return me_lo().body == BODY_LARGE ? 1500 : me_lo().body == BODY_SMALL ? 600 : 1000; }

    void build_geo() {
        Config& c = geo.cfg;
        if (payload) {
            c.payload.enabled = true; c.payload.v3 = true; c.payload.use_guns = true; c.payload.use_mortar = true;
            c.payload.variant = 14; c.payload.body = 3700; c.payload.radius = 15500; c.payload.retreat = 1;
            c.payload.tower_range = 65000; c.payload.tower_damage = 700; c.payload.tower_cd = 22; c.payload.tower_windup = 8;
            c.payload.track = track; c.payload.towers = towers; c.payload.mortar = mortar; c.payload.ledges = ledges;
        }
        if (crown) {
            c.crown = true; c.lake.on = true; c.lake.mortar = true; c.lake.bushes = true;
        }
        geo.finish();
    }

    // predicted position of unit i after k ticks
    void predict(int i, i64 k, i64& x, i64& y) const {
        x = u[i].x + vx[i] * k; y = u[i].y + vy[i] * k;
        if (crown) { // keep on land: clamp toward lake ring
            if (geo.cfg.lake.wet(x, y, 700)) { x = u[i].x; y = u[i].y; }
        }
    }
    bool cart_blocks(i64 x0, i64 y0, i64 x1, i64 y1) const {
        if (!payload) return false;
        return Game::seg_circle_hit(x0, y0, x1, y1, cart_x, cart_y, 3700 + 400);
    }
    bool fire_ok(int i, i64 tx, i64 ty) const {
        if (!geo.fire_ok(me().x, me().y, tx, ty)) return false;
        if (cart_blocks(me().x, me().y, tx, ty)) return false;
        if (crown) { // avoid shooting across own gate membrane
            (void)i;
        }
        return true;
    }

    // ------------------------------------------------------------ action emission
    Action act{};

    void move_to(i64 tx, i64 ty, i64 speed = 1000) {
        i64 d = atan2_mdeg(ty - me().y, tx - me().x);
        act = Action{ACT_MOVE, d, speed, 0, 0};
    }
    void nav_to(i64 tx, i64 ty) {
        const i64 sx = me().x, sy = me().y, rad = my_radius();
        if (geo.seg_ok(sx, sy, tx, ty, rad) && !geo.g->point_legal_for_unit(tx, ty, rad, false)) {
            // target itself illegal, ok if close enough: handled by bfs goal
        }
        if (geo.seg_ok(sx, sy, tx, ty, rad)) { move_to(tx, ty); return; }
        geo.bfs(tx, ty);
        i64 d = geo.nav_dir(sx, sy, rad);
        if (d < 0) { move_to(tx, ty); return; }
        act = Action{ACT_MOVE, d, 1000, 0, 0};
    }
    bool busy() const { return me().stun_t > 0 || me().recovery_t > 0 || me().dash_t > 0; }
    // Crown: route through a bridge when the straight line crosses water.
    void crown_nav(i64 tx, i64 ty) {
        const i64 sx = me().x, sy = me().y, rad = my_radius();
        const auto& L = geo.cfg.lake;
        i64 dx = sx - L.cx, dy = sy - L.cy, d = isqrt(dx * dx + dy * dy);
        i64 tdx = tx - L.cx, tdy = ty - L.cy, td = isqrt(tdx * tdx + tdy * tdy);
        // any straight line blocked by water in the lake map: route via the bridge nearest to me (or to the target if I am on the island)
        bool need_bridge = !geo.seg_ok(sx, sy, tx, ty, rad);
        if (need_bridge) {
            int best = 0; i64 bs = -(1LL << 62);
            for (int k = 0; k < 3; ++k) {
                i64 c = cos_mdeg(L.angles[k]), sn = sin_mdeg(L.angles[k]);
                i64 dot = (d < 25000 ? (tdx * c + tdy * sn) : (dx * c + dy * sn));
                if (dot > bs) { bs = dot; best = k; }
            }
            i64 c = cos_mdeg(L.angles[best]), sn = sin_mdeg(L.angles[best]);
            // waypoints: outer bridge mouth, mid-bridge, inner bridge mouth
            i64 wx = L.cx, wy = L.cy;
            if (d > 40000) { wx = L.cx + 47000 * c / TRIG_SCALE; wy = L.cy + 47000 * sn / TRIG_SCALE; }
            else if (d > 23000) { wx = L.cx + 33000 * c / TRIG_SCALE; wy = L.cy + 33000 * sn / TRIG_SCALE; }
            else { wx = L.cx + 20000 * c / TRIG_SCALE; wy = L.cy + 20000 * sn / TRIG_SCALE; }
            if (d > 48000 && geo.seg_ok(sx, sy, wx, wy, rad)) { move_to(wx, wy); return; }
            if (geo.seg_ok(sx, sy, wx, wy, rad)) { move_to(wx, wy); return; }
            geo.bfs(wx, wy);
            i64 dd = geo.nav_dir(sx, sy, rad);
            if (dd >= 0) { act = Action{ACT_MOVE, dd, 1000, 0, 0}; return; }
            // fallback: walk along the shore tangent toward the bridge mouth (never into the water)
            i64 rdir = atan2_mdeg(dy, dx);
            i64 want = atan2_mdeg(wy - sy, wx - sx);
            i64 tang = (angle_diff_mdeg(rdir, want) >= 0) ? norm_mdeg(rdir + 90000) : norm_mdeg(rdir - 90000);
            move_to(sx + 8000 * cos_mdeg(tang) / TRIG_SCALE, sy + 8000 * sin_mdeg(tang) / TRIG_SCALE);
            return;
        }
        nav_to(tx, ty);
    }

    // fire weapon w (main=2 / sub=3) at predicted position of target i
    bool shoot(int i, bool main) {
        if (!vis_enemy(i)) return false;
        int w = main ? me_lo().main_w : me_lo().sub_w;
        if (main && (me().cd_main > 0 || me().cd_gcd > 0)) return false;
        if (!main && (me().cd_sub > 0 || me().cd_gcd > 0)) return false;
        i64 k = main ? ACT_PRIMARY : ACT_SECONDARY;
        i64 d2 = dist2(i, me().x, me().y);
        if (w == WEP_STAFF) {
            // heal: self or ally within 40000 with lowest hp ratio
            int best = self; i64 br = me().hp * 100 / imax(1, me().max_hp);
            for (int j = 0; j < 6; ++j) if (j != self && u[j].alive && u[j].team == u[self].team && u[j].visible) {
                i64 r = u[j].hp * 100 / imax(1, u[j].max_hp);
                if (dist2(j, me().x, me().y) <= 40000LL * 40000 && r < br) { br = r; best = j; }
            }
            if (br >= 85) return false;
            act = Action{k, (i64)(best == self ? 0 : best), 0, 0, 0};
            return true;
        }
        if (w == WEP_BLADE) {
            i64 reach = (u[i].stun_t > 0 ? 5500 : 3300); // stunned targets cannot walk out of the arc
            if (d2 > reach * reach) return false;
            i64 px_, py_; predict(i, 7, px_, py_); // 3-tick input delay + 4-tick windup
            i64 d = atan2_mdeg(py_ - me().y, px_ - me().x);
            act = Action{k, d, 1000, 0, 0};
            return true;
        }
        // ranged: predict
        i64 range = w == WEP_SNIPER ? 75000 : 48000;
        if (d2 > range * range) return false;
        i64 d = isqrt(d2);
        i64 spd = w == WEP_SNIPER ? 4000 : 2000;
        i64 k2 = 3 + d / spd + (w == WEP_SNIPER ? 12 : 0);
        i64 tx, ty; predict(i, k2, tx, ty);
        if (!fire_ok(i, tx, ty)) return false;
        i64 dir = atan2_mdeg(ty - me().y, tx - me().x);
        if (w == WEP_SNIPER && me().windup_t > 0) dir = dir; // continue aiming
        act = Action{k, dir, 0, 0, 0};
        return true;
    }
    // keep an existing windup: aim (sniper) or step (blade)
    bool continue_windup(int tgt) {
        if (me().windup_t <= 0 && me().double_fire_cd <= 0) return false;
        int wk = me().windup_kind;
        if (me().double_fire_cd > 0) { // second-shot window
            i64 dir = atan2_mdeg(u[tgt].y - me().y, u[tgt].x - me().x);
            act = Action{ACT_PRIMARY, dir, me().double_fire_cd <= 2 ? 1 : 0, 0, 0};
            return true;
        }
        if (wk == 3 || wk == 4) {
            if (!vis_enemy(tgt)) return false;
            i64 k2 = 3 + 12 + isqrt(dist2(tgt, me().x, me().y)) / 4000;
            i64 tx, ty; predict(tgt, k2, tx, ty);
            i64 dir = atan2_mdeg(ty - me().y, tx - me().x);
            int c = int(16 - me().windup_t);
            act = Action{(wk == 3) ? ACT_PRIMARY : ACT_SECONDARY, dir, (c >= 14 && dist2(tgt, me().x, me().y) < 2500LL * 2500) ? 1 : 0, 0, 0};
            return true;
        }
        if (wk == 1 || wk == 2) {
            i64 d = dist2(tgt, me().x, me().y);
            if (d > 6000LL * 6000) return false; // let normal logic chase
            i64 px_, py_; predict(tgt, me().windup_t > 0 ? me().windup_t : 1, px_, py_);
            i64 dir = atan2_mdeg(py_ - me().y, px_ - me().x);
            act = Action{(wk == 1) ? ACT_PRIMARY : ACT_SECONDARY, dir, 700, 0, 0};
            return true;
        }
        return false;
    }
    void try_skill(int tgt) {
        if (me().cd_skill > 0 || busy() || pend[4] > 0) return;
        int w = me_lo().main_w;
        if (w == WEP_ENERGY) { if (vis_enemy(tgt) && dist2(tgt, me().x, me().y) < 45000LL * 45000) act = Action{ACT_SKILL, 0, 0, 0, 0}; }
        else if (w == WEP_SNIPER) { if (vis_enemy(tgt) && dist2(tgt, me().x, me().y) < 60000LL * 60000) act = Action{ACT_SKILL, 0, 0, 0, 0}; }
        else if (w == WEP_BLADE) { if ((t >= 40 && me().spawn_haste_t <= 40 && crown) || (vis_enemy(tgt) && dist2(tgt, me().x, me().y) < 5000LL * 5000)) act = Action{ACT_SKILL, 0, 0, 0, 0}; } // strong strike: +25% speed, next hit slows
        else if (w == WEP_STAFF) {
            if (vis_enemy(tgt) && dist2(tgt, me().x, me().y) < 55000LL * 55000) {
                i64 tx, ty; predict(tgt, 12, tx, ty);
                act = Action{ACT_SKILL, tx, ty, 0, 0};
            }
        }
    }
    void try_def(int threat_dir, bool threat) {
        if (me().cd_def > 0 || busy() || pend[6] > 0) return;
        int d = me_lo().def_s;
        if (d == DEF_SHIELD) {
            bool enemy_close = false; for (int i = 0; i < 6; ++i) if (vis_enemy(i) && dist2(i, me().x, me().y) < 9000LL * 9000) enemy_close = true;
            if (me().shield <= 0 && me().shield_t <= 0 && (me().hp < me().max_hp * 85 / 100 || threat || enemy_close)) act = Action{ACT_DEF_SKILL, 0, 0, 0, 0};
        } else if (d == DEF_DEFLECT) {
            if (threat) act = Action{ACT_DEF_SKILL, threat_dir, 0, 0, 0};
        } else {
            if (me().hp < me().max_hp * 85 / 100) act = Action{ACT_DEF_SKILL, 0, 0, 0, 0};
        }
    }
    void try_ult(int tgt) {
        if (me().sp < 10000 || busy() || pend[7] > 0) return;
        int s = me_lo().ult_s;
        if (s == ULT_LASER) {
            if (vis_enemy(tgt) && dist2(tgt, me().x, me().y) < 70000LL * 70000) {
                i64 tx, ty; predict(tgt, 20, tx, ty);
                if (fire_ok(tgt, tx, ty)) act = Action{ACT_ULT, atan2_mdeg(ty - me().y, tx - me().x), 0, 0, 0};
            }
        } else if (s == ULT_DEATH) {
            if (vis_enemy(tgt) && dist2(tgt, me().x, me().y) < 80000LL * 80000 && u[tgt].ult_target_cd[1] <= 0) act = Action{ACT_ULT, tgt, 0, 0, 0};
        } else if (s == ULT_PHANTOM) {
            if (vis_enemy(tgt) && dist2(tgt, me().x, me().y) < 60000LL * 60000 && (!crown || dist2(tgt, me().x, me().y) > 5000LL * 5000) && u[tgt].ult_target_cd[2] <= 0) {
                bool taken = false;
                for (int j = 0; j < 6; ++j) if (j != self && u[j].alive && u[j].team == u[self].team) { i64 m = u[j].msg; if (m >= 40 && m <= 45 && m - 40 == tgt) taken = true; }
                if (!taken) { act = Action{ACT_ULT, tgt, 0, 0, 0}; phantom_submitted = true; last_phantom_target = tgt; }
            }
        } else {
            int best = self; i64 br = me().hp * 100 / imax(1, me().max_hp);
            for (int j = 0; j < 6; ++j) if (u[j].alive && u[j].team == u[self].team && j < 3 || (j != self && u[j].alive && u[j].team == u[self].team)) {
                i64 r = u[j].hp * 100 / imax(1, u[j].max_hp);
                if (r < br) { br = r; best = j; }
            }
            if (br < 70 || me().hp < me().max_hp * 50 / 100) act = Action{ACT_ULT, best, 0, 0, 0};
        }
    }
    void try_move_skill(i64 tx, i64 ty) {
        if (me().cd_move > 0 || busy() || pend[5] > 0) return;
        int m = me_lo().move_s;
        i64 dx = tx - me().x, dy = ty - me().y, d2 = dx*dx + dy*dy;
        if (m == MOVE_DASH) {
            if (d2 > 25000LL * 25000) {
                i64 dir = atan2_mdeg(dy, dx);
                i64 ex = me().x + 6000 * cos_mdeg(dir) / TRIG_SCALE, ey = me().y + 6000 * sin_mdeg(dir) / TRIG_SCALE;
                if (geo.seg_ok(me().x, me().y, ex, ey, my_radius()) && geo.g->point_legal_for_unit(ex, ey, my_radius(), false)) act = Action{ACT_MOVE_SKILL, dir, 0, 0, 0};
            }
        } else if (m == MOVE_HASTE) {
            if (d2 > 12000LL * 12000 && me().spawn_haste_t <= 0) act = Action{ACT_MOVE_SKILL, 0, 0, 0, 0};
        } else {
            if (me().hp < me().max_hp * 40 / 100) act = Action{ACT_MOVE_SKILL, 0, 0, 0, 0};
        }
    }

    // projectile threat: return -1 if none, else direction of the threat
    int threat() const {
        int best = -1; i64 bestd = 1e18;
        const bool low_hp = me().hp < me().max_hp * 35 / 100;
        for (const auto& p : projs) {
            if (p.team == me().team) continue;
            if (!low_hp && p.kind != 1 && p.kind != 2 && p.kind != 3 && p.kind != 5) continue; // ignore ordinary bolts
            i64 rx = me().x - p.x, ry = me().y - p.y;
            i64 v2 = p.vx * p.vx + p.vy * p.vy; if (v2 == 0) continue;
            i64 tt = (rx * p.vx + ry * p.vy) / v2;
            if (tt < 0 || tt > 14) continue;
            i64 cx = p.x + p.vx * tt, cy = p.y + p.vy * tt;
            i64 d2 = (cx - me().x) * (cx - me().x) + (cy - me().y) * (cy - me().y);
            i64 rr = p.radius + my_radius() + 600;
            if (d2 < rr * rr && d2 < bestd) { bestd = d2; best = int(atan2_mdeg(ry, rx)); }
        }
        return best;
    }

    // ------------------------------------------------------------ per-tick decision
    Action decide() {
        act = Action{};
        for (int k = 0; k < 8; ++k) if (pend[k] > 0) --pend[k];
        if (!me().alive) { return act; }
        // update velocity estimates
        if (have_prev) for (int i = 0; i < 6; ++i) { vx[i] = iclamp(u[i].x - px[i], -1500, 1500); vy[i] = iclamp(u[i].y - py[i], -1500, 1500); if (!u[i].visible || !u[i].alive) { vx[i] = 0; vy[i] = 0; } }
        for (int i = 0; i < 6; ++i) { px[i] = u[i].x; py[i] = u[i].y; }
        have_prev = true;

        int tgt = -1; i64 bd = 1e18;
        for (int i = 0; i < 6; ++i) if (vis_enemy(i)) { i64 d = dist2(i, me().x, me().y); if (d < bd) { bd = d; tgt = i; } }
        if (crown) { // enemy holder first; ignore far wanderers while the crown is contested elsewhere
            for (int i = 0; i < 6; ++i) if (vis_enemy(i) && crown_holder == i) tgt = i;
            if (tgt >= 0 && crown_holder != tgt && crown_holder >= 0 && dist2(tgt, me().x, me().y) > 15000LL * 15000) tgt = -1;
        }
        if (tgt >= 0) { // focus fire on the weakest enemy within reach (and inside/near the cart circle in payload)
            int weak = -1; i64 whp = 1e18;
            for (int i = 0; i < 6; ++i) if (vis_enemy(i) && dist2(i, me().x, me().y) < 32000LL * 32000) {
                if (payload && dist2(i, cart_x, cart_y) > 20000LL * 20000) continue;
                i64 h = u[i].hp + u[i].shield; if (h < whp) { whp = h; weak = i; }
            }
            if (weak >= 0) tgt = weak;
        }
        int thr = threat();
        bool threat = thr >= 0;

        // laser active: steer
        if (me().laser_t > 0) {
            if (vis_enemy(tgt)) { i64 tx, ty; predict(tgt, 2, tx, ty); act = Action{ACT_ULT, atan2_mdeg(ty - me().y, tx - me().x), 0, 0, 0}; }
            return act;
        }
        if (busy()) return act;

        // dodge first (unless attacking with blade at melee range)
        if (threat) {
            i64 side = ((me().x - cart_x) * 0); (void)side;
            i64 perp = norm_mdeg(thr + 90000);
            // pick side away from the projectile line
            i64 alt = norm_mdeg(thr - 90000);
            auto ok = [&](i64 d) { i64 ex = me().x + 1500 * cos_mdeg(d) / TRIG_SCALE, ey = me().y + 1500 * sin_mdeg(d) / TRIG_SCALE; return geo.g->point_legal_for_unit(ex, ey, my_radius(), false); };
            i64 d = ok(perp) ? perp : alt;
            if (me_lo().def_s == DEF_DEFLECT && me().cd_def <= 0) act = Action{ACT_DEF_SKILL, thr, 0, 0, 0};
            else act = Action{ACT_MOVE, d, 1000, 0, 0};
            return act;
        }

        // windup continuation
        bool rush = payload && dist2(self, cart_x, cart_y) > 14500LL * 14500;
        // attacker low on hp: step out of the circle behind the cart and regen (growth) instead of dying
        static int retreat = 0;
        if (payload && team_idx == 0) {
            if (false) retreat = 1; // measured: leaving the circle costs more than it saves
            if (me().hp > me().max_hp * 75 / 100) retreat = 0;
            if (retreat && me().hp < me().max_hp * 75 / 100) {
                i64 fdir = track_forward_dir();
                i64 bx = cart_x - 19000 * cos_mdeg(fdir) / TRIG_SCALE, by = cart_y - 19000 * sin_mdeg(fdir) / TRIG_SCALE;
                if (dist2(self, bx, by) > 4000LL * 4000) { nav_to(bx, by); return act; }
                try_def(0, false); return act;
            }
        }
        bool rush_c = crown && crown_holder < 0 && dist2(self, crown_x, crown_y) > 12000LL * 12000;
        if (rush && (me().windup_t > 0 || me().double_fire_cd > 0)) {
            // cancel sniping from afar: get back to the cart
            act = Action{ACT_MOVE, atan2_mdeg(cart_y - me().y, cart_x - me().x), 1000, 0, 0};
            return act;
        }
        if (me().windup_t > 0 || me().double_fire_cd > 0) {
            if (tgt >= 0 && continue_windup(tgt)) return act;
            if (me().windup_kind == 3 || me().windup_kind == 4) {
                // lost target: cancel by moving
                if (tgt < 0) { act = Action{ACT_MOVE, me().dir, 1000, 0, 0}; return act; }
            }
            return act; // hold
        }

        if (me_lo().main_w == WEP_STAFF && !rush && me().cd_main <= 0 && me().cd_gcd <= 0 && busy() == false) {
            int best = self; i64 br = me().hp * 100 / imax(1, me().max_hp);
            for (int j = 0; j < 6; ++j) if (j != self && u[j].alive && u[j].team == u[self].team && u[j].visible) {
                i64 r = u[j].hp * 100 / imax(1, u[j].max_hp);
                if (dist2(j, me().x, me().y) <= 40000LL * 40000 && r < br) { br = r; best = j; }
            }
            if (br < 92) { act = Action{ACT_PRIMARY, (i64)(best == self ? 0 : best), 0, 0, 0}; return act; }
        }
        if (tgt >= 0 && !rush && !rush_c) {
            bool holding = crown && crown_holder == self && dist2(tgt, me().x, me().y) < 32000LL * 32000 && u[tgt].hp > u[tgt].max_hp * 25 / 100;
            if (holding) return crown_move(tgt); // keep kiting instead of stopping to shoot
            try_ult(tgt);
            if (act.kind != ACT_NONE) return act;
            try_skill(tgt);
            if (act.kind != ACT_NONE) return act;
            if (shoot(tgt, true)) return act;
            if (shoot(tgt, false)) return act;
            try_def(0, threat);
            if (act.kind != ACT_NONE) return act;
        } else {
            try_def(0, false);
            if (act.kind != ACT_NONE) return act;
        }

        // melee bots close the gap on a reachable target instead of holding position
        if (tgt >= 0 && me_lo().main_w == WEP_BLADE) {
            i64 d2t = dist2(tgt, me().x, me().y);
            bool near_cart_ok = !payload || dist2(tgt, cart_x, cart_y) < 22000LL * 22000 || d2t < 15000LL * 15000;
            if (d2t < 30000LL * 30000 && near_cart_ok && !(crown && crown_holder == self)) { if (crown) crown_nav(u[tgt].x, u[tgt].y); else nav_to(u[tgt].x, u[tgt].y); return act; }
        }
        // mode specific movement
        if (crown) { crown_move(tgt); finish_msg(); return act; }
        payload_move(tgt); note_pending(); return act;
    }
    void note_pending() { if (act.kind >= 4 && act.kind <= 7) pend[int(act.kind)] = 3; }
    void finish_msg() {
        note_pending();
        if (phantom_submitted) { reserve_ticks = 3; reserve_target = last_phantom_target; phantom_submitted = false; }
        if (reserve_ticks > 0) { act.msg = 40 + reserve_target; --reserve_ticks; return; }
        if (crown_holder == self && act.kind == ACT_MOVE) {
            int k = int(((act.arg0 % 360000 + 360000) % 360000 + 15000) / 30000) % 12;
            act.msg = 80 + k;
        }
    }

    // ------------------------------------------------------------ crown
    Action crown_move(int tgt) {
        const i64 sx = me().x, sy = me().y;
        int mate = -1; for (int j = 0; j < 6; ++j) if (j != self && u[j].alive && u[j].team == u[self].team) mate = j;
        bool i_hold = (crown_holder == self);
        bool mate_holds = (crown_holder == mate);
        if (mortar_ok()) return act;
        // boost
        if (boost_on && dist2(self, boost_x, boost_y) < 25000LL * 25000 && !i_hold) { crown_nav(boost_x, boost_y); return act; }
        if (i_hold) {
            // kite away from nearest enemy, toward open space
            int ne = -1; i64 nd = 1e18;
            for (int i = 0; i < 6; ++i) if (vis_enemy(i)) { i64 d = dist2(i, sx, sy); if (d < nd) { nd = d; ne = i; } }
            if (ne >= 0 && nd < 45000LL * 45000) {
                i64 ax = 0, ay = 0, n = 0;
                for (int i = 0; i < 6; ++i) if (vis_enemy(i) && dist2(i, sx, sy) < 60000LL * 60000) { i64 d = imax(1000, isqrt(dist2(i, sx, sy))); ax += (sx - u[i].x) * 10000 / d; ay += (sy - u[i].y) * 10000 / d; ++n; }
                if (n) { ax /= n; ay /= n; }
                // candidate directions: away, plus +/- 60 deg; score by min enemy distance & legality
                i64 base = atan2_mdeg(ay, ax); i64 bestd = -1; i64 bestdir = base;
                for (int k = -2; k <= 2; ++k) {
                    i64 d = norm_mdeg(base + k * 30000);
                    i64 ex = sx + 20000 * cos_mdeg(d) / TRIG_SCALE, ey = sy + 20000 * sin_mdeg(d) / TRIG_SCALE;
                    if (!geo.seg_ok(sx, sy, ex, ey, my_radius())) continue;
                    i64 mind = 1e18; for (int i = 0; i < 6; ++i) if (vis_enemy(i)) { i64 px_ = u[i].x + vx[i] * 10, py_ = u[i].y + vy[i] * 10; i64 dd = (px_ - ex) * (px_ - ex) + (py_ - ey) * (py_ - ey); mind = imin(mind, dd); }
                    if (mate >= 0 && u[mate].alive) { i64 dm = (u[mate].x - ex) * (u[mate].x - ex) + (u[mate].y - ey) * (u[mate].y - ey); if (dm < 10000LL * 10000) mind += 15000; }
                    if (mind > bestd) { bestd = mind; bestdir = d; }
                }
                // keep fighting if mate is close and enemy is weak
                if (tgt >= 0 && u[tgt].hp < u[tgt].max_hp * 35 / 100 && nd < 30000LL * 30000 && shoot(tgt, true)) return act;
                if (me_lo().move_s == MOVE_DASH && me().cd_move <= 0 && nd < 25000LL * 25000) { act = Action{ACT_MOVE_SKILL, bestdir, 0, 0, 0}; return act; }
                act = Action{ACT_MOVE, bestdir, 1000, 0, 0};
                return act;
            }
            // no immediate threat: keep drifting away from visible enemies toward open ground
            i64 ax = 0, ay = 0, n = 0;
            for (int i = 0; i < 6; ++i) if (vis_enemy(i)) { i64 d = imax(1000, isqrt(dist2(i, sx, sy))); ax += (sx - u[i].x) * 10000 / d; ay += (sy - u[i].y) * 10000 / d; ++n; }
            if (n) {
                i64 base = atan2_mdeg(ay, ax); i64 bestd = -1, bestdir = base;
                for (int k = -2; k <= 2; ++k) {
                    i64 d = norm_mdeg(base + k * 30000);
                    i64 ex = sx + 12000 * cos_mdeg(d) / TRIG_SCALE, ey = sy + 12000 * sin_mdeg(d) / TRIG_SCALE;
                    if (!geo.seg_ok(sx, sy, ex, ey, my_radius()) || !geo.g->point_legal_for_unit(ex, ey, my_radius(), false)) continue;
                    i64 mind = 1e18; for (int i = 0; i < 6; ++i) if (vis_enemy(i)) mind = imin(mind, (u[i].x - ex) * (u[i].x - ex) + (u[i].y - ey) * (u[i].y - ey));
                    if (mind > bestd) { bestd = mind; bestdir = d; }
                }
                if (bestd > 0) { act = Action{ACT_MOVE, bestdir, 1000, 0, 0}; return act; }
            }
            if (mate >= 0 && u[mate].alive) { i64 d2m = dist2(mate, sx, sy); if (d2m > 15000LL * 15000) { crown_nav(u[mate].x, u[mate].y); return act; } }
            act = Action{};
            return act;
        }
        if (mate_holds && mate >= 0) {
            // escort: intercept enemies approaching the holder, otherwise stay close to the holder
            if (tgt >= 0 && dist2(tgt, u[mate].x, u[mate].y) < 40000LL * 40000) { crown_nav(u[tgt].x, u[tgt].y); return act; }
            i64 dxm = sx - u[mate].x, dym = sy - u[mate].y;
            if (dxm * dxm + dym * dym > 9000LL * 9000) { if (dxm * dxm + dym * dym > 30000LL * 30000) try_move_skill(u[mate].x, u[mate].y); if (act.kind == ACT_NONE) crown_nav(u[mate].x, u[mate].y); return act; }
            act = Action{};
            return act;
        }
        // go get the crown
        if (dist2(self, crown_x, crown_y) > 15000LL * 15000) { try_move_skill(crown_x, crown_y); if (act.kind != ACT_NONE) return act; }
        crown_nav(crown_x, crown_y);
        return act;
    }
    bool mortar_ok() {
        if (m_state != 0 || m_cd > 0 || m_hp <= 0) return false;
        i64 mx = mortar[0], my = mortar[1];
        if (dist2(self, mx, my) > 5000LL * 5000) return false;
        // choose target: enemy predicted position with no ally nearby
        int best = -1; i64 bs = 0;
        for (int i = 0; i < 6; ++i) if (vis_enemy(i)) {
            i64 tx, ty; predict(i, 60, tx, ty);
            i64 n = 0; for (int j = 0; j < 6; ++j) if (u[j].alive && u[j].team == u[self].team && (u[j].x - tx) * (u[j].x - tx) + (u[j].y - ty) * (u[j].y - ty) < 22000LL * 22000) ++n;
            if (n) continue;
            i64 s = 0; for (int j = 0; j < 6; ++j) if (vis_enemy(j)) { i64 d = (u[j].x - tx) * (u[j].x - tx) + (u[j].y - ty) * (u[j].y - ty); if (d < 20000LL * 20000) s += 30000 - isqrt(d); }
            if (s > bs) { bs = s; best = i; }
        }
        if (best < 0) return false;
        i64 tx, ty; predict(best, 60, tx, ty);
        if (crown) act = Action{9, tx, ty, 0, 0};
        else act = Action{9, 2, tx, ty, 0};
        return true;
    }

    // ------------------------------------------------------------ payload
    Action payload_move(int tgt) {
        const i64 sx = me().x, sy = me().y;
        bool attacker = (team_idx == 0);
        i64 fdir = track_forward_dir();
        if (attacker) {
            // tower priority
            for (int id = 0; id < 2; ++id) {
                if (site_hp[id] > 0 && site_owner[id] >= 0) {
                    i64 tx = towers[id][0], ty = towers[id][1];
                    i64 d2 = (tx - sx) * (tx - sx) + (ty - sy) * (ty - sy);
                    if (d2 < 48000LL * 48000 && fire_ok(id, tx, ty) && (tgt < 0 || bd_close(tgt, 20000))) {
                        if (me_lo().main_w == WEP_BLADE) { if (d2 < 6000LL * 6000) { act = Action{ACT_PRIMARY, atan2_mdeg(ty - sy, tx - sx), 0, 0, 0}; return act; } }
                        else if (me().cd_main <= 0 && me().cd_gcd <= 0) { act = Action{ACT_PRIMARY, atan2_mdeg(ty - sy, tx - sx), 0, 0, 0}; return act; }
                        else if (me().cd_sub <= 0 && me().cd_gcd <= 0 && me_lo().sub_w != WEP_BLADE && me_lo().sub_w != WEP_STAFF) { act = Action{ACT_SECONDARY, atan2_mdeg(ty - sy, tx - sx), 0, 0, 0}; return act; }
                        if (d2 > 40000LL * 40000) { nav_to(tx, ty); return act; }
                    }
                }
            }
            // desired position: ahead of cart on the push circle
            i64 r = 11000;
            i64 lateral = (slot_in_team == 1) ? -7000 : (slot_in_team == 2) ? 7000 : 0;
            i64 px_ = cart_x + r * cos_mdeg(fdir) / TRIG_SCALE - lateral * sin_mdeg(fdir) / TRIG_SCALE;
            i64 py_ = cart_y + r * sin_mdeg(fdir) / TRIG_SCALE + lateral * cos_mdeg(fdir) / TRIG_SCALE;
            i64 d2c = (sx - cart_x) * (sx - cart_x) + (sy - cart_y) * (sy - cart_y);
            if (tgt >= 0 && d2c < 15000LL * 15000 && bd_close(tgt, 35000) && u[tgt].hp < u[tgt].max_hp * 40 / 100) {
                // finish off nearby low hp defender (stay within circle)
                i64 ex = u[tgt].x, ey = u[tgt].y;
                if ((ex - cart_x) * (ex - cart_x) + (ey - cart_y) * (ey - cart_y) < 14000LL * 14000) { nav_to(ex, ey); return act; }
            }
            if (d2c > 13000LL * 13000 || (px_ - sx) * (px_ - sx) + (py_ - sy) * (py_ - sy) > 6000LL * 6000) { nav_to(px_, py_); try_move_skill(px_, py_); return act; }
            // in place: face enemies, use dash/haste opportunistically? no
            act = Action{};
            return act;
        }
        // ---------------- defender
        if (defender_mortar()) return act;
        // drop off the spawn plateau: in defender view the one-way ledge is at y=-67751 (x in [-26779,26440]);
        // walking down is impossible, only a dash in the allowed direction crosses it.
        if (me().y < -65000 && t < 2000) {
            i64 gx = iclamp(me().x, -20000, 20000);
            if (me().cd_move <= 0 && me().y > -71500 && me_lo().move_s == MOVE_DASH) {
                act = Action{ACT_MOVE_SKILL, 90000, 0, 0, 0}; return act;
            }
            nav_to(gx, -40000);
            return act;
        }
        if (defender_deploy()) return act;
        // position: beside the cart (lateral), so shots at attackers in the circle are not blocked by the cart body
        i64 r = 12500;
        i64 side = (slot_in_team == 0) ? -1 : 1;
        i64 px_ = cart_x + r * side * sin_mdeg(fdir) / TRIG_SCALE + 3000 * cos_mdeg(fdir) / TRIG_SCALE;
        i64 py_ = cart_y - r * side * cos_mdeg(fdir) / TRIG_SCALE + 3000 * sin_mdeg(fdir) / TRIG_SCALE;
        if (tgt >= 0 && bd_close(tgt, 22000)) {
            // engage: move toward the attacker but stay inside the push circle
            i64 ex = u[tgt].x, ey = u[tgt].y;
            i64 dc = (ex - cart_x) * (ex - cart_x) + (ey - cart_y) * (ey - cart_y);
            if (dc < 13000LL * 13000 && !bd_close(tgt, 6000) && me_lo().main_w != WEP_BLADE) { nav_to(ex, ey); return act; }
        }
        i64 d2c = (sx - cart_x) * (sx - cart_x) + (sy - cart_y) * (sy - cart_y);
        if (d2c > 13500LL * 13500 || (px_ - sx) * (px_ - sx) + (py_ - sy) * (py_ - sy) > 7000LL * 7000) {
            // when far, aim a little ahead of the cart along the track to intercept it
            if (d2c > 30000LL * 30000) { px_ += 6000 * cos_mdeg(fdir) / TRIG_SCALE; py_ += 6000 * sin_mdeg(fdir) / TRIG_SCALE; }
            nav_to(px_, py_); try_move_skill(px_, py_); return act; }
        act = Action{};
        return act;
    }
    bool bd_close(int i, i64 r) { return dist2(i, me().x, me().y) < r * r; }
    i64 track_forward_dir() {
        // direction of cart motion from track
        i64 nx, ny; std::tie(nx, ny) = geo.g->payload_point(iclamp(cart_prog + 15, 0, 1600));
        if ((nx - cart_x) * (nx - cart_x) + (ny - cart_y) * (ny - cart_y) < 100) { std::tie(nx, ny) = geo.g->payload_point(iclamp(cart_prog - 15, 0, 1600)); }
        if (nx == cart_x && ny == cart_y) return 90000;
        return atan2_mdeg(ny - cart_y, nx - cart_x);
    }
    bool defender_mortar() {
        if (site_hp[2] <= 0 || site_ready[2] > t) return false;
        i64 mx = mortar[0], my = mortar[1];
        i64 d2 = (mx - me().x) * (mx - me().x) + (my - me().y) * (my - me().y);
        if (d2 > 5000LL * 5000) return false;
        // predict cart position at +60 ticks
        i64 prog = cart_prog;
        if (cart_slow <= 0) prog = iclamp(prog + 60, 0, 1600); // assume attackers push at ~1/tick (half/full speed)
        i64 tx, ty; std::tie(tx, ty) = geo.g->payload_point(prog);
        if ((tx - mx) * (tx - mx) + (ty - my) * (ty - my) > 20000LL * 20000) return false;
        act = Action{9, 2, tx, ty, 0};
        return true;
    }
    bool defender_deploy() {
        // deploy/redeploy nearest living-destroyed tower when in range, or go to it at start
        int id = -1; i64 bd = 1e18;
        for (int k = 0; k < 2; ++k) {
            if (site_hp[k] > 0 && site_owner[k] >= 0) continue; // alive & owned
            i64 d = (towers[k][0] - me().x) * (towers[k][0] - me().x) + (towers[k][1] - me().y) * (towers[k][1] - me().y);
            if (d < bd) { bd = d; id = k; }
        }
        if (id < 0) return false;
        if (bd <= 5200LL * 5200) { act = Action{9, id, 0, 0, 0}; return true; }
        // go deploy only if the tower is reasonably close
        if (bd < 45000LL * 45000 && t < 900) { nav_to(towers[id][0], towers[id][1]); return true; }
        return false;
    }
};

// ---------------------------------------------------------------- turret AI
int decide_turret(const turret::Observation& o) {
    static std::array<i64, 5> lx{}, ly{}; static std::array<i64, 5> vx{}, vy{}; static i64 lt = -1; static i64 last_dir = -1;
    if (lt != o.t) { for (int i = 0; i < 5; ++i) { vx[i] = lx[i] ? iclamp(o.units[i].x - lx[i], -1500, 1500) : 0; vy[i] = ly[i] ? iclamp(o.units[i].y - ly[i], -1500, 1500) : 0; lx[i] = o.units[i].x; ly[i] = o.units[i].y; } lt = o.t; }
    int best = -1; i64 bs = -1;
    bool high = (o.burst == 3);
    for (int i = 0; i < 3; ++i) {
        const auto& u = o.units[i];
        if (!u.visible || u.spawn || u.invulnerable) continue;
        i64 dx = u.x - o.x, dy = u.y - o.y, d2 = dx*dx + dy*dy;
        if (d2 > 65000LL * 65000) continue;
        i64 d = isqrt(d2);
        i64 k = d / (high ? 3000 : 2000);
        i64 tx = u.x + vx[i] * k, ty = u.y + vy[i] * k;
        // score: prefer low hp, near cart (hurting pushers), deflectors avoided for normal shots
        i64 s = 100000 - u.hp;
        if (u.deflect && !high) s -= 50000;
        if (iabs(tx - o.cart_x) < 16000 && iabs(ty - o.cart_y) < 16000) s += 40000;
        s -= d / 10;
        if (s > bs) { bs = s; best = i; }
    }
    if (best < 0) return turret::HOLD;
    const auto& u = o.units[best];
    i64 k = isqrt((u.x - o.x) * (u.x - o.x) + (u.y - o.y) * (u.y - o.y)) / (high ? 3000 : 2000);
    i64 dir = int(norm_mdeg(atan2_mdeg(u.y + vy[best] * k - o.y, u.x + vx[best] * k - o.x)));
    last_dir = dir;
    return dir;
}

static Loadout choose_loadout(const std::string& mode, int team_idx, int slot) {
    // Meta build: double blade + haste + growth (strong in close-range cart fights and crown contests).
    if (mode == "payload") {
        if (team_idx == 0) {
            if (slot == 0) return {BODY_MEDIUM, WEP_ENERGY, WEP_BLADE, MOVE_HASTE, DEF_GROWTH, ULT_PHANTOM, true};
            if (slot == 1) return {BODY_SMALL, WEP_ENERGY, WEP_BLADE, MOVE_HASTE, DEF_GROWTH, ULT_LASER, true};
            return {BODY_LARGE, WEP_ENERGY, WEP_BLADE, MOVE_HASTE, DEF_GROWTH, ULT_BLESS, true};
        }
        if (slot == 0) return {BODY_MEDIUM, WEP_ENERGY, WEP_BLADE, MOVE_DASH, DEF_GROWTH, ULT_PHANTOM, true};
        return {BODY_LARGE, WEP_ENERGY, WEP_BLADE, MOVE_DASH, DEF_GROWTH, ULT_BLESS, true};
    }
    if (slot == 0) return {BODY_SMALL, WEP_BLADE, WEP_BLADE, MOVE_HASTE, DEF_SHIELD, ULT_PHANTOM, true};
    return {BODY_SMALL, WEP_BLADE, WEP_BLADE, MOVE_HASTE, DEF_SHIELD, ULT_PHANTOM, true};
}

// ---------------------------------------------------------------- main
int main() {
    std::ios::sync_with_stdio(false);
    P12LOG("main start");
    try {
    Bot b; P12LOG("bot constructed");
    std::string magic, mode; int proto = 0, rev = 0;
    const auto header = next_line();
    P12LOG("header read");
    if (header == "HEXARENA_TURRET 1") return turret::run(decide_turret);
    { std::istringstream iss(header); if (!(iss >> magic >> proto >> mode >> rev)) return 0; }
    b.mode = mode; b.crown = (mode == "crown"); b.payload = (mode == "payload");
    Config& cfg = b.geo.cfg;
    { std::istringstream iss(next_line()); iss >> cfg.steps >> cfg.hex_r >> cfg.hex_h >> cfg.spawn_r >> cfg.zone_x >> cfg.zone_y >> cfg.zone_r >> cfg.hp_item_x >> cfg.sp_item_x >> cfg.item_r; }
    i64 step_ms = 0, first_ms = 0; int coord_mode = 0, n_active = 6;
    { std::istringstream iss(next_line()); iss >> b.team_idx >> b.slot_in_team >> b.abs_slot >> b.n_teams >> n_active >> step_ms >> first_ms >> coord_mode; }
    std::string active_mask = next_line(); (void)active_mask;
    size_t n_walls = 0, n_waters = 0;
    { std::istringstream iss(next_line()); iss >> n_walls >> n_waters; }
    cfg.walls.resize(n_walls); cfg.waters.resize(n_waters);
    for (size_t i = 0; i < n_walls; ++i) { std::istringstream iss(next_line()); iss >> cfg.walls[i].x0 >> cfg.walls[i].y0 >> cfg.walls[i].x1 >> cfg.walls[i].y1; }
    for (size_t i = 0; i < n_waters; ++i) { std::istringstream iss(next_line()); iss >> cfg.waters[i].x0 >> cfg.waters[i].y0 >> cfg.waters[i].x1 >> cfg.waters[i].y1; }
    size_t n_map_ext = 0; { std::istringstream iss(next_line()); iss >> n_map_ext; }
    std::vector<std::string> ext(n_map_ext);
    for (size_t i = 0; i < n_map_ext; ++i) ext[i] = next_line();
    for (size_t i = 0; i < ext.size(); ++i) {
        std::istringstream es(ext[i]); std::string tag; es >> tag;
        auto vals = nums(ext[i]);
        if (tag == "TRACK") { size_t n = size_t(vals[0]); b.track.clear(); for (size_t k = 0; k < n; ++k) { auto v = nums(ext[++i]); b.track.push_back({v[0], v[1]}); } }
        else if (tag == "LEDGE") { size_t n = size_t(vals[0]); b.ledges.clear(); for (size_t k = 0; k < n; ++k) { auto v = nums(ext[++i]); b.ledges.push_back({v[0], v[1], v[2], v[3], v[4]}); } }
        else if (tag == "SITES") { for (int id = 0; id < 3; ++id) { auto v = nums(ext[++i]); if (id < 2) b.towers.push_back({v[1], v[2]}); else b.mortar = {v[1], v[2]}; } }
        else if (tag == "LAKE") { cfg.lake.cx = vals[0]; cfg.lake.cy = vals[1]; cfg.lake.inner = vals[2]; cfg.lake.outer = vals[3]; cfg.lake.bridge_half = vals[4]; cfg.lake.bridges(vals[5], vals[6], vals[7]); }
        else if (tag == "GATES") { size_t n = size_t(vals[0]); for (size_t k = 0; k < n; ++k) { auto v = nums(ext[++i]); cfg.crown_gates.push_back({v[0], v[1], v[2], v[3] != 0}); } }
        else if (tag == "GRASS") { size_t n = size_t(vals[0]); for (size_t k = 0; k < n; ++k) { auto v = nums(ext[++i]); cfg.lake.grass.push_back({v[0], v[1], v[2], v[3]}); } }
        else if (tag == "MORTAR") { b.mortar_pos = {vals[0], vals[1]}; }
        else if (tag == "BOOST_POS") { b.boost_pos = {vals[0], vals[1]}; cfg.crown_boost_enabled = true; cfg.crown_boost_x = vals[0]; cfg.crown_boost_y = vals[1]; cfg.crown_boost_first = vals[3]; cfg.crown_boost_respawn = vals[4]; }
    }
    P12LOG("ext parsed");
    if (b.crown) { b.mortar = b.mortar_pos; cfg.lake.mx = b.mortar_pos[0]; cfg.lake.my = b.mortar_pos[1]; }
    // history
    next_line(); for (int i = 0; i < 6; ++i) next_line();
    P12LOG("history read");
    b.self = b.crown ? b.abs_slot : 0;

    // initial loadout by role
    Loadout init_lo = choose_loadout(b.mode, b.team_idx, b.slot_in_team);
    P12LOG("loadout chosen");
    std::cout << init_lo.body << ' ' << init_lo.main_w << ' ' << init_lo.sub_w << ' ' << init_lo.move_s << ' ' << init_lo.def_s << ' ' << init_lo.ult_s
              << (b.payload && b.team_idx == 1 ? " TURRET_AI" : "") << std::endl;
    P12LOG("loadout printed");
    Loadout init_los[6]{};
    for (int i = 0; i < 6; ++i) { std::istringstream iss(next_line()); iss >> init_los[i].body >> init_los[i].main_w >> init_los[i].sub_w >> init_los[i].move_s >> init_los[i].def_s >> init_los[i].ult_s; }
    std::cout << 0 << std::endl;
    next_line();
    std::cout << init_lo.body << ' ' << init_lo.main_w << ' ' << init_lo.sub_w << ' ' << init_lo.move_s << ' ' << init_lo.def_s << ' ' << init_lo.ult_s << std::endl;
    for (int i = 0; i < 6; ++i) { std::istringstream iss(next_line()); iss >> b.los[i].body >> b.los[i].main_w >> b.los[i].sub_w >> b.los[i].move_s >> b.los[i].def_s >> b.los[i].ult_s; }

    b.build_geo();
    P12LOG("geo ok");

    std::string step_line;
    while (std::getline(std::cin, step_line)) {
        if (!step_line.empty() && step_line.back() == '\r') step_line.pop_back();
        if (step_line.empty()) continue;
        std::istringstream hdr(step_line);
        size_t n_projs = 0, n_ext = 0; int nt = 2;
        hdr >> b.t >> b.left >> nt;
        for (int i = 0; i < nt && i < 3; ++i) hdr >> b.scores[i];
        int zone_owner = -1, hp_on = 0, sp_on = 0; i64 zone_prog = 0, hp_tmr = 0, sp_tmr = 0;
        hdr >> zone_owner >> zone_prog >> hp_on >> hp_tmr >> sp_on >> sp_tmr >> n_projs >> n_ext;
        for (int i = 0; i < 6; ++i) {
            std::istringstream us(next_line());
            auto& u = b.u[i];
            us >> u.vis_slot >> u.team >> u.visible >> u.alive >> u.x >> u.y >> u.dir >> u.hp >> u.max_hp >> u.shield >> u.sp
               >> u.stun_t >> u.windup_t >> u.windup_kind >> u.recovery_t >> u.dash_t >> u.laser_t >> u.deflect_t >> u.invuln_t >> u.unstop_t >> u.stealth_t >> u.respawn_t >> u.bless_t
               >> u.cd_main >> u.cd_sub >> u.cd_gcd >> u.cd_skill >> u.cd_move >> u.cd_def >> u.bounty >> u.msg >> u.deflect_dir >> u.windup_arg0 >> u.windup_arg1
               >> u.slow_t >> u.spawn_haste_t >> u.overload_t >> u.empower_blade_t >> u.double_fire_cd
               >> u.ult_target_cd[0] >> u.ult_target_cd[1] >> u.ult_target_cd[2] >> u.ult_target_cd[3]
               >> u.haste_t >> u.phantom_t >> u.double_ready_t >> u.shield_t >> u.growth_t >> u.grievous_t;
        }
        b.projs.assign(n_projs, ProjObs{});
        for (size_t i = 0; i < n_projs; ++i) { std::istringstream ps(next_line()); auto& p = b.projs[i]; ps >> p.kind >> p.team >> p.x >> p.y >> p.vx >> p.vy >> p.radius >> p.target_slot; }
        for (size_t i = 0; i < n_ext; ++i) {
            std::string line = next_line();
            if (line.rfind("CART ", 0) == 0) { std::istringstream s(line.substr(5)); i64 x, y, body, rad, prog, best, fin; s >> x >> y >> body >> rad >> prog >> best >> fin >> b.cart_slow; b.cart_x = x; b.cart_y = y; b.cart_prog = prog; b.cart_best = best; }
            else if (line.rfind("SITE ", 0) == 0) { std::istringstream s(line.substr(5)); int id, kind; s >> id >> kind >> b.site_hp[id] >> b.site_ready[id] >> b.site_owner[id]; }
            else if (line.rfind("CROWN ", 0) == 0) { std::istringstream s(line.substr(6)); s >> b.crown_x >> b.crown_y >> b.crown_holder >> b.scores[0] >> b.scores[1] >> b.scores[2]; }
            else if (line.rfind("MORTAR ", 0) == 0) { std::istringstream s(line.substr(7)); s >> b.m_state >> b.m_hp >> b.m_cd >> b.m_owner >> b.m_x >> b.m_y; }
            else if (line.rfind("BOOST ", 0) == 0) { std::istringstream s(line.substr(6)); i64 timer; s >> b.boost_on >> timer >> b.boost_x >> b.boost_y; }
        }
        const Action a = b.decide();
        std::cout << a.kind << ' ' << a.arg0 << ' ' << a.arg1 << ' ' << a.arg2 << ' ' << a.msg << '\n' << std::flush;
    }
    return 0;
    } catch (const std::exception& e) { std::cerr << "EXC " << e.what() << std::endl; return 1; }
    catch (...) { std::cerr << "EXC unknown" << std::endl; return 1; }
}
