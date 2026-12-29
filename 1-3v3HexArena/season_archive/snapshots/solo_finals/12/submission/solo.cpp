// p12 solo bot
#include "hexarena.hpp"
#include <iostream>
#include <string>
#include <vector>
#include <cstdio>

using namespace hexarena;

static Config cfg;
static NavGrid nav;
static Loadout los[6];
static UnitObs u[6];
static i64 px[6], py[6], vx[6], vy[6];
static bool hadPrev[6];
static int slotTeam = 0;
static i64 T = 0;
static i64 lockUntil = -1;      // weapon lock (local) after submitting an attack
static i64 skillLockUntil = -1;
static i64 defLockUntil = -1;
static i64 moveLockUntil = -1;
static i64 ultLockUntil = -1;
static int retreating = 0;
static i64 holdUntil = -1; static int holdAct = 0, holdW = 0;
static int hpOn = 0, spOn = 0;
static i64 zoneOwner = -1, zoneProg = 0, myScore = 0, oppScore = 0;
static std::vector<ProjObs> projs;

static i64 bodyRad(int b) { return b == BODY_LARGE ? 1500 : (b == BODY_MEDIUM ? 1000 : 600); }
static i64 rad(int i) { return bodyRad(los[i].body); }
static i64 dist(i64 x0, i64 y0, i64 x1, i64 y1) { return isqrt((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0)); }
static i64 dU(int a, int b) { return dist(u[a].x, u[a].y, u[b].x, u[b].y); }
static bool alive(int i) { return u[i].alive && (i < 3 || u[i].visible); }
static bool wallBlocked(i64 x0, i64 y0, i64 x1, i64 y1, i64 r) { return NavGrid::segment_hits_wall(cfg, x0, y0, x1, y1, r); }

static Loadout chooseLoadout(int slot) {
    if (slot == 0) return Loadout{BODY_LARGE, WEP_BLADE, WEP_BLADE, MOVE_DASH, DEF_GROWTH, ULT_DEATH, true};
    if (slot == 1) return Loadout{BODY_LARGE, WEP_BLADE, WEP_BLADE, MOVE_DASH, DEF_GROWTH, ULT_DEATH, true};
    return Loadout{BODY_LARGE, WEP_STAFF, WEP_ENERGY, MOVE_DASH, DEF_SHIELD, ULT_BLESS, true};
}

static void predictPos(int i, i64 ticks, i64& ox, i64& oy) {
    ox = u[i].x + vx[i] * ticks;
    oy = u[i].y + vy[i] * ticks;
}

// lead aim for a projectile of speed spd, fired at T+3 from me
static i64 aimProj(int tg, i64 spd, i64& outDist) {
    i64 tx, ty;
    i64 k = 0;
    for (int it = 0; it < 4; ++it) {
        predictPos(tg, 3 + k, tx, ty);
        i64 d = dist(u[0].x, u[0].y, tx, ty);
        k = d / spd;
        if (k > 40) k = 40;
    }
    predictPos(tg, 3 + k, tx, ty);
    outDist = dist(u[0].x, u[0].y, tx, ty);
    return atan2_mdeg(ty - u[0].y, tx - u[0].x);
}

static i64 navDir(i64 tx, i64 ty) {
    return nav.find_next_dir(cfg, u[0].x, u[0].y, tx, ty, rad(0) + 200, true);
}

struct Out { i64 a = 0, b = 0, c = 0; };

static bool weaponReady(bool sub) {
    if (T < lockUntil) return false;
    if (u[0].windup_t > 0 || u[0].laser_t > 0 || u[0].stun_t > 0) return false;
    i64 cd = sub ? u[0].cd_sub : u[0].cd_main;
    return cd <= 3 && u[0].cd_gcd <= 3 && u[0].recovery_t <= 3;
}

static bool tryWeapon(int w, bool sub, Out& o) {
    if (!weaponReady(sub)) return false;
    int act = sub ? ACT_SECONDARY : ACT_PRIMARY;
    if (w == WEP_STAFF) {
        // heal ally with biggest deficit
        int best = -1; i64 bestDef = 0;
        for (int i = 0; i < 3; ++i) {
            if (!u[i].alive) continue;
            if (i > 0 && dU(0, i) > 39000) continue;
            i64 heal = 800 + u[i].max_hp / 10;
            i64 def = u[i].max_hp - u[i].hp;
            if (def >= heal * 8 / 10 && def > bestDef) { bestDef = def; best = i; }
        }
        if (best >= 0) { o.a = act; o.b = best; o.c = 0; lockUntil = T + 4; return true; }
        return false;
    }
    if (w == WEP_ENERGY) {
        int best = -1; i64 bestScore = (i64)4e18; i64 bestDir = 0;
        for (int i = 3; i < 6; ++i) {
            if (!alive(i)) continue;
            if (u[i].invuln_t > 3) continue;
            i64 d; i64 dir = aimProj(i, 2000, d);
            if (d > 49000 + rad(i)) continue;
            if (wallBlocked(u[0].x, u[0].y, u[i].x, u[i].y, 500)) continue;
            // avoid shooting into front deflect
            if (u[i].deflect_t > 0 && iabs(angle_diff_mdeg(u[i].deflect_dir, norm_mdeg(dir + 180000))) < 75000) continue;
            i64 sc = d + u[i].hp * 2 - (i64)u[i].bounty * 1000;
            if (sc < bestScore) { bestScore = sc; best = i; bestDir = dir; }
        }
        if (best >= 0) { o.a = act; o.b = bestDir; o.c = 0; lockUntil = T + 4; return true; }
        return false;
    }
    if (w == WEP_BLADE) {
        int best = -1; i64 bestScore = (i64)4e18; i64 bestDir = 0;
        for (int i = 3; i < 6; ++i) {
            if (!alive(i)) continue;
            if (u[i].invuln_t > 6) continue;
            i64 tx, ty; predictPos(i, 7, tx, ty);
            i64 d = dist(u[0].x, u[0].y, tx, ty);
            i64 d0 = dU(0, i);
            i64 reach = 6000 + rad(i) - 300;
            if (d > reach || d0 > reach + 1500) continue;
            i64 sc = u[i].hp;
            if (sc < bestScore) { bestScore = sc; best = i; bestDir = atan2_mdeg(ty - u[0].y, tx - u[0].x); }
        }
        if (best >= 0) { o.a = act; o.b = bestDir; o.c = 0; lockUntil = T + 8; holdUntil = T + 4; holdAct = act; holdW = w; return true; }
        return false;
    }
    if (w == WEP_SNIPER) {
        int best = -1; i64 bestScore = (i64)4e18; i64 bestDir = 0;
        for (int i = 3; i < 6; ++i) {
            if (!alive(i)) continue;
            if (u[i].invuln_t > 10) continue;
            i64 d0 = dU(0, i);
            if (d0 > 72000 || d0 < 9000) continue;
            if (wallBlocked(u[0].x, u[0].y, u[i].x, u[i].y, 400)) continue;
            i64 sc = d0 / 2 + u[i].hp * 3 - (i64)u[i].bounty * 1500;
            if (u[i].deflect_t > 0) sc += 100000;
            if (sc < bestScore) { bestScore = sc; best = i; bestDir = atan2_mdeg(u[i].y - u[0].y, u[i].x - u[0].x); }
        }
        if (best >= 0) { o.a = act; o.b = bestDir; o.c = 0; lockUntil = T + 22; holdUntil = T + 4; holdAct = act; holdW = w; return true; }
        return false;
    }
    return false;
}

static i64 sniperAim(i64 remFire, int& tgOut) {
    // choose target closest to current facing
    int best = -1; i64 bestDiff = (i64)4e18;
    for (int i = 3; i < 6; ++i) {
        if (!alive(i)) continue;
        i64 dd = dU(0, i);
        if (dd > 85000) continue;
        i64 diff = iabs(angle_diff_mdeg(u[0].dir, atan2_mdeg(u[i].y - u[0].y, u[i].x - u[0].x)));
        i64 sc = diff * 2 + dd / 4;
        if (sc < bestDiff) { bestDiff = sc; best = i; }
    }
    tgOut = best;
    if (best < 0) return u[0].dir;
    i64 k = 0, tx, ty;
    for (int it = 0; it < 3; ++it) {
        predictPos(best, imax(0, remFire) + k, tx, ty);
        k = dist(u[0].x, u[0].y, tx, ty) / 5000;
    }
    predictPos(best, imax(0, remFire) + k, tx, ty);
    return atan2_mdeg(ty - u[0].y, tx - u[0].x);
}
static i64 sniperFollowUntil = -1;

int main() {
    std::ios::sync_with_stdio(false);
    std::string magic;
    i64 ver = 0;
    if (!(std::cin >> magic >> ver)) return 0;
    std::cin >> cfg.steps >> cfg.hex_r >> cfg.hex_h >> cfg.spawn_r >> cfg.zone_x >> cfg.zone_y >> cfg.zone_r >> cfg.hp_item_x >> cfg.sp_item_x >> cfg.item_r;
    int team_idx = 0, slot_in_team = 0;
    i64 step_ms = 0, first_ms = 0;
    std::cin >> team_idx >> slot_in_team >> step_ms >> first_ms;
    slotTeam = slot_in_team;
    size_t n_walls = 0, n_waters = 0;
    std::cin >> n_walls >> n_waters;
    cfg.walls.resize(n_walls);
    cfg.waters.resize(n_waters);
    for (size_t i = 0; i < n_walls; ++i) std::cin >> cfg.walls[i].x0 >> cfg.walls[i].y0 >> cfg.walls[i].x1 >> cfg.walls[i].y1;
    for (size_t i = 0; i < n_waters; ++i) std::cin >> cfg.waters[i].x0 >> cfg.waters[i].y0 >> cfg.waters[i].x1 >> cfg.waters[i].y1;
    nav.build(cfg);

    i64 round_idx = 0, prev_my = -1, prev_opp = -1;
    std::cin >> round_idx >> prev_my >> prev_opp;
    Loadout prev_los[6]{};
    for (int i = 0; i < 6; ++i) std::cin >> prev_los[i].body >> prev_los[i].main_w >> prev_los[i].sub_w >> prev_los[i].move_s >> prev_los[i].def_s >> prev_los[i].ult_s;

    Loadout want = chooseLoadout(slot_in_team);
    std::cout << want.body << ' ' << want.main_w << ' ' << want.sub_w << ' ' << want.move_s << ' ' << want.def_s << ' ' << want.ult_s << std::endl;

    Loadout base[6]{};
    for (int i = 0; i < 6; ++i) std::cin >> base[i].body >> base[i].main_w >> base[i].sub_w >> base[i].move_s >> base[i].def_s >> base[i].ult_s;
    std::cout << 0 << std::endl;
    i64 tm[3]{};
    std::cin >> tm[0] >> tm[1] >> tm[2];
    // keep base if it equals desired; otherwise request desired
    Loadout req = base[0];
    if (!(base[0] == want)) req = want;
    std::cout << req.body << ' ' << req.main_w << ' ' << req.sub_w << ' ' << req.move_s << ' ' << req.def_s << ' ' << req.ult_s << std::endl;
    for (int i = 0; i < 6; ++i) std::cin >> los[i].body >> los[i].main_w >> los[i].sub_w >> los[i].move_s >> los[i].def_s >> los[i].ult_s;

    i64 left, hpT, spT;
    size_t n_projs;
    while (std::cin >> T >> left >> myScore >> oppScore >> zoneOwner >> zoneProg >> hpOn >> hpT >> spOn >> spT >> n_projs) {
        for (int i = 0; i < 6; ++i) {
            std::cin >> u[i].vis_slot >> u[i].team >> u[i].visible >> u[i].alive >> u[i].x >> u[i].y >> u[i].dir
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
        projs.assign(n_projs, ProjObs{});
        for (size_t i = 0; i < n_projs; ++i)
            std::cin >> projs[i].kind >> projs[i].team >> projs[i].x >> projs[i].y >> projs[i].vx >> projs[i].vy >> projs[i].radius >> projs[i].target_slot;

        // velocity estimates
        for (int i = 0; i < 6; ++i) {
            bool ok = u[i].alive && (i < 3 || u[i].visible);
            if (ok && hadPrev[i]) {
                i64 dx = u[i].x - px[i], dy = u[i].y - py[i];
                if (iabs(dx) + iabs(dy) > 3000) { dx = 0; dy = 0; }
                vx[i] = (vx[i] + dx) / 2; vy[i] = (vy[i] + dy) / 2;
            } else { vx[i] = vy[i] = 0; }
            hadPrev[i] = ok;
            px[i] = u[i].x; py[i] = u[i].y;
        }

        Out o;
        const Loadout& me = los[0];
        const i64 zx = cfg.zone_x, zy = cfg.zone_y;
        bool decided = false;

        if (!u[0].alive || u[0].stun_t > 3) {
            std::cout << "0 0 0 0 0\n" << std::flush;
            continue;
        }

        // nearest enemy
        int ne = -1; i64 neD = (i64)4e18;
        int nEnemiesNear = 0;
        for (int i = 3; i < 6; ++i) if (alive(i)) {
            i64 d = dU(0, i);
            if (d < neD) { neD = d; ne = i; }
            if (d < 30000) nEnemiesNear++;
        }
        i64 hpPct = u[0].hp * 100 / imax(1, u[0].max_hp);
        bool inSpawn = dist(u[0].x, u[0].y, 0, -86600) < cfg.spawn_r - 2000;

        // retreat state
        bool hasHealer = false;
        for (int i = 1; i < 3; ++i) if (u[i].alive && (los[i].main_w == WEP_STAFF || los[i].sub_w == WEP_STAFF) && dU(0, i) < 35000) hasHealer = true;
        if (!retreating && hpPct < (hasHealer ? 22 : 30) && nEnemiesNear > 0) retreating = 1;
        if (retreating && (hpPct > 85 || (hpPct > 60 && nEnemiesNear == 0))) retreating = 0;

        // channel windups: keep tracking target with blade
        if (u[0].windup_t > 0) {
            int k = u[0].windup_kind;
            if ((k == 1 || k == 2) && ne >= 0) {
                i64 tx, ty; predictPos(ne, 3, tx, ty);
                o.a = (k == 1) ? ACT_PRIMARY : ACT_SECONDARY; o.b = atan2_mdeg(ty - u[0].y, tx - u[0].x);
                decided = true;
            } else if (k == 3 || k == 4) {
                int tg; i64 aim = sniperAim(u[0].windup_t, tg);
                o.a = (k == 3) ? ACT_PRIMARY : ACT_SECONDARY; o.b = aim; o.c = 0;
                if (k == 3 && u[0].double_ready_t > 0) sniperFollowUntil = T + u[0].windup_t + 9;
                decided = true;
            } else {
                o.a = ACT_NONE; decided = true;
            }
        } else if (T < sniperFollowUntil || u[0].double_fire_cd > 0) {
            int tg; i64 aim = sniperAim(3, tg);
            o.a = ACT_PRIMARY; o.b = aim; o.c = 0; decided = true;
        } else if (T < holdUntil) {
            int tg; i64 aim = (holdW == WEP_SNIPER) ? sniperAim(16, tg) : u[0].dir;
            if (holdW == WEP_BLADE && ne >= 0) { i64 tx, ty; predictPos(ne, 6, tx, ty); aim = atan2_mdeg(ty - u[0].y, tx - u[0].x); }
            o.a = holdAct; o.b = aim; o.c = 0; decided = true;
        }

        // DODGE sniper / energy projectiles
        if (!decided && u[0].recovery_t <= 3 && u[0].dash_t == 0) {
            i64 myR = rad(0);
            i64 spd = (me.body == BODY_LARGE ? 400 : me.body == BODY_MEDIUM ? 500 : 750);
            i64 bestW = 0; i64 dodgeDir = 0; bool useDash = false;
            for (int e = 3; e < 6; ++e) {
                if (!alive(e)) continue;
                bool lw = (u[e].windup_t > 0 && u[e].windup_kind == 6);
                bool lf = u[e].laser_t > 0;
                if (!lw && !lf) continue;
                i64 ld = lw ? u[e].windup_arg0 : u[e].dir;
                i64 dx = u[0].x - u[e].x, dy = u[0].y - u[e].y;
                i64 along = (dx * cos_mdeg(ld) + dy * sin_mdeg(ld)) / 10000;
                i64 perp = (-dx * sin_mdeg(ld) + dy * cos_mdeg(ld)) / 10000;
                if (along < -myR || along > 141000) continue;
                if (iabs(perp) > 4000 + myR + 1500) continue;
                bestW = 10;
                dodgeDir = norm_mdeg(ld + (perp >= 0 ? 90000 : 270000));
                useDash = (me.move_s == MOVE_DASH && u[0].cd_move <= 3 && lf);
            }
            for (auto& p : projs) {
                if (p.team == u[0].team) continue;
                if (p.kind == 3) continue;
                i64 rx = u[0].x - p.x, ry = u[0].y - p.y;
                i64 vv = p.vx * p.vx + p.vy * p.vy;
                if (vv == 0) continue;
                i64 dot = rx * p.vx + ry * p.vy;
                if (dot <= 0) continue;
                i64 tstar = dot / vv;
                if (tstar > 30) continue;
                i64 vlen = isqrt(vv);
                i64 cross = (p.vx * ry - p.vy * rx) / vlen;  // signed perpendicular miss
                i64 need = myR + p.radius + 250 - iabs(cross);
                if (need <= 0) continue;
                i64 w = (p.kind == 0) ? 1 : 4;
                i64 react = tstar - 3;
                if (react <= 0) continue;
                bool canWalk = react * spd >= need;
                bool canDash = (me.move_s == MOVE_DASH && u[0].cd_move <= 3 && p.kind != 0 && react * 1500 >= need);
                if (!canWalk && !canDash) continue;
                if (w > bestW) {
                    bestW = w;
                    i64 vdir = atan2_mdeg(p.vy, p.vx);
                    dodgeDir = norm_mdeg(vdir + (cross >= 0 ? 90000 : 270000));
                    useDash = !canWalk;
                }
            }
            // sniper windups aimed at me
            if (bestW == 0) {
                for (int e = 3; e < 6; ++e) {
                    if (!alive(e)) continue;
                    if (!(u[e].windup_kind == 3 || u[e].windup_kind == 4) || u[e].windup_t <= 0) continue;
                    if (u[e].windup_t > 10) continue;
                    i64 d = dU(0, e);
                    if (d > 82000) continue;
                    i64 aim = u[e].windup_arg0;
                    i64 toMe = atan2_mdeg(u[0].y - u[e].y, u[0].x - u[e].x);
                    i64 diff = angle_diff_mdeg(toMe, aim);
                    i64 off = d * sin_mdeg(diff) / 10000;
                    if (iabs(off) > myR + 400 + 1500) continue;
                    bestW = 3;
                    dodgeDir = norm_mdeg(aim + (off >= 0 ? 90000 : 270000));
                }
            }
            if (bestW >= 3 || (bestW >= 1 && !weaponReady(false))) {
                // keep inside arena / not into wall: check
                i64 tx = u[0].x + cos_mdeg(dodgeDir) * 3000 / 10000;
                i64 ty = u[0].y + sin_mdeg(dodgeDir) * 3000 / 10000;
                if (!NavGrid::inside_hex(cfg, tx, ty, myR + 500) || NavGrid::segment_hits_obstacle(cfg, u[0].x, u[0].y, tx, ty, myR, true))
                    dodgeDir = norm_mdeg(dodgeDir + 180000);
                if (useDash) { o.a = ACT_MOVE_SKILL; o.b = dodgeDir; moveLockUntil = T + 6; }
                else { o.a = ACT_MOVE; o.b = dodgeDir; }
                decided = true;
            }
        }

        // ULT
        if (!decided && u[0].sp >= 10000 && T >= ultLockUntil && u[0].recovery_t <= 3) {
            if (me.ult_s == ULT_DEATH) {
                int best = -1; i64 bs = (i64)4e18;
                for (int i = 3; i < 6; ++i) {
                    if (!alive(i) || u[i].ult_target_cd[1] > 0) continue;
                    i64 d = dU(0, i);
                    if (d > 70000) continue;
                    i64 ehp = u[i].hp + u[i].shield;
                    i64 sc = ehp - (ehp <= 13000 ? 20000 : 0) - u[i].bounty * 300 + d / 10;
                    if (sc < bs) { bs = sc; best = i; }
                }
                if (best >= 0) { o.a = ACT_ULT; o.b = best; decided = true; ultLockUntil = T + 25; }
            } else if (me.ult_s == ULT_BLESS) {
                i64 totDef = 0; int low = -1; i64 lowPct = 101;
                for (int i = 0; i < 3; ++i) if (u[i].alive) {
                    totDef += (u[i].max_hp - u[i].hp) * 100 / imax(1, u[i].max_hp);
                    i64 p = u[i].hp * 100 / imax(1, u[i].max_hp);
                    if (p < lowPct && (i == 0 || dU(0, i) < 58000) && u[i].ult_target_cd[3] == 0) { lowPct = p; low = i; }
                }
                if (low >= 0 && (lowPct < 35 || totDef > 120)) { o.a = ACT_ULT; o.b = low; decided = true; ultLockUntil = T + 6; }
            } else if (me.ult_s == ULT_PHANTOM) {
                int best = -1; i64 bs = (i64)4e18;
                for (int i = 3; i < 6; ++i) {
                    if (!alive(i) || u[i].ult_target_cd[2] > 0) continue;
                    i64 d = dU(0, i);
                    if (d > 55000) continue;
                    if (u[i].hp < bs) { bs = u[i].hp; best = i; }
                }
                if (best >= 0) { o.a = ACT_ULT; o.b = best; decided = true; ultLockUntil = T + 20; }
            }
        }

        // defense skill
        if (!decided && u[0].cd_def <= 3 && T >= defLockUntil && u[0].recovery_t <= 3) {
            if (me.def_s == DEF_GROWTH) {
                if (hpPct < 65 && u[0].growth_t == 0) { o.a = ACT_DEF_SKILL; o.b = 0; decided = true; defLockUntil = T + 6; }
            } else if (me.def_s == DEF_SHIELD) {
                int best = -1; i64 bp = 101;
                for (int i = 0; i < 3; ++i) if (u[i].alive && u[i].shield == 0) {
                    if (i > 0 && dU(0, i) > 15000) continue;
                    i64 p = u[i].hp * 100 / imax(1, u[i].max_hp);
                    bool threatened = false;
                    for (int e = 3; e < 6; ++e) if (alive(e) && dU(i, e) < 25000) threatened = true;
                    if (threatened && p < 60 && p < bp) { bp = p; best = i; }
                }
                if (best >= 0) { o.a = ACT_DEF_SKILL; o.b = best; decided = true; defLockUntil = T + 6; }
            }
        }

        // weapon skill
        if (!decided && u[0].cd_skill <= 3 && T >= skillLockUntil && u[0].recovery_t <= 3 && !retreating) {
            if (me.main_w == WEP_ENERGY) {
                if (ne >= 0 && neD < 42000 && u[0].cd_main > 6) { o.a = ACT_SKILL; decided = true; skillLockUntil = T + 6; }
            } else if (me.main_w == WEP_SNIPER) {
                if (ne >= 0 && neD < 70000 && u[0].cd_main <= 8 && u[0].double_ready_t == 0) { o.a = ACT_SKILL; decided = true; skillLockUntil = T + 6; }
            } else if (me.main_w == WEP_BLADE) {
                if (ne >= 0 && neD < 14000 && u[0].cd_main <= 10) { o.a = ACT_SKILL; decided = true; skillLockUntil = T + 6; }
            } else if (me.main_w == WEP_STAFF) {
                // trap at enemy predicted location
                int best = -1; int bestCnt = 0; i64 bxp = 0, byp = 0;
                for (int i = 3; i < 6; ++i) {
                    if (!alive(i) || u[i].unstop_t > 0) continue;
                    i64 tx, ty; predictPos(i, 13, tx, ty);
                    if (dist(u[0].x, u[0].y, tx, ty) > 58000) continue;
                    int cnt = 0; bool allyHit = false;
                    for (int j = 3; j < 6; ++j) if (alive(j)) {
                        i64 jx, jy; predictPos(j, 13, jx, jy);
                        if (dist(jx, jy, tx, ty) < 3200 + rad(j) - 800) cnt++;
                    }
                    for (int j = 0; j < 3; ++j) if (u[j].alive) {
                        i64 jx, jy; predictPos(j, 13, jx, jy);
                        if (dist(jx, jy, tx, ty) < 3200 + rad(j) + 2500) allyHit = true;
                    }
                    if (!allyHit && cnt > bestCnt) { bestCnt = cnt; best = i; bxp = tx; byp = ty; }
                }
                if (best >= 0) { o.a = ACT_SKILL; o.b = bxp; o.c = byp; decided = true; skillLockUntil = T + 6; }
            }
        }

        // weapons
        int mt = -1; i64 mtD = (i64)4e18;
        if (me.main_w != WEP_BLADE) {
            for (int e = 3; e < 6; ++e) {
                if (!alive(e)) continue;
                if (los[e].main_w != WEP_BLADE && los[e].sub_w != WEP_BLADE) continue;
                if (u[e].stun_t > 6) continue;
                i64 d = dU(0, e) - rad(e) - rad(0);
                if (d < mtD) { mtD = d; mt = e; }
            }
        }
        auto kiteDir = [&](int e) {
            i64 dx = u[0].x - u[e].x, dy = u[0].y - u[e].y;
            i64 dd = imax(1, isqrt(dx * dx + dy * dy));
            i64 tx = u[0].x + dx * 10000 / dd, ty = u[0].y + dy * 10000 / dd;
            // bias toward own side (down) to avoid walls/edges
            ty -= 3000;
            if (!NavGrid::inside_hex(cfg, tx, ty, rad(0) + 2000)) { tx = (tx + 0) / 2; ty = (ty - 60000) / 2; }
            return navDir(tx, ty);
        };
        if (!decided && mt >= 0 && mtD < 6500 && !retreating) {
            i64 kd = kiteDir(mt);
            if (me.move_s == MOVE_DASH && u[0].cd_move <= 3 && T >= moveLockUntil && mtD < 4000 && u[0].recovery_t <= 3) { o.a = ACT_MOVE_SKILL; o.b = kd; moveLockUntil = T + 6; }
            else { o.a = ACT_MOVE; o.b = kd; }
            decided = true;
        }
        if (!decided) {
            if (tryWeapon(me.main_w, false, o)) decided = true;
            else if (tryWeapon(me.sub_w, true, o)) decided = true;
        }
        if (!decided && mt >= 0 && mtD < 10000 && !retreating) {
            o.a = ACT_MOVE; o.b = kiteDir(mt); decided = true;
        }

        // movement
        bool sniperGoSP = true;
        for (int e = 3; e < 6; ++e) if (alive(e) && dist(u[e].x, u[e].y, cfg.sp_item_x, 0) < dist(u[0].x, u[0].y, cfg.sp_item_x, 0) - 5000) sniperGoSP = false;
        if (!decided) {
            i64 tx = zx, ty = zy;
            if (retreating) {
                if (hpOn && dist(u[0].x, u[0].y, cfg.hp_item_x, 0) < dist(u[0].x, u[0].y, 0, -86600)) { tx = cfg.hp_item_x; ty = 0; }
                else { tx = 0; ty = -86600; }
            } else {
                if (me.main_w == WEP_BLADE) {
                    // frontline: hold zone, engage enemies inside/near zone
                    tx = zx; ty = zy + 2000;
                    if (ne >= 0) {
                        i64 dz = dist(u[ne].x, u[ne].y, zx, zy);
                        if (dz < cfg.zone_r + 4000 || neD < 9000) { predictPos(ne, 5, tx, ty); }
                    }
                } else if (me.main_w != WEP_STAFF) {
                    tx = zx - 7000; ty = zy - 11000;
                    if (spOn && sniperGoSP) { tx = cfg.sp_item_x; ty = 0; }
                    if (ne >= 0 && neD < 16000) {
                        // kite away but stay near zone
                        i64 dx = u[0].x - u[ne].x, dy = u[0].y - u[ne].y;
                        i64 dd = imax(1, isqrt(dx * dx + dy * dy));
                        tx = u[0].x + dx * 8000 / dd; ty = u[0].y + dy * 8000 / dd;
                        if (dist(tx, ty, zx, zy) > 16000) { tx = (tx + zx) / 2; ty = (ty + zy) / 2; }
                    }
                } else {
                    // healer: stay behind an ally inside zone
                    tx = zx + 4000; ty = zy - 9000;
                    int f = -1;
                    if (u[0 + 1].alive && dist(u[1].x, u[1].y, zx, zy) < 26000) f = 1;
                    if (u[2].alive && (f < 0 || u[2].hp * 100 / imax(1, u[2].max_hp) < u[1].hp * 100 / imax(1, u[1].max_hp)) && dist(u[2].x, u[2].y, zx, zy) < 26000) f = 2;
                    if (f >= 0) { i64 ax = u[f].x, ay = u[f].y; tx = (ax * 2 + zx) / 3; ty = (ay * 2 + zy) / 3 - 5000; }
                }
                // grab SP item if near and free
                if (spOn && dist(u[0].x, u[0].y, cfg.sp_item_x, 0) < 25000 && nEnemiesNear == 0) { tx = cfg.sp_item_x; ty = 0; }
                if (hpOn && ((hpPct < 70 && dist(u[0].x, u[0].y, cfg.hp_item_x, 0) < 30000) || (hpPct < 45 && dist(u[0].x, u[0].y, cfg.hp_item_x, 0) < 50000))) { tx = cfg.hp_item_x; ty = 0; }
            }
            i64 d = dist(u[0].x, u[0].y, tx, ty);
            if (d < 600) { o.a = ACT_NONE; }
            else {
                i64 dir = navDir(tx, ty);
                // use movement skill
                if (T >= moveLockUntil && u[0].cd_move <= 3 && u[0].spawn_haste_t == 0 && u[0].recovery_t <= 3) {
                    if (me.move_s == MOVE_HASTE && (d > 40000 || retreating)) { o.a = ACT_MOVE_SKILL; o.b = dir; moveLockUntil = T + 6; }
                    else if (me.move_s == MOVE_DASH && ((retreating && neD < 15000) || (me.main_w == WEP_BLADE && ne >= 0 && neD < 14000 && neD > 7000 && !retreating && u[0].cd_main <= 6))) {
                        i64 ddir = retreating ? dir : atan2_mdeg(u[ne].y - u[0].y, u[ne].x - u[0].x);
                        o.a = ACT_MOVE_SKILL; o.b = ddir; moveLockUntil = T + 6;
                    }
                }
                if (o.a == ACT_NONE) { o.a = ACT_MOVE; o.b = dir; o.c = 0; }
            }
        }
        std::cout << o.a << ' ' << o.b << ' ' << o.c << " 0 0\n" << std::flush;
    }
    return 0;
}
