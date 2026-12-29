// HexArena 3v3 solo entry: coordinated zone-control team.
#include "hexarena.hpp"
#include <iostream>
#include <string>
#include <vector>
#include <array>
#include <algorithm>
#include <cmath>

using namespace hexarena;
using namespace std;

static inline i64 d2(i64 x1, i64 y1, i64 x2, i64 y2) {
    i64 dx = x1 - x2, dy = y1 - y2;
    return dx * dx + dy * dy;
}
static inline i64 dist(i64 x1, i64 y1, i64 x2, i64 y2) {
    i64 s = d2(x1, y1, x2, y2);
    return s <= 0 ? 0 : isqrt(s);
}
static inline i64 dir_to(i64 x1, i64 y1, i64 x2, i64 y2) {
    return atan2_mdeg(y2 - y1, x2 - x1);
}
static inline bool visible_enemy(const UnitObs& u) {
    return u.alive && u.visible && u.team != 0;
}
static inline int slot_team_relative(int i) { return i < 3 ? 0 : 1; }

struct Bot {
    Config cfg;
    NavGrid nav;
    Loadout los[6]{};
    int slot = 0;
    int role = 0;
    int enemy_blades_final = 0;
    int enemy_snipers_final = 0;
    int focus = -1;
    bool has_focus_msg = false;
    i64 lock_until = -1;
    int lock_act = ACT_NONE;
    array<i64, 5> lock_a{ACT_NONE, 0, 0, 0, 0};
    i64 prev_x[6]{}, prev_y[6]{}, vel_x[6]{}, vel_y[6]{};
    i64 last_obs_t = -1;

    array<i64, 5> commit(array<i64, 5> a, i64 t, const UnitObs& me) {
        if (a[0] == ACT_MOVE || a[0] == ACT_NONE) return a;
        // Do not lock continuous aiming once the engine has exposed the windup.
        if ((a[0] == ACT_PRIMARY || a[0] == ACT_SECONDARY) && me.windup_t == 0 && me.double_fire_cd == 0) {
            lock_until = t + 4;
            lock_act = (int)a[0];
            lock_a = a;
        } else if (a[0] == ACT_ULT) {
            // Avoid queueing the same instant ultimate during the 3-tick input delay.
            // Once laser windup/fire is visible, keep per-tick tracking instead.
            if (me.windup_t == 0 && me.laser_t == 0) {
                lock_until = t + 4;
                lock_act = (int)a[0];
                lock_a = a;
            }
        } else if (a[0] != ACT_PRIMARY && a[0] != ACT_SECONDARY) {
            lock_until = t + 4;
            lock_act = (int)a[0];
            lock_a = a;
        }
        return a;
    }

    void build_nav() { nav.build(cfg); }

    bool los_clear(i64 x1, i64 y1, i64 x2, i64 y2, i64 rad = 350) const {
        return !NavGrid::segment_hits_wall(cfg, x1, y1, x2, y2, rad);
    }

    int choose_focus(const array<UnitObs, 6>& u) const {
        int best = -1;
        long long best_score = (1LL << 60);
        for (int i = 3; i < 6; ++i) {
            if (!visible_enemy(u[i])) continue;
            const UnitObs& e = u[i];
            i64 dd = dist(u[0].x, u[0].y, e.x, e.y);
            long long score;
            if (role == 0) {
                score = (long long)dd * 8 - (long long)e.hp * 2 - (long long)e.bounty * 800;
            } else if (role == 1) {
                score = (long long)e.hp + (long long)dd * 2 - (long long)e.bounty * 1000;
                if (los[i].main_w == WEP_SNIPER || los[i].sub_w == WEP_SNIPER) score -= 50000;
                if (los[i].move_s == MOVE_STEALTH || los[i].ult_s == ULT_PHANTOM) score -= 60000;
            } else {
                score = (long long)dd * 6 - (long long)e.hp / 2 - (long long)e.bounty * 200;
            }
            if (!los_clear(u[0].x, u[0].y, e.x, e.y)) score += 1200000LL;
            if (e.invuln_t > 0) score += 5000000LL;
            if (score < best_score) {
                best_score = score;
                best = i;
            }
        }
        return best;
    }

    i64 enemy_speed(const UnitObs& e, int idx) const {
        i64 s = body_base_speed(los[idx].body);
        if (e.slow_t > 0) s = s * 3 / 4;
        if (e.spawn_haste_t > 0 || e.haste_t > 0 || e.phantom_t > 0) s = s * 3 / 2;
        return s;
    }

    i64 lead_angle(const UnitObs& e, int idx, i64 flight_ticks, i64 extra = 0) {
        i64 total = flight_ticks + extra;
        return dir_to(u0x, u0y, e.x + vel_x[idx] * total, e.y + vel_y[idx] * total);
    }

    // Mutable anchor used only by lead_angle.
    i64 u0x = 0, u0y = 0;

    int incoming_threat(const array<UnitObs, 6>& u, const vector<ProjObs>& projs) const {
        const UnitObs& me = u[0];
        int best = -1;
        i64 best_t = 45;
        for (const auto& p : projs) {
            if (p.team == 0 || p.kind == 3) continue;
            i64 rx = me.x - p.x, ry = me.y - p.y;
            i64 vv = p.vx * p.vx + p.vy * p.vy;
            if (vv == 0) continue;
            i64 tt = (rx * p.vx + ry * p.vy) / vv;
            if (tt < 0 || tt > best_t) continue;
            i64 cx = p.x + p.vx * tt, cy = p.y + p.vy * tt;
            i64 rr = p.radius + 1000 + 500;
            if (d2(cx, cy, me.x, me.y) <= rr * rr) {
                best_t = tt;
                best = 1;
            }
        }
        // Telegraphs from nearby enemies are also dangerous.
        for (int i = 3; i < 6; ++i) {
            if (!visible_enemy(u[i])) continue;
            if (u[i].windup_t > 0 && (u[i].windup_kind == 1 || u[i].windup_kind == 2 || u[i].windup_kind == 3 || u[i].windup_kind == 4)) {
                if (dist(me.x, me.y, u[i].x, u[i].y) < 72000) return 2;
            }
        }
        return best;
    }

    int lowest_ally(const array<UnitObs, 6>& u, bool require_hurt = true) const {
        int best = -1;
        i64 br = 1000000000LL;
        for (int i = 0; i < 3; ++i) {
            if (!u[i].alive) continue;
            if (require_hurt && u[i].hp >= u[i].max_hp * 92 / 100) continue;
            i64 missing = u[i].max_hp - u[i].hp;
            i64 dd = dist(u[0].x, u[0].y, u[i].x, u[i].y);
            i64 rank = missing * 2 - dd;
            if (rank < br) { br = rank; best = i; }
        }
        return best;
    }

    void move_toward(i64 tx, i64 ty, const array<UnitObs, 6>& u, array<i64, 5>& out, bool keep_in_zone = true) {
        const UnitObs& me = u[0];
        if (!me.alive) { out = {ACT_NONE, 0, 0, 0, 0}; return; }
        if (keep_in_zone) {
            i64 dx = tx - cfg.zone_x, dy = ty - cfg.zone_y;
            i64 dd = isqrt(dx * dx + dy * dy);
            if (dd > 15500) {
                tx = cfg.zone_x + tdiv(dx * 15500, dd);
                ty = cfg.zone_y + tdiv(dy * 15500, dd);
            }
        }
        i64 dd = dist(me.x, me.y, tx, ty);
        if (dd < 700) { out = {ACT_NONE, 0, 0, 0, 0}; return; }
        i64 rad = los[0].body == BODY_LARGE ? 1500 : los[0].body == BODY_MEDIUM ? 1000 : 600;
        i64 d = nav.find_next_dir(cfg, me.x, me.y, tx, ty, rad, true);
        out = {ACT_MOVE, d, 1000, 0, 0};
    }

    array<i64, 5> decide(i64 t, i64 my_score, i64 opp_score, int zone_owner, i64 zone_prog,
                          int hp_on, i64 hp_timer, int sp_on, i64 sp_timer,
                          const array<UnitObs, 6>& u, const vector<ProjObs>& projs) {
        u0x = u[0].x; u0y = u[0].y;
        for (int i = 3; i < 6; ++i) {
            if (last_obs_t >= 0 && t == last_obs_t + 1 && u[i].alive && u[i].visible) {
                i64 ivx = u[i].x - prev_x[i], ivy = u[i].y - prev_y[i];
                if (iabs(ivx) > 2500 || iabs(ivy) > 2500) { ivx = 0; ivy = 0; }
                vel_x[i] = (vel_x[i] * 2 + ivx) / 3;
                vel_y[i] = (vel_y[i] * 2 + ivy) / 3;
                if (iabs(vel_x[i]) < 80) vel_x[i] = 0;
                if (iabs(vel_y[i]) < 80) vel_y[i] = 0;
            } else {
                vel_x[i] = 0; vel_y[i] = 0;
            }
            prev_x[i] = u[i].x; prev_y[i] = u[i].y;
        }
        last_obs_t = t;
        array<i64, 5> a{ACT_NONE, 0, 0, 0, 0};
        if (!u[0].alive) return a;
        const UnitObs& me = u[0];
        if (t < lock_until) {
            if (lock_act == ACT_PRIMARY || lock_act == ACT_SECONDARY) return lock_a;
            return a;
        }

        // Teammate focus messages use absolute view slots 3..5, identical in every process.
        int msg_focus = -1;
        int best_msg = 1000000;
        for (int i = 1; i < 3; ++i) {
            if (u[i].alive && u[i].msg >= 3 && u[i].msg <= 5 && u[i].msg < best_msg) {
                best_msg = (int)u[i].msg; msg_focus = (int)u[i].msg;
            }
        }
        int own_focus = choose_focus(u);
        // Teammate messages are advisory: local geometry/LOS remains the primary tie-breaker.
        // Use a shared target only when local selection has no visible candidate.
        focus = own_focus >= 3 ? own_focus : msg_focus;
        i64 msg = focus >= 3 ? focus : 0;

        int threat = incoming_threat(u, projs);

        // Item economy is decided before attacks; otherwise a ready weapon starves it forever.
        int allies_in_zone = 0;
        for (int i = 0; i < 3; ++i) {
            if (u[i].alive && d2(u[i].x, u[i].y, cfg.zone_x, cfg.zone_y) <= cfg.zone_r * cfg.zone_r) ++allies_in_zone;
        }
        auto item_safe = [&](i64 ix, i64 iy) {
            for (int i = 3; i < 6; ++i) {
                if (visible_enemy(u[i]) && dist(ix, iy, u[i].x, u[i].y) < 14000) return false;
            }
            return true;
        };
        auto self_safe = [&]() {
            for (int i = 3; i < 6; ++i) {
                if (visible_enemy(u[i]) && dist(me.x, me.y, u[i].x, u[i].y) < 16000) return false;
            }
            return true;
        };
        bool force_item = false;
        i64 item_tx = 0, item_ty = 0;
        if (me.windup_t == 0 && me.recovery_t <= 0 && me.stun_t <= 0) {
            if (role == 0 && sp_on && me.hp > me.max_hp * 45 / 100 && item_safe(cfg.sp_item_x, 0)) {
                force_item = true; item_tx = cfg.sp_item_x; item_ty = 0;
            } else if (role == 2 && hp_on && me.hp < me.max_hp * 72 / 100 && self_safe() &&
                       item_safe(cfg.hp_item_x, 0) && allies_in_zone > 0) {
                force_item = true; item_tx = cfg.hp_item_x; item_ty = 0;
            } else if (role == 2 && sp_on && me.sp >= 6500 && me.hp > me.max_hp * 70 / 100 &&
                       self_safe() && item_safe(cfg.sp_item_x, 0) && allies_in_zone >= 2) {
                force_item = true; item_tx = cfg.sp_item_x; item_ty = 0;
            }
        }
        if (force_item) {
            i64 item_dd = dist(me.x, me.y, item_tx, item_ty);
            if (item_dd > 22000 && me.cd_move <= 0 && threat == 0) {
                if (los[0].move_s == MOVE_DASH) a = {ACT_MOVE_SKILL, dir_to(me.x, me.y, item_tx, item_ty), 0, 0, msg};
                else a = {ACT_MOVE_SKILL, 0, 0, 0, msg};
                return commit(a, t, me);
            }
            move_toward(item_tx, item_ty, u, a, false);
            a[4] = msg;
            return commit(a, t, u[0]);
        }

        if (me.cd_move <= 0 && me.stun_t <= 0 && threat != 1) {
            i64 zone_dd = dist(me.x, me.y, cfg.zone_x, cfg.zone_y);
            if (los[0].move_s == MOVE_HASTE && zone_dd > 25000) {
                a = {ACT_MOVE_SKILL, 0, 0, 0, msg}; return commit(a, t, me);
            }
        }

        // Backline commits to the zone instead of chasing a target at sniper range forever.
        if (role != 0 && dist(me.x, me.y, cfg.zone_x, cfg.zone_y) > 28500 &&
            me.hp > me.max_hp * 35 / 100 && me.windup_t == 0 && me.recovery_t <= 0) {
            i64 tx = cfg.zone_x, ty = cfg.zone_y;
            if (role == 1) { tx += 10000; ty -= 7000; }
            else { tx -= 14500; ty -= 2500; }
            move_toward(tx, ty, u, a);
            a[4] = msg;
            return commit(a, t, u[0]);
        }

        // Defensive skills are high priority because they prevent snowballing.
        if (los[0].def_s == DEF_SHIELD && u[0].cd_def <= 0 && u[0].shield_t <= 0) {
            int tg = lowest_ally(u, true);
            if ((role == 1 || (role == 0 && los[0].main_w == WEP_ENERGY)) && (threat || u[0].hp < u[0].max_hp * 90 / 100)) tg = 0;
            if (tg < 0 && threat && u[0].hp < u[0].max_hp * 85 / 100) tg = 0;
            if (tg >= 0 && dist(u[0].x, u[0].y, u[tg].x, u[tg].y) <= 16000) {
                a = {ACT_DEF_SKILL, tg, 0, 0, msg}; return commit(a, t, u[0]);
            }
        }
        if (los[0].def_s == DEF_GROWTH && u[0].cd_def <= 0 && u[0].growth_t <= 0 &&
            u[0].hp < u[0].max_hp * 90 / 100) {
            a = {ACT_DEF_SKILL, 0, 0, 0, msg}; return commit(a, t, u[0]);
        }
        if (los[0].def_s == DEF_DEFLECT && u[0].cd_def <= 0 && u[0].deflect_t <= 0 && threat) {
            i64 td = u[0].dir;
            i64 bd = 1000000000LL;
            for (const auto& p : projs) {
                if (p.team == 0 || p.kind == 3) continue;
                i64 dd = dist(u[0].x, u[0].y, p.x, p.y);
                if (dd < bd && dd < 18000) { bd = dd; td = dir_to(u[0].x, u[0].y, p.x, p.y); }
            }
            for (int i = 3; i < 6; ++i) if (visible_enemy(u[i]) && u[i].windup_t > 0) {
                i64 dd = dist(u[0].x, u[0].y, u[i].x, u[i].y);
                if (dd < 30000) td = dir_to(u[0].x, u[0].y, u[i].x, u[i].y);
            }
            a = {ACT_DEF_SKILL, td, 0, 0, msg}; return commit(a, t, u[0]);
        }

        // Support ultimate: emergency team heal, cleanse and anti-burst lock.
        if (los[0].ult_s == ULT_BLESS && u[0].sp >= 10000 && role == 2) {
            int tg = -1;
            for (int i = 0; i < 3; ++i) {
                if (u[i].alive && u[i].stun_t > 0 && u[i].ult_target_cd[ULT_BLESS] <= 0) { tg = i; break; }
            }
            if (tg < 0) tg = lowest_ally(u, true);
            int hurt_count = 0;
            for (int i = 0; i < 3; ++i) if (u[i].alive && u[i].hp < u[i].max_hp * 70 / 100) ++hurt_count;
            if (tg >= 0 && (u[tg].hp < u[tg].max_hp * 55 / 100 || hurt_count >= 2 || u[tg].stun_t > 0) &&
                u[tg].ult_target_cd[ULT_BLESS] <= 0 && dist(u[0].x, u[0].y, u[tg].x, u[tg].y) <= 60000) {
                a = {ACT_ULT, tg, 0, 0, msg}; return commit(a, t, u[0]);
            }
        }

        // Emergency secondary-staff heal must not wait behind a ready primary attack.
        if (los[0].sub_w == WEP_STAFF && me.cd_sub <= 0 && me.cd_gcd <= 0 && me.recovery_t <= 0 &&
            me.windup_t == 0 && me.double_fire_cd == 0) {
            int tg = lowest_ally(u, true);
            if (tg >= 0 && (u[tg].hp < u[tg].max_hp * 55 / 100 || u[tg].stun_t > 0) &&
                dist(me.x, me.y, u[tg].x, u[tg].y) <= 39500) {
                a = {ACT_SECONDARY, tg, 0, 0, msg}; return commit(a, t, me);
            }
        }

        // Death mark is an execute; use it on the most damaged visible enemy.
        if (los[0].ult_s == ULT_DEATH && u[0].sp >= 10000 && focus >= 3 && u[focus].ult_target_cd[ULT_DEATH] <= 0 &&
            dist(u[0].x, u[0].y, u[focus].x, u[focus].y) <= 78000 && u[focus].invuln_t <= 0) {
            a = {ACT_ULT, focus, 0, 0, msg}; return commit(a, t, u[0]);
        }

        // Phantom strike for the frontline: jump on a nearby wounded target.
        if (los[0].ult_s == ULT_PHANTOM && u[0].sp >= 10000 && focus >= 3 && u[focus].ult_target_cd[ULT_PHANTOM] <= 0 &&
            dist(u[0].x, u[0].y, u[focus].x, u[focus].y) <= 57000 && u[focus].invuln_t <= 0 &&
            u[0].hp > u[0].max_hp * 35 / 100) {
            a = {ACT_ULT, focus, 0, 0, msg}; return commit(a, t, u[0]);
        }

        // Laser penetrates walls; lead the windup, then track the target while firing.
        if (los[0].ult_s == ULT_LASER && u[0].sp >= 10000 && focus >= 3 &&
            dist(u[0].x, u[0].y, u[focus].x, u[focus].y) < 120000 && (threat == 0 || u[0].hp > u[0].max_hp * 65 / 100)) {
            a = {ACT_ULT, lead_angle(u[focus], focus, 0, 20), 0, 0, msg}; return commit(a, t, u[0]);
        }
        if (u[0].laser_t > 0 && focus >= 3) {
            a = {ACT_ULT, dir_to(u[0].x, u[0].y, u[focus].x, u[focus].y), 0, 0, msg}; return commit(a, t, u[0]);
        }

        // Staff traps are best used to lock down two or more enemies.
        if (los[0].main_w == WEP_STAFF && u[0].cd_skill <= 0 && focus >= 3) {
            int near = 0, allies_near = 0;
            for (int i = 3; i < 6; ++i) if (visible_enemy(u[i]) &&
                d2(u[i].x, u[i].y, u[focus].x, u[focus].y) < 5000LL * 5000) ++near;
            for (int i = 0; i < 3; ++i) if (u[i].alive &&
                d2(u[i].x, u[i].y, u[focus].x, u[focus].y) < 4200LL * 4200) ++allies_near;
            if (near >= 2 && allies_near == 0 && dist(u[0].x, u[0].y, u[focus].x, u[focus].y) <= 59000) {
                a = {ACT_SKILL, u[focus].x, u[focus].y, 0, msg}; return commit(a, t, u[0]);
            }
        }

        // Main weapon cooldown/state handling.
        if (me.windup_t > 0) {
            if (me.windup_kind == 6) {
                if (focus >= 3) a = {ACT_ULT, dir_to(me.x, me.y, u[focus].x, u[focus].y), 0, 0, msg};
                return commit(a, t, u[0]);
            }
            if (me.windup_kind == 3 || me.windup_kind == 4) {
                if (focus >= 3 && visible_enemy(u[focus])) {
                    i64 dd = dist(me.x, me.y, u[focus].x, u[focus].y);
                    i64 early = (dd < 14000 || me.hp < me.max_hp * 40 / 100) ? 1 : 0;
                    i64 release_in = early ? 3 : me.windup_t;
                    i64 d = lead_angle(u[focus], focus, 0, release_in + dd / 5000);
                    a = {ACT_PRIMARY, d, early, 0, msg};
                }
                return commit(a, t, u[0]);
            }
            if (me.windup_kind == 1 || me.windup_kind == 2) {
                if (focus >= 3) a = {ACT_PRIMARY, dir_to(me.x, me.y, u[focus].x, u[focus].y), 0, 0, msg};
                return commit(a, t, u[0]);
            }
            return commit(a, t, u[0]);
        }

        if (me.double_fire_cd > 0 && focus >= 3) {
            i64 dd = dist(me.x, me.y, u[focus].x, u[focus].y);
            i64 d = lead_angle(u[focus], focus, 0, 3 + dd / 5000);
            a = {ACT_PRIMARY, d, me.double_fire_cd <= 2 ? 1 : 0, 0, msg};
            return commit(a, t, u[0]);
        }

        // Heal the most injured ally in range; otherwise self-sustain when possible.
        if (me.cd_main <= 0 && me.cd_gcd <= 0 && me.recovery_t <= 0) {
            if (los[0].main_w == WEP_STAFF) {
                int tg = lowest_ally(u, true);
                if (tg >= 0 && dist(me.x, me.y, u[tg].x, u[tg].y) <= 39500) {
                    a = {ACT_PRIMARY, tg, 0, 0, msg}; return commit(a, t, u[0]);
                }
            } else if (focus >= 3) {
                i64 dd = dist(me.x, me.y, u[focus].x, u[focus].y);
                if (los[0].main_w == WEP_BLADE && dd <= 6900 && los_clear(me.x, me.y, u[focus].x, u[focus].y, 100)) {
                    a = {ACT_PRIMARY, lead_angle(u[focus], focus, 0, 7), 0, 0, msg}; return commit(a, t, u[0]);
                }
                if (los[0].main_w == WEP_SNIPER && dd <= 68000 && los_clear(me.x, me.y, u[focus].x, u[focus].y, 350)) {
                    a = {ACT_PRIMARY, lead_angle(u[focus], focus, 0, 19 + dd / 5000), 0, 0, msg}; return commit(a, t, u[0]);
                }
                if (los[0].main_w == WEP_ENERGY && dd <= 41000 && los_clear(me.x, me.y, u[focus].x, u[focus].y, 350)) {
                    a = {ACT_PRIMARY, lead_angle(u[focus], focus, 0, 3 + dd / 2000), 0, 0, msg}; return commit(a, t, u[0]);
                }
            }
        }

        // Secondary weapon is a useful finisher or emergency heal.
        if (me.cd_sub <= 0 && me.cd_gcd <= 0 && me.recovery_t <= 0 && (focus >= 3 || los[0].sub_w == WEP_STAFF)) {
            i64 dd = focus >= 3 ? dist(me.x, me.y, u[focus].x, u[focus].y) : 0;
            if (los[0].sub_w == WEP_ENERGY && dd <= 41000 && (role != 2 || dd < 16000) && los_clear(me.x, me.y, u[focus].x, u[focus].y, 350)) {
                a = {ACT_SECONDARY, lead_angle(u[focus], focus, 0, 3 + dd / 2000), 0, 0, msg}; return commit(a, t, u[0]);
            }
            if (los[0].sub_w == WEP_SNIPER && dd <= 68000 && los_clear(me.x, me.y, u[focus].x, u[focus].y, 350)) {
                a = {ACT_SECONDARY, lead_angle(u[focus],focus,0,19 + dd / 5000), 0, 0, msg}; return commit(a, t, u[0]);
            }
            if (los[0].sub_w == WEP_BLADE && dd <= 6900 && los_clear(me.x, me.y, u[focus].x, u[focus].y, 100)) {
                a = {ACT_SECONDARY, lead_angle(u[focus], focus, 0, 7), 0, 0, msg}; return commit(a, t, u[0]);
            }
            if (los[0].sub_w == WEP_STAFF) {
                int tg = lowest_ally(u, true);
                if (tg >= 0 && dist(me.x, me.y, u[tg].x, u[tg].y) <= 39500) {
                    a = {ACT_SECONDARY, tg, 0, 0, msg}; return commit(a, t, u[0]);
                }
            }
        }

        // Offensive main-weapon skills.
        if (me.cd_skill <= 0 && me.cd_gcd <= 0 && me.recovery_t <= 0) {
            if (los[0].main_w == WEP_ENERGY && focus >= 3 && dist(me.x, me.y, u[focus].x, u[focus].y) < 50000) {
                a = {ACT_SKILL, 0, 0, 0, msg}; return commit(a, t, u[0]);
            }
            if (los[0].main_w == WEP_SNIPER && focus >= 0 && dist(me.x, me.y, u[focus].x, u[focus].y) < 70000) {
                a = {ACT_SKILL, 0, 0, 0, msg}; return commit(a, t, u[0]);
            }
            if (los[0].main_w == WEP_BLADE && focus >= 3 && dist(me.x, me.y, u[focus].x, u[focus].y) < 6200) {
                a = {ACT_SKILL, 0, 0, 0, msg}; return commit(a, t, u[0]);
            }
        }

        // Movement skill: close as frontline, reposition as backline, haste while traveling.
        if (me.cd_move <= 0 && me.stun_t <= 0) {
            if (los[0].move_s == MOVE_DASH) {
                if (me.hp < me.max_hp * 28 / 100 && focus >= 3) {
                    i64 away = dir_to(u[focus].x, u[focus].y, me.x, me.y);
                    a = {ACT_MOVE_SKILL, away, 0, 0, msg}; return commit(a, t, u[0]);
                }
                if (role == 0 && los[0].main_w == WEP_ENERGY && focus >= 3 &&
                    dist(me.x, me.y, u[focus].x, u[focus].y) < 15000) {
                    i64 away = dir_to(u[focus].x, u[focus].y, me.x, me.y);
                    a = {ACT_MOVE_SKILL, away, 0, 0, msg}; return commit(a, t, u[0]);
                }
                if (role == 0 && los[0].main_w == WEP_BLADE && focus >= 3 && dist(me.x, me.y, u[focus].x, u[focus].y) < 22000 &&
                    dist(me.x, me.y, u[focus].x, u[focus].y) > 4500) {
                    a = {ACT_MOVE_SKILL, dir_to(me.x, me.y, u[focus].x, u[focus].y), 0, 0, msg}; return commit(a, t, u[0]);
                }
            } else if (los[0].move_s == MOVE_STEALTH) {
                int close = 0;
                for (int i = 3; i < 6; ++i) if (visible_enemy(u[i]) && dist(me.x, me.y, u[i].x, u[i].y) < 22000) ++close;
                if (close == 0 && focus < 0) { a = {ACT_MOVE_SKILL, 0, 0, 0, msg}; return commit(a, t, u[0]); }
                if (me.hp < me.max_hp * 30 / 100 && close > 0) { a = {ACT_MOVE_SKILL, 0, 0, 0, msg}; return commit(a, t, u[0]); }
            } else if (los[0].move_s == MOVE_HASTE) {
                if (dist(me.x, me.y, cfg.zone_x, cfg.zone_y) > 30000 && threat == 0) {
                    a = {ACT_MOVE_SKILL, 0, 0, 0, msg}; return commit(a, t, u[0]);
                }
            }
        }

        // Choose a strategic destination.
        bool leave_zone_for_item = false;
        i64 tx = cfg.zone_x, ty = cfg.zone_y;
        if (!leave_zone_for_item) {
        if (role == 0) { tx += 0; ty += 5000; }
        else if (role == 1) { tx += 10000; ty -= 7000; }
        else { tx -= 14500; ty -= 2500; }

        if (role == 0 && focus >= 3) {
            i64 dd = dist(me.x, me.y, u[focus].x, u[focus].y);
            i64 focus_zone_dd = dist(cfg.zone_x, cfg.zone_y, u[focus].x, u[focus].y);
            if (los[0].main_w == WEP_ENERGY) {
                if (dd < 24000) {
                    i64 away = dir_to(u[focus].x, u[focus].y, me.x, me.y);
                    tx = me.x + tdiv(18000 * cos_mdeg(away), TRIG_SCALE);
                    ty = me.y + tdiv(18000 * sin_mdeg(away), TRIG_SCALE);
                } else if (dd > 48000 && focus_zone_dd < 23000) { tx = u[focus].x; ty = u[focus].y; }
                else { tx = cfg.zone_x; ty = cfg.zone_y + 3500; }
            } else {
                if (dd > 5200 && focus_zone_dd < 23000) { tx = u[focus].x; ty = u[focus].y; }
                else { tx = cfg.zone_x; ty = cfg.zone_y + 3500; }
            }
        } else if (role == 1 && focus >= 3) {
            i64 dd = dist(me.x, me.y, u[focus].x, u[focus].y);
            i64 standoff = 38000;
            if ((enemy_snipers_final >= 1 && enemy_blades_final == 0) ||
                (enemy_snipers_final == 0 && enemy_blades_final >= 1)) standoff = 26000;
            if (dd < standoff) {
                i64 away = dir_to(u[focus].x, u[focus].y, me.x, me.y);
                tx = me.x + tdiv(18000 * cos_mdeg(away), TRIG_SCALE);
                ty = me.y + tdiv(18000 * sin_mdeg(away), TRIG_SCALE);
            } else if (dd > 65000) { tx = u[focus].x; ty = u[focus].y; }
        } else if (role == 2) {
            int tg = lowest_ally(u, false);
            if (tg >= 0 && tg != 0 && dist(me.x, me.y, u[tg].x, u[tg].y) > 18000) {
                tx = u[tg].x; ty = u[tg].y;
            }
            int close_slot = -1;
            i64 close_dd = 28000;
            for (int i = 3; i < 6; ++i) {
                if (!visible_enemy(u[i])) continue;
                i64 dd = dist(me.x, me.y, u[i].x, u[i].y);
                if (dd < close_dd) { close_dd = dd; close_slot = i; }
            }
            if (close_slot >= 3 && me.hp > me.max_hp * 25 / 100) {
                i64 away = dir_to(u[close_slot].x, u[close_slot].y, me.x, me.y);
                tx = me.x + tdiv(22000 * cos_mdeg(away), TRIG_SCALE);
                ty = me.y + tdiv(22000 * sin_mdeg(away), TRIG_SCALE);
            }
        }
        }

        int role1_retreat = 35;
        if (role == 1 && cfg.walls.size() >= 13 && (enemy_blades_final >= 1 || enemy_snipers_final >= 2)) {
            for (int i = 3; i < 6; ++i) {
                if (visible_enemy(u[i]) && dist(me.x, me.y, u[i].x, u[i].y) < 30000) {
                    role1_retreat = 45;
                    break;
                }
            }
        }
        int retreat_pct = role == 0 ? 25 : (role == 1 ? role1_retreat : 40);
        // Low-health retreat overrides aggression; without a visible threat, reroute toward spawn.
        if (me.hp < me.max_hp * retreat_pct / 100 && (focus >= 3 || me.hp < me.max_hp * 20 / 100)) {
            if (focus >= 3) {
                i64 away = dir_to(u[focus].x, u[focus].y, me.x, me.y);
                tx = me.x + tdiv(30000 * cos_mdeg(away), TRIG_SCALE);
                ty = me.y + tdiv(30000 * sin_mdeg(away), TRIG_SCALE);
            } else {
                tx = 0; ty = -80000;
            }
            if (me.y < -45000) ty = -80000;
        }

        move_toward(tx, ty, u, a, !leave_zone_for_item && me.hp >= me.max_hp * retreat_pct / 100);
        a[4] = msg;
        return commit(a, t, u[0]);
    }
};

int main() {
    ios::sync_with_stdio(false);
    cin.tie(nullptr);

    string magic;
    i64 ver = 0;
    if (!(cin >> magic >> ver)) return 0;

    Bot bot;
    cin >> bot.cfg.steps >> bot.cfg.hex_r >> bot.cfg.hex_h >> bot.cfg.spawn_r
        >> bot.cfg.zone_x >> bot.cfg.zone_y >> bot.cfg.zone_r
        >> bot.cfg.hp_item_x >> bot.cfg.sp_item_x >> bot.cfg.item_r;

    int team_idx = 0, slot_in_team = 0;
    i64 step_ms = 0, first_ms = 0;
    cin >> team_idx >> slot_in_team >> step_ms >> first_ms;
    bot.slot = slot_in_team;
    bot.role = slot_in_team;

    size_t nw = 0, na = 0;
    cin >> nw >> na;
    bot.cfg.walls.resize(nw);
    bot.cfg.waters.resize(na);
    for (auto& r : bot.cfg.walls) cin >> r.x0 >> r.y0 >> r.x1 >> r.y1;
    for (auto& r : bot.cfg.waters) cin >> r.x0 >> r.y0 >> r.x1 >> r.y1;

    i64 round_idx = 0, prev_my = -1, prev_opp = -1;
    cin >> round_idx >> prev_my >> prev_opp;
    Loadout prev[6]{};
    for (int i = 0; i < 6; ++i) cin >> prev[i].body >> prev[i].main_w >> prev[i].sub_w >> prev[i].move_s >> prev[i].def_s >> prev[i].ult_s;

    Loadout init{};
    if (bot.role == 0) init = {BODY_LARGE, WEP_SNIPER, WEP_STAFF, MOVE_HASTE, DEF_GROWTH, ULT_DEATH, true};
    else if (bot.role == 1) init = {bot.cfg.walls.size() >= 13 ? BODY_MEDIUM : BODY_LARGE, WEP_SNIPER, WEP_STAFF, MOVE_HASTE, DEF_GROWTH, ULT_LASER, true};
    else init = {BODY_LARGE, WEP_SNIPER, WEP_STAFF, MOVE_HASTE, DEF_GROWTH, ULT_BLESS, true};
    cout << init.body << ' ' << init.main_w << ' ' << init.sub_w << ' ' << init.move_s << ' ' << init.def_s << ' ' << init.ult_s << endl;

    Loadout base[6]{};
    for (int i = 0; i < 6; ++i) cin >> base[i].body >> base[i].main_w >> base[i].sub_w >> base[i].move_s >> base[i].def_s >> base[i].ult_s;
    cout << 0 << endl;
    i64 team_msgs[3]{};
    cin >> team_msgs[0] >> team_msgs[1] >> team_msgs[2];
    int enemy_blades = 0, enemy_snipers = 0, enemy_energy = 0, enemy_phantoms = 0;
    for (int i = 3; i < 6; ++i) {
        if (base[i].main_w == WEP_BLADE || base[i].sub_w == WEP_BLADE) ++enemy_blades;
        if (base[i].main_w == WEP_SNIPER || base[i].sub_w == WEP_SNIPER) ++enemy_snipers;
        if (base[i].main_w == WEP_ENERGY || base[i].sub_w == WEP_ENERGY) ++enemy_energy;
        if (base[i].ult_s == ULT_PHANTOM) ++enemy_phantoms;
    }
    Loadout desired = base[0];
    if (bot.role == 0 && enemy_blades >= 2) {
        desired = {BODY_LARGE, WEP_BLADE, WEP_BLADE, MOVE_DASH, DEF_GROWTH, ULT_DEATH, true};
    } else if (bot.role == 0 && enemy_phantoms >= 1) {
        desired = {BODY_LARGE, WEP_BLADE, WEP_ENERGY, MOVE_DASH, DEF_GROWTH, ULT_DEATH, true};
    } else if (bot.role == 1 && enemy_blades >= 2 && (round_idx == 0 || prev_my < prev_opp)) {
        desired = {BODY_LARGE, WEP_BLADE, WEP_BLADE, MOVE_DASH, DEF_SHIELD, ULT_DEATH, true};
    }
    (void)enemy_snipers; (void)enemy_energy;
    cout << desired.body << ' ' << desired.main_w << ' ' << desired.sub_w << ' ' << desired.move_s << ' ' << desired.def_s << ' ' << desired.ult_s << endl;

    for (int i = 0; i < 6; ++i) cin >> bot.los[i].body >> bot.los[i].main_w >> bot.los[i].sub_w >> bot.los[i].move_s >> bot.los[i].def_s >> bot.los[i].ult_s;
    for (int i = 3; i < 6; ++i) {
        if (bot.los[i].main_w == WEP_BLADE || bot.los[i].sub_w == WEP_BLADE) ++bot.enemy_blades_final;
        if (bot.los[i].main_w == WEP_SNIPER || bot.los[i].sub_w == WEP_SNIPER) ++bot.enemy_snipers_final;
    }
    bot.build_nav();

    i64 t, left, my_score, opp_score, zone_prog, hp_timer, sp_timer;
    int zone_owner, hp_on, sp_on;
    size_t n_projs;
    while (cin >> t >> left >> my_score >> opp_score >> zone_owner >> zone_prog >> hp_on >> hp_timer >> sp_on >> sp_timer >> n_projs) {
        array<UnitObs, 6> u{};
        for (int i = 0; i < 6; ++i) {
            cin >> u[i].vis_slot >> u[i].team >> u[i].visible >> u[i].alive >> u[i].x >> u[i].y >> u[i].dir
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
        vector<ProjObs> projs(n_projs);
        for (auto& p : projs) cin >> p.kind >> p.team >> p.x >> p.y >> p.vx >> p.vy >> p.radius >> p.target_slot;

        auto a = bot.decide(t, my_score, opp_score, zone_owner, zone_prog, hp_on, hp_timer, sp_on, sp_timer, u, projs);
        cout << a[0] << ' ' << a[1] << ' ' << a[2] << ' ' << a[3] << ' ' << a[4] << endl;
    }
    return 0;
}
