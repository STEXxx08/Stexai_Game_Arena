// p4
// Positions, angles and durations use the same units as the observations.
// In Payload slot zero is always the viewer. In Crown every slot is absolute.
#include "hexarena.hpp"
#include <bits/stdc++.h>
using namespace std;
using namespace hexarena;
using U=UnitObs;
using A=Action;
struct V{
    double x=0,y=0;
    V(){}
    V(double x,double y):x(x),y(y){}
    V operator+(V b)const{return {x+b.x,y+b.y};}
    V operator-(V b)const{return {x-b.x,y-b.y};}
    V operator*(double d)const{return {x*d,y*d};}
    double dot(V b)const{return x*b.x+y*b.y;}
    double cross(V b)const{return x*b.y-y*b.x;}
    double sq()const{return dot(*this);}
    double len()const{return sqrt(sq());}
    V unit()const{return *this*(1/max(1.,len()));}
    V side()const{return {-y,x};}
    int ang()const{return ((int)round(atan2(y,x)*57295.779513)+360000)%360000;}
};
V dir(int a){return V(cos_mdeg(a),sin_mdeg(a))*.0001;}
double dist(V a,V b){return (a-b).len();}
double seg(V a,V b,V p){V d=b-a;return dist(p,a+d*clamp((p-a).dot(d)/max(1.,d.sq()),0.,1.));}
struct Line {V a,b;int s;};
struct Site{V p;int hp=0,ready=0,owner=-1;};
bool crown,defend,meleeLobby;
int team,seat,me,T,rad,base,holder,progress,boost,boostTimer,blow=-1000,mcd;
Config cfg;
Loadout lo[6];
U u[6];
V P[6],lastP[6],vel[6],cart,gem,bomb,hpPos,spPos;
int R[6],lastSeen[6],hpOn,spOn,hpT,spT,scores[3];
Site site[3];
vector<Rect> boxes;
vector<Line> ledges;
vector<V> gates,route,points;
vector<double> arc;
vector<vector<double>> path;
vector<ProjObs> bullets;
bool alive(int i){return u[i].alive&&u[i].visible;}
bool foe(int i){return alive(i)&&u[i].team!=u[me].team;}
bool ally(int i){return alive(i)&&u[i].team==u[me].team;}
int bodyR(int b){return b==0?1500:b==1?1000:600;}
bool rect(V a,V b,const Rect &w,int r){
    if(max(a.x,b.x)<w.x0-r||min(a.x,b.x)>w.x1+r||max(a.y,b.y)<w.y0-r||min(a.y,b.y)>w.y1+r)return false;
    V d=b-a, c=V(w.x0+w.x1,w.y0+w.y1)-a*2;
    return abs(c.cross(d))<=abs(d.y)*(w.x1-w.x0+2*r)+abs(d.x)*(w.y1-w.y0+2*r);
}
bool blocks(V a,V b,Line l,int r,bool shot){
    V d=l.b-l.a;
    if(shot&&d.cross(b-a)*l.s>=0)return false;
    if(d.cross(a-l.a)*d.cross(b-l.a)<0&&(b-a).cross(l.a-a)*(b-a).cross(l.b-a)<=0)return true;
    return seg(l.a,l.b,a)<r||seg(l.a,l.b,b)<r||seg(a,b,l.a)<r||seg(a,b,l.b)<r;
}
bool clear(V a,V b,int shot=0,int skip=-1){
    int r=shot?shot:rad-2;
    for(auto &w:cfg.walls)if(rect(a,b,w,r))return false;
    if(crown){
        for(V g:gates)if((shot||(dist(a,g)>=22000&&(a-g).dot(b-a)<0))&&seg(a,b,g)<22000+r)return false;
        if(!shot&&max(a.sq(),b.sq())>pow(21700-r,2)&&seg(a,b,{})<45000+r){
            int n=1+int(dist(a,b)/850);
            for(int i=0;i<=n;i++){V p=a+(b-a)*(double(i)/n);if(cfg.lake.wet(p.x,p.y,r))return false;}
        }
    }else{
        if(!shot)for(auto &w:cfg.waters)if(rect(a,b,w,r))return false;
        for(auto l:ledges)if(blocks(a,b,l,r,shot))return false;
        for(int j=0;j<2;j++)if(j!=skip&&seg(a,b,site[j].p)<1800+r)return false;
        if(shot&&seg(a,b,cart)<3700+r)return false;
    }
    return true;
}
// Precompute distances between obstacle corners and bridge entrances.
// Only the two moving endpoints are connected again during a frame.
void graph(){
    auto add=[](V v){if(NavGrid::inside_hex(cfg,v.x,v.y,rad)&&clear(v,v)){
        for(V g:gates)if(dist(g,v)<22000+rad)return;
        points.push_back(v);
    }};
    int r=rad+180;
    boxes=cfg.walls;
    boxes.insert(boxes.end(),cfg.waters.begin(),cfg.waters.end());
    for(auto w:boxes)for(int x:{int(w.x0)-r,int(w.x1)+r})for(int y:{int(w.y0)-r,int(w.y1)+r})add(V(x,y));
    for(auto l:ledges)for(V v:{l.a,l.b})for(int k=0;k<8;k++)add(v+dir(k*45000)*(r*1.52));
    if(crown){
        for(int k=0;k<36;k++)add(dir(k*10000)*(45000+r+400));
        for(int a:{90000,210000,330000})for(int j:{-1,0,1})for(int d:{21700-r-350,45000+r+300})
            add(dir(a)*d+dir(a).side()*(j*(4700-r-70)));
        for(V g:gates)for(int k=0;k<18;k++)add(g+dir(k*20000)*(22000+r+500));
        add({});
    }else for(int j=0;j<2;j++)for(int k=0;k<8;k++)add(site[j].p+dir(k*45000)*(2200+r));
    int n=points.size();
    path.assign(n,vector<double>(n,1e8));
    for(int i=0;i<n;i++)for(int j=0;j<=i;j++)if(clear(points[i],points[j]))
        path[i][j]=path[j][i]=dist(points[i],points[j]);
    for(int k=0;k<n;k++)for(int i=0;i<n;i++)if(path[i][k]<1e7)for(int j=0;j<n;j++)
        path[i][j]=min(path[i][j],path[i][k]+path[k][j]);
}
V nav(V a,V b){
    if(clear(a,b))return b;
    int n=points.size();double best=1e12;V ans=b;
    vector<pair<int,double>> ends;
    for(int j=0;j<n;j++)if(clear(points[j],b))ends.emplace_back(j,dist(points[j],b));
    for(int i=0;i<n;i++){
        V v=points[i];double d=dist(a,v);
        if(d<65||!clear(a,v))continue;
        double h=1e10+dist(v,b)*3;
        for(auto [j,w]:ends)h=min(h,path[i][j]+w);
        if(h+d<best){best=h+d;ans=v;}
    }
    return ans;
}
V track(double p){
    if(arc.empty())return cart;
    double v=clamp(p/1600,0.,1.)*arc.back();
    for(int j=1;j<(int)arc.size();j++)if(arc[j]>=v)return route[j-1]+(route[j]-route[j-1])*((v-arc[j-1])/max(1.,arc[j]-arc[j-1]));
    return route.back();
}
// Independent sentry instance. Several motion estimates vote on a firing line.
// Piercing shots can hit multiple opponents, so score their total instead.
int turretAI(const turret::Observation&o){
    static V prev[3],vel1[3],lastCart;
    static int seen[3]={-2,-2,-2},focus=-1,heading=-1;
    V a(o.x,o.y),body(o.cart_x,o.cart_y),drift=body-lastCart;
    lastCart=body;
    if(drift.len()>500)drift={};
    bool high=o.burst==3;
    int speed=high?3000:2000,r=high?800:500;
    struct Candidate {V rel;double weight,size;int id;};
    vector<Candidate> samples;
    for(int i=0;i<3;i++){
        auto e=o.units[i];if(!e.visible||e.spawn)continue;
        V p(e.x,e.y),v=seen[i]==o.t-1?p-prev[i]:V();
        prev[i]=p;seen[i]=o.t;
        if(v.len()>1500)v={};
        V trend=vel1[i]*.35+v*.65;
        vel1[i]=trend;
        double d=dist(a,p);
        double weight=(1.+(i==focus?.15:0))*(1.+clamp((5500.-e.hp-e.shield)/5000.,0.,1.));
        if(d>65000)weight*=.13;
        if(e.invulnerable>d/speed)weight*=.05;
        if(e.deflect>d/speed)weight*=.28;
        double size=bodyR(e.body)+r-120;
        for(int k=0;k<4;k++){
            V velocity=k==0?v:k==1?trend*.74:k==2?V():drift;
            double prior=k==0?.53:k==1?.22:k==2?.17:.08;
            if(k==3&&dist(p,body)>18000)continue;
            V q=p;
            for(int j=0;j<4;j++)q=p+velocity*(max(0.,dist(a,q)/speed+1.32-e.stun));
            bool blocked=false;
            for(auto &w:o.walls)if(rect(a,q,Rect{w[0],w[1],w[2],w[3]},r)){blocked=true;break;}
            for(auto &l:o.ledges)if(blocks(a,q,{V(l[0],l[1]),V(l[2],l[3]),int(l[4])},r,true)){blocked=true;break;}
            V center=body+drift*min(17.,dist(a,body)/speed+1.);
            double cover=!high&&seg(a,q,center)<3700+r&&dist(a,center)<dist(a,q)+2300?.13:1.;
            double pr=weight*prior*cover*(blocked?.06:1.)/(1+dist(q,a)/41000.);
            samples.push_back({q-a,pr,size,i});
        }
    }
    double best=-1;int ans=-1,id=-1;
    for(auto s:samples){
        V d=s.rel.unit();int h=d.ang();
        double total[3]{};
        for(auto t:samples){
            double miss=abs(d.cross(t.rel));
            if(d.dot(t.rel)>0&&miss<t.size)total[t.id]+=t.weight*(1-.4*pow(miss/t.size,2));
        }
        double val=high?total[0]+total[1]+total[2]:max({total[0],total[1],total[2]});
        if(heading>=0)val/=1+.000003*abs(angle_diff_mdeg(heading,h));
        if(val>best){best=val;ans=h;id=s.id;}
    }
    if(ans>=0){focus=id;heading=ans;}
    return ans;
}

Game ground;
void terrain(){
    ground.cfg=cfg;
    auto &g=ground.cfg;
    g.crown=crown;
    for(V v:gates)g.crown_gates.push_back({i64(v.x),i64(v.y),22000,false});
    g.payload.v3=g.payload.enabled=g.payload.use_guns=!crown;
    for(auto l:ledges)g.payload.ledges.push_back({int(l.a.x),int(l.a.y),int(l.b.x),int(l.b.y),l.s});
    for(int i:{0,1})g.payload.towers.push_back({int(site[i].p.x),int(site[i].p.y)});
}
V motion(V a,V d){
    Game::PhasePoint p{int(a.x),int(a.y)},q{p.x+int(d.x),p.y+int(d.y)};
    auto f=ground.phase_terrain(p,q,rad,false);
    return V(f.x,f.y);
}
A queue3[3];
int boostUntil=0;
int speed(U &v,int shift=4){
    int pct=100+50*((v.haste_t>=shift)+(v.spawn_haste_t>=shift)+(v.phantom_t>=shift)+(boostUntil>T+shift))+25*(v.empower_blade_t>=shift)-28*(v.slow_t>=shift);
    return base*pct/100/(v.deflect_t>=shift?2:1);
}
V pos;
U z;
// Replay our last three queued inputs against the current public terrain.
// This estimates the next legal action. Hits and body contacts are corrected
// from the next observation, never assumed to be known ahead of time.
void predict(){
    ground.cart_x=cart.x;ground.cart_y=cart.y;
    z=u[me];pos=P[me];
    for(int k=0;k<3;k++){
        A a=queue3[k];
        int sp=speed(z,k+2);
        bool busy=z.stun_t||z.recovery_t;
        if(z.stun_t)z.stun_t--;
        if(z.recovery_t)z.recovery_t--;
        if(z.dash_t){pos=pos+dir(z.dir)*2000;z.dash_t--;continue;}
        if(busy)continue;
        V delta;
        if(z.windup_t){
            if(z.windup_kind<=2&&(a.kind==z.windup_kind+1||a.kind==1)){
                int h=a.arg0;
                if(a.kind!=1){
                    h=norm_mdeg(z.windup_arg0+iclamp(angle_diff_mdeg(z.windup_arg0,h),-30000,30000));
                    z.windup_arg0=h;z.dir=h;
                }
                delta=dir(h)*int(sp*clamp<i64>(a.arg1,0,1000)/2000);
            }
            if(--z.windup_t==0&&z.windup_kind!=8)z.recovery_t=4;
        }else if(a.kind==1){
            delta=dir(a.arg0)*int(sp*(a.arg1?a.arg1:1000)/1000);
            z.dir=a.arg0;
        }else if(a.kind){
            // A pending turn input can outlive an interrupted blade.
            // Do not forecast another windup while its weapon is unavailable.
            if((a.kind==2||a.kind==3)&&
               (z.cd_gcd>k+1||(a.kind==2?z.cd_main:z.cd_sub)>k+1))continue;
            z.spawn_haste_t=0;
            if(a.kind==2||a.kind==3){
                int weap=a.kind==2?lo[me].main_w:lo[me].sub_w;
                z.cd_gcd=10;
                if(a.kind==2)z.cd_main=36;else z.cd_sub=72;
                if(weap==2){z.windup_kind=a.kind-1;z.windup_t=4;z.windup_arg0=z.dir=a.arg0;}
                if(weap==3)z.recovery_t=4;
                if(weap==0)z.recovery_t=2;
            }
            if(a.kind==4){z.cd_skill=100;if(lo[me].main_w==2)z.empower_blade_t=60;
                if(lo[me].main_w==3){z.windup_kind=5;z.windup_t=10;}
            }
            if(a.kind==5){
                z.cd_move=100;z.slow_t=0;
                if(lo[me].move_s==2)z.haste_t=100;
                if(lo[me].move_s==0){z.dash_t=2;pos=pos+dir(a.arg0)*2000;z.dir=a.arg0;}
            }
            if(a.kind==6){z.cd_def=100;if(lo[me].def_s==0){z.deflect_t=14;z.dir=a.arg0;}}
            if(a.kind==7){z.sp=0;if(lo[me].ult_s!=3){z.windup_t=16;z.windup_kind=8;}}
            if(a.kind==9&&a.arg0==2)z.recovery_t=6;
        }
        if(delta.sq()>0)pos=motion(pos,delta);
    }
}
V ahead(int i,double t){
    double ticks=min(t,18.);
    if(u[i].stun_t||u[i].recovery_t||u[i].laser_t)return P[i];
    if(u[i].windup_t)ticks=min(ticks,u[i].windup_t*1.);
    if(u[i].dash_t)ticks=min(ticks,u[i].dash_t*1.+1.);
    return P[i]+vel[i]*ticks;
}
double danger(V q,V d,int a);
double spacing(V q,V d,V goal);
A walk(V goal){
    V w=nav(pos,goal)-pos;
    int a=w.ang(),s=speed(z);
    if(!crown&&seg(pos,pos+w,cart)<3700+rad&&w.len()>3000){
        V c=cart-pos;
        double offset=asin(clamp((4000+rad)/max(1.,c.len()),0.,1.))*57295.78;
        int sign=c.cross(w)>0?1:-1;
        if(abs(c.cross(w.unit()))<320)sign=seat==0?-1:1;
        a=norm_mdeg(c.ang()+int(offset+1500)*sign);
        w=dir(a)*w.len();
    }
    if(w.len()<40)return {};
    double best=1e20;A ans;
    for(int k=0;k<25;k++){
        int ang=(a+360000+(k%2?1:-1)*15000*((k+1)/2))%360000;
        V d=dir(ang);double step=min((double)s,w.len());
        V q=pos+d*step;
        if(!NavGrid::inside_hex(cfg,q.x,q.y,rad)||!clear(pos,q))continue;
        if(!crown&&seg(pos,q,cart)<3699+rad)continue;
        double cost=step-w.unit().dot(d)*step;
        for(int i=0;i<6;i++)if(i!=me&&alive(i)){
            double r=R[i]+rad;
            if(dist(q,ahead(i,3))<r)cost+=1200;
        }
        for(auto &b:bullets)if(b.team!=u[me].team&&b.kind!=3){
            V v(b.vx,b.vy),p=V(b.x,b.y)+v*3;
            V rel=v-d*s;
            double j=clamp((pos-p).dot(rel)/max(1.,rel.sq()),0.,8.);
            double f=dist(p+rel*j,pos)-rad-b.radius;
            if(f<180)cost+=(b.kind==0?3500:7000)*(1-j*.07)*min(1.,(180-f)/400.);
        }
        if(crown&&T>105)cost+=danger(q,d,ang);
        if(!crown){
            cost+=danger(q,d,ang);
            if(defend)cost+=spacing(q,d,goal);
        }
        if(cost<best){best=cost;ans={1,ang,clamp(int(step*1000/s),1,1000)};}
        if(best<1)break;
    }
    if(!ans.kind)ans={1,a,1000};
    return ans;
}

// Predict each opponent's next possible melee window from public windups.
int mainReady[6],subReady[6],gcdReady[6];
int swordWait(int i){
    int r=1000;
    if(lo[i].main_w==2)r=mainReady[i]-T;
    if(lo[i].sub_w==2)r=min(r,subReady[i]-T);
    return max({r,gcdReady[i]-T,int(u[i].windup_t+u[i].recovery_t),int(u[i].stun_t)});
}
bool facing(V ray,int a,int deg=67000){return abs(angle_diff_mdeg(ray.ang(),a))<deg;}
int myWait(){
    int w=lo[me].main_w==2?z.cd_main:1200;
    if(lo[me].sub_w==2)w=min(w,int(z.cd_sub));
    return max(w,(int)z.cd_gcd)-4;
}
// Choose a swing covering several targets. Subsequent inputs may rotate the blade by 30 degrees.
A blade(){
    bool starting=!z.windup_t;
    int act=starting?(z.cd_main<=4&&lo[me].main_w==2?2:3):z.windup_kind+1;
    int left=starting?4:(int)z.windup_t;
    int sp=speed(z)/2;
    int bestAng=z.windup_arg0,forward=1000;
    double best=-1e8;
    struct Aim{V delta;int rad;double value;bool post;};
    Aim aim[16];int n=0;
    for(int i=0;i<6;i++)if(foe(i)&&dist(pos,P[i])<21000&&u[i].invuln_t<left+3){
        V e=ahead(i,3)-pos;
        V v=ahead(i,(starting?7:3+left-1))-pos;
        int reach=5900+rad+R[i];
        if(crown){
            // Opponents running straight into us will stop at body contact.
            V direct=P[i]-pos;
            double contact=R[i]+rad+200;
            if(vel[i].dot(direct)<0&&direct.len()>R[i]+rad&&direct.dot(v)<direct.len()*contact&&
               seg(P[i],P[i]+vel[i]*7,pos)<contact+300){
                v=direct.unit()*contact;
                if(direct.dot(e)<direct.len()*contact)e=v;
            }
        }
        if(e.len()<3000&&v.dot(e)<0)v=e;
        if(u[i].windup_t==0&&vel[i].dot(e)<0&&v.len()<rad+R[i]+800)v=e.unit()*(rad+R[i]+800);
        double pr=1.+.35*(i==holder)+.2*(u[i].hp+u[i].shield<=3500)+.25*(u[i].stun_t>left+2);
        if(u[i].bless_t>left+3)pr*=.26;
        if(u[i].deflect_t>left+3&&facing(pos-P[i],u[i].dir,78000))pr*=.35;
        bool closing=e.dot(vel[i])<-.3*e.len()*body_base_speed(lo[i].body);
        if(starting){
            if(e.len()>reach+sp*4+(closing?(meleeLobby?min(2850.,vel[i].len()*3.1):min(1800.,vel[i].len()*2.)):0)-220)continue;
            if(v.len()>reach+sp*4+(crown?90:350)&&e.len()>reach-(crown?750:500))continue;
        }
        aim[n++]={v,R[i],.7*pr,false};
        aim[n++]={e,R[i],.3*pr,false};
    }
    if(!crown&&!defend)for(int i=0;i<2;i++)if(site[i].hp&&dist(site[i].p,pos)<7600+rad+4*sp){
        aim[n++]={site[i].p-pos,1800,.68,true};
    }
    if(n==0)return {};
    int step=starting?5000:3000;
    for(int k=starting?0:-30000;k<(starting?360000:30001);k+=step){
        int a=starting?k:norm_mdeg(z.windup_arg0+k);
        V d=dir(a);double score=0;double nearest=1e9;
        for(int j=0;j<n;j++){
            auto m=aim[j];V e=m.delta;
            double len=e.len(),along=d.dot(e),co=along/max(1.,len);
            if(co<(crown?-.03:.05))continue;
            double move=clamp(along-rad-m.rad-140.,0.,1.*left*sp);
            V diff=e-d*(rad+move);
            double l=diff.len(),margin=5900+m.rad-l;
            double fit=d.dot(diff)/max(1.,l);
            double angular=crown?(l<=m.rad?.95:clamp((fit-.205)/.16,0.,1.)):clamp((fit-.12)/.22,0.,1.);
            double hit=angular*clamp(.65+margin/1100.,0.,1.);
            score+=m.value*(hit*(1+co*.16)+co*.18);
            if(co>.52)nearest=min(nearest,len-m.rad-rad);
        }
        for(int i=0;i<6;i++)if(foe(i)&&u[i].windup_t>=4&&u[i].windup_kind<=2&&dist(P[i],pos)<11500)
            score+=max(-.3,d.dot((P[i]-pos).unit()))*(z.deflect_t?.36:.09);
        if(score>best){best=score;bestAng=a;forward=nearest>sp*left*.70?1000:0;}
    }
    if(starting&&best<(crown?.24:.11))return {};
    return {act,bestAng,starting?0:forward};
}


V intercept(){
    // Project the next contact with the cart. Use only visible bodies.
    int escort=0,block=0;
    for(int i=0;i<6;i++)if(alive(i)&&dist(cart,P[i])<17500){
        if(foe(i))escort++;else block++;
    }
    double adv=escort-block>=2?84:escort>block?48:escort==block?20:0;
    if(T<105){
        double eta=100;
        for(int i=3;i<6;i++)if(foe(i)){
            double s=max(vel[i].len(),body_base_speed(lo[i].body)*1.);
            eta=min(eta,max(0.,dist(cart,P[i])-14500)/s);
        }
        adv=clamp((63-eta)*1.42,0.,94.);
    }
    V c=track(progress+adv);
    if(T<180){
        V h=(track(progress+adv+18)-c).unit();
        return c+h*2800;
    }
    return c;
}
V escortPos(){
    V f=(track(progress+32)-track(progress-7)).unit();
    V t=track(progress+31);
    V side=f.side();
    V d=seat==1?f*10900:(side*(seat?7600:-7600)+f*6600);
    V q=cart+d;
    if(!clear(q,q)||!NavGrid::inside_hex(cfg,q.x,q.y,rad))q=t;
    if(dist(pos,cart)>25000){
        int n=0;
        for(int j=1;j<=2;j++)if(ally(j)&&dist(P[j],cart)<16000)n++;
        if(n)q=track(progress+min(120.,(dist(cart,pos)-15000)/base*(n==1?.63:1.15)));
        else q=cart;
    }
    return q;
}
bool closestPickup(V v){
    double myTime=dist(P[me],v)/speed(z);
    for(int i=0;i<6;i++)if(ally(i)&&i!=me){
        double t=dist(P[i],v)/body_base_speed(lo[i].body);
        if(t<myTime-2||((abs(t-myTime)<=2)&&i<me))return false;
    }
    return true;
}
bool planItems(V &goal,double dc,double nd){
    double dh=dist(pos,hpPos),ds=dist(pos,spPos);
    if(hpOn||hpT<min(56.,dh/speed(z))){
        int missing=0;
        for(int i=0;i<6;i++)if(ally(i)){
            missing+=min(u[i].max_hp-u[i].hp,u[i].max_hp*(me==i?10:3)/10);
        }
        double detour=dh+dist(hpPos,cart)-dc;
        if((dh<11200||(dh<28000&&missing>=3200)||(progress<730&&dh<59000&&detour<21000))
           &&(missing>1700||dh<8200||nd<15500)&&closestPickup(hpPos)){
            goal=hpPos;return true;
        }
    }
    if(spOn||spT<min(75.,ds/speed(z))){
        double detour=ds+dist(spPos,cart)-dc;
        if((ds<14300||(ds<24900&&nd>19000&&dc>20000)||(ds<58000&&detour<15200&&dc>32000))&&
            (z.sp<9550||ds<8400)&&closestPickup(spPos)){
            goal=spPos;return true;
        }
    }
    return false;
}
// The first attacker pressures the sentry while the other two escort.
// On defense one seat deploys at the first bend. The other crosses
// the upper ledge to fire the mortar and then deploys the second sentry.
A payloadGoal(V &goal,int near,double nd,int target){
    double dc=dist(pos,cart);
    goal=defend?track(progress+(dc>40000?75:22)):escortPos();
    if(defend){
        bool launch=site[2].hp>0&&site[2].ready<=T+3&&T<2325;
        if(launch&&dist(pos,site[2].p)<5930){
            V m=intercept();
            return {9,2,int(m.x),int(m.y)};
        }
        int pad=seat;
        if(site[pad].owner>=0||progress>(pad?1290:695))pad=-1;
        if(pad>=0&&!site[pad].hp&&(dc<41000||nd<29000))pad=-1;
        if(launch&&((seat==1&&T<(lo[me].move_s==0?145:440))||(T>250&&dc>34500&&dist(pos,site[2].p)<24000&&nd>26500))){
            goal=site[2].p;
            return {};
        }
        if(pad>=0){
            V p=site[pad].p;
            goal=p+(pos-p).unit()*3900;
            if(dist(pos,p)<5960)return {site[pad].hp?9:10,pad};
            return {};
        }
        if(planItems(goal,dc,nd))return {};
    }else{
        if(seat==0&&site[0].hp&&T<460&&progress<525&&z.spawn_haste_t==0){
            V p=site[0].p;
            goal=p+V(1200,-3900);
            if(near>=0&&dist(P[near],p)<14000&&nd<16000)goal=ahead(near,4);
            return {};
        }
        if(planItems(goal,dc,nd))return {};
    }
    if(defend&&seat==0&&T<395&&site[0].owner>=0&&progress<490&&nd>14500){
        goal=track(max(510,progress+30));
        return {};
    }
    if(near>=0&&nd<20200){
        int i=near;
        if(target>=0&&dist(pos,P[target])<nd+2600)i=target;
        if((dist(P[i],cart)<17700&&dc<24700)||(nd<11600&&dc<36000&&myWait()<14)){
            goal=ahead(i,4);
            if(dc>13700&&dist(goal,cart)>15000&&nd>9200)
                goal=cart+(goal-cart).unit()*12500;
        }
    }
    if(!defend&&nd>17500&&seat==0)for(int j=0;j<2;j++)if(site[j].hp&&dist(site[j].p,cart)<23500&&dc<21000){
        goal=site[j].p+(cart-site[j].p).unit()*6700;
    }
    return {};
}


V escape(V src,int mate){
    // Search safe lanes without committing to an isolated corner of the island.
    V goal=pos;double best=-1e12;
    static int prev=-1;int picked=prev;
    for(int a=0;a<360000;a+=15000){
        V d=dir(a),p=pos;
        double value=0;
        for(int k=1;k<=4;k++){
            V q=pos+d*(k*5100.);
            if(!NavGrid::inside_hex(cfg,q.x,q.y,rad+50)||!clear(p,q))break;
            p=q;
            double danger=0,minD=58000;
            for(int i=0;i<6;i++)if(foe(i)){
                double dd=dist(q,ahead(i,3+k*3));
                minD=min(dd,minD);
                danger+=max(0.,25000.-dd)*(swordWait(i)<8*k?1.25:.66);
            }
            double v=minD*.85-danger*.4+1550*k;
            if(ally(mate))v-=.51*dist(q,P[mate]);
            else v-=.22*dist(q,gates[team]);
            if(prev!=-1)v+=d.dot(dir(prev))*1800;
            if(blow>T+3&&blow<T+50)v-=max(0.,25600.-dist(q,bomb))*1.5;
            if(boost||boostTimer<70)v-=q.len()*.27;
            if(v>best){best=v;goal=q;picked=a;}
        }
    }
    prev=picked;
    if(dist(pos,goal)<1)goal=pos+(pos-src).unit()*5000;
    return goal;
}
// Split possession duties: keep the holder near support, let the
// partner engage pursuers. Fall back to the public crown location.
V lakeGoal(int near,double nd,int target,bool own){
    int mate=me^1;
    double dc=dist(pos,gem);
    V q=gem;
    double md=ally(mate)?dist(pos,P[mate]):200000;
    if(own){
        if(me==holder){
            bool weak=nd<30000&&(myWait()>7||!ally(mate)||z.hp+z.shield<3100);
            if(near>=0&&nd<15500&&myWait()<=4&&u[near].bless_t<5&&
               (u[near].hp+u[near].shield<=3600||md<13500||swordWait(near)>7||z.deflect_t>7||z.cd_def<=4))
                return ahead(near,5);
            if(nd<31000&&(weak||nd<19500))return escape(P[near],mate);
            if(md>18000&&ally(mate))q=P[mate];
            else if(nd>25500&&pos.len()>21500)q={};
            else q=gates[team]*.68;
        }else{
            q=ahead(holder,6);
            if(u[holder].msg>=80&&u[holder].msg<92){
                V h=dir((u[holder].msg-80)*30000);
                V p=ahead(holder,3)+h*3100;
                if(clear(P[holder],p))q=p;
            }
            if(target>=0&&dist(P[target],gem)<23500&&dc<38000)q=ahead(target,5);
            if(near>=0&&nd<12000&&md<33000)q=ahead(near,4);
            if(myWait()>10&&nd<10000&&md<16000&&z.hp<3900)q=escape(P[near],mate);
        }
    }else{
        if(holder>=0&&dc<20000)q=ahead(holder,5);
        if(near>=0&&nd<12500&&(dc>14500||dist(P[near],gem)<13500)&&holder>=0&&myWait()<6)q=ahead(near,5);
        if(near>=0&&nd<14500&&myWait()>9&&z.deflect_t<5&&swordWait(near)<5&&holder!=-1&&dc>6500)q=escape(P[near],mate);
        if(holder==-1&&dc<16000)q=gem;
    }
    if((boost||boostTimer<min(55.,pos.len()/900.))&&pos.len()<19500&&gem.len()<36000&&(holder!=-1||dc>6500))q=V();
    return q;
}

// Defensive reaction to attacks whose release tick is known.
A react(){
    if(z.stun_t>0||z.windup_t||z.recovery_t)return {};
    for(int i=0;i<6;i++)if(foe(i)&&u[i].windup_t){
        U &e=u[i];int left=e.windup_t-3,kind=e.windup_kind;
        if(kind==8&&e.windup_arg0==me&&z.unstop_t<left+3){
            if(lo[me].move_s==1&&z.cd_move<=4&&left>=1&&left<=10)return {5};
            if(left==1){
                // Blink uses the facing after motion, before defensive skills and attacks.
                int a=norm_mdeg(z.dir+180000);
                if(z.cd_def<=4&&lo[me].def_s==0)return {6,a};
                if(z.cd_def<=4&&lo[me].def_s==1)return {6,me};
                if(z.cd_gcd<=4&&lo[me].sub_w==2&&z.cd_sub<=4)return {3,a};
                if(z.cd_gcd<=4&&lo[me].main_w==2&&z.cd_main<=4)return {2,a};
            }
        }
        if(kind==7&&e.windup_arg0==me&&lo[me].move_s==1&&left>0&&left<5&&z.cd_move<=4)return {5};
    }
    return {};
}
double danger(V q,V d,int a){
    double score=0;
    for(int i=0;i<6;i++)if(foe(i)){
        auto &e=u[i];
        if(e.windup_t==4&&e.windup_kind<=2&&dist(pos,P[i])<14500){
            V b=ahead(i,4);
            V v=q-b;
            if(v.len()<6100+rad+R[i]&&facing(v,e.windup_arg0,117000)){
                score+=2700;
                if(z.shield==0&&facing(v,a,65000))score+=2300;
                if(z.deflect_t>4&&facing(b-q,a,70000))score-=2400;
            }
        }
        if(e.windup_kind==5&&e.windup_t>=4&&z.unstop_t<=4&&z.deflect_t<=4){
            V x(e.windup_arg0,e.windup_arg1);
            double l=dist(x,q+d*speed(z)*min(4LL,e.windup_t-4));
            score+=min(3200.,max(0.,3500.+rad-l)*2);
        }
        if(e.laser_t>4||(e.windup_t>0&&e.windup_kind==6)){
            V f=dir(e.dir);V p=q-P[i];
            if(p.dot(f)>0&&p.dot(f)<142000){
                double l=abs(p.cross(f));
                if(l<6000+rad)score+=clamp(5200+rad-l,0.,6000.)*(e.laser_t>0?3.:1.);
            }
        }
    }
    return score;
}

// Messages 22 and 31..33 announce trap and staff reservations.
// Use a common team seat number even though each observer sees itself first.
int seatOf(int i){return crown?i:i==0?seat:i<=seat?i-1:i;}
// Trap placement uses publicly committed motions and contact points.
A trap(){
    if(z.cd_skill>4||lo[me].main_w!=3||z.spawn_haste_t>4)return {};
    V point[6];double weight[6]{};
    double closest=1e8;
    for(int i=0;i<6;i++)if(foe(i))closest=min(closest,dist(P[i],pos));
    for(int i=0;i<6;i++)if(alive(i)&&dist(pos,P[i])<64500){
        U &e=u[i];
        int locked=max({e.recovery_t,e.stun_t,e.laser_t,e.windup_t>0?e.windup_t+4:0LL});
        double t=locked>0?min(4LL,e.windup_t):11;
        V v=vel[i];
        if(v.len()>1050)v=v.unit()*1000;
        V q=P[i]+v*t;
        if(!clear(P[i],q))q=P[i]+v*3;
        if(i==me)q=pos;
        if(!locked&&i!=me){
            V victim;
            double near=18000;
            for(int j=0;j<6;j++)if(alive(j)&&u[j].team!=e.team&&dist(P[j],P[i])<near){
                near=dist(P[j],P[i]);victim=j==me?pos:ahead(j,6);
            }
            if(near<14000&&(lo[i].main_w==2||lo[i].sub_w==2)){
                if(v.dot(victim-P[i])>0&&dist(q,P[i])>dist(victim,P[i])-2000)
                    q=victim+(P[i]-victim).unit()*2500;
                else q=q*.7+P[i]*.3;
            }
        }
        point[i]=q;
        if(foe(i)){
            weight[i]=e.unstop_t>=13||e.stun_t>35||e.deflect_t>=13?0:locked>=8?7:locked>=4?5.4:3.9;
            if(R[i]<950&&locked<3)weight[i]*=.65;
            if(dist(q,pos)>31000&&locked<6)weight[i]*=.40;
        }else{
            weight[i]=.65+(e.hp<e.max_hp-850?1.75:0)+(e.grievous_t>13?1.2:0);
            if(closest>33000&&e.hp>e.max_hp-750)weight[i]*=.4;
        }
    }
    V chosen;double best=0;
    for(int i=0;i<6;i++)if(weight[i])for(int j=i;j<6;j++)if(weight[j]&&dist(point[i],point[j])<8750){
        V q=(point[i]+point[j])*.5;
        if(dist(q,pos)>59700)continue;
        double v=0;
        for(int k=0;k<6;k++)if(weight[k]){
            double d=dist(point[k],q);
            v+=weight[k]*clamp((3700+R[k]-d)/2150.,0.,1.)*(1-d/14500.);
        }
        for(int k=0;k<6;k++)if(ally(k)&&k!=me){
            if(u[k].windup_kind==5&&u[k].windup_t&&dist(q,V(u[k].windup_arg0,u[k].windup_arg1))<6700)v=0;
            if(u[k].msg==22&&dist(P[k],pos)<28000)v*=.25;
        }
        if(v>best){chosen=q;best=v;}
    }
    if(best>=3.72)return {4,int(chosen.x),int(chosen.y),0,22};
    return {};
}
A staff(){
    bool main=lo[me].main_w==3&&z.cd_main<=4;
    bool sub=lo[me].sub_w==3&&z.cd_sub<=4;
    if((!main&&!sub)||z.cd_gcd>4)return {};
    int heal=-1;double best=0;
    for(int i=0;i<6;i++)if(ally(i)&&dist(pos,ahead(i,3))<39800){
        double missing=u[i].max_hp-u[i].hp;
        for(int k=0;k<6;k++)if(ally(k)&&k!=me&&u[k].msg==31+seatOf(i))missing-=1500;
        if(missing<640)continue;
        double v=min(800+u[i].max_hp*.08,missing)*(2.-u[i].hp*1./u[i].max_hp);
        if(u[i].grievous_t>=4)v*=.75;
        if(u[i].bless_t>18)v*=.55;
        if(u[i].stun_t>=4)v*=1.6;
        if(v>best){heal=i;best=v;}
    }
    if(heal!=-1)return {main?2:3,heal,0,0,31+seatOf(heal)};
    return {};
}


double spacing(V q,V d,V goal){
    double value=0;
    double dc=dist(pos,cart);
    V futureMe=pos+d*(speed(z)*6.);
    bool inRange=dc<15500;
    int wait=myWait();
    double shift=dist(futureMe,cart);
    if(inRange&&shift>14500&&dist(goal,cart)<18100)
        value+=clamp(shift-14500.,0.,4000.)*.26;
    for(int i=0;i<6;i++)if(alive(i)&&i!=me){
        V p=ahead(i,7);
        double now=dist(pos,p),after=dist(futureMe,p);
        if(now>20000)continue;
        if(ally(i)){
            if(now<7800&&dc<23000)value+=.09*max(0.,6350.-after);
            continue;
        }
        int r=R[i]+rad+5950;
        if(u[i].windup_kind==5&&u[i].windup_t>=4&&z.unstop_t<=4){
            V g(u[i].windup_arg0,u[i].windup_arg1);
            V h=q+d*(speed(z)*(u[i].windup_t-4));
            value+=min(4000.,1.8*max(0.,3500+rad-dist(h,g)));
        }
        if(wait>=8&&swordWait(i)<7&&now<r+5500&&u[i].stun_t<5&&z.bless_t<12){
            double scale=lo[me].main_w==3?.38:.24;
            value+=max(0.,r+1000-after)*scale;
            if(after<r&&facing(q-p,d.ang(),67000))value+=420;
        }
        if(wait<4&&now<r+4700&&u[i].invuln_t<8&&u[i].bless_t<8){
            value+=.18*clamp(after-r+1600.,0.,4500.);
        }
    }
    return value;
}
A decide(){
    if(!alive(me)){for(auto &a:queue3)a={};return {};}
    predict();
    if(z.stun_t||z.recovery_t)return {};
    int target=-1,near=-1;
    double best=1e12,nd=1e12;
    for(int i=0;i<6;i++)if(foe(i)){
        double d=dist(pos,ahead(i,3)),h=d+(u[i].hp+u[i].shield)*.65+(u[i].bless_t>6?22000:0)-(i==holder?8000:0);
        if(d<nd){nd=d;near=i;}
        if(h<best){best=h;target=i;}
    }
    if(z.windup_t)return z.windup_kind<=2?blade():A{};
    if(!crown){
        if(A r=react();r.kind)return r;
    }
    bool own=crown&&holder>=0&&ally(holder);
    bool opening=crown&&T<108&&holder==-1;
    V goal=gem;
    if(!crown){
        A task=payloadGoal(goal,near,nd,target);
        if(task.kind)return task;
    }else if(!opening)goal=lakeGoal(near,nd,target,own);
    bool flee=blow>=T+3&&blow<T+67&&dist(bomb,pos)<25400&&z.invuln_t<blow-T&&z.bless_t<blow-T;
    if(flee){
        double best=-1e9;V exitGoal;
        for(int k=0;k<24;k++){
            V d=dir(15000*k);
            double length=min(27000.,max(4000.,speed(z)*(blow-T-2.)));
            double reach=0;
            for(int j=1;j<=5;j++){
                V p=pos+d*(length*j*.2);
                if(!NavGrid::inside_hex(cfg,p.x,p.y,rad)||!clear(pos,p))break;
                reach=length*j*.2;
            }
            V p=pos+d*reach;
            double val=min(25600.,dist(p,bomb))-.17*dist(p,goal);
            if(val>best&&reach>0){best=val;exitGoal=p;}
        }
        if(best>-1e8)goal=exitGoal;
    }
    // Save the first defender's dash for the long ledge above the sentry.
    if(defend&&seat==0&&T<230&&lo[me].move_s==MOVE_DASH&&site[0].owner<0){
        int side=site[0].p.x<0?-1:1;
        if(z.cd_skill<=4&&T<40)return {4};
        if(pos.y<-60000)return walk(V(side*24800.,-58500.));
        if(pos.y<-35658){
            if(pos.y>=-39900&&z.cd_move<=4)return {5,108000+(side<0?0:-36000)};
            return walk(V(side*37300.,-37400.));
        }
    }
    if(defend&&lo[me].move_s==0&&z.cd_move<=4&&pos.y<-67751){
        int sign=site[2].p.x>0?1:-1;
        if(pos.x*sign>-26300&&pos.x*sign<26440+(-67751-pos.y)*.38665){
            bool right=goal.x*sign>29500;
            V forward=right?V(sign*.995,.10):V(0,1);
            double gap=right?(26440+(-67751-pos.y)*.38665-pos.x*sign):(-67751-pos.y);
            if(gap<3950)return {5,forward.ang()};
            if(T<50&&z.cd_skill<=4&&lo[me].main_w==2)return {4};
            return {1,forward.ang(),1000};
        }
    }
    // Bless before a disabling hit lands. It can also rescue a partner
    // after the target is stunned, but never count on casting while stunned.
    if(crown&&z.sp>=9990&&lo[me].ult_s==ULT_BLESS){
        double best=0;int which=-1;
        for(int i=0;i<6;i++)if(ally(i)&&u[i].ult_target_cd[3]<=4&&dist(pos,ahead(i,3))<57900){
            double danger=0;bool pinned=u[i].stun_t>6;
            for(int j=0;j<6;j++)if(foe(j)){
                if(u[j].windup_kind==8&&u[j].windup_t>=4&&u[j].windup_arg0==i)pinned=true;
                if(u[j].windup_kind==7&&u[j].windup_t&&u[j].windup_arg0==i)danger+=.9;
                double d=dist(ahead(j,4),ahead(i,4));
                if(d<13500&&swordWait(j)<13&&u[j].stun_t<4)danger+=.32;
                if(d<9400&&u[j].windup_kind<=2&&u[j].windup_t>=4)danger+=.55;
            }
            double lost=1.-u[i].hp*1./u[i].max_hp;
            if(!pinned&&danger<.01&&lost<.65)continue;
            double v=lost+danger+(pinned?1.3:0)+(i==holder?.32:0)+(me==i?.11:0)-(u[i].shield>1000?.26:0);
            if(v>best){best=v;which=i;}
        }
        if(which>=0&&best>(T>2770?.46:.82))return {7,which};
    }
    if(z.cd_move<=4&&lo[me].move_s==1&&nd>11000&&nd<34000&&T>120&&!z.spawn_haste_t&&z.cd_skill>4)return {5};
    if(z.cd_move<=4&&lo[me].move_s==2&&(z.spawn_haste_t<=4||nd<15500)&&(dist(pos,goal)>15000||nd<15000))return {5};
    if((!crown||T>=44)&&lo[me].main_w==2&&z.cd_skill<=4&&(z.spawn_haste_t<=4||nd<18500)&&(nd<22500||((T<80||!crown)&&dist(goal,pos)>72000)||opening||flee||(!crown&&T<50)))return {4};
    if(flee&&nd>8500&&dist(bomb,pos)<23000&&blow-T<53)return walk(goal);
    if(z.cd_def<=4){
        if(crown&&lo[me].def_s==0){
            for(int i=0;i<6;i++)if(foe(i)&&u[i].windup_kind==8&&u[i].windup_arg0==me&&u[i].windup_t>=4&&u[i].windup_t<=7)
                return {6,int(norm_mdeg(z.dir+180000))};
        }
        if(lo[me].def_s==0&&nd<13000&&near>=0&&swordWait(near)<=9)return {6,(P[near]-pos).ang()};
        if(lo[me].def_s==1&&((opening&&T>=59)||(!opening&&nd<27000)))return {6,me};
        if(lo[me].def_s==2&&z.hp<z.max_hp-1000)return {6,me};
    }
    if(opening&&T<(meleeLobby?86:88))return walk(gem);
    if(z.sp>=9985&&lo[me].ult_s==3){
        int bless=-1;double pr=1e9;
        for(int i=0;i<6;i++)if(ally(i)&&u[i].ult_target_cd[3]<=4&&dist(pos,P[i])<59000){
            double v=u[i].hp*1./u[i].max_hp-(i==me?.05:0)-(u[i].stun_t>5?.35:0);
            if(v<pr){pr=v;bless=i;}
        }
        if(bless>=0&&(pr<.45||(T>2820&&pr<.86)))return {7,bless};
    }
    if(z.sp>=9985&&lo[me].ult_s==2){
        double value=0;int tg=-1;
        for(int i=0;i<6;i++)if(foe(i)&&u[i].ult_target_cd[2]<=4&&u[i].unstop_t<15&&dist(pos,ahead(i,3))<59400&&u[i].invuln_t<24){
            // Slots are absolute in Crown. Reserve a ghost target through
            // the three queued commands, until the public windup is visible.
            if(crown&&ally(me^1)&&u[me^1].msg==40+i)continue;
            double d=dist(pos,P[i]);
            double v=23000+(crown&&i==holder?72000:0)+min(d,30000.)*.25-(u[i].stun_t>16?12000:0);
            if(!crown)v-=max(0.,dist(cart,P[i])-23500)*1.25;
            if(!crown&&defend&&T<2040&&dist(cart,pos)<14500&&dist(cart,P[i])>30000)v-=18000;
            if(!crown){
                if(dist(P[i],cart)<20000)v+=8200;
                if(lo[i].main_w==3)v+=5500;
                for(auto l:ledges)if(blocks(pos,P[i],l,rad,false))v-=99000;
            }
            if(nd<9500&&z.hp<6000&&myWait()<5)v-=45000;
            if(crown&&i!=holder&&holder!=-1&&!own&&dist(gem,P[i])>33000)v-=45000;
            if(crown&&nd<12000&&myWait()<7)v-=85000;
            if(meleeLobby&&d<10500&&swordWait(i)<8&&u[i].stun_t<5)v-=95000;
            if(meleeLobby&&holder==me&&z.hp<3600&&nd<19000)v-=60000;
            if(v>value){value=v;tg=i;}
        }
        if(tg>=0)return {7,tg};
    }
    if(lo[me].main_w==3&&(seat!=2||T%2==0||z.hp<3000)){
        if(A a=trap();a.kind)return a;
    }
    if(opening&&dist(gem,pos)<3200&&dist(gem,pos)>1060)return walk(gem);
    if(myWait()<=0&&nd<19000){
        auto a=blade();if(a.kind)return a;
    }else if(myWait()<=0&&!crown&&!defend&&(dist(pos,site[0].p)<12000||dist(pos,site[1].p)<12000)){
        auto a=blade();if(a.kind)return a;
    }
    if(lo[me].main_w==3||nd>15000||z.cd_main>13){
        if(A a=staff();a.kind)return a;
    }
    if(crown&&mcd<=3&&site[2].hp>0&&dist(pos,site[2].p)<5350&&gem.len()>35000&&holder>=0&&!own&&nd>14000)
        return {9,2,int(gem.x),int(gem.y)};
    if(crown&&(boost||boostTimer<25)&&pos.len()<12500&&holder!=me&&gem.len()<38000)goal=V();
    if(!crown&&lo[me].main_w==3&&nd<14200&&myWait()>7&&dist(goal,hpPos)>500&&dist(goal,spPos)>500){
        V d=(pos-P[near]).unit();
        if(dist(pos,cart)<18000&&dist(P[near],cart)<16000){
            V q=cart+d*11900;
            if(clear(pos,q))goal=q;
        }
    }
    for(int i=0;i<6;i++)if(foe(i)&&u[i].windup_t>=4&&u[i].windup_kind==5&&z.unstop_t<5&&z.deflect_t<6){
        V e(u[i].windup_arg0,u[i].windup_arg1);
        if(dist(e,pos)<4200+rad){
            if(z.cd_def<=4&&lo[me].def_s==0)return {6,(P[i]-pos).ang()};
            V d=(pos-e).unit();
            if(d.len()<.5)d=(pos-P[i]).unit();
            goal=pos+d*6000;
        }
    }
    if(near>=0&&nd<12000&&z.deflect_t>4&&swordWait(near)<14)goal=ahead(near,3);
    return walk(goal);
}
string line(){string s;getline(cin,s);return s;}
void mapread(){
    int nw,nwtr;
    cin>>nw>>nwtr;
    cfg.walls.resize(nw);cfg.waters.resize(nwtr);
    for(auto &w:cfg.walls)cin>>w.x0>>w.y0>>w.x1>>w.y1;
    for(auto &w:cfg.waters)cin>>w.x0>>w.y0>>w.x1>>w.y1;
    int n;cin>>n;line();
    while(n-->0){
        istringstream ss(line());string tag;ss>>tag;
        if(tag=="LAKE"){cfg.lake.on=true;ss>>cfg.lake.cx>>cfg.lake.cy>>cfg.lake.inner>>cfg.lake.outer>>cfg.lake.bridge_half;}
        else if(tag=="ITEM_POS")ss>>hpPos.x>>hpPos.y>>spPos.x>>spPos.y;
        else if(tag=="MORTAR")ss>>site[2].p.x>>site[2].p.y;
        else if(tag=="GATES"||tag=="TRACK"||tag=="LEDGE"||tag=="SITES"){
            int count;ss>>count;n-=count;
            while(count-->0){
                istringstream r(line());
                V a,b;int j;
                if(tag=="SITES"){r>>j>>a.x>>a.y;site[j].p=a;}
                else{
                    r>>a.x>>a.y;
                    if(tag=="TRACK"){arc.push_back(route.empty()?0:arc.back()+dist(a,route.back()));route.push_back(a);}
                    if(tag=="GATES")gates.push_back(a);
                    if(tag=="LEDGE"){r>>b.x>>b.y>>j;ledges.push_back({a,b,j});}
                }
            }
        }
    }
}
void readFrame(int n){
    while(n-->0){
        istringstream r(line());string tag;r>>tag;int j,k;
        if(tag=="CART")r>>cart.x>>cart.y>>j>>k>>progress;
        if(tag=="CROWN")r>>gem.x>>gem.y>>holder;
        if(tag=="SITE"){r>>j>>k;r>>site[j].hp>>site[j].ready>>site[j].owner;}
        if(tag=="BOOST"){
            int oldTimer=boostTimer;
            r>>boost>>boostTimer;
            if(oldTimer<50&&boostTimer>550&&alive(me)){
                if(hypot(u[me].x,u[me].y)<rad+2600)boostUntil=T+120;
                else if(alive(me^1)&&hypot(u[me^1].x,u[me^1].y)<R[me^1]+2600)boostUntil=T+60;
            }
        }
        if(tag=="MORTAR"){r>>j>>site[2].hp>>mcd>>k;if(j==2){r>>bomb.x>>bomb.y;if(blow<T)blow=T+59;}}
        if(tag=="NOTICE"){r>>j>>k;if(k==1){r>>bomb.x>>bomb.y;blow=j+60;}}
    }
    for(int i=0;i<6;i++)if(alive(i)){
        P[i]=V(u[i].x,u[i].y);
        vel[i]=(T>0&&T==lastSeen[i]+1&&dist(P[i],lastP[i])<2200)?P[i]-lastP[i]:V();
        lastSeen[i]=T;lastP[i]=P[i];
        if(u[i].windup_t&&u[i].windup_kind<=2){
            int start=T+u[i].windup_t-5;
            if(u[i].windup_kind==1)mainReady[i]=start+(holder==i&&crown?29:36);
            else subReady[i]=start+(holder==i&&crown?58:72);
            gcdReady[i]=start+10;
        }
    }
}
void printLo(Loadout a,bool tur=false){
    cout<<a.body<<' '<<a.main_w<<' '<<a.sub_w<<' '<<a.move_s<<' '<<a.def_s<<' '<<a.ult_s<<(tur?" TURRET_AI":"")<<endl;
}
void readLos(){for(auto &a:lo)cin>>a.body>>a.main_w>>a.sub_w>>a.move_s>>a.def_s>>a.ult_s;line();}
int main(){
    ios::sync_with_stdio(false);cin.tie(nullptr);
    string magic,mode,mask;int proto,rev,absid,nt,ns,s,f,c;
    cin>>magic>>proto;
    if(magic=="HEXARENA_TURRET")return turret::run(turretAI);
    cin>>mode>>rev;
    crown=mode=="crown";
    cin>>cfg.steps>>cfg.hex_r>>cfg.hex_h>>cfg.spawn_r>>cfg.zone_x>>cfg.zone_y>>cfg.zone_r>>cfg.hp_item_x>>cfg.sp_item_x>>cfg.item_r;
    cin>>team>>seat>>absid>>nt>>ns>>s>>f>>c>>mask;
    me=crown?absid:0;defend=!crown&&team==1;
    mapread();for(int j=0;j<7;j++)line();
    Loadout init{BODY_SMALL,WEP_BLADE,WEP_BLADE,MOVE_HASTE,
                 seat?DEF_DEFLECT:DEF_SHIELD,seat?ULT_PHANTOM:ULT_BLESS,true};
    if(!crown){
        bool support=!defend&&seat==1;
        init={BODY_LARGE,support?WEP_STAFF:WEP_BLADE,WEP_BLADE,
              defend?MOVE_DASH:MOVE_HASTE,defend&&seat==1?DEF_SHIELD:DEF_GROWTH,
              support?ULT_BLESS:ULT_PHANTOM,true};
    }
    printLo(init,defend);
    readLos();
    cout<<0<<endl;
    line();
    printLo(lo[me]);
    readLos();
    for(int i=0;i<6;i++)R[i]=bodyR(lo[i].body);
    if(crown){
        int blades=0;
        for(int j=0;j<6;j++)if(j/2!=team&&lo[j].main_w==WEP_BLADE)blades++;
        // In a fight between six sword users, start the first swing earlier.
        meleeLobby=blades==4;
    }
    rad=R[me];base=body_base_speed(lo[me].body);
    terrain();graph();
    int left,zone,prog,np,ne;
    while(cin>>T>>left>>nt){
        for(int i=0;i<nt;i++)cin>>scores[i];
        cin>>zone>>prog>>hpOn>>hpT>>spOn>>spT>>np>>ne;
        for(auto &v:u)cin>>v.vis_slot>>v.team>>v.visible>>v.alive>>v.x>>v.y>>v.dir
            >>v.hp>>v.max_hp>>v.shield>>v.sp>>v.stun_t>>v.windup_t>>v.windup_kind>>v.recovery_t>>v.dash_t>>v.laser_t
            >>v.deflect_t>>v.invuln_t>>v.unstop_t>>v.stealth_t>>v.respawn_t>>v.bless_t
            >>v.cd_main>>v.cd_sub>>v.cd_gcd>>v.cd_skill>>v.cd_move>>v.cd_def>>v.bounty>>v.msg>>v.deflect_dir>>v.windup_arg0>>v.windup_arg1
            >>v.slow_t>>v.spawn_haste_t>>v.overload_t>>v.empower_blade_t>>v.double_fire_cd
            >>v.ult_target_cd[0]>>v.ult_target_cd[1]>>v.ult_target_cd[2]>>v.ult_target_cd[3]
            >>v.haste_t>>v.phantom_t>>v.double_ready_t>>v.shield_t>>v.growth_t>>v.grievous_t;
        bullets.resize(np);
        for(auto &p:bullets)cin>>p.kind>>p.team>>p.x>>p.y>>p.vx>>p.vy>>p.radius>>p.target_slot;
        line();readFrame(ne);
        A a=decide();
        if(crown&&alive(me)){
            if(a.kind==7&&lo[me].ult_s==ULT_PHANTOM)a.msg=40+a.arg0;
            else if(queue3[2].kind==7&&lo[me].ult_s==ULT_PHANTOM)a.msg=40+queue3[2].arg0;
            else if(queue3[1].kind==7&&lo[me].ult_s==ULT_PHANTOM)a.msg=40+queue3[1].arg0;
            else if(holder==me&&a.kind==1)a.msg=80+((norm_mdeg(a.arg0)+15000)/30000)%12;
        }
        if(!a.msg)for(int j:{1,2})if(queue3[j].msg&&queue3[j].kind>=2&&queue3[j].kind<=4)a.msg=queue3[j].msg;
        queue3[0]=queue3[1];queue3[1]=queue3[2];queue3[2]=a;
        cout<<a.kind<<' '<<a.arg0<<' '<<a.arg1<<' '<<a.arg2<<' '<<a.msg<<'\n'<<flush;
    }
}

