#pragma once

#include "hexarena.hpp"

namespace sparring {
using namespace hexarena;

inline i64 radius(int body) {
    return body == BODY_LARGE ? 1500 : body == BODY_MEDIUM ? 1000 : 600;
}

inline i64 speed(int body) {
    return body_base_speed(body);
}

inline i64 distance(i64 x, i64 y, i64 tx, i64 ty) {
    const i64 dx = tx - x, dy = ty - y;
    return isqrt(dx * dx + dy * dy);
}

inline bool on_zone(const Config& cfg, i64 x, i64 y, i64 rad) {
    return distance(x, y, cfg.zone_x, cfg.zone_y) <= cfg.zone_r + rad - 100;
}

// Read actual water rectangles from the referee; never assume a river near SP.
inline bool water_on_path(const Config& cfg, i64 x, i64 y, i64 gx, i64 gy, i64 rad) {
    for (const Rect& w : cfg.waters)
        if (NavGrid::segment_hits_rect(x, y, gx, gy, w.x0-rad, w.y0-rad, w.x1+rad, w.y1+rad))
            return true;
    return false;
}

// Pick another dry point only when a desired in-zone anchor is obstructed.
inline void repair_zone_anchor(const Config& cfg, i64 rad, i64& x, i64& y) {
    const i64 reach=cfg.zone_r+rad-100;
    if (distance(x,y,cfg.zone_x,cfg.zone_y)>reach) return;
    const auto ok=[&](i64 a,i64 b) { return NavGrid::inside_hex(cfg,a,b,rad+100) &&
        !NavGrid::segment_hits_obstacle(cfg,a,b,a,b,rad+100,true); };
    if (ok(x,y)) return;
    i64 bx=x,by=y,best=1000000000000LL;
    const auto try_point=[&](i64 a,i64 b){
        const i64 d=(x-a)*(x-a)+(y-b)*(y-b);
        if (d<best && distance(a,b,cfg.zone_x,cfg.zone_y)<=reach && ok(a,b)){
            best=d;bx=a;by=b;
        }
    };
    try_point(cfg.zone_x,cfg.zone_y);
    // Fixed 10-grid increments are clamped to a bounded neighbourhood.
    for (int i=-4;i<=4;i++) for (int j=-4;j<=4;j++)
        try_point(x+i*1000,y+j*1000);
    x=bx;y=by;
}

inline bool visible_enemy(const UnitObs& u) {
    return u.alive && u.visible;
}

constexpr i64 SNIPER_TURN = 10000;
constexpr i64 BLADE_TURN = 30000;

inline bool blade_windup(int kind) {
    return kind == 1 || kind == 2;
}

inline bool sniper_windup(int kind) {
    return kind == 3 || kind == 4 || kind == WINDUP_DOUBLE_SNIPER;
}

inline i64 stationary_windup(const UnitObs& unit) {
    if (blade_windup(unit.windup_kind)) return 0;
    if (unit.windup_kind == WINDUP_DOUBLE_SNIPER) return imin(unit.windup_t, unit.recovery_t);
    return unit.windup_t;
}

inline i64 sniper_damage(i64 tier) {
    return 2100 + 175 * tier;
}

inline i64 visible_haste(const UnitObs& self) {
    return 50 * ((self.spawn_haste_t > 0) + (self.haste_t > 0) + (self.phantom_t > 0))
           + (self.empower_blade_t > 0 ? 25 : 0);
}

inline bool allied_laser_at(const UnitObs* units, i64 x, i64 y, i64 rad, i64 ticks_ahead = 0) {
    for (int i = 1; i < 3; ++i) {
        const UnitObs& ally = units[i];
        if (ally.alive && ally.laser_t > ticks_ahead + 1 &&
            Game::LaserBeam(ally.x, ally.y, radius(ally.body), ally.dir).contains(x, y, rad)) return true;
    }
    return false;
}

inline i64 walking_speed(int body, i64 haste, i64 slow, bool deflect, bool blade = false,
                         i64 permille = 1000) {
    const i64 divisor = (deflect ? 2 : 1) * (blade ? 2 : 1);
    return body_base_speed(body) * iclamp(100 + haste - slow, 20, 240) * permille / (100000 * divisor);
}

inline i64 trap_support_value(const UnitObs& ally, i64 delay) {
    const i64 heal = imin(ally.max_hp - ally.hp, 10 * UNIT + ally.max_hp / 20);
    return heal + (ally.grievous_t > delay ? 1600 : 0);
}

struct TrapHaste {
    std::array<std::pair<i64, i64>, 3> pending{};
    int count = 0;
    i64 remaining = 0;

    void observe(const UnitObs* units, i64 self_radius) {
        remaining = units[0].alive ? imax(0, remaining - 1) : 0;
        if (units[0].alive) {
            for (int i = 0; i < count; ++i) {
                if (distance(units[0].x, units[0].y, pending[i].first, pending[i].second) <=
                    3200 + self_radius - 100) remaining = 40;
            }
        }
        count = 0;
        for (int a = 0; a < 3; ++a) {
            if (units[a].alive && units[a].windup_kind == 5 && units[a].windup_t == 1) {
                pending[count++] = {units[a].windup_arg0, units[a].windup_arg1};
            }
        }
    }
};

struct SlowEstimate {
    i64 blade_t = 0;
    i64 energy_t = 0;
    i64 energy_pct = 30;
    i64 incoming_pct = 0;
    i64 last_hp = 0;
    i64 last_shield = 0;

    void observe(const UnitObs& self, const std::vector<ProjObs>& projectiles, i64 self_radius) {
        blade_t = imax(0, blade_t - 1);
        energy_t = imax(0, energy_t - 1);
        if (self.slow_t == 0) {
            blade_t = energy_t = 0;
        } else {
            const i64 previous = imax(blade_t, energy_t);
            const bool took_damage = self.hp < last_hp || self.shield < last_shield;
            if (self.slow_t > 24) blade_t = self.slow_t;
            if (incoming_pct > 0 && self.slow_t >= 24 &&
                (took_damage || self.slow_t == 24 && self.slow_t != previous) &&
                (energy_t == 0 || incoming_pct >= energy_pct)) {
                energy_t = 24;
                energy_pct = incoming_pct;
            } else if (self.slow_t <= 24 && self.slow_t != previous) {
                // No public source on the timer. Budget the stronger energy slow when a hit is unknown.
                energy_t = self.slow_t;
                energy_pct = 30;
            }
        }

        last_hp = self.hp;
        last_shield = self.shield;
        incoming_pct = 0;
        for (const ProjObs& p : projectiles) {
            if (p.team == 0 || (p.kind != 0 && p.kind != PROJ_OVERLOADED_ENERGY)) continue;
            const i64 reach = self_radius + p.radius + 350;
            if (Game::seg_circle_hit(p.x, p.y, p.x + p.vx, p.y + p.vy, self.x, self.y, reach)) {
                incoming_pct = imax(incoming_pct, p.kind == PROJ_OVERLOADED_ENERGY ? 30 : 20);
            }
        }
    }
};

inline i64 hit_chance(const UnitObs& target, int weapon, i64 flight, i64 windup, i64 projectile_radius) {
    const i64 horizon = 3 + flight + windup;
    const i64 stationary = imax(target.stun_t, imax(target.laser_t, stationary_windup(target)));
    const i64 free_ticks = imax(0LL, horizon - stationary);
    const i64 hit_radius = radius(target.body) + projectile_radius;
    const i64 uncertainty = speed(target.body) * free_ticks / (weapon == WEP_BLADE ? 5 : 4);
    return 1000 * hit_radius / (hit_radius + uncertainty);
}

inline i64 attack_value(const Config& cfg, const UnitObs& target, int weapon, i64 range,
                        i64 chance, i64 focus_votes, bool contest, bool backstab, i64 shot_damage = 0) {
    i64 damage = shot_damage > 0 ? shot_damage :
        (weapon == WEP_SNIPER ? sniper_damage(8) : weapon == WEP_BLADE ? 35 * UNIT : ENERGY_BOLT_DAMAGE);
    if (backstab) damage = damage * 3 / 2;
    const i64 hp = target.hp + (weapon == WEP_ENERGY ? imin(target.hp, target.shield) : target.shield);
    const i64 finish = hp <= damage && target.bless_t <= 8 ? 25 + 3 * target.bounty : 0;
    const i64 local_threat = target.main_w == WEP_BLADE && range < 18000 ? 18 : 0;
    const i64 threat = local_threat + (target.laser_t > 3 || target.windup_kind == 6 ? 14 : 0)
                       + (target.main_w == WEP_STAFF ? 9 : 0);
    const i64 pressure = on_zone(cfg, target.x, target.y, radius(target.body))
        ? (contest && range < 26000 ? 86 : 23) : 0;
    const i64 utility = 58 + finish + threat + pressure + focus_votes * 5 + (backstab ? 12 : 0)
        + (weapon == WEP_SNIPER && target.growth_t > 10 && target.grievous_t < 15 ? 14 : 0);
    if ((target.bless_t > 12 && target.hp <= 2000) || target.invuln_t > 6) chance /= 5;
    return chance * utility - range / 3;
}

inline bool laser_active(const UnitObs& enemy) {
    return visible_enemy(enemy) && (enemy.laser_t > 3 || (enemy.windup_kind == 6 && enemy.windup_t > 0));
}

inline i64 laser_direction(const UnitObs& enemy) {
    return enemy.laser_t > 0 ? enemy.dir : enemy.windup_arg0;
}

inline bool shot_blocked_by_laser(const UnitObs units[6], i64 x, i64 y, i64 own_radius,
                                 i64 direction, i64 speed, i64 bullet_radius,
                                 i64 target_distance, i64 target_radius, i64 launch_delay) {
    // The judge checks the muzzle and each later projectile position before advancing it.
    const i64 target_travel = imax(1LL, target_distance - own_radius - target_radius - bullet_radius);
    const i64 flight_ticks = (target_travel + speed - 1) / speed;
    const i64 cx = cos_mdeg(direction), sy = sin_mdeg(direction);
    const i64 bx = x + tdiv((own_radius + 100) * cx, TRIG_SCALE);
    const i64 by = y + tdiv((own_radius + 100) * sy, TRIG_SCALE);
    const i64 vx = tdiv(speed * cx, TRIG_SCALE), vy = tdiv(speed * sy, TRIG_SCALE);
    for (int e = 3; e < 6; ++e) {
        const UnitObs& enemy = units[e];
        const i64 active_ticks = enemy.laser_t - launch_delay - 1; // Timer decrements before the beam acts.
        if (!visible_enemy(enemy) || active_ticks <= 0) continue;
        const Game::LaserBeam beam(enemy.x, enemy.y, radius(enemy.body), enemy.dir);
        const i64 ticks = imin(flight_ticks, active_ticks);
        for (i64 k = 0; k < ticks; ++k) {
            if (beam.contains(bx + k * vx, by + k * vy, bullet_radius)) return true;
        }
    }
    return false;
}

inline bool preserve_stealth(i64 remaining, const UnitObs units[6], i64 x, i64 y) {
    if (remaining <= 0) return false;
    // Keep newly cast stealth through the response delay and the first escape steps.
    if (remaining > 64) return true;
    const UnitObs& self = units[0];
    for (int e = 3; e < 6; ++e) {
        const UnitObs& enemy = units[e];
        if (!visible_enemy(enemy)) continue;
        if ((enemy.windup_kind == 7 || enemy.windup_kind == 8) &&
            enemy.windup_t > 0 && enemy.windup_arg0 == 0) return true;
        if (self.hp * 100 < self.max_hp * 70 && enemy.main_w == WEP_BLADE &&
            distance(x, y, enemy.x, enemy.y) < 17000) return true;
    }
    return false;
}

// The engine's beam traverses walls. Escape must gain lateral clearance.
inline i64 laser_clearance(const UnitObs& enemy, i64 x, i64 y, i64 own_radius, i64 margin) {
    const i64 dir = laser_direction(enemy);
    const i64 cx = cos_mdeg(dir), sy = sin_mdeg(dir);
    const i64 dx = x - enemy.x, dy = y - enemy.y;
    const i64 along = tdiv(dx * cx + dy * sy, TRIG_SCALE) - radius(enemy.body);
    if (along < -own_radius || along > 140000 + own_radius + margin) return 20000;
    const i64 nose = along < 4000 ? iclamp(4000 - along, 0LL, 4000LL) : 0;
    const i64 half_width = isqrt(4000LL * 4000 - nose * nose);
    return iabs(tdiv(-dx * sy + dy * cx, TRIG_SCALE)) - half_width - own_radius - margin;
}

inline bool legal_path(const Config& cfg, i64 sx, i64 sy, i64 x, i64 y, i64 rad, bool dash) {
    if (!NavGrid::inside_hex(cfg, x, y, rad)) return false;
    if (NavGrid::segment_hits_obstacle(cfg, sx, sy, x, y, imax(0LL, rad - 20), !dash)) return false;
    for (const Rect& water : cfg.waters) {
        if (x > water.x0 - rad && x < water.x1 + rad && y > water.y0 - rad && y < water.y1 + rad) return false;
    }
    return true;
}

inline i64 blade_advance(const Config& cfg, i64 x, i64 y, i64 facing, i64 aim, int body,
                         const UnitObs& target, i64 permille) {
    const i64 next = norm_mdeg(facing + iclamp(angle_diff_mdeg(facing, aim), -BLADE_TURN, BLADE_TURN));
    const i64 toward = atan2_mdeg(target.y - y, target.x - x);
    if (iabs(angle_diff_mdeg(next, toward)) > 45000 ||
        distance(x, y, target.x, target.y) <= radius(body) + radius(target.body) + 900) return 0;
    const i64 stride = body_base_speed(body);
    return legal_path(cfg, x, y, x + stride * cos_mdeg(next) / TRIG_SCALE,
                      y + stride * sin_mdeg(next) / TRIG_SCALE, radius(body), false) ? permille : 0;
}

inline bool allied_laser_upgrades(const UnitObs* units, i64 x, i64 y, i64 rad, i64 direction,
                                  i64 travel, i64 bullet_radius) {
    const i64 dx = cos_mdeg(direction), dy = sin_mdeg(direction);
    const i64 bx = x + (rad + 100) * dx / TRIG_SCALE, by = y + (rad + 100) * dy / TRIG_SCALE;
    for (int a = 1; a < 3; ++a) {
        const UnitObs& ally = units[a];
        const i64 ticks = ally.laser_t - INPUT_DELAY - 1;
        if (!ally.alive || ticks <= 0) continue;
        const i64 length = imin(travel, ticks * 2000);
        const Game::LaserBeam beam(ally.x, ally.y, radius(ally.body), ally.dir);
        if (beam.crosses(bx, by, bx + length * dx / TRIG_SCALE,
                         by + length * dy / TRIG_SCALE, bullet_radius)) return true;
    }
    return false;
}

inline Action laser_escape(const Config& cfg, const UnitObs* units, i64 x, i64 y, i64 rad,
                           i64 walk_speed, bool dash_ready) {
    std::array<const UnitObs*, 3> beams{};
    int n = 0;
    bool threatened = false;
    for (int e = 3; e < 6; ++e) {
        if (!laser_active(units[e])) continue;
        beams[n++] = &units[e];
        threatened |= laser_clearance(units[e], x, y, rad, 1600) <= 0;
    }
    if (!threatened) return {};

    auto cost = [&](i64 dir, bool dash) {
        const i64 dx = cos_mdeg(dir), dy = sin_mdeg(dir);
        i64 score = dash ? 5500 : 0;
        i64 ex = x, ey = y;
        for (int tick = 1; tick <= 14; ++tick) {
            const i64 step = dash && tick <= P2_DASH_TICKS ? P2_DASH_SPEED : walk_speed;
            const i64 nx = ex + tdiv(step * dx, TRIG_SCALE), ny = ey + tdiv(step * dy, TRIG_SCALE);
            const bool dashing = dash && tick <= P2_DASH_TICKS;
            if (dashing || legal_path(cfg, ex, ey, nx, ny, rad, false)) {
                ex = nx;
                ey = ny;
            }
            for (int i = 0; i < n; ++i) {
                const UnitObs& beam = *beams[i];
                const i64 clearance = laser_clearance(beam, ex, ey, rad, 900 + 70 * tick);
                // Input takes three ticks to release. Score impending exposure more than time before release.
                const i64 weight = beam.laser_t > 0 || tick + 3 >= beam.windup_t ? 4 : 1;
                score += weight * imax(0LL, 600 - clearance);
            }
        }
        return score;
    };
    // Compare against remaining stationary, and permit escape only if it improves clearance.
    i64 best = 0;
    for (int i = 0; i < n; ++i) {
        for (int tick = 1; tick <= 14; ++tick) {
            const UnitObs& beam = *beams[i];
            const i64 weight = beam.laser_t > 0 || tick + 3 >= beam.windup_t ? 4 : 1;
            best += weight * imax(0LL, 600 - laser_clearance(beam, x, y, rad, 900 + 70 * tick));
        }
    }
    Action action{};
    for (int i = 0; i < n; ++i) {
        const i64 beam_dir = laser_direction(*beams[i]);
        for (const i64 turn : {-120000LL, -90000LL, -60000LL, 60000LL, 90000LL, 120000LL}) {
            const i64 dir = norm_mdeg(beam_dir + turn);
            for (int dash = 0; dash <= int(dash_ready); ++dash) {
                const i64 nx = x + tdiv((dash ? 6000 : walk_speed) * cos_mdeg(dir), TRIG_SCALE);
                const i64 ny = y + tdiv((dash ? 6000 : walk_speed) * sin_mdeg(dir), TRIG_SCALE);
                if (!legal_path(cfg, x, y, nx, ny, rad, dash != 0)) continue;
                const i64 value = cost(dir, dash != 0);
                if (value < best) {
                    best = value;
                    action = {dash ? ACT_MOVE_SKILL : ACT_MOVE, dir, dash ? 0 : 1000};
                }
            }
        }
    }
    return action;
}
}  // namespace sparring
