// HexArena S2 unified bot (payload + crown). Player p8.
#include "hexarena.hpp"
#include <bits/stdc++.h>
using namespace hexarena;
using std::string;
using std::vector;

static string next_line() {
    string ln;
    while (std::getline(std::cin, ln)) {
        if (!ln.empty() && ln.back() == '\r') ln.pop_back();
        if (!ln.empty()) return ln;
    }
    return {};
}
static bool sw(const string& s, const char* p) { return s.rfind(p, 0) == 0; }
static i64 d2(i64 ax, i64 ay, i64 bx, i64 by) { i64 dx = ax - bx, dy = ay - by; return dx * dx + dy * dy; }
static i64 dlen(i64 ax, i64 ay, i64 bx, i64 by) { return isqrt(d2(ax, ay, bx, by)); }
static int bodyRadius(int b) { return b == 0 ? 1500 : (b == 1 ? 1000 : 600); }
static Loadout mklo(int b, int mw, int swp, int mv, int df, int ul) {
    Loadout l; l.body = b; l.main_w = mw; l.sub_w = swp; l.move_s = mv; l.def_s = df; l.ult_s = ul; l.ok = true; return l;
}
static const i64 INF64 = (1LL << 62);

struct Act { int kind = 0; i64 a0 = 0, a1 = 0, a2 = 0; };
static Act A(int k, i64 a0 = 0, i64 a1 = 0, i64 a2 = 0) { Act a; a.kind = k; a.a0 = a0; a.a1 = a1; a.a2 = a2; return a; }

// ---------------------------------------------------------------- path finding
struct PathFinder {
    static constexpr int NX = 81, NY = 73;
    static constexpr i64 CELL = 2500, OX = -100000, OY = -90000;
    const Config* cfg = nullptr;
    vector<unsigned char> blk[3];

    void build(const Config& c) {
        cfg = &c;
        for (int b = 0; b < 3; ++b) {
            i64 rad = b == 0 ? 600 : (b == 1 ? 1000 : 1500);
            blk[b].assign(NX * NY, 0);
            for (int iy = 0; iy < NY; ++iy) for (int ix = 0; ix < NX; ++ix) {
                i64 x = OX + ix * CELL, y = OY + iy * CELL;
                bool bad = false;
                if (!NavGrid::inside_hex(c, x, y, rad)) bad = true;
                if (!bad) for (const auto& w : c.walls)
                    if (x >= w.x0 - rad - 300 && x <= w.x1 + rad + 300 && y >= w.y0 - rad - 300 && y <= w.y1 + rad + 300) { bad = true; break; }
                if (!bad) for (const auto& w : c.waters)
                    if (x >= w.x0 - rad - 300 && x <= w.x1 + rad + 300 && y >= w.y0 - rad - 300 && y <= w.y1 + rad + 300) { bad = true; break; }
                if (!bad && c.lake.on && c.lake.wet(x, y, rad + 300)) bad = true;
                if (!bad && c.payload.enabled && c.payload.v3) {
                    for (const auto& q : c.payload.towers)
                        if (d2(x, y, q[0], q[1]) < (1800 + rad + 300) * (1800 + rad + 300)) { bad = true; break; }
                    if (!bad) for (const auto& e : c.payload.ledges)
                        if (NavGrid::seg_pt_dist2(e[0], e[1], e[2], e[3], x, y) < (rad + 2200) * (rad + 2200)) { bad = true; break; }
                }
                blk[b][iy * NX + ix] = bad ? 1 : 0;
            }
        }
    }
    int cellOf(i64 x, i64 y, int& ix, int& iy) const {
        ix = (int)iclamp((x - OX) / CELL, 0LL, (i64)NX - 1);
        iy = (int)iclamp((y - OY) / CELL, 0LL, (i64)NY - 1);
        return iy * NX + ix;
    }
    bool find(int b, i64 sx, i64 sy, i64 tx, i64 ty, vector<std::pair<i64, i64>>& out) const {
        out.clear();
        int six, siy, tix, tiy;
        cellOf(sx, sy, six, siy);
        cellOf(tx, ty, tix, tiy);
        int tcell = tiy * NX + tix;
        if (blk[b][tcell]) {
            bool found = false;
            for (int rr = 1; rr <= 16 && !found; ++rr) {
                i64 bestd = INF64; int bx = -1, by = -1;
                for (int dy = -rr; dy <= rr; ++dy) for (int dx = -rr; dx <= rr; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != rr) continue;
                    int ix = tix + dx, iy = tiy + dy;
                    if (ix < 0 || ix >= NX || iy < 0 || iy >= NY) continue;
                    if (blk[b][iy * NX + ix]) continue;
                    i64 dd = d2(OX + ix * CELL, OY + iy * CELL, sx, sy);
                    if (dd < bestd) { bestd = dd; bx = ix; by = iy; }
                }
                if (bx >= 0) { tix = bx; tiy = by; tcell = tiy * NX + tix; found = true; }
            }
            if (!found) return false;
        }
        static int g[NX * NY]; static int par[NX * NY];
        for (int i = 0; i < NX * NY; ++i) { g[i] = 0x3fffffff; par[i] = -1; }
        using P = std::pair<int, int>;
        std::priority_queue<P, vector<P>, std::greater<P>> pq;
        int s = siy * NX + six;
        g[s] = 0; pq.push({0, s});
        static const int dx8[8] = {1, -1, 0, 0, 1, 1, -1, -1};
        static const int dy8[8] = {0, 0, 1, -1, 1, -1, 1, -1};
        while (!pq.empty()) {
            auto [cd, cur] = pq.top(); pq.pop();
            if (cd != g[cur]) continue;
            if (cur == tcell) break;
            int cx = cur % NX, cy = cur / NX;
            for (int k = 0; k < 8; ++k) {
                int nx = cx + dx8[k], ny = cy + dy8[k];
                if (nx < 0 || nx >= NX || ny < 0 || ny >= NY) continue;
                int ni = ny * NX + nx;
                if (blk[b][ni]) continue;
                if (k >= 4 && (blk[b][cy * NX + nx] || blk[b][ny * NX + cx])) continue;
                int nd = cd + (k < 4 ? 10 : 14);
                if (nd < g[ni]) { g[ni] = nd; par[ni] = cur; pq.push({nd, ni}); }
            }
        }
        if (g[tcell] >= 0x3fffffff) return false;
        vector<int> cells; int cur = tcell; int guard = 0;
        while (cur != s && cur >= 0 && guard++ < 12000) { cells.push_back(cur); cur = par[cur]; }
        if (cur != s) return false;
        std::reverse(cells.begin(), cells.end());
        for (int c : cells) { int cx = c % NX, cy = c / NX; out.push_back({OX + cx * CELL, OY + cy * CELL}); }
        return true;
    }
};

// ---------------------------------------------------------------- turret AI
static constexpr bool USE_TURRET_AI = true;
static i64 tPrevX[3] = {0, 0, 0}, tPrevY[3] = {0, 0, 0};
static bool tPrevOk[3] = {false, false, false};

int decide_turret(const turret::Observation& o) {
    i64 vx[3] = {0, 0, 0}, vy[3] = {0, 0, 0};
    for (int i = 0; i < 3; ++i) {
        const auto& u = o.units[i];
        bool ok = u.visible && !u.spawn && u.hp > 0;
        if (ok && tPrevOk[i]) {
            i64 dx = u.x - tPrevX[i], dy = u.y - tPrevY[i];
            if (dx * dx + dy * dy < 2200LL * 2200LL) { vx[i] = iclamp(dx, -1600LL, 1600LL); vy[i] = iclamp(dy, -1600LL, 1600LL); }
        }
        tPrevX[i] = u.x; tPrevY[i] = u.y; tPrevOk[i] = ok;
    }
    int best = -1; i64 bestScore = INF64;
    for (int i = 0; i < 3; ++i) {
        const auto& u = o.units[i];
        if (!u.visible || u.spawn || u.invulnerable || u.hp <= 0) continue;
        i64 dx = u.x - o.x, dy = u.y - o.y;
        i64 dd = dx * dx + dy * dy;
        if (dd > 65000LL * 65000LL) continue;
        i64 cd = dlen(u.x, u.y, o.cart_x, o.cart_y);
        bool push = cd <= 19000;
        i64 score = (push ? 0 : 100000000LL) + u.hp + isqrt(dd) / 3;
        if (score < bestScore) { bestScore = score; best = i; }
    }
    if (best < 0) return turret::HOLD;
    const auto& u = o.units[best];
    i64 sp = (o.burst == 3) ? 3000 : 2000;
    i64 dist = dlen(o.x, o.y, u.x, u.y);
    i64 flight = dist / sp + 2;
    i64 ax = u.x + vx[best] * flight;
    i64 ay = u.y + vy[best] * flight;
    return (int)norm_mdeg(atan2_mdeg(ay - o.y, ax - o.x));
}

// ---------------------------------------------------------------- bot
struct Notice { i64 tick = 0; int phase = 0; i64 x = 0, y = 0, radius = 0; int who = -1; };

struct RoundState {
    i64 t = 0, left = 0; int nteams = 2; i64 score[3] = {0, 0, 0};
    int zone_owner = -1; i64 zone_prog = 0; int hp_on = 0; i64 hp_tmr = 0; int sp_on = 0; i64 sp_tmr = 0;
    UnitObs u[6]; int nprojs = 0;
    vector<ProjObs> projs;
    bool hasCart = false; i64 cart_x = 0, cart_y = 0, cart_body = 3700, cart_rad = 15500, cart_prog = 0, cart_best = 0, cart_finish = -1, cart_slow = 0;
    struct Site { i64 hp = 25000, ready = 0; int owner = -1; } site[3];
    vector<Notice> notices;
    bool hasCrown = false; i64 cr_x = 0, cr_y = 0; int cr_holder = -1; i64 cr_hold[3] = {0, 0, 0};
    int mstate = 0; i64 mhp = 0, mcd = 0, mx = 0, my = 0, mr = 0; int mowner = -1;
    bool boostActive = false; i64 boostTimer = 0, boostX = 0, boostY = 0; bool hasBoost = false;
};

struct Bot {
    string mode;
    Config cfg;
    PathFinder pf;
    int teamIdx = 0, slotInTeam = 0, absSlot = 0, nteams = 2, nactive = 5, coordMode = 0;
    string activeMask;
    int selfRow = 0;
    Loadout los[6];
    int myBody = 1, myRadius = 1000;
    Loadout myLo;

    i64 vx[6] = {0, 0, 0, 0, 0, 0}, vy[6] = {0, 0, 0, 0, 0, 0};
    i64 svx[6] = {0, 0, 0, 0, 0, 0}, svy[6] = {0, 0, 0, 0, 0, 0};
    bool prevValid[6] = {false, false, false, false, false, false};
    bool prevAlive[6] = {false, false, false, false, false, false};
    i64 prevX[6] = {0, 0, 0, 0, 0, 0}, prevY[6] = {0, 0, 0, 0, 0, 0};

    vector<std::pair<i64, i64>> path;
    int pathAge = 0; i64 pathTX = 0, pathTY = 0; bool hasPath = false;
    int laserTarget = -1;
    i64 curCartX = 0, curCartY = 0; bool curHasCart = false;

    vector<i64> warnTick; vector<i64> warnX, warnY;
    i64 lastActionT = -1000;
    i64 dynMoveX = 0, dynMoveY = 0;
    i64 prevCartProg = 0;
    i64 itemHpX = 0, itemHpY = 0, itemSpX = 0, itemSpY = 0;
    bool lastAlive = true, respawnMortar = false;
    bool laserPayloadMode = false;
    i64 laserPX = 0, laserPY = 0;
    int curMsg = 0;
    i64 lastDelta = INF64;
    int lastKind = 0;
    i64 lastDir = 0;
    int stuckCount = 0;
    int evadeTicks = 0;
    i64 evadeDir = 0;
    i64 lastMoveTX = 0, lastMoveTY = 0;

    bool isCrown() const { return mode == "crown"; }
    bool allyRow(const RoundState& st, int r) const {
        if (isCrown()) return st.u[r].team == teamIdx;
        return st.u[r].team == 0;
    }
    bool enemyRow(const RoundState& st, int r) const {
        if (isCrown()) return st.u[r].team != teamIdx;
        return st.u[r].team != 0;
    }
    int radiusOfRow(int r) const {
        int b = (r >= 0 && r < 6) ? los[r].body : 1;
        if (b < 0 || b > 2) b = 1;
        return bodyRadius(b);
    }

    Loadout chooseLoadout() const {
        if (mode == "payload") {
            if (teamIdx == 0) {
                if (slotInTeam == 0) return mklo(0, WEP_BLADE, WEP_BLADE, MOVE_DASH, DEF_GROWTH, ULT_BLESS);
                if (slotInTeam == 1) return mklo(0, WEP_BLADE, WEP_ENERGY, MOVE_HASTE, DEF_SHIELD, ULT_PHANTOM);
                return mklo(2, WEP_STAFF, WEP_ENERGY, MOVE_DASH, DEF_SHIELD, ULT_BLESS);
            } else {
                if (slotInTeam == 0) return mklo(0, WEP_BLADE, WEP_BLADE, MOVE_DASH, DEF_GROWTH, ULT_BLESS);
                return mklo(1, WEP_STAFF, WEP_BLADE, MOVE_DASH, DEF_SHIELD, ULT_DEATH);
            }
        } else {
            if (slotInTeam == 0) return mklo(1, WEP_BLADE, WEP_BLADE, MOVE_HASTE, DEF_SHIELD, ULT_PHANTOM);
            return mklo(2, WEP_ENERGY, WEP_BLADE, MOVE_HASTE, DEF_GROWTH, ULT_PHANTOM);
        }
    }

    void parseExt(const vector<string>& ext) {
        if (mode == "payload") {
            cfg.payload.enabled = true; cfg.payload.v3 = true;
            cfg.payload.use_guns = true; cfg.payload.use_mortar = true;
            cfg.payload.body = 3700; cfg.payload.radius = 15500;
            cfg.payload.tower_range = 65000; cfg.payload.tower_cd = 22; cfg.payload.tower_windup = 8; cfg.payload.tower_damage = 700;
            for (size_t i = 0; i < ext.size(); ++i) {
                const string& L = ext[i];
                if (sw(L, "VARIANT")) {
                    int v = 0, m = 0, at = 0; std::istringstream ss(L.substr(7)); ss >> v >> m >> at;
                    cfg.payload.variant = v; cfg.payload.mirror = (m != 0);
                } else if (sw(L, "ITEM_POS")) {
                    std::istringstream ss(L.substr(8));
                    ss >> itemHpX >> itemHpY >> itemSpX >> itemSpY;
                } else if (sw(L, "TRACK")) {
                    int n = 0; std::istringstream ss(L.substr(5)); ss >> n;
                    cfg.payload.track.resize((size_t)n);
                    for (int k = 0; k < n && i + 1 < ext.size(); ++k) {
                        ++i; std::istringstream q(ext[i]); i64 x = 0, y = 0; q >> x >> y; cfg.payload.track[(size_t)k] = {x, y};
                    }
                } else if (sw(L, "LEDGE")) {
                    int n = 0; std::istringstream ss(L.substr(5)); ss >> n;
                    for (int k = 0; k < n && i + 1 < ext.size(); ++k) {
                        ++i; std::istringstream q(ext[i]); std::array<i64, 5> e{}; q >> e[0] >> e[1] >> e[2] >> e[3] >> e[4]; cfg.payload.ledges.push_back(e);
                    }
                } else if (sw(L, "SITES")) {
                    for (int k = 0; k < 3 && i + 1 < ext.size(); ++k) {
                        ++i; std::istringstream q(ext[i]); int id = 0, kind = 0; i64 x = 0, y = 0; q >> id >> x >> y >> kind;
                        if (id == 0 || id == 1) { if (cfg.payload.towers.size() <= (size_t)id) cfg.payload.towers.resize((size_t)id + 1); cfg.payload.towers[(size_t)id] = {x, y}; }
                        else cfg.payload.mortar = {x, y};
                    }
                } else if (sw(L, "MORTAR_SPEC")) {
                    i64 rad = 0, fl = 0, dl = 0; std::istringstream ss(L.substr(11)); ss >> rad >> fl >> dl; cfg.payload.mortar_reveal_delay = dl;
                }
            }
        } else {
            cfg.crown = true; cfg.lake.on = true; cfg.lake.mortar = true;
            for (size_t i = 0; i < ext.size(); ++i) {
                const string& L = ext[i];
                if (sw(L, "LAKE")) {
                    std::istringstream ss(L.substr(4));
                    i64 cx = 0, cy = 0, in = 0, out = 0, bh = 0, a0 = 0, a1 = 0, a2 = 0;
                    ss >> cx >> cy >> in >> out >> bh >> a0 >> a1 >> a2;
                    cfg.lake.cx = cx; cfg.lake.cy = cy; cfg.lake.inner = in; cfg.lake.outer = out; cfg.lake.bridge_half = bh;
                    cfg.lake.bridges(a0, a1, a2);
                } else if (sw(L, "GATES")) {
                    int n = 0; std::istringstream ss(L.substr(5)); ss >> n;
                    for (int k = 0; k < n && i + 1 < ext.size(); ++k) {
                        ++i; std::istringstream q(ext[i]); CrownGate g; int po = 0; q >> g.x >> g.y >> g.r >> po; g.projectile_out = (po != 0);
                        cfg.crown_gates.push_back(g);
                    }
                } else if (sw(L, "GRASS")) {
                    int n = 0; std::istringstream ss(L.substr(5)); ss >> n;
                    for (int k = 0; k < n && i + 1 < ext.size(); ++k) {
                        ++i; std::istringstream q(ext[i]); LakeGrass gr; q >> gr.x >> gr.y >> gr.rx >> gr.ry; cfg.lake.grass.push_back(gr);
                    }
                } else if (sw(L, "MORTAR")) {
                    std::istringstream ss(L.substr(6)); i64 x = 0, y = 0, r = 0, fl = 0, lead = 0; ss >> x >> y >> r >> fl >> lead;
                    cfg.lake.mx = x; cfg.lake.my = y; cfg.lake.mortar_lead = (int)lead;
                } else if (sw(L, "BOOST_POS")) {
                    std::istringstream ss(L.substr(9)); i64 x = 0, y = 0, r = 0, f = 0, rs = 0; ss >> x >> y >> r >> f >> rs;
                    cfg.crown_boost_enabled = true; cfg.crown_boost_x = x; cfg.crown_boost_y = y; cfg.crown_boost_first = f; cfg.crown_boost_respawn = rs;
                }
            }
        }
    }

    bool ledgeBlocks(i64 x0, i64 y0, i64 x1, i64 y1, i64 radius) const {
        if (x0 == x1 && y0 == y1) return false;
        auto ori = [](i64 ax, i64 ay, i64 bx, i64 by, i64 cx, i64 cy) { return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax); };
        for (const auto& e : cfg.payload.ledges) {
            i64 lx = e[0], ly = e[1], rx = e[2], ry = e[3], side = e[4];
            i64 da = ori(lx, ly, rx, ry, x0, y0) * side, db = ori(lx, ly, rx, ry, x1, y1) * side;
            i64 r2 = imax(1LL, radius) * imax(1LL, radius);
            i64 d0 = NavGrid::seg_pt_dist2(lx, ly, rx, ry, x0, y0), d1 = NavGrid::seg_pt_dist2(lx, ly, rx, ry, x1, y1);
            if (d0 < r2 && d1 >= d0 && ((da == 0) || (db == 0) || ((da > 0) == (db > 0)))) continue;
            if (da == db && d0 == d1) continue;
            if (((da > 0 && db <= 0) || (da < 0 && db >= 0)) &&
                ((ori(x0, y0, x1, y1, lx, ly) <= 0 && ori(x0, y0, x1, y1, rx, ry) >= 0) ||
                 (ori(x0, y0, x1, y1, lx, ly) >= 0 && ori(x0, y0, x1, y1, rx, ry) <= 0))) return true;
            if (std::min({d0, d1, NavGrid::seg_pt_dist2(x0, y0, x1, y1, lx, ly), NavGrid::seg_pt_dist2(x0, y0, x1, y1, rx, ry)}) < r2) return true;
        }
        return false;
    }
    bool walkClear(i64 x0, i64 y0, i64 x1, i64 y1) const {
        if (NavGrid::segment_hits_obstacle(cfg, x0, y0, x1, y1, myRadius, true)) return false;
        if (cfg.payload.enabled && cfg.payload.v3 && ledgeBlocks(x0, y0, x1, y1, myRadius)) return false;
        return true;
    }
    // All ledge crossings along the segment. allAllowed: every crossing is in the dash-legal direction.
    bool ledgeCrossings(i64 x0, i64 y0, i64 x1, i64 y1, bool& any, bool& allAllowed) const {
        any = false; allAllowed = true;
        if (!(cfg.payload.enabled && cfg.payload.v3)) return false;
        if (x0 == x1 && y0 == y1) return false;
        auto ori = [](i64 ax, i64 ay, i64 bx, i64 by, i64 cx, i64 cy) { return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax); };
        for (const auto& e : cfg.payload.ledges) {
            i64 lx = e[0], ly = e[1], rx = e[2], ry = e[3], side = e[4];
            i64 da = ori(lx, ly, rx, ry, x0, y0) * side, db = ori(lx, ly, rx, ry, x1, y1) * side;
            if (!((da < 0 && db > 0) || (da > 0 && db < 0))) continue;
            i64 o1 = ori(x0, y0, x1, y1, lx, ly), o2 = ori(x0, y0, x1, y1, rx, ry);
            if (!((o1 <= 0 && o2 >= 0) || (o1 >= 0 && o2 <= 0))) continue;
            any = true;
            if (db < da) allAllowed = false;
        }
        return any;
    }
    bool losClear(i64 x0, i64 y0, i64 x1, i64 y1, i64 rad) const {
        if (NavGrid::segment_hits_wall(cfg, x0, y0, x1, y1, rad)) return false;
        if (NavGrid::segment_hits_proj_barrier(cfg, x0, y0, x1, y1, rad)) return false;
        if (cfg.payload.enabled && cfg.payload.v3) {
            for (const auto& q : cfg.payload.towers)
                if (NavGrid::seg_pt_dist2(x0, y0, x1, y1, q[0], q[1]) < (1800 + rad - 100) * (1800 + rad - 100)) return false;
            if (curHasCart && NavGrid::seg_pt_dist2(x0, y0, x1, y1, curCartX, curCartY) < (cfg.payload.body + rad - 100) * (cfg.payload.body + rad - 100)) return false;
        }
        return true;
    }
    static std::pair<i64, i64> trackPoint(const Config& c, i64 progress) {
        const auto& line = c.payload.track;
        if (line.empty()) return {0, 0};
        i64 total = 0;
        for (size_t i = 1; i < line.size(); ++i) total += dlen(line[i - 1][0], line[i - 1][1], line[i][0], line[i][1]);
        if (total <= 0) return {line[0][0], line[0][1]};
        i64 q = iclamp(progress, 0LL, 1600LL) * 40;
        i64 at = tdiv(total * q, 64000);
        i64 acc = 0;
        for (size_t i = 1; i < line.size(); ++i) {
            i64 seg = dlen(line[i - 1][0], line[i - 1][1], line[i][0], line[i][1]);
            if (acc + seg >= at && seg > 0) {
                i64 k = at - acc;
                return {line[i - 1][0] + tdiv((line[i][0] - line[i - 1][0]) * k, seg),
                        line[i - 1][1] + tdiv((line[i][1] - line[i - 1][1]) * k, seg)};
            }
            acc += seg;
        }
        return {line.back()[0], line.back()[1]};
    }
    void cartTangent(const RoundState& st, i64& ux, i64& uy) const {
        auto p0 = trackPoint(cfg, st.cart_prog);
        auto p1 = trackPoint(cfg, imax(0LL, st.cart_prog - 2));
        i64 dx = p0.first - p1.first, dy = p0.second - p1.second;
        if (dx == 0 && dy == 0) { dx = 1; }
        i64 L = isqrt(dx * dx + dy * dy);
        ux = tdiv(dx * 10000, L); uy = tdiv(dy * 10000, L);
    }

    Act moveTo(const RoundState& st, i64 tx, i64 ty, i64 speed = 1000) {
        const UnitObs& me = st.u[selfRow];
        i64 dx = tx - me.x, dy = ty - me.y;
        i64 dist = isqrt(dx * dx + dy * dy);
        i64 dir = dist > 0 ? atan2_mdeg(dy, dx) : 0;
        bool directMode = true;
        if (dist > 30000) {
            if (cfg.payload.enabled && cfg.payload.v3) {
                bool any = false, allAllowed = true;
                bool crosses = ledgeCrossings(me.x, me.y, tx, ty, any, allAllowed);
                bool otherObs = NavGrid::segment_hits_obstacle(cfg, me.x, me.y, tx, ty, myRadius, true);
                directMode = crosses && allAllowed && !otherObs;
            } else {
                directMode = false;
            }
            if (!directMode) {
                --pathAge;
                bool need = !hasPath || pathAge <= 0 || d2(tx, ty, pathTX, pathTY) > 7000LL * 7000LL;
                if (need) { pf.find(myBody, me.x, me.y, tx, ty, path); hasPath = true; pathAge = 16; pathTX = tx; pathTY = ty; }
                if (!path.empty()) {
                    int bi = 0;
                    for (int j = (int)path.size() - 1; j >= 0; --j) {
                        if (walkClear(me.x, me.y, path[(size_t)j].first, path[(size_t)j].second)) { bi = j; break; }
                    }
                    dir = atan2_mdeg(path[(size_t)bi].second - me.y, path[(size_t)bi].first - me.x);
                }
            }
        }
        // dash across a one-way ledge when it is right in front of us
        if (myLo.move_s == MOVE_DASH && me.cd_move <= 3 && cfg.payload.enabled && cfg.payload.v3) {
            i64 px = me.x + tdiv(cos_mdeg(dir) * 6400, TRIG_SCALE);
            i64 py = me.y + tdiv(sin_mdeg(dir) * 6400, TRIG_SCALE);
            bool any = false, allAllowed = true;
            if (ledgeCrossings(me.x, me.y, px, py, any, allAllowed) && any && allAllowed) {
                return A(5, norm_mdeg(dir), 0, 0);
            }
        }
        // local clearance probe
        auto probe = [&](i64 d) {
            return std::make_pair(me.x + tdiv(cos_mdeg(d) * 5000, TRIG_SCALE), me.y + tdiv(sin_mdeg(d) * 5000, TRIG_SCALE));
        };
        auto p = probe(dir);
        if (!walkClear(me.x, me.y, p.first, p.second)) {
            static const int offs[13] = {20, -20, 40, -40, 60, -60, 90, -90, 120, -120, 150, -150, 180};
            for (int o : offs) {
                i64 nd = norm_mdeg(dir + (i64)o * 1000);
                auto q = probe(nd);
                if (walkClear(me.x, me.y, q.first, q.second)) { dir = nd; break; }
            }
        }
        return A(1, norm_mdeg(dir), speed, 0);
    }
    Act fleeFrom(const RoundState& st, i64 fx, i64 fy) {
        const UnitObs& me = st.u[selfRow];
        i64 dir = atan2_mdeg(me.y - fy, me.x - fx);
        auto probe = [&](i64 d) {
            return std::make_pair(me.x + tdiv(cos_mdeg(d) * 6000, TRIG_SCALE), me.y + tdiv(sin_mdeg(d) * 6000, TRIG_SCALE));
        };
        auto p = probe(dir);
        if (!walkClear(me.x, me.y, p.first, p.second)) {
            static const int offs[13] = {25, -25, 50, -50, 75, -75, 100, -100, 130, -130, 160, -160, 180};
            for (int o : offs) {
                i64 nd = norm_mdeg(dir + (i64)o * 1000);
                auto q = probe(nd);
                if (walkClear(me.x, me.y, q.first, q.second)) { dir = nd; break; }
            }
        }
        return A(1, norm_mdeg(dir), 1000, 0);
    }

    void updateVel(RoundState& st) {
        for (int i = 0; i < 6; ++i) {
            const auto& u = st.u[i];
            bool nowOk = u.visible && u.alive;
            if (nowOk && prevValid[i] && prevAlive[i]) {
                i64 dx = u.x - prevX[i], dy = u.y - prevY[i];
                if (i == selfRow) lastDelta = isqrt(dx * dx + dy * dy);
                if (dx * dx + dy * dy > 2500LL * 2500LL) { vx[i] = 0; vy[i] = 0; }
                else { vx[i] = iclamp(dx, -1800LL, 1800LL); vy[i] = iclamp(dy, -1800LL, 1800LL); }
            } else {
                vx[i] = 0; vy[i] = 0;
                if (i == selfRow) lastDelta = INF64;
            }
            prevX[i] = u.x; prevY[i] = u.y; prevAlive[i] = u.alive; prevValid[i] = nowOk;
            if (nowOk) { svx[i] = (svx[i] * 2 + vx[i]) / 3; svy[i] = (svy[i] * 2 + vy[i]) / 3; }
            else { svx[i] = 0; svy[i] = 0; }
        }
    }
    void updateStuck(const RoundState& st) {
        if (evadeTicks > 0) --evadeTicks;
        if (!isCrown()) { stuckCount = 0; return; }
        const UnitObs& me = st.u[selfRow];
        bool farTarget = dlen(me.x, me.y, lastMoveTX, lastMoveTY) > 8000;
        if ((lastKind == 1 || lastKind == 5) && lastDelta < 100 && farTarget) ++stuckCount; else stuckCount = 0;
        if (stuckCount >= 6) {
            stuckCount = 0;
            evadeTicks = 10;
            i64 s1 = (slotInTeam == 0) ? 90000 : -90000;
            i64 cands[4] = {lastDir + s1, lastDir - s1, lastDir + 45000, lastDir - 45000};
            evadeDir = norm_mdeg(lastDir + s1);
            for (i64 c : cands) {
                i64 nd = norm_mdeg(c);
                i64 px = me.x + tdiv(cos_mdeg(nd) * 6000, TRIG_SCALE), py = me.y + tdiv(sin_mdeg(nd) * 6000, TRIG_SCALE);
                if (walkClear(me.x, me.y, px, py)) { evadeDir = nd; break; }
            }
        }
    }
    std::pair<i64, i64> predPos(const RoundState& st, int row, i64 ticks) const {
        return {st.u[row].x + vx[row] * ticks, st.u[row].y + vy[row] * ticks};
    }
    i64 aimDir(const RoundState& st, int row, i64 fx, i64 fy, i64 speed, i64 extra) const {
        i64 ex = st.u[row].x, ey = st.u[row].y;
        i64 d = dlen(fx, fy, ex, ey);
        i64 lead = (speed > 0 ? d / speed : 0) + extra;
        return atan2_mdeg(ey + vy[row] * lead - fy, ex + vx[row] * lead - fx);
    }
    i64 aimPoint(const RoundState& st, i64 px, i64 py, i64 fx, i64 fy) const {
        return atan2_mdeg(py - fy, px - fx);
    }

    // mortar avoidance: returns true and dir if we should move away now
    bool mortarDanger(const RoundState& st, i64& dir) {
        const UnitObs& me = st.u[selfRow];
        i64 bestIdx = -1, bestScore = -1;
        for (size_t i = 0; i < warnTick.size(); ++i) {
            i64 rem = warnTick[i] + 60 - st.t;
            if (rem <= 0) continue;
            i64 dd = dlen(me.x, me.y, warnX[i], warnY[i]);
            i64 raw = 0;
            if (dd < 25000) raw = 20000 - (16000 * dd + 12500) / 25000;
            bool aimedAtCart = false;
            if (cfg.payload.v3) {
                i64 verr = iclamp(st.cart_prog - prevCartProg, -2LL, 2LL);
                i64 p2 = iclamp(st.cart_prog + verr * rem, 0LL, 1600LL);
                auto cp = trackPoint(cfg, p2);
                aimedAtCart = dlen(cp.first, cp.second, warnX[i], warnY[i]) < 28000;
            }
            i64 hp = me.hp + me.shield;
            if (hp <= 0) continue;
            bool danger = raw * 100 >= hp * 40 || dd < 12000 || (aimedAtCart && dd < 42000);
            if (danger && raw > bestScore) { bestScore = raw; bestIdx = (i64)i; }
        }
        if (bestIdx < 0) return false;
        dir = atan2_mdeg(me.y - warnY[(size_t)bestIdx], me.x - warnX[(size_t)bestIdx]);
        return true;
    }

    void clearOldWarns(i64 t) {
        vector<i64> nt, nx, ny;
        for (size_t i = 0; i < warnTick.size(); ++i) {
            if (t < warnTick[i] + 60) { nt.push_back(warnTick[i]); nx.push_back(warnX[i]); ny.push_back(warnY[i]); }
        }
        warnTick.swap(nt); warnX.swap(nx); warnY.swap(ny);
    }

    bool enemyProj(const ProjObs& p) const {
        if (isCrown()) return p.team != teamIdx;
        return p.team != 0;
    }
    bool targetDeflects(const RoundState& st, int row) const {
        const UnitObs& u = st.u[row];
        if (u.deflect_t <= 0) return false;
        const UnitObs& me = st.u[selfRow];
        i64 toMe = atan2_mdeg(me.y - u.y, me.x - u.x);
        return iabs(angle_diff_mdeg(u.deflect_dir, toMe)) <= 78000;
    }
    bool combatDodge(const RoundState& st, i64 objX, i64 objY, i64& outDir) {
        const UnitObs& me = st.u[selfRow];
        i64 bestScore = -INF64; i64 bestDir = 0; bool have = false;
        auto tryDir = [&](i64 dir, i64 urgency) {
            i64 px = me.x + tdiv(cos_mdeg(dir) * 7000, TRIG_SCALE);
            i64 py = me.y + tdiv(sin_mdeg(dir) * 7000, TRIG_SCALE);
            if (!walkClear(me.x, me.y, px, py)) return;
            i64 score = urgency - dlen(px, py, objX, objY) / 20;
            if (score > bestScore) { bestScore = score; bestDir = dir; have = true; }
        };
        for (int r = 0; r < 6; ++r) {
            if (r == selfRow || !enemyRow(st, r)) continue;
            const auto& u = st.u[r];
            if (!u.alive || !u.visible || u.max_hp <= 0) continue;
            if (u.windup_kind == 5 && u.windup_t > 0 && u.windup_t <= 12) {
                i64 lx = u.windup_arg0, ly = u.windup_arg1;
                i64 dd = dlen(me.x, me.y, lx, ly);
                if (dd < 3200 + myRadius + 900) {
                    tryDir(norm_mdeg(atan2_mdeg(me.y - ly, me.x - lx)), 980000);
                    tryDir(norm_mdeg(atan2_mdeg(me.y - ly, me.x - lx) + 60000), 900000);
                    tryDir(norm_mdeg(atan2_mdeg(me.y - ly, me.x - lx) - 60000), 900000);
                }
            }
            if ((u.windup_kind == 1 || u.windup_kind == 2) && u.windup_t <= 7) {
                i64 reach = 6000 + radiusOfRow(r) + myRadius + 1500;
                i64 dd = dlen(me.x, me.y, u.x, u.y);
                if (dd <= reach) {
                    i64 toMe = atan2_mdeg(me.y - u.y, me.x - u.x);
                    if (iabs(angle_diff_mdeg(u.windup_arg0, toMe)) <= 85000 || dd <= radiusOfRow(r) + myRadius + 500) {
                        i64 base = u.windup_arg0;
                        tryDir(norm_mdeg(base + 90000), 1000000);
                        tryDir(norm_mdeg(base - 90000), 1000000);
                        tryDir(atan2_mdeg(me.y - u.y, me.x - u.x), 500000);
                    }
                }
            }
            if (u.windup_kind == 6 || u.laser_t > 0) {
                i64 dir = (u.windup_kind == 6 && u.windup_t > 0) ? u.windup_arg0 : u.dir;
                i64 dx = me.x - u.x, dy = me.y - u.y;
                i64 proj = tdiv(dx * cos_mdeg(dir), 10000) + tdiv(dy * sin_mdeg(dir), 10000);
                i64 perp = iabs(tdiv(-dx * sin_mdeg(dir), 10000) + tdiv(dy * cos_mdeg(dir), 10000));
                if (proj > 0 && proj < 140000 && perp < 11000) {
                    tryDir(norm_mdeg(dir + 90000), 900000);
                    tryDir(norm_mdeg(dir - 90000), 900000);
                }
            }
        }
        for (const auto& p : st.projs) {
            if (!enemyProj(p)) continue;
            if (p.kind == 3) continue;
            if (p.kind == 0 && me.hp * 100 >= me.max_hp * 45) continue;
            i64 v2 = p.vx * p.vx + p.vy * p.vy;
            if (v2 <= 0) continue;
            i64 rx = me.x - p.x, ry = me.y - p.y;
            i64 dot = rx * p.vx + ry * p.vy;
            if (dot < -v2 * 2) continue;
            i64 tc = tdiv(dot, v2);
            if (tc > 12) continue;
            i64 tcl = imax(0LL, tc);
            i64 cx = p.x + p.vx * tcl, cy = p.y + p.vy * tcl;
            i64 miss = dlen(cx, cy, me.x, me.y);
            i64 need = p.radius + myRadius + 1500;
            if (miss < need) {
                i64 vdir = atan2_mdeg(p.vy, p.vx);
                i64 dirL = norm_mdeg(vdir + 90000);
                i64 dirR = norm_mdeg(vdir - 90000);
                i64 crossv = p.vx * ry - p.vy * rx;
                if (crossv >= 0) { tryDir(dirL, 800000); tryDir(dirR, 600000); }
                else { tryDir(dirR, 800000); tryDir(dirL, 600000); }
            }
        }
        if (have) { outDir = bestDir; return true; }
        return false;
    }

    bool trySniperAct(const RoundState& st, Act& out) {
        const UnitObs& me = st.u[selfRow];
        bool mainS = (myLo.main_w == WEP_SNIPER), subS = (myLo.sub_w == WEP_SNIPER);
        if (mainS && !(me.cd_main <= 3 && me.cd_gcd <= 3)) mainS = false;
        if (subS && !(me.cd_sub <= 3 && me.cd_gcd <= 3)) subS = false;
        if (!mainS && !subS) return false;
        int tgt = chooseEnemy(st);
        if (tgt < 0) return false;
        const auto& u = st.u[tgt];
        i64 dd = dlen(me.x, me.y, u.x, u.y);
        if (dd < 24000 || dd > 70000) return false;
        if (u.deflect_t > 0) return false;
        auto pr = predPos(st, tgt, 3 + dd / 5000);
        if (!losClear(me.x, me.y, pr.first, pr.second, 350)) return false;
        i64 dir = aimDir(st, tgt, me.x, me.y, 5000, 3);
        out = A(mainS ? 2 : 3, norm_mdeg(dir), 0, 0);
        return true;
    }
    Act sniperWindup(const RoundState& st, int wk, i64 tx, i64 ty) {
        const UnitObs& me = st.u[selfRow];
        int tgt = chooseEnemy(st);
        if (tgt >= 0 && me.hp * 100 >= me.max_hp * 25) {
            const auto& u = st.u[tgt];
            i64 dd = dlen(me.x, me.y, u.x, u.y);
            auto pr = predPos(st, tgt, 3 + dd / 5000);
            if (dd <= 76000 && losClear(me.x, me.y, pr.first, pr.second, 350)) {
                i64 dir = aimDir(st, tgt, me.x, me.y, 5000, 3);
                return A(wk == 3 ? 2 : 3, norm_mdeg(dir), 0, 0);
            }
        }
        return moveTo(st, tx, ty);
    }
    bool bladeReadyFor(const RoundState& st, int weaponIsMain) {
        const UnitObs& me = st.u[selfRow];
        if (weaponIsMain) return me.cd_main <= 3 && me.cd_gcd <= 3;
        return me.cd_sub <= 3 && me.cd_gcd <= 3;
    }
    bool enemyInBladeReach(const RoundState& st, int row, i64 extra) const {
        const UnitObs& me = st.u[selfRow];
        i64 reach = 6000 + myRadius + radiusOfRow(row) - 100 - extra;
        return d2(me.x, me.y, st.u[row].x, st.u[row].y) <= reach * reach;
    }
    // focus-fire target: independent of own position so both teammates pick the same enemy
    int chooseEnemy(const RoundState& st) const {
        int best = -1; i64 bs = INF64;
        for (int r = 0; r < 6; ++r) {
            if (r == selfRow) continue;
            const auto& u = st.u[r];
            if (!enemyRow(st, r)) continue;
            if (!u.alive || !u.visible || u.max_hp <= 0) continue;
            i64 score = u.hp * 10;
            if (isCrown()) {
                score += dlen(u.x, u.y, st.cr_x, st.cr_y) / 2;
                if (st.cr_holder == r) score -= 500000;
            } else {
                i64 dc = dlen(u.x, u.y, st.cart_x, st.cart_y);
                score += dc;
                if (dc <= 19000) score -= 200000;
            }
            if (u.stun_t > 0) score -= 5000;
            if (score < bs) { bs = score; best = r; }
        }
        return best;
    }
    int chooseHealTarget(const RoundState& st, bool& need) const {
        const UnitObs& me = st.u[selfRow];
        int best = -1; i64 bs = INF64; need = false;
        for (int r = 0; r < 6; ++r) {
            if (!allyRow(st, r)) continue;
            const auto& u = st.u[r];
            if (!u.alive || u.max_hp <= 0) continue;
            if (r != selfRow && dlen(me.x, me.y, u.x, u.y) > 39000) continue;
            i64 hp = u.hp + u.shield;
            if (hp * 100 >= u.max_hp * 80) continue;
            i64 score = hp * 100 / u.max_hp;
            if (r == selfRow) score -= 5;
            if (score < bs) { bs = score; best = r; }
        }
        if (best >= 0) need = true;
        return best;
    }

    int chooseUltEnemy(const RoundState& st, int kind) const {
        // kind: 1 death (range 800), 2 phantom (range 600)
        const UnitObs& me = st.u[selfRow];
        i64 range = (kind == 1) ? 79000 : 58000;
        int best = -1; i64 bs = INF64;
        for (int r = 0; r < 6; ++r) {
            if (r == selfRow) continue;
            const auto& u = st.u[r];
            if (!enemyRow(st, r)) continue;
            if (!u.alive || !u.visible || u.max_hp <= 0) continue;
            if (d2(me.x, me.y, u.x, u.y) > range * range) continue;
            if (u.ult_target_cd[kind] > 0) continue;
            if (!isCrown() && teamIdx == 1 && r < 3) continue; // payload defender target quirk
            i64 score = dlen(me.x, me.y, u.x, u.y) + u.hp * 2;
            if (isCrown() && st.cr_holder == r) score -= 80000;
            if (score < bs) { bs = score; best = r; }
        }
        return best;
    }

    // ---------------- payload
    bool deployStep(RoundState& st, Act& out) {
        if (teamIdx != 1) return false;
        int sid = (slotInTeam == 0) ? 1 : 0; // each defender activates one sentry
        if (sid > 1) return false;
        if (st.site[sid].owner >= 0 && st.site[sid].hp > 0) return false;
        if (st.site[sid].hp <= 0) return false;
        if ((int)cfg.payload.towers.size() <= sid) return false;
        const UnitObs& me = st.u[selfRow];
        i64 px = cfg.payload.towers[(size_t)sid][0], py = cfg.payload.towers[(size_t)sid][1];
        if (dlen(me.x, me.y, px, py) <= 5200) { out = A(9, sid, 0, 0); return true; }
        out = moveTo(st, px, py);
        return true;
    }
    void payloadMoveTarget(const RoundState& st, bool isDef, i64& tx, i64& ty) {
        i64 ux, uy; cartTangent(st, ux, uy);
        i64 along = 9000, perp = 0;
        if (!isDef) {
            if (slotInTeam == 0) { along = 11000; perp = -4500; }
            else if (slotInTeam == 1) { along = 9000; perp = 4500; }
            else { along = 7000; perp = 0; }
        } else {
            if (slotInTeam == 0) { along = 11000; perp = -4500; }
            else { along = 9000; perp = 4500; }
        }
        i64 sign = isDef ? 1 : -1;
        tx = st.cart_x + tdiv(sign * ux * along, 10000) + tdiv(-uy * perp, 10000);
        ty = st.cart_y + tdiv(sign * uy * along, 10000) + tdiv(ux * perp, 10000);
        if (!isDef && cfg.payload.v3) {
            const UnitObs& me = st.u[selfRow];
            if (st.sp_on && dlen(itemSpX, itemSpY, st.cart_x, st.cart_y) < 17000 && dlen(me.x, me.y, itemSpX, itemSpY) < 14000) {
                tx = itemSpX; ty = itemSpY;
            } else if (st.hp_on && (me.hp + me.shield) * 100 < me.max_hp * 88 &&
                       dlen(itemHpX, itemHpY, st.cart_x, st.cart_y) < 14000 && dlen(me.x, me.y, itemHpX, itemHpY) < 14000) {
                tx = itemHpX; ty = itemHpY;
            }
        }
    }
    i64 laserAim(const RoundState& st) {
        const UnitObs& me = st.u[selfRow];
        if (laserPayloadMode && !isCrown()) {
            i64 fl = (me.windup_t > 0) ? (me.windup_t + 3) : 4;
            i64 verr = iclamp(st.cart_prog - prevCartProg, -2LL, 2LL);
            i64 p2 = iclamp(st.cart_prog + verr * fl, 0LL, 1600LL);
            auto tp = trackPoint(cfg, p2);
            return atan2_mdeg(tp.second - me.y, tp.first - me.x);
        }
        if (laserTarget >= 0 && laserTarget < 6 && st.u[laserTarget].alive && st.u[laserTarget].visible) {
            return atan2_mdeg(st.u[laserTarget].y - me.y, st.u[laserTarget].x - me.x);
        }
        return me.dir;
    }
    bool tryCommonSkills(RoundState& st, Act& out, int tgt, bool aggressive) {
        const UnitObs& me = st.u[selfRow];
        // ultimate
        if (me.sp >= 10000) {
            if (myLo.ult_s == ULT_DEATH) {
                int r = chooseUltEnemy(st, 1);
                if (r >= 0) { out = A(7, r, 0, 0); return true; }
            } else if (myLo.ult_s == ULT_PHANTOM) {
                int r = chooseUltEnemy(st, 2);
                if (r >= 0) { out = A(7, r, 0, 0); return true; }
            } else if (myLo.ult_s == ULT_LASER) {
                int r = -1; i64 bs = INF64;
                if (!isCrown()) {
                    bool any = false;
                    for (int i = 0; i < 6; ++i) {
                        if (i == selfRow || !enemyRow(st, i)) continue;
                        const auto& u = st.u[i];
                        if (!u.alive || !u.visible || u.max_hp <= 0) continue;
                        if (dlen(u.x, u.y, st.cart_x, st.cart_y) < 21000) { any = true; break; }
                    }
                    if (any) {
                        laserPayloadMode = true; laserTarget = -1;
                        i64 verr = iclamp(st.cart_prog - prevCartProg, -2LL, 2LL);
                        i64 p2 = iclamp(st.cart_prog + verr * 23, 0LL, 1600LL);
                        auto tp = trackPoint(cfg, p2);
                        out = A(7, atan2_mdeg(tp.second - me.y, tp.first - me.x), 0, 0);
                        return true;
                    }
                }
                for (int i = 0; i < 6 && isCrown(); ++i) {
                    if (i == selfRow || !enemyRow(st, i)) continue;
                    const auto& u = st.u[i];
                    if (!u.alive || !u.visible || u.max_hp <= 0) continue;
                    i64 dd = dlen(me.x, me.y, u.x, u.y);
                    if (dd > 78000) continue;
                    i64 sc = dd + u.hp * 2;
                    if (st.cr_holder == i) sc -= 40000;
                    if (sc < bs) { bs = sc; r = i; }
                }
                if (r >= 0) { laserPayloadMode = false; laserTarget = r; out = A(7, atan2_mdeg(st.u[r].y - me.y, st.u[r].x - me.x), 0, 0); return true; }
            } else if (myLo.ult_s == ULT_BLESS) {
                // require some pressure
                bool fight = false;
                for (int i = 0; i < 6; ++i) {
                    if (i == selfRow || !enemyRow(st, i)) continue;
                    const auto& u = st.u[i];
                    if (u.alive && u.visible && dlen(me.x, me.y, u.x, u.y) < 52000) { fight = true; break; }
                }
                bool hurt = me.hp * 100 < me.max_hp * 80;
                for (int i = 0; i < 6; ++i) {
                    if (allyRow(st, i) && st.u[i].alive && st.u[i].max_hp > 0 && st.u[i].hp * 100 < st.u[i].max_hp * 65) hurt = true;
                }
                if (fight || hurt || aggressive) {
                    int best = -1; i64 bs = INF64;
                    for (int i = 0; i < 6; ++i) {
                        if (!allyRow(st, i)) continue;
                        const auto& u = st.u[i];
                        if (!u.alive || u.max_hp <= 0) continue;
                        if (u.ult_target_cd[3] > 0) continue;
                        if (i != selfRow && dlen(me.x, me.y, u.x, u.y) > 58000) continue;
                        i64 sc = u.hp * 100 / u.max_hp;
                        if (i == selfRow) sc -= 3;
                        if (sc < bs) { bs = sc; best = i; }
                    }
                    if (best >= 0) { out = A(7, best, 0, 0); return true; }
                }
            }
        }
        // staff heal (main or sub)
        bool needHeal = false;
        int ht = chooseHealTarget(st, needHeal);
        if (needHeal && ht >= 0) {
            if (myLo.main_w == WEP_STAFF && me.cd_main <= 3 && me.cd_gcd <= 3) { out = A(2, ht, 0, 0); return true; }
            if (myLo.sub_w == WEP_STAFF && me.cd_sub <= 3 && me.cd_gcd <= 3) { out = A(3, ht, 0, 0); return true; }
        }
        // staff trap: drop it where the fight is
        if (myLo.main_w == WEP_STAFF && me.cd_skill <= 3) {
            i64 px = 0, py = 0; bool ok = false;
            if (!isCrown()) {
                i64 verr = (st.cart_prog - prevCartProg);
                verr = iclamp(verr, -2LL, 2LL);
                i64 p2 = iclamp(st.cart_prog + verr * 12, 0LL, 1600LL);
                auto tp = trackPoint(cfg, p2);
                px = tp.first; py = tp.second;
                i64 dd = dlen(me.x, me.y, px, py);
                if (dd > 56000) { px = me.x + tdiv((px - me.x) * 56000, dd); py = me.y + tdiv((py - me.y) * 56000, dd); }
                for (int r = 0; r < 6; ++r) {
                    if (r == selfRow || !enemyRow(st, r)) continue;
                    const auto& u = st.u[r];
                    if (!u.alive || !u.visible || u.max_hp <= 0) continue;
                    if (dlen(u.x, u.y, px, py) < 42000 || dlen(u.x, u.y, st.cart_x, st.cart_y) < 19000) { ok = true; break; }
                }
            } else {
                int tgt = chooseEnemy(st);
                if (tgt >= 0) {
                    const auto& u = st.u[tgt];
                    if (dlen(me.x, me.y, u.x, u.y) < 52000) {
                        auto pr = predPos(st, tgt, 12);
                        px = pr.first; py = pr.second;
                        ok = (u.stun_t > 12) || (dlen(me.x, me.y, u.x, u.y) < 22000) || (st.cr_holder == tgt);
                    }
                }
            }
            if (ok) { out = A(4, px, py); return true; }
        }
        // shield
        if (myLo.def_s == DEF_SHIELD && me.cd_def <= 3) {
            int best = -1; i64 bs = INF64;
            for (int i = 0; i < 6; ++i) {
                if (!allyRow(st, i)) continue;
                const auto& u = st.u[i];
                if (!u.alive || u.max_hp <= 0 || u.shield > 0) continue;
                if (i != selfRow && dlen(me.x, me.y, u.x, u.y) > 15500) continue;
                if ((u.hp + u.shield) * 100 >= u.max_hp * 78) continue;
                i64 sc = u.hp * 100 / u.max_hp;
                if (i == selfRow) sc -= 5;
                if (sc < bs) { bs = sc; best = i; }
            }
            if (best >= 0) { out = A(6, best, 0, 0); return true; }
        }
        if (myLo.def_s == DEF_GROWTH && me.cd_def <= 3 && me.growth_t == 0 && me.hp * 100 < me.max_hp * 72) {
            out = A(6, 0, 0, 0); return true;
        }
        return false;
    }

    Act decidePayload(RoundState& st) {
        const UnitObs& me0 = st.u[0];
        if (me0.alive && !lastAlive) respawnMortar = false;
        lastAlive = me0.alive;
        if (!me0.alive) return A(0);
        if (me0.windup_t > 0 || me0.laser_t > 0) return decidePayloadInner(st);
        Act a = decidePayloadInner(st);
        if (a.kind >= 2 && a.kind <= 7) {
            if (st.t - lastActionT < 3) return moveTo(st, dynMoveX, dynMoveY);
            lastActionT = st.t;
        }
        return a;
    }
    Act decidePayloadInner(RoundState& st) {
        const UnitObs& me = st.u[0];
        if (!me.alive) return A(0);
        const bool isDef = (teamIdx == 1);
        i64 tx = 0, ty = 0;
        payloadMoveTarget(st, isDef, tx, ty);
        dynMoveX = tx; dynMoveY = ty;

        if (me.windup_t > 0) {
            if (me.windup_kind == 3 || me.windup_kind == 4) return sniperWindup(st, me.windup_kind, tx, ty);
            if (me.windup_kind == 1 || me.windup_kind == 2) {
                if (me.windup_t > 3) {
                    int near = -1; i64 bd = 17000LL * 17000LL;
                    for (int r = 0; r < 6; ++r) {
                        if (r == selfRow || !enemyRow(st, r)) continue;
                        const auto& u = st.u[r];
                        if (!u.alive || !u.visible || u.max_hp <= 0) continue;
                        i64 dd = d2(me.x, me.y, u.x, u.y);
                        if (dd < bd) { bd = dd; near = r; }
                    }
                    if (near >= 0) {
                        i64 dir = aimDir(st, near, me.x, me.y, 0, 4);
                        if (me.windup_kind == 1 && myLo.main_w == WEP_BLADE) return A(2, norm_mdeg(dir), 1000, 0);
                        if (me.windup_kind == 2 && myLo.sub_w == WEP_BLADE) return A(3, norm_mdeg(dir), 1000, 0);
                    }
                }
                return moveTo(st, tx, ty);
            }
            if (me.windup_kind == 6) return A(7, laserAim(st), 0, 0);
            return A(0);
        }
        if (me.laser_t > 0) return A(7, laserAim(st), 0, 0);
        if (me.stun_t > 0 || me.recovery_t > 0) return A(0);

        // defender: deploy own sentry
        if (isDef) { Act dep; if (deployStep(st, dep)) return dep; }
        if (isDef && respawnMortar && cfg.payload.use_mortar) {
            if (st.cart_prog > 1420 || st.site[2].hp <= 0 || st.site[2].ready > st.t + 130) {
                respawnMortar = false;
            } else {
                i64 mx = cfg.payload.mortar[0], my = cfg.payload.mortar[1];
                i64 dd = dlen(me.x, me.y, mx, my);
                if (dd <= 5200) {
                    if (st.site[2].ready <= st.t) {
                        i64 verr = iclamp(st.cart_prog - prevCartProg, 0LL, 2LL);
                        i64 p2 = iclamp(st.cart_prog + verr * 63, 0LL, 1600LL);
                        auto tp = trackPoint(cfg, p2);
                        respawnMortar = false;
                        return A(9, 2, tp.first, tp.second);
                    }
                } else {
                    return moveTo(st, mx, my);
                }
            }
        }

        i64 dodge = 0;
        if (mortarDanger(st, dodge)) return A(1, norm_mdeg(dodge), 1000, 0);
        {
            i64 cdodge = 0;
            if (combatDodge(st, tx, ty, cdodge)) return A(1, norm_mdeg(cdodge), 1000, 0);
        }

        int tgt = chooseEnemy(st);
        i64 distCart = dlen(me.x, me.y, st.cart_x, st.cart_y);
        bool inCircle = distCart <= 15200;
        i64 tgtDist = tgt >= 0 ? dlen(me.x, me.y, st.u[tgt].x, st.u[tgt].y) : INF64;

        // choose likely aim target: prefer focus target, else best shootable
        int aimTgt = -1;
        if (tgt >= 0) {
            aimTgt = tgt;
            i64 bestScore = INF64;
            for (int r = 0; r < 6; ++r) {
                if (r == selfRow || !enemyRow(st, r)) continue;
                const auto& u = st.u[r];
                if (!u.alive || !u.visible || u.max_hp <= 0) continue;
                i64 dd = dlen(me.x, me.y, u.x, u.y);
                if (dd > 62000) continue;
                auto pr = predPos(st, r, 4 + dd / 2000);
                if (!losClear(me.x, me.y, pr.first, pr.second, 400)) continue;
                if (targetDeflects(st, r)) continue;
                i64 sc = u.hp * 10 + dlen(u.x, u.y, st.cart_x, st.cart_y);
                if (r == tgt) sc -= 500000;
                if (dlen(u.x, u.y, st.cart_x, st.cart_y) <= 19000) sc -= 150000;
                if (sc < bestScore) { bestScore = sc; aimTgt = r; }
            }
        }
        int bladeTgt = -1;
        {
            if (tgt >= 0 && enemyInBladeReach(st, tgt, 300)) bladeTgt = tgt;
            else {
                i64 bs = INF64;
                for (int r = 0; r < 6; ++r) {
                    if (r == selfRow || !enemyRow(st, r)) continue;
                    const auto& u = st.u[r];
                    if (!u.alive || !u.visible || u.max_hp <= 0) continue;
                    if (!enemyInBladeReach(st, r, 300)) continue;
                    i64 sc = u.hp * 10 + (r == tgt ? -200000 : 0);
                    if (sc < bs) { bs = sc; bladeTgt = r; }
                }
            }
        }
        bool inBlade = bladeTgt >= 0;
        bool bladeMain = (myLo.main_w == WEP_BLADE);
        bool bladeSub = (myLo.sub_w == WEP_BLADE);
        bool energyMain = (myLo.main_w == WEP_ENERGY);
        bool energySub = (myLo.sub_w == WEP_ENERGY);

        // 1. blade skill (empower) when about to swing
        if (bladeMain && me.cd_skill <= 3 && inBlade && me.empower_blade_t == 0) return A(4, 0, 0, 0);
        // 2. blade attacks
        if (inBlade) {
            auto pr = predPos(st, bladeTgt, 4);
            i64 dir = atan2_mdeg(pr.second - me.y, pr.first - me.x);
            if (bladeMain && me.cd_main <= 3 && me.cd_gcd <= 3) return A(2, norm_mdeg(dir), 0, 0);
            if (bladeSub && me.cd_sub <= 3 && me.cd_gcd <= 3) return A(3, norm_mdeg(dir), 0, 0);
        }

        // 3. overload skill for energy main
        if (energyMain && me.cd_skill <= 3 && aimTgt >= 0 && tgtDist < 42000 && me.overload_t == 0) return A(4, 0, 0, 0);

        // 4. common skills (ult/heal/shield/growth)
        {
            Act o;
            if (tryCommonSkills(st, o, aimTgt, false)) return o;
        }
        {
            Act sn;
            if (trySniperAct(st, sn) && (inCircle || tgtDist < 30000)) return sn;
        }

        // 5. ranged attacks (energy) when reasonable
        bool shootOk = inCircle || (tgt >= 0 && tgtDist < 22000) || (isDef && distCart < 38000);
        if (aimTgt >= 0 && shootOk) {
            i64 dd = dlen(me.x, me.y, st.u[aimTgt].x, st.u[aimTgt].y);
            auto pr = predPos(st, aimTgt, 3 + dd / 2000);
            if (dd <= 47000 && losClear(me.x, me.y, pr.first, pr.second, 400)) {
                i64 dir = aimDir(st, aimTgt, me.x, me.y, 2000, 3);
                if (energyMain && me.cd_main <= 3 && me.cd_gcd <= 3) return A(2, norm_mdeg(dir), 0, 0);
                if (energySub && me.cd_sub <= 3 && me.cd_gcd <= 3) return A(3, norm_mdeg(dir), 0, 0);
            }
        }

        // 6. attack sentries (attackers only)
        if (!isDef) {
            int sid = -1; i64 bs = INF64;
            for (int id = 0; id < 2 && (int)cfg.payload.towers.size() > id; ++id) {
                if (st.site[id].hp <= 0) continue;
                i64 sx = cfg.payload.towers[(size_t)id][0], sy = cfg.payload.towers[(size_t)id][1];
                i64 dd = dlen(me.x, me.y, sx, sy);
                if (dd > 52000) continue;
                if (!losClear(me.x, me.y, sx, sy, 400)) continue;
                i64 sc = dd;
                if (sc < bs) { bs = sc; sid = id; }
            }
            if (sid >= 0) {
                i64 sx = cfg.payload.towers[(size_t)sid][0], sy = cfg.payload.towers[(size_t)sid][1];
                i64 dd = dlen(me.x, me.y, sx, sy);
                if (bladeMain && dd <= 6000 + myRadius + 1800 - 100 - 300 && me.cd_main <= 3 && me.cd_gcd <= 3)
                    return A(2, atan2_mdeg(sy - me.y, sx - me.x), 0, 0);
                if (bladeSub && dd <= 6000 + myRadius + 1800 - 100 - 300 && me.cd_sub <= 3 && me.cd_gcd <= 3)
                    return A(3, atan2_mdeg(sy - me.y, sx - me.x), 0, 0);
                if (dd <= 47000 && inCircle) {
                    i64 dir = atan2_mdeg(sy - me.y, sx - me.x);
                    if (energyMain && me.cd_main <= 3 && me.cd_gcd <= 3) return A(2, dir, 0, 0);
                    if (energySub && me.cd_sub <= 3 && me.cd_gcd <= 3) return A(3, dir, 0, 0);
                }
            }
        }

        // 7. movement skills
        i64 distTarget = dlen(me.x, me.y, tx, ty);
        if (myLo.move_s == MOVE_HASTE && me.cd_move <= 3) {
            if (distTarget > 11000 || (tgt >= 0 && tgtDist < 25000)) return A(5, 0, 0, 0);
        }
        if (myLo.move_s == MOVE_DASH && me.cd_move <= 3) {
            if (tgt >= 0 && tgtDist > 8500 && tgtDist < 23000 && (bladeMain || bladeSub)) {
                i64 dir = atan2_mdeg(st.u[tgt].y - me.y, st.u[tgt].x - me.x);
                auto p = std::make_pair(me.x + tdiv(cos_mdeg(dir) * 6000, TRIG_SCALE), me.y + tdiv(sin_mdeg(dir) * 6000, TRIG_SCALE));
                if (walkClear(me.x, me.y, p.first, p.second)) return A(5, norm_mdeg(dir), 0, 0);
            }
            bool lany = false, lall = true;
            ledgeCrossings(me.x, me.y, tx, ty, lany, lall);
            if (distTarget > 45000 && !(lany && lall)) {
                i64 dir = atan2_mdeg(ty - me.y, tx - me.x);
                auto p = std::make_pair(me.x + tdiv(cos_mdeg(dir) * 6500, TRIG_SCALE), me.y + tdiv(sin_mdeg(dir) * 6500, TRIG_SCALE));
                if (walkClear(me.x, me.y, p.first, p.second)) return A(5, norm_mdeg(dir), 0, 0);
            }
            if (tgt >= 0 && tgtDist < 18000 && me.hp * 100 < me.max_hp * 35) {
                i64 dir = atan2_mdeg(me.y - st.u[tgt].y, me.x - st.u[tgt].x);
                return A(5, norm_mdeg(dir), 0, 0);
            }
        }

        // 8. move toward objective
        return moveTo(st, tx, ty);
    }

    // ---------------- crown
    bool deathMarked(const RoundState& st, i64& missileDist) const {
        const UnitObs& me = st.u[selfRow];
        bool hit = false; missileDist = INF64;
        for (const auto& p : st.projs) {
            if (p.kind != 3) continue;
            if (p.target_slot != selfRow) continue;
            hit = true;
            missileDist = imin(missileDist, dlen(me.x, me.y, p.x, p.y));
        }
        return hit;
    }
    int nearestEnemy(const RoundState& st, i64 maxDist = INF64) const {
        const UnitObs& me = st.u[selfRow];
        int best = -1; i64 bd = INF64;
        for (int r = 0; r < 6; ++r) {
            if (r == selfRow || !enemyRow(st, r)) continue;
            const auto& u = st.u[r];
            if (!u.alive || !u.visible || u.max_hp <= 0) continue;
            i64 dd = dlen(me.x, me.y, u.x, u.y);
            if (dd > maxDist) continue;
            if (dd < bd) { bd = dd; best = r; }
        }
        return best;
    }
    void crownMoveTarget(const RoundState& st, i64& tx, i64& ty) {
        const UnitObs& me = st.u[selfRow];
        int holder = st.cr_holder;
        bool selfHold = (holder == selfRow);
        if (st.boostActive && st.hasBoost && nearestEnemy(st, 30000) < 0 && dlen(me.x, me.y, st.boostX, st.boostY) < 22000) {
            tx = st.boostX; ty = st.boostY; return;
        }
        bool allyHold = (holder >= 0 && holder != selfRow && allyRow(st, holder));
        if (selfHold) {
            int ne = nearestEnemy(st, 50000);
            bool kite = (myBody == BODY_SMALL) || (me.hp * 100 < me.max_hp * 45) || (me.hp * 100 < 200);
            if (ne >= 0) {
                i64 dd = dlen(me.x, me.y, st.u[ne].x, st.u[ne].y);
                if (kite && dd < 45000) {
                    i64 vx0 = me.x - st.u[ne].x, vy0 = me.y - st.u[ne].y;
                    i64 L = isqrt(vx0 * vx0 + vy0 * vy0);
                    if (L < 1) { vx0 = 1; L = 1; }
                    tx = me.x + tdiv(vx0 * 28000, L);
                    ty = me.y + tdiv(vy0 * 28000, L);
                    return;
                }
                if (dd < 42000) {
                    tx = st.u[ne].x; ty = st.u[ne].y; return;
                }
            }
            if (st.boostActive && st.hasBoost && dlen(me.x, me.y, st.boostX, st.boostY) < 35000) { tx = st.boostX; ty = st.boostY; return; }
            if (dlen(me.x, me.y, 0, 0) > 12000) { tx = 0; ty = 0; return; }
            tx = me.x; ty = me.y;
            return;
        }
        if (allyHold) {
            const UnitObs& al = st.u[holder];
            int ne = nearestEnemy(st, 45000);
            if (ne >= 0 && dlen(al.x, al.y, st.u[ne].x, st.u[ne].y) < 35000) {
                // stand between ally and enemy
                i64 mx = (al.x + st.u[ne].x) / 2, my = (al.y + st.u[ne].y) / 2;
                if (dlen(me.x, me.y, al.x, al.y) > 22000) { tx = al.x; ty = al.y; }
                else { tx = mx; ty = my; }
                return;
            }
            tx = al.x; ty = al.y;
            return;
        }
        // not holding: go to crown
        tx = st.cr_x; ty = st.cr_y;
        if (st.boostActive && st.hasBoost) {
            i64 dc = dlen(me.x, me.y, st.cr_x, st.cr_y);
            i64 db = dlen(me.x, me.y, st.boostX, st.boostY);
            if (dc < 15000 && db < 20000) { tx = st.boostX; ty = st.boostY; }
        }
    }

    Act decideCrown(RoundState& st) {
        const UnitObs& me0 = st.u[selfRow];
        if (!me0.alive) return A(0);
        if (me0.windup_t > 0 || me0.laser_t > 0) return decideCrownInner(st);
        Act a = decideCrownInner(st);
        if (a.kind >= 2 && a.kind <= 7) {
            if (st.t - lastActionT < 3) return moveTo(st, dynMoveX, dynMoveY);
            lastActionT = st.t;
        }
        return a;
    }
    Act decideCrownInner(RoundState& st) {
        const UnitObs& me = st.u[selfRow];
        if (!me.alive) return A(0);
        i64 tx = 0, ty = 0;
        crownMoveTarget(st, tx, ty);
        dynMoveX = tx; dynMoveY = ty;
        if (me.windup_t > 0) {
            if (me.windup_kind == 3 || me.windup_kind == 4) return sniperWindup(st, me.windup_kind, tx, ty);
            if (me.windup_kind == 1 || me.windup_kind == 2) {
                if (me.windup_t > 3) {
                    int near = -1; i64 bd = 17000LL * 17000LL;
                    for (int r = 0; r < 6; ++r) {
                        if (r == selfRow || !enemyRow(st, r)) continue;
                        const auto& u = st.u[r];
                        if (!u.alive || !u.visible || u.max_hp <= 0) continue;
                        i64 dd = d2(me.x, me.y, u.x, u.y);
                        if (dd < bd) { bd = dd; near = r; }
                    }
                    if (near >= 0) {
                        i64 dir = aimDir(st, near, me.x, me.y, 0, 4);
                        if (me.windup_kind == 1 && myLo.main_w == WEP_BLADE) return A(2, norm_mdeg(dir), 1000, 0);
                        if (me.windup_kind == 2 && myLo.sub_w == WEP_BLADE) return A(3, norm_mdeg(dir), 1000, 0);
                    }
                }
                return moveTo(st, tx, ty);
            }
            if (me.windup_kind == 6) return A(7, laserAim(st), 0, 0);
            return A(0);
        }
        if (me.laser_t > 0) return A(7, laserAim(st), 0, 0);
        if (me.stun_t > 0 || me.recovery_t > 0) return A(0);
        if (evadeTicks > 0) return A(1, norm_mdeg(evadeDir), 1000, 0);
        {
            i64 md = INF64;
            if (deathMarked(st, md) && md > 26000 && !cfg.lake.grass.empty()) {
                int bg = -1; i64 bd = INF64;
                for (size_t g = 0; g < cfg.lake.grass.size(); ++g) {
                    i64 dd = dlen(me.x, me.y, cfg.lake.grass[g].x, cfg.lake.grass[g].y);
                    if (dd < 38000 && dd < bd) { bd = dd; bg = (int)g; }
                }
                if (bg >= 0) return moveTo(st, cfg.lake.grass[(size_t)bg].x, cfg.lake.grass[(size_t)bg].y);
            }
        }
        {
            i64 cdodge = 0;
            if (combatDodge(st, tx, ty, cdodge)) return A(1, norm_mdeg(cdodge), 1000, 0);
        }
        int tgt = chooseEnemy(st);
        curMsg = tgt >= 0 ? tgt + 1 : 0;
        int holder = st.cr_holder;
        bool weHold = (holder >= 0 && allyRow(st, holder));
        i64 tgtDist = tgt >= 0 ? dlen(me.x, me.y, st.u[tgt].x, st.u[tgt].y) : INF64;
        i64 distCrown = dlen(me.x, me.y, st.cr_x, st.cr_y);

        int aimTgt = -1;
        if (tgt >= 0) {
            aimTgt = tgt;
            i64 bestScore = INF64;
            for (int r = 0; r < 6; ++r) {
                if (r == selfRow || !enemyRow(st, r)) continue;
                const auto& u = st.u[r];
                if (!u.alive || !u.visible || u.max_hp <= 0) continue;
                i64 dd = dlen(me.x, me.y, u.x, u.y);
                if (dd > 62000) continue;
                auto pr = predPos(st, r, 4 + dd / 2000);
                if (!losClear(me.x, me.y, pr.first, pr.second, 400)) continue;
                if (targetDeflects(st, r)) continue;
                i64 sc = u.hp * 10 + dlen(u.x, u.y, st.cr_x, st.cr_y) / 2;
                if (r == tgt) sc -= 500000;
                if (holder == r) sc -= 200000;
                if (sc < bestScore) { bestScore = sc; aimTgt = r; }
            }
        }
        int bladeTgt = -1;
        {
            if (tgt >= 0 && enemyInBladeReach(st, tgt, 300)) bladeTgt = tgt;
            else {
                i64 bs = INF64;
                for (int r = 0; r < 6; ++r) {
                    if (r == selfRow || !enemyRow(st, r)) continue;
                    const auto& u = st.u[r];
                    if (!u.alive || !u.visible || u.max_hp <= 0) continue;
                    if (!enemyInBladeReach(st, r, 300)) continue;
                    i64 sc = u.hp * 10 + (r == tgt ? -200000 : 0);
                    if (sc < bs) { bs = sc; bladeTgt = r; }
                }
            }
        }
        bool inBlade = bladeTgt >= 0;
        bool bladeMain = (myLo.main_w == WEP_BLADE);
        bool bladeSub = (myLo.sub_w == WEP_BLADE);
        bool energyMain = (myLo.main_w == WEP_ENERGY);
        bool energySub = (myLo.sub_w == WEP_ENERGY);

        // hidden holder at crown: if crown is near and not ours, blade/shoot at crown position
        bool virtualAtCrown = false;
        if (holder == -1 && !weHold && distCrown <= 6000 + myRadius + 1800 - 100 - 300) virtualAtCrown = true;

        if (bladeMain && me.cd_skill <= 3 && (inBlade || virtualAtCrown) && me.empower_blade_t == 0) return A(4, 0, 0, 0);
        if (inBlade) {
            auto pr = predPos(st, bladeTgt, 4);
            i64 dir = atan2_mdeg(pr.second - me.y, pr.first - me.x);
            if (bladeMain && me.cd_main <= 3 && me.cd_gcd <= 3) return A(2, norm_mdeg(dir), 0, 0);
            if (bladeSub && me.cd_sub <= 3 && me.cd_gcd <= 3) return A(3, norm_mdeg(dir), 0, 0);
        }
        if (virtualAtCrown) {
            i64 dir = atan2_mdeg(st.cr_y - me.y, st.cr_x - me.x);
            if (bladeMain && me.cd_main <= 3 && me.cd_gcd <= 3) return A(2, norm_mdeg(dir), 0, 0);
            if (bladeSub && me.cd_sub <= 3 && me.cd_gcd <= 3) return A(3, norm_mdeg(dir), 0, 0);
        }
        if (energyMain && me.cd_skill <= 3 && aimTgt >= 0 && tgtDist < 42000 && me.overload_t == 0) return A(4, 0, 0, 0);

        {
            Act o;
            if (tryCommonSkills(st, o, aimTgt, false)) return o;
        }
        {
            Act sn;
            if (trySniperAct(st, sn)) return sn;
        }

        if (aimTgt >= 0) {
            i64 dd = dlen(me.x, me.y, st.u[aimTgt].x, st.u[aimTgt].y);
            auto pr = predPos(st, aimTgt, 3 + dd / 2000);
            if (dd <= 47000 && losClear(me.x, me.y, pr.first, pr.second, 400)) {
                i64 dir = aimDir(st, aimTgt, me.x, me.y, 2000, 3);
                if (energyMain && me.cd_main <= 3 && me.cd_gcd <= 3) return A(2, norm_mdeg(dir), 0, 0);
                if (energySub && me.cd_sub <= 3 && me.cd_gcd <= 3) return A(3, norm_mdeg(dir), 0, 0);
            }
        }

        // movement skills
        i64 distTarget = dlen(me.x, me.y, tx, ty);
        bool needMove = distTarget > 11000 || (aimTgt >= 0 && tgtDist < 25000);
        if (myLo.move_s == MOVE_HASTE && me.cd_move <= 3 && needMove) return A(5, 0, 0, 0);
        if (myLo.move_s == MOVE_DASH && me.cd_move <= 3) {
            if (aimTgt >= 0 && tgtDist > 8500 && tgtDist < 23000 && (bladeMain || bladeSub)) {
                i64 dir = atan2_mdeg(st.u[aimTgt].y - me.y, st.u[aimTgt].x - me.x);
                auto p = std::make_pair(me.x + tdiv(cos_mdeg(dir) * 6000, TRIG_SCALE), me.y + tdiv(sin_mdeg(dir) * 6000, TRIG_SCALE));
                if (walkClear(me.x, me.y, p.first, p.second)) return A(5, norm_mdeg(dir), 0, 0);
            }
        }
        if (distTarget <= 4000 && holder != -1) return A(0);
        return moveTo(st, tx, ty);
    }
};

static bool loadoutValid(const Loadout& l) {
    return l.body >= 0 && l.body <= 2 && l.main_w >= 0 && l.main_w <= 3 && l.sub_w >= 0 && l.sub_w <= 3 &&
           l.move_s >= 0 && l.move_s <= 2 && l.def_s >= 0 && l.def_s <= 2 && l.ult_s >= 0 && l.ult_s <= 3;
}
static void emitAct(const Act& a, int msg = 0) {
    std::cout << a.kind << ' ' << a.a0 << ' ' << a.a1 << ' ' << a.a2 << ' ' << msg << '\n' << std::flush;
}

int main() {
    std::ios::sync_with_stdio(false);
    string magic, mode;
    int proto = 0, rev = 0;
    {
        const string header = next_line();
        if (header == "HEXARENA_TURRET 1") return turret::run(decide_turret);
        std::istringstream iss(header);
        if (!(iss >> magic >> proto >> mode >> rev)) return 0;
    }
    Bot bot;
    bot.mode = mode;
    {
        std::istringstream iss(next_line());
        iss >> bot.cfg.steps >> bot.cfg.hex_r >> bot.cfg.hex_h >> bot.cfg.spawn_r
            >> bot.cfg.zone_x >> bot.cfg.zone_y >> bot.cfg.zone_r
            >> bot.cfg.hp_item_x >> bot.cfg.sp_item_x >> bot.cfg.item_r;
    }
    {
        std::istringstream iss(next_line());
        i64 step_ms = 0, first_ms = 0;
        iss >> bot.teamIdx >> bot.slotInTeam >> bot.absSlot >> bot.nteams >> bot.nactive >> step_ms >> first_ms >> bot.coordMode;
    }
    bot.activeMask = next_line();
    size_t n_walls = 0, n_waters = 0;
    {
        std::istringstream iss(next_line());
        iss >> n_walls >> n_waters;
    }
    bot.cfg.walls.resize(n_walls);
    bot.cfg.waters.resize(n_waters);
    for (size_t i = 0; i < n_walls; ++i) {
        std::istringstream iss(next_line());
        iss >> bot.cfg.walls[i].x0 >> bot.cfg.walls[i].y0 >> bot.cfg.walls[i].x1 >> bot.cfg.walls[i].y1;
    }
    for (size_t i = 0; i < n_waters; ++i) {
        std::istringstream iss(next_line());
        iss >> bot.cfg.waters[i].x0 >> bot.cfg.waters[i].y0 >> bot.cfg.waters[i].x1 >> bot.cfg.waters[i].y1;
    }
    size_t n_map_ext = 0;
    {
        std::istringstream iss(next_line());
        iss >> n_map_ext;
    }
    vector<string> map_ext(n_map_ext);
    for (size_t i = 0; i < n_map_ext; ++i) map_ext[i] = next_line();
    // history block: 1 score line + 6 loadout lines
    next_line();
    for (int i = 0; i < 6; ++i) next_line();

    bot.selfRow = bot.isCrown() ? bot.absSlot : 0;
    const Loadout initLo = bot.chooseLoadout();
    std::cout << initLo.body << ' ' << initLo.main_w << ' ' << initLo.sub_w << ' '
              << initLo.move_s << ' ' << initLo.def_s << ' ' << initLo.ult_s
              << (USE_TURRET_AI && mode == "payload" && bot.teamIdx == 1 ? " TURRET_AI" : "")
              << std::endl;

    Loadout initLos[6];
    for (int i = 0; i < 6; ++i) {
        std::istringstream iss(next_line());
        Loadout l{}; l.ok = true;
        if (!(iss >> l.body >> l.main_w >> l.sub_w >> l.move_s >> l.def_s >> l.ult_s)) l.body = -1;
        initLos[i] = l;
    }
    std::cout << 0 << std::endl;
    next_line(); // three team draft messages
    Loadout keep = initLos[bot.selfRow];
    if (!loadoutValid(keep)) keep = initLo;
    std::cout << keep.body << ' ' << keep.main_w << ' ' << keep.sub_w << ' '
              << keep.move_s << ' ' << keep.def_s << ' ' << keep.ult_s << std::endl;
    for (int i = 0; i < 6; ++i) {
        std::istringstream iss(next_line());
        Loadout l{}; l.ok = true;
        iss >> l.body >> l.main_w >> l.sub_w >> l.move_s >> l.def_s >> l.ult_s;
        bot.los[i] = l;
    }
    bot.myLo = bot.los[bot.selfRow];
    if (!loadoutValid(bot.myLo)) bot.myLo = keep;
    bot.los[bot.selfRow] = bot.myLo;
    bot.myBody = bot.myLo.body;
    bot.myRadius = bodyRadius(bot.myBody);
    for (int i = 0; i < 6; ++i) {
        if (!loadoutValid(bot.los[i])) { bot.los[i] = Loadout{}; }
    }
    bot.parseExt(map_ext);
    bot.pf.build(bot.cfg);

    string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        RoundState st;
        size_t n_proj = 0, n_ext = 0;
        {
            std::istringstream hdr(line);
            hdr >> st.t >> st.left >> st.nteams;
            for (int i = 0; i < st.nteams && i < 3; ++i) hdr >> st.score[i];
            hdr >> st.zone_owner >> st.zone_prog >> st.hp_on >> st.hp_tmr >> st.sp_on >> st.sp_tmr >> n_proj >> n_ext;
        }
        for (int i = 0; i < 6; ++i) {
            std::istringstream us(next_line());
            UnitObs& u = st.u[i];
            us >> u.vis_slot >> u.team >> u.visible >> u.alive >> u.x >> u.y >> u.dir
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
        st.projs.clear();
        for (size_t i = 0; i < n_proj; ++i) {
            std::istringstream ps(next_line());
            ProjObs p; ps >> p.kind >> p.team >> p.x >> p.y >> p.vx >> p.vy >> p.radius >> p.target_slot;
            st.projs.push_back(p);
        }
        for (size_t i = 0; i < n_ext; ++i) {
            string L = next_line();
            if (sw(L, "CART")) {
                std::istringstream q(L.substr(5));
                st.hasCart = true;
                q >> st.cart_x >> st.cart_y >> st.cart_body >> st.cart_rad >> st.cart_prog >> st.cart_best >> st.cart_finish >> st.cart_slow;
            } else if (sw(L, "SITE")) {
                std::istringstream q(L.substr(5));
                int id = 0, kind = 0; i64 hp = 0, ready = 0; int owner = -1;
                q >> id >> kind >> hp >> ready >> owner;
                if (id >= 0 && id < 3) { st.site[id].hp = hp; st.site[id].ready = ready; st.site[id].owner = owner; }
            } else if (sw(L, "NOTICE")) {
                std::istringstream q(L.substr(7));
                Notice n; q >> n.tick >> n.phase >> n.x >> n.y >> n.radius >> n.who;
                if (n.phase == 1) {
                    bool dup = false;
                    for (size_t k = 0; k < bot.warnTick.size(); ++k) if (bot.warnTick[k] == n.tick) dup = true;
                    if (!dup) { bot.warnTick.push_back(n.tick); bot.warnX.push_back(n.x); bot.warnY.push_back(n.y); }
                }
            } else if (sw(L, "CROWN")) {
                std::istringstream q(L.substr(6));
                st.hasCrown = true;
                q >> st.cr_x >> st.cr_y >> st.cr_holder >> st.cr_hold[0] >> st.cr_hold[1] >> st.cr_hold[2];
            } else if (sw(L, "MORTAR")) {
                std::istringstream q(L.substr(7));
                q >> st.mstate >> st.mhp >> st.mcd >> st.mowner >> st.mx >> st.my >> st.mr;
            } else if (sw(L, "BOOST")) {
                std::istringstream q(L.substr(6));
                int act = 0;
                q >> act >> st.boostTimer >> st.boostX >> st.boostY;
                st.boostActive = (act != 0); st.hasBoost = true;
            }
        }
        bot.curCartX = st.cart_x; bot.curCartY = st.cart_y; bot.curHasCart = st.hasCart;
        bot.clearOldWarns(st.t);
        bot.updateVel(st);
        Act act;
        if (bot.isCrown()) act = bot.decideCrown(st);
        else act = bot.decidePayload(st);
        bot.lastKind = act.kind;
        if (act.kind == 1 || act.kind == 5) { bot.lastDir = act.a0; bot.lastMoveTX = bot.dynMoveX; bot.lastMoveTY = bot.dynMoveY; }
        if (st.hasCart) bot.prevCartProg = st.cart_prog;
        emitAct(act, bot.isCrown() ? bot.curMsg : 0);
    }
    return 0;
}
