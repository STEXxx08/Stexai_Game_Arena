// p5 Team Apex —— HexArena 3v3 团队赛程序（三席位通用，按 SLOT_IN_TEAM 分工）
// 席位 0: 前排/突进（占区/收割）  席位 1: 狙击手（重伤压制/双重射击/死宣收割）
// 席位 2: 大体型法杖辅助（治疗/陷阱清重伤群奶加速/护盾保排/祝福救急）
// 团队版强化：动态地图锚点合法化、v3.4陷阱己方增益、MSG协作协议、护盾保carry、反风筝BP
#include "hexarena.hpp"
#include <bits/stdc++.h>
using namespace hexarena;

// ---------------- 全局 ----------------
static Config cfg;
static NavGrid nav;
static int mySlot = 0;          // SLOT_IN_TEAM (0/1/2)
static int teamIdx = 0;
static Loadout los[6];          // 最终配装（视角槽位）
static i64 radOf[6], spdOf[6];
static int mainOf[6], subOf[6], moveOf[6], defOf[6], ultOf[6], bodyOf[6];

static i64 T = 0, LEFT = 3000, MYSC = 0, OPPSC = 0, ZPROG = 0;
static int ZOWN = -1, HPON = 0, SPON = 0;
static UnitObs u[6];
static std::vector<ProjObs> projs;

// 位置历史（速度估计）
static i64 hx[6][4], hy[6][4];
static bool hinit[6] = {false,false,false,false,false,false};
static i64 vx[6], vy[6];

// 自己最近 3 刻提交的行动（pend[0]=T-2 提交,T+1 执行; pend[1]=T-1; pend[2]=本刻）
static Action pend[3];
static int snipePending = 0, bladePending = 0;
static int bladePendingKind = ACT_PRIMARY;
static i64 lastMainT = -99, lastSubT = -99;
static int retreatLock = 0;     // 撤退保持
static int fetchItem = -1;      // 全局指定的拾取道具 0=HP 1=SP
static int fetchSeat = -1;      // 全局指定拾取者（视角槽位）
static int focusEnemy = -1;

// ---------------- MSG 团队协作协议（0..255，队友下一刻可见） ----------------
// 1..3 = 集火敌方视角槽位 3..5（MSG=槽位-2）；4 = 我取 HP 道具；5 = 我取 SP 道具
// 6 = 我需要治疗；7 = 我撤退中；8 = 我大招开团
static int allyFocus[2], allyClaim[2];
static bool allyNeedHeal[2], allyRetreat[2];
static void readAllyMsg() {
    for (int a = 1; a <= 2; ++a) {
        int m = (int)u[a].msg;
        allyFocus[a-1] = (m >= 1 && m <= 3) ? m + 2 : -1;
        allyClaim[a-1] = (m == 4) ? 0 : (m == 5) ? 1 : -1;
        allyNeedHeal[a-1] = (m == 6);
        allyRetreat[a-1] = (m == 7);
    }
}
static i64 myMsg(i64 act) {
    if (!u[0].alive) return 0;
    if (retreatLock > 0) return 7;
    if (fetchItem >= 0 && fetchSeat == 0) return fetchItem == 1 ? 5 : 4;
    if (u[0].hp * 100 / imax(1LL, u[0].max_hp) < 32) return 6;
    if (act == ACT_ULT) return 8;
    if (focusEnemy >= 3) return focusEnemy - 2;
    return 0;
}
// 敌方阵容构成（握手后统计，反风筝用）
static int enSniperCnt = 0, enBladeCnt = 0, enStaffCnt = 0, enRangedHeavy = 0;

static inline i64 dist2(i64 ax, i64 ay, i64 bx, i64 by) { i64 dx=ax-bx, dy=ay-by; return dx*dx+dy*dy; }
static inline i64 dist(i64 ax, i64 ay, i64 bx, i64 by) { return isqrt(dist2(ax,ay,bx,by)); }
static inline i64 du(int a, int b) { return dist(u[a].x,u[a].y,u[b].x,u[b].y); }
static inline bool enemyAlive(int i) { return i>=3 && i<6 && u[i].alive && u[i].visible; }
static inline i64 zoneReach(int i) { return cfg.zone_r + radOf[i] - 100; }
static inline bool inZone(int i) { return dist2(u[i].x,u[i].y,cfg.zone_x,cfg.zone_y) <= zoneReach(i)*zoneReach(i); }
static inline bool inSpawnOwn(int i) { return dist2(u[i].x,u[i].y,0,-cfg.hex_h) <= cfg.spawn_r*cfg.spawn_r; }
static inline i64 effHp(int i) { return u[i].hp + u[i].shield; }
static i64 reachBlade(int e);

// 预测位置（按当前速度外推 k 刻）
static void predPos(int i, i64 k, i64& px, i64& py) {
    px = u[i].x + vx[i]*k; py = u[i].y + vy[i]*k;
    px = iclamp(px, -98000, 98000); py = iclamp(py, -85000, 85000);
}
static bool losClear(i64 x0, i64 y0, i64 x1, i64 y1, i64 rad) {
    return !NavGrid::segment_hits_wall(cfg, x0, y0, x1, y1, rad);
}
static bool pointInWater(i64 x, i64 y, i64 rad) {
    for (auto& w : cfg.waters)
        if (x >= w.x0-rad && x <= w.x1+rad && y >= w.y0-rad && y <= w.y1+rad) return true;
    return false;
}
static bool pointInWall(i64 x, i64 y, i64 rad) {
    for (auto& w : cfg.walls)
        if (x >= w.x0-rad && x <= w.x1+rad && y >= w.y0-rad && y <= w.y1+rad) return true;
    return false;
}
static bool pointLegal(i64 x, i64 y, i64 rad) {
    if (!NavGrid::inside_hex(cfg, x, y, rad)) return false;
    return !pointInWall(x,y,rad) && !pointInWater(x,y,rad);
}
// 道具坐标动态化：由握手 cfg 读取，不写死原图
static i64 itemY(i64 ix) { return ix == cfg.sp_item_x ? cfg.sp_item_y : cfg.hp_item_y; }
// 合法锚点缓存（地图静态，开局后计算一次）：非法则螺旋搜索最近合法点，优先区内
static i64 anchX[3], anchY[3];
static bool anchInit = false;
static void legalPoint(i64 bx, i64 by, i64 rad, i64& ox, i64& oy) {
    if (pointLegal(bx, by, rad)) { ox = bx; oy = by; return; }
    i64 bestD = 0x7fffffffffffLL; ox = bx; oy = by;
    for (int ring = 1; ring <= 10; ++ring) {
        i64 r = ring * 1500;
        for (int k = 0; k < 16; ++k) {
            i64 ang = k * 22500;
            i64 nx = bx + r * cos_mdeg(ang) / TRIG_SCALE;
            i64 ny = by + r * sin_mdeg(ang) / TRIG_SCALE;
            if (!pointLegal(nx, ny, rad)) continue;
            i64 zd = dist(nx, ny, cfg.zone_x, cfg.zone_y);
            i64 sc = dist(nx, ny, bx, by) + (zd > cfg.zone_r ? 6000 : 0);
            if (sc < bestD) { bestD = sc; ox = nx; oy = ny; }
        }
        if (bestD < 0x7fffffffffffLL) break;
    }
}
static void initAnchors() {
    if (anchInit) return;
    anchInit = true;
    const i64 bx[3] = { cfg.zone_x, cfg.zone_x - 9000, cfg.zone_x + 6000 };
    const i64 by[3] = { 4000, -3500, -9500 };
    for (int s = 0; s < 3; ++s) {
        i64 rad = (s == mySlot) ? radOf[0] : 1500;
        legalPoint(bx[s], by[s], rad, anchX[s], anchY[s]);
    }
}

// ---------------- 输出 ----------------
static i64 outAct = 0, outA0 = 0, outA1 = 0, outA2 = 0, outMsg = 0;
static void emit(i64 act, i64 a0, i64 a1, i64 a2 = 0, i64 msg = 0) {
    outAct = act; outA0 = a0; outA1 = a1; outA2 = a2; outMsg = msg;
    if (act == ACT_PRIMARY) lastMainT = T;
    if (act == ACT_SECONDARY) lastSubT = T;
}
static void emitMoveDir(i64 dir, i64 wantDist) {
    i64 spd = spdOf[0];
    i64 pct = 100;
    if (u[0].spawn_haste_t > 0) pct += 50;
    if (u[0].haste_t > 0) pct += 50;
    if (u[0].phantom_t > 0) pct += 50;
    if (u[0].deflect_t > 0) pct = pct / 2;
    if (u[0].slow_t > 0) pct = pct * 75 / 100;
    spd = spd * pct / 100;
    i64 permille = 1000;
    if (wantDist >= 0 && wantDist < spd) permille = iclamp(wantDist * 1000 / imax(1LL, spd), 1, 1000);
    emit(ACT_MOVE, norm_mdeg(dir), permille);
}
// 走向目标（导航绕墙绕水）
static void moveTo(i64 tx, i64 ty, bool stopShort = true) {
    i64 d = dist(u[0].x, u[0].y, tx, ty);
    i64 dir = nav.find_next_dir(cfg, u[0].x, u[0].y, tx, ty, radOf[0], true);
    emitMoveDir(dir, stopShort ? d : -1);
}
static void faceDir(i64 dir) { // 微移动转向（防背刺）
    emit(ACT_MOVE, norm_mdeg(dir), 1);
}

// ---------------- 预判辅助 ----------------
static inline i64 cdExec(i64 cdObs) { return imax(0LL, cdObs - 3); }
static bool pendHas(int kind) { return pend[0].kind == kind || pend[1].kind == kind; }
// 队列中尚未执行的行动是否会阻塞 T+3 刻的新行动
static bool pendBlock() {
    if (pendHas(ACT_PRIMARY) || pendHas(ACT_SECONDARY)) return true; // 武器→GCD/后摇/前摇
    for (int i = 0; i < 2; ++i) {
        if (pend[i].kind == ACT_MOVE_SKILL && moveOf[0] == MOVE_DASH) return true;
        if (pend[i].kind == ACT_ULT && ultOf[0] != ULT_BLESS) return true;
        if (pend[i].kind == ACT_SKILL && mainOf[0] == WEP_STAFF) return true; // 陷阱前摇
    }
    return false;
}
static bool mainReady() {
    return cdExec(u[0].cd_main) == 0 && cdExec(u[0].cd_gcd) == 0 && !pendBlock()
        && u[0].windup_t == 0 && snipePending == 0 && bladePending == 0 && T - lastMainT >= 4;
}
static bool subReady() {
    return cdExec(u[0].cd_sub) == 0 && cdExec(u[0].cd_gcd) == 0 && !pendBlock()
        && u[0].windup_t == 0 && snipePending == 0 && bladePending == 0 && T - lastSubT >= 4;
}
static bool canActNow() {
    return u[0].alive && cdExec(u[0].stun_t) == 0 && cdExec(u[0].recovery_t) == 0
        && cdExec(u[0].dash_t) == 0 && u[0].laser_t == 0 && !pendBlock();
}
static int absOfView(int v) {
    if (v == 0) return teamIdx * 3 + mySlot;
    if (v <= 2) {
        int mates[2], nm = 0;
        for (int s = 0; s < 3; ++s) if (s != mySlot) mates[nm++] = teamIdx * 3 + s;
        return mates[v - 1];
    }
    return (teamIdx == 0 ? 3 : 0) + (v - 3);
}
static int viewOfAbs(int a) {
    for (int v = 0; v < 6; ++v) if (absOfView(v) == a) return v;
    return -1;
}

// 瞄准提前量
static i64 aimLead(int tgt, i64 sx, i64 sy, i64 fireDelay, i64 speed, i64& aimX, i64& aimY) {
    i64 px, py; predPos(tgt, fireDelay, px, py);
    for (int it = 0; it < 3; ++it) {
        i64 d = dist(sx, sy, px, py);
        i64 flight = d / imax(1LL, speed);
        predPos(tgt, fireDelay + flight, px, py);
    }
    aimX = px; aimY = py;
    return atan2_mdeg(py - sy, px - sx);
}

// ---------------- 全局态势 ----------------
static int zoneCnt[2];
static int nearestBladeEnemy; static i64 nearestBladeD;
static int nearestEnemy; static i64 nearestEnemyD;
static bool sniperAimingMe; static int sniperAimer;
static bool phantomAimingMe; static int phantomAimer;
static bool deathMarkMe;
static bool trapNearMe; static i64 trapX, trapY; static i64 trapT;
static bool bulletIncoming; static i64 bulletDir;

static void computeSituation() {
    readAllyMsg();
    zoneCnt[0] = zoneCnt[1] = 0;
    for (int i = 0; i < 6; ++i) if (u[i].alive && inZone(i)) zoneCnt[i < 3 ? 0 : 1]++;
    nearestBladeEnemy = -1; nearestBladeD = 999999;
    nearestEnemy = -1; nearestEnemyD = 999999;
    sniperAimingMe = false; sniperAimer = -1;
    phantomAimingMe = false; phantomAimer = -1;
    deathMarkMe = false; trapNearMe = false; bulletIncoming = false;
    for (int e = 3; e < 6; ++e) {
        if (!enemyAlive(e)) continue;
        i64 d = du(0, e);
        if (d < nearestEnemyD) { nearestEnemyD = d; nearestEnemy = e; }
        if (mainOf[e] == WEP_BLADE && d < nearestBladeD) { nearestBladeD = d; nearestBladeEnemy = e; }
        if (u[e].windup_t > 0) {
            if (u[e].windup_kind == 3 || u[e].windup_kind == 4) {
                i64 angToMe = atan2_mdeg(u[0].y - u[e].y, u[0].x - u[e].x);
                if (iabs(angle_diff_mdeg(u[e].windup_arg0, angToMe)) <= 8000 && d < 82000) {
                    sniperAimingMe = true; sniperAimer = e;
                }
            } else if (u[e].windup_kind == 8 && u[e].windup_arg0 == 0) {
                phantomAimingMe = true; phantomAimer = e;
            } else if (u[e].windup_kind == 5) {
                i64 tx = u[e].windup_arg0, ty = u[e].windup_arg1;
                if (dist(u[0].x, u[0].y, tx, ty) <= 3200 + radOf[0] + 800) {
                    trapNearMe = true; trapX = tx; trapY = ty; trapT = u[e].windup_t;
                }
            }
        }
    }
    for (auto& p : projs) {
        if (p.team == u[0].team) continue;
        if (p.kind == 3 && p.target_slot == 0) deathMarkMe = true;
        if (p.kind == 0 || p.kind == 1 || p.kind == 2) {
            i64 dx = u[0].x - p.x, dy = u[0].y - p.y;
            i64 d = isqrt(dx*dx + dy*dy);
            if (d < 30000) {
                i64 spd = isqrt(p.vx*p.vx + p.vy*p.vy);
                if (spd > 0) {
                    i64 dot = dx*p.vx + dy*p.vy;
                    if (dot > 0) {
                        i64 cross = iabs(dx*p.vy - dy*p.vx);
                        if (cross / imax(1LL,spd) <= radOf[0] + p.radius + 1200 && dot / imax(1LL,spd) < 30) {
                            bulletIncoming = true; bulletDir = atan2_mdeg(-p.vy, -p.vx);
                        }
                    }
                }
            }
        }
    }
    // 焦点目标（三席位一致）
    focusEnemy = -1; i64 best = 0x7fffffffffffLL;
    for (int e = 3; e < 6; ++e) {
        if (!enemyAlive(e)) continue;
        i64 sc = effHp(e);
        if (inZone(e)) sc -= 6000;
        sc -= u[e].bounty * 1500;
        if (u[e].hp <= 4000) sc -= 25000;
        if (mainOf[e] == WEP_STAFF) sc -= 2500;
        if (mainOf[e] == WEP_SNIPER) sc -= 9000; // 优先压制敌方狙击（主要威胁）
        if (allyFocus[0] == e || allyFocus[1] == e) sc -= 12000; // 队友集火建议
        if (sc < best) { best = sc; focusEnemy = e; }
    }
    // 道具拾取指派（仅用公开位置，三席位一致；绝对槽位承诺防止振荡）
    static int commitItem = -1, commitSeatAbs = -1;
    if (commitItem >= 0) {
        bool on = commitItem == 1 ? SPON : HPON;
        int pv = viewOfAbs(commitSeatAbs);
        if (!on || pv < 0 || !u[pv].alive) { commitItem = -1; commitSeatAbs = -1; }
        else {
            i64 ix = commitItem == 1 ? cfg.sp_item_x : cfg.hp_item_x;
            i64 ourD = dist(u[pv].x, u[pv].y, ix, itemY(ix));
            i64 enD = 0x7fffffffffffLL;
            for (int e = 3; e < 6; ++e) if (enemyAlive(e)) enD = imin(enD, dist(u[e].x, u[e].y, ix, itemY(ix)));
            if (enD + 14000 < ourD) { commitItem = -1; commitSeatAbs = -1; } // 明显抢不过才放弃
        }
    }
    fetchItem = -1; fetchSeat = -1;
    if (commitItem < 0) {
        for (int k = 1; k >= 0; --k) { // SP 优先
            bool on = k == 1 ? SPON : HPON;
            if (!on) continue;
            i64 ix = k == 1 ? cfg.sp_item_x : cfg.hp_item_x;
            int bestA = -1; i64 bestAD = 0x7fffffffffffLL;
            for (int a = 0; a < 3; ++a) {
                if (!u[a].alive) continue;
                i64 d = dist(u[a].x, u[a].y, ix, itemY(ix));
                if (d < bestAD) { bestAD = d; bestA = a; }
            }
            i64 bestED = 0x7fffffffffffLL;
            for (int e = 3; e < 6; ++e) if (enemyAlive(e)) bestED = imin(bestED, dist(u[e].x, u[e].y, ix, itemY(ix)));
            if (bestA < 0) continue;
            bool winRace = bestED == 0x7fffffffffffLL || bestAD <= bestED + 8000;
            bool zoneOk = (zoneCnt[0] >= zoneCnt[1]) || T < 900 || k == 1; // SP大招经济优先抢
            if (winRace && zoneOk) {
                int picker = bestA;
                if (picker == 0 && zoneCnt[1] > 0) {
                    for (int a = 1; a < 3; ++a) {
                        if (!u[a].alive) continue;
                        if (dist(u[a].x, u[a].y, ix, itemY(ix)) < bestAD + 9000) { picker = a; break; }
                    }
                }
                commitItem = k; commitSeatAbs = absOfView(picker);
                break;
            }
        }
    }
    // 队友道具声明优先（尊重承诺防振荡，抢不过则不覆盖）
    for (int a = 1; a <= 2; ++a) {
        int ck = allyClaim[a-1];
        if (ck < 0 || !u[a].alive) continue;
        bool on = ck == 1 ? SPON : HPON;
        if (!on) continue;
        if (commitItem == ck && commitSeatAbs == absOfView(a)) continue;
        i64 ix = ck == 1 ? cfg.sp_item_x : cfg.hp_item_x;
        i64 ourD = dist(u[a].x, u[a].y, ix, itemY(ix));
        i64 enD = 0x7fffffffffffLL;
        for (int e = 3; e < 6; ++e) if (enemyAlive(e)) enD = imin(enD, dist(u[e].x, u[e].y, ix, itemY(ix)));
        if (enD + 10000 < ourD) continue;
        commitItem = ck; commitSeatAbs = absOfView(a);
    }
    if (commitItem >= 0) { fetchItem = commitItem; fetchSeat = viewOfAbs(commitSeatAbs); }
}

// ---------------- 移动/站位 ----------------
static i64 anchorX(int seat) { initAnchors(); return anchX[seat]; }
static i64 anchorY(int seat) { initAnchors(); return anchY[seat]; }
static void retreatMove() {
    // 重伤直奔出生点；否则撤到己方区缘（治疗可及），避免长途往返丢区
    i64 hpFrac = u[0].hp * 100 / imax(1LL, u[0].max_hp);
    i64 tx, ty;
    if (hpFrac < 12) { tx = 0; ty = -cfg.hex_h; }
    else { legalPoint(cfg.zone_x, -24000, radOf[0], tx, ty); }
    if (nearestEnemy >= 0 && nearestEnemyD < 16000) {
        i64 away = atan2_mdeg(u[0].y - u[nearestEnemy].y, u[0].x - u[nearestEnemy].x);
        i64 toT = atan2_mdeg(ty - u[0].y, tx - u[0].x);
        i64 d1 = norm_mdeg(away + 90000), d2 = norm_mdeg(away - 90000);
        i64 dir = iabs(angle_diff_mdeg(d1, toT)) <= iabs(angle_diff_mdeg(d2, toT)) ? d1 : d2;
        emitMoveDir(dir, -1);
    } else {
        moveTo(tx, ty);
    }
}
static void kiteMove(int threat) {
    i64 away = atan2_mdeg(u[0].y - u[threat].y, u[0].x - u[threat].x);
    i64 bestDir = norm_mdeg(away + 80000); i64 bestScore = -0x7fffffffffffLL;
    // ±80°/±100°：既拉开距离又不正背对敌人（背刺扇形 ±60°）
    static const i64 offs[4] = {80000, -80000, 100000, -100000};
    for (int k = 0; k < 4; ++k) {
        i64 dir = norm_mdeg(away + offs[k]);
        i64 nx = u[0].x + spdOf[0] * 6 * cos_mdeg(dir) / TRIG_SCALE;
        i64 ny = u[0].y + spdOf[0] * 6 * sin_mdeg(dir) / TRIG_SCALE;
        if (!pointLegal(nx, ny, radOf[0])) continue;
        i64 dThreat = dist(nx, ny, u[threat].x, u[threat].y);
        i64 dZone = dist(nx, ny, cfg.zone_x, cfg.zone_y);
        i64 sc = dThreat - imax(0LL, dZone - 14000) * 3;
        if (sc > bestScore) { bestScore = sc; bestDir = dir; }
    }
    emitMoveDir(bestDir, -1);
}

// ---------------- 大招 ----------------
static bool tryUlt() {
    if (u[0].sp < cfg.sp_max) return false;
    int ult = ultOf[0];
    if (ult == ULT_PHANTOM) {
        int best = -1; i64 bestSc = 0x7fffffffffffLL;
        for (int e = 3; e < 6; ++e) {
            if (!enemyAlive(e)) continue;
            if (u[e].ult_target_cd[2] > 0) continue;
            if (du(0, e) > 58000) continue;
            i64 sc = effHp(e);
            if (mainOf[e] == WEP_STAFF || mainOf[e] == WEP_SNIPER) sc -= 6000;
            if (inZone(e)) sc -= 4000;
            if (u[e].stun_t > 0) sc -= 3000;
            if (sc < bestSc) { bestSc = sc; best = e; }
        }
        if (best >= 0 && (bestSc <= 11000 || inZone(best) || nearestEnemyD < 15000)) {
            emit(ACT_ULT, best, 0); return true;
        }
    } else if (ult == ULT_DEATH) {
        int best = -1; i64 bestSc = 0x7fffffffffffLL;
        for (int e = 3; e < 6; ++e) {
            if (!enemyAlive(e)) continue;
            if (u[e].ult_target_cd[1] > 0) continue;
            if (du(0, e) > 78000) continue;
            i64 sc = effHp(e) - u[e].bounty * 2000;
            if (inZone(e)) sc -= 3000;
            if (effHp(e) <= 12500) sc -= 30000;
            if (sc < bestSc) { bestSc = sc; best = e; }
        }
        if (best >= 0 && (effHp(best) <= 12500 || LEFT < 400 || MYSC <= OPPSC)) {
            emit(ACT_ULT, best, 0); return true;
        }
    } else if (ult == ULT_BLESS) {
        int best = -1; i64 bestFrac = 99999;
        bool need = false;
        for (int a = 0; a < 3; ++a) {
            if (!u[a].alive) continue;
            i64 frac = u[a].hp * 100 / imax(1LL, u[a].max_hp);
            if (frac < 40) need = true;
            if (u[a].stun_t > 5 && nearestEnemyD < 20000) need = true;
            if (frac < bestFrac && u[a].ult_target_cd[3] == 0 && du(0,a) <= 60000) { bestFrac = frac; best = a; }
        }
        if (need && best >= 0) { emit(ACT_ULT, best, 0); return true; }
    } else if (ult == ULT_LASER) {
        int cnt = 0; i64 sx = 0, sy = 0;
        for (int e = 3; e < 6; ++e) if (enemyAlive(e) && du(0,e) < 60000) { cnt++; sx += u[e].x; sy += u[e].y; }
        if (cnt > 0 && inZone(0)) {
            i64 dir = atan2_mdeg(sy/cnt - u[0].y, sx/cnt - u[0].x);
            emit(ACT_ULT, dir, 0); return true;
        }
    }
    return false;
}

// ---------------- 席位 0：重装刀锋 ----------------
static void tankLogic() {
    // 目标：区附近最近敌人（守区不远征），可收割目标放宽
    int tgt = -1; i64 bestD = 0x7fffffffffffLL;
    for (int e = 3; e < 6; ++e) {
        if (!enemyAlive(e)) continue;
        i64 zd = dist(u[e].x, u[e].y, cfg.zone_x, cfg.zone_y);
        bool killable = u[e].hp <= 4500;
        // 反风筝：敌远程-heavy 时不远征，守区为主，只收割可杀目标
        if (zd > (killable ? 24000 : (enRangedHeavy ? 10000 : 16000))) continue;
        if (u[e].y > 64000 && !killable) continue;
        i64 d = du(0, e);
        i64 sc = d - (inZone(e) ? 7000 : 0) - (killable ? 9000 : 0);
        if (sc < bestD) { bestD = sc; tgt = e; }
    }
    i64 reach = radOf[0] + 6000 + (tgt >= 0 ? radOf[tgt] : 1000) - 100;
    // 道具拾取（被指派且无近身战斗）
    if (fetchItem >= 0 && fetchSeat == 0 && canActNow() && (tgt < 0 || du(0,tgt) > 18000)) {
        i64 ix = fetchItem == 1 ? cfg.sp_item_x : cfg.hp_item_x;
        moveTo(ix, itemY(ix)); return;
    }
    // 强力击：贴近且主刀将就绪
    if (tgt >= 0 && cdExec(u[0].cd_skill) == 0 && u[0].empower_blade_t == 0
        && du(0,tgt) < reach + 5000 && cdExec(u[0].cd_main) <= 6 && canActNow()) {
        emit(ACT_SKILL, 0, 0); return;
    }
    if (tgt >= 0) {
        i64 d = du(0, tgt);
        i64 px, py; predPos(tgt, 7, px, py);
        i64 aim = atan2_mdeg(py - u[0].y, px - u[0].x);
        if (d <= reach + 1300 && canActNow()) {
            if (mainReady()) { emit(ACT_PRIMARY, aim, 0); bladePending = 3; bladePendingKind = ACT_PRIMARY; return; }
            if (subReady() && subOf[0] == WEP_BLADE) { emit(ACT_SECONDARY, aim, 0); bladePending = 3; bladePendingKind = ACT_SECONDARY; return; }
        }
        // 冲刺贴近（最后一段距离）
        if (d > reach + 800 && d < reach + 7500 && cdExec(u[0].cd_move) == 0 && moveOf[0] == MOVE_DASH
            && canActNow() && u[0].hp > u[0].max_hp * 30 / 100
            && (!enRangedHeavy || u[tgt].hp <= 4500)) {
            i64 dir = atan2_mdeg(u[tgt].y - u[0].y, u[tgt].x - u[0].x);
            emit(ACT_MOVE_SKILL, dir, 0); return;
        }
        if (canActNow() && u[0].windup_t == 0 && bladePending == 0 && d > reach - 400) {
            moveTo(u[tgt].x + vx[tgt]*5, u[tgt].y + vy[tgt]*5); return;
        }
    }
    if (canActNow() && u[0].windup_t == 0 && bladePending == 0) {
        i64 ax = anchorX(0), ay = anchorY(0);
        if (dist(u[0].x, u[0].y, ax, ay) > 2500) { moveTo(ax, ay); return; }
        if (nearestEnemy >= 0 && nearestEnemyD < 26000) { faceDir(atan2_mdeg(u[nearestEnemy].y-u[0].y, u[nearestEnemy].x-u[0].x)); return; }
    }
    emit(ACT_NONE, 0, 0);
}

// ---------------- 席位 1：狙击手 ----------------
static i64 reachBlade(int e) { return radOf[e] + 6000 + radOf[0] - 100; }
static int snipeLockAbs = -1;
static void sniperWindupLogic() {
    int wk = u[0].windup_kind;
    bool isMain = wk == 3;
    i64 wt = u[0].windup_t;
    i64 cExec = iclamp(20 - wt, 1LL, 16LL);
    i64 k = iclamp(cExec - 8, 0LL, 8LL);
    i64 dmg = 2100 + 175 * k;
    i64 range = 48000 + 4000 * k;
    i64 speed = 3000 + 250 * k;
    // 锁定目标，避免前摇中切换导致转向跟不上
    int tgt = viewOfAbs(snipeLockAbs);
    if (tgt < 3 || !enemyAlive(tgt) || du(0,tgt) > range + 6000
        || !losClear(u[0].x,u[0].y,u[tgt].x,u[tgt].y,400)) {
        tgt = -1;
        if (focusEnemy >= 0 && enemyAlive(focusEnemy) && du(0,focusEnemy) <= range + 4000
            && losClear(u[0].x,u[0].y,u[focusEnemy].x,u[focusEnemy].y,400)) tgt = focusEnemy;
        if (tgt < 0) {
            i64 best = 0x7fffffffffffLL;
            for (int e = 3; e < 6; ++e) {
                if (!enemyAlive(e)) continue;
                i64 d = du(0,e);
                if (d > range + 4000) continue;
                if (!losClear(u[0].x,u[0].y,u[e].x,u[e].y,400)) continue;
                i64 sc = effHp(e) + d / 4;
                if (sc < best) { best = sc; tgt = e; }
            }
        }
        snipeLockAbs = tgt >= 3 ? absOfView(tgt) : -1;
    }
    if (tgt < 0) { emit(isMain ? ACT_PRIMARY : ACT_SECONDARY, u[0].windup_arg0, 0); return; }
    i64 fireDelay = imax(0LL, wt - 1);
    i64 aimX, aimY;
    i64 aim = aimLead(tgt, u[0].x, u[0].y, fireDelay, speed, aimX, aimY);
    bool early = false;
    if (cExec >= 8 && cExec <= 15) {
        i64 dNow = du(0, tgt);
        bool killNow = effHp(tgt) <= dmg && dNow <= range;
        bool escaping = dNow > range - 6000 || !losClear(u[0].x,u[0].y,aimX,aimY,400);
        bool bladeClose = nearestBladeEnemy >= 0 && nearestBladeD < reachBlade(nearestBladeEnemy) + 3000;
        if (killNow || escaping || bladeClose) early = true;
    }
    if (early) {
        aim = aimLead(tgt, u[0].x, u[0].y, 3, speed, aimX, aimY);
        emit(isMain ? ACT_PRIMARY : ACT_SECONDARY, aim, 1);
    } else {
        emit(isMain ? ACT_PRIMARY : ACT_SECONDARY, aim, 0);
    }
}
static void sniperLogic() {
    // 道具优先（被指派且安全时）：SP/HP 道具价值高，先于常规输出
    if (fetchItem >= 0 && fetchSeat == 0 && canActNow() && nearestEnemyD > 9000 && nearestBladeD > 16000
        && u[0].windup_t == 0 && snipePending == 0 && u[0].double_fire_cd == 0) {
        i64 ix = fetchItem == 1 ? cfg.sp_item_x : cfg.hp_item_x;
        if (dist(u[0].x,u[0].y,ix,itemY(ix)) > 2600) { moveTo(ix, itemY(ix)); return; }
    }
    if (u[0].double_fire_cd > 0) {
        int tgt = focusEnemy;
        if (tgt < 0 || !enemyAlive(tgt)) tgt = nearestEnemy;
        i64 aim = u[0].dir;
        if (tgt >= 0 && enemyAlive(tgt)) {
            i64 ax, ay; aim = aimLead(tgt, u[0].x, u[0].y, 3, 4500, ax, ay);
        }
        emit(ACT_PRIMARY, aim, u[0].double_fire_cd <= 4 ? 1 : 0);
        return;
    }
    if (u[0].windup_t > 0 && (u[0].windup_kind == 3 || u[0].windup_kind == 4)) { sniperWindupLogic(); return; }
    if (snipePending > 0) {
        int tgt = viewOfAbs(snipeLockAbs);
        if (tgt < 3 || !enemyAlive(tgt)) tgt = focusEnemy >= 0 ? focusEnemy : nearestEnemy;
        i64 aim = u[0].dir;
        if (tgt >= 0 && enemyAlive(tgt)) { i64 ax, ay; aim = aimLead(tgt, u[0].x, u[0].y, 16, 4500, ax, ay); }
        emit(ACT_PRIMARY, aim, 0);
        return;
    }
    if (nearestBladeEnemy >= 0 && nearestBladeD < 11000 && canActNow()) {
        if (cdExec(u[0].cd_move) == 0 && moveOf[0] == MOVE_HASTE && nearestBladeD < 8000) {
            emit(ACT_MOVE_SKILL, 0, 0); return;
        }
        kiteMove(nearestBladeEnemy); return;
    }
    int tgt = -1;
    if (focusEnemy >= 0 && enemyAlive(focusEnemy) && du(0,focusEnemy) <= 78000
        && losClear(u[0].x,u[0].y,u[focusEnemy].x,u[focusEnemy].y,400)) tgt = focusEnemy;
    if (tgt < 0) {
        i64 best = 0x7fffffffffffLL;
        for (int e = 3; e < 6; ++e) {
            if (!enemyAlive(e)) continue;
            i64 d = du(0,e);
            if (d > 78000 || !losClear(u[0].x,u[0].y,u[e].x,u[e].y,400)) continue;
            i64 sc = effHp(e) + d / 4;
            if (inZone(e)) sc -= 4000;
            if (sc < best) { best = sc; tgt = e; }
        }
    }
    if (tgt >= 0 && canActNow()) {
        if (cdExec(u[0].cd_skill) == 0 && mainReady() && u[0].double_ready_t == 0) {
            emit(ACT_SKILL, 0, 0); return;
        }
        if (mainReady()) {
            i64 ax, ay; i64 aim = aimLead(tgt, u[0].x, u[0].y, 19, 4500, ax, ay);
            snipeLockAbs = absOfView(tgt);
            emit(ACT_PRIMARY, aim, 0); snipePending = 4; return;
        }
        if (subReady() && subOf[0] == WEP_STAFF && u[0].hp < u[0].max_hp * 85 / 100) {
            emit(ACT_SECONDARY, 0, 0); return; // 法杖副武器自疗
        }
        if (subReady() && subOf[0] == WEP_ENERGY && du(0,tgt) < 42000) {
            i64 ax, ay; i64 aim = aimLead(tgt, u[0].x, u[0].y, 3, 2000, ax, ay);
            emit(ACT_SECONDARY, aim, 0); return;
        }
    }
    if (fetchItem >= 0 && fetchSeat == 0 && canActNow()) {
        i64 ix = fetchItem == 1 ? cfg.sp_item_x : cfg.hp_item_x;
        moveTo(ix, itemY(ix)); return;
    }
    if (canActNow()) {
        i64 ax = anchorX(1), ay = anchorY(1);
        if (nearestBladeEnemy >= 0 && nearestBladeD < 16000) {
            i64 away = atan2_mdeg(u[0].y - u[nearestBladeEnemy].y, u[0].x - u[nearestBladeEnemy].x);
            ax = u[nearestBladeEnemy].x + 15000 * cos_mdeg(away) / TRIG_SCALE;
            ay = u[nearestBladeEnemy].y + 15000 * sin_mdeg(away) / TRIG_SCALE;
            i64 zd = dist(ax, ay, cfg.zone_x, cfg.zone_y);
            if (zd > 15000) { ax = cfg.zone_x + (ax-cfg.zone_x)*15000/zd; ay = cfg.zone_y + (ay-cfg.zone_y)*15000/zd; }
        }
        if (dist(u[0].x, u[0].y, ax, ay) > 2500) { moveTo(ax, ay); return; }
        if (nearestEnemy >= 0 && nearestEnemyD < 30000) { faceDir(atan2_mdeg(u[nearestEnemy].y-u[0].y, u[nearestEnemy].x-u[0].x)); return; }
    }
    emit(ACT_NONE, 0, 0);
}

// ---------------- 席位 2：法杖辅助 ----------------
static void supportLogic() {
    // 道具优先（被指派且安全时）
    if (fetchItem >= 0 && fetchSeat == 0 && canActNow() && nearestEnemyD > 9000 && nearestBladeD > 16000) {
        if (cdExec(u[0].cd_move) == 0 && moveOf[0] == MOVE_HASTE && u[0].haste_t == 0) { emit(ACT_MOVE_SKILL, 0, 0); return; }
        i64 ix = fetchItem == 1 ? cfg.sp_item_x : cfg.hp_item_x;
        if (dist(u[0].x,u[0].y,ix,itemY(ix)) > 2600) { moveTo(ix, itemY(ix)); return; }
    }
    if (canActNow() && mainReady() && mainOf[0] == WEP_STAFF && nearestBladeD > 9000) {
        int best = -1; i64 bestFrac = 99999;
        for (int a = 0; a < 3; ++a) {
            if (!u[a].alive) continue;
            if (u[a].hp >= u[a].max_hp) continue;
            i64 d = du(0, a);
            if (a != 0 && d > 37000) continue;
            i64 frac = u[a].hp * 100 / imax(1LL, u[a].max_hp);
            if (a == 0) frac += 12;
            if (a > 0 && allyNeedHeal[a-1]) frac -= 15; // 队友请求治疗优先
            if (frac < bestFrac) { bestFrac = frac; best = a; }
        }
        if (best >= 0 && bestFrac < 92) {
            emit(ACT_PRIMARY, best, 0); return;
        }
    }
    if (canActNow() && cdExec(u[0].cd_skill) == 0 && mainOf[0] == WEP_STAFF) {
        // v3.4 陷阱：敌方眩晕40刻；己方范围内清重伤+回10+5%最大血+30%加速40刻，无误伤
        i64 bestX = 0, bestY = 0; int bestCnt = 0; i64 bestSc = -1;
        for (int e = 3; e < 6; ++e) {
            if (!enemyAlive(e)) continue;
            i64 px, py; predPos(e, 13, px, py);
            if (dist(u[0].x, u[0].y, px, py) > 58000) continue;
            int cnt = 0; i64 allyBonus = 0;
            for (int e2 = 3; e2 < 6; ++e2) {
                if (!enemyAlive(e2)) continue;
                i64 qx, qy; predPos(e2, 13, qx, qy);
                if (dist(px, py, qx, qy) <= 3200 + radOf[e2] - 200) cnt++;
            }
            for (int a = 0; a < 3; ++a) {
                if (!u[a].alive) continue;
                i64 qx = u[a].x + vx[a]*13, qy = u[a].y + vy[a]*13;
                if (dist(px, py, qx, qy) <= 3200 + radOf[a] + 600) {
                    if (u[a].grievous_t > 0) allyBonus += 6000; // 清重伤克狙击续航
                    allyBonus += 1500;                          // 群奶+加速
                }
            }
            i64 sc = cnt * 10000 + allyBonus - dist(u[0].x,u[0].y,px,py)/10;
            if (inZone(e)) sc += 5000;
            if (u[e].stun_t > 0) sc += 8000;
            if (u[e].unstop_t > 0) sc -= 12000; // 不可阻挡免晕
            if (cnt >= 1 && sc > bestSc) { bestSc = sc; bestCnt = cnt; bestX = px; bestY = py; }
        }
        if (bestCnt >= 2 || (bestCnt == 1 && bestSc >= 5000)) {
            emit(ACT_SKILL, bestX, bestY); return;
        }
    }
    // 追击惩罚被眩晕敌人（陷阱控住后副刀收割）；仅追安全目标，active大刀在侧不追
    if (canActNow() && subOf[0] == WEP_BLADE && u[0].hp > u[0].max_hp * 50 / 100
        && (nearestBladeEnemy < 0 || nearestBladeD > 12000 || u[nearestBladeEnemy].stun_t > 8)) {
        int pun = -1; i64 punD = 0x7fffffffffffLL;
        for (int e = 3; e < 6; ++e) {
            if (!enemyAlive(e) || u[e].stun_t <= 8) continue;
            i64 d = du(0, e);
            if (d > 16000) continue;
            if (d < punD) { punD = d; pun = e; }
        }
        if (pun >= 0) {
            i64 reach = radOf[0] + 6000 + radOf[pun] - 100;
            if (punD <= reach + 800 && subReady()) {
                i64 px, py; predPos(pun, 7, px, py);
                emit(ACT_SECONDARY, atan2_mdeg(py-u[0].y, px-u[0].x), 0);
                bladePending = 3; bladePendingKind = ACT_SECONDARY; return;
            }
            if (punD > reach + 800) { moveTo(u[pun].x + vx[pun]*4, u[pun].y + vy[pun]*4); return; }
        }
    }
    if (canActNow() && nearestEnemy >= 0 && subReady()) {
        if (subOf[0] == WEP_BLADE) {
            // 副刀只打安全目标：被眩晕/非刀锋/可收割，避免与 active 大刀硬拼吃强力击+背刺
            bool safe = u[nearestEnemy].stun_t > 8 || mainOf[nearestEnemy] != WEP_BLADE
                        || u[nearestEnemy].hp <= 3500;
            i64 reach = radOf[0] + 6000 + radOf[nearestEnemy] - 100;
            if (safe && nearestEnemyD <= reach + 800) {
                i64 px, py; predPos(nearestEnemy, 7, px, py);
                emit(ACT_SECONDARY, atan2_mdeg(py-u[0].y, px-u[0].x), 0); bladePending = 3; bladePendingKind = ACT_SECONDARY; return;
            }
        } else if (subOf[0] == WEP_ENERGY && nearestEnemyD < 40000
                   && losClear(u[0].x,u[0].y,u[nearestEnemy].x,u[nearestEnemy].y,500)) {
            i64 ax, ay; i64 aim = aimLead(nearestEnemy, u[0].x, u[0].y, 3, 2000, ax, ay);
            emit(ACT_SECONDARY, aim, 0); return;
        }
    }
    if (canActNow() && cdExec(u[0].cd_def) == 0 && defOf[0] == DEF_GROWTH
        && u[0].hp < u[0].max_hp * 62 / 100 && u[0].growth_t == 0) {
        emit(ACT_DEF_SKILL, 0, 0); return;
    }
    if (fetchItem >= 0 && fetchSeat == 0 && canActNow()) {
        if (cdExec(u[0].cd_move) == 0 && moveOf[0] == MOVE_HASTE) { emit(ACT_MOVE_SKILL, 0, 0); return; }
        i64 ix = fetchItem == 1 ? cfg.sp_item_x : cfg.hp_item_x;
        moveTo(ix, itemY(ix)); return;
    }
    // 对大刀保持距离：11000内风筝/8500内冲刺撤出近战圈（留冲刺躲激光/撤退）
    if (nearestBladeEnemy >= 0 && nearestBladeD < 11000 && canActNow()) {
        if (nearestBladeD < 8500 && cdExec(u[0].cd_move) == 0 && moveOf[0] == MOVE_DASH
            && u[0].hp < u[0].max_hp * 70 / 100) {
            i64 away = atan2_mdeg(u[0].y - u[nearestBladeEnemy].y, u[0].x - u[nearestBladeEnemy].x);
            emit(ACT_MOVE_SKILL, norm_mdeg(away + 30000), 0); return;
        }
        kiteMove(nearestBladeEnemy); return;
    }
    if (canActNow()) {
        // 大刀11000-20000：面向它站定防背刺（治疗/陷阱已在前面优先），不暴露后背
        if (nearestBladeEnemy >= 0 && nearestBladeD < 20000) {
            faceDir(atan2_mdeg(u[nearestBladeEnemy].y-u[0].y, u[nearestBladeEnemy].x-u[0].x)); return;
        }
        // 后排保排站位：区心远敌侧13000（区内计分、近战圈外），治疗40000/陷阱60000远程覆盖
        i64 ax = anchorX(2), ay = anchorY(2);
        i64 ecx = 0, ecy = 0; int ec = 0;
        for (int e = 3; e < 6; ++e) if (enemyAlive(e)) { ecx += u[e].x; ecy += u[e].y; ec++; }
        if (ec > 0) {
            ecx /= ec; ecy /= ec;
            i64 away = atan2_mdeg(cfg.zone_y - ecy, cfg.zone_x - ecx);
            ax = cfg.zone_x + 13000 * cos_mdeg(away) / TRIG_SCALE;
            ay = cfg.zone_y + 13000 * sin_mdeg(away) / TRIG_SCALE;
        }
        // 治疗覆盖：离区最近队友距锚点>34000时向其收拢（保证40000治疗可及）
        int fol = -1; i64 folZD = 0x7fffffffffffLL;
        for (int a = 1; a <= 2; ++a) {
            if (!u[a].alive) continue;
            i64 zd = dist(u[a].x, u[a].y, cfg.zone_x, cfg.zone_y);
            if (zd < folZD) { folZD = zd; fol = a; }
        }
        if (fol > 0 && folZD < cfg.zone_r + 16000) {
            i64 d = dist(ax, ay, u[fol].x, u[fol].y);
            if (d > 34000) { ax = u[fol].x + (ax-u[fol].x)*34000/d; ay = u[fol].y + (ay-u[fol].y)*34000/d; }
        }
        i64 lax, lay; legalPoint(ax, ay, radOf[0], lax, lay);
        if (dist(u[0].x, u[0].y, lax, lay) > 2500) { moveTo(lax, lay); return; }
        if (nearestEnemy >= 0 && nearestEnemyD < 60000) { faceDir(atan2_mdeg(u[nearestEnemy].y-u[0].y, u[nearestEnemy].x-u[0].x)); return; }
    }
    emit(ACT_NONE, 0, 0);
}

// ---------------- 主决策 ----------------
static void decide() {
    emit(ACT_NONE, 0, 0);
    if (!u[0].alive) return;
    computeSituation();

    if (u[0].laser_t > 0) {
        if (nearestEnemy >= 0) emit(ACT_ULT, atan2_mdeg(u[nearestEnemy].y-u[0].y, u[nearestEnemy].x-u[0].x), 0);
        return;
    }
    if (u[0].dash_t > 3) return;
    if (u[0].windup_t > 0) {
        int wk = u[0].windup_kind;
        if (wk == 1 || wk == 2) {
            int tgt = focusEnemy >= 0 && enemyAlive(focusEnemy) && du(0,focusEnemy) < 15000 ? focusEnemy : nearestEnemy;
            i64 aim = u[0].windup_arg0;
            if (tgt >= 0 && enemyAlive(tgt)) {
                i64 px, py; predPos(tgt, imax(0LL, u[0].windup_t - 3), px, py);
                aim = atan2_mdeg(py - u[0].y, px - u[0].x);
            }
            emit(wk == 1 ? ACT_PRIMARY : ACT_SECONDARY, aim, 0);
            return;
        }
        if (wk == 3 || wk == 4) { sniperWindupLogic(); return; }
        return;
    }
    if (u[0].double_fire_cd > 0 && mainOf[0] == WEP_SNIPER) { sniperLogic(); return; }
    if (snipePending > 0 && mainOf[0] == WEP_SNIPER) { sniperLogic(); return; }
    if (bladePending > 0) {
        int tgt = focusEnemy >= 0 && enemyAlive(focusEnemy) && du(0,focusEnemy) < 15000 ? focusEnemy : nearestEnemy;
        i64 aim = u[0].dir;
        if (tgt >= 0 && enemyAlive(tgt)) { i64 px, py; predPos(tgt, 3, px, py); aim = atan2_mdeg(py-u[0].y, px-u[0].x); }
        emit(bladePendingKind, aim, 0);
        return;
    }
    if (!canActNow()) return;

    // ---- 紧急防御 ----
    if (deathMarkMe && moveOf[0] == MOVE_STEALTH && cdExec(u[0].cd_move) == 0 && u[0].stealth_t == 0) {
        emit(ACT_MOVE_SKILL, 0, 0); return;
    }
    if (trapNearMe && trapT <= 9) {
        i64 d = dist(u[0].x, u[0].y, trapX, trapY);
        i64 need = 3200 + radOf[0] + 300 - d;
        i64 spd = spdOf[0] * (u[0].haste_t > 0 ? 150 : 100) / 100;
        if (need > 0 && need < spd * imax(1LL, trapT - 1)) {
            i64 dir = atan2_mdeg(u[0].y - trapY, u[0].x - trapX);
            emitMoveDir(dir, -1); return;
        }
    }
    if (sniperAimingMe && defOf[0] == DEF_DEFLECT && cdExec(u[0].cd_def) == 0 && u[0].deflect_t == 0
        && u[sniperAimer].windup_t <= 10) {
        emit(ACT_DEF_SKILL, atan2_mdeg(u[sniperAimer].y-u[0].y, u[sniperAimer].x-u[0].x), 0); return;
    }
    // 敌刀前摇砍我：偏转格挡 80%（含强力击）
    if (defOf[0] == DEF_DEFLECT && cdExec(u[0].cd_def) == 0 && u[0].deflect_t == 0 && nearestBladeEnemy >= 0) {
        int be = nearestBladeEnemy;
        if (nearestBladeD < 11000 && u[be].windup_t > 0 && (u[be].windup_kind == 1 || u[be].windup_kind == 2)) {
            i64 angToMe = atan2_mdeg(u[0].y - u[be].y, u[0].x - u[be].x);
            if (iabs(angle_diff_mdeg(u[be].windup_arg0, angToMe)) <= 75000) {
                emit(ACT_DEF_SKILL, atan2_mdeg(u[be].y-u[0].y, u[be].x-u[0].x), 0); return;
            }
        }
    }
    if (phantomAimingMe && defOf[0] == DEF_SHIELD && cdExec(u[0].cd_def) == 0 && u[0].shield_t == 0) {
        emit(ACT_DEF_SKILL, 0, 0); return;
    }
    if (bulletIncoming && defOf[0] == DEF_DEFLECT && cdExec(u[0].cd_def) == 0 && u[0].deflect_t == 0
        && nearestEnemyD < 30000) {
        emit(ACT_DEF_SKILL, bulletDir, 0); return;
    }

    // ---- 撤退判定 ----
    i64 hpFrac = u[0].hp * 100 / imax(1LL, u[0].max_hp);
    i64 retreatThr = bodyOf[0] == BODY_LARGE ? 28 : 30;
    if (mainOf[0] == WEP_STAFF && mySlot == 2) retreatThr = 30; // 辅助早撤短退，出生点快回
    bool lowHp = hpFrac < retreatThr || (u[0].bounty >= 10 && hpFrac < 40);
    if (LEFT < 160 && MYSC > OPPSC && hpFrac < 38) lowHp = true;
    if (lowHp && u[0].shield <= 0 && u[0].invuln_t == 0 && u[0].bless_t == 0 && nearestEnemyD < 24000) retreatLock = 60;
    if (retreatLock > 0) {
        if (hpFrac > 55 || (nearestEnemyD > 34000 && hpFrac > 45)) retreatLock = 0;
        else if (inSpawnOwn(0)) {
            // 出生点内回血（30%/s + 50%减伤），满血前不出击
            if (nearestEnemy >= 0 && nearestEnemyD < 30000) faceDir(atan2_mdeg(u[nearestEnemy].y-u[0].y, u[nearestEnemy].x-u[0].x));
            return;
        }
        else {
            if (cdExec(u[0].cd_move) == 0 && nearestEnemyD < 11000) {
                if (moveOf[0] == MOVE_DASH) {
                    i64 away = atan2_mdeg(u[0].y - u[nearestEnemy].y, u[0].x - u[nearestEnemy].x);
                    emit(ACT_MOVE_SKILL, norm_mdeg(away + 40000), 0); return;
                }
                if (moveOf[0] == MOVE_STEALTH && u[0].stealth_t == 0) { emit(ACT_MOVE_SKILL, 0, 0); return; }
                if (moveOf[0] == MOVE_HASTE) { emit(ACT_MOVE_SKILL, 0, 0); return; }
            }
            retreatMove(); return;
        }
    }
    if (u[0].stealth_t > 0) {
        bool killChance = focusEnemy >= 0 && enemyAlive(focusEnemy) && u[focusEnemy].hp <= 3500 && du(0,focusEnemy) < 30000;
        if (!killChance) {
            i64 ax = anchorX(mySlot), ay = anchorY(mySlot);
            if (dist(u[0].x,u[0].y,ax,ay) > 3000) moveTo(ax, ay);
            else emitMoveDir(u[0].dir, -1);
            return;
        }
    }

    // ---- 大招 ----
    if (tryUlt()) return;

    // ---- 防御技能常规使用 ----
    if (defOf[0] == DEF_SHIELD && cdExec(u[0].cd_def) == 0 && u[0].shield_t == 0) {
        // 优先保护受威胁队友（16000内）：鬼魅锁定/狙击将射/刀前摇贴身
        int prot = -1; i64 protUrg = 0;
        for (int a = 0; a < 3; ++a) {
            if (!u[a].alive || du(0,a) > 15500) continue;
            i64 urg = 0;
            for (int e = 3; e < 6; ++e) {
                if (!enemyAlive(e) || u[e].windup_t == 0) continue;
                if (u[e].windup_kind == 8 && u[e].windup_arg0 == a) urg += 30000;
                if ((u[e].windup_kind == 3 || u[e].windup_kind == 4) && u[e].windup_t <= 12) {
                    i64 angTo = atan2_mdeg(u[a].y-u[e].y, u[a].x-u[e].x);
                    if (iabs(angle_diff_mdeg(u[e].windup_arg0, angTo)) <= 8000 && du(a,e) < 82000) urg += 12000;
                }
                if ((u[e].windup_kind == 1 || u[e].windup_kind == 2) && du(a,e) < 11000) urg += 8000;
            }
            if (u[a].hp * 100 / imax(1LL,u[a].max_hp) < 45 && nearestEnemyD < 16000) urg += 6000;
            if (a == 0) urg = urg * 80 / 100;
            if (urg > protUrg) { protUrg = urg; prot = a; }
        }
        if (prot >= 0 && protUrg >= 6000) { emit(ACT_DEF_SKILL, prot, 0); return; }
        bool engage = nearestEnemyD < 14000;
        if ((hpFrac < 68 && engage) || (engage && zoneCnt[1] >= 2) || sniperAimingMe) {
            emit(ACT_DEF_SKILL, 0, 0); return;
        }
    }
    if (defOf[0] == DEF_GROWTH && cdExec(u[0].cd_def) == 0 && u[0].growth_t == 0
        && hpFrac < 62 && (nearestEnemyD > 9000 || (mainOf[0] == WEP_BLADE && hpFrac < 55))) {
        emit(ACT_DEF_SKILL, 0, 0); return;
    }

    // ---- 角色逻辑 ----
    if (mySlot == 0) tankLogic();
    else if (mySlot == 1) sniperLogic();
    else supportLogic();
}

// ---------------- BP ----------------
static Loadout roleDefault(int seat) {
    if (seat == 0) return Loadout{BODY_LARGE, WEP_BLADE, WEP_BLADE, MOVE_DASH, DEF_GROWTH, ULT_DEATH, true};
    if (seat == 1) return Loadout{BODY_MEDIUM, WEP_SNIPER, WEP_ENERGY, MOVE_STEALTH, DEF_DEFLECT, ULT_DEATH, true};
    return Loadout{BODY_LARGE, WEP_STAFF, WEP_BLADE, MOVE_DASH, DEF_SHIELD, ULT_BLESS, true};
}
static Loadout bpDesired(const Loadout base[6], i64 roundIdx, i64 prevMy, i64 prevOpp, int seat) {
    Loadout mine[3];
    mine[seat] = base[0];
    int mates[2], nm = 0;
    for (int s = 0; s < 3; ++s) if (s != seat) mates[nm++] = s;
    mine[mates[0]] = base[1]; mine[mates[1]] = base[2];
    const Loadout* en[3] = { &base[3], &base[4], &base[5] };
    int sniperCnt = 0, bladeCnt = 0, deathCnt = 0, phantomCnt = 0, laserCnt = 0, staffCnt = 0;
    for (int i = 0; i < 3; ++i) {
        if (en[i]->main_w == WEP_SNIPER) sniperCnt++;
        if (en[i]->main_w == WEP_BLADE) bladeCnt++;
        if (en[i]->ult_s == ULT_DEATH) deathCnt++;
        if (en[i]->ult_s == ULT_PHANTOM) phantomCnt++;
        if (en[i]->ult_s == ULT_LASER) laserCnt++;
        if (en[i]->main_w == WEP_STAFF) staffCnt++;
    }
    struct Rule { int seat; int field; int val; bool cond; };
    bool lost = roundIdx >= 1 && prevMy >= 0 && prevMy < prevOpp;
    Rule rules[] = {
        {2, 4, DEF_DEFLECT, sniperCnt >= 2},                 // 敌多狙：辅助偏转格挡反弹
        {0, 4, DEF_DEFLECT, sniperCnt >= 2 && bladeCnt == 0},// 前排无近战威胁时偏转抗狙
        {1, 3, MOVE_HASTE,  bladeCnt >= 2},                  // 敌双刀：狙击疾行风筝
        {2, 3, MOVE_STEALTH, deathCnt >= 1},                 // 敌死宣：辅助隐匿躲标记
        {0, 4, DEF_SHIELD,  phantomCnt >= 1},                // 敌鬼魅：前排护盾免背刺
        {2, 4, DEF_DEFLECT, laserCnt >= 1 && sniperCnt < 2}, // 敌激光：偏转格挡
        {1, 4, DEF_DEFLECT, sniperCnt >= 1 && lost},         // 对狙劣势：狙击偏转保命
        {0, 5, ULT_LASER,   lost && staffCnt >= 1},          // 对奶阵久攻不下：激光穿墙压血
        {1, 5, ULT_DEATH,   lost && deathCnt == 0},
    };
    Loadout want[3] = { mine[0], mine[1], mine[2] };
    for (auto& r : rules) {
        if (!r.cond) continue;
        Loadout cur = want[r.seat];
        int fields[6] = {cur.body, cur.main_w, cur.sub_w, cur.move_s, cur.def_s, cur.ult_s};
        if (fields[r.field] == r.val) continue;
        fields[r.field] = r.val;
        want[r.seat] = Loadout{fields[0], fields[1], fields[2], fields[3], fields[4], fields[5], true};
        break;
    }
    return want[seat];
}

int main() {
    std::ios::sync_with_stdio(false);
    std::string magic; i64 ver = 0;
    if (!(std::cin >> magic >> ver)) return 0;
    std::cin >> cfg.steps >> cfg.hex_r >> cfg.hex_h >> cfg.spawn_r
             >> cfg.zone_x >> cfg.zone_y >> cfg.zone_r
             >> cfg.hp_item_x >> cfg.sp_item_x >> cfg.item_r;
    i64 step_ms = 0, first_ms = 0;
    std::cin >> teamIdx >> mySlot >> step_ms >> first_ms;
    size_t nw = 0, nwa = 0;
    std::cin >> nw >> nwa;
    cfg.walls.resize(nw); cfg.waters.resize(nwa);
    for (size_t i = 0; i < nw; ++i) std::cin >> cfg.walls[i].x0 >> cfg.walls[i].y0 >> cfg.walls[i].x1 >> cfg.walls[i].y1;
    for (size_t i = 0; i < nwa; ++i) std::cin >> cfg.waters[i].x0 >> cfg.waters[i].y0 >> cfg.waters[i].x1 >> cfg.waters[i].y1;
    nav.build(cfg);

    i64 roundIdx = 0, prevMy = -1, prevOpp = -1;
    std::cin >> roundIdx >> prevMy >> prevOpp;
    Loadout prevLos[6]{};
    for (int i = 0; i < 6; ++i)
        std::cin >> prevLos[i].body >> prevLos[i].main_w >> prevLos[i].sub_w
                 >> prevLos[i].move_s >> prevLos[i].def_s >> prevLos[i].ult_s;
    (void)prevLos;

    Loadout init = roleDefault(mySlot);
    std::cout << init.body << ' ' << init.main_w << ' ' << init.sub_w << ' '
              << init.move_s << ' ' << init.def_s << ' ' << init.ult_s << std::endl;
    Loadout base[6]{};
    for (int i = 0; i < 6; ++i)
        std::cin >> base[i].body >> base[i].main_w >> base[i].sub_w
                 >> base[i].move_s >> base[i].def_s >> base[i].ult_s;
    std::cout << 0 << std::endl;
    i64 tm[3]{};
    std::cin >> tm[0] >> tm[1] >> tm[2];
    (void)tm;
    // Nova 队约定：BP 由席0(p6)统筹申请，其余席位回显 base[0] 防仲裁冲突
    Loadout want = base[0];
    // 反应性反制：仅席2、仅上局负于多狙时换偏转（格挡反弹狙击弹），常态不冲突
    if (roundIdx >= 1 && prevMy >= 0 && prevMy < prevOpp && mySlot == 2) {
        int sn = 0; for (int e = 3; e < 6; ++e) if (base[e].main_w == WEP_SNIPER) sn++;
        if (sn >= 2 && base[0].def_s != DEF_DEFLECT) want.def_s = DEF_DEFLECT;
    }
    (void)bpDesired;
    std::cout << want.body << ' ' << want.main_w << ' ' << want.sub_w << ' '
              << want.move_s << ' ' << want.def_s << ' ' << want.ult_s << std::endl;
    for (int i = 0; i < 6; ++i)
        std::cin >> los[i].body >> los[i].main_w >> los[i].sub_w
                 >> los[i].move_s >> los[i].def_s >> los[i].ult_s;
    for (int i = 0; i < 6; ++i) {
        bodyOf[i] = los[i].body; mainOf[i] = los[i].main_w; subOf[i] = los[i].sub_w;
        moveOf[i] = los[i].move_s; defOf[i] = los[i].def_s; ultOf[i] = los[i].ult_s;
        radOf[i] = los[i].body == BODY_LARGE ? 1500 : los[i].body == BODY_MEDIUM ? 1000 : 600;
        spdOf[i] = body_base_speed(los[i].body);
    }
    for (int e = 3; e < 6; ++e) {
        if (mainOf[e] == WEP_SNIPER) enSniperCnt++;
        if (mainOf[e] == WEP_BLADE) enBladeCnt++;
        if (mainOf[e] == WEP_STAFF) enStaffCnt++;
    }
    enRangedHeavy = (enSniperCnt + enStaffCnt >= 2 && enBladeCnt == 0) ? 1 : 0;
    initAnchors();
    for (int i = 0; i < 3; ++i) pend[i] = Action{};

    i64 hpTmr = 0, spTmr = 0; size_t np = 0;
    while (std::cin >> T >> LEFT >> MYSC >> OPPSC >> ZOWN >> ZPROG >> HPON >> hpTmr >> SPON >> spTmr >> np) {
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
        projs.resize(np);
        for (size_t i = 0; i < np; ++i)
            std::cin >> projs[i].kind >> projs[i].team >> projs[i].x >> projs[i].y
                     >> projs[i].vx >> projs[i].vy >> projs[i].radius >> projs[i].target_slot;
        for (int i = 0; i < 6; ++i) {
            if (!hinit[i]) { hx[i][0]=hx[i][1]=hx[i][2]=u[i].x; hy[i][0]=hy[i][1]=hy[i][2]=u[i].y; hinit[i]=true; }
            for (int k = 2; k > 0; --k) { hx[i][k] = hx[i][k-1]; hy[i][k] = hy[i][k-1]; }
            hx[i][0] = u[i].x; hy[i][0] = u[i].y;
            if (u[i].alive && u[i].visible) {
                vx[i] = (hx[i][0] - hx[i][2]) / 2; vy[i] = (hy[i][0] - hy[i][2]) / 2;
                i64 cap = spdOf[i] * 2;
                vx[i] = iclamp(vx[i], -cap, cap); vy[i] = iclamp(vy[i], -cap, cap);
            } else { vx[i] = vy[i] = 0; }
        }
        if (snipePending > 0) snipePending--;
        if (bladePending > 0) bladePending--;
        if (retreatLock > 0) retreatLock--;
        decide();
        outMsg = myMsg(outAct);
        pend[0] = pend[1]; pend[1] = pend[2];
        pend[2] = Action{outAct, outA0, outA1, outA2, outMsg, true};
        std::cout << outAct << ' ' << outA0 << ' ' << outA1 << ' ' << outA2 << ' ' << outMsg << std::endl;
    }
    return 0;
}
