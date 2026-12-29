// submission/solo.cpp —— HexArena 3v3 自适应协同与前向推演智能体 (p10 - v5 Half2)
#include "hexarena.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

using namespace hexarena;

namespace {

constexpr i64 INF64 = (1LL << 60);

inline i64 sqr(i64 x) { return x * x; }
inline i64 dist2_xy(i64 x0, i64 y0, i64 x1, i64 y1) { return sqr(x1 - x0) + sqr(y1 - y0); }
inline i64 dist_xy(i64 x0, i64 y0, i64 x1, i64 y1) { return isqrt(dist2_xy(x0, y0, x1, y1)); }

inline i64 body_rad(int body) {
    return body == BODY_LARGE ? 1500 : (body == BODY_MEDIUM ? 1000 : 600);
}

// ------------------------------------------------------------ MSG 8-bit 编解码
// bits 0..1: focus enemy (0=none, 1=vis3, 2=vis4, 3=vis5)
// bits 2..3: macro intent (0=zone/fight, 1=claim_hp, 2=claim_sp, 3=retreat/regroup)
// bits 4..5: support target team-seat (0=none, 1=seat0, 2=seat1, 3=seat2)
// bits 6..7: commit kind (0=none, 1=staff_heal, 2=shield_or_bless, 3=off_ult_on_focus)
struct DecodedMsg {
    int focus_vis = -1;
    int macro = 0;
    int sup_seat = -1;
    int commit = 0;
};

inline i64 encode_msg(int focus_vis, int macro, int sup_seat, int commit) {
    int f = (focus_vis >= 3 && focus_vis <= 5) ? (focus_vis - 2) : 0;
    int m = iclamp(macro, 0, 3);
    int s = (sup_seat >= 0 && sup_seat <= 2) ? (sup_seat + 1) : 0;
    int c = iclamp(commit, 0, 3);
    return i64(f | (m << 2) | (s << 4) | (c << 6));
}

inline DecodedMsg decode_msg(i64 raw) {
    DecodedMsg d;
    if (raw <= 0 || raw > 255) return d;
    int v = int(raw);
    int f = v & 3;
    d.focus_vis = (f >= 1 && f <= 3) ? (f + 2) : -1;
    d.macro = (v >> 2) & 3;
    int s = (v >> 4) & 3;
    d.sup_seat = (s >= 1 && s <= 3) ? (s - 1) : -1;
    d.commit = (v >> 6) & 3;
    return d;
}

inline void build_ally_seat_map(int my_seat, int vis_to_seat[3], int seat_to_vis[3]) {
    vis_to_seat[0] = my_seat;
    int k = 1;
    for (int s = 0; s < 3; ++s) {
        if (s != my_seat) vis_to_seat[k++] = s;
    }
    for (int v = 0; v < 3; ++v) seat_to_vis[vis_to_seat[v]] = v;
}

// ------------------------------------------------------------ BP 阵容与克制决策
Loadout initial_preset_for_seat(int seat) {
    if (seat == 0) {
        // 重装双刀前排（下半场强力击史诗加强：+20吸血可叠加 + 1刻眩晕断前摇 + 2.0s 30%减速！）
        return Loadout{BODY_LARGE, WEP_BLADE, WEP_BLADE, MOVE_DASH, DEF_GROWTH, ULT_DEATH, true};
    }
    if (seat == 1) {
        // 中型 500 移速高机动重伤狙奶核（500移速免疫400移速大刀平追 + 隐匿破死宣 + 应急护盾防背刺无视重伤）
        return Loadout{BODY_MEDIUM, WEP_SNIPER, WEP_STAFF, MOVE_STEALTH, DEF_SHIELD, ULT_DEATH, true};
    }
    // 小型 750 移速主奶控场道具王：法杖 + 能量弹 + 冲刺 + 偏转力场 + 神秘祝福
    return Loadout{BODY_SMALL, WEP_STAFF, WEP_ENERGY, MOVE_DASH, DEF_DEFLECT, ULT_BLESS, true};
}

struct SwapProposal {
    int priority_tier = 0;
    Loadout target{};
};

SwapProposal evaluate_bp_swap(int my_seat, i64 round_idx, i64 prev_my_sc, i64 prev_opp_sc,
                              const Loadout init_los[6]) {
    SwapProposal prop;
    prop.priority_tier = 0;
    prop.target = init_los[0];

    int opp_small = 0, opp_large = 0;
    int opp_blade_main = 0, opp_sniper = 0, opp_energy_main = 0;
    int opp_stealth = 0;
    for (int e = 3; e < 6; ++e) {
        if (init_los[e].body == BODY_SMALL) ++opp_small;
        if (init_los[e].body == BODY_LARGE) ++opp_large;
        if (init_los[e].main_w == WEP_BLADE) ++opp_blade_main;
        if (init_los[e].main_w == WEP_SNIPER || init_los[e].sub_w == WEP_SNIPER) ++opp_sniper;
        if (init_los[e].main_w == WEP_ENERGY) ++opp_energy_main;
        if (init_los[e].move_s == MOVE_STEALTH) ++opp_stealth;
    }

    int my_staff_cnt = 0;
    for (int a = 0; a < 3; ++a) {
        if (init_los[a].main_w == WEP_STAFF) ++my_staff_cnt;
    }

    // 0) 兜底：无主奶则 2 号位补主奶
    if (my_staff_cnt == 0 && my_seat == 2) {
        Loadout want{BODY_SMALL, WEP_STAFF, WEP_ENERGY, MOVE_DASH, DEF_DEFLECT, ULT_BLESS, true};
        if (want != init_los[0]) {
            prop.priority_tier = 62;
            prop.target = want;
            return prop;
        }
    }

    // 1) 克制高速小体型/无坦克风筝阵（如 p6 / strong_ranged）：
    //    第0局 0 号位先切【重装过载能量弹/法杖】；第1+局 1 号位再把易被750移速躲开的狙击切为【中型过载能量弹/法杖】，双过载能量弹+三奶+双死宣平推小脆皮！
    if (opp_blade_main == 0 && (opp_small >= 2 || opp_large == 0)) {
        if (my_seat == 0) {
            Loadout want{BODY_LARGE, WEP_ENERGY, WEP_STAFF, MOVE_DASH, DEF_GROWTH, ULT_DEATH, true};
            if (want != init_los[0]) {
                prop.priority_tier = 58;
                prop.target = want;
                return prop;
            }
        }
        if (my_seat == 1) {
            int want_ult = (opp_stealth >= 2) ? ULT_LASER : ULT_DEATH;
            Loadout want{BODY_MEDIUM, WEP_ENERGY, WEP_STAFF, MOVE_STEALTH, DEF_SHIELD, want_ult, true};
            if (want != init_los[0]) {
                prop.priority_tier = 56;
                prop.target = want;
            }
            return prop;
        }
    }

    // 2) 系列赛自适应反制（第 1+ 局）：若上局面对无主刀的纯远程/控场队（如 p3 / p11 / p7）输分超过 25 分，
    //    说明双刀前排被风筝或集火消耗，0 号位果断切换为【重装过载能量弹/法杖】组成双大远程三奶铁桶阵！
    if (opp_blade_main == 0 && round_idx >= 1 && prev_my_sc >= 0 && prev_my_sc + 25 < prev_opp_sc) {
        if (my_seat == 0 && init_los[0].main_w == WEP_BLADE) {
            Loadout want{BODY_LARGE, WEP_ENERGY, WEP_STAFF, MOVE_DASH, DEF_GROWTH, ULT_DEATH, true};
            prop.priority_tier = 54;
            prop.target = want;
            return prop;
        }
    }

    // 3) 若对手有近战刀手，确保 0 号位是满移速重装双刀（吸血+眩晕断蓄力天克冲阵！）
    if (opp_blade_main >= 1 && my_seat == 0) {
        Loadout want{BODY_LARGE, WEP_BLADE, WEP_BLADE, MOVE_DASH, DEF_GROWTH, ULT_DEATH, true};
        if (want != init_los[0]) {
            prop.priority_tier = 52;
            prop.target = want;
            return prop;
        }
    }

    // 4) 确保 1 号位保持重伤狙奶核（对手 >=2 隐匿时换激光防双死宣落空）
    if (my_seat == 1) {
        int want_ult = (opp_stealth >= 2) ? ULT_LASER : ULT_DEATH;
        Loadout want{BODY_MEDIUM, WEP_SNIPER, WEP_STAFF, MOVE_STEALTH, DEF_SHIELD, want_ult, true};
        if (want != init_los[0]) {
            prop.priority_tier = (opp_stealth >= 2) ? 46 : 40;
            prop.target = want;
            return prop;
        }
    }

    (void)opp_sniper;
    (void)opp_energy_main;
    return prop;
}

// ------------------------------------------------------------ 敌人轨迹追踪与预测
struct EnemyTracker {
    static constexpr int HIST = 8;
    i64 hx[6][HIST]{};
    i64 hy[6][HIST]{};
    int hlen[6]{};
    int prev_vis[6]{};
    int prev_alive[6]{};
    i64 vx_smooth[6]{};
    i64 vy_smooth[6]{};
    i64 vx_net6[6]{};
    i64 vy_net6[6]{};
    i64 consistency_permille[6]{};

    i64 last_seen_x[6]{};
    i64 last_seen_y[6]{};
    i64 last_seen_t[6]{-1000, -1000, -1000, -1000, -1000, -1000};
    i64 last_stealth_start_t[6]{-1000, -1000, -1000, -1000, -1000, -1000};

    void update(i64 t, const UnitObs u[6], const Loadout los[6]) {
        for (int i = 0; i < 6; ++i) {
            if (!u[i].alive) {
                hlen[i] = 0;
                vx_smooth[i] = vy_smooth[i] = vx_net6[i] = vy_net6[i] = 0;
                consistency_permille[i] = 1000;
                prev_alive[i] = 0;
                prev_vis[i] = u[i].visible;
                continue;
            }
            if (!u[i].visible) {
                if (prev_alive[i] && prev_vis[i] == 1) {
                    last_stealth_start_t[i] = t;
                }
                hlen[i] = 0;
                prev_vis[i] = 0;
                prev_alive[i] = 1;
                continue;
            }

            last_seen_x[i] = u[i].x;
            last_seen_y[i] = u[i].y;
            last_seen_t[i] = t;

            const i64 max_spd = body_base_speed(los[i].body) * 2 + 1600;
            if (!prev_alive[i] || !prev_vis[i] || hlen[i] == 0) {
                hlen[i] = 1;
                hx[i][0] = u[i].x;
                hy[i][0] = u[i].y;
                vx_smooth[i] = vy_smooth[i] = vx_net6[i] = vy_net6[i] = 0;
                consistency_permille[i] = 1000;
            } else {
                i64 dx = u[i].x - hx[i][0];
                i64 dy = u[i].y - hy[i][0];
                if (sqr(dx) + sqr(dy) > sqr(max_spd * 2)) {
                    hlen[i] = 1;
                    hx[i][0] = u[i].x;
                    hy[i][0] = u[i].y;
                    vx_smooth[i] = vy_smooth[i] = vx_net6[i] = vy_net6[i] = 0;
                    consistency_permille[i] = 1000;
                } else {
                    for (int k = HIST - 1; k >= 1; --k) {
                        hx[i][k] = hx[i][k - 1];
                        hy[i][k] = hy[i][k - 1];
                    }
                    hx[i][0] = u[i].x;
                    hy[i][0] = u[i].y;
                    if (hlen[i] < HIST) ++hlen[i];

                    vx_smooth[i] = tdiv(vx_smooth[i] * 2 + dx * 3, 5);
                    vy_smooth[i] = tdiv(vy_smooth[i] * 2 + dy * 3, 5);

                    int span = imin(hlen[i] - 1, 6);
                    if (span >= 1) {
                        i64 net_dx = hx[i][0] - hx[i][span];
                        i64 net_dy = hy[i][0] - hy[i][span];
                        vx_net6[i] = tdiv(net_dx, span);
                        vy_net6[i] = tdiv(net_dy, span);
                        i64 path_len = 0;
                        for (int k = 0; k < span; ++k) {
                            path_len += dist_xy(hx[i][k + 1], hy[i][k + 1], hx[i][k], hy[i][k]);
                        }
                        i64 net_len = dist_xy(hx[i][span], hy[i][span], hx[i][0], hy[i][0]);
                        consistency_permille[i] = (path_len > 50) ? iclamp(tdiv(net_len * 1000, path_len), 0, 1000) : 1000;
                    }
                }
            }
            prev_vis[i] = 1;
            prev_alive[i] = 1;
        }
    }

    void predict_pos(const Game& ref_g, const UnitObs u[6], const Loadout los[6],
                     int idx, i64 dt, i64& ox, i64& oy) const {
        if (!u[idx].visible) {
            ox = last_seen_x[idx];
            oy = last_seen_y[idx];
            return;
        }
        Unit dummy{};
        dummy.radius = body_rad(los[idx].body);
        dummy.x = u[idx].x;
        dummy.y = u[idx].y;
        if (dt <= 0 || !u[idx].alive) {
            ox = dummy.x;
            oy = dummy.y;
            return;
        }

        i64 lock_t = imax(imax(u[idx].stun_t, u[idx].recovery_t), imax(u[idx].windup_t, u[idx].laser_t));
        if (u[idx].dash_t > 0) {
            i64 d_steps = imin(dt, u[idx].dash_t);
            dummy.x += tdiv(1500 * cos_mdeg(u[idx].dir), TRIG_SCALE) * d_steps;
            dummy.y += tdiv(1500 * sin_mdeg(u[idx].dir), TRIG_SCALE) * d_steps;
            ref_g.clamp_to_arena(dummy, u[idx].dash_t > d_steps);
            dt -= d_steps;
            lock_t = 0;
        }

        i64 move_ticks = imax(0LL, dt - lock_t);
        if (move_ticks > 0) {
            i64 c = consistency_permille[idx];
            // 针对高频左右横移晃动目标 (c < 550，如 strong_ranged / p6 / p11)：
            // 先回归近期横移轨迹均值中心，再仅沿 6 刻净位移方向小幅外推，彻底克制假动作骗预判！
            if (c < 520 && hlen[idx] >= 4) {
                int n_avg = imin(hlen[idx], 6);
                i64 sum_x = 0, sum_y = 0;
                for (int k = 0; k < n_avg; ++k) {
                    sum_x += hx[idx][k];
                    sum_y += hy[idx][k];
                }
                dummy.x = tdiv(dummy.x + tdiv(sum_x, n_avg), 2);
                dummy.y = tdiv(dummy.y + tdiv(sum_y, n_avg), 2);
                i64 eff_ticks = imin(move_ticks, 6LL);
                for (i64 s = 0; s < eff_ticks; ++s) {
                    dummy.x += tdiv(vx_net6[idx] * c, 1000);
                    dummy.y += tdiv(vy_net6[idx] * c, 1000);
                    ref_g.clamp_to_arena(dummy, false);
                }
            } else {
                i64 vx = tdiv(vx_smooth[idx] * c + vx_net6[idx] * (1000 - c), 1000);
                i64 vy = tdiv(vy_smooth[idx] * c + vy_net6[idx] * (1000 - c), 1000);
                i64 eff_ticks = move_ticks;
                if (eff_ticks > 4) {
                    eff_ticks = 4 + tdiv((eff_ticks - 4) * (350 + c * 45 / 100), 1000);
                }
                for (i64 s = 0; s < eff_ticks; ++s) {
                    dummy.x += vx;
                    dummy.y += vy;
                    ref_g.clamp_to_arena(dummy, false);
                }
            }
        }
        ox = dummy.x;
        oy = dummy.y;
    }
};

i64 compute_lead_dir(const Game& ref_g, const EnemyTracker& trk, const UnitObs u[6], const Loadout los[6],
                     i64 sx, i64 sy, i64 s_rad, int target_idx, i64 proj_speed, i64 extra_delay_ticks,
                     i64& out_px, i64& out_py, i64& out_dist) {
    i64 px = u[target_idx].visible ? u[target_idx].x : trk.last_seen_x[target_idx];
    i64 py = u[target_idx].visible ? u[target_idx].y : trk.last_seen_y[target_idx];
    for (int it = 0; it < 3; ++it) {
        i64 d = imax(0LL, dist_xy(sx, sy, px, py) - s_rad - 100);
        i64 fly_t = (proj_speed > 0) ? tdiv(d + proj_speed / 2, proj_speed) : 0;
        fly_t = iclamp(fly_t, 0, 24);
        trk.predict_pos(ref_g, u, los, target_idx, extra_delay_ticks + fly_t, px, py);
    }
    out_px = px;
    out_py = py;
    out_dist = dist_xy(sx, sy, px, py);
    return atan2_mdeg(py - sy, px - sx);
}

bool enemy_deflecting_from(const UnitObs& eu, i64 from_x, i64 from_y) {
    if (!eu.alive || !eu.visible || eu.deflect_t <= 2) return false;
    i64 atk_dir = atan2_mdeg(eu.y - from_y, eu.x - from_x);
    return iabs(angle_diff_mdeg(eu.deflect_dir, norm_mdeg(atk_dir + 180000))) <= 78000;
}

bool sniper_ray_blocked(const Config& cfg, i64 sx, i64 sy, i64 fire_dir, i64 target_dist) {
    i64 check_d = imax(1000LL, target_dist + 350);
    i64 ex = sx + tdiv(check_d * cos_mdeg(fire_dir), TRIG_SCALE);
    i64 ey = sy + tdiv(check_d * sin_mdeg(fire_dir), TRIG_SCALE);
    return NavGrid::segment_hits_wall(cfg, sx, sy, ex, ey, cfg.rad_sniper + 180);
}

// ------------------------------------------------------------ 自状态隐藏字段跟踪与 3 刻精确前向推演
struct SelfHiddenState {
    bool has_prev = false;
    UnitObs prev_u0{};
    bool windup_empowered = false;
    bool double_armed = false;
    i64 double_aim_dir = 90000;
    i64 double_charge_k = 0;
    i64 deflect_delay_t = 0;
    i64 shield_pending_t = 0;
    int shield_pending_target = 0;
    i64 last_body_dmg_t = -1000;
    i64 last_combat_action_t = -1000;
    i64 ticks_full_sp = 0;

    void sync_with_obs(i64 t, const UnitObs& cur, const Loadout& my_lo, const Action& exec_prev) {
        if (!cur.alive) {
            windup_empowered = false;
            double_armed = false;
            double_charge_k = 0;
            deflect_delay_t = 0;
            shield_pending_t = 0;
            ticks_full_sp = 0;
            has_prev = true;
            prev_u0 = cur;
            return;
        }
        if (deflect_delay_t > 0) --deflect_delay_t;
        if (shield_pending_t > 0) --shield_pending_t;
        if (cur.sp >= 10000) ++ticks_full_sp;
        else ticks_full_sp = 0;

        if (has_prev) {
            if (cur.hp < prev_u0.hp) {
                last_body_dmg_t = t - 1;
            }
            if ((cur.windup_t > 0 && (cur.windup_kind == 1 || cur.windup_kind == 2 || cur.windup_kind == 3 ||
                                      cur.windup_kind == 4 || cur.windup_kind == 6 || cur.windup_kind == 7 || cur.windup_kind == 8)) ||
                cur.laser_t > 0) {
                last_combat_action_t = t - 1;
            } else if ((exec_prev.kind == ACT_PRIMARY && my_lo.main_w != WEP_STAFF) ||
                       (exec_prev.kind == ACT_SECONDARY && my_lo.sub_w != WEP_STAFF) ||
                       (exec_prev.kind == ACT_ULT && my_lo.ult_s != ULT_BLESS)) {
                last_combat_action_t = t - 1;
            }

            if (cur.windup_t == 16 && cur.windup_kind == 3 && prev_u0.windup_t == 0) {
                windup_empowered = (prev_u0.double_ready_t > 0 && cur.double_ready_t == 0);
            } else if (cur.windup_t == 4 && cur.windup_kind == 1 && prev_u0.windup_t == 0) {
                windup_empowered = (prev_u0.empower_blade_t > 0 && cur.empower_blade_t == 0);
            } else if (cur.windup_t == 0) {
                windup_empowered = false;
            }

            if (cur.double_fire_cd == 6 && prev_u0.double_fire_cd == 0) {
                double_armed = false;
                double_aim_dir = cur.dir;
                i64 c1 = 16 - imax(0LL, prev_u0.windup_t - 1);
                double_charge_k = iclamp(c1 - 8, 0LL, 8LL);
            } else if (cur.double_fire_cd > 0) {
                if (exec_prev.kind == ACT_PRIMARY) {
                    double_armed = true;
                    double_aim_dir = cur.dir;
                }
            } else {
                double_armed = false;
                double_charge_k = 0;
            }

            if (my_lo.def_s == DEF_DEFLECT && cur.cd_def >= 318 && prev_u0.cd_def <= 1) {
                deflect_delay_t = 2;
            }
            if (my_lo.def_s == DEF_SHIELD && cur.cd_def >= 478 && prev_u0.cd_def <= 1) {
                shield_pending_t = 12;
                shield_pending_target = (exec_prev.arg0 >= 0 && exec_prev.arg0 <= 2) ? int(exec_prev.arg0) : 0;
            }
        }
        has_prev = true;
        prev_u0 = cur;
    }
};

void build_shadow_game(Game& g, i64 t, int zone_owner, i64 zone_prog,
                       int hp_on, i64 hp_tmr, int sp_on, i64 sp_tmr,
                       const UnitObs u[6], const Loadout los[6],
                       const std::vector<ProjObs>& projs,
                       const SelfHiddenState& hid, const EnemyTracker& trk) {
    g.t = t;
    g.over = false;
    g.log = false;
    g.zone_owner = zone_owner;
    g.zone_prog = zone_prog;
    g.no_input_delay.fill(true);

    g.items[0] = {0, g.cfg.hp_item_x, g.cfg.hp_item_y, hp_on != 0, hp_on ? 0 : hp_tmr};
    g.items[1] = {1, g.cfg.sp_item_x, g.cfg.sp_item_y, sp_on != 0, sp_on ? 0 : sp_tmr};

    std::array<Loadout, 6> arr_los;
    for (int i = 0; i < 6; ++i) arr_los[i] = los[i];
    g.set_loadouts(arr_los);

    g.traps.clear();
    for (int i = 0; i < 6; ++i) {
        Unit& gu = g.units[i];
        const UnitObs& o = u[i];
        gu.slot = i;
        gu.team = (i < 3) ? 0 : 1;
        gu.alive = (o.alive != 0);
        if (!gu.alive) {
            gu.hp = 0;
            gu.respawn_t = o.respawn_t;
            gu.sp = o.sp;
            continue;
        }
        if (!o.visible) {
            if (t - trk.last_seen_t[i] <= 40) {
                gu.x = trk.last_seen_x[i];
                gu.y = trk.last_seen_y[i];
            } else {
                gu.x = 0;
                gu.y = 75000;
            }
            gu.stealth_t = 20;
            gu.hp = gu.max_hp;
            continue;
        }
        gu.x = o.x;
        gu.y = o.y;
        gu.dir = o.dir;
        gu.hp = o.hp;
        gu.max_hp = o.max_hp;
        gu.shield = o.shield;
        gu.shield_t = o.shield_t;
        gu.sp = o.sp;
        gu.bounty = o.bounty;
        gu.stun_t = o.stun_t;
        gu.windup_t = o.windup_t;
        gu.windup_kind = o.windup_kind;
        gu.windup_arg0 = o.windup_arg0;
        gu.windup_arg1 = o.windup_arg1;
        gu.recovery_t = o.recovery_t;
        gu.dash_t = o.dash_t;
        if (gu.dash_t > 0) {
            gu.dash_dx = tdiv(1500 * cos_mdeg(gu.dir), TRIG_SCALE);
            gu.dash_dy = tdiv(1500 * sin_mdeg(gu.dir), TRIG_SCALE);
        }
        gu.laser_t = o.laser_t;
        gu.laser_dir = o.dir;
        gu.deflect_t = o.deflect_t;
        gu.deflect_dir = o.deflect_dir;
        gu.invuln_t = o.invuln_t;
        gu.unstop_t = o.unstop_t;
        gu.stealth_t = o.stealth_t;
        gu.respawn_t = o.respawn_t;
        gu.bless_lock_t = o.bless_t;
        gu.cd_main = o.cd_main;
        gu.cd_sub = o.cd_sub;
        gu.cd_gcd = o.cd_gcd;
        gu.cd_skill = o.cd_skill;
        gu.cd_move = o.cd_move;
        gu.cd_def = o.cd_def;
        for (int k = 0; k < 4; ++k) gu.ult_target_cd[k] = o.ult_target_cd[k];
        gu.growth_t = o.growth_t;
        gu.grievous_t = o.grievous_t;

        if (i == 0) {
            gu.slow_t = o.slow_t;
            gu.slow_pct = (o.slow_t > 0) ? 25 : 0;
            gu.spawn_haste_t = o.spawn_haste_t;
            gu.overload_t = o.overload_t;
            gu.empower_blade_t = o.empower_blade_t;
            gu.double_fire_cd = o.double_fire_cd;
            gu.haste_t = o.haste_t;
            gu.phantom_t = o.phantom_t;
            gu.double_ready_t = o.double_ready_t;
            gu.windup_empowered = hid.windup_empowered;
            gu.double_armed = hid.double_armed;
            gu.double_aim_dir = hid.double_aim_dir;
            gu.double_charge_k = hid.double_charge_k;
            gu.deflect_delay_t = hid.deflect_delay_t;
            gu.shield_pending_t = hid.shield_pending_t;
            gu.shield_pending_target = hid.shield_pending_target;
            gu.last_body_dmg_t = hid.last_body_dmg_t;
            gu.last_combat_action_t = hid.last_combat_action_t;
        }
    }

    g.projs.clear();
    g.projs.reserve(projs.size());
    for (size_t idx = 0; idx < projs.size(); ++idx) {
        const ProjObs& po = projs[idx];
        Projectile pr;
        pr.id = int(idx) + 1;
        pr.owner = (po.team == 0) ? 0 : 3;
        pr.team = po.team;
        pr.kind = po.kind;
        pr.x = po.x;
        pr.y = po.y;
        pr.prev_x = po.x;
        pr.prev_y = po.y;
        pr.vx = po.vx;
        pr.vy = po.vy;
        pr.speed = isqrt(sqr(po.vx) + sqr(po.vy));
        pr.radius = po.radius;
        pr.target_slot = po.target_slot;
        pr.dmg = (po.kind == 0) ? 1000 : (po.kind == 3 ? 4000 : (po.kind == 2 ? 3500 : 3200));
        pr.base_dmg = pr.dmg;
        pr.dist_left = (po.kind == 0) ? 45000 : 75000;
        pr.ttl = 150;
        pr.piercing = (po.kind == 2);
        pr.bypass_deflect = (po.kind == 2 || po.kind == 3);
        pr.grievous_t = (po.kind == 1 || po.kind == 2) ? 50 : 0;
        g.projs.push_back(pr);
    }
}

Action ContinuationActionForOther(int idx, const Unit& gu, const UnitObs& o, const EnemyTracker& trk) {
    Action a;
    if (!gu.alive || !o.visible) return a;
    if (gu.windup_t > 0) {
        if (gu.windup_kind == 3) { a.kind = ACT_PRIMARY; a.arg0 = gu.windup_arg0; return a; }
        if (gu.windup_kind == 4) { a.kind = ACT_SECONDARY; a.arg0 = gu.windup_arg0; return a; }
        if (gu.windup_kind == 1) { a.kind = ACT_PRIMARY; a.arg0 = gu.windup_arg0; return a; }
        if (gu.windup_kind == 2) { a.kind = ACT_SECONDARY; a.arg0 = gu.windup_arg0; return a; }
        return a;
    }
    i64 vx = trk.vx_smooth[idx], vy = trk.vy_smooth[idx];
    if (sqr(vx) + sqr(vy) > sqr(120)) {
        a.kind = ACT_MOVE;
        a.arg0 = atan2_mdeg(vy, vx);
        a.arg1 = 1000;
    }
    return a;
}

// ------------------------------------------------------------ 走位安全与多方向前向评估
struct DangerZoneTrap {
    i64 x, y;
    i64 explode_in;
};

i64 evaluate_point_danger(const Config& cfg, i64 px, i64 py, i64 my_rad, const Loadout& my_lo,
                          i64 step_idx, const Game& g3, const Loadout los[6],
                          const std::vector<DangerZoneTrap>& active_traps,
                          int intercept_ally_slot, i64 my_hp_total, i64 my_hp_pct) {
    i64 pen = 0;

    // 1) 魔能陷阱危险圈（不分敌我！）
    for (const auto& tr : active_traps) {
        if (tr.explode_in >= step_idx - 1 && tr.explode_in <= step_idx + 8) {
            i64 reach = 3200 + my_rad + 400;
            i64 d2 = dist2_xy(px, py, tr.x, tr.y);
            if (d2 <= sqr(reach)) {
                pen += 42000 + (sqr(reach) - d2) / 1500;
            }
        }
    }

    // 2) 飞行中敌方弹道预测碰撞
    for (const Projectile& pr : g3.projs) {
        if (!pr.active || pr.team == 0) continue;

        if (pr.kind == 3 && intercept_ally_slot >= 1 && pr.target_slot == intercept_ally_slot) {
            i64 bx0 = pr.x + pr.vx * (step_idx - 1);
            i64 by0 = pr.y + pr.vy * (step_idx - 1);
            i64 bx1 = pr.x + pr.vx * step_idx;
            i64 by1 = pr.y + pr.vy * step_idx;
            i64 d2 = Game::seg_circle_dist2(bx0, by0, bx1, by1, px, py);
            i64 reach = my_rad + pr.radius - 100;
            if (d2 <= sqr(reach)) pen -= 22000;
            continue;
        }

        i64 bx0 = pr.x + pr.vx * (step_idx - 1);
        i64 by0 = pr.y + pr.vy * (step_idx - 1);
        i64 bx1 = pr.x + pr.vx * step_idx;
        i64 by1 = pr.y + pr.vy * step_idx;
        if (pr.kind != 3 && NavGrid::segment_hits_wall(cfg, pr.x, pr.y, bx1, by1, pr.radius)) continue;

        i64 hard_r = my_rad + pr.radius + 160;
        i64 soft_r = hard_r + 750;
        i64 d2 = Game::seg_circle_dist2(bx0, by0, bx1, by1, px, py);
        // 重装角色不过度躲单发能量弹导致让出占领区，专注规避狙击重伤弹与死宣；脆皮/残血严躲所有子弹！
        i64 w = (pr.kind == 3 && pr.target_slot == 0) ? 28000 :
                (pr.kind == 1 || pr.kind == 2) ? 15000 :
                (my_lo.body == BODY_LARGE && my_hp_pct > 45 ? 1600 : 4200);
        if (my_hp_total <= 4500) w = w * 3 / 2;
        if (d2 <= sqr(hard_r)) pen += w;
        else if (d2 <= sqr(soft_r)) pen += w / 6;
    }

    // 3) 敌方公开前摇、激光束与近战危险圈
    const bool am_melee_bruiser = (my_lo.main_w == WEP_BLADE && my_lo.body == BODY_LARGE);
    for (int e = 3; e < 6; ++e) {
        const Unit& eu = g3.units[e];
        if (!eu.alive) continue;

        // 敌方持续激光或激光前摇
        if (eu.laser_t > 0 || (eu.windup_t > 0 && eu.windup_kind == 6)) {
            i64 ldir = (eu.laser_t > 0) ? eu.laser_dir : eu.windup_arg0;
            Game::LaserBeam beam(eu.x, eu.y, eu.radius, ldir);
            if (beam.contains(px, py, my_rad + 500)) {
                pen += (eu.laser_t > 0) ? 26000 : 16000;
            }
        }
        // 敌方狙击前摇瞄准线（全员横向规避狙击线，大幅降低敌方狙击命中率与重伤覆盖）
        if (eu.windup_t > 0 && (eu.windup_kind == 3 || eu.windup_kind == 4)) {
            i64 c_done = 16 - eu.windup_t + step_idx;
            if (c_done >= 7) {
                i64 sdir = eu.windup_arg0;
                i64 ex1 = eu.x + tdiv(80000 * cos_mdeg(sdir), TRIG_SCALE);
                i64 ey1 = eu.y + tdiv(80000 * sin_mdeg(sdir), TRIG_SCALE);
                if (!NavGrid::segment_hits_wall(cfg, eu.x, eu.y, px, py, 400)) {
                    i64 d2 = Game::seg_circle_dist2(eu.x, eu.y, ex1, ey1, px, py);
                    i64 beam_r = my_rad + 1000;
                    if (d2 <= sqr(beam_r)) {
                        pen += am_melee_bruiser ? 8500 : 12500;
                    }
                }
            }
        }
        // 大体型刀坦/能量坦健康时不惧近身；任何狙击/法杖后排必须严防敌方【主刀】近战威胁圈！
        const bool is_front_tank = (my_lo.body == BODY_LARGE && (my_lo.main_w == WEP_BLADE || my_lo.main_w == WEP_ENERGY));
        if (!is_front_tank && my_lo.main_w != WEP_BLADE) {
            bool enemy_true_melee = (los[e].main_w == WEP_BLADE) ||
                                    (eu.windup_t > 0 && (eu.windup_kind == 1 || eu.windup_kind == 2));
            if (enemy_true_melee) {
                i64 d = dist_xy(eu.x, eu.y, px, py);
                i64 lethal_blade_r = eu.radius + 6000 + my_rad + 600;
                i64 caution_blade_r = lethal_blade_r + ((my_lo.body == BODY_SMALL) ? 6500 : 4800);
                if (d <= lethal_blade_r) {
                    pen += 22000 + (lethal_blade_r - d) * 3;
                } else if (d < caution_blade_r) {
                    pen += (caution_blade_r - d) / 2;
                }
            }
        }
    }

    return pen;
}

} // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);

    std::string magic;
    i64 ver = 0;
    if (!(std::cin >> magic >> ver)) return 0;

    Config cfg;
    std::cin >> cfg.steps >> cfg.hex_r >> cfg.hex_h >> cfg.spawn_r
             >> cfg.zone_x >> cfg.zone_y >> cfg.zone_r
             >> cfg.hp_item_x >> cfg.sp_item_x >> cfg.item_r;

    int team_idx = 0, slot_in_team = 0;
    i64 step_ms = 0, first_ms = 0;
    std::cin >> team_idx >> slot_in_team >> step_ms >> first_ms;

    size_t n_walls = 0, n_waters = 0;
    std::cin >> n_walls >> n_waters;
    cfg.walls.resize(n_walls);
    cfg.waters.resize(n_waters);
    for (size_t i = 0; i < n_walls; ++i) {
        std::cin >> cfg.walls[i].x0 >> cfg.walls[i].y0 >> cfg.walls[i].x1 >> cfg.walls[i].y1;
    }
    for (size_t i = 0; i < n_waters; ++i) {
        std::cin >> cfg.waters[i].x0 >> cfg.waters[i].y0 >> cfg.waters[i].x1 >> cfg.waters[i].y1;
    }

    i64 round_idx = 0, prev_my_score = -1, prev_opp_score = -1;
    std::cin >> round_idx >> prev_my_score >> prev_opp_score;
    Loadout prev_los[6]{};
    for (int i = 0; i < 6; ++i) {
        std::cin >> prev_los[i].body >> prev_los[i].main_w >> prev_los[i].sub_w
                 >> prev_los[i].move_s >> prev_los[i].def_s >> prev_los[i].ult_s;
    }

    Loadout init_lo = initial_preset_for_seat(slot_in_team);
    std::cout << init_lo.body << ' ' << init_lo.main_w << ' ' << init_lo.sub_w << ' '
              << init_lo.move_s << ' ' << init_lo.def_s << ' ' << init_lo.ult_s << std::endl;

    Loadout init_los[6]{};
    for (int i = 0; i < 6; ++i) {
        std::cin >> init_los[i].body >> init_los[i].main_w >> init_los[i].sub_w
                 >> init_los[i].move_s >> init_los[i].def_s >> init_los[i].ult_s;
    }
    SwapProposal my_swap = evaluate_bp_swap(slot_in_team, round_idx, prev_my_score, prev_opp_score, init_los);
    i64 my_draft_msg = 0;
    if (my_swap.priority_tier > 0 && my_swap.target != init_los[0]) {
        my_draft_msg = iclamp(i64(my_swap.priority_tier) * 4 + (3 - slot_in_team), 1, 255);
    }
    std::cout << my_draft_msg << std::endl;

    i64 team_draft_msgs[3]{};
    std::cin >> team_draft_msgs[0] >> team_draft_msgs[1] >> team_draft_msgs[2];
    Loadout req_lo = init_los[0];
    if (my_draft_msg > 0 && my_draft_msg > team_draft_msgs[1] && my_draft_msg > team_draft_msgs[2]) {
        req_lo = my_swap.target;
    }
    std::cout << req_lo.body << ' ' << req_lo.main_w << ' ' << req_lo.sub_w << ' '
              << req_lo.move_s << ' ' << req_lo.def_s << ' ' << req_lo.ult_s << std::endl;

    Loadout los[6]{};
    for (int i = 0; i < 6; ++i) {
        std::cin >> los[i].body >> los[i].main_w >> los[i].sub_w
                 >> los[i].move_s >> los[i].def_s >> los[i].ult_s;
    }
    const Loadout my_lo = los[0];

    int vis_to_seat[3]{}, seat_to_vis[3]{};
    build_ally_seat_map(slot_in_team, vis_to_seat, seat_to_vis);

    NavGrid nav;
    nav.build(cfg);
    Game shadow_g(cfg, 1, false);
    shadow_g.cfg = cfg;
    shadow_g.nav = nav;

    std::vector<Action> submitted_acts(cfg.steps + 16, Action{});
    SelfHiddenState self_hid;
    EnemyTracker tracker;

    i64 t, left, my_sc, opp_sc, zone_prog, hp_tmr, sp_tmr;
    int zone_owner, hp_on, sp_on;
    size_t n_projs;

    while (std::cin >> t >> left >> my_sc >> opp_sc >> zone_owner >> zone_prog
                    >> hp_on >> hp_tmr >> sp_on >> sp_tmr >> n_projs) {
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
            u[i].body = los[i].body;
            u[i].main_w = los[i].main_w;
            u[i].sub_w = los[i].sub_w;
            u[i].move_s = los[i].move_s;
            u[i].def_s = los[i].def_s;
            u[i].ult_s = los[i].ult_s;
        }
        std::vector<ProjObs> projs(n_projs);
        for (size_t i = 0; i < n_projs; ++i) {
            std::cin >> projs[i].kind >> projs[i].team >> projs[i].x >> projs[i].y
                     >> projs[i].vx >> projs[i].vy >> projs[i].radius >> projs[i].target_slot;
        }

        tracker.update(t, u, los);
        Action prev_exec_act = (t >= 1 + INPUT_DELAY && (t - 1 - INPUT_DELAY) < i64(submitted_acts.size()))
                                   ? submitted_acts[size_t(t - 1 - INPUT_DELAY)]
                                   : Action{};
        self_hid.sync_with_obs(t, u[0], my_lo, prev_exec_act);

        DecodedMsg ally_msg[3]{};
        ally_msg[1] = decode_msg(u[1].msg);
        ally_msg[2] = decode_msg(u[2].msg);

        build_shadow_game(shadow_g, t, zone_owner, zone_prog, hp_on, hp_tmr, sp_on, sp_tmr, u, los, projs, self_hid, tracker);
        for (int d = 0; d < INPUT_DELAY; ++d) {
            i64 tau = t + d;
            Action step_acts[6]{};
            step_acts[0] = (tau >= INPUT_DELAY && (tau - INPUT_DELAY) < i64(submitted_acts.size()))
                               ? submitted_acts[size_t(tau - INPUT_DELAY)]
                               : Action{};
            for (int p = 1; p < 6; ++p) {
                step_acts[p] = ContinuationActionForOther(p, shadow_g.units[p], u[p], tracker);
            }
            shadow_g.step(step_acts);
        }

        const Unit& me3 = shadow_g.units[0];

        std::vector<DangerZoneTrap> active_traps;
        for (int p = 0; p < 6; ++p) {
            if (u[p].alive && u[p].visible && u[p].windup_t > INPUT_DELAY && u[p].windup_kind == 5) {
                active_traps.push_back({u[p].windup_arg0, u[p].windup_arg1, u[p].windup_t - INPUT_DELAY});
            }
        }

        if (!me3.alive) {
            int best_f = -1;
            i64 best_sc = -INF64;
            for (int e = 3; e < 6; ++e) {
                if (!u[e].alive || !u[e].visible) continue;
                i64 sc = (15000 - u[e].hp) + u[e].bounty * 600 - dist_xy(cfg.zone_x, cfg.zone_y, u[e].x, u[e].y) / 10;
                if (sc > best_sc) { best_sc = sc; best_f = e; }
            }
            i64 out_msg = encode_msg(best_f, 0, -1, 0);
            Action out_a{ACT_NONE, 0, 0, 0, out_msg, true};
            if (t < i64(submitted_acts.size())) submitted_acts[size_t(t)] = out_a;
            std::cout << out_a.kind << ' ' << out_a.arg0 << ' ' << out_a.arg1 << ' ' << out_a.arg2 << ' ' << out_a.msg << std::endl;
            continue;
        }

        // -------------------------------------------------------- 1. 全局态势、防葫芦娃集结与集火保护目标选择
        int alive_allies = 0, ready_allies = 0, spawning_or_dead_allies = 0;
        for (int a = 0; a < 3; ++a) {
            if (u[a].alive) {
                ++alive_allies;
                i64 apct = tdiv(u[a].hp * 100, imax(1LL, u[a].max_hp));
                if (u[a].y > -46000 && apct >= 28) ++ready_allies;
                else ++spawning_or_dead_allies;
            } else {
                ++spawning_or_dead_allies;
            }
        }
        int alive_enemies = 0, zone_enemies = 0, active_front_enemies = 0;
        for (int e = 3; e < 6; ++e) {
            if (u[e].alive) {
                ++alive_enemies;
                if (!u[e].visible || u[e].y < 46000) ++active_front_enemies;
                if (u[e].visible && shadow_g.in_zone(shadow_g.units[e])) ++zone_enemies;
            }
        }

        // 给敌方 3..5 计算集火价值分（重奖反切后排 Peel！！）
        int best_focus = -1;
        i64 best_focus_score = -INF64;
        i64 enemy_priority[6]{};
        for (int e = 3; e < 6; ++e) {
            enemy_priority[e] = -INF64;
            if (!u[e].alive || !u[e].visible) continue;
            const Unit& eu = shadow_g.units[e];
            i64 eff_hp = imax(500LL, u[e].hp + u[e].shield);
            i64 sc = 22000 - eff_hp * 5 / 4;
            sc += u[e].bounty * 800;
            if (u[e].grievous_t > 5) sc += 3500;
            if (u[e].stun_t > 4) sc += 5000;
            if (u[e].invuln_t > 6) sc -= 28000;
            if (u[e].bless_t > 12) sc -= 15000;
            if (shadow_g.in_zone(eu)) sc += 3500;

            // 反切保排（Peel）：任何突入我方后排（奶/狙 22000 内）或深入我方半场（y < -4000）的敌方近战刺客，全队最高优先级集火融化！
            i64 peel_bonus = 0;
            for (int a = 0; a < 3; ++a) {
                if (!u[a].alive) continue;
                if (los[a].main_w == WEP_STAFF || los[a].main_w == WEP_SNIPER) {
                    i64 da = dist_xy(shadow_g.units[a].x, shadow_g.units[a].y, eu.x, eu.y);
                    if (da <= 22000) {
                        peel_bonus = imax(peel_bonus, 6500 + (22000 - da) / 3);
                    }
                }
            }
            if (eu.y < -4000) peel_bonus += 2500;
            sc += peel_bonus;

            if (ally_msg[1].focus_vis == e) sc += 2200;
            if (ally_msg[2].focus_vis == e) sc += 2200;
            sc -= dist_xy(me3.x, me3.y, eu.x, eu.y) / 7;
            enemy_priority[e] = sc;
            if (sc > best_focus_score) {
                best_focus_score = sc;
                best_focus = e;
            }
        }

        // 检查是否有需要我们帮挡死亡宣告的脆皮队友
        int intercept_ally = -1;
        if (my_lo.body != BODY_SMALL && (me3.hp + me3.shield) >= 6500) {
            for (const Projectile& pr : shadow_g.projs) {
                if (!pr.active || pr.team == 0 || pr.kind != 3) continue;
                int tg = pr.target_slot;
                if (tg == 1 || tg == 2) {
                    if (u[tg].alive && los[tg].move_s != MOVE_STEALTH &&
                        (u[tg].hp + u[tg].shield) <= 13500 && u[tg].bless_t <= 10 &&
                        dist_xy(me3.x, me3.y, shadow_g.units[tg].x, shadow_g.units[tg].y) <= 26000) {
                        intercept_ally = tg;
                        break;
                    }
                }
            }
        }

        // -------------------------------------------------------- 2. 道具分配、血线撤退与重整集结评估
        auto calc_my_speed = [&]() -> i64 {
            i64 spd = me3.base_speed;
            i64 pct = 100;
            if (me3.spawn_haste_t > 0) pct += 50;
            if (me3.haste_t > 0) pct += 50;
            if (me3.phantom_t > 0) pct += 50;
            if (me3.deflect_t > 0) pct /= 2;
            if (me3.slow_t > 0) pct = pct * (100 - me3.slow_pct) / 100;
            return imax(200LL, spd * pct / 100);
        };
        const i64 cur_spd = calc_my_speed();

        i64 hp_pct = tdiv(me3.hp * 100, imax(1LL, me3.max_hp));
        i64 retreat_hp_pct = 26 + imin(30LL, me3.bounty * 5 / 2);
        if (my_lo.body == BODY_SMALL) retreat_hp_pct += 8;
        // 仅在终局落后且自身赏金不高时死战到底；高赏金领先时严防终局送巨额赏金翻盘！
        if (left <= 160 && my_sc < opp_sc && me3.bounty <= 5) retreat_hp_pct = 12;

        bool in_my_spawn_healing = (shadow_g.in_own_spawn(me3) && hp_pct < 85 && left > 200);
        bool want_retreat = in_my_spawn_healing || (hp_pct <= retreat_hp_pct && me3.bless_lock_t <= 15 && me3.invuln_t <= 10);

        // 防葫芦娃集结：大体型健康角色（>=48%血）绝不放弃占领区边缘阻断敌方3人高速读条；仅中小脆皮单人残状态面对多人时短暂后撤汇合！
        bool want_regroup = false;
        if (!want_retreat && left > 300 && alive_allies == 1 && active_front_enemies >= 2 && zone_owner != 0) {
            if (my_lo.body != BODY_LARGE || hp_pct < 48) want_regroup = true;
        }

        // 检查己方前排是否濒死（<= 38% 血）急需当前这一口法杖救命
        bool frontline_dying_now = false;
        if (my_lo.main_w == WEP_STAFF && me3.cd_main <= 1 && me3.cd_gcd <= 1) {
            for (int a = 1; a <= 2; ++a) {
                if (u[a].alive && dist_xy(me3.x, me3.y, u[a].x, u[a].y) <= 39000 &&
                    tdiv(u[a].hp * 100, imax(1LL, u[a].max_hp)) <= 38) {
                    frontline_dying_now = true;
                }
            }
        }

        // 掐表控抢 HP 道具 (-54000, 0)：紧凑提前 6 刻出发，既稳抢道具又大幅提升驻圈占点时间！
        bool go_hp_item = false;
        if (left > 160) {
            i64 d_me = dist_xy(me3.x, me3.y, cfg.hp_item_x, cfg.hp_item_y);
            i64 t_arr = tdiv(d_me, cur_spd);
            bool ready_soon = shadow_g.items[0].active || (shadow_g.items[0].timer <= t_arr + 6);
            bool ally_claimed = (ally_msg[1].macro == 1 && u[1].alive && dist_xy(u[1].x, u[1].y, cfg.hp_item_x, cfg.hp_item_y) + 5000 < d_me) ||
                                (ally_msg[2].macro == 1 && u[2].alive && dist_xy(u[2].x, u[2].y, cfg.hp_item_x, cfg.hp_item_y) + 5000 < d_me);
            if (ready_soon && !ally_claimed && t_arr <= 105 && (!frontline_dying_now || shadow_g.items[0].active)) {
                i64 my_val = (me3.max_hp - me3.hp) * 2 - d_me / 4 + (my_lo.body == BODY_SMALL ? 11000 : 0);
                bool best_picker = true;
                for (int a = 1; a <= 2; ++a) {
                    if (!u[a].alive) continue;
                    i64 da = dist_xy(u[a].x, u[a].y, cfg.hp_item_x, cfg.hp_item_y);
                    i64 aval = (u[a].max_hp - u[a].hp) * 2 - da / 4 + (los[a].body == BODY_SMALL ? 11000 : 0);
                    if (aval > my_val + 300) best_picker = false;
                }
                bool zone_sole_blocker = (shadow_g.in_zone(me3) && ready_allies <= 1 && zone_enemies >= 1 && hp_pct > 55);
                if (best_picker && !zone_sole_blocker) go_hp_item = true;
            }
        }

        // 掐表控抢 SP 道具 (+54000, 0)：紧凑提前 5 刻出发，满能量(>=8200)或终局(<=220刻)专注站圈决胜！
        bool go_sp_item = false;
        if (!go_hp_item && !in_my_spawn_healing && !frontline_dying_now && left > 220 && me3.sp < 8200) {
            i64 d_me = dist_xy(me3.x, me3.y, cfg.sp_item_x, cfg.sp_item_y);
            i64 t_arr = tdiv(d_me, cur_spd);
            bool ready_soon = shadow_g.items[1].active || (shadow_g.items[1].timer <= t_arr + 5);
            bool ally_claimed = (ally_msg[1].macro == 2 && u[1].alive && dist_xy(u[1].x, u[1].y, cfg.sp_item_x, cfg.sp_item_y) + 5000 < d_me) ||
                                (ally_msg[2].macro == 2 && u[2].alive && dist_xy(u[2].x, u[2].y, cfg.sp_item_x, cfg.sp_item_y) + 5000 < d_me);
            if (ready_soon && !ally_claimed && t_arr <= 105) {
                i64 sp_gain = imin(3000LL, 10000LL - me3.sp);
                i64 my_val = sp_gain * 2 - d_me / 4 + (my_lo.body == BODY_SMALL ? 12000 : 0);
                bool best_picker = true;
                for (int a = 1; a <= 2; ++a) {
                    if (!u[a].alive) continue;
                    if (u[a].sp >= 8500 && d_me <= 65000) continue;
                    i64 da = dist_xy(u[a].x, u[a].y, cfg.sp_item_x, cfg.sp_item_y);
                    i64 again = imin(3000LL, 10000LL - u[a].sp);
                    i64 aval = again * 2 - da / 4 + (los[a].body == BODY_SMALL ? 12000 : 0);
                    if (aval > my_val + 300) best_picker = false;
                }
                bool zone_sole_blocker = (shadow_g.in_zone(me3) && ready_allies <= 1 && zone_enemies >= 1);
                if (best_picker && !zone_sole_blocker) go_sp_item = true;
            }
        }

        int macro_intent = 0;
        if (go_hp_item) macro_intent = 1;
        else if (go_sp_item) macro_intent = 2;
        else if (want_retreat || want_regroup) macro_intent = 3;

        // 仅把真正【主武器是刀】（或正在贴脸读刀前摇）的敌人识别为近战追击手！绝不被副武器带刀的小远程吓跑！
        i64 closest_enemy_blade_dist = INF64;
        int closest_enemy_blade_idx = -1;
        i64 closest_any_enemy_dist = INF64;
        for (int e = 3; e < 6; ++e) {
            if (!u[e].alive || !u[e].visible) continue;
            const Unit& eu = shadow_g.units[e];
            i64 d = dist_xy(me3.x, me3.y, eu.x, eu.y);
            if (d < closest_any_enemy_dist) closest_any_enemy_dist = d;
            bool true_blade = (los[e].main_w == WEP_BLADE) ||
                              (eu.windup_t > 0 && (eu.windup_kind == 1 || eu.windup_kind == 2));
            if (true_blade && d < closest_enemy_blade_dist) {
                closest_enemy_blade_dist = d;
                closest_enemy_blade_idx = e;
            }
        }

        const bool is_front_tank = (my_lo.body == BODY_LARGE && (my_lo.main_w == WEP_BLADE || my_lo.main_w == WEP_ENERGY));
        bool preserve_spawn_haste = (me3.spawn_haste_t > 4 && closest_any_enemy_dist > 26000 && me3.y < -22000);
        bool sprinting_for_item = (go_hp_item && dist_xy(me3.x, me3.y, cfg.hp_item_x, cfg.hp_item_y) > 4500) ||
                                  (go_sp_item && dist_xy(me3.x, me3.y, cfg.sp_item_x, cfg.sp_item_y) > 4500);
        bool kiting_melee_urgent = (!is_front_tank && my_lo.main_w != WEP_BLADE && closest_enemy_blade_dist <= 10500);

        // -------------------------------------------------------- 3. T+3 特殊持续状态处理
        int sup_seat_msg = -1;
        int commit_msg = 0;
        auto finish_and_send = [&](i64 kind, i64 a0, i64 a1) {
            i64 m = encode_msg(best_focus, macro_intent, sup_seat_msg, commit_msg);
            Action act{kind, a0, a1, 0, m, true};
            if (t < i64(submitted_acts.size())) submitted_acts[size_t(t)] = act;
            std::cout << act.kind << ' ' << act.arg0 << ' ' << act.arg1 << ' ' << act.arg2 << ' ' << act.msg << std::endl;
        };

        if (me3.laser_t > 1) {
            i64 best_dir = me3.laser_dir;
            i64 best_adiff = INF64;
            for (int e = 3; e < 6; ++e) {
                if (!u[e].alive || !u[e].visible) continue;
                i64 px, py;
                tracker.predict_pos(shadow_g, u, los, e, INPUT_DELAY + 1, px, py);
                i64 d = atan2_mdeg(py - me3.y, px - me3.x);
                i64 ad = iabs(angle_diff_mdeg(me3.laser_dir, d));
                if (ad < best_adiff) { best_adiff = ad; best_dir = d; }
            }
            finish_and_send(ACT_ULT, best_dir, 0);
            continue;
        }

        bool urgent_abort_snipe = (closest_enemy_blade_dist <= 11500);
        for (const auto& tr : active_traps) {
            if (tr.explode_in <= 12 && dist_xy(me3.x, me3.y, tr.x, tr.y) <= 3200 + me3.radius + 450 && me3.unstop_t <= tr.explode_in) {
                urgent_abort_snipe = true;
            }
        }
        bool incoming_death_on_me_soon = false;
        for (const Projectile& pr : shadow_g.projs) {
            if (pr.active && pr.team == 1 && pr.kind == 3 && pr.target_slot == 0) {
                if (dist_xy(me3.x, me3.y, pr.x, pr.y) <= 17500) {
                    incoming_death_on_me_soon = true;
                    if (my_lo.move_s == MOVE_STEALTH && me3.cd_move <= 1) urgent_abort_snipe = true;
                }
            }
        }

        bool must_force_move_cancel = false;

        // 3.2 双重射击第二枪窗口（精确按受限转向角验墙，隔墙绝不盲射！）
        if (me3.double_fire_cd > 0 && me3.stun_t == 0 && !urgent_abort_snipe) {
            int best_e = -1;
            i64 best_sc = -INF64;
            i64 best_aim = me3.double_aim_dir;
            i64 rem_after = me3.double_fire_cd - 1;
            i64 k2 = imin(8LL, me3.double_charge_k + 2 - imax(0LL, rem_after));
            i64 spd2 = 3000 + 250 * k2;
            i64 rng2 = 48000 + 4000 * k2;

            for (int e = 3; e < 6; ++e) {
                if (!u[e].alive || !u[e].visible) continue;
                i64 px, py, pdist;
                i64 aim = compute_lead_dir(shadow_g, tracker, u, los, me3.x, me3.y, me3.radius, e, spd2, INPUT_DELAY, px, py, pdist);
                if (pdist > rng2 + body_rad(los[e].body)) continue;
                i64 clamped_dir = norm_mdeg(me3.double_aim_dir + iclamp(angle_diff_mdeg(me3.double_aim_dir, aim), -20000, 20000));
                bool wall_aim = NavGrid::segment_hits_wall(cfg, me3.x, me3.y, px, py, cfg.rad_sniper + 180);
                bool wall_ray = sniper_ray_blocked(cfg, me3.x, me3.y, clamped_dir, pdist);
                if (wall_aim || (rem_after <= 1 && wall_ray)) continue;
                i64 turn_need = iabs(angle_diff_mdeg(me3.double_aim_dir, aim));
                if (turn_need > (rem_after + 1) * 20000 + 6000) continue;
                i64 sc = enemy_priority[e] - turn_need / 10 - (wall_ray ? 8000 : 0);
                if (sc > best_sc) { best_sc = sc; best_e = e; best_aim = aim; }
            }
            if (best_e >= 0) {
                best_focus = best_e;
                i64 turn_diff = iabs(angle_diff_mdeg(me3.double_aim_dir, best_aim));
                i64 early = (rem_after <= 1 && turn_diff <= 20000) ? 1 : 0;
                finish_and_send(ACT_PRIMARY, best_aim, early);
                continue;
            } else if (me3.recovery_t == 0) {
                must_force_move_cancel = true;
            }
        }

        // 3.3 狙击与刀前摇处理
        if (me3.windup_t > 0 && me3.stun_t == 0) {
            if (me3.windup_kind == 3 || me3.windup_kind == 4) {
                if (!urgent_abort_snipe) {
                    const i64 act_k = (me3.windup_kind == 3) ? ACT_PRIMARY : ACT_SECONDARY;
                    const i64 c_next = 16 - (me3.windup_t - 1);
                    const i64 k_cur = iclamp(c_next - 8, 0LL, 8LL);
                    const i64 spd_k = 3000 + 250 * k_cur;
                    const i64 rng_k = 48000 + 4000 * k_cur;
                    const i64 dmg_k = 2100 + 175 * k_cur; // 下半场新补丁：21 -> 35 线性插值

                    int best_e = -1;
                    i64 best_sc = -INF64;
                    i64 best_aim = me3.windup_arg0;
                    i64 best_dist = 0;

                    for (int e = 3; e < 6; ++e) {
                        if (!u[e].alive || !u[e].visible) continue;
                        i64 px, py, pdist;
                        i64 aim = compute_lead_dir(shadow_g, tracker, u, los, me3.x, me3.y, me3.radius, e, spd_k, INPUT_DELAY, px, py, pdist);
                        if (pdist > 80000 + body_rad(los[e].body)) continue;
                        i64 clamped_dir = norm_mdeg(me3.windup_arg0 + iclamp(angle_diff_mdeg(me3.windup_arg0, aim), -20000, 20000));
                        bool wall_aim = NavGrid::segment_hits_wall(cfg, me3.x, me3.y, px, py, cfg.rad_sniper + 180);
                        bool wall_ray = sniper_ray_blocked(cfg, me3.x, me3.y, clamped_dir, pdist);
                        // 若已到最后 4 刻仍隔墙（或最后 2 刻实际受限射线撞墙），直接过滤并强制输出 ACT_MOVE 取消前摇返还 40% CD！
                        if ((wall_aim && me3.windup_t <= 4) || (wall_ray && me3.windup_t <= 2)) continue;
                        i64 turn_diff = iabs(angle_diff_mdeg(me3.windup_arg0, aim));
                        if (turn_diff > me3.windup_t * 20000 + 4000) continue;
                        i64 sc = enemy_priority[e] - turn_diff / 8 - (wall_aim ? 12000 : 0) - (wall_ray ? 5000 : 0);
                        if (enemy_deflecting_from(u[e], me3.x, me3.y)) sc -= 14000;
                        if (sc > best_sc) {
                            best_sc = sc;
                            best_e = e;
                            best_aim = aim;
                            best_dist = pdist;
                        }
                    }

                    if (best_e >= 0) {
                        best_focus = best_e;
                        i64 early = 0;
                        if (c_next >= 8 && c_next <= 15) {
                            i64 clamped_dir = norm_mdeg(me3.windup_arg0 + iclamp(angle_diff_mdeg(me3.windup_arg0, best_aim), -20000, 20000));
                            bool in_rng_now = (best_dist <= rng_k + body_rad(los[best_e].body) - 150);
                            bool clear_now = !sniper_ray_blocked(cfg, me3.x, me3.y, clamped_dir, best_dist);
                            bool aligned = (iabs(angle_diff_mdeg(me3.windup_arg0, best_aim)) <= 20000);
                            bool not_deflecting = !enemy_deflecting_from(u[best_e], me3.x, me3.y);
                            if (in_rng_now && clear_now && aligned && not_deflecting) {
                                i64 px_later, py_later;
                                tracker.predict_pos(shadow_g, u, los, best_e, INPUT_DELAY + 4, px_later, py_later);
                                bool wall_soon = NavGrid::segment_hits_wall(cfg, me3.x, me3.y, px_later, py_later, cfg.rad_sniper + 200);
                                bool lethal = (u[best_e].hp + u[best_e].shield <= dmg_k && u[best_e].invuln_t == 0 && u[best_e].bless_t == 0);
                                bool close_threat = (best_dist <= 18000);
                                bool double_fast = (me3.windup_empowered && c_next >= 12);
                                if (lethal || wall_soon || close_threat || double_fast || c_next >= 15) {
                                    early = 1;
                                }
                            }
                        }
                        finish_and_send(act_k, best_aim, early);
                        continue;
                    }
                }
                // 关键修复：ACT_NONE 不会取消狙击前摇！必须强制走 ACT_MOVE 主动取消前摇返还 40% CD！
                must_force_move_cancel = true;
            } else if (me3.windup_kind == 1 || me3.windup_kind == 2) {
                const i64 act_k = (me3.windup_kind == 1) ? ACT_PRIMARY : ACT_SECONDARY;
                i64 best_dir = me3.windup_arg0;
                i64 best_sc = -INF64;
                // 刀前摇每刻可转 60°，评估 24 方向最大化多目标吸血与眩晕断蓄力！
                for (int cand = 0; cand < 24; ++cand) {
                    i64 cand_dir = cand * 15000;
                    if (iabs(angle_diff_mdeg(me3.windup_arg0, cand_dir)) > me3.windup_t * 60000) continue;
                    i64 ox = me3.x + tdiv(me3.radius * cos_mdeg(cand_dir), TRIG_SCALE);
                    i64 oy = me3.y + tdiv(me3.radius * sin_mdeg(cand_dir), TRIG_SCALE);
                    i64 sc = 0;
                    int hits = 0;
                    for (int e = 3; e < 6; ++e) {
                        if (!u[e].alive || !u[e].visible) continue;
                        i64 px, py;
                        tracker.predict_pos(shadow_g, u, los, e, INPUT_DELAY + me3.windup_t, px, py);
                        if (Game::in_blade_arc(px - ox, py - oy, cand_dir, body_rad(los[e].body))) {
                            ++hits;
                            sc += 15000 + enemy_priority[e];
                            if (me3.windup_empowered && u[e].windup_t >= me3.windup_t + 1) sc += 8500;
                        }
                    }
                    if (hits > 0 && sc > best_sc) { best_sc = sc; best_dir = cand_dir; }
                }
                if (best_sc == -INF64) {
                    for (int e = 3; e < 6; ++e) {
                        if (!u[e].alive || !u[e].visible) continue;
                        i64 px, py;
                        tracker.predict_pos(shadow_g, u, los, e, INPUT_DELAY + me3.windup_t, px, py);
                        i64 d = dist_xy(me3.x, me3.y, px, py);
                        if (d <= me3.radius + 6000 + body_rad(los[e].body) + 2500) {
                            i64 sc = enemy_priority[e] - d;
                            if (sc > best_sc) { best_sc = sc; best_dir = atan2_mdeg(py - me3.y, px - me3.x); }
                        }
                    }
                }
                finish_and_send(act_k, best_dir, 0);
                continue;
            } else {
                finish_and_send(ACT_NONE, 0, 0);
                continue;
            }
        }

        if (me3.stun_t > 0 || me3.recovery_t > 0 || me3.dash_t > 0) {
            finish_and_send(ACT_NONE, 0, 0);
            continue;
        }

        const bool rdy_main = (me3.cd_main <= 1 && me3.cd_gcd <= 1);
        const bool rdy_sub = (me3.cd_sub <= 1 && me3.cd_gcd <= 1);
        const bool rdy_skill = (me3.cd_skill <= 1);
        const bool rdy_move = (me3.cd_move <= 1);
        const bool rdy_def = (me3.cd_def <= 1);
        const bool rdy_ult = (me3.sp >= cfg.sp_max);

        // -------------------------------------------------------- 4. 保命、位移拉扯与反制技能

        // 4.1 隐匿破除敌方死亡宣告或鬼魅一击
        if (my_lo.move_s == MOVE_STEALTH && rdy_move) {
            bool pop_stealth_now = incoming_death_on_me_soon;
            for (int e = 3; e < 6; ++e) {
                if (u[e].alive && u[e].visible && u[e].windup_t > 0) {
                    if (u[e].windup_kind == 8 && u[e].windup_arg0 == 0 &&
                        u[e].windup_t >= INPUT_DELAY + 1 && u[e].windup_t <= INPUT_DELAY + 5) {
                        pop_stealth_now = true;
                    }
                }
            }
            if (pop_stealth_now) {
                finish_and_send(ACT_MOVE_SKILL, 0, 0);
                continue;
            }
        }
        bool hold_stealth_strictly = false;
        if (me3.stealth_t > 2) {
            for (int e = 3; e < 6; ++e) {
                if (u[e].alive && u[e].visible && u[e].windup_t > 0 &&
                    (u[e].windup_kind == 7 || u[e].windup_kind == 8) && u[e].windup_arg0 == 0) {
                    hold_stealth_strictly = true;
                }
            }
            for (const Projectile& pr : shadow_g.projs) {
                if (pr.active && pr.team == 1 && pr.kind == 3 && pr.target_slot == 0) hold_stealth_strictly = true;
            }
        }

        // 4.2 神秘祝福 (ULT_BLESS)：瞬发救命锁血 + 群体回血净化（最高优救人！）
        if (!hold_stealth_strictly && rdy_ult && my_lo.ult_s == ULT_BLESS) {
            int best_ally = -1;
            i64 best_urgency = 0;
            i64 team_missing = 0;
            for (int a = 0; a < 3; ++a) {
                if (shadow_g.units[a].alive) team_missing += (shadow_g.units[a].max_hp - shadow_g.units[a].hp);
            }
            for (int a = 0; a < 3; ++a) {
                const Unit& au = shadow_g.units[a];
                if (!au.alive || au.ult_target_cd[ULT_BLESS] > 1) continue;
                if (dist_xy(me3.x, me3.y, au.x, au.y) > BLESS_TARGET_RANGE - 400) continue;
                int a_seat = vis_to_seat[a];
                if ((ally_msg[1].commit == 2 && ally_msg[1].sup_seat == a_seat) ||
                    (ally_msg[2].commit == 2 && ally_msg[2].sup_seat == a_seat)) continue;

                i64 urg = 0;
                i64 ahp_pct = tdiv(au.hp * 100, imax(1LL, au.max_hp));

                for (const Projectile& pr : shadow_g.projs) {
                    if (pr.active && pr.team == 1 && pr.kind == 3 && pr.target_slot == a) {
                        i64 dm = dist_xy(au.x, au.y, pr.x, pr.y);
                        if (dm <= 14500 && (au.hp + au.shield) <= 13500 && los[a].move_s != MOVE_STEALTH) urg += 9500;
                    }
                }
                bool enemy_near_ally = false;
                for (int e = 3; e < 6; ++e) {
                    if (u[e].alive && u[e].visible && dist_xy(au.x, au.y, shadow_g.units[e].x, shadow_g.units[e].y) <= 38000) {
                        enemy_near_ally = true;
                    }
                }
                if (enemy_near_ally && ahp_pct <= 40 && au.invuln_t <= 5 && au.bless_lock_t <= 5) {
                    urg += 6800 + (45 - ahp_pct) * 120 + au.bounty * 200;
                } else if (enemy_near_ally && au.stun_t >= 16 && ahp_pct <= 70) {
                    urg += 5500;
                } else if (enemy_near_ally && team_missing >= 7200 && ahp_pct <= 55) {
                    urg += 4300;
                }
                if (urg > best_urgency) { best_urgency = urg; best_ally = a; }
            }
            if (best_ally >= 0 && best_urgency >= 4000) {
                sup_seat_msg = vis_to_seat[best_ally];
                commit_msg = 2;
                finish_and_send(ACT_ULT, best_ally, 0);
                continue;
            }
        }

        // 4.3 远程/奶位被近战刀手突脸时：**优先用冲刺/疾行瞬间拉开距离（绝不先开偏转减速自己 50%！！）**
        if (!hold_stealth_strictly && rdy_move) {
            // 脚下有即将引爆的陷阱，直接冲刺跳出
            for (const auto& tr : active_traps) {
                if (tr.explode_in <= 9 && me3.unstop_t == 0 && me3.deflect_t == 0 &&
                    dist_xy(me3.x, me3.y, tr.x, tr.y) <= 3200 + me3.radius + 250 && my_lo.move_s == MOVE_DASH) {
                    i64 esc_dir = atan2_mdeg(me3.y - tr.y, me3.x - tr.x);
                    finish_and_send(ACT_MOVE_SKILL, esc_dir, 0);
                    continue;
                }
            }

            // 远程/奶位反突脸冲刺风筝：当敌方主刀手真正突进至 <= 11200 格内时，立刻向空旷安全方向 Dash/Haste/Stealth 拉开！
            if (!is_front_tank && my_lo.main_w != WEP_BLADE && closest_enemy_blade_idx >= 3 && closest_enemy_blade_dist <= 11200) {
                const Unit& beu = shadow_g.units[closest_enemy_blade_idx];
                if (my_lo.move_s == MOVE_DASH) {
                    i64 best_ddir = atan2_mdeg(me3.y - beu.y, me3.x - beu.x);
                    i64 best_dsc = -INF64;
                    for (int k = 0; k < 16; ++k) {
                        i64 ddir = k * 22500;
                        Unit du = me3;
                        du.dash_t = 4;
                        du.dash_dx = tdiv(1500 * cos_mdeg(ddir), TRIG_SCALE);
                        du.dash_dy = tdiv(1500 * sin_mdeg(ddir), TRIG_SCALE);
                        for (int s = 0; s < 4; ++s) shadow_g.step_dash_move(du);
                        i64 min_ed = INF64;
                        for (int e = 3; e < 6; ++e) {
                            if (u[e].alive && u[e].visible && los[e].main_w == WEP_BLADE) {
                                min_ed = imin(min_ed, dist_xy(du.x, du.y, shadow_g.units[e].x, shadow_g.units[e].y));
                            }
                        }
                        // 奖励仍留在占领区内或向开阔友军侧横跳！
                        i64 dsc = min_ed + (shadow_g.in_zone(du) ? 3500 : 0) - iabs(du.x) / 15;
                        for (const auto& tr : active_traps) {
                            if (dist_xy(du.x, du.y, tr.x, tr.y) <= 4200) dsc -= 30000;
                        }
                        if (dsc > best_dsc) { best_dsc = dsc; best_ddir = ddir; }
                    }
                    finish_and_send(ACT_MOVE_SKILL, best_ddir, 0);
                    continue;
                }
                if (my_lo.move_s == MOVE_HASTE) {
                    finish_and_send(ACT_MOVE_SKILL, 0, 0);
                    continue;
                }
                if (my_lo.move_s == MOVE_STEALTH && (closest_enemy_blade_dist <= 8500 || hp_pct <= 45)) {
                    finish_and_send(ACT_MOVE_SKILL, 0, 0);
                    continue;
                }
            }

            // 通用濒死撤退位移
            if (want_retreat && !in_my_spawn_healing && closest_any_enemy_dist <= 24000) {
                if (my_lo.move_s == MOVE_DASH) {
                    i64 esc_dir = nav.find_next_dir(cfg, me3.x, me3.y, 0, -80000, me3.radius, false);
                    finish_and_send(ACT_MOVE_SKILL, esc_dir, 0);
                    continue;
                }
                if (my_lo.move_s == MOVE_HASTE) {
                    finish_and_send(ACT_MOVE_SKILL, 0, 0);
                    continue;
                }
            }
        }

        // 4.4 偏转力场 (DEF_DEFLECT)：仅在弹反狙击子弹/读条、无法冲刺躲避的贴脸挥刀前摇、激光或必中陷阱时开启（避免无故自减速 50%！）
        if (!hold_stealth_strictly && rdy_def && my_lo.def_s == DEF_DEFLECT) {
            i64 deflect_face = me3.dir;
            i64 best_threat = 0;

            for (const Projectile& pr : shadow_g.projs) {
                if (!pr.active || pr.team == 0 || pr.kind == 3) continue;
                i64 bx = pr.x + pr.vx * 5;
                i64 by = pr.y + pr.vy * 5;
                if (Game::seg_circle_dist2(pr.x, pr.y, bx, by, me3.x, me3.y) <= sqr(me3.radius + pr.radius + 320)) {
                    i64 th = (pr.kind == 1) ? 9000 : (pr.kind == 2 ? 6500 : (hp_pct <= 45 ? 5000 : 0));
                    if (th > best_threat) {
                        best_threat = th;
                        deflect_face = atan2_mdeg(-pr.vy, -pr.vx);
                    }
                }
            }
            for (int e = 3; e < 6; ++e) {
                if (!u[e].alive || !u[e].visible) continue;
                const Unit& eu = shadow_g.units[e];
                i64 d = dist_xy(me3.x, me3.y, eu.x, eu.y);
                i64 to_e = atan2_mdeg(eu.y - me3.y, eu.x - me3.x);
                if (eu.windup_t > 0 && (eu.windup_kind == 3 || eu.windup_kind == 4) && eu.windup_t <= 9) {
                    i64 aim_to_me = atan2_mdeg(me3.y - eu.y, me3.x - eu.x);
                    if (iabs(angle_diff_mdeg(eu.windup_arg0, aim_to_me)) <= 20000 &&
                        !NavGrid::segment_hits_wall(cfg, eu.x, eu.y, me3.x, me3.y, 400)) {
                        if (8000 > best_threat) { best_threat = 8000; deflect_face = to_e; }
                    }
                }
                // 仅当敌方已经在挥刀前摇中（windup_kind == 1/2）且我已经没有 Dash 时，开偏转硬吃这一刀减伤 80%！
                if (eu.windup_t > 0 && (eu.windup_kind == 1 || eu.windup_kind == 2) &&
                    d <= eu.radius + 6000 + me3.radius + 400) {
                    if (8500 > best_threat) { best_threat = 8500; deflect_face = to_e; }
                }
                if (eu.laser_t > 0) {
                    Game::LaserBeam beam(eu.x, eu.y, eu.radius, eu.laser_dir);
                    if (beam.contains(me3.x, me3.y, me3.radius + 200) && 7500 > best_threat) {
                        best_threat = 7500;
                        deflect_face = to_e;
                    }
                }
            }
            for (const auto& tr : active_traps) {
                if (tr.explode_in >= 2 && tr.explode_in <= 7 && me3.unstop_t == 0) {
                    i64 d = dist_xy(me3.x, me3.y, tr.x, tr.y);
                    if ((3200 + me3.radius + 200) - d > cur_spd * (tr.explode_in - 1) && 7800 > best_threat) {
                        best_threat = 7800;
                    }
                }
            }
            if (best_threat >= 4800) {
                finish_and_send(ACT_DEF_SKILL, deflect_face, 0);
                continue;
            }
        }

        // 4.5 应急护盾与野蛮生长（出征赶路期间不开，防止断 +50% 加速！）
        if (!hold_stealth_strictly && !preserve_spawn_haste && rdy_def && my_lo.def_s == DEF_SHIELD) {
            int best_ally = -1;
            i64 best_sc = 0;
            for (int a = 0; a < 3; ++a) {
                const Unit& au = shadow_g.units[a];
                if (!au.alive || au.shield_t > 16) continue;
                if (dist_xy(me3.x, me3.y, au.x, au.y) > 15600) continue;
                int a_seat = vis_to_seat[a];
                if ((ally_msg[1].commit == 2 && ally_msg[1].sup_seat == a_seat) ||
                    (ally_msg[2].commit == 2 && ally_msg[2].sup_seat == a_seat)) continue;

                bool in_combat = false;
                for (int e = 3; e < 6; ++e) {
                    if (u[e].alive && u[e].visible && dist_xy(au.x, au.y, shadow_g.units[e].x, shadow_g.units[e].y) <= 32000) {
                        in_combat = true;
                    }
                }
                if (!in_combat) continue;
                i64 ahp_pct = tdiv(au.hp * 100, imax(1LL, au.max_hp));
                i64 sc = (105 - ahp_pct) * 50 + (los[a].main_w == WEP_BLADE ? 1600 : 0) + au.bounty * 120;
                if (sc > best_sc) { best_sc = sc; best_ally = a; }
            }
            if (best_ally >= 0 && best_sc >= 1600) {
                sup_seat_msg = vis_to_seat[best_ally];
                commit_msg = 2;
                finish_and_send(ACT_DEF_SKILL, best_ally, 0);
                continue;
            }
        }
        if (!hold_stealth_strictly && !preserve_spawn_haste && rdy_def && my_lo.def_s == DEF_GROWTH) {
            i64 missing = me3.max_hp - me3.hp;
            if (missing >= 3200 || (missing >= 2200 && me3.grievous_t == 0 && closest_any_enemy_dist <= 38000)) {
                finish_and_send(ACT_DEF_SKILL, 0, 0);
                continue;
            }
        }

        // -------------------------------------------------------- 5. 进攻型大招释放（高转化率死宣，绝不满能量空转！）
        if (!hold_stealth_strictly && !preserve_spawn_haste && !must_force_move_cancel && rdy_ult) {
            bool safe_for_ult_windup = (hp_pct >= 28 || me3.bless_lock_t > 25) && !kiting_melee_urgent;
            for (const auto& tr : active_traps) {
                if (dist_xy(me3.x, me3.y, tr.x, tr.y) <= 3200 + me3.radius + 400) safe_for_ult_windup = false;
            }

            if (safe_for_ult_windup && my_lo.ult_s == ULT_DEATH) {
                int best_e = -1;
                i64 best_sc = -INF64;
                for (int e = 3; e < 6; ++e) {
                    if (!u[e].alive || !u[e].visible) continue;
                    const Unit& eu = shadow_g.units[e];
                    i64 d = dist_xy(me3.x, me3.y, eu.x, eu.y);
                    if (d > 78500 || eu.ult_target_cd[ULT_DEATH] > 1) continue;
                    if (eu.invuln_t > 24 || eu.bless_lock_t > 34) continue;

                    bool already_marked = false;
                    for (int a = 1; a <= 2; ++a) {
                        if (u[a].alive && u[a].windup_t > 0 && u[a].windup_kind == 7 && u[a].windup_arg0 == e) already_marked = true;
                    }
                    for (const Projectile& pr : shadow_g.projs) {
                        if (pr.active && pr.team == 0 && pr.kind == 3 && pr.target_slot == e) already_marked = true;
                    }
                    if ((ally_msg[1].commit == 3 && ally_msg[1].focus_vis == e) ||
                        (ally_msg[2].commit == 3 && ally_msg[2].focus_vis == e)) already_marked = true;
                    if (already_marked) continue;

                    bool enemy_can_stealth = (los[e].move_s == MOVE_STEALTH && (t - tracker.last_stealth_start_t[e] >= 340));
                    bool enemy_can_self_bless = (los[e].ult_s == ULT_BLESS && u[e].sp >= 9200 && eu.ult_target_cd[ULT_BLESS] <= 15);

                    // 严格防替挡死宣检测：若弹道前方 11500 走廊内有更近的其他敌方存活单位，绝不隔人乱交死宣喂给挡枪位！
                    // 优先锁定【距离我最近】且无隐匿的 <=130 血目标，从物理几何上彻底杜绝后排队友绕前替挡！
                    bool can_be_intercepted = false;
                    for (int o = 3; o < 6; ++o) {
                        if (o == e || !u[o].alive || !u[o].visible) continue;
                        const Unit& ou = shadow_g.units[o];
                        i64 do_me = dist_xy(me3.x, me3.y, ou.x, ou.y);
                        if (do_me < d + 1500 &&
                            Game::seg_circle_dist2(me3.x, me3.y, eu.x, eu.y, ou.x, ou.y) <= sqr(11500)) {
                            can_be_intercepted = true;
                        }
                    }

                    i64 eff_hp = eu.hp + eu.shield;
                    i64 sc = enemy_priority[e] - d / 3 + imin(7000LL, self_hid.ticks_full_sp * 120);
                    if (eff_hp <= 13000) sc += 24000;      // 130 血斩杀线内直接秒杀 + 返还 50 SP！！（优先轰最近的脆皮，无法替挡！）
                    else if (eff_hp <= 15500) sc += 6500;
                    if (enemy_can_stealth) sc -= 35000;
                    if (enemy_can_self_bless) sc -= 12000;
                    if (can_be_intercepted) sc -= 24000;

                    if (sc > best_sc) { best_sc = sc; best_e = e; }
                }
                if (best_e >= 0 && best_sc >= 10000) {
                    best_focus = best_e;
                    commit_msg = 3;
                    finish_and_send(ACT_ULT, best_e, 0);
                    continue;
                }
            } else if (safe_for_ult_windup && my_lo.ult_s == ULT_PHANTOM && ready_allies >= 2) {
                int best_e = -1;
                i64 best_sc = -INF64;
                for (int e = 3; e < 6; ++e) {
                    if (!u[e].alive || !u[e].visible) continue;
                    const Unit& eu = shadow_g.units[e];
                    i64 d = dist_xy(me3.x, me3.y, eu.x, eu.y);
                    if (d > 58500 || eu.ult_target_cd[ULT_PHANTOM] > 1 || eu.unstop_t > 16) continue;
                    bool enemy_can_stealth = (los[e].move_s == MOVE_STEALTH && (t - tracker.last_stealth_start_t[e] >= 335));
                    i64 sc = enemy_priority[e] + (los[e].body != BODY_LARGE ? 4500 : 0) - (enemy_can_stealth ? 18000 : 0);
                    if (sc > best_sc) { best_sc = sc; best_e = e; }
                }
                if (best_e >= 0 && best_sc >= 5000) {
                    best_focus = best_e;
                    commit_msg = 3;
                    finish_and_send(ACT_ULT, best_e, 0);
                    continue;
                }
            } else if (safe_for_ult_windup && my_lo.ult_s == ULT_LASER) {
                int best_e = -1;
                i64 best_sc = -INF64;
                i64 best_dir = 90000;
                for (int e = 3; e < 6; ++e) {
                    if (!u[e].alive || !u[e].visible) continue;
                    const Unit& eu = shadow_g.units[e];
                    i64 d = dist_xy(me3.x, me3.y, eu.x, eu.y);
                    if (d < 16000 || d > 85000) continue;
                    i64 dir = atan2_mdeg(eu.y - me3.y, eu.x - me3.x);
                    Game::LaserBeam beam(me3.x, me3.y, me3.radius, dir);
                    int hits = 0;
                    for (int o = 3; o < 6; ++o) {
                        if (u[o].alive && u[o].visible && beam.contains(shadow_g.units[o].x, shadow_g.units[o].y, shadow_g.units[o].radius + 1500)) ++hits;
                    }
                    i64 sc = hits * 5000 + (eu.stun_t >= 18 ? 6000 : 0) + (shadow_g.in_zone(eu) ? 2500 : 0);
                    if (sc > best_sc) { best_sc = sc; best_e = e; best_dir = dir; }
                }
                if (best_e >= 0 && best_sc >= 7500) {
                    finish_and_send(ACT_ULT, best_dir, 0);
                    continue;
                }
            }
        }

        // -------------------------------------------------------- 6. 治疗、小技能、近战突进与普攻决策
        auto find_best_staff_heal = [&](bool urgent_only) -> int {
            int best_a = -1;
            i64 best_sc = 0;
            for (int a = 0; a < 3; ++a) {
                const Unit& au = shadow_g.units[a];
                if (!au.alive) continue;
                if (dist_xy(me3.x, me3.y, au.x, au.y) > 39400) continue;
                i64 missing = au.max_hp - au.hp;
                i64 base_h = staff_base_heal(au.max_hp);
                i64 eff_h = (au.grievous_t > 0) ? (base_h * 3 / 5) : base_h;
                if (missing < 850) continue;

                int a_seat = vis_to_seat[a];
                bool ally_already_healing = (ally_msg[1].commit == 1 && ally_msg[1].sup_seat == a_seat) ||
                                            (ally_msg[2].commit == 1 && ally_msg[2].sup_seat == a_seat);
                if (ally_already_healing && missing < eff_h + 1400) continue;

                i64 ahp_pct = tdiv(au.hp * 100, imax(1LL, au.max_hp));
                if (urgent_only && ahp_pct > 62) continue;

                i64 actual_gain = imin(missing, eff_h);
                i64 sc = actual_gain * 2 + (100 - ahp_pct) * 50 + (shadow_g.in_zone(au) ? 600 : 0) + au.bounty * 80;
                if (au.grievous_t > 6 && ahp_pct > 45) sc = sc * 7 / 10;
                if (sc > best_sc) { best_sc = sc; best_a = a; }
            }
            return best_a;
        };

        // 6.1 紧急治疗（队友 <= 62% 血时无视赶路优先一口奶抬血！但若刀手已贴到自己 9000 内先跑两步拉开再奶）
        if (!hold_stealth_strictly && !preserve_spawn_haste && !(my_lo.body == BODY_SMALL && closest_enemy_blade_dist <= 9200)) {
            if (my_lo.main_w == WEP_STAFF && rdy_main) {
                int h_tg = find_best_staff_heal(true);
                if (h_tg >= 0) {
                    sup_seat_msg = vis_to_seat[h_tg];
                    commit_msg = 1;
                    finish_and_send(ACT_PRIMARY, h_tg, 0);
                    continue;
                }
            }
            if (my_lo.sub_w == WEP_STAFF && rdy_sub) {
                int h_tg = find_best_staff_heal(true);
                if (h_tg >= 0) {
                    sup_seat_msg = vis_to_seat[h_tg];
                    commit_msg = 1;
                    finish_and_send(ACT_SECONDARY, h_tg, 0);
                    continue;
                }
            }
        }

        // 绝不因生长状态停止交战火力压制！
        bool preserve_growth_ooc = false;

        // 若正在享受出征加速赶往战场，或正在全力冲刺抢远端 HP/SP 道具，或残血逃回泉水，停止一切非救命的停顿施法/射击！！
        if (!preserve_spawn_haste && !sprinting_for_item && !want_retreat && !must_force_move_cancel) {
            // 6.2 主武器小技能 (ACT_SKILL，注意小技能准备不打断野蛮生长 16 血/秒！)
            if (!hold_stealth_strictly && rdy_skill) {
                if (my_lo.main_w == WEP_BLADE && me3.empower_blade_t == 0 && me3.cd_main <= 5 && !want_regroup) {
                    bool enemy_near = false;
                    i64 reach = 6000 + me3.radius + 2000 + ((my_lo.move_s == MOVE_DASH && rdy_move) ? 5800 : 0);
                    for (int e = 3; e < 6; ++e) {
                        if (u[e].alive && u[e].visible && dist_xy(me3.x, me3.y, shadow_g.units[e].x, shadow_g.units[e].y) <= reach + body_rad(los[e].body)) {
                            enemy_near = true;
                        }
                    }
                    if (enemy_near) {
                        finish_and_send(ACT_SKILL, 0, 0);
                        continue;
                    }
                } else if (my_lo.main_w == WEP_SNIPER && me3.double_ready_t == 0 && me3.cd_main <= 3 && !kiting_melee_urgent) {
                    bool has_snipe_tg = false;
                    for (int e = 3; e < 6; ++e) {
                        if (!u[e].alive || !u[e].visible) continue;
                        i64 px, py, pdist;
                        i64 aim = compute_lead_dir(shadow_g, tracker, u, los, me3.x, me3.y, me3.radius, e, 4800, INPUT_DELAY + 14, px, py, pdist);
                        if (pdist <= 78000 && !sniper_ray_blocked(cfg, me3.x, me3.y, aim, pdist)) {
                            has_snipe_tg = true;
                        }
                    }
                    if (has_snipe_tg) {
                        finish_and_send(ACT_SKILL, 0, 0);
                        continue;
                    }
                } else if (my_lo.main_w == WEP_ENERGY && me3.overload_t == 0) {
                    bool has_en_tg = false;
                    for (int e = 3; e < 6; ++e) {
                        if (!u[e].alive || !u[e].visible) continue;
                        const Unit& eu = shadow_g.units[e];
                        if (dist_xy(me3.x, me3.y, eu.x, eu.y) <= 47500 &&
                            !NavGrid::segment_hits_wall(cfg, me3.x, me3.y, eu.x, eu.y, cfg.rad_energy)) {
                            has_en_tg = true;
                        }
                    }
                    if (has_en_tg) {
                        finish_and_send(ACT_SKILL, 0, 0);
                        continue;
                    }
                } else if (my_lo.main_w == WEP_STAFF) {
                    // 魔能陷阱：越是敌方刀手突脸或敌方狙击站桩蓄力，越要立刻往他脚下扔 2 秒眩晕陷阱！
                    int best_e = -1;
                    i64 best_sc = 0;
                    i64 best_tx = 0, best_ty = 0;
                    for (int e = 3; e < 6; ++e) {
                        if (!u[e].alive || !u[e].visible) continue;
                        const Unit& eu = shadow_g.units[e];
                        if (eu.unstop_t > 14 || eu.deflect_t > 12) continue;
                        i64 tx, ty;
                        tracker.predict_pos(shadow_g, u, los, e, INPUT_DELAY + 10, tx, ty);
                        if (dist_xy(me3.x, me3.y, tx, ty) > 59500) continue;

                        bool hits_ally = false;
                        for (int a = 0; a < 3; ++a) {
                            if (!u[a].alive) continue;
                            i64 ax, ay;
                            if (a == 0) { ax = me3.x; ay = me3.y; }
                            else tracker.predict_pos(shadow_g, u, los, a, INPUT_DELAY + 10, ax, ay);
                            if (shadow_g.units[a].unstop_t <= 14 && dist_xy(ax, ay, tx, ty) <= 3200 + body_rad(los[a].body) + 850) {
                                hits_ally = true;
                            }
                        }
                        if (hits_ally) continue;

                        i64 sc = 3500 + enemy_priority[e] / 4;
                        if (los[e].main_w == WEP_BLADE && dist_xy(me3.x, me3.y, eu.x, eu.y) <= 22000) sc += 5000;
                        if (eu.stun_t >= 9 && eu.stun_t <= 22) sc += 6500;
                        if (eu.windup_t >= 9 || eu.laser_t >= 12) sc += 6000;
                        if (shadow_g.in_zone(eu)) sc += 2800;
                        if (sc > best_sc) { best_sc = sc; best_e = e; best_tx = tx; best_ty = ty; }
                    }
                    if (best_e >= 0 && best_sc >= 3800) {
                        finish_and_send(ACT_SKILL, best_tx, best_ty);
                        continue;
                    }
                }
            }

            // 6.3 刀手进攻冲刺（高优打断敌方蓄力前摇 + 冲刺骑脸双刀吸血连斩！）
            if (!hold_stealth_strictly && rdy_move && my_lo.move_s == MOVE_DASH && my_lo.main_w == WEP_BLADE && !want_regroup) {
                if (me3.cd_main <= 6 || (my_lo.sub_w == WEP_BLADE && me3.cd_sub <= 6)) {
                    int best_e = -1;
                    i64 best_sc = -INF64;
                    i64 best_dash_dir = 90000;
                    for (int e = 3; e < 6; ++e) {
                        if (!u[e].alive || !u[e].visible) continue;
                        i64 px, py;
                        tracker.predict_pos(shadow_g, u, los, e, INPUT_DELAY + 4, px, py);
                        i64 d = dist_xy(me3.x, me3.y, px, py);
                        i64 min_d = (los[e].main_w == WEP_BLADE) ? 7200 : 5200;
                        i64 max_d = me3.radius + 6000 + body_rad(los[e].body) + 5600;
                        if (d >= min_d && d <= max_d &&
                            !NavGrid::segment_hits_wall(cfg, me3.x, me3.y, px, py, me3.radius)) {
                            bool into_trap = false;
                            for (const auto& tr : active_traps) {
                                if (dist_xy(px, py, tr.x, tr.y) <= 4500) into_trap = true;
                            }
                            if (into_trap) continue;
                            i64 sc = enemy_priority[e];
                            if (me3.empower_blade_t > 5 && u[e].windup_t >= 7) sc += 8000; // 冲刺强力击1刻眩晕秒断敌方狙击/死宣！
                            if (sc > best_sc) {
                                best_sc = sc;
                                best_e = e;
                                best_dash_dir = atan2_mdeg(py - me3.y, px - me3.x);
                            }
                        }
                    }
                    if (best_e >= 0 && best_sc >= 2000) {
                        best_focus = best_e;
                        finish_and_send(ACT_MOVE_SKILL, best_dash_dir, 0);
                        continue;
                    }
                }
            }

            // 6.4 常规法杖治疗（治疗不打断野蛮生长脱战高回！）
            if (!hold_stealth_strictly && !kiting_melee_urgent) {
                if (my_lo.main_w == WEP_STAFF && rdy_main) {
                    int h_tg = find_best_staff_heal(false);
                    if (h_tg >= 0) {
                        sup_seat_msg = vis_to_seat[h_tg];
                        commit_msg = 1;
                        finish_and_send(ACT_PRIMARY, h_tg, 0);
                        continue;
                    }
                }
            }

            // 6.5 进攻武器开火（零空刀双刀多目标吸血断前摇；零撞墙精准重伤狙；高频减速过载能量弹！）
            if (!hold_stealth_strictly && !preserve_growth_ooc) {
                auto try_fire_weapon = [&](bool is_main) -> bool {
                    int w = is_main ? my_lo.main_w : my_lo.sub_w;
                    bool rdy = is_main ? rdy_main : rdy_sub;
                    if (!rdy) return false;
                    i64 act_k = is_main ? ACT_PRIMARY : ACT_SECONDARY;

                    if (w == WEP_STAFF) {
                        if (kiting_melee_urgent) return false;
                        int h_tg = find_best_staff_heal(false);
                        if (h_tg >= 0) {
                            sup_seat_msg = vis_to_seat[h_tg];
                            commit_msg = 1;
                            finish_and_send(act_k, h_tg, 0);
                            return true;
                        }
                        return false;
                    }

                    if (!is_main && my_lo.main_w == WEP_STAFF) {
                        if (closest_enemy_blade_dist <= 24000 || closest_any_enemy_dist <= 16000) return false;
                        if (me3.cd_main <= 12) {
                            for (int a = 0; a < 3; ++a) {
                                if (shadow_g.units[a].alive && (shadow_g.units[a].max_hp - shadow_g.units[a].hp) >= 1200) return false;
                            }
                        }
                    }

                    if (w == WEP_BLADE) {
                        // 兼具高果断出刀与多目标吸血/断蓄力选向！
                        bool is_emp = (is_main && me3.empower_blade_t > 1);
                        int valid_e[3]{};
                        i64 ex4[3]{}, ey4[3]{};
                        int n_valid = 0;
                        for (int e = 3; e < 6; ++e) {
                            if (!u[e].alive) continue;
                            if (!u[e].visible && (t - tracker.last_seen_t[e] > 10)) continue;
                            i64 px, py;
                            tracker.predict_pos(shadow_g, u, los, e, INPUT_DELAY + 3, px, py);
                            i64 d_pred = dist_xy(me3.x, me3.y, px, py);
                            i64 d_now = u[e].visible ? dist_xy(me3.x, me3.y, shadow_g.units[e].x, shadow_g.units[e].y) : d_pred;
                            i64 max_reach = me3.radius + 6000 + body_rad(los[e].body);
                            if (d_pred <= max_reach + 100 || (d_now <= max_reach - 250 && d_pred <= max_reach + 700)) {
                                valid_e[n_valid] = e;
                                ex4[n_valid] = px;
                                ey4[n_valid] = py;
                                ++n_valid;
                            }
                        }
                        if (n_valid > 0) {
                            i64 best_dir = atan2_mdeg(ey4[0] - me3.y, ex4[0] - me3.x);
                            i64 best_sc = -INF64;
                            int best_e = valid_e[0];
                            // 搜索单目标中心角与 24 个候选扇形角，最大化多目标叠加吸血(+20/人)与1刻眩晕打断前摇！
                            std::vector<i64> cand_dirs;
                            cand_dirs.reserve(28);
                            for (int i = 0; i < n_valid; ++i) cand_dirs.push_back(atan2_mdeg(ey4[i] - me3.y, ex4[i] - me3.x));
                            for (int c = 0; c < 24; ++c) cand_dirs.push_back(c * 15000);
                            for (i64 cdir : cand_dirs) {
                                i64 ox = me3.x + tdiv(me3.radius * cos_mdeg(cdir), TRIG_SCALE);
                                i64 oy = me3.y + tdiv(me3.radius * sin_mdeg(cdir), TRIG_SCALE);
                                i64 sc = 0;
                                int hits = 0;
                                int primary_tg = valid_e[0];
                                for (int i = 0; i < n_valid; ++i) {
                                    int e = valid_e[i];
                                    if (Game::in_blade_arc(ex4[i] - ox, ey4[i] - oy, cdir, body_rad(los[e].body))) {
                                        ++hits;
                                        primary_tg = e;
                                        sc += 16000 + (u[e].visible ? enemy_priority[e] : 2000);
                                        if (is_emp && u[e].windup_t >= 5) sc += 9000;
                                    }
                                }
                                if (hits > 0 && sc > best_sc) {
                                    best_sc = sc;
                                    best_dir = cdir;
                                    best_e = primary_tg;
                                }
                            }
                            best_focus = best_e;
                            finish_and_send(act_k, best_dir, 0);
                            return true;
                        }
                        return false;
                    }

                    if (w == WEP_SNIPER) {
                        if (kiting_melee_urgent) return false;
                        for (const auto& tr : active_traps) {
                            if (dist_xy(me3.x, me3.y, tr.x, tr.y) <= 3200 + me3.radius + 500) return false;
                        }
                        int best_e = -1;
                        i64 best_sc = -INF64;
                        i64 best_aim = me3.dir;
                        for (int e = 3; e < 6; ++e) {
                            if (!u[e].alive || !u[e].visible) continue;
                            i64 px, py, pdist;
                            i64 aim = compute_lead_dir(shadow_g, tracker, u, los, me3.x, me3.y, me3.radius, e, 4800, INPUT_DELAY + 14, px, py, pdist);
                            if (pdist > 78500) continue;
                            if (NavGrid::segment_hits_wall(cfg, me3.x, me3.y, px, py, cfg.rad_sniper + 200)) continue;
                            if (sniper_ray_blocked(cfg, me3.x, me3.y, aim, pdist)) continue;
                            if (enemy_deflecting_from(u[e], me3.x, me3.y) && u[e].deflect_t > 8) continue;
                            i64 sc = enemy_priority[e];
                            if (u[e].grievous_t == 0 && (los[e].def_s == DEF_GROWTH || u[e].hp < u[e].max_hp)) sc += 2500;
                            if (sc > best_sc) { best_sc = sc; best_e = e; best_aim = aim; }
                        }
                        if (best_e >= 0) {
                            best_focus = best_e;
                            finish_and_send(act_k, best_aim, 0);
                            return true;
                        }
                        return false;
                    }

                    if (w == WEP_ENERGY) {
                        if (closest_enemy_blade_dist <= 11500 && me3.overload_t == 0 && my_lo.body != BODY_LARGE) return false;
                        int best_e = -1;
                        i64 best_sc = -INF64;
                        i64 best_aim = me3.dir;
                        i64 max_en_dist = (me3.overload_t > 0) ? 46500 : 43500; // 拒绝超远距必空能量弹浪费冷却与后摇！
                        for (int e = 3; e < 6; ++e) {
                            if (!u[e].alive || !u[e].visible) continue;
                            if (enemy_deflecting_from(u[e], me3.x, me3.y)) continue;
                            i64 px, py, pdist;
                            i64 aim = compute_lead_dir(shadow_g, tracker, u, los, me3.x, me3.y, me3.radius, e, 2000, INPUT_DELAY, px, py, pdist);
                            if (pdist > max_en_dist + body_rad(los[e].body)) continue;
                            if (NavGrid::segment_hits_wall(cfg, me3.x, me3.y, px, py, cfg.rad_energy + 120)) continue;
                            i64 sc = enemy_priority[e] - pdist / 8;
                            if (u[e].slow_t <= 4) sc += 1800; // 保持敌方全员永久挂减速！
                            if (sc > best_sc) { best_sc = sc; best_e = e; best_aim = aim; }
                        }
                        if (best_e >= 0) {
                            best_focus = best_e;
                            finish_and_send(act_k, best_aim, 0);
                            return true;
                        }
                        return false;
                    }
                    return false;
                };

                if (try_fire_weapon(true)) continue;
                if (try_fire_weapon(false)) continue;
            }
        }

        // 抢在刷新的道具前 12500 格冲刺截胡
        if (!hold_stealth_strictly && !must_force_move_cancel && rdy_move && my_lo.move_s == MOVE_DASH && (go_hp_item || go_sp_item)) {
            int ik = go_hp_item ? 0 : 1;
            if (shadow_g.items[ik].active) {
                i64 ix = shadow_g.items[ik].x, iy = shadow_g.items[ik].y;
                i64 d_me = dist_xy(me3.x, me3.y, ix, iy);
                if (d_me >= 3500 && d_me <= 12500 && !NavGrid::segment_hits_wall(cfg, me3.x, me3.y, ix, iy, me3.radius)) {
                    finish_and_send(ACT_MOVE_SKILL, atan2_mdeg(iy - me3.y, ix - me3.x), 0);
                    continue;
                }
            }
        }

        // -------------------------------------------------------- 7. 深驻占领区选点与 32 方向横向闪避走位推演
        i64 goal_x = cfg.zone_x;
        i64 goal_y = cfg.zone_y;

        bool enemy_has_blade_main = false;
        for (int e = 3; e < 6; ++e) {
            if (u[e].alive && los[e].main_w == WEP_BLADE) enemy_has_blade_main = true;
        }

        if (intercept_ally >= 1) {
            const Unit& au = shadow_g.units[intercept_ally];
            for (const Projectile& pr : shadow_g.projs) {
                if (pr.active && pr.team == 1 && pr.kind == 3 && pr.target_slot == intercept_ally) {
                    i64 dir_to_pr = atan2_mdeg(pr.y - au.y, pr.x - au.x);
                    goal_x = au.x + tdiv(2400 * cos_mdeg(dir_to_pr), TRIG_SCALE);
                    goal_y = au.y + tdiv(2400 * sin_mdeg(dir_to_pr), TRIG_SCALE);
                    break;
                }
            }
        } else if (go_hp_item) {
            goal_x = cfg.hp_item_x;
            goal_y = cfg.hp_item_y;
        } else if (go_sp_item) {
            goal_x = cfg.sp_item_x;
            goal_y = cfg.sp_item_y;
        } else if (want_retreat) {
            if (shadow_g.items[0].active && dist_xy(me3.x, me3.y, cfg.hp_item_x, cfg.hp_item_y) <= 30000) {
                goal_x = cfg.hp_item_x;
                goal_y = cfg.hp_item_y;
            } else {
                goal_x = 0;
                goal_y = -81000;
            }
        } else if (want_regroup) {
            goal_x = -6000;
            goal_y = -34000;
        } else if (my_lo.main_w == WEP_BLADE) {
            // 前排双刀坦：双刀冷却时在占领区内中南侧吃盾吃奶；刀好时精准追猎圈内或近圈目标，绝不深追脱圈丢控点分！
            bool blades_cooling = (me3.cd_main > 9 && (my_lo.sub_w != WEP_BLADE || me3.cd_sub > 9));
            if (blades_cooling && hp_pct <= 70 && zone_enemies >= 1) {
                goal_x = cfg.zone_x;
                goal_y = cfg.zone_y - 8500;
            } else if (best_focus >= 3 && u[best_focus].alive && u[best_focus].visible) {
                const Unit& eu = shadow_g.units[best_focus];
                i64 d_zone = dist_xy(eu.x, eu.y, cfg.zone_x, cfg.zone_y);
                bool is_diving_us = (eu.y < 2000);
                // 若己方占领区人数不占优（如仅1人在圈），优先锁在圈内 (d_zone <= 20500) 抢点逼敌人进圈受死！
                i64 chase_lim = (ready_allies >= 3 && zone_owner == 0) ? 28000 : 21000;
                if (d_zone <= chase_lim || is_diving_us) {
                    i64 px, py;
                    tracker.predict_pos(shadow_g, u, los, best_focus, INPUT_DELAY + 3, px, py);
                    goal_x = px;
                    goal_y = py;
                } else {
                    goal_x = cfg.zone_x + iclamp(eu.x - cfg.zone_x, -8500, 8500);
                    goal_y = cfg.zone_y + 3500;
                }
            } else {
                goal_x = cfg.zone_x;
                goal_y = cfg.zone_y;
            }
        } else if (my_lo.main_w == WEP_ENERGY && my_lo.body == BODY_LARGE) {
            // 大体型过载能量坦：压到占领区北侧前沿 (y = +6500，仍在 19400 占领区内！)，把敌方小远程逼进 35000 高命中射程与死宣斩杀圈！
            i64 strafe_x = ((t / 12) % 2 == 0) ? -5500 : 5500;
            if (best_focus >= 3 && u[best_focus].alive && u[best_focus].visible) {
                goal_x = cfg.zone_x + iclamp(u[best_focus].x - cfg.zone_x, -9500, 9500);
                goal_y = cfg.zone_y + iclamp(u[best_focus].y - cfg.zone_y, -4000, 9500);
            } else {
                goal_x = cfg.zone_x + strafe_x;
                goal_y = cfg.zone_y + 4500;
            }
        } else if (!is_front_tank && closest_enemy_blade_idx >= 3 && closest_enemy_blade_dist <= 16500) {
            // 后排狙击/奶位在敌方【主刀】逼近时沿圈内安全侧横向风筝拉开，绝不白给双刀背刺！
            const Unit& beu = shadow_g.units[closest_enemy_blade_idx];
            i64 away_ang = atan2_mdeg(me3.y - beu.y, me3.x - beu.x);
            if (me3.x > 4000 && me3.y > -24000 && me3.y < -4000 && beu.y > me3.y) {
                goal_x = -8000;
                goal_y = -15200;
            } else {
                goal_x = iclamp(me3.x + tdiv(17500 * cos_mdeg(away_ang), TRIG_SCALE), -46000, 35000);
                goal_y = iclamp(me3.y + tdiv(17500 * sin_mdeg(away_ang), TRIG_SCALE), -70000, 14000);
            }
        } else if (my_lo.main_w == WEP_STAFF) {
            // 小型主奶：有主刀敌人时站南侧安全圈内 (-4200, -14500) 防冲刺秒杀；无主刀纯远程时深驻圈内侧翼 (-7500..+4500, -10800) 满额抢点！
            if (enemy_has_blade_main) {
                goal_x = cfg.zone_x - 3800;
                goal_y = cfg.zone_y - 14400;
            } else {
                i64 strafe_x = ((t / 14) % 2 == 0) ? -7000 : 4500;
                goal_x = cfg.zone_x + strafe_x;
                goal_y = cfg.zone_y - 10800;
            }
        } else {
            // 狙击手：有主刀敌人时站南侧圈内 (-4500..+4500, -14200) 防贴脸；无主刀纯远程（如 p11/p7/p1/p3/p6）时深驻圈内宽侧翼 (-8500..+8500, -10200) 既满额占点又避开双掩体遮挡！
            if (enemy_has_blade_main) {
                i64 strafe_x = ((t / 16) % 2 == 0) ? -4500 : 4500;
                goal_x = cfg.zone_x + strafe_x;
                goal_y = cfg.zone_y - (me3.bounty >= 9 ? 15500 : 14200);
            } else {
                i64 strafe_x = ((t / 15) % 2 == 0) ? -8500 : 8500;
                goal_x = cfg.zone_x + strafe_x;
                goal_y = cfg.zone_y - 10200;
            }

            if (best_focus >= 3 && u[best_focus].alive && u[best_focus].visible) {
                const Unit& eu = shadow_g.units[best_focus];
                if (NavGrid::segment_hits_wall(cfg, me3.x, me3.y, eu.x, eu.y, 550)) {
                    goal_x = (eu.x >= 0) ? (cfg.zone_x - 9500) : (cfg.zone_x + 9000);
                    goal_y = cfg.zone_y - (enemy_has_blade_main ? 13600 : 9800);
                }
            }
        }

        i64 nav_dir = nav.find_next_dir(cfg, me3.x, me3.y, goal_x, goal_y, me3.radius, true);
        i64 dist_to_goal = dist_xy(me3.x, me3.y, goal_x, goal_y);

        i64 best_move_kind = ACT_MOVE;
        i64 best_move_dir = nav_dir;
        i64 best_move_score = -INF64;
        const i64 my_hp_total = me3.hp + me3.shield;

        int start_cand = must_force_move_cancel ? 0 : -1;
        for (int cand = start_cand; cand < 32; ++cand) {
            i64 d_mdeg = (cand < 0) ? me3.dir : (cand * 11250);
            Unit sim_u = me3;
            i64 total_danger = 0;

            for (int s = 1; s <= 5; ++s) {
                if (cand >= 0) {
                    sim_u.dir = d_mdeg;
                    sim_u.x += tdiv(cur_spd * cos_mdeg(d_mdeg), TRIG_SCALE);
                    sim_u.y += tdiv(cur_spd * sin_mdeg(d_mdeg), TRIG_SCALE);
                    shadow_g.clamp_to_arena(sim_u, false);
                }
                total_danger += evaluate_point_danger(cfg, sim_u.x, sim_u.y, sim_u.radius, my_lo, s,
                                                      shadow_g, los, active_traps, intercept_ally, my_hp_total, hp_pct);
            }

            i64 sc = -total_danger;

            if (dist_to_goal > 600) {
                if (cand >= 0) {
                    i64 ang_err = iabs(angle_diff_mdeg(d_mdeg, nav_dir));
                    sc += (90000 - ang_err) / 22;
                    i64 moved = dist_xy(me3.x, me3.y, sim_u.x, sim_u.y);
                    if (moved < cur_spd * 2) sc -= 3500;
                } else {
                    sc -= 1800;
                }
            } else if (cand < 0) {
                sc += 300;
            }

            // 队友适度分散（>= 5500 格），防一刀双吸血/一陷阱双晕
            if (intercept_ally < 0) {
                for (int a = 1; a <= 2; ++a) {
                    if (!u[a].alive) continue;
                    i64 da = dist_xy(sim_u.x, sim_u.y, shadow_g.units[a].x, shadow_g.units[a].y);
                    if (da < 5500) sc -= (5500 - da) / 2;
                }
            }

            // 占领区均衡高权重激励：无致命危险时稳站占领区横向闪避，遇激光/陷阱/贴脸刀时允许灵活退步保命！
            if (macro_intent == 0 && intercept_ally < 0 && !kiting_melee_urgent && hp_pct > retreat_hp_pct + 3) {
                if (shadow_g.in_zone(sim_u)) {
                    sc += (zone_enemies > 0 || zone_owner != 0 || left <= 600) ? 4800 : 3400;
                }
            }

            if (sc > best_move_score) {
                best_move_score = sc;
                best_move_kind = (cand < 0) ? ACT_NONE : ACT_MOVE;
                best_move_dir = (cand < 0) ? 0 : d_mdeg;
            }
        }

        finish_and_send(best_move_kind, best_move_dir, (best_move_kind == ACT_MOVE) ? 1000 : 0);
    }

    return 0;
}
