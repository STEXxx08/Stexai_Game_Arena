// p10 · HexArena S2 参赛程序（payload / crown 双模式单文件）
#include "hexarena.hpp"
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

using namespace hexarena;

static std::string next_line() {
    std::string ln;
    while (std::getline(std::cin, ln)) {
        if (!ln.empty() && ln.back() == '\r') ln.pop_back();
        if (!ln.empty()) return ln;
    }
    return {};
}

// ------------------------------------------------------------------ 炮塔 AI
static i64 tp_x[3], tp_y[3];
static i64 tp_t = -1000;
static bool tp_have = false;

int decide_turret(const turret::Observation& o) {
    int best = -1;
    i64 bd = 65000LL * 65000LL;
    for (int i = 0; i < 3; ++i) {
        const auto& u = o.units[i];
        if (!u.visible || u.spawn || u.invulnerable) continue;
        const i64 dx = u.x - o.x, dy = u.y - o.y, d2 = dx * dx + dy * dy;
        if (d2 < bd) { bd = d2; best = i; }
    }
    if (best < 0) { tp_have = false; return turret::HOLD; }
    const auto& u = o.units[best];
    i64 vx = 0, vy = 0;
    if (tp_have && o.t > tp_t && o.t - tp_t <= 4) {
        vx = (u.x - tp_x[best]) / (o.t - tp_t);
        vy = (u.y - tp_y[best]) / (o.t - tp_t);
    }
    for (int i = 0; i < 3; ++i) { tp_x[i] = o.units[i].x; tp_y[i] = o.units[i].y; }
    tp_t = o.t; tp_have = true;
    const i64 d = isqrt(bd);
    i64 lead = d / 2600;
    if (lead > 14) lead = 14;
    const i64 tx = u.x + vx * lead, ty = u.y + vy * lead;
    return int(norm_mdeg(atan2_mdeg(ty - o.y, tx - o.x)));
}

// ------------------------------------------------------------------ 全局状态
static Config C;
static NavGrid NAV;
static bool CROWN = false, PAYLOAD = false;
static int MY_TEAM = 0, MY_SEAT = 0, MY_ABS = 0;
static i64 PADX[3], PADY[3];
static bool pad_ok[3];

static i64 prev_x[6], prev_y[6];
static i64 prev_t = -1000;
static bool have_prev = false;

static i64 home_x = 0, home_y = 0;
static bool home_set = false;

static constexpr bool TEAM_TANK = true;
static i64 g_out_msg = 0;
static int MY_BODY = 1, MY_MAIN = 0, MY_SUB = 2, MY_MOVE = 0, MY_DEF = 1, MY_ULT = 0;
static int sniper_hold = 0;   // 剩余需要保持不动/续瞄的刻数

struct Parsed {
    i64 t = 0, left = 0;
    int nt = 0;
    i64 scores[3] = {0, 0, 0};
    int zone_owner = -1, hp_on = 0, sp_on = 0;
    i64 zone_prog = 0, hp_tmr = 0, sp_tmr = 0;
    UnitObs u[6]{};
    std::vector<ProjObs> projs;
    std::vector<std::string> ext;
    // payload
    i64 cart_x = 0, cart_y = 0, cart_r = 15500, cart_body = 3700, cart_prog = 0;
    i64 site_hp[3] = {0, 0, 0}, site_ready[3] = {0, 0, 0};
    int site_owner[3] = {-1, -1, -1};
    bool site_seen[3] = {false, false, false};
    // crown
    i64 crown_x = 0, crown_y = 0;
    int crown_holder = -1;
    int mstate = 0;
    i64 mcd = 0;
    i64 mhp = 0;
    i64 mx = 0, my = 0;
    bool boost_on = false;
    i64 boost_x = 0, boost_y = 0, boost_t = 0;
    bool mortar_ok = false;
    i64 mortar_x = 0, mortar_y = 0;
};

static void parse_ext(Parsed& P) {
    for (const auto& line : P.ext) {
        std::istringstream ss(line);
        std::string tag;
        ss >> tag;
        if (tag == "CART") {
            ss >> P.cart_x >> P.cart_y >> P.cart_body >> P.cart_r >> P.cart_prog;
        } else if (tag == "SITE") {
            int id = -1, kind = 0;
            i64 hp = 0, ready = 0;
            int owner = -1;
            ss >> id >> kind >> hp >> ready >> owner;
            if (id >= 0 && id < 3) {
                P.site_hp[id] = hp; P.site_ready[id] = ready; P.site_owner[id] = owner;
                P.site_seen[id] = true;
            }
        } else if (tag == "CROWN") {
            ss >> P.crown_x >> P.crown_y >> P.crown_holder;
        } else if (tag == "MORTAR") {
            int owner = -1;
            i64 r = 0;
            ss >> P.mstate >> P.mhp >> P.mcd >> owner >> P.mx >> P.my >> r;
        } else if (tag == "BOOST") {
            int on = 0;
            ss >> on >> P.boost_t >> P.boost_x >> P.boost_y;
            P.boost_on = (on != 0);
        }
    }
}


// 高地（单向）判定：返回阻挡的 ledge 下标，未阻挡返回 -1
static int ledge_blocking(i64 ax, i64 ay, i64 bx, i64 by, i64 rad, bool dash) {
    if (!PAYLOAD || C.payload.ledges.empty()) return -1;
    if (ax == bx && ay == by) return -1;
    auto ori = [](i64 px, i64 py, i64 qx, i64 qy, i64 cx, i64 cy) {
        return (qx - px) * (cy - py) - (qy - py) * (cx - px);
    };
    const i64 r2 = imax(1LL, rad) * imax(1LL, rad);
    int idx = 0;
    for (const auto& e : C.payload.ledges) {
        const i64 lx = e[0], ly = e[1], rx = e[2], ry = e[3], side = e[4];
        const i64 da = ori(lx, ly, rx, ry, ax, ay) * side;
        const i64 db = ori(lx, ly, rx, ry, bx, by) * side;
        if (dash && db >= da) { ++idx; continue; }
        const i64 d0 = Game::seg_circle_dist2(lx, ly, rx, ry, ax, ay);
        const i64 d1 = Game::seg_circle_dist2(lx, ly, rx, ry, bx, by);
        if (d0 < r2 && d1 >= d0 && ((da == 0) || (db == 0) || ((da > 0) == (db > 0)))) { ++idx; continue; }
        if (da == db && d0 == d1) { ++idx; continue; }
        if (((da > 0 && db <= 0) || (da < 0 && db >= 0)) &&
            ((ori(ax, ay, bx, by, lx, ly) <= 0 && ori(ax, ay, bx, by, rx, ry) >= 0) ||
             (ori(ax, ay, bx, by, lx, ly) >= 0 && ori(ax, ay, bx, by, rx, ry) <= 0))) return idx;
        if (std::min({d0, d1, Game::seg_circle_dist2(ax, ay, bx, by, lx, ly),
                      Game::seg_circle_dist2(ax, ay, bx, by, rx, ry)}) < r2) return idx;
        ++idx;
    }
    return -1;
}

// ------------------------------------------------------------------ 工具
static i64 dist2(i64 ax, i64 ay, i64 bx, i64 by) {
    const i64 dx = ax - bx, dy = ay - by;
    return dx * dx + dy * dy;
}

static i64 cart_ox = 0, cart_oy = 0, cart_or = 0;   // 小车遮挡（仅 payload 生效）

static bool los_clear(i64 x0, i64 y0, i64 x1, i64 y1, i64 rad) {
    if (NavGrid::segment_hits_wall(C, x0, y0, x1, y1, rad)) return false;
    if (NavGrid::segment_hits_proj_barrier(C, x0, y0, x1, y1, rad)) return false;
    if (cart_or > 0) {
        const i64 d2 = Game::seg_circle_dist2(x0, y0, x1, y1, cart_ox, cart_oy);
        if (d2 < (cart_or + rad) * (cart_or + rad)) return false;
    }
    return true;
}

int main() {
    std::ios::sync_with_stdio(false);

    std::string magic, mode;
    int proto = 0, rev = 0;
    {
        const auto header = next_line();
        if (header == "HEXARENA_TURRET 1") return turret::run(decide_turret);
        std::istringstream iss(header);
        if (!(iss >> magic >> proto >> mode >> rev)) return 0;
    }
    CROWN = (mode == "crown");
    PAYLOAD = (mode == "payload");

    Config& cfg = C;
    {
        std::istringstream iss(next_line());
        iss >> cfg.steps >> cfg.hex_r >> cfg.hex_h >> cfg.spawn_r
            >> cfg.zone_x >> cfg.zone_y >> cfg.zone_r
            >> cfg.hp_item_x >> cfg.sp_item_x >> cfg.item_r;
    }
    int n_teams = 2, n_active = 6, coord_mode = 0;
    i64 step_ms = 0, first_ms = 0;
    {
        std::istringstream iss(next_line());
        iss >> MY_TEAM >> MY_SEAT >> MY_ABS >> n_teams >> n_active >> step_ms >> first_ms >> coord_mode;
    }
    next_line();  // active mask

    size_t n_walls = 0, n_waters = 0;
    {
        std::istringstream iss(next_line());
        iss >> n_walls >> n_waters;
    }
    cfg.walls.clear();
    cfg.waters.clear();
    cfg.walls.resize(n_walls);
    cfg.waters.resize(n_waters);
    for (size_t i = 0; i < n_walls; ++i) {
        std::istringstream iss(next_line());
        iss >> cfg.walls[i].x0 >> cfg.walls[i].y0 >> cfg.walls[i].x1 >> cfg.walls[i].y1;
    }
    for (size_t i = 0; i < n_waters; ++i) {
        std::istringstream iss(next_line());
        iss >> cfg.waters[i].x0 >> cfg.waters[i].y0 >> cfg.waters[i].x1 >> cfg.waters[i].y1;
    }

    size_t n_map_ext = 0;
    {
        std::istringstream iss(next_line());
        iss >> n_map_ext;
    }
    std::vector<std::string> map_ext(n_map_ext);
    for (size_t i = 0; i < n_map_ext; ++i) map_ext[i] = next_line();

    // ---- 解析地图扩展，重建本地导航 ----
    if (PAYLOAD) {
        cfg.payload.enabled = true;
        cfg.payload.v3 = true;
        cfg.payload.use_guns = true;
        cfg.payload.use_mortar = true;
        cfg.payload.variant = 14;
        cfg.payload.tower_range = 65000;
        for (size_t i = 0; i < map_ext.size(); ++i) {
            std::istringstream ss(map_ext[i]);
            std::string tag;
            ss >> tag;
            if (tag == "TRACK") {
                size_t n = 0;
                ss >> n;
                for (size_t k = 0; k < n && i + 1 + k < map_ext.size(); ++k) {
                    std::istringstream ps(map_ext[i + 1 + k]);
                    i64 x = 0, y = 0;
                    ps >> x >> y;
                    cfg.payload.track.push_back({x, y});
                }
            } else if (tag == "LEDGE") {
                size_t n = 0;
                ss >> n;
                for (size_t k = 0; k < n && i + 1 + k < map_ext.size(); ++k) {
                    std::istringstream ps(map_ext[i + 1 + k]);
                    std::array<i64, 5> e{};
                    for (int q = 0; q < 5; ++q) ps >> e[size_t(q)];
                    cfg.payload.ledges.push_back(e);
                }
            } else if (tag == "SITES") {
                size_t n = 0;
                ss >> n;
                for (size_t k = 0; k < n && i + 1 + k < map_ext.size(); ++k) {
                    std::istringstream ps(map_ext[i + 1 + k]);
                    int id = -1;
                    i64 x = 0, y = 0;
                    int kind = 0;
                    ps >> id >> x >> y >> kind;
                    if (id >= 0 && id < 3) { PADX[id] = x; PADY[id] = y; pad_ok[id] = true; }
                    if (id == 0 || id == 1) cfg.payload.towers.push_back({x, y});
                    if (id == 2) cfg.payload.mortar = {x, y};
                }
            }
        }
    } else if (CROWN) {
        cfg.crown = true;
        cfg.walls = cfg.walls;
        for (size_t i = 0; i < map_ext.size(); ++i) {
            std::istringstream ss(map_ext[i]);
            std::string tag;
            ss >> tag;
            if (tag == "LAKE") {
                i64 a0 = 90000, a1 = 210000, a2 = 330000;
                ss >> cfg.lake.cx >> cfg.lake.cy >> cfg.lake.inner >> cfg.lake.outer >> cfg.lake.bridge_half
                   >> a0 >> a1 >> a2;
                cfg.lake.on = true;
                cfg.lake.bridges(a0, a1, a2);
                cfg.crown_boost_enabled = true;
            } else if (tag == "GATES") {
                size_t n = 0;
                ss >> n;
                for (size_t k = 0; k < n && i + 1 + k < map_ext.size(); ++k) {
                    std::istringstream ps(map_ext[i + 1 + k]);
                    CrownGate g{};
                    int out = 1;
                    ps >> g.x >> g.y >> g.r >> out;
                    g.projectile_out = (out != 0);
                    cfg.crown_gates.push_back(g);
                }
            } else if (tag == "GRASS") {
                size_t n = 0;
                ss >> n;
                for (size_t k = 0; k < n && i + 1 + k < map_ext.size(); ++k) {
                    std::istringstream ps(map_ext[i + 1 + k]);
                    LakeGrass gr{};
                    ps >> gr.x >> gr.y >> gr.rx >> gr.ry;
                    cfg.lake.grass.push_back(gr);
                }
            } else if (tag == "MORTAR") {
                ss >> cfg.lake.mx >> cfg.lake.my;
            } else if (tag == "BOOST_POS") {
                ss >> cfg.crown_boost_x >> cfg.crown_boost_y;
            }
        }
    }
    NAV.build(cfg);

    next_line();               // 历史比分
    for (int i = 0; i < 6; ++i) next_line();

    // ---- 配装 ----
    Loadout lo{BODY_MEDIUM, WEP_ENERGY, WEP_SNIPER, MOVE_DASH, DEF_SHIELD, ULT_LASER, true};
    if (TEAM_TANK && CROWN) {          // 1 号位：大体型抗线持冠，生长回复
        lo.body = BODY_LARGE;
        lo.main_w = WEP_BLADE;
        lo.sub_w = WEP_ENERGY;
        lo.def_s = DEF_GROWTH;
    }
    else if (CROWN && MY_ABS % 2 == 1) lo.body = BODY_SMALL;
    lo.sub_w = WEP_BLADE;
    const bool turret_ai = (PAYLOAD && MY_TEAM == 1);
    std::cout << lo.body << ' ' << lo.main_w << ' ' << lo.sub_w << ' '
              << lo.move_s << ' ' << lo.def_s << ' ' << lo.ult_s
              << (turret_ai ? " TURRET_AI" : "") << std::endl;

    Loadout init_los[6]{};
    for (int i = 0; i < 6; ++i) {
        std::istringstream iss(next_line());
        iss >> init_los[i].body >> init_los[i].main_w >> init_los[i].sub_w
            >> init_los[i].move_s >> init_los[i].def_s >> init_los[i].ult_s;
    }
    std::cout << 0 << std::endl;
    next_line();
    const int self_idx = CROWN ? MY_ABS : 0;
    std::cout << init_los[self_idx].body << ' ' << init_los[self_idx].main_w << ' ' << init_los[self_idx].sub_w << ' '
              << init_los[self_idx].move_s << ' ' << init_los[self_idx].def_s << ' ' << init_los[self_idx].ult_s << std::endl;
    Loadout los[6]{};
    for (int i = 0; i < 6; ++i) {
        std::istringstream iss(next_line());
        iss >> los[i].body >> los[i].main_w >> los[i].sub_w
            >> los[i].move_s >> los[i].def_s >> los[i].ult_s;
    }
    {
        const int li = CROWN ? MY_ABS : 0;
        if (los[li].body >= 0) {
            MY_BODY = los[li].body; MY_MAIN = los[li].main_w; MY_SUB = los[li].sub_w;
            MY_MOVE = los[li].move_s; MY_DEF = los[li].def_s; MY_ULT = los[li].ult_s;
        }
    }

    // ---- 主循环 ----
    std::string step_line;
    while (std::getline(std::cin, step_line)) {
        if (!step_line.empty() && step_line.back() == '\r') step_line.pop_back();
        if (step_line.empty()) continue;
        Parsed P;
        {
            std::istringstream hdr(step_line);
            hdr >> P.t >> P.left >> P.nt;
            for (int i = 0; i < P.nt && i < 3; ++i) hdr >> P.scores[i];
            hdr >> P.zone_owner >> P.zone_prog >> P.hp_on >> P.hp_tmr >> P.sp_on >> P.sp_tmr;
            size_t n_projs = 0, n_ext = 0;
            hdr >> n_projs >> n_ext;
            for (int i = 0; i < 6; ++i) {
                std::istringstream us(next_line());
                UnitObs& o = P.u[i];
                us >> o.vis_slot >> o.team >> o.visible >> o.alive >> o.x >> o.y >> o.dir
                   >> o.hp >> o.max_hp >> o.shield >> o.sp
                   >> o.stun_t >> o.windup_t >> o.windup_kind >> o.recovery_t >> o.dash_t >> o.laser_t
                   >> o.deflect_t >> o.invuln_t >> o.unstop_t >> o.stealth_t >> o.respawn_t >> o.bless_t
                   >> o.cd_main >> o.cd_sub >> o.cd_gcd >> o.cd_skill >> o.cd_move >> o.cd_def
                   >> o.bounty >> o.msg >> o.deflect_dir >> o.windup_arg0 >> o.windup_arg1
                   >> o.slow_t >> o.spawn_haste_t >> o.overload_t >> o.empower_blade_t >> o.double_fire_cd
                   >> o.ult_target_cd[0] >> o.ult_target_cd[1] >> o.ult_target_cd[2] >> o.ult_target_cd[3]
                   >> o.haste_t >> o.phantom_t >> o.double_ready_t
                   >> o.shield_t >> o.growth_t >> o.grievous_t;
            }
            P.projs.resize(n_projs);
            for (size_t i = 0; i < n_projs; ++i) {
                std::istringstream ps(next_line());
                ps >> P.projs[i].kind >> P.projs[i].team >> P.projs[i].x >> P.projs[i].y
                   >> P.projs[i].vx >> P.projs[i].vy >> P.projs[i].radius >> P.projs[i].target_slot;
            }
            P.ext.resize(n_ext);
            for (size_t i = 0; i < n_ext; ++i) P.ext[i] = next_line();
        }
        parse_ext(P);
        if (CROWN) { P.mortar_x = cfg.lake.mx; P.mortar_y = cfg.lake.my; P.mortar_ok = cfg.lake.on; }
        if (PAYLOAD) { cart_ox = P.cart_x; cart_oy = P.cart_y; cart_or = P.cart_body; }
        else cart_or = 0;

        const int me_idx = CROWN ? MY_ABS : 0;
        const UnitObs& me = P.u[me_idx];

        if (!home_set && me.alive) { home_x = me.x; home_y = me.y; home_set = true; }

        // 速度估计
        i64 vel_x[6], vel_y[6];
        for (int i = 0; i < 6; ++i) { vel_x[i] = 0; vel_y[i] = 0; }
        if (have_prev && P.t > prev_t && P.t - prev_t <= 5) {
            const i64 dt = P.t - prev_t;
            for (int i = 0; i < 6; ++i) {
                vel_x[i] = (P.u[i].x - prev_x[i]) / dt;
                vel_y[i] = (P.u[i].y - prev_y[i]) / dt;
            }
        }
        for (int i = 0; i < 6; ++i) { prev_x[i] = P.u[i].x; prev_y[i] = P.u[i].y; }
        prev_t = P.t;
        have_prev = true;

        if (!me.alive || me.respawn_t > 0) {
            std::cout << "0 0 0 0 " << g_out_msg << "\n" << std::flush;
            continue;
        }

        const i64 my_r = (MY_BODY == BODY_LARGE) ? 1500 : (MY_BODY == BODY_MEDIUM ? 1000 : 600);


        // ---- 目标选择 ----
        const int my_obs_team = CROWN ? (MY_ABS / 2) : 0;
        int tgt = -1;
        i64 tgt_d2 = 0;
        for (int i = 0; i < 6; ++i) {
            if (i == me_idx) continue;
            const UnitObs& o = P.u[i];
            if (o.team == my_obs_team) continue;
            if (!o.visible || !o.alive || o.respawn_t > 0 || o.invuln_t > 0) continue;
            const i64 d2 = dist2(me.x, me.y, o.x, o.y);
            // 射程内优先集火残血，否则取最近
            i64 score = (d2 < 46000LL * 46000LL) ? (o.hp * 40 + isqrt(d2)) : (1000000000LL + isqrt(d2));
            if (CROWN && P.crown_holder == i) score = score / 4;   // 优先击杀持冠者（+20 分并掉落皇冠）
            if (tgt < 0 || score < tgt_d2) { tgt = i; tgt_d2 = score; }
        }
        g_out_msg = 0;
        if (CROWN) {
            if (P.crown_holder == me_idx) g_out_msg = 0xC0;      // 我持冠，请护驾
            else if (tgt >= 0) g_out_msg = 0x80 | (tgt & 7);     // 集火目标
        }
        // 攻方额外考虑哨兵
        int site_tgt = -1;
        if (PAYLOAD && MY_TEAM == 0) {
            i64 best = 0;
            for (int id = 0; id < 2; ++id) {
                if (!P.site_seen[id] || P.site_hp[id] <= 0 || P.site_owner[id] < 0) continue;
                const i64 d2 = dist2(me.x, me.y, PADX[id], PADY[id]);
                if (site_tgt < 0 || d2 < best) { site_tgt = id; best = d2; }
            }
        }

        // ---- 攻击/技能决策 ----
        i64 act_kind = ACT_MOVE, a0 = 0, a1 = 1000, a2 = 0;
        bool acted = false;

        auto aim_at = [&](i64 tx, i64 ty, i64 speed, i64& out_dir) {
            const i64 d = isqrt(dist2(me.x, me.y, tx, ty));
            i64 lead = d / (speed > 0 ? speed : 2000) + INPUT_DELAY;
            if (lead > 22) lead = 22;
            i64 px = tx, py = ty;
            if (tgt >= 0) { px = tx + vel_x[tgt] * lead; py = ty + vel_y[tgt] * lead; }
            out_dir = atan2_mdeg(py - me.y, px - me.x);
        };

        const bool has_tgt = (tgt >= 0);
        i64 tgt_dist = has_tgt ? isqrt(dist2(me.x, me.y, P.u[tgt].x, P.u[tgt].y)) : 0;
        bool tgt_los = false;
        if (has_tgt) tgt_los = los_clear(me.x, me.y, P.u[tgt].x, P.u[tgt].y, 500);

        // 0) 狙击续瞄 / 保持
        if (sniper_hold > 0) {
            --sniper_hold;
            if (me.windup_t > 0 && (me.windup_kind == 3 || me.windup_kind == 4)) {
                i64 dir = 0;
                if (has_tgt) aim_at(P.u[tgt].x, P.u[tgt].y, 4000, dir);
                else dir = me.dir;
                const i64 k = (me.windup_kind == 3) ? ACT_PRIMARY : ACT_SECONDARY;
                std::cout << k << ' ' << norm_mdeg(dir) << " 0 0 0\n" << std::flush;
                continue;
            }
            if (me.windup_t > 0) { std::cout << "0 0 0 0 " << g_out_msg << "\n" << std::flush; continue; }
        }

        // 1) 激光维持
        if (me.laser_t > 0 || me.windup_kind == 6) {
            i64 dir = me.dir;
            if (has_tgt) aim_at(P.u[tgt].x, P.u[tgt].y, 100000, dir);
            std::cout << ACT_ULT << ' ' << norm_mdeg(dir) << " 0 0 0\n" << std::flush;
            continue;
        }

        // 2) 守方设施：部署 / 重建
        if (PAYLOAD && MY_TEAM == 1) {
            const int pad = (MY_SEAT == 0) ? 0 : 1;
            if (pad_ok[pad]) {
                const i64 d2 = dist2(me.x, me.y, PADX[pad], PADY[pad]);
                const bool enemy_near = has_tgt && tgt_dist < 26000;
                if (P.site_seen[pad]) {
                    const bool need_deploy = (P.site_owner[pad] < 0 && P.site_hp[pad] > 0);
                    const bool need_rebuild = (P.site_hp[pad] <= 0);
                    const bool want_heal = (P.site_owner[pad] >= 0 && P.site_hp[pad] > 0 && P.site_hp[pad] < 12000);
                    if (need_deploy && d2 <= 6000LL * 6000LL) {
                        std::cout << "9 " << pad << " 0 0 0\n" << std::flush;
                        continue;
                    }
                    if ((need_rebuild || (want_heal && !enemy_near)) && !enemy_near) {
                        if (d2 <= 6000LL * 6000LL) {
                            std::cout << "10 " << pad << " 0 0 0\n" << std::flush;
                            continue;
                        }
                    }
                }
            }
        }

        // 3) 皇冠迫击炮
        if (CROWN && P.mortar_ok && P.mstate == 0 && P.mcd <= 0 && has_tgt && tgt_dist > 12000) {
            const i64 d2 = dist2(me.x, me.y, P.mortar_x, P.mortar_y);
            if (d2 <= 5500LL * 5500LL) {
                const i64 px = P.u[tgt].x + vel_x[tgt] * 30;
                const i64 py = P.u[tgt].y + vel_y[tgt] * 30;
                std::cout << "9 2 " << px << ' ' << py << " 0\n" << std::flush;
                continue;
            }
        }

        const bool low_hp = (me.hp * 100 < me.max_hp * 45);
        // ---- 移动决策 ----
        i64 gx = me.x, gy = me.y;
        bool stop = false;
        bool hold_still = false;
        if (PAYLOAD) {
            gx = P.cart_x; gy = P.cart_y;
            const i64 d2 = dist2(me.x, me.y, gx, gy);
            if (d2 < 12000LL * 12000LL) stop = true;
            // 守方：哨兵未部署 / 需重建时优先去处理
            if (MY_TEAM == 1) {
                const int pad = (MY_SEAT == 0) ? 0 : 1;
                const bool threatened = has_tgt && tgt_dist < 24000;
                if (pad_ok[pad] && P.site_seen[pad] && !threatened) {
                    const bool need_deploy = (P.site_owner[pad] < 0 && P.site_hp[pad] > 0);
                    const bool need_rebuild = (P.site_hp[pad] <= 0);
                    if (need_deploy || need_rebuild) {
                        gx = PADX[pad]; gy = PADY[pad]; stop = false;
                        if (dist2(me.x, me.y, gx, gy) < 5000LL * 5000LL) stop = true;
                    }
                }
            }
            // 迫击炮就绪时由 0 号位去开炮
            if (pad_ok[2] && P.site_seen[2] && P.site_hp[2] > 0 && P.site_ready[2] <= P.t + 40 &&
                MY_SEAT == 0 && dist2(me.x, me.y, PADX[2], PADY[2]) < 30000LL * 30000LL &&
                !(has_tgt && tgt_dist < 18000)) {
                gx = PADX[2]; gy = PADY[2]; stop = false;
                if (dist2(me.x, me.y, gx, gy) < 4000LL * 4000LL) stop = true;
            }
            // 血量低时后撤到车后
            if (low_hp && has_tgt && tgt_dist < 22000 && MY_TEAM == 0) {
                const i64 ax = me.x - P.u[tgt].x, ay = me.y - P.u[tgt].y;
                const i64 d = imax(1, isqrt(ax * ax + ay * ay));
                gx = me.x + ax * 12000 / d;
                gy = me.y + ay * 12000 / d;
                stop = false;
            }
        } else {
            // CROWN
            const bool i_hold = (P.crown_holder == me_idx);
            const int mate = (MY_ABS % 2 == 0) ? MY_ABS + 1 : MY_ABS - 1;
            if (i_hold) {
                // 逃：远离最近敌人，朝己方出生方向
                i64 fx = 0, fy = 0;
                if (has_tgt) {
                    const i64 ax = me.x - P.u[tgt].x, ay = me.y - P.u[tgt].y;
                    const i64 d = imax(1, isqrt(ax * ax + ay * ay));
                    fx = ax * 10000 / d; fy = ay * 10000 / d;
                }
                const i64 hx = home_x - me.x, hy = home_y - me.y;
                const i64 hd = imax(1, isqrt(hx * hx + hy * hy));
                gx = me.x + fx + hx * 6000 / hd;
                gy = me.y + fy + hy * 6000 / hd;
                const i64 hd2 = dist2(me.x, me.y, home_x, home_y);
                if (hd2 < 26000LL * 26000LL && !has_tgt) stop = true;
                // 持冠被贴脸时用冲刺脱身
                if (has_tgt && tgt_dist < 15000 && me.cd_move == 0 && MY_MOVE == MOVE_DASH) {
                    const i64 dir = atan2_mdeg(gy - me.y, gx - me.x);
                    std::cout << ACT_MOVE_SKILL << ' ' << norm_mdeg(dir) << " 0 0 0\n" << std::flush;
                    continue;
                }
            } else if (P.crown_holder == mate) {
                // 护驾
                gx = P.u[mate].x; gy = P.u[mate].y;
                if (dist2(me.x, me.y, gx, gy) < 10000LL * 10000LL) stop = true;
            } else {
                gx = P.crown_x; gy = P.crown_y;
                if (P.boost_on && dist2(me.x, me.y, P.boost_x, P.boost_y) < 40000LL * 40000LL &&
                    dist2(me.x, me.y, P.boost_x, P.boost_y) < dist2(me.x, me.y, gx, gy)) {
                    gx = P.boost_x; gy = P.boost_y;
                }
                if (dist2(me.x, me.y, gx, gy) < 600LL * 600LL) stop = true;
            }
            if (low_hp && has_tgt && tgt_dist < 20000) {
                const i64 ax = me.x - P.u[tgt].x, ay = me.y - P.u[tgt].y;
                const i64 d = imax(1, isqrt(ax * ax + ay * ay));
                gx = me.x + ax * 12000 / d;
                gy = me.y + ay * 12000 / d;
                stop = false;
            }
        }

        const i64 goal_d2 = dist2(me.x, me.y, gx, gy);
        const bool must_move = (!stop && goal_d2 > 14000LL * 14000LL) && !(has_tgt && tgt_dist < 30000);

        // 3b) 推车迫击炮（双方可用）：就位即向最近敌人/小车开炮
        if (PAYLOAD && pad_ok[2] && P.site_seen[2] && P.site_hp[2] > 0 && P.site_ready[2] <= P.t) {
            const i64 d2 = dist2(me.x, me.y, PADX[2], PADY[2]);
            if (d2 <= 6000LL * 6000LL && has_tgt && tgt_dist < 45000) {
                i64 fx = P.cart_x, fy = P.cart_y;
                if (has_tgt) { fx = P.u[tgt].x + vel_x[tgt] * 25; fy = P.u[tgt].y + vel_y[tgt] * 25; }
                std::cout << "9 2 " << fx << ' ' << fy << " 0\n" << std::flush;
                continue;
            }
        }

        // 4a) 致命激光穿墙、不受行进限制：SP 满且有目标就放（否则持冠逃跑时永远放不出）
        if (CROWN && has_tgt && me.sp >= 10000 && MY_ULT == ULT_LASER && tgt_dist < 42000) {
            i64 dir = 0;
            aim_at(P.u[tgt].x, P.u[tgt].y, 100000, dir);
            std::cout << ACT_ULT << ' ' << norm_mdeg(dir) << " 0 0 " << g_out_msg << "\n" << std::flush;
            continue;
        }

        // 4) 战斗
        if (has_tgt && tgt_los && !must_move) {
            // 防御技能
            if (me.cd_def == 0 && me.hp * 100 < me.max_hp * (MY_DEF == DEF_GROWTH ? 85 : 60) && tgt_dist < 34000) {
                std::cout << ACT_DEF_SKILL << " 0 0 0 0\n" << std::flush;
                continue;
            }
            // 过载
            if (MY_MAIN == WEP_ENERGY && me.cd_skill == 0 && tgt_dist < 40000 && me.overload_t == 0) {
                std::cout << ACT_SKILL << " 0 0 0 0\n" << std::flush;
                continue;
            }
            // 大招
            if (me.sp >= 10000 && tgt_dist < 42000 && MY_ULT == ULT_LASER) {
                i64 dir = 0;
                aim_at(P.u[tgt].x, P.u[tgt].y, 100000, dir);
                std::cout << ACT_ULT << ' ' << norm_mdeg(dir) << " 0 0 0\n" << std::flush;
                continue;
            }
            if (MY_MAIN == WEP_BLADE && me.cd_skill == 0 && tgt_dist < 9000) {
                std::cout << ACT_SKILL << " 0 0 0 0\n" << std::flush;   // 强力击
                continue;
            }
            if (me.cd_gcd == 0) {
                if (MY_MAIN == WEP_BLADE && me.cd_main == 0 && tgt_dist < 5700) {
                    i64 dir = 0;
                    aim_at(P.u[tgt].x, P.u[tgt].y, 100000, dir);
                    std::cout << ACT_PRIMARY << ' ' << norm_mdeg(dir) << " 0 0 " << g_out_msg << "\n" << std::flush;
                    continue;
                }
                if (MY_SUB == WEP_ENERGY && me.cd_sub == 0 && tgt_dist >= 5700 && tgt_dist < 46000) {
                    i64 dir = 0;
                    aim_at(P.u[tgt].x, P.u[tgt].y, 2000, dir);
                    std::cout << ACT_SECONDARY << ' ' << norm_mdeg(dir) << " 0 0 " << g_out_msg << "\n" << std::flush;
                    continue;
                }
                if (me.cd_sub == 0 && MY_SUB == WEP_BLADE && tgt_dist < 5600) {
                    i64 dir = 0;
                    aim_at(P.u[tgt].x, P.u[tgt].y, 100000, dir);
                    std::cout << ACT_SECONDARY << ' ' << norm_mdeg(dir) << " 0 0 " << g_out_msg << "\n" << std::flush;
                    continue;
                }
                if (me.cd_main == 0 && tgt_dist < 46000 && MY_MAIN == WEP_ENERGY) {
                    i64 dir = 0;
                    aim_at(P.u[tgt].x, P.u[tgt].y, 2000, dir);
                    std::cout << ACT_PRIMARY << ' ' << norm_mdeg(dir) << " 0 0 " << g_out_msg << "\n" << std::flush;
                    continue;
                }
                if (me.cd_sub == 0 && MY_SUB == WEP_SNIPER && tgt_dist > 16000 && tgt_dist < 47000 &&
                    !low_hp) {
                    i64 dir = 0;
                    aim_at(P.u[tgt].x, P.u[tgt].y, 4000, dir);
                    sniper_hold = 22;
                    std::cout << ACT_SECONDARY << ' ' << norm_mdeg(dir) << " 0 0 " << g_out_msg << "\n" << std::flush;
                    continue;
                }
                if (me.cd_sub == 0 && MY_SUB == WEP_BLADE && tgt_dist < 9000) {
                    i64 dir = 0;
                    aim_at(P.u[tgt].x, P.u[tgt].y, 100000, dir);
                    std::cout << ACT_SECONDARY << ' ' << norm_mdeg(dir) << " 0 0 " << g_out_msg << "\n" << std::flush;
                    continue;
                }
            }
        }
        // 攻方打哨兵
        if (site_tgt >= 0 && !must_move && me.cd_gcd == 0 && me.cd_main == 0 && MY_MAIN == WEP_ENERGY) {
            const i64 d2 = dist2(me.x, me.y, PADX[site_tgt], PADY[site_tgt]);
            if (d2 < 46000LL * 46000LL && (!has_tgt || tgt_dist > 22000) &&
                los_clear(me.x, me.y, PADX[site_tgt], PADY[site_tgt], 500)) {
                const i64 dir = atan2_mdeg(PADY[site_tgt] - me.y, PADX[site_tgt] - me.x);
                std::cout << ACT_PRIMARY << ' ' << norm_mdeg(dir) << " 0 0 " << g_out_msg << "\n" << std::flush;
                continue;
            }
        }
        if (CROWN && !has_tgt && P.crown_holder < 0 && me.cd_gcd == 0 && me.cd_main == 0 &&
            MY_MAIN == WEP_ENERGY && dist2(me.x, me.y, P.crown_x, P.crown_y) < 20000LL * 20000LL &&
            dist2(me.x, me.y, P.crown_x, P.crown_y) > 1500LL * 1500LL) {
            const i64 dir = atan2_mdeg(P.crown_y - me.y, P.crown_x - me.x);
            std::cout << ACT_PRIMARY << ' ' << norm_mdeg(dir) << " 0 0 " << g_out_msg << "\n" << std::flush;
            continue;
        }
        // 守方打小车旁的敌人由上面通用逻辑覆盖

        if (stop) {
            std::cout << "0 0 0 0 " << g_out_msg << "\n" << std::flush;
            continue;
        }
        i64 tx = gx, ty = gy;
        const int lb = ledge_blocking(me.x, me.y, gx, gy, my_r, false);
        if (lb >= 0) {
            const auto& e = C.payload.ledges[size_t(lb)];
            if (me.cd_move == 0 && MY_MOVE == MOVE_DASH &&
                ledge_blocking(me.x, me.y, gx, gy, my_r, true) < 0) {
                const i64 dir = atan2_mdeg(gy - me.y, gx - me.x);
                std::cout << ACT_MOVE_SKILL << ' ' << norm_mdeg(dir) << " 0 0 0\n" << std::flush;
                continue;
            }
            // 绕行：取高地两端外延点（并偏向目标一侧）中总路程更短者；
            // 外延量递增直到「我→路点」本身不再被高地挡住（否则会卡在高地端点）
            const i64 mx2 = (e[0] + e[2]) / 2, my2 = (e[1] + e[3]) / 2;
            const i64 ldx = e[2] - e[0], ldy = e[3] - e[1];
            i64 nx = -ldy, ny = ldx;
            const i64 nl = imax(1, isqrt(nx * nx + ny * ny));
            nx /= nl; ny /= nl;
            const i64 goal_ori = ((e[2] - e[0]) * (gy - e[1]) - (e[3] - e[1]) * (gx - e[0])) * e[4];
            const i64 sgn = (goal_ori >= 0) ? 1 : -1;
            i64 bx2 = gx, by2 = gy;
            for (i64 ext = 5000; ext <= 21000; ext += 4000) {
                i64 bestc = 0; bool first = true;
                i64 cx_ = gx, cy_ = gy;
                for (int k = 0; k < 2; ++k) {
                    const i64 ex = k == 0 ? e[0] : e[2], ey = k == 0 ? e[1] : e[3];
                    i64 ux = ex - mx2, uy = ey - my2;
                    const i64 ul = imax(1, isqrt(ux * ux + uy * uy));
                    ux = ux * ext / ul; uy = uy * ext / ul;
                    const i64 cx2 = ex + ux + nx * 4500 * sgn;
                    const i64 cy2 = ey + uy + ny * 4500 * sgn;
                    const i64 cost = isqrt(dist2(me.x, me.y, cx2, cy2)) + isqrt(dist2(cx2, cy2, gx, gy));
                    if (first || cost < bestc) { first = false; bestc = cost; cx_ = cx2; cy_ = cy2; }
                }
                bx2 = cx_; by2 = cy_;
                if (ledge_blocking(me.x, me.y, bx2, by2, my_r, false) < 0) break;
            }
            tx = bx2; ty = by2;
        }
        const i64 dir = NAV.find_next_dir(C, me.x, me.y, tx, ty, my_r, true);
        std::cout << ACT_MOVE << ' ' << norm_mdeg(dir) << " 1000 0 " << g_out_msg << "\n" << std::flush;
        (void)acted;
    }
    return 0;
}
