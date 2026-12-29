// HexArena 3v3：三席位统一程序。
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
#include <cmath>
#include <algorithm>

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

    // 初始阵容留一个近战前排，并为后续增量换装预留支援位。
    Loadout init_lo{BODY_LARGE, slot_in_team==0?WEP_BLADE:WEP_SNIPER, slot_in_team==0?WEP_BLADE:WEP_STAFF, MOVE_HASTE, slot_in_team==0?DEF_SHIELD:DEF_GROWTH, slot_in_team==0?ULT_PHANTOM:(slot_in_team==2?ULT_BLESS:ULT_LASER), true};
    std::cout << init_lo.body << ' ' << init_lo.main_w << ' ' << init_lo.sub_w << ' '
              << init_lo.move_s << ' ' << init_lo.def_s << ' ' << init_lo.ult_s << std::endl;

    // 2) 读取双方 6 人初始预设配装，输出队内换人沟通整数 (0..255)
    Loadout init_los[6]{};
    for (int i = 0; i < 6; ++i) {
        std::cin >> init_los[i].body >> init_los[i].main_w >> init_los[i].sub_w
                 >> init_los[i].move_s >> init_los[i].def_s >> init_los[i].ult_s;
    }
    int bladeCount=0;
    for(int i=3;i<6;i++) bladeCount+=init_los[i].main_w==WEP_BLADE;
    bool askBlade=slot_in_team==1 && round_idx>0 && prev_my_score<prev_opp_score && bladeCount>=2 && init_los[0].main_w!=WEP_BLADE && init_los[1].def_s==DEF_DEFLECT && init_los[1].ult_s==ULT_DEATH;
    i64 draft_msg = 0;
    std::cout << draft_msg << std::endl;

    // 根据对方重装近战数量选择阵容；每局只允许一个己方席位申请调整。
    i64 team_msgs[3]{};
    std::cin >> team_msgs[0] >> team_msgs[1] >> team_msgs[2];
    (void)team_msgs;
    int enemyHeavyBlade=0, enemySmall=0;
    for(int i=3;i<6;i++) {enemyHeavyBlade+=init_los[i].main_w==WEP_BLADE && init_los[i].body==BODY_LARGE; enemySmall+=init_los[i].body==BODY_SMALL;}
    bool tripleRanged=enemyHeavyBlade<2;
    Loadout desired=init_los[0];
    Loadout tank{BODY_LARGE,WEP_BLADE,WEP_BLADE,MOVE_HASTE,DEF_SHIELD,ULT_PHANTOM,true};
    Loadout sniper{BODY_LARGE,WEP_SNIPER,WEP_STAFF,MOVE_HASTE,DEF_GROWTH,enemySmall>=2?ULT_DEATH:ULT_LASER,true};
    if(slot_in_team==0) desired=tripleRanged?sniper:tank;
    if(askBlade) desired=tank;
    if(false && slot_in_team==1) {
        const Loadout& lead=init_los[1];
        if(!tripleRanged && lead.main_w==WEP_BLADE)
            desired=Loadout{BODY_LARGE,WEP_BLADE,WEP_BLADE,MOVE_HASTE,DEF_GROWTH,ULT_PHANTOM,true};
        if(tripleRanged && lead.main_w==WEP_SNIPER)
            desired=Loadout{BODY_LARGE,WEP_SNIPER,WEP_STAFF,MOVE_HASTE,DEF_GROWTH,ULT_LASER,true};
    }
    if(slot_in_team==2) desired.ult_s=ULT_BLESS;
    std::cout << desired.body << ' ' << desired.main_w << ' ' << desired.sub_w << ' '
              << desired.move_s << ' ' << desired.def_s << ' ' << desired.ult_s << std::endl;

    // 4) 读取最终生效的 6 人配装（los[0] 即为自己本局实际配装）
    Loadout los[6]{};
    for (int i = 0; i < 6; ++i) {
        std::cin >> los[i].body >> los[i].main_w >> los[i].sub_w
                 >> los[i].move_s >> los[i].def_s >> los[i].ult_s;
    }
    const Loadout my_lo = los[0];
    (void)my_lo;

    int enemySnipers=0,heavyBlades=0; for(int i=3;i<6;i++) {
        if(los[i].main_w==WEP_SNIPER) enemySnipers++;
        if(los[i].main_w==WEP_BLADE && los[i].body==BODY_LARGE) heavyBlades++;
    }
    NavGrid nav; nav.build(cfg);
    i64 lastx[6]{}, lasty[6]{}; bool lastvis[6]{}; double svx[6]{}, svy[6]{}; int oldtarget=-1; i64 dodgeUntil=-1, savedDodge=0;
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
        auto dist = [&](int i, int j) -> double { return std::hypot(double(u[i].x-u[j].x), double(u[i].y-u[j].y)); };
        auto zoneDist = [&](int i) -> double {return std::hypot(double(u[i].x-cfg.zone_x), double(u[i].y-cfg.zone_y));};
        double vx[6]{},vy[6]{};
        for(int i=0;i<6;i++) {
            if(u[i].visible && lastvis[i] && u[i].alive) {
                svx[i]=0.65*svx[i]+0.35*std::clamp(double(u[i].x-lastx[i]),-900.0,900.0);
                svy[i]=0.65*svy[i]+0.35*std::clamp(double(u[i].y-lasty[i]),-900.0,900.0);
                vx[i]=svx[i]; vy[i]=svy[i];
            }
            lastx[i]=u[i].x; lasty[i]=u[i].y; lastvis[i]=u[i].visible && u[i].alive;
        }
        i64 act=ACT_NONE,a0=0,a1=0,a2=0,msg=0;
        // 综合距离、占区威胁和生命值选敌；通过短期速度估计提前瞄准。
        int target=-1; double best=1e30;
        for(int i=3;i<6;i++) if(u[i].alive && u[i].visible && u[i].invuln_t<5) {
            double d=dist(0,i);
            double score=d + std::max(0.0,zoneDist(i)-18000)*0.65 + u[i].hp*0.8;
            if(i==oldtarget) score-=7000;
            if(NavGrid::segment_hits_wall(cfg,u[0].x,u[0].y,u[i].x,u[i].y,600)) score+=30000;
            if(d<13000) score-=12000;
            if(score<best) best=score,target=i;
        }
        oldtarget=target;
        double d= target>=0 ? dist(0,target) : 1e9;
        i64 aim=0;
        if(target>=0) {
            double lead=3+std::min(20.0,d/(my_lo.main_w==WEP_SNIPER?4500.0:2000.0));
            if(my_lo.main_w==WEP_SNIPER) lead*=0.5;
            if(my_lo.main_w==WEP_BLADE) lead=6;
            aim=atan2_mdeg(i64(u[target].y+vy[target]*lead-u[0].y),i64(u[target].x+vx[target]*lead-u[0].x));
        }
        bool line=target>=0 && !NavGrid::segment_hits_wall(cfg,u[0].x,u[0].y,u[target].x,u[target].y,600);
        int heal=-1; double need=0;
        for(int i=0;i<3;i++) if(u[i].alive && dist(0,i)<37500) {
            double missing=u[i].max_hp-u[i].hp;
            double v=missing+(u[i].hp<4000?2000:0)+(u[i].stun_t?400:0);
            if(missing>1000 && v>need) need=v,heal=i;
        }
        int bless=-1; double blessNeed=0;
        for(int i=0;i<3;i++) if(u[i].alive && dist(0,i)<57000 && u[i].ult_target_cd[3]==0 && u[i].bless_t==0) {
            double v=u[i].max_hp-u[i].hp + (u[i].hp<5000?6000:0) + (u[i].stun_t>5?2000:0);
            if(v>blessNeed) blessNeed=v,bless=i;
        }

        // 公开前摇提供狙击、激光和陷阱的预警。
        bool evade=false; i64 evadeDir=0; double strongest=0;
        for(int i=3;i<6;i++) if(u[i].alive && u[i].visible) {
            if(u[i].laser_t>0 || (u[i].windup_kind==6 && u[i].windup_t>0)) {
                i64 ang=u[i].laser_t>0?u[i].dir:u[i].windup_arg0;
                double ax=cos_mdeg(ang)/10000.0, ay=sin_mdeg(ang)/10000.0;
                double dx=u[0].x-u[i].x,dy=u[0].y-u[i].y;
                double along=dx*ax+dy*ay, side=-dx*ay+dy*ax;
                if(along>0 && along<140000 && std::abs(side)<7000 && (u[i].laser_t>0 || u[i].windup_t<18)) {
                    double danger=12000-std::abs(side);
                    if(danger>strongest){strongest=danger; evade=true; double sign=side>=0?1:-1; evadeDir=atan2_mdeg(i64(ax*sign*10000),i64(-ay*sign*10000));}
                }
            }
            if((u[i].windup_kind==3 || u[i].windup_kind==4) && u[i].windup_t>0 && u[i].windup_t<=(los[i].move_s==MOVE_STEALTH?5:7) && dist(0,i)<82000 && u[0].bless_t==0) {
                i64 ang=u[i].windup_arg0;
                double ax=cos_mdeg(ang)/10000.0, ay=sin_mdeg(ang)/10000.0;
                double dx=u[0].x-u[i].x,dy=u[0].y-u[i].y;
                double along=dx*ax+dy*ay, side=-dx*ay+dy*ax;
                if(along>0 && std::abs(side)<5000 && t>dodgeUntil) {
                    double sign=side>=0?1:-1;
                    savedDodge=atan2_mdeg(i64(ax*sign*10000),i64(-ay*sign*10000));
                    dodgeUntil=t+(los[i].move_s==MOVE_STEALTH?10:12);
                }
            }
            if(u[i].windup_kind==5 && u[i].windup_t>0 && u[i].windup_t<10 && u[0].unstop_t==0) {
                double dx=u[0].x-u[i].windup_arg0, dy=u[0].y-u[i].windup_arg1;
                double dd=std::hypot(dx,dy);
                if(dd<6500 && 8000-dd>strongest){strongest=8000-dd; evade=true; evadeDir=atan2_mdeg(i64(dy),i64(dx));}
            }
        }
        if(slot_in_team==1) {
        // Evaluate candidate movements against observed sniper projectiles after the input delay.
        bool missileThreat=false;
        double myrad=my_lo.body==BODY_LARGE?1500:(my_lo.body==BODY_MEDIUM?1000:600);
        for(const auto& p:projs) if(enemySnipers>=2 && p.team==1 && (p.kind==1 || p.kind==2)) {
            double dx=u[0].x-p.x,dy=u[0].y-p.y, vv=double(p.vx)*p.vx+double(p.vy)*p.vy;
            if(vv<1) continue;
            double tt=(dx*p.vx+dy*p.vy)/vv;
            double cross=std::abs(-dx*p.vy+dy*p.vx)/std::sqrt(vv);
            if(tt>=5 && tt<=20 && cross<myrad+p.radius+700) missileThreat=true;
        }
        if(missileThreat && !evade) {
            double unitSpeed=(my_lo.body==BODY_LARGE?400:(my_lo.body==BODY_MEDIUM?500:750));
            if(u[0].haste_t>3 || u[0].spawn_haste_t>3) unitSpeed*=1.5;
            if(u[0].slow_t>3) unitSpeed*=0.8;
            double bestRisk=1e30; i64 bestDir=0;
            for(int k=0;k<16;k++) {
                i64 ad=k*22500; double mx=unitSpeed*cos_mdeg(ad)/10000.0,my=unitSpeed*sin_mdeg(ad)/10000.0;
                double ex=u[0].x+mx*10,ey=u[0].y+my*10;
                double z=std::hypot(ex-cfg.zone_x,ey-cfg.zone_y);
                double risk=std::max(0.0,z-14000)*5.0 + z*0.03;
                if(NavGrid::segment_hits_obstacle(cfg,u[0].x,u[0].y,i64(ex),i64(ey),i64(myrad),true)) risk+=2000000;
                for(const auto& p:projs) if(p.team==1 && (p.kind==1 || p.kind==2)) {
                    double rx=p.x+3.0*p.vx-u[0].x,ry=p.y+3.0*p.vy-u[0].y;
                    double vx=p.vx-mx,vy=p.vy-my, vv=vx*vx+vy*vy; if(vv<1) continue;
                    double dt=std::clamp(-(rx*vx+ry*vy)/vv,0.0,17.0);
                    double px=rx+vx*dt,py=ry+vy*dt,dd=std::hypot(px,py), reach=myrad+p.radius+600;
                    if(dd<reach) {
                        i64 bx=i64(p.x+p.vx*(dt+3)),by=i64(p.y+p.vy*(dt+3));
                        if(!NavGrid::segment_hits_wall(cfg,p.x,p.y,bx,by,p.radius)) risk+=1000000+(reach-dd)*100;
                    }
                }
                if(risk<bestRisk){bestRisk=risk;bestDir=ad;}
            }
            evade=true;evadeDir=bestDir;
        }
        } else {
        // A launched projectile has a fixed trajectory; react only when it is likely to intersect us.
        double projUrgency=1e9; i64 projDir=0;
        for(const auto& p:projs) if(enemySnipers>=2 && p.team==1 && (p.kind==1 || p.kind==2)) {
            double dx=u[0].x-p.x,dy=u[0].y-p.y, vx0=p.vx,vy0=p.vy;
            double vv=vx0*vx0+vy0*vy0; if(vv<1) continue;
            double tt=(dx*vx0+dy*vy0)/vv;
            if(tt<5 || tt>20) continue;
            double speed=std::sqrt(vv), side=(-dx*vy0+dy*vx0)/speed;
            double myrad=my_lo.body==BODY_LARGE?1500:(my_lo.body==BODY_MEDIUM?1000:600);
            if(std::abs(side)>myrad+p.radius+700) continue;
            double futureSide=side+(-svx[0]*vy0+svy[0]*vx0)/speed*tt*0.5;
            if(std::abs(futureSide)>myrad+p.radius+1400) continue;
            double sign=side>200?1:(side< -200?-1:(slot_in_team%2?1:-1));
            if(tt<projUrgency) {projUrgency=tt;projDir=atan2_mdeg(i64(vx0*sign),i64(-vy0*sign));}
        }
        if(!evade && projUrgency<1e8) {evade=true;evadeDir=projDir;}
        }
        if(t<=dodgeUntil && !evade) { evade=true; evadeDir=savedDodge; }
        int deathTarget=-1; double deathBest=1e30;
        if(my_lo.ult_s==ULT_DEATH && u[0].sp>=10000) for(int i=3;i<6;i++) if(u[i].alive && u[i].visible && u[i].invuln_t<5 && u[i].bless_t==0 && u[i].ult_target_cd[1]==0 && dist(0,i)<74000 && u[i].hp+u[i].shield<12800 && u[i].hp>2500) {
            double v=dist(0,i)+u[i].hp*0.3-u[i].bounty*300.0;
            if(los[i].move_s==MOVE_STEALTH) v+=15000;
            if(v<deathBest) deathBest=v,deathTarget=i;
        }
        bool combat=d<55000;
        if(!u[0].alive) {}
        else if(evade && u[0].bless_t==0 && u[0].laser_t==0) { act=ACT_MOVE; a0=evadeDir; a1=1000; }
        else if(u[0].laser_t>0 && target>=0) { act=ACT_ULT; a0=aim; }
        else if(my_lo.main_w==WEP_SNIPER && (u[0].double_fire_cd>0 || (u[0].windup_kind==3 && u[0].windup_t<=4)) && target>=0) { act=ACT_PRIMARY; a0=aim; }
        else if(u[0].windup_t>0) {
            if(u[0].windup_kind>=1 && u[0].windup_kind<=4 && target>=0) {
                act=(u[0].windup_kind==1 || u[0].windup_kind==3)?ACT_PRIMARY:ACT_SECONDARY; a0=aim;
            }
        } else if(my_lo.ult_s==ULT_PHANTOM && u[0].sp>=10000 && target>=0 && d<55000 && u[target].ult_target_cd[2]==0 && u[target].unstop_t==0) { act=ACT_ULT; a0=target; }
        else if(my_lo.ult_s==ULT_DEATH && u[0].sp>=10000 && deathTarget>=0) { act=ACT_ULT; a0=deathTarget; }
        else if(my_lo.ult_s==ULT_LASER && u[0].sp>=10000 && target>=0 && d<42000 && d>6000 && line) { act=ACT_ULT; a0=aim; }
        else if(my_lo.ult_s==ULT_BLESS && u[0].sp>=10000 && bless>=0 && blessNeed>7500 && combat) {
            act=ACT_ULT; a0=bless;
        } else if(my_lo.def_s==DEF_SHIELD && u[0].cd_def<=3 && u[0].shield_t<10 && u[0].hp<u[0].max_hp-2000 && d<23000) {
            act=ACT_DEF_SKILL; a0=0;
        } else if(my_lo.def_s==DEF_DEFLECT && u[0].cd_def<=3 && target>=0 && d<12000 && los[target].main_w==WEP_BLADE) {
            act=ACT_DEF_SKILL; a0=aim;
        } else if(my_lo.def_s==DEF_GROWTH && u[0].cd_def<=3 && u[0].hp<u[0].max_hp-3500 && (combat || u[0].hp<u[0].max_hp-6500)) {
            act=ACT_DEF_SKILL;
        } else if(heal>=0 && ((my_lo.main_w==WEP_STAFF && u[0].cd_main<=3) || (my_lo.sub_w==WEP_STAFF && u[0].cd_sub<=3)) && u[0].cd_gcd<=3 && (need>2000 || (need>1300 && d>18000))) {
            act=my_lo.main_w==WEP_STAFF?ACT_PRIMARY:ACT_SECONDARY; a0=heal;
        } else if(target>=0 && my_lo.main_w==WEP_BLADE && d<11000 && u[0].cd_skill<=3 && u[0].empower_blade_t<4 && u[0].cd_main<12) {
            act=ACT_SKILL;
        } else if(target>=0 && my_lo.main_w==WEP_ENERGY && d<48000 && u[0].cd_skill<=3 && u[0].overload_t<4) {
            act=ACT_SKILL;
        } else if(target>=0 && my_lo.main_w==WEP_SNIPER && d<75000 && u[0].cd_skill<=3 && u[0].double_ready_t<4 && u[0].cd_main<10) {
            act=ACT_SKILL;
        } else if(target>=0 && line && u[0].cd_main<=3 && u[0].cd_gcd<=3 && ((my_lo.main_w==WEP_BLADE && d<8500) || (my_lo.main_w==WEP_ENERGY && d<47000) || (my_lo.main_w==WEP_SNIPER && d<72000))) {
            act=ACT_PRIMARY; a0=aim;
        } else if(target>=0 && line && u[0].cd_sub<=3 && u[0].cd_gcd<=3 && ((my_lo.sub_w==WEP_BLADE && d<8500) || (my_lo.sub_w==WEP_ENERGY && d<47000) || (my_lo.sub_w==WEP_SNIPER && d<72000))) {
            act=ACT_SECONDARY; a0=aim;
        } else {
            double tx=cfg.zone_x+(slot_in_team-1)*2400,ty=cfg.zone_y-1500;
            if(enemySnipers>=2 && my_lo.main_w==WEP_SNIPER) {tx=cfg.zone_x+(slot_in_team-1)*10000; ty=cfg.zone_y+(slot_in_team==1?-2500:-6000);}
            if(enemySnipers==0 && heavyBlades<2 && target>=0 && my_lo.main_w==WEP_SNIPER && zoneDist(0)<17000 && d<50000 && d>1) {
                double dx=(u[0].x-u[target].x)/d,dy=(u[0].y-u[target].y)/d;
                double sign=((t/30+slot_in_team)%2 ? 1.0 : -1.0);
                double retreat=d<14000?0.8:0.0;
                tx=u[0].x+7000*(-dy*sign+dx*retreat); ty=u[0].y+7000*(dx*sign+dy*retreat);
                double dz=std::hypot(tx-cfg.zone_x,ty-cfg.zone_y);
                if(dz>14000) {tx=cfg.zone_x+(tx-cfg.zone_x)*14000/dz;ty=cfg.zone_y+(ty-cfg.zone_y)*14000/dz;}
            }
            if(target>=0 && my_lo.main_w==WEP_BLADE && zoneDist(target)<24000) {
                tx=u[target].x+vx[target]*3; ty=u[target].y+vy[target]*3;
                double dz=std::hypot(tx-cfg.zone_x,ty-cfg.zone_y);
                if(dz>14500) {tx=cfg.zone_x+(tx-cfg.zone_x)*14500/dz;ty=cfg.zone_y+(ty-cfg.zone_y)*14500/dz;}
            }
            if(my_lo.main_w==WEP_STAFF && target>=0 && d<8500 && zoneDist(0)<14000) {
                tx=cfg.zone_x+(u[0].x-u[target].x)*0.7; ty=cfg.zone_y+(u[0].y-u[target].y)*0.7;
                double dz=std::hypot(tx-cfg.zone_x,ty-cfg.zone_y); if(dz>12000){tx=cfg.zone_x+(tx-cfg.zone_x)*12000/dz;ty=cfg.zone_y+(ty-cfg.zone_y)*12000/dz;}
            }
            // If the intended position lies in a wall, shift within the capture zone.
            i64 radius=my_lo.body==BODY_LARGE?1500:my_lo.body==BODY_MEDIUM?1000:600;
            if(NavGrid::segment_hits_obstacle(cfg,i64(tx),i64(ty),i64(tx),i64(ty),radius,true)) {
                double bestPos=1e30;
                for(int k=0;k<16;k++) {
                    i64 a=k*22500;
                    i64 px=cfg.zone_x+cos_mdeg(a)*9500/TRIG_SCALE;
                    i64 py=cfg.zone_y+sin_mdeg(a)*9500/TRIG_SCALE;
                    if(NavGrid::segment_hits_obstacle(cfg,px,py,px,py,radius,true)) continue;
                    double v=std::hypot(double(px-u[0].x),double(py-u[0].y));
                    if(py>cfg.zone_y) v+=5000;
                    if(target>=0 && NavGrid::segment_hits_wall(cfg,px,py,u[target].x,u[target].y,600)) v+=25000;
                    if(v<bestPos){bestPos=v;tx=px;ty=py;}
                }
            }
            double travel=std::hypot(tx-u[0].x,ty-u[0].y);
            if(travel>1800) {
                i64 dir=nav.find_next_dir(cfg,u[0].x,u[0].y,i64(tx),i64(ty),my_lo.body==BODY_LARGE?1500:my_lo.body==BODY_MEDIUM?1000:600,true);
                if(my_lo.move_s==MOVE_HASTE && u[0].cd_move<=3 && u[0].spawn_haste_t<5 && travel>18000 && d>16000) act=ACT_MOVE_SKILL;
                else {act=ACT_MOVE; a0=dir; a1=1000;}
            }
        }
        std::cout << act << ' ' << a0 << ' ' << a1 << ' ' << a2 << ' ' << msg << std::endl;
    }
    return 0;
}

