// p11 | HexArena 3v3 solo entry
#include "hexarena.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

using namespace hexarena;
using namespace std;

struct Vec {
    double x=0, y=0;
    Vec operator+(Vec b) const { return {x+b.x,y+b.y}; }
    Vec operator-(Vec b) const { return {x-b.x,y-b.y}; }
    Vec operator*(double s) const { return {x*s,y*s}; }
};
double dot(Vec a, Vec b){ return a.x*b.x+a.y*b.y; }
double length(Vec a){ return sqrt(dot(a,a)); }
Vec unit(Vec a){ double n=length(a);return n>0 ? a*(1/n) : Vec{}; }
i64 direction(Vec a){ return norm_mdeg(llround(atan2(a.y,a.x)*57295.779513)); }
Vec position(const UnitObs& u){return {double(u.x),double(u.y)};}
int radius(int b){return b==0?1500:b==1?1000:600;}
int sniperDamage(int charge){return 2100+175*clamp(charge,0,8);}
int bulletDamage(const ProjObs& bolt){
    if(bolt.kind==0)return ENERGY_BOLT_DAMAGE;
    if(bolt.kind==2)return sniperDamage(8);
    if(bolt.kind==3)return 4000;
    int speed=int(llround(hypot(double(bolt.vx),double(bolt.vy))));
    return sniperDamage(int(lround((speed-3000)/250.)));
}
Loadout preset(int seat){
    return {seat==1?BODY_MEDIUM:BODY_LARGE,WEP_SNIPER,WEP_STAFF,MOVE_STEALTH,DEF_GROWTH,seat==1?ULT_LASER:ULT_DEATH,true};
}
Loadout draft(int seat,const Loadout* base,int round,i64 myScore,i64 oppScore){
    array<Loadout,3> actual;
    actual[seat]=base[0];
    for(int i=0,v=1;i<3;i++)if(i!=seat)actual[i]=base[v++];
    int small=0,blades=0,snipers=0,stealth=0,marks=0,lasers=0,energy=0;
    for(int i=3;i<6;i++){
        const auto& e=base[i];
        small+=e.body==BODY_SMALL;
        blades+=e.main_w==WEP_BLADE;snipers+=e.main_w==WEP_SNIPER;
        energy+=e.main_w==WEP_ENERGY;stealth+=e.move_s==MOVE_STEALTH;
        marks+=e.ult_s==ULT_DEATH||e.ult_s==ULT_PHANTOM;
        lasers+=e.ult_s==ULT_LASER;
    }
    if(round && myScore>oppScore+8)return actual[seat];
    auto desired=actual;
    double priority[3]={0,0,0};
    if(marks>=2){
        desired[0].move_s=MOVE_STEALTH;priority[0]=72;
    }
    if(small>=2 && energy>=1 && stealth<2){
        desired[1].body=BODY_LARGE;
        desired[1].ult_s=ULT_PHANTOM;priority[1]=82;
    }else if(blades>=2){
        desired[1].body=BODY_LARGE;desired[1].ult_s=ULT_LASER;priority[1]=61;
    }
    if(stealth>=2){
        desired[0].ult_s=ULT_LASER;priority[0]=80;
    }
    if(round && myScore<=oppScore){
        if(snipers>=2){
            if(marks>=2){
                desired[2].move_s=MOVE_STEALTH;priority[2]=58;
            }
            desired[1].sub_w=WEP_SNIPER;priority[1]=74;
        }else if(blades>=2){
            desired[2].ult_s=ULT_BLESS;priority[2]=68;
        }else if(lasers>=2){
            desired[2].ult_s=ULT_BLESS;priority[2]=65;
        }else if(energy>=2){
            desired[0].body=BODY_LARGE;desired[0].move_s=MOVE_HASTE;priority[0]=70;
        }else{
            desired[2].ult_s=round<=2?ULT_PHANTOM:ULT_DEATH;
            priority[2]=52;
        }
    }
    if(blades==1 && energy==1 && small<2 && snipers<=1){
        desired[1].body=BODY_LARGE;
        desired[1].ult_s=ULT_BLESS;
        desired[1].move_s=MOVE_STEALTH;
        priority[1]=93;
    }
    if(snipers>=2 && blades==0){
        desired[1].body=BODY_SMALL;desired[1].sub_w=WEP_SNIPER;desired[1].ult_s=ULT_LASER;
        priority[1]=round&&myScore<oppScore?77:88;
    }
    // Every process ranks changes in the same absolute seat order.
    int winner=-1;
    for(int i=0;i<3;i++)if(desired[i]!=actual[i] && (winner<0||priority[i]>priority[winner]))winner=i;
    if(winner<0 && round>=2 && myScore<oppScore){
        if(snipers>=2 && actual[2].body==BODY_LARGE){
            winner=2;desired[2].body=BODY_MEDIUM;
        }else if(energy>=2 && actual[2].ult_s==ULT_DEATH && small<2){
            winner=2;desired[2].ult_s=ULT_BLESS;
        }
    }
    return winner==seat?desired[seat]:actual[seat];
}

struct Bot {
    Config cfg;
    Loadout gear[6];
    int seat;
    Game game;
    Action pending[3]{};
    Vec p[6]{},last[6]{},vel[6]{};
    UnitObs* obs=nullptr;
    i64 tick=0, lastBodyHit=-1000, lastOffense=-1000, lastHP=0;
    int measuredSlow=20, previousSlowTime=0;
    int previousDouble=0,lastMyWind=0,lastMyTime=0,phantomVictim=-1,chargeK=8;
    bool longDuel=false, enemyBlade=false;
    bool wasDoubleReady=false,wasBladeReady=false,empoweredWind=false;
    Bot(Config c,const Loadout* finalGear,int s):cfg(c),seat(s),game(c){
        array<Loadout,6> loadouts;
        for(int j=0;j<6;j++)loadouts[j]=gear[j]=finalGear[j];
        int enemySnipers=0;
        for(int j=3;j<6;j++){
            enemySnipers+=gear[j].main_w==WEP_SNIPER;
            enemyBlade|=gear[j].main_w==WEP_BLADE;
        }
        longDuel=enemySnipers>=2;
        game.set_loadouts(loadouts);
        game.cfg=cfg;
        game.no_input_delay.fill(true);
        buildRoutes();
    }
    bool live(int j) const {return obs[j].visible && obs[j].alive;}
    bool clearShot(Vec a,Vec b) const {
        return !NavGrid::segment_hits_wall(cfg,a.x,a.y,b.x,b.y,390);
    }
    // Replay our three queued commands in the official engine, in the normalized team-zero view.
    void predict(UnitObs* u){
        game.t=tick;game.over=false;
        game.projs.clear();game.traps.clear();
        game.items[0].active=game.items[1].active=false;
        game.items[0].timer=game.items[1].timer=100;
        for(int j=0;j<6;j++){
            Unit& a=game.units[j];
            a=Unit{};
            a.slot=j;a.team=j/3;a.lo=gear[j];a.base_speed=body_base_speed(a.lo.body);
            a.radius=radius(a.lo.body);a.x=u[j].x;a.y=u[j].y;
            a.dir=u[j].dir;a.max_hp=u[j].max_hp;a.alive=live(j);a.respawn_t=1000;
            a.hp=u[j].hp;a.shield=u[j].shield;a.shield_t=u[j].shield_t;
            a.sp=u[j].sp;a.bless_lock_t=u[j].bless_t;a.unstop_t=u[j].unstop_t;
            a.invuln_t=u[j].invuln_t;a.grievous_t=u[j].grievous_t;
            a.stun_t=u[j].stun_t;a.recovery_t=u[j].recovery_t;a.windup_t=u[j].windup_t;
            a.windup_kind=u[j].windup_kind;a.windup_arg0=u[j].windup_arg0;a.windup_arg1=u[j].windup_arg1;
            a.laser_dir=u[j].dir;a.laser_t=u[j].laser_t;a.deflect_t=u[j].deflect_t;
            a.stealth_t=u[j].stealth_t;
            for(int k=0;k<4;k++) a.ult_target_cd[k]=u[j].ult_target_cd[k];
        }
        Unit& a=game.units[0];UnitObs& o=u[0];
        a.stun_t=o.stun_t;a.recovery_t=o.recovery_t;a.windup_t=o.windup_t;
        a.windup_kind=o.windup_kind;a.windup_arg0=o.windup_arg0;a.windup_arg1=o.windup_arg1;
        if(o.alive && lastHP>o.hp)lastBodyHit=tick-1;
        auto offensive=[](int w){return (w>=1 && w<=4) || (w>=6 && w<=8);};
        if((o.windup_kind!=lastMyWind && (offensive(int(o.windup_kind)) || offensive(lastMyWind))) || o.laser_t>0 ||
           (o.double_fire_cd==0 && previousDouble>0 && o.recovery_t>=3))lastOffense=tick-1;
        lastHP=o.hp;previousDouble=o.double_fire_cd;
        a.last_body_dmg_t=lastBodyHit;a.last_combat_action_t=lastOffense;
        if(o.windup_kind!=lastMyWind){
            empoweredWind=(o.windup_kind==3 && wasDoubleReady)||(o.windup_kind==1 && wasBladeReady);
            if(lastMyWind==3 && o.double_fire_cd>0)chargeK=clamp(9-lastMyTime,0,8);
        }
        if(o.windup_kind==8)phantomVictim=int(o.windup_arg0);
        lastMyWind=o.windup_kind;lastMyTime=int(o.windup_t);
        wasDoubleReady=o.double_ready_t>1;wasBladeReady=o.empower_blade_t>1;
        a.windup_empowered=empoweredWind;
        a.phantom_t=o.phantom_t;a.phantom_target=phantomVictim;
        a.cd_main=o.cd_main;a.cd_sub=o.cd_sub;a.cd_gcd=o.cd_gcd;
        a.cd_move=o.cd_move;a.cd_def=o.cd_def;a.cd_skill=o.cd_skill;
        a.overload_t=o.overload_t;a.empower_blade_t=o.empower_blade_t;a.double_ready_t=o.double_ready_t;
        a.double_fire_cd=o.double_fire_cd;a.double_aim_dir=o.dir;a.double_armed=o.double_fire_cd>0;
        if(o.slow_t>previousSlowTime){
            measuredSlow=o.slow_t>24?30:20;
        }
        previousSlowTime=int(o.slow_t);
        a.double_charge_k=chargeK;a.slow_t=o.slow_t;a.slow_pct=enemyBlade?measuredSlow:25;a.spawn_haste_t=o.spawn_haste_t;
        a.haste_t=o.haste_t;a.stealth_t=o.stealth_t;a.dash_t=o.dash_t;
        a.dash_dx=1500*cos_mdeg(o.dir)/TRIG_SCALE;a.dash_dy=1500*sin_mdeg(o.dir)/TRIG_SCALE;
        a.deflect_t=o.deflect_t;a.growth_t=o.growth_t;a.laser_t=o.laser_t;a.laser_dir=o.dir;
        for(const auto& b:*field){
            if(b.kind==3 && b.target_slot<0)continue;
            Projectile pr;
            pr.id=game.next_id++;pr.team=b.team;pr.owner=b.team?3:0;pr.kind=b.kind;
            pr.x=pr.prev_x=b.x;pr.y=pr.prev_y=b.y;pr.vx=b.vx;pr.vy=b.vy;
            pr.speed=llround(hypot(double(b.vx),double(b.vy)));
            pr.radius=b.radius;pr.target_slot=b.target_slot;pr.dist_left=85000;
            pr.piercing=b.kind==2;pr.bypass_deflect=b.kind>=2;
            int charge=clamp(int((pr.speed-2990)/250),0,8);
            pr.dmg=pr.base_dmg=bulletDamage(b);
            pr.grievous_t=b.kind==1?36+charge*3:60;
            game.projs.push_back(pr);
        }
        for(int i=0;i<3;i++){
            Action actions[6]{};
            for(int j=1;j<6;j++)if(live(j)&&!u[j].windup_t&&!u[j].laser_t&&!u[j].stun_t && length(vel[j])>90){
                i64 d=direction(vel[j]);if(j>=3)d=mirror_mdeg(d);
                actions[j]={1,d,clamp<i64>(i64(length(vel[j])*1000/body_base_speed(gear[j].body)),1,1000)};
            }
            actions[0]=pending[(tick+i)%3];
            game.step(actions);
        }
    }
    Vec forecast(int j,double ticks) const {
        auto &o=obs[j];double lock=max({o.stun_t,o.windup_t,o.recovery_t,o.laser_t});
        return p[j]+vel[j]*max(0.,min(24.,ticks)-lock);
    }

    // Each target's motion hypotheses are scored against later observations.
    // Only transverse error matters for a shot, so movement along the ray is cheap.
    static constexpr int models=17, horizonCount=6, historySize=512;
    const int horizons[horizonCount]={4,7,11,16,22,30};
    struct Track {
        Vec trail[historySize]{},velocity[historySize]{};
        Vec freeVelocity{},smooth{},longVelocity{};
        int age=0,lag=0,cycle=0,neighbor=0;
        int states[historySize]{};
        Vec relevant[historySize]{},freeTrail[historySize]{};
        int mode=0;
        double turn=0;
        float accuracy[4][horizonCount][models]{};
        struct Sample {Vec target,ray;int mode=-1;} sample[32][horizonCount][models]{};
    } track[6];
    Vec flier(int j,int model,double time)const{
        const auto& tr=track[j];const auto& o=obs[j];
        double lock=max({double(o.stun_t),double(o.laser_t),double(o.recovery_t),double(o.windup_t)});
        if(o.windup_kind>=1 && o.windup_kind<=5) lock+=4;
        if(o.windup_kind==6) lock+=60;
        double span=max(0.,time-lock);
        Vec v=tr.freeVelocity,displacement{};
        switch(model){
          case 0: break;
          case 1: displacement=vel[j]*span; break;
          case 2: displacement=v*span; break;
          case 3: displacement=tr.smooth*span; break;
          case 4: displacement=v*(span*.55); break;
          case 5: displacement=tr.longVelocity*span; break;
          case 6:{
            double angle=tr.turn*span*.5;
            double c=cos(angle),s=sin(angle);
            displacement={span*(c*v.x-s*v.y),span*(s*v.x+c*v.y)};
            break;
          }
          case 7:{
            if(tr.lag>0){
                int start=int(tick-tr.lag)&511, end=int(tick-tr.lag+int(time+.5))&511;
                displacement=tr.trail[end]-tr.trail[start];
            }else displacement=tr.smooth*span;
            break;
          }
          case 8:{
            int nearest=0;
            for(int i=1;i<3;i++)if(live(i)&&length(p[j]-p[i])<length(p[j]-p[nearest]))nearest=i;
            displacement=unit(p[nearest]-p[j])*(span*body_base_speed(gear[j].body)*.85);
            break;
          }
          case 9: displacement=v*(span*.25);break;
          case 10:{
            Vec future=p[j]+tr.smooth*span,zone{double(cfg.zone_x),0};
            double start=length(p[j]-zone),end=length(future-zone);
            if(start<19100 && end>17800 && end>start){
                future=zone+unit(future-zone)*max(11000.,35600.-end);
            }
            displacement=future-p[j];
            break;
          }
          case 11:
          case 12:{
            int lag=model==11?tr.cycle:tr.neighbor;
            if(lag>0){
                int start=int(tick-lag)&511,end=int(tick-lag+int(time+.5))&511;
                displacement=tr.trail[end]-tr.trail[start];
                if(model==12 && length(v)>100 && length(tr.freeTrail[start])>100){
                    Vec prev=unit(tr.freeTrail[start]),cur=unit(v);
                    double c=dot(prev,cur),s=prev.x*cur.y-prev.y*cur.x;
                    displacement={displacement.x*c-displacement.y*s,displacement.x*s+displacement.y*c};
                }
            }else displacement=tr.smooth*span;
            break;
          }
          case 13:{
            double ang=tr.turn*min(8.,span*.5);
            Vec turn{v.x*cos(ang)-v.y*sin(ang),v.x*sin(ang)+v.y*cos(ang)};
            displacement=(tr.smooth*.50+turn*.50)*span;
            break;
          }
        }
        if(model==14){
            double unlocked=span;
            if(o.windup_kind==3||o.windup_kind==4){
                double remain=max(0.,double(o.windup_t)-(16.-earlyCharge[j]));
                unlocked=max(0.,time-max({double(o.stun_t),double(o.recovery_t),remain+4}));
            }
            double start=nextCharge[j]-tick;
            if(start>=-2 && start<time && !o.windup_kind){
                double blocked=max(0.,min(time,start+earlyCharge[j]+4)-max(0.,start));
                unlocked=max(0.,unlocked-blocked);
            }
            displacement=v*unlocked;
        }else if(model==15){
            Vec start=p[j];
            Vec future=start+v*span;
            if(length(v)>160){
                for(double x:{double(cfg.hp_item_x),double(cfg.sp_item_x)}){
                    Vec pack{x,0},dir=unit(v);
                    double along=dot(pack-start,dir),gap=length(pack-start-dir*along);
                    if(along>0 && along<length(v)*span && gap<4200){
                        Vec zone{double(cfg.zone_x),0};
                        future=start+dir*along+unit(zone-pack)*((span-along/length(v))*.67*length(v));
                    }
                }
            }
            displacement=future-start;
        }else if(model==16){
            double angle=tr.turn*min(9.,span*.65);
            double c=cos(angle),s=sin(angle);
            Vec rotated{c*v.x-s*v.y,s*v.x+c*v.y};
            double stop=1.;
            if(o.windup_kind==3||o.windup_kind==4)stop=.55;
            displacement=(v*.35+rotated*.65)*(span*stop);
        }
        if(o.dash_t>0)displacement=v*min<double>(time,o.dash_t)+tr.smooth*max(0.,time-o.dash_t);
        return p[j]+displacement;
    }
    void updateTrack(int j,Vec delta){
        Track& tr=track[j]; auto& o=obs[j];int now=int(tick)&511;
        tr.trail[now]=p[j];
        if(!live(j)||length(delta)>1800)tr.age=0;
        else ++tr.age;
        tr.velocity[now]=delta;
        if(!tr.age){tr.freeVelocity={};tr.smooth={};tr.longVelocity={};tr.turn=0;tr.lag=tr.cycle=tr.neighbor=0;return;}
        tr.smooth=tr.smooth*.78+delta*.22;tr.longVelocity=tr.longVelocity*.94+delta*.06;
        if(length(delta)>35){
            double cross=tr.freeVelocity.x*delta.y-tr.freeVelocity.y*delta.x;
            double angle=atan2(cross,dot(tr.freeVelocity,delta));
            tr.turn=clamp(tr.turn*.65+clamp(angle,-.28,.28)*.35,-.15,.15);
            tr.freeVelocity=delta;
        }else if(!(o.recovery_t||o.windup_t||o.stun_t||o.laser_t))tr.freeVelocity=tr.freeVelocity*.86;
        int who=0;
        for(int i=1;i<3;i++)if(live(i)&&(!live(who)||length(p[i]-p[j])<length(p[who]-p[j])))who=i;
        tr.relevant[now]=p[who]-p[j];tr.freeTrail[now]=tr.freeVelocity;
        int locked=max({o.windup_t,o.recovery_t,o.laser_t,o.stun_t});
        tr.mode=locked?3:length(delta)<80?0:(abs(tr.turn)>.055?2:1);
        tr.states[now]=tr.mode;
        tr.lag=0;double best=1e20;
        for(int lag=31;lag<min(tr.age-10,215);lag++){
            int k=(int(tick)-lag)&511;
            Vec e=tr.trail[k]-p[j];double cost=dot(e,e)*.001;
            for(int offset:{0,2,5,9}){
                Vec dv=tr.velocity[(now-offset)&511]-tr.velocity[(k-offset)&511];
                cost+=dot(dv,dv);
            }
            if(cost<best){best=cost;tr.lag=lag;}
        }
        double cycleCost=1e25,neighborCost=1e25;
        tr.cycle=tr.neighbor=0;
        Vec nowArc=tr.trail[now]-tr.trail[(now-7)&511];
        for(int lag=32;lag<min(tr.age-30,462);lag+=2){
            int past=(now-lag)&511;
            double mismatch=tr.mode==tr.states[past]?0.:1.;
            Vec arc=tr.trail[past]-tr.trail[(past-7)&511];
            double cost=mismatch*250000+dot(nowArc-arc,nowArc-arc)*.08;
            for(int k:{0,6,14,24}){
                Vec d=tr.velocity[(now-k)&511]-tr.velocity[(past-k)&511];
                cost+=dot(d,d);
            }
            double posErr=length(p[j]-tr.trail[past]);
            cost+=posErr*posErr*.00045;
            if(cost<cycleCost)cycleCost=cost,tr.cycle=lag;
            double distance=abs(length(tr.relevant[now])-length(tr.relevant[past]));
            double ncost=mismatch*1600+distance*.045+posErr*.016
                +abs(length(nowArc)-length(arc))*.16+abs(length(tr.freeVelocity)-length(tr.freeTrail[past]));
            if(ncost<neighborCost)neighborCost=ncost,tr.neighbor=lag;
        }
        int mode=tr.mode;
        Vec ray=unit(p[j]-p[0]);
        for(int h=0;h<horizonCount;h++){
            int future=horizons[h];
            for(int m=0;m<models;m++){
                auto& old=tr.sample[(tick-future+32)%32][h][m];
                if(tr.age>future && old.mode>=0){
                    Vec err=p[j]-old.target;
                    double lateral=abs(err.x*old.ray.y-err.y*old.ray.x);
                    double tol=radius(gear[j].body)+320.;
                    double scaled=lateral/tol;
                    float performance=float(1/(1+scaled*scaled*scaled*scaled));
                    auto& acc=tr.accuracy[old.mode][h][m];
                    acc=acc*.976f+performance*.024f;
                }
                tr.sample[tick%32][h][m]={flier(j,m,future),ray,mode};
            }
        }
    }
    struct Lead {Vec pos;double chance;};
    Lead estimate(int j,Vec origin,double dt)const{
        const auto& caster=obs[j];
        int victim=int(caster.windup_arg0);
        if(caster.windup_kind==8 && victim>=0 && victim<3 && live(victim) &&
           !obs[victim].stealth_t && dt>=caster.windup_t){
            Vec center=forecast(victim,caster.windup_t);
            int spacing=radius(gear[j].body)+radius(gear[victim].body)+200;
            i64 back=norm_mdeg(obs[victim].dir+180000);
            for(int ring=0;ring<3;ring++)for(int turn=0;turn<12;turn++){
                i64 d=norm_mdeg(back+(turn%2?-1:1)*(turn/2)*30000);
                Vec point=center+fromDir(d)*(spacing+ring*600);
                if(game.point_legal_for_unit(point.x,point.y,radius(gear[j].body),false))
                    return {point,dt<caster.windup_t+10?.88:.64};
            }
            return {center,.61};
        }
        const auto& tr=track[j]; int h=0;
        const int eligible=longDuel?models:14;
        while(h+1<horizonCount && dt>(horizons[h]+horizons[h+1])*.5)++h;
        int mode=tr.mode;
        double scores[models]{},lateral[models]{},weights[models]{};
        Vec pts[models],ray=unit(p[j]-origin);
        const double prior[models]={.52,.66,.64,.60,.56,.49,.52,.50,.40,.50,.51,.48,.44,.54,.56,.49,.52};
        double sum=0,top=0;int best=0;
        double tol=radius(gear[j].body)+320.;
        for(int k=0;k<eligible;k++){
            // A short prior lets a new opponent start moving before any forecasts mature.
            double rate=tr.accuracy[mode][h][k]+prior[k]*.25;
            weights[k]=pow(max(.08,rate),5);
            sum+=weights[k];pts[k]=flier(j,k,dt);
            lateral[k]=(pts[k].x-p[j].x)*ray.y-(pts[k].y-p[j].y)*ray.x;
        }
        for(int k=0;k<eligible;k++){
            for(int l=0;l<eligible;l++){
                double d=(lateral[k]-lateral[l])/tol;
                scores[k]+=weights[l]/(1+d*d*d*d);
            }
            scores[k]+=weights[k]*.35;
            if(scores[k]>top){best=k;top=scores[k];}
        }
        double rate=tr.accuracy[mode][h][best];
        double chance=.22+.48*min(1.,top/sum)+.30*rate;
        Vec dest=pts[best];
        double mass=0;Vec center{};
        for(int k=0;k<eligible;k++){
            double diff=(lateral[k]-lateral[best])/tol;
            double w=weights[k]/(1+diff*diff*diff*diff);
            center=center+pts[k]*w;mass+=w;
        }
        if(mass>0)dest=dest*.25+center*(.75/mass);
        if(length(dest-p[j])>700 && NavGrid::segment_hits_obstacle(cfg,p[j].x,p[j].y,dest.x,dest.y,radius(gear[j].body)-25,true)){
            Unit predicted;predicted.radius=radius(gear[j].body);
            Vec step=(dest-p[j])*.20,fix=p[j];
            for(int i=0;i<5;i++){
                predicted.x=llround(fix.x+step.x);predicted.y=llround(fix.y+step.y);
                game.clamp_to_arena(predicted,false);
                fix={double(predicted.x),double(predicted.y)};
            }
            dest=fix;
        }
        return {dest,chance};
    }

    const vector<ProjObs>* field=nullptr;
    int shooting=-1, healPlan=0, lastHeal=-10;
    // MSG bits 0-1 reserve a pickup, 2-3 identify a focus target, and 4-5 reserve a heal.
    int job(int j)const{return int(obs[j].msg)&3;}
    int teamFocus(int j)const{return ((int(obs[j].msg)>>2)&3)+2;}
    double reservedDamage(int target,double until)const{
        double damage=0;
        for(auto& b:*field)if(!b.team){
            Vec from{double(b.x),double(b.y)},v{double(b.vx),double(b.vy)};
            if(b.kind==3){
                if(b.target_slot==target&&length(p[target]-from)<2000*until)damage+=105;
                continue;
            }
            double time=dot(p[target]-from,v)/max(1.,dot(v,v));
            if(time<0||time>until+.5||time>23)continue;
            Vec targetPos=estimate(target,from,max(0.,time)).pos;
            time=dot(targetPos-from,v)/max(1.,dot(v,v));
            if(time<0||time>until+.5)continue;
            double miss=length(targetPos-from-v*time);
            double reach=radius(gear[target].body)+b.radius-100;
            double hit=clamp((reach+800-miss)/1200.,0.,1.);
            if(hit>.01 && clearShot(from,targetPos))damage+=hit*bulletDamage(b)*.01;
        }
        return damage;
    }
    int healTarget(Vec self)const{
        const auto& a=game.units[0];int picker=-1;
        double best=0;
        for(int j=0;j<3;j++)if(live(j)&&length(self-forecast(j,3))<39800){
            const auto& e=obs[j];double hp=min(e.hp,game.units[j].hp)*.01,cap=e.max_hp*.01;
            double amount=(staff_base_heal(e.max_hp)*.01)*(e.grievous_t>3?.6:1.);
            for(int k=1;k<3;k++)if(live(k)){
                int who=(int(obs[k].msg)>>4)&3;
                if(who==role(j)+1)hp+=amount;
                // A ready lower-seat healer gets first call on a minor wound.
                int staff=gear[k].main_w==WEP_STAFF?2:gear[k].sub_w==WEP_STAFF?3:0;
                if(!who && staff && role(k)<seat && length(p[k]-p[j])<38800 &&
                   obs[k].stun_t<4 && obs[k].recovery_t<4 && obs[k].windup_t<4 &&
                   obs[k].cd_gcd<=3 && (staff==2?obs[k].cd_main:obs[k].cd_sub)<=3)
                    hp+=amount*.75;
            }
            double missing=max(0.,cap-hp);
            if(missing<min(13.,amount*.62))continue;
            double val=min(missing,amount)*1.3+(30+e.bounty*.55)*(1-hp/cap);
            if(incoming(j,*field)>hp-14)val+=20;
            if(j==0&&a.hp<a.max_hp*.4)val+=5;
            if(val>best){best=val;picker=j;}
        }
        return picker;
    }
    struct Shot {int target=-1;Vec aim{};double value=-1e9;double chance=0;};
    Shot bestShot(Vec self,double speed,double range,double fireDelay,int windKind=0,i64 bearing=0)const{
        Shot bestShot;
        for(int j=3;j<6;j++)if(live(j)){
            auto& e=obs[j];double d=length(p[j]-self);
            if(d>range+12000)continue;
            double flight=max(0.,(d-radius(gear[0].body)-120)/speed+.35);
            double dt=3+fireDelay+flight;
            Lead prediction=estimate(j,self,dt);
            double updated=length(prediction.pos-self);
            if(abs(updated-d)>speed*.65)prediction=estimate(j,self,3+fireDelay+max(0.,(updated-radius(gear[0].body))/speed+.35));
            Vec aim=prediction.pos;
            for(int ally=0;ally<3;ally++)if(live(ally) && obs[ally].windup_kind==8 &&
                obs[ally].windup_arg0==j && obs[ally].windup_t<dt && !canHide(j) && e.unstop_t<obs[ally].windup_t){
                aim=estimate(j,self,obs[ally].windup_t).pos;
                prediction.chance=min(.97,prediction.chance+.16);
            }
            double reach=length(aim-self);
            double chance=prediction.chance;
            if(e.stun_t>dt||e.laser_t>dt||(e.windup_t>dt && e.windup_kind!=3 && e.windup_kind!=4))chance=.98;
            if(reach>range+radius(gear[j].body)+radius(gear[0].body))chance*=.05;
            if(!clearShot(self,aim)){
                Vec centerRay=unit(aim-self),side{-centerRay.y,centerRay.x};
                bool edge=false;
                for(double off:{.48,-.48,.82,-.82}){
                    Vec clip=aim+side*((radius(gear[j].body)+300)*off);
                    if(clearShot(self,clip)){aim=clip;edge=true;break;}
                }
                chance*=edge?.69:.035;
            }
            if(windKind){
                double diff=abs(double(angle_diff_mdeg(bearing,direction(aim-self))));
                if(diff>20000*(fireDelay+1)+2500)chance*=.08;
            }

            if(e.invuln_t>dt||e.bless_t>dt+5)chance*=.05;
            if(e.deflect_t>dt && abs(angle_diff_mdeg(e.deflect_dir,direction(self-p[j])))<75000)chance*=game.units[0].double_fire_cd>0?.78:.20;
            if(length(p[j]-Vec{0,86600})<17800)chance*=.13;
            double hp=(e.hp+e.shield)*.01;
            double incoming=reservedDamage(j,dt);
            double remaining=hp-incoming;
            double exposure=0;
            Vec ray=unit(aim-self);
            for(int k=3;k<6;k++)if(k!=j&&live(k)){
                Vec dp=forecast(k,dt)-self;
                if(dot(dp,ray)<1000||dot(dp,ray)>reach-1300)continue;
                if(abs(dp.x*ray.y-dp.y*ray.x)<radius(gear[k].body)+300){
                    chance*=obs[k].invuln_t>dt||obs[k].bless_t>dt?.22:.88;
                }
            }
            if(e.shield<=0 && abs(angle_diff_mdeg(e.dir,direction(aim-self)))<56000)exposure+=12;
            if(e.sp>9200||e.windup_kind>=6)exposure+=8;
            for(int i=1;i<3;i++)if(live(i)&&teamFocus(i)==j && remaining>45)exposure+=7;
            if(remaining<4&&incoming>20)chance*=.28;
            double bountyWeight=this->remaining<500 && lead<20?2.85:1.65;
            double value=chance*(86+4500/(max(0.,remaining)+44)+bountyWeight*e.bounty+exposure);
            value-=d*.0006;
            if(d<19000 && (gear[j].main_w==WEP_BLADE || gear[j].sub_w==WEP_BLADE))value+=30;
            if(e.windup_kind==3||e.windup_kind==6||e.laser_t)value+=9;
            for(int i=0;i<3;i++)if(live(i)&&length(p[i]-p[j])<66000&&clearShot(p[i],aim))value+=4;
            if(value>bestShot.value) bestShot={j,aim,value,chance};
        }
        return bestShot;
    }
    struct Route {
        Vec step;
        double distance;
    };
    vector<Vec> corners;
    vector<vector<double>> routes;
    bool walkable(Vec a,Vec b)const{
        return !NavGrid::segment_hits_obstacle(cfg,a.x,a.y,b.x,b.y,radius(gear[0].body)-25,true);
    }
    // Precompute shortest paths between expanded obstacle corners for this body size.
    void buildRoutes(){
        vector<Rect> obstacles=cfg.walls;
        obstacles.insert(obstacles.end(),cfg.waters.begin(),cfg.waters.end());
        int margin=radius(gear[0].body)+450;
        for(auto r:obstacles)for(auto x:{r.x0-margin,r.x1+margin})for(auto y:{r.y0-margin,r.y1+margin}){
            if(game.point_legal_for_unit(x,y,margin-1,false))corners.push_back({double(x),double(y)});
        }
        int n=int(corners.size());routes.assign(n,vector<double>(n,1e8));
        for(int i=0;i<n;i++)for(int j=0;j<n;j++)if(walkable(corners[i],corners[j]))routes[i][j]=length(corners[i]-corners[j]);
        for(int k=0;k<n;k++)for(int i=0;i<n;i++)for(int j=0;j<n;j++)
            routes[i][j]=min(routes[i][j],routes[i][k]+routes[k][j]);
    }
    Route route(Vec a,Vec b)const{
        if(walkable(a,b))return {b,length(a-b)};
        int n=int(corners.size());vector<double> via(n);
        for(int k=0;k<n;k++)via[k]=walkable(corners[k],b)?length(corners[k]-b):1e8;
        Route best{b,1e8};
        for(int i=0;i<n;i++)if(walkable(a,corners[i])){
            double start=length(a-corners[i]);
            for(int k=0;k<n;k++)if(start+routes[i][k]+via[k]<best.distance)
                best={corners[i],start+routes[i][k]+via[k]};
        }
        return best;
    }
    int role(int j)const{return j==0?seat:(j-1>=seat?j:j-1);}
    int laneForSeat()const{
        bool reserve=false;
        for(int j=0;j<3;j++)if(role(j)==1 && gear[j].sub_w==WEP_SNIPER)reserve=true;
        if(reserve)return seat;
        return seat==0?0:3-seat;
    }
    int itemGoal=0,itemSince=0;
    Vec strategicGoal(Vec self,int hpOn,int hpTimer,int spOn,int spTimer){

        Vec zone{double(cfg.zone_x),0};
        int lane=laneForSeat();
        Vec home=zone+Vec{(lane-1)*14200.,lane==1?8200.:-6700.};
        int timers[3]={0,hpOn?0:hpTimer,spOn?0:spTimer};
        if(!obs[0].alive || tick>2910 || (itemGoal && timers[itemGoal]>180) || tick-itemSince>290)itemGoal=0;
        if(!itemGoal && tick<2850 && tick%6==0 && !(remaining<400 && -lead>remaining/17.+3)){
            int choice=0,runner=-1;double best=2;
            bool busy=false;
            for(int j=1;j<3;j++)if(live(j)&&job(j))busy=true;
            int in=0,theirs=0;
            for(int j=0;j<6;j++)if(live(j)&&length(p[j]-zone)<21000)(j<3?in:theirs)++;
            for(int kind=1;kind<=2&&!busy;kind++){
                if(timers[kind]>175)continue;
                Vec pack{double(kind==1?cfg.hp_item_x:cfg.sp_item_x),0};
                double opponent=500;
                double enemyNeed=0;
                for(int k=3;k<6;k++)if(live(k)){
                    opponent=min(opponent,length(p[k]-pack)/body_base_speed(gear[k].body));
                    if(kind==1)enemyNeed+=1.-double(obs[k].hp)/obs[k].max_hp;
                }
                for(int j=0;j<3;j++)if(live(j)){
                    auto& ally=obs[j];
                    if(ally.stun_t>16||ally.laser_t>12)continue;
                    double path=route(p[j],pack).distance;
                    double speed=body_base_speed(gear[j].body);
                    if(gear[j].move_s==MOVE_HASTE&&ally.cd_move<=75)speed*=1.25;
                    double travel=path/speed;
                    if(travel>181 || timers[kind]>travel+16)continue;
                    double value=kind==2?96:26;
                    if(kind==1){
                        value+=74*(1.-double(ally.hp)/ally.max_hp)+min(22.,enemyNeed*11);
                        for(int i=0;i<3;i++)if(i!=j&&live(i))
                            value+=min(22.,double(obs[i].max_hp-obs[i].hp)*.0050);
                    }else{
                        value-=max(0.,(ally.sp-7300)*.010);
                        if(gear[j].ult_s==ULT_DEATH)value+=9;
                    }
                    value-=travel*.53;
                    if(opponent+14<travel && opponent<65)value-=40;
                    if(length(p[j]-zone)<21000 && in==theirs && theirs>0)value-=17;
                    if(length(p[j]-zone)>27500)value+=5;
                    value+=role(j)==(kind==1?0:2)?2.:0.;
                    if(value>best){best=value;choice=kind;runner=j;}
                }
            }
            if(runner==0){itemGoal=choice;itemSince=int(tick);}
        }
        if(itemGoal)return {double(itemGoal==1?cfg.hp_item_x:cfg.sp_item_x),0};
        return home;
    }

    i64 remaining=3000,lead=0;
    Vec anchor{};
    int anchorStamp=-1000;
    Vec zonePosition(Vec self,Vec home){
        if(tick-anchorStamp<8)return anchor;
        anchorStamp=int(tick);
        Vec zone{double(cfg.zone_x),0};
        bool cozy=length(self-zone)<29000;
        int inside=0,enemyIn=0;
        for(int j=1;j<6;j++)if(live(j)&&length(p[j]-zone)<17700+radius(gear[j].body)){
            if(j<3)inside++;else enemyIn++;
        }
        double best=-1e20;
        int rad=radius(gear[0].body);
        double health=double(obs[0].hp+obs[0].shield)/max<i64>(1,obs[0].max_hp);
        double protect=clamp((.80-health)*2.+obs[0].bounty*.022,0.,1.55);
        bool hunt=remaining<410 && -lead>remaining/17.+3;
        if(hunt)protect*=.35;
        for(int k=-2;k<40;k++){
            Vec v;
            if(k==-2)v=home;
            else if(k==-1)v=self;
            else if(k==24)v=zone;
            else if(k>=37){
                int j=k-34;
                if(!hunt||!live(j)||p[j].y>68000)continue;
                v=p[j]+unit(self-p[j])*25000;
            }else if(k>=25){
                if(protect<.32&&!hunt)continue;
                double angle=(k-25)*6.28318530718/12;
                double r=25800;
                v=zone+Vec{cos(angle)*r,sin(angle)*r};
            }
            else{
                double angle=(k%12)*6.28318530718/12.;
                double r=k<12?16800:9200;
                v=zone+Vec{cos(angle)*r,sin(angle)*r};
            }
            if(!game.point_legal_for_unit(v.x,v.y,rad+100,false))continue;
            double zoneDist=length(v-zone);
            double val=-length(v-home)*.00045 -length(v-self)*.00040;
            if(zoneDist>17900+rad){
                double cost=inside==enemyIn||inside+1==enemyIn?33.:22.;
                if(protect>1.0)cost*=.65;
                if(hunt)cost*=.25;
                val-=cost+max(0.,zoneDist-18000)*(hunt?.0004:.0013);
            }
            if(!cozy)val-=max(0.,v.y+3500)*.00055;
            double bestFire=0,pressure=0;
            for(int j=3;j<6;j++)if(live(j)){
                Vec enemy=forecast(j,8);
                double d=length(v-enemy);
                if(gear[j].main_w==WEP_BLADE||gear[j].sub_w==WEP_BLADE){
                    pressure+=max(0.,25000-d)*(gear[j].main_w==WEP_BLADE?.0018:.0008);
                }
                bool los=clearShot(v,enemy);
                if(!los)continue;
                if(d<81000 && p[j].y<70500){
                    double fire=clamp(33.-d*.00040,4.,29.);
                    if(gear[j].body==BODY_SMALL)fire+=3;
                    if(obs[j].hp<5000)fire+=7;
                    if(hunt)fire+=obs[j].bounty*1.5+max(0.,22.-d*.0004);
                    bestFire=max(bestFire,fire);
                }
                if(d<79000 && (gear[j].main_w==WEP_SNIPER||gear[j].sub_w==WEP_SNIPER)){
                    double shots=gear[j].main_w==WEP_SNIPER?1.:.62;
                    pressure+=shots*(3.+14.*protect);
                    if(length(p[j]-Vec{0,86600})<18200)pressure+=18;
                }
                if(d<50000 && gear[j].main_w==WEP_ENERGY)pressure+=5.+16*protect;
            }
            val+=bestFire-pressure;
            for(int j=1;j<3;j++)if(live(j)){
                double d=length(v-p[j]);
                val-=max(0.,10400-d)*.0014;
                if(d>35000 && d<65000)val-=(d-35000)*.00013;
            }
            if(length(v-anchor)<2000 && cozy)val+=3;
            if(hunt && bestFire<5)val-=42;
            if(protect>.7){
                bool support=false;
                for(int j=1;j<3;j++)if(live(j) && (gear[j].main_w==WEP_STAFF||gear[j].sub_w==WEP_STAFF) && length(p[j]-v)<36500)support=true;
                if(!support)val-=9;
            }
            if(val>best){best=val;anchor=v;}
        }
        return anchor;
    }

    bool withdrawal=false;
    Vec objective(Vec self,int hpOn,int hpTimer,int spOn,int spTimer,i64 left,i64 myScore,i64 oppScore){
        Vec dest=strategicGoal(self,hpOn,hpTimer,spOn,spTimer);
        int nearby=0, friends=0;
        for(int j=3;j<6;j++)if(live(j)&&length(self-p[j])<53000)nearby++;
        for(int j=1;j<3;j++)if(live(j)&&length(self-p[j])<43000)friends++;
        double deficit=double(obs[0].hp+obs[0].shield)/max<i64>(1,obs[0].max_hp);
        bool guaranteed=myScore-oppScore>left/16+16 && left<180;
        Vec spawn{(seat-1)*3400.,-73500.};
        if(guaranteed || (length(self-spawn)<35000 && deficit<.52 && nearby>0)
           ||(self.y<-19000 && deficit<.40&&nearby>friends))withdrawal=true;
        if(!guaranteed&&(deficit>.92||self.y>0||left<120))withdrawal=false;
        if(withdrawal){itemGoal=0;return spawn;}
        if(itemGoal)return dest;
        int lane=laneForSeat();
        if(self.y<-29200 && lane!=1 && !itemGoal && tick<260){
            return {lane==0?-31700.:31800.,-20500};
        }
        Vec home=zonePosition(self,dest);
        return home;
    }
    struct Hazard {
        // kinds are moving missile, projected shot, laser, and trap.
        int kind;
        Vec start,v;
        double first,last,width,cost;
    };
    vector<Hazard> hazards;
    double dToSelfAngle(Vec origin,Vec ray,Vec target)const{
        Vec delta=unit(target-origin);
        if(dot(ray,delta)<0)return 2;
        return abs(ray.x*delta.y-ray.y*delta.x);
    }
    void senseHazards(Vec self, const vector<ProjObs>& shots){
        hazards.clear();int r=radius(gear[0].body);
        for(auto& b:shots)if(b.team && b.kind!=3){
            Vec v{double(b.vx),double(b.vy)};
            Vec start=Vec{double(b.x),double(b.y)}+v*3;
            double eta=dot(self-start,v)/max(1.,dot(v,v));
            if(eta<-.5 || eta>27)continue;
            if(!clearShot(start,start+v*max(0.,eta-.5)))continue;
            hazards.push_back({0,start,v,0,25,double(r+b.radius-100),bulletDamage(b)*.0112});
        }
        for(int j=1;j<6;j++)if(live(j)){
            const auto& e=obs[j];int w=e.windup_kind;
            if(w==5 && e.windup_t>=4){
                Vec target{double(e.windup_arg0),double(e.windup_arg1)};
                hazards.push_back({3,target,{},double(e.windup_t-4),0,double(3200+r-100),75});
            }
            if(j<3)continue;
            if(w==6 || e.laser_t>0){
                i64 dir=w==6?e.windup_arg0:e.dir;
                Vec ray{cos_mdeg(dir)/10000.,sin_mdeg(dir)/10000.};
                double first=w==6?max(0.,double(e.windup_t)-4):0;
                double last=w==6?first+60:max(0.,double(e.laser_t)-3);
                hazards.push_back({2,p[j]+ray*radius(gear[j].body),ray,first,last,double(r+4000-100),10});
            }
            bool second=secondUntil[j]>=tick+3;
            if(w==3||w==4||second){
                i64 dir=second?e.dir:e.windup_arg0;
                Vec ray{cos_mdeg(dir)/10000.,sin_mdeg(dir)/10000.};
                if(length(self-p[j])>84000 || !clearShot(p[j],self))continue;
                double launch=second?max(-.3,double(secondUntil[j]-tick)-4):max(-2.,double(e.windup_t)-4-(16-earlyCharge[j]));
                double along=dot(self-p[j],ray);
                if(along<0)continue;
                double arrive=launch+max(0.,along-radius(gear[j].body))/5000;
                if(arrive<0 || arrive>32)continue;
                hazards.push_back({1,p[j],ray,arrive,0,double(r+450),second?24.:(launch<=2?36.:24.)});
                if(launch>=-1 && launch<=5 && dToSelfAngle(p[j],ray,self)<.39){
                    double d=length(self-p[j]);
                    Vec delta=p[0]-p[j];
                    Vec lead=forecast(0,min(20.,3+arrive))-p[j];
                    double reliability=1.;
                    for(int i=1;i<3;i++)if(live(i) && dToSelfAngle(p[j],ray,p[i])+.08<dToSelfAngle(p[j],ray,self))reliability=.5;
                    double lateral=abs(delta.x*ray.y-delta.y*ray.x);
                    if(lateral>r+500 && d<80000){
                        hazards.push_back({1,p[j],unit(delta),arrive,0,double(r+300),20*reliability});
                        if(length(lead-delta)>r)
                            hazards.push_back({1,p[j],unit(lead),arrive,0,double(r+300),13*reliability});
                    }
                }
            }
        }
    }

    Vec seenAt[6]{},hiddenGuess[6]{};
    int seenTick[6]={-500,-500,-500,-500,-500,-500};
    void updateHidden(){
        for(int j=3;j<6;j++){
            if(live(j)){seenAt[j]=p[j];seenTick[j]=int(tick);continue;}
            if(!obs[j].alive||tick-seenTick[j]>80||gear[j].main_w!=WEP_BLADE)continue;
            Vec origin=seenAt[j],target=origin;
            double best=1e12;
            for(int a=0;a<3;a++)if(live(a)){
                double cost=length(p[a]-origin)+double(obs[a].hp)*.22-obs[a].bounty*210;
                if(cost<best){best=cost;target=p[a];}
            }
            hiddenGuess[j]=origin+unit(target-origin)*min(length(target-origin),(tick-seenTick[j]+7)*double(body_base_speed(gear[j].body)));
        }
    }
    int nextCharge[6]{-1000,-1000,-1000,-1000,-1000,-1000};
    int beginCharge[6]{}, seenDouble[6]{-1000,-1000,-1000,-1000,-1000,-1000};
    int bladeStart[6]={-100,-100,-100,-100,-100,-100};
    int previousWind[6]{},previousKind[6]{},secondUntil[6]{},cloakUntil[6]{};
    bool hiddenLast[6]{};
    bool canHide(int j)const{return gear[j].move_s==MOVE_STEALTH && cloakUntil[j]<=tick+12;}
    double earlyCharge[6]{16,16,16,16,16,16};
    void watchFire(int j,const vector<ProjObs>& shots){
        auto& e=obs[j];
        if(e.windup_kind==1 && previousKind[j]!=1)bladeStart[j]=int(tick)-4+int(e.windup_t);
        bool hidden=!e.visible && e.alive;
        if(hidden && !hiddenLast[j])cloakUntil[j]=int(tick)+418;
        hiddenLast[j]=hidden;
        if((e.windup_kind==3||e.windup_kind==4) && previousKind[j]!=e.windup_kind){
            beginCharge[j]=int(tick)-16+int(e.windup_t);
            nextCharge[j]=beginCharge[j]+(e.windup_kind==3?50:100);
        }
        for(const auto& b:shots)if(b.team && b.kind==2 && tick-seenDouble[j]>10){
            Vec v{double(b.vx),double(b.vy)},origin{double(b.x),double(b.y)};
            Vec muzzle=origin-v;
            if(length(p[j]-muzzle)<radius(gear[j].body)+900 &&
               abs(angle_diff_mdeg(e.dir,direction(v)))<16000)seenDouble[j]=int(tick);
        }
        if((previousKind[j]==3||previousKind[j]==4) && e.windup_kind!=previousKind[j] && live(j)){
            bool fired=false;
            for(auto& b:shots)if(b.team && b.kind==1 && length(p[j]-Vec{double(b.x),double(b.y)})<7600)fired=true;
            if(fired){
                double c=clamp(17.-previousWind[j],8.,16.);
                earlyCharge[j]=earlyCharge[j]*.75+c*.25;
                int refund=int((16.-c)*(previousKind[j]==3?1.25:2.5));
                nextCharge[j]=beginCharge[j]+(previousKind[j]==3?50:100)-refund;
                if(previousKind[j]==3 && (!longDuel || tick-seenDouble[j]>77))secondUntil[j]=int(tick)+6;
            }
        }
        if(!live(j))secondUntil[j]=-1;
        previousWind[j]=e.windup_t;previousKind[j]=e.windup_kind;
    }
    struct MotionPath {
        Vec start,velocity;
        bool bent=false;
        Vec pt[25]{};
        Vec at(double t)const{
            t=clamp(t,0.,24.);
            if(!bent)return start+velocity*t;
            int k=int(t);if(k==24)return pt[k];
            return pt[k]+(pt[k+1]-pt[k])*(t-k);
        }
    };
    void tracePath(MotionPath& path,Vec self,Vec v)const{
        path.start=self;path.velocity=v;path.bent=false;
        if(dot(v,v)<1 || walkable(self,self+v*24))return;
        path.bent=true;path.pt[0]=self;
        Unit trial;trial.radius=radius(gear[0].body);
        for(int k=1;k<=24;k++){
            Vec next=path.pt[k-1]+v;
            trial.x=llround(next.x);trial.y=llround(next.y);
            game.clamp_to_arena(trial,false);
            path.pt[k]={double(trial.x),double(trial.y)};
        }
    }
    double acuteRisk(const MotionPath& path,double horizon)const{
        double total=0;
        for(const auto& h:hazards){
            if(h.kind==0){
                double vv=dot(h.v,h.v);
                double time=dot(path.start-h.start,h.v)/max(1.,vv);
                if(time< -1||time>horizon+7)continue;
                for(int i=0;i<2;i++)time=dot(path.at(time+.5)-h.start,h.v)/max(1.,vv);
                if(time<-.05||time>horizon+.90)continue;
                time=clamp(time,0.,horizon+.95);
                double separation=length(path.at(floor(time)+1)-(h.start+h.v*time));
                total+=h.cost*clamp((h.width+600-separation)/670.,0.,1.)/(1.+.009*time);
            }else if(h.kind==3){
                if(h.first>horizon)continue;
                double d=length(path.at(h.first+1)-h.start);
                total+=h.cost*clamp((h.width+570-d)/650.,0.,1.);
            }else if(h.kind==1){
                if(h.first>horizon)continue;
                Vec delta=path.at(h.first+1)-h.start;
                double off=abs(delta.x*h.v.y-delta.y*h.v.x);
                total+=h.cost*clamp((h.width+1850-off)/1600.,0.,1.);
            }else{
                for(double t=h.first;t<=min(horizon,h.last);t+=3){
                    Vec delta=path.at(t+1)-h.start;
                    double along=dot(delta,h.v);
                    if(along< -800)continue;
                    double off=abs(delta.x*h.v.y-delta.y*h.v.x);
                    double sweep=max(0.,along)*.0029*min(18.,t-h.first+2);
                    total+=3*h.cost*clamp((h.width+1000+sweep-off)/1400.,0.,1.);
                }
            }
        }
        return total;
    }
    struct Steering {Action move;double stand=0,risk=0;};
    Steering steer(Vec self,Vec dest,const vector<ProjObs>& shots){
        const Unit& a=game.units[0];
        Vec zone{double(cfg.zone_x),0},way=route(self,dest).step;
        Vec desired=unit(way-self);
        senseHazards(self,shots);
        double speed=body_base_speed(a.lo.body)*(1+.5*(a.haste_t>0)+.5*(a.spawn_haste_t>0)+.5*(a.phantom_t>0));
        if(a.slow_t)speed*=1.-a.slow_pct*.01;
        if(a.deflect_t)speed*=.5;
        MotionPath path;
        tracePath(path,self,{});
        double stand=acuteRisk(path,23);
        Steering result{{},stand,stand};
        double best=-1e20;
        for(int k=-1;k<=20;k++){
            Vec heading;
            if(k<0)heading={};
            else if(k==20)heading=desired;
            else {double angle=k*6.28318530718/20;heading={cos(angle),sin(angle)};}
            Vec v=heading*speed;
            double horizon=18.;
            tracePath(path,self,v);
            Vec end=path.at(horizon);
            if(k>=0 && length(path.at(3)-self)<speed)continue;
            if(!NavGrid::inside_hex(cfg,end.x,end.y,a.radius))continue;
            double risk=acuteRisk(path,23);
            double distToWay=length(way-self);
            double val;
            if(length(way-dest)>50 || distToWay>speed*horizon)
                val=dot(end-self,desired)*.0024;
            else val=(distToWay-length(way-end))*.0019;
            if(k==20 && length(way-dest)>50)val+=6;
            if(!itemGoal && !withdrawal && length(self-zone)<23500){
                double phase=(tick+(seat+1)*67)*.038;
                Vec side{cos(phase),sin(phase)};
                double danger=0;
                for(int j=3;j<6;j++)if(live(j)&&length(self-p[j])<75000)
                    danger=max(danger,gear[j].main_w==WEP_SNIPER?1.:.55);
                val+=danger*(4.0*dot(heading,side)+3.0*length(heading));
            }
            double approach=0;
            for(int j=3;j<6;j++)if(live(j)){
                double before=length(self-p[j]);
                if(before>85000)continue;
                if(gear[j].main_w==WEP_BLADE||gear[j].sub_w==WEP_BLADE){
                    Vec projected=forecast(j,14);
                    double after=length(end-projected),d=length(self-projected);
                    double weight=gear[j].main_w==WEP_BLADE?1.:.42;
                    auto penalty=[](double distance){return max(0.,23100-distance)*.0029+max(0.,12500-distance)*.005;};
                    approach+=weight*(penalty(d)-penalty(after));
                }
                if(before<69000){
                    Vec sight=unit(self-p[j]);
                    double lateral=abs(v.x*sight.y-v.y*sight.x);
                    val+=lateral*(gear[j].main_w==WEP_SNIPER?.008:.003);
                }
            }
            for(int j=3;j<6;j++)if(!live(j)&&obs[j].alive && gear[j].main_w==WEP_BLADE && tick-seenTick[j]<58){
                double d=length(self-hiddenGuess[j]),next=length(end-hiddenGuess[j]);
                double loss=max(0.,18000.-next)-max(0.,18000.-d);
                val-=loss*.0023;
            }
            val+=approach;
            if(!itemGoal && !withdrawal){
                val-=max(0.,length(end-zone)-18000-a.radius+300)*.0018;
                for(int j=1;j<=2;j++)if(live(j))val-=max(0.,10000-length(end-p[j]))*.0011;
            }
            val-=risk*(a.bless_lock_t>20||a.invuln_t>18?.12:1.3);
            if(k>=0)val+=.55*dot(heading,unit(vel[0]));
            if(val>best){
                best=val;result.risk=risk;
                result.move=k<0?Action{}:Action{1,direction(heading),1000};
            }
        }
        return result;
    }


    Vec fromDir(i64 dir)const{return {cos_mdeg(dir)/10000.,sin_mdeg(dir)/10000.};}
    Action laser(Vec self,bool firing)const{
        const Unit& a=game.units[0];
        double best=-1e9;i64 dir=a.dir;
        int start=firing?1:20;
        for(int j=3;j<6;j++)if(live(j)){
            for(int t:{0,9,23}){
                Vec target=estimate(j,self,min(32,start+3+t)).pos;
                Vec ray=unit(target-self);i64 angle=direction(ray);
                double turn=abs(double(angle_diff_mdeg(a.dir,angle)));
                double score=0;
                for(int k=3;k<6;k++)if(live(k)){
                    auto& e=obs[k];
                    double hits=0;
                    for(int f:{0,8,16,25,36}){
                        double dt=3+start+f;
                        Vec pt=estimate(k,self,min(dt,31.)).pos;
                        Vec delta=pt-self;
                        double along=dot(delta,ray);
                        if(along<0 || along>141000 || e.invuln_t>dt || e.bless_t>dt+5)continue;
                        double lat=abs(ray.x*delta.y-ray.y*delta.x);
                        double width=4000+radius(gear[k].body);
                        double locked=max({double(e.stun_t),double(e.laser_t),double(e.windup_t)});
                        double chance=clamp((width+2400-lat)/2700.,0.,1.);
                        if(locked<dt && f>7)chance*=.65;
                        hits+=chance;
                    }
                    double weight=35+1800./(25+e.hp*.01)+e.bounty*.6;
                    if(length(p[k]-Vec{0,86600})<18300)weight*=.20;
                    score+=hits*weight;
                }
                if(firing)score/=1.+max(0.,turn-1800)*.00045;
                if(score>best)best=score,dir=angle;
            }
        }
        return (firing||best>108)?Action{7,dir}:Action{};
    }
    double incoming(int j,const vector<ProjObs>& shots)const{
        auto& ally=obs[j];Vec pos=p[j];double risk=0;
        for(const auto& b:shots)if(b.team){
            Vec origin{double(b.x),double(b.y)},v{double(b.vx),double(b.vy)};
            if(b.kind==3){
                if(b.target_slot==j && length(pos-origin)<45000)risk+=135;
                continue;
            }
            double t=dot(pos-origin,v)/max(1.,dot(v,v));
            if(t<0||t>14)continue;
            double gap=length(forecast(j,t)-origin-v*t);
            double chance=clamp((radius(gear[j].body)+1700-gap)/1500.,0.,1.);
            risk+=bulletDamage(b)*.011*chance;
        }
        for(int k=3;k<6;k++)if(live(k)){
            const auto& e=obs[k];double d=length(pos-p[k]);
            if(e.windup_kind==7&&e.windup_arg0==j&&e.windup_t+d/2000<46)risk+=120;
            if(e.windup_kind==8&&e.windup_arg0==j)risk+=64;
            if((e.windup_kind==6||e.laser_t>0)&&d<132000){
                Vec ray=fromDir(e.windup_kind==6?e.windup_arg0:e.dir);
                Vec delta=pos-p[k];
                if(dot(delta,ray)>0 && abs(ray.x*delta.y-ray.y*delta.x)<5200)risk+=70;
            }
            if((e.windup_kind==3||e.windup_kind==4)&& d<80000){
                Vec ray=fromDir(e.windup_arg0),delta=pos-p[k];
                if(dot(delta,ray)>0 && abs(ray.x*delta.y-ray.y*delta.x)<3500)risk+=29;
            }
            if(d<11500 && (gear[k].main_w==WEP_BLADE||gear[k].sub_w==WEP_BLADE))risk+=20;
        }
        if(ally.invuln_t>16||ally.bless_t>24)return 0;
        return risk;
    }
    Action special(Vec self,const vector<ProjObs>& shots)const{
        const Unit& a=game.units[0];
        if(a.lo.ult_s==ULT_LASER){
            if(a.hp<6500 && incoming(0,shots)>39)return {};
            return laser(self,false);
        }
        if(a.lo.ult_s==ULT_BLESS){
            int pick=-1;double best=0,teamMissing=0;
            for(int i=0;i<3;i++)if(live(i))teamMissing+=min<double>(obs[i].max_hp*.3,obs[i].max_hp-obs[i].hp)*.01;
            for(int j=0;j<3;j++)if(live(j)&&obs[j].ult_target_cd[3]<=3&&length(forecast(j,3)-self)<59600){
                const auto& e=obs[j];double risk=incoming(j,shots);
                double life=(e.hp+e.shield)*.01;
                double urgency=(1-life/(e.max_hp*.01))*90+min(150.,risk)*.55;
                if(e.stun_t>9)urgency+=20;
                if(risk>life-3&&risk>26)urgency+=42;
                urgency+=teamMissing*.30+e.bounty*.55;
                if(urgency>best){best=urgency;pick=j;}
            }
            if(best>61 && pick>=0)return {7,pick};
        }else if(a.lo.ult_s==ULT_DEATH||a.lo.ult_s==ULT_PHANTOM){
            bool phantom=a.lo.ult_s==ULT_PHANTOM;
            int pick=-1;double best=-1e9;
            for(int j=3;j<6;j++)if(live(j)){
                const auto& e=obs[j];Vec enemy=forecast(j,3);double d=length(enemy-self);
                if(e.ult_target_cd[a.lo.ult_s]>3||d>(phantom?59300:79400)||
                   e.bless_t>24||e.invuln_t>24||length(enemy-Vec{0,86600})<19000)continue;
                double hp=(e.hp+e.shield)*.01;
                double value=phantom?70.:75.;
                if(phantom){
                    value+=gear[j].main_w==WEP_SNIPER?25:0;
                    if(e.unstop_t>18)value-=65;
                    for(int k=3;k<6;k++)if(k!=j&&live(k)&&length(p[k]-enemy)<12000)value-=12;
                }else{
                    value-=abs(hp-100)*.28;
                    if(hp<25)value-=28;
                    if(hp<=130)value+=20;
                    double back=abs(double(angle_diff_mdeg(e.dir,direction(enemy-self))));
                    if(hp>130&&back<58000)value+=15;
                    Vec ray=unit(enemy-self);
                    for(int k=3;k<6;k++)if(k!=j&&live(k)){
                        Vec dp=forecast(k,10)-self;
                        if(dot(dp,ray)>0 && dot(dp,ray)<d-2400 &&
                           abs(ray.x*dp.y-ray.y*dp.x)<radius(gear[k].body)+1800)value-=27;
                    }
                }
                value+=e.bounty*2.2-d*.00038;
                double arrival=(phantom?16.:21.+d/2000);
                double locked=max(double(e.stun_t),double(e.laser_t));
                if(canHide(j) && locked<arrival && e.windup_kind!=6)value-=64;
                if(!phantom){
                    if(e.growth_t>25 && hp>105 && hp<=130)value-=12;
                    if(hp-reservedDamage(j,min(25.,arrival))<23)value-=28;
                    if(locked>arrival-2)value+=16;
                    if(length(forecast(j,25)-Vec{0,86600})<17800)value-=48;
                }else if(a.cd_main>29 && a.hp>a.max_hp*.57 && !e.laser_t && e.windup_kind!=6){
                    value-=25;
                }
                if(value>best){best=value;pick=j;}
            }
            if(pick!=-1 && (best>29 || remaining<135 || a.hp<3700))return {7,pick};
        }
        return {};
    }
    // Orders below are evaluated for the execution tick after the three queued actions.
    Action choose(i64 left,i64 myScore,i64 oppScore,int hpOn,int hpTimer,int spOn,int spTimer,const vector<ProjObs>& shots){
        Unit& a=game.units[0];Vec self{double(a.x),double(a.y)};
        if(!a.alive||a.stun_t>0)return {};
        if(a.laser_t>0)return laser(self,true);
        double nearDist=1e9;
        for(int j=3;j<6;j++)if(live(j))nearDist=min(nearDist,length(p[j]-self));
        int windKind=(a.windup_kind==3||a.windup_kind==4)?a.windup_kind:0;
        double delay=windKind?max<i64>(0,a.windup_t-1):(a.double_fire_cd?0:15);
        int followCharge=clamp(int(a.double_charge_k)+max(0,3-int(a.double_fire_cd)),0,8);
        double followSpeed=a.double_fire_cd?3000+250*followCharge:5000;
        double followRange=a.double_fire_cd?48000+4000*followCharge:80000;
        if(a.double_fire_cd)delay=max(0,int(a.double_fire_cd)-3);
        Shot shot=bestShot(self,followSpeed,followRange,delay,windKind,a.dir);
        int foe=shot.target;shooting=foe;
        double dist=foe<0?1e9:length(p[foe]-self);
        Vec aim=foe<0?self+Vec{0,1}:shot.aim;
        i64 dir=direction(aim-self);
        Vec dest=objective(self,hpOn,hpTimer,spOn,spTimer,left,myScore,oppScore);
        auto movement=steer(self,dest,shots);
        double dodge=movement.stand-movement.risk;
        if(a.bless_lock_t>20||a.invuln_t>16)dodge*=.1;
        if(a.lo.move_s==MOVE_STEALTH && !a.bless_lock_t && a.invuln_t<6){
            bool imminent=false,locked=false;
            for(int j=3;j<6;j++)if(live(j) && (obs[j].windup_kind==7||obs[j].windup_kind==8) && obs[j].windup_arg0==0){
                locked=true;
                imminent |= obs[j].windup_t<=9;
            }
            for(const auto& b:shots)if(b.team && b.kind==3 && b.target_slot==0)imminent=true;
            if(a.stealth_t && (imminent||locked))return movement.move;
            if(imminent && a.cd_move<=1 && (!a.windup_t || windKind))return {ACT_MOVE_SKILL};
        }
        if(windKind && a.sp>=9995 && a.lo.ult_s==ULT_BLESS){
            Action save=special(self,shots);
            if(save.kind){
                int j=int(save.arg0);
                if(incoming(j,shots)>(obs[j].hp+obs[j].shield)*.01-6 && obs[j].bless_t<6)
                    return save;
            }
        }
        for(int j=3;j<6;j++)if(live(j) && gear[j].main_w==WEP_BLADE && !a.bless_lock_t && a.invuln_t<5){
            double d=length(self-p[j]),edge=a.radius+radius(gear[j].body)+6000;
            if(d>19700 || a.hp>a.max_hp*.91)continue;
            if(a.stealth_t && d<14500 && a.stealth_t>52 && a.hp<a.max_hp*.78 && movement.move.kind)return movement.move;
            if(a.lo.move_s==MOVE_STEALTH && a.cd_move<=1 && a.slow_t>23 && d<edge+5300 &&
               (!a.windup_t||windKind) && a.hp<a.max_hp*.82)return {ACT_MOVE_SKILL};
            if(tick-bladeStart[j]<26 || obs[j].stun_t>10 || a.recovery_t || (a.windup_t && !windKind))continue;
            Vec next=forecast(j,9);
            if(length(next-self)<edge+600 && movement.move.kind &&
               length(next-self-fromDir(movement.move.arg0)*(body_base_speed(a.lo.body)*6.))>edge+1550 &&
               (windKind?a.windup_t>4:a.cd_main<=2) && a.hp<a.max_hp*.76)return movement.move;
        }
        if(windKind && dodge> (a.windup_t<5?65:33) && movement.move.kind)return movement.move;
        if(windKind){
            int charge=17-int(a.windup_t);
            bool early=false;
            if(foe>=0 && charge>=8 && charge<16){
                double k=charge-8,reach=48000+4000*k+radius(a.lo.body);
                double flight=dist/(3000+250*k);
                bool back=abs(angle_diff_mdeg(obs[foe].dir,dir))<57000 && obs[foe].shield<=0;
                double damage=sniperDamage(int(k))*(back?1.5:1.);
                bool lethal=obs[foe].hp+obs[foe].shield<=damage;
                early=dist<reach-900 && (lethal || (dodge>22 && charge>=10));
                Lead now=estimate(foe,self,3+flight);
                i64 nowDir=direction(now.pos-self);
                double gap=length(now.pos-self), turns=abs(double(angle_diff_mdeg(a.dir,nowDir)));
                double locks=max({obs[foe].stun_t,obs[foe].laser_t,obs[foe].recovery_t,obs[foe].windup_t});
                bool stationary=locks>=2+flight && locks<3+flight+16-charge;
                double reserved=reservedDamage(foe,3+flight)*100;
                bool finish=damage+reserved>=obs[foe].hp+obs[foe].shield+180 && reserved<obs[foe].hp;
                bool pair=empoweredWind && gap<reach-1500 && obs[foe].hp+obs[foe].shield<damage+3150;
                early=turns<20000 && gap<reach-500 && clearShot(self,now.pos) &&
                      (early||finish||(stationary && (empoweredWind||charge>=10))||(pair && charge>=10));
                if(early)dir=nowDir;
            }
            if(foe>=0 && !early && a.windup_t>1){
                int side=((tick+a.windup_t+seat*13)/50)%2?1:-1;
                dir=norm_mdeg(dir+side*12000);
            }
            return {windKind==3?2:3,foe>=0?dir:a.dir,early?1:0};
        }
        if(a.double_fire_cd>0){
            bool aligned=foe>=0 && abs(angle_diff_mdeg(a.dir,dir))<19700;
            return {ACT_PRIMARY,foe<0?a.dir:dir,aligned && shot.chance>.18?1:0};
        }
        if(a.windup_t||a.recovery_t||a.dash_t)return {};
        if(a.sp>=9995 && !a.stealth_t){
            Action ult=special(self,shots);
            if(ult.kind && (dodge<50||a.lo.ult_s==ULT_BLESS))return ult;
        }
        if(a.lo.move_s==MOVE_STEALTH){
            bool marked=false,imminent=false;
            for(int j=3;j<6;j++)if(live(j)&&(obs[j].windup_kind==7||obs[j].windup_kind==8)&&obs[j].windup_arg0==0){
                marked=true;if(obs[j].windup_t<10)imminent=true;
            }
            for(const auto& b:shots)if(b.team && b.kind==3&&b.target_slot==0)imminent=true;
            if(a.stealth_t && (marked||imminent || (a.hp<5500 && a.stealth_t>52 && nearDist<35000)))return movement.move;
            if(a.cd_move<=1 && (imminent|| (a.hp<4200&&nearDist<21000)))return {5};
        }
        if(dodge>60 && movement.move.kind)return movement.move;
        if(a.cd_def<=1&&a.lo.def_s==DEF_GROWTH&&a.hp<a.max_hp-(nearDist<70000?2300:3900))return {6};
        if(a.lo.sub_w==WEP_STAFF && a.cd_gcd<=1 && a.cd_sub<=1){
            int ally=healTarget(self);
            if(ally>=0)return {ACT_SECONDARY,ally};
        }
        if(dodge>20 && movement.move.kind)return movement.move;
        if(withdrawal && a.hp<a.max_hp*.65 && self.y>-69500 && movement.move.kind && nearDist>11000)return movement.move;
        if(itemGoal && movement.move.kind && length(self-dest)>3400){
            int timer=itemGoal==1?hpTimer:spTimer;
            double eta=route(self,dest).distance/body_base_speed(a.lo.body);
            bool race=false;
            for(int j=3;j<6;j++)if(live(j)&&length(p[j]-dest)/body_base_speed(gear[j].body)<eta+40)race=true;
            bool weak=foe<0||obs[foe].hp>6400||dist>45500||shot.chance<.70;
            if((race||nearDist>49000) && eta+20>timer && weak){
                if(a.cd_move<=1 && a.lo.move_s==MOVE_HASTE && !a.spawn_haste_t)return {5};
                return movement.move;
            }
        }
        if(a.cd_skill<=1 && a.cd_main<67 && nearDist<89000)return {ACT_SKILL};
        if(a.growth_t>27 && a.hp<a.max_hp*.69 && tick-max(lastOffense,lastBodyHit)>22 &&
           (foe<0 || (obs[foe].hp>5600 && shot.chance<.69 && !obs[foe].laser_t)) &&
           nearDist>18500 && !a.double_ready_t && lead>=-12 && remaining>90)
            return movement.move;
        if(a.cd_gcd<=1 && foe>=0 && shot.chance>.21 && dist<83200){
            if(a.cd_main<=1)return {ACT_PRIMARY,dir};
            if(a.lo.sub_w==WEP_SNIPER && a.cd_sub<=1)return {ACT_SECONDARY,dir};
        }
        if(a.cd_move<=1 && a.lo.move_s==MOVE_HASTE && !a.spawn_haste_t && movement.move.kind &&
           (length(self-dest)>6000 || nearDist<62000 || a.slow_t>0))return {5};
        return movement.move;
    }
    Action play(i64 t,i64 left,i64 myScore,i64 oppScore,int hpOn,int hpTimer,int spOn,int spTimer,
                UnitObs* units,const vector<ProjObs>& shots){
        tick=t;obs=units;field=&shots;shooting=-1;remaining=left;lead=myScore-oppScore;
        for(int j=0;j<6;j++){
            p[j]=position(obs[j]);
            Vec diff=p[j]-last[j];last[j]=p[j];
            if(!live(j)||length(diff)>1550)vel[j]={};
            else vel[j]=length(diff)<5?vel[j]*.50:diff*.70+vel[j]*.30;
            if(j>=3){updateTrack(j,diff);watchFire(j,shots);}
        }
        updateHidden();
        predict(units);
        Action result=choose(left,myScore,oppScore,hpOn,hpTimer,spOn,spTimer,shots);
        const auto& a=game.units[0];
        if((result.kind==2 && gear[0].main_w==WEP_STAFF)||(result.kind==3 && gear[0].sub_w==WEP_STAFF)){
            lastHeal=int(t);healPlan=1+role(int(result.arg0));
        }
        bool aiming=(result.kind==2||result.kind==3) && (a.windup_kind==3||a.windup_kind==4||a.double_fire_cd|| (result.kind==2?gear[0].main_w:gear[0].sub_w)==WEP_SNIPER);
        int focus=aiming && shooting>=3?shooting-2:0;
        result.msg=obs[0].alive?(itemGoal|(focus<<2)|((t-lastHeal<4?healPlan:0)<<4)):0;
        pending[t%3]=result;
        return result;
    }
};

std::array<Loadout, 6> readLoadouts() {
    std::array<Loadout, 6> loadouts{};
    for (auto& loadout : loadouts) {
        std::cin >> loadout.body >> loadout.main_w >> loadout.sub_w
                 >> loadout.move_s >> loadout.def_s >> loadout.ult_s;
    }
    return loadouts;
}

void sendLoadout(const Loadout& loadout) {
    std::cout << loadout.body << ' ' << loadout.main_w << ' ' << loadout.sub_w << ' '
              << loadout.move_s << ' ' << loadout.def_s << ' ' << loadout.ult_s << std::endl;
}

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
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

    i64 round_idx, prev_my_score, prev_opp_score;
    std::cin >> round_idx >> prev_my_score >> prev_opp_score;
    const auto previous = readLoadouts();
    sendLoadout(round_idx>0 ? previous[0] : preset(slot_in_team));

    auto base = readLoadouts();
    std::cout << 0 << std::endl;
    int team_msgs[3];
    std::cin >> team_msgs[0] >> team_msgs[1] >> team_msgs[2];
    sendLoadout(draft(slot_in_team, base.data(), round_idx, prev_my_score, prev_opp_score));

    const auto finalLoadouts = readLoadouts();
    if (!std::cin) return 0;
    Bot bot(cfg, finalLoadouts.data(), slot_in_team);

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
        if (!std::cin) break;
        Action a = bot.play(t, left, my_sc, opp_sc, hp_on, hp_tmr, sp_on, sp_tmr, u, projs);
        std::cout << a.kind << ' ' << a.arg0 << ' ' << a.arg1 << " 0 " << a.msg << std::endl;
    }
    return 0;
}
