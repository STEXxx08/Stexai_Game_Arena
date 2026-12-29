#define CROWN_PROFILE 4
#define CROWN_RELEASE_ROSTER 1
// HexArena S2 unified Crown protocol. Install in workspace/bots/crown.
// AI is selected at compile time, no external files, sockets, wall clock, or judge internals.
#include "hexarena.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <queue>
#include <sstream>
#include <string>
#include <vector>
using namespace hexarena;
// Shared long-range response. All positions come from public observations.
// x,y estimate where the three already submitted actions will leave us.
namespace s2_evade {
template<class Clear, class Open>
Action sniper(const UnitObs& u, const std::vector<ProjObs>& shots, int body, int move, int def,
              i64 x, i64 y, int self, Clear clear, Open open, int horizon=16) {
    if (!u.alive || u.stun_t>3 || u.dash_t>3 || u.laser_t>3 || u.recovery_t>3) return {};
    const i64 rad=body==BODY_LARGE?1500:body==BODY_MEDIUM?1000:600;
    const ProjObs* urgent=nullptr;
    i64 eta=horizon+1;
    for (const auto& b: shots) {
        if (b.team==u.team || (b.kind!=1 && b.kind!=2 && b.kind!=PROJ_SENTRY_HIGH_ENERGY)) continue;
        const i64 vv=b.vx*b.vx+b.vy*b.vy;
        const i64 dot=(x-b.x)*b.vx+(y-b.y)*b.vy;
        if (!vv || dot<3*vv || dot>=eta*vv) continue;
        const i64 reach=rad+b.radius+350;
        if (iabs((x-b.x)*b.vy-(y-b.y)*b.vx)>reach*isqrt(vv)) continue;
        if (!open(b,x,y) || u.invuln_t>dot/vv) continue;
        eta=dot/vv; urgent=&b;
    }
    if (!urgent) return {};
    const auto& b=*urgent;
    const i64 heading=atan2_mdeg(b.vy,b.vx);
    const i64 speed=body_base_speed(body)*(u.haste_t>3?3:2)/2*(u.slow_t>3?4:5)/5;
    const i64 steps=imax(1,eta-2);
    const i64 need=rad+b.radius+250;
    const bool late=steps*speed<need;
    if (late && eta>=4 && b.kind==1 && def==DEF_DEFLECT && u.cd_def<=3 && !u.windup_t)
        return {ACT_DEF_SKILL,norm_mdeg(heading+180000)};
    i64 best=-1;
    Action result{};
    for (int side:{1,-1}) for (int turn:{90000,65000,115000}) {
        const i64 dir=norm_mdeg(heading+side*turn);
        const bool dash=late && move==MOVE_DASH && u.cd_move<=3 && !u.windup_t;
        const i64 d=dash?6000:imin(steps,8)*speed;
        const i64 nx=x+d*cos_mdeg(dir)/TRIG_SCALE, ny=y+d*sin_mdeg(dir)/TRIG_SCALE;
        if (!clear(nx,ny,dash)) continue;
        i64 score=0;
        for (const auto& q:shots) {
            if(q.team==u.team || q.kind==3)continue;
            const i64 vv=q.vx*q.vx+q.vy*q.vy;
            const i64 dot=(nx-q.x)*q.vx+(ny-q.y)*q.vy;
            if (!vv||dot<3*vv||dot>16*vv) continue;
            const i64 gap=iabs((nx-q.x)*q.vy-(ny-q.y)*q.vx)/isqrt(vv)-rad-q.radius;
            if (&q==urgent)score+=iclamp(gap+need,0,2*need);
            else if(gap<0)score-=(q.kind==1||q.kind==2||q.kind==PROJ_SENTRY_HIGH_ENERGY)?7000:800;
        }
        if(score>best){best=score; result={dash?ACT_MOVE_SKILL:ACT_MOVE,dir,dash?0:1000};}
    }
    if (eta>=15 && best<need && def==DEF_SHIELD && u.cd_def<=3 && !u.windup_t && !u.shield_t)
        return {ACT_DEF_SKILL,self};
    return result;
}
}

namespace s2_evade {
// Inputs are observer-relative, including the public target of a lock-on.
template<class Units>
Action rescue(const Units& units,int self,int move,int def,int ult,const std::vector<ProjObs>& shots){
    const auto& me=units[self];
    if(me.windup_t>3||me.stun_t>3||me.laser_t>3||me.recovery_t>3||me.dash_t>3)return {};
    for(const auto& shot:shots)if(shot.kind==3&&shot.team!=me.team){
        const int k=shot.target_slot;
        if(k<0||k>=6||units[k].team!=me.team||!units[k].alive)continue;
        const auto& a=units[k];
        const i64 dx=a.x-shot.x,dy=a.y-shot.y,eta=isqrt(dx*dx+dy*dy)/2000;
        if(eta<3||a.invuln_t>eta||a.bless_t>eta)continue;
        if(k==self&&move==MOVE_STEALTH&&me.cd_move<=3&&!me.stealth_t)return {ACT_MOVE_SKILL,0};
        const i64 x=a.x-me.x,y=a.y-me.y;
        if(ult==ULT_BLESS&&me.sp>=10000&&a.ult_target_cd[ULT_BLESS]<=3&&x*x+y*y<=58000LL*58000)
            return {ACT_ULT,k};
        if(def==DEF_SHIELD&&me.cd_def<=3&&!a.shield_t&&eta>=16&&x*x+y*y<=15000LL*15000)
            return {ACT_DEF_SKILL,k};
    }
    for(int j=0;j<6;++j){
        const auto& e=units[j];
        if(!e.visible||!e.alive||e.team==me.team||e.windup_t<=3||
           (e.windup_kind!=7&&e.windup_kind!=8))continue;
        const int k=int(e.windup_arg0);
        if(k<0||k>=6)continue;
        const auto& a=units[k];
        if(a.team!=me.team||!a.alive||a.invuln_t>=e.windup_t||a.bless_t>=e.windup_t)continue;
        const i64 dx=a.x-me.x,dy=a.y-me.y,r2=dx*dx+dy*dy;
        if(k==self&&me.stealth_t>e.windup_t)return {ACT_MOVE,me.dir,0};
        if(k==self&&move==MOVE_STEALTH&&me.cd_move<=3&&me.stealth_t==0&&e.windup_t<=8)
            return {ACT_MOVE_SKILL,0};
        if(ult==ULT_BLESS&&me.sp>=10000&&a.ult_target_cd[ULT_BLESS]<=3&&r2<=58000LL*58000)
            return {ACT_ULT,k};
        if(def==DEF_SHIELD&&me.cd_def<=3&&!a.shield_t&&r2<=15000LL*15000&&
           (e.windup_t>=15||e.windup_kind==7))return {ACT_DEF_SKILL,k};
    }
    return {};
}

// Project the queued position onto the attack axis. Escape on the nearer
// side, checking the opposite side and oblique paths when a wall intervenes.
template<class Units,class Clear,class Open>
Action telegraph(const Units& units,int self,int tier,int body,int move,i64 x,i64 y,Clear clear,Open open){
    const auto& me=units[self];
    if(me.invuln_t>5||me.stun_t>3||me.dash_t>3||me.laser_t>3||me.recovery_t>3)return {};
    const i64 r=body==BODY_SMALL?600:body==BODY_MEDIUM?1000:1500;
    for(int pass=0;pass<2;++pass)for(int j=0;j<6;++j){
        const auto& e=units[j];
        if(!e.visible||!e.alive||e.team==me.team)continue;
        bool beam=e.laser_t>3||(e.windup_kind==6&&e.windup_t>0&&e.windup_t<=12);
        if(beam!=(pass==0))continue;
        if(!beam&&(!(e.windup_kind==3||e.windup_kind==4||e.windup_kind==9)||
           (e.windup_t)<1||(e.windup_t)>(tier==3?8:5)||me.windup_t>0))continue;
        const i64 dir=e.laser_t?e.dir:e.windup_arg0,dx=x-e.x,dy=y-e.y;
        const i64 along=(dx*cos_mdeg(dir)+dy*sin_mdeg(dir))/TRIG_SCALE;
        const i64 side=(dy*cos_mdeg(dir)-dx*sin_mdeg(dir))/TRIG_SCALE;
        if(along<=0||along>(beam?140000:80000)||iabs(side)>r+(beam?4300:650))continue;
        if(!beam&&!open(e,e.windup_kind==9))continue;
        const bool dash=beam&&move==MOVE_DASH&&me.cd_move<=3&&!me.windup_t&&
                        (e.laser_t>3||e.windup_t<=6)&&iabs(side)<r+2800;
        for(int sign:{1,-1})for(int angle:{90000,65000,115000}){
            const i64 a=norm_mdeg(dir+sign*(side<0?-angle:angle));
            const i64 d=dash?6000:body_base_speed(body)*5;
            if(clear(x+d*cos_mdeg(a)/TRIG_SCALE,y+d*sin_mdeg(a)/TRIG_SCALE,dash))
                return {dash?ACT_MOVE_SKILL:ACT_MOVE,a,dash?0:1000};
        }
    }
    return {};
}
}


// Crown S2 independent sparring team controller. No global state except pure geometry caches.
// The core never accepts hexarena::Game; adapter and training tools are outside the submitted .cpp.
Action act(int k,i64 a=0,i64 b=0){Action v{};v.kind=k;v.arg0=a;v.arg1=b;return v;}


/*
 * Tournament bot motion utilities. Access is restricted to map + caller's
 * public observation. No Game, RNG, seat-private snapshots or other state.
 */
#include <deque>
#include <memory>
namespace astra {
struct Pos {
 i64 x=0,y=0;
 Pos operator+(Pos b)const{return{x+b.x,y+b.y};}
 Pos operator-(Pos b)const{return{x-b.x,y-b.y};}
 Pos operator*(i64 b)const{return{x*b,y*b};}
 Pos operator/(i64 b)const{return{x/b,y/b};}
 bool operator==(Pos o)const{return x==o.x&&y==o.y;}
};
Pos pos(const UnitObs& u){return {u.x,u.y};}
Pos pos(const ProjObs& u){return {u.x,u.y};}
i64 mag2(Pos v){return v.x*v.x+v.y*v.y;}
i64 mag(Pos v){return isqrt(mag2(v));}
i64 dot(Pos a,Pos b){return a.x*b.x+a.y*b.y;}
i64 hd(Pos v){return atan2_mdeg(v.y,v.x);}
i64 unitrad(int body){return body==BODY_SMALL?600:body==BODY_MEDIUM?1000:1500;}
Pos vec(i64 len,i64 deg){return {tdiv(len*cos_mdeg(deg),TRIG_SCALE),tdiv(len*sin_mdeg(deg),TRIG_SCALE)};}
Pos towards(Pos here,Pos goal,i64 len){auto d=goal-here;i64 m=mag(d);return m>=1?here+d*len/m:here;}
i64 dline2(Pos a,Pos b,Pos x){
 auto D=b-a;auto Q=x-a;auto len=mag2(D);auto s=dot(D,Q);
 if(len==0||s<=0)return mag2(Q);
 if(s>=len)return mag2(x-b);
 auto p=a+D*s/len;return mag2(x-p);
}



// This file is included within namespace astra after Pos and its geometry helpers.
// A 60-degree lattice, not the referee's axis-aligned occupancy grid. Only the
// bot uses this atlas; the game engine is unchanged. At 120-degree rotations,
// the neighbor set and unit edge cost transform bijectively.
struct AxialRoutes {
 static constexpr int EDGE=71, N=2*EDGE+1, AREA=N*N;
 static constexpr i64 WIDTH=2200, HEIGHT=1905;
 static constexpr int U[6]={1,0,-1,-1,0,1}, V[6]={0,1,1,0,-1,-1};
 struct Row {int target=-1; std::vector<int16_t> cost;};
 std::vector<std::array<int,6>> links;
 std::vector<unsigned char> node_ok;
 mutable std::deque<Row> cache;
 int id(int q,int r)const{return (r+EDGE)*N+(q+EDGE);}
 bool bounds(int q,int r)const{return iabs(q)<=EDGE&&iabs(r)<=EDGE;}
 int qi(int id)const{return id%N-EDGE;}
 int ri(int id)const{return id/N-EDGE;}
 Pos world(int q,int r)const{return {q*WIDTH+r*(WIDTH/2),r*HEIGHT};}
 Pos world(int j)const{return world(qi(j),ri(j));}
 static i64 nearest(i64 x,i64 v){return x>=0?(x+v/2)/v:(x-v/2)/v;}
 template<class Terrain> explicit AxialRoutes(const Terrain& T):links(AREA),node_ok(AREA){
  for(int r=-EDGE;r<=EDGE;++r)for(int q=-EDGE;q<=EDGE;++q){
   auto p=world(q,r);node_ok[id(q,r)]=T.legal(p,1550);
  }
  for(int y=-EDGE;y<=EDGE;++y)for(int x=-EDGE;x<=EDGE;++x){
   const int here=id(x,y);auto curr=world(here);links[here].fill(-1);
   if(!node_ok[here])continue;
   for(int d=0;d<6;++d){const int q=x+U[d],r=y+V[d];if(!bounds(q,r))continue;
    const int j=id(q,r);if(node_ok[j] && T.clear(curr,world(j),1550))links[here][d]=j;}
  }
 }
 const std::vector<int16_t>& map_to(int dst)const{
  for(auto k=cache.begin();k!=cache.end();++k)if(k->target==dst)return k->cost;
  if(cache.size()>=30)cache.pop_front();
  auto& r=cache.emplace_back();r.target=dst;r.cost.assign(AREA,-1);r.cost[dst]=0;
  std::vector<int> work;work.reserve(AREA);work.push_back(dst);
  for(size_t o=0;o<work.size();++o){
   int p=work[o],x=qi(p),y=ri(p);
   const int s=r.cost[p]+1;
   for(int d=0;d<6;++d){
    int q=x+U[d],v=y+V[d];if(!bounds(q,v))continue;const int j=id(q,v);
    if(r.cost[j]>=0 || links[j][(d+3)%6]!=p)continue;
    r.cost[j]=s;work.push_back(j);
   }
  }
  return r.cost;
 }
 template<class Fn> void nearby(Pos v,int band,Fn k)const{
  const int r=(int)nearest(v.y,HEIGHT);
  const int q=(int)nearest(v.x-r*WIDTH/2,WIDTH);
  // Axial radius, not a 5x5 rectangular crop; equal neighbor ring at every heading.
  for(int a=-band;a<=band;++a)for(int b=-band;b<=band;++b)if(iabs(a+b)<=band&&bounds(q+a,r+b)){
    const int j=id(q+a,r+b);if(node_ok[j])k(j);
  }
 }
 static i64 side(Pos axis,Pos delta){return axis.x*delta.y-axis.y*delta.x;}
 template<class T> i64 next(const T& t,Pos from,Pos goal,i64 r,int preference)const{
  int best=-1,near=-1;
  i64 cost=std::numeric_limits<i64>::max();
  const auto axis=goal-from;
  nearby(goal,3,[&](int j){
   const Pos p=world(j);const auto s=mag2(p-goal);
   if(s<cost&&t.clear(p,goal,r)){
    near=j;cost=s;
   }else if(s==cost&&near>=0&&t.clear(p,goal,r)&&preference*side(axis,p-goal)>preference*side(axis,world(near)-goal))near=j;
  });
  if(near<0)return t.heading(from,goal,r);
  const auto& field=map_to(near);
  cost=std::numeric_limits<i64>::max();i64 best_orient=-std::numeric_limits<i64>::max();
  // Use a two-ring lookahead from the unit. The actor can stand between
  // grid nodes and still picks the best clear move, without snapping the engine.
  nearby(from,3,[&](int j){
   int hop=field[j];const Pos delta=world(j)-from;const i64 m=mag(delta);
   if(hop<0 || m<1350 || !t.clear(from,world(j),r))return;
   i64 c=WIDTH*hop+m/2+mag(goal-world(j))/26;
   i64 orient=preference*side(axis,delta);
   if(c<cost||(c==cost&&orient>best_orient)){best=j;cost=c;best_orient=orient;}
  });
  return best<0?t.heading(from,goal,r):hd(world(best)-from);
 }
};


struct Terrain{
 const Config& cfg;
 NavGrid grid;
 mutable std::unique_ptr<AxialRoutes> rotated;
 explicit Terrain(const Config& c):cfg(c){grid.build(c);}
 bool legal(Pos p,i64 r,bool water=false)const{
  if(!NavGrid::inside_hex(cfg,p.x,p.y,r))return false;
  if(!water&&cfg.lake.wet(p.x,p.y,r))return false;
  for(const auto& w:cfg.walls)if(p.x>=w.x0-r&&p.x<=w.x1+r&&p.y>=w.y0-r&&p.y<=w.y1+r)return false;
  return true;
 }
 bool cover(Pos a,Pos b,i64 r,bool proj)const{
  if(NavGrid::segment_hits_wall(cfg,a.x,a.y,b.x,b.y,r))return true;
  for(auto g:cfg.crown_gates){
   Pos c{g.x,g.y};i64 rin=g.r-r, rr=g.r+r;
   const bool src_in=mag2(a-c)<g.r*g.r, end_in=mag2(b-c)<rin*rin;
   if(proj&&src_in&&!end_in&&!g.projectile_out)return true;
   if(!src_in&&dline2(a,b,c)<rr*rr){
    if(mag2(a-c)>rr*rr||dot(a-c,b-a)<0)return true;
   }
  }
  return false;
 }
 // Pos legality is checked for the entire segment's water-crossing. Small dash
 // hops may end dry on the same shore, but this bot deliberately doesn't rely on that.
 bool clear(Pos a,Pos b,i64 r)const{
  if(!legal(b,r)||cover(a,b,r,false))return false;
  if(!cfg.lake.on)return true;
  int n=static_cast<int>(imax(1,(imax(iabs(a.x-b.x),iabs(a.y-b.y))+799)/800));
  for(int j=1;j<n;++j){Pos p=a+(b-a)*j/n;if(cfg.lake.wet(p.x,p.y,r))return false;}
  return true;
 }
 bool own_pod(const UnitObs& u)const{
  auto q=cfg.crown_gates[u.team];return mag2(pos(u)-Pos{q.x,q.y})<q.r*q.r;
 }
 Pos shore(int br,i64 r,i64 lateral=0)const{
  auto& L=cfg.lake;return Pos{L.cx,L.cy}+vec(r,L.angles[br])+vec(lateral,L.angles[br]+90000);
 }
 int spawn_relative_bridge(int team,int sign)const{
  auto q=cfg.crown_gates[team];i64 d=atan2_mdeg(q.y,q.x)+sign*60000;
  int best=0;for(int k=1;k<3;++k)if(iabs(angle_diff_mdeg(d,cfg.lake.angles[k]))<iabs(angle_diff_mdeg(d,cfg.lake.angles[best])))best=k;
  return best;
 }
 Pos safe_goal(Pos at,Pos goal,i64 r)const{
  if(legal(goal,r))return goal;
  // Snap an unattainable tactical destination to nearby *dry* ground. This
  // matters when projecting lead on a dash or placing a waypoint beyond shore.
  Pos best=at;i64 bc=mag2(at-goal)*2;
  for(i64 d:{1800,3600,5400,8000})for(i64 a=0;a<360000;a+=45000){
   Pos q=goal+vec(d,a);if(!legal(q,r))continue;
   i64 s=mag2(q-goal)*3+mag2(q-at)/8;if(s<bc){bc=s;best=q;}
  }
  return best;
 }
 i64 heading(Pos a,Pos goal,i64 r)const{
  if(a==goal)return 0;if(clear(a,goal,r))return hd(goal-a);
  return grid.find_next_dir(cfg,a.x,a.y,goal.x,goal.y,r,true);
 }
 i64 hex_heading(Pos a,Pos goal,i64 r,int pref)const{
  if(a==goal)return 0;if(clear(a,goal,r))return hd(goal-a);
  if(!rotated)rotated=std::make_unique<AxialRoutes>(*this);
  return rotated->next(*this,a,goal,r,pref);
 }
};

struct Track{
 Pos p{}, dv{}, old_raw{};
 i64 steadiness=0,turn_instability=0,brake_cycle=0;
 i64 at=-1000;
 int alive=0;
};
void update_tracks(std::array<Track,6>& ts,const Obs& o){
 for(int j=0;j<6;++j){
  const auto& u=o.units[j];auto& tr=ts[j];
  if(!u.alive){tr={};continue;}
  if(!u.visible)continue;
  auto here=pos(u);i64 tick=o.t-tr.at;
  if(tr.alive&&tick>0&&tick<=4){
   auto delta=(here-tr.p)/tick;
   tr.turn_instability=imax(0,tr.turn_instability-tick);
   tr.brake_cycle=imax(0,tr.brake_cycle-tick);
   i64 aa=mag2(delta),bb=mag2(tr.old_raw);
   if(aa>18000&&bb>18000&&dot(delta,tr.old_raw)<0)
      tr.turn_instability=imin(64,tr.turn_instability+24);
   if(aa<5000&&bb>35000&&u.windup_t==0&&u.laser_t==0)
      tr.brake_cycle=imin(64,tr.brake_cycle+17);
   if(mag2(delta)>2200LL*2200){tr.dv={};tr.steadiness=0;tr.old_raw={};}
   else{
    if(mag2(delta)>9000&&dot(delta,tr.old_raw)>mag2(delta)/2 && mag2(delta-tr.old_raw)<1400LL*1400)tr.steadiness=imin(8,tr.steadiness+1);
    else tr.steadiness=imax(0,tr.steadiness-3);
    tr.old_raw=delta;
    // No private intent: bounded exponentially smoothed finite-difference velocity.
    tr.dv=(tr.dv*2+delta*3)/5;
   }
  }else if(!tr.alive||tick>4){tr.dv={};tr.steadiness=0;tr.old_raw={};}
  tr.p=here;tr.at=o.t;tr.alive=1;
 }
}
Pos project(const Terrain& T,const UnitObs& u,const Track& tr,int ahead){
 if(ahead<=0)return pos(u);
 if(u.stun_t>=ahead||mag2(tr.dv)<3500)return pos(u);
 auto d=tr.dv;
 // Dampen long extrapolation and dash snapshots before deciding combat aim.
 if(u.dash_t<=0 && mag2(d)>1150LL*1150)d=vec(1150,hd(d));
 auto target=pos(u)+d*imin(ahead,7)+d*imax(0,ahead-7)/3;
 if(T.clear(pos(u),target,unitrad(u.body)))return target;
 for(int j=4;j>=1;--j){auto cand=pos(u)+(target-pos(u))*j/5;if(T.clear(pos(u),cand,unitrad(u.body)))return cand;}
 return pos(u);
}

struct Motion {
 i64 danger=0;
 i64 soon=99;
 i64 projectileAim=0;
 i64 ballistic=99;
 i64 mortarDepth=0;
};
const i64 WARN_MAX=27800;
i64 laser_gap(Pos from,i64 deg,Pos target){
 Pos to=from+vec(150000,deg);return isqrt(dline2(from,to,target));
}
Motion risk(const Terrain& T,const Obs& o,const std::array<Track,6>& tr,Pos next,Pos late,int moveskill,bool track_windup){
 const auto& u=o.units[o.self_slot];const auto here=pos(u);Motion M;
 if(T.own_pod(u))return M;
 const i64 radius=unitrad(u.body);
 // Ignore trajectories blocked by actual map walls/gates. Use three public
 // samples for the already queued 3 ticks and for newly selected later motion.
 for(auto& b:o.projs){
  if(b.team==u.team||b.kind==3||mag2(pos(b)-here)>64000LL*64000)continue;
  const i64 extra=b.radius+radius+180;
  Pos bullet=pos(b), dv{b.vx,b.vy};
  for(int t:{3,6,9}){
   Pos q=bullet+dv*t;Pos prev=q-dv*3;
   auto est=(t==3?(CROWN_PROFILE>=4?here:here+tr[o.self_slot].dv*2):(t==6?next:late));
   const i64 rr=extra+(t==3?350:1000);
   if(dline2(prev,q,est)>rr*rr||T.cover(bullet,q,b.radius,true))continue;
   M.danger+=(b.kind==0||b.kind==4?530:1430)*(13-t)/8;
   if(t<M.ballistic){M.ballistic=t;M.projectileAim=hd(bullet-here);}
   M.soon=imin(M.soon,t);
   break;
  }
 }
 for(const auto& e:o.units){
  if(!e.alive||!e.visible||e.team==u.team)continue;
  Pos p=pos(e);i64 d=mag(p-here);
  if (track_windup && e.windup_t>0 && e.windup_t<=9 && (e.windup_kind==3||e.windup_kind==4) && d<105000){
   Pos q{e.x,e.y};
   const auto aim=e.windup_arg0;
   i64 gap=laser_gap(q,aim,late);
   // We only see the pointing direction/windup. Reward moving off it, without
   // pretending to know controls already sent or generating omniscient dodges.
   if(gap<radius+800 && !T.cover(q,late,350,true)){
    M.danger+=680+(radius+800-gap)/2;M.soon=imin(M.soon,e.windup_t+3);
   }
  }
  if(e.laser_t>0 && d<146000){
   const i64 gap=laser_gap(p,e.dir,next);
   const i64 width=radius+3970+imin(4000,d/35);
   if(gap<width){
    M.danger+=1800+(width-gap)/4;M.soon=imin(M.soon,6);
   }
  }
  if(e.windup_t>0&&(e.windup_kind==1||e.windup_kind==2)&&d<12000){
   const i64 gap=mag(next-p);
   if(gap<6200+radius && iabs(angle_diff_mdeg(hd(next-p),e.windup_arg0))<90000){
    M.danger+=2300;M.soon=imin(M.soon,6);
   }
  }
 }
 if(o.mortar_state==2){
  Pos aim{o.mortar_x,o.mortar_y};int rem=o.mortar_cd-(500-T.cfg.lake.mortar_impact_delay());
  auto inside=mag(here-aim);i64 future=mag(late-aim),margin=o.mortar_radius+radius/2;
  if(future<margin && (inside<margin+4000||rem<12)){
   i64 overflow=imax(0,margin+2100-future);
   M.mortarDepth=overflow;
   if(inside<margin&&rem<10)M.soon=imin(M.soon,rem);
   M.danger+=(rem<=14?5200:rem<=36?2100:650)+overflow/(rem<=14?2:5);
  }
 }
 return M;
}

// Included within astra, after public motion definition.
struct AimEstimate {Pos origin{},contact{};i64 angle=0;};

AimEstimate model_aim(const Terrain& T,const UnitObs& shooter,const UnitObs& e,
                      const Track& sv,const Track& tv,int weapon,int wind,int flags,
                      bool predict_origin){
 const auto here=pos(shooter),P=pos(e);
 if((flags&2048)&&tv.turn_instability>=13){
   // Repeated observed strafe reversals defeat large extrapolations. An
   // immediate first reversal also suppresses max lead until it settles.
   if constexpr(CROWN_PROFILE!=5)return {here,P,hd(P-here)};
 }
 const i64 r=unitrad(e.body);i64 shotR=weapon==WEP_ENERGY?500:400;
 const i64 d=mag(P-here),base=body_base_speed(e.body);
 int waiting=INPUT_DELAY;
 i64 velocity=0;
 if(weapon==WEP_ENERGY)velocity=2000;
 else if(weapon==WEP_SNIPER){
  // Charging levels are approximately 8...16 ticks. Under current telemetry
  // it's safer to bracket flight speed than assume a private future aim release.
  waiting+=imin(wind,16);
  velocity=CROWN_PROFILE==5?5000:(wind<=3?4700:5700);
 }else if(weapon==WEP_BLADE)waiting+=imin(wind,4);
 else waiting+=8;
 Pos O=here;
 if(predict_origin&&shooter.windup_t<=0&&shooter.recovery_t<=1&&shooter.dash_t<=0&&shooter.stun_t<=1){
  Pos p=here+sv.dv*2;
  if(T.clear(here,p,unitrad(shooter.body)))O=p;
 }
 auto delta=tv.dv;
 if(mag(delta)>base*15/10&&e.dash_t<=0)delta=vec(base*15/10,hd(delta));
 int direct=waiting;
 if(velocity)direct+=std::max<i64>(0,d-unitrad(shooter.body)-r-shotR)/velocity;
 if(e.recovery_t>0)direct=std::max(0,direct-int(e.recovery_t));
 if(e.windup_t>0&&e.windup_kind>=3)direct=std::max(0,direct-int(e.windup_t));
 if(e.stun_t>0)direct=std::max(0,direct-int(e.stun_t));
 if(e.laser_t>0)direct=std::max(0,direct-int(e.laser_t));
 // A full-confidence linear extrapolation exceeds what was observed. Estimate
 // several plausible states and use a scoring capsule/arc instead of chasing
 // the fastest endpoint on uncertain turns.
 int stable=std::max<i64>(0,std::min<i64>(8,tv.steadiness));
 if((flags&2048)&&tv.brake_cycle>=13 && weapon==WEP_SNIPER){
   const int tt=3+wind+int(d/5500);auto contact=project(T,e,tv,tt);
   return {O,contact,hd(contact-O)};
 }
 if(mag2(delta)<10000)stable=0;
 auto landing=[&](Pos dv,int n){
  if(n<=0||mag2(dv)<1000)return P;
  auto move=P+dv*imin(n,15)+dv*imax(0,n-15)/3;
  if(T.clear(P,move,r))return move;
  auto ok=T.safe_goal(P,move,r);
  if(!(ok==P)&&mag2(ok-P)<14000LL*14000&&T.clear(P,ok,r))return ok;
  return project(T,e,tv,imin(n,9));
 };
 auto full=landing(delta,direct);
 if(velocity&&direct>0){
  int adj=iclamp(tdiv(mag(full-O)-mag(P-O),velocity),-3LL,3LL);
  direct=std::max(0,direct+adj);full=landing(delta,direct);
 }
 if(weapon==WEP_BLADE){
  // At knife range, don't swing on the opposite side of a target crossing
  // through our center when the crossing is only a forecast.
  Pos medium=landing(delta*2/3,direct);
  if(d<5300&&mag2(medium-P)>3000LL*3000)return {O,P,hd(P-O)};
  Pos p=stable>=3?medium:(P*2+medium)/3;
  return {O,p,hd(p-O)};
 }
 std::array<Pos,6> samples{P,landing(delta,direct/3),landing(delta,direct*2/3),
   full,landing(delta*6/5,direct),landing(delta*-2/5,direct)};
 std::array<int,6> weight=stable>=4?std::array<int,6>{2,6,16,31,7,2}:
                           stable>=2?std::array<int,6>{6,14,25,14,5,4}:
                                     std::array<int,6>{22,19,13,4,1,6};
 if(e.stun_t>3||e.windup_t>=direct||e.laser_t>=direct||direct==0)weight={38,22,14,5,2,2};
 i64 vbest=std::numeric_limits<i64>::min();Pos best=P; i64 angle=hd(P-O);
 for(auto q:samples){
  const auto hd0=hd(q-O);const auto to=O+vec(imax(d+6400,2000),hd0);
  i64 v=0;
  for(int i=0;i<(int)samples.size();++i){
   i64 gap=isqrt(dline2(O,to,samples[i]));
   const i64 bound=r+shotR;
   if(gap<=bound)v+=weight[i]*(bound+450-gap/3);
   else v-=weight[i]*imin(7000,gap-bound)/5;
  }
  if(T.cover(O,q,shotR,true))v-=26000;
  if(v>vbest){vbest=v;best=q;angle=hd0;}
 }
 (void)flags;
 return {O,best,angle};
}



// Included inside namespace astra after Terrain and Track. Geometry-based
// carrier retreat planning; no access to referee state or off-screen units.
struct ArcPath {
 std::array<Pos,21> nodes{};
 int count=0,reached=0;
 std::array<i64,21> dist{};
 std::array<int,21> prev{};
 std::array<std::array<i64,21>,21> edge{};
};
struct RetreatCache {
 const Config* owner=nullptr;
 i64 radius=-1;
 ArcPath atlas{};
};
inline ArcPath retreat_nodes(const Terrain& T,Pos cur,i64 r,RetreatCache* cache=nullptr) {
 ArcPath G;
 const auto& L=T.cfg.lake;
 if(cache&&cache->owner==&T.cfg&&cache->radius==r){
   G=cache->atlas;
 }else{
   G.count=1;
   if(!L.on)return G;
   auto add=[&](Pos x){
     if(G.count<(int)G.nodes.size()&&T.legal(x,r))G.nodes[G.count++]=x;};
   for(int i=0;i<3;++i){
    add(T.shore(i,L.inner-3100));add(T.shore(i,L.outer+7100));
    add(T.shore(i,L.outer+5100,15100));add(T.shore(i,L.outer+5100,-15100));
   }
   for(const auto& e:L.grass)add({e.x,e.y});
   add({L.cx,L.cy});
   for(int i=0;i<G.count;++i)G.edge[i].fill(-1);
   for(int i=1;i<G.count;++i)for(int j=1;j<G.count;++j)
     if(i!=j&&T.clear(G.nodes[i],G.nodes[j],r))G.edge[i][j]=mag(G.nodes[j]-G.nodes[i]);
   if(cache){cache->owner=&T.cfg;cache->radius=r;cache->atlas=G;}
 }
 G.nodes[0]=cur;
 for(int i=0;i<G.count;++i){G.prev[i]=-1;G.dist[i]=999999;}
 for(int j=1;j<G.count;++j){
    if(T.clear(cur,G.nodes[j],r))G.edge[0][j]=mag(G.nodes[j]-cur);
    if(T.clear(G.nodes[j],cur,r))G.edge[j][0]=mag(G.nodes[j]-cur);
 }
 G.dist[0]=0;std::array<bool,21> used{};
 for(int j=0;j<G.count;++j){
   int q=-1;for(int i=0;i<G.count;++i)if(!used[i]&&G.dist[i]<999999&&(q<0||G.dist[i]<G.dist[q]))q=i;
   if(q<0)break;
   used[q]=true;++G.reached;
   for(int i=0;i<G.count;++i)if(G.edge[q][i]>0 && G.dist[q]+G.edge[q][i]<G.dist[i]){
    G.dist[i]=G.dist[q]+G.edge[q][i];G.prev[i]=q;
   }
 }
 return G;
}

Pos smart_retreat(const Terrain& T,const Obs& o,const std::array<Track,6>& tr,Pos anchor,bool keep,RetreatCache* cache=nullptr){
 const auto& u=o.units[o.self_slot];const auto& ally=o.units[o.self_slot^1];
 const auto cur=pos(u),G0=Pos{o.mortar_x,o.mortar_y};
 i64 r=unitrad(u.body),speed=body_base_speed(u.body);
 if(u.slow_t>INPUT_DELAY)speed=speed*7/10;
 if(u.haste_t>INPUT_DELAY||u.spawn_haste_t>INPUT_DELAY)speed=speed*3/2;
 const int end=o.mortar_state==2?int(o.mortar_cd-(500-T.cfg.lake.mortar_impact_delay())):-1;
 std::array<std::array<Pos,18>,6> book{};
 for(const auto& e:o.units)if(e.alive&&e.visible&&e.team!=u.team)
  for(int t=0;t<18;++t)book[e.vis_slot][t]=project(T,e,tr[e.vis_slot],t);
 auto threat=[&](Pos q,int eta)->i64{
   i64 nearest=60000; // Cap no-contact values; holding an open far corner isn't automatically best.
   for(const auto& foe:o.units){
    if(!foe.alive||!foe.visible||foe.team==u.team)continue;
    auto predicted=book[foe.vis_slot][std::max(0,std::min(17,eta))];
    auto d0=mag(predicted-q),d1=mag(pos(foe)-q);
    auto d=(d0*4+d1)/5;
    if(T.cover(predicted,q,400,true))d+=6500;
    if(foe.main_w==WEP_BLADE&&d<17000)d-=5500;
    if(foe.main_w==WEP_SNIPER&&d>15500&&d<73000&&!T.cover(predicted,q,800,true))d-=2800;
    if(foe.hp+foe.shield<2200)d+=3500;
    nearest=imin(nearest,d);
   }
   if(end>=0&&iabs(eta-end)<16&&mag2(q-G0)<(o.mortar_radius+r)*(o.mortar_radius+r))nearest-=29000;
   return nearest;
 };
 auto M=retreat_nodes(T,cur,r,cache);
 Pos out=cur; i64 best=-99999999999LL;
 auto allowed=[&](Pos p){
   for(const auto& pad:T.cfg.crown_gates)if(mag2(p-Pos{pad.x,pad.y})<(pad.r+r+1000)*(pad.r+r+1000))return false;
   return T.legal(p,r);
 };
 auto grade=[&](Pos p){
   if(!allowed(p)||p==cur)return;
   int via=-1; i64 cost=999999;
   for(int j=0;j<M.count;++j)if(M.dist[j]<999999&&T.clear(M.nodes[j],p,r)){
    auto d=M.dist[j]+mag(p-M.nodes[j]);if(d<cost){cost=d;via=j;}
   }
   if(via<0||cost>72000||cost<3000)return;
   std::vector<Pos> path{p};
   for(int j=via;j>0;j=M.prev[j])path.push_back(M.nodes[j]);
   path.push_back(cur);std::reverse(path.begin(),path.end());
   i64 safety=60000,dist=0;
   for(size_t j=1;j<path.size();++j){
    const auto v=path[j]-path[j-1];const auto len=mag(v);
    int parts=imax(1,len/4300);
    for(int k=1;k<=parts;++k){
     const auto flown=path[j-1]+v*k/parts;
     const auto cur_t=int((dist+len*k/parts)/imax(1,speed));
     safety=imin(safety,threat(flown,cur_t));
    }dist+=len;
   }
   const auto finish=threat(p,int(cost/imax(1,speed)));
   auto val=safety*2+finish-cost/4;
   if(T.cfg.lake.bush(p.x,p.y)>=0)val+=keep?6900:4300;
   if(ally.alive)val-=mag(p-pos(ally))/(keep?4:7);
   if(mag2(path[1]-anchor)<10500LL*10500)val+=1200;
   if(val>best){best=val;out=path[1];}
 };
 for(int i=1;i<M.count;++i)grade(M.nodes[i]);
 for(i64 a=0;a<360000;a+=45000)grade(cur+vec(12000,u.dir+a));
 for(i64 a:{0,60000,120000,180000,240000,300000})grade(cur+vec(22000,u.dir+a));
 return out;
}



// Reaction to the *public* Death Sentence telegraph/mark. A targeted carrier
// can hide in grass or use stealth to drop the lock; a healthy ally may
// intercept the orb at the reduced non-target damage when placing a shield
// is impossible. Casting semantics in the actual referee are left untouched.
struct VerdictThreat {
 bool present=false, in_flight=false;
 int target=-1;
 i64 eta=99999;
 Pos origin{},velocity{};
};
VerdictThreat verdict_threat(const Terrain& T,const Obs& o,int target){
 VerdictThreat best;
 const auto& u=o.units[o.self_slot]; const Pos enemy_target=pos(o.units[target]);
 for(const auto& q:o.projs)if(q.team!=u.team&&q.kind==3&&q.target_slot==target){
   auto here=pos(q);auto d=mag(here-enemy_target);
   i64 eta=d/1950+1;
   if(T.cover(here,enemy_target,q.radius,true))eta+=3; // actual homing movement can curve around crates
   if(eta<best.eta)best={true,true,target,eta,here,{q.vx,q.vy}};
 }
 for(const auto& e:o.units)if(e.team!=u.team&&e.alive&&e.visible&&e.windup_kind==7&&e.windup_arg0==target&&e.windup_t>0){
   auto here=pos(e);i64 eta=mag(here-enemy_target)/1950+e.windup_t;
   if(eta<best.eta)best={true,false,target,eta,here,{}};
 }
 return best;
}


} // namespace astra


namespace astra {
enum Tune { TRACK_SNIPER=1, OPENING_HASTE=2, DOUBLE_READY=4, HOLD_IN_GRASS=8, BLADE_NEAR=16, POLAR_OPENER=32, ENDGAME=64, DENY_LANE=128, AXIAL_NAV=256, PRED_AIM=512, MOVING_MUZZLE=1024, AIM_READ=2048, SMART_ESCAPE=4096, VERDICT_RESPONSE=8192, TEAM_ROLES=16384, KITE_BLADE=32768, SEEK_BOOST=65536, PRESS_SPLIT=131072, SAFE_BLADE=262144, COUNTER_CARRY=524288, COOLDOWN_BAIT=1048576, BLADE_SECONDARY_OPEN=2097152, HANDOFF_SUPPORT=4194304, RANGED_POST=8388608, SCORE_PHASE=16777216, EARLY_DEFENSE=33554432, CLEAN_BLADE=67108864, GLIDE_OPEN=134217728, BOOST_SMART=268435456, SHORTEST_ENTRY=536870912, SUSTAINED_ENTRY=1073741824 };
enum Plan { FAST, PINCH, ARTY, KEEP, ADAPT, INTERCEPT, PLAN_COUNT };
// Chosen after development-only opponent/kit and side-swapped batches.
// Use the simplest stable combination for each behavior instead of turning
// on every experiment. The held-out runner never passes these masks.
constexpr int default_tune(int mode){
 switch(mode){
  case FAST: return AXIAL_NAV|POLAR_OPENER|ENDGAME|PRED_AIM|MOVING_MUZZLE|SMART_ESCAPE; // 5984
  case PINCH:return AXIAL_NAV|POLAR_OPENER|BLADE_NEAR|ENDGAME|PRED_AIM|MOVING_MUZZLE|SMART_ESCAPE|VERDICT_RESPONSE|TEAM_ROLES; // 30576
  case ARTY: return AXIAL_NAV|PRED_AIM|SMART_ESCAPE|VERDICT_RESPONSE; // 13056
  case KEEP: return AXIAL_NAV|POLAR_OPENER|PRED_AIM|MOVING_MUZZLE|AIM_READ|SMART_ESCAPE|VERDICT_RESPONSE; // 16160
  case ADAPT:return AXIAL_NAV|ENDGAME|DENY_LANE|PRED_AIM|MOVING_MUZZLE|AIM_READ|SMART_ESCAPE|VERDICT_RESPONSE; // 16320
  case INTERCEPT:return AXIAL_NAV|ENDGAME|PRED_AIM|MOVING_MUZZLE|AIM_READ|VERDICT_RESPONSE; // 12096
  default:return 0;
 }
}
constexpr int plan_key(char c){
 switch(c){case 'R':return FAST;case 'F':return PINCH;case 'M':return ARTY;case 'H':return KEEP;case 'A':return ADAPT;case 'I':return INTERCEPT;default:return -1;}
}
const char* caption(char c,int old){
 switch(c){case 'R':return "过桥抢冠";case 'F':return "草岸夹击";case 'M':return "争炮封桥";case 'H':return "护冠撤离";case 'A':return "三线应变";case 'I':return "截路夺冠";case 'K':return "截杀夺分";case 'J':return "截杀转冠";case 'B':return "远岸压阵";case 'C':return "环路走冠";default:return old==0?"旧合围":old==1?"旧游冠":"旧截猎";}
}
struct Agent {
 Pos launch{};
 std::array<Track,6> tr;
 RetreatCache retreat_cache;
 i64 tick=-1,motion_tick=-20,wait_until=0,wake_skill=-100,last_mortar=-1000,last_flee=-100;
 i64 target_lock_until=0, hold_anchor_until=-1, read_tick=-100;
 std::array<i64,6> hunter_pressure{},stationary_read{};
 bool route_decided=false;
 i64 adapt_switches=0,dodge_episodes=0,support_actions=0,carry_steps=0,mortar_flee_ticks=0,intercept_attempts=0,verdict_defenses=0, recent_attack=-100000;
 bool was_evacuating=false;
 bool boost_active=false;
 i64 boost_timer=900, inferred_speed_boost_end=-100;
 Pos boost_pos{};
 i64 kite_at=-500, kite_until=-500;
 Pos kite_goal{};
 int kiters=0,seek_boosts=0,counter_carry_steps=0;
 std::array<i64,6> evade_cache{};
 i64 hp_prev=-1, last_self_attack=-1000, last_melee_trade=-1000;
 i64 post_at=-600, prep_mob_at=-1000, stance_until=-1, cached_heading_tick=-1000;
 i64 last_slide_bearing=0;
 Pos post_goal{};
 bool opening_calculated=false;
 i64 screen_time=-500,birth_at=0;
 std::array<Pos,55> entry_route{}; int entry_count=0,entry_index=0;



 int last_target=-1, route=-1, pick_exit=-1, old_holder=-1, old_alive=0;
 Pos old_goal{},flee_to{},cover_anchor{};
 i64 old_bearing=0;
 int mode=FAST, seat_pref=0, ablation=0,tune=0, opening_wp=0, runner_slot=-1;
 void fresh(int p,int s,int trial,int tu=-1){mode=p;seat_pref=s;ablation=trial;tune=tu<0?default_tune(mode):tu;}
 void observe_behavior(const Terrain& T,const Obs& o){
  if(mode!=ADAPT||ablation==5||read_tick+4>o.t)return;
  read_tick=o.t;const auto& u=o.units[o.self_slot];
  const Pos crown{o.public_crown_x,o.public_crown_y};
  for(const auto& e:o.units)if(e.team!=u.team){
   const auto i=e.vis_slot; hunter_pressure[i]=hunter_pressure[i]*14/16;
   stationary_read[i]=stationary_read[i]*15/16;
   if(!e.alive||!e.visible||T.own_pod(e))continue;
   const auto p=pos(e);const auto dv=tr[i].dv;
   const i64 d=mag(crown-p);
   if(o.public_crown_holder>=0&&o.units[o.public_crown_holder].team!=e.team&&d>6000&&d<40000)
    hunter_pressure[i]+=iclamp(dot(dv,crown-p)/imax(1,d),-600LL,850LL);
   if((e.windup_t>0||e.laser_t>0)&&mag2(dv)<8000)stationary_read[i]+=155;
  }
 }
 int choose_br(const Terrain& T,const Obs& o,int coast){
  const auto& u=o.units[o.self_slot];const auto& ally=o.units[o.self_slot^1];const auto h=pos(u);
  const auto& L=T.cfg.lake;
  const int other=T.spawn_relative_bridge(u.team, coast==T.spawn_relative_bridge(u.team,1)?-1:1);
  i64 best=std::numeric_limits<i64>::min();int pick=coast;
  for(int br:{coast,other}){
   auto mouth=T.shore(br,L.outer+2500),middle=T.shore(br,(L.outer+L.inner)/2);
   bool ray=T.clear(h,mouth,unitrad(u.body));
   i64 eta=mag(mouth-h)/body_base_speed(u.body)+(ray?0:18);
   i64 merit=-eta*110+(br==coast?1850:0);
   if(ally.alive && ally.body<u.body && mag2(pos(ally)-mouth)<mag2(h-mouth))merit-=1350;
   for(const auto& e:o.units)if(e.alive&&e.team!=u.team&&e.visible&&!T.own_pod(e)){
    const auto v=project(T,e,tr[e.vis_slot],11);auto d=mag(mouth-v);
    const i64 c=T.clear(v,mouth,unitrad(e.body))?0:15;
    i64 other_eta=d/body_base_speed(e.body)+c;
    if(d<40000 && other_eta<eta+12)
      merit-=3450+(eta+12-other_eta)*40+iclamp(hunter_pressure[e.vis_slot],0LL,3000LL)/2;
    if(e.main_w==WEP_SNIPER&&stationary_read[e.vis_slot]>250 && !T.cover(v,middle,450,true))merit-=2100;
   }
   if(merit>best){best=merit;pick=br;}
  }
  return pick;
 }
 int opening_runner(const Terrain& T,const Obs& o) {
  const int self=o.self_slot,other=self^1;const auto& u=o.units[self];const auto& v=o.units[other];
  if(!(tune&TEAM_ROLES))return seat_pref==0?self:other;
  if(!v.alive)return self;
  if(runner_slot>=0)return runner_slot;
  const Pos crown{o.public_crown_x,o.public_crown_y};
  auto readiness=[&](const UnitObs& p){
   auto speed=body_base_speed(p.body);i64 route=mag(crown-pos(p));
   if(T.cfg.lake.on&&T.own_pod(p)&&T.cfg.lake.wet((crown.x+p.x)/2,(crown.y+p.y)/2,unitrad(p.body)))route+=6000;
   i64 mobility=0;
   if(p.cd_move<=20)mobility=p.move_s==MOVE_DASH?11:p.move_s==MOVE_HASTE? (p.body==BODY_SMALL?20:16):0;
   const auto c=imax(0,route/speed-mobility);
   return c-(p.main_w==WEP_BLADE?7:p.main_w==WEP_STAFF?-12:0);
  };
  i64 a=readiness(u),b=readiness(v);
  runner_slot=a<b?self:b<a?other:seat_pref==0?self:other;return runner_slot;
 }
 i64 urgency(const Obs& o,int team)const{
  if(o.left>720)return 0;
  const auto& self=o.units[o.self_slot];
  return o.crown_scores[team]>=o.crown_scores[self.team]-10?22000:0;
 }
 int pick_target(const Terrain& T,const Obs& o) {
  const auto& u=o.units[o.self_slot];const auto here=pos(u);
  i64 best=std::numeric_limits<i64>::min(),tie=99999999;
  int k=-1;
  for(auto& e:o.units){if(!e.alive||!e.visible||e.team==u.team||T.own_pod(e))continue;
   i64 d=mag(pos(e)-here);if(d>96500)continue;
   bool reachable=!T.cover(here,pos(e),300,true);
   i64 s=90000-d*2-(reachable?0:13000);
   if(e.vis_slot==o.public_crown_holder)s+=
     CROWN_PROFILE>=4?74000:(mode==KEEP?26000:36000);
   if constexpr(CROWN_PROFILE==4||CROWN_PROFILE==5){
     const bool canStrike=u.windup_kind==1||u.windup_kind==2||
       (u.cd_gcd<=3&&(u.cd_main<=3||(u.sub_w==WEP_BLADE&&u.cd_sub<=3)));
     if(u.main_w==WEP_BLADE&&(CROWN_PROFILE==5||canStrike)&&e.invuln_t<=3&&d<11500){
       const auto hit=project(T,e,tr[e.vis_slot],INPUT_DELAY+4);
       i64 reach=5900+unitrad(e.body)+unitrad(u.body);
       if(mag(launch-pos(e))<=reach||mag(launch-hit)<=reach)
         s+=155000+(e.main_w==WEP_BLADE?14000:0);
     }
     if(u.main_w==WEP_SNIPER){
       const auto& mate=o.units[o.self_slot^1];
       if(!reachable)s-=54000;
       if(mate.alive&&reachable&&d<73000&&mag(pos(mate)-pos(e))<14000)s+=115000;
     }
   }
   if((tune&SCORE_PHASE)&&o.left<460){
    int my=o.crown_scores[u.team],sc=o.crown_scores[e.team];
    if(sc>=my-20)s+=19500;
    else if(e.vis_slot!=o.public_crown_holder&&d>12000)s-=7000;
    if(e.hp+e.shield<2800&&d<23000)s+=13000;
   }
   if(e.hp+e.shield<3000)s+=24000;
   else if(e.hp+e.shield<5600)s+=12000;
   if(e.deflect_t>5)s-=13500;
   if(e.invuln_t>3)s-=24000;
   if(e.stun_t>2||e.windup_t>5)s+=10000;
   if(e.laser_t>0)s+=4500;
   if(last_target==e.vis_slot&&o.t<target_lock_until)s+=3500;
   s+=urgency(o,e.team);
   if(mode==ADAPT && ablation!=5 && o.public_crown_holder>=0 && o.units[o.public_crown_holder].team==u.team){
     auto urgency=iclamp(hunter_pressure[e.vis_slot],-600LL,4500LL);
     if(mag(pos(e)-Pos{o.public_crown_x,o.public_crown_y})<35000)s+=urgency*3;
   }
   i64 t=norm_mdeg((seat_pref?-1:1)*angle_diff_mdeg(hd(pos(e)-here),u.dir));
   if(s>best||(s==best&&t<tie)){best=s;tie=t;k=e.vis_slot;}
  }
  if(k!=last_target){last_target=k;target_lock_until=o.t+7;}
  return k;
 }
 int closest_enemy(const Terrain& T,const Obs& o,Pos where,i64& d)const{
  const auto& u=o.units[o.self_slot];int k=-1;d=200000;
  for(const auto& e:o.units)if(e.alive&&e.visible&&e.team!=u.team&&!T.own_pod(e)){
   auto dd=mag(pos(e)-where);if(dd<d){d=dd;k=e.vis_slot;}
  }
  // Hidden holder remains non-lockable. Its marker is used separately.
  return k;
 }
 i64 toward_danger(const Obs& o,Pos p,i64 ignore=i64(-1))const{
  const auto& u=o.units[o.self_slot];i64 dd=150000;
  for(const auto& e:o.units)if(e.alive&&e.visible&&e.team!=u.team&&e.vis_slot!=ignore)
    dd=imin(dd,mag(pos(e)-p));
  const auto c=o.public_crown_holder;
  if(c>=0&&o.units[c].team!=u.team)dd=imin(dd,mag(Pos{o.public_crown_x,o.public_crown_y}-p));
  return dd;
 }
 Pos count_escape(const Terrain& T,const Obs& o,i64 near){
  const auto& u=o.units[o.self_slot];const auto& ally=o.units[o.self_slot^1];const Pos cur=pos(u);
  const bool mortar=o.mortar_state==2;
  if(o.t-last_flee<12&&mag(flee_to-cur)>2400&&!mortar)return flee_to;
  if((tune&SMART_ESCAPE)&&T.cfg.lake.on&&(o.public_crown_holder==u.vis_slot||mode==KEEP)&&!mortar){
   auto to=smart_retreat(T,o,tr,flee_to,mode==KEEP,&retreat_cache);
   if(!(to==cur)){last_flee=o.t;flee_to=to;return to;}
  }
  Pos best=cur;i64 val=std::numeric_limits<i64>::min();
  auto evaluate=[&](Pos p,int bias){
   if(!T.legal(p,unitrad(u.body)))return;
   for(auto g:T.cfg.crown_gates)if(mag2(p-Pos{g.x,g.y})<(g.r+1500)*(g.r+1500))return;
   const i64 d=mag(p-cur);if(d<2200)return;
   const bool direct=T.clear(cur,p,unitrad(u.body));
   i64 val2=toward_danger(o,p)*3/2-d/3+(direct?2800:-4800)+bias;
   if(mode==ADAPT && ablation!=5){
    for(const auto& foe:o.units)if(foe.team!=u.team&&foe.alive){
     const auto& v=tr[foe.vis_slot];
     if(v.at<o.t-12||hunter_pressure[foe.vis_slot]<420)continue;
     const Pos recall=v.p+v.dv*imax(0LL,o.t-v.at);
     const auto pred=mag(p-recall);
     if(pred<19000)val2-=iclamp(hunter_pressure[foe.vis_slot],0LL,4200LL)*(20000-pred)/16000;
    }
   }
   
   if(ally.alive) {
     const auto sep=mag(p-pos(ally));
     val2-=sep/(mode==KEEP?4:7);
     if(sep<4500&&toward_danger(o,p)<20000)val2-=2000;
   }
   if(T.cfg.lake.bush(p.x,p.y)>=0)val2+=T.cfg.lake.bush(cur.x,cur.y)>=0?1700:3800;
   if(mortar && mag(p-Pos{o.mortar_x,o.mortar_y})<o.mortar_radius+1500)val2-=40000;
   if(val2>val){best=p;val=val2;}
  };
  // Scout a navigable corridor as well as lateral directions, avoid map corners.
  i64 ff=u.dir;
  int kk=closest_enemy(T,o,cur,near);
  if(kk>=0)ff=hd(cur-pos(o.units[kk]));
  for(i64 a:{0,35000,-35000,65000,-65000,95000,-95000,135000,-135000,180000}){
   evaluate(cur+vec(13500,ff+a),400);evaluate(cur+vec(27000,ff+a),0);
  }
  if(T.cfg.lake.on){
   for(int i=0;i<3;++i){
    evaluate(T.shore(i,T.cfg.lake.outer+4000),2400);
    evaluate(T.shore(i,T.cfg.lake.inner-2500),1300);
   }
   for(auto b:T.cfg.lake.grass)evaluate({b.x,b.y},1600);
  }
  if(best==cur&&kk>=0)best=T.safe_goal(cur,cur+vec(6000,ff),unitrad(u.body));
  last_flee=o.t;flee_to=best;return best;
 }
 Pos opening(const Terrain& T,const Obs& o,Pos crown,bool artillery) {
  const auto& u=o.units[o.self_slot];Pos cur=pos(u);
  if(!T.cfg.lake.on)return crown;
  if((tune&SHORTEST_ENTRY)&&(o.t<210||(tune&SUSTAINED_ENTRY)&&o.t<birth_at+115))return sprint_open(T,o,artillery?Pos{T.cfg.lake.mx,T.cfg.lake.my}:crown,artillery);
  const auto L=T.cfg.lake;const Pos lc{L.cx,L.cy};
  auto gate=T.cfg.crown_gates[u.team];
  // Traits are uniform relative to edge geometry, not numbered teams.
  if(route<0){
   int rel=seat_pref?-1:1;
   if(mode==FAST||mode==ARTY){
    // Favor the nearer bank for the designated runner; the partner can cross the
    // other side to limit body-blocks and to screen a ranged rival.
    Pos tangent=vec(1100,atan2_mdeg(-gate.y,-gate.x)+90000);
    rel=dot(cur-Pos{gate.x,gate.y},tangent)>0?-1:1;
   }
   route=T.spawn_relative_bridge(u.team,rel);
  }
  const auto d=mag(cur-lc);
  if(mode==ADAPT && ablation!=5 && !route_decided && o.t>=28 && o.t<150 && d>L.outer+3500 && !T.own_pod(u)){
   bool opponent_seen=false;for(const auto& e:o.units)opponent_seen|=e.alive&&e.visible&&e.team!=u.team&&!T.own_pod(e);
   if(opponent_seen){
    auto chosen=choose_br(T,o,route);route_decided=true;
    if(chosen!=route){++adapt_switches;route=chosen;opening_wp=0;motion_tick=-20;}
   }
  }
  if((tune&POLAR_OPENER)&&o.t<230&&d>L.inner+2400&&mode!=PINCH){
   auto norm=hd(Pos{gate.x,gate.y}-lc);
   auto delta=angle_diff_mdeg(norm,L.angles[route]);
   auto pt=[&](int j){
    if(j==3)return T.shore(route,L.inner-2800);
    return lc+vec(L.outer+3100,j==0?norm+delta/2:j==1?norm+delta*3/4:L.angles[route]);};
   while(opening_wp<3&&mag2(pt(opening_wp)-cur)<2050LL*2050)++opening_wp;
   if(d<L.outer-2000&&L.bridge(cur.x,cur.y,0)>=0)opening_wp=3;
   return pt(opening_wp);
  }
  if(d<L.outer+4000&&d>L.inner-2200&&L.bridge(cur.x,cur.y,unitrad(u.body))>=0)
    return artillery?Pos{L.mx,L.my}:crown;
  if(d<=L.inner-1250)return artillery?Pos{L.mx,L.my}:crown;
  if(d<=L.outer+5500&&mag(cur-T.shore(route,L.outer+2200))<7000)
    return T.shore(route,L.inner-1500);
  if(!artillery&&mode==FAST&&o.t<100){
   // Skip the explicit staging point when there is already a direct legal opening.
   if(T.clear(cur,crown,unitrad(u.body)))return crown;
  }
  if(!artillery&&mode==PINCH && opening_runner(T,o)!=o.self_slot){
   auto mouth=T.shore(route,L.outer+5000);
   Pos best=mouth; i64 clos=8500;
   for(auto b:L.grass){auto cc=Pos{b.x,b.y};i64 dd=mag(cc-mouth);if(dd<clos&&T.legal(cc,unitrad(u.body))){best=cc;clos=dd;}}
   if(mag(best-cur)<4200&&o.t>83)return crown;
   return best;
  }
  return T.shore(route,L.outer+2100);
 }
 Pos pinch(const Terrain& T,const Obs& o,int mark,Pos here,Pos crown,i64 near)const{
  const bool known=mark>=0;
  if(!T.cfg.lake.on||!known)return crown;
  const auto& e=o.units[mark];
  Pos t=pos(e);if(mark==o.public_crown_holder&&e.visible==0)t=crown;
  const auto L=T.cfg.lake;
  const i64 distance=mag(t-here),r=mag(t-Pos{L.cx,L.cy});
  // Side pincer: if the enemy is outside, occupy its closest dry bridge mouth
  // or in-range grass. Directly fight once close; do not orbit a dead target.
  if(r<L.outer&&r>L.inner && distance>16500){
   const int br=L.bridge(t.x,t.y,0);
   if(br>=0){
    Pos a=T.shore(br,L.outer+2600),b=T.shore(br,L.inner-2300);
    return mag2(a-here)<mag2(b-here)?a:b;
   }
  }
  if(distance>16500&&near>9500){
   Pos best=t; i64 bs=24000;
   for(auto b:L.grass){
    Pos c{b.x,b.y};auto z=mag(c-t);
    if(z<bs&&mag(c-here)<38000&&!T.cover(c,t,300,true)){best=c;bs=z+2000;}
   }
   if(!(best==t)&&mag(best-here)>1150)return best;
  }
  return t;
 }
 Pos intercept(const Terrain& T,const Obs& o,int holder,Pos crown) {
   const auto& u=o.units[o.self_slot];const Pos h=pos(u);
   const auto& L=T.cfg.lake;
   const auto& victim=o.units[holder];
   if(!L.on||!victim.alive)return crown;
   const auto lc=Pos{L.cx,L.cy};const auto d=mag(crown-h);const auto rc=mag(crown-lc);
   if(d<14500)return crown;
   Pos flow=tr[holder].at>=o.t-6?tr[holder].dv:Pos{};
   // A hidden player's *marker* motion remains public, but don't make a hard
   // lead from the last visible velocity after a long concealment.
   i64 len=mag(flow);
   if(len>1160)flow=vec(1160,hd(flow));
   Pos ahead=crown+flow*13;
   if(!T.legal(ahead,unitrad(victim.body)))ahead=crown;
   bool carrier_land=rc<L.inner||rc>L.outer;
   // A quiet marker on a bank is not evidence of an intended bridge. Commit
   // a cut only while the carrier is visibly traveling toward it, or already
   // inside the span. Otherwise team members should search/approach the marker.
   if(carrier_land&&(!victim.visible||len<230||tr[holder].turn_instability>15))return crown;
   const auto nearest=[&](Pos p,i64 r){i64 best=99999999999LL;int k=0;
    for(int j=0;j<3;++j){auto q=mag2(p-T.shore(j,r));if(q<best){best=q;k=j;}}
    return k;};
   int exit=nearest(ahead,(rc<L.inner?L.inner:L.outer)+2100);
   if(!carrier_land){
    int b=L.bridge(crown.x,crown.y,0);if(b>=0)exit=b;
   }

   bool outwards=carrier_land?(rc<L.inner):(dot(flow,crown-lc)>4000);
   const i64 rad=outwards?L.outer+3400:L.inner-4300;
   Pos q=T.shore(exit,rad,seat_pref?-1300:1300);
   bool good=false;
   const auto to_exit=mag(crown-q),ours=mag(h-q);
   if(carrier_land&&dot(q-crown,flow)<0 && to_exit>19000)return crown;
   const auto ally=o.units[o.self_slot^1];
   int body=body_base_speed(u.body),selfish=body_base_speed(victim.body);
   const auto running=imax(1,static_cast<int>(selfish));
   const auto v_eta=to_exit/running+7;
   const auto own_eta=ours/imax(1,body)+(T.clear(h,q,unitrad(u.body))?0:14);

   if((seat_pref||ally.alive)&&own_eta<=v_eta+3&&ours>1300&&to_exit<56500&&
       !T.cover(q,T.shore(exit,(L.inner+L.outer)/2),450,true)){
    good=true;
   }
   if(good){++intercept_attempts; return q;}
   // On a dry side with positive velocity, cut its retreat instead of following
   // its exact footsteps. Do not enter the lake for an optimistic lead.
   if(carrier_land&&d>18000&&d<57000){
     auto want=crown+flow*12;
     if(T.legal(want,unitrad(u.body))&&T.clear(h,want,unitrad(u.body))&&mag2(want-crown)<19000LL*19000)return want;
   }
   return crown;
 }
 Pos map_goal(const Terrain& T,const Obs& o,int target,i64 near){
  const auto& u=o.units[o.self_slot];const auto& ally=o.units[o.self_slot^1];
  const Pos here=pos(u),crown{o.public_crown_x,o.public_crown_y};
  const int holder=o.public_crown_holder;
  const bool owns=holder>=0&&o.units[holder].team==u.team;
  const bool carry=holder==o.self_slot;
  const bool close=near<15500;
  const int lead=std::max(o.crown_scores[(u.team+1)%3],o.crown_scores[(u.team+2)%3])-o.crown_scores[u.team];
  if(T.own_pod(u)){if(!(tune&SHORTEST_ENTRY)){route=-1;opening_wp=0;}return opening(T,o,crown,false);}
  if(carry){
   bool retreat=mode==KEEP||mode==ARTY||u.hp*5<u.max_hp*3||lead<=-15||near<5500;
   if((tune&SCORE_PHASE)&&lead<12&&near<22300&&target>=0){
    auto& e=o.units[target];auto d=mag(pos(e)-here);
    if((e.main_w==WEP_BLADE&&d<20000&&e.hp+e.shield>=4800)||
       (e.ult_s==ULT_DEATH&&d<65000&&u.hp+u.shield<11900&&u.grievous_t>5))
      retreat=true;
   }
   if(ablation==3)retreat=false;
   if(mode==PINCH&&u.hp*5>u.max_hp*3&&near<11500&&lead>-10)retreat=false;
   if((tune&ENDGAME)&&o.left<420){
    i64 needed=lead-o.left/20;
    if(needed>10&&u.hp*2>u.max_hp){
     retreat=false; // holding alone won't close the gap
     if(target>=0&&o.units[target].hp<=o.units[target].max_hp*2/3)return pos(o.units[target]);
    }
    if(lead<-10||needed<0&&lead<=7)retreat=true;
   }
   if(retreat&&(near<50000||T.cfg.lake.bush(here.x,here.y)<0))return count_escape(T,o,near);
   if(close&&target>=0)return pos(o.units[target]);
   // In a secured pocket, pause instead of oscillating around the goal.
   if(near>30000 && T.cfg.lake.bush(here.x,here.y)>=0)return here;
   if((tune&HOLD_IN_GRASS)&&mode==KEEP && T.cfg.lake.on && near>36500){
    Pos best=here;i64 cost=32500;
    for(auto b:T.cfg.lake.grass){Pos p{b.x,b.y};i64 d=mag(p-here);
     if(d<cost&&toward_danger(o,p)>21500&&T.legal(p,unitrad(u.body))){best=p;cost=d;}}
    if(!(best==here))return best;
   }
   return near<38000?count_escape(T,o,near):here;
  }
  const auto& L=T.cfg.lake;
  bool mortar=(CROWN_PROFILE>=4 && seat_pref && holder>=0 && (owns||near>23500) && mag(here-Pos{L.mx,L.my})<42500)||mode==ARTY||(mode==ADAPT&&seat_pref==1&&(owns||near>30000));
  if(ablation==4)mortar=false;
  if(mortar && L.on && L.mortar && (o.mortar_cd<60||o.mortar_hp==0) && (opening_runner(T,o)!=o.self_slot||!ally.alive)){
   Pos m{L.mx,L.my};
   if(!close&&mag2(m-here)>4600LL*4600 && mag2(m-here)<78000LL*78000)return o.t<190&&!owns?opening(T,o,crown,true):m;
  }
  if((tune&SUSTAINED_ENTRY)&&o.t>220&&o.t<birth_at+115&&near>22500&&T.cfg.lake.on&&
      mag(here-Pos{L.cx,L.cy})>L.outer-700&&mag(crown-Pos{L.cx,L.cy})<L.inner)
    return sprint_open(T,o,crown,false);
  if(holder<0){return o.t<240?opening(T,o,crown,mortar&&opening_runner(T,o)!=o.self_slot):crown;}
  if(owns){
   if(!ally.alive)return crown;
   if(target>=0){
    const Pos v=pos(o.units[target]);const i64 dd=mag(v-crown);
    if(mode==PINCH && dd>26000)return pinch(T,o,target,here,crown,near);
    if(mode==KEEP || mode==ADAPT){
     if(o.t<hold_anchor_until && mag(cover_anchor-crown)<23000
        && !T.cover(cover_anchor,v,400,true) && mag(cover_anchor-here)>1250) return cover_anchor;
     // Shield the carrier rather than duplicate its exact path.
     Pos q=towards(crown,v,imin(8300,dd/2));
     if(mag(q-here)<2400 && dd>20000)return here;
     if(mode==KEEP&&dd>8600&&T.cfg.lake.on){
      Pos best=T.safe_goal(here,q,unitrad(u.body));i64 bestCost=mag2(q-best)/100+10000;
      for(i64 a:{35000,-35000,65000,-65000}){
       auto cand=crown+vec(8000,hd(v-crown)+a);
       if(!T.legal(cand,unitrad(u.body))||T.cover(cand,v,300,true))continue;
       i64 cost=mag(cand-here)+mag(cand-q)/2;
       if(T.cfg.lake.bush(cand.x,cand.y)>=0)cost-=5000;
       if(cost<bestCost){bestCost=cost;best=cand;}
      }
      cover_anchor=best;hold_anchor_until=o.t+13;return best;
     }
     return q;
    }
    return towards(crown,v,imin(12000,dd*2/3));
   }
   return mag2(pos(ally)-here)>12200LL*12200?pos(ally):here;
  }
  if((tune&SUSTAINED_ENTRY)&&(tune&SCORE_PHASE)&&o.left<440&&lead>20&&target>=0){
    const auto& e=o.units[target];const auto et=pos(e);
    if(lead>o.left/20+16&&e.hp+e.shield<4600&&mag(et-here)<26500)return et;
  }
  if(mode==INTERCEPT && !close && holder>=0)return intercept(T,o,holder,crown);
  if((mode==PINCH||mode==ADAPT) && !close && target>=0)return pinch(T,o,holder,here,crown,near);
  if(target>=0&&near<14500){
   const auto& e=o.units[target];
   if(mode==FAST&&target!=holder&&u.main_w==WEP_BLADE&&e.hp<2400)return pos(e);
   if(u.main_w!=WEP_BLADE&&u.hp<u.max_hp*2/3&&near<7900)return count_escape(T,o,near);
  }
  return crown;
 }

 Pos aim_pos(const Terrain& T,const Obs& o,int id,int weapon,int wind=0,bool chase=false)const{
  const auto& u=o.units[o.self_slot];const auto& v=o.units[id];
  if((tune&PRED_AIM)&&ablation!=1){
   auto shooter=u;
   if(CROWN_PROFILE>=4){shooter.x=launch.x;shooter.y=launch.y;}
   auto q=model_aim(T,shooter,v,tr[o.self_slot],tr[id],weapon,wind,tune,CROWN_PROFILE<4&&bool(tune&MOVING_MUZZLE));
   // Convert to the existing relative-angle interface without losing the
   // predicted muzzle correction.
   return q.contact+pos(u)-q.origin;
  }
  i64 d=mag(pos(v)-pos(u));
  int t=weapon==WEP_ENERGY?(3+d/2000):weapon==WEP_SNIPER?(3+wind+d/5500):weapon==WEP_BLADE?(3+wind):14;
  if(chase)t+=4;
  if(v.windup_t>=t&&!v.dash_t && (v.windup_kind>=3))t=0;
  if(v.stun_t>t)t=0;
  if(ablation==1)t=0;
  return project(T,v,tr[id],t);
 }
 int close_heal(const Terrain& T,const Obs& o,i64 near)const{
  const auto& u=o.units[o.self_slot];const auto& ally=o.units[o.self_slot^1];
  i64 gap=u.max_hp-u.hp,ag=ally.max_hp-ally.hp;
  i64 ag_priority=ag+(ally.vis_slot==o.public_crown_holder?900:0);
  if(ally.alive&&mag2(pos(u)-pos(ally))<39000LL*39000&&ag>=1500&&ag_priority>gap+550)return ally.vis_slot;
  return gap>=(near<11000?2050:1400)?u.vis_slot:-1;
 }
 Action movement(const Terrain& T,const Obs& o,Pos goal,bool emergency=false){
  const auto& u=o.units[o.self_slot];const Pos h=pos(u);const i64 r=unitrad(u.body);
  const bool crown=o.public_crown_holder==u.vis_slot;
  const bool chase_drop=o.public_crown_holder<0 && mag2(goal-Pos{o.public_crown_x,o.public_crown_y})<500LL*500;
  const i64 stop=chase_drop?imax(100,r+500-body_base_speed(u.body)):1250;
  bool stopping=mag2(h-goal)<stop*stop;
  if(stopping&&!emergency)return {};
  auto q=T.safe_goal(h,goal,r);
  auto seek=[&](){return (tune&AXIAL_NAV)?T.hex_heading(h,q,r,seat_pref?-1:1):T.heading(h,q,r);};
  i64 forward;
  if(o.t-motion_tick<=4 && !emergency && mag2(q-old_goal)<5000LL*5000){
   forward=old_bearing;
   if(!T.clear(h,h+vec(2500,forward),r))forward=seek();
  }else{
   forward=seek();old_bearing=forward;motion_tick=o.t;old_goal=q;
  }
  Motion standing=risk(T,o,tr,h,h,-1,tune&TRACK_SNIPER);
  if(stopping)forward=u.dir;
  i64 angle=forward,res_best=std::numeric_limits<i64>::min();
  bool mobility= o.t-wake_skill>=INPUT_DELAY+1 && u.cd_move<=INPUT_DELAY;
  bool do_dash=false;
  const auto speed=body_base_speed(u.body);
  bool useHazards=ablation!=2;
  auto grade=[&](i64 a,bool dash){
    i64 step=dash?6100:imax(2100,speed*5);
    if(dash&&mag2(q-h)<5400LL*5400 && !emergency)return;
    Pos dest=h+vec(step,a),late=h+vec(step+(dash?1600:1500),a);
    if(!T.clear(h,dest,r))return;
    if(!T.clear(dest,late,r))late=dest;
    const i64 advance=mag(q-h)-mag(q-dest);
    i64 v=advance/2+step/4-iabs(angle_diff_mdeg(a,forward))/55;
    Motion m{};
    if(useHazards && (!T.own_pod(u)))m=risk(T,o,tr,dest,late,dash?MOVE_DASH:-1,tune&TRACK_SNIPER);
    v-=m.danger*(emergency?5:crown?3:2);
    if(dash){v-=(emergency||T.own_pod(u))?220:1275;if(mode==FAST && o.t<210)v+=360;}
    if(v>res_best){res_best=v;angle=a;do_dash=dash;}
  };
  const bool danger=emergency||standing.danger>=900||o.mortar_state==2;
  bool direct=T.clear(h,h+vec(imax(2100,speed*5),forward),r);
  if(direct&&!danger&&!mobility)return act(ACT_MOVE,forward);
  const i64 left=seat_pref?-1:1;
  for(i64 d:{0,18000,-18000,39000,-39000,68000,-68000,95000,-95000,130000,-130000,180000}) {
    const i64 a=norm_mdeg(forward+left*d);
    grade(a,false);
    if(mobility&&u.move_s==MOVE_DASH&&(danger||iabs(d)<=39000))grade(a,true);
  }
  if(res_best==std::numeric_limits<i64>::min()){
   // At a tight corner try a short sidestep instead of holding the obstructed drive.
   for(i64 d:{0,30000,-30000,60000,-60000,90000,-90000,150000,-150000,180000}){
    auto a=norm_mdeg(forward+d*left);if(T.clear(h,h+vec(900,a),r))return act(ACT_MOVE,a);}
   return act(ACT_MOVE,forward);
  }
  if(do_dash){wake_skill=o.t;return act(ACT_MOVE_SKILL,angle);}
  if(mobility && u.move_s==MOVE_HASTE && (!(tune&SUSTAINED_ENTRY)||u.spawn_haste_t<=7||emergency) && (!T.own_pod(u)||(bool(tune&OPENING_HASTE)&&o.t<100&&u.spawn_haste_t<=INPUT_DELAY)) && !emergency && mag(q-h)>12500 && (!o.mortar_state||standing.danger<1800)){
    wake_skill=o.t;return act(ACT_MOVE_SKILL,angle);
  }
  if(mobility && u.move_s==MOVE_STEALTH && crown && !T.own_pod(u) && !emergency && T.cfg.lake.bush(h.x,h.y)<0 && toward_danger(o,h)<28000){
    wake_skill=o.t;return act(ACT_MOVE_SKILL,angle);
  }
  return act(ACT_MOVE,angle);
 }

 Pos evacuate(const Terrain& T,const Obs& o,Pos enemy_goal)const{
  const auto& u=o.units[o.self_slot];
  const Pos here=pos(u),aim{o.mortar_x,o.mortar_y};
  i64 r=unitrad(u.body),against=hd(here-aim);
  if(here==aim)against=u.dir;
  int rem=static_cast<int>(o.mortar_cd-(500-T.cfg.lake.mortar_impact_delay()));
  int time=std::max(4,rem-INPUT_DELAY);
  i64 speed=body_base_speed(u.body);
  if(u.haste_t>3||u.spawn_haste_t>3)speed=speed*3/2;
  auto planned=imax(7400,speed*imin(36,time));
  Pos best=enemy_goal;i64 fit=std::numeric_limits<i64>::min();
  for(i64 tilt:{0,25000,-25000,50000,-50000,75000,-75000,100000,-100000,125000,-125000,180000}){
   const i64 dir=against+tilt*(seat_pref?-1:1);
   if(!T.clear(here,here+vec(1800,dir),r))continue;
   i64 dist=0;
   // Evaluate the *actually reachable* farthest dry ground. The next action can
   // update the direction, but don't select a path that stops at a wall.
   for(i64 step=1400;step<planned;step+=1500){if(!T.clear(here,here+vec(step,dir),r))break;dist=step;}
   if(dist<=0)continue;
   Pos end=here+vec(dist,dir);
   auto score=(mag(end-aim)-mag(here-aim))*3
     +imin(6500,mag(enemy_goal-here)-mag(enemy_goal-end))/2;
   if(mag(end-aim)>o.mortar_radius+r)score+=5500;
   if(T.cfg.lake.bush(end.x,end.y)>=0)score+=700;
   if(score>fit){fit=score;best=end;}
  }
  return best;
 }

 Action mortar(const Terrain& T,const Obs& o,i64 near){
  if(!T.cfg.lake.on||!T.cfg.lake.mortar||ablation==4)return {};
  if(CROWN_PROFILE<4 && mode!=ARTY&&mode!=ADAPT&&mode!=PINCH)return {};
  const auto& u=o.units[o.self_slot];
  const Pos here=pos(u), focus{o.public_crown_x,o.public_crown_y};
  const auto& L=T.cfg.lake;const auto& mate=o.units[o.self_slot^1];
  if(mag2(here-Pos{L.mx,L.my})>4800LL*4800||o.public_crown_holder==u.vis_slot||o.t<last_mortar+6)return {};
  if(!o.mortar_hp){return near>25600?act(10):Action{};}
  if(o.mortar_cd>INPUT_DELAY||o.mortar_state||T.own_pod(u))return {};
  std::vector<Pos> locs{focus};
  const int holder=o.public_crown_holder;
  const bool owns=holder>=0&&o.units[holder].team==u.team;
  for(int k=0;k<3;++k){
   locs.push_back(T.shore(k,L.outer+800));
   locs.push_back(T.shore(k,(L.inner+L.outer)/2));
   locs.push_back(T.shore(k,L.inner-4300));
  }
  for(const auto& v:o.units)if(v.alive&&v.visible&&v.team!=u.team&&!T.own_pod(v)){
   Pos p=pos(v);Pos f=project(T,v,tr[v.vis_slot],26);
   locs.push_back(p);locs.push_back(f);
   locs.push_back(towards(f,focus,13000));
   if(v.vis_slot==holder){
    // In the field, a holder heading for a mouth is worth threatening beyond
    // its current position. Relays that only follow its marker won't lock it.
    for(int k=0;k<3;++k)if(mag2(p-T.shore(k,L.outer))<33000LL*33000)locs.push_back(T.shore(k,L.outer+8900));
   }
  }
  Pos best; i64 score=0;
  for(Pos at:locs){
   if(!NavGrid::inside_hex(T.cfg,at.x,at.y,0)||mag2(at-here)<16500LL*16500)continue;
   if(mate.alive && mag2(at-pos(mate))< (owns?29000LL*29000:18800LL*18800))continue;
   i64 s=0;
   for(const auto& e:o.units)if(e.alive&&e.visible&&e.team!=u.team&&!T.own_pod(e)){
    const auto r=mag(at-pos(e));
    const auto late=mag(at-project(T,e,tr[e.vis_slot],25));
    const i64 close=imax(0,26000-imin(r,late))+imax(0,22000-imax(r,late))/3;
    s+=close*((e.vis_slot==holder)?16:10)/10;
    if(e.windup_t>4||e.laser_t>8)s+=close/5;
   }
   if(holder>=0&&!owns&&!o.units[holder].visible){s+=imax(0,23000-mag(at-focus));}
   for(int i=0;i<3;++i){
    const auto reach=mag(at-T.shore(i,(L.inner+L.outer)/2));
    if(reach<9200&&mag2(at-focus)<51000LL*51000){
      s+=3500-reach/4;
      if((tune&DENY_LANE)&&(owns||holder<0)){
        auto dry=T.shore(i,L.outer+4000);
        auto arrival=toward_danger(o,dry);
        // Partially prefer the contested corridor that a rival can actually access.
        if(arrival<20000) s+=3000-arrival/10;
        if(owns&&mate.alive && mag2(pos(mate)-dry)<22500LL*22500)s-=11500;
      }
    }
   }
   if(mate.alive)s-=imax(0,31000-mag(at-pos(mate)))*2;
   s-=imax(0,29000-mag(at-here));
   if(s>score){score=s;best=at;}
  }
  if(score<(mode==ARTY?6500:11000))return {};
  last_mortar=o.t;return act(9,best.x,best.y);
 }

 void note_own(const UnitObs& u,Action a,i64 t){
  if((a.kind==ACT_PRIMARY&&u.main_w!=WEP_STAFF)||(a.kind==ACT_SECONDARY&&u.sub_w!=WEP_STAFF)||
     (a.kind==ACT_SKILL&&u.main_w==WEP_STAFF)||(a.kind==ACT_ULT&&u.ult_s!=ULT_BLESS)){
    int remaining=u.windup_t>0?(int)u.windup_t:
      a.kind==ACT_ULT?14:a.kind==ACT_PRIMARY&&u.main_w==WEP_SNIPER?12:
      a.kind==ACT_SECONDARY&&u.sub_w==WEP_SNIPER?12:1;
    recent_attack=imax(recent_attack,t+INPUT_DELAY+remaining);
  }
 }
 Action verdict_response(const Terrain& T,const Obs& o){
  if(!(tune&VERDICT_RESPONSE))return {};
  const auto& u=o.units[o.self_slot];const auto& ally=o.units[o.self_slot^1];
  if(!u.alive||T.own_pod(u)||u.recovery_t>INPUT_DELAY||u.dash_t>INPUT_DELAY||u.laser_t>INPUT_DELAY||u.stun_t>INPUT_DELAY)return {};
  const bool carry=o.public_crown_holder==u.vis_slot, allyHas=o.public_crown_holder==ally.vis_slot;
  const auto here=pos(u); const auto aid=ally.vis_slot;
  const auto self=verdict_threat(T,o,u.vis_slot);
  const auto other=ally.alive?verdict_threat(T,o,aid):VerdictThreat{};
  if(!self.present&&!other.present)return {};
  if(u.windup_t>0){
   if(self.present&&self.eta>6&&(u.windup_kind==3||u.windup_kind==4)){
     if(u.move_s==MOVE_STEALTH&&u.cd_move<self.eta-1)return movement(T,o,here+vec(10000,hd(here-self.origin)),true);
   }
   return {};
  }
  if(o.t<wait_until)return {};
  if(self.present && self.eta>2 && self.eta<75){
   if(u.stealth_t>3)return {};
   if(u.move_s==MOVE_STEALTH&&u.cd_move<=INPUT_DELAY&&o.t-wake_skill>=INPUT_DELAY+1){
     ++verdict_defenses;wake_skill=o.t;return act(ACT_MOVE_SKILL,u.dir);
   }
   // Grass is useful only if our own recent offensive actions do not still
   // disclose us. Check approximate available travel before abandoning combat.
   const auto r=unitrad(u.body),v=body_base_speed(u.body)*(u.haste_t>INPUT_DELAY?3:2)/2;
   i64 best=999999;Pos q;
   for(const auto& g:T.cfg.lake.grass){
     Pos c{g.x,g.y};
     Pos dst=towards(here,c,imax(0,mag(c-here)-imin(g.rx,g.ry)*7/10));
     if(!T.clear(here,dst,r))continue;
     i64 dt=mag(dst-here)/imax(1,v)+INPUT_DELAY;
     if(dt>self.eta-2 || o.t+dt-recent_attack<40)continue;
     if(dt<best){best=dt;q=dst;}
   }
   if(best<999999){++verdict_defenses;return movement(T,o,q,true);}
   if(u.ult_s==ULT_BLESS&&u.sp>=T.cfg.sp_max&&u.ult_target_cd[ULT_BLESS]<=INPUT_DELAY&&u.hp+u.shield<13000){
     ++verdict_defenses;wait_until=o.t+INPUT_DELAY+1;return act(ACT_ULT,u.vis_slot);
   }
   if(u.def_s==DEF_SHIELD&&u.cd_def<=INPUT_DELAY&&self.eta>=16&&u.hp+u.shield<13900&&o.t>wake_skill+INPUT_DELAY){
     ++verdict_defenses;wake_skill=o.t;return act(ACT_DEF_SKILL,u.vis_slot);
   }
   // Ordinary facing can prevent the rear-hit bonus if a tank can survive
   // the body hit but would die to the boosted one. Don't turn into it at
   // arbitrary range or claim the damage will be dodged.
   const i64 bodyHit=carry?10400:13000;
   const auto inbound=hd(here-self.origin);
   if(self.in_flight && self.eta>=3 && self.eta<12 && u.hp>bodyHit+150 &&
      u.hp<bodyHit*3/2 && !u.shield && iabs(angle_diff_mdeg(inbound,u.dir))<59000){
     ++verdict_defenses;return act(ACT_MOVE,hd(self.origin-here),12);
   }
  }
  if(other.present && other.eta>2 && other.eta<48 && !self.present){
   auto A=pos(ally);
   if(u.ult_s==ULT_BLESS&&u.sp>=T.cfg.sp_max&&ally.ult_target_cd[ULT_BLESS]<=INPUT_DELAY&&mag(A-here)<57000&&ally.hp+ally.shield<11300){
    ++verdict_defenses;wait_until=o.t+INPUT_DELAY+1;return act(ACT_ULT,aid);
   }
   if(u.def_s==DEF_SHIELD&&u.cd_def<=INPUT_DELAY&&mag(A-here)<15300&&other.eta>=16&&ally.hp+ally.shield<12800&&o.t>wake_skill+INPUT_DELAY){
    ++verdict_defenses;wake_skill=o.t;return act(ACT_DEF_SKILL,aid);
   }
   if(!carry&&ally.hp+ally.shield<12200&&u.hp+u.shield>5700&&(allyHas||mode==KEEP)&&
      mag(A-here)<19800&&other.in_flight){
    i64 d=mag(other.origin-A);
    auto q=towards(A,other.origin,imin(5500,d/2));
    i64 ours=mag(q-here)/body_base_speed(u.body)+INPUT_DELAY;
    if(d>7400&&ours<other.eta-3&&T.clear(here,q,unitrad(u.body))){++verdict_defenses;return movement(T,o,q);}
   }
  }
  return {};
 }

 // Crown S2 additions. Read solely the three published scores, visible units,
 // final draft, tick and BOOST/MORTAR lines. No exact hidden holder identity.
 Pos seek_boost(const Terrain& T,const Obs& o,Pos normal,i64 near){
   if(!T.cfg.crown_boost_enabled || o.t<830 || o.left<65 ||
      (!boost_active&&boost_timer>(CROWN_PROFILE>=4?64:39)))return normal;
   const auto& u=o.units[o.self_slot];const auto& ally=o.units[o.self_slot^1];
   const auto p=pos(u), c=boost_pos;
   const int owner=o.public_crown_holder;
   const bool carry=owner==u.vis_slot, ally_owns=owner==ally.vis_slot;
   const bool fresh_crown=owner<0&&mag(Pos{o.public_crown_x,o.public_crown_y}-p)<9800;
   if(fresh_crown)return normal;
   if(o.mortar_state==2&&mag2(c-Pos{o.mortar_x,o.mortar_y})<26500LL*26500)return normal;
   auto estimate=[&](const UnitObs& e)->i64{
    if(!e.alive||!e.visible||T.own_pod(e))return 9999;
    const auto rad=unitrad(e.body),spd=body_base_speed(e.body);
    auto d=mag(c-pos(e));if(d>(CROWN_PROFILE>=4?61000:46400))return 9999;
    if(!T.clear(pos(e),c,rad))d+=12600;
    return (d>2300?(d-2300)/spd:0)+e.windup_t+e.recovery_t+e.stun_t;
   };
   const auto ours=estimate(u), other=estimate(ally);
   if(ours>(CROWN_PROFILE>=4?85:64)||(ours+2>=other&&o.self_slot%2!=0)||(ours>other+8))return normal;
   if(carry&&near<21300&&u.hp+u.shield<6400)return normal;
   if((tune&BOOST_SMART)&&carry){
    // Detour only if the race is cheap or meaningful as a team escape.
    if(ours>24&&near<28500)return normal;
    if(ours>35&&near>37500&&o.crown_scores[u.team]>std::max(o.crown_scores[(u.team+1)%3],o.crown_scores[(u.team+2)%3])-8)return normal;
   }
   if((tune&BOOST_SMART)&&o.left<230&&ours>23
       &&o.crown_scores[u.team]+5<std::max(o.crown_scores[(u.team+1)%3],o.crown_scores[(u.team+2)%3]))return normal;
   i64 rivals=9999;for(const auto& e:o.units)if(e.team!=u.team)rivals=imin(rivals,estimate(e));
   if(rivals+16<ours && near<18000) return normal;
   if(ally_owns&&near<8000&&mag(pos(ally)-c)>19000)return normal;
   if(!boost_active&&(boost_timer>(CROWN_PROFILE>=4?60:22)||ours+6<boost_timer))return normal;
   ++seek_boosts;return c;
 }
 Pos kite_melee(const Terrain& T,const Obs& o,Pos goal,i64 nearest){
   const auto& u=o.units[o.self_slot];const auto& ally=o.units[o.self_slot^1];
   if(u.main_w==WEP_BLADE||T.own_pod(u)||o.t<117)return goal;
   auto p=pos(u);int who=-1;i64 closest=40000;
   for(const auto& e:o.units)if(e.team!=u.team&&e.visible&&e.alive&&!T.own_pod(e)&&
    (e.main_w==WEP_BLADE||e.sub_w==WEP_BLADE)){
    auto d=mag(pos(e)-p);
    if(d<closest&&!T.cover(p,pos(e),1200,false)){who=e.vis_slot;closest=d;}
   }
   if(who<0)return goal;
   const auto& e=o.units[who];const auto ep=pos(e);
   bool ranged=u.main_w==WEP_ENERGY||u.main_w==WEP_SNIPER;
   auto dvec=p-ep;auto clos=dot(tr[who].dv,dvec)/imax(closest,1);
   i64 want=ranged?19800:14700;
   if(o.public_crown_holder==who)want-=2800;
   if(o.public_crown_holder==u.vis_slot)want+=2600;
   if(e.windup_kind==1||e.windup_kind==2||e.phantom_t>0)want+=1300;
   if(u.hp+u.shield>=9500&&e.hp+e.shield<4500)want-=4200;
   if(closest>want&&!(kite_until>=o.t&&closest<want+2600))return goal;
   if(o.public_crown_holder<0&&mag(Pos{o.public_crown_x,o.public_crown_y}-p)<4300&&closest>9100)return goal;
   if(kite_until>=o.t&&o.t<kite_at+7&&mag(kite_goal-p)>2600&&T.clear(p,p+vec(1900,hd(kite_goal-p)),unitrad(u.body)))
     return kite_goal;
   const auto base=hd(dvec);
   const auto& L=T.cfg.lake;
   i64 best=-1000000000;Pos out=goal;
   auto eval=[&](Pos q){
    const auto r=unitrad(u.body);
    if(!T.legal(q,r)||!T.clear(p,q,r))return;
    const i64 dist=mag(q-p);const auto a=hd(q-p);
    auto at=pos(e)+tr[who].dv*imin(11,dist/body_base_speed(u.body));
    i64 gap=mag(q-at), value=imin(gap,23500)*2;
    auto m=p+vec(imin(dist,7000),a);
    value+=mag(m-ep);
    for(const auto& foe:o.units)if(foe.alive&&foe.visible&&foe.team!=u.team&&foe.vis_slot!=who){
     const i64 f=mag(q-pos(foe));
     if(f<16900)value-=((16900-f)*(foe.main_w==WEP_BLADE?3:2));
     if(f>2700&&f<57000&&foe.main_w==WEP_SNIPER&&!T.cover(pos(foe),q,250,true))value-=3400;
    }
    if(ally.alive){
     const i64 allyd=mag(q-pos(ally));
     value-=imax(0,allyd-9700)/3;
     if(allyd<5300)value-=3600;
    }
    if(L.bush(q.x,q.y)>=0&&o.t>last_self_attack+27)value+=1850;
    if(T.cover(q,ep,300,true))value+=1800;
    if(o.mortar_state==2&&mag2(q-Pos{o.mortar_x,o.mortar_y})<28000LL*28000)value-=24000;
    value-=mag(q-goal)/6;
    if(clos>280)value+=imax(0LL,dot(q-p,dvec)/imax(closest,1))/2;
    if(gap<closest&&dist>4200)value-=(closest-gap)*2;
    if(value>best){best=value;out=q;}
   };
   for(i64 d:{6600LL,12000LL,19000LL})
    for(i64 a:{0LL,28000LL,-28000LL,59000LL,-59000LL,85000LL,-85000LL,115000LL,-115000LL})
     eval(p+vec(d,base+a));
   if(L.on && closest<19000)for(int j=0;j<3;++j){eval(T.shore(j,L.inner-2300));eval(T.shore(j,L.outer+3000));}
   if(!(out==goal)){kite_goal=out;kite_until=o.t+8;kite_at=o.t;++kiters;}
   return out;
 }
 Pos counter_carry(const Terrain& T,const Obs& o,Pos goal,i64 near){
  const auto& self=o.units[o.self_slot];const auto& ally=o.units[o.self_slot^1];
  const int h=o.public_crown_holder;
  const auto p=pos(self);const auto& L=T.cfg.lake;
  Pos c{o.public_crown_x,o.public_crown_y};
  if(o.t<190||near<9200||!L.on||(h>=0&&o.units[h].team==self.team)||!ally.alive)return goal;
  auto r=mag(c-Pos{L.cx,L.cy});
  // One pursuer, one cutter. For hidden carriers use the public crown
  // location, not old identity or velocities; don't sprint toward a blind corner.
  const i64 d=mag(c-p), da=mag(c-pos(ally));
  const auto aAngle=hd(pos(ally)-c), pAngle=hd(p-c);
  bool pursuer=d<da-3400||(d<da+3400&&!seat_pref);
  if(pursuer||d<17300)return goal;
  if(h>=0&&o.units[h].visible){
   auto q=intercept(T,o,h,c); if(!(q==c)){++counter_carry_steps;return q;}
  }
  int br=-1;i64 merit=-100000000;Pos result=goal;
  for(int k=0;k<3;++k){
   Pos q=T.shore(k,r>L.outer?L.outer+6700:L.inner-2000,seat_pref?-1800:1800);
   if(!T.legal(q,unitrad(self.body)))continue;
   auto travel=mag(q-p);
   auto dv=mag(q-c);
   if(travel>41000||dv>35000||T.cover(q,c,320,true))continue;
   auto weCover=iabs(angle_diff_mdeg(hd(q-c),aAngle));
   auto sc=weCover/4-dv/2-travel+(!T.cover(p,q,800,false)?1800:-4500);
   if(((r>=L.outer)&&(mag(p-Pos{L.cx,L.cy})<L.inner))|| (r<L.inner&&mag(p-Pos{L.cx,L.cy})>=L.outer))sc-=6500;
   if(sc>merit){merit=sc;br=k;result=q;}
  }
  if(br>=0&&merit>-18000){++counter_carry_steps;return result;}
  return goal;
 }
 Pos ranged_post(const Terrain& T,const Obs& o,Pos g,i64 near,const UnitObs* target){
  const auto& u=o.units[o.self_slot];const auto& v=o.units[o.self_slot^1];
  const auto p=pos(u),c=Pos{o.public_crown_x,o.public_crown_y};
  if(T.own_pod(u)||o.public_crown_holder==u.vis_slot||!target||
     (u.main_w!=WEP_SNIPER&&u.main_w!=WEP_ENERGY)||!v.alive||o.t<130)return g;
  const auto e=pos(*target); const auto& L=T.cfg.lake;
  if(!L.on|| (o.public_crown_holder<0&&mag(c-p)<12000) || near<8700)return g;
  const bool snipe=u.main_w==WEP_SNIPER;
  const auto range=snipe?63800:34500,minrange=snipe?17800:11300;
  if(mag(e-p)>range+9500&&mag(c-p)>range+13000)return g;
  if((o.t<post_at+10)&&mag(post_goal-p)>1350&&(!T.cover(post_goal,e,500,true)||near<13500))return post_goal;
  Pos result=g; i64 best=-99999999;
  i64 rad=unitrad(u.body);
  auto rate=[&](Pos q){
    if(!T.legal(q,rad))return;
    const auto travel=mag(q-p),r=mag(q-e),d=mag(q-c);
    if(travel>where_limit(near)||r<5300)return;
    const bool same=T.clear(p,q,rad);
    if(!same&&travel>9500)return;
    i64 score=-travel/3-(!same?4100:0);
    auto reach=[&](const UnitObs& j){auto d1=mag(q-pos(j));return d1<17200?(17200-d1)*(j.main_w==WEP_BLADE?5:2):0;};
    for(const auto& j:o.units)if(j.alive&&j.visible&&j.team!=u.team){
     score-=reach(j);
     if(j.vis_slot!=target->vis_slot&&j.main_w==WEP_SNIPER&&mag(pos(j)-q)<65000&&!T.cover(pos(j),q,360,true))score-=3800;
    }
    auto projected=project(T,*target,tr[target->vis_slot],imax(0,travel/body_base_speed(u.body)));
    const auto see=T.cover(q,projected,snipe?420:520,true);
    if(!see)score+=8000;
    else score-=6900;
    if(r>range)score-=2*(r-range);
    if(r<minrange)score-=(minrange-r)*2;
    if(snipe&&r>26000&&r<55000)score+=3800;
    if(!snipe&&r>18500&&r<30000)score+=3900;
    const bool owned=o.public_crown_holder==v.vis_slot;
    if(owned)score-=imax(0,mag(pos(v)-q)-15000)/3;
    else score-=imax(0,d-imo(10000,range-12000))/4;
    if(L.bush(q.x,q.y)>=0&&o.t-last_self_attack>20)score+=3300;
    if(o.mortar_state==2&&mag2(q-Pos{o.mortar_x,o.mortar_y})<27500LL*27500)score-=44000;
    if(score>best){best=score;result=q;}
  };
  rate(p);rate(g);
  const auto hd0=hd(e-p);
  for(i64 d:{6800LL,11700LL})for(i64 a:{45000LL,-45000LL,73000LL,-73000LL,102000LL,-102000LL,155000LL,-155000LL,0LL})
    rate(p+vec(d,hd0+a));
  i64 dp=mag(result-p);
  if(dp<2300 && near>14700 && o.t/16%2) {
   // Vary lateral path rather than preprogramming repeated alternating input.
   auto a=seat_pref?67000:-67000;
   if(T.clear(p,p+vec(5700,hd0+a),rad) && !T.cover(p+vec(5700,hd0+a),e,500,true))
    result=p+vec(5700,hd0+a);
  }
  post_at=o.t;post_goal=result;return result;
 }
 static i64 where_limit(i64 near){return near>35000?19600:14300;}
 static i64 imo(i64 x,i64 y){return imax(x,y);}
 Action early_defense(const Terrain& T,const Obs& o,i64 near){
    const auto& u=o.units[o.self_slot];const auto& mate=o.units[o.self_slot^1];
    const auto p=pos(u);int def=-1; i64 dt=999999, md=999999;
    for(const auto& e:o.units)if(e.alive&&e.visible&&e.team!=u.team&&!T.own_pod(e)){
      const auto threat=e.main_w==WEP_BLADE||e.sub_w==WEP_BLADE;
      if(!threat)continue;
      const auto r=mag(pos(e)-p);
      if(r<dt&&!T.cover(pos(e),p,0,true)){dt=r;def=e.vis_slot;}
      if(mate.alive)md=imin(md,mag(pos(e)-pos(mate)));
    }
    if(def<0)return {};
    const auto& e=o.units[def];
    const auto closing=dot(tr[e.vis_slot].dv-tr[o.self_slot].dv,p-pos(e))/imax(1,dt);
    const bool foeAttack=e.windup_t>=2&&(e.windup_kind==1||e.windup_kind==2);
    if(u.def_s==DEF_DEFLECT&&u.deflect_t<=INPUT_DELAY&&dt>7300&&dt<12400&&closing>290&&
       u.hp+u.shield < 9100 && e.hp+e.shield>3400 && u.main_w!=WEP_BLADE && !foeAttack)
     return act(ACT_DEF_SKILL,hd(pos(e)-p));
    if(u.def_s==DEF_SHIELD&&!u.shield &&
       ((near<23500&&closing>210&&(u.hp<u.max_hp*8/10||o.public_crown_holder==u.vis_slot))||
        (o.public_crown_holder==u.vis_slot&&dt<16500)))return act(ACT_DEF_SKILL,u.vis_slot);
    if(u.def_s==DEF_SHIELD&&mate.alive&&mate.shield==0&&md<23000&&o.public_crown_holder==mate.vis_slot&&
       mag2(pos(mate)-p)<14500LL*14500&&mate.hp>1900&&mate.hp<mate.max_hp*8/10)return act(ACT_DEF_SKILL,mate.vis_slot);
    return {};
 }
 Action handoff_support(const Terrain& T,const Obs& o,i64 near){
  const auto& u=o.units[o.self_slot];const auto& q=o.units[o.self_slot^1];
  const auto p=pos(u);
  if(u.main_w!=WEP_STAFF||u.cd_skill>INPUT_DELAY||!q.alive||near<7700)return {};
  const bool ours=o.public_crown_holder==q.vis_slot;
  if((ours&&(q.hp*5<q.max_hp*4||q.grievous_t>12)&&mag2(pos(q)-p)<48500LL*48500)||
     (u.hp*2<u.max_hp&&near<24000)){
    auto at=ours?project(T,q,tr[q.vis_slot],13):p;
    if(T.legal(at,unitrad(q.body))&&mag2(at-p)<=57000LL*57000)return act(ACT_SKILL,at.x,at.y);
  }
  return {};
 }
 Action blade_geometry(const Terrain& T,const Obs& o,const UnitObs& u,const UnitObs* foe,bool main,int w)const{
  const auto here=pos(u);
  if(!foe)return {};
  const auto e=pos(*foe);
  const auto dx=e-here;
  const auto D=mag(dx),r=unitrad(u.body);
  if(D>11300)return {};
  std::array<Pos,6> sample{};
  const auto& trk=tr[foe->vis_slot];
  auto dv=trk.dv;
  if(foe->stun_t>4||foe->laser_t>6||(foe->windup_t>=5&&foe->windup_kind>=3))dv={};
  if(D<6200&&mag(dv)>1150)dv=vec(1150,hd(dv));
  const int delay=imax(3,w>0?w:7);
  sample[0]=e;sample[1]=project(T,*foe,trk,delay/2);
  sample[2]=T.clear(e,e+dv*delay,unitrad(foe->body))?e+dv*delay:sample[1];
  sample[3]=sample[1]+dv;sample[4]=sample[1]-dv;
  sample[5]=e+vec(body_base_speed(foe->body)*delay/2,hd(dx));
  auto seek=CROWN_PROFILE>=4?launch:here+tr[o.self_slot].dv*2;
  if(!T.clear(here,seek,r))seek=here;
  const i64 basic=hd(e-seek),raw=hd(sample[2]-seek);
  const bool wall=T.cover(here,e,0,true);
  const i64 base_score=5900+unitrad(foe->body);
  i64 best=-9999999,bd=basic,bs=0;
  for(auto center:{basic,raw,foe->dir}){
   for(i64 off:{0LL,19000LL,-19000LL,42000LL,-42000LL,68000LL,-68000LL}){
    const auto aim=norm_mdeg(center+off);
    auto heading=aim;
    if(w>0)heading=norm_mdeg(u.windup_arg0+iclamp(angle_diff_mdeg(aim,u.windup_arg0),-30000LL,30000LL));
    i64 follow=(mag(sample[1]-seek)>4200&&mag(sample[1]-seek)<11000)?930:0;
    if(wall||mag(sample[1]-seek)<3800||u.deflect_t>INPUT_DELAY)follow=0;
    Pos origin=seek+vec(r,heading);
    if(w>0&&follow>0&&T.clear(seek,seek+vec(body_base_speed(u.body)/2,heading),r))
     origin=origin+vec(body_base_speed(u.body)*follow/2000,heading);
    i64 value=0;
    std::array<i64,6> weights=D<6500?std::array<i64,6>{10,9,7,4,3,3}:std::array<i64,6>{5,10,12,4,3,3};
    if(foe->stun_t>3)weights={20,4,2,1,1,1};
    for(int i=0;i<6;++i){
     auto d=sample[i]-origin;auto dd=mag(d),angle=hd(d);
     if(dd<=base_score&&(dd<=unitrad(foe->body)||iabs(angle_diff_mdeg(heading,angle))<=75000)){
      auto v=1100+(foe->shield==0&&iabs(angle_diff_mdeg(foe->dir,angle))<60000?320:0);
      if(foe->deflect_t>INPUT_DELAY && iabs(angle_diff_mdeg(foe->deflect_dir,angle+180000))<75000)v/=4;
      value+=v*weights[i];
     }else value-=imax(0,dd-base_score)*weights[i]/11;
    }
    value-=iabs(angle_diff_mdeg(basic,heading))/33;
    if(value>best){best=value;bd=aim;bs=follow;}
   }
  }
  if(best<4000 || (D>8200&&best<15000))return {};
  if(CROWN_PROFILE>=4&&!w){
    // Only start a new swing if its projected contact remains in reach.
    auto contact=project(T,*foe,trk,delay);
    if(mag(contact-seek)>base_score+r+550&&D>base_score+r-550)return {};
  }
  return act(main?ACT_PRIMARY:ACT_SECONDARY,bd,bs);
 }
 Pos sprint_open(const Terrain& T,const Obs& o,Pos crown,bool artillery){
  const auto& L=T.cfg.lake;const auto& u=o.units[o.self_slot];const auto& mate=o.units[o.self_slot^1];
  const auto p=pos(u),q=pos(mate);auto h=Pos{L.cx,L.cy};i64 here=mag(p-h),r=unitrad(u.body);
  if(!L.on)return crown;
  if(here<=L.inner+700 && T.clear(p,crown,r))return crown;
  if(here<L.outer-1100&&L.bridge(p.x,p.y,r)>=0)return crown;
  const bool support=artillery || u.main_w==WEP_STAFF || u.body!=BODY_SMALL&&mate.body==BODY_SMALL;
  // Evaluate physical "dry route to mouth" using a short visibility graph of
  // hand-independent circumferential waypoints. One-time per life.
  if (route<0||!opening_calculated||o.t<=2||o.t>screen_time+40&&here>L.outer+7000
      && o.public_crown_holder<0 && mag2(p-entry_route[entry_count>0?entry_count-1:0])>23000LL*23000){
   opening_calculated=true;screen_time=o.t;int N=1;
   std::array<Pos,57> nodes{};std::array<int,3> mouth{},land{};nodes[0]=p;
   auto add=[&](Pos z)->int{if(!T.legal(z,r)||N>=(int)nodes.size())return -1;nodes[N]=z;return N++;};
   for(int i=0;i<3;++i){
    mouth[i]=add(T.shore(i,L.outer+2000,seat_pref?-730:730));
    land[i]=add(T.shore(i,L.inner-2200,seat_pref?-580:580));
   }
   for(int j=0;j<12;++j)for(i64 k:{2200LL,6200LL})add(h+vec(L.outer+k,15000+j*30000));
   for(auto w:T.cfg.walls){
     for(auto xx:{w.x0-r-700,w.x1+r+700})for(auto yy:{w.y0-r-700,w.y1+r+700}){
      Pos pos{xx,yy};
      if(mag2(pos-p)<61000LL*61000&&mag(pos-h)>L.outer-1500&&mag(pos-h)<L.outer+18500)add(pos);
     }
   }
   std::array<i64,57> score;score.fill(1e9);score[0]=0;
   std::array<int,57> before;before.fill(-1);
   std::array<bool,57> visited{};
   for(int k=0;k<N;++k){
    int z=-1;
    for(int i=0;i<N;++i)if(!visited[i]&&score[i]<500000&&(z<0||score[i]<score[z]))z=i;
    if(z<0)break;
    visited[z]=true;
    for(int y=1;y<N;++y)if(!visited[y]&&T.clear(nodes[z],nodes[y],r)){auto c=score[z]+mag(nodes[z]-nodes[y]);
      if(c<score[y]){score[y]=c;before[y]=z;}}
   }
   int selected=-1,pick=-1; i64 best=1000000000;
   i64 shortest=1000000000;int nearest_mate=-1;
   if(mate.alive){
    for(int a=0;a<3;++a)if(mouth[a]>=0){
     auto z=nodes[mouth[a]];
     const auto v=mag(z-q)+(T.clear(q,z,unitrad(mate.body))?0:10000);
     if(v<shortest){shortest=v;nearest_mate=a;}
    }
   }
   const int seedPref=T.spawn_relative_bridge(u.team,seat_pref?-1:1);
   for(int a=0;a<3;++a){
    const int z=land[a]>=0?land[a]:mouth[a];
    if(z<0)continue;
    i64 value=score[z]+mag(nodes[z]-crown);
    if(artillery&&T.clear(nodes[z],Pos{L.mx,L.my},r))value=score[z]+mag(nodes[z]-Pos{L.mx,L.my});
    if(a==nearest_mate&&support && shortest<36500)value+=5200;
    if(a!=seedPref)value+=500;
    if(value<best){best=value;selected=z;pick=a;}
   }
   route=pick;entry_count=0;entry_index=0;
   if(selected>=0&&best<500000){
     std::array<Pos,55> rev{};
     for(int at=selected,n=0;at>0&&n<55;at=before[at])rev[n++]=nodes[at],++entry_count;
     for(int k=0;k<entry_count;++k)entry_route[k]=rev[entry_count-1-k];
   }
  }
  while(entry_index<entry_count&&mag2(entry_route[entry_index]-p)<1700LL*1700)++entry_index;
  if(entry_index>=entry_count)return crown;
  while(entry_index+1<entry_count&&T.clear(p,entry_route[entry_index+1],r))++entry_index;
  return entry_route[entry_index];
 }


 Action step(const Terrain& T,const Obs& o,const Obs& seen){
  const auto& u=o.units[o.self_slot],&mate=o.units[o.self_slot^1];const auto here=pos(u);
  if(o.t<tick){int m=mode,s=seat_pref,ab=ablation,tu=tune;*this={};fresh(m,s,ab,tu);}
  tick=o.t;
  update_tracks(tr,seen);
  observe_behavior(T,seen);
  if(!u.alive){old_alive=0; return {};}
  if(!old_alive){old_alive=1;birth_at=o.t;opening_calculated=false;route=-1;opening_wp=0;route_decided=false;wait_until=0;motion_tick=-20;}
  if((tune&TEAM_ROLES)&&runner_slot<0&&mate.alive)opening_runner(T,o);
  if(o.public_crown_holder!=old_holder){last_flee=-100;hold_anchor_until=-1;old_holder=o.public_crown_holder;}
  if(u.stun_t>INPUT_DELAY||u.dash_t>INPUT_DELAY)return {};
  const int id=pick_target(T,seen);
  const UnitObs* foe=id>=0?&o.units[id]:nullptr;
  const Pos crown{o.public_crown_x,o.public_crown_y};
  const bool carry=o.public_crown_holder==u.vis_slot;
  if(carry)++carry_steps;
  const bool ours=o.public_crown_holder>=0&&u.team==o.units[o.public_crown_holder].team;
  i64 near; const int e0=closest_enemy(T,o,here,near);
  i64 d=foe?mag(pos(*foe)-here):150000;
  const int ehold=o.public_crown_holder>=0&&!ours?o.public_crown_holder:-1;
  const bool holder_urgent=carry && near<19000 && (mode==KEEP || u.hp*2<u.max_hp);
  bool out=!T.own_pod(u);
  const bool ready_cd=u.cd_gcd<=INPUT_DELAY;
  const bool hpRisk=u.hp+u.shield<4800;
  Motion still=risk(T,o,tr,here,here,-1,tune&TRACK_SNIPER);
  const i64 react=carry?1000:hpRisk?1150:2100;
  const bool inMortar=still.mortarDepth>0;
  const bool dangerous=ablation!=2 && still.danger>react;
  if(!was_evacuating&&inMortar&&dangerous)++dodge_episodes;
  was_evacuating=inMortar&&dangerous;
  if(was_evacuating)++mortar_flee_ticks;
  Pos goal=map_goal(T,seen,id,near);
  if(!out){
   if((tune&GLIDE_OPEN)&&u.move_s==MOVE_HASTE&&u.cd_move<=INPUT_DELAY&&u.spawn_haste_t<=INPUT_DELAY&&
      o.t>=wake_skill+INPUT_DELAY+1&&o.t<125 && mag(goal-here)>4200){wake_skill=o.t;return act(ACT_MOVE_SKILL);}
   return movement(T,o,goal);
  }
  if(!inMortar||still.soon>18){auto act=verdict_response(T,o);if(act.kind)return act;}
  const bool target_exposed=foe&&!foe->invuln_t;
  const auto ch=[&](int type,int k,int w=0){if(id<0)return Action{};return act(type,hd(aim_pos(T,o,id,k,w)-here));};
  const bool early=o.public_crown_holder<0&&o.t<260;
  if(tune&RANGED_POST)goal=ranged_post(T,o,goal,near,foe);
  if(CROWN_PROFILE>=4 || (tune&SEEK_BOOST))goal=seek_boost(T,o,goal,near);
  if(tune&KITE_BLADE)goal=kite_melee(T,o,goal,near);
  if(tune&COUNTER_CARRY)goal=counter_carry(T,o,goal,near);
  if((tune&PRESS_SPLIT)&&foe&&!ours&&ehold>=0&&id!=ehold
     &&foe->hp+foe->shield<3300&&d<11600&&d<mag(crown-here)/2)
    goal=pos(*foe);

  const bool bladeD=foe&&d<8950;
  const auto muzzle=CROWN_PROFILE>=4?launch:here;
  const bool shot_los=foe && !T.cover(muzzle,aim_pos(T,o,id,WEP_ENERGY)+muzzle-here,480,true);

  if(u.laser_t>INPUT_DELAY){
   if(!foe)return {};
   // Choose a geometric angle from public motion, not omniscient enemy actions.
   return ch(ACT_ULT,WEP_SNIPER,2);
  }
  if(u.windup_t>0&&(CROWN_PROFILE<4||u.windup_kind!=WINDUP_DOUBLE_SNIPER)){
   if(u.windup_kind==6){
    if(inMortar&&still.soon<18&&u.windup_t>4)return act(ACT_CANCEL_LASER);
    return foe?ch(ACT_ULT,WEP_SNIPER,5):Action{};
   }
   if(u.windup_kind==1||u.windup_kind==2){
    if(u.windup_t<INPUT_DELAY)return {};
    if((tune&CLEAN_BLADE)&&foe&&(d<9300||foe->windup_kind==8)){
      auto a=blade_geometry(T,o,u,foe,u.windup_kind==1,static_cast<int>(u.windup_t));
      if(a.kind)return a;
    }
    if(!foe)return dangerous?movement(T,o,goal,true):Action{};
    if(d>12500&&dangerous)return movement(T,o,goal,true);
    Pos p=aim_pos(T,o,id,WEP_BLADE,(int)u.windup_t);
    if((tune&BLADE_NEAR)&&d<5100&&iabs(angle_diff_mdeg(hd(p-here),hd(pos(*foe)-here)))>51000)p=pos(*foe);
    i64 on=mag(p-here);bool chase=on>4000 && on<9900;
    return act(u.windup_kind==1?ACT_PRIMARY:ACT_SECONDARY,hd(p-here),chase?820:0);
   }
   if(u.windup_kind==3||u.windup_kind==4){
    if(u.windup_t<INPUT_DELAY)return {};
    bool firingNow=u.windup_t<=INPUT_DELAY+(CROWN_PROFILE>=4?1:0);
    if(!foe){
     if((dangerous&&u.windup_t>6)||(inMortar&&still.soon<25))return movement(T,o,goal,true);
     return {};
    }
    bool quick=d<38500&&u.windup_t<=8&&u.windup_t>3
          && (dangerous||foe->hp+foe->shield<3100||foe->stun_t>2);
    if(dangerous&&!firingNow&&!quick&&u.windup_t>7&&hpRisk)return movement(T,o,goal,true);
    return act(u.windup_kind==3?ACT_PRIMARY:ACT_SECONDARY,hd(aim_pos(T,o,id,WEP_SNIPER,quick?2:(int)u.windup_t)-here),quick?1:0);
   }
   return {};
  }
  if(o.t<wait_until)return {};
  if(u.recovery_t>INPUT_DELAY)return {};
  if((tune&KITE_BLADE)&&!inMortar&&kite_until>=o.t&&near<19000&&u.move_s==MOVE_HASTE&&u.cd_move<=INPUT_DELAY
      &&o.t>wake_skill+INPUT_DELAY && (u.slow_t>INPUT_DELAY||near<14300)&&mag(kite_goal-here)>2200) {
   wake_skill=o.t;return act(ACT_MOVE_SKILL);
  }

  if(u.double_fire_cd>0 && !inMortar && (tune&DOUBLE_READY)){
    if(u.double_fire_cd<INPUT_DELAY)return {};
    if(foe&&d<78500)return act(ACT_PRIMARY,hd(aim_pos(T,o,id,WEP_SNIPER,2)-here));
    if(!dangerous)return {};
  }

  if(!(tune&DOUBLE_READY)&&u.double_fire_cd>INPUT_DELAY && foe && d<76000 && !inMortar)
    return act(ACT_PRIMARY,hd(aim_pos(T,o,id,WEP_SNIPER,2)-here));

  if(u.cd_def<=INPUT_DELAY && (o.t>wake_skill+INPUT_DELAY)){
   if((tune&EARLY_DEFENSE)&&!inMortar){
    auto a=early_defense(T,o,near);
    if(a.kind){wake_skill=o.t;return a;}
   }
   if(u.def_s==DEF_DEFLECT&&still.danger>1400&&still.ballistic<=9 && !inMortar){
    wake_skill=o.t;return act(ACT_DEF_SKILL,still.projectileAim);
   }
   if(u.def_s==DEF_SHIELD && near<21500 && !u.shield && o.t>70){
    int who=(mate.alive&&o.public_crown_holder==mate.vis_slot&&mate.hp<mate.max_hp*5/6&&mate.shield==0&&mag2(pos(mate)-here)<13500LL*13500)?mate.vis_slot:u.vis_slot;
    if(who!=u.vis_slot||u.hp<u.max_hp*70/100||near<6500){wake_skill=o.t;return act(ACT_DEF_SKILL,who);}
   }
   if(u.def_s==DEF_GROWTH && !u.growth_t && u.hp<u.max_hp*55/100 && (near>9000||hpRisk) ){
    wake_skill=o.t;return act(ACT_DEF_SKILL,u.vis_slot);
   }
  }
  if(dangerous&&(inMortar||!bladeD||hpRisk||!target_exposed)&&(still.soon>3||inMortar||hpRisk)){
   if(inMortar&&o.mortar_state==2)goal=evacuate(T,o,goal);
   return movement(T,o,goal,true);
  }
  if((tune&COOLDOWN_BAIT)&&!inMortar && foe && d<14800 &&
      (foe->main_w==WEP_BLADE||foe->sub_w==WEP_BLADE) && foe->windup_t>0 && foe->windup_kind<=2 &&
      u.cd_move<=INPUT_DELAY&&o.t>wake_skill+INPUT_DELAY&&u.move_s==MOVE_DASH &&
      mag(kite_goal-here)>4700 && u.main_w!=WEP_BLADE && u.hp+u.shield<6000) {
   auto a=movement(T,o,goal,true);if(a.kind)return a;
  }
  if constexpr(CROWN_PROFILE==4||CROWN_PROFILE==5){
    if(u.main_w==WEP_BLADE&&ready_cd&&!inMortar&&foe&&!foe->invuln_t&&
       (foe->main_w==WEP_BLADE||foe->sub_w==WEP_BLADE)&&
       (u.cd_main<=INPUT_DELAY||(u.sub_w==WEP_BLADE&&u.cd_sub<=INPUT_DELAY))&&
       mag(pos(*foe)-launch)<5700+unitrad(foe->body)+unitrad(u.body)){
      auto swing=blade_geometry(T,o,u,foe,u.cd_main<=INPUT_DELAY,0);
      if(swing.kind){wait_until=o.t+INPUT_DELAY+1;last_self_attack=o.t;return swing;}
    }
  }
  if((tune&HANDOFF_SUPPORT)&&!inMortar){
    auto a=handoff_support(T,o,near);
    if(a.kind){wait_until=o.t+INPUT_DELAY+1;return a;}
  }
  if(o.t>=last_mortar+4){
   const auto a=mortar(T,o,near);if(a.kind)return a;
  }
  if(ready_cd){
   if(u.sub_w==WEP_STAFF&&u.cd_sub<=INPUT_DELAY){
    int heal=close_heal(T,o,near);if(heal>=0&&(near>9000 || u.hp<u.max_hp/3 || heal!=u.vis_slot)){
     wait_until=o.t+INPUT_DELAY+1;if(heal!=u.vis_slot)++support_actions;return act(ACT_SECONDARY,heal);}
   }
   if(u.main_w==WEP_STAFF&&u.cd_main<=INPUT_DELAY){
    int heal=close_heal(T,o,near);if(heal>=0&&(near>7800 || u.hp<u.max_hp*2/3||heal!=u.vis_slot)){
     wait_until=o.t+INPUT_DELAY+1;if(heal!=u.vis_slot)++support_actions;return act(ACT_PRIMARY,heal);}
   }
  }
  if(u.sp>=T.cfg.sp_max){
   if(u.ult_s==ULT_BLESS){
    int tg=(mate.alive&&ours&&!carry)?mate.vis_slot:u.vis_slot;
    if(near<25800 && ((u.max_hp-u.hp)+(mate.alive?mate.max_hp-mate.hp:0)>4950) &&
      mag(pos(o.units[tg])-here)<53000 && o.units[tg].ult_target_cd[ULT_BLESS]<=INPUT_DELAY){
     wait_until=o.t+INPUT_DELAY+1;return act(ACT_ULT,tg);
    }
   }else if(u.ult_s==ULT_DEATH&&foe&&d<75000&&target_exposed&&foe->ult_target_cd[ULT_DEATH]<=INPUT_DELAY
     &&(id==ehold||foe->hp+foe->shield<6500 || d<39500)){
    wait_until=o.t+INPUT_DELAY+1;return act(ACT_ULT,id);
   }else if(u.ult_s==ULT_PHANTOM&&foe&&d<55000&&target_exposed&&foe->ult_target_cd[ULT_PHANTOM]<=INPUT_DELAY
       &&(id==ehold||foe->hp<=6500||u.main_w==WEP_BLADE) && (!carry||near<6500)&&!hpRisk){
    wait_until=o.t+INPUT_DELAY+1;return act(ACT_ULT,id);
   }else if(u.ult_s==ULT_LASER&&foe&&!inMortar&&d>11600&&d<116000&&target_exposed){
    auto loc=aim_pos(T,o,id,WEP_SNIPER,14);
    i64 side=iabs(tdiv(-tr[id].dv.x*sin_mdeg(hd(loc-here))+tr[id].dv.y*cos_mdeg(hd(loc-here)),TRIG_SCALE));
    if((side<380&&id==ehold)||d<37000||foe->windup_t>7||foe->laser_t>12){
     wait_until=o.t+INPUT_DELAY+1;return act(ACT_ULT,hd(loc-here));}
   }
  }

  if(early && (mode==FAST||mode==INTERCEPT) && opening_runner(T,o)==o.self_slot && near>12500 && mag(crown-here)>1000 && !bladeD)
    return movement(T,o,goal);
  if(holder_urgent&&!bladeD&&(still.danger>1000||d>12000))return movement(T,o,goal);
  if(u.cd_skill<=INPUT_DELAY && o.t>=wake_skill+INPUT_DELAY+1 && target_exposed &&
     !((tune&BLADE_NEAR)&&bladeD&&foe->hp+foe->shield<3200&&ready_cd&&u.cd_main<=INPUT_DELAY&&u.main_w==WEP_BLADE)){
   if(((u.main_w==WEP_ENERGY&&shot_los&&d<38000) || (u.main_w==WEP_SNIPER&&shot_los&&u.cd_main<8&&d<72000) ||
       (u.main_w==WEP_BLADE&&d<12000) || (u.main_w==WEP_STAFF&&shot_los&&d<26500))&&
        (!early||near<18500||mode==PINCH)){
    wake_skill=o.t;
    if(u.main_w==WEP_STAFF){auto q=aim_pos(T,o,id,WEP_STAFF,0);wait_until=o.t+INPUT_DELAY+1;return act(ACT_SKILL,q.x,q.y);}
    return act(ACT_SKILL);
   }
  }
  if(target_exposed&&ready_cd&&(!holder_urgent||d<9200)){
   if((tune&BLADE_SECONDARY_OPEN)&&u.main_w==WEP_BLADE&&u.sub_w==WEP_BLADE&&u.cd_sub<=INPUT_DELAY&&
      u.empower_blade_t>INPUT_DELAY+12&&u.cd_main<8&&u.hp>=u.max_hp*8/10&&
      foe->main_w==WEP_BLADE&&d<7600&&d>4800&&foe->hp*10>=foe->max_hp*8){
     wait_until=o.t+INPUT_DELAY+1;return act(ACT_SECONDARY,hd(aim_pos(T,o,id,WEP_BLADE,4)-here));
   }
   auto value=[&](int w, bool main){
    if(w==WEP_STAFF)return -1;
    if(w==WEP_BLADE){
      auto pos2=aim_pos(T,o,id,w,4);i64 pd=mag(pos2-here);
      i64 reach=5900+unitrad(u.body)+unitrad(foe->body);
      if(CROWN_PROFILE>=4){
        const auto& track=tr[foe->vis_slot];
        const i64 atStart=mag(project(T,*foe,track,INPUT_DELAY)-launch);
        const i64 atHit=mag(project(T,*foe,track,INPUT_DELAY+4)-launch);
        if(d>reach-450&&atStart>reach&&atHit>reach+300)return -1;
        if(d<reach-1100||(atHit<reach-450&&atStart<reach+1000))return 9;
      }
      if((tune&SAFE_BLADE)&&(!T.clear(here,pos(*foe),unitrad(u.body)/3)&&d>5300))return -1;
      if(tune&BLADE_NEAR){
       if(d<5000&&pd<reach+1700)return 9;
       return (pd<reach-350&&d<reach+1800)?8:-1;
      }
      return (pd<7600&&d<9250)?8:-1;
    }
    if(w==WEP_ENERGY){
      bool close=d<33000||(!early&&d<45200&&foe->windup_t>0);
      return close&&shot_los && foe->deflect_t<=INPUT_DELAY?((d<14500)?7:6):-1;
    }
    bool inrange=d<(main?83500:66500)&&(d>8300||foe->stun_t>2||u.hp>u.max_hp*3/4);
    if(!inrange || !shot_los || (dangerous&&near<14500) || (early&&seat_pref==0&&d>33000))return -1;
    if((tune&KITE_BLADE)&&kite_until>=o.t&&near<14500&&
       (foe->main_w==WEP_BLADE||foe->sub_w==WEP_BLADE)&&foe->windup_t<4)return -1;
    return u.main_w==WEP_SNIPER&&u.double_ready_t>0?9:d>22000?8:5;
   };
   int s0=u.cd_main<=INPUT_DELAY?value(u.main_w,true):-1;
   int s1=u.cd_sub<=INPUT_DELAY?value(u.sub_w,false):-1;
   if(s0>=0||s1>=0){
    bool main=s0>=s1;int w=main?u.main_w:u.sub_w;
    int wup=w==WEP_BLADE?4:w==WEP_SNIPER?8:0;
    auto z=aim_pos(T,o,id,w,wup);
    if((tune&CLEAN_BLADE)&&w==WEP_BLADE){
     auto a=blade_geometry(T,o,u,foe,main,0);
     if(a.kind){wait_until=o.t+INPUT_DELAY+1;last_self_attack=o.t;return a;}
    }
    if((tune&SAFE_BLADE)&&w==WEP_BLADE&&d<5300&&iabs(angle_diff_mdeg(hd(z-here),hd(pos(*foe)-here)))>39000)z=pos(*foe);
    if(w==WEP_BLADE||!T.cover(muzzle,z+muzzle-here,w==WEP_ENERGY?480:340,true)) {
     wait_until=o.t+INPUT_DELAY+1;
     last_self_attack=o.t;
     return act(main?ACT_PRIMARY:ACT_SECONDARY,hd(z-here),0);
    }
   }
  }
  return movement(T,o,goal);
 }
};
} // namespace astra



/*
 * Two alternative published-observation benchmark controllers. Not copies of
 * Agent::step: one anchors lanes and earns kills from range, the other
 * treats the crown as an objective relay and aims to avoid second-team fights.
 * Both receive the same Obs/public Terrain as the five main plans.
 */
namespace astra {
struct Challenger {
 Pos before{};
 std::array<Pos,6> pos_prev{};
 std::array<i64,6> at{{-1,-1,-1,-1,-1,-1}};
 i64 committed=-1,move_cd=-1,arc_idx=-1,anchor_at=-1,net_tick=-1;
 Pos anchor{};
 int laps=0;
 i64 dir(const Terrain& m,Pos p,Pos to,i64 r)const{
  // Intentionally uses reverse-grid navigation directly, not Agent score/waypoint.
  auto a=m.heading(p,m.safe_goal(p,to,r),r);
  if(m.clear(p,p+vec(2200,a),r))return a;
  // First legal side then opposite; no simulated opponent state.
  for(i64 da:{15000,-15000,35000,-35000,65000,-65000,90000,-90000,180000})
    if(m.clear(p,p+vec(1200,a+da),r))return norm_mdeg(a+da);
  return a;
 }
 Action step(const Terrain& m,const Obs& o,bool courier,int collector=0){
  const int id=o.self_slot;const auto& u=o.units[id];const auto& buddy=o.units[id^1];
  if(!u.alive){committed=-1;arc_idx=-1;return{};}
  const auto p=pos(u),k=Pos{o.public_crown_x,o.public_crown_y};
  const int holder=o.public_crown_holder;
  bool carry=holder==id,hold=holder>=0&&o.units[holder].team==u.team;
  bool pod=m.own_pod(u);
  std::array<Pos,6> vel{};
  for(int j=0;j<6;++j){const auto& e=o.units[j];if(e.visible&&e.alive){
    const auto now=pos(e);
    if(at[j]==o.t-1){auto diff=now-pos_prev[j];if(mag2(diff)<1250LL*1250)vel[j]=diff;}
    pos_prev[j]=now;at[j]=o.t;
  }}
  bool forced=false,lane_danger=false;Pos dodge_to{}; i64 best=std::numeric_limits<i64>::max();
  if(o.mortar_state==2&&mag2(p-Pos{o.mortar_x,o.mortar_y})<26600LL*26600){
   forced=true;Pos c{o.mortar_x,o.mortar_y};
   i64 d=hd(p-c);
   for(i64 s:{0,35000,-35000,70000,-70000,105000,-105000,160000,-160000}){
    auto q=p+vec(9500,d+s);if(m.clear(p,q,unitrad(u.body))&&mag2(q-c)>mag2(p-c)){dodge_to=q;break;}}
   if(dodge_to==Pos{})dodge_to=m.safe_goal(p,p+vec(9500,d),unitrad(u.body));
  } else if(!pod){
   for(const auto& q:o.projs)if(q.team!=u.team && q.kind!=3){
    Pos shot{q.x,q.y},vv{q.vx,q.vy};auto ahead=shot+vv*7;
    const auto rr=q.radius+unitrad(u.body)+150;
    if(dline2(shot,ahead,p)<rr*rr&&mag2(p-shot)<best&&!m.cover(shot,ahead,q.radius,true)){
     best=mag2(p-shot);lane_danger=q.kind==1||q.kind==2;
     const i64 cross=(p.x-shot.x)*vv.y-(p.y-shot.y)*vv.x;
     const i64 d=hd(vv)+(cross>=0?-90000:90000);
     dodge_to=p+vec(7200,d);
     if(!m.clear(p,p+vec(2900,d),unitrad(u.body)))dodge_to=p+vec(7200,d+180000);
    }
   }
   if(best<std::numeric_limits<i64>::max()&&(courier||carry||u.hp<5000||(collector==2&&lane_danger)))forced=true;
  }
  int mark=-1; i64 distance=150000;
  for(const auto& e:o.units) if(e.alive&&e.visible&&e.team!=u.team&&!m.own_pod(e)){
   i64 d=mag(pos(e)-p);
   if(d>106000)continue;
   if(m.cover(p,pos(e),420,true)&&d>8600)continue;
   if(e.deflect_t>3)d+=5000;
   if(e.vis_slot==holder){
    if(!collector || e.hp<3600)d-=12000;
    else d+=7000;
   }
   if(e.hp<4000)d-=9500;
   if(collector==2 && e.hp<=7200 && o.crown_scores[e.team]>=o.crown_scores[u.team]-8)d-=5400;
   if(d<distance){distance=d;mark=e.vis_slot;}
  }
  const UnitObs* e=mark<0?nullptr:&o.units[mark];i64 r=e?mag(pos(*e)-p):150000;
  Pos goal=k;
  bool in_zone=m.cfg.lake.on&&mag2(p-Pos{m.cfg.lake.cx,m.cfg.lake.cy})<m.cfg.lake.inner*m.cfg.lake.inner;
  if(carry){
    auto ring=m.cfg.lake.outer+7000;
    if(o.t-anchor_at>17||mag2(p-anchor)<5500LL*5500){
     i64 value=-100000000;
     const i64 radii[2]={ring,m.cfg.lake.inner-4200};
     for(auto pr:radii)for(int a=0;a<12;++a){
      auto q=Pos{m.cfg.lake.cx,m.cfg.lake.cy}+vec(pr,a*30000);
      if(!m.legal(q,unitrad(u.body)))continue;
      bool coll=false;
      for(auto g:m.cfg.crown_gates)if(mag2(q-Pos{g.x,g.y})<(g.r+8500)*(g.r+8500))coll=true;
      if(coll)continue;
      i64 fear=86000;
      for(const auto& j:o.units)if(j.alive&&j.visible&&j.team!=u.team)
        fear=imin(fear,mag(pos(j)-q)+(m.cover(q,pos(j),0,true)?9000:0));
      i64 val=fear-mag(q-p)*2/3+(m.cfg.lake.bush(q.x,q.y)>=0?4000:0);
      if(courier&&pr>ring-1&&!in_zone)val+=2800;
      if(best<std::numeric_limits<i64>::max()&&mag(q-p)<4000)val-=5000;
      if(val>value){value=val;goal=q;}
     }
     anchor=goal;anchor_at=o.t;
    }else goal=anchor;
  }else if(hold&&buddy.alive) {
   goal=pos(buddy);
   if(e){
    if(courier)goal=towards(pos(buddy),pos(*e),8500);
    else{
     auto dist=mag(pos(*e)-p);
     if(dist<41000 && dist>12500)goal=p;
     else if(dist<12500)goal=p+vec(8200,hd(p-pos(*e)));
    }
   }
  }else if(!courier && e && holder>=0){
   if(r>11000&&r<78000&&u.main_w==WEP_SNIPER)goal=p;
   if(r>17000&&r<40000&&u.main_w==WEP_ENERGY)goal=p;
   if(r<11500&&u.main_w!=WEP_BLADE)goal=p+vec(11500,hd(p-pos(*e)));
  }
  const bool recoverable=holder<0&&mag(k-p)<29000;
  const int gap=std::max(o.crown_scores[(u.team+1)%3],o.crown_scores[(u.team+2)%3])-o.crown_scores[u.team];
  const bool should_collect=collector==1
    ||(collector==2&&!recoverable&&e&&(e->hp+e->shield<7600 || r<13200) &&
       (holder<0||r<27000||gap<52));
  if(should_collect && !hold && o.left>360 && (holder>=0||o.t>160)){
   // Target a weak or isolated player on the *bank*, not the default
   // everyone-pile-in-the-island behavior. Transition if trailing late.
   if(e){
    if(u.main_w==WEP_BLADE && r>7500)goal=pos(*e);
    else if(r<11000 && u.main_w!=WEP_BLADE)goal=p+vec(9000,hd(p-pos(*e)));
    else if(r>23000&&u.main_w==WEP_ENERGY)goal=towards(p,pos(*e),r-19000);
    else if(r<63000)goal=p;
   }else if(m.cfg.lake.on){
    const auto a0=hd(p-Pos{m.cfg.lake.cx,m.cfg.lake.cy});
    goal=Pos{m.cfg.lake.cx,m.cfg.lake.cy}+vec(m.cfg.lake.outer+6200,a0+((id%2)?27000:-27000));
   }
  }
  if(collector==2&&!hold&&holder<0&&recoverable){
    // After the fight has opened an accessible crown, turn it into a real
    // scoring conversion. No hidden opponent coordinates are consulted.
    if(!e||r>8700||e->hp>3600)goal=k;
  }
  if(collector==2 && !hold && holder>=0 && e && r<15500 && u.main_w!=WEP_BLADE && u.main_w!=WEP_STAFF &&
      e->main_w==WEP_BLADE && e->hp+e->shield>4700){
    auto angle=hd(p-pos(*e));goal=p+vec(9800,angle);
  }
  if(collector==2 && e && !carry && !forced && r<36500&& r>7200 &&
     (goal==p||(u.hp*2<u.max_hp&&m.cover(p,pos(*e),350,true)))){
    // The scored kill is valuable, not a reason to become a stationary target.
    // Use a sustained lateral lane between weapon actions, taller weapons
    // may still complete their chosen windup.
    auto axis=hd(pos(*e)-p);auto q=p+vec(8800,axis+((o.t/11+id)%2?85000:-85000));
    if(!m.clear(p,p+vec(2800,hd(q-p)),unitrad(u.body)))q=p+vec(8800,axis+((o.t/11+id)%2?-85000:85000));
    if(m.clear(p,p+vec(2200,hd(q-p)),unitrad(u.body)))goal=q;
  }
  if(forced)goal=dodge_to;
  if(pod)goal=holder<0?Pos{}:k;
  const auto bearing=(collector==2)?m.hex_heading(p,m.safe_goal(p,goal,unitrad(u.body)),unitrad(u.body),(id%2)?-1:1):dir(m,p,goal,unitrad(u.body));
  auto walk=[&](){
    if(u.recovery_t>INPUT_DELAY||u.stun_t>INPUT_DELAY||u.dash_t>INPUT_DELAY)return Action{};
    bool fast=o.t-move_cd>3&&u.cd_move<=INPUT_DELAY;
    if(fast&&u.move_s==MOVE_DASH&&(!carry?mag2(goal-p)>9600LL*9600:mag2(goal-p)>5500LL*5500)&&
       m.clear(p,p+vec(6500,bearing),unitrad(u.body))){move_cd=o.t;return act(ACT_MOVE_SKILL,bearing);}
    if(fast&&u.move_s==MOVE_HASTE&&mag2(goal-p)>14000LL*14000 && (u.spawn_haste_t<=INPUT_DELAY || !pod)){
      move_cd=o.t;return act(ACT_MOVE_SKILL,bearing);}
    if(fast&&u.move_s==MOVE_STEALTH&&carry&&r<45000&&!forced){
      move_cd=o.t;return act(ACT_MOVE_SKILL,bearing);}
    return mag2(goal-p)>1000LL*1000?act(ACT_MOVE,bearing):Action{};
  };
  if(pod)return walk();
  if(u.laser_t>INPUT_DELAY)return e?act(ACT_ULT,hd(pos(*e)+vel[mark]*4-p)):Action{};
  auto aim=[&](int w,int at){
   if(!e)return u.dir;
   i64 n=w==WEP_ENERGY?3+r/2000:w==WEP_SNIPER?3+r/5700+at:4+at;
   if(e->stun_t>5||e->windup_kind>=3)n=0;
   Pos q=pos(*e)+vel[mark]*imin(courier?7:10,n);
   if(!m.legal(q,unitrad(e->body)))q=pos(*e);
   return hd(q-p);
  };
  if(u.windup_t>0){
   if(!e||u.windup_t<INPUT_DELAY)return{};
   if(forced&&r>13000&&u.windup_t>5&&(u.windup_kind==3||u.windup_kind==4))return walk();
   if(u.windup_kind==6)return act(ACT_ULT,aim(WEP_SNIPER,3));
   if(u.windup_kind==3||u.windup_kind==4)return act(u.windup_kind==3?ACT_PRIMARY:ACT_SECONDARY,aim(WEP_SNIPER,int(u.windup_t)));
   if(u.windup_kind==1||u.windup_kind==2)return act(u.windup_kind==1?ACT_PRIMARY:ACT_SECONDARY,aim(WEP_BLADE,(int)u.windup_t),r>4300?660:0);
   return{};
  }
  if(u.double_fire_cd>0 && !forced){
   if(e&&u.double_fire_cd>=INPUT_DELAY)return act(ACT_PRIMARY,aim(WEP_SNIPER,1));
   return{};
  }
  if(o.t<committed||u.recovery_t>INPUT_DELAY)return{};
  if(forced)return walk();
  Action a;
  if(u.cd_def<=INPUT_DELAY){
   if(u.def_s==DEF_GROWTH&&u.hp*2<u.max_hp&&r<27000)a=act(ACT_DEF_SKILL,id);
   else if(u.def_s==DEF_SHIELD&&u.hp*4<u.max_hp*3&&r<22000)a=act(ACT_DEF_SKILL,id);
   else if(u.def_s==DEF_DEFLECT&&best<14000LL*14000&&e)a=act(ACT_DEF_SKILL,hd(pos(*e)-p));
  }
  if(!a.kind&&u.sp>=m.cfg.sp_max){
   if(u.ult_s==ULT_BLESS&&(u.hp*3<u.max_hp*2||(buddy.alive&&buddy.hp*3<buddy.max_hp*2))&&r<32000)a=act(ACT_ULT,carry?id:id^1);
   else if(e&&u.ult_s==ULT_DEATH&&r<70000&&(e->hp<7100||e->vis_slot==holder)&&e->ult_target_cd[ULT_DEATH]<=INPUT_DELAY)a=act(ACT_ULT,mark);
   else if(e&&u.ult_s==ULT_PHANTOM&&!carry&&r<42000&&(u.main_w==WEP_BLADE||e->hp<4800)&&e->ult_target_cd[ULT_PHANTOM]<=INPUT_DELAY)a=act(ACT_ULT,mark);
   else if(e&&u.ult_s==ULT_LASER&&r>15000&&r<92000&&(!courier||hold)&&(e->windup_t>4||e->vis_slot==holder||r<32000))a=act(ACT_ULT,aim(WEP_SNIPER,8));
  }
  if(!a.kind&&u.cd_gcd<=INPUT_DELAY)
   for(int i=0;i<2;i++){
    const int w=i?u.sub_w:u.main_w, actkind=i?ACT_SECONDARY:ACT_PRIMARY;
    if(i?u.cd_sub>INPUT_DELAY:u.cd_main>INPUT_DELAY)continue;
    if(w==WEP_STAFF){
     int j=buddy.alive&&mag2(pos(buddy)-p)<39000LL*39000&&buddy.max_hp-buddy.hp>u.max_hp-u.hp+500?id^1:id;
     const auto& q=o.units[j];if(q.max_hp-q.hp>1750 &&(!courier||r>9000||carry)){a=act(actkind,j);break;}
    }else if(e&&e->invuln_t<=3){
     if(w==WEP_ENERGY&&r<(courier?29500:43000)&&(!carry||r<15000)){a=act(actkind,aim(w,0));break;}
     if(w==WEP_SNIPER&&r<(courier?61500:104000)&&r>9300&&(!carry||e->hp<2200)){a=act(actkind,aim(w,12));break;}
     if(w==WEP_BLADE&&r<7400){a=act(actkind,aim(w,3));break;}
    }
   }
  if(!a.kind&&e&&u.cd_skill<=INPUT_DELAY&&!carry&&r<(u.main_w==WEP_BLADE?9700:34100)){
   if(u.main_w==WEP_STAFF){auto q=pos(*e)+vel[mark]*9;a=act(ACT_SKILL,q.x,q.y);}else a=act(ACT_SKILL);
  }
  if(a.kind){committed=o.t+INPUT_DELAY+1;return a;}
  return walk();
 }
};
} // namespace astra


namespace s2{
Action outward(Action);
struct Live { Obs o; bool boost=false; i64 boost_timer=9999,boost_x=0,boost_y=0; };
}

/*
 * Independently structured policy for real third-party opponents and possible
 * strong/team roles. Unlike Agent's separate reactive priorities, this policy
 * evaluates short candidate prefixes with hard tactical resource constraints;
 * its coordination comes solely from public opponent motion and ally positions.
 */
namespace s2 {
using namespace astra;
struct Duet {
 std::array<Track,6> track{};
 int mode=0, bias=0, seat=0, stage=0, reserve_granted=0;
 i64 aim_horizon=4, cast=-100, fight=-100, heal=-100, last=-100, offensive=-100, target_at=-100;
 i64 previous_heading=0, base_dist=-1, panic_until=-1;
 bool paired_fire=false;
 i64 flank_recalc=-1000;
 Pos flank_cache{};
 int flank_id=-1;

 i64 opening=0;
 int target=-1, last_holder=-1, role=-1, last_phase=0;
 Pos home{},prev{};
 void commit(Action a,const Obs& o){
  auto now=o.t; if(a.kind!=ACT_NONE&&a.kind!=ACT_MOVE){cast=now;
   if(a.kind!=ACT_MOVE_SKILL&&a.kind!=ACT_DEF_SKILL)offensive=now;
   if(a.kind==ACT_PRIMARY||a.kind==ACT_SECONDARY)fight=now;
  }

 }
 i64 speed(const UnitObs& u)const{
  const auto pct=100+50*int(u.haste_t>3)+50*int(u.spawn_haste_t>3)+25*int(u.empower_blade_t>3)+50*int(u.phantom_t>3)-25*int(u.slow_t>3);
  return body_base_speed(u.body)*pct/(u.deflect_t>3?200:100);
 }
 Pos forecast(const Terrain& T,const UnitObs& u,int n)const{
  auto p=pos(u);
  int stop=imax(imax(u.stun_t,u.recovery_t),u.laser_t);
  if(u.windup_kind>=3&&u.windup_kind<=8)stop=imax(stop,u.windup_t);
  if(n<=stop)return p;
  auto s=track[u.vis_slot].dv;const auto body=body_base_speed(u.body);
  auto d=mag(s);
  if(u.dash_t==0&&d>1430)s=vec(imax(body,1430),hd(s));
  if(track[u.vis_slot].turn_instability>=15)s=s/2;
  auto q=p+s*imin(n-stop,8)+s*imax(0,n-stop-8)/4;
  if(T.clear(p,q,unitrad(u.body)))return q;
  return project(T,u,track[u.vis_slot],imin(n-stop,8));
 }
 i64 value_of(const Terrain& T,const Obs& o,const UnitObs& me,const UnitObs& ally,const UnitObs& e,
              Pos crown,bool leader)const{
  auto d=mag(pos(e)-pos(me));
  auto pair=ally.alive?mag(pos(e)-pos(ally)):53000;
  bool to=T.cover(pos(me),pos(e),470,true);
  auto req=me.main_w==WEP_BLADE?8100:me.main_w==WEP_SNIPER?70500:40000;
  i64 s=0;
  s-=imax(0,d-req/2)*2+d/3;
  if(!to)s+=12500;else if(d>8500)s-=7200;
  s+=imax(0,7800-(e.hp+e.shield))*3;
  if(e.vis_slot==o.public_crown_holder)s+=CROWN_PROFILE>=4?65000:(leader?36000:0);
  if(o.public_crown_holder==me.vis_slot)s+=imax(0,23000-d)*2;
  if(o.public_crown_holder==ally.vis_slot)s+=imax(0,26000-pair);
  if(e.invuln_t>3)s-=39000;
  if(e.dir==0&&e.windup_t>3)s+=2500;
  if(e.windup_t>4||e.laser_t>6)s+=7900;
  if(e.stun_t>5)s+=9900;
  if(e.deflect_t>6&&me.main_w!=WEP_BLADE)s-=11600;
  if(d<9500&&e.main_w==WEP_BLADE&&e.hp+e.shield>5200&&me.main_w!=WEP_BLADE)s-=mode==0?7500:2900;
  if(o.left<390&&o.crown_scores[e.team]>=o.my_score-13)s+=22000;
  if(mode==1){
   if(d<12000&&me.main_w==WEP_BLADE)s+=22500;
   if(e.vis_slot==o.public_crown_holder&&d<38000)s+=15000;
  }
  if(mode==2&&e.main_w==WEP_BLADE&&d<25000)s+=13000;
  if(mode==3&&ally.alive&&pair<19000&&d<19000)s+=9800;
  if(paired_fire&&ally.alive&&(ally.main_w==WEP_ENERGY||ally.main_w==WEP_SNIPER)){
   const auto eff=ally.main_w==WEP_ENERGY?39700:71400;
   if(pair<=eff&&d<eff && !T.cover(pos(ally),pos(e),430,true) && !to) s+=12500;
   if(e.hp+e.shield<3400&&pair<28000)s+=5000;
  }
  if(target==e.vis_slot&&o.t-target_at<13)s+=1900;
  return s;
 }
 Pos path(const Terrain& T,const Obs& o,Pos cur,Pos final,bool reverse,bool careful) {
  const auto& u=o.units[o.self_slot];const auto& L=T.cfg.lake;
  const i64 r=unitrad(u.body);const auto lc=Pos{L.cx,L.cy};
  auto d=mag(final-lc),p=mag(cur-lc);
  if(T.clear(cur,final,r))return final;
  // A bridge objective uses actual map extent/orientation, never team number.
  i64 best=-999999999;Pos out=final;
  for(int a=0;a<3;++a){
   if(p>L.outer-2200&&d<L.inner+2200){
    auto mouth=T.shore(a,L.outer+2900,(reverse?-1:1)*800);
    auto in=T.shore(a,L.inner-2500,(reverse?-1:1)*800);
    if(mag(cur-mouth)<6800)mouth=in;
    i64 dist=mag(cur-mouth);
    i64 v=-dist*2-(T.clear(cur,mouth,r)?0:4000)-mag(final-in)/2;
    for(const auto& e:o.units)if(careful&&e.alive&&e.visible&&e.team!=u.team&&!T.own_pod(e)){
     auto dd=mag(pos(e)-mouth);
     if(dd<22000&&dd<dist+6200&&(e.main_w==WEP_BLADE||e.laser_t>0))v-=imax(0,20000-dd);
    }
    if(v>best){best=v;out=mouth;}
   }else if(p<L.inner+1200&&d>L.outer-1200){
    auto in=T.shore(a,L.inner-2350,(reverse?-1:1)*750);
    auto mouth=T.shore(a,L.outer+3800,(reverse?-1:1)*750);
    if(mag(cur-in)<5700)in=mouth;
    i64 v=-mag(cur-in)-mag(final-mouth)*2-(T.clear(cur,in,r)?0:3600);
    if(v>best){best=v;out=in;}
   }
  }
  return out;
 }
 Pos firing_cell(const Terrain& T,const Obs& o,const UnitObs& e,Pos orig,i64 nearest){
  const auto& u=o.units[o.self_slot];const auto& ally=o.units[o.self_slot^1];
  const auto p=pos(u), ep=pos(e), cp=Pos{o.public_crown_x,o.public_crown_y};
  if(!ally.alive||(!paired_fire&&u.main_w!=WEP_ENERGY)||mag(p-ep)>55000||u.main_w==WEP_BLADE||nearest<11400)return orig;
  if(o.public_crown_holder==u.vis_slot||o.public_crown_holder<0&&mpSq(p,cp)<10000)return orig;
  if(flank_id==e.vis_slot&&o.t<flank_recalc+10&&mag(p-flank_cache)>1700){
    if(T.clear(p,p+vec(2200,hd(flank_cache-p)),unitrad(u.body)))return flank_cache;
  }
  auto a=pos(ally);const i64 a0=hd(a-ep),p0=hd(p-ep);
  const i64 range=u.main_w==WEP_SNIPER?67500:39000;
  i64 best=-99999999;Pos q=orig;
  auto test=[&](Pos here){
   const auto r=unitrad(u.body);const auto walk=mag(here-p);
   if(walk>19700||!T.legal(here,r)||!T.clear(p,here,r))return;
   if(T.cover(here,ep,435,true))return;
   auto dd=mag(here-ep), separation=mag(here-a);
   if(dd>range+2500||dd<10300||
      o.mortar_state==2&&mag2(here-Pos{o.mortar_x,o.mortar_y})<26100LL*26100)return;
   i64 spread=iabs(angle_diff_mdeg(hd(here-ep),a0));
   auto d=std::abs(spread-72000);
   i64 value=7000-d/8+imax(0LL,36000-separation)/5-walk/3;
   if(separation<7800)value-=(7800-separation);
   if(separation>35000)value-=(separation-35000)/2;
   if(dd>range)value-=(dd-range)*2;
   if(dd<15300&&e.main_w==WEP_BLADE)value-=imax(0,15300-dd);
   if(e.main_w==WEP_SNIPER&&T.cfg.lake.bush(here.x,here.y)>=0)value+=1400;
   for(const auto& z:o.units)if(z.team!=u.team&&z.visible&&z.alive&&z.vis_slot!=e.vis_slot){
    auto d=mag(here-pos(z));if(d<14600)value-=(14600-d)*(z.main_w==WEP_BLADE?2:1);
   }
   if(value>best){best=value;q=here;}
  };
  test(p);test(orig);
  for(i64 z:{6500LL,11000LL,17000LL})
   for(i64 h:{35000LL,-35000LL,59000LL,-59000LL,91000LL,-91000LL,120000LL,-120000LL,145000LL,-145000LL})
    test(p+vec(z,p0+h));
  flank_recalc=o.t;flank_id=e.vis_slot;flank_cache=q;
  return q;
 }
 static i64 mpSq(Pos a,Pos b){return mag(a-b);}
 Action run(const Terrain& T,const Live& f,Pos pilot){
  const auto& o=f.o;
  const int id=o.self_slot,magician=id^1;
  const auto& u=o.units[id];const auto& v=o.units[magician];
  const auto cp=Pos{o.public_crown_x,o.public_crown_y};
  if(!u.alive)return {};
  update_tracks(track,o);
  auto p=pos(u);auto R=unitrad(u.body);
  const auto& L=T.cfg.lake;
  const bool carry=o.public_crown_holder==id, owned=carry||o.public_crown_holder==magician;
  const bool inside=T.own_pod(u);
  if(u.stun_t>3||u.dash_t>3){return {};}
  i64 nearest=180000;int closest=-1;int pick=-1;i64 merit=-999999999;
  int leader=o.my_score<imax(o.crown_scores[(u.team+1)%3],o.crown_scores[(u.team+2)%3])+20;
  for(const auto& e:o.units)if(!inside&&e.team!=u.team&&e.alive&&e.visible&&!T.own_pod(e)){
   i64 d=mag(pos(e)-p);
   if(d<nearest){nearest=d;closest=e.vis_slot;}
   auto val=value_of(T,o,u,v,e,cp,leader);
   if(val>merit){merit=val;pick=e.vis_slot;}
  }
  if(pick!=target){target=pick;target_at=o.t;}
  const UnitObs* e=target>=0?&o.units[target]:nullptr;
  Pos ep=e?pos(*e):cp;
  auto mid=mag(ep-p),cr=mag(cp-p);
  const auto& teammate=v;
  const i64 ar=mag(pos(v)-cp), rolecost=cr-(u.main_w==WEP_BLADE?6500:0)-body_base_speed(u.body)*26;
  const i64 br=ar-(v.main_w==WEP_BLADE?6500:0)-body_base_speed(v.body)*26;
  const bool runner=!v.alive||rolecost+(id%2?560:0)<=br;
  const bool free=!inside&&u.recovery_t<=3&&o.t>=fight+4;
  const auto epoint=[&](int w,int wind)->Pos{
   if(!e)return ep;
   auto est=model_aim(T,u,*e,track[id],track[target],w,wind,512|2048,false);
   return (w==WEP_BLADE&&mid<4800)?ep:est.contact;
  };
  Motion standing=risk(T,o,track,p,p,-1,true);
  const bool cannot_stay=standing.danger> (carry?1350:2050);
  const bool fired=o.mortar_state==2&&standing.mortarDepth>0;
  const auto mp=Pos{o.mortar_x,o.mortar_y};
  bool outrun=carry&&(nearest<28500&&u.hp+u.shield<9200 || mode==0 || mode==3);
  if(carry&&nearest<10000&&u.main_w==WEP_BLADE&&u.empower_blade_t>3&&u.hp+u.shield>5800&&!fired&&mode!=0)outrun=false;
  Pos destination=cp;
  if(inside)destination=path(T,o,p,cp,id%2,false);
  else if(carry){
   destination=p;
   if(outrun){
     auto d= smart_retreat(T,o,track,home,mode==0,&retreat);
     if(!(d==p))destination=d;
     else if(closest>=0)destination=p+vec(12800,hd(p-pos(o.units[closest])));
   }
  }else if(owned && v.alive){
   if(e)destination=towards(pos(v),ep,imin(9100,mag(pos(v)-ep)*2/3));
   else destination=pos(v);
  }else if(mode==2&&e&&u.main_w!=WEP_BLADE&&nearest<21400)
   destination=p+vec(13400,hd(p-pos(o.units[closest])));
  else if(mode==1&&e&&u.main_w==WEP_BLADE&&mid<22500)
   destination=forecast(T,*e,6);
  else if(mode==3&&!runner&&v.alive&&L.mortar&&o.mortar_cd<37&&mag2(Pos{L.mx,L.my}-p)<35500LL*35500 && nearest>12400)
   destination={L.mx,L.my};
  else if(e&&!runner&&mid<53500&&u.main_w==WEP_SNIPER&&mid>15500)
   destination=p+vec(12300,hd(ep-p)+(id%2?79000:-79000));
  else if(e&&!runner&&mid<28100&&u.main_w==WEP_ENERGY&&mid>16500 && o.public_crown_holder>=0)
   destination=p+vec(10500,hd(ep-p)+(id%2?73000:-73000));
  if(e&&paired_fire&&!inside&&o.t>147&&!outrun) destination=firing_cell(T,o,*e,destination,nearest);
  if(!carry&&!runner&&!owned&&o.t<146&&!e && v.alive) {
   auto angle=hd(p-Pos{L.cx,L.cy});auto angle2=hd(pos(v)-Pos{L.cx,L.cy});
   auto d=angle_diff_mdeg(angle2,angle);
   if(iabs(d)<21000 && L.on && mag(p-Pos{L.cx,L.cy})>L.outer){
    destination=Pos{L.cx,L.cy}+vec(L.outer+2500,angle+(id%2?35000:-35000));
   }
  }
  if(!inside&&f.boost&&nearest>10800&&mag(p-Pos{f.boost_x,f.boost_y})<30000 &&
     (!carry||nearest>21500)&& (!v.alive||mag(pos(v)-Pos{f.boost_x,f.boost_y})>mag(p-Pos{f.boost_x,f.boost_y})+4700))
   destination={f.boost_x,f.boost_y};
  if(carry&&outrun)home=destination;
  if(u.laser_t>3)return e?act(ACT_ULT,hd(epoint(WEP_SNIPER,2)-p)):Action{};

  if(u.windup_t>0&&u.windup_kind!=9){
   if(u.windup_t<3)return {};
   if(u.windup_kind<=2&&e){
    int z=u.windup_kind==1?ACT_PRIMARY:ACT_SECONDARY;
    auto v=epoint(WEP_BLADE,int(u.windup_t));auto h=hd(v-pilot);
    return act(z,h,mid>4600?900:0);
   }
   if((u.windup_kind==3||u.windup_kind==4)&&e&&!(fired&&standing.soon<13)){
    bool quick=u.windup_t<=9&&mid<38500&&(e->hp+e->shield<2900||e->stun_t>3||cannot_stay);
    return act(u.windup_kind==3?ACT_PRIMARY:ACT_SECONDARY,hd(epoint(WEP_SNIPER,quick?2:int(u.windup_t))-p),quick?1:0);
   }
   if(u.windup_kind==6)return (fired&&standing.soon<13)?act(ACT_CANCEL_LASER):e?act(ACT_ULT,hd(epoint(WEP_SNIPER,6)-p)):Action{};
   if(u.windup_kind!=3&&u.windup_kind!=4)return {};
  }
  if(u.double_fire_cd>=3&&e&&u.main_w==WEP_SNIPER&&!fired)
   return act(ACT_PRIMARY,hd(epoint(WEP_SNIPER,1)-p));
  if(u.recovery_t>3)return {};
  if(free&&!inside&&o.t>=cast+4&&u.cd_def<=3&&!fired){
   if(u.def_s==DEF_DEFLECT&&standing.ballistic<=9&&standing.ballistic>=3&&standing.danger>1380)
      return act(ACT_DEF_SKILL,standing.projectileAim);
   if(u.def_s==DEF_SHIELD&&u.shield==0&&nearest< (mode==2?25500:17200)
       && ((e&&e->main_w==WEP_BLADE&&mode==2)||u.hp+u.shield<u.max_hp*8/10||carry))
      return act(ACT_DEF_SKILL,id);
   if(u.def_s==DEF_GROWTH&&u.hp<u.max_hp*48/100&&!u.growth_t&&nearest>9800)
     return act(ACT_DEF_SKILL,id);
  }
  // React to a public target-lock, no invisible enemies can be named.
  if(free&&u.move_s==MOVE_STEALTH&&u.cd_move<=3&&o.t>=cast+4&&!inside){
   for(auto& j:o.units)if(j.team!=u.team&&j.visible&&j.alive&&
     (j.windup_kind==7||j.windup_kind==8)&&j.windup_arg0==id&&j.windup_t>=5)
      return act(ACT_MOVE_SKILL);
  }
  if(free && !inside && e && u.sp>=10000 && o.t>=cast+4&&!fired){
   if(u.ult_s==ULT_DEATH&&mid<76300&&e->ult_target_cd[ULT_DEATH]<=3&&(e->hp+e->shield<7600||target==o.public_crown_holder || mid<28500))
      return act(ACT_ULT,target);
   if(u.ult_s==ULT_PHANTOM&&mid<56500&&u.main_w==WEP_BLADE&&e->ult_target_cd[ULT_PHANTOM]<=3&&(!carry||nearest<8700))
      return act(ACT_ULT,target);
   if(u.ult_s==ULT_LASER&&mid>11500&&mid<100000&&
       (e->windup_t>7||e->laser_t>8||mag2(track[target].dv)<45000||mid<30000)&& !e->invuln_t)
      return act(ACT_ULT,hd(epoint(WEP_SNIPER,10)-p));
   if(u.ult_s==ULT_BLESS&&((u.max_hp-u.hp)+(v.alive?v.max_hp-v.hp:0)>5600)){
      const int who=(v.alive&&v.vis_slot==o.public_crown_holder)?v.vis_slot:id;
      if(o.units[who].ult_target_cd[ULT_BLESS]<=3 && mag2(pos(o.units[who])-p)<54800LL*54800)
       return act(ACT_ULT,who);
   }
  }
  if(free&&mode==3&&L.mortar&&!inside&&mag2(Pos{L.mx,L.my}-p)<4800LL*4800&&o.t>=cast+5&&!carry){
   if(o.mortar_hp==0&&nearest>26200){return outward(act(10));}
   if(o.mortar_hp>0&&o.mortar_cd<=3&&!o.mortar_state){
    auto q=T.shore(0,L.outer);
    i64 merit=0;
    for(int i=0;i<4;++i){
     const auto z=i<3?T.shore(i,(L.outer+L.inner)/2):cp;
     if(mag2(z-p)<23700LL*23700||(v.alive&&mag2(z-pos(v))<28700LL*28700))continue;
     i64 s=0;for(const auto& j:o.units)if(j.alive&&j.visible&&j.team!=u.team&&!T.own_pod(j))
       s+=imax(0,25700-mag(forecast(T,j,13)-z));
     if(s>merit){merit=s;q=z;}
    }
    if(merit>12700)return outward(act(9,q.x,q.y));
   }
  }
  if(free&&!inside&&o.t>=cast+4&&!fired&&u.cd_skill<=INPUT_DELAY){
   if(e&&((u.main_w==WEP_ENERGY&&mid<36500&&!T.cover(p,ep,530,true))||
          (u.main_w==WEP_BLADE&&mid<14500)||
          (u.main_w==WEP_SNIPER&&mid<67500&&u.cd_main<=10&&!T.cover(p,ep,430,true))))
      return act(ACT_SKILL);
   if(u.main_w==WEP_STAFF&&v.alive&&v.hp*5<v.max_hp*4&&nearest>7800&&mag2(pos(v)-p)<48000LL*48000){
      auto q=forecast(T,v,13);return act(ACT_SKILL,q.x,q.y);
   }
  }

  if(free&&!inside&&u.cd_gcd<=3&&!fired&&!cannot_stay&&o.t>=cast+4){
   Action a{};i64 value=0;
   for(int j=0;j<2;++j){
    i64 cd=j?u.cd_sub:u.cd_main;int w=j?u.sub_w:u.main_w,kind=j?ACT_SECONDARY:ACT_PRIMARY;
    if(cd>3)continue;
    if(w==WEP_STAFF){
     int h=v.alive&&mag2(pos(v)-p)<37500LL*37500&&v.hp<v.max_hp-1400&&v.hp<u.hp+1300?magician:id;
     const auto& a0=o.units[h];i64 risk=a0.max_hp-a0.hp;
     if(risk>1700&&a0.hp>900&&(nearest>8500||a0.hp*2<a0.max_hp)){
      i64 val=2900+(h==magician&&owned?1700:0)+(a0.hp*3<a0.max_hp?2600:0);
      if(val>value){a=act(kind,h);value=val;}
     }
     continue;
    }
    if(!e||e->invuln_t>3)continue;
    auto hit=epoint(w,w==WEP_BLADE?4:w==WEP_SNIPER?8:0);
    auto pr=mag(hit-pilot);i64 val=0;
    if(w==WEP_BLADE&&pr<6700+unitrad(e->body)+R/2&&mid<8950)
      val= u.empower_blade_t<=3||j?7000:9600;
    if(w==WEP_ENERGY&&mid<44200&&e->deflect_t<=3&& !T.cover(pilot,hit,515,true)){
      val=3200+(mid<17500?2100:0)+(u.overload_t>3?1900:0);
      if(paired_fire&&v.alive&&v.main_w==WEP_ENERGY&&v.cd_main<=1&&v.cd_gcd<=1&&!T.cover(pos(v),ep,515,true)){
       auto cross=angle_diff_mdeg(hd(ep-p),hd(ep-pos(v)));
       if(iabs(cross)>=33000&&iabs(cross)<=140000) val+=2000;
       else if(id%2==1&&o.t-fight<12&&mid>16500&&(o.t%6)<=2) val-=1200;
      }
    }
    if(w==WEP_SNIPER&&mid<79000&&nearest>12200&&e->deflect_t<=3&&!T.cover(pilot,hit,400,true))
      val=5500+(e->windup_t>5?1500:0)+(u.double_ready_t>3&&!j?1100:0);
    if(carry&&outrun&&nearest<13000&&w==WEP_SNIPER)val=0;
    if(val>value){value=val;a=act(kind,hd(hit-pilot));}
   }
   if(a.kind&&(!runner || o.t>137||nearest<8100||cr>34000))return a;
  }
  int h=0;
  auto q=T.safe_goal(p, path(T,o,p,destination,id%2,mode!=1),R);
  if(fired){
   i64 best=-999999999;const i64 ang=hd(p-mp);
   for(i64 z:{0LL,30000LL,-30000LL,58000LL,-58000LL,88000LL,-88000LL,117000LL,-117000LL}){
    Pos k=p+vec(13800,ang+z);
    if(!T.clear(p,k,R))continue;
    i64 s=mag(k-mp)*3-mag(k-destination)/5;
    if(s>best){best=s;q=k;}
   }
  }
  if(mag2(q-p)<940LL*940&&!cannot_stay)return {};
  i64 want=T.hex_heading(p,q,R,id%2?-1:1);
  i64 best=-999999999,bearing=want; bool dash=false;
  for(i64 v:{0LL,17500LL,-17500LL,39000LL,-39000LL,61500LL,-61500LL,85000LL,-85000LL,110000LL,-110000LL,180000LL}){
   if(!cannot_stay&&!fired&&v!=0&&best>2500)break;
   const auto dir=norm_mdeg(want+v);
   for(int dash0=0;dash0<2;++dash0){
    if(dash0&&(u.move_s!=MOVE_DASH||u.cd_move>3||o.t<cast+5||(!cannot_stay&&!inside&&mag(p-q)<20000)))continue;
    i64 reach=dash0?6400:imax(1800,speed(u)*5);
    Pos z=p+vec(reach,dir),future=z+vec(1420,dir);if(!T.clear(p,z,R))continue;
    if(!T.clear(z,future,R))future=z;
    i64 sc=(mag(p-q)-mag(z-q))*2/3-iabs(v)/75-(dash0?1500:0);
    if(!inside){
     auto m=risk(T,o,track,z,future,dash0?MOVE_DASH:-1,true);
     sc-=m.danger*(carry?5:3);
     for(auto& k:o.units)if(k.alive&&k.visible&&k.team!=u.team&&!T.own_pod(k)&&k.main_w==WEP_BLADE){
      auto kk=forecast(T,k,6);auto dist=mag(kk-z);
      if(dist<9500&&(!e||u.main_w!=WEP_BLADE||carry)){
       sc-=(9500-dist)/3;
       if(iabs(angle_diff_mdeg(dir,hd(z-kk)))<=60000)sc-=2000;
      }
     }
    }
    if(sc>best){best=sc;bearing=dir;dash=dash0;}
   }
  }
  if(dash)return act(ACT_MOVE_SKILL,bearing);
  if(u.move_s==MOVE_HASTE&&u.cd_move<=3&&o.t>=cast+5&& (mag(q-p)>15500||inside&&o.t<110||carry&&nearest<23000)&&!cannot_stay)
   return act(ACT_MOVE_SKILL);
  if(u.move_s==MOVE_STEALTH&&u.cd_move<=3&&o.t>=cast+5&&!inside&&carry&&nearest>9000&&nearest<30500&&mode!=1)
   return act(ACT_MOVE_SKILL);
  return act(ACT_MOVE,bearing,1000);
 }
 RetreatCache retreat;
};
} // namespace s2


namespace s2 {
using namespace astra;
enum Profile { ROOKIE, BASE, MID_FORM, MID_RUSH, STR_PINCH, STR_SHOT, STR_POKE, STR_SCREEN, CHALLENGE,
     LAB_FAST, LAB_PINCH, LAB_ARTY, LAB_KEEP, LAB_ADAPT, LAB_INTERCEPT, LAB_RANGE, LAB_COURIER, LAB_HUNT, LAB_SIMPLE, DUET_CARRY=70, DUET_DIVE, DUET_MARK, DUET_SCALE };
const char* name(int p){
 switch(p) {
 case ROOKIE:return "rookie";case BASE:return "baseline";case MID_FORM:return "mid_formation";case MID_RUSH:return "mid_raid";
 case STR_PINCH:return "strong_pinch";case STR_SHOT:return "strong_sniper";case STR_POKE:return "strong_ranged";case STR_SCREEN:return "strong_screen";case CHALLENGE:return "challenge";
 default:return "lab";}}
using Pair=std::array<Loadout,2>;
constexpr Loadout make(int a,int b,int c,int d,int e,int f){return {a,b,c,d,e,f,true};}

/* Draft kit lab only. Every pair is legal. Axes isolated: mobility/defense/sub/role tier.
   Profiles select their own concrete picks at release. */
Pair more_kit(int j){
 switch(j){
 case 20:return {make(2,2,2,2,1,2),make(2,2,3,0,1,2)};
 case 21:return {make(2,2,2,2,1,2),make(2,2,3,2,1,3)};
 case 22:return {make(2,2,2,0,1,2),make(2,2,2,2,0,2)};
 case 23:return {make(1,2,2,2,1,2),make(2,2,3,2,1,2)};
 case 24:return {make(2,2,0,2,1,2),make(2,2,3,1,2,3)};
 case 25:return {make(1,0,2,2,1,1),make(2,0,3,2,1,3)};
 case 26:return {make(2,0,2,0,1,2),make(1,0,3,2,0,1)};
 case 27:return {make(2,0,3,2,1,1),make(2,0,2,1,0,0)};
 case 28:return {make(2,0,0,2,0,1),make(2,0,0,2,1,1)};
 case 29:return {make(1,0,0,2,0,0),make(2,0,2,2,1,2)};
 case 30:return {make(2,2,2,2,1,2),make(0,1,0,0,0,1)};
 case 31:return {make(2,2,3,2,1,3),make(2,1,0,2,0,1)};
 case 32:return {make(2,1,2,2,1,1),make(2,1,3,1,1,1)};
 case 33:return {make(1,1,2,2,1,0),make(2,1,0,0,1,2)};
 case 34:return {make(2,2,2,2,1,2),make(1,1,2,0,1,1)};
 case 35:return {make(0,1,3,2,0,0),make(2,2,2,2,1,2)};
 case 36:return {make(2,1,2,2,1,1),make(2,0,3,0,1,3)};
 case 37:return {make(2,3,2,2,1,3),make(2,2,2,0,1,2)};
 case 38:return {make(2,2,3,2,1,2),make(2,0,3,2,1,3)};
 case 39:return {make(1,3,0,2,1,3),make(2,2,2,2,1,2)};
 case 40:return {make(2,0,3,2,1,3),make(2,3,2,1,1,2)};
 case 41:return {make(0,3,2,0,2,3),make(2,0,3,2,1,1)};
 case 42:return {make(2,3,0,2,1,1),make(2,1,3,2,0,3)};
 case 43:return {make(1,2,3,2,1,0),make(2,0,1,2,0,1)};
 case 44:return {make(0,2,3,2,1,2),make(2,2,2,2,1,2)};
 case 45:return {make(2,2,2,2,2,2),make(2,0,2,2,1,2)};
 case 46:return {make(1,0,3,2,1,0),make(2,2,3,2,1,2)};
 case 47:return {make(0,2,2,2,1,2),make(2,2,3,2,1,2)};
 case 48:return {make(2,2,3,2,0,2),make(2,2,3,2,1,3)};
 case 49:return {make(2,2,2,2,1,2),make(2,2,2,2,1,2)};
 case 50:return {make(2,2,2,0,1,2),make(2,2,2,0,1,2)};
 case 51:return {make(2,0,1,2,1,1),make(2,0,2,2,1,2)};
 case 52:return {make(2,1,0,2,1,1),make(2,0,2,2,1,2)};
 case 53:return {make(1,0,2,2,1,2),make(2,0,0,2,0,1)};
 case 54:return {make(2,0,2,0,1,2),make(2,0,1,2,1,1)};
 case 55:return {make(2,0,3,2,1,3),make(2,0,2,2,1,2)};
 case 56:return {make(1,0,3,1,1,3),make(2,1,2,2,1,1)};
 case 57:return {make(1,1,2,2,0,1),make(2,0,2,2,1,2)};
 case 58:return {make(2,0,2,2,1,2),make(2,0,2,2,1,2)};
 case 59:return {make(2,0,1,2,1,1),make(2,0,1,2,1,1)};
 case 60:return {make(2,0,0,2,1,1),make(2,0,0,2,1,1)};
 case 61:return {make(2,0,0,2,0,0),make(2,0,0,2,1,0)};
 case 62:return {make(2,1,0,2,1,1),make(2,0,3,2,0,3)};
 case 63:return {make(0,0,2,2,1,0),make(2,0,3,2,1,2)};
 case 64:return {make(0,0,2,0,1,2),make(2,0,0,2,1,1)};
 case 65:return {make(2,0,2,2,2,2),make(2,0,3,1,1,3)};
 case 66:return {make(2,2,3,2,1,2),make(2,3,2,2,1,2)};
 case 67:return {make(1,2,3,2,1,0),make(2,3,2,2,1,1)};
 case 68:return {make(2,0,3,2,1,2),make(2,3,2,2,1,2)};
 case 69:return {make(2,2,3,1,1,2),make(1,1,0,2,1,1)};
 // Reserved policy/kit combinations. No development sweep may pick these.
 case 91:return {make(1,1,1,2,0,1),make(2,0,2,1,1,2)};
 case 92:return {make(2,0,2,2,1,0),make(1,0,2,2,1,3)};
 case 93:return {make(0,3,1,2,2,3),make(1,2,2,0,1,2)};
 case 94:return {make(2,2,0,1,1,2),make(2,2,1,2,1,1)};
 case 95:return {make(1,1,3,1,1,1),make(2,1,0,2,1,0)};
 case 96:return {make(0,2,2,2,1,0),make(2,0,1,2,0,1)};
 case 97:return {make(1,2,2,0,1,0),make(1,2,3,2,2,3)};
 case 98:return {make(0,2,2,2,1,0),make(2,2,3,0,1,2)};
 case 99:return {make(2,2,3,2,1,3),make(1,3,0,2,1,1)};
 case 130:return {make(1,2,0,0,0,0),make(1,0,3,2,1,3)};
 case 131:return {make(1,2,0,2,1,0),make(1,0,1,0,1,1)};
 case 132:return {make(1,2,0,2,1,0),make(2,0,1,0,1,3)};
 case 133:return {make(0,2,0,0,1,0),make(1,0,3,2,1,1)};
 case 134:return {make(1,2,2,0,0,0),make(2,0,3,0,1,3)};
 case 135:return {make(1,2,2,0,1,0),make(2,2,3,2,1,2)};
 case 136:return {make(1,2,0,2,1,0),make(2,2,0,1,1,2)};
 case 137:return {make(1,1,3,2,2,1),make(2,2,3,2,1,0)};
 case 138:return {make(1,0,1,0,1,0),make(0,0,3,0,2,3)};
 case 139:return {make(0,0,1,0,1,0),make(1,0,3,0,2,0)};
 case 140:return {make(1,0,1,0,1,0),make(1,3,0,0,1,3)};
 case 141:return {make(0,0,2,0,1,0),make(1,3,0,2,2,1)};

 default:return {make(1,0,1,0,1,0),make(1,0,1,0,1,0)};
 }
}


Pair reference_kit(int p,int variant=0){
 if(p>=20)return more_kit(p);
 using L=Loadout;
 switch(p) {
 case ROOKIE:return {L{1,0,1,0,1,0}, L{1,0,1,0,1,0}};
 case BASE:return {L{0,2,0,0,0,0}, L{1,0,1,2,1,3}}; // early S2 starter concept; historical .exe baseline retained unchanged separately
 case MID_FORM:return {L{0,2,2,0,2,0}, L{1,1,3,2,2,1}};
 case MID_RUSH:return {L{1,2,2,0,1,0}, L{2,2,2,0,1,2}};
 case STR_PINCH:return {L{2,2,2,0,1,2}, L{2,2,3,1,1,2}};
 case STR_SHOT:return {L{1,2,2,0,0,0}, L{2,1,3,2,1,1}};
 case STR_POKE:return {L{2,0,1,0,1,1}, L{2,0,3,0,1,1}};
 case STR_SCREEN:return {L{0,2,3,0,1,0}, L{2,0,3,0,1,1}};
 case CHALLENGE:return {L{2,2,3,2,1,2}, L{2,1,0,2,0,1}};
 case LAB_FAST:return {L{2,2,0,0,2,2}, L{0,0,3,2,1,3}};
 case LAB_PINCH:return {L{2,2,3,0,1,2}, L{1,0,1,0,0,0}};
 case LAB_ARTY:return {L{1,1,3,1,0,1}, L{1,0,0,0,1,0}};
 case LAB_KEEP:return {L{1,0,3,2,1,3}, L{2,0,2,0,0,0}};
 case LAB_ADAPT:return {L{0,1,3,2,1,0}, L{1,2,0,0,0,2}};
 case LAB_INTERCEPT:return {L{2,0,0,2,0,1}, L{2,2,3,0,2,3}};
 case LAB_RANGE:return {L{1,1,3,2,1,0}, L{2,1,2,0,0,1}};
 case LAB_COURIER:return {L{2,2,3,2,2,3}, L{2,0,3,1,1,1}};
 case LAB_HUNT:return {L{0,0,1,0,0,0}, L{2,2,2,0,1,2}};
 default:return reference_kit(BASE);
 }
}
struct TeamDef {int kit,first,second,tune0,tune1,draft;};

constexpr TeamDef ROSTER[] = {
 {0,0,0,-1,-1,0},
 {1,1,1,-1,-1,0},
 {43,12,9,306,306,0},
 {97,16,3,-1,-1,0},
 {23,13,13,-16,-16,1},
 {30,70,70,-1,-1,2},
 {25,70,70,-1,-1,3},
 {45,13,13,-16,-16,4},
 {49,14,14,-9,-9,5}
};


Pair kit(int p,int variant=0){
#ifdef CROWN_RELEASE_ROSTER
 if(0<=p&&p<=CHALLENGE){
  auto pair=reference_kit(ROSTER[p].kit,variant);
  if(p==7)pair[1].ult_s=ULT_LASER; // Phantom initiator + beam to cut the exit
  return pair;
 }
#endif
 return reference_kit(p,variant);
}
int mode_of(int p,int seat){
 switch(p){
 case ROOKIE:case BASE:case LAB_SIMPLE:return -1;
 case MID_FORM:return seat?ADAPT:FAST;
 case MID_RUSH:return PINCH;
 case STR_PINCH:return PINCH;
 case STR_SHOT:return seat?INTERCEPT:ARTY;
 case STR_POKE:return seat?KEEP:INTERCEPT;
 case STR_SCREEN:return seat?ARTY:ADAPT;
 case CHALLENGE:return seat?INTERCEPT:ADAPT;
 case LAB_FAST:return FAST;case LAB_PINCH:return PINCH;case LAB_ARTY:return ARTY;case LAB_KEEP:return KEEP;
 case LAB_ADAPT:return ADAPT;case LAB_INTERCEPT:return INTERCEPT;
 default:return -1;
 }
}
int tune_of(int p,int seat,int flavor){
 int m=mode_of(p,seat);
 if(m<0)return 0;
 if(flavor>=0)return flavor;
 int base=(p==MID_FORM||p==MID_RUSH)?AXIAL_NAV|POLAR_OPENER|BLADE_NEAR|OPENING_HASTE:default_tune(m)|OPENING_HASTE;
 if(flavor==-2)return base|KITE_BLADE|COOLDOWN_BAIT;
 if(flavor==-3)return base|SEEK_BOOST;
 if(flavor==-4)return base|KITE_BLADE|SEEK_BOOST|COUNTER_CARRY|COOLDOWN_BAIT;
 if(flavor==-5)return base|SAFE_BLADE|BLADE_SECONDARY_OPEN|SEEK_BOOST;
 if(flavor==-6)return base|SAFE_BLADE|BLADE_SECONDARY_OPEN|SEEK_BOOST|KITE_BLADE|COUNTER_CARRY;
 if(flavor==-7)return base|SAFE_BLADE|SEEK_BOOST|PRESS_SPLIT|COUNTER_CARRY;
 if(flavor==-8)return base|TRACK_SNIPER|DOUBLE_READY|ENDGAME|TEAM_ROLES;
 if(flavor==-9)return base|RANGED_POST|EARLY_DEFENSE|KITE_BLADE;
 if(flavor==-10)return base|CLEAN_BLADE|SCORE_PHASE|GLIDE_OPEN;
 if(flavor==-11)return base|HANDOFF_SUPPORT|RANGED_POST|EARLY_DEFENSE|KITE_BLADE|SEEK_BOOST|BOOST_SMART;
 if(flavor==-12)return base|CLEAN_BLADE|SCORE_PHASE|GLIDE_OPEN|SEEK_BOOST|BOOST_SMART|VERDICT_RESPONSE;
 if(flavor==-13)return base|RANGED_POST|EARLY_DEFENSE|SCORE_PHASE|COUNTER_CARRY|KITE_BLADE|TRACK_SNIPER|DOUBLE_READY;
 if(flavor==-14)return base|CLEAN_BLADE|SCORE_PHASE|GLIDE_OPEN|HANDOFF_SUPPORT|EARLY_DEFENSE|BLADE_SECONDARY_OPEN|COUNTER_CARRY;
 if(flavor==-15)return base|SCORE_PHASE|EARLY_DEFENSE|KITE_BLADE|SEEK_BOOST|BOOST_SMART|PRESS_SPLIT|COUNTER_CARRY;
 if(flavor==-16)return base|SCORE_PHASE|CLEAN_BLADE|SAFE_BLADE|BLADE_SECONDARY_OPEN|HANDOFF_SUPPORT|SEEK_BOOST|BOOST_SMART;
 if(flavor==-17)return base|SHORTEST_ENTRY;
 if(flavor==-18)return base|SHORTEST_ENTRY|SCORE_PHASE|CLEAN_BLADE|SAFE_BLADE|BLADE_SECONDARY_OPEN|HANDOFF_SUPPORT|SEEK_BOOST|BOOST_SMART;
 if(flavor==-19)return base|SHORTEST_ENTRY|SCORE_PHASE|EARLY_DEFENSE|KITE_BLADE|SEEK_BOOST|BOOST_SMART|PRESS_SPLIT|COUNTER_CARRY;
 if(flavor==-20)return base|SHORTEST_ENTRY|RANGED_POST|EARLY_DEFENSE|SCORE_PHASE|COUNTER_CARRY|KITE_BLADE|TRACK_SNIPER|DOUBLE_READY;
 if(flavor==-21)return base|SHORTEST_ENTRY|SUSTAINED_ENTRY|SCORE_PHASE|CLEAN_BLADE|SAFE_BLADE|BLADE_SECONDARY_OPEN|HANDOFF_SUPPORT|SEEK_BOOST|BOOST_SMART;
 if(flavor==-22)return base|SHORTEST_ENTRY|SUSTAINED_ENTRY|RANGED_POST|EARLY_DEFENSE|SCORE_PHASE|COUNTER_CARRY|KITE_BLADE|TRACK_SNIPER|DOUBLE_READY;
 if(flavor==-23)return base|SHORTEST_ENTRY|SUSTAINED_ENTRY|ENDGAME|BLADE_NEAR|VERDICT_RESPONSE|TEAM_ROLES;
 if(flavor==-24)return base|SHORTEST_ENTRY|SUSTAINED_ENTRY|BOOST_SMART|SEEK_BOOST|SCORE_PHASE|COUNTER_CARRY|HANDOFF_SUPPORT;
 return base;
}
Loadout draft(int p,int sit,const std::array<Loadout,6>& all,int self,const Loadout& in){
#ifndef CROWN_RELEASE_ROSTER
 (void)all;(void)sit;(void)self;(void)p;return in;
#else
 if(p<0||p>CHALLENGE||sit!=1)return in;
 const auto& def=ROSTER[p];
 if(!def.draft)return in;
 int nBlade=0,nSnipe=0,nEnergy=0,nStaff=0,nSmall=0,nHaste=0,nPhantom=0;
 for(int j=0;j<6;++j)if(j/2!=self/2&&all[j].ok){
  nBlade+=all[j].main_w==WEP_BLADE;
  nSnipe+=all[j].main_w==WEP_SNIPER;
  nEnergy+=all[j].main_w==WEP_ENERGY;
  nStaff+=all[j].main_w==WEP_STAFF;
  nSmall+=all[j].body==BODY_SMALL;
  nHaste+=all[j].move_s==MOVE_HASTE;
  nPhantom+=all[j].ult_s==ULT_PHANTOM;
 }
 Loadout a=in;
 switch(def.draft){
  case 1: if(nSnipe>=2&&nBlade<=1&&nSmall>=2)a.move_s=MOVE_STEALTH;break;
  case 2: if(nEnergy>=3)a.def_s=DEF_DEFLECT;break;
  case 3: if(nBlade>=2){a.sub_w=WEP_BLADE;a.move_s=MOVE_HASTE;} if(nSnipe>=3)a.def_s=DEF_DEFLECT;break;
  case 4: if(nBlade>=3&&nPhantom>=2){a.move_s=MOVE_STEALTH;a.def_s=DEF_SHIELD;}
          else if(nEnergy>=2&&a.main_w==WEP_STAFF)a.sub_w=WEP_ENERGY;break;
  case 5: if(nBlade<=1&&nSnipe>=2&&nHaste>=2)a.move_s=MOVE_STEALTH;
          else if(nBlade>=3&&nSmall>=3 && a.sub_w==WEP_STAFF)a.sub_w=WEP_BLADE;break;
  // Alternative legal challenge BPs; calibrate cadence and survival using
  // the four anonymous initial kits, never specific opponent or seed IDs.
  case 6: if(nBlade>=3&&nPhantom>=2)a.def_s=DEF_GROWTH;
          else if(nSnipe>=1&&nEnergy>=2)a.sub_w=WEP_STAFF;break;
  case 7: if(nBlade>=2&&nPhantom>=2)a.ult_s=ULT_BLESS;
          else if(nSnipe>=2)a.move_s=MOVE_STEALTH;break;
  case 8: if(nBlade>=3&&nHaste>=2){a.def_s=DEF_GROWTH;a.body=BODY_MEDIUM;}
          else if(nSnipe+nEnergy>=3)a.def_s=DEF_DEFLECT;break;
  case 9: if(nBlade>=3)a.sub_w=WEP_STAFF;
          else if(nSnipe>=1&&nEnergy>=1)a.ult_s=ULT_DEATH;break;
  case 10: if(nEnergy>=2&&nSnipe==0){a.def_s=DEF_DEFLECT;a.move_s=MOVE_HASTE;}
           else if(nSnipe>=2&&nBlade<2)a.move_s=MOVE_STEALTH;break;
  case 11: if(nEnergy>=2&&nBlade<=2){a.body=BODY_SMALL;a.def_s=DEF_SHIELD;}
           else if(nBlade>=3)a.sub_w=WEP_BLADE;break;
  case 12: if(nEnergy>=2&&nSnipe==0){a.ult_s=ULT_PHANTOM;a.def_s=DEF_SHIELD;}
           else if(nSnipe>=2&&nBlade<2)a.move_s=MOVE_DASH;break;
 }
 return a;
#endif
}
constexpr int MORTAR_ID=2;
Action outward(Action a){
 if(a.kind==9){a.arg2=a.arg1;a.arg1=a.arg0;a.arg0=MORTAR_ID;}
 if(a.kind==10){a.arg0=MORTAR_ID;}
 return a;
}
// Build a local, observation-only model. Never read a referee snapshot.
// Other visible bodies can block movement or be targeted, but supply no
// speculative commands. Public incoming shots stay in the evasion model.
struct ForwardSelf {
 std::unique_ptr<Game> initial;
 Unit previous{};
 i64 expected=-1;
 void reset(){expected=-1;previous={};}

 Unit project_self(const Terrain& T,const Live& f,const std::array<Action,INPUT_DELAY>& pending){
   const Obs& o=f.o;
   const int id=o.self_slot;
   if(!initial)initial=std::make_unique<Game>(T.cfg);
   Game sim=*initial; // clean, prebuilt navigation and immutable map geometry
   sim.t=o.t;
   sim.cfg.steps=imax(sim.cfg.steps,o.t+INPUT_DELAY+1);
   sim.crown_holder=o.public_crown_holder;
   sim.crown_x=o.public_crown_x;sim.crown_y=o.public_crown_y;
   sim.crown_boost.active=f.boost;sim.crown_boost.timer=f.boost_timer;
   sim.m_hp=o.mortar_hp;sim.m_next=o.t+o.mortar_cd;
   if(o.mortar_state==2&&o.mortar_owner>=0&&o.mortar_owner<6){
     sim.m_fire=sim.m_next-Game::MORTAR_COOLDOWN;sim.m_owner=o.mortar_owner;
     sim.m_x=o.mortar_x;sim.m_y=o.mortar_y;
   }
   for(int j=0;j<6;++j){
     const auto& v=o.units[j];auto& b=sim.units[j];
     b=Unit{};b.slot=j;b.team=v.team;
     b.alive=v.alive&&v.visible;
     if(!b.alive){b.respawn_t=INPUT_DELAY+2;b.hp=0;continue;}
     b.lo={v.body,v.main_w,v.sub_w,v.move_s,v.def_s,v.ult_s,true};
     b.radius=unitrad(v.body);b.base_speed=body_base_speed(v.body);
     b.x=v.x;b.y=v.y;b.dir=v.dir;b.hp=v.hp;b.max_hp=v.max_hp;
     b.shield=v.shield;b.shield_t=v.shield_t;b.invuln_t=v.invuln_t;
     b.deflect_dir=v.deflect_dir;b.deflect_t=v.deflect_t;
     b.unstop_t=v.unstop_t;b.stealth_t=v.stealth_t;b.bless_lock_t=v.bless_t;
     for(int k=0;k<4;++k)b.ult_target_cd[k]=v.ult_target_cd[k];
   }
   auto& b=sim.units[id];const auto& v=o.units[id];
   b.sp=v.sp;b.stun_t=v.stun_t;b.recovery_t=v.recovery_t;
   b.cd_gcd=v.cd_gcd;b.cd_main=v.cd_main;b.cd_sub=v.cd_sub;
   b.cd_move=v.cd_move;b.cd_skill=v.cd_skill;b.cd_def=v.cd_def;
   b.slow_t=v.slow_t;b.slow_pct=v.slow_t?30:0; // strength absent from protocol
   b.spawn_haste_t=v.spawn_haste_t;b.haste_t=v.haste_t;
   b.overload_t=v.overload_t;b.empower_blade_t=v.empower_blade_t;
   b.phantom_t=v.phantom_t;b.growth_t=v.growth_t;b.grievous_t=v.grievous_t;
   b.laser_t=v.laser_t;b.laser_dir=v.dir;
   b.dash_t=v.dash_t;
   if(v.dash_t){
     auto d=vec(P2_DASH_SPEED,v.dir);b.dash_dx=d.x;b.dash_dy=d.y;
   }
   b.double_ready_t=v.double_ready_t;b.double_fire_cd=v.double_fire_cd;
   if(v.windup_kind==WINDUP_DOUBLE_SNIPER)b.double_aim_dir=v.windup_arg0;
   else{
     b.windup_kind=v.windup_kind;b.windup_t=v.windup_t;
     b.windup_arg0=v.windup_arg0;b.windup_arg1=v.windup_arg1;
   }
   // Carry only unreported local timers inferred from the previous first
   // step. Re-anchor every public field to the current observation above.
   if(expected==o.t&&previous.alive&&previous.slot==id){
     b.boost_haste_t=previous.boost_haste_t;b.trap_haste_t=previous.trap_haste_t;
     b.dash_slow_immune_t=previous.dash_slow_immune_t;
     if(v.dash_t&&previous.dash_t==v.dash_t){
       b.dash_in_water=previous.dash_in_water;
       b.dash_water_entry_x=previous.dash_water_entry_x;b.dash_water_entry_y=previous.dash_water_entry_y;
     }
     if(v.windup_t&&previous.windup_kind==v.windup_kind)b.windup_empowered=previous.windup_empowered;
     if(v.double_fire_cd){b.double_charge_k=previous.double_charge_k;b.double_armed=previous.double_armed;}
     if(v.cd_def){
       b.shield_pending_t=previous.shield_pending_t;b.shield_pending_target=previous.shield_pending_target;
       b.deflect_delay_t=previous.deflect_delay_t;
     }
   }
   for(int k=0;k<INPUT_DELAY;k++)b.delay_q[k].action=sim.to_world_action(id,pending[k]);
   Action idle[6]{};
   for(int k=0;k<INPUT_DELAY;k++){
     sim.step(idle);
     if(!k){previous=b;previous.delay_q={};expected=o.t+1;}
   }
   return b;
 }
 // Existing battle logic expresses readiness in observation time (<=3).
 // Translate the projected timers once; never deduct the delay twice.
 static void apply(UnitObs& v,const Unit& b){
   auto timer=[](i64 n)->i64{return n>0?n+INPUT_DELAY:0;};
   v.x=b.x;v.y=b.y;v.dir=b.dir;
   v.cd_gcd=timer(b.cd_gcd);v.cd_main=timer(b.cd_main);v.cd_sub=timer(b.cd_sub);
   v.cd_move=timer(b.cd_move);v.cd_def=timer(b.cd_def);v.cd_skill=timer(b.cd_skill);
   v.stun_t=timer(b.stun_t);v.dash_t=timer(b.dash_t);v.recovery_t=timer(b.recovery_t);
   v.windup_kind=b.public_windup_kind();v.windup_t=timer(b.public_windup_t());
   v.windup_arg0=b.public_windup_dir();v.windup_arg1=b.windup_arg1;
   v.laser_t=timer(b.laser_t);v.double_fire_cd=timer(b.double_fire_cd);
   v.double_ready_t=timer(b.double_ready_t);v.overload_t=timer(b.overload_t);
   v.haste_t=timer(imax(b.haste_t,b.boost_haste_t));v.spawn_haste_t=timer(b.spawn_haste_t);
   v.slow_t=timer(imax(b.slow_t,b.blade_slow_t));v.deflect_t=timer(b.deflect_t);
   v.deflect_dir=b.deflect_dir;v.empower_blade_t=timer(b.empower_blade_t);
   v.sp=imin(v.sp,b.sp);v.shield=b.shield;v.shield_t=timer(b.shield_t);
   v.stealth_t=timer(b.stealth_t);v.invuln_t=timer(b.invuln_t);
 }
};

struct Spar {
 ForwardSelf forward;
 Agent core; Challenger foil; Duet duet;
 std::array<Track,6> easy_tracks{};

 int profile=0,sit=0,index=0,variant=0,flavor=-1;
 int boost_targets=0,delayed_moves=0;
 int adaptive_level=0,adaptive_mode=-1,loadout_reader=0;
 i64 adaptive_next=-1,owned_ticks=0;

 i64 last_use=-100,last_atk=-100,last_emit=-100,still_aim=0,boost_pick_at=-1000,last_ally_surge=-1000;
 bool last_boost=false;
 void start(int p,int seat,int idx,int var=0,int fl=-1){
  sit=seat;index=idx;variant=var;
#ifdef CROWN_RELEASE_ROSTER
  if(p>=0&&p<=CHALLENGE){
   const auto def=ROSTER[p];if(fl==-1)fl=seat?def.tune1:def.tune0;
   p=seat?def.second:def.first;
  }
#endif
  if(p>=130&&p<=137){adaptive_level=p-129;p=seat==0?LAB_FAST:LAB_INTERCEPT;if(fl==-1)fl=seat?-14:-23;}
  if(p>=138&&p<=140){loadout_reader=p-137;p=LAB_INTERCEPT;if(fl==-1)fl=-9;}
  if(p>=100&&p<130){
   const TeamDef plans[]={
     {49,9,4,-23,-14}, {49,9,14,-21,-14}, {49,9,12,-23,-16}, {49,9,71,-8,-1}, {49,70,4,-1,-21},
     {49,4,4,-21,-21}, {49,13,14,-23,-14}, {49,9,4,-8,-7}, {49,8,4,-21,-21}, {49,8,73,-24,-1},
     {49,71,71,-1,-1}, {49,9,9,-23,-23}, {49,9,9,-21,-21}, {49,70,71,-1,-1}, {49,4,8,-21,-18},
     {49,12,7,-7,-24}, {49,9,5,-21,-22}, {49,12,13,-24,-23}, {49,4,75,-14,-1}, {49,8,77,-23,-1},
     {49,16,72,-1,-1}, {49,16,14,-1,-20}, {49,12,76,-20,-1}, {49,14,16,-20,-1}, {49,72,16,-1,-1},
     {49,13,16,-19,-1}, {49,7,72,-15,-1}, {49,14,7,-19,-15}, {49,12,5,-21,-22}, {49,73,9,-1,-19}
   };
   if(p-100<(int)(sizeof(plans)/sizeof(plans[0]))){
    auto d=plans[p-100];if(fl==-1)fl=seat?d.tune1:d.tune0;p=seat?d.second:d.first;
   }
  }
  profile=p;flavor=fl;
  if(p>=DUET_CARRY){duet.mode=(p-DUET_CARRY)%4;duet.paired_fire=p>=DUET_CARRY+4;}
  core.fresh(mode_of(p,seat),seat,0,tune_of(p,seat,flavor));
 }
 Action simple(const Terrain& T,const Live& f){
  auto& o=f.o; const UnitObs& u=o.units[index];const auto& v=o.units[index^1];
  const bool baseOpt=profile==BASE&&flavor<=-2;
  if(baseOpt)update_tracks(easy_tracks,o);
  if(!u.alive||u.recovery_t>3||u.dash_t>3||u.stun_t>3)return {};
  Pos p=pos(u),k={o.public_crown_x,o.public_crown_y},goal=k;
  int best=-1;i64 dist=195000,selected=-190000;
  for(const auto& e:o.units)if(e.team!=u.team&&e.alive&&e.visible&&!T.own_pod(e)) {
   i64 d=mag(pos(e)-p);
   auto score=-d+(e.vis_slot==o.public_crown_holder?17000:0)-(T.cover(p,pos(e),350,true)?16000:0);
   if(score>selected){best=e.vis_slot;dist=d;selected=score;}
  }
  const UnitObs* e=best>=0?&o.units[best]:nullptr;
  bool carry=o.public_crown_holder==index,allyOwn=o.public_crown_holder==(index^1);
  auto r=unitrad(u.body); auto core_angle=e?hd(pos(*e)-p):u.dir;
  if(T.own_pod(u))e=nullptr;
  auto lead=[&](int w,i64 ms=0)->i64{
   if(!e||!baseOpt)return core_angle;
   auto tp=project(T,*e,easy_tracks[e->vis_slot], w==WEP_ENERGY?imin(11,4+dist/2500):w==WEP_SNIPER?imin(12,2+dist/5850+ms):4);
   return hd(tp-p);
  };
  if(u.laser_t>0)return e?act(ACT_ULT,core_angle):Action{};
  if(u.windup_t>0){
   if(u.windup_kind==1||u.windup_kind==2||u.windup_kind==3||u.windup_kind==4||u.windup_kind==9){
    if(e)return act((u.windup_kind==2||u.windup_kind==4)?ACT_SECONDARY:ACT_PRIMARY,lead(u.windup_kind<3?WEP_BLADE:WEP_SNIPER,u.windup_t),u.windup_kind>=3&&dist<13000?1:0);
   }
   return {};
  }
  if(e&&f.o.mortar_state==2&&profile!=ROOKIE&&mag2(p-Pos{o.mortar_x,o.mortar_y})<26400LL*26400)
   goal=p+vec(13000,hd(p-Pos{o.mortar_x,o.mortar_y}));
  else if(allyOwn&&v.alive&&e)
   goal=towards(pos(v),pos(*e),4200);
  else if(carry&&e&&dist<24000&&profile!=ROOKIE){
   goal=p+vec(17500,hd(p-pos(*e)));
  }
  if(baseOpt&&!T.own_pod(u)&&o.t>=last_use+4&&u.cd_def<=3&&u.def_s==DEF_DEFLECT){
   for(auto& z:o.projs)if(z.team!=u.team&&z.kind!=3&&(z.kind!=0||u.hp<6100)){
    Pos m{z.x,z.y},vv{z.vx,z.vy};i64 rr=r+z.radius+300;
    if(mag2(p-m)<14000LL*14000&&dline2(m,m+vv*7,p)<rr*rr&&!T.cover(m,p,z.radius,true)){
     last_use=o.t;return act(ACT_DEF_SKILL,hd(m-p));
    }
   }
  }
  if(e && o.t>=last_use+4){
   if(u.cd_def<=3&&u.hp*2<u.max_hp){
    last_use=o.t;return act(ACT_DEF_SKILL,u.def_s==DEF_DEFLECT?core_angle:u.vis_slot);
   }
   if(u.sp>=T.cfg.sp_max&&dist<65000 && o.t>=last_atk+8){
    if(u.ult_s==ULT_LASER&&dist>15000){last_atk=o.t;return act(ACT_ULT,core_angle);}
    if(u.ult_s==ULT_DEATH&&e->ult_target_cd[ULT_DEATH]<=3&&dist<66000){last_atk=o.t;return act(ACT_ULT,best);}
    if(u.ult_s==ULT_BLESS&&u.ult_target_cd[ULT_BLESS]<=3&&(u.hp*2<u.max_hp||(allyOwn&&v.hp*2<v.max_hp))){last_atk=o.t;return act(ACT_ULT,allyOwn&&v.alive&&v.hp*2<v.max_hp&&v.ult_target_cd[ULT_BLESS]<=3&&mag(pos(v)-p)<58000?index^1:index);}
   }
   if(profile!=ROOKIE&&u.cd_skill<=3&&dist<(u.main_w==WEP_BLADE?9700:36000)&&u.main_w!=WEP_STAFF&&u.cd_gcd<=3){
     last_use=o.t;return act(ACT_SKILL);
   }
  }
  if(o.t>=last_atk+(profile==ROOKIE?13:5)&&u.cd_gcd<=3){
   for(int k0=0;k0<2;++k0){
    int w=k0?u.sub_w:u.main_w;
    if((k0?u.cd_sub:u.cd_main)>3)continue;
    if(w==WEP_STAFF){
     if(u.hp+1300<u.max_hp){last_atk=o.t;return act(k0?ACT_SECONDARY:ACT_PRIMARY,index);}
     if(v.alive&&v.hp+1500<v.max_hp&&mag2(pos(v)-p)<36500LL*36500){last_atk=o.t;return act(k0?ACT_SECONDARY:ACT_PRIMARY,index^1);}
    }else if(e&&(w==WEP_BLADE||e->deflect_t<=3)&&!T.cover(p,pos(*e),w==WEP_ENERGY?530:370,true)&&dist<(w==WEP_BLADE?6600:w==WEP_ENERGY?36000:69000)){
      last_atk=o.t;return act(k0?ACT_SECONDARY:ACT_PRIMARY,lead(w,5));}
   }
  }
  if(e&&!carry&&o.t>165&&u.main_w!=WEP_BLADE&&u.main_w!=WEP_STAFF && dist<12000)goal=p+vec(13000,core_angle+180000);
  if(baseOpt&&!T.own_pod(u)&&(!e||dist>10900||u.hp<4200)){
   for(auto& z:o.projs)if(z.team!=u.team&&z.kind!=3&&((z.kind!=0||carry)||u.hp<5800)){
    Pos m{z.x,z.y},vv{z.vx,z.vy};i64 rr=r+z.radius+160;
    if(mag2(p-m)<13000LL*13000&&dline2(m,m+vv*6,p)<rr*rr&&!T.cover(m,p,z.radius,true)){
     auto th=hd(vv);auto d=dot(p-m,vec(900,th+90000));auto gd=th+(d>0?90000:-90000);
     if(!T.clear(p,p+vec(3400,gd),r))gd+=180000;
     goal=p+vec(5400,gd);break;
    }
   }
  }
  if(profile!=ROOKIE&&!e&&f.boost&&mag2(p-Pos{f.boost_x,f.boost_y})<22500LL*22500)
   goal={f.boost_x,f.boost_y};
  if(T.own_pod(u))goal=k;
  auto q=T.safe_goal(p,goal,r);
  if(mag2(q-p)<(carry?2100LL*2100:550LL*550))return {};
  auto h=T.hex_heading(p,q,r,sit?-1:1);
  if(!T.clear(p,p+vec(1400,h),r))
   for(i64 off:{16000LL,-16000LL,35000LL,-35000LL,65000LL,-65000LL,90000LL,-90000LL})if(T.clear(p,p+vec(1750,h+off),r)){h+=off;break;}
  if(u.move_s!=MOVE_STEALTH&&u.cd_move<=3&&o.t>=last_use+4&&mag2(q-p)>19000LL*19000
    &&(profile!=ROOKIE||!e)&&(!T.own_pod(u)||u.spawn_haste_t<=3)){
   if(u.move_s==MOVE_HASTE || T.clear(p,p+vec(6600,h),r)){
     last_use=o.t;return act(ACT_MOVE_SKILL,h);
   }
  }
  return act(ACT_MOVE,norm_mdeg(h),1000);
 }
 Action standard(const Terrain& T,const Live& f,Pos pilot,const Obs& seen){
  if(profile>=DUET_CARRY)return duet.run(T,f,pilot);
  if(profile<=BASE||profile==LAB_SIMPLE)return simple(T,f);
  if(profile==LAB_RANGE||profile==LAB_COURIER||profile==LAB_HUNT)
    return foil.step(T,f.o,profile==LAB_COURIER,profile==LAB_HUNT?2:0);
  if(loadout_reader){
   // Full finalized kits are public before game. Choose one arena-wide
   // policy preference from weapon classes, not opponents or absolute seat.
   int blades=0,snipers=0,energy=0,fast=0;
   for(int j=0;j<6;++j)if(j/2!=index/2){
    const auto& x=f.o.units[j];
    blades+=x.main_w==WEP_BLADE; snipers+=x.main_w==WEP_SNIPER;
    energy+=x.main_w==WEP_ENERGY; fast+=x.move_s==MOVE_HASTE;
   }
   if(!snipers || (loadout_reader==3&&energy>=2&&fast>=2)){
    if(loadout_reader==2){
     core.tune|=sit?SEEK_BOOST|BOOST_SMART:SCORE_PHASE;
    }else{
     core.tune|=sit?SEEK_BOOST|BOOST_SMART|SCORE_PHASE:PRESS_SPLIT|VERDICT_RESPONSE;
    }
   }else if(loadout_reader==3&&blades>=3&&!sit){
    core.tune|=CLEAN_BLADE;
   }
   loadout_reader=0;
  }
  if(last_boost&&!f.boost&&f.boost_timer>=570){
   const auto& u=f.o.units[index];const auto& a=f.o.units[index^1];
   auto d=mag(pos(u)-Pos{f.boost_x,f.boost_y}),d2=mag(pos(a)-Pos{f.boost_x,f.boost_y});
   if(d<unitrad(u.body)+2600)core.inferred_speed_boost_end=f.o.t+120;
   else if(a.alive&&d2<unitrad(a.body)+2600)core.inferred_speed_boost_end=f.o.t+60;
  }
  last_boost=f.boost;
  core.boost_active=f.boost;core.boost_pos={f.boost_x,f.boost_y};core.boost_timer=f.boost_timer;
  if(adaptive_level) {
   const auto& o=f.o;const auto& u=o.units[index];const auto& ally=o.units[index^1];
   const auto here=pos(u),C=Pos{o.public_crown_x,o.public_crown_y};
   if(o.public_crown_holder>=0&&o.units[o.public_crown_holder].team==u.team)++owned_ticks;else owned_ticks=0;
   if(u.alive&&adaptive_next<=o.t && u.windup_t<=INPUT_DELAY && u.laser_t<=INPUT_DELAY){
    const bool carrier=o.public_crown_holder==index,guard=o.public_crown_holder==(index^1);
    i64 nearest=99999;int e=0,closeblade=0;
    for(auto v:o.units)if(v.alive&&v.visible&&v.team!=u.team&&!T.own_pod(v)){
      const auto d=mag(pos(v)-here);nearest=imin(nearest,d);
      if(d<14500)++e;
      if(d<21000&&v.main_w==WEP_BLADE)++closeblade;
    }
    i64 delta=o.crown_scores[u.team]-imax(o.crown_scores[(u.team+1)%3],o.crown_scores[(u.team+2)%3]);
    int want=sit?INTERCEPT:FAST;
    if(u.main_w==WEP_BLADE && o.t>155 && nearest<16200&& !guard &&
       ((adaptive_level&1)||o.public_crown_holder>=0))want=PINCH;
    if(carrier&& (adaptive_level&2 || owned_ticks>20)&&
       (u.hp+u.shield<6200||e>1||delta>=11))want=KEEP;
    if(guard&&(adaptive_level&4 || owned_ticks>80)&&nearest>6800)want=ADAPT;
    if(!carrier&&!guard && o.public_crown_holder>=0 && nearest>12700)want=INTERCEPT;
    if(o.left<330 && !carrier && delta<-18 && e>0 && u.main_w==WEP_BLADE && (adaptive_level&2))want=PINCH;
    if(o.t<140&&u.hp>0 && !carrier)want=sit?ADAPT:FAST;
    if(adaptive_level==8 && !carrier && u.main_w==WEP_SNIPER)want=INTERCEPT;
    if(want!=adaptive_mode){
      adaptive_mode=want;
      core.mode=want;
      // Budgeted switch: keep observed opponent velocities and our queued
      // actions; only strategy preferences reset. No private intents.
      core.last_flee=-100;
      core.hold_anchor_until=-1;
      core.motion_tick=-20;
      adaptive_next=o.t+(nearest<15000?23:16);
    }else adaptive_next=o.t+11;
   }
  }
  core.launch=pilot;
  if constexpr(CROWN_PROFILE>=4){
    // Choose targets and routes in observation space. Evaluate muzzle and
    // cooldowns at execution. Preserve observed windups for command steering.
    Obs view=seen;
    auto& me=view.units[index];const auto& future=f.o.units[index];
    me.cd_main=future.cd_main;me.cd_sub=future.cd_sub;me.cd_gcd=future.cd_gcd;
    me.cd_skill=future.cd_skill;me.cd_move=future.cd_move;me.cd_def=future.cd_def;
    me.stun_t=future.stun_t;me.dash_t=future.dash_t;me.recovery_t=future.recovery_t;
    me.sp=future.sp;
    return outward(core.step(T,view,seen));
  }
  return outward(core.step(T,f.o,seen));
 }
 std::array<Track,6> huntTrack{};
 i64 committed=-100;
 Action contest(const Terrain& T,const Live& f,Pos p,Action a){
   const auto& o=f.o;const auto& u=o.units[index];const auto& mate=o.units[index^1];
   int holder=o.public_crown_holder;
   if(holder<0||holder>=6||!o.units[holder].visible||u.stealth_t&&u.hp<3000)return a;
   const i64 rad=unitrad(u.body);
   auto go=[&](Pos dest){
     i64 yaw=T.heading(p,T.safe_goal(p,dest,rad),rad);
     if(T.clear(p,p+vec(body_base_speed(u.body)*2,yaw),rad))return act(ACT_MOVE,yaw,1000);
     return a;
   };
   int j=-1,n=0; i64 near=200000;
   for(auto& v:o.units)if(v.alive&&v.visible&&v.team!=u.team&&!T.own_pod(v)){
      i64 d=mag(pos(v)-p);if(d<26500)++n;
      if(d<near){near=d;j=v.vis_slot;}
   }
   if(j<0)return a;
   const auto& target=o.units[holder];
   const Pos mark=pos(target),lead=project(T,target,huntTrack[holder],25);
   const i64 d=mag(mark-p);
   if(u.windup_t||u.laser_t||u.double_fire_cd){
      if(target.team!=u.team&&u.ult_s==ULT_LASER&&(u.laser_t||u.windup_kind==6)&&d<135000)
         return act(ACT_ULT,hd(project(T,target,huntTrack[holder],u.laser_t?4:15)-p));
      return a;
   }
   if(u.recovery_t>0||u.dash_t||a.kind==ACT_DEF_SKILL||o.t<committed+4)return a;
   if(holder==index){
      // A beam can pivot during windup. Keep a wider safety margin before
      // committing to melee recovery, and move across the firing line.
      for(const auto& v:o.units)if(v.visible&&v.alive&&v.team!=u.team&&
         (v.laser_t>3||(v.windup_kind==6&&v.windup_t>0&&v.windup_t<14))){
         const i64 yaw=v.laser_t?v.dir:v.windup_arg0;
         const Pos vdir=vec(10000,yaw),side=vec(10000,yaw+90000);
         const i64 ahead=dot(p-pos(v),vdir)/10000,lateral=dot(p-pos(v),side)/10000;
         if(ahead<=0||ahead>141000||iabs(lateral)>rad+9200)continue;
         for(int sign:{1,-1}){
            const i64 dir=norm_mdeg(yaw+sign*(lateral<0?-80000:80000));
            if(T.clear(p,p+vec(4600,dir),rad))return act(ACT_MOVE,dir,1000);
         }
      }
      for(const auto& b:o.projs)if(b.team!=u.team&&(b.kind==0||b.kind==4)){
         const Pos axis{b.vx,b.vy},relative=p-pos(b);
         i64 vv=mag2(axis),eta=vv?dot(relative,axis)/vv:0;
         if(eta<3||eta>11||T.cover(pos(b),p,b.radius,true))continue;
         i64 side=relative.y*b.vx-relative.x*b.vy;
         if(iabs(side)>(rad+b.radius+350)*isqrt(vv))continue;
         for(int sign:{1,-1}){
            const i64 dir=norm_mdeg(hd(axis)+sign*(side<0?-90000:90000));
            if(T.clear(p,p+vec(3400,dir),rad))return act(ACT_MOVE,dir,1000);
         }
      }
      const auto& e=o.units[j];const Pos enemy=pos(e);
      const bool duel=n==1&&near<24500&&u.hp+u.shield>u.max_hp*55/100&&
          (e.hp+e.shield<(u.hp+u.shield)*13/10||e.stun_t>5)&&e.invuln_t<=3&&
          !(o.left<150&&o.crown_scores[u.team]>imax(o.crown_scores[(u.team+1)%3],o.crown_scores[(u.team+2)%3]));
      if(a.kind!=ACT_MOVE&&a.kind!=ACT_NONE)return a;
      if(duel&&u.main_w==WEP_BLADE&&near>6100)return go(project(T,e,huntTrack[j],7));
      // Counterattack a lone pursuer on cooldown windows; never turn a
      // retreat into a stationary sniper charge under crossfire.
      if(near<28500&&u.cd_gcd<=3&&(duel||near<6700)&&e.invuln_t<=3){
         for(int k:{0,1}){
            if((k?u.cd_sub:u.cd_main)>3)continue;
            int w=k?u.sub_w:u.main_w;
            Pos q=project(T,e,huntTrack[j],w==WEP_BLADE?6:3+near/2000);
            if((w==WEP_BLADE&&mag(q-p)<5400+rad+unitrad(e.body))||
               (w==WEP_ENERGY&&e.deflect_t<=3&&!T.cover(p,q,500,true))){
               return act(k?ACT_SECONDARY:ACT_PRIMARY,hd(q-p),0);
            }
         }
      }
      if(a.kind!=ACT_MOVE||u.shield>0||near>35000)return a;
      // Rear cone is +/-60 degrees about the incoming direction. Weave
      // across the nearest firing line instead of showing our back.
      const i64 away=hd(p-enemy);
      if(iabs(angle_diff_mdeg(away,a.arg0))>61000)return a;
      i64 best=-100000000;Action result=a;
      for(int turn:{67000,-67000,82000,-82000,97000,-97000}){
        i64 yaw=norm_mdeg(away+turn);Pos q=p+vec(4700,yaw);
        if(!T.clear(p,q,rad))continue;
        i64 score= -iabs(angle_diff_mdeg(a.arg0,yaw))/15;
        for(auto& v:o.units)if(v.alive&&v.visible&&v.team!=u.team&&mag(pos(v)-p)<37000){
           score+=mag(q-pos(v))-mag(p-pos(v));
           if(iabs(angle_diff_mdeg(hd(q-pos(v)),yaw))<=60000)score-=7200;
        }
        if(mate.alive)score-=mag(q-pos(mate))/6;
        if(score>best){best=score;result=act(ACT_MOVE,yaw,1000);}
      }
      return result;
   }
   if(target.team==u.team||target.invuln_t>5||T.own_pod(target))return a;
   const auto& L=T.cfg.lake;const Pos gun{L.mx,L.my};
   const i64 gunDist=mag(gun-p);
   const Pos landing{o.mortar_x,o.mortar_y};
   const i64 impact=o.mortar_cd-500+L.mortar_impact_delay();
   bool shell=o.mortar_state==2&&mag(mark-landing)<25000&&impact>=0;
   if(u.sp>=10000&&u.hp>2500&&target.ult_target_cd[u.ult_s]<=3){
      if(u.ult_s==ULT_PHANTOM&&d<56500&&(!shell||impact<=28||mag(lead-landing)>21000)
         &&(!shell||impact>12||mag(mark-landing)>17500)){
          return act(ACT_ULT,holder);
      }
      if(u.ult_s==ULT_LASER&&d>11000&&d<118000&&(near>9500||target.stun_t>5)){
          return act(ACT_ULT,hd(lead-p));
      }
      if(u.ult_s==ULT_DEATH&&d<75500&&(target.move_s!=MOVE_STEALTH||target.hp<5000)){
          return act(ACT_ULT,holder);
      }
   }
   if(L.mortar&&o.mortar_hp>0&&!o.mortar_state&&o.mortar_cd<=3&&gunDist<4900&&d>28000){
      Pos cut=project(T,target,huntTrack[holder],L.mortar_impact_delay());
      if(mag(cut-p)>26000&&(!mate.alive||mag(pos(mate)-cut)>21500)){
         return Action{9,2,cut.x,cut.y};
      }
   }
   if(near<10500||d<19000||a.kind==9||a.kind==10||a.kind==ACT_MOVE_SKILL||a.kind==ACT_ULT)return a;
   if(sit&&L.mortar&&o.mortar_hp>0&&!o.mortar_state&&o.mortar_cd<45&&gunDist<32000&&d>37000&&gunDist<d*2/3)
      return go(gun);
   Pos boost{f.boost_x,f.boost_y};
   if(f.boost&&mag(boost-p)<26500&&mag(boost-p)+mag(boost-lead)<d+9500&&
      (!mate.alive||mag(pos(mate)-boost)>mag(boost-p)+1200))return go(boost);
   // Do not stop to duel a third party while the holder is scoring in a corner.
   if(d>38000&&near>15500&&(j!=holder||a.kind==ACT_MOVE||!a.kind)){
      if(j!=holder&&o.units[j].hp<2100&&near<22500)return a;
      if(j==holder&&u.main_w==WEP_SNIPER&&d<75000)return a;
      Pos flank=lead+vec(8800,hd(lead-p)+(sit?85000:-85000));
      return go(T.legal(flank,rad)&&T.clear(lead,flank,rad)?flank:lead);
   }
   return a;
 }
 std::array<Action,INPUT_DELAY> pending{};
 i64 prev_dist=1000000;
 int blocked=0;
 // Tactical suggestions may steer free movement, never cancel a selected
 // attack, skill, channel or charge. Urgent projectile evasion runs separately.
 Action arbitrate(const Terrain& T,const Obs& o,Pos origin,Action base,Action suggestion)const{
   const auto& me=o.units[index];
   if(base.kind!=ACT_NONE&&base.kind!=ACT_MOVE)return base;
   if(me.windup_t||me.laser_t||me.double_fire_cd)return base;
   if(base.kind!=ACT_MOVE||suggestion.kind==ACT_NONE)return suggestion;
   const bool ranged=me.main_w==WEP_ENERGY||me.main_w==WEP_SNIPER;
   if(!ranged)return suggestion;
   Pos desired=origin+vec(4000,base.arg0);
   Pos other=suggestion.kind==ACT_MOVE?origin+vec(4000,suggestion.arg0):origin;
   for(auto& e:o.units){
     if(!e.visible||!e.alive||me.team==e.team||T.own_pod(e))continue;
     const Pos enemy=pos(e);
     const i64 d=mag(enemy-origin);
     if((e.main_w==WEP_BLADE||e.sub_w==WEP_BLADE)&&d<27000){
       // Do not trade a retreat for a stationary cast or a turn into melee.
       if(mag(desired-enemy)>d+300&&mag(other-enemy)<d+200)return base;
       if(mag(other-enemy)<11500&&mag(other-enemy)+500<mag(desired-enemy))return base;
     }
     if(suggestion.kind==ACT_MOVE&&d<(me.main_w==WEP_SNIPER?75000:44000)&&
        !T.cover(desired,enemy,500,true)&&T.cover(other,enemy,500,true))return base;
   }
   return suggestion;
 }
// This layer only changes the Crown melee and sniper teams. All origins
// are at execution time. Enemy tracks are anchored at the observation tick.
Action evade_energy(const Terrain& T,const Obs& o,Action a)const{
 const auto& me=o.units[index];const auto p=pos(me);
 if((a.kind!=ACT_MOVE&&a.kind!=ACT_NONE)||me.invuln_t>8)return a;
 const i64 r=unitrad(me.body);
 const i64 speed=body_base_speed(me.body)*(me.haste_t||me.spawn_haste_t?150:100)/100
      *(me.slow_t?70:100)/100/(me.deflect_t?2:1);
 const Pos step=a.kind==ACT_MOVE?vec(speed,a.arg0):Pos{};
 // Continuous relative segment prevents fast projectiles skipping a sample.
 auto margin=[&](const ProjObs& b,Pos v){
   Pos q=pos(b)+Pos{b.vx,b.vy}*INPUT_DELAY-p;
   Pos dv=Pos{b.vx,b.vy}-v;
   return isqrt(dline2(q,q+dv*10,{}))-r-b.radius;
 };
 const ProjObs* danger=nullptr; i64 worst=180;
 for(auto& b:o.projs){
   if(b.team==me.team||(b.kind!=0&&b.kind!=PROJ_OVERLOADED_ENERGY)||mag(pos(b)-p)>39500)continue;
   auto h=margin(b,step);
   if(h<worst&&!T.cover(pos(b),p,b.radius,true)){danger=&b;worst=h;}
 }
 if(!danger)return a;
 const auto axis=hd(Pos{danger->vx,danger->vy});
 i64 top=-99999999;Action result=a;
 for(int turn:{45000,-45000,65000,-65000,90000,-90000,115000,-115000}){
   auto yaw=norm_mdeg(axis+turn);auto v=vec(speed,yaw);
   if(!T.clear(p,p+v*5,r))continue;
   i64 gap=margin(*danger,v);
   if(gap<=worst+80)continue;
   for(auto& b:o.projs)if(&b!=danger&&b.team!=me.team&&(b.kind==0||b.kind==4)&&mag(pos(b)-p)<39500)
     gap=imin(gap,margin(b,v));
   if(gap<=worst)continue;
   i64 value=imin(gap,550)*8+(gap>=100?8000:0)+dot(step,v)/imax(1,speed)*3;
   if(me.main_w==WEP_SNIPER)for(auto& e:o.units)
     if(e.alive&&e.visible&&e.team!=me.team&&e.main_w==WEP_BLADE&&mag(pos(e)-p)<26000)
       value+=mag(pos(e)-p-v*4)-mag(pos(e)-p);
   if(value>top){top=value;result=act(ACT_MOVE,yaw,1000);}
 }
 return result;
}

Action pair_action(const Terrain& T,const Live& f,Action base,Action choice)const{
 const auto& o=f.o;const auto& me=o.units[index];const auto& mate=o.units[index^1];
 const auto p=pos(me);const auto r=unitrad(me.body);
 const bool rear=me.main_w==WEP_SNIPER;
 const bool together=mate.alive&&!T.own_pod(mate);
 const bool carry=o.public_crown_holder==index;
 const bool pickup=o.public_crown_holder<0&&mag(p-Pos{o.public_crown_x,o.public_crown_y})<6500;
 const Pos ally=together?project(T,mate,huntTrack[index^1],6):p;
 const UnitObs *threat=nullptr,*engaged=nullptr;
 i64 nearest=999999,duel=21000;
 for(const auto& e:o.units){
   if(e.team==me.team||!e.alive||!e.visible||T.own_pod(e))continue;
   i64 d=mag(pos(e)-p);
   if((e.main_w==WEP_BLADE||e.sub_w==WEP_BLADE)&&d<nearest){nearest=d;threat=&e;}
   auto dist=mag(pos(e)-(rear?ally:p));
   if(dist<duel){duel=dist;engaged=&e;}
 }
 const bool fleeing=rear&&threat&&nearest<(together?15000:27000);
 if(!carry&&!fleeing&&o.public_crown_holder<0&&mag(p-Pos{o.public_crown_x,o.public_crown_y})<20000)return choice;
 const bool soloRoute=rear&&!mate.alive&&!carry&&!fleeing;
 if(choice.kind!=ACT_MOVE&&choice.kind!=ACT_NONE){
   // Do not start a long charge under a blade. A shot already charging,
   // healing, defensive casts and an available melee counter are preserved.
   if(choice.kind!=ACT_PRIMARY||!fleeing||nearest>15500)return choice;
 }
 if(pickup&&!fleeing)return choice;
 const bool free=base.kind==ACT_NONE||base.kind==ACT_MOVE;
 if(!free&&!fleeing)return choice;
 const Pos fight=engaged?project(T,*engaged,huntTrack[engaged->vis_slot],7):ally;
 Pos target=p;
 bool objective=false;
 if(soloRoute){
   const auto& lake=T.cfg.lake;
   Pos gun{lake.mx,lake.my},boost{f.boost_x,f.boost_y};
   i64 best=999999;
   auto consider=[&](Pos q,i64 ready){
     i64 d=mag(p-q);
     if(d>62000||ready>d/750+10||d>=best)return;
     for(const auto& e:o.units)if(e.visible&&e.alive&&e.team!=me.team&&
       (e.main_w==WEP_BLADE||e.sub_w==WEP_BLADE)&&
       (mag(pos(e)-q)<20000||dline2(p,q,pos(e))<14500LL*14500))return;
     best=d;target=q;objective=true;
   };
   if(T.cfg.crown_boost_enabled)consider(boost,f.boost?0:f.boost_timer);
   if(lake.mortar&&o.mortar_hp>0&&!o.mortar_state)consider(gun,o.mortar_cd);
   if(objective&&mag(p-target)<(mag(target-gun)<1000?4300:1000)){
     if(mag(target-gun)<1000&&o.mortar_cd<=3&&o.t>=core.last_mortar+5){
       const int h=o.public_crown_holder;
       Pos mark{o.public_crown_x,o.public_crown_y};
       if(h>=0&&h<6&&o.units[h].visible)mark=project(T,o.units[h],huntTrack[h],lake.mortar_impact_delay());
       if(mag(p-mark)>29500)return Action{9,2,mark.x,mark.y};
     }
     return {};
   }
 }
 if(!rear){
   if(!together||carry||duel<9800||!engaged)return choice;
   if(o.public_crown_holder<0&&mag(p-Pos{o.public_crown_x,o.public_crown_y})<33000)return choice;
   if(o.public_crown_holder==engaged->vis_slot&&duel<16500)return choice;
   if(mag(ally-p)<51500&&!T.cover(ally,fight,400,true))return choice;
   target=ally;
 }else if(fleeing)target=p+vec(15500,hd(p-pos(*threat)));
 else if(together&&!carry){
   if(!engaged&&mag(ally-p)<43000)return choice;
   if(engaged&&mag(fight-p)<48000&&!T.cover(p,fight,400,true)&&nearest>22000)return choice;
   target=engaged?fight:ally;
 }else if(!objective)return choice;

 // Evaluate a short walking prefix, including the original move. The two
 // seats score the same firing lane from opposite ends.
 const auto bearing=T.heading(p,T.safe_goal(p,target,r),r);
 i64 best=-99999999;Action result=choice;
 const auto speed=body_base_speed(me.body)*(me.haste_t||me.spawn_haste_t?3:2)/2;
 auto evaluate=[&](i64 yaw,bool original,bool dash){
   const Pos v=vec(dash?P2_DASH_SPEED:speed,yaw);
   Pos end=p+v*(dash?3:8);
   if(!T.clear(p,end,r))return;
   i64 score=original?1300:0;
   if(dash)score-=4800;
   for(int tick:{4,8}){
     Pos q=p+v*(dash?3:tick);
     i64 distance=mag(q-target);
     if(fleeing||objective)score-=distance;
     else{
       const i64 sep=mag(q-ally);
       score-=imax(0,sep-35500)*2+imax(0,16500-sep);
       const Pos muzzle=rear?q:ally, mark=engaged?fight:(rear?ally:q);
       if(!T.cover(muzzle,mark,400,true)&&mag(muzzle-mark)<64000)score+=9500;
       if(!rear&&!T.cover(ally,q,400,true))score+=2400;
       if(!rear)score-=imax(0,mag(q-fight)-12500);
       if(rear&&engaged)score-=iabs(distance-35500)/3;
     }
     for(auto& e:o.units)if(e.team!=me.team&&e.visible&&e.alive&&!T.own_pod(e)){
       if(!rear||(e.main_w!=WEP_BLADE&&e.sub_w!=WEP_BLADE))continue;
       auto z=project(T,e,huntTrack[e.vis_slot],INPUT_DELAY+tick);
       auto d=mag(q-z);
       score-=imax(0,(together?20500:29500)-d)*2+imax(0,11000-d)*4;
     }
   }
   if(!fleeing&&mag(p-target)>34000)score-=mag(end-p-vec(5500,bearing));
   if(score>best){best=score;result=dash?act(ACT_MOVE_SKILL,yaw):act(ACT_MOVE,yaw,1000);}
 };
 if(choice.kind==ACT_MOVE)evaluate(choice.arg0,true,false);
 for(int offset:{0,30000,-30000,60000,-60000,90000,-90000,135000,-135000,180000}){
   evaluate(norm_mdeg(bearing+offset),false,false);
   if(fleeing&&nearest<13500&&me.move_s==MOVE_DASH&&me.cd_move<=3)
     evaluate(norm_mdeg(bearing+offset),false,true);
 }
 return result;
}

 Action step(const Terrain& T,const Live& live){
  Live planned;
  if constexpr(CROWN_PROFILE>=4){
    planned=live;
    auto& self=planned.o.units[index];
    if(!self.alive){forward.reset();pending={};}
    else {
      if(forward.expected!=live.o.t)pending={};
      Unit future=forward.project_self(T,live,pending);
      if(future.alive)ForwardSelf::apply(self,future);
    }
  }
  const Live& f=CROWN_PROFILE>=4?planned:live;
  const auto& o=f.o; const auto& u=o.units[index];
  const Pos p=pos(u), drop{o.public_crown_x,o.public_crown_y};
  const i64 rad=unitrad(u.body),d=mag(drop-p);
  const i64 speed=body_base_speed(u.body)*(u.haste_t>3?3:2)/2;
  if(!u.alive){pending={};blocked=0;}
  Pos predicted=p;
  if constexpr(CROWN_PROFILE<4)for(const auto& action:pending)if(action.kind==ACT_MOVE){
    const Pos next=predicted+vec(speed,action.arg0);
    if(T.clear(predicted,next,rad))predicted=next;
  }
  if(CROWN_PROFILE>=4)update_tracks(huntTrack,live.o);
  const auto wake=core.wake_skill, wait=core.wait_until, atk=core.last_self_attack;
  const auto mortar=core.last_mortar;
  const auto supports=core.support_actions, defences=core.verdict_defenses;
  const Action base=standard(T,f,predicted,live.o);
  Action choice=base;
  const bool loose=o.public_crown_holder<0;
  blocked=loose && d<9000 && d>=prev_dist-70 && u.alive?blocked+1:0;
  prev_dist=d;
  if(u.alive && u.stun_t<=3 && u.recovery_t<=3 && u.dash_t<=3 && u.laser_t<=3 && !T.own_pod(u)){
    const bool blast=o.mortar_state==2 && mag(p-Pos{o.mortar_x,o.mortar_y})<25500 && o.mortar_cd-500+T.cfg.lake.mortar_impact_delay()<34;
    if(CROWN_PROFILE>=4&&!blast&&(base.kind==ACT_MOVE||base.kind==ACT_NONE))
      choice=arbitrate(T,o,predicted,base,contest(T,f,predicted,base));
    if(loose && d<7200 && !blast && (d>rad+500||blocked>6)){
      const i64 dir=hd(drop-predicted);
      if(mag(drop-predicted)<=rad+350 && blocked<=6)choice={};
      else if(T.clear(predicted,drop,rad)&&blocked<9)choice=act(ACT_MOVE,dir,1000);
      else{
        const i64 base=T.heading(predicted,drop,rad);
        for(int offset:{0,42000,-42000,80000,-80000,120000,-120000}){
          const i64 angle=base+offset*(sit?-1:1);
          if(blocked>=9&&!offset)continue;
          if(T.clear(predicted,predicted+vec(speed*2,angle),rad)){
             choice=act(ACT_MOVE,norm_mdeg(angle),1000);break;
          }
        }
      }
    }
    if(CROWN_PROFILE>=4&&loose)choice=arbitrate(T,o,predicted,base,choice);
    if constexpr(CROWN_PROFILE==4||CROWN_PROFILE==5){
      if(!blast&&!u.windup_t&&!u.laser_t&&!u.double_fire_cd){
        if constexpr(CROWN_PROFILE==5)choice=pair_action(T,f,base,choice);
        choice=evade_energy(T,o,choice);
      }
    }
    if(CROWN_PROFILE>=1 && !blast){
      auto dodge=s2_evade::sniper(u,o.projs,u.body,u.move_s,u.def_s,predicted.x,predicted.y,index,
        [&](i64 x,i64 y,bool){return T.clear(predicted,{x,y},rad);},
        [&](const ProjObs& b,i64 x,i64 y){return !T.cover({b.x,b.y},{x,y},b.radius,true);},CROWN_PROFILE>=4?16:CROWN_PROFILE>=2?10:7);
      if(!dodge.kind)dodge=s2_evade::telegraph(o.units,index,CROWN_PROFILE>=4?3:CROWN_PROFILE>=2?2:1,
        u.body,u.move_s,predicted.x,predicted.y,
        [&](i64 x,i64 y,bool){return T.clear(predicted,{x,y},rad);},
        [&](const UnitObs& e,bool){return !T.cover(pos(e),predicted,400,true);});
      if(!dodge.kind)dodge=s2_evade::rescue(o.units,index,u.move_s,u.def_s,u.ult_s,o.projs);
      if(dodge.kind)choice=dodge;
    }
  }
  if(CROWN_PROFILE>=4){
    if(!u.alive){pending={};committed=-100;return {};}
    if(choice.kind!=base.kind||choice.arg0!=base.arg0||choice.arg1!=base.arg1||choice.arg2!=base.arg2){
      core.wake_skill=wake;core.wait_until=wait;core.last_self_attack=atk;
      core.last_mortar=mortar;core.support_actions=supports;core.verdict_defenses=defences;
      if(choice.kind==ACT_MOVE_SKILL||choice.kind==ACT_DEF_SKILL)core.wake_skill=o.t;
      if(choice.kind==ACT_PRIMARY||choice.kind==ACT_SECONDARY)core.last_self_attack=o.t;
      if(choice.kind==9)core.last_mortar=o.t;
      if(choice.kind==ACT_PRIMARY||choice.kind==ACT_SECONDARY||choice.kind==ACT_ULT)
        core.wait_until=o.t+INPUT_DELAY+1;
    }
    if(choice.kind==ACT_ULT||choice.kind==9||choice.kind==ACT_PRIMARY||choice.kind==ACT_SECONDARY)committed=o.t;
    if(profile>=DUET_CARRY)duet.commit(choice,o);
    else core.note_own(u,choice,o.t);
  }
  for(int k=1;k<INPUT_DELAY;++k)pending[k-1]=pending[k];
  pending.back()=choice;
  return choice;
 }
};
} // namespace s2

// Strict v3 wire codec. Only data available to an actual participating process.
namespace s2 {
using Kits=std::array<Loadout,6>;
struct Reader {
 std::istream& in;
 bool row(std::string& ln){if(!std::getline(in,ln))return false;if(!ln.empty()&&ln.back()=='\r')ln.pop_back();return true;}
 bool nums(std::string& ln,i64* v,int n) {
  if(!row(ln))return false;
  const char* p=ln.data(); const auto stop=p+ln.size();
  for(int i=0;i<n;++i){
   while(p!=stop&&(*p==' '||*p=='\t'))++p;
   bool neg=false;if(p!=stop&&*p=='-'){neg=true;++p;}
   if(p==stop||*p<'0'||*p>'9')return false;
   i64 n=0;while(p!=stop&&*p>='0'&&*p<='9'){if(n>(1LL<<58))return false;n=n*10+(*p++-'0');}
   v[i]=neg?-n:n;
  }
  while(p!=stop&&(*p==' '||*p=='\t'))++p;
  return p==stop;
 }
 bool getloadouts(Kits& k){
   std::string s;
   for(auto& a:k){if(!row(s))return false; a=parse_loadout(s);}
   return true;
 }
 bool map(Config& cfg,int& id,int& seat,SeriesHistory& hist){
  cfg=Config{};cfg.crown=true;cfg.lake.on=false;cfg.lake.mortar=false;cfg.crown_gates.clear();
  std::string s;int rev=0,proto=0;
  if(!row(s))return false;
  std::string h,mode;std::istringstream hd(s);
  if(!(hd>>h>>proto>>mode>>rev)||h!="HEXARENA"||proto!=3||rev!=1||mode!="crown")return false;
  i64 a[10]{};if(!nums(s,a,10))return false;
  cfg.steps=a[0];cfg.hex_r=a[1];cfg.hex_h=a[2];cfg.spawn_r=a[3];cfg.zone_x=a[4];cfg.zone_y=a[5];cfg.zone_r=a[6];cfg.hp_item_x=a[7];cfg.sp_item_x=a[8];cfg.item_r=a[9];
  if(!nums(s,a,8)||a[2]<0||a[2]>5||a[1]<0||a[1]>1||a[7]!=1||a[2]%2!=a[1])return false;
  seat=(int)a[1];id=(int)a[2];
  if(!row(s)||!nums(s,a,2)||a[0]<0||a[0]>4096||a[1]<0||a[1]>4096)return false;
  cfg.walls.resize(size_t(a[0]));cfg.waters.resize(size_t(a[1]));
  for(auto* r:{&cfg.walls,&cfg.waters})for(auto& x:*r){if(!nums(s,a,4))return false;x={a[0],a[1],a[2],a[3]};}
  if(!nums(s,a,1)||a[0]<0||a[0]>512)return false;
  i64 ext=a[0];
  for(i64 i=0;i<ext;++i){
   if(!row(s))return false;
   std::istringstream ss(s);std::string word;ss>>word;
   auto& l=cfg.lake;
   if(word=="LAKE"){
    l.on=true;ss>>l.cx>>l.cy>>l.inner>>l.outer>>l.bridge_half>>a[0]>>a[1]>>a[2];
    l.bridges(a[0],a[1],a[2]);
   }else if(word=="MORTAR"){
    l.mortar=true;ss>>l.mx>>l.my>>a[0]>>a[1]>>l.mortar_lead;
   }else if(word=="BOOST_POS"){
    cfg.crown_boost_enabled=true;
    ss>>cfg.crown_boost_x>>cfg.crown_boost_y>>a[0]>>cfg.crown_boost_first>>cfg.crown_boost_respawn;
   }else if(word=="GRASS"||word=="GATES"){
    int n=0;ss>>n;
    for(int j=0;j<n;++j){
     if(++i>=ext||!nums(s,a,4))return false;
     if(word=="GRASS")l.grass.push_back({a[0],a[1],a[2],a[3]});
     else cfg.crown_gates.push_back({a[0],a[1],a[2],a[3]!=0});
    }
   }
  }
  if(!nums(s,a,5))return false;
  hist.round_idx=a[0];hist.has_prev=a[2]>=0;for(int i=0;i<3;++i)hist.prev_score[i]=a[2+i];
  if(!getloadouts(hist.prev_los))return false;
  return cfg.crown_gates.size()==3;
 }
 bool step(Live& L,int id,const Kits& los){
  std::string s;i64 a[49];auto& o=L.o;
  if(!nums(s,a,14))return false;
  o.self_slot=id;o.crown_mode=true;o.t=a[0];o.left=a[1];o.crown_scores={a[3],a[4],a[5]};
  o.my_score=o.crown_scores[id/2];o.opp_score=o.crown_scores[(id/2+1)%3];
  o.zone_owner=(int)a[6];o.zone_prog=a[7];o.hp_item_on=(int)a[8];o.hp_item_timer=a[9];o.sp_item_on=(int)a[10];o.sp_item_timer=a[11];
  const i64 np=a[12],ne=a[13];
  if(np<0||np>20000||ne<0||ne>256)return false;
  for(int i=0;i<6;++i){
   if(!nums(s,a,49))return false;
   auto& u=o.units[i];const auto& lo=los[i];
   u.vis_slot=(int)a[0];u.team=(int)a[1];u.visible=(int)a[2];u.alive=(int)a[3];
   u.body=lo.body;u.main_w=lo.main_w;u.sub_w=lo.sub_w;u.move_s=lo.move_s;u.def_s=lo.def_s;u.ult_s=lo.ult_s;
   u.x=a[4];u.y=a[5];u.dir=a[6];u.hp=a[7];u.max_hp=a[8];u.shield=a[9];u.sp=a[10];u.stun_t=a[11];u.windup_t=a[12];u.windup_kind=(int)a[13];
   u.recovery_t=a[14];u.dash_t=a[15];u.laser_t=a[16];u.deflect_t=a[17];u.invuln_t=a[18];u.unstop_t=a[19];u.stealth_t=a[20];u.respawn_t=a[21];u.bless_t=a[22];
   u.cd_main=a[23];u.cd_sub=a[24];u.cd_gcd=a[25];u.cd_skill=a[26];u.cd_move=a[27];u.cd_def=a[28];u.bounty=a[29];u.msg=a[30];
   u.deflect_dir=a[31];u.windup_arg0=a[32];u.windup_arg1=a[33];u.slow_t=a[34];u.spawn_haste_t=a[35];u.overload_t=a[36];u.empower_blade_t=a[37];u.double_fire_cd=a[38];
   for(int j=0;j<4;++j)u.ult_target_cd[j]=a[39+j];
   u.haste_t=a[43];u.phantom_t=a[44];u.double_ready_t=a[45];u.shield_t=a[46];u.growth_t=a[47];u.grievous_t=a[48];
  }
  o.projs.resize(size_t(np));
  for(auto& q:o.projs){if(!nums(s,a,8))return false;q={(int)a[0],(int)a[1],a[2],a[3],a[4],a[5],a[6],(int)a[7]};}
  L.boost=false;
  for(i64 i=0;i<ne;++i){
   if(!row(s))return false;
   if(s.rfind("CROWN ",0)==0){
    std::sscanf(s.c_str()+6,"%lld %lld %d %lld %lld %lld",&o.public_crown_x,&o.public_crown_y,&o.public_crown_holder,
      &o.crown_hold_ticks[0],&o.crown_hold_ticks[1],&o.crown_hold_ticks[2]);
   }else if(s.rfind("MORTAR ",0)==0){
    std::sscanf(s.c_str()+7,"%d %lld %lld %d %lld %lld %lld",&o.mortar_state,&o.mortar_hp,&o.mortar_cd,&o.mortar_owner,&o.mortar_x,&o.mortar_y,&o.mortar_radius);
   }else if(s.rfind("BOOST ",0)==0){
    int on=0;
    std::sscanf(s.c_str()+6,"%d %lld %lld %lld",&on,&L.boost_timer,&L.boost_x,&L.boost_y);
    L.boost=(on!=0);
   }
  }
  return true;
 }
};
} // namespace s2


int main(){
 std::ios::sync_with_stdio(false);
 std::cin.tie(nullptr);
 s2::Reader r{std::cin};Config c;SeriesHistory history;int id=0,seat=0;
 if(!r.map(c,id,seat,history))return 0;
 auto ini=s2::kit(CROWN_PROFILE)[seat];
 auto output=[](const Loadout& q){std::cout<<q.body<<' '<<q.main_w<<' '<<q.sub_w<<' '<<q.move_s<<' '<<q.def_s<<' '<<q.ult_s<<'\n'<<std::flush;};
 output(ini);
 s2::Kits los{};
 if(!r.getloadouts(los))return 0;
 std::cout<<0<<'\n'<<std::flush;
 std::string row;
 if(!r.row(row))return 0;
 output(s2::draft(CROWN_PROFILE,seat,los,id,ini));
 if(!r.getloadouts(los))return 0;
 astra::Terrain T(c);
 s2::Spar bot;bot.start(CROWN_PROFILE,seat,id);
 s2::Live q;
 while(r.step(q,id,los)){
  Action a=bot.step(T,q);
  std::cout<<a.kind<<' '<<a.arg0<<' '<<a.arg1<<' '<<a.arg2<<' '<<a.msg<<'\n'<<std::flush;
 }
 return 0;
}

