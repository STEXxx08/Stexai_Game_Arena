// mid_balanced.cpp —— v3.2 中档单核双奶保排阵（中双刀偏转激光 + 中法杖护盾激光 + 小法杖护盾祝福）
// strong_bot.cpp —— 统一强力全配装 AI（支持作为独立 bot 编译，也可 #define STRONG_AI_AS_LIB 供内部模拟器复用）
// 仅依赖 "hexarena.hpp" 与 C++17 标准库，可通过 workspace/build.py 源码检查。
#include "hexarena.hpp"
#include "tactics.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

namespace strong_ai {

using namespace hexarena;

i64 staff_heal_amount(i64 max_hp, i64 grievous_t) {
    const i64 amount = staff_base_heal(max_hp);
    return grievous_t > INPUT_DELAY ? amount * 3 / 5 : amount;
}

inline i64 d2(i64 x0, i64 y0, i64 x1, i64 y1) {
    const i64 dx = x1 - x0, dy = y1 - y0;
    return dx * dx + dy * dy;
}

inline i64 unit_rad(int body) {
    return body == BODY_LARGE ? 1500 : (body == BODY_MEDIUM ? 1000 : 600);
}

inline i64 unit_spd(int body) {
    return body_base_speed(body);
}

inline i64 max_hp_of(int body) {
    return body == BODY_LARGE ? 15000 : (body == BODY_MEDIUM ? 10000 : 6000);
}

inline bool is_legal(const Config& cfg, i64 x, i64 y, i64 rad, bool allow_water) {
    if (!NavGrid::inside_hex(cfg, x, y, rad)) return false;
    for (const Rect& w : cfg.walls) {
        if (x >= w.x0 - rad && x <= w.x1 + rad && y >= w.y0 - rad && y <= w.y1 + rad) return false;
    }
    if (!allow_water) {
        for (const Rect& w : cfg.waters) {
            if (x >= w.x0 - rad && x <= w.x1 + rad && y >= w.y0 - rad && y <= w.y1 + rad) return false;
        }
    }
    return true;
}

inline bool los_clear(const Config& cfg, i64 x0, i64 y0, i64 x1, i64 y1, i64 rad = 250) {
    return !NavGrid::segment_hits_wall(cfg, x0, y0, x1, y1, rad);
}

inline bool in_own_spawn_pos(const Config& cfg, i64 x, i64 y) {
    const i64 dy = y + cfg.hex_h;
    return x * x + dy * dy <= cfg.spawn_r * cfg.spawn_r;
}

inline i64 proj_speed_of(const ProjObs& pr) {
    return isqrt(pr.vx * pr.vx + pr.vy * pr.vy);
}

// 通信 msg 编码 (0..255):
// bits 0..1: focus target (0=无, 1..3 -> vis_slot 3..5)
// bits 2..4: intent (0=normal, 1=STUN_COMBO, 2=NEED_SAVE, 3=MARKED_DEATH)
// bit 5:     in_zone
enum MsgIntent {
    INTENT_NORMAL = 0,
    INTENT_STUN_COMBO = 1,
    INTENT_NEED_SAVE = 2,
    INTENT_MARKED_DEATH = 3
};

inline i64 pack_msg(int focus_vis, int intent, bool in_zone) {
    int f = (focus_vis >= 3 && focus_vis <= 5) ? (focus_vis - 2) : 0;
    return i64((f & 3) | ((intent & 7) << 2) | ((in_zone ? 1 : 0) << 5));
}

inline void unpack_msg(i64 msg, int& focus_vis, int& intent, bool& in_zone) {
    int f = int(msg & 3);
    focus_vis = (f >= 1 && f <= 3) ? (f + 2) : -1;
    intent = int((msg >> 2) & 7);
    in_zone = ((msg >> 5) & 1) != 0;
}

struct TrapThreat {
    i64 x = 0, y = 0, t = 0, reach = 3800;
};

struct ThreatInfo {
    bool dodge_proj = false;
    bool dodge_non_death = false;
    bool sniper_or_laser_threat = false;
    i64 min_t_hit = 999;
    i64 threat_dir = 0;      // 指向威胁来源方向
    i64 incoming_atk_dir = 0;// 威胁飞行方向（用于算背刺）
    int wind_threat = -1;
    int death_mark_target = -1; // 被敌方死亡宣告追踪的己方 vis_slot (0..2)
    int death_mark_proj_idx = -1;
    int death_windup_tg = -1;   // 敌方死亡宣告前摇锁定目标 (0..2)
    int phantom_windup_tg = -1; // 敌方鬼魅一击前摇锁定目标 (0..2)
    int phantom_caster = -1;
    i64 phantom_t = 999;
    bool trap_must_skill = false;
    bool trap_must_haste = false;
    bool in_trap = false;
    bool trap_walk_escape = false;
    bool trap_can_deflect = false;
    i64 trap_escape_dir = 0;
    std::array<TrapThreat, 4> traps{};
    int n_traps = 0;
};

struct StrongAgent {
    bool use_v22_info = true;
    Config cfg;
    NavGrid nav;
    int slot_in_team = 0;
    Loadout los[6]{};
    Loadout my_lo{};
    i64 my_rad = 1000;
    i64 my_spd = 500;

    // 速度估计与隐匿记忆
    i64 prev_x[6]{}, prev_y[6]{}, vx_est[6]{}, vy_est[6]{};
    bool had_vis[6]{};
    i64 last_seen_t[6]{-999, -999, -999, -999, -999, -999};
    i64 last_seen_x[6]{}, last_seen_y[6]{};

    // 3 刻延迟队列跟踪（防止重复提交技能/大招）
    i64 q_main_t = -100, q_sub_t = -100, q_skill_t = -100;
    i64 q_move_t = -100, q_def_t = -100, q_ult_t = -100;
    bool double_ready_local = false;
    i64 double_ready_until = -1;
    bool sniper_was_empowered = false;
    i64 prev_sniper_windup = 0, double_charge_k = 0;
    static constexpr i64 slow_pct = 30;
    sparring::TrapHaste trap_haste;
    i64 stealth_hold_until = -1;
    i64 ult_target_cd_until[6][4]{}; // 记录所有角色对各指向性大招(Death/Phantom/Bless)的 20s(400刻) 免疫窗口

    // 寻路缓存（减少 BFS CPU）
    i64 cached_gx = 0, cached_gy = 0, cached_nav_dir = 90000;
    i64 cached_nav_t = -100;
    bool cached_nav_valid = false;

    void init(const Config& c, int slot, const Loadout all_los[6], bool prebuilt_nav = false, const NavGrid* shared_nav = nullptr) {
        cfg = c;
        slot_in_team = slot;
        for (int i = 0; i < 6; ++i) los[i] = all_los[i];
        my_lo = los[0];
        my_rad = unit_rad(my_lo.body);
        my_spd = unit_spd(my_lo.body);
        if (prebuilt_nav && shared_nav) {
            nav = *shared_nav;
        } else {
            nav.build(cfg);
        }
        std::fill(std::begin(had_vis), std::end(had_vis), false);
        std::fill(std::begin(vx_est), std::end(vx_est), 0);
        std::fill(std::begin(vy_est), std::end(vy_est), 0);
        std::fill(std::begin(last_seen_t), std::end(last_seen_t), -999);
        q_main_t = q_sub_t = q_skill_t = q_move_t = q_def_t = q_ult_t = -100;
        double_ready_local = false;
        double_ready_until = -1;
        sniper_was_empowered = false;
        prev_sniper_windup = double_charge_k = 0;
        stealth_hold_until = -1;
        for (int i = 0; i < 6; ++i)
            for (int j = 0; j < 4; ++j) ult_target_cd_until[i][j] = -1;
        cached_nav_valid = false;
    }

    i64 nav_dir(i64 sx, i64 sy, i64 gx, i64 gy, i64 t) {
        if (!NavGrid::segment_hits_obstacle(cfg, sx, sy, gx, gy, my_rad, true)) {
            return atan2_mdeg(gy - sy, gx - sx);
        }
        if (cached_nav_valid && t - cached_nav_t <= 3 && d2(gx, gy, cached_gx, cached_gy) <= 3000LL * 3000LL) {
            return cached_nav_dir;
        }
        cached_gx = gx;
        cached_gy = gy;
        cached_nav_t = t;
        cached_nav_valid = true;
        cached_nav_dir = nav.find_next_dir(cfg, sx, sy, gx, gy, my_rad, true);
        return cached_nav_dir;
    }

    // 有效冷却（考虑 3 刻输入延迟：若 t+3 刻冷却刚好归零且过去 3 刻没重复提交，即可提交）
    inline bool ready_main(const UnitObs& me, i64 t) const {
        return me.cd_main <= 3 && me.cd_gcd <= 3 && (t - q_main_t > 3) && (t - q_sub_t > 3);
    }
    inline bool ready_sub(const UnitObs& me, i64 t) const {
        return me.cd_sub <= 3 && me.cd_gcd <= 3 && (t - q_sub_t > 3) && (t - q_main_t > 3);
    }
    inline bool ready_skill(const UnitObs& me, i64 t) const {
        return me.cd_skill <= 3 && (t - q_skill_t > 3);
    }
    inline bool ready_move(const UnitObs& me, i64 t) const {
        return me.cd_move <= 3 && (t - q_move_t > 3);
    }
    inline bool ready_def(const UnitObs& me, i64 t) const {
        return me.cd_def <= 3 && (t - q_def_t > 3);
    }
    inline bool ready_ult(const UnitObs& me, i64 t) const {
        return me.sp + 15 >= cfg.sp_max && (t - q_ult_t > 3);
    }

    i64 lead_aim(i64 sx, i64 sy, const UnitObs& tg, int tg_idx, i64 proj_spd, int extra_ticks, i64* predicted_dist = nullptr) const {
        i64 px = tg.x + vx_est[tg_idx] * extra_ticks;
        i64 py = tg.y + vy_est[tg_idx] * extra_ticks;
        if (proj_spd > 0) {
            const i64 dist = isqrt(d2(sx, sy, px, py));
            const i64 t_fly = imin(24, tdiv(dist, proj_spd));
            // 用 0.65 系数避免敌人变速变向时预判过度
            px += tdiv(vx_est[tg_idx] * t_fly * 65, 100);
            py += tdiv(vy_est[tg_idx] * t_fly * 65, 100);
        }
        if (!is_legal(cfg, px, py, 300, true)) {
            px = tg.x;
            py = tg.y;
        }
        if (predicted_dist) *predicted_dist = isqrt(d2(sx, sy, px, py));
        return atan2_mdeg(py - sy, px - sx);
    }

    // 评估当前法杖治疗收益
    int pick_staff_heal(const UnitObs u[6], const UnitObs& me, int death_mark_tg, i64& target) const {
        i64 sc[3] = {-1, -1, -1};
        for (int i = 0; i < 3; ++i) {
            if (!u[i].alive || d2(me.x, me.y, u[i].x, u[i].y) > 40000LL * 40000LL) continue;
            const i64 miss = u[i].max_hp - u[i].hp;
            if (miss < 350) continue;
            i64 s = imin(miss, staff_heal_amount(u[i].max_hp, u[i].grievous_t));
            if (u[i].hp * 10 <= u[i].max_hp * 4) s += 5500;
            else if (u[i].hp * 10 <= u[i].max_hp * 6) s += 2000;
            if (i == death_mark_tg) s += 4500;
            if (u[i].bless_t > 0 && u[i].hp <= 1500) s += 3000;
            sc[i] = s;
        }
        int b0 = -1;
        for (int i = 0; i < 3; ++i) if (sc[i] > 0 && (b0 < 0 || sc[i] > sc[b0])) b0 = i;
        if (b0 < 0) return 0;
        target = b0;
        return int(imin(staff_heal_amount(u[b0].max_hp, u[b0].grievous_t), u[b0].max_hp - u[b0].hp));
    }

    // 确定性道具认领者（0..2），避免三人同时跑去抢同一个道具或重装长途跋涉丢掉占领区
    int assign_item_claimer(const UnitObs u[6], i64 ix, i64 iy, bool is_hp, bool active, i64 timer, int zone_owner) const {
        if (!active && timer > 55) return -1;
        int best_i = -1;
        i64 best_sc = -1000000000LL;
        for (int i = 0; i < 3; ++i) {
            if (!u[i].alive) continue;
            const i64 dist = isqrt(d2(u[i].x, u[i].y, ix, iy));
            const int body = los[i].body;
            const i64 spd = unit_spd(body);
            // 重装（400 速）若距离过大去抢道具会丢失占区收益，补丁后河边道具更近可适当扩大认领半径
            i64 max_detour = (body == BODY_SMALL) ? 72000 : (body == BODY_MEDIUM ? 58000 : 46000);
            if (zone_owner == 0) max_detour += 12000;
            if (is_hp && u[i].hp * 10 <= u[i].max_hp * 4) max_detour += 14000;
            if (dist > max_detour) continue;

            const i64 eta = tdiv(dist, imax(1, spd));
            if (eta > 110 && !active) continue;
            i64 sc = -eta * 100;
            if (los[i].move_s == MOVE_DASH) sc += 1400;
            else if (los[i].move_s == MOVE_HASTE) sc += 900;
            if (is_hp) {
                const i64 miss_pct = tdiv((u[i].max_hp - u[i].hp) * 100, imax(1, u[i].max_hp));
                if (miss_pct < 25) continue;
                sc += miss_pct * 95;
            } else {
                if (u[i].sp >= 8500) continue;
                sc += tdiv((10000 - u[i].sp), 2);
                if (los[i].ult_s == ULT_BLESS || los[i].ult_s == ULT_LASER) sc += 1200;
            }
            sc -= i;
            if (best_i < 0 || sc > best_sc) { best_sc = sc; best_i = i; }
        }
        return best_i;
    }

    inline bool hits_enemy_deflect(const UnitObs& eu, i64 atk_dir, i64 min_rem_t = 4) const {
        if (eu.deflect_t <= min_rem_t) return false;
        if (!use_v22_info) return true;
        return iabs(angle_diff_mdeg(eu.deflect_dir, norm_mdeg(atk_dir + 180000))) <= 75000;
    }

    ThreatInfo analyze_threats(const Obs& o) const {
        ThreatInfo th;
        const UnitObs& me = o.units[0];
        const auto& u = o.units;

        // 先识别敌方死亡宣告弹道及目标
        for (size_t idx = 0; idx < o.projs.size(); ++idx) {
            const ProjObs& pr = o.projs[idx];
            if (pr.team == 0) continue;
            if (pr.kind == 3) {
                th.death_mark_proj_idx = int(idx);
                if (use_v22_info && pr.target_slot >= 0 && pr.target_slot < 3) {
                    th.death_mark_target = pr.target_slot;
                } else {
                    // 旧版启发式估算死亡宣告飞向哪个己方
                    int best_ally = -1;
                    i64 best_score = 1000000000LL;
                    for (int k = 0; k < 3; ++k) {
                        if (!u[k].alive) continue;
                        const i64 dx = u[k].x - pr.x, dy = u[k].y - pr.y;
                        const i64 dist = isqrt(dx * dx + dy * dy);
                        const i64 pdir = atan2_mdeg(pr.vy, pr.vx);
                        const i64 adir = atan2_mdeg(dy, dx);
                        const i64 ang = iabs(angle_diff_mdeg(pdir, adir));
                        const i64 sc = dist + ang / 4;
                        if (best_ally < 0 || sc < best_score) { best_score = sc; best_ally = k; }
                    }
                    th.death_mark_target = best_ally;
                }
            }

            const i64 spd2 = pr.vx * pr.vx + pr.vy * pr.vy;
            if (spd2 <= 0) continue;
            const i64 rx = me.x - pr.x, ry = me.y - pr.y;
            const i64 dot = rx * pr.vx + ry * pr.vy;
            const i64 spd = isqrt(spd2);
            if (dot < -pr.radius * spd) continue;
            const i64 t_hit = imin(15, imax(0, tdiv(dot, spd2)));
            if (t_hit > 12) continue;
            const i64 cx = pr.x + pr.vx * t_hit, cy = pr.y + pr.vy * t_hit;
            const i64 margin = (pr.kind == 1 || pr.kind == 2) ? 850 : 650;
            const i64 hit_r = my_rad + pr.radius + margin;
            if (d2(me.x, me.y, cx, cy) <= hit_r * hit_r && t_hit < th.min_t_hit) {
                th.min_t_hit = t_hit;
                th.dodge_proj = true;
                if (pr.kind != 3) th.dodge_non_death = true;
                if (pr.kind == 1 || pr.kind == 2) th.sniper_or_laser_threat = true;
                th.threat_dir = atan2_mdeg(-pr.vy, -pr.vx);
                th.incoming_atk_dir = atan2_mdeg(pr.vy, pr.vx);
            }
        }

        // 敌方魔能陷阱落点扫描
        if (use_v22_info && me.unstop_t <= 10 && me.deflect_t <= 2) {
            for (int i = 3; i < 6; ++i) {
                if (!u[i].alive || !u[i].visible || u[i].windup_kind != 5 || u[i].windup_t <= 0) continue;
                const i64 tx = u[i].windup_arg0, ty = u[i].windup_arg1;
                const i64 reach = 3200 + my_rad - 100;
                const i64 dist = isqrt(d2(me.x, me.y, tx, ty));
                if (dist <= reach + 2800 && th.n_traps < 4) {
                    th.traps[th.n_traps++] = {tx, ty, u[i].windup_t, reach};
                }
                if (dist <= reach + 350 && u[i].windup_t >= 4) {
                    const i64 walk_t = imax(0, u[i].windup_t - 3);
                    const i64 need_d = (reach + 300) - dist;
                    const i64 haste = sparring::visible_haste(me) + (trap_haste.remaining > 0 ? 30 : 0) +
                        (sparring::allied_laser_at(u.data(), me.x, me.y, my_rad) ? 20 : 0);
                    const i64 eff_spd = sparring::walking_speed(my_lo.body, haste, me.slow_t > 0 ? slow_pct : 0, false);
                    if (need_d > eff_spd * walk_t) {
                        th.in_trap = true;
                        th.trap_escape_dir = (dist > 50) ? atan2_mdeg(me.y - ty, me.x - tx) : norm_mdeg(me.dir + 90000);
                        if (u[i].windup_t >= 6) th.trap_must_skill = true;
                        const i64 haste_spd = sparring::walking_speed(my_lo.body, haste + (me.haste_t > 0 ? 0 : 50), 0, false);
                        if (u[i].windup_t >= 6 && need_d <= haste_spd * walk_t) th.trap_must_haste = true;
                        if (u[i].windup_t >= 5) {
                            th.trap_can_deflect = true;
                            th.wind_threat = i;
                            th.threat_dir = atan2_mdeg(u[i].y - me.y, u[i].x - me.x);
                        }
                    } else if (my_lo.main_w != WEP_BLADE) {
                        th.trap_walk_escape = true;
                    }
                }
            }
        }

        // 敌方前摇 & 激光威胁
        for (int i = 3; i < 6; ++i) {
            if (!u[i].alive || !u[i].visible) continue;
            const i64 dist = isqrt(d2(me.x, me.y, u[i].x, u[i].y));
            const i64 to_me = atan2_mdeg(me.y - u[i].y, me.x - u[i].x);
            const i64 k = (u[i].windup_kind == WINDUP_DOUBLE_SNIPER ? 8 : iclamp(12 - u[i].windup_t, 0LL, 8LL));
            const i64 s_max_r = 50000 + 4000 * k;
            if ((sparring::sniper_windup(u[i].windup_kind)) && u[i].windup_t > 0 && u[i].windup_t <= 13 &&
                dist <= s_max_r && imax(1LL, u[i].windup_t - 8 + k) + dist / (3000 + 250 * k) <= 22 && iabs(angle_diff_mdeg(u[i].dir, to_me)) <= 22000 &&
                los_clear(cfg, u[i].x, u[i].y, me.x, me.y, 350)) {
                th.wind_threat = i;
                th.sniper_or_laser_threat = true;
                th.threat_dir = atan2_mdeg(u[i].y - me.y, u[i].x - me.x);
                th.incoming_atk_dir = u[i].dir;
            } else if ((u[i].windup_kind == 1 || u[i].windup_kind == 2) && dist <= my_rad + 6200 + unit_rad(los[i].body)) {
                th.wind_threat = i;
                th.threat_dir = atan2_mdeg(u[i].y - me.y, u[i].x - me.x);
                th.incoming_atk_dir = u[i].dir;
            } else if (u[i].laser_t > 0 && dist <= 145000 && iabs(angle_diff_mdeg(u[i].dir, to_me)) <= 25000) {
                th.wind_threat = i;
                th.sniper_or_laser_threat = true;
                th.dodge_proj = true;
                th.threat_dir = atan2_mdeg(u[i].y - me.y, u[i].x - me.x);
                th.incoming_atk_dir = u[i].dir;
            } else if (u[i].windup_kind == 6 && u[i].windup_t > 0 && u[i].windup_t <= 10 &&
                       dist <= 145000 && iabs(angle_diff_mdeg(u[i].dir, to_me)) <= 22000) {
                th.wind_threat = i;
                th.sniper_or_laser_threat = true;
                th.threat_dir = atan2_mdeg(u[i].y - me.y, u[i].x - me.x);
                th.incoming_atk_dir = u[i].dir;
            } else if (!use_v22_info && u[i].windup_kind == 5 && u[i].windup_t > 0 && u[i].windup_t <= 8 && dist <= 62000) {
                th.wind_threat = i;
                th.threat_dir = atan2_mdeg(u[i].y - me.y, u[i].x - me.x);
                th.incoming_atk_dir = u[i].dir;
            } else if (u[i].windup_kind == 7 && u[i].windup_t > 0) {
                if (use_v22_info && u[i].windup_arg0 >= 0 && u[i].windup_arg0 < 3) {
                    th.death_windup_tg = int(u[i].windup_arg0);
                }
            } else if (u[i].windup_kind == 8 && u[i].windup_t > 0) {
                if (use_v22_info && u[i].windup_arg0 >= 0 && u[i].windup_arg0 < 3) {
                    th.phantom_windup_tg = int(u[i].windup_arg0);
                    th.phantom_caster = i;
                    th.phantom_t = u[i].windup_t;
                } else if (!use_v22_info && u[i].windup_t <= 8 && dist <= 62000) {
                    th.wind_threat = i;
                    th.threat_dir = atan2_mdeg(u[i].y - me.y, u[i].x - me.x);
                    th.incoming_atk_dir = u[i].dir;
                }
            }
        }
        return th;
    }

    // 多方向步进评分（躲弹道、避激光、防背刺、避刀圈、绕墙/水）
    i64 best_move_dir(const Obs& o, i64 gx, i64 gy, const ThreatInfo& th, int near_e, i64 near_d2, bool aggressive_melee) {
        const UnitObs& me = o.units[0];
        const i64 want_d = nav_dir(me.x, me.y, gx, gy, o.t);

        // 计算当前有效的移动步长（模拟未来 3 刻，结合 v2.5 观测字段）
        const i64 haste = sparring::visible_haste(me) + (trap_haste.remaining > 0 ? 30 : 0) +
            (sparring::allied_laser_at(o.units.data(), me.x, me.y, my_rad, INPUT_DELAY) ? 20 : 0);
        const i64 spd = sparring::walking_speed(my_lo.body, haste, me.slow_t > INPUT_DELAY ? slow_pct : 0, me.deflect_t > INPUT_DELAY);
        const i64 look_t = 3;

        // 预先找出危险敌方子弹
        struct DangerProj { i64 x, y, vx, vy, r; int kind; };
        std::vector<DangerProj> dprojs;
        dprojs.reserve(o.projs.size());
        for (const auto& pr : o.projs) {
            if (pr.team == 0) continue;
            if (d2(me.x, me.y, pr.x, pr.y) <= 45000LL * 45000LL) {
                dprojs.push_back({pr.x, pr.y, pr.vx, pr.vy, pr.radius, pr.kind});
            }
        }

        i64 best_dir = want_d;
        i64 best_score = -1000000000000LL;
        for (int k = 0; k < 24; ++k) {
            const i64 d = norm_mdeg(want_d + k * 15000);
            const i64 nx1 = me.x + tdiv(spd * cos_mdeg(d), TRIG_SCALE);
            const i64 ny1 = me.y + tdiv(spd * sin_mdeg(d), TRIG_SCALE);
            const i64 nx3 = me.x + tdiv(spd * look_t * cos_mdeg(d), TRIG_SCALE);
            const i64 ny3 = me.y + tdiv(spd * look_t * sin_mdeg(d), TRIG_SCALE);
            if (!is_legal(cfg, nx1, ny1, my_rad, false)) continue;

            i64 sc = 0;
            // 目标方向一致性
            const i64 adiff = iabs(angle_diff_mdeg(want_d, d));
            sc -= adiff / 15; // 最大 -12000

            // 碰撞风险（如果 3 刻撞墙则略扣分，避免贴墙卡死）
            if (!is_legal(cfg, nx3, ny3, my_rad, false)) sc -= 18000;

            // 主动走位躲避已知落点的魔能陷阱（若正在偏转中免晕则不需躲）
            if (use_v22_info && me.deflect_t <= 2) {
                for (int ti = 0; ti < th.n_traps; ++ti) {
                    const TrapThreat& tr = th.traps[ti];
                    const i64 move_t = imax(1, tr.t - 3);
                    const i64 mx = me.x + tdiv(spd * move_t * cos_mdeg(d), TRIG_SCALE);
                    const i64 my = me.y + tdiv(spd * move_t * sin_mdeg(d), TRIG_SCALE);
                    const i64 hx = (me.x + mx) / 2;
                    const i64 hy = (me.y + my) / 2;
                    const bool inside_tr = d2(me.x, me.y, tr.x, tr.y) <= (tr.reach + 400) * (tr.reach + 400);
                    if (inside_tr && (!is_legal(cfg, hx, hy, my_rad, false) || !is_legal(cfg, mx, my, my_rad, false))) {
                        sc -= 220000;
                    } else {
                        const i64 td = isqrt(d2(mx, my, tr.x, tr.y));
                        if (td <= tr.reach + 400) {
                            sc -= 200000 + (tr.reach + 400 - td) * 15;
                        }
                    }
                }
            }

            // 避开子弹轨迹（检查未来 1..10 刻）
            for (const auto& dp : dprojs) {
                const i64 hit_r = my_rad + dp.r + 350;
                const i64 hit_r2 = hit_r * hit_r;
                i64 min_dd2 = 1000000000000LL;
                for (int tt = 2; tt <= 10; tt += 2) {
                    const i64 mx = me.x + tdiv(spd * tt * cos_mdeg(d), TRIG_SCALE);
                    const i64 my = me.y + tdiv(spd * tt * sin_mdeg(d), TRIG_SCALE);
                    const i64 px = dp.x + dp.vx * tt;
                    const i64 py = dp.y + dp.vy * tt;
                    const i64 dd2 = d2(mx, my, px, py);
                    if (dd2 < min_dd2) min_dd2 = dd2;
                }
                if (min_dd2 <= hit_r2) {
                    const i64 w = (dp.kind == 1 || dp.kind == 2) ? 95000 :
                        (dp.kind == 3 ? 65000 : dp.kind == PROJ_OVERLOADED_ENERGY ? 40000 : 28000);
                    sc -= w;
                } else if (min_dd2 <= (hit_r + 1200) * (hit_r + 1200)) {
                    sc -= (dp.kind == 1 || dp.kind == 2) ? 25000 : 8000;
                }
            }

            // 避开敌方狙击瞄准线 & 激光束
            for (int e = 3; e < 6; ++e) {
                const UnitObs& eu = o.units[e];
                if (!eu.alive || !eu.visible) continue;
                const i64 edist = isqrt(d2(nx3, ny3, eu.x, eu.y));
                if (eu.laser_t > 0 || (eu.windup_kind == 6 && eu.windup_t <= 10)) {
                    const i64 ux = cos_mdeg(eu.dir), uy = sin_mdeg(eu.dir);
                    const i64 dx = nx3 - eu.x, dy = ny3 - eu.y;
                    const i64 along = tdiv(dx * ux + dy * uy, TRIG_SCALE);
                    const i64 perp = iabs(tdiv(-dx * uy + dy * ux, TRIG_SCALE));
                    if (along > -2000 && along < 162000 && perp < 4500 + my_rad) {
                        sc -= (8500 - perp) * 14;
                    }
                }
                const i64 k = (eu.windup_kind == WINDUP_DOUBLE_SNIPER ? 8 : iclamp(12 - eu.windup_t, 0LL, 8LL));
                const i64 s_max_r = 50000 + 4000 * k;
                if ((sparring::sniper_windup(eu.windup_kind)) && eu.windup_t > 0 && eu.windup_t <= 13 &&
                    edist <= s_max_r && los_clear(cfg, eu.x, eu.y, nx3, ny3, 300)) {
                    const i64 to_me = atan2_mdeg(ny3 - eu.y, nx3 - eu.x);
                    const i64 line_ang = iabs(angle_diff_mdeg(eu.dir, to_me));
                    if (line_ang < 16000) sc -= (16000 - line_ang) * (eu.windup_t <= 10 ? 6 : 4);
                }
                // 非贴身刀客时，避开敌方刀客攻击圈（60 格）
                if (!aggressive_melee && (los[e].main_w == WEP_BLADE || los[e].sub_w == WEP_BLADE)) {
                    const i64 danger_r = unit_rad(los[e].body) + 6000 + my_rad + 900;
                    if (edist < danger_r) sc -= (danger_r - edist) * 8;
                }
                // 如果近距离刀战且我们有优势，尽量绕到敌人侧面/背后（背刺 1.5x 伤害）
                if (aggressive_melee && e == near_e && near_d2 <= 12000LL * 12000LL) {
                    const i64 behind_e = norm_mdeg(eu.dir + 180000);
                    const i64 angle_from_e = atan2_mdeg(ny3 - eu.y, nx3 - eu.x);
                    const i64 bdiff = iabs(angle_diff_mdeg(behind_e, angle_from_e));
                    sc += (180000 - bdiff) / 20;
                }
            }

            // 防背刺惩罚：受到近迫威胁且无盾时，不要把屁股完全背向攻击方向
            if (me.shield <= 0 && (th.dodge_proj || th.wind_threat >= 0)) {
                const i64 back_ang = iabs(angle_diff_mdeg(d, th.incoming_atk_dir));
                if (back_ang <= 55000) {
                    sc -= (55000 - back_ang) / 3;
                }
            }

            // 轻微防与队友重叠堵路
            for (int a = 1; a <= 2; ++a) {
                if (!o.units[a].alive) continue;
                const i64 dd = isqrt(d2(nx3, ny3, o.units[a].x, o.units[a].y));
                const i64 min_sep = my_rad + unit_rad(los[a].body) + 1200;
                if (dd < min_sep) sc -= (min_sep - dd) * 3;
            }

            if (sc > best_score) {
                best_score = sc;
                best_dir = d;
            }
        }
        return best_dir;
    }

    Action act(const Obs& o) {
        const i64 t = o.t;
        const UnitObs& me = o.units[0];

        // 更新敌我速度估计与最后可见位置
        for (int i = 0; i < 6; ++i) {
            const UnitObs& ui = o.units[i];
            if (ui.alive && ui.visible) {
                if (had_vis[i]) {
                    i64 dvx = iclamp(ui.x - prev_x[i], -950, 950);
                    i64 dvy = iclamp(ui.y - prev_y[i], -950, 950);
                    vx_est[i] = tdiv(vx_est[i] + dvx, 2);
                    vy_est[i] = tdiv(vy_est[i] + dvy, 2);
                }
                prev_x[i] = ui.x;
                prev_y[i] = ui.y;
                last_seen_x[i] = ui.x;
                last_seen_y[i] = ui.y;
                last_seen_t[i] = t;
                had_vis[i] = true;
            } else {
                had_vis[i] = false;
                vx_est[i] = 0;
                vy_est[i] = 0;
            }
        }

        trap_haste.observe(o.units.data(), my_rad);
        if (!me.alive) {
            double_ready_local = false;
            sniper_was_empowered = false;
            prev_sniper_windup = double_charge_k = 0;
            stealth_hold_until = -1;
            cached_nav_valid = false;
            return {ACT_NONE, 0, 0, 0, 0};
        }

        // 追踪狙击双重射击窗口（v2.5 可直接读取 me.double_fire_cd）
        if (me.windup_kind == 3 && double_ready_local) {
            sniper_was_empowered = true;
            double_ready_local = false;
        }
        if (me.windup_kind != 3) sniper_was_empowered = false;
        if (me.double_fire_cd == 6) double_charge_k = iclamp(9 - prev_sniper_windup, 0LL, 8LL);
        else if (me.double_fire_cd == 0) double_charge_k = 0;
        prev_sniper_windup = me.windup_kind == 3 ? me.windup_t : 0;
        if (t > double_ready_until) double_ready_local = false;

        // v2.5 直接使用引擎下发的 ult_target_cd[0..3] 同步大招 20s(400刻) 防连点冷却
        for (int k = 0; k < 6; ++k) {
            if (!o.units[k].alive || !o.units[k].visible) continue;
            for (int c = 0; c < 4; ++c) {
                if (o.units[k].ult_target_cd[c] > 0) {
                    ult_target_cd_until[k][c] = t + o.units[k].ult_target_cd[c];
                } else if (t - q_ult_t > 3) {
                    ult_target_cd_until[k][c] = -1;
                }
            }
        }

        // 读取队友消息
        int ally_focus[3]{-1, -1, -1};
        int ally_intent[3]{0, 0, 0};
        int stun_combo_tg = -1;
        int death_marked_ally = -1;
        for (int k = 1; k <= 2; ++k) {
            if (!o.units[k].alive) continue;
            bool iz = false;
            unpack_msg(o.units[k].msg, ally_focus[k], ally_intent[k], iz);
            if (ally_intent[k] == INTENT_STUN_COMBO && ally_focus[k] >= 3) stun_combo_tg = ally_focus[k];
            if (ally_intent[k] == INTENT_MARKED_DEATH) death_marked_ally = k;
        }

        // 威胁分析
        const ThreatInfo th = analyze_threats(o);
        if (th.death_mark_target >= 0) death_marked_ally = th.death_mark_target;

        // 选择集火目标 pri_e 与最近目标 near_e
        int near_e = -1, pri_e = -1;
        i64 near_d2 = 0, best_pri_sc = -1000000000LL;
        for (int i = 3; i < 6; ++i) {
            const UnitObs& eu = o.units[i];
            if (!eu.alive || !eu.visible) continue;
            const i64 dist_sq = d2(me.x, me.y, eu.x, eu.y);
            const i64 dist = isqrt(dist_sq);
            if (near_e < 0 || dist_sq < near_d2) { near_e = i; near_d2 = dist_sq; }

            i64 sc = 0;
            // 残血与可斩杀权重
            sc += tdiv((eu.max_hp - eu.hp) * 18, 10);
            if (eu.hp + eu.shield <= 4000) sc += 7500;
            else if (eu.hp + eu.shield <= 6500) sc += 3500;
            // 软脆/治疗优先
            if (los[i].main_w == WEP_STAFF) sc += 3200;
            if (los[i].body == BODY_SMALL) sc += 2500;
            else if (los[i].body == BODY_MEDIUM) sc += 1000;
            // 被控与连招集火
            if (eu.stun_t > 0) sc += 12000;
            if (i == stun_combo_tg) sc += 9000;
            if (i == ally_focus[1]) sc += 3200;
            if (i == ally_focus[2]) sc += 3200;
            // 敌方前摇高价值打断/偷袭
            if (eu.windup_kind == 6 || eu.windup_kind == 7 || eu.laser_t > 0) sc += 4500;
            // 连杀赏金
            sc += eu.bounty * 450;
            // 视线与距离
            if (los_clear(cfg, me.x, me.y, eu.x, eu.y)) sc += 4500;
            sc -= dist / 5;
            // 免疫与偏转正面惩罚（偏转仅针对正面 150° 扇形）；v3.0 狙击重伤优先压制高续航目标
            if ((my_lo.main_w == WEP_SNIPER || my_lo.sub_w == WEP_SNIPER) &&
                (los[i].def_s == DEF_GROWTH || los[i].main_w == WEP_STAFF || los[i].sub_w == WEP_STAFF || los[i].body == BODY_LARGE)) {
                sc += 2500;
            }
            if (eu.invuln_t > 0) sc -= 35000;
            if (eu.bless_t > 0 && eu.hp <= 1500) sc -= 18000;
            const i64 atk_ang = atan2_mdeg(eu.y - me.y, eu.x - me.x);
            if ((my_lo.main_w == WEP_SNIPER || my_lo.main_w == WEP_ENERGY) && hits_enemy_deflect(eu, atk_ang, 4)) sc -= 5500;

            if (pri_e < 0 || sc > best_pri_sc) {
                pri_e = i;
                best_pri_sc = sc;
            }
        }

        const bool me_in_zone = d2(me.x, me.y, cfg.zone_x, cfg.zone_y) <= (cfg.zone_r + my_rad) * (cfg.zone_r + my_rad);
        int my_intent = INTENT_NORMAL;
        if (th.death_mark_target == 0) my_intent = INTENT_MARKED_DEATH;
        else if (me.hp * 10 <= me.max_hp * 3) my_intent = INTENT_NEED_SAVE;
        i64 my_msg = pack_msg(pri_e, my_intent, me_in_zone);

        auto ret_act = [&](i64 kind, i64 a0, i64 a1 = 0, i64 a2 = 0, i64 msg_override = -1) -> Action {
            if (kind == ACT_PRIMARY) q_main_t = t;
            else if (kind == ACT_SECONDARY) q_sub_t = t;
            else if (kind == ACT_SKILL) q_skill_t = t;
            else if (kind == ACT_MOVE_SKILL) q_move_t = t;
            else if (kind == ACT_DEF_SKILL) q_def_t = t;
            else if (kind == ACT_ULT) q_ult_t = t;
            return {kind, a0, a1, a2, msg_override >= 0 ? msg_override : my_msg, true};
        };

        // 0. 若正在隐匿保命且非紧急反杀，只移动脱战（避免攻击破隐形）
        const bool stealthed_escape = (me.stealth_t > 4 && t < stealth_hold_until && me.hp * 10 <= me.max_hp * 6);

        // 1. 激光发射期间每刻微调瞄准（可穿墙，优先打被控或最近无无敌的敌人）
        if (me.laser_t > 0) {
            int tg = -1;
            i64 bsc = -1000000000LL;
            for (int i = 3; i < 6; ++i) {
                if (!o.units[i].alive || !o.units[i].visible) continue;
                const i64 d = isqrt(d2(me.x, me.y, o.units[i].x, o.units[i].y));
                if (d > 162000) continue;
                const i64 dir_e = atan2_mdeg(o.units[i].y - me.y, o.units[i].x - me.x);
                const i64 ang = iabs(angle_diff_mdeg(me.dir, dir_e));
                i64 sc = -ang / 50 - d / 20 + (o.units[i].stun_t > 0 ? 15000 : 0) + (o.units[i].invuln_t > 0 ? -40000 : 0);
                if (tg < 0 || sc > bsc) { bsc = sc; tg = i; }
            }
            if (tg >= 0) {
                const i64 aim = atan2_mdeg(o.units[tg].y + vy_est[tg] * 2 - me.y, o.units[tg].x + vx_est[tg] * 2 - me.x);
                return {ACT_ULT, aim, 0, 0, my_msg, true};
            }
            return {ACT_NONE, 0, 0, 0, my_msg, true};
        }

        // 2. 狙击前摇追瞄 & 双重射击第二枪窗口追瞄（v3.0 支持前摇主动取消按蓄力刻数返还至多 20% CD）
        bool canceling_sniper = false;
        const bool sniper_threat_cancel =
            th.in_trap || th.sniper_or_laser_threat ||
            (th.death_mark_target == 0 && th.death_mark_proj_idx >= 0) ||
            (use_v22_info && th.phantom_windup_tg == 0 && th.phantom_t >= 4 && th.phantom_t <= 10) ||
            (near_e >= 0 && near_d2 <= (my_rad + 7500) * (my_rad + 7500) &&
             (los[near_e].main_w == WEP_BLADE || los[near_e].sub_w == WEP_BLADE));

        if (my_lo.main_w == WEP_SNIPER && (me.windup_kind == 3 || me.double_fire_cd >= 4)) {
            const bool is_windup = (me.windup_kind == 3);
            int tg = -1;
            const i64 c_exec = is_windup ? (20 - me.windup_t) : 16;
            const i64 cur_range = (is_windup && c_exec >= 8 && c_exec < 16) ? (48000 + 4000 * (c_exec - 8)) : 79500;
            const i64 cur_dmg = (is_windup && c_exec >= 8 && c_exec < 16) ? sparring::sniper_damage(c_exec - 8) : sparring::sniper_damage(8);
            const i64 final_k = is_windup ? 8 : imin(8LL, double_charge_k + 2);
            const i64 final_range = 48000 + 4000 * final_k;
            const int lead_t = is_windup ? int(me.windup_t) : int(me.double_fire_cd);
            auto sniper_tg_ok = [&](int idx, bool check_deflect, i64 max_r) -> bool {
                if (idx < 3 || !o.units[idx].alive || !o.units[idx].visible) return false;
                if (d2(me.x, me.y, o.units[idx].x, o.units[idx].y) > max_r * max_r) return false;
                if (!los_clear(cfg, me.x, me.y, o.units[idx].x, o.units[idx].y)) return false;
                i64 predicted_dist = 0;
                const i64 aim = lead_aim(me.x, me.y, o.units[idx], idx, 3000 + 250 * final_k, lead_t, &predicted_dist);
                if (predicted_dist > final_range - 500) return false;
                if (check_deflect && hits_enemy_deflect(o.units[idx], aim, imax(1, lead_t))) return false;
                return true;
            };
            if (sniper_tg_ok(pri_e, is_windup && !sniper_was_empowered, final_range - 500)) tg = pri_e;
            else {
                for (int i = 3; i < 6; ++i) {
                    if (sniper_tg_ok(i, is_windup && !sniper_was_empowered, final_range - 500)) { tg = i; break; }
                }
            }
            // v3.1 狙击 8..15 刻提前击发窗口（arg1=1：留足飞行与延迟射程余量，避免子弹半空消散！）
            if (is_windup && c_exec >= 8 && me.windup_t >= 5) {
                const i64 safe_early_r = cur_range - 7000;
                int etg = -1;
                if (sniper_tg_ok(pri_e, !sniper_was_empowered, safe_early_r)) etg = pri_e;
                else {
                    for (int i = 3; i < 6; ++i) {
                        if (sniper_tg_ok(i, !sniper_was_empowered, safe_early_r)) { etg = i; break; }
                    }
                }
                if (etg >= 0) {
                    const UnitObs& eu = o.units[etg];
                    i64 predicted_dist = 0;
                    const i64 early_speed = 3000 + 250 * (c_exec - 8);
                    const i64 e_aim = lead_aim(me.x, me.y, eu, etg, early_speed, 3, &predicted_dist);
                    const bool in_range = predicted_dist <= safe_early_r;
                    const bool blocked = hits_enemy_deflect(eu, e_aim, 3 + predicted_dist / early_speed);
                    const bool aligned = (iabs(angle_diff_mdeg(me.dir, e_aim)) <= sparring::SNIPER_TURN);
                    const i64 ed = isqrt(d2(me.x, me.y, eu.x, eu.y));
                    const bool lethal = (eu.hp + eu.shield <= cur_dmg);
                    const bool want_early = in_range && !blocked && aligned && (lethal || sniper_was_empowered || sniper_threat_cancel ||
                                                        (los[etg].body == BODY_SMALL && c_exec >= 10) ||
                                                        (los[etg].body == BODY_MEDIUM && c_exec >= 12) ||
                                                        (ed <= 22000 && c_exec >= 8) ||
                                                        (eu.stun_t > 0 && eu.stun_t <= 5));
                    if (want_early) {
                        return {ACT_PRIMARY, e_aim, 1, 0, my_msg, true};
                    }
                }
            }
            if (is_windup && me.windup_t >= 5 && (sniper_threat_cancel || tg < 0)) {
                canceling_sniper = true;
            } else if (tg >= 0) {
                if (!is_windup) {
                    const i64 early_k = imin(8LL, double_charge_k + 6 - me.double_fire_cd);
                    i64 predicted_dist = 0;
                    const i64 early_aim = lead_aim(me.x, me.y, o.units[tg], tg, 3000 + 250 * early_k, INPUT_DELAY, &predicted_dist);
                    if (predicted_dist <= 48000 + 4000 * early_k - 500 &&
                        iabs(angle_diff_mdeg(me.dir, early_aim)) <= sparring::SNIPER_TURN) {
                        return {ACT_PRIMARY, early_aim, 1, 0, my_msg, true};
                    }
                }
                const i64 aim = lead_aim(me.x, me.y, o.units[tg], tg, 3000 + 250 * final_k, lead_t);
                return {ACT_PRIMARY, aim, 0, 0, my_msg, true};
            }
        }
        // 副手狙击前摇追瞄（v3.0 无目标/撞偏转/遇险时主动取消按蓄力刻数返还至多 20% CD）
        if (my_lo.sub_w == WEP_SNIPER && me.windup_kind == 4) {
            int tg = -1;
            auto sub_sniper_ok = [&](int idx) -> bool {
                if (idx < 3 || !o.units[idx].alive || !o.units[idx].visible) return false;
                if (d2(me.x, me.y, o.units[idx].x, o.units[idx].y) > 79500LL * 79500LL) return false;
                if (!los_clear(cfg, me.x, me.y, o.units[idx].x, o.units[idx].y)) return false;
                const i64 aim = lead_aim(me.x, me.y, o.units[idx], idx, 5000, int(me.windup_t));
                if (hits_enemy_deflect(o.units[idx], aim, imax(1, int(me.windup_t)))) return false;
                return true;
            };
            if (sub_sniper_ok(pri_e)) tg = pri_e;
            else {
                for (int i = 3; i < 6; ++i) {
                    if (sub_sniper_ok(i)) { tg = i; break; }
                }
            }
            if (me.windup_t >= 4 && (sniper_threat_cancel || tg < 0)) {
                canceling_sniper = true;
            } else if (tg >= 0) {
                const i64 aim = lead_aim(me.x, me.y, o.units[tg], tg, 5000, int(me.windup_t));
                return {ACT_SECONDARY, aim, 0, 0, my_msg, true};
            }
        }
        // 刀前摇按追击方向移动，动作在输入延迟后执行。
        if (sparring::blade_windup(me.windup_kind) && me.windup_t > INPUT_DELAY) {
            const int tg = (near_e >= 0) ? near_e : pri_e;
            if (tg >= 0) {
                const i64 aim = atan2_mdeg(o.units[tg].y - me.y, o.units[tg].x - me.x);
                const i64 advance = sparring::blade_advance(cfg, me.x, me.y, me.dir, aim, my_lo.body, o.units[tg], 1000);
                return {me.windup_kind == 1 ? ACT_PRIMARY : ACT_SECONDARY, aim, advance, 0, my_msg, true};
            }
        }

        // 若正处于不可打断的前摇/后摇/控制中，检查是否需要提前预输入最后 3 刻行动；否则让位
        // 注意：如果是眩晕/后摇最后 <=3 刻，可以继续往下选动作提前排队（引擎在第 T+3 刻执行时刚好结束）
        // v3.0 狙击主动取消时允许穿透到下方技能/走位执行取消并按蓄力刻数返还至多 20% CD
        const bool locked_now = ((!canceling_sniper && me.windup_t > 3) || me.recovery_t > 3 || me.stun_t > 3 || me.dash_t > 1);
        if (locked_now) {
            return {ACT_NONE, 0, 0, 0, my_msg, true};
        }

        // 3. 紧急保命：隐匿破死亡宣告或躲避锁定自己的鬼魅一击
        if (my_lo.move_s == MOVE_STEALTH && ready_move(me, t)) {
            if (th.death_mark_target == 0 && th.death_mark_proj_idx >= 0) {
                stealth_hold_until = t + 25;
                return ret_act(ACT_MOVE_SKILL, 0);
            }
            if (use_v22_info && th.phantom_windup_tg == 0 && th.phantom_t >= 4 && th.phantom_t <= 9) {
                stealth_hold_until = t + 14;
                return ret_act(ACT_MOVE_SKILL, 0);
            }
        }

        // 4. 防御技能反应
        if (ready_def(me, t)) {
            if (my_lo.def_s == DEF_DEFLECT) {
                bool wind_deflect_now = false;
                if (th.wind_threat >= 3) {
                    const UnitObs& wt = o.units[th.wind_threat];
                    if (sparring::sniper_windup(wt.windup_kind)) {
                        const i64 wd = isqrt(d2(me.x, me.y, wt.x, wt.y));
                        // v3.1: close range (<320g) pre-deflects 8t quick-shot; long range avoids baiting Deflect too early
                        if ((wd <= 32000 && wt.windup_t <= 11) || wt.windup_t <= 7) wind_deflect_now = true;
                    } else {
                        wind_deflect_now = true;
                    }
                }
                if ((th.dodge_non_death && th.min_t_hit <= 9) || wind_deflect_now || th.trap_can_deflect) {
                    return ret_act(ACT_DEF_SKILL, th.threat_dir);
                }
            } else if (my_lo.def_s == DEF_SHIELD) {
                // v3.1 应急护盾：12+3=15 刻展开，持续 58 刻(2.9s)，能量弹 50%/50%、刀/狙全吸
                int sh_tg = -1;
                i64 best_sh = -1;
                for (int k = 0; k < 3; ++k) {
                    const UnitObs& al = o.units[k];
                    if (!al.alive || d2(me.x, me.y, al.x, al.y) > 15500LL * 15500LL) continue;
                    if (al.shield > 1200 || al.invuln_t > 15) continue;
                    i64 urgency = 0;
                    if (k == th.death_mark_target || k == th.death_windup_tg) urgency += 9500;
                    if (k == th.phantom_windup_tg && th.phantom_t >= 4) urgency += 11000;
                    if (k == 0 && (th.dodge_proj || th.wind_threat >= 0)) urgency += 6500;
                    if (al.hp * 10 <= al.max_hp * 7) urgency += 4500 + tdiv((al.max_hp - al.hp) * 4000, al.max_hp);
                    for (int e = 3; e < 6; ++e) {
                        if (o.units[e].alive && o.units[e].visible) {
                            if (d2(al.x, al.y, o.units[e].x, o.units[e].y) <= 13000LL * 13000LL) urgency += 2500;
                            if ((sparring::sniper_windup(o.units[e].windup_kind)) &&
                                d2(al.x, al.y, o.units[e].x, o.units[e].y) <= 75000LL * 75000LL) urgency += 4000;
                            if (!use_v22_info && (o.units[e].windup_kind == 7 || o.units[e].windup_kind == 8)) urgency += 3500;
                            if (o.units[e].laser_t > 0) urgency += 3500;
                        }
                    }
                    if (urgency >= 5000 && urgency > best_sh) { best_sh = urgency; sh_tg = k; }
                }
                if (sh_tg >= 0) return ret_act(ACT_DEF_SKILL, sh_tg);
            } else if (my_lo.def_s == DEF_GROWTH) {
                const bool in_fight = (near_e >= 0 && near_d2 <= 52000LL * 52000LL) || th.dodge_proj;
                const i64 thresh = (my_lo.body == BODY_SMALL) ? 85 : (my_lo.body == BODY_MEDIUM ? 80 : 75);
                if (in_fight && me.hp * 100 <= me.max_hp * thresh) {
                    return ret_act(ACT_DEF_SKILL, 0);
                }
            }
        }

        // 5. 大招释放（高收益连招 & 关键救人）
        if (ready_ult(me, t)) {
            if (my_lo.ult_s == ULT_BLESS) {
                constexpr i64 bless_range = BLESS_TARGET_RANGE - 2000;
                int bl_tg = -1;
                i64 best_urg = 0;
                i64 total_miss = 0, total_max = 0;
                int alive_cnt = 0;
                int eligible_cnt = 0;
                for (int k = 0; k < 3; ++k) {
                    const UnitObs& al = o.units[k];
                    if (!al.alive) continue;
                    ++alive_cnt;
                    total_miss += (al.max_hp - al.hp);
                    total_max += al.max_hp;
                    if (d2(me.x, me.y, al.x, al.y) > bless_range * bless_range) continue;
                    if (t + 3 < ult_target_cd_until[k][ULT_BLESS]) continue; // 20s 内不可重复获得神秘祝福
                    ++eligible_cnt;
                    i64 urg = 0;
                    if (al.stun_t > 12) urg += 4000;
                    if (k == th.phantom_windup_tg && th.phantom_t > 3 && al.unstop_t <= th.phantom_t) urg += 11000;
                    if (al.hp * 10 <= al.max_hp * 35 / 10) urg += 8000;
                    if (k == death_marked_ally && al.hp + al.shield <= 14500) urg += 9500;
                    if (k == 0 && th.sniper_or_laser_threat && al.hp <= 4800) urg += 7500;
                    if (urg > best_urg) { best_urg = urg; bl_tg = k; }
                }
                const bool team_heal_good = (eligible_cnt > 0 && alive_cnt >= 2 && total_max > 0 && total_miss * 100 >= total_max * 36 && near_e >= 0);
                if (eligible_cnt > 0 && (best_urg >= 7500 || team_heal_good)) {
                    if (bl_tg < 0) {
                        for (int k = 0; k < 3; ++k) {
                            const UnitObs& ally = o.units[k];
                            if (!ally.alive || t + 3 < ult_target_cd_until[k][ULT_BLESS] ||
                                d2(me.x, me.y, ally.x, ally.y) > bless_range * bless_range) continue;
                            if (bl_tg < 0 || o.units[k].hp * 100 / o.units[k].max_hp < o.units[bl_tg].hp * 100 / o.units[bl_tg].max_hp) bl_tg = k;
                        }
                    }
                    if (bl_tg >= 0) {
                        ult_target_cd_until[bl_tg][ULT_BLESS] = t + 403;
                        return ret_act(ACT_ULT, bl_tg);
                    }
                }
            } else if (my_lo.ult_s == ULT_DEATH && !stealthed_escape) {
                // 优先找 135 伤能直接斩杀返还 50 SP 的无隐匿脆皮/残血
                int best_tg = -1;
                i64 best_sc = -1000000000LL;
                for (int i = 3; i < 6; ++i) {
                    const UnitObs& eu = o.units[i];
                    if (!eu.alive || !eu.visible) continue;
                    if (d2(me.x, me.y, eu.x, eu.y) > 78000LL * 78000LL) continue;
                    if (eu.invuln_t > 15 || eu.bless_t > 15) continue;
                    if (t + 3 < ult_target_cd_until[i][ULT_DEATH]) continue;
                    i64 sc = 0;
                    const i64 eff_hp = eu.hp + eu.shield;
                    if (eff_hp <= 12600) sc += 20000; // 高概率获得总计 50 SP 的击杀奖励！
                    else sc += (15000 - eff_hp);
                    if (los[i].move_s == MOVE_STEALTH) sc -= 6000;
                    if (eu.stun_t > 0 || i == stun_combo_tg) sc += 5000;
                    sc += eu.bounty * 400;
                    if (best_tg < 0 || sc > best_sc) { best_sc = sc; best_tg = i; }
                }
                if (best_tg >= 0 && best_sc > 3000) {
                    ult_target_cd_until[best_tg][ULT_DEATH] = t + 403;
                    return ret_act(ACT_ULT, best_tg);
                }
            } else if (my_lo.ult_s == ULT_PHANTOM && !stealthed_escape) {
                int best_tg = -1;
                i64 best_sc = -1000000000LL;
                for (int i = 3; i < 6; ++i) {
                    const UnitObs& eu = o.units[i];
                    if (!eu.alive || !eu.visible) continue;
                    if (d2(me.x, me.y, eu.x, eu.y) > 58000LL * 58000LL) continue;
                    if (eu.unstop_t > 15 || eu.stealth_t > 0 || eu.invuln_t > 15) continue;
                    if (t + 3 < ult_target_cd_until[i][ULT_PHANTOM]) continue;
                    i64 sc = 10000 - eu.hp - eu.shield;
                    if (los[i].main_w == WEP_SNIPER || los[i].main_w == WEP_STAFF) sc += 4500;
                    if (eu.windup_kind == 6 || eu.windup_kind == 7 || eu.windup_kind == 3) sc += 7000;
                    if (eu.laser_t > 0) sc += 6000;
                    if (best_tg < 0 || sc > best_sc) { best_sc = sc; best_tg = i; }
                }
                if (best_tg >= 0 && (me.cd_main <= 15 || o.units[best_tg].windup_kind >= 6)) {
                    ult_target_cd_until[best_tg][ULT_PHANTOM] = t + 403;
                    const i64 combo_msg = pack_msg(best_tg, INTENT_STUN_COMBO, me_in_zone);
                    return ret_act(ACT_ULT, best_tg, 0, 0, combo_msg);
                }
            } else if (my_lo.ult_s == ULT_LASER && !stealthed_escape) {
                // 致命激光可穿墙且前摇 1 秒：找被控/刚开大/读狙/或密集敌阵（优先 650 格内）
                int best_tg = -1;
                i64 best_sc = -1000000000LL;
                for (int i = 3; i < 6; ++i) {
                    const UnitObs& eu = o.units[i];
                    if (!eu.alive || !eu.visible) continue;
                    const i64 dist = isqrt(d2(me.x, me.y, eu.x, eu.y));
                    if (dist > 85000) continue;
                    if (eu.invuln_t > 20) continue;
                    i64 sc = 0;
                    if (eu.stun_t >= 18 || i == stun_combo_tg) sc += 18000;
                    if (sparring::stationary_windup(eu) > 0 || eu.laser_t > 0) sc += 10000;
                    if (dist <= 42000) sc += 7000;
                    else if (dist <= 65000) sc += 3000;
                    // 估算光束顺带能扫到几个敌人
                    const i64 aim = atan2_mdeg(eu.y - me.y, eu.x - me.x);
                    int multi = 0;
                    for (int j = 3; j < 6; ++j) {
                        if (j == i || !o.units[j].alive || !o.units[j].visible) continue;
                        const i64 ad = iabs(angle_diff_mdeg(aim, atan2_mdeg(o.units[j].y - me.y, o.units[j].x - me.x)));
                        if (ad <= 15000 && d2(me.x, me.y, o.units[j].x, o.units[j].y) <= 95000LL * 95000LL) ++multi;
                    }
                    sc += multi * 7000;
                    const Game::LaserBeam beam(me.x, me.y, my_rad, aim);
                    for (int a = 1; a < 3; ++a) {
                        const UnitObs& ally = o.units[a];
                        if (ally.alive && beam.contains(ally.x, ally.y, unit_rad(los[a].body))) sc += 1800;
                    }
                    if (best_tg < 0 || sc > best_sc) { best_sc = sc; best_tg = i; }
                }
                if (best_tg >= 0 && best_sc >= 8500) {
                    const i64 aim = atan2_mdeg(o.units[best_tg].y + vy_est[best_tg] * 8 - me.y,
                                               o.units[best_tg].x + vx_est[best_tg] * 8 - me.x);
                    return ret_act(ACT_ULT, aim);
                }
            }
        }

        // 6. 位移技能时机
        if (ready_move(me, t)) {
            if (my_lo.move_s == MOVE_DASH) {
                // 来不及走出的魔能陷阱：冲刺躲出圈（v2.5 鬼魅前摇期间拉出 600 格不再打断，故移除旧版拉脱冲刺）
                if (use_v22_info && th.trap_must_skill) {
                    const i64 tx = me.x + tdiv(6000 * cos_mdeg(th.trap_escape_dir), TRIG_SCALE);
                    const i64 ty = me.y + tdiv(6000 * sin_mdeg(th.trap_escape_dir), TRIG_SCALE);
                    if (is_legal(cfg, tx, ty, my_rad, false)) return ret_act(ACT_MOVE_SKILL, th.trap_escape_dir);
                }
                const bool fatal_dodge = (th.sniper_or_laser_threat && (th.min_t_hit <= 8 || th.wind_threat >= 0)) ||
                                         (th.dodge_proj && th.min_t_hit <= 7 && me.hp * 2 <= me.max_hp);
                if (fatal_dodge) {
                    const i64 perp1 = norm_mdeg(th.incoming_atk_dir + 90000);
                    const i64 perp2 = norm_mdeg(th.incoming_atk_dir - 90000);
                    const i64 x1 = me.x + tdiv(6000 * cos_mdeg(perp1), TRIG_SCALE);
                    const i64 y1 = me.y + tdiv(6000 * sin_mdeg(perp1), TRIG_SCALE);
                    const i64 x2 = me.x + tdiv(6000 * cos_mdeg(perp2), TRIG_SCALE);
                    const i64 y2 = me.y + tdiv(6000 * sin_mdeg(perp2), TRIG_SCALE);
                    i64 dd = perp1;
                    if (is_legal(cfg, x1, y1, my_rad, true) && is_legal(cfg, x2, y2, my_rad, true)) {
                        dd = (d2(x1, y1, cfg.zone_x, cfg.zone_y) <= d2(x2, y2, cfg.zone_x, cfg.zone_y)) ? perp1 : perp2;
                    } else if (is_legal(cfg, x2, y2, my_rad, true)) {
                        dd = perp2;
                    }
                    // 检查冲刺结束落点不能在水中（engine 会推出来但最好本身落陆地）
                    if (is_legal(cfg, me.x + tdiv(6000 * cos_mdeg(dd), TRIG_SCALE),
                                 me.y + tdiv(6000 * sin_mdeg(dd), TRIG_SCALE), my_rad, false)) {
                        return ret_act(ACT_MOVE_SKILL, dd);
                    }
                }
                // 刀客冲刺贴脸
                if (my_lo.main_w == WEP_BLADE && near_e >= 0) {
                    const i64 ed = isqrt(near_d2);
                    if (ed >= 8000 && ed <= 18500 && me.hp >= 3500 && me.cd_main <= 6 &&
                        los_clear(cfg, me.x, me.y, o.units[near_e].x, o.units[near_e].y)) {
                        const i64 dd = atan2_mdeg(o.units[near_e].y - me.y, o.units[near_e].x - me.x);
                        const i64 tx = me.x + tdiv(6000 * cos_mdeg(dd), TRIG_SCALE);
                        const i64 ty = me.y + tdiv(6000 * sin_mdeg(dd), TRIG_SCALE);
                        if (is_legal(cfg, tx, ty, my_rad, false)) return ret_act(ACT_MOVE_SKILL, dd);
                    }
                }
                // 脆皮远程被近战贴脸拉扯逃生
                if (my_lo.main_w != WEP_BLADE && near_e >= 0 && near_d2 <= 9500LL * 9500LL &&
                    (los[near_e].main_w == WEP_BLADE || los[near_e].sub_w == WEP_BLADE)) {
                    const i64 away = atan2_mdeg(me.y - o.units[near_e].y, me.x - o.units[near_e].x);
                    const i64 tx = me.x + tdiv(6000 * cos_mdeg(away), TRIG_SCALE);
                    const i64 ty = me.y + tdiv(6000 * sin_mdeg(away), TRIG_SCALE);
                    if (is_legal(cfg, tx, ty, my_rad, false)) return ret_act(ACT_MOVE_SKILL, away);
                }
            } else if (my_lo.move_s == MOVE_STEALTH) {
                if ((me.hp * 10 <= me.max_hp * 4 && (near_e >= 0 || th.dodge_proj)) ||
                    (me.slow_t >= 16 && me.hp * 10 <= me.max_hp * 6 && near_e >= 0 && near_d2 <= 18000LL * 18000LL)) {
                    stealth_hold_until = t + 28;
                    return ret_act(ACT_MOVE_SKILL, 0);
                }
                if (my_lo.main_w == WEP_BLADE && near_e >= 0 && near_d2 >= 12000LL * 12000LL &&
                    near_d2 <= 28000LL * 28000LL && me.hp * 10 >= me.max_hp * 6) {
                    return ret_act(ACT_MOVE_SKILL, 0);
                }
            } else if (my_lo.move_s == MOVE_HASTE) {
                const bool need_chase = (my_lo.main_w == WEP_BLADE && near_e >= 0 && near_d2 >= 8000LL * 8000LL && near_d2 <= 28000LL * 28000LL);
                const bool need_kite = (my_lo.main_w != WEP_BLADE && near_e >= 0 && near_d2 <= 20000LL * 20000LL);
                const bool cleanse_slow = (me.slow_t >= 16 && (near_e >= 0 || th.dodge_proj || th.in_trap));
                const bool race_item = (o.hp_item_on && d2(me.x, me.y, cfg.hp_item_x, 0) < 40000LL * 40000LL && me.hp * 10 <= me.max_hp * 6);
                if (need_chase || need_kite || cleanse_slow || th.sniper_or_laser_threat || th.trap_must_haste || race_item) {
                    return ret_act(ACT_MOVE_SKILL, 0);
                }
            }
        }

        // 7. 法杖主武器高优先级救人治疗
        i64 heal_target = 0;
        const int staff_main_gain = (my_lo.main_w == WEP_STAFF) ? pick_staff_heal(o.units.data(), me, death_marked_ally, heal_target) : 0;
        const bool need_emergency_heal = (staff_main_gain >= 1400) ||
                                         (staff_main_gain >= 900 && (o.units[heal_target].hp * 10 <= o.units[heal_target].max_hp * 5));
        if (!stealthed_escape && my_lo.main_w == WEP_STAFF && ready_main(me, t) && need_emergency_heal) {
            return ret_act(ACT_PRIMARY, heal_target);
        }

        // 8. 魔能陷阱（主手为法杖时）：优先打断大前摇/狙击、抓笨重或减速目标、兼顾队友治疗与清重伤
        if (!stealthed_escape && my_lo.main_w == WEP_STAFF && ready_skill(me, t)) {
            int best_tr = -1;
            i64 best_tr_sc = -1000000000LL;
            i64 best_tx = 0, best_ty = 0;
            for (int i = 3; i < 6; ++i) {
                const UnitObs& eu = o.units[i];
                if (!eu.alive || !eu.visible) continue;
                if (eu.unstop_t > 13 || eu.deflect_t > 13) continue;
                const i64 dist = isqrt(d2(me.x, me.y, eu.x, eu.y));
                if (dist > 59000) continue;
                const bool pinned = (sparring::stationary_windup(eu) > 5 || eu.laser_t > 5 || eu.stun_t > 5);
                const int lead_k = use_v22_info ? 5 : 8;
                const i64 px = pinned ? eu.x : (eu.x + vx_est[i] * lead_k);
                const i64 py = pinned ? eu.y : (eu.y + vy_est[i] * lead_k);
                if (d2(me.x, me.y, px, py) > 60000LL * 60000LL) continue;

                i64 ally_value = 0;
                for (int a = 0; a < 3; ++a) {
                    const UnitObs& ally = o.units[a];
                    const i64 reach = 3200 + unit_rad(los[a].body) - 100;
                    if (ally.alive && d2(px, py, ally.x, ally.y) <= reach * reach) {
                        ally_value += sparring::trap_support_value(ally, INPUT_DELAY + 10);
                    }
                }

                i64 sc = 5000 - dist / 15 + ally_value * 2;
                if (eu.windup_kind == 6 || eu.windup_kind == 7 || eu.windup_kind == 8) sc += 15000;
                else if (sparring::sniper_windup(eu.windup_kind)) sc += 11000;
                if (eu.laser_t > 0) sc += 11000;
                if (use_v22_info) {
                    // 落点公开后，优先抓重装(4速走不出中心)或正在被控目标，避免白丢给满速轻盈
                    if (los[i].body == BODY_LARGE) sc += 4500;
                    else if (los[i].body == BODY_SMALL && !pinned) sc -= 3500;
                    if (eu.stun_t > 0) sc += 5000;
                }
                for (int j = 3; j < 6; ++j) {
                    if (j != i && o.units[j].alive && o.units[j].visible &&
                        d2(px, py, o.units[j].x, o.units[j].y) <= 4000LL * 4000LL) sc += 6000;
                }
                if (best_tr < 0 || sc > best_tr_sc) {
                    best_tr_sc = sc; best_tr = i; best_tx = px; best_ty = py;
                }
            }
            if (best_tr >= 0 && best_tr_sc >= (use_v22_info ? 5500 : 3500)) {
                const i64 combo_msg = pack_msg(best_tr, INTENT_STUN_COMBO, me_in_zone);
                return ret_act(ACT_SKILL, best_tx, best_ty, 0, combo_msg);
            }
            int support = -1;
            i64 support_score = 2400;
            for (int a = 0; a < 3; ++a) {
                const UnitObs& ally = o.units[a];
                if (!ally.alive || d2(me.x, me.y, ally.x, ally.y) > 58000LL * 58000LL) continue;
                const i64 value = sparring::trap_support_value(ally, INPUT_DELAY + 10);
                if (value > support_score) { support = a; support_score = value; }
            }
            if (support >= 0) {
                const UnitObs& ally = o.units[support];
                return ret_act(ACT_SKILL, ally.x, ally.y);
            }
        }

        // 9. 主武器小技能与输出（紧急致命弹道规避时让步于移动）
        const bool urgent_dodge = (th.dodge_proj && th.min_t_hit <= 6 && (th.sniper_or_laser_threat || me.hp * 10 <= me.max_hp * 5));
        if (!stealthed_escape && !urgent_dodge && pri_e >= 0) {
            const i64 pri_dist = isqrt(d2(me.x, me.y, o.units[pri_e].x, o.units[pri_e].y));
            const bool pri_los = los_clear(cfg, me.x, me.y, o.units[pri_e].x, o.units[pri_e].y);

            if (my_lo.main_w == WEP_BLADE) {
                const int tg = (near_e >= 0) ? near_e : pri_e;
                const i64 nd = isqrt(d2(me.x, me.y, o.units[tg].x, o.units[tg].y));
                const i64 reach = my_rad + 6000 + unit_rad(los[tg].body) - 180;
                const bool delete_bullet = (th.sniper_or_laser_threat && th.dodge_non_death && th.min_t_hit <= 8);
                if (ready_skill(me, t) && me.empower_blade_t == 0 && ((nd <= reach + 3200 && me.cd_main <= 10) || delete_bullet)) {
                    return ret_act(ACT_SKILL, 0);
                }
                if (nd <= reach && ready_main(me, t)) {
                    const i64 aim = atan2_mdeg(o.units[tg].y + vy_est[tg] * 4 - me.y, o.units[tg].x + vx_est[tg] * 4 - me.x);
                    return ret_act(ACT_PRIMARY, aim);
                }
            } else if (my_lo.main_w == WEP_SNIPER && pri_los && pri_dist <= 79000) {
                const i64 aim = lead_aim(me.x, me.y, o.units[pri_e], pri_e, 5000, 10);
                const bool target_deflecting = hits_enemy_deflect(o.units[pri_e], aim, 10);
                if (ready_skill(me, t) && me.cd_main <= 6 && (o.units[pri_e].hp + o.units[pri_e].shield > 2800 || target_deflecting)) {
                    double_ready_local = true;
                    double_ready_until = t + 85;
                    return ret_act(ACT_SKILL, 0);
                }
                if (ready_main(me, t) && (!target_deflecting || double_ready_local)) {
                    return ret_act(ACT_PRIMARY, aim);
                }
            } else if (my_lo.main_w == WEP_ENERGY && pri_dist <= 49000 &&
                       los_clear(cfg, me.x, me.y, o.units[pri_e].x, o.units[pri_e].y, cfg.rad_energy)) {
                if (ready_skill(me, t) && me.overload_t == 0 && me.cd_main <= ENERGY_BOLT_OVERLOAD_CD && pri_dist <= 45000) {
                    return ret_act(ACT_SKILL, 0);
                }
                if (ready_main(me, t)) {
                    const i64 aim = lead_aim(me.x, me.y, o.units[pri_e], pri_e, 2000, 3);
                    if (!hits_enemy_deflect(o.units[pri_e], aim, 4)) {
                        return ret_act(ACT_PRIMARY, aim);
                    }
                    // 若主目标正开正面偏转，改打不撞正面盾的其他可见敌人
                    for (int alt = 3; alt < 6; ++alt) {
                        if (alt == pri_e || !o.units[alt].alive || !o.units[alt].visible) continue;
                        if (d2(me.x, me.y, o.units[alt].x, o.units[alt].y) > 49000LL * 49000LL) continue;
                        if (!los_clear(cfg, me.x, me.y, o.units[alt].x, o.units[alt].y, cfg.rad_energy)) continue;
                        const i64 a2 = lead_aim(me.x, me.y, o.units[alt], alt, 2000, 3);
                        if (!hits_enemy_deflect(o.units[alt], a2, 4)) return ret_act(ACT_PRIMARY, a2);
                    }
                }
            }
        }

        // 10. 副武器（主武器目前无法立即出手时积极用副武器补输出/治疗）
        bool main_usable_soon = (me.cd_main <= 8);
        if (my_lo.main_w == WEP_BLADE && (near_e < 0 || isqrt(near_d2) > my_rad + 6000 + unit_rad(los[near_e].body) + 2800)) {
            main_usable_soon = false; // 刀砍不到时别憋着副手能量弹！
        }
        if (my_lo.main_w == WEP_STAFF) main_usable_soon = false;

        if (!stealthed_escape && !urgent_dodge && !main_usable_soon) {
            if (my_lo.sub_w == WEP_STAFF && ready_sub(me, t)) {
                i64 sub_heal_target = 0;
                const int sg = pick_staff_heal(o.units.data(), me, death_marked_ally, sub_heal_target);
                if (sg >= 1600 || (sg >= 900 && (near_e < 0 || near_d2 > 9500LL * 9500LL))) {
                    return ret_act(ACT_SECONDARY, sub_heal_target);
                }
            }
            if (pri_e >= 0) {
                const i64 pri_dist = isqrt(d2(me.x, me.y, o.units[pri_e].x, o.units[pri_e].y));
                const bool pri_los = los_clear(cfg, me.x, me.y, o.units[pri_e].x, o.units[pri_e].y);
                if (my_lo.sub_w == WEP_BLADE && near_e >= 0 && ready_sub(me, t)) {
                    const i64 reach = my_rad + 6000 + unit_rad(los[near_e].body) - 180;
                    if (isqrt(near_d2) <= reach) {
                        const i64 aim = atan2_mdeg(o.units[near_e].y + vy_est[near_e] * 4 - me.y, o.units[near_e].x + vx_est[near_e] * 4 - me.x);
                        return ret_act(ACT_SECONDARY, aim);
                    }
                }
                if (my_lo.sub_w == WEP_ENERGY && pri_dist <= 49000 && ready_sub(me, t) &&
                    los_clear(cfg, me.x, me.y, o.units[pri_e].x, o.units[pri_e].y, cfg.rad_energy)) {
                    const i64 aim = lead_aim(me.x, me.y, o.units[pri_e], pri_e, 2000, 3);
                    if (!hits_enemy_deflect(o.units[pri_e], aim, 4)) {
                        return ret_act(ACT_SECONDARY, aim);
                    }
                }
                if (my_lo.sub_w == WEP_SNIPER && pri_los && pri_dist <= 79000 && pri_dist >= 18000 &&
                    ready_sub(me, t) && !th.dodge_proj) {
                    const i64 aim = lead_aim(me.x, me.y, o.units[pri_e], pri_e, 5000, 18);
                    if (!hits_enemy_deflect(o.units[pri_e], aim, 12)) {
                        return ret_act(ACT_SECONDARY, aim);
                    }
                }
            }
        }

        // 若法杖主手且队友稍微缺血，无近战可砍时顺手回血
        if (!stealthed_escape && my_lo.main_w == WEP_STAFF && ready_main(me, t) && staff_main_gain >= 400) {
            return ret_act(ACT_PRIMARY, heal_target);
        }

        // 11. 战术走位目标选取
        i64 gx = cfg.zone_x, gy = cfg.zone_y;
        // 占领区内阵型散开点（基于实际偏移后的 zone_x，全部保证在占领区半径 180 格内）
        if (slot_in_team == 0) { gx = cfg.zone_x - 4500; gy = cfg.zone_y + 2500; }
        else if (slot_in_team == 1) { gx = cfg.zone_x + 5500; gy = cfg.zone_y - 3500; }
        else { gx = cfg.zone_x; gy = cfg.zone_y - 5500; }

        // 道具分配（仅由最高分认领者去拿）
        const int hp_claimer = assign_item_claimer(o.units.data(), cfg.hp_item_x, 0, true, o.hp_item_on != 0, o.hp_item_timer, o.zone_owner);
        const int sp_claimer = assign_item_claimer(o.units.data(), cfg.sp_item_x, 0, false, o.sp_item_on != 0, o.sp_item_timer, o.zone_owner);

        bool aggressive_melee = false;

        // A) 死亡宣告掩护/保命走位
        if (th.death_mark_proj_idx >= 0 && th.death_mark_target >= 0) {
            const ProjObs& dm = o.projs[size_t(th.death_mark_proj_idx)];
            if (th.death_mark_target == 0) {
                // 被点名：若大体型/满血无所谓；脆皮往出生点（50%减伤）或血包拉扯
                if (me.hp + me.shield <= 13000) {
                    if (o.hp_item_on && d2(me.x, me.y, cfg.hp_item_x, 0) < d2(me.x, me.y, 0, -cfg.hex_h)) {
                        gx = cfg.hp_item_x; gy = 0;
                    } else {
                        gx = 0; gy = -cfg.hex_h + 6000;
                    }
                }
            } else {
                // 队友被点名（尤其是脆皮）：如果自己是健康的重/中型，尝试挡在弹道与队友之间（吃 45 伤救 135 伤 + 断 50 SP 返还）
                const UnitObs& ally = o.units[th.death_mark_target];
                if (me.hp + me.shield >= 6500 && ally.hp + ally.shield <= 13800) {
                    const i64 mx = tdiv(dm.x + ally.x, 2), my = tdiv(dm.y + ally.y, 2);
                    if (d2(me.x, me.y, mx, my) <= 32000LL * 32000LL) {
                        gx = mx; gy = my;
                    }
                }
            }
        }
        // B) 生命道具 / 充能道具争夺
        else if (hp_claimer == 0) {
            gx = cfg.hp_item_x; gy = 0;
        } else if (sp_claimer == 0) {
            gx = cfg.sp_item_x; gy = 0;
        }
        // C) 隐匿逃生或极低血量躲掩体回血（野蛮生长激活时优先拉扯触发 20/s 高速回复）
        else if (stealthed_escape || (me.hp * 10 <= me.max_hp * 3 && !me_in_zone)) {
            if (near_e >= 0) {
                const i64 away = atan2_mdeg(me.y - o.units[near_e].y, me.x - o.units[near_e].x);
                gx = me.x + tdiv(18000 * cos_mdeg(away), TRIG_SCALE);
                gy = me.y + tdiv(18000 * sin_mdeg(away), TRIG_SCALE);
            } else {
                gx = 0; gy = -65000;
            }
        }
        // D) 按主武器角色调整战斗站位
        else if (my_lo.main_w == WEP_BLADE) {
            if (near_e >= 0) {
                const i64 ed = isqrt(near_d2);
                const bool small_kite = (my_lo.body == BODY_SMALL && me.cd_main > 8 && me.hp * 10 <= me.max_hp * 7);
                if (small_kite && ed < 22000) {
                    const i64 away = atan2_mdeg(me.y - o.units[near_e].y, me.x - o.units[near_e].x);
                    gx = me.x + tdiv(15000 * cos_mdeg(away), TRIG_SCALE);
                    gy = me.y + tdiv(15000 * sin_mdeg(away), TRIG_SCALE);
                } else if (o.zone_owner == 0 || ed <= 32000 || (pri_e >= 0 && o.units[pri_e].stun_t > 0)) {
                    const int chase_tg = (pri_e >= 0 && d2(me.x, me.y, o.units[pri_e].x, o.units[pri_e].y) <= 34000LL * 34000LL) ? pri_e : near_e;
                    gx = o.units[chase_tg].x; gy = o.units[chase_tg].y;
                    aggressive_melee = true;
                }
            }
        } else if (my_lo.main_w == WEP_SNIPER) {
            const int ref_e = (pri_e >= 0) ? pri_e : near_e;
            if (ref_e >= 0) {
                const i64 ed = isqrt(d2(me.x, me.y, o.units[ref_e].x, o.units[ref_e].y));
                const bool enemy_blade = (los[ref_e].main_w == WEP_BLADE || los[ref_e].sub_w == WEP_BLADE);
                const i64 safe_dist = enemy_blade ? 22000 : 18000;
                if (ed < safe_dist) {
                    const i64 away = atan2_mdeg(me.y - o.units[ref_e].y, me.x - o.units[ref_e].x);
                    gx = me.x + tdiv(16000 * cos_mdeg(away), TRIG_SCALE);
                    gy = me.y + tdiv(16000 * sin_mdeg(away), TRIG_SCALE);
                } else if (ed > 62000 || !los_clear(cfg, me.x, me.y, o.units[ref_e].x, o.units[ref_e].y)) {
                    gx = o.units[ref_e].x; gy = o.units[ref_e].y;
                } else if (o.zone_owner != 0 && me.body != BODY_SMALL) {
                    // 占区压力大时往占领区边缘靠，兼顾 16000 护盾支援前排
                    gx = cfg.zone_x + (slot_in_team == 1 ? -9000 : 9000);
                    gy = cfg.zone_y - 11000;
                }
            }
        } else if (my_lo.main_w == WEP_ENERGY) {
            const int ref_e = (near_e >= 0) ? near_e : pri_e;
            if (ref_e >= 0) {
                const i64 ed = isqrt(d2(me.x, me.y, o.units[ref_e].x, o.units[ref_e].y));
                const i64 to_e = atan2_mdeg(o.units[ref_e].y - me.y, o.units[ref_e].x - me.x);
                if (ed < 22000) {
                    gx = me.x - tdiv(15000 * cos_mdeg(to_e), TRIG_SCALE);
                    gy = me.y - tdiv(15000 * sin_mdeg(to_e), TRIG_SCALE);
                } else if (ed > 41000 || !los_clear(cfg, me.x, me.y, o.units[ref_e].x, o.units[ref_e].y)) {
                    gx = o.units[ref_e].x; gy = o.units[ref_e].y;
                } else if (!me_in_zone && o.zone_owner != 0) {
                    gx = cfg.zone_x; gy = cfg.zone_y;
                } else {
                    const i64 strafe = norm_mdeg(to_e + ((t / 30) % 2 == 0 ? 90000 : -90000));
                    gx = me.x + tdiv(10000 * cos_mdeg(strafe), TRIG_SCALE);
                    gy = me.y + tdiv(10000 * sin_mdeg(strafe), TRIG_SCALE);
                }
            }
        } else if (my_lo.main_w == WEP_STAFF) {
            // 法杖：重装型站进占区抗压+副刀补伤；脆皮型在安全距离内紧贴占区与队友
            int anchor = -1;
            i64 best_anch = -1000000000LL;
            for (int k = 1; k <= 2; ++k) {
                if (!o.units[k].alive) continue;
                i64 sc = (o.units[k].max_hp - o.units[k].hp) + (los[k].body == BODY_LARGE ? 4000 : 0);
                if (anchor < 0 || sc > best_anch) { best_anch = sc; anchor = k; }
            }
            if (my_lo.sub_w == WEP_BLADE && near_e >= 0 && near_d2 <= 8500LL * 8500LL && me.cd_sub <= 6 &&
                me.hp * 10 >= me.max_hp * 4) {
                gx = o.units[near_e].x; gy = o.units[near_e].y;
                aggressive_melee = true;
            } else if (my_lo.body != BODY_LARGE && near_e >= 0 && near_d2 <= 14000LL * 14000LL &&
                       my_lo.sub_w != WEP_BLADE && o.zone_owner == 0) {
                const i64 away = atan2_mdeg(me.y - o.units[near_e].y, me.x - o.units[near_e].x);
                gx = me.x + tdiv(14000 * cos_mdeg(away), TRIG_SCALE);
                gy = me.y + tdiv(14000 * sin_mdeg(away), TRIG_SCALE);
            } else if (my_lo.body != BODY_LARGE && anchor >= 0 && d2(me.x, me.y, o.units[anchor].x, o.units[anchor].y) > 28000LL * 28000LL) {
                gx = tdiv(o.units[anchor].x + cfg.zone_x, 2);
                gy = tdiv(o.units[anchor].y + cfg.zone_y, 2);
            }
        }

        // 若已经在目标点且没有弹道威胁，原地待机或微调；若有威胁或正在取消狙击前摇则一定要走位
        if (!canceling_sniper && !th.dodge_proj && th.wind_threat < 0 && d2(me.x, me.y, gx, gy) <= 1800LL * 1800LL) {
            return {ACT_NONE, 0, 0, 0, my_msg, true};
        }
        const i64 md = best_move_dir(o, gx, gy, th, near_e, near_d2, aggressive_melee);
        return {ACT_MOVE, md, 1000, 0, my_msg, true};
    }
};

// ---------------- BP 阶段协作与克制换人决策 ----------------
inline bool same_loadout(const Loadout& a, const Loadout& b) {
    return a.body == b.body && a.main_w == b.main_w && a.sub_w == b.sub_w &&
           a.move_s == b.move_s && a.def_s == b.def_s && a.ult_s == b.ult_s;
}

inline void canonicalize_draft(int slot_in_team, const Loadout init_los[6],
                               Loadout allies[3], Loadout enemies[3],
                               int canon_to_view[3]) {
    int k = 1;
    for (int s = 0; s < 3; ++s) {
        if (s == slot_in_team) {
            canon_to_view[s] = 0;
        } else {
            canon_to_view[s] = k++;
        }
        allies[s] = init_los[canon_to_view[s]];
    }
    for (int s = 0; s < 3; ++s) {
        enemies[s] = init_los[3 + s];
    }
}

struct DraftProfile {
    int n_large = 0, n_med = 0, n_small = 0;
    int n_blade = 0, n_sniper = 0, n_energy = 0, n_staff = 0;
    int n_shield = 0, n_deflect = 0, n_growth = 0;
    int n_laser = 0, n_death = 0, n_phantom = 0, n_bless = 0;
    int n_large_blade = 0, n_ranged = 0;
};

inline DraftProfile profile_draft_team(const Loadout team[3]) {
    DraftProfile p;
    for (int i = 0; i < 3; ++i) {
        const Loadout& lo = team[i];
        if (lo.body == BODY_LARGE) ++p.n_large;
        else if (lo.body == BODY_MEDIUM) ++p.n_med;
        else ++p.n_small;

        if (lo.main_w == WEP_BLADE) ++p.n_blade;
        else if (lo.main_w == WEP_SNIPER) ++p.n_sniper;
        else if (lo.main_w == WEP_ENERGY) ++p.n_energy;
        else ++p.n_staff;

        if (lo.def_s == DEF_SHIELD) ++p.n_shield;
        else if (lo.def_s == DEF_DEFLECT) ++p.n_deflect;
        else ++p.n_growth;

        if (lo.ult_s == ULT_LASER) ++p.n_laser;
        else if (lo.ult_s == ULT_DEATH) ++p.n_death;
        else if (lo.ult_s == ULT_PHANTOM) ++p.n_phantom;
        else ++p.n_bless;

        if (lo.body == BODY_LARGE && lo.main_w == WEP_BLADE) ++p.n_large_blade;
        if (lo.main_w == WEP_SNIPER || lo.main_w == WEP_ENERGY) ++p.n_ranged;
    }
    return p;
}

inline int evaluate_self_swap(int slot_in_team, const Loadout allies[3], const Loadout enemies[3],
                              Loadout& out_target, int& out_role_tag) {
    const Loadout& me = allies[slot_in_team];
    out_target = me;
    out_role_tag = 0;

    const DraftProfile myp = profile_draft_team(allies);
    const DraftProfile enp = profile_draft_team(enemies);

    // 保护全队唯一核心辅助（唯一祝福或唯一主法杖），优先让其他位置承担换人
    const bool sole_bless = (me.ult_s == ULT_BLESS && myp.n_bless == 1);
    const bool sole_staff = (me.main_w == WEP_STAFF && myp.n_staff == 1);
    if (sole_bless || sole_staff) return 0;

    const bool opp_assassin   = (enp.n_phantom >= 1) || (enp.n_small >= 2 && enp.n_blade >= 1) ||
                                (enp.n_small >= 1 && enp.n_blade >= 2 && enp.n_large == 0);
    const bool opp_heavy_tank = (enp.n_large >= 2) || (enp.n_large >= 1 && enp.n_blade >= 2 && enp.n_small == 0);
    const bool opp_ranged_hyb = (enp.n_ranged >= 1 && enp.n_blade == 1);

    int best_prio = 0;
    Loadout best_lo = me;
    int best_tag = 0;

    auto consider = [&](int prio, const Loadout& cand, int tag) {
        if (same_loadout(cand, me)) return;
        const int final_p = std::max(1, std::min(63, prio));
        if (final_p > best_prio) {
            best_prio = final_p;
            best_lo = cand;
            best_tag = tag;
        }
    };

    const Loadout anti_assn_large_gr  = {BODY_LARGE,  WEP_BLADE,  WEP_BLADE, MOVE_DASH, DEF_GROWTH,  ULT_LASER,   true};
    const Loadout anti_assn_large_df  = {BODY_LARGE,  WEP_BLADE,  WEP_BLADE, MOVE_DASH, DEF_DEFLECT, ULT_LASER,   true};
    const Loadout anti_assn_med_df    = {BODY_MEDIUM, WEP_BLADE,  WEP_BLADE, MOVE_DASH, DEF_DEFLECT, ULT_LASER,   true};
    const Loadout tank_overload_laser = {BODY_LARGE,  WEP_ENERGY, WEP_STAFF, MOVE_DASH, DEF_SHIELD,  ULT_LASER,   true};
    const Loadout diver_phantom       = {BODY_SMALL,  WEP_BLADE,  WEP_BLADE, MOVE_DASH, DEF_DEFLECT, ULT_PHANTOM, true};

    bool ally_has_large_growth = false;
    for (int i = 0; i < 3; ++i) {
        if (i != slot_in_team && allies[i].body == BODY_LARGE && allies[i].main_w == WEP_BLADE && allies[i].def_s == DEF_GROWTH) {
            ally_has_large_growth = true;
        }
    }
    const Loadout& anti_assn_large = ally_has_large_growth ? anti_assn_large_df : anti_assn_large_gr;

    // 规则1：零刀自保 —— 纯远程面对有刀阵容时补出重型大双刀前排
    if (myp.n_blade == 0 && enp.n_blade >= 1) {
        int prio = (me.main_w == WEP_ENERGY) ? 54 : (me.main_w == WEP_SNIPER ? 50 : 44);
        consider(prio, anti_assn_large, 1);
    }

    // 规则2：单刀抗刺客掩护 —— 绝不换走唯一主刀或唯一主狙（保留三色均衡新版狙击定位）
    if (opp_assassin && myp.n_blade == 1 && me.main_w != WEP_BLADE && !(me.main_w == WEP_SNIPER && myp.n_sniper == 1)) {
        if (myp.n_large_blade == 0) {
            int prio = (me.main_w == WEP_ENERGY || me.main_w == WEP_SNIPER) ? 48 : (me.main_w == WEP_STAFF && myp.n_staff >= 2 ? 44 : 40);
            consider(prio, anti_assn_large, 1);
        } else {
            int prio = (me.main_w == WEP_SNIPER || me.main_w == WEP_ENERGY) ? 42 : (me.main_w == WEP_STAFF && myp.n_staff >= 2 ? 44 : 38);
            consider(prio, anti_assn_med_df, 1);
        }
    }

    // 规则3：反重装双大汉 —— 纯近战/刺客缺乏远程拉扯与激光时，优先把易被重刀顺劈的小鬼魅或中刀换成重装过载激光核
    if (((enp.n_large >= 2 && myp.n_large <= 1) || (opp_heavy_tank && myp.n_large == 0)) &&
        myp.n_energy == 0 && myp.n_sniper == 0 && myp.n_blade >= 2) {
        if (me.main_w == WEP_BLADE) {
            const bool is_sole_large_blade = (me.body == BODY_LARGE && myp.n_large_blade == 1);
            if (!is_sole_large_blade) {
                if (me.body == BODY_SMALL || me.ult_s == ULT_PHANTOM) {
                    consider(48, tank_overload_laser, 2);
                } else if (me.body == BODY_MEDIUM) {
                    consider(myp.n_large == 0 ? 40 : 36, tank_overload_laser, 2);
                }
            }
        }
    }

    // 规则4：慢速重装双刀反制单刀远程混编 —— 补出小体冲刺偏转鬼魅突袭后排
    if (opp_ranged_hyb && myp.n_large >= 1 && myp.n_blade >= 2 && myp.n_small == 0 && myp.n_phantom == 0) {
        if (me.main_w == WEP_BLADE) {
            if (me.body == BODY_MEDIUM) {
                consider(38, diver_phantom, 3);
            } else if (me.body == BODY_LARGE && myp.n_large_blade >= 2) {
                consider(me.def_s != DEF_GROWTH ? 36 : 32, diver_phantom, 3);
            }
        }
    }

    // A second Blade presses an unprotected firing line while the third slot keeps main Staff.
    if (slot_in_team == 1 && myp.n_blade == 1 && myp.n_staff == 2 && me.main_w == WEP_STAFF &&
        enp.n_blade == 0 && enp.n_energy + enp.n_sniper >= 2) {
        const Loadout escort{BODY_MEDIUM, WEP_BLADE, WEP_STAFF, MOVE_DASH, DEF_SHIELD, ULT_LASER, true};
        consider(45, escort, 1);
    }

    out_target = best_lo;
    out_role_tag = best_tag;
    return best_prio;
}

inline i64 draft_msg(int slot_in_team, const Loadout init_los[6]) {
    Loadout allies[3]{}, enemies[3]{};
    int c2v[3]{};
    canonicalize_draft(slot_in_team, init_los, allies, enemies, c2v);
    Loadout dummy;
    int tag = 0;
    int prio = evaluate_self_swap(slot_in_team, allies, enemies, dummy, tag);
    return i64((prio & 63) | ((tag & 3) << 6));
}

inline Loadout draft_swap(int slot_in_team, const Loadout init_los[6], const i64 team_msgs[3]) {
    Loadout allies[3]{}, enemies[3]{};
    int c2v[3]{};
    canonicalize_draft(slot_in_team, init_los, allies, enemies, c2v);
    int best_slot = -1;
    int best_prio = 0;
    for (int s = 0; s < 3; ++s) {
        int prio = int(team_msgs[c2v[s]] & 63);
        if (prio > best_prio) {
            best_prio = prio;
            best_slot = s;
        }
    }
    if (best_slot != slot_in_team || best_prio <= 0) {
        return init_los[0];
    }
    Loadout target;
    int tag = 0;
    int self_prio = evaluate_self_swap(slot_in_team, allies, enemies, target, tag);
    if (self_prio <= 0) return init_los[0];
    return target;
}

}  // namespace strong_ai

#ifndef STRONG_AI_AS_LIB
#ifndef COMP_ID
#define COMP_ID 21
#endif

int main() {
    using namespace hexarena;
    std::ios::sync_with_stdio(false);
    std::string magic;
    i64 ver = 0;
    if (!(std::cin >> magic >> ver)) return 0;

    Config cfg;
    i64 steps, hpx, spx;
    std::cin >> steps >> cfg.hex_r >> cfg.hex_h >> cfg.spawn_r
             >> cfg.zone_x >> cfg.zone_y >> cfg.zone_r >> hpx >> spx >> cfg.item_r;
    cfg.steps = steps;
    cfg.hp_item_x = hpx;
    cfg.sp_item_x = spx;

    int team_idx, slot_in_team;
    i64 step_ms, first_ms;
    std::cin >> team_idx >> slot_in_team >> step_ms >> first_ms;

    size_t nw, nwa;
    std::cin >> nw >> nwa;
    cfg.walls.resize(nw);
    cfg.waters.resize(nwa);
    for (size_t i = 0; i < nw; ++i) std::cin >> cfg.walls[i].x0 >> cfg.walls[i].y0 >> cfg.walls[i].x1 >> cfg.walls[i].y1;
    for (size_t i = 0; i < nwa; ++i) std::cin >> cfg.waters[i].x0 >> cfg.waters[i].y0 >> cfg.waters[i].x1 >> cfg.waters[i].y1;

    i64 round_idx = 0, prev_my = -1, prev_op = -1;
    std::cin >> round_idx >> prev_my >> prev_op;
    for (int i = 0; i < 6; ++i) {
        int b, mw, sw, mv, df, ul;
        std::cin >> b >> mw >> sw >> mv >> df >> ul;
    }

    Loadout my_lo;
    if (COMP_ID == 1) {
        // 镜像 baseline_tank 配装
        if (slot_in_team == 0)      my_lo = {BODY_LARGE, WEP_BLADE, WEP_STAFF,  MOVE_DASH,  DEF_DEFLECT, ULT_LASER,   true};
        else if (slot_in_team == 1) my_lo = {BODY_LARGE, WEP_BLADE, WEP_ENERGY, MOVE_DASH,  DEF_GROWTH,  ULT_PHANTOM, true};
        else                        my_lo = {BODY_LARGE, WEP_STAFF, WEP_BLADE,  MOVE_HASTE, DEF_SHIELD,  ULT_BLESS,   true};
    } else if (COMP_ID == 2) {
        // 镜像 baseline_skirmish 配装
        if (slot_in_team == 0)      my_lo = {BODY_SMALL,  WEP_BLADE,  WEP_ENERGY, MOVE_STEALTH, DEF_DEFLECT, ULT_PHANTOM, true};
        else if (slot_in_team == 1) my_lo = {BODY_SMALL,  WEP_ENERGY, WEP_STAFF,  MOVE_HASTE,   DEF_GROWTH,  ULT_DEATH,   true};
        else                        my_lo = {BODY_MEDIUM, WEP_SNIPER, WEP_STAFF,  MOVE_DASH,    DEF_SHIELD,  ULT_DEATH,   true};
    } else if (COMP_ID == 10) {
        // C07_DBlade2Sup (#1 王者：单核双奶大双刀)
        if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_BLADE, WEP_BLADE,  MOVE_DASH,    DEF_GROWTH,  ULT_LASER, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_STAFF, WEP_SNIPER, MOVE_DASH,    DEF_SHIELD,  ULT_BLESS, true};
        else                        my_lo = {BODY_SMALL,  WEP_STAFF, WEP_ENERGY, MOVE_STEALTH, DEF_DEFLECT, ULT_BLESS, true};
    } else if (COMP_ID == 11) {
        // K1_LargeDBlade (#2 重装双刀)
        if (slot_in_team == 0)      my_lo = {BODY_LARGE, WEP_BLADE, WEP_BLADE, MOVE_DASH,  DEF_SHIELD, ULT_LASER, true};
        else if (slot_in_team == 1) my_lo = {BODY_LARGE, WEP_BLADE, WEP_BLADE, MOVE_DASH,  DEF_GROWTH, ULT_LASER, true};
        else                        my_lo = {BODY_LARGE, WEP_STAFF, WEP_BLADE, MOVE_HASTE, DEF_SHIELD, ULT_BLESS, true};
    } else if (COMP_ID == 12) {
        // C04_SmallSpeedRush (全轻盈极速游击)
        if (slot_in_team == 0)      my_lo = {BODY_SMALL, WEP_BLADE,  WEP_BLADE,  MOVE_STEALTH, DEF_DEFLECT, ULT_PHANTOM, true};
        else if (slot_in_team == 1) my_lo = {BODY_SMALL, WEP_ENERGY, WEP_SNIPER, MOVE_HASTE,   DEF_GROWTH,  ULT_DEATH,   true};
        else                        my_lo = {BODY_SMALL, WEP_STAFF,  WEP_ENERGY, MOVE_DASH,    DEF_SHIELD,  ULT_BLESS,   true};
    } else if (COMP_ID == 13) {
        // C01_BladeSniperHyb (#3 刀狙奶均衡混编)
        if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_BLADE,  WEP_BLADE,  MOVE_DASH,    DEF_GROWTH,  ULT_LASER, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_SNIPER, WEP_SNIPER, MOVE_HASTE,   DEF_SHIELD,  ULT_DEATH, true};
        else                        my_lo = {BODY_SMALL,  WEP_STAFF,  WEP_ENERGY, MOVE_STEALTH, DEF_DEFLECT, ULT_BLESS, true};
    } else if (COMP_ID == 14) {
        // C13_DoubleDeath (双死宣+过载)
        if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_BLADE,  WEP_BLADE,  MOVE_DASH,  DEF_GROWTH,  ULT_DEATH, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_ENERGY, WEP_SNIPER, MOVE_HASTE, DEF_SHIELD,  ULT_DEATH, true};
        else                        my_lo = {BODY_LARGE,  WEP_STAFF,  WEP_ENERGY, MOVE_DASH,  DEF_DEFLECT, ULT_BLESS, true};
    } else if (COMP_ID == 15) {
        // K3_DBladeDeflect (双偏转双刀)
        if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_BLADE, WEP_BLADE, MOVE_DASH,  DEF_DEFLECT, ULT_LASER,   true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_BLADE, WEP_BLADE, MOVE_HASTE, DEF_DEFLECT, ULT_PHANTOM, true};
        else                        my_lo = {BODY_LARGE,  WEP_STAFF, WEP_BLADE, MOVE_DASH,  DEF_SHIELD,  ULT_BLESS,   true};
    } else if (COMP_ID == 16) {
        // C12_PhantomSniper (鬼魅双狙刺杀)
        if (slot_in_team == 0)      my_lo = {BODY_MEDIUM, WEP_BLADE,  WEP_BLADE,  MOVE_STEALTH, DEF_DEFLECT, ULT_PHANTOM, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_SNIPER, WEP_SNIPER, MOVE_HASTE,   DEF_GROWTH,  ULT_DEATH,   true};
        else                        my_lo = {BODY_SMALL,  WEP_STAFF,  WEP_SNIPER, MOVE_DASH,    DEF_SHIELD,  ULT_BLESS,   true};
    } else if (COMP_ID == 17) {
        // C14_TrapLaser (陷阱双激光控场)
        if (slot_in_team == 0)      my_lo = {BODY_MEDIUM, WEP_STAFF,  WEP_ENERGY, MOVE_DASH,  DEF_SHIELD,  ULT_BLESS, true};
        else if (slot_in_team == 1) my_lo = {BODY_LARGE,  WEP_BLADE,  WEP_STAFF,  MOVE_DASH,  DEF_DEFLECT, ULT_LASER, true};
        else                        my_lo = {BODY_MEDIUM, WEP_SNIPER, WEP_SNIPER, MOVE_HASTE, DEF_GROWTH,  ULT_LASER, true};
    } else if (COMP_ID == 18) {
        // C09_ZeroBladeCtrl (零刀纯远程双狙过载控场)
        if (slot_in_team == 0)      my_lo = {BODY_MEDIUM, WEP_SNIPER, WEP_SNIPER, MOVE_HASTE, DEF_DEFLECT, ULT_DEATH, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_ENERGY, WEP_STAFF,  MOVE_DASH,  DEF_GROWTH,  ULT_LASER, true};
        else                        my_lo = {BODY_LARGE,  WEP_STAFF,  WEP_ENERGY, MOVE_DASH,  DEF_SHIELD,  ULT_BLESS, true};
    } else if (COMP_ID == 19) {
        // C08_BalancedPlus (无重复武器经典升级版)
        if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_BLADE,  WEP_ENERGY, MOVE_DASH,    DEF_DEFLECT, ULT_LASER, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_SNIPER, WEP_SNIPER, MOVE_STEALTH, DEF_SHIELD,  ULT_DEATH, true};
        else                        my_lo = {BODY_SMALL,  WEP_STAFF,  WEP_ENERGY, MOVE_HASTE,   DEF_GROWTH,  ULT_BLESS, true};
    } else if (COMP_ID == 20) {
        // N01_DeflectShieldTwin (偏转回CD+护盾双刀)
        if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_BLADE, WEP_BLADE,  MOVE_DASH, DEF_DEFLECT, ULT_LASER, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_BLADE, WEP_BLADE,  MOVE_DASH, DEF_SHIELD,  ULT_LASER, true};
        else                        my_lo = {BODY_MEDIUM, WEP_STAFF, WEP_ENERGY, MOVE_DASH, DEF_SHIELD,  ULT_BLESS, true};
    } else if (COMP_ID == 21) {
        // N02_MedDBlade2Sup (大型生长单刀核双保排)
        if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_BLADE, WEP_BLADE,  MOVE_DASH, DEF_GROWTH,  ULT_LASER, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_STAFF, WEP_ENERGY, MOVE_DASH, DEF_SHIELD,  ULT_LASER, true};
        else                        my_lo = {BODY_SMALL,  WEP_STAFF, WEP_ENERGY, MOVE_DASH, DEF_SHIELD,  ULT_BLESS, true};
    } else if (COMP_ID == 22) {
        // N03_ShieldWallBlade (生长主核+刀辅奶双盾墙)
        if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_BLADE, WEP_BLADE,  MOVE_DASH, DEF_GROWTH, ULT_LASER, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_BLADE, WEP_STAFF,  MOVE_DASH, DEF_SHIELD, ULT_DEATH, true};
        else                        my_lo = {BODY_MEDIUM, WEP_STAFF, WEP_ENERGY, MOVE_DASH, DEF_SHIELD, ULT_BLESS, true};
    } else if (COMP_ID == 23) {
        // N04_DeflectBladeSniper (新版刀狙奶偏转双盾阵)
        if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_BLADE,  WEP_BLADE,  MOVE_DASH,  DEF_DEFLECT, ULT_LASER, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_SNIPER, WEP_ENERGY, MOVE_DASH,  DEF_SHIELD,  ULT_DEATH, true};
        else                        my_lo = {BODY_MEDIUM, WEP_STAFF,  WEP_ENERGY, MOVE_HASTE, DEF_SHIELD,  ULT_BLESS, true};
    } else if (COMP_ID == 24) {
        // N05_SmallMedAssassins (轻中鬼魅双刺客冲锋)
        if (slot_in_team == 0)      my_lo = {BODY_SMALL,  WEP_BLADE, WEP_BLADE,  MOVE_DASH,  DEF_DEFLECT, ULT_PHANTOM, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_BLADE, WEP_ENERGY, MOVE_HASTE, DEF_GROWTH,  ULT_DEATH,   true};
        else                        my_lo = {BODY_SMALL,  WEP_STAFF, WEP_ENERGY, MOVE_DASH,  DEF_SHIELD,  ULT_BLESS,   true};
    } else if (COMP_ID == 25) {
        // N06_TripleDeflectRush (三偏转回CD前压)
        if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_BLADE, WEP_BLADE, MOVE_DASH, DEF_DEFLECT, ULT_LASER, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_BLADE, WEP_BLADE, MOVE_DASH, DEF_DEFLECT, ULT_LASER, true};
        else                        my_lo = {BODY_MEDIUM, WEP_STAFF, WEP_BLADE, MOVE_DASH, DEF_DEFLECT, ULT_BLESS, true};
    } else if (COMP_ID == 26) {
        // N07_EnergyShieldKite (零刀双盾能量狙拉扯)
        if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_ENERGY, WEP_STAFF,  MOVE_DASH, DEF_SHIELD,  ULT_LASER, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_SNIPER, WEP_ENERGY, MOVE_DASH, DEF_SHIELD,  ULT_DEATH, true};
        else                        my_lo = {BODY_SMALL,  WEP_STAFF,  WEP_ENERGY, MOVE_DASH, DEF_DEFLECT, ULT_BLESS, true};
    } else if (COMP_ID == 27) {
        // N08_StaffLaserCore (重刀+双法杖双激光)
        if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_BLADE, WEP_BLADE,  MOVE_DASH,  DEF_GROWTH, ULT_LASER, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_STAFF, WEP_ENERGY, MOVE_DASH,  DEF_SHIELD, ULT_LASER, true};
        else                        my_lo = {BODY_MEDIUM, WEP_STAFF, WEP_SNIPER, MOVE_HASTE, DEF_SHIELD, ULT_DEATH, true};
    } else if (COMP_ID == 28) {
        // K2_MedDBlade (中双刀经典强阵)
        if (slot_in_team == 0)      my_lo = {BODY_MEDIUM, WEP_BLADE, WEP_BLADE, MOVE_DASH,    DEF_SHIELD, ULT_LASER, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_BLADE, WEP_BLADE, MOVE_HASTE,   DEF_GROWTH, ULT_LASER, true};
        else                        my_lo = {BODY_SMALL,  WEP_STAFF, WEP_BLADE, MOVE_STEALTH, DEF_SHIELD, ULT_BLESS, true};
    } else if (COMP_ID == 30) {
        // V01_OverloadKiteGuard (v3.0 零刀纯远程双能量续航炮台队)
        if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_ENERGY, WEP_STAFF,  MOVE_DASH,    DEF_GROWTH,  ULT_LASER, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_ENERGY, WEP_STAFF,  MOVE_STEALTH, DEF_GROWTH,  ULT_DEATH, true};
        else                        my_lo = {BODY_SMALL,  WEP_STAFF,  WEP_ENERGY, MOVE_DASH,    DEF_DEFLECT, ULT_BLESS, true};
    } else if (COMP_ID == 31) {
        // V02_BalancedEnergySniperShield (v3.2 三色均衡能狙奶阵：大能量法杖生长死宣 + 中主狙能量隐匿护盾激光 + 小法杖能量偏转祝福)
        if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_ENERGY, WEP_STAFF,  MOVE_DASH,    DEF_GROWTH,  ULT_DEATH, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_SNIPER, WEP_ENERGY, MOVE_STEALTH, DEF_SHIELD,  ULT_LASER, true};
        else                        my_lo = {BODY_SMALL,  WEP_STAFF,  WEP_ENERGY, MOVE_DASH,    DEF_DEFLECT, ULT_BLESS, true};
    } else if (COMP_ID == 32) {
        // V03_SmallOverloadAssassins (鬼魅刺客+过载30%减速追击)
        if (slot_in_team == 0)      my_lo = {BODY_SMALL,  WEP_BLADE,  WEP_BLADE,  MOVE_DASH,  DEF_DEFLECT, ULT_PHANTOM, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_ENERGY, WEP_SNIPER, MOVE_HASTE, DEF_GROWTH,  ULT_DEATH,   true};
        else                        my_lo = {BODY_SMALL,  WEP_STAFF,  WEP_ENERGY, MOVE_DASH,  DEF_SHIELD,  ULT_BLESS,   true};
    } else if (COMP_ID == 33) {
        // V04_DoubleEnergyLaser (零刀双能量弹强控粘打)
        if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_ENERGY, WEP_STAFF,  MOVE_DASH,    DEF_SHIELD,  ULT_LASER, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_ENERGY, WEP_SNIPER, MOVE_STEALTH, DEF_GROWTH,  ULT_DEATH, true};
        else                        my_lo = {BODY_MEDIUM, WEP_STAFF,  WEP_ENERGY, MOVE_DASH,    DEF_DEFLECT, ULT_BLESS, true};
    } else if (COMP_ID == 34) {
        // V05_SniperEnergyBlade (大刀+中过载狙辅+法杖经典三核)
        if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_BLADE,  WEP_BLADE,  MOVE_DASH,    DEF_GROWTH,  ULT_LASER, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_ENERGY, WEP_SNIPER, MOVE_STEALTH, DEF_SHIELD,  ULT_DEATH, true};
        else                        my_lo = {BODY_MEDIUM, WEP_STAFF,  WEP_SNIPER, MOVE_DASH,    DEF_DEFLECT, ULT_BLESS, true};
    } else if (COMP_ID == 35) {
        // V06_PhantomSniperV23 (中偏转鬼魅+中狙死宣+小法杖护盾)
        if (slot_in_team == 0)      my_lo = {BODY_MEDIUM, WEP_BLADE,  WEP_BLADE,  MOVE_DASH,  DEF_DEFLECT, ULT_PHANTOM, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_SNIPER, WEP_ENERGY, MOVE_HASTE, DEF_SHIELD,  ULT_DEATH,   true};
        else                        my_lo = {BODY_SMALL,  WEP_STAFF,  WEP_ENERGY, MOVE_DASH,  DEF_SHIELD,  ULT_BLESS,   true};
    } else if (COMP_ID == 36) {
        // V07_DeflectOverloadTwin (大偏转刀+中偏转过载双核)
        if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_BLADE,  WEP_BLADE, MOVE_DASH,  DEF_DEFLECT, ULT_LASER, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_ENERGY, WEP_BLADE, MOVE_HASTE, DEF_DEFLECT, ULT_LASER, true};
        else                        my_lo = {BODY_MEDIUM, WEP_STAFF,  WEP_ENERGY,MOVE_DASH,  DEF_SHIELD,  ULT_BLESS, true};
    } else if (COMP_ID == 37) {
        // V08_MedEnDoubleStaff (零刀过载双法杖续航控)
        if (slot_in_team == 0)      my_lo = {BODY_MEDIUM, WEP_ENERGY, WEP_SNIPER, MOVE_STEALTH, DEF_GROWTH,  ULT_DEATH, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_STAFF,  WEP_ENERGY, MOVE_DASH,    DEF_SHIELD,  ULT_LASER, true};
        else                        my_lo = {BODY_SMALL,  WEP_STAFF,  WEP_ENERGY, MOVE_DASH,    DEF_DEFLECT, ULT_BLESS, true};
    } else if (COMP_ID == 40) {
        // W01_MedSniperDualBlade (中主狙死宣+重刀+偏转刀奶双核)
        if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_BLADE,  WEP_BLADE,  MOVE_DASH, DEF_GROWTH,  ULT_LASER, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_BLADE,  WEP_STAFF,  MOVE_DASH, DEF_DEFLECT, ULT_LASER, true};
        else                        my_lo = {BODY_MEDIUM, WEP_SNIPER, WEP_ENERGY, MOVE_DASH, DEF_SHIELD,  ULT_DEATH, true};
    } else if (COMP_ID == 41) {
        // W02_SniperStaffHyb (主狙副法杖+重刀+轻法杖新混编)
        if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_BLADE,  WEP_BLADE,  MOVE_DASH,  DEF_GROWTH,  ULT_LASER, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_SNIPER, WEP_STAFF,  MOVE_HASTE, DEF_SHIELD,  ULT_DEATH, true};
        else                        my_lo = {BODY_SMALL,  WEP_STAFF,  WEP_ENERGY, MOVE_DASH,  DEF_DEFLECT, ULT_BLESS, true};
    } else if (COMP_ID == 42) {
        // W03_PhantomSniperDash (三冲刺免减速：鬼魅刺客+主狙+法杖)
        if (slot_in_team == 0)      my_lo = {BODY_SMALL,  WEP_BLADE,  WEP_BLADE,  MOVE_DASH, DEF_DEFLECT, ULT_PHANTOM, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_SNIPER, WEP_ENERGY, MOVE_DASH, DEF_GROWTH,  ULT_DEATH,   true};
        else                        my_lo = {BODY_SMALL,  WEP_STAFF,  WEP_ENERGY, MOVE_DASH, DEF_SHIELD,  ULT_BLESS,   true};
    } else if (COMP_ID == 43) {
        // W04_LargeSniperBrawler (大主狙死宣+大双刀+中法杖铁壁)
        if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_SNIPER, WEP_ENERGY, MOVE_DASH, DEF_GROWTH,  ULT_DEATH, true};
        else if (slot_in_team == 1) my_lo = {BODY_LARGE,  WEP_BLADE,  WEP_BLADE,  MOVE_DASH, DEF_DEFLECT, ULT_LASER, true};
        else                        my_lo = {BODY_MEDIUM, WEP_STAFF,  WEP_ENERGY, MOVE_DASH, DEF_SHIELD,  ULT_BLESS, true};
    } else if (COMP_ID == 44) {
        // W05_DoubleSniperGuard (重刀单核+中轻双主狙击)
        if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_BLADE,  WEP_BLADE,  MOVE_DASH,    DEF_GROWTH,  ULT_LASER, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_SNIPER, WEP_STAFF,  MOVE_STEALTH, DEF_SHIELD,  ULT_DEATH, true};
        else                        my_lo = {BODY_SMALL,  WEP_SNIPER, WEP_ENERGY, MOVE_DASH,    DEF_DEFLECT, ULT_BLESS, true};
    } else if (COMP_ID == 45) {
        // W06_DashAssassinCore (三冲刺免减速：轻鬼魅+中双刀+中法杖)
        if (slot_in_team == 0)      my_lo = {BODY_SMALL,  WEP_BLADE, WEP_BLADE,  MOVE_DASH, DEF_DEFLECT, ULT_PHANTOM, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_BLADE, WEP_BLADE,  MOVE_DASH, DEF_GROWTH,  ULT_LASER,   true};
        else                        my_lo = {BODY_MEDIUM, WEP_STAFF, WEP_ENERGY, MOVE_DASH, DEF_SHIELD,  ULT_BLESS,   true};
    } else if (COMP_ID == 46) {
        // W07_SniperEnergyTank (零刀重狙激光+过载死宣+小法杖)
        if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_SNIPER, WEP_STAFF,  MOVE_DASH,    DEF_SHIELD,  ULT_LASER, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_ENERGY, WEP_SNIPER, MOVE_STEALTH, DEF_GROWTH,  ULT_DEATH, true};
        else                        my_lo = {BODY_SMALL,  WEP_STAFF,  WEP_ENERGY, MOVE_DASH,    DEF_DEFLECT, ULT_BLESS, true};
    } else if (COMP_ID == 47) {
        // W08_SniperShieldWall (双盾墙变体：重刀+中主狙副法杖+中法杖)
        if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_BLADE,  WEP_BLADE,  MOVE_DASH, DEF_GROWTH, ULT_LASER, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_SNIPER, WEP_STAFF,  MOVE_DASH, DEF_SHIELD, ULT_DEATH, true};
        else                        my_lo = {BODY_MEDIUM, WEP_STAFF,  WEP_ENERGY, MOVE_DASH, DEF_SHIELD, ULT_BLESS, true};
    } else {
        // COMP_ID == 0：镜像 baseline_balanced 配装
        if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_BLADE,  WEP_ENERGY, MOVE_DASH,    DEF_DEFLECT, ULT_LASER, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_SNIPER, WEP_ENERGY, MOVE_HASTE,   DEF_SHIELD,  ULT_DEATH, true};
        else                        my_lo = {BODY_SMALL,  WEP_STAFF,  WEP_ENERGY, MOVE_STEALTH, DEF_GROWTH,  ULT_BLESS, true};
    }

    static const Loadout preset[3] = {{0,2,2,0,2,0,true}, {1,1,3,2,2,1,true}, {2,3,0,0,1,3,true}};
    my_lo=preset[slot_in_team];
    std::cout << my_lo.body << ' ' << my_lo.main_w << ' ' << my_lo.sub_w << ' '
              << my_lo.move_s << ' ' << my_lo.def_s << ' ' << my_lo.ult_s << std::endl;

    Loadout init_los[6]{};
    for (int i = 0; i < 6; ++i) {
        std::cin >> init_los[i].body >> init_los[i].main_w >> init_los[i].sub_w
                 >> init_los[i].move_s >> init_los[i].def_s >> init_los[i].ult_s;
        init_los[i].ok = true;
    }
    std::cout << strong_ai::draft_msg(slot_in_team, init_los) << std::endl;
    i64 team_msgs[3]{};
    std::cin >> team_msgs[0] >> team_msgs[1] >> team_msgs[2];
    Loadout req_lo = strong_ai::draft_swap(slot_in_team, init_los, team_msgs);
    std::cout << req_lo.body << ' ' << req_lo.main_w << ' ' << req_lo.sub_w << ' '
              << req_lo.move_s << ' ' << req_lo.def_s << ' ' << req_lo.ult_s << std::endl;

    Loadout all_los[6]{};
    for (int i = 0; i < 6; ++i) {
        std::cin >> all_los[i].body >> all_los[i].main_w >> all_los[i].sub_w
                 >> all_los[i].move_s >> all_los[i].def_s >> all_los[i].ult_s;
        all_los[i].ok = true;
    }
    my_lo = all_los[0];

    strong_ai::StrongAgent agent;
    agent.init(cfg, slot_in_team, all_los);

    Obs o;
    size_t n_projs = 0;
    while (std::cin >> o.t >> o.left >> o.my_score >> o.opp_score >> o.zone_owner >> o.zone_prog
                    >> o.hp_item_on >> o.hp_item_timer >> o.sp_item_on >> o.sp_item_timer >> n_projs) {
        for (int i = 0; i < 6; ++i) {
            UnitObs& u = o.units[i];
            u.body = all_los[i].body;
            u.main_w = all_los[i].main_w;
            u.sub_w = all_los[i].sub_w;
            u.move_s = all_los[i].move_s;
            u.def_s = all_los[i].def_s;
            u.ult_s = all_los[i].ult_s;
            std::cin >> u.vis_slot >> u.team >> u.visible >> u.alive >> u.x >> u.y >> u.dir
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
        o.projs.resize(n_projs);
        for (size_t i = 0; i < n_projs; ++i) {
            std::cin >> o.projs[i].kind >> o.projs[i].team >> o.projs[i].x >> o.projs[i].y
                     >> o.projs[i].vx >> o.projs[i].vy >> o.projs[i].radius >> o.projs[i].target_slot;
        }
        Action a = agent.act(o);
        std::cout << a.kind << ' ' << a.arg0 << ' ' << a.arg1 << ' ' << a.arg2 << ' ' << a.msg << std::endl;
    }
    return 0;
}
#endif
