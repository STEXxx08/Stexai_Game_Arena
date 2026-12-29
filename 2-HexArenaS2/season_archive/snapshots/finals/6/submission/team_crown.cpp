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
#include <cmath>
#include <algorithm>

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
constexpr bool USE_TURRET_AI = true;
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

    i64 sx[3]{}, sy[3]{};
    for(size_t j=0;j<map_ext.size();++j) {
        std::istringstream ls(map_ext[j]); std::string tag; ls>>tag;
        if(tag=="LAKE") { i64 a,b,c; cfg.lake.on=true; ls>>cfg.lake.cx>>cfg.lake.cy>>cfg.lake.inner>>cfg.lake.outer>>cfg.lake.bridge_half>>a>>b>>c; cfg.lake.bridges(a,b,c); }
        if(tag=="GRASS") { int n;ls>>n;for(int k=0;k<n && j+1<map_ext.size();k++){LakeGrass g{};std::istringstream q(map_ext[++j]);q>>g.x>>g.y>>g.rx>>g.ry;cfg.lake.grass.push_back(g);} }
        if(tag=="SITES") { int n; ls>>n; for(int k=0;k<n && j+1<map_ext.size();++k) { int id,kind; std::istringstream q(map_ext[++j]); q>>id; if(id>=0&&id<3) q>>sx[id]>>sy[id]>>kind; } }
    }
    NavGrid nav; nav.build(cfg);
    Loadout init_lo{BODY_MEDIUM, WEP_BLADE, WEP_BLADE, MOVE_HASTE, DEF_SHIELD, ULT_PHANTOM, true};
    if(mode=="crown" && slot_in_team==1) init_lo={BODY_MEDIUM,WEP_BLADE,WEP_STAFF,MOVE_HASTE,DEF_GROWTH,ULT_BLESS,true};
    if(mode=="payload" && slot_in_team==1) init_lo={BODY_MEDIUM,WEP_ENERGY,WEP_STAFF,MOVE_HASTE,DEF_GROWTH,ULT_DEATH,true};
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

    i64 px[6]{}, py[6]{}; bool have_prev=false;
    i64 cached_dir=0, last_nav=-100, last_tx=0, last_ty=0; int last_act=-100; int blocked_ticks=0; i64 unstick_until=-1,unstick_dir=0;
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

        int me=(mode=="crown"?abs_slot:0); auto &self=u[me];
        i64 ox=0,oy=0,progress=0; int holder=-1, boost=0; i64 bx=0,by=0;
        int site_hp[3]={0,0,0},site_owner[3]={-1,-1,-1}; i64 site_ready[3]={};
        int mortar_state=0; i64 mortar_x=0,mortar_y=0,mortar_radius=0;
        for(const auto& line:ext) {
            std::istringstream q(line); std::string tag; q>>tag;
            if(tag=="CROWN") q>>ox>>oy>>holder;
            else if(tag=="CART") {i64 body,rad; q>>ox>>oy>>body>>rad>>progress;}
            else if(tag=="SITE") {int id,kind; i64 hp,ready; int owner; q>>id>>kind>>hp>>ready>>owner; if(id>=0&&id<3)site_hp[id]=int(hp),site_ready[id]=ready,site_owner[id]=owner;}
            else if(tag=="BOOST") {i64 timer; q>>boost>>timer>>bx>>by;}
            else if(tag=="MORTAR") {i64 hp,cd; int own; q>>mortar_state>>hp>>cd>>own>>mortar_x>>mortar_y>>mortar_radius;}
        }
        i64 vx[6]{},vy[6]{};
        for(int i=0;i<6;++i){if(have_prev && u[i].visible && u[i].alive) {vx[i]=iclamp(u[i].x-px[i],-1000,1000);vy[i]=iclamp(u[i].y-py[i],-1000,1000);} px[i]=u[i].x;py[i]=u[i].y;}
        have_prev=true;
        auto distance=[](i64 x,i64 y){return (i64)std::sqrt(double(x)*x+double(y)*y);};
        int target=-1; i64 best=99999999;
        for(int i=0;i<6;i++) if(i!=me && u[i].alive && u[i].visible && (mode=="crown"?u[i].team!=team_idx:i>=3)) {
            i64 d=distance(u[i].x-self.x,u[i].y-self.y);
            if(mode=="crown" && holder==i) d-=5000;
            if(mode=="crown" && u[me^1].alive && u[me^1].msg==i+1 && d<25000)d-=2000;
            if(d<best)best=d,target=i;
        }
        i64 tx=ox,ty=oy; int action=1; i64 a0=0,a1=1000,a2=0;
        bool enemy=target>=0; i64 dist=enemy?distance(u[target].x-self.x,u[target].y-self.y):999999;
        i64 ex=enemy?u[target].x+vx[target]*5:0,ey=enemy?u[target].y+vy[target]*5:0;
        i64 aim=enemy?atan2_mdeg(ey-self.y,ex-self.x):0;
        bool clear_shot=enemy && !NavGrid::segment_hits_wall(cfg,self.x,self.y,ex,ey,300);
        bool blade=los[me].main_w==WEP_BLADE;
        // Navigate to inactive first turret before taking defensive positions.
        int tower=-1;
        if(mode=="payload" && team_idx==1){
            if(site_owner[0]<0 && site_hp[0]>0) tower=0;
            else if(site_owner[1]<0 && site_hp[1]>0 && progress>650) tower=1;
            if(tower>=0){tx=sx[tower];ty=sy[tower];}
        }
        if(mode=="crown" && holder>=0 && u[holder].team==team_idx){
            if(holder==me){
                tx=self.x;ty=self.y;
                if(enemy && dist<40000){
                    double bs=-1e30;
                    for(int j=0;j<16;j++){
                        double a=j*6.283185307179586/16;
                        i64 cx=self.x+i64(18000*std::cos(a)),cy=self.y+i64(18000*std::sin(a));
                        if(!NavGrid::inside_hex(cfg,cx,cy,3000) || cfg.lake.wet(cx,cy,1200) || NavGrid::segment_hits_obstacle(cfg,self.x,self.y,cx,cy,1200,true))continue;
                        double v=0;
                        for(int k=0;k<6;k++)if(u[k].visible&&u[k].alive&&u[k].team!=team_idx){
                            i64 d=distance(cx-u[k].x,cy-u[k].y);v+=std::min<i64>(d,45000);
                        }
                        int mate=me^1; if(u[mate].alive) v-=distance(cx-u[mate].x,cy-u[mate].y)*0.25;
                        if(v>bs){bs=v;tx=cx;ty=cy;}
                    }
                }
            }else {tx=u[holder].x;ty=u[holder].y;}
        }
        if(mode=="crown" && boost && holder!=me && distance(bx-self.x,by-self.y)<16000){tx=bx;ty=by;}
        if(enemy && dist<25000 && (mode=="crown"?holder!=me:true) && (tower<0 || dist<11000)) {tx=u[target].x;ty=u[target].y;}
        // Take an empty grass patch as a refuge when carrying safely.
        if(mode=="crown" && holder==me && cfg.lake.bush(self.x,self.y)<0 && (!enemy || dist>45000) && t<2700){
            double best_hide=1e30;
            for(const auto &g:cfg.lake.grass){
                double cost=distance(g.x-self.x,g.y-self.y);
                for(int i=0;i<6;i++)if(u[i].alive&&u[i].visible&&u[i].team!=team_idx){i64 d=distance(g.x-u[i].x,g.y-u[i].y);if(d<30000)cost+=(30000-d)*1.3;}
                if(cost<best_hide){best_hide=cost;tx=g.x;ty=g.y;}
            }
        }
        i64 dd=distance(tx-self.x,ty-self.y);
        if(t-last_nav>=8 || distance(tx-last_tx,ty-last_ty)>7000){cached_dir=nav.find_next_dir(cfg,self.x,self.y,tx,ty,800,true);last_nav=t;last_tx=tx;last_ty=ty;}
        a0=cached_dir;
        if(dd<1500){action=0;a0=a1=0;}
        if(self.cd_move<=3 && self.spawn_haste_t<=3 && self.haste_t==0 && dd>14000 && t-last_act>8){action=5;a0=0;a1=0;last_act=int(t);}
        if(self.cd_def<=3 && self.hp>0 && ((enemy && dist<17500) || self.hp<self.max_hp*75/100) && t-last_act>8){action=6;a0=me;a1=0;last_act=int(t);}
        int heal=me; i64 need=0;
        for(int i=0;i<6;i++) if(u[i].alive && u[i].visible && u[i].team==team_idx && u[i].max_hp>0 && distance(u[i].x-self.x,u[i].y-self.y)<38000){
            i64 n=u[i].max_hp-u[i].hp; if(n>need){need=n;heal=i;}
        }
        if(los[me].sub_w==WEP_STAFF && self.cd_sub<=3 && self.cd_gcd<=3 && need>1300 && self.hp>0 && (dist>7500 || self.cd_main>8) && t-last_act>8){action=3;a0=heal;a1=0;last_act=int(t);}
        if(los[me].ult_s==ULT_BLESS && self.sp>=10000 && need>2500 && u[heal].ult_target_cd[ULT_BLESS]==0 && t-last_act>8){action=7;a0=heal;a1=0;last_act=int(t);}
        if(los[me].ult_s!=ULT_BLESS && enemy && self.sp>=10000 && dist<55000 && u[target].ult_target_cd[los[me].ult_s]==0 && t-last_act>8){action=7;a0=target;a1=0;last_act=int(t);}
        if(blade && self.windup_t>0 && (self.windup_kind==1||self.windup_kind==2)){action=self.windup_kind==2?3:2;a0=aim;a1=1000;}
        else if(enemy && blade && dist<10000 && self.cd_main<=3 && self.cd_gcd<=3 && t-last_act>6){action=2;a0=aim;a1=1000;last_act=int(t);}
        else if(enemy && blade && los[me].sub_w==WEP_BLADE && dist<10000 && self.cd_sub<=3 && self.cd_gcd<=3 && t-last_act>6){action=3;a0=aim;a1=1000;last_act=int(t);}
        else if(enemy && blade && dist<23000 && self.cd_skill<=3 && self.empower_blade_t==0 && t-last_act>8){action=4;a0=a1=0;last_act=int(t);}
        else if(enemy && !blade && dist<47000 && clear_shot && self.cd_main<=3 && self.cd_gcd<=3 && t-last_act>8){action=2;a0=aim;a1=0;last_act=int(t);}
        else if(enemy && !blade && dist<48000 && self.cd_skill<=3 && self.overload_t==0 && t-last_act>8){action=4;a0=a1=0;last_act=int(t);}
        if(tower>=0 && distance(sx[tower]-self.x,sy[tower]-self.y)<5200 && site_owner[tower]<0 && site_hp[tower]>0 && (dist>10000 || t<200)){action=9;a0=tower;a1=a2=0;}
        // Evade visible hostile projectiles using the velocity of both objects.
        if(self.alive && !self.stun_t && !self.invuln_t){
            double myvx=vx[me],myvy=vy[me],radius=los[me].body==BODY_LARGE?1500:los[me].body==BODY_MEDIUM?1000:600;
            double threat=1e9;
            for(const auto &p:projs){
                if((mode=="crown"?p.team==team_idx:p.team==0) || p.kind==3)continue;
                for(int dt=3;dt<=14;dt++){
                    double x=(p.x+p.vx*dt)-(self.x+myvx*dt),y=(p.y+p.vy*dt)-(self.y+myvy*dt);
                    double m=std::hypot(x,y)-(p.radius+radius+250);
                    if(m<threat)threat=m;
                }
            }
            if(threat<0 && self.hp<self.max_hp/2 && action!=2 && action!=3 && action!=7 && self.windup_t==0){
                double best_score=-1e30; i64 best_dir=0; bool found=false;
                double speed=los[me].body==BODY_LARGE?400:los[me].body==BODY_MEDIUM?500:750;
                if(self.haste_t>0||self.spawn_haste_t>0)speed*=1.5;
                if(self.slow_t>0)speed*=0.8;
                for(int k=0;k<16;k++){
                    double ang=k*6.283185307179586/16,dx=std::cos(ang)*speed,dy=std::sin(ang)*speed;
                    i64 nx=self.x+i64(dx*8),ny=self.y+i64(dy*8);
                    if(!NavGrid::inside_hex(cfg,nx,ny,1200)||NavGrid::segment_hits_obstacle(cfg,self.x,self.y,nx,ny,800,true))continue;
                    double margin=1e9;
                    for(const auto &p:projs){
                        if((mode=="crown"?p.team==team_idx:p.team==0) || p.kind==3)continue;
                        for(int dt=4;dt<=14;dt++){
                            double x=p.x+p.vx*dt-(self.x+myvx*3+dx*(dt-3));
                            double y=p.y+p.vy*dt-(self.y+myvy*3+dy*(dt-3));
                            margin=std::min(margin,std::hypot(x,y)-(p.radius+radius+250));
                        }
                    }
                    double progress=(dx*(tx-self.x)+dy*(ty-self.y))/std::max(1.0,std::hypot(double(tx-self.x),double(ty-self.y)));
                    double score=std::min(5000.0,margin)+progress*0.3;
                    if(score>best_score){best_score=score;best_dir=norm_mdeg(i64(ang*180000/3.141592653589793));found=true;}
                }
                if(found && best_score>threat+500){action=1;a0=best_dir;a1=1000;a2=0;}
            }
        }
        // If both teammates press into one another, sidestep away from the
        // contact point for several ticks instead of persisting at zero speed.
        int mate=me^1;
        i64 teammate_dist=(mode=="crown" && u[mate].alive)?distance(self.x-u[mate].x,self.y-u[mate].y):999999;
        if(self.alive && action==1 && dd>6000 && teammate_dist<3500 && !self.stun_t && !self.windup_t && !self.recovery_t && distance(vx[me],vy[me])<120)blocked_ticks++;
        else blocked_ticks=0;
        if(blocked_ticks>=7 && (!enemy || dist>12000)){
            i64 rx=self.x-u[mate].x,ry=self.y-u[mate].y;
            i64 gx=cos_mdeg(cached_dir),gy=sin_mdeg(cached_dir);
            i64 side=(-gy*rx+gx*ry)>=0?1:-1;
            i64 ox=side*(-gy)+rx*4000/std::max<i64>(1,teammate_dist);
            i64 oy=side*gx+ry*4000/std::max<i64>(1,teammate_dist);
            unstick_dir=atan2_mdeg(oy,ox);unstick_until=t+12;blocked_ticks=0;
        }
        if(t<=unstick_until && self.alive && (!enemy || dist>12000)){
            i64 nx=self.x+cos_mdeg(unstick_dir)*3/10,ny=self.y+sin_mdeg(unstick_dir)*3/10;
            if(NavGrid::inside_hex(cfg,nx,ny,1000) && !NavGrid::segment_hits_obstacle(cfg,self.x,self.y,nx,ny,800,true)){action=1;a0=unstick_dir;a1=1000;a2=0;}
        }
        int focus_msg=(self.alive && target>=0 && dist<45000 && !u[target].invuln_t)?target+1:0;
        std::cout<<action<<' '<<a0<<' '<<a1<<' '<<a2<<' '<<focus_msg<<"\n"<<std::flush;
    }
    return 0;
}
