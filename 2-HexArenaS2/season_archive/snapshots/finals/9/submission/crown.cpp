// HexArena S2 unified single-file entry (payload / crown)
#include "hexarena.hpp"
#include <bits/stdc++.h>
using namespace hexarena;

static std::string next_line() {
    std::string ln;
    while (std::getline(std::cin, ln)) {
        if (!ln.empty() && ln.back() == '\r') ln.pop_back();
        if (!ln.empty()) return ln;
    }
    return {};
}
struct A { i64 k=0,a0=0,a1=0,a2=0,msg=0; };
static void emit(const A& a) {
    std::cout << a.k << ' ' << a.a0 << ' ' << a.a1 << ' ' << a.a2 << ' ' << a.msg << '\n' << std::flush;
}
static inline i64 sq(i64 x){return x*x;}
static inline i64 d2(i64 ax,i64 ay,i64 bx,i64 by){i64 dx=ax-bx,dy=ay-by;return dx*dx+dy*dy;}
static inline int dirto(i64 dx,i64 dy){return int(norm_mdeg(atan2_mdeg(dy,dx)));}
static inline i64 addiff(i64 a,i64 b){return iabs(angle_diff_mdeg(a,b));}

// ---------------- global context ----------------
static std::string MODE;
static Config CFG;
static NavGrid NAV;
static int TEAM=0,SIT=0,ABSS=0,COORD=0,SELF=0,MYTEAM=0;
static Loadout LO[6];
static i64 T=0,LEFT=0;
static std::vector<i64> SCORES;
static UnitObs U[6];
static std::vector<ProjObs> PROJ;
static i64 STEP=3000;

// payload ext
static i64 CX=0,CY=0,CART_BODY=3700,CART_R=15500,CPROG=0,CBEST=0,CFIN=-1,CSLOW=0;
static i64 SHP[3]={0,0,0}, SRDY[3]={0,0,0}, SOWN[3]={-1,-1,-1};
static i64 SX[3]={0,0,0}, SY[3]={0,0,0};
static i64 MTX=0,MTY=0;
static std::vector<std::array<i64,2>> TRACK;
static std::vector<std::array<i64,5>> LEDGES;
struct NT { i64 tick,phase,x,y,rad,who; };
static std::vector<NT> NOTICES;
struct WZ { i64 x,y,impact; };
static std::vector<WZ> WARNS;
// crown ext
static i64 CRX=0,CRY=0,HOLD[3]={0,0,0};
static int HOLDER=-1,MSTATE=0;
static i64 MHP=0,MCD=0,MOWN=-1,MMX=0,MMY=0,MMR=0;
static bool BOOST_ON=false; static i64 BOOST_X=0,BOOST_Y=0,BOOST_TMR=0;
static i64 CRPX=0,CRPY=0; static int CRMOV=0;
static i64 PHOLD[3]={0,0,0}; static int HIDDEN_TEAM=-1,HIDDEN_CNT=0;
// history
static i64 HX[6][8]={{0}},HY[6][8]={{0}};
static int HN=0;
static i64 PCX=0,PCY=0; static bool HAVE_PC=false;
static i64 PREVT=-1;
static i64 GOALX=0,GOALY=0;
static int LAST_TGT=-1;

static bool is_crown(){return MODE=="crown";}
static int bodyrad(int slot){
    int b = LO[slot].body;
    return b==0?1500:b==1?1000:600;
}
static int myslot(){return is_crown()?ABSS:0;}
static int mytarget0(){return is_crown()?ABSS:0;} // for self-targeting skills in crown
static bool enemy_of(int i){return U[i].team!=MYTEAM && U[i].team>=0;}
static bool friendly(int i){return U[i].team==MYTEAM;}

static bool shot_clear(i64 x0,i64 y0,i64 x1,i64 y1,i64 rad){
    if(NavGrid::segment_hits_wall(CFG,x0,y0,x1,y1,rad))return false;
    if(NavGrid::segment_hits_proj_barrier(CFG,x0,y0,x1,y1,rad))return false;
    return true;
}
static A move_to(i64 tx,i64 ty,int sp=1000){
    const UnitObs& me=U[SELF];
    i64 rad=bodyrad(SELF);
    int d=int(NAV.find_next_dir(CFG,me.x,me.y,tx,ty,rad,true));
    return A{1,d,sp,0,0};
}
// velocity estimate in units/tick
static void vel(int s,i64& vx,i64& vy){
    vx=vy=0;
    if(HN<3)return;
    i64 dx=U[s].x-HX[s][3],dy=U[s].y-HY[s][3];
    vx=dx/3; vy=dy/3;
    if(iabs(vx)>1200)vx=0;
    if(iabs(vy)>1200)vy=0;
}
static void predict(int s,i64 lead,i64& px,i64& py){
    i64 vx,vy;vel(s,vx,vy);
    px=U[s].x+vx*lead; py=U[s].y+vy*lead;
}
static bool ivalid(int s){return U[s].alive&&U[s].hp>0&&U[s].visible;}

// ---------------- turret AI ----------------
static bool TURRET_ON=false;
static i64 TPX[3]={0,0,0},TPY[3]={0,0,0}; static bool THAVE=false;
static int decide_turret(const turret::Observation& o){
    if(!TURRET_ON)return turret::HOLD;
    i64 best=1LL<<60; int bi=-1; i64 px=0,py=0;
    for(int i=0;i<3;++i){
        const auto& u=o.units[i];
        if(!u.visible||u.spawn||u.invulnerable||u.hp<=0)continue;
        i64 dx=u.x-o.x,dy=u.y-o.y,dd=dx*dx+dy*dy;
        if(dd>65000LL*65000LL)continue;
        i64 vx=0,vy=0;
        if(THAVE){vx=u.x-TPX[i];vy=u.y-TPY[i];if(iabs(vx)>1200)vx=0;if(iabs(vy)>1200)vy=0;}
        i64 d=isqrt(dd);
        i64 sp=(o.burst==3)?3000:2000;
        i64 lead=imax(0,d/sp);
        i64 qx=u.x+vx*lead,qy=u.y+vy*lead;
        i64 score=dd - (u.hp<3000?200000000LL:0);
        if(score<best){best=score;bi=i;px=qx;py=qy;}
    }
    for(int i=0;i<3;++i){TPX[i]=o.units[i].x;TPY[i]=o.units[i].y;}
    THAVE=true;
    if(bi<0)return turret::HOLD;
    i64 dx=px-o.x,dy=py-o.y;
    // avoid shooting into walls
    for(const auto& w:o.walls){
        if(NavGrid::segment_hits_rect(o.x,o.y,px,py,w[0]-400,w[1]-400,w[2]+400,w[3]+400))return turret::HOLD;
    }
    return int(norm_mdeg(atan2_mdeg(dy,dx)));
}

// ---------------- handshake ----------------
static void parse_map_ext(const std::vector<std::string>& e){
    size_t i=0;
    std::vector<std::array<i64,2>> track;
    while(i<e.size()){
        std::istringstream s(e[i]); std::string w; s>>w;
        if(w=="VARIANT"){i64 v,m,tm;s>>v>>m>>tm;CFG.payload.enabled=true;CFG.payload.v3=true;CFG.payload.variant=int(v);CFG.payload.mirror=(m!=0);CFG.payload.use_mortar=(v!=15&&v!=16);CFG.payload.use_guns=(v!=16);}
        else if(w=="ITEM_POS"){i64 a,b,c,d;s>>a>>b>>c>>d;CFG.hp_item_x=a;CFG.hp_item_y=b;CFG.sp_item_x=c;CFG.sp_item_y=d;}
        else if(w=="TRACK"){
            size_t n=0;s>>n;CFG.payload.track.clear();
            for(size_t k=0;k<n&&i+1<e.size();++k){++i;std::istringstream r(e[i]);std::array<i64,2> q{};r>>q[0]>>q[1];CFG.payload.track.push_back(q);TRACK.push_back(q);}
        }
        else if(w=="LEDGE"){
            size_t n=0;s>>n;
            for(size_t k=0;k<n&&i+1<e.size();++k){++i;std::istringstream r(e[i]);std::array<i64,5> q{};r>>q[0]>>q[1]>>q[2]>>q[3]>>q[4];CFG.payload.ledges.push_back(q);LEDGES.push_back(q);}
        }
        else if(w=="SITES"){
            size_t n=0;s>>n;
            for(size_t k=0;k<n&&i+1<e.size();++k){++i;std::istringstream r(e[i]);i64 id=0,x=0,y=0,kind=0;r>>id>>x>>y>>kind;
                if(id>=0&&id<3){SX[id]=x;SY[id]=y;if(id<2){if(CFG.payload.towers.size()<=size_t(id))CFG.payload.towers.resize(id+1);CFG.payload.towers[id]={x,y};}else{CFG.payload.mortar={x,y};MTX=x;MTY=y;}}
            }
        }
        else if(w=="MORTAR_SPEC"){}
        else if(w=="LAKE"){
            i64 cx,cy,inner,outer,bh,a0,a1,a2;s>>cx>>cy>>inner>>outer>>bh>>a0>>a1>>a2;
            CFG.lake.on=true;CFG.lake.cx=cx;CFG.lake.cy=cy;CFG.lake.inner=inner;CFG.lake.outer=outer;CFG.lake.bridge_half=bh;
            CFG.lake.bridges(a0,a1,a2);CFG.crown=true;
        }
        else if(w=="GATES"){
            size_t n=0;s>>n;CFG.crown_gates.clear();
            for(size_t k=0;k<n&&i+1<e.size();++k){++i;std::istringstream r(e[i]);i64 x,y,rr,po;r>>x>>y>>rr>>po;CFG.crown_gates.push_back({x,y,rr,po!=0});}
        }
        else if(w=="GRASS"){
            size_t n=0;s>>n;CFG.lake.grass.clear();
            for(size_t k=0;k<n&&i+1<e.size();++k){++i;std::istringstream r(e[i]);LakeGrass g{};r>>g.x>>g.y>>g.rx>>g.ry;CFG.lake.grass.push_back(g);}
        }
        else if(w=="MORTAR"){
            i64 x,y,rr,fl,lead;s>>x>>y>>rr>>fl>>lead;CFG.lake.mx=x;CFG.lake.my=y;CFG.lake.mortar_lead=int(lead);MTX=x;MTY=y;
        }
        else if(w=="BOOST_POS"){i64 x,y,r,f,rs;s>>x>>y>>r>>f>>rs;CFG.crown_boost_enabled=true;CFG.crown_boost_x=x;CFG.crown_boost_y=y;CFG.item_r=r;CFG.crown_boost_first=f;CFG.crown_boost_respawn=rs;}
        ++i;
    }
}

static Loadout choose_loadout(){
    Loadout l;
    if(is_crown()){
        l.body=(SIT==0?BODY_MEDIUM:BODY_SMALL);
        l.main_w=(SIT==0?WEP_BLADE:WEP_ENERGY);l.sub_w=(SIT==0?WEP_BLADE:WEP_BLADE);l.move_s=MOVE_HASTE;
        l.def_s=DEF_SHIELD;
        l.ult_s=(SIT==0?ULT_PHANTOM:ULT_BLESS);
    }else{
        l.body=(TEAM==1?BODY_MEDIUM:(SIT==0?BODY_SMALL:BODY_MEDIUM));
        l.main_w=WEP_ENERGY;l.sub_w=WEP_BLADE;l.move_s=MOVE_DASH;l.def_s=DEF_SHIELD;
        l.ult_s=(SIT==1?ULT_BLESS:ULT_DEATH);
    }
    l.ok=true;
    return l;
}

// ---------------- ext parse ----------------
static void parse_ext(const std::vector<std::string>& e){
    NOTICES.clear();
    for(const auto& ln:e){
        std::istringstream s(ln);std::string w;s>>w;
        if(w=="CART"){
            i64 x,y,b,r,p,be,fi,sl;s>>x>>y>>b>>r>>p>>be>>fi>>sl;
            CX=x;CY=y;CART_BODY=b;CART_R=r;CPROG=p;CBEST=be;CFIN=fi;CSLOW=sl;
            CFG.payload.body=b;CFG.payload.radius=r;
        }else if(w=="SITE"){
            i64 id,kind,hp,ready,own;s>>id>>kind>>hp>>ready>>own;
            if(id>=0&&id<3){SHP[id]=hp;SRDY[id]=ready;SOWN[id]=own;}
        }else if(w=="NOTICE"){
            NT n{};s>>n.tick>>n.phase>>n.x>>n.y>>n.rad>>n.who;NOTICES.push_back(n);
            if(n.phase==1){
                bool dup=false;
                for(const auto& z:WARNS)if(z.impact==n.tick+60&&z.x==n.x&&z.y==n.y)dup=true;
                if(!dup)WARNS.push_back({n.x,n.y,n.tick+60});
            }
        }else if(w=="CROWN"){
            s>>CRX>>CRY>>HOLDER>>HOLD[0]>>HOLD[1]>>HOLD[2];
        }else if(w=="MORTAR"){
            s>>MSTATE>>MHP>>MCD>>MOWN>>MMX>>MMY>>MMR;
        }else if(w=="BOOST"){
            i64 on;s>>on>>BOOST_TMR>>BOOST_X>>BOOST_Y;BOOST_ON=(on!=0);
        }else if(w=="REPAIR"){}
    }
}

// ---------------- danger ----------------
// choose a walkable escape direction away from a blast centre
static int flee_dir(i64 cx,i64 cy,i64 rad){
    const UnitObs& me=U[SELF];
    i64 best=-(1LL<<60);int bd=dirto(me.x-cx,me.y-cy);
    for(int k=0;k<16;++k){
        i64 a=k*22500;
        i64 vx=tdiv(9000*cos_mdeg(a),TRIG_SCALE),vy=tdiv(9000*sin_mdeg(a),TRIG_SCALE);
        i64 nx=me.x+vx,ny=me.y+vy;
        if(NavGrid::segment_hits_obstacle(CFG,me.x,me.y,nx,ny,rad,true))continue;
        i64 dd=d2(nx,ny,cx,cy);
        if(dd>best){best=dd;bd=int(a);}
    }
    return bd;
}
static bool dodge(A& out){
    const UnitObs& me=U[SELF];
    if(!me.alive||me.hp<=0)return false;
    i64 rad=bodyrad(SELF);
    // mortar / blast zones (payload warnings persist until impact)
    std::vector<std::array<i64,3>> zones;
    if(is_crown()){
        if(MSTATE==2&&MMR>0)zones.push_back({MMX,MMY,T+60});
    }else{
        for(size_t i=0;i<WARNS.size();){
            if(WARNS[i].impact<T-2){WARNS.erase(WARNS.begin()+i);continue;}
            zones.push_back({WARNS[i].x,WARNS[i].y,WARNS[i].impact});++i;
        }
    }
    for(const auto& z:zones){
        i64 dd=d2(me.x,me.y,z[0],z[1]);
        i64 safe=(is_crown()?MMR:25000)+rad+3000;
        if(dd<safe*safe){
            int d=flee_dir(z[0],z[1],rad);
            i64 left=z[2]-T;
            if(me.cd_move==0&&me.stun_t==0&&me.recovery_t==0&&left<55&&left>0&&dd<safe*safe*70/100){out=A{5,d,0,0,0};return true;}
            out=A{1,d,1000,0,0};return true;
        }
    }
    // enemy laser beams: side-step out of the line
    for(int i=0;i<6;++i){
        if(!enemy_of(i)||!ivalid(i))continue;
        bool prep=(U[i].windup_t>0&&U[i].windup_kind==6);
        if(!prep&&U[i].laser_t<=0)continue;
        i64 a=prep?U[i].windup_arg0:U[i].dir;
        i64 cx=cos_mdeg(a),cy=sin_mdeg(a);
        i64 rx=me.x-U[i].x,ry=me.y-U[i].y;
        i64 along=tdiv(rx*cx+ry*cy,TRIG_SCALE);
        i64 perp=tdiv(-rx*cy+ry*cx,TRIG_SCALE);
        if(along<-2000||along>140000||iabs(perp)>6500)continue;
        int d=(perp>=0)?dirto(-cy,cx):dirto(cy,-cx);
        i64 vx=tdiv(7000*cos_mdeg(d),TRIG_SCALE),vy=tdiv(7000*sin_mdeg(d),TRIG_SCALE);
        if(NavGrid::segment_hits_obstacle(CFG,me.x,me.y,me.x+vx,me.y+vy,rad,true)){
            int d2v=int(norm_mdeg(d+180000));
            vx=tdiv(7000*cos_mdeg(d2v),TRIG_SCALE);vy=tdiv(7000*sin_mdeg(d2v),TRIG_SCALE);
            if(!NavGrid::segment_hits_obstacle(CFG,me.x,me.y,me.x+vx,me.y+vy,rad,true))d=d2v;
        }
        out=A{1,d,1000,0,0};return true;
    }
    // incoming projectiles
    i64 worst=1LL<<60; i64 wdx=0,wdy=0,wx=0,wy=0;
    for(const auto& p:PROJ){
        if(p.team==MYTEAM)continue;
        i64 vx=p.vx,vy=p.vy;
        i64 rx=me.x-p.x,ry=me.y-p.y;
        i64 vv=vx*vx+vy*vy;if(vv<=0)continue;
        i64 tc=-(rx*vx+ry*vy)/vv;
        if(tc<0)tc=0;if(tc>16)tc=16;
        i64 ax=rx-vx*tc,ay=ry-vy*tc;
        i64 dd=ax*ax+ay*ay;
        i64 lim=p.radius+rad+600;
        if(dd<lim*lim&&tc>0&&dd<worst){worst=dd;wdx=vx;wdy=vy;wx=p.x;wy=p.y;}
    }
    if(worst<(1LL<<59)){
        // score 16 candidate sidesteps against every threatening bullet's path
        i64 best=-(1LL<<60);int bd=dirto(-wdy,wdx);
        for(int k=0;k<16;++k){
            i64 a=k*22500;
            i64 vx=tdiv(5000*cos_mdeg(a),TRIG_SCALE),vy=tdiv(5000*sin_mdeg(a),TRIG_SCALE);
            i64 nx=me.x+vx,ny=me.y+vy;
            if(NavGrid::segment_hits_obstacle(CFG,me.x,me.y,nx,ny,rad,true))continue;
            i64 mn=1LL<<62;
            for(const auto& p:PROJ){
                if(p.team==MYTEAM)continue;
                i64 lim=p.radius+rad+300;
                for(int q=1;q<=10;++q){
                    i64 bx=p.x+p.vx*q,by=p.y+p.vy*q;
                    i64 dd=d2(nx,ny,bx,by);
                    if(dd<mn)mn=dd;
                }
                (void)lim;
            }
            if(mn>best){best=mn;bd=int(a);}
        }
        out=A{1,bd,1000,0,0};
        return true;
    }
    return false;
}

// ---------------- target selection ----------------
static int pick_target(i64& outdist){
    const UnitObs& me=U[SELF];
    int best=-1;i64 bestv=1LL<<62;
    for(int i=0;i<6;++i){
        if(!enemy_of(i)||!ivalid(i)||U[i].invuln_t>0)continue;
        if(!is_crown()&&i==5)continue;
        i64 dd=d2(me.x,me.y,U[i].x,U[i].y);
        i64 v=dd;
        if(is_crown()&&HOLDER==i)v=i64(v*0.35);
        if(U[i].hp<3500)v=i64(v*0.6);
        if(is_crown()&&HOLDER==i&&U[i].hp<3500)v=i64(v*0.6);
        if(dd>100000LL*100000LL)continue;
        if(v<bestv){bestv=v;best=i;outdist=isqrt(dd);}
    }
    return best;
}

// ---------------- combat ----------------
static bool combat(A& out,int tgt,i64 tdist){
    const UnitObs& me=U[SELF];
    const Loadout& L=LO[SELF];
    if(me.recovery_t>0||me.stun_t>0||me.windup_t>0||me.laser_t>0)return false;
    bool gcd=me.cd_gcd>0;
    // skills
    if(L.main_w==WEP_ENERGY&&me.cd_skill==0&&me.overload_t==0&&tgt>=0&&tdist<42000){out=A{4,0,0,0,0};return true;}
    if(L.main_w==WEP_BLADE&&me.cd_skill==0&&me.empower_blade_t==0&&tgt>=0&&tdist<11000){out=A{4,0,0,0,0};return true;}
    // defense
    if(L.def_s==DEF_SHIELD&&me.cd_def==0&&me.shield_t==0){
        int st=mytarget0();
        bool want=me.hp<me.max_hp*72/100&&(tgt>=0?tdist<26000:me.hp<me.max_hp*45/100);
        if(is_crown()){
            for(int i=0;i<6;++i){
                if(!friendly(i)||i==SELF||!ivalid(i)||U[i].shield_t>0)continue;
                if(d2(me.x,me.y,U[i].x,U[i].y)>16000LL*16000LL)continue;
                bool hold=(HOLDER==i)||(HIDDEN_TEAM==MYTEAM&&d2(U[i].x,U[i].y,CRX,CRY)<3000LL*3000LL);
                if(hold||U[i].hp<U[i].max_hp*45/100){st=i;want=true;if(hold)break;}
            }
        }
        if(want){out=A{6,st,0,0,0};return true;}
    }
    if(L.def_s==DEF_GROWTH&&me.cd_def==0&&me.growth_t==0&&me.hp<me.max_hp*75/100){
        out=A{6,0,0,0,0};return true;
    }
    // ultimate
    if(me.sp>=10000&&!(is_crown()&&HOLDER==ABSS&&L.ult_s!=ULT_BLESS)){
        if(L.ult_s==ULT_DEATH||L.ult_s==ULT_PHANTOM){
            int lim=(L.ult_s==ULT_DEATH)?80000:60000;
            int bi=-1;i64 bv=1LL<<62;
            int ucd=(L.ult_s==ULT_DEATH)?1:2;
            for(int i=0;i<6;++i){
                if(!enemy_of(i)||!ivalid(i)||U[i].ult_target_cd[ucd]>0)continue;
                i64 dd=d2(me.x,me.y,U[i].x,U[i].y);
                if(dd>lim*lim)continue;
                i64 v=dd-(is_crown()&&HOLDER==i?100000000LL:0)-(U[i].hp<5000?50000000LL:0);
                if(v<bv){bv=v;bi=i;}
            }
            if(bi>=0){out=A{7,is_crown()?bi:bi,0,0,0};return true;}
        }else if(L.ult_s==ULT_BLESS){
            int tg=-1;
            if(is_crown()&&HOLDER>=0&&friendly(HOLDER)&&HOLDER!=SELF&&ivalid(HOLDER)&&
               U[HOLDER].hp<U[HOLDER].max_hp*70/100&&
               d2(me.x,me.y,U[HOLDER].x,U[HOLDER].y)<60000LL*60000LL)tg=HOLDER;
            if(tg<0&&(me.hp<me.max_hp*55/100||me.hp<4000))tg=mytarget0();
            else{
                for(int i=0;i<6;++i)if(friendly(i)&&i!=SELF&&ivalid(i)&&U[i].alive&&U[i].hp>0&&U[i].hp<U[i].max_hp*45/100&&d2(me.x,me.y,U[i].x,U[i].y)<60000LL*60000LL){tg=is_crown()?i:0;break;}
                if(tg<0&&is_crown()&&HOLDER>=0&&friendly(HOLDER)&&me.hp<me.max_hp*80/100)tg=mytarget0();
            }
            if(tg>=0){out=A{7,tg,0,0,0};return true;}
        }else if(L.ult_s==ULT_LASER){
            if(tgt>=0&&tdist<100000){out=A{7,dirto(U[tgt].x-me.x,U[tgt].y-me.y),0,0,0};return true;}
        }
    }
    // weapons; blade if in range, energy if clear line
    if(is_crown()&&HOLDER==ABSS)return false; // stay hidden while holding the crown
    if(gcd)return false;
    // Payload attacker: dedicated sentry demolition for the third seat.
    if(!is_crown()&&MYTEAM==0&&SIT==2){
        for(int id=0;id<2;++id){
            if(SHP[id]<=0||SOWN[id]<0)continue;
            i64 td=d2(me.x,me.y,SX[id],SY[id]);
            if(td>42000LL*42000LL)continue;
            if(!shot_clear(me.x,me.y,SX[id],SY[id],500))continue;
            if(L.main_w==WEP_ENERGY&&me.cd_main==0){out=A{2,dirto(SX[id]-me.x,SY[id]-me.y),0,0,0};return true;}
            if(L.sub_w==WEP_BLADE&&me.cd_sub==0&&td<5400LL*5400LL){out=A{3,dirto(SX[id]-me.x,SY[id]-me.y),0,0,0};return true;}
        }
    }
    bool near_enemy=false;
    for(int i=0;i<6;++i)if(enemy_of(i)&&ivalid(i)&&d2(me.x,me.y,U[i].x,U[i].y)<26000LL*26000LL)near_enemy=true;
    bool at_goal=is_crown()?(d2(me.x,me.y,CRX,CRY)<22000LL*22000LL):(d2(me.x,me.y,CX,CY)<CART_R*CART_R);
    if(!near_enemy&&!at_goal)return false; // keep moving toward the objective
    if(tgt>=0){
        i64 px,py;predict(tgt,7,px,py);
        i64 bd=d2(me.x,me.y,px,py);
        if(L.sub_w==WEP_BLADE&&me.cd_sub==0&&bd<5400LL*5400LL){
            out=A{3,dirto(px-me.x,py-me.y),0,0,0};return true;
        }
        if(L.main_w==WEP_BLADE&&me.cd_main==0&&bd<5400LL*5400LL){
            out=A{2,dirto(px-me.x,py-me.y),0,0,0};return true;
        }
    }
    // directional shot (energy / sniper)
    i64 ax=0,ay=0;bool havept=false;
    if(tgt>=0){
        i64 sp=(L.main_w==WEP_SNIPER)?4000:2000;
        i64 lead=3+imin(30,tdist/sp);
        predict(tgt,lead,ax,ay);havept=true;
    }else if(is_crown()&&HOLDER<0&&CRMOV>0&&HIDDEN_TEAM!=MYTEAM){
        // Crown coordinates track the holder exactly, even when redacted.
        i64 vx=CRX-CRPX,vy=CRY-CRPY;
        ax=CRX+vx*imin(8,imin(30,isqrt(d2(me.x,me.y,CRX,CRY))/2000));
        ay=CRY+vy*imin(8,imin(30,isqrt(d2(me.x,me.y,CRX,CRY))/2000));
        havept=true;
    }
    if(havept){
        i64 dx=ax-me.x,dy=ay-me.y;
        i64 dd=dx*dx+dy*dy;
        int mw=(me.cd_main==0)?2:((me.cd_sub==0)?3:0);
        if(mw){
            int w=(mw==2)?L.main_w:L.sub_w;
            i64 range=(w==WEP_SNIPER)?70000:(w==WEP_ENERGY?42000:6000);
            if(dd<range*range&&shot_clear(me.x,me.y,ax,ay,(w==WEP_SNIPER)?400:500)){
                out=A{mw,norm_mdeg(atan2_mdeg(dy,dx)),0,0,0};return true;
            }
        }
    }
    return false;
}

// ---------------- crown objective ----------------
static bool crown_facility(A& out){
    const UnitObs& me=U[SELF];
    if(me.recovery_t>0||me.stun_t>0||me.windup_t>0)return false;
    i64 md=d2(me.x,me.y,MTX,MTY);
    // rebuild mortar
    if(MHP<=0&&md<5500LL*5500LL){out=A{10,2,0,0,0};return true;}
    // fire mortar at enemies / hidden crown holder
    if(MHP>0&&MCD<=0&&md<5500LL*5500LL&&MSTATE==0){
        i64 tx=0,ty=0;bool ok=false;i64 best=-1;
        for(int i=0;i<6;++i){
            if(!enemy_of(i)||!ivalid(i))continue;
            i64 vx,vy;vel(i,vx,vy);
            i64 qx=U[i].x+vx*45,qy=U[i].y+vy*45;
            if(!NavGrid::inside_hex(CFG,qx,qy,0)){qx=U[i].x;qy=U[i].y;}
            i64 v=1000000000LL-d2(qx,qy,CRX,CRY)/1000+(HOLDER==i?5000000:0);
            // count enemies near the landing point
            int cnt=0;
            for(int j=0;j<6;++j)if(enemy_of(j)&&ivalid(j)&&d2(qx,qy,U[j].x,U[j].y)<25000LL*25000LL)++cnt;
            v+=cnt*1000000;
            // avoid blowing up own team
            for(int j=0;j<6;++j)if(friendly(j)&&ivalid(j)&&d2(qx,qy,U[j].x,U[j].y)<14000LL*14000LL)v-=6000000;
            if(v>best){best=v;tx=qx;ty=qy;ok=true;}
        }
        if(!ok&&HOLDER<0&&CRMOV>0&&HIDDEN_TEAM!=MYTEAM){
            i64 vx=CRX-CRPX,vy=CRY-CRPY;
            tx=CRX+vx*40;ty=CRY+vy*40;ok=true;
        }
        if(ok&&d2(me.x,me.y,tx,ty)>28000LL*28000LL&&NavGrid::inside_hex(CFG,tx,ty,0)){out=A{9,2,tx,ty,0};return true;}
    }
    return false;
}

static A crown_goal(int tgt,i64 tdist){
    const UnitObs& me=U[SELF];
    int myholder=-1;
    for(int i=0;i<6;++i)if(friendly(i)&&HOLDER==i)myholder=i;
    bool hidden_holder=(HOLDER<0&&CRMOV>0);
    // I am holding the crown: hide in grass and kite away from pursuers
    if(HOLDER==ABSS){
        int near=-1;i64 nd=1LL<<62;
        for(int i=0;i<6;++i)if(enemy_of(i)&&ivalid(i)){
            i64 dd=d2(me.x,me.y,U[i].x,U[i].y);
            if(dd<nd){nd=dd;near=i;}
        }
        if(near>=0&&nd<12000LL*12000LL){
            i64 vx=me.x-U[near].x,vy=me.y-U[near].y;
            if(vx==0&&vy==0){vx=1;vy=0;}
            return move_to(me.x+vx*4,me.y+vy*4);
        }
        if(!CFG.lake.grass.empty()){
            int bg=0;i64 bd=1LL<<62;
            for(size_t g=0;g<CFG.lake.grass.size();++g){
                i64 dd=d2(me.x,me.y,CFG.lake.grass[g].x,CFG.lake.grass[g].y);
                if(dd<bd){bd=dd;bg=int(g);}
            }
            if(bd>2500LL*2500LL)return move_to(CFG.lake.grass[bg].x,CFG.lake.grass[bg].y);
        }
        return A{0,0,0,0,0};
    }
    // boost pickup when active and reasonably close
    if(BOOST_ON&&d2(me.x,me.y,BOOST_X,BOOST_Y)<40000LL*40000LL){
        bool mate_closer=false;
        for(int i=0;i<6;++i)if(friendly(i)&&i!=SELF&&ivalid(i)&&
            d2(U[i].x,U[i].y,BOOST_X,BOOST_Y)<d2(me.x,me.y,BOOST_X,BOOST_Y))mate_closer=true;
        if(!mate_closer)return move_to(BOOST_X,BOOST_Y);
    }
    // Mortar run: a single 250-grid blast can swing a 3-way crown fight.
    if(MHP>0&&MCD<=0&&MSTATE==0&&HOLDER!=ABSS&&T<2750){
        i64 md=d2(me.x,me.y,MTX,MTY);
        if(md<45000LL*45000LL){
            int cnt=0;
            for(int i=0;i<6;++i)if(enemy_of(i)&&ivalid(i)&&d2(U[i].x,U[i].y,CRX,CRY)<30000LL*30000LL)++cnt;
            bool mate_far=true;
            for(int i=0;i<6;++i)if(friendly(i)&&i!=SELF&&ivalid(i)&&d2(U[i].x,U[i].y,CRX,CRY)<20000LL*20000LL)mate_far=false;
            if(cnt>=2&&mate_far&&md>5000LL*5000LL)return move_to(MTX,MTY);
        }
    }
    if(myholder>=0){
        // escort: stay near teammate holder but keep spacing, fight enemies
        i64 hx=U[myholder].x,hy=U[myholder].y;
        i64 dd=d2(me.x,me.y,hx,hy);
        if(dd>14000LL*14000LL)return move_to(hx,hy);
        if(tgt>=0&&tdist<14000)return move_to(U[tgt].x,U[tgt].y);
        return move_to(hx+ (me.x-hx)*2, hy+(me.y-hy)*2);
    }
    if(hidden_holder||HOLDER>=0){
        // chase crown position (public even when holder hidden)
        i64 tx=CRX,ty=CRY;
        if(tgt>=0&&tdist<12000&&!hidden_holder)return move_to(U[tgt].x,U[tgt].y);
        return move_to(tx,ty);
    }
    // free crown
    if(d2(me.x,me.y,CRX,CRY)>2500LL*2500LL)return move_to(CRX,CRY);
    if(tgt>=0&&tdist<16000)return move_to(U[tgt].x,U[tgt].y);
    return A{0,0,0,0,0};
}

// ---------------- payload objective ----------------
static bool payload_facility(A& out){
    const UnitObs& me=U[SELF];
    if(me.recovery_t>0||me.stun_t>0||me.windup_t>0)return false;
    if(MYTEAM==1){
        // defender: deploy / repair sentries
        for(int id=0;id<2;++id){
            i64 dd=d2(me.x,me.y,SX[id],SY[id]);
            if(dd>6000LL*6000LL)continue;
            if(SHP[id]>0&&SOWN[id]<0){out=A{9,id,0,0,0};return true;}
            if(SHP[id]<=0){out=A{10,id,0,0,0};return true;}
        }
        // The shared mortar is intentionally left unused on defence: a blast
        // large enough to hurt the escort also clears our own contesting bodies.
    }else{
        // attacker: rebuild mortar only if it helps (still slows cart, so avoid firing)
    }
    return false;
}

static A payload_goal(int tgt,i64 tdist){
    const UnitObs& me=U[SELF];
    i64 dd=d2(me.x,me.y,CX,CY);
    // Look ahead along the observed cart velocity so we can intercept rather
    // than forever chase a cart that outruns a medium body.
    i64 cvx=0,cvy=0;
    if(HAVE_PC){cvx=CX-PCX;cvy=CY-PCY;
        if(iabs(cvx)>600)cvx=0;if(iabs(cvy)>600)cvy=0;}
    i64 est=imin(90,imax(0,(isqrt(dd)-8000)/450));
    i64 ix=CX+cvx*est,iy=CY+cvy*est;
    GOALX=ix;GOALY=iy;
    if(MYTEAM==1){
        // defender: contest cart circle, hug slightly toward the enemy approach side
        // Early game: grab the closest sentry pad on our way in, then contest cart.
        if(T<520){
            int tid=-1;i64 td=1LL<<62;
            for(int id=0;id<2;++id){
                if(SHP[id]<=0||SOWN[id]>=0)continue;
                i64 q=d2(me.x,me.y,SX[id],SY[id]);
                if(q<td){td=q;tid=id;}
            }
            if(tid>=0&&td<95000LL*95000LL&&td<d2(me.x,me.y,ix,iy)){
                GOALX=SX[tid];GOALY=SY[tid];
                return move_to(SX[tid],SY[tid]);
            }
        }
        if(dd>7000LL*7000LL)return move_to(ix,iy);
        if(tgt>=0&&tdist<9000)return move_to(U[tgt].x,U[tgt].y);
        // stay inside circle
        return move_to(ix,iy);
    }
    // attacker: escort cart; stay within push circle; shoot closest defender when close
    if(dd>CART_R*60/100){
        return move_to(ix,iy);
    }
    if(tgt>=0&&tdist<11000){
        // Kite melee defenders instead of walking into blade arcs; the cart
        // body also blocks their shots when we stay on its far side.
        i64 vx=me.x-U[tgt].x,vy=me.y-U[tgt].y;
        if(vx==0&&vy==0){vx=1;vy=0;}
        return move_to(me.x+vx*2,me.y+vy*2);
    }
    // follow slightly ahead along cart velocity
    return move_to(CX+cvx*3,CY+cvy*3);
}

// ---------------- main decision ----------------
static A decide(){
    const UnitObs& me=U[SELF];
    if(!me.alive||me.hp<=0||me.respawn_t>0)return A{0,0,0,0,0};
    if(me.stun_t>0||me.windup_t>0||me.laser_t>0||me.dash_t>0){
        if(me.windup_t>0&&me.windup_kind==6)return A{7,me.windup_arg0,0,0,0};
        return A{0,0,0,0,0};
    }
    A a;
    if(dodge(a))return a;
    i64 tdist=0;int tgt=pick_target(tdist);
    LAST_TGT=tgt;
    bool am_holder=(is_crown()&&HOLDER==ABSS);
    // facility interactions take priority when valid
    if(is_crown()){if(!am_holder&&crown_facility(a))return a;}
    else{if(payload_facility(a))return a;}
    if(combat(a,tgt,tdist))return a;
    A g=is_crown()?crown_goal(tgt,tdist):payload_goal(tgt,tdist);
    // dash to close long distances
    if(me.cd_move==0&&me.recovery_t==0){
        i64 gx=me.x,gy=me.y;
        if(g.k==1){
            int d=int(g.a0);
            gx+=tdiv(20000*cos_mdeg(d),TRIG_SCALE);gy+=tdiv(20000*sin_mdeg(d),TRIG_SCALE);
        }
        i64 need=is_crown()?28000:22000;
        if(is_crown()&&HOLDER<0&&CRMOV==0&&d2(me.x,me.y,CRX,CRY)>need*need){
            if(!NavGrid::segment_hits_obstacle(CFG,me.x,me.y,gx,gy,bodyrad(SELF),true))return A{5,g.a0,0,0,0};
        }else if(!is_crown()&&d2(me.x,me.y,GOALX,GOALY)>need*need){
            if(!NavGrid::segment_hits_obstacle(CFG,me.x,me.y,gx,gy,bodyrad(SELF),true))return A{5,g.a0,0,0,0};
        }
    }
    return g;
}

int main(){
    std::ios::sync_with_stdio(false);
    std::string header=next_line();
    if(header=="HEXARENA_TURRET 1"){TURRET_ON=true;return turret::run(decide_turret);}
    {
        std::istringstream s(header);std::string magic;int proto=0,rev=0;
        s>>magic>>proto>>MODE>>rev;
        if(MODE!="payload"&&MODE!="crown"&&MODE!="classic")MODE="classic";
    }
    {
        std::istringstream s(next_line());
        s>>STEP>>CFG.hex_r>>CFG.hex_h>>CFG.spawn_r>>CFG.zone_x>>CFG.zone_y>>CFG.zone_r>>CFG.hp_item_x>>CFG.sp_item_x>>CFG.item_r;
        CFG.steps=STEP;
    }
    {
        std::istringstream s(next_line());i64 sm=0,fm=0;int nt=0,na=0;
        s>>TEAM>>SIT>>ABSS>>nt>>na>>sm>>fm>>COORD;
    }
    std::string mask=next_line();
    size_t nw=0,nwa=0;{std::istringstream s(next_line());s>>nw>>nwa;}
    CFG.walls.clear();CFG.waters.clear();
    for(size_t i=0;i<nw;++i){std::istringstream s(next_line());Rect r{};s>>r.x0>>r.y0>>r.x1>>r.y1;CFG.walls.push_back(r);}
    for(size_t i=0;i<nwa;++i){std::istringstream s(next_line());Rect r{};s>>r.x0>>r.y0>>r.x1>>r.y1;CFG.waters.push_back(r);}
    size_t ne=0;{std::istringstream s(next_line());s>>ne;}
    std::vector<std::string> ext(ne);for(size_t i=0;i<ne;++i)ext[i]=next_line();
    parse_map_ext(ext);
    // history block
    next_line();for(int i=0;i<6;++i)next_line();
    MYTEAM=is_crown()?(ABSS/2):TEAM;
    SELF=is_crown()?ABSS:0;
    NAV.build(CFG);
    Loadout init=choose_loadout();
    bool decl_ai=(!is_crown()&&TEAM==1);
    std::cout<<init.body<<' '<<init.main_w<<' '<<init.sub_w<<' '<<init.move_s<<' '<<init.def_s<<' '<<init.ult_s
             <<(decl_ai?" TURRET_AI":"")<<std::endl;
    Loadout base[6];
    for(int i=0;i<6;++i){std::istringstream s(next_line());s>>base[i].body>>base[i].main_w>>base[i].sub_w>>base[i].move_s>>base[i].def_s>>base[i].ult_s;}
    std::cout<<0<<std::endl;
    next_line();
    int si=is_crown()?ABSS:0;
    std::cout<<base[si].body<<' '<<base[si].main_w<<' '<<base[si].sub_w<<' '<<base[si].move_s<<' '<<base[si].def_s<<' '<<base[si].ult_s<<std::endl;
    for(int i=0;i<6;++i){std::istringstream s(next_line());s>>LO[i].body>>LO[i].main_w>>LO[i].sub_w>>LO[i].move_s>>LO[i].def_s>>LO[i].ult_s;
        if(LO[i].body<0||LO[i].body>2)LO[i]=init;}
    // fix self loadout from final
    std::string step_line;
    while(std::getline(std::cin,step_line)){
        if(!step_line.empty()&&step_line.back()=='\r')step_line.pop_back();
        if(step_line.empty())continue;
        std::istringstream hdr(step_line);
        int nt=0,zone_owner=0,hp_on=0,sp_on=0;size_t np=0,nex=0;
        i64 zone_prog=0,hp_tmr=0,sp_tmr=0;
        hdr>>T>>LEFT>>nt;
        SCORES.assign(nt,0);for(int i=0;i<nt;++i)hdr>>SCORES[i];
        hdr>>zone_owner>>zone_prog>>hp_on>>hp_tmr>>sp_on>>sp_tmr>>np>>nex;
        // history buffer
        for(int i=0;i<6;++i)for(int k=7;k>0;--k){HX[i][k]=HX[i][k-1];HY[i][k]=HY[i][k-1];}
        for(int i=0;i<6;++i){
            std::istringstream us(next_line());
            us>>U[i].vis_slot>>U[i].team>>U[i].visible>>U[i].alive>>U[i].x>>U[i].y>>U[i].dir
              >>U[i].hp>>U[i].max_hp>>U[i].shield>>U[i].sp
              >>U[i].stun_t>>U[i].windup_t>>U[i].windup_kind>>U[i].recovery_t>>U[i].dash_t>>U[i].laser_t
              >>U[i].deflect_t>>U[i].invuln_t>>U[i].unstop_t>>U[i].stealth_t>>U[i].respawn_t>>U[i].bless_t
              >>U[i].cd_main>>U[i].cd_sub>>U[i].cd_gcd>>U[i].cd_skill>>U[i].cd_move>>U[i].cd_def
              >>U[i].bounty>>U[i].msg>>U[i].deflect_dir>>U[i].windup_arg0>>U[i].windup_arg1
              >>U[i].slow_t>>U[i].spawn_haste_t>>U[i].overload_t>>U[i].empower_blade_t>>U[i].double_fire_cd
              >>U[i].ult_target_cd[0]>>U[i].ult_target_cd[1]>>U[i].ult_target_cd[2]>>U[i].ult_target_cd[3]
              >>U[i].haste_t>>U[i].phantom_t>>U[i].double_ready_t>>U[i].shield_t>>U[i].growth_t>>U[i].grievous_t;
            HX[i][0]=U[i].x;HY[i][0]=U[i].y;
        }
        ++HN;
        PROJ.resize(np);
        for(size_t i=0;i<np;++i){std::istringstream ps(next_line());
            ps>>PROJ[i].kind>>PROJ[i].team>>PROJ[i].x>>PROJ[i].y>>PROJ[i].vx>>PROJ[i].vy>>PROJ[i].radius>>PROJ[i].target_slot;}
        std::vector<std::string> el(nex);for(size_t i=0;i<nex;++i)el[i]=next_line();
        if(T<PREVT){WARNS.clear();HN=0;HAVE_PC=false;CRMOV=0;HIDDEN_TEAM=-1;HIDDEN_CNT=0;PHOLD[0]=PHOLD[1]=PHOLD[2]=0;}
        PREVT=T;
        if(is_crown()){
            CRPX=CRX;CRPY=CRY;
        }else{PCX=CX;PCY=CY;HAVE_PC=true;}
        parse_ext(el);
        if(is_crown()){
            if(d2(CRX,CRY,CRPX,CRPY)>40000)CRMOV=4;else CRMOV=imax(0,CRMOV-1);
            // Cumulative hold counters are public: a rising counter with holder==-1
            // means someone is carrying the crown while hidden in grass.
            int ht=-1;i64 bd=0;
            for(int k=0;k<3;++k){i64 d=HOLD[k]-PHOLD[k];if(d>bd){bd=d;ht=k;}}
            for(int k=0;k<3;++k)PHOLD[k]=HOLD[k];
            if(HOLDER<0&&bd>0){HIDDEN_TEAM=ht;HIDDEN_CNT=12;}
            else HIDDEN_CNT=imax(0,HIDDEN_CNT-1);
            if(HIDDEN_CNT==0)HIDDEN_TEAM=-1;
            if(HOLDER>=0){HIDDEN_TEAM=-1;HIDDEN_CNT=0;}
        }
        emit(decide());
    }
    return 0;
}
