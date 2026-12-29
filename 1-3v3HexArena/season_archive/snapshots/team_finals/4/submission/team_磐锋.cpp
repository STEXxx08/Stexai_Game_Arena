// team_Nova.cpp —— p4 HexArena 3v3 团队赛提交（Nova 队，席 2）
// 三席位共脑（同一程序按 SLOT_IN_TEAM 分工，任意席位可打）：
//   席位 0：大体积 狙主 + 法杖副 + 冲刺 + 野蛮生长 + 死亡宣告 （大狙球/斩杀）
//   席位 1：大体积 狙主 + 法杖副 + 疾行 + 野蛮生长 + 致命激光 （大狙球/激光）
//   席位 2：中体积 狙主 + 法杖副 + 疾行 + 野蛮生长 + 神秘祝福 （侧翼狙球/祝福）
// Nova 分工：p1 席 0 前排守圈主 BP、p7 席 1 狙/副杖、p4 席 2 侧翼补位。
// 地图坐标全部来自开局握手（riverside / crosshair 动态适配，无硬编码）。
// 核心思路：控区为王 —— 远程围绕占区作战，被贴身时沿占区外环风筝，
// 法杖副交叉治疗、生长静默窗回血、动态岗位（安全时压进占区收分）、集火转杀收赏金。

#include "hexarena.hpp"
#include <iostream>
#include <string>
#include <vector>
#include <algorithm>

using namespace hexarena;

static Config cfg;
static NavGrid nav;
static Loadout los[6];
static int my_slot = 0;

static i64 base_speed(int b) { return b == BODY_LARGE ? 400 : (b == BODY_MEDIUM ? 500 : 750); }
static i64 body_rad(int b) { return b == BODY_LARGE ? 1500 : (b == BODY_MEDIUM ? 1000 : 600); }
static inline i64 d2(i64 ax, i64 ay, i64 bx, i64 by) { i64 dx = ax - bx, dy = ay - by; return dx * dx + dy * dy; }
static inline i64 dst(i64 ax, i64 ay, i64 bx, i64 by) { return isqrt(d2(ax, ay, bx, by)); }

enum Role { ROLE_FRONT, ROLE_SNIPER, ROLE_SUPPORT, ROLE_GUNNER };
static Role my_role = ROLE_FRONT;
static i64 my_rad = 1000;
static i64 my_speed = 500;

// 每刻速度估计（视角槽位）
static i64 pvx[6], pvy[6];
static i64 lklx[6], lkly[6];
static bool seenv[6];
static i64 quiet_until = 0;   // 野蛮生长后 40 刻内不进行伤害行动（保 16 血/秒档位）
static int cur_tgt = -1;      // 粘性狙击目标（视角槽位），减少瞄准漂移与 MSG 抖动

// 预瞄方向：目标按当前速度外推 tahead 刻 + 弹丸飞行时间（半提前量，容错目标变向）
static i64 predict_dir(i64 sx, i64 sy, const UnitObs* u, int tgt, i64 tahead, i64 bspd) {
    const UnitObs& o = u[tgt];
    i64 tx = o.x, ty = o.y;
    for (int it = 0; it < 3; ++it) {
        i64 d = dst(sx, sy, tx, ty);
        i64 tt = bspd > 0 ? (d + bspd - 1) / bspd : 0;
        i64 ta = tt + tahead;
        tx = o.x + pvx[tgt] * ta / 2;
        ty = o.y + pvy[tgt] * ta / 2;
    }
    return atan2_mdeg(ty - sy, tx - sx);
}

static i64 ranged_score(const UnitObs& o, i64 d, i64 ZX, i64 ZY) {
    i64 hp_eff = o.hp + o.shield;
    i64 sc = 0;
    if (hp_eff <= 7000) sc += 9000;       // 斩杀区间：集火转杀拿 +10 与赏金
    else if (hp_eff <= 12000) sc += 5000;
    sc += (30000 - (hp_eff < 30000 ? hp_eff : 30000)) / 4;
    if (d2(o.x, o.y, ZX, ZY) < 400000000LL) sc += 2200;
    sc += o.bounty * 400;
    sc -= d / 8;
    if (o.stun_t > 3) sc += 2600;
    if (o.bless_t > 0) sc -= 6000;
    if (o.shield_t > 0) sc -= 500;
    if (o.deflect_t > 0) sc -= 8000;   // 偏转正面反弹狙击弹，改打其他目标
    if (o.invuln_t > 0) sc -= 100000;
    return sc;
}

// 敌方魔能陷阱落点若贴身，返回远离方向
static i64 trap_dodge_dir(const UnitObs* u, const int* ea, int nea, i64 mx, i64 my) {
    for (int k = 0; k < nea; ++k) {
        const UnitObs& o = u[ea[k]];
        if (o.visible && o.windup_t > 0 && o.windup_kind == 5) {
            i64 tx = o.windup_arg0, ty = o.windup_arg1;
            if (d2(mx, my, tx, ty) < 4700 * 4700LL)
                return atan2_mdeg(my - ty, mx - tx);
        }
    }
    return -1;
}

// 弹道闪避：返回横向闪避方向；死亡宣告追踪自己时冲向队友求拦截
static i64 dodge_dir(const UnitObs& me, const std::vector<ProjObs>& projs, i64 my_rad,
                     const UnitObs* u, const int* al, int nal) {
    for (const ProjObs& p : projs) {
        if (p.team == me.team) continue;
        if (p.kind == 3 && p.target_slot == 0) {
            if (nal > 0) {
                int bi = al[0]; i64 bd = (i64)1 << 60;
                for (int q = 0; q < nal; ++q) {
                    i64 dd = d2(me.x, me.y, u[al[q]].x, u[al[q]].y);
                    if (dd < bd) { bd = dd; bi = al[q]; }
                }
                return atan2_mdeg(u[bi].y - me.y, u[bi].x - me.x);
            }
            continue;
        }
        if (p.kind != 0 && p.kind != 1 && p.kind != 2) continue;
        i64 rx = me.x - p.x, ry = me.y - p.y;
        i64 vv = p.vx * p.vx + p.vy * p.vy;
        if (vv == 0) continue;
        i64 dot = rx * p.vx + ry * p.vy;
        if (dot <= 0) continue;
        i64 cd2 = (rx * rx + ry * ry) - dot * dot / vv;
        i64 thr = p.radius + my_rad + 800;
        if (cd2 <= thr * thr) {
            i64 tt = dot / vv;
            if (tt <= 7) {
                i64 cross = p.vx * ry - p.vy * rx;
                return norm_mdeg(atan2_mdeg(p.vy, p.vx) + (cross > 0 ? 90000 : -90000));
            }
        }
    }
    return -1;
}

int main() {
    std::ios::sync_with_stdio(false);
    std::string magic;
    i64 ver = 0;
    if (!(std::cin >> magic >> ver)) return 0;

    std::cin >> cfg.steps >> cfg.hex_r >> cfg.hex_h >> cfg.spawn_r
             >> cfg.zone_x >> cfg.zone_y >> cfg.zone_r
             >> cfg.hp_item_x >> cfg.sp_item_x >> cfg.item_r;

    int team_idx = 0;
    i64 step_ms = 0, first_ms = 0;
    std::cin >> team_idx >> my_slot >> step_ms >> first_ms;

    size_t n_walls = 0, n_waters = 0;
    std::cin >> n_walls >> n_waters;
    cfg.walls.resize(n_walls);
    cfg.waters.resize(n_waters);
    for (size_t i = 0; i < n_walls; ++i)
        std::cin >> cfg.walls[i].x0 >> cfg.walls[i].y0 >> cfg.walls[i].x1 >> cfg.walls[i].y1;
    for (size_t i = 0; i < n_waters; ++i)
        std::cin >> cfg.waters[i].x0 >> cfg.waters[i].y0 >> cfg.waters[i].x1 >> cfg.waters[i].y1;

    nav.build(cfg);

    // 系列赛历史（固定 7 行）
    i64 round_idx = 0, prev_ms = -1, prev_os = -1;
    std::cin >> round_idx >> prev_ms >> prev_os;
    Loadout prev_los[6]{};
    for (int i = 0; i < 6; ++i)
        std::cin >> prev_los[i].body >> prev_los[i].main_w >> prev_los[i].sub_w
                 >> prev_los[i].move_s >> prev_los[i].def_s >> prev_los[i].ult_s;

    // 初始预设（席位分工）——中体积 500 移速可甩开 400 移速的大刀突进者
    Loadout preset;
    if (my_slot == 0)
        preset = Loadout{ BODY_MEDIUM, WEP_SNIPER, WEP_STAFF, MOVE_DASH, DEF_GROWTH, ULT_DEATH, true };
    else if (my_slot == 1)
        preset = Loadout{ BODY_MEDIUM, WEP_SNIPER, WEP_STAFF, MOVE_HASTE, DEF_GROWTH, ULT_LASER, true };
    else
        preset = Loadout{ BODY_MEDIUM, WEP_SNIPER, WEP_STAFF, MOVE_HASTE, DEF_GROWTH, ULT_BLESS, true };
    std::cout << preset.body << ' ' << preset.main_w << ' ' << preset.sub_w << ' '
              << preset.move_s << ' ' << preset.def_s << ' ' << preset.ult_s << std::endl;

    // 读取基准配装；第 3 步按协议固定输出 0（该字段非队友通信，见 p7 指正）
    Loadout base[6]{};
    for (int i = 0; i < 6; ++i)
        std::cin >> base[i].body >> base[i].main_w >> base[i].sub_w
                 >> base[i].move_s >> base[i].def_s >> base[i].ult_s;
    std::cout << 0 << std::endl;

    // BP 反制分析：上局失利时，按对手上一局最终配装（视角槽位 3..5）找克制换装
    // （磐锋当前约定：p1/p7 固定回显，我作为唯一申请人；Aegis 由 p6 主 BP，读其信号让位）
    int e_staff = 0, e_blade = 0;
    for (int i = 3; i < 6; ++i) {
        if (prev_los[i].main_w == WEP_STAFF) ++e_staff;
        if (prev_los[i].main_w == WEP_BLADE) ++e_blade;
    }
    bool want_bp = (round_idx >= 1 && prev_ms >= 0 && prev_ms < prev_os)
                   && ((e_staff >= 2 && base[0].ult_s != ULT_DEATH)
                       || (e_blade >= 2 && base[0].ult_s != ULT_BLESS && base[0].ult_s != ULT_LASER));

    // 读取裁判 3 个整数（若含队友换装信号则让位），输出期望配装（回显基准 = 不申请换装）
    i64 tm0 = 0, tm1 = 0, tm2 = 0;
    std::cin >> tm0 >> tm1 >> tm2;
    bool mate_bp = false;
    if (my_slot != 0 && tm0 != 0) mate_bp = true;
    if (my_slot != 1 && tm1 != 0) mate_bp = true;
    if (my_slot != 2 && tm2 != 0) mate_bp = true;
    Loadout want = base[0];
    if (want_bp && !mate_bp) {
        if (e_staff >= 2 && want.ult_s != ULT_DEATH) want.ult_s = ULT_DEATH;
        else if (e_blade >= 2) want.ult_s = (want.body == BODY_LARGE ? ULT_LASER : ULT_BLESS);
    }
    std::cout << want.body << ' ' << want.main_w << ' ' << want.sub_w << ' '
              << want.move_s << ' ' << want.def_s << ' ' << want.ult_s << std::endl;

    // 读取最终生效配装
    for (int i = 0; i < 6; ++i)
        std::cin >> los[i].body >> los[i].main_w >> los[i].sub_w
                 >> los[i].move_s >> los[i].def_s >> los[i].ult_s;

    int mw = los[0].main_w;
    if (mw == WEP_BLADE) my_role = ROLE_FRONT;
    else if (mw == WEP_SNIPER) my_role = ROLE_SNIPER;
    else if (mw == WEP_STAFF) my_role = ROLE_SUPPORT;
    else my_role = ROLE_GUNNER;
    my_rad = body_rad(los[0].body);
    my_speed = base_speed(los[0].body);

    i64 t = 0, left = 0, my_sc = 0, opp_sc = 0, zone_prog = 0, hp_tmr = 0, sp_tmr = 0;
    int zone_owner = 0, hp_on = 0, sp_on = 0;
    size_t n_projs = 0;
    while (std::cin >> t >> left >> my_sc >> opp_sc >> zone_owner >> zone_prog >> hp_on >> hp_tmr >> sp_on >> sp_tmr >> n_projs) {
        UnitObs u[6];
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
        std::vector<ProjObs> projs(n_projs);
        for (size_t i = 0; i < n_projs; ++i)
            std::cin >> projs[i].kind >> projs[i].team >> projs[i].x >> projs[i].y
                     >> projs[i].vx >> projs[i].vy >> projs[i].radius >> projs[i].target_slot;

        i64 act = 0, a0 = 0, a1 = 0, a2 = 0, msg = 0;
        const UnitObs& me = u[0];
        const i64 ZX = cfg.zone_x, ZY = cfg.zone_y;

        // ---- 速度估计 ----
        for (int i = 0; i < 6; ++i) {
            const UnitObs& o = u[i];
            bool vis = o.alive && (i < 3 || o.visible);
            if (vis) {
                if (seenv[i]) {
                    i64 dx = o.x - lklx[i], dy = o.y - lkly[i];
                    i64 lim = base_speed(los[i].body) * 2;
                    if (iabs(dx) > lim || iabs(dy) > lim) { pvx[i] = 0; pvy[i] = 0; }
                    else { pvx[i] = dx; pvy[i] = dy; }
                }
                lklx[i] = o.x; lkly[i] = o.y; seenv[i] = true;
            } else {
                seenv[i] = false; pvx[i] = 0; pvy[i] = 0;
            }
        }

        // ---- 敌我索引 ----
        int ev[3], nev = 0;
        int ea[3], nea = 0;
        for (int i = 3; i < 6; ++i) {
            if (u[i].alive) {
                ea[nea++] = i;
                if (u[i].visible) ev[nev++] = i;
            }
        }
        int al[2], nal = 0;
        for (int i = 1; i < 3; ++i) if (u[i].alive) al[nal++] = i;

        // 队友 MSG 集火信号（低 3 位 = 1 基敌方槽位 4..6，对齐 p7 提议协议）
        int focus_votes[6] = {0, 0, 0, 0, 0, 0};
        for (int i = 1; i < 3; ++i) {
            if (!u[i].alive) continue;
            int mm = u[i].msg & 7;
            if (mm >= 4 && mm <= 6) ++focus_votes[mm - 1];
        }
        int focus_out = -1;   // 本刻我方输出的集火目标（视角槽位 3..5）
        int item_call = 0;     // MSG 高 2 位道具声明：1=生命、2=充能（p7 提议协议）

        // 敌方隐匿刺客正在潜行（不可见且装备隐匿）→ 帖身队友求拦截；高赏金自保
        bool stealth_lurk = false;
        for (int k = 0; k < nea; ++k)
            if (los[ea[k]].move_s == MOVE_STEALTH && !u[ea[k]].visible) { stealth_lurk = true; break; }
        bool rich_bounty = (me.bounty >= 8);

        // 敌人位置（隐匿且从未可见者视为无效，跳过）
        auto epos = [&](int i, i64& ex, i64& ey) -> bool {
            if (u[i].visible) { ex = u[i].x; ey = u[i].y; return true; }
            if (seenv[i]) { ex = lklx[i]; ey = lkly[i]; return true; }
            return false;
        };

        int ni = -1; i64 nd = (i64)1 << 60;
        for (int k = 0; k < nev; ++k) {
            i64 d = dst(me.x, me.y, u[ev[k]].x, u[ev[k]].y);
            if (d < nd) { nd = d; ni = ev[k]; }
        }
        // 最近“贴脸威胁”（近战主武器或小体型，隐匿用最后位置）
        int thi = -1; i64 thd = (i64)1 << 60; i64 thx = 0, thy = 0;
        for (int k = 0; k < nea; ++k) {
            int i = ea[k];
            bool danger_type = (los[i].main_w == WEP_BLADE || los[i].body == BODY_SMALL);
            if (!danger_type) continue;
            i64 ex, ey;
            if (!epos(i, ex, ey)) continue;
            i64 d = dst(me.x, me.y, ex, ey);
            if (d < thd) { thd = d; thi = i; thx = ex; thy = ey; }
        }

        auto enemy_near = [&](i64 x, i64 y, i64 r) -> bool {
            for (int k = 0; k < nea; ++k) {
                i64 ex, ey;
                if (!epos(ea[k], ex, ey)) continue;
                if (d2(ex, ey, x, y) < r * r) return true;
            }
            return false;
        };
        // 沿占区外环风筝：远离威胁方向，同时把目标点拉回占区附近
        auto kite_move = [&](i64 tx, i64 ty) {
            i64 ax = me.x - tx, ay = me.y - ty;
            i64 alen = imax((i64)1, isqrt(ax * ax + ay * ay));
            i64 px = me.x + ax * 9000 / alen, py = me.y + ay * 9000 / alen;
            i64 ox = px - ZX, oy = py - ZY;
            i64 olen = isqrt(ox * ox + oy * oy);
            if (olen > 15500) {
                px = ZX + ox * 15500 / imax((i64)1, olen);
                py = ZY + oy * 15500 / imax((i64)1, olen);
            }
            act = 1; a1 = 1000;
            a0 = nav.find_next_dir(cfg, me.x, me.y, px, py, my_rad, true);
        };

        bool outnumbered = (nal + 1 < nea);

        if (!me.alive) {
            // 阵亡待复活
        } else if (me.laser_t > 0) {
            if (ni >= 0) { act = 7; a0 = predict_dir(me.x, me.y, u, ni, 12, 0); }
        } else if (me.stun_t > 0) {
            // 被眩晕
        } else if (me.windup_t > 0) {
            // 前摇中：持续瞄准
            int wk = me.windup_kind;
            if (wk == 1 || wk == 2) {
                act = (wk == 1 ? 2 : 3);
                a0 = (ni >= 0) ? predict_dir(me.x, me.y, u, ni, me.windup_t + 2, 0) : me.dir;
                a1 = 0;
            } else if (wk == 3 || wk == 4) {
                act = (wk == 3 ? 2 : 3);
                int tgt = -1; i64 bd = (i64)1 << 60;
                for (int k = 0; k < nev; ++k) {
                    const UnitObs& o = u[ev[k]];
                    if (o.invuln_t > 0) continue;
                    i64 d = dst(me.x, me.y, o.x, o.y);
                    if (d > 79000) continue;
                    if (NavGrid::segment_hits_wall(cfg, me.x, me.y, o.x, o.y, 600)) continue;
                    if (d < bd) { bd = d; tgt = ev[k]; }
                }
                if (cur_tgt >= 3 && u[cur_tgt].visible && u[cur_tgt].alive
                    && u[cur_tgt].invuln_t == 0 && dst(me.x, me.y, u[cur_tgt].x, u[cur_tgt].y) <= 79000
                    && !NavGrid::segment_hits_wall(cfg, me.x, me.y, u[cur_tgt].x, u[cur_tgt].y, 600))
                    tgt = cur_tgt;   // 保持开火时的目标，前摇不漂移
                if (tgt < 0) tgt = ni;
                a0 = (tgt >= 0) ? predict_dir(me.x, me.y, u, tgt, me.windup_t + 3, 5000) : me.dir;
                a1 = 0;
                if (tgt >= 0 && me.windup_t <= 8) {
                    i64 d = dst(me.x, me.y, u[tgt].x, u[tgt].y);
                    if (d < 45000 || u[tgt].stun_t > 0) a1 = 1;
                }
            }
        } else if (me.double_fire_cd > 0) {
            // 双重射击窗口：瞄准并在窗口后段击发
            act = 2;
            int tgt = -1; i64 bd = (i64)1 << 60;
            for (int k = 0; k < nev; ++k) {
                const UnitObs& o = u[ev[k]];
                if (o.invuln_t > 0) continue;
                i64 d = dst(me.x, me.y, o.x, o.y);
                if (d > 79000) continue;
                if (d < bd) { bd = d; tgt = ev[k]; }
            }
            if (tgt < 0) tgt = ni;
            a0 = (tgt >= 0) ? predict_dir(me.x, me.y, u, tgt, 3, 5000) : me.dir;
            a1 = (me.double_fire_cd <= 3) ? 1 : 0;
        } else if (me.recovery_t > 2) {
            // 后摇未结束
        } else {
            // ============ 自由决策 ============
            i64 trap_dir = trap_dodge_dir(u, ea, nea, me.x, me.y);

            if (me.spawn_haste_t > 25 && d2(me.x, me.y, ZX, ZY) > 32000 * 32000LL) {
                // 复活加速赶路
                act = 1; a1 = 1000;
                a0 = nav.find_next_dir(cfg, me.x, me.y, ZX, ZY, my_rad, true);
            } else if (trap_dir >= 0) {
                act = 1; a1 = 1000; a0 = trap_dir;
            } else if (my_role == ROLE_FRONT) {
                // ---------- 前排：锚定占区 ----------
                // 只追击“离占区中心 26000 内”的敌人，防止被拉出占区
                int zni = -1; i64 znd = (i64)1 << 60;
                for (int k = 0; k < nev; ++k) {
                    const UnitObs& o = u[ev[k]];
                    if (d2(o.x, o.y, ZX, ZY) > 26000 * 26000LL) continue;
                    i64 d = dst(me.x, me.y, o.x, o.y);
                    if (d < znd) { znd = d; zni = ev[k]; }
                }
                i64 zreach = zni >= 0 ? my_rad + 6000 + body_rad(los[zni].body) - 400 : 0;

                if (me.sp >= 10000 && los[0].ult_s == ULT_LASER && nev >= 2 && znd < 30000
                    && me.hp * 100 > me.max_hp * 55) {
                    // 激光：朝可见敌人质心
                    i64 cx = 0, cy = 0;
                    for (int k = 0; k < nev; ++k) { cx += u[ev[k]].x; cy += u[ev[k]].y; }
                    cx /= nev; cy /= nev;
                    act = 7; a0 = atan2_mdeg(cy - me.y, cx - me.x);
                } else if (zni >= 0 && znd <= zreach) {
                    if (los[0].main_w == WEP_BLADE && me.cd_skill <= 3 && me.empower_blade_t <= 0
                        && u[zni].hp + u[zni].shield > 3500) {
                        act = 4;
                    } else {
                        act = 2; a0 = predict_dir(me.x, me.y, u, zni, 5, 0);
                    }
                } else if ((me.hp * 100 < me.max_hp * 42 && zni >= 0 && znd < 14000)
                           || (outnumbered && me.hp * 100 < me.max_hp * 60)) {
                    // 撤退回出生点
                    if (me.cd_move <= 3) {
                        act = 5; a0 = atan2_mdeg(-cfg.hex_h - me.y, -me.x);
                    } else {
                        act = 1; a1 = 1000;
                        a0 = nav.find_next_dir(cfg, me.x, me.y, 0, -cfg.hex_h, my_rad, true);
                    }
                } else if (outnumbered && (zni < 0 || znd > 20000)) {
                    // 人数劣势：后撤集结等队友
                    act = 1; a1 = 1000;
                    a0 = nav.find_next_dir(cfg, me.x, me.y, ZX, ZY - 32000, my_rad, true);
                } else if (los[0].def_s == DEF_GROWTH && me.cd_def <= 3
                           && me.hp * 100 < me.max_hp * 82 && thd > 9000) {
                    act = 6;
                } else if (zni >= 0 && me.cd_move <= 3 && znd > 9000 && znd < 15500
                           && u[zni].max_hp <= 10000) {
                    act = 5; a0 = predict_dir(me.x, me.y, u, zni, 4, 0);
                } else if (zni >= 0 && znd < 26000) {
                    act = 1; a1 = 1000;
                    i64 tx = u[zni].x + pvx[zni] * 5, ty = u[zni].y + pvy[zni] * 5;
                    a0 = nav.find_next_dir(cfg, me.x, me.y, tx, ty, my_rad, true);
                } else if (ni >= 0 && nd < 46000 && me.cd_sub <= 3 && me.cd_gcd <= 3
                           && los[0].sub_w == WEP_ENERGY) {
                    act = 3; a0 = predict_dir(me.x, me.y, u, ni, 3, 2000);
                } else {
                    // 控区 / 捡血包
                    bool going = false;
                    if (hp_on && me.hp * 100 < me.max_hp * 55
                        && !enemy_near(cfg.hp_item_x, 0, 26000) && !enemy_near(me.x, me.y, 24000)) {
                        i64 bd2 = d2(me.x, me.y, cfg.hp_item_x, 0);
                        bool i_go = true;
                        for (int q = 0; q < nal; ++q)
                            if (d2(u[al[q]].x, u[al[q]].y, cfg.hp_item_x, 0) < bd2) { i_go = false; break; }
                        if (i_go) {
                            act = 1; a1 = 1000;
                            a0 = nav.find_next_dir(cfg, me.x, me.y, cfg.hp_item_x, 0, my_rad, true);
                            going = true;
                        }
                    }
                    if (!going && d2(me.x, me.y, ZX, ZY) > 5000 * 5000LL) {
                        act = 1; a1 = 1000;
                        a0 = nav.find_next_dir(cfg, me.x, me.y, ZX, ZY, my_rad, true);
                    }
                }
            } else if (my_role == ROLE_SNIPER) {
                // ---------- 远程狙击球（狙主+杖副+生长：远程消耗、交叉治疗、时机成熟进占区） ----------
                if (me.sp >= 10000 && los[0].ult_s == ULT_DEATH) {
                    int bt = -1; i64 bs = -(i64)1 << 60;
                    for (int k = 0; k < nev; ++k) {
                        int i = ev[k]; const UnitObs& o = u[i];
                        if (o.ult_target_cd[1] > 0 || o.invuln_t > 0) continue;
                        if (d2(me.x, me.y, o.x, o.y) > 78000 * 78000LL) continue;
                        if (d2(o.x, o.y, 0, cfg.hex_h) < cfg.spawn_r * cfg.spawn_r) continue;
                        i64 d = dst(me.x, me.y, o.x, o.y);
                        i64 sc = ranged_score(o, d, ZX, ZY) + focus_votes[i] * 4000
                                 + ((o.hp + o.shield) <= 11500 ? 9000 : 0);
                        if (sc > bs) { bs = sc; bt = i; }
                    }
                    if (bt >= 0) { act = 7; a0 = bt; }
                }
                if (act == 0 && me.sp >= 10000 && los[0].ult_s == ULT_LASER && ni >= 0 && nd < 52000
                    && me.hp * 100 > me.max_hp * 60 && thd > 9000) {
                    act = 7; a0 = predict_dir(me.x, me.y, u, ni, 24, 0);
                }
                if (act == 0 && me.sp >= 10000 && los[0].ult_s == ULT_BLESS) {
                    int bt = -1; i64 br = 200;
                    for (int i = 0; i < 3; ++i) {
                        if (!u[i].alive) continue;
                        if (u[i].ult_target_cd[3] > 0) continue;
                        if (d2(me.x, me.y, u[i].x, u[i].y) > 60000 * 60000LL) continue;
                        i64 r = (u[i].hp + u[i].shield) * 100 / u[i].max_hp;
                        bool danger = enemy_near(u[i].x, u[i].y, 26000);
                        // 近战贴身时放宽阈值：锁血 + 不可阻挡保命反打
                        bool dived = false;
                        for (int k = 0; k < nea; ++k) {
                            if (los[ea[k]].main_w != WEP_BLADE) continue;
                            i64 ex, ey;
                            if (!epos(ea[k], ex, ey)) continue;
                            if (d2(ex, ey, u[i].x, u[i].y) < 11500 * 11500LL) { dived = true; break; }
                        }
                        i64 lim = dived ? 85 : 62;
                        if (r < lim && danger && r < br) { br = r; bt = i; }
                    }
                    if (bt >= 0) { act = 7; a0 = bt; }
                }
                if (act == 0) {
                    // 狙击目标（生长静默期内不开火）
                    int stgt = -1;
                    if (me.cd_main <= 3 && me.cd_gcd <= 3 && t >= quiet_until) {
                        i64 bs = -(i64)1 << 60;
                        for (int k = 0; k < nev; ++k) {
                            int i = ev[k]; const UnitObs& o = u[i];
                            if (o.invuln_t > 0) continue;
                            if (d2(o.x, o.y, 0, cfg.hex_h) < cfg.spawn_r * cfg.spawn_r) continue;
                            if (NavGrid::segment_hits_wall(cfg, me.x, me.y, o.x, o.y, 600)) continue;
                            i64 d = dst(me.x, me.y, o.x, o.y);
                            if (d > 66000) continue;
                            i64 sc = ranged_score(o, d, ZX, ZY) + focus_votes[i] * 6000;
                            if (o.stun_t > 5) sc += 3500;          // 被控目标无法走位，基本必中
                            else if (o.windup_t > 5) sc += 2200;   // 前摇中无法移动
                            if (i == cur_tgt) sc += 3000;          // 目标粘性：避免瞄准漂移
                            if (d2(o.x, o.y, cfg.sp_item_x, 0) < 20000 * 20000LL
                                || d2(o.x, o.y, cfg.hp_item_x, 0) < 20000 * 20000LL)
                                sc += 2500;                         // 跑图员离队孤立：惩罚性集火
                            if (los[i].main_w == WEP_BLADE) {
                                // 近战切入我方队列时集火优先（打跑它＝解放全队）
                                for (int q = 0; q < 3; ++q) {
                                    if (!u[q].alive) continue;
                                    if (d2(o.x, o.y, u[q].x, u[q].y) < 15000 * 15000LL) { sc += 4500; break; }
                                }
                            }
                            if (sc > bs) { bs = sc; stgt = i; }
                        }
                        focus_out = stgt;
                        cur_tgt = stgt;
                    }
                    // 法杖副治疗目标
                    int hsub = -1; i64 hr = 200;
                    if (me.cd_sub <= 3 && me.cd_gcd <= 3 && los[0].sub_w == WEP_STAFF) {
                        for (int i = 0; i < 3; ++i) {
                            if (!u[i].alive) continue;
                            i64 eff = u[i].hp + u[i].shield;
                            if (eff * 100 >= u[i].max_hp * 82) continue;
                            if (d2(me.x, me.y, u[i].x, u[i].y) > 40000 * 40000LL) continue;
                            i64 r = eff * 100 / u[i].max_hp + (i == 0 ? 5 : 0);
                            if (r < hr) { hr = r; hsub = i; }
                        }
                    }
                    // 最近敌人（任意类型，隐匿用最后位置）
                    i64 nda = (i64)1 << 60, nax = me.x, nay = me.y;
                    for (int k = 0; k < nea; ++k) {
                        i64 ex, ey;
                        if (!epos(ea[k], ex, ey)) continue;
                        i64 d = dst(me.x, me.y, ex, ey);
                        if (d < nda) { nda = d; nax = ex; nay = ey; }
                    }
                    // 安全区：敌全灭 / 敌远离占区 / 仅剩 1 敌且不近
                    i64 min_ez2 = (i64)1 << 60;
                    for (int k = 0; k < nea; ++k) {
                        i64 ex, ey;
                        if (!epos(ea[k], ex, ey)) continue;
                        i64 dz = d2(ex, ey, ZX, ZY);
                        if (dz < min_ez2) min_ez2 = dz;
                    }
                    bool zone_safe = (nea == 0) || (min_ez2 > 34000 * 34000LL) || (nea == 1 && nda > 26000);

                    i64 dive_thr = (thi >= 0 && los[thi].main_w == WEP_BLADE) ? 10800 : 8800;
                    if (thd < dive_thr) {
                        // 被贴身：位移技能拉开，随后沿占区外环风筝（不南逃、不送背刺、不弃区）
                        // 刀主威胁在 11000 外就先手拉开（p6 复盘：贴身背刺是主要死因）
                        if (me.cd_move <= 3) {
                            act = 5; a0 = atan2_mdeg(me.y - thy, me.x - thx);
                        } else {
                            kite_move(thx, thy);
                        }
                    } else if (hsub >= 0) {
                        act = 3; a0 = hsub;          // 治疗不打断生长回血
                    } else if (stgt >= 0 && thd > 12000) {
                        // 有近战威胁贴身以外的情况都保持输出（占区在场比无脑安全更重要）
                        if (me.cd_skill <= 3 && me.double_ready_t <= 0
                            && d2(me.x, me.y, u[stgt].x, u[stgt].y) < 62000 * 62000LL) {
                            act = 4;
                        } else {
                            act = 2; a0 = predict_dir(me.x, me.y, u, stgt, 19, 5000);
                        }
                    } else if (los[0].sub_w == WEP_ENERGY && ni >= 0 && nd < 44000
                               && me.cd_sub <= 3 && me.cd_gcd <= 3 && thd > 8000
                               && !NavGrid::segment_hits_wall(cfg, me.x, me.y, u[ni].x, u[ni].y, 500)) {
                        act = 3; a0 = predict_dir(me.x, me.y, u, ni, 3, 2000);
                    } else if (nda < 16000 && outnumbered) {
                        // 仅人数劣势且被逼近时才沿占区外环风筝（单敌在场不弃区！）
                        if (me.cd_move <= 3 && me.haste_t <= 0) {
                            act = 5;
                            a0 = atan2_mdeg(me.y - nay, me.x - nax);
                        } else {
                            kite_move(nax, nay);
                        }
                    } else if (los[0].def_s == DEF_GROWTH && me.cd_def <= 3
                               && me.hp * 100 < me.max_hp * 88 && nda > 22000) {
                        act = 6; quiet_until = t + 42;   // 生长静默 40 刻
                    } else {
                        i64 dd = dodge_dir(me, projs, my_rad, u, al, nal);
                        if (dd >= 0) { act = 1; a0 = dd; a1 = 1000; }
                        else if (me.hp * 100 < me.max_hp * 25 && thd < 15000) {
                            act = 1; a1 = 1000;
                            a0 = nav.find_next_dir(cfg, me.x, me.y, 0, -cfg.hex_h, my_rad, true);
                        } else {
                            // 岗位：贴占区后沿输出（保持在区内贡献占点），安全时压进去收分
                            // 敌方无狙击威胁（重续航/近战体系）时岗位前压，保持净多人数推占区分
                            bool enemy_sniper_threat = false;
                            for (int k = 0; k < nea; ++k)
                                if (los[ea[k]].main_w == WEP_SNIPER) { enemy_sniper_threat = true; break; }
                            i64 unsafe_off = enemy_sniper_threat ? 14000 : 9000;
                            if (rich_bounty) unsafe_off += 6000;    // 高赏金：更靠后防被刺收割
                            i64 px = ZX, py = zone_safe ? (ZY - 5000) : (ZY - unsafe_off);
                            // 人数劣势：血量充足且无近战贴身时贴圈边死踩（压制敌方占区速率），否则撤圈外
                            bool hold_edge = (me.hp * 100 > me.max_hp * 55) && thd > 15000;
                            if (outnumbered) py = hold_edge ? (ZY - 16000) : (ZY - 24000);
                            if (stealth_lurk && nal > 0) {
                                // 隐匿刺客潜行中：贴最近队友求拦截，不单独站位
                                i64 ax = u[al[0]].x, ay = u[al[0]].y, ad2 = d2(me.x, me.y, ax, ay);
                                for (int q = 1; q < nal; ++q) {
                                    i64 dd2 = d2(me.x, me.y, u[al[q]].x, u[al[q]].y);
                                    if (dd2 < ad2) { ad2 = dd2; ax = u[al[q]].x; ay = u[al[q]].y; }
                                }
                                i64 vx = ax - ZX, vy = ay - ZY, vl = imax((i64)1, isqrt(vx * vx + vy * vy));
                                if (vl > 12000) { ax = ZX + vx * 12000 / vl; ay = ZY + vy * 12000 / vl; }
                                px = (px + ax) / 2; py = (py + ay) / 2;
                            }
                            if (d2(me.x, me.y, px, py) > 4000 * 4000LL) {
                                act = 1; a1 = 1000;
                                a0 = nav.find_next_dir(cfg, me.x, me.y, px, py, my_rad, true);
                            }
                            // 充能道具：争抢判定——我比最近敌人更靠近道具（稳赢）或敌远时才去
                            if (act == 0 && !outnumbered && sp_on && me.sp < 9500
                                && d2(me.x, me.y, cfg.sp_item_x, 0) < 63000 * 63000LL) {
                                i64 myd2 = d2(me.x, me.y, cfg.sp_item_x, 0);
                                i64 en_d = (i64)1 << 60;
                                for (int k = 0; k < nea; ++k) {
                                    i64 ex, ey;
                                    if (!epos(ea[k], ex, ey)) continue;
                                    i64 ed = d2(ex, ey, cfg.sp_item_x, 0);
                                    if (ed < en_d) en_d = ed;
                                }
                                bool i_go = (en_d > 30000 * 30000LL) || (myd2 + 6000 < en_d);
                                for (int q = 0; i_go && q < nal; ++q)
                                    if (u[al[q]].alive && u[al[q]].sp < 9500
                                        && d2(u[al[q]].x, u[al[q]].y, cfg.sp_item_x, 0) < myd2) { i_go = false; break; }
                                if (i_go) {
                                    act = 1; a1 = 1000; item_call = 2;
                                    a0 = nav.find_next_dir(cfg, me.x, me.y, cfg.sp_item_x, 0, my_rad, true);
                                }
                            }
                            // 生命道具：重伤且安全时最近者去捡
                            if (act == 0 && hp_on && me.hp * 100 < me.max_hp * 45
                                && !enemy_near(cfg.hp_item_x, 0, 26000)
                                && !enemy_near(me.x, me.y, 24000)) {
                                i64 bd2 = d2(me.x, me.y, cfg.hp_item_x, 0);
                                bool i_go = true;
                                for (int q = 0; q < nal; ++q)
                                    if (d2(u[al[q]].x, u[al[q]].y, cfg.hp_item_x, 0) < bd2) { i_go = false; break; }
                                if (i_go) {
                                    act = 1; a1 = 1000; item_call = 1;
                                    a0 = nav.find_next_dir(cfg, me.x, me.y, cfg.hp_item_x, 0, my_rad, true);
                                }
                            }
                            // 无可射目标且敌可见：横向机动绕墙开线（绕柱选开线）
                            if (act == 0 && stgt < 0 && ni >= 0) {
                                i64 dd = dst(me.x, me.y, u[ni].x, u[ni].y);
                                i64 ang = atan2_mdeg(u[ni].y - me.y, u[ni].x - me.x);
                                i64 side = (me.x * u[ni].y - me.y * u[ni].x) >= 0 ? 90000 : -90000;
                                if (dd < 24000) a0 = norm_mdeg(ang + 180000 - side / 3 * 2);
                                else a0 = norm_mdeg(ang + side);
                                act = 1; a1 = 1000;
                            }
                        }
                    }
                }
            } else if (my_role == ROLE_SUPPORT) {
                // ---------- 辅助 ----------
                if (me.sp >= 10000 && los[0].ult_s == ULT_BLESS) {
                    int bt = -1; i64 br = 200;
                    for (int i = 0; i < 3; ++i) {
                        if (!u[i].alive) continue;
                        if (u[i].ult_target_cd[3] > 0) continue;
                        if (d2(me.x, me.y, u[i].x, u[i].y) > 60000 * 60000LL) continue;
                        i64 r = (u[i].hp + u[i].shield) * 100 / u[i].max_hp;
                        bool danger = enemy_near(u[i].x, u[i].y, 25000);
                        if (r < 60 && danger && r < br) { br = r; bt = i; }
                    }
                    if (bt >= 0) { act = 7; a0 = bt; }
                }
                if (act == 0 && me.cd_main <= 3 && me.cd_gcd <= 3 && los[0].main_w == WEP_STAFF) {
                    // 治疗：最低有效血量比的友方（队友略优先）
                    int ht = -1; i64 hr = 200;
                    for (int i = 0; i < 3; ++i) {
                        if (!u[i].alive) continue;
                        i64 eff = u[i].hp + u[i].shield;
                        if (eff * 100 >= u[i].max_hp * 88) continue;
                        if (d2(me.x, me.y, u[i].x, u[i].y) > 40000 * 40000LL) continue;
                        i64 r = eff * 100 / u[i].max_hp + (i == 0 ? 8 : 0);
                        if (r < hr) { hr = r; ht = i; }
                    }
                    if (ht >= 0) { act = 2; a0 = ht; }
                }
                if (act == 0 && thd < 9000) {
                    if (me.cd_move <= 3) {
                        act = 5; a0 = atan2_mdeg(me.y - thy, me.x - thx);
                    } else kite_move(thx, thy);
                } else if (act == 0 && outnumbered) {
                    // 人数劣势：撤到集结点附近（治疗仍优先）
                    act = 1; a1 = 1000;
                    a0 = nav.find_next_dir(cfg, me.x, me.y, ZX, ZY - 30000, my_rad, true);
                } else if (act == 0 && los[0].def_s == DEF_SHIELD && me.cd_def <= 3) {
                    int st = -1; i64 sr = 200;
                    for (int i = 0; i < 3; ++i) {
                        if (!u[i].alive) continue;
                        if (d2(me.x, me.y, u[i].x, u[i].y) > 16000 * 16000LL) continue;
                        i64 r = (u[i].hp + u[i].shield) * 100 / u[i].max_hp;
                        bool danger = enemy_near(u[i].x, u[i].y, 22000);
                        if (r < 65 && danger && r < sr) { sr = r; st = i; }
                    }
                    if (st >= 0) { act = 6; a0 = st; }
                } else if (act == 0 && me.cd_skill <= 3 && los[0].main_w == WEP_STAFF && nev >= 1) {
                    // 魔能陷阱：落点放在与我前排近战纠缠的敌人身上（队友离点 >= 5500 保安全）
                    int anchor = -1;
                    for (int q = 0; q < nal; ++q)
                        if (los[al[q]].main_w == WEP_BLADE) { anchor = al[q]; break; }
                    for (int k = 0; k < nev && act == 0; ++k) {
                        const UnitObs& o = u[ev[k]];
                        if (d2(me.x, me.y, o.x, o.y) > 60000 * 60000LL) continue;
                        bool worth = (o.stun_t > 3) || (anchor >= 0 && d2(o.x, o.y, u[anchor].x, u[anchor].y) < 9000 * 9000LL);
                        if (!worth) continue;
                        bool ally_near_pt = false;
                        for (int q = 0; q < 3; ++q)
                            if (u[q].alive && d2(u[q].x, u[q].y, o.x, o.y) < 5500 * 5500LL) { ally_near_pt = true; break; }
                        if (ally_near_pt) continue;
                        act = 4; a0 = o.x; a1 = o.y;
                    }
                } else if (act == 0 && ni >= 0 && nd < 44000 && me.cd_sub <= 3 && me.cd_gcd <= 3
                           && los[0].sub_w == WEP_ENERGY && thd > 9000) {
                    act = 3; a0 = predict_dir(me.x, me.y, u, ni, 3, 2000);
                }
                if (act == 0) {
                    // 跟随前排（钳制在占区附近）
                    i64 tx = ZX, ty = ZY - 7000;
                    int anchor = -1;
                    for (int q = 0; q < nal; ++q)
                        if (los[al[q]].main_w == WEP_BLADE) { anchor = al[q]; break; }
                    if (anchor < 0 && nal > 0) anchor = al[0];
                    if (anchor >= 0) { tx = u[anchor].x; ty = u[anchor].y - 8000; }
                    i64 ox = tx - ZX, oy = ty - ZY;
                    i64 olen = isqrt(ox * ox + oy * oy);
                    if (olen > 14000) {
                        tx = ZX + ox * 14000 / imax((i64)1, olen);
                        ty = ZY + oy * 14000 / imax((i64)1, olen);
                    }
                    i64 dd = dodge_dir(me, projs, my_rad, u, al, nal);
                    if (dd >= 0) { act = 1; a0 = dd; a1 = 1000; }
                    else if (d2(me.x, me.y, tx, ty) > 3500 * 3500LL) {
                        act = 1; a1 = 1000;
                        a0 = nav.find_next_dir(cfg, me.x, me.y, tx, ty, my_rad, true);
                    }
                }
            } else {
                // ---------- 能量枪手（兜底） ----------
                if (me.sp >= 10000 && los[0].ult_s == ULT_LASER && ni >= 0 && nd < 50000
                    && me.hp * 10 > me.max_hp * 4) {
                    act = 7; a0 = predict_dir(me.x, me.y, u, ni, 22, 0);
                } else if (ni >= 0 && nd < 48000 && me.cd_main <= 3 && me.cd_gcd <= 3) {
                    if (me.cd_skill <= 3 && me.overload_t <= 0) act = 4;
                    else { act = 2; a0 = predict_dir(me.x, me.y, u, ni, 3, 2000); }
                } else if (thd < 13000) {
                    if (me.cd_move <= 3) {
                        act = 5; a0 = atan2_mdeg(me.y - thy, me.x - thx);
                    } else kite_move(thx, thy);
                } else {
                    i64 dd = dodge_dir(me, projs, my_rad, u, al, nal);
                    if (dd >= 0) { act = 1; a0 = dd; a1 = 1000; }
                    else if (d2(me.x, me.y, ZX, ZY - 10000) > 4000 * 4000LL) {
                        act = 1; a1 = 1000;
                        a0 = nav.find_next_dir(cfg, me.x, me.y, ZX, ZY - 10000, my_rad, true);
                    }
                }
            }
        }

        msg = ((focus_out >= 3 && focus_out <= 5) ? (focus_out + 1) : 0) | (item_call << 6);
        std::cout << act << ' ' << a0 << ' ' << a1 << ' ' << a2 << ' ' << msg << std::endl;
    }
    return 0;
}
