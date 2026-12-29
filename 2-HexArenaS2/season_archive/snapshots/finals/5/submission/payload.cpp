#include "hexarena.hpp"
#include <bits/stdc++.h>
using namespace std;
using namespace hexarena;

struct P {
    i64 x=0,y=0;
    P operator+(P q)const{return {x+q.x,y+q.y};}
    P operator-(P q)const{return {x-q.x,y-q.y};}
    P operator*(double k)const{return {i64(x*k),i64(y*k)};}
    bool operator==(P q)const{return x==q.x&&y==q.y;}
};
i64 sq(P p){return p.x*p.x+p.y*p.y;}
double len(P p){return sqrt(double(sq(p)));}
double distance(P a,P b){return len(a-b);}
i64 direction(P p){return norm_mdeg(atan2_mdeg(p.y,p.x));}
P vecangle(i64 a,double d){return {i64(d*cos_mdeg(a)/TRIG_SCALE),i64(d*sin_mdeg(a)/TRIG_SCALE)};}
P toward(P a,P b,double d){double l=distance(a,b);return l>0?a+(b-a)*(d/l):a;}
P limited(P p,double d){double l=len(p);return l>d?p*(d/l):p;}
i64 radius(int b){return b==BODY_SMALL?600:b==BODY_MEDIUM?1000:1500;}
P pos(const UnitObs& u){return {u.x,u.y};}
double dot(P a,P b){return double(a.x)*b.x+double(a.y)*b.y;}
double cross(P a,P b){return double(a.x)*b.y-double(a.y)*b.x;}
double pointseg(P a,P b,P p){
    P d=b-a; double l=dot(d,d);
    if(l<=0)return distance(a,p);
    return distance(a+d*clamp(dot(p-a,d)/l,0.0,1.0),p);
}
string line(){
    string s;
    while(getline(cin,s)){if(!s.empty()&&s.back()=='\r')s.pop_back();if(!s.empty())return s;}
    return {};
}
void printlo(Loadout a,bool turret=false){
    cout<<a.body<<' '<<a.main_w<<' '<<a.sub_w<<' '<<a.move_s<<' '<<a.def_s<<' '<<a.ult_s;
    if(turret) cout<<" TURRET_AI";
    cout<<endl;
}
Loadout readlo(){
    Loadout a;
    istringstream s(line());
    s>>a.body>>a.main_w>>a.sub_w>>a.move_s>>a.def_s>>a.ult_s;
    return a;
}
Action act(int k,i64 a=0,i64 b=0,i64 c=0){return {k,a,b,c,0,true};}

struct Geometry {
    Config cfg;
    unique_ptr<Game> engine;
    P cart;
    P site[3];
    i64 body=3700,cr=15500;
    bool payload=false,crown=false;
    void init(){
        engine=make_unique<Game>(cfg,1,false);
    }
    bool place(P p,i64 r,bool allowWater=false,bool dynamic=true)const{
        if(!NavGrid::inside_hex(cfg,p.x,p.y,r))return false;
        for(auto &w:cfg.walls)if(p.x>w.x0-r&&p.x<w.x1+r&&p.y>w.y0-r&&p.y<w.y1+r)return false;
        if(!allowWater){
            for(auto &w:cfg.waters)if(p.x>w.x0-r&&p.x<w.x1+r&&p.y>w.y0-r&&p.y<w.y1+r)return false;
            if(cfg.lake.wet(p.x,p.y,r))return false;
        }
        if(payload){
            if(dynamic&&distance(p,cart)<body+r)return false;
            for(int i=0;i<2;i++)if(distance(p,site[i])<1800+r)return false;
        }
        return true;
    }
    bool step(P a,P b,i64 r,bool dash=false,bool dynamic=true) const {
        if(!place(b,r,dash,dynamic))return false;
        if(NavGrid::segment_hits_obstacle(cfg,a.x,a.y,b.x,b.y,max(1LL,r-1),!dash))return false;
        if(crown&&engine->crown_blocks(a.x,a.y,b.x,b.y,r,false))return false;
        if(payload){
            if(engine->payload_gate_blocks({a.x,a.y},{b.x,b.y},r,false,dash))return false;
            for(int i=0;i<2;i++)if(pointseg(a,b,site[i])<r+1800)return false;
            if(dynamic&&pointseg(a,b,cart)<r+body)return false;
        }
        return true;
    }
    bool dash(P a,P b,i64 r)const {
        if(!place(b,r,false,true))return false;
        if(crown&&NavGrid::segment_hits_obstacle(cfg,a.x,a.y,b.x,b.y,r-1,true))return false;
        return step(a,b,r,true,true);
    }
    bool shot(P a,P b,i64 r=400,int endsite=-1,bool pierce=false)const{
        if(NavGrid::segment_hits_wall(cfg,a.x,a.y,b.x,b.y,r))return false;
        if(NavGrid::segment_hits_proj_barrier(cfg,a.x,a.y,b.x,b.y,r))return false;
        if(payload){
            if(!pierce&&pointseg(a,b,cart)<body+r)return false;
            for(int i=0;i<2;i++)if(i!=endsite&&pointseg(a,b,site[i])<1800+r)return false;
        }
        return true;
    }
    bool interact(P a,P b)const{
        if(distance(a,b)>(crown?5450:5950))return false;
        return crown||(!engine->payload_gate_blocks({a.x,a.y},{b.x,b.y},1,false)&&
            !NavGrid::segment_hits_wall(cfg,a.x,a.y,b.x,b.y,1));
    }
};

struct Grid {
    static constexpr int N=85,M=75,COUNT=N*M,C=2400,OX=-100800,OY=-88800;
    static constexpr int INF=1000000000;
    Geometry* g=nullptr; i64 r=1000;
    vector<unsigned char> open,edge;
    vector<int> d;
    P cached{999999,999999};
    int goal=-1, stamp=-100;
    static constexpr int dx[8]={1,1,0,-1,-1,-1,0,1},dy[8]={0,1,1,1,0,-1,-1,-1};
    P point(int k) const{return {OX+(k%N)*C,OY+(k/N)*C};}
    int cell(P p)const{return clamp(int((p.y-OY+C/2)/C),0,M-1)*N+clamp(int((p.x-OX+C/2)/C),0,N-1);}
    int neighbor(int k,int i)const{
        int x=k%N+dx[i],y=k/N+dy[i];
        return x>=0&&x<N&&y>=0&&y<M?y*N+x:-1;
    }
    void init(Geometry& geom,i64 rad){
        g=&geom;r=rad;open.resize(COUNT);edge.resize(COUNT);d.resize(COUNT,INF);
        for(int k=0;k<COUNT;k++)open[k]=g->place(point(k),r,false,false);
        for(int k=0;k<COUNT;k++)if(open[k]){
            for(int i=0;i<8;i++){
                int j=neighbor(k,i);
                if(j>=0&&open[j]&&g->step(point(k),point(j),r,false,false))edge[k]|=1<<i;
            }
        }
    }
    int closest(P p,bool source=false) const{
        int k=cell(p),ans=-1; double cost=1e30;
        for(int y=-2;y<=2;y++)for(int x=-2;x<=2;x++){
            int xx=k%N+x,yy=k/N+y;
            if(xx<0||xx>=N||yy<0||yy>=M)continue;
            int j=yy*N+xx;
            if(!open[j])continue;
            double c=distance(point(j),p);
            if(source&&!g->step(p,point(j),r,false,false))c+=50000;
            if(c<cost){cost=c;ans=j;}
        }
        return ans;
    }
    vector<int> field(int start,bool reverse)const{
        vector<int> dd(COUNT,INF);
        if(start<0)return dd;
        priority_queue<pair<int,int>,vector<pair<int,int>>,greater<pair<int,int>>> q;
        dd[start]=0;q.push({0,start});
        while(!q.empty()){
            auto [v,i]=q.top();q.pop();if(v!=dd[i])continue;
            for(int k=0;k<8;k++){
                int j=neighbor(i,k);
                if(j<0)continue;
                if(reverse?!(edge[j]&(1<<((k+4)%8))):!(edge[i]&(1<<k)))continue;
                int nv=v+(k%2?3394:2400);
                if(nv<dd[j]){dd[j]=nv;q.push({nv,j});}
            }
        }
        return dd;
    }
    P next(P a,P target,int tick){
        if(distance(a,target)<1000)return target;
        if(g->step(a,target,r,false,true))return target;
        int n=closest(target);
        if(n<0)return target;
        if(goal<0||distance(cached,target)>4400||tick-stamp>=40){
            goal=n;cached=target;stamp=tick;d=field(goal,true);
        }
        int k=cell(a);
        P best=target;double cost=1e30;
        for(int y=-3;y<=3;y++)for(int x=-3;x<=3;x++){
            int xx=k%N+x,yy=k/N+y;
            if(xx<0||xx>=N||yy<0||yy>=M)continue;
            int j=yy*N+xx; P p=point(j);
            if(!open[j]||d[j]>=INF||distance(a,p)<900)continue;
            if(!g->step(a,p,r,false,true))continue;
            double c=d[j]+distance(a,p)*1.04;
            // Prefer a more distant free waypoint when costs are nearly equal.
            c-=min(250.0,distance(a,p)*0.045);
            if(c<cost){cost=c;best=p;}
        }
        if(cost==1e30){
            for(int y=-2;y<=2;y++)for(int x=-2;x<=2;x++){
                int xx=k%N+x,yy=k/N+y;if(xx<0||xx>=N||yy<0||yy>=M)continue;
                int j=yy*N+xx;if(!open[j]||d[j]>=INF)continue;
                double c=d[j]+distance(a,point(j))*1.7;
                if(c<cost&&distance(a,point(j))>750){cost=c;best=point(j);}
            }
        }
        return best;
    }
};

struct TurretPolicy {
    array<P,3> last{},velocity{};
    array<bool,3> seen{};
    int operator()(const turret::Observation& o){
        P self{o.x,o.y},cart{o.cart_x,o.cart_y}; Config cfg;cfg.walls.clear();
        for(auto w:o.walls)cfg.walls.push_back({w[0],w[1],w[2],w[3]});
        cfg.payload.enabled=true;cfg.payload.v3=true;cfg.payload.ledges=o.ledges;
        double best=-1e20;int aim=-1;
        for(int i=0;i<3;i++){
            const auto& u=o.units[i];P now{u.x,u.y};
            if(u.visible&&seen[i])velocity[i]=limited((now-last[i])*0.62+velocity[i]*0.38,2100);
            else velocity[i]={};
            last[i]=now;seen[i]=u.visible;
            if(!u.visible||u.spawn||u.invulnerable>3||distance(self,now)>65000)continue;
            i64 speed=o.burst==3?3000:2000,rad=o.burst==3?800:500;
            P future=now;
            for(int k=0;k<3;k++)future=now+velocity[i]*(distance(self,future)/speed);
            if(!NavGrid::inside_hex(cfg,future.x,future.y,radius(u.body)))future=now;
            if(NavGrid::segment_hits_wall(cfg,self.x,self.y,future.x,future.y,rad)||
               NavGrid::segment_hits_proj_barrier(cfg,self.x,self.y,future.x,future.y,rad)||
               (o.burst!=3&&pointseg(self,future,cart)<3700+rad)){
                if(NavGrid::segment_hits_wall(cfg,self.x,self.y,now.x,now.y,rad)||
                   NavGrid::segment_hits_proj_barrier(cfg,self.x,self.y,now.x,now.y,rad)||
                   (o.burst!=3&&pointseg(self,now,cart)<3700+rad))continue;
                future=now;
            }
            double s=50-distance(self,future)/2200.0;
            s+=(u.deflect? -25:0)+(u.stun?15:0)+(u.hp<2500?14:0);
            s+=max(0.0,12-distance(cart,now)/2000.0);
            if(s>best){best=s;aim=int(direction(future-self));}
        }
        return aim;
    }
};

struct Site{int owner=-1; i64 hp=0,ready=0;};
struct Warning{P p;int time=0;};
struct Player {
    Geometry g;
    Grid nav;
    bool crown=false,payload=false,attack=false;
    int team=0,slot=0,self=0,absSlot=0,tick=0,left=0,nt=2;
    int holder=-1,boost=0,boostTimer=0,mstate=0,mowner=-1;
    i64 score[3]{},hold[3]{},progress=0,bestProgress=0,finish=-1,mhp=0,mcd=0,cartSlow=0;
    int hpOn=0,spOn=0;
    P crownPos,boostPos,mpos,mwarn,goal,escape;
    array<UnitObs,6> u{},prev{};
    UnitObs future;
    array<Loadout,6> lo{},initial{},historical{};
    array<P,6> vel{};
    array<int,6> lastSeen{},repairPad{},repairElapsed{},lastMain{},lastSub{};
    P previousCrown,crownVelocity;
    array<Site,3> sites{};
    vector<ProjObs> proj;
    vector<Warning> warnings;
    deque<Action> queue;
    int escapeStamp=-100,escapeMode=0;
    int mortarEvadeStamp=-100,mortarEvadeImpact=-1;
    P mortarEvadePoint;
    i64 rad=1000;
    P me,execPos,cartPrev;
    double speed=500,nearEnemy=1e9;
    bool ownCrown=false,allyCrown=false;
    int mate=-1,target=-1,assignedTower=0,stuck=0;
    bool openingMortar=false;
    int mortarRole=-1;
    i64 lastMoveDir=0;
    bool valid(int i)const{return i>=0&&i<6&&u[i].alive&&u[i].visible;}
    bool enemy(int i)const{return valid(i)&&u[i].team!=teamForObs();}
    int teamForObs()const{return u[self].team;}
    bool ally(int i)const{return valid(i)&&u[i].team==teamForObs();}
    bool pending(int k)const{for(const auto& a:queue)if(a.kind==k)return true;return false;}
    int pendingAttack()const{
        for(const auto& a:queue)if(a.kind==ACT_PRIMARY||a.kind==ACT_SECONDARY)return int(a.kind);
        return 0;
    }
    P pred(int i,double t)const{
        P a=pos(u[i]);if(!valid(i))return a;
        if(u[i].stun_t>=t||u[i].recovery_t>=t||u[i].laser_t>0)return a;
        double d=max(0.0,t-max(double(u[i].stun_t),double(u[i].recovery_t)));
        P b=a+vel[i]*d;
        if(i!=self&&enemy(i)&&pointseg(a,b,me)<rad+radius(lo[i].body)+150&&distance(a,me)>rad+radius(lo[i].body)+100){
            P q=toward(me,a,rad+radius(lo[i].body)+200);
            if(distance(a,q)<distance(a,b))b=q;
        }
        if(!g.place(b,radius(lo[i].body),false,false))return a+limited(vel[i],800)*min(2.0,t);
        return b;
    }
    bool inSpawn(int i)const{
        if(crown){
            if(u[i].team<0||u[i].team>=int(g.cfg.crown_gates.size()))return false;
            auto a=g.cfg.crown_gates[u[i].team];return distance(pos(u[i]),{a.x,a.y})<a.r+200;
        }
        return distance(pos(u[i]),{0,u[i].team==teamForObs()?-g.cfg.hex_h:g.cfg.hex_h})<g.cfg.spawn_r;
    }
    bool readHeader(const string& header){
        string s=header,magic,mode;int proto,rev;
        istringstream hh(s);if(!(hh>>magic>>proto>>mode>>rev))return false;
        crown=mode=="crown";payload=mode=="payload";g.crown=crown;g.payload=payload;
        auto& c=g.cfg;
        c.crown=crown;c.payload.enabled=payload;c.payload.v3=payload;c.payload.use_guns=payload;c.payload.use_mortar=payload;
        istringstream h(line());h>>c.steps>>c.hex_r>>c.hex_h>>c.spawn_r>>c.zone_x>>c.zone_y>>c.zone_r>>c.hp_item_x>>c.sp_item_x>>c.item_r;
        istringstream th(line());int na,sm,fm,coord;th>>team>>slot>>absSlot>>nt>>na>>sm>>fm>>coord;
        attack=payload&&team==0;self=crown?absSlot:0;line();
        int nw,nwater;istringstream(line())>>nw>>nwater;c.walls.resize(nw);c.waters.resize(nwater);
        for(auto& w:c.walls)istringstream(line())>>w.x0>>w.y0>>w.x1>>w.y1;
        for(auto& w:c.waters)istringstream(line())>>w.x0>>w.y0>>w.x1>>w.y1;
        int n;istringstream(line())>>n;vector<string> ext(n);for(auto& v:ext)v=line();
        for(int i=0;i<n;i++){
            istringstream s(ext[i]);string key;s>>key;int k=0;
            if(key=="ITEM_POS")s>>c.hp_item_x>>c.hp_item_y>>c.sp_item_x>>c.sp_item_y;
            else if(key=="TRACK"){s>>k;while(k--&&i+1<n){array<i64,2> q;istringstream(ext[++i])>>q[0]>>q[1];c.payload.track.push_back(q);}}
            else if(key=="LEDGE"){s>>k;while(k--&&i+1<n){array<i64,5> q;istringstream a(ext[++i]);for(auto &v:q)a>>v;c.payload.ledges.push_back(q);}}
            else if(key=="SITES"){
                s>>k;while(k--&&i+1<n){int id,kind;P q;istringstream(ext[++i])>>id>>q.x>>q.y>>kind;if(id>=0&&id<3)g.site[id]=q;}
                c.payload.towers={{g.site[0].x,g.site[0].y},{g.site[1].x,g.site[1].y}};c.payload.mortar={g.site[2].x,g.site[2].y};
            }else if(key=="LAKE"){
                i64 a,b,d;c.lake.on=true;s>>c.lake.cx>>c.lake.cy>>c.lake.inner>>c.lake.outer>>c.lake.bridge_half>>a>>b>>d;c.lake.bridges(a,b,d);
            }else if(key=="GATES"){
                s>>k;while(k--&&i+1<n){CrownGate q;int out;istringstream(ext[++i])>>q.x>>q.y>>q.r>>out;q.projectile_out=bool(out);c.crown_gates.push_back(q);}
            }else if(key=="GRASS"){
                s>>k;while(k--&&i+1<n){LakeGrass q;istringstream(ext[++i])>>q.x>>q.y>>q.rx>>q.ry;c.lake.grass.push_back(q);}
            }else if(key=="MORTAR"){s>>mpos.x>>mpos.y;c.lake.mx=mpos.x;c.lake.my=mpos.y;}
            else if(key=="BOOST_POS"){s>>boostPos.x>>boostPos.y;}
        }
        line();for(auto& a:historical)a=readlo();
        return true;
    }
    Loadout choose(){
        if(crown){
            if(slot==0)return {BODY_SMALL,WEP_BLADE,WEP_BLADE,MOVE_HASTE,DEF_SHIELD,ULT_BLESS,true};
            return {BODY_SMALL,WEP_BLADE,WEP_BLADE,MOVE_HASTE,DEF_SHIELD,ULT_PHANTOM,true};
        }
        if(attack){
            if(slot==0)return {BODY_SMALL,WEP_BLADE,WEP_BLADE,MOVE_HASTE,DEF_SHIELD,ULT_BLESS,true};
            if(slot==1)return {BODY_SMALL,WEP_BLADE,WEP_BLADE,MOVE_HASTE,DEF_DEFLECT,ULT_PHANTOM,true};
            return {BODY_SMALL,WEP_STAFF,WEP_BLADE,MOVE_STEALTH,DEF_SHIELD,ULT_BLESS,true};
        }
        bool second=(slot==0?(g.site[0].x>g.site[1].x):(g.site[0].x<g.site[1].x));
        if(slot==0)return {BODY_SMALL,WEP_BLADE,WEP_BLADE,second?MOVE_DASH:MOVE_HASTE,DEF_SHIELD,ULT_PHANTOM,true};
        return {BODY_SMALL,WEP_BLADE,WEP_BLADE,second?MOVE_DASH:MOVE_HASTE,DEF_SHIELD,ULT_BLESS,true};
    }
    void handshake(){
        Loadout a=choose();printlo(a,payload&&!attack);
        for(auto& l:initial)l=readlo();cout<<0<<endl;line();printlo(a);
        for(auto& l:lo)l=readlo();
        rad=radius(lo[self].body);g.init();nav.init(g,rad);
        assignedTower=slot==0?(g.site[0].x<g.site[1].x?0:1):(g.site[0].x<g.site[1].x?1:0);
        lastSeen.fill(-10000);lastMain.fill(-10000);lastSub.fill(-10000);
    }
    void projectSelf(){
        future=u[self];
        auto& a=future;const auto& l=lo[self];
        P p=pos(a);i64 dashDir=a.dir;
        auto cut=[](i64& x){if(x>0)--x;};
        auto speedNow=[&](){
            double pct=1.0+(a.haste_t>0?0.5:0)+(a.spawn_haste_t>0?0.5:0)+(a.empower_blade_t>0?0.25:0)+(a.phantom_t>0?0.5:0)-(a.slow_t>0?0.25:0);
            return body_base_speed(l.body)*clamp(pct,0.2,2.4)*(a.deflect_t>0?0.5:1.0);
        };
        auto mover=[&](i64 dir,double d,bool dash){
            P q=p+vecangle(dir,d);
            auto z=g.engine->phase_terrain({p.x,p.y},{q.x,q.y},rad,dash);
            if(!g.place({z.x,z.y},rad,dash,true))return;
            p={z.x,z.y};
        };
        auto cd=[&](int x){return ownCrown?(x*4+2)/5:x;};
        int missing=3-int(queue.size());
        for(int k=0;k<3;k++){
            Action q=k<missing?act(0):queue[k-missing];
            cut(a.cd_main);cut(a.cd_sub);cut(a.cd_gcd);cut(a.cd_skill);cut(a.cd_move);cut(a.cd_def);
            cut(a.haste_t);cut(a.spawn_haste_t);cut(a.empower_blade_t);cut(a.deflect_t);cut(a.slow_t);cut(a.phantom_t);cut(a.overload_t);cut(a.double_ready_t);
            bool stun=a.stun_t>0,rec=a.recovery_t>0;cut(a.stun_t);cut(a.recovery_t);
            if(a.laser_t>0){--a.laser_t;continue;}
            if(a.dash_t>0){mover(dashDir,2000,true);--a.dash_t;continue;}
            if(a.windup_t>0){
                int wk=a.windup_kind;
                int expected=wk==1||wk==3||wk==9?ACT_PRIMARY:ACT_SECONDARY;
                if(wk==1||wk==2){
                    if(q.kind==expected){
                        a.windup_arg0=norm_mdeg(a.windup_arg0+iclamp(angle_diff_mdeg(a.windup_arg0,q.arg0),-30000LL,30000LL));
                        a.dir=a.windup_arg0;
                        mover(a.dir,speedNow()*0.5*clamp(q.arg1/1000.0,0.0,1.0),false);
                    }else if(q.kind==ACT_MOVE)mover(q.arg0,speedNow()*0.5*(q.arg1>0&&q.arg1<1000?q.arg1/1000.0:1.0),false);
                }else if(wk==3||wk==4||wk==9){
                    if(q.kind==expected){
                        a.windup_arg0=norm_mdeg(a.windup_arg0+iclamp(angle_diff_mdeg(a.windup_arg0,q.arg0),-10000LL,10000LL));
                        a.dir=a.windup_arg0;
                    }else if(q.kind!=ACT_NONE){a.windup_t=0;a.recovery_t=2;continue;}
                }
                --a.windup_t;
                if(a.windup_t==0){
                    if(wk<=5||wk==9)a.recovery_t=4;
                    if(wk==1)a.empower_blade_t=0;
                    if(wk==6)a.laser_t=60;
                }
                continue;
            }
            if(stun||rec)continue;
            if(q.kind==ACT_MOVE){
                a.dir=q.arg0;
                mover(a.dir,speedNow()*(q.arg1>0&&q.arg1<1000?q.arg1/1000.0:1.0),false);
                continue;
            }
            if(q.kind==ACT_NONE)continue;
            a.spawn_haste_t=0;a.stealth_t=0;
            if(q.kind==ACT_MOVE_SKILL&&a.cd_move==0){
                a.slow_t=0;
                if(l.move_s==MOVE_HASTE){a.haste_t=100;a.cd_move=cd(420);}
                else if(l.move_s==MOVE_STEALTH){a.stealth_t=80;a.cd_move=cd(420);}
                else{a.dash_t=2;dashDir=q.arg0;mover(dashDir,2000,true);a.cd_move=cd(240);}
            }else if((q.kind==ACT_PRIMARY||q.kind==ACT_SECONDARY)&&a.cd_gcd==0){
                i64& timer=q.kind==ACT_PRIMARY?a.cd_main:a.cd_sub;int w=q.kind==ACT_PRIMARY?l.main_w:l.sub_w;
                int mul=q.kind==ACT_PRIMARY?1:2;
                if(timer>0)continue;
                a.cd_gcd=10;a.dir=q.arg0;
                if(w==WEP_BLADE){timer=cd(36*mul);a.windup_t=4;a.windup_kind=q.kind==ACT_PRIMARY?1:2;a.windup_arg0=q.arg0;}
                if(w==WEP_SNIPER){timer=cd(50*mul);a.windup_t=16;a.windup_kind=q.kind==ACT_PRIMARY?3:4;a.windup_arg0=q.arg0;}
                if(w==WEP_ENERGY){timer=cd(a.overload_t>0&&mul==1?12:18*mul);a.recovery_t=a.overload_t>0&&mul==1?1:2;}
                if(w==WEP_STAFF){timer=cd(50*mul);a.recovery_t=4;}
            }else if(q.kind==ACT_SKILL&&a.cd_skill==0){
                if(l.main_w==WEP_BLADE){a.empower_blade_t=60;a.cd_skill=cd(160);}
                if(l.main_w==WEP_ENERGY){a.overload_t=80;a.cd_skill=cd(240);}
                if(l.main_w==WEP_SNIPER){a.double_ready_t=80;a.cd_skill=cd(200);}
                if(l.main_w==WEP_STAFF){a.windup_t=10;a.windup_kind=5;a.cd_skill=cd(200);}
            }else if(q.kind==ACT_DEF_SKILL&&a.cd_def==0){
                if(l.def_s==DEF_GROWTH){a.growth_t=100;a.cd_def=cd(600);}
                if(l.def_s==DEF_SHIELD){a.cd_def=cd(480);}
                if(l.def_s==DEF_DEFLECT){a.deflect_t=14;a.cd_def=cd(320);}
            }else if(q.kind==ACT_ULT&&a.sp>=10000){
                a.sp=0;
                if(l.ult_s==ULT_PHANTOM){a.windup_t=16;a.windup_kind=8;}
                if(l.ult_s==ULT_DEATH){a.windup_t=20;a.windup_kind=7;}
                if(l.ult_s==ULT_LASER){a.windup_t=20;a.windup_kind=6;a.windup_arg0=q.arg0;}
            }else if(q.kind==9&&q.arg0==2)a.recovery_t=6;
        }
        a.x=p.x;a.y=p.y;execPos=p;
        speed=speedNow();
        if(a.windup_t>0&&a.windup_kind<=2)speed*=0.5;
    }
    bool readFrame(){
        prev=u;
        string s=line();if(s.empty())return false;
        istringstream h(s);if(!(h>>tick>>left>>nt))return false;
        for(int i=0;i<nt;i++)h>>score[i];
        int zo; i64 zp,ht,st;int np,ne;h>>zo>>zp>>hpOn>>ht>>spOn>>st>>np>>ne;
        for(int i=0;i<6;i++){
            auto& a=u[i];istringstream us(line());
            us>>a.vis_slot>>a.team>>a.visible>>a.alive>>a.x>>a.y>>a.dir
              >>a.hp>>a.max_hp>>a.shield>>a.sp>>a.stun_t>>a.windup_t>>a.windup_kind>>a.recovery_t>>a.dash_t>>a.laser_t
              >>a.deflect_t>>a.invuln_t>>a.unstop_t>>a.stealth_t>>a.respawn_t>>a.bless_t>>a.cd_main>>a.cd_sub>>a.cd_gcd
              >>a.cd_skill>>a.cd_move>>a.cd_def>>a.bounty>>a.msg>>a.deflect_dir>>a.windup_arg0>>a.windup_arg1
              >>a.slow_t>>a.spawn_haste_t>>a.overload_t>>a.empower_blade_t>>a.double_fire_cd
              >>a.ult_target_cd[0]>>a.ult_target_cd[1]>>a.ult_target_cd[2]>>a.ult_target_cd[3]
              >>a.haste_t>>a.phantom_t>>a.double_ready_t>>a.shield_t>>a.growth_t>>a.grievous_t;
        }
        proj.resize(np);for(auto& p:proj)istringstream(line())>>p.kind>>p.team>>p.x>>p.y>>p.vx>>p.vy>>p.radius>>p.target_slot;
        repairPad.fill(-1);repairElapsed.fill(0);cartPrev=g.cart;previousCrown=crownPos;
        for(int i=0;i<ne;i++){
            istringstream e(line());string k;e>>k;
            if(k=="CART"){e>>g.cart.x>>g.cart.y>>g.body>>g.cr>>progress>>bestProgress>>finish>>cartSlow;}
            else if(k=="SITE"){int id,kind;e>>id>>kind>>sites[id].hp>>sites[id].ready>>sites[id].owner;}
            else if(k=="CROWN"){e>>crownPos.x>>crownPos.y>>holder>>hold[0]>>hold[1]>>hold[2];}
            else if(k=="BOOST"){e>>boost>>boostTimer>>boostPos.x>>boostPos.y;}
            else if(k=="MORTAR"){i64 r;e>>mstate>>mhp>>mcd>>mowner>>mwarn.x>>mwarn.y>>r;}
            else if(k=="REPAIR"){int a,b,c,d;e>>a>>b>>c>>d;if(a>=0&&a<6){repairPad[a]=b;repairElapsed[a]=c;}}
            else if(k=="NOTICE"){int a,phase,who;i64 r;P p;e>>a>>phase>>p.x>>p.y>>r>>who;if(phase==1)warnings.push_back({p,a+60});}
        }
        if(crown&&mstate==2&&(warnings.empty()||!(warnings.back().p==mwarn)||warnings.back().time<tick))warnings.push_back({mwarn,tick+60});
        warnings.erase(remove_if(warnings.begin(),warnings.end(),[&](Warning w){return w.time<tick;}),warnings.end());
        if(payload){g.engine->cart_x=g.cart.x;g.engine->cart_y=g.cart.y;}
        if(crown){P v=crownPos-previousCrown;crownVelocity=tick>0&&len(v)<3000?v*0.65+crownVelocity*0.35:P{};}
        for(int i=0;i<6;i++){
            if(valid(i)){
                if(tick>0&&prev[i].visible&&prev[i].alive){
                    P v=pos(u[i])-pos(prev[i]);
                    if(len(v)>4200)vel[i]={};
                    else vel[i]=v*0.65+vel[i]*0.35;
                }else vel[i]={};
                if(u[i].windup_t>0&&(!prev[i].visible||u[i].windup_kind!=prev[i].windup_kind||u[i].windup_t>prev[i].windup_t)){
                    if(u[i].windup_kind==1||u[i].windup_kind==3)lastMain[i]=tick-1;
                    if(u[i].windup_kind==2||u[i].windup_kind==4)lastSub[i]=tick-1;
                }
                lastSeen[i]=tick;
            }else vel[i]={};
        }
        me=pos(u[self]);execPos=me;
        ownCrown=crown&&holder==self;allyCrown=crown&&holder>=0&&ally(holder);
        if(u[self].alive)projectSelf();else{future=u[self];speed=body_base_speed(lo[self].body);}
        int skip=max({int(u[self].recovery_t),int(u[self].stun_t),int(u[self].dash_t)});
        if(!u[self].alive||!prev[self].alive){queue.clear();stuck=0;escapeStamp=-100;}
        else if(tick>0&&distance(me,pos(prev[self]))<80&&queue.size()>=3&&queue.front().kind==ACT_MOVE&&skip==0)stuck++;
        else stuck=max(0,stuck-2);
        ownCrown=crown&&holder==self;allyCrown=crown&&holder>=0&&ally(holder);
        nearEnemy=1e9;double md=1e9;mate=-1;
        for(int i=0;i<6;i++)if(enemy(i))nearEnemy=min(nearEnemy,distance(me,pos(u[i])));
        else if(i!=self&&ally(i)&&distance(me,pos(u[i]))<md){md=distance(me,pos(u[i]));mate=i;}
        return true;
    }
    double targetPriority(int i)const{
        if(!enemy(i)||inSpawn(i))return -1e9;
        double d=distance(me,pos(u[i]));
        double s=36-d/900.0;
        s+=(1-double(u[i].hp+u[i].shield)/max(1LL,u[i].max_hp))*11.0;
        if(u[i].stun_t>4)s+=10;
        if(u[i].invuln_t>7)s-=25;
        if(u[i].bless_t>7)s-=12;
        if(lo[i].main_w==WEP_SNIPER)s+=4;
        if(crown){
            if(holder==i)s+=45;
            if(allyCrown&&distance(pos(u[i]),crownPos)<15000)s+=18;
        }else if(distance(pos(u[i]),g.cart)<g.cr)s+=16;
        if(mate>=0&&u[mate].msg==i+1&&crown)s+=6;
        return s;
    }
    int pickTarget()const{
        int best=-1;double s=-1e8;
        for(int i=0;i<6;i++){double v=targetPriority(i);if(v>s){s=v;best=i;}}
        return best;
    }
    P around(P center,P prefer,double r,double minr=0,bool interaction=false)const{
        i64 a=direction(prefer-center);P best=center;double cost=1e30;
        for(int k=0;k<24;k++){
            int off=k==0?0:((k+1)/2)*(k%2?1:-1)*15000;
            P p=center+vecangle(a+off,r);
            if(!g.place(p,rad,false,true))continue;
            if(interaction&&!g.interact(p,center))continue;
            if(minr>0&&distance(p,center)<minr)continue;
            double c=distance(p,prefer)+distance(p,me)*0.42;
            if(!g.step(me,p,rad,false,true))c+=2800;
            for(int j=0;j<6;j++)if(j!=self&&ally(j))c+=max(0.0,3200-distance(p,pos(u[j])))*1.3;
            if(c<cost){cost=c;best=p;}
        }
        return best;
    }
    P cartGoal()const{
        auto pp=g.engine->payload_point(min(1600LL,progress+20));
        P future{pp.first,pp.second};
        P v=future-g.cart;if(len(v)<100)v=g.cart-cartPrev;
        if(len(v)<100)v={0,attack?1:-1};
        i64 d=direction(v);
        if(attack){
            i64 a=d+(slot==0?155000:slot==1?205000:95000);
            P desired=g.cart+vecangle(a,8000);
            if(progress<20)desired=g.cart+vecangle(direction(me-g.cart)+(slot==0?-30000:slot==1?30000:0),8500);
            return around(g.cart,desired,9300);
        }
        P desired=g.cart+vecangle(direction(me-g.cart)+(slot==0?-24000:24000),7900);
        return around(g.cart,desired,8100);
    }
    P rangeEscortGoal(P fallback)const{
        if(target<0||!valid(target))return fallback;
        auto l=lo[self];
        if(l.main_w!=WEP_ENERGY&&l.main_w!=WEP_SNIPER)return fallback;
        P ep=pred(target,6);
        if(distance(me,ep)>55000)return fallback;
        double best=-1e30;P ans=fallback;
        double want=l.main_w==WEP_SNIPER?25000:14500;
        for(int angle=0;angle<360000;angle+=20000){
            for(int rr:{7500,12000,14700}){
                P p=g.cart+vecangle(angle,rr);
                if(!g.place(p,rad,false,true)||!g.shot(p,ep,450))continue;
                double d=distance(ep,p);
                double v=-distance(p,me)/1000.0-abs(d-want)/1700.0;
                if(g.step(me,p,rad,false,true))v+=6;
                if(d<9000)v-=12;
                if(rr<13500)v+=3;
                for(int i=0;i<6;i++)if(enemy(i)&&i!=target)v-=max(0.0,11500-distance(p,pos(u[i])))/900.0;
                for(int i=0;i<6;i++)if(ally(i)&&i!=self)v-=max(0.0,2500-distance(p,pos(u[i])))/300.0;
                if(v>best){best=v;ans=p;}
            }
        }
        if(g.shot(me,ep,450)&&distance(me,g.cart)<g.cr-1800&&distance(me,ep)>want-3000&&distance(me,ep)<want+9000)return me;
        return ans;
    }
    P escapeGoal(){
        if(tick-escapeStamp<13&&distance(me,escape)>3000&&g.place(escape,rad,false,true))return escape;
        escapeStamp=tick;
        int start=nav.closest(me,true);
        auto dd=nav.field(start,false);
        double best=-1e20;P ans=me;
        bool noThreat=nearEnemy>35000;
        for(int i=0;i<Grid::COUNT;i++){
            if(dd[i]>=Grid::INF||dd[i]>48000)continue;
            P p=nav.point(i);if(!g.place(p,rad,false,true))continue;
            double route=dd[i],dist=1e5,second=1e5;
            for(int j=0;j<6;j++)if(enemy(j)){
                double dj=distance(p,pred(j,min(18.0,route/max(400.0,speed))));
                if(dj<dist){second=dist;dist=dj;}else second=min(second,dj);
            }
            double value=min(55000.0,dist)+0.18*min(50000.0,second)-0.63*route;
            if(!noThreat&&route<8000)value-=4800;
            if(g.cfg.lake.bush(p.x,p.y)>=0)value+=noThreat?18000:4500;
            if(boost&&distance(p,boostPos)<5000)value+=12000;
            if(dist<10000)value-=18000;
            // Avoid hiding behind a gate or box in a dead-end shortly before a pursuer arrives.
            int degree=__builtin_popcount((unsigned)nav.edge[i]);
            if(degree<3)value-=4000;
            if(distance(p,me)<3000&&noThreat)value+=1800;
            if(value>best){best=value;ans=p;}
        }
        if(noThreat&&g.cfg.lake.bush(me.x,me.y)>=0&&nearEnemy>35000)ans=me;
        if(boost&&distance(me,boostPos)<15000&&nearEnemy>20000)ans=boostPos;
        escape=ans;return ans;
    }
    bool mortarEscape(P intended,P& result){
        const Warning* threat=nullptr;
        double bestThreat=-1e30;
        for(const auto& w:warnings){
            int rem=w.time-tick;
            if(rem<3||rem>65)continue;
            double d=distance(execPos,w.p);
            double dg=distance(intended,w.p);
            double intendedTravel=distance(execPos,intended);
            double allowance=max(320.0,speed)*max(1,rem-3);
            P forecast=execPos;
            if(intendedTravel>1000)forecast=toward(execPos,intended,min(intendedTravel,allowance));
            if(payload&&distance(intended,g.cart)<g.cr+5000){
                auto q=g.engine->payload_point(iclamp(progress+i64(max(0,rem)*0.92),0,1600));
                P cartFuture{q.first,q.second};
                P endGoal=cartFuture+(intended-g.cart);
                double n=distance(execPos,endGoal);
                if(n>1000)forecast=toward(execPos,endGoal,min(n,allowance));
            }
            bool pathThreat=distance(forecast,w.p)<27000;
            if(d>28200&&!pathThreat)continue;
            if(d<27000&&!pathThreat&&g.step(execPos,forecast,rad,false,true)&&distance(forecast,w.p)>30000&&rem>12)continue;
            double val=max(0.0,26500-d)+max(0.0,26500-dg)*0.35;
            if(val>bestThreat){bestThreat=val;threat=&w;}
        }
        if(!threat)return false;
        int rem=threat->time-tick;
        P center=threat->p;
        if(distance(me,center)>27700&&distance(intended,center)>27700&&pointseg(me,intended,center)>26500)return false;
        if(mortarEvadeImpact==threat->time&&tick-mortarEvadeStamp<9&&g.place(mortarEvadePoint,rad,false,true)){
            result=mortarEvadePoint;return true;
        }
        mortarEvadeImpact=threat->time;mortarEvadeStamp=tick;
        int start=nav.closest(me,true);auto df=nav.field(start,false);
        double best=-1e40; P selected=me;
        double want=26500;
        for(int k=0;k<Grid::COUNT;k++)if(nav.open[k]&&df[k]<Grid::INF&&df[k]<=68000){
            P p=nav.point(k);
            double ex=distance(p,center);
            if(ex<want)continue;
            if(!g.place(p,rad,false,true))continue;
            double route=df[k];
            double remaining=max(1,rem-3);
            double allowance=max(350.0,speed)*remaining;
            if(lo[self].move_s==MOVE_HASTE&&u[self].cd_move<=3&&!u[self].haste_t&&!u[self].spawn_haste_t)allowance+=body_base_speed(lo[self].body)*0.45*remaining;
            if(lo[self].move_s==MOVE_DASH&&u[self].cd_move<=3)allowance+=3500;
            double v=-route*1.2-0.22*distance(p,intended)-max(0.0,route-allowance)*4;
            if(payload&&distance(p,g.cart)<g.cr)v+=5600;
            if(ex>31000)v-=0.13*(ex-31000);
            for(int j=0;j<6;j++)if(enemy(j))v-=max(0.0,10000-distance(p,pos(u[j])))*0.65;
            if(v>best){best=v;selected=p;}
        }
        if(best<-1e30)selected=me+vecangle(direction(me-center),15000);
        mortarEvadePoint=selected;result=selected;return true;
    }
    double danger(P start,P end,double dt)const{
        double cost=0;
        for(auto& p:proj){
            if(p.team==teamForObs())continue;
            P pp{p.x,p.y},vv{p.vx,p.vy};
            if(p.kind==3&&p.target_slot==self){
                if(distance(pp,start)<18000)cost+=500;
                continue;
            }
            if(distance(pp,start)>45000)continue;
            P a=pp+vv*3.0-start,b=a+vv*dt-(end-start);
            double d=pointseg(a,b,{0,0}),r=rad+p.radius;
            if(d<r+800){
                if(!g.shot(pp,start,min(400LL,p.radius),-1,p.kind==5||p.kind==2))continue;
                double w=p.kind==1||p.kind==2||p.kind==5?3400:1250;
                cost+=w*clamp((r+800-d)/max(1.0,0.7*r),0.0,1.4);
            }
        }
        for(int i=0;i<6;i++)if(enemy(i)){
            const auto& a=u[i];
            if(a.windup_kind==5&&a.windup_t>0&&a.windup_t<=3+dt&&distance(end,{a.windup_arg0,a.windup_arg1})<3500+rad)cost+=4200;
            if(a.windup_kind>=1&&a.windup_kind<=2&&a.windup_t>0&&a.windup_t<=3+dt){
                if(a.windup_t<=3)continue;
                P q=combatPred(i,int(a.windup_t));
                P p=start+(end-start)*clamp((a.windup_t-3)/dt,0.0,1.0);
                double reach=5950+rad+radius(lo[i].body);
                double ang=iabs(angle_diff_mdeg(a.windup_arg0,direction(p-q)));
                if(distance(p,q)<reach+550&&ang<100000){
                    double dmg=(a.windup_kind==1&&a.empower_blade_t>0)?5500:3500;
                    if(future.shield<=0&&iabs(angle_diff_mdeg(direction(end-start),direction(p-q)))<60000)dmg*=1.5;
                    if(future.invuln_t>a.windup_t||future.bless_t>a.windup_t)dmg*=0.15;
                    if(ownCrown)dmg*=1.45;
                    cost+=dmg*0.8;
                }
            }
            if(a.laser_t>0||(a.windup_kind==6&&a.windup_t<=3+dt&&a.windup_t>0)){
                i64 d=a.laser_t>0?a.dir:a.windup_arg0;
                if(Game::LaserBeam(a.x,a.y,radius(lo[i].body),d).contains(end.x,end.y,rad))cost+=12000;
            }
        }
        for(auto& w:warnings)if(w.time<=tick+3+dt+13){
            double e=distance(end,w.p),a=distance(start,w.p);
            if(e<25500)cost+=max(0.0,(25500-e)/3.0)+max(0.0,a-e);
        }
        return cost;
    }
    double incoming() const {return danger(execPos,execPos,6);}
    Action walk(P dst,bool flee=false,bool canDash=true){
        goal=dst;
        if(payload&&lo[self].move_s==MOVE_HASTE&&u[self].cd_move<=3&&!pending(ACT_MOVE_SKILL)&&!u[self].spawn_haste_t&&!u[self].haste_t&&u[self].recovery_t<=3&&u[self].stun_t<=3&&u[self].windup_t<=3&&distance(me,dst)>18500)return act(ACT_MOVE_SKILL);
        P local=nav.next(execPos,dst,tick);
        i64 dir=direction(local-execPos);
        double ds=distance(execPos,dst);
        double speedNow=max(120.0,speed);
        double horizon=4.0;
        if(ds<1000&&incoming()<500&&!flee)return act(ACT_NONE);
        double bs=-1e30;i64 bd=dir,br=1000;P bend=execPos;
        static constexpr int off[]={0,15000,-15000,30000,-30000,50000,-50000,70000,-70000,90000,-90000,115000,-115000,145000,-145000,180000};
        for(int o:off){
            i64 a=norm_mdeg(dir+o);
            double dist=min(speedNow*horizon,max(850.0,distance(execPos,local)));
            P end=execPos+vecangle(a,dist);
            double shortened=1.0;
            if(!g.step(execPos,end,rad,false,true)){
                end=execPos+vecangle(a,speedNow*1.5);shortened=0.35;
                if(!g.step(execPos,end,rad,false,true))continue;
            }
            double value=distance(execPos,local)-distance(end,local)-abs(o)*0.0015;
            value+=0.12*(ds-distance(end,dst));
            if(shortened<1)value-=250;
            if(stuck>6&&iabs(angle_diff_mdeg(a,lastMoveDir))<22000)value-=600;
            for(int i=0;i<6;i++)if(valid(i)&&i!=self){
                P q=pred(i,6);
                double hit=rad+radius(lo[i].body)+280;
                double d=distance(end,q);double before=distance(execPos,q);
                if(d<hit&&d<before)value-=2.8*(hit-d)+900;
                if(enemy(i)&&!flee&&enemyBladeReady(i,7)&&future.cd_gcd<8&&
                    ((lo[self].main_w!=WEP_BLADE||future.cd_main>7)&&(lo[self].sub_w!=WEP_BLADE||future.cd_sub>7))&&future.bless_t<12&&future.invuln_t<10){
                    double want=6800+rad+radius(lo[i].body);
                    double weight=1.1;
                    if(future.shield>2000)weight*=0.5;
                    if(crown&&holder<0&&distance(me,crownPos)<4800)weight*=0.25;
                    if(crown&&holder==i)weight*=0.5;
                    if(payload&&attack&&distance(end,g.cart)>g.cr-900)weight=0;
                    value+=weight*(min(want,d)-min(want,before));
                    if(d<want&&d<before)value-=weight*600;
                }
                if(enemy(i)&&flee){
                    if(d<18000)value+=1.6*(min(18000.0,d)-min(18000.0,before));
                    if(d<rad+radius(lo[i].body)+6500)value-=2500;
                }
            }
            value-=danger(execPos,end,horizon);
            if(payload&&attack&&distance(me,g.cart)<g.cr&&distance(dst,g.cart)<g.cr&&distance(end,g.cart)>g.cr)value-=3500;
            if(value>bs){bs=value;bd=a;bend=end;br=1000;}
        }
        if(bs<-1e20){
            // A contact point tangential to a wall can be slightly inside a padded obstacle.
            // Let the official collision routine slide along the locally useful direction.
            bd=dir;
            if(stuck>12)bd=norm_mdeg(dir+((tick/7)%2?65000:-65000));
        }else if(ds<speedNow*4&&distance(dst,local)<1000&&!flee){
            br=clamp<i64>(i64(ds/speedNow*1000),180,1000);
        }
        const auto& a=future;const auto& l=lo[self];
        if(canDash&&l.move_s==MOVE_DASH&&a.cd_move<=1&&!pending(ACT_MOVE_SKILL)&&a.stun_t==0&&a.recovery_t==0&&a.windup_t==0){
            double bestDash=0;i64 ad=bd;
            for(int o:{0,15000,-15000,30000,-30000,60000,-60000,90000,-90000}){
                i64 z=norm_mdeg(bd+o);P q=execPos+vecangle(z,6000);
                if(!g.dash(execPos,q,rad))continue;
                double v=distance(execPos,local)-distance(q,local);
                v+=0.4*(ds-distance(q,dst));
                if(flee)v+=max(0.0,danger(execPos,bend,4)-danger(execPos,q,3));
                if(payload&&attack&&ds<12000&&!flee)v-=2500;
                if(v>bestDash){bestDash=v;ad=z;}
            }
            if(bestDash>4300&&ds>8500)return act(ACT_MOVE_SKILL,ad);
        }
        lastMoveDir=bd;
        return act(ACT_MOVE,bd,br);
    }
    P crownGoal(){
        if(ownCrown)return escapeGoal();
        if(allyCrown){
            P cp=crownPos;
            if(target>=0&&distance(cp,pos(u[target]))<20000&&distance(me,pos(u[target]))<39000){
                return pos(u[target]);
            }
            if(boost&&distance(me,boostPos)<22000&&distance(cp,boostPos)>5000)return boostPos;
            if(distance(me,cp)>9500)return toward(cp,me,6200);
            return me;
        }
        if(boost&&distance(me,boostPos)<13000&&distance(me,crownPos)>5000&&holder!=self)return boostPos;
        if(holder>=0&&enemy(holder)){
            if(distance(me,crownPos)<22000)return pred(holder,5);
        }
        return crownPos;
    }
    int towerTarget()const{
        if(!payload||!attack)return -1;
        int id=-1;double b=1e30;
        for(int i=0;i<2;i++)if(sites[i].hp>0){
            double ds=distance(me,g.site[i]),dc=distance(g.cart,g.site[i]);
            if(dc>90000&&ds>15000)continue;
            double v=ds+dc*0.22+(sites[i].owner<0?4000:0);
            if(v<b){b=v;id=i;}
        }
        return id;
    }
    // Predict an intercept, using the actual projectile speed and the latest public velocity.
    P intercept(P from,int i,double boltSpeed,int delay)const{
        P q=pred(i,delay);
        for(int k=0;k<4;k++)q=pred(i,delay+distance(from,q)/boltSpeed);
        return q;
    }
    struct Aim {int id=-1; int kind=0; i64 angle=0; double value=-1e9; int ratio=1000;};
    bool enemyBladeReady(int i,int horizon=4)const{
        if(!enemy(i))return false;
        int mainCD=(crown&&holder==i)?29:36,subCD=(crown&&holder==i)?58:72;
        if(u[i].stun_t>horizon||u[i].recovery_t>horizon||u[i].windup_t>horizon)return false;
        return (lo[i].main_w==WEP_BLADE&&tick+ horizon-lastMain[i]>=mainCD)
            || (lo[i].sub_w==WEP_BLADE&&tick+horizon-lastSub[i]>=subCD);
    }
    P combatPred(int i,int dt)const{
        P p=pos(u[i]);
        if(!valid(i)||dt<=0)return p;
        const auto& e=u[i];
        if(e.laser_t>=dt||e.stun_t>=dt||e.recovery_t>=dt)return p;
        int lock=max(int(e.stun_t),int(e.recovery_t));
        int moving=max(0,dt-lock);
        P v=vel[i];
        if(e.windup_t>0){
            if(e.windup_kind==1||e.windup_kind==2){
                int w=min(int(e.windup_t),moving);
                if(len(v)<75)v={};
                P q=p+limited(v,body_base_speed(lo[i].body)*0.9)*w;
                if(moving>e.windup_t+4)q=q+limited(v,body_base_speed(lo[i].body))*min(3,moving-int(e.windup_t)-4);
                p=q;
            }else if(moving>e.windup_t+4)p=p+v*min(3,moving-int(e.windup_t)-4);
        }else if(e.dash_t>0){
            int k=min(moving,int(e.dash_t));
            p=p+vecangle(e.dir,k*2000);
            if(moving>k)p=p+limited(v,body_base_speed(lo[i].body))*(moving-k);
        }else p=p+v*moving;
        P a=pos(e);
        i64 r=radius(lo[i].body);
        if(i!=self&&enemy(i)&&pointseg(a,p,execPos)<r+rad+100){
            P q=toward(execPos,a,r+rad+180);
            if(distance(a,q)<distance(a,p))p=q;
        }
        if(!g.place(p,r,false,false)||!g.step(a,p,r,false,false)){
            auto q=g.engine->phase_terrain({a.x,a.y},{p.x,p.y},r,false);
            p={q.x,q.y};
        }
        return p;
    }
    Aim bladeAim(int delay,int travel,bool moving,i64 oldAngle=-1,int weapon=ACT_PRIMARY)const{
        Aim best;
        bool power=weapon==ACT_PRIMARY&&lo[self].main_w==WEP_BLADE&&future.empower_blade_t>max(0,delay-3);
        double baseDamage=power?5500:3500;
        P from=execPos;
        array<array<P,3>,6> samples{};
        vector<i64> dirs;
        for(int i=0;i<6;i++)if(enemy(i)&&!inSpawn(i)&&u[i].invuln_t<delay+3){
            samples[i]={combatPred(i,delay),combatPred(i,max(0,delay-2)),combatPred(i,delay+2)};
            if(distance(samples[i][0],from)<14000){
                dirs.push_back(direction(samples[i][0]-from));
                dirs.push_back(direction(samples[i][1]-from));
                dirs.push_back(direction(samples[i][2]-from));
            }
        }
        if(payload&&attack)for(int j=0;j<2;j++)if(sites[j].hp>0&&distance(g.site[j],from)<14500)dirs.push_back(direction(g.site[j]-from));
        bool publicTarget=crown&&holder<0&&len(crownVelocity)>180&&distance(crownPos,from)<12500;
        P publicPos=crownPos+crownVelocity*min(7,delay);
        if(publicTarget)dirs.push_back(direction(publicPos-from));
        if(oldAngle>=0)dirs.push_back(oldAngle);
        int n=int(dirs.size());
        for(int i=0;i<n;i++)for(int j=i+1;j<n;j++){
            i64 d=angle_diff_mdeg(dirs[i],dirs[j]);
            if(iabs(d)>15000&&iabs(d)<135000)dirs.push_back(norm_mdeg(dirs[i]+d/2));
        }
        sort(dirs.begin(),dirs.end());
        dirs.erase(unique(dirs.begin(),dirs.end(),[](i64 a,i64 b){return iabs(a-b)<1500;}),dirs.end());
        double stride=speed;
        if(future.windup_t<=0||future.windup_kind>2)stride*=0.5;
        for(i64 raw:dirs){
            i64 ang=oldAngle>=0?norm_mdeg(oldAngle+iclamp(angle_diff_mdeg(oldAngle,raw),-30000LL,30000LL)):raw;
            for(int ratio:{1000,550,0}){
                if(!moving&&ratio!=0)continue;
                P end=from;
                if(moving&&travel>0&&ratio>0){
                    P q=from+vecangle(ang,stride*travel*ratio/1000.0);
                    if(g.step(from,q,rad,false,true))end=q;
                    else{
                        auto e=g.engine->phase_terrain({from.x,from.y},{q.x,q.y},rad,false);
                        end={e.x,e.y};
                    }
                }
                P origin=end+vecangle(ang,rad);
                double value=0;int id=-1;bool kill=false;
                for(int i=0;i<6;i++)if(enemy(i)&&!inSpawn(i)&&u[i].invuln_t<=delay+2){
                    double chance=0;
                    for(int j=0;j<3;j++){
                        P q=samples[i][j];
                        if(Game::in_blade_arc(q.x-origin.x,q.y-origin.y,ang,radius(lo[i].body)))chance+=j==0?0.60:0.20;
                    }
                    if(chance==0)continue;
                    P q=samples[i][0];
                    double dmg=baseDamage;
                    i64 facing=u[i].dir;
                    if(len(vel[i])>250&&u[i].windup_t==0)facing=direction(vel[i]);
                    if(u[i].shield<=0&&iabs(angle_diff_mdeg(facing,direction(q-origin)))<60000)dmg*=1.5;
                    if(u[i].deflect_t>delay&&iabs(angle_diff_mdeg(u[i].dir,direction(origin-q)))<75000)dmg*=0.2;
                    if(crown&&holder==i)dmg*=0.8;
                    double hp=u[i].hp+u[i].shield;
                    double utility=min(dmg,hp+900)/100.0;
                    if(u[i].bless_t>delay)utility*=0.52;
                    if(dmg>=hp&&u[i].bless_t<=delay){utility+=30;kill=true;}
                    if(crown&&holder==i)utility+=26;
                    if(crown&&allyCrown&&distance(pos(u[i]),crownPos)<12000)utility+=10;
                    if(payload&&distance(pos(u[i]),g.cart)<g.cr)utility+=8;
                    if(crown&&mate>=0&&(u[mate].msg&7)==i+1)utility+=5;
                    if(power&&u[self].hp<u[self].max_hp*0.75)utility+=6;
                    value+=chance*utility;id=i;
                }
                if(payload&&attack)for(int i=0;i<2;i++)if(sites[i].hp>0){
                    P q=g.site[i];
                    if(Game::in_blade_arc(q.x-origin.x,q.y-origin.y,ang,1800)){
                        value+=24+(sites[i].owner>=0?10:0);id=i+6;
                    }
                }
                if(publicTarget&&Game::in_blade_arc(publicPos.x-origin.x,publicPos.y-origin.y,ang,600)){value+=22;id=8;}
                if(id<0)continue;
                // Prefer a lateral or stationary swing if an opponent will release its blade first.
                for(int i=0;i<6;i++)if(enemy(i)&&u[i].windup_kind>=1&&u[i].windup_kind<=2&&u[i].windup_t>=3&&u[i].windup_t<=delay){
                    int t=u[i].windup_t;
                    P q=combatPred(i,t);
                    P selfAt=from+(end-from)*clamp((t-3)/double(max(1,travel)),0.0,1.0);
                    double d=distance(q,selfAt);
                    if(d>9000+radius(lo[i].body))continue;
                    i64 ea=u[i].windup_arg0;
                    if(iabs(angle_diff_mdeg(ea,direction(selfAt-q)))>105000)continue;
                    double risk=(u[self].hp+u[self].shield<5500?18:7);
                    if(t<delay&&u[self].hp+u[self].shield<3600)risk+=14;
                    if(u[self].bless_t>t||u[self].invuln_t>t)risk*=0.15;
                    if(kill&&t>=delay)risk*=0.6;
                    value-=risk;
                }
                if(ownCrown&&nearEnemy<12500&&value<75&&!power)value-=20;
                if(ratio==0&&id>=0&&distance(end,goal)>distance(from,goal)+1000)value-=1;
                if(ratio>0)value+=0.001*(distance(from,goal)-distance(end,goal))*0.6;
                if(value>best.value){best={id,0,ang,value,ratio};}
            }
        }
        return best;
    }
    Aim rangedAim(int weapon,int windup=0,i64 oldAngle=-1)const{
        Aim best;
        double speedBolt=weapon==WEP_SNIPER?5000:2000;
        double range=weapon==WEP_SNIPER?80000:50000;
        i64 pr=weapon==WEP_SNIPER?400:500;
        for(int i=0;i<8;i++){
            bool turret=i>=6;int id=i-6;
            if(turret&&(!payload||!attack||sites[id].hp<=0))continue;
            if(!turret&&(!enemy(i)||inSpawn(i)||u[i].invuln_t>windup+5))continue;
            P p=turret?g.site[id]:intercept(execPos,i,speedBolt,3+windup);
            if(distance(p,execPos)>range+rad)continue;
            if(!g.shot(execPos,p,pr,turret?id:-1))continue;
            i64 a=direction(p-execPos);
            if(oldAngle>=0&&iabs(angle_diff_mdeg(oldAngle,a))>max(15000,windup*10000))continue;
            double d=distance(p,execPos);
            double val=(weapon==WEP_SNIPER?50:35)-d/(weapon==WEP_SNIPER?4500:2500);
            if(turret){val+=weapon==WEP_SNIPER?6:4;if(sites[id].owner>=0)val+=5;}
            else {
                if(u[i].shield<=0&&iabs(angle_diff_mdeg(u[i].dir,a))<60000)val+=12;
                if(u[i].deflect_t>3+windup&&iabs(angle_diff_mdeg(u[i].dir,a+180000))<75000)val-=30;
                if(u[i].stun_t>windup+3)val+=15;
                if(crown&&holder==i)val+=22;
                if(payload&&distance(pos(u[i]),g.cart)<g.cr)val+=8;
                if(u[i].hp<2500)val+=10;
                if(weapon==WEP_SNIPER&&d<9000&&nearEnemy<8000)val-=12;
            }
            if(val>best.value)best={i,0,a,val};
        }
        return best;
    }
    int healTarget() const{
        int best=-1;double bv=0;
        for(int i=0;i<6;i++)if(ally(i)&&distance(execPos,pred(i,3))<39500){
            double missing=u[i].max_hp-u[i].hp;
            double v=min(missing,800+u[i].max_hp*0.08);
            if(u[i].grievous_t>3)v*=0.60;
            if(crown&&holder==i)v*=1.2;
            if(missing<700)v=0;
            if(v>bv){bv=v;best=i;}
        }
        return bv>650?best:-1;
    }
    P earlyMortarAim()const{
        struct Arrival{double time;};vector<double> times;
        for(int j=0;j<6;j++)if(enemy(j)){
            double d=distance(pos(u[j]),g.cart);
            double speedJ=body_base_speed(lo[j].body);
            if(len(vel[j])>speedJ*0.9)speedJ=max(speedJ,len(vel[j]));
            if(lo[j].move_s==MOVE_HASTE&&len(vel[j])>speedJ*0.8&&tick<110)speedJ=max(speedJ,body_base_speed(lo[j].body)*1.3);
            double eta=max(0.0,d-g.cr)/max(250.0,speedJ);
            times.push_back(eta);
        }
        sort(times.begin(),times.end());
        double dp=0;
        if(!times.empty())dp+=0.75*max(0.0,60-times[0]);
        if(times.size()>=2)dp+=0.75*max(0.0,60-times[1]);
        if(progress>0&&len(g.cart-cartPrev)>300)dp=max(dp,78.0);
        if(cartSlow>0)dp*=0.85;
        auto p=g.engine->payload_point(iclamp(progress+i64(dp+1),0,1600));
        // Slightly favor the approaching escorts on the rear edge of the future cart.
        auto before=g.engine->payload_point(max(0LL,progress+i64(dp)-12));
        P a{p.first,p.second},b{before.first,before.second};
        if(distance(a,b)>100)a=a+limited(b-a,3500);
        return a;
    }
    Action mortarShot(P pad){
        if(distance(me,pad)>(crown?5500:6000))return act(0);
        double best=14; P hit{};
        vector<P> choices;
        if(payload){
            auto p=g.engine->payload_point(min(1600LL,progress+66));
            choices.push_back(g.cart);choices.push_back({p.first,p.second});
        }else choices.push_back(crownPos);
        for(int i=0;i<6;i++)if(enemy(i)){
            choices.push_back(pos(u[i]));choices.push_back(pred(i,20));choices.push_back(pred(i,45));
        }
        for(P p:choices){
            if(!NavGrid::inside_hex(g.cfg,p.x,p.y,0))continue;
            double v=0;
            for(int i=0;i<6;i++)if(valid(i)){
                P q=pred(i,25);double d=distance(q,p);
                double dmg=max(0.0,20000-16000*d/25000);
                if(d>25000)dmg=0;
                if(enemy(i)&&!inSpawn(i))v+=dmg/350+(dmg>u[i].hp+u[i].shield?16:0);
                if(ally(i))v-=dmg/160;
            }
            if(payload&&!attack&&distance(p,g.cart)<24000)v+=18;
            if(crown&&holder>=0&&enemy(holder)&&distance(p,crownPos)<20000)v+=10;
            if(v>best){best=v;hit=p;}
        }
        if(best>18)return act(9,crown?2:2,hit.x,hit.y);
        return act(0);
    }
    Action decide(){
        const auto& a=future; const auto& l=lo[self];
        if(!a.alive)return act(0);
        target=pickTarget();
        if(crown)goal=crownGoal();else goal=rangeEscortGoal(cartGoal());
        bool flee=ownCrown;
        // Keep aiming through charge and follow the delayed command queue.
        if(a.windup_t>0){
            if(a.windup_kind==1||a.windup_kind==2){
                if(a.windup_t>0){
                    auto z=bladeAim(int(a.windup_t)+3,int(a.windup_t),true,a.windup_arg0,a.windup_kind==1?ACT_PRIMARY:ACT_SECONDARY);
                    if(z.id>=0&&z.value>0)return act(a.windup_kind==1?ACT_PRIMARY:ACT_SECONDARY,z.angle,z.ratio);
                }
                if(a.windup_t>0){
                    if(target>=0)return act(a.windup_kind==1?ACT_PRIMARY:ACT_SECONDARY,direction(pred(target,a.windup_t)-execPos),1000);
                    return act(ACT_MOVE,direction(goal-execPos),1000);
                }
                return walk(goal,flee,false);
            }
            if(a.windup_kind==3||a.windup_kind==4||a.windup_kind==9){
                int kind=a.windup_kind==4?ACT_SECONDARY:ACT_PRIMARY;
                auto z=rangedAim(WEP_SNIPER,int(a.windup_t),a.windup_arg0);
                if(z.id>=0)return act(kind,z.angle,0);
                return act(kind,a.windup_arg0,0);
            }
            if(a.windup_kind==6){
                if(target>=0)return act(ACT_ULT,direction(pos(u[target])-me));
                return act(ACT_ULT,a.windup_arg0);
            }
            if(a.windup_t>0)return act(0);
        }
        if(a.laser_t>0){if(target>=0)return act(ACT_ULT,direction(pos(u[target])-me));return act(0);}
        if(a.stun_t>0||a.recovery_t>0||a.dash_t>0)return act(0);
        int pa=pendingAttack();
        bool freeAttack=a.cd_gcd<=1&&a.windup_t==0;
        bool skillReady=a.cd_skill<=1&&!pending(ACT_SKILL);
        bool defReady=a.cd_def<=1&&!pending(ACT_DEF_SKILL);
        bool moveReady=a.cd_move<=1&&!pending(ACT_MOVE_SKILL);
        bool ultReady=a.sp>=10000&&!pending(ACT_ULT);
        P safeMortar;
        if(mortarEscape(goal,safeMortar)){
            if(moveReady&&l.move_s==MOVE_HASTE&&!a.haste_t&&!a.spawn_haste_t&&distance(me,safeMortar)>10000)return act(ACT_MOVE_SKILL);
            if(ultReady&&l.ult_s==ULT_BLESS&&a.hp<5500&&a.bless_t<8&&u[self].ult_target_cd[ULT_BLESS]<=3){
                for(const auto& w:warnings)if(w.time-tick<=11&&w.time-tick>=3&&distance(me,w.p)<22000)return act(ACT_ULT,self);
            }
            return walk(safeMortar,false);
        }
        double shotRisk=incoming(),hpFrac=double(a.hp)/max(1LL,a.max_hp);
        bool under=nearEnemy<17000||shotRisk>1200;
        bool canFight=(!flee||nearEnemy<8500);
        bool haveBlade=l.main_w==WEP_BLADE||l.sub_w==WEP_BLADE;
        Aim blade;
        if(haveBlade&&freeAttack){
            if(l.main_w==WEP_BLADE&&a.cd_main<=1){blade=bladeAim(7,4,true,-1,ACT_PRIMARY);blade.kind=ACT_PRIMARY;}
            if(l.sub_w==WEP_BLADE&&a.cd_sub<=1){
                auto z=bladeAim(7,4,true,-1,ACT_SECONDARY);z.kind=ACT_SECONDARY;
                if(z.value>blade.value)blade=z;
            }
        }
        if(payload&&attack&&a.stealth_t>5&&blade.value<52&&nearEnemy>6200){
            return walk(cartGoal(),false);
        }
        // Blessing saves low-health teammates and extends control immunity during a crucial fight.
        if(ultReady&&l.ult_s==ULT_BLESS){
            int who=-1;double v=0;
            for(int i=0;i<6;i++)if(ally(i)&&distance(me,pos(u[i]))<59000&&u[i].ult_target_cd[ULT_BLESS]<=3){
                double near=1e9;for(int j=0;j<6;j++)if(enemy(j))near=min(near,distance(pos(u[i]),pos(u[j])));
                double q=(1-double(u[i].hp+u[i].shield)/max(1LL,u[i].max_hp))*100;
                if(near>18000)q-=35;
                if(u[i].stun_t>5)q+=25;
                if(crown&&holder==i){
                    q+=20;
                    if(near<14000&&u[i].hp<u[i].max_hp*0.90)q+=25;
                    for(int j=0;j<6;j++)if(enemy(j)&&u[j].windup_kind==8&&u[j].windup_arg0==i)q+=35;
                }
                if(payload&&distance(pos(u[i]),g.cart)<g.cr&&near<14000&&u[i].hp<0.65*u[i].max_hp)q+=18;
                if(i==self&&shotRisk>2400)q+=15;
                if(q>v){who=i;v=q;}
            }
            if(who>=0&&v>52)return act(ACT_ULT,who);
        }
        if(ultReady&&(l.ult_s==ULT_PHANTOM||l.ult_s==ULT_DEATH)&&!ownCrown){
            int who=-1;double best=-1e9;
            for(int i=0;i<6;i++)if(enemy(i)&&!inSpawn(i)&&u[i].ult_target_cd[l.ult_s]<=3&&u[i].bless_t<17&&u[i].invuln_t<17&&distance(me,pos(u[i]))<(l.ult_s==ULT_DEATH?78000:58000)){
                if(l.ult_s==ULT_PHANTOM&&u[i].unstop_t>18)continue;
                double v=targetPriority(i)+(crown&&holder==i?32:0)-distance(me,pos(u[i]))/6000;
                if(v>best){best=v;who=i;}
            }
            if(who>=0&&(best>0||hpFrac<0.55)&&(!payload||distance(pos(u[who]),g.cart)<30000||nearEnemy<14000))return act(ACT_ULT,who);
        }
        if(ultReady&&l.ult_s==ULT_LASER&&target>=0&&distance(me,pos(u[target]))<70000&&!ownCrown){
            P q=pred(target,18);
            if(u[target].stun_t>22||distance(me,q)>28000||distance(me,q)<5000)return act(ACT_ULT,direction(q-me));
        }
        if(defReady&&l.def_s==DEF_GROWTH&&hpFrac<0.78&&a.growth_t==0&&a.max_hp-a.hp>1700){
            if(!under||hpFrac<0.60||blade.value<45||ownCrown)return act(ACT_DEF_SKILL,self);
        }
        if(defReady&&l.def_s==DEF_SHIELD){
            int who=self;double val=under?1-hpFrac:0;
            for(int i=0;i<6;i++)if(ally(i)&&distance(me,pos(u[i]))<15500&&u[i].shield<1200){
                double q=1-double(u[i].hp)/max(1LL,u[i].max_hp);
                if(crown&&holder==i)q+=0.15;
                if(q>val){val=q;who=i;}
            }
            for(int i=0;i<6;i++)if(ally(i)&&distance(me,pos(u[i]))<15500&&u[i].shield<1000){
                double nearest=1e9;
                for(int j=0;j<6;j++)if(enemy(j))nearest=min(nearest,distance(pos(u[i]),pos(u[j])));
                double q=1-double(u[i].hp)/max(1LL,u[i].max_hp);
                if(nearest<15500)q+=0.30;
                if(crown&&holder==i&&nearest<21000)q+=0.24;
                if(payload&&distance(pos(u[i]),g.cart)<g.cr&&nearest<21000)q+=0.14;
                if(q>val){val=q;who=i;}
            }
            if(val>0.24&&u[who].shield<1400)return act(ACT_DEF_SKILL,who);
        }
        if(defReady&&l.def_s==DEF_DEFLECT&&a.hp+a.shield<9500&&!(payload&&attack&&lo[3].body==BODY_LARGE&&lo[4].body==BODY_LARGE)){
            int who=-1;double best=1e30;
            for(int i=0;i<6;i++)if(enemyBladeReady(i,6)){
                P q=combatPred(i,5);
                double d=distance(execPos,q);
                double now=distance(me,pos(u[i]));
                if(d<10500&&now<14500&&d<best){
                    if(blade.value>80&&a.hp+a.shield>5000&&u[i].hp+u[i].shield<4500)continue;
                    best=d;who=i;
                }
            }
            if(who>=0)return act(ACT_DEF_SKILL,direction(combatPred(who,4)-execPos));
        }
        if(defReady&&l.def_s==DEF_DEFLECT&&shotRisk>900){
            double minD=1e30;i64 aim=a.dir;
            for(auto& p:proj)if(p.team!=teamForObs()&&p.kind!=3){
                P q{p.x,p.y},v{p.vx,p.vy};
                double d=distance(me,q);
                if(d<minD&&dot(me-q,v)>0&&pointseg(q,q+v*8,me)<rad+p.radius+1200){minD=d;aim=direction(q-me);}
            }
            if(minD<23000)return act(ACT_DEF_SKILL,aim);
            for(int i=0;i<6;i++)if(enemy(i)&&u[i].windup_kind>=1&&u[i].windup_kind<=2&&u[i].windup_t>=3&&distance(me,pos(u[i]))<8500)return act(ACT_DEF_SKILL,direction(pos(u[i])-me));
        }
        if(payload&&!attack&&tick<12&&skillReady&&l.main_w==WEP_BLADE&&a.empower_blade_t<=3)return act(ACT_SKILL);
        // Deployment: secure the two independent guns before committing to the cart.
        if(payload&&!attack){
            int id=assignedTower;
            if(sites[2].ready>tick)openingMortar=true;
            if(id==1&&!openingMortar&&tick<145&&sites[2].hp>0&&sites[2].ready<=tick+3&&nearEnemy>18000){
                P pad=g.site[2];
                if(g.interact(execPos,pad)){
                    P aim=earlyMortarAim();
                    return act(9,2,aim.x,aim.y);
                }
                P dst=around(pad,me,4700,2600,true);
                if(l.move_s==MOVE_DASH&&moveReady){
                    i64 d=direction(dst-execPos);
                    for(int off:{0,10000,-10000,20000,-20000,35000,-35000}){
                        i64 a=norm_mdeg(d+off);P q=execPos+vecangle(a,6000);
                        bool crosses=false;
                        for(const auto& e:g.cfg.payload.ledges){
                            P l{e[0],e[1]},r{e[2],e[3]};double z=max(1.0,len(r-l));
                            double da=cross(r-l,execPos-l)*e[4]/z,db=cross(r-l,q-l)*e[4]/z;
                            if(da<rad&&db>rad+250&&pointseg(execPos,q,l)+pointseg(execPos,q,r)<distance(l,r)+10000)crosses=true;
                        }
                        if(crosses&&g.dash(execPos,q,rad)&&distance(q,dst)+2500<distance(execPos,dst))return act(ACT_MOVE_SKILL,a);
                    }
                    // Approach the one-way ledge before spending the dash.
                    if(!NavGrid::segment_hits_wall(g.cfg,execPos.x,execPos.y,dst.x,dst.y,rad-1))
                        return act(ACT_MOVE,d,1000);
                }
                return walk(dst,false,false);
            }
            if(sites[id].owner<0&&(tick<430||(distance(me,g.site[id])<13000&&distance(g.cart,g.site[id])<45000&&nearEnemy>17000))){
                P pad=g.site[id];
                bool canRepair=sites[id].hp>0||nearEnemy>13000;
                if(canRepair&&g.interact(execPos,pad))return act(sites[id].hp>0?9:10,id);
                if(canRepair&&nearEnemy>6500){
                    P p=around(pad,toward(pad,me,4200),4500,2600,true);
                    return walk(p,false);
                }
            }
            int other=1-id;
            if(sites[other].owner<0&&nearEnemy>20000&&distance(me,g.site[other])<18000){
                if(g.interact(execPos,g.site[other]))return act(sites[other].hp>0?9:10,other);
                return walk(around(g.site[other],me,4500,2600,true));
            }
            for(int i=0;i<2;i++)if(sites[i].owner>=0&&sites[i].hp<12500&&nearEnemy>20000&&g.interact(execPos,g.site[i])&&distance(g.cart,g.site[i])<44000){
                return act(10,i);
            }
        }
        // Safe large heals first when health is low; otherwise prioritize immediate damage.
        if(freeAttack&&(l.main_w==WEP_STAFF||l.sub_w==WEP_STAFF)){
            int h=healTarget();int kind=l.main_w==WEP_STAFF?ACT_PRIMARY:ACT_SECONDARY;
            bool ready=(kind==ACT_PRIMARY?a.cd_main:a.cd_sub)<=1;
            if(h>=0&&ready&&(u[h].hp<u[h].max_hp*0.55||!under||blade.value<30)){
                if(!ownCrown||nearEnemy>9000||hpFrac<0.33)return act(kind,h);
            }
        }
        if(skillReady&&l.main_w==WEP_BLADE){
            bool use=nearEnemy<14500||ownCrown&&nearEnemy<33000;
            if(payload&&attack)for(int i=0;i<2;i++)if(sites[i].hp>0&&distance(me,g.site[i])<13500)use=true;
            if(use&&a.empower_blade_t<=3&&(!a.spawn_haste_t||nearEnemy<9500))return act(ACT_SKILL);
        }
        if(skillReady&&l.main_w==WEP_ENERGY&&nearEnemy<42000)return act(ACT_SKILL);
        if(skillReady&&l.main_w==WEP_SNIPER&&nearEnemy<65000&&!a.double_ready_t)return act(ACT_SKILL);
        if(skillReady&&l.main_w==WEP_STAFF){
            P best;double value=23;
            vector<P> cands;
            for(int i=0;i<6;i++)if(valid(i)&&distance(me,pos(u[i]))<58000)cands.push_back(pred(i,13));
            for(P p:cands){
                double v=0;
                for(int i=0;i<6;i++)if(valid(i)){
                    P q=pred(i,13);double d=distance(q,p);
                    if(d<3000+radius(lo[i].body)){
                        if(enemy(i)&&!u[i].unstop_t)v+=35-(len(vel[i])>250?12:0)+(u[i].windup_t>10?18:0);
                        if(ally(i))v+=9+min(20.0,(u[i].max_hp-u[i].hp)/100.0);
                    }
                }
                if(v>value){value=v;best=p;}
            }
            if(value>23)return act(ACT_SKILL,best.x,best.y);
        }
        if(moveReady&&l.move_s==MOVE_HASTE&&!a.spawn_haste_t&&!a.haste_t){
            if(distance(me,goal)>18000||a.slow_t>0||(ownCrown&&nearEnemy<29000)||(!ownCrown&&target>=0&&distance(me,pos(u[target]))>7500&&distance(me,pos(u[target]))<35000))return act(ACT_MOVE_SKILL);
        }
        if(moveReady&&l.move_s==MOVE_STEALTH){
            bool mark=false;for(auto& p:proj)if(p.kind==3&&p.target_slot==self)mark=true;
            for(int i=0;i<6;i++)if(enemy(i)&&(u[i].windup_kind==7||u[i].windup_kind==8)&&u[i].windup_arg0==self)mark=true;
            bool approach=payload&&attack&&nearEnemy>8500&&nearEnemy<32000&&a.stealth_t<=3&&(a.slow_t>0||a.hp<a.max_hp*0.72||distance(me,g.cart)>g.cr);
            if(payload&&attack&&nearEnemy>11000&&a.stealth_t<=3&&a.slow_t>0)approach=true;
            if(mark||(ownCrown&&nearEnemy<22000&&a.slow_t>0)||approach)return act(ACT_MOVE_SKILL);
        }
        if(freeAttack&&!pending(ACT_SKILL)){
            Aim best;
            if(haveBlade&&blade.id>=0&&blade.value>(ownCrown?(u[self].empower_blade_t>7?42:72):18)&&canFight){
                best=blade;
            }
            for(int k=ACT_PRIMARY;k<=ACT_SECONDARY;k++){
                int w=k==ACT_PRIMARY?l.main_w:l.sub_w;
                if((k==ACT_PRIMARY?a.cd_main:a.cd_sub)>1)continue;
                if(w==WEP_ENERGY||w==WEP_SNIPER){
                    if(ownCrown&&nearEnemy>8500)continue;
                    Aim z=rangedAim(w,w==WEP_SNIPER?16:0);z.kind=k;
                    if(z.value>best.value)best=z;
                }
            }
            if(best.id>=0&&best.value>15){
                int w=best.kind==ACT_PRIMARY?l.main_w:l.sub_w;
                return act(best.kind,best.angle,w==WEP_BLADE?best.ratio:0);
            }
            if(l.main_w==WEP_STAFF||l.sub_w==WEP_STAFF){
                int kind=l.main_w==WEP_STAFF?ACT_PRIMARY:ACT_SECONDARY;
                int h=healTarget();
                if(h>=0&&(kind==ACT_PRIMARY?a.cd_main:a.cd_sub)<=1&&(!ownCrown||nearEnemy>12500))return act(kind,h);
            }
        }
        if(crown){
            if(!ownCrown&&mhp>0&&mcd<=3&&distance(me,mpos)<5200&&!pending(9)){
                Action m=mortarShot(mpos);if(m.kind)return m;
            }
            if(!ownCrown&&!allyCrown&&holder<0)goal=crownPos;
            if(!ownCrown&&target>=0&&distance(me,pos(u[target]))<13000&&distance(me,crownPos)>5000){
                // Fight an accessible pursuer or a contested crown holder rather than running past a lethal opportunity.
                if(holder==target||allyCrown||distance(pos(u[target]),crownPos)<20000){
                    if(haveBlade)goal=pred(target,4);
                }
            }
            if(!ownCrown&&haveBlade&&target>=0&&enemy(target)&&distance(me,pos(u[target]))<8500&&blade.id<0&&a.cd_main>9&&l.main_w==WEP_BLADE&&!allyCrown){
                if(crownPos==pos(u[target]))goal=pos(u[target]);
            }
            return walk(goal,ownCrown);
        }
        int tid=towerTarget();
        if(payload&&attack&&tid>=0){
            double dc=distance(me,g.site[tid]),cc=distance(g.cart,g.site[tid]);
            int escorts=0;for(int i=0;i<6;i++)if(i!=self&&ally(i)&&distance(pos(u[i]),g.cart)<g.cr+15000)escorts++;
            bool canSiege=haveBlade&&dc<10500&&cc<21000&&nearEnemy>7500&&escorts>=1;
            if(canSiege){
                goal=around(g.site[tid],me,5500,2500);
                return walk(goal,false);
            }
        }
        if(payload&&!attack&&sites[2].hp>0&&sites[2].ready<=tick+3&&g.interact(me,g.site[2])&&!pending(9)){
            Action m=mortarShot(g.site[2]);if(m.kind)return m;
        }
        if(payload&&attack&&sites[2].hp>0&&sites[2].ready<=tick+3&&g.interact(me,g.site[2])&&!pending(9)){
            Action m=mortarShot(g.site[2]);if(m.kind)return m;
        }
        if(payload){
            P hp{g.cfg.hp_item_x,g.cfg.hp_item_y},sp{g.cfg.sp_item_x,g.cfg.sp_item_y};
            if(hpOn&&distance(me,hp)<17000&&a.hp<a.max_hp*0.72&&(!attack||slot==2||distance(g.cart,hp)<24000))goal=hp;
            if(spOn&&distance(me,sp)<15000&&a.sp<7600&&(!attack||slot==2||distance(g.cart,sp)<22000))goal=sp;
            if(target>=0&&haveBlade&&!inSpawn(target)){
                double d=distance(me,pos(u[target]));
                double dc=distance(pos(u[target]),g.cart);
                if(d<(l.main_w==WEP_BLADE?18500:8000)&&dc<g.cr+5500){
                    if((!attack||distance(me,g.cart)<g.cr-1000||dc<g.cr)&&l.main_w==WEP_BLADE)goal=pred(target,4);
                }
            }
        }
        return walk(goal,false);
    }
    void play(){
        while(readFrame()){
            Action a=decide();
            a.msg=target>=0&&crown?target+1:0;
            if(!u[self].alive){a=act(0);queue.clear();}
            cout<<a.kind<<' '<<a.arg0<<' '<<a.arg1<<' '<<a.arg2<<' '<<a.msg<<'\n'<<flush;
            queue.push_back(a);if(queue.size()>3)queue.pop_front();
        }
    }
};

int main(){
    ios::sync_with_stdio(false);cin.tie(nullptr);
    string header=line();
    if(header=="HEXARENA_TURRET 1")return turret::run(TurretPolicy{});
    Player p;
    if(!p.readHeader(header))return 0;
    p.handshake();p.play();return 0;
}


