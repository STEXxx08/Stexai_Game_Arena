// solo.cpp - HexArena 3v3 solo entry (single program for all 3 seats).
// Doctrine: stay inside the zone, focus fire one target, keep moving (kite),
// finish with Death Mark, never stand still in the open.
#include "hexarena.hpp"
#include <iostream>
#include <vector>
#include <array>
#include <algorithm>

using namespace hexarena;

struct RoleSpec { int body, main_w, sub_w, move_s, def_s, ult_s; };

static RoleSpec ROLE_SPEC[3] = {
    { BODY_SMALL,  WEP_ENERGY, WEP_STAFF, MOVE_STEALTH, DEF_GROWTH, ULT_LASER },
    { BODY_MEDIUM, WEP_ENERGY, WEP_STAFF, MOVE_STEALTH, DEF_GROWTH, ULT_LASER },
    { BODY_MEDIUM, WEP_ENERGY, WEP_STAFF, MOVE_STEALTH, DEF_GROWTH, ULT_LASER },
};

static Config  g_cfg;
static int     g_slot = 0;
static Loadout g_los[6];
static Loadout g_my;
static i64     g_my_rad   = 600;
static i64     g_my_speed = 750;
static i64     g_foe_rad[3] = { 1000, 1000, 1000 };

static UnitObs U[6];
static std::vector<ProjObs> PROJS;
static i64 g_prev_x[6], g_prev_y[6];
static bool g_prev_ok[6];
static i64 g_vx[6], g_vy[6];

static i64 g_last_x = 0, g_last_y = 0, g_stuck = 0, g_jitter = 0, g_jdir = 0;
static i64 g_rand = 24680;
static i64 g_tick = 0;
static bool g_retreat = false;

static NavGrid g_nav;
static i64 g_anchor_x = 0, g_anchor_y = 0;
static bool  g_go_item = false;
static i64   g_item_x = 0, g_item_y = 0, g_item_claim = 0;
static int   g_item_cool = 0;
static i64   g_my_side = -1;     // -1 own half is negative y, +1 own half is positive y
static i64   g_a_in = 0, g_e_in = 0;
static i64   g_focus_msg = 0;
static bool  g_sp_on = false, g_hp_on = false;
static i64   g_zone_owner = -1, g_zone_prog = 0;

static inline i64 d2(i64 ax, i64 ay, i64 bx, i64 by) { i64 dx = ax - bx, dy = ay - by; return dx * dx + dy * dy; }
static inline i64 di(i64 ax, i64 ay, i64 bx, i64 by) { return isqrt(d2(ax, ay, bx, by)); }
static inline i64 clv(i64 v, i64 lo, i64 hi) { return v < lo ? lo : (v > hi ? hi : v); }
static inline i64 rnd() { g_rand = (g_rand * 1103515245LL + 12345LL) & 0x7fffffffLL; return g_rand; }
static i64 body_radius_of(int b) { return b == BODY_LARGE ? 1500 : (b == BODY_MEDIUM ? 1000 : 600); }

static bool point_blocked(i64 x, i64 y, i64 rad) {
    if (iabs(x) > g_cfg.hex_r - rad - 800) return true;
    if (iabs(y) > g_cfg.hex_h - rad - 800) return true;
    for (const auto& w : g_cfg.walls)
        if (x > w.x0 - rad && x < w.x1 + rad && y > w.y0 - rad && y < w.y1 + rad) return true;
    for (const auto& w : g_cfg.waters)
        if (x > w.x0 - rad && x < w.x1 + rad && y > w.y0 - rad && y < w.y1 + rad) return true;
    return false;
}

static bool seg_blocked(i64 x0, i64 y0, i64 x1, i64 y1, i64 rad) {
    i64 dx = x1 - x0, dy = y1 - y0;
    i64 len = isqrt(dx * dx + dy * dy);
    i64 n = len / 250 + 1;
    for (i64 i = 1; i <= n; ++i)
        if (point_blocked(x0 + dx * i / n, y0 + dy * i / n, rad)) return true;
    return false;
}

static bool los_wall_clear(i64 x0, i64 y0, i64 x1, i64 y1) {
    i64 dx = x1 - x0, dy = y1 - y0;
    i64 len = isqrt(dx * dx + dy * dy);
    i64 n = len / 300 + 1;
    for (i64 i = 1; i <= n; ++i) {
        i64 x = x0 + dx * i / n, y = y0 + dy * i / n;
        for (const auto& w : g_cfg.walls)
            if (x > w.x0 && x < w.x1 && y > w.y0 && y < w.y1) return false;
    }
    return true;
}

static inline i64 zone_x() { return g_cfg.zone_x; }
static inline i64 zone_y() { return g_cfg.zone_y; }

static bool in_zone_pt(i64 x, i64 y, i64 rad) {
    return d2(x, y, zone_x(), zone_y()) <= (g_cfg.zone_r + rad) * (g_cfg.zone_r + rad);
}

static void clamp_to_zone(i64& x, i64& y, i64 r) {
    i64 dx = x - zone_x(), dy = y - zone_y();
    i64 d = isqrt(dx * dx + dy * dy);
    if (d <= r || d == 0) return;
    x = zone_x() + dx * r / d;
    y = zone_y() + dy * r / d;
}

// ---------------------------------------------------------------- targeting
// ---------------------------------------------------------------- targeting
static int pick_target() {
    int best = -1;
    i64 bs = -1000000000LL;
    // allies broadcast their focus in the low 3 bits (3..5); follow it with a
    // weight, never as a hard override
    i64 called[6] = {0, 0, 0, 0, 0, 0};
    for (int a = 1; a < 3; ++a) {
        i64 m = U[a].msg & 7;
        if (m >= 3 && m < 6) called[m] += 1;
    }
    for (int i = 3; i < 6; ++i) {
        if (!U[i].visible || !U[i].alive) continue;
        i64 eff = U[i].hp + U[i].shield;
        i64 ratio = U[i].max_hp > 0 ? eff * 100 / U[i].max_hp : 100;
        i64 sc = (100 - ratio) * 90;                       // low hp first
        if (called[i] > 0) sc += 1500 * called[i];         // ally focus fire
        i64 zdd = di(U[i].x, U[i].y, zone_x(), zone_y());
        if (zdd <= g_cfg.zone_r + 14000) sc += 2600;       // near/inside zone
        sc -= zdd / 1500;
        int mw = g_los[i].main_w;
        if (mw == WEP_SNIPER || mw == WEP_STAFF) sc += 2200; // kill carry/support first
        if (U[i].windup_kind == 1 || U[i].windup_kind == 3 || U[i].windup_kind == 6) sc += 600;
        if (U[i].shield > 0) sc -= 300;
        if (U[i].bounty >= 10) sc += 400;                  // deny bounty
        if (!los_wall_clear(U[0].x, U[0].y, U[i].x, U[i].y)) sc -= 4500; // shootable first
        if (sc > bs) { bs = sc; best = i; }
    }
    return best;
}

static void predict_lead(int idx, i64 speed, i64 delay, i64& px, i64& py) {
    const UnitObs& me = U[0];
    const UnitObs& t = U[idx];
    i64 tx = t.x, ty = t.y;
    for (int it = 0; it < 4; ++it) {
        i64 d = di(me.x, me.y, tx, ty);
        i64 tt = delay + d / (speed > 0 ? speed : 1);
        tt = clv(tt, 1, 34);
        tx = t.x + g_vx[idx] * tt;
        ty = t.y + g_vy[idx] * tt;
    }
    px = tx; py = ty;
}

struct Cmd { i64 act = ACT_NONE, a0 = 0, a1 = 0, a2 = 0, msg = 0; };
static Cmd cmd_none() { return Cmd{}; }
static Cmd cmd_move(i64 dir, i64 sp = 1000) { Cmd c; c.act = ACT_MOVE; c.a0 = norm_mdeg(dir); c.a1 = sp; return c; }
static Cmd cmd_main(i64 dir, i64 early = 0) { Cmd c; c.act = ACT_PRIMARY; c.a0 = norm_mdeg(dir); c.a1 = early; return c; }
static Cmd cmd_sub(i64 arg, i64 early = 0) { Cmd c; c.act = ACT_SECONDARY; c.a0 = arg; c.a1 = early; return c; }
static Cmd cmd_skill(i64 x, i64 y) { Cmd c; c.act = ACT_SKILL; c.a0 = x; c.a1 = y; return c; }
static Cmd cmd_move_skill(i64 dir) { Cmd c; c.act = ACT_MOVE_SKILL; c.a0 = norm_mdeg(dir); return c; }
static Cmd cmd_def(i64 arg) { Cmd c; c.act = ACT_DEF_SKILL; c.a0 = arg; return c; }
static Cmd cmd_ult(i64 arg) { Cmd c; c.act = ACT_ULT; c.a0 = arg; return c; }

static void post_position(i64& px, i64& py) {
    px = g_anchor_x;
    py = g_anchor_y;
}

// pick a standing spot inside the zone that is free of walls/water
static void compute_anchor() {
    static const i64 base[3] = { 90000, 210000, 330000 };
    i64 r = g_cfg.zone_r * 45 / 100;
    for (int k = 0; k < 12; ++k) {
        i64 ang = norm_mdeg(base[g_slot] + k * 30000);
        i64 px = zone_x() + cos_mdeg(ang) * r / 10000;
        i64 py = zone_y() + sin_mdeg(ang) * r / 10000;
        if (!point_blocked(px, py, g_my_rad + 500)) { g_anchor_x = px; g_anchor_y = py; return; }
    }
    for (i64 rad = r; rad > 1000; rad -= 1200) {
        for (int k = 0; k < 12; ++k) {
            i64 ang = norm_mdeg(k * 30000);
            i64 px = zone_x() + cos_mdeg(ang) * rad / 10000;
            i64 py = zone_y() + sin_mdeg(ang) * rad / 10000;
            if (!point_blocked(px, py, g_my_rad + 500)) { g_anchor_x = px; g_anchor_y = py; return; }
        }
    }
    g_anchor_x = zone_x(); g_anchor_y = zone_y();
}

static inline bool in_zone_xy(i64 x, i64 y) {
    return d2(x, y, zone_x(), zone_y()) <= g_cfg.zone_r * g_cfg.zone_r;
}

static void zone_counts() {
    i64 a = 0, e = 0;
    for (int i = 0; i < 3; ++i)
        if (U[i].alive && in_zone_xy(U[i].x, U[i].y)) ++a;
    for (int i = 3; i < 6; ++i)
        if (U[i].visible && U[i].alive && in_zone_xy(U[i].x, U[i].y)) ++e;
    g_a_in = a; g_e_in = e;
}

// bearing that follows walls/water around (uses the engine's own nav grid)
static i64 steer_to(i64 tx, i64 ty) {
    const UnitObs& me = U[0];
    i64 d = di(me.x, me.y, tx, ty);
    if (d < 3500) return atan2_mdeg(ty - me.y, tx - me.x);
    return g_nav.find_next_dir(g_cfg, me.x, me.y, tx, ty, g_my_rad, true);
}

static void clamp_into_zone(i64& x, i64& y, i64 margin) {
    i64 dx = x - zone_x(), dy = y - zone_y();
    i64 d = isqrt(dx * dx + dy * dy);
    i64 lim = g_cfg.zone_r - margin;
    if (lim < 2000) lim = 2000;
    if (d <= lim || d == 0) return;
    x = zone_x() + dx * lim / d;
    y = zone_y() + dy * lim / d;
}

// ---------------------------------------------------------------- defense
static void lowest_ally(i64 maxd, int& idx) {
    i64 bs = -1; idx = 0;
    const UnitObs& me = U[0];
    for (int i = 0; i < 3; ++i) {
        if (!U[i].alive) continue;
        if (i > 0 && di(me.x, me.y, U[i].x, U[i].y) > maxd) continue;
        i64 ratio = U[i].max_hp > 0 ? (U[i].hp + U[i].shield) * 100 / U[i].max_hp : 100;
        if (bs < 0 || ratio < bs) { bs = ratio; idx = i; }
    }
}

static Cmd try_defend() {
    const UnitObs& me = U[0];
    if (me.cd_def > 0) return cmd_none();
    i64 ratio = me.max_hp > 0 ? (me.hp + me.shield) * 100 / me.max_hp : 100;
    if (g_my.def_s == DEF_SHIELD) {
        if (ratio < 88) { int idx = 0; lowest_ally(15000, idx); return cmd_def(idx); }
    } else if (g_my.def_s == DEF_GROWTH) {
        if (ratio < 82) return cmd_def(0);
    }
    return cmd_none();
}

// the beam pierces walls: aim it at the tightest enemy cluster
static int best_laser(int& cnt_out) {
    const UnitObs& me = U[0];
    int bi = -1; i64 bs = -1; int bc = 0;
    for (int i = 3; i < 6; ++i) {
        if (!U[i].visible || !U[i].alive) continue;
        i64 d = di(me.x, me.y, U[i].x, U[i].y);
        if (d > 110000) continue;
        i64 dir = atan2_mdeg(U[i].y - me.y, U[i].x - me.x);
        i64 cd = cos_mdeg(dir), sd = sin_mdeg(dir);
        int cnt = 0;
        for (int j = 3; j < 6; ++j) {
            if (!U[j].visible || !U[j].alive) continue;
            i64 rx = U[j].x - me.x, ry = U[j].y - me.y;
            i64 along = (rx * cd + ry * sd) / 10000;
            i64 perp = (-rx * sd + ry * cd) / 10000;
            if (along > 0 && along < 130000 && iabs(perp) < 5200) ++cnt;
        }
        i64 sc = cnt * 1000000 - d;
        if (sc > bs) { bs = sc; bi = i; bc = cnt; }
    }
    cnt_out = bc;
    return bi;
}

static Cmd try_ult(int tgt) {
    const UnitObs& me = U[0];
    if (me.sp < 10000) return cmd_none();
    if (g_my.ult_s == ULT_DEATH) {
        if (tgt < 0) return cmd_none();
        if (U[tgt].ult_target_cd[1] > 0) return cmd_none();
        if (di(me.x, me.y, U[tgt].x, U[tgt].y) < 78000) return cmd_ult(tgt);
        return cmd_none();
    }
    if (g_my.ult_s == ULT_LASER) {
        int cnt = 0;
        int bi = best_laser(cnt);
        if (bi >= 0) return cmd_ult(atan2_mdeg(U[bi].y - me.y, U[bi].x - me.x));
        return cmd_none();
    }
    if (g_my.ult_s == ULT_PHANTOM) {
        if (tgt < 0 || U[tgt].ult_target_cd[2] > 0) return cmd_none();
        if (di(me.x, me.y, U[tgt].x, U[tgt].y) < 50000) return cmd_ult(tgt);
        return cmd_none();
    }
    if (g_my.ult_s == ULT_BLESS) {
        int idx = 0; lowest_ally(60000, idx);
        i64 r = U[idx].max_hp > 0 ? U[idx].hp * 100 / U[idx].max_hp : 100;
        if (idx > 0 && r < 55) return cmd_ult(idx);
        return cmd_none();
    }
    return cmd_none();
}

// big single-target ultimates aimed at me: stealth is the only clean answer
static bool ult_threat_to_me() {
    for (int i = 3; i < 6; ++i) {
        if (!U[i].visible || !U[i].alive) continue;
        if (U[i].windup_kind == 8 && U[i].windup_arg0 == 0) return true;  // phantom step
    }
    for (size_t i = 0; i < PROJS.size(); ++i) {
        const ProjObs& p = PROJS[i];
        if (p.team != 0 && p.kind == 3 && p.target_slot == 0) return true; // death mark on me
    }
    return false;
}

// dodge incoming sniper projectiles; returns true when a dodge bearing is produced
static bool dodge_dir(i64& out) {
    const UnitObs& me = U[0];
    bool found = false;
    i64 best_risk = 999999999LL;
    i64 best_dir = 0;
    for (size_t i = 0; i < PROJS.size(); ++i) {
        const ProjObs& p = PROJS[i];
        if (p.team == 0) continue;
        if (p.kind != 1 && p.kind != 2) continue;
        i64 rx = me.x - p.x, ry = me.y - p.y;
        i64 vv = p.vx * p.vx + p.vy * p.vy;
        if (vv == 0) continue;
        i64 tca = -(rx * p.vx + ry * p.vy) / vv;
        if (tca < 0 || tca > 26) continue;
        i64 cx = rx + p.vx * tca, cy = ry + p.vy * tca;
        i64 cd = isqrt(cx * cx + cy * cy);
        if (cd > 3200) continue;
        i64 risk = cd + (26 - tca) * 10;
        if (risk < best_risk) {
            best_risk = risk;
            i64 pdir = atan2_mdeg(p.vy, p.vx);
            i64 d1 = norm_mdeg(pdir + 90000);
            i64 d2b = norm_mdeg(pdir - 90000);
            i64 x1 = me.x + cos_mdeg(d1) * 6000 / 10000, y1 = me.y + sin_mdeg(d1) * 6000 / 10000;
            i64 x2 = me.x + cos_mdeg(d2b) * 6000 / 10000, y2 = me.y + sin_mdeg(d2b) * 6000 / 10000;
            i64 c1 = d2(x1, y1, zone_x(), zone_y());
            i64 c2 = d2(x2, y2, zone_x(), zone_y());
            best_dir = (c1 <= c2) ? d1 : d2b;
            found = true;
        }
    }
    if (found) out = best_dir;
    return found;
}

// ---------------------------------------------------------------- movement
static i64 avoid_bearing(i64 b) {
    const UnitObs& me = U[0];
    static const i64 off[9] = { 0, 25, -25, 50, -50, 75, -75, 105, -105 };
    i64 look = clv(g_my_speed * 7, 2000, 5200);
    for (int k = 0; k < 9; ++k) {
        i64 dir = norm_mdeg(b + off[k] * 1000);
        i64 px = me.x + cos_mdeg(dir) * look / 10000;
        i64 py = me.y + sin_mdeg(dir) * look / 10000;
        if (!point_blocked(px, py, g_my_rad + 200)) return dir;
    }
    return b;
}

static Cmd charge_move(int tgt) {
    const UnitObs& me = U[0];
    i64 b;
    if (tgt >= 0) {
        const UnitObs& t = U[tgt];
        i64 ax = t.x, ay = t.y;
        i64 dzt = di(t.x, t.y, zone_x(), zone_y());
        if (dzt > g_cfg.zone_r + 5000) clamp_to_zone(ax, ay, g_cfg.zone_r + 5000);
        i64 px, py; predict_lead(tgt, 100000, 4, px, py);
        i64 want = atan2_mdeg(py - me.y, px - me.x);
        i64 dd = di(me.x, me.y, ax, ay);
        b = (dd > 2500) ? atan2_mdeg(ay - me.y, ax - me.x)
                        : norm_mdeg(want + (((g_slot + g_tick / 25) & 1) ? 80000 : -80000));
    } else {
        i64 px, py; post_position(px, py);
        clamp_to_zone(px, py, g_cfg.zone_r - 7000);
        i64 d = di(me.x, me.y, px, py);
        b = d < 900 ? norm_mdeg(me.dir + (g_tick % 2 ? 90000 : -90000))
                    : atan2_mdeg(py - me.y, px - me.x);
    }
    i64 dir = avoid_bearing(b);
    if (tgt >= 0 && me.cd_move <= 0) {
        i64 d = di(me.x, me.y, U[tgt].x, U[tgt].y);
        if (d > 9000 && d < 40000) {
            i64 ex = me.x + cos_mdeg(dir) * 6800 / 10000;
            i64 ey = me.y + sin_mdeg(dir) * 6800 / 10000;
            if (!seg_blocked(me.x, me.y, ex, ey, g_my_rad)) return cmd_move_skill(dir);
        }
    }
    return cmd_move(dir);
}

static i64 engage_pref_min() {
    if (g_my.main_w == WEP_BLADE)  return 1000;
    if (g_my.main_w == WEP_SNIPER) return 30000;
    return 15000;
}
static i64 engage_pref_max() {
    if (g_my.main_w == WEP_BLADE)  return 7000;
    if (g_my.main_w == WEP_SNIPER) return 45000;
    return 32000;
}
static bool foe_melee_near(int& idx, i64& dist, i64 range) {
    idx = -1; dist = 0;
    for (int i = 3; i < 6; ++i) {
        if (!U[i].visible || !U[i].alive) continue;
        if (g_los[i].main_w != WEP_BLADE) continue;
        i64 d = di(U[0].x, U[0].y, U[i].x, U[i].y);
        if (d < range && (idx < 0 || d < dist)) { idx = i; dist = d; }
    }
    return idx >= 0;
}

// pick up the map items only when the trip is safe and short
static void decide_item() {
    if (g_item_cool > 0) --g_item_cool;
    g_go_item = false; g_item_claim = 0;
    if (g_item_cool > 0) return;
    const UnitObs& me = U[0];
    if (!me.alive) return;
    i64 hpr = me.max_hp > 0 ? me.hp * 100 / me.max_hp : 100;
    if (hpr < 55) return;
    // never abandon the zone when we are the only body holding it
    if (g_a_in <= 1 && in_zone_xy(me.x, me.y)) return;
    if (g_tick < 295) return;
    i64 best = -1, bd = 0, bx = 0, by = 0, claim = 0;
    // charge item first (spawns at 300)
    {
        i64 ix = g_cfg.sp_item_x, iy = g_cfg.sp_item_y;
        i64 d = di(me.x, me.y, ix, iy);
        if (g_sp_on && d < 62000 && d < di(me.x, me.y, g_cfg.hp_item_x, g_cfg.hp_item_y)) {
            best = 2; bd = d; bx = ix; by = iy; claim = 2;
        }
    }
    {
        i64 ix = g_cfg.hp_item_x, iy = g_cfg.hp_item_y;
        i64 d = di(me.x, me.y, ix, iy);
        if (g_hp_on && d < 62000 && (best < 0 || d < bd)) {
            best = 1; bd = d; bx = ix; by = iy; claim = 1;
        }
    }
    if (best < 0) return;
    // contest the item only when we win the race to it
    for (int i = 3; i < 6; ++i) {
        if (!U[i].visible || !U[i].alive) continue;
        if (di(me.x, me.y, U[i].x, U[i].y) < 9000) return;
        i64 ed = di(U[i].x, U[i].y, bx, by);
        if (ed < 9000 && bd > ed + 2000) return;
    }
    if (di(me.x, me.y, bx, by) < 2500) return;
    g_go_item = true; g_item_x = bx; g_item_y = by; g_item_claim = claim;
}

static Cmd move_brain(int tgt) {
    const UnitObs& me = U[0];
    i64 zx = zone_x(), zy = zone_y();
    i64 dz = di(me.x, me.y, zx, zy);

    i64 hpr = me.max_hp > 0 ? (me.hp + me.shield) * 100 / me.max_hp : 100;
    if (g_retreat) { if (hpr > 82) g_retreat = false; }
    else if (hpr < 58) g_retreat = true;

    // a live blade in our face is a bigger threat than any shot we could take
    int mt = -1; i64 mtd = 0;
    if (g_my.body != BODY_LARGE && foe_melee_near(mt, mtd, 13500)) g_retreat = true;

    int ne = -1; i64 nd = 0;
    for (int i = 3; i < 6; ++i) {
        if (!U[i].visible || !U[i].alive) continue;
        i64 d = di(me.x, me.y, U[i].x, U[i].y);
        if (ne < 0 || d < nd) { ne = i; nd = d; }
    }

    i64 dx, dy;
    if (mt >= 0 && !g_go_item) {
        i64 ax = me.x - U[mt].x, ay = me.y - U[mt].y;
        i64 ad = isqrt(ax * ax + ay * ay);
        if (ad < 1) { ax = 0; ay = -1; ad = 1; }
        if (mtd > 8000) {
            // orbit the blade: a sideways body never shows its back (backstab x1.5)
            i64 tx = -ay, ty = ax;
            i64 best_s = 1, best_sc = -1;
            for (int sg = 0; sg < 2; ++sg) {
                i64 sgn = (sg == 0) ? 1 : -1;
                i64 cx2 = me.x + sgn * tx * 12000 / ad + ax * 3500 / ad;
                i64 cy2 = me.y + sgn * ty * 12000 / ad + ay * 3500 / ad;
                i64 sc = -d2(cx2, cy2, zone_x(), zone_y());
                if (sc > best_sc) { best_sc = sc; best_s = sgn; }
            }
            dx = me.x + best_s * tx * 12000 / ad + ax * 3500 / ad;
            dy = me.y + best_s * ty * 12000 / ad + ay * 3500 / ad;
        } else {
            dx = me.x + ax * 16000 / ad;
            dy = me.y + ay * 16000 / ad;
        }
        // survival beats zone ticks: only pull back once we are far clear
        i64 away = di(dx, dy, zone_x(), zone_y());
        if (away > g_cfg.zone_r * 2) { dx = zone_x(); dy = zone_y(); }
    } else if (g_go_item) {
        dx = g_item_x; dy = g_item_y;
    } else if (g_retreat) {
        // fall back to the far rim of the zone, away from the threat
        if (ne >= 0) {
            i64 ax = me.x - U[ne].x, ay = me.y - U[ne].y;
            i64 ad = isqrt(ax * ax + ay * ay);
            if (ad < 1) { ax = 0; ay = -1; ad = 1; }
            dx = me.x + ax * 18000 / ad;
            dy = me.y + ay * 18000 / ad;
            i64 away = di(dx, dy, zone_x(), zone_y());
            if (away > g_cfg.zone_r * 22 / 10) {
                i64 bx = zone_x() - U[ne].x, by = zone_y() - U[ne].y;
                i64 bd = isqrt(bx * bx + by * by);
                if (bd < 1) { bx = 0; by = -1; bd = 1; }
                i64 rr = g_cfg.zone_r;
                dx = zone_x() + bx * rr / bd;
                dy = zone_y() + by * rr / bd;
            }
        } else { dx = zx; dy = zy; }
    } else if (g_zone_owner == 1 && dz > g_cfg.zone_r * 65 / 100) {
        // they are farming the ring: a body back inside is worth more than a chase
        dx = g_anchor_x; dy = g_anchor_y;
    } else if (tgt >= 0 && di(U[tgt].x, U[tgt].y, zx, zy) > g_cfg.zone_r + 1500) {
        // the fight is outside the ring: hold the point, shoot from the rim
        dx = g_anchor_x; dy = g_anchor_y;
    } else if (tgt >= 0) {
        const UnitObs& t = U[tgt];
        i64 d = di(me.x, me.y, t.x, t.y);
        i64 pmin = engage_pref_min(), pmax = engage_pref_max();
        i64 udx = t.x - me.x, udy = t.y - me.y;
        i64 ud = isqrt(udx * udx + udy * udy);
        if (ud < 1) { udx = 1; udy = 0; ud = 1; }
        i64 step = 9000;
        if (d < pmin - 1500) {              // too close: open the gap
            dx = me.x - udx * step / ud;
            dy = me.y - udy * step / ud;
        } else if (d > pmax) {              // too far: close in
            dx = me.x + udx * step / ud;
            dy = me.y + udy * step / ud;
        } else {                            // in range: strafe, keep the zone
            i64 side = ((g_slot + g_tick / 45) & 1) ? 1 : -1;
            dx = me.x - udy * side * step / ud;
            dy = me.y + udx * side * step / ud;
            dx = (dx + (zx - dx) / 5);
            dy = (dy + (zy - dy) / 5);
        }
        // do not chase far out of the zone: shooting from the rim is enough
        i64 tz = di(t.x, t.y, zx, zy);
        if (!g_retreat) {
            i64 hp100 = t.max_hp > 0 ? t.hp * 100 / t.max_hp : 100;
            i64 chase_lim = g_cfg.zone_r + (hp100 < 35 ? 12000 : 4000);
            i64 dd = di(dx, dy, zx, zy);
            if (tz > g_cfg.zone_r + 14000 || dd > chase_lim) clamp_into_zone(dx, dy, 2500);
        }
    } else {
        dx = g_anchor_x; dy = g_anchor_y;
    }

    i64 b = steer_to(dx, dy);

    // ---- dodge telegraphed area attacks ----------------------------------
    for (int i = 3; i < 6; ++i) {
        if (!U[i].visible || !U[i].alive) continue;
        if (U[i].windup_kind == 5) {                    // mana trap: 3200 radius stun
            i64 tx = U[i].windup_arg0, ty = U[i].windup_arg1;
            i64 dd2 = di(me.x, me.y, tx, ty);
            if (dd2 < 5200) b = atan2_mdeg(me.y - ty, me.x - tx);
        } else if (U[i].windup_kind == 6) {             // laser: leave the line
            i64 ldir = U[i].windup_arg0;
            i64 rx = me.x - U[i].x, ry = me.y - U[i].y;
            i64 along = (rx * cos_mdeg(ldir) + ry * sin_mdeg(ldir)) / 10000;
            i64 perp = (-rx * sin_mdeg(ldir) + ry * cos_mdeg(ldir)) / 10000;
            if (along > 0 && along < 90000 && iabs(perp) < 6500)
                b = norm_mdeg(ldir + ((perp >= 0) ? -90000 : 90000));
        }
    }

    i64 dd;
    if (dodge_dir(dd)) {
        i64 nx = me.x + cos_mdeg(dd) * 5000 / 10000, ny = me.y + sin_mdeg(dd) * 5000 / 10000;
        if (d2(nx, ny, zx, zy) < (g_cfg.zone_r + 6000) * (g_cfg.zone_r + 6000)) b = dd;
    }

    static const i64 off[9] = { 0, 30, -30, 60, -60, 90, -90, 120, -120 };
    i64 look = clv(g_my_speed * 8, 2400, 6000);
    i64 chosen = b;
    for (int k = 0; k < 9; ++k) {
        i64 dir = norm_mdeg(b + off[k] * 1000);
        i64 px = me.x + cos_mdeg(dir) * look / 10000;
        i64 py = me.y + sin_mdeg(dir) * look / 10000;
        if (!point_blocked(px, py, g_my_rad + 200)) { chosen = dir; break; }
    }
    if (mt >= 0 && me.cd_move <= 0 && mtd < 11500) {
        i64 away = atan2_mdeg(me.y - U[mt].y, me.x - U[mt].x);
        return cmd_move_skill(away);
    }
    if ((g_retreat || hpr < 58) && ne >= 0 && me.cd_move <= 0 && nd < 22000) {
        return cmd_move_skill(chosen);
    }
    if (ne >= 0 && me.cd_move <= 0 && nd > 17000 && nd < 48000 && dz < g_cfg.zone_r + 20000) {
        i64 ex = me.x + cos_mdeg(chosen) * 6800 / 10000;
        i64 ey = me.y + sin_mdeg(chosen) * 6800 / 10000;
        if (!seg_blocked(me.x, me.y, ex, ey, g_my_rad)) return cmd_move_skill(chosen);
    }
    return cmd_move(chosen);
}

// ---------------------------------------------------------------- brain
static Cmd think() {
    const UnitObs& me = U[0];
    if (!me.alive || me.stun_t > 0) return cmd_none();
    zone_counts();
    decide_item();
    if (me.laser_t > 0) {
        int cnt = 0;
        int bi = best_laser(cnt);
        if (bi >= 0) return cmd_ult(atan2_mdeg(U[bi].y - me.y, U[bi].x - me.x));
        return cmd_none();
    }
    // blink out of a targeted execute: hides us and makes the cast fail
    if (g_my.move_s == MOVE_STEALTH && me.cd_move <= 0 && ult_threat_to_me()) {
        i64 b = atan2_mdeg(zone_y() - me.y, zone_x() - me.x);
        return cmd_move_skill(b);
    }

    // handle our own windups
    if (me.windup_t > 0) {
        if (me.windup_kind == 3 || me.windup_kind == 4) {
            int tg = pick_target();
            if (tg < 0) return cmd_move(me.dir);
            for (int i = 3; i < 6; ++i) {
                if (U[i].visible && U[i].alive && di(me.x, me.y, U[i].x, U[i].y) < 10000)
                    return move_brain(tg);
            }
            i64 d = di(me.x, me.y, U[tg].x, U[tg].y);
            i64 px, py; predict_lead(tg, 5000, 17, px, py);
            i64 dir = atan2_mdeg(py - me.y, px - me.x);
            i64 cexec = clv(16 - me.windup_t + 3, 1, 16);
            i64 want_k = clv((d - 46000) / 4000, 0, 8);
            return cmd_main(dir, (cexec >= 8 + want_k && cexec < 16) ? 1 : 0);
        }
        if (me.windup_kind == 1 || me.windup_kind == 2) {
            int tg = pick_target();
            i64 dir = me.dir;
            if (tg >= 0) {
                i64 px, py; predict_lead(tg, 100000, 4, px, py);
                dir = atan2_mdeg(py - me.y, px - me.x);
            }
            return cmd_main(dir);
        }
        return cmd_none();
    }

    int tgt = pick_target();
    g_focus_msg = (tgt >= 3 && tgt < 6) ? (i64)tgt : 0;
    Cmd c;
    if (me.sp >= 10000) {
        c = try_ult(tgt);
        if (c.act != ACT_NONE) {
            if (c.act == ACT_ULT && g_my.ult_s != ULT_LASER) g_focus_msg |= ((c.a0 & 7) << 3);
            return c;
        }
    }

    // staff sub-heal (support)
    if (g_my.sub_w == WEP_STAFF && me.cd_sub <= 0 && me.cd_gcd <= 0) {
        int idx = 0; lowest_ally(40000, idx);
        i64 r = U[idx].max_hp > 0 ? U[idx].hp * 100 / U[idx].max_hp : 100;
        i64 rself = me.max_hp > 0 ? me.hp * 100 / me.max_hp : 100;
        if (idx > 0 && r < 62) return cmd_sub(idx);
        if (rself < 78) return cmd_sub(0);
    }

    c = try_defend();
    if (c.act != ACT_NONE) return c;

    if (tgt >= 0) {
        const UnitObs& t = U[tgt];
        i64 d = di(me.x, me.y, t.x, t.y);
        bool los = los_wall_clear(me.x, me.y, t.x, t.y);
        if (g_my.main_w == WEP_ENERGY) {
            if (me.cd_skill <= 0 && d < 40000 && los) return cmd_skill(0, 0); // overload
            if (me.cd_main <= 0 && me.cd_gcd <= 0 && d < 40000 && los) {
                i64 px, py; predict_lead(tgt, 2000, 3, px, py);
                // a lead point inside cover wastes the whole cooldown
                if (!los_wall_clear(me.x, me.y, px, py)) { px = t.x; py = t.y; }
                return cmd_main(atan2_mdeg(py - me.y, px - me.x));
            }
        } else if (g_my.main_w == WEP_SNIPER) {
            bool safe = true;
            for (int i = 3; i < 6; ++i)
                if (U[i].visible && U[i].alive && di(me.x, me.y, U[i].x, U[i].y) < g_my_rad + 6500) safe = false;
            if (me.cd_main <= 0 && me.cd_gcd <= 0 && los && safe && d > 9500 && d < 72000) {
                i64 px, py; predict_lead(tgt, 5000, 17, px, py);
                return cmd_main(atan2_mdeg(py - me.y, px - me.x), 0);
            }
            if (g_my.sub_w != WEP_STAFF && me.cd_sub <= 0 && me.cd_gcd <= 0 && d < 34000 && los) {
                i64 px, py; predict_lead(tgt, 2000, 3, px, py);
                return cmd_sub(atan2_mdeg(py - me.y, px - me.x) , 0);
            }
        } else if (g_my.main_w == WEP_BLADE) {
            i64 reach = g_my_rad + 6000 + g_foe_rad[tgt - 3];
            i64 away = 0;
            if (d > 0) away = (g_vx[tgt] * (t.x - me.x) + g_vy[tgt] * (t.y - me.y)) / d;
            if (me.cd_main <= 0 && me.cd_gcd <= 0 && d + away * 7 <= reach - 300) {
                i64 px, py; predict_lead(tgt, 100000, 4, px, py);
                return cmd_main(atan2_mdeg(py - me.y, px - me.x));
            }
            if (me.cd_sub <= 0 && me.cd_gcd <= 0 && d < 40000 && los) {
                i64 px, py; predict_lead(tgt, 2000, 3, px, py);
                return cmd_sub(atan2_mdeg(py - me.y, px - me.x), 0);
            }
        }
    }
    if (g_my.main_w == WEP_BLADE) return charge_move(tgt);
    return move_brain(tgt);
}

// ---------------------------------------------------------------- protocol
static void set_role_loadout(Loadout& lo, int role) {
    lo.body = ROLE_SPEC[role].body;
    lo.main_w = ROLE_SPEC[role].main_w;
    lo.sub_w = ROLE_SPEC[role].sub_w;
    lo.move_s = ROLE_SPEC[role].move_s;
    lo.def_s = ROLE_SPEC[role].def_s;
    lo.ult_s = ROLE_SPEC[role].ult_s;
    lo.ok = true;
}

int main() {
    std::ios::sync_with_stdio(false);
    std::string magic;
    i64 ver = 0;
    if (!(std::cin >> magic >> ver)) return 0;

    std::cin >> g_cfg.steps >> g_cfg.hex_r >> g_cfg.hex_h >> g_cfg.spawn_r
             >> g_cfg.zone_x >> g_cfg.zone_y >> g_cfg.zone_r
             >> g_cfg.hp_item_x >> g_cfg.sp_item_x >> g_cfg.item_r;

    int team_idx = 0, slot_in_team = 0;
    i64 step_ms = 0, first_ms = 0;
    std::cin >> team_idx >> slot_in_team >> step_ms >> first_ms;
    g_slot = slot_in_team;
    (void)team_idx; (void)step_ms; (void)first_ms;

    size_t n_walls = 0, n_waters = 0;
    std::cin >> n_walls >> n_waters;
    g_cfg.walls.resize(n_walls);
    g_cfg.waters.resize(n_waters);
    for (size_t i = 0; i < n_walls; ++i)
        std::cin >> g_cfg.walls[i].x0 >> g_cfg.walls[i].y0 >> g_cfg.walls[i].x1 >> g_cfg.walls[i].y1;
    for (size_t i = 0; i < n_waters; ++i)
        std::cin >> g_cfg.waters[i].x0 >> g_cfg.waters[i].y0 >> g_cfg.waters[i].x1 >> g_cfg.waters[i].y1;

    i64 round_idx = 0, prev_my = -1, prev_opp = -1;
    std::cin >> round_idx >> prev_my >> prev_opp;
    Loadout prev_los[6]{};
    for (int i = 0; i < 6; ++i)
        std::cin >> prev_los[i].body >> prev_los[i].main_w >> prev_los[i].sub_w
                 >> prev_los[i].move_s >> prev_los[i].def_s >> prev_los[i].ult_s;
    (void)prev_my; (void)prev_opp;

    Loadout want;
    set_role_loadout(want, g_slot);
    std::cout << want.body << ' ' << want.main_w << ' ' << want.sub_w << ' '
              << want.move_s << ' ' << want.def_s << ' ' << want.ult_s << std::endl;

    Loadout base[6]{};
    for (int i = 0; i < 6; ++i)
        std::cin >> base[i].body >> base[i].main_w >> base[i].sub_w
                 >> base[i].move_s >> base[i].def_s >> base[i].ult_s;

    std::cout << 0 << std::endl;
    i64 team_msgs[3]{};
    std::cin >> team_msgs[0] >> team_msgs[1] >> team_msgs[2];
    (void)team_msgs;

    int idx_slot[3];
    idx_slot[0] = g_slot;
    {
        int others[2]; int k = 0;
        for (int s = 0; s < 3; ++s) if (s != g_slot) others[k++] = s;
        idx_slot[1] = others[0];
        idx_slot[2] = others[1];
    }
    int best_i = -1; int best_diff = 0;
    for (int i = 0; i < 3; ++i) {
        Loadout w; set_role_loadout(w, idx_slot[i]);
        int diff = (base[i].body != w.body) + (base[i].main_w != w.main_w) + (base[i].sub_w != w.sub_w)
                 + (base[i].move_s != w.move_s) + (base[i].def_s != w.def_s) + (base[i].ult_s != w.ult_s);
        if (diff > best_diff) { best_diff = diff; best_i = i; }
    }
    Loadout out = base[0];
    if (best_i == 0 && best_diff > 0) out = want;
    std::cout << out.body << ' ' << out.main_w << ' ' << out.sub_w << ' '
              << out.move_s << ' ' << out.def_s << ' ' << out.ult_s << std::endl;

    for (int i = 0; i < 6; ++i)
        std::cin >> g_los[i].body >> g_los[i].main_w >> g_los[i].sub_w
                 >> g_los[i].move_s >> g_los[i].def_s >> g_los[i].ult_s;
    g_my = g_los[0];
    g_my_rad = body_radius_of(g_my.body);
    g_my_speed = body_base_speed(g_my.body);
    for (int i = 0; i < 3; ++i) g_foe_rad[i] = body_radius_of(g_los[3 + i].body);
    g_nav.build(g_cfg);
    compute_anchor();

    for (int i = 0; i < 6; ++i) { g_prev_ok[i] = false; g_vx[i] = g_vy[i] = 0; }

    i64 t, left, my_sc, opp_sc, zone_prog, hp_tmr, sp_tmr;
    int zone_owner, hp_on, sp_on;
    size_t n_projs;
    while (std::cin >> t >> left >> my_sc >> opp_sc >> zone_owner >> zone_prog
                    >> hp_on >> hp_tmr >> sp_on >> sp_tmr >> n_projs) {
        g_tick = t;
        g_sp_on = (sp_on != 0);
        g_hp_on = (hp_on != 0);
        g_zone_owner = zone_owner;
        g_zone_prog = zone_prog;
        for (int i = 0; i < 6; ++i) {
            std::cin >> U[i].vis_slot >> U[i].team >> U[i].visible >> U[i].alive >> U[i].x >> U[i].y >> U[i].dir
                     >> U[i].hp >> U[i].max_hp >> U[i].shield >> U[i].sp
                     >> U[i].stun_t >> U[i].windup_t >> U[i].windup_kind >> U[i].recovery_t >> U[i].dash_t >> U[i].laser_t
                     >> U[i].deflect_t >> U[i].invuln_t >> U[i].unstop_t >> U[i].stealth_t >> U[i].respawn_t >> U[i].bless_t
                     >> U[i].cd_main >> U[i].cd_sub >> U[i].cd_gcd >> U[i].cd_skill >> U[i].cd_move >> U[i].cd_def
                     >> U[i].bounty >> U[i].msg >> U[i].deflect_dir >> U[i].windup_arg0 >> U[i].windup_arg1
                     >> U[i].slow_t >> U[i].spawn_haste_t >> U[i].overload_t >> U[i].empower_blade_t >> U[i].double_fire_cd
                     >> U[i].ult_target_cd[0] >> U[i].ult_target_cd[1] >> U[i].ult_target_cd[2] >> U[i].ult_target_cd[3]
                     >> U[i].haste_t >> U[i].phantom_t >> U[i].double_ready_t
                     >> U[i].shield_t >> U[i].growth_t >> U[i].grievous_t;
        }
        PROJS.resize(n_projs);
        for (size_t i = 0; i < n_projs; ++i)
            std::cin >> PROJS[i].kind >> PROJS[i].team >> PROJS[i].x >> PROJS[i].y
                     >> PROJS[i].vx >> PROJS[i].vy >> PROJS[i].radius >> PROJS[i].target_slot;

        for (int i = 0; i < 6; ++i) {
            bool vis = (i == 0) ? U[i].alive : (U[i].visible && U[i].alive);
            if (vis && g_prev_ok[i]) {
                g_vx[i] = U[i].x - g_prev_x[i];
                g_vy[i] = U[i].y - g_prev_y[i];
            } else { g_vx[i] = 0; g_vy[i] = 0; }
            g_prev_ok[i] = vis;
            g_prev_x[i] = U[i].x; g_prev_y[i] = U[i].y;
        }

        {
            i64 moved = di(g_last_x, g_last_y, U[0].x, U[0].y);
            if (moved < 150 && U[0].alive && U[0].stun_t == 0 && U[0].recovery_t == 0 && U[0].windup_t == 0) ++g_stuck;
            else g_stuck = 0;
            g_last_x = U[0].x; g_last_y = U[0].y;
        }

        Cmd c = think();
        if (g_jitter > 0) { g_jitter--; if (c.act == ACT_MOVE) c = cmd_move(g_jdir); }
        else if (g_stuck > 12) {
            g_jitter = 8;
            g_jdir = norm_mdeg(U[0].dir + 90000 + (rnd() % 180000));
            c = cmd_move(g_jdir);
            g_stuck = 0;
        }
        i64 out_msg = (g_go_item ? g_item_claim * 64 : 0) + (g_focus_msg & 63);
        if (out_msg > 255) out_msg = 0;
        std::cout << c.act << ' ' << c.a0 << ' ' << c.a1 << ' ' << c.a2 << ' '
                  << out_msg << std::endl;
    }
    return 0;
}













