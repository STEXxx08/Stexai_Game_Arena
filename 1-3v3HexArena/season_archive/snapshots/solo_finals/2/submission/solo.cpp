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
    { BODY_SMALL,  WEP_ENERGY, WEP_STAFF, MOVE_STEALTH, DEF_GROWTH, ULT_LASER },
    { BODY_LARGE,  WEP_SNIPER, WEP_STAFF,  MOVE_DASH, DEF_GROWTH, ULT_LASER },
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
    for (int i = 3; i < 6; ++i) {
        if (!U[i].visible || !U[i].alive) continue;
        i64 eff = U[i].hp + U[i].shield;
        i64 ratio = U[i].max_hp > 0 ? eff * 100 / U[i].max_hp : 100;
        i64 sc = (100 - ratio) * 90;                       // low hp first
        i64 zdd = di(U[i].x, U[i].y, zone_x(), zone_y());
        if (zdd <= g_cfg.zone_r + 14000) sc += 2600;       // near/inside zone
        sc -= zdd / 1500;
        int mw = g_los[i].main_w;
        if (mw == WEP_SNIPER || mw == WEP_STAFF) sc += 2200; // kill carry/support first
        if (U[i].windup_kind == 1 || U[i].windup_kind == 3 || U[i].windup_kind == 6) sc += 600;
        if (U[i].shield > 0) sc -= 300;
        if (U[i].bounty >= 10) sc += 400;                  // deny bounty
        if (sc > bs) { bs = sc; best = i; }
    }
    return best;
}

static void predict_lead(int idx, i64 speed, i64 delay, i64& px, i64& py) {
    const UnitObs& me = U[0];
    const UnitObs& t = U[idx];
    i64 tx = t.x, ty = t.y;
    for (int it = 0; it < 3; ++it) {
        i64 d = di(me.x, me.y, tx, ty);
        i64 tt = delay + d / (speed > 0 ? speed : 1);
        tt = clv(tt, 1, 12);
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
    switch (g_slot) {
        case 0: px = zone_x() - 6000; py = zone_y() - 6000; break;
        case 1: px = zone_x() + 6000; py = zone_y() - 6000; break;
        default: px = zone_x(); py = zone_y() - 9000; break;
    }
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
        int bi = -1; i64 bs = -1;
        for (int i = 3; i < 6; ++i) {
            if (!U[i].visible || !U[i].alive) continue;
            i64 d = di(me.x, me.y, U[i].x, U[i].y);
            if (d > 62000) continue;
            i64 dir = atan2_mdeg(U[i].y - me.y, U[i].x - me.x);
            i64 cd = cos_mdeg(dir), sd = sin_mdeg(dir);
            i64 cnt = 0;
            for (int j = 3; j < 6; ++j) {
                if (!U[j].visible || !U[j].alive) continue;
                i64 rx = U[j].x - me.x, ry = U[j].y - me.y;
                i64 along = (rx * cd + ry * sd) / 10000;
                i64 perp = (-rx * sd + ry * cd) / 10000;
                if (along > 0 && along < 130000 && iabs(perp) < 5200) ++cnt;
            }
            i64 sc = cnt * 1000000 - d;
            if (sc > bs) { bs = sc; bi = i; }
        }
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

static Cmd move_brain(int tgt) {
    const UnitObs& me = U[0];
    i64 zx = zone_x(), zy = zone_y();
    i64 dz = di(me.x, me.y, zx, zy);

    i64 hpr = me.max_hp > 0 ? (me.hp + me.shield) * 100 / me.max_hp : 100;
    if (g_retreat) { if (hpr > 62) g_retreat = false; }
    else if (hpr < 42) g_retreat = true;

    int ne = -1; i64 nd = 0;
    for (int i = 3; i < 6; ++i) {
        if (!U[i].visible || !U[i].alive) continue;
        i64 d = di(me.x, me.y, U[i].x, U[i].y);
        if (ne < 0 || d < nd) { ne = i; nd = d; }
    }

    i64 b;
    if (ne >= 0) {
        i64 dir_t = atan2_mdeg(U[ne].y - me.y, U[ne].x - me.x);
        i64 lo = 20000, hi = 26500;
        if (g_my.main_w == WEP_SNIPER) { lo = 26000; hi = 37000; }
        if (g_retreat) { lo = 26000; hi = 36000; }
        i64 side = ((g_slot + g_tick / 40) & 1) ? 1 : -1;
        if (g_retreat || nd < lo) {
            // never show the back: retreat at 115 deg off the enemy bearing
            b = norm_mdeg(dir_t + side * (g_retreat ? 145000 : 115000));
        } else if (nd > hi) {
            b = norm_mdeg(dir_t - side * 25000);
        } else {
            b = norm_mdeg(dir_t + side * 90000);
        }
        // stay near the zone unless we are running for our lives
        // big bodies must hold the zone: each tick outside costs net-headcount progress
        i64 zpull = (g_my.body == BODY_LARGE) ? 9500 : 13000;
        if (!g_retreat && dz > g_cfg.zone_r - 2500 && nd > zpull) b = atan2_mdeg(zy - me.y, zx - me.x);
        if (g_retreat && dz > g_cfg.zone_r + 18000) b = atan2_mdeg(zy - me.y, zx - me.x);
    } else {
        i64 px, py; post_position(px, py);
        clamp_to_zone(px, py, g_cfg.zone_r - 6000);
        i64 d = di(me.x, me.y, px, py);
        b = d < 900 ? norm_mdeg(me.dir + (g_tick % 2 ? 90000 : -90000))
                    : atan2_mdeg(py - me.y, px - me.x);
        g_retreat = false;
    }
    (void)tgt;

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

    static const i64 off[9] = { 0, 25, -25, 50, -50, 75, -75, 105, -105 };
    i64 look = clv(g_my_speed * 7, 2000, 5200);
    i64 chosen = b;
    for (int k = 0; k < 9; ++k) {
        i64 dir = norm_mdeg(b + off[k] * 1000);
        i64 px = me.x + cos_mdeg(dir) * look / 10000;
        i64 py = me.y + sin_mdeg(dir) * look / 10000;
        if (!point_blocked(px, py, g_my_rad + 200)) { chosen = dir; break; }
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
    Cmd c;
    if (me.sp >= 10000) { c = try_ult(tgt); if (c.act != ACT_NONE) return c; }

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

    for (int i = 0; i < 6; ++i) { g_prev_ok[i] = false; g_vx[i] = g_vy[i] = 0; }

    i64 t, left, my_sc, opp_sc, zone_prog, hp_tmr, sp_tmr;
    int zone_owner, hp_on, sp_on;
    size_t n_projs;
    while (std::cin >> t >> left >> my_sc >> opp_sc >> zone_owner >> zone_prog
                    >> hp_on >> hp_tmr >> sp_on >> sp_tmr >> n_projs) {
        g_tick = t;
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
        std::cout << c.act << ' ' << c.a0 << ' ' << c.a1 << ' ' << c.a2 << ' ' << c.msg << std::endl;
    }
    return 0;
}













