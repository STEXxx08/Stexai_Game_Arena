// template.cpp —— 纯净的 3v3 协议通信骨架（无预设配装偏好与战斗逻辑）。
//
// 协议（详见 RULES.md）：
//   1) 读取开局信息与系列赛历史块后，输出 1 行初始预设配装 "BODY MAIN SUB MOVE DEF ULT" 并刷新（系列赛第 1+ 小局时裁判改用上一小局最终配装作为基底，但仍需照常输出此行）。
//   2) 读取 6 行双方本局基准配装（0=自己, 1..2=队友, 3..5=对手），输出 1 个队内换人沟通整数 (0..255) 并刷新。
//   3) 读取 1 行己方 3 人换人沟通整数，输出期望最终配装（与 init_los[0] 相同即不申请换人，每队至多 1 人成功）并刷新。
//   4) 读取 6 行全部角色的最终生效配装（以第 0 行为自己本局实际配装）。
//   5) 每刻读取局面与弹道列表，输出 1 行 "ACT ARG0 ARG1 ARG2 MSG" 并刷新。

#include "hexarena.hpp"
#include <iostream>
#include <string>
#include <vector>

using namespace hexarena;

int main() {
    std::ios::sync_with_stdio(false);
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

    // 0) 读取固定 7 行系列赛历史块（单局或第 0 局时均为 -1）
    i64 round_idx = 0, prev_my_score = -1, prev_opp_score = -1;
    std::cin >> round_idx >> prev_my_score >> prev_opp_score;
    Loadout prev_los[6]{};
    for (int i = 0; i < 6; ++i) {
        std::cin >> prev_los[i].body >> prev_los[i].main_w >> prev_los[i].sub_w
                 >> prev_los[i].move_s >> prev_los[i].def_s >> prev_los[i].ult_s;
    }
    (void)team_idx; (void)slot_in_team; (void)step_ms; (void)first_ms;
    (void)round_idx; (void)prev_my_score; (void)prev_opp_score; (void)prev_los;

    // 1) TODO: 按自身策略与 slot_in_team 选择初始配装（下方仅为合法协议占位）
    Loadout init_lo{BODY_MEDIUM, WEP_ENERGY, WEP_SNIPER, MOVE_DASH, DEF_SHIELD, ULT_LASER, true};
    std::cout << init_lo.body << ' ' << init_lo.main_w << ' ' << init_lo.sub_w << ' '
              << init_lo.move_s << ' ' << init_lo.def_s << ' ' << init_lo.ult_s << std::endl;

    // 2) 读取双方 6 人初始预设配装，输出队内换人沟通整数 (0..255)
    Loadout init_los[6]{};
    for (int i = 0; i < 6; ++i) {
        std::cin >> init_los[i].body >> init_los[i].main_w >> init_los[i].sub_w
                 >> init_los[i].move_s >> init_los[i].def_s >> init_los[i].ult_s;
    }
    i64 draft_msg = 0;
    std::cout << draft_msg << std::endl;

    // 3) 读取己方 3 人换人沟通整数，输出期望最终配装（与 init_los[0] 相同即不申请换人）
    i64 team_msgs[3]{};
    std::cin >> team_msgs[0] >> team_msgs[1] >> team_msgs[2];
    (void)team_msgs;
    std::cout << init_los[0].body << ' ' << init_los[0].main_w << ' ' << init_los[0].sub_w << ' '
              << init_los[0].move_s << ' ' << init_los[0].def_s << ' ' << init_los[0].ult_s << std::endl;

    // 4) 读取最终生效的 6 人配装（los[0] 即为自己本局实际配装）
    Loadout los[6]{};
    for (int i = 0; i < 6; ++i) {
        std::cin >> los[i].body >> los[i].main_w >> los[i].sub_w
                 >> los[i].move_s >> los[i].def_s >> los[i].ult_s;
    }
    const Loadout my_lo = los[0];
    (void)my_lo;

    i64 t, left, my_sc, opp_sc, zone_prog, hp_tmr, sp_tmr;
    int zone_owner, hp_on, sp_on;
    size_t n_projs;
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
        for (size_t i = 0; i < n_projs; ++i) {
            std::cin >> projs[i].kind >> projs[i].team >> projs[i].x >> projs[i].y
                     >> projs[i].vx >> projs[i].vy >> projs[i].radius >> projs[i].target_slot;
        }
        (void)u; (void)projs;

        // 5) TODO: 根据 cfg / my_lo / u / projs 计算本刻决策，不同技能的参数含义见 RULES.md
        i64 act = ACT_NONE, a0 = 0, a1 = 0, a2 = 0, msg = 0;
        std::cout << act << ' ' << a0 << ' ' << a1 << ' ' << a2 << ' ' << msg << std::endl;
    }
    return 0;
}
