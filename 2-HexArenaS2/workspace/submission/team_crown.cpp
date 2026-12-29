// template.cpp —— 纯净的 HexArena S2 统一协议 (HEXARENA 3 <mode>) 骨架（支持 classic / payload / crown）。
//
// 协议详见 PROTOCOL.md 与 RULES.md：
//   1) 读取 HEXARENA 3 <mode> <rev> 握手头、墙体/水体、MAP_EXT 扩展块与 7 行历史块。
//   2) 输出 1 行初始预设配装 "BODY MAIN SUB MOVE DEF ULT" 并刷新。
//   3) 读取 6 行基准配装，输出 1 个队内换人沟通整数 (0..255) 并刷新。
//   4) 读取 1 行己方 3 个换人沟通整数，输出期望最终配装并刷新。
//   5) 读取 6 行最终生效配装（classic/payload 下第 0 行为自己；crown 下第 abs_slot 行为自己）。
//   6) 每刻读取局面、6 名角色、弹道与模式扩展行 (CART/SITE/REPAIR/NOTICE 或 CROWN/MORTAR/BOOST)，
//      输出 1 行 "ACT ARG0 ARG1 ARG2 MSG" 并刷新。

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

// 设为 true 后只在守方初始配装声明能力。每次部署启动同一 EXE 的独立实例。
// o.units[0..2] 为进攻方，3..4 为防守方。冷却期间也会调用，可保留历史用于预判。
constexpr bool USE_TURRET_AI = false;
int decide_turret(const turret::Observation& o) {
    // 冷却期间也要提交方向，以便炮管提前转向。
    // burst==3 时下一发为高能能量弹，弹速 3000，半径 800，可穿车穿人。
    i64 best = 65000LL * 65000 + 1;
    int dir = turret::HOLD;
    for (int i = 0; i < 3; ++i) {
        const auto& u = o.units[i];
        if (!u.visible || u.spawn || u.invulnerable) continue;
        const i64 dx = u.x-o.x, dy = u.y-o.y, d2 = dx*dx + dy*dy;
        if (d2 < best) {
            best = d2;
            dir = int(norm_mdeg(atan2_mdeg(dy,dx)));
        }
    }
    return dir; // -1 停火，0..359999 为防守方视角毫度角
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

    Config cfg;
    {
        std::istringstream iss(next_line());
        iss >> cfg.steps >> cfg.hex_r >> cfg.hex_h >> cfg.spawn_r
            >> cfg.zone_x >> cfg.zone_y >> cfg.zone_r
            >> cfg.hp_item_x >> cfg.sp_item_x >> cfg.item_r;
    }

    int team_idx = 0, slot_in_team = 0, abs_slot = 0, n_teams = 2, n_active = 6, coord_mode = 0;
    i64 step_ms = 0, first_ms = 0;
    {
        std::istringstream iss(next_line());
        iss >> team_idx >> slot_in_team >> abs_slot >> n_teams >> n_active >> step_ms >> first_ms >> coord_mode;
    }
    std::string active_mask = next_line();

    size_t n_walls = 0, n_waters = 0;
    {
        std::istringstream iss(next_line());
        iss >> n_walls >> n_waters;
    }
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

    // 读取 MAP_EXT 扩展行（Payload: ITEM_POS/TRACK/LEDGE/SITES/MORTAR_SPEC；Crown: LAKE/GATES/GRASS/MORTAR/BOOST_POS）
    size_t n_map_ext = 0;
    {
        std::istringstream iss(next_line());
        iss >> n_map_ext;
    }
    std::vector<std::string> map_ext(n_map_ext);
    for (size_t i = 0; i < n_map_ext; ++i) map_ext[i] = next_line();

    // 读取历史块（1 行历史比分 + 6 行历史配装）
    next_line();
    for (int i = 0; i < 6; ++i) next_line();
    (void)proto; (void)rev; (void)team_idx; (void)slot_in_team; (void)n_active;
    (void)step_ms; (void)first_ms; (void)coord_mode; (void)active_mask; (void)map_ext;

    // 1) TODO: 按模式与席位选择初始配装
    Loadout init_lo{BODY_MEDIUM, WEP_ENERGY, WEP_SNIPER, MOVE_DASH, DEF_SHIELD, ULT_LASER, true};
    std::cout << init_lo.body << ' ' << init_lo.main_w << ' ' << init_lo.sub_w << ' '
              << init_lo.move_s << ' ' << init_lo.def_s << ' ' << init_lo.ult_s
              << (USE_TURRET_AI && mode=="payload" && team_idx==1 ? " TURRET_AI" : "") << std::endl;

    // 2) 读取 6 人初始预设配装，输出队内换人沟通整数 (0..255)
    Loadout init_los[6]{};
    for (int i = 0; i < 6; ++i) {
        std::istringstream iss(next_line());
        iss >> init_los[i].body >> init_los[i].main_w >> init_los[i].sub_w
            >> init_los[i].move_s >> init_los[i].def_s >> init_los[i].ult_s;
    }
    std::cout << 0 << std::endl;

    // 3) 读取己方 3 个换人沟通整数，输出期望最终配装
    next_line();
    const int self_idx = (mode == "crown") ? abs_slot : 0;
    std::cout << init_los[self_idx].body << ' ' << init_los[self_idx].main_w << ' ' << init_los[self_idx].sub_w << ' '
              << init_los[self_idx].move_s << ' ' << init_los[self_idx].def_s << ' ' << init_los[self_idx].ult_s << std::endl;

    // 4) 读取最终生效的 6 人配装
    Loadout los[6]{};
    for (int i = 0; i < 6; ++i) {
        std::istringstream iss(next_line());
        iss >> los[i].body >> los[i].main_w >> los[i].sub_w
            >> los[i].move_s >> los[i].def_s >> los[i].ult_s;
    }
    (void)los;

    // 5) 每刻循环
    std::string step_line;
    while (std::getline(std::cin, step_line)) {
        if (!step_line.empty() && step_line.back() == '\r') step_line.pop_back();
        if (step_line.empty()) continue;
        std::istringstream hdr(step_line);
        i64 t = 0, left = 0;
        int nt = 0;
        hdr >> t >> left >> nt;
        std::vector<i64> scores(static_cast<size_t>(nt));
        for (int i = 0; i < nt; ++i) hdr >> scores[size_t(i)];
        int zone_owner = -1, hp_on = 0, sp_on = 0;
        i64 zone_prog = 0, hp_tmr = 0, sp_tmr = 0;
        size_t n_projs = 0, n_ext = 0;
        hdr >> zone_owner >> zone_prog >> hp_on >> hp_tmr >> sp_on >> sp_tmr >> n_projs >> n_ext;

        UnitObs u[6]{};
        for (int i = 0; i < 6; ++i) {
            std::istringstream us(next_line());
            us >> u[i].vis_slot >> u[i].team >> u[i].visible >> u[i].alive >> u[i].x >> u[i].y >> u[i].dir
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
        for (size_t i = 0; i < n_projs; ++i) {
            std::istringstream ps(next_line());
            ps >> projs[i].kind >> projs[i].team >> projs[i].x >> projs[i].y
               >> projs[i].vx >> projs[i].vy >> projs[i].radius >> projs[i].target_slot;
        }
        std::vector<std::string> ext(n_ext);
        for (size_t i = 0; i < n_ext; ++i) ext[i] = next_line();
        // 每刻重新收集双方正在维修的角色。同一设施可有多名操作者。
        struct Repair { int actor_vis, pad, elapsed, total; };
        std::vector<Repair> repairs;
        for (const auto& line : ext) if (line.rfind("REPAIR ",0)==0) {
            std::istringstream row(line.substr(7));
            Repair repair{};
            if (row >> repair.actor_vis >> repair.pad >> repair.elapsed >> repair.total)
                repairs.push_back(repair);
        }
        i64 cart_slow_t = 0;
        for (const auto& line : ext) if (line.rfind("CART ",0)==0) {
            std::istringstream cart(line.substr(5));
            i64 x,y,body,radius,progress,best,finish;
            cart >> x >> y >> body >> radius >> progress >> best >> finish >> cart_slow_t;
        }
        (void)cart_slow_t; // 大于零时小车推进与回退速度均为原来的 70%
        (void)t; (void)left; (void)scores; (void)zone_owner; (void)zone_prog;
        (void)hp_on; (void)hp_tmr; (void)sp_on; (void)sp_tmr; (void)u; (void)projs; (void)ext;

        // TODO: 决策逻辑，动作 0..8 通用，9=操作哨兵/迫击炮，10=按住修复设施
        std::cout << "0 0 0 0 0\n" << std::flush;
    }
    return 0;
}
