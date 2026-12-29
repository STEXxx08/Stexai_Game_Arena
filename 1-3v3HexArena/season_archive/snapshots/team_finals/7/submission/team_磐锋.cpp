// HexArena 3v3 p7 team entry. Each process reads its assigned seat.
#include "hexarena.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

using namespace hexarena;
using std::array;
using std::max;
using std::min;

namespace {

struct Vec {
    double x = 0, y = 0;
    Vec operator+(Vec b) const { return {x+b.x, y+b.y}; }
    Vec operator-(Vec b) const { return {x-b.x, y-b.y}; }
    Vec operator*(double f) const { return {x*f, y*f}; }
    double dot(Vec b) const { return x*b.x + y*b.y; }
    double cross(Vec b) const { return x*b.y - y*b.x; }
    double sq() const { return dot(*this); }
    double len() const { return std::sqrt(sq()); }
    Vec unit() const { return *this * (1.0 / max(1.0, len())); }
};
Vec pos(const UnitObs& u) { return {double(u.x), double(u.y)}; }
Vec pos(const ProjObs& p) { return {double(p.x), double(p.y)}; }
Vec fromAngle(i64 d) { return {cos_mdeg(d) * 0.0001, sin_mdeg(d) * 0.0001}; }
i64 angle(Vec p) { return atan2_mdeg(i64(p.y), i64(p.x)); }
double dist(Vec u, Vec v) { return (u-v).len(); }
double cap(double x, double a, double b) { return max(a, min(b,x)); }

struct Order {
    int act = ACT_NONE;
    i64 a = 0, b = 0;
};

// Visibility graph around the inflated walls and water rectangles.
struct Navigator {
    const Config& map;
    int radius;
    std::vector<Vec> nodes;
    std::vector<std::vector<double>> cost;
    mutable std::vector<double> ends;

    Navigator(const Config& cfg, int r) : map(cfg), radius(r) {
        auto corners = [&](const std::vector<Rect>& obstacles) {
            for (const Rect& w : obstacles) {
                for (i64 x : {w.x0-r-360, w.x1+r+360}) {
                    for (i64 y : {w.y0-r-360, w.y1+r+360}) {
                        if (legal({double(x), double(y)})) nodes.push_back({double(x), double(y)});
                    }
                }
            }
        };
        corners(map.walls);
        corners(map.waters);
        cost.assign(nodes.size(),std::vector<double>(nodes.size()));
        ends.resize(nodes.size());
        for (size_t i=0; i<nodes.size(); ++i) {
            for (size_t j=0; j<nodes.size(); ++j) {
                cost[i][j] = clear(nodes[i],nodes[j]) ? dist(nodes[i],nodes[j]) : 1e20;
            }
        }
        for (size_t k=0; k<nodes.size(); ++k)
            for (size_t i=0; i<nodes.size(); ++i)
                for (size_t j=0; j<nodes.size(); ++j)
                    cost[i][j] = min(cost[i][j],cost[i][k]+cost[k][j]);
    }

    bool legal(Vec a) const {
        if (!NavGrid::inside_hex(map,i64(a.x),i64(a.y),radius)) return false;
        auto blocked = [&](const std::vector<Rect>& obs) {
            for (const Rect& w : obs)
                if (a.x > w.x0-radius && a.x < w.x1+radius &&
                    a.y > w.y0-radius && a.y < w.y1+radius) return true;
            return false;
        };
        return !blocked(map.walls) && !blocked(map.waters);
    }
    bool clear(Vec a, Vec b) const {
        return !NavGrid::segment_hits_obstacle(map,i64(a.x),i64(a.y),i64(b.x),i64(b.y),radius-3,true);
    }
    Vec legalGoal(Vec a, Vec goal) const {
        if (legal(goal)) return goal;
        for (double offset : {1000.,2000.,3500.,5500.,8000.}) {
            Vec best=a;
            double closest=1e20;
            for (int dir=0;dir<16;++dir) {
                Vec option=goal+fromAngle(dir*22500)*offset;
                if (!legal(option)) continue;
                double distance=dist(a,option);
                if (distance<closest) closest=distance,best=option;
            }
            if (closest<1e20) return best;
        }
        return a;
    }
    Vec waypoint(Vec a, Vec goal, double* length=nullptr) const {
        goal=legalGoal(a,goal);
        if (clear(a,goal)) {
            if (length) *length=dist(a,goal);
            return goal;
        }
        double best = 1e19;
        Vec out = a;
        for (size_t j=0;j<nodes.size();++j)
            ends[j] = clear(nodes[j],goal) ? dist(nodes[j],goal) : 1e20;
        for (size_t i=0;i<nodes.size();++i) {
            if (!clear(a,nodes[i])) continue;
            double route = 1e20;
            for (size_t j=0;j<nodes.size();++j)
                route = min(route,cost[i][j]+ends[j]);
            double d = dist(a,nodes[i])+route;
            if (d < best) {
                best = d;
                out = nodes[i];
            }
        }
        if (length) *length=best;
        return out;
    }
};

bool reflectable(int kind) {
    return kind==0 || kind==1 || kind==PROJ_OVERLOADED_ENERGY;
}
double projectileWeight(int kind) {
    if (kind==0) return 1.0;
    if (kind==PROJ_OVERLOADED_ENERGY) return 1.4;
    return 3.5;
}
int bodyRadius(int b) { return b==BODY_LARGE ? 1500 : b==BODY_MEDIUM ? 1000 : 600; }
bool hasWeapon(const Loadout& lo, int w) { return lo.main_w==w || lo.sub_w==w; }
bool bladeFront(const Loadout& lo) { return lo.main_w==WEP_BLADE; }

Loadout initial(int slot) {
    if (slot==0) return {BODY_LARGE,WEP_SNIPER,WEP_STAFF,MOVE_STEALTH,DEF_GROWTH,ULT_DEATH};
    if (slot==1) return {BODY_LARGE,WEP_SNIPER,WEP_STAFF,MOVE_HASTE,DEF_GROWTH,ULT_DEATH};
    return {BODY_LARGE,WEP_SNIPER,WEP_STAFF,MOVE_HASTE,DEF_GROWTH,ULT_BLESS};
}

struct Track {
    Vec last{}, fast{}, smooth{}, cruise{};
    bool valid = false, jump = false;
    int moving = 0;
    i64 lastMainBlade=-1000;
    i64 lastSubBlade=-1000;
};

constexpr array<int,4> motionHorizons{3,5,8,12};

struct MotionExample {
    array<Vec,6> points{};
    int turn=-1;
    int context=-1;
};

// Accuracy of each movement model by observed activity and forecast horizon.
struct MotionMemory {
    array<array<MotionExample,4>,16> samples{};
    array<array<array<double,6>,4>,3> ratings{};

    MotionMemory() {
        for (auto& row:ratings) for (auto& horizon:row) horizon.fill(0.45);
    }
};

constexpr int sniperDamage(int charge=8) { return 2100+175*charge; }

struct Shot {
    i64 dir = 0;
    double value = 0;
    int target = -1;
    Vec impact{};
};

struct Bot {
    const Config& cfg;
    const array<Loadout,6>& los;
    const Loadout& kit;
    const int seat, radius;
    Navigator nav;
    const Vec zone, hpItem, spItem, home;
    const bool centralCover;
    int anchor=1;
    Obs o;
    array<Track,6> track{};
    array<MotionMemory,3> motion{};
    array<Order,3> queue{};
    array<Vec,6> p{}, vel{};
    array<int,6> r{};
    const UnitObs& me;
    Vec start{};
    double speed=0;
    int focus=-1, message=0;
    int bladeCount=0, sniperCount=0, heavyBlades=0, mobileSnipers=0;
    bool bladePressure=false;
    array<array<double,3>,2> itemDistances{};
    array<i64,2> itemEvalAt{{-100,-100}};
    int itemJob=0;  // 0: hold the formation, 1: health item, 2: SP item.
    i64 jobUntil=0;
    bool retreat=false, winZone=false, holdZone=false;
    double zoneUrgency=1.0;
    Vec firingPosition{};
    i64 positionEvalAt=-100;
    bool empoweredWindup=false;
    i64 previousEmpower=0;
    i64 previousDoubleReady=0;
    int previousWindup=0, previousWindupTicks=0;
    bool empoweredSniper=false;
    int firstShotCharge=8;
    i64 lastCombat=-1000;
    i64 lastBodyLoss=-1000;
    i64 previousHp=0;

    Bot(const Config& c, const array<Loadout,6>& l, int s)
        : cfg(c),los(l),kit(l[0]),seat(s),radius(bodyRadius(kit.body)),nav(c,radius),
          zone{double(c.zone_x),double(c.zone_y)},hpItem{double(c.hp_item_x),0},
          spItem{double(c.sp_item_x),0},home{0,-double(c.hex_h)+radius+800},
          centralCover(NavGrid::segment_hits_wall(c,c.zone_x,c.zone_y,c.zone_x,c.zone_y,radius)),me(o.units[0]) {
        for (int i=0;i<6;++i) r[i]=bodyRadius(los[i].body);
        if ((!bladeFront(los[1]) && bladeFront(los[2])) ||
            (bladeFront(los[1])==bladeFront(los[2]) && los[2].body<los[1].body)) anchor=2;
        for (int i=3;i<6;++i) {
            bladeCount+=los[i].main_w==WEP_BLADE;
            sniperCount+=los[i].main_w==WEP_SNIPER;
            mobileSnipers+=los[i].main_w==WEP_SNIPER && los[i].body!=BODY_LARGE;
            heavyBlades+=bladeFront(los[i]) && los[i].body==BODY_LARGE;
        }
        bladePressure=bladeCount>=2;
    }

    bool alive(int i) const { return o.units[i].visible && o.units[i].alive; }
    bool inZone(Vec a, int i) const { return dist(a,zone) <= cfg.zone_r+r[i]-100; }
    bool inZone(int i) const { return alive(i) && inZone(p[i],i); }

    void observe() {
        if (me.windup_kind==1 && me.windup_t>0 && previousWindup!=1)
            empoweredWindup=previousEmpower>1;
        if (me.windup_kind==3 && previousWindup!=3)
            empoweredSniper=previousDoubleReady>1;
        if (me.double_fire_cd==6 && previousWindup==3)
            firstShotCharge=std::clamp(9-previousWindupTicks,0,8);
        previousWindup=me.windup_t>0 ? me.windup_kind : 0;
        previousWindupTicks=int(me.windup_t);
        previousEmpower=me.empower_blade_t;
        previousDoubleReady=me.double_ready_t;
        if (!me.alive) {
            lastCombat=-1000;
            lastBodyLoss=-1000;
        } else {
            if (me.hp<previousHp && me.respawn_t==0) lastBodyLoss=o.t-1;
            const Order& action=queue[(o.t+2)%3];
            if (o.t>3 && ((action.act==ACT_PRIMARY && kit.main_w!=WEP_STAFF) ||
                (action.act==ACT_SECONDARY && kit.sub_w!=WEP_STAFF) ||
                (action.act==ACT_ULT && kit.ult_s!=ULT_BLESS))) lastCombat=o.t-1;
        }
        previousHp=me.hp;
        for (int i=0;i<6;++i) {
            const auto& u=o.units[i];
            p[i]=pos(u);
            Track& t=track[i];
            if (u.visible && u.alive && u.windup_t==4) {
                if (u.windup_kind==1) t.lastMainBlade=o.t-1;
                if (u.windup_kind==2) t.lastSubBlade=o.t-1;
            }
            if (!alive(i)) {
                t.valid=false;
                vel[i]={};
                continue;
            }
            Vec delta=p[i]-t.last;
            double maxMove = 1.6*body_base_speed(los[i].body)+800;
            t.jump=!t.valid || delta.sq()>maxMove*maxMove;
            if (t.jump) {
                t.fast={};
                t.smooth={};
                t.cruise={};
                t.moving=0;
            } else {
                t.fast=delta*0.72+t.fast*0.28;
                t.smooth=delta*0.24+t.smooth*0.76;
                if (delta.sq()>21000) t.cruise=delta*0.38+t.cruise*0.62;
                else t.cruise=t.cruise*0.983;
                t.moving=delta.sq()>70*70 ? min(8,t.moving+1) : max(0,t.moving-2);
            }
            vel[i]=t.fast;
            t.last=p[i];
            t.valid=true;
        }

        speed=body_base_speed(kit.body);
        speed*=1+0.5*(int(me.haste_t>4)+int(me.spawn_haste_t>4)+int(me.phantom_t>4));
        if (me.empower_blade_t>4) speed+=0.25*body_base_speed(kit.body);
        if (me.slow_t>4) speed-=0.26*body_base_speed(kit.body);
        speed=cap(speed,0.2*body_base_speed(kit.body),2.4*body_base_speed(kit.body));
        if (me.deflect_t>4) speed*=0.5;
        // Advance the orders already in flight before selecting the next one.
        start=p[0];
        const bool blade=me.windup_kind==1 || me.windup_kind==2;
        const bool sniper=me.windup_kind==3 || me.windup_kind==4;
        i64 facing=me.windup_arg0;
        int windupEnd=int(me.windup_t), blockedThrough=-1;
        for (int k=0;k<INPUT_DELAY;++k) {
            const Order& a=queue[(o.t+k)%INPUT_DELAY];
            if (me.stun_t>k+1 || me.laser_t>k+1 || blockedThrough>=k) continue;
            if (me.dash_t>k) {
                Vec next=start+fromAngle(me.dir)*P2_DASH_SPEED;
                if (NavGrid::inside_hex(cfg,i64(next.x),i64(next.y),radius) &&
                    !NavGrid::segment_hits_wall(cfg,i64(start.x),i64(start.y),i64(next.x),i64(next.y),radius-4))
                    start=next;
                continue;
            }
            double ratio=0;
            i64 direction=a.a;
            if (windupEnd>k) {
                if (blade) {
                    if (a.act==me.windup_kind+1) {
                        facing=norm_mdeg(facing+iclamp(angle_diff_mdeg(facing,a.a),-30000,30000));
                        direction=facing;
                        ratio=0.5*cap(a.b*0.001,0.0,1.0);
                    } else if (a.act==ACT_MOVE) {
                        ratio=0.5*((a.b>0 && a.b<1000) ? a.b*0.001 : 1.0);
                    }
                } else if (sniper && a.act!=ACT_NONE && a.act!=me.windup_kind-1) {
                    windupEnd=k;
                    blockedThrough=k+SNIPER_CANCEL_RECOVERY-1;
                }
            } else if (a.act==ACT_MOVE && me.recovery_t<=k+1) {
                ratio=(a.b>0 && a.b<1000) ? a.b*0.001 : 1.0;
            }
            if (ratio<=0) continue;
            Vec next=start+fromAngle(direction)*(speed*ratio);
            if (nav.legal(next) && nav.clear(start,next)) start=next;
        }
    }

    int motionLock(int i) const {
        const auto& u=o.units[i];
        return int(max({u.stun_t,u.recovery_t,u.windup_t,u.laser_t-1}));
    }

    int motionClass(int i) const {
        if (motionLock(i)>0) return 0;
        if (track[i].moving>=5 && vel[i].len()>170) return 1;
        return 2;
    }

    Vec predictSlide(int i, Vec offset) const {
        Vec src=p[i], dst=src+offset;
        if (offset.sq()<1) return src;
        auto legal=[&](Vec candidate) {
            return NavGrid::inside_hex(cfg,i64(candidate.x),i64(candidate.y),r[i]-2) &&
                !NavGrid::segment_hits_obstacle(cfg,i64(src.x),i64(src.y),i64(candidate.x),i64(candidate.y),r[i]-4,true);
        };
        if (legal(dst)) return dst;
        Vec partial=src;
        if (legal({dst.x,src.y})) partial={dst.x,src.y};
        if (std::abs(offset.y)>std::abs(partial.x-src.x) && legal({src.x,dst.y})) partial={src.x,dst.y};
        for (double frac : {0.65,0.37,0.18}) {
            if (offset.sq()*frac*frac<=(partial-src).sq()) break;
            Vec point=src+offset*frac;
            if (legal(point)) return point;
        }
        return partial;
    }

    array<Vec,6> motionModels(int i, double after) const {
        const auto& u=o.units[i];
        const Track& tr=track[i];
        int busy=motionLock(i);
        Vec base=p[i];
        if (u.dash_t>0) {
            Vec initial=fromAngle(u.dir)*P2_DASH_SPEED*min(double(u.dash_t),after);
            base=predictSlide(i,initial);
            if (after<=u.dash_t) return {base,base,base,base,base,base};
            busy=max(busy,int(u.dash_t));
        }
        double free=max(0.0,after-busy);
        if (free<=0.01) return {base,base,base,base,base,base};

        Vec observed=tr.fast*0.70+tr.smooth*0.30;
        Vec before=tr.cruise;
        double rate=body_base_speed(los[i].body);
        Vec intent{};
        if (bladeFront(los[i])) {
            double smallest=72000;
            for (int j=0;j<3;++j) if (alive(j) && dist(p[j],p[i])<smallest) {
                smallest=dist(p[j],p[i]);
                if (smallest>7000) intent=(p[j]-p[i]).unit()*rate*0.78;
            }
        } else if (dist(p[i],zone)>23000) {
            intent=(zone-p[i]).unit()*rate*0.58;
        } else {
            intent=(p[i]-zone).unit()*rate*0.35;
        }
        if (busy>0) {
            observed=tr.smooth*0.40;
            before=before*0.56;
            free*=0.86;
        }
        return {
            base,
            predictSlide(i,(base-p[i])+observed*free),
            predictSlide(i,(base-p[i])+tr.smooth*(free*(busy>0?0.50:1.0))),
            predictSlide(i,(base-p[i])+observed*min(0.62*free,8.3)),
            predictSlide(i,(base-p[i])+before*free),
            predictSlide(i,(base-p[i])+intent*free)
        };
    }

    // Score old predictions only when their future observations become visible.
    void updateMotion() {
        for (int i=3;i<6;++i) {
            if (!alive(i)) continue;
            MotionMemory& m=motion[i-3];
            if (!track[i].valid || track[i].jump) {
                m=MotionMemory{};
            }
            if (o.t%2!=0) continue;
            int now=int(o.t/2);
            for (int h=0;h<4;++h) {
                int look=motionHorizons[h];
                if (now>=look) {
                    const MotionExample& old=m.samples[(now-look)%16][h];
                    if (old.turn==now-look && old.context>=0) {
                        auto& ratings=m.ratings[old.context][h];
                        double range=r[i]+630.0;
                        double range2=range*range;
                        for (int k=0;k<6;++k) {
                            double err=(p[i]-old.points[k]).sq()/range2;
                            double actual=1/(1+err);
                            ratings[k]=ratings[k]*0.981+actual*0.019;
                        }
                    }
                }
                auto& snapshot=m.samples[now%16][h];
                snapshot.turn=now;
                snapshot.context=motionLock(i)>look*2-2 ? -1 : motionClass(i);
                if (snapshot.context>=0) snapshot.points=motionModels(i,look*2);
            }
        }
    }

    array<double,6> modelWeights(int i, double after) const {
        int h=after<7.0 ? 0 : after<13.0 ? 1 : after<20.0 ? 2 : 3;
        int c=motionClass(i);
        const auto& scores=motion[i-3].ratings[c][h];
        static constexpr double priors[3][6]={
            {0.31,0.11,0.10,0.11,0.23,0.14},
            {0.07,0.30,0.19,0.20,0.17,0.07},
            {0.35,0.13,0.11,0.19,0.12,0.10}
        };
        array<double,6> weight{};
        double total=0;
        for (int k=0;k<6;++k) {
            double learned=(heavyBlades>=2 ? 0.39 : 0.26)+scores[k];
            weight[k]=priors[c][k]*learned*learned*learned;
            total+=weight[k];
        }
        for (double& w:weight) w/=total;
        return weight;
    }

    Vec forecast(int i, double ticks, double momentum=1.0) const {
        const auto& u=o.units[i];
        double lock=max({double(u.stun_t),double(u.recovery_t),double(u.windup_t),double(u.laser_t-1)});
        Vec v=track[i].fast*0.70+track[i].smooth*0.30;
        if (u.dash_t>0) {
            Vec landing=p[i]+fromAngle(u.dir)*(P2_DASH_SPEED*min(ticks,double(u.dash_t)));
            if (ticks<=u.dash_t) return landing;
            return landing+fromAngle(u.dir)*(0.7*body_base_speed(los[i].body)*(ticks-u.dash_t)*momentum);
        }
        if (lock>0) {
            if (ticks<=lock+0.4) return p[i];
            v=track[i].smooth*0.55;
        }
        double dt=max(0.0,ticks-lock);
        Vec out=p[i]+v*(dt*momentum);
        if ((out-p[i]).sq()<500*500) return out;
        if (NavGrid::segment_hits_obstacle(cfg,i64(p[i].x),i64(p[i].y),i64(out.x),i64(out.y),r[i]-10,true) ||
            !NavGrid::inside_hex(cfg,i64(out.x),i64(out.y),r[i])) {
            Vec xOnly={out.x,p[i].y},yOnly={p[i].x,out.y};
            auto allowed=[&](Vec a) {
                return NavGrid::inside_hex(cfg,i64(a.x),i64(a.y),r[i]) &&
                    !NavGrid::segment_hits_obstacle(cfg,i64(p[i].x),i64(p[i].y),i64(a.x),i64(a.y),r[i]-10,true);
            };
            if (std::abs(v.y)>=std::abs(v.x) && allowed(yOnly)) return yOnly;
            if (allowed(xOnly)) return xOnly;
            if (allowed(yOnly)) return yOnly;
            return p[i];
        }
        return out;
    }

    double targetWeight(int i) const {
        const auto& u=o.units[i];
        double score=1.0+(1.0-double(u.hp+u.shield)/(u.max_hp+3500.0))*0.8;
        score+=(o.left<250 && heavyBlades<2 ? 0.053 : 0.035)*u.bounty + (inZone(i)?0.21:0.0);
        score+=bladeFront(los[i]) && dist(p[i],p[0])<14000 ? 0.35 : 0;
        if (los[i].main_w==WEP_STAFF) score+=0.15;
        if (u.grievous_t<18 && (hasWeapon(los[i],WEP_STAFF) || u.growth_t>14)) score+=0.14;
        if (u.bless_t>6 && u.hp<2000) score*=0.28;
        if (u.y>cfg.hex_h-cfg.spawn_r && p[i].sq()>0 &&
            dist(p[i],{0,double(cfg.hex_h)})<cfg.spawn_r) score*=0.44;
        for (int j=1;j<3;++j) {
            if (!alive(j)) continue;
            const double d=dist(p[j],p[i]);
            const auto& ally=o.units[j];
            if ((ally.msg&7)==i+1 && d<44000) score+=bladeFront(los[j]) && d<13500 ? 0.38 : 0.21;
            if (!centralCover && (ally.windup_kind==3 || ally.windup_kind==4 ||
                                 ally.windup_kind==WINDUP_DOUBLE_SNIPER) && ally.windup_t>0 && d<64000) {
                const Vec ray=fromAngle(ally.windup_arg0);
                const Vec projected=forecast(i,min(23.0,ally.windup_t+d/4800.0))-p[j];
                if (projected.dot(ray)>1200 && std::abs(projected.cross(ray))<4300 &&
                    !NavGrid::segment_hits_wall(cfg,ally.x,ally.y,u.x,u.y,430)) score+=0.29;
            }
        }
        return score;
    }

    i64 reachableAim(i64 requested, int delay, bool piercing, int bulletSpeed) const {
        if (bulletSpeed==2000 || delay<3) return requested;
        int act=0;
        i64 current=me.dir;
        if (me.windup_kind==WINDUP_DOUBLE_SNIPER && piercing) {
            act=ACT_PRIMARY;
            current=me.windup_arg0;
        }
        else if (me.windup_t>0 && (me.windup_kind==3 || me.windup_kind==4)) {
            act=me.windup_kind-1;
            current=me.windup_arg0;
        }
        if (!act) return requested;
        for (int k=0;k<3;++k) {
            const Order& pending=queue[(o.t+k)%3];
            if (pending.act!=act) continue;
            i64 diff=angle_diff_mdeg(current,pending.a);
            current=norm_mdeg(current+iclamp(diff,-10000,10000));
        }
        i64 maxTurn=i64(10000)*max(1,delay-2);
        return norm_mdeg(current+iclamp(angle_diff_mdeg(current,requested),-maxTurn,maxTurn));
    }

    Shot aimBullet(Vec from, int delay, int bulletSpeed, int range, int damage, bool piercing) const {
        Shot best;
        int rad=bulletSpeed==2000 ? 500 : 400;
        for (int i=3;i<6;++i) {
            if (!alive(i)) continue;
            const auto& u=o.units[i];
            const Track& tr=track[i];
            double d=dist(from,p[i]);
            if (d>range+radius+r[i]+delay*1000+3000 || d<100) continue;
            double flight=max(0.0,(d-radius-100)/bulletSpeed+0.42);
            Vec lead=forecast(i,delay+flight);
            flight=max(0.0,(dist(from,lead)-radius-100)/bulletSpeed+0.42);
            double time=delay+flight;
            if (u.invuln_t>time || (u.bless_t>time && u.hp<600)) continue;

            const double lock=motionLock(i);
            const double free=max(0.0,time-lock);
            const double size=r[i]+rad-100;
            const double bodySpeed=body_base_speed(los[i].body);
            array<Vec,6> states=motionModels(i,time);
            if (heavyBlades>=2) states[5]=states[1]*0.72+states[5]*0.28;
            array<double,6> weights=modelWeights(i,time);
            if (lock>=time-0.7 || free<1.3) weights={1,0,0,0,0,0};
            double speedFrac=cap(tr.fast.len()/bodySpeed,0,1.35);
            double moment=free*(65+speedFrac*21)+free*free*(los[i].body==BODY_SMALL?1.75:0.86);
            if (u.dash_t>=time || lock>=time) moment=140;
            double sigma=moment+size*0.83;

            Vec mean{};
            for (int k=0;k<6;++k) mean=mean+states[k]*weights[k];
            array<Vec,8> candidates={states[0],states[1],states[2],states[3],states[4],states[5],
                                     mean,states[1]*0.64+states[0]*0.36};
            double baseWeight=targetWeight(i);
            for (int c=0;c<8;++c) {
                Vec to=candidates[c];
                Vec ray=to-from;
                double distTo=ray.len();
                if (distTo<radius || distTo>range+radius+r[i]-50) continue;
                i64 rawAim=angle(ray);
                i64 aim=reachableAim(rawAim,delay,piercing,bulletSpeed);
                Vec dir=fromAngle(aim);
                double along=ray.dot(dir);
                if (along<radius) continue;
                double chance=0;
                for (int k=0;k<6;++k) {
                    Vec rel=states[k]-from;
                    double miss=rel.cross(dir);
                    double gap=max(0.0,rel.dot(dir)-range-radius-r[i]);
                    double z2=(miss*miss+gap*gap)/(sigma*sigma);
                    chance+=weights[k]/(1.0+1.35*z2+0.35*z2*z2);
                }
                chance*=size/(size+moment*0.80);
                if (chance<0.11) continue;
                double scaler=1.0;
                if (u.deflect_t>time-0.5 && fromAngle(u.deflect_dir).dot(dir*-1)>0.24) {
                    if (!piercing) continue;
                    scaler*=0.80;
                }
                if (u.shield<=0 && fromAngle(u.dir).dot(dir)>0.52) scaler*=1.32;
                double value=damage*scaler*chance*baseWeight;
                if (damage*(scaler+0.05)>=u.hp+u.shield && u.bless_t<=time) value+=damage*0.38*chance;
                if (value<=best.value) continue;
                Vec muzzle=from+dir*(radius+100);
                Vec inside=from+dir*(along-min<double>(r[i]*0.58,along-radius));
                if (NavGrid::segment_hits_wall(cfg,i64(muzzle.x),i64(muzzle.y),i64(inside.x),i64(inside.y),rad)) continue;
                for (int j=3;j<6;++j) {
                    if (j==i || !alive(j)) continue;
                    double along=(p[j]-from).dot(dir);
                    if (along<radius || along>distTo-r[i]-r[j]/2) continue;
                    Vec at=forecast(j,delay+max(0.0,(along-radius)/bulletSpeed+0.42));
                    if (std::abs((at-from).cross(dir))<r[j]+rad) {
                        if (piercing) value*=0.72;
                        else if (o.units[j].deflect_t>delay+along/bulletSpeed) value*=0.18;
                        else value*=0.81;
                    }
                }
                if (value>best.value) best={aim,value,i,to};
                if (lock>=time-0.8 && std::abs(ray.cross(dir))<100) break;
            }
        }
        return best;
    }

    Shot aimBlade(Vec from, int delay, bool empowered) const {
        Shot best;
        array<Vec,6> at{};
        for (int i=3;i<6;++i) at[i]=forecast(i,delay);
        for (int i=3;i<6;++i) {
            if (!alive(i) || dist(from,at[i])>6000+radius+r[i]+700) continue;
            Vec direction=(at[i]-from).unit();
            i64 d=angle(direction*100000);
            Vec origin=from+direction*radius;
            double score=0;
            for (int j=3;j<6;++j) {
                if (!alive(j) || o.units[j].invuln_t>delay) continue;
                Vec delta=at[j]-origin;
                double reach=5900+r[j], length=delta.len();
                if (length>reach+600 || (length>r[j] && delta.dot(direction)<0.27*length)) continue;
                double factor=cap((reach+600-length)/950,0,1);
                const auto& target=o.units[j];
                bool frontGuard=target.deflect_t>delay && fromAngle(target.deflect_dir).dot(delta.unit()*-1)>0.26;
                if (frontGuard) factor*=0.20;
                double worth=(empowered?5500:3500)*targetWeight(j);
                if (empowered) {
                    double heal=min<double>(2000.0,max<i64>(0,me.max_hp-me.hp));
                    worth+=heal*(me.grievous_t>delay ? 0.43 : 0.72);
                    if (!frontGuard && target.unstop_t<=delay && target.windup_t>delay) worth+=1450;
                }
                score+=worth*factor;
            }
            if (score>best.value) best={d,score,i,at[i]};
        }
        return best;
    }

    // Forecast the next steps of visible enemy shots without assuming a future enemy action.
    struct FlyingThreat {
        Vec origin{}, step{};
        double reach=0, strength=0;
        int end=0, kind=0;
    };
    std::vector<FlyingThreat> threats;

    void scanThreats() {
        threats.clear();
        for (const auto& pr:o.projs) {
            if (pr.team==me.team || pr.kind==3) continue;
            Vec origin=pos(pr), v{double(pr.vx),double(pr.vy)};
            double speedSquared=v.sq();
            if (speedSquared<1 || (origin-start).sq()>80000.0*80000.0) continue;
            double approach=(start-origin).dot(v)/speedSquared;
            if (approach<0 || approach>16.5) continue;
            double near=dist(origin+v*approach,start);
            if (near>15500) continue;
            int last=14;
            if (NavGrid::segment_hits_wall(cfg,pr.x,pr.y,i64(origin.x+v.x*last),
                                             i64(origin.y+v.y*last),pr.radius)) {
                int lo=0, hi=last;
                while (lo<hi) {
                    int mid=(lo+hi+1)/2;
                    if (NavGrid::segment_hits_wall(cfg,pr.x,pr.y,i64(origin.x+v.x*mid),
                                                      i64(origin.y+v.y*mid),pr.radius)) hi=mid-1;
                    else lo=mid;
                }
                last=lo;
            }
            if (last<=3) continue;
            threats.push_back({origin,v,double(radius+pr.radius-100),
                               projectileWeight(pr.kind),last,pr.kind});
        }
    }

    double dodgeRisk(Vec step, int lock, int horizon=13) const {
        if (threats.empty() || me.invuln_t>=horizon+1) return 0;
        array<Vec,15> predicted{};
        Vec current=start;
        for (int k=3;k<=horizon;++k) {
            if (k>=3+lock) {
                Vec next=current+step;
                if (nav.legal(next)) current=next;
                else if (nav.legal({current.x+step.x,current.y})) current.x+=step.x;
                else if (nav.legal({current.x,current.y+step.y})) current.y+=step.y;
            }
            predicted[k]=current;
        }
        double damage=0;
        Vec heading=step.sq()>50*50 ? step.unit() : fromAngle(me.dir);
        for (const auto& threat:threats) {
            Vec direction=threat.step.unit();
            double mult=1;
            if (heading.dot(direction)>0.53 && me.shield==0) mult=1.42;
            if (me.deflect_t>horizon && reflectable(threat.kind) && heading.dot(direction*-1)>0.27) mult=0.11;
            double nearest=1e30;
            for (int k=max<i64>(3,me.invuln_t-1);k<=horizon && k<threat.end;++k) {
                Vec tail=threat.origin+threat.step*k;
                Vec rel=predicted[k]-tail;
                double ran=cap(rel.dot(threat.step)/threat.step.sq(),0,1);
                nearest=min(nearest,(rel-threat.step*ran).sq());
            }
            if (nearest<=(threat.reach+760)*(threat.reach+760)) {
                double probability=cap((threat.reach+760-std::sqrt(nearest))/890,0,1.0);
                damage+=probability*threat.strength*mult;
            }
        }
        return damage;
    }

    double projectileDanger(Vec from, Vec step, int lock, int horizon=14) const {
        double value=0;
        for (const auto& pr:o.projs) {
            if (pr.team==me.team || (pr.kind==3 && pr.target_slot!=0)) continue;
            Vec origin=pos(pr), v={double(pr.vx),double(pr.vy)};
            double speed2=v.sq();
            if (speed2<1 || (from-origin).sq()>79000.0*79000.0) continue;
            double arrival=(from-origin).dot(v)/speed2;
            if (arrival<1 || arrival>horizon+2) continue;
            if (pr.kind==3) {
                if (arrival<9 && me.stealth_t<=arrival && me.bless_t<=arrival) value+=8;
                continue;
            }
            Vec rel=origin+v*3.0-from;
            Vec vrel=v-step;
            double shift=cap(-rel.dot(v)/speed2,0,lock);
            double near=(rel+v*shift).len();
            Vec after=rel+v*lock;
            shift=cap(-after.dot(vrel)/max(1.0,vrel.sq()),0,max(0,horizon-lock-3));
            near=min(near,(after+vrel*shift).len());
            double reach=radius+pr.radius;
            if (near>reach+1250) continue;
            if (NavGrid::segment_hits_wall(cfg,pr.x,pr.y,i64(from.x),i64(from.y),pr.radius)) continue;
            double dmg=projectileWeight(pr.kind);
            if (me.deflect_t>arrival && reflectable(pr.kind) && fromAngle(me.dir).dot(v.unit()*-1)>0.28) dmg*=0.15;
            value+=dmg*cap((reach+1100-near)/1200.0,0,1.4);
        }
        return value;
    }

    double hazard(Vec from, Vec step, int lock) const {
        double risk=0;
        auto positionAt=[&](double ticks) { return from+step*cap(ticks-3-lock,0.0,14.0); };
        for (int i=3;i<6;++i) {
            if (!alive(i)) continue;
            const auto& u=o.units[i];
            if (u.windup_t>3 && u.windup_kind==5) {
                double at=u.windup_t-0.2;
                if (me.unstop_t<=at && me.deflect_t<=at) {
                    Vec trapPoint{double(u.windup_arg0),double(u.windup_arg1)};
                    double near=dist(positionAt(at),trapPoint);
                    risk+=4.4*cap((3900+r[0]-near)/1330,0,1.35);
                }
            }
            if (u.laser_t>4 || (u.windup_t>3 && u.windup_kind==6)) {
                int at=u.laser_t>4 ? 10 : int(u.windup_t)+2;
                Vec dir=fromAngle(u.laser_t>4?u.dir:u.windup_arg0);
                Vec offset=positionAt(at)-p[i];
                if (offset.dot(dir)>-1200 && offset.dot(dir)<141000) {
                    double near=std::abs(offset.cross(dir));
                    risk+=6.5*cap((4900+r[0]-near)/2350,0,1.5);
                }
            }
            if (u.windup_t>2 && u.windup_t<=12 && (u.windup_kind==3 || u.windup_kind==4)) {
                Vec dir=fromAngle(u.windup_arg0);
                Vec rel=from-p[i];
                double along=rel.dot(dir);
                if (along<0 || along>64000 || std::abs(rel.cross(dir))>6100) continue;
                if (NavGrid::segment_hits_wall(cfg,u.x,u.y,i64(from.x),i64(from.y),400)) continue;
                double at=u.windup_t-1+max(0.0,(along-r[i]-100)/4800);
                if (at<4 || (me.deflect_t>at && fromAngle(me.dir).dot(dir*-1)>0.26)) continue;
                double width=radius+900+180*max(0.0,double(u.windup_t)-4);
                double line=std::abs((positionAt(at)-p[i]).cross(dir));
                risk+=2.7*cap((width+1000-line)/max(1400.0,width),0,1.2);
            }
        }
        return risk;
    }

    double positionDanger(Vec to, int dt) const {
        double risk=0;
        for (int i=3;i<6;++i) {
            if (!alive(i)) continue;
            const auto& u=o.units[i];
            if (!hasWeapon(los[i],WEP_BLADE)) continue;
            double d=dist(to,forecast(i,dt));
            double buffer=bladeFront(kit) ? (me.hp>6500 ? 4800 : 6900) : (bladeFront(los[i]) ? 12800 : 9400);
            if (me.bless_t>20 && me.hp<2500) buffer-=2200;
            if (u.stun_t>dt+6 || u.windup_kind==5 || u.laser_t>dt+4) buffer-=3000;
            if (hasWeapon(kit,WEP_BLADE) && !bladeFront(los[i]) && me.hp>u.hp+1500) buffer-=3200;
            double cost=max(0.0,(buffer-d)/(bladeFront(kit) && me.hp>5400 ? 2750.0 : 2250.0));
            if (u.windup_t>0 && (u.windup_kind==1 || u.windup_kind==2) && u.windup_t<=dt+2)
                cost+=max(0.0,(8600-d)/1000.0);
            risk+=cost;
        }
        return risk;
    }

    bool wantsDeathEscape() const {
        for (int i=3;i<6;++i) {
            const auto& u=o.units[i];
            if (alive(i) && u.windup_t>0 && u.windup_arg0==0) {
                if (u.windup_kind==8 && u.windup_t<=9) return true;
                if (u.windup_kind==7 && u.windup_t<=7) return true;
            }
        }
        for (const auto& pr:o.projs)
            if (pr.kind==3 && pr.team!=me.team && pr.target_slot==0) return true;
        return false;
    }

    // Estimated pickup time with a preference for the current runner.
    int owner(Vec item, bool health, int other) {
        const int itemIndex=health ? 0 : 1;
        auto& lengths=itemDistances[itemIndex];
        if (o.t-itemEvalAt[itemIndex]>=12) {
            itemEvalAt[itemIndex]=o.t;
            for (int i=0;i<3;++i) {
                if (!alive(i)) continue;
                nav.waypoint(p[i],item,&lengths[i]);
            }
        }
        int best=-1;
        double lowest=1e9;
        for (int i=0;i<3;++i) {
            if (!alive(i) || i==other) continue;
            const auto& u=o.units[i];
            double speed=body_base_speed(los[i].body)*(i==0 && me.haste_t>12 ? 1.45 : 1);
            double route=lengths[i];
            if (route<100 && dist(item,p[i])>cfg.item_r) route=dist(item,p[i]);
            double eta=route/speed;
            if (health) eta-=double(u.max_hp-u.hp)/210;
            else eta+=max(0.0,(u.sp-7900)/125.0);
            if (bladeFront(los[i])) eta+=13;
            if ((u.msg>>6)==(health ? 1 : 2)) eta-=21;
            const int actualSeat=i==0 ? seat : i<=seat ? i-1 : i;
            eta+=actualSeat*0.01;
            if (eta<lowest) lowest=eta,best=i;
        }
        return best;
    }

    Vec selectFiringPosition(Vec standard, bool ahead) {
        if (o.t-positionEvalAt<12) return firingPosition;
        positionEvalAt=o.t;
        const double reach=cfg.zone_r-1100;
        array<Vec,28> options{};
        options[0]=nav.legalGoal(start,standard);
        options[1]=inZone(start,0) ? start : options[0];
        options[2]=inZone(firingPosition,0) ? firingPosition : options[0];
        options[3]=zone+Vec{0,-reach*0.67};
        for (int i=0;i<24;++i) {
            const double depth=i<12 ? 0.70 : 0.97;
            options[i+4]=zone+fromAngle((i%12)*30000)*reach*depth;
        }
        double best=-1e20;
        firingPosition=options[0];
        for (Vec at:options) {
            if (!nav.legal(at) || !inZone(at,0)) continue;
            double worth=-dist(at,standard)/16500.0-dist(at,start)/12500.0;
            double most=0, expected=0, closest=1e20, support=1e20;
            for (int i=3;i<6;++i) {
                if (!alive(i)) continue;
                double d=dist(at,p[i]);
                closest=min(closest,d);
                if (d>53000 || d<950 || o.units[i].invuln_t>18) continue;
                Vec rel=(p[i]-at).unit();
                Vec muzzle=at+rel*(radius+100);
                Vec target=p[i]-rel*(r[i]*0.42);
                if (NavGrid::segment_hits_wall(cfg,i64(muzzle.x),i64(muzzle.y),i64(target.x),i64(target.y),500))
                    continue;
                double value=(1.20+0.45*inZone(i)+0.32*(o.units[i].hp<6000))*
                             cap((55500-d)/34000.0,0.15,1.0);
                if (bladeFront(los[i])) value*=d<13500 ? 0.48 : 0.88;
                expected+=value;
                most=max(most,value);
            }
            for (int i=1;i<3;++i) {
                if (!alive(i)) continue;
                double sep=dist(p[i],at);
                support=min(support,sep);
                worth-=max(0.0,(5700-sep)/3500.0);
            }
            worth+=most*1.55+0.40*expected-positionDanger(at,13)*0.48;
            if (support<1e19) worth-=max(0.0,(support-22000)/8000.0);
            if (closest<8500 && me.hp<7500) worth-=1.2;
            if (ahead && me.hp>7400) worth+=cap((at.y-zone.y)/12500.0,-0.55,0.55);
            if (!nav.clear(start,at)) worth-=0.72;
            if (worth>best) best=worth,firingPosition=at;
        }
        return firingPosition;
    }

    bool shouldRunItem(Vec item, int kind, int ours, int theirs, int allies, double healthNeed) {
        if (seat!=1 || allies<3 || o.left<160 || me.hp<0.41*me.max_hp) return false;
        const bool life=kind==1;
        const bool present=life ? o.hp_item_on : o.sp_item_on;
        const i64 timer=life ? o.hp_item_timer : o.sp_item_timer;
        if (!present && timer>125) return false;
        if (life && healthNeed<2300 && !present) return false;
        if (!life && me.sp>=9000 && !present) return false;

        const double distance=dist(start,item);
        if (distance>62500) return false;
        int cover=0;
        for (int i=1;i<3;++i) {
            if (!alive(i)) continue;
            const double allyDistance=dist(p[i],item);
            const Vec heading=track[i].fast;
            const bool alreadyGoing=heading.len()>105 && (item-p[i]).unit().dot(heading.unit())>0.76;
            if (((o.units[i].msg>>6)==kind && allyDistance<distance+12000) ||
                (alreadyGoing && allyDistance<distance-7000 && allyDistance<38000))
                return false;
            cover+=inZone(i) || (dist(p[i],zone)<cfg.zone_r+5200 && !alreadyGoing);
        }
        const bool canSpare=(cover>=2 && theirs<=1) || (cover>=1 && theirs==0 && distance<40000);
        if (!canSpare && distance>14000) return false;
        if (o.my_score+18<o.opp_score && !canSpare && ours<=theirs) return false;
        if (life && healthNeed<1950 && canSpare==false) return false;

        owner(item,life,-1);
        const double baseSpeed=body_base_speed(kit.body);
        const bool sprint=kit.move_s==MOVE_HASTE && me.cd_move<18;
        const double pace=max(speed,baseSpeed*(sprint?1.32:0.89));
        const double reach=max(0.0,itemDistances[life ? 0 : 1][0]-cfg.item_r*0.75)/max(1.0,pace);
        if (reach>127 || (!present && timer>reach+21)) return false;

        double enemyEta=1e12;
        for (int i=3;i<6;++i) {
            if (!alive(i)) continue;
            const double enemyDistance=dist(p[i],item);
            const double estimate=max(0.0,enemyDistance-cfg.item_r)/body_base_speed(los[i].body);
            enemyEta=min(enemyEta,estimate);
        }
        if (itemJob==kind && jobUntil>o.t && reach<23 && enemyEta>reach) return true;
        return reach+9<enemyEta || (distance<8500 && me.hp>me.max_hp*0.67 && enemyEta>reach);
    }

    Vec strategicGoal() {
        int ours=0, theirs=0, allies=0;
        double nearest=1e9, hpValue=0, spValue=0;
        int nearTarget=-1;
        Vec enemyCenter{};
        int enemies=0;
        for (int i=0;i<3;++i) {
            if (!alive(i)) continue;
            ours+=inZone(i);
            ++allies;
            hpValue+=min<double>(o.units[i].max_hp*0.30,o.units[i].max_hp-o.units[i].hp);
            spValue+=std::abs(o.units[i].sp-8500)<2500 ? 1.0 : 0.15;
        }
        for (int i=3;i<6;++i) {
            if (!alive(i)) continue;
            theirs+=inZone(i);
            if (dist(p[i],zone)<43000) enemyCenter=enemyCenter+p[i],++enemies;
            double d=dist(p[i],start);
            if (d<nearest) nearest=d,nearTarget=i;
        }
        if (enemies) enemyCenter=enemyCenter*(1.0/enemies);
        const bool buffer=ours-inZone(0)>theirs;
        const bool needZone=ours<=theirs && (theirs>0 || o.t<300);
        const bool outnumbered=allies<2 && theirs>=2;
        const bool timeToContest=(o.left<380 && o.my_score<=o.opp_score+4) ||
            (ours<=theirs && o.left<850 && o.my_score+19<=o.opp_score);
        const double hpFrac=double(me.hp)/max<i64>(1,me.max_hp);
        const int oursWithout=ours-int(inZone(0));
        const bool controlMatters=oursWithout<=theirs || (ours<3 && o.my_score+13<o.opp_score);
        const bool safeToHold=(allies>=2 || theirs<=1) && (hpFrac>0.47 || me.bless_t>12 || me.invuln_t>8);
        holdZone=controlMatters && safeToHold && (theirs>=1 || ours<=1);
        winZone=!inZone(0) && holdZone;
        zoneUrgency=1.0+0.45*(ours<=theirs)+0.35*(o.my_score+10<o.opp_score);
        if (o.left<400 && timeToContest) zoneUrgency+=0.38;
        if (!centralCover && seat==1 && !timeToContest) zoneUrgency*=0.72;
        retreat=hpFrac<0.40 && nearest<29000 && me.growth_t<15 && me.bless_t<20 &&
            !timeToContest && (me.hp<4300 || outnumbered || allies==1);
        if (!timeToContest && !retreat && nearEnemy(start)>17500) {
            const bool life=shouldRunItem(hpItem,1,ours,theirs,allies,hpValue);
            const bool charge=!life && shouldRunItem(spItem,2,ours,theirs,allies,hpValue);
            if (life || charge) {
                if (itemJob!=(life?1:2)) jobUntil=o.t+105;
                itemJob=life?1:2;
                return life ? hpItem : spItem;
            }
        }
        const bool goHp=o.hp_item_on || (o.hp_item_timer<76 && hpValue>2600 && o.t>450);
        const bool goSp=o.sp_item_on || (o.sp_item_timer<62 && o.t>230);
        const int hpRunner=goHp ? owner(hpItem,true,-1) : -1;
        const int spRunner=goSp ? owner(spItem,false,hpRunner) : -1;
        const double hpDist=dist(start,hpItem), spDist=dist(start,spItem);
        auto safePickup=[&](Vec item, int itemType, double range) {
            if (timeToContest || (o.left<165 && range>8500)) return false;
            if (range<9200) return true;
            if (itemType==1 && hpFrac<0.39 && range<26000 && nearEnemy(item)>13500)
                return true;
            if (buffer && ours-int(inZone(0))>=2 && range<53000) return true;
            if (!centralCover && seat==1 && theirs==0 && allies>=2 &&
                ours-int(inZone(0))>=1 && nearest>32500 && range<43000 &&
                (itemType==2 || hpValue>2150)) return true;
            if (winZone || (inZone(0) && theirs>0)) return false;
            return theirs==0 && allies>=2 && ours>=1 && nearest>27000 &&
                (range<25500 || (itemType==2 && range<32000 && spValue>1.5));
        };
        if ((itemJob==1 && (!goHp || hpRunner!=0 || !safePickup(hpItem,1,hpDist))) ||
            (itemJob==2 && (!goSp || spRunner!=0 || !safePickup(spItem,2,spDist))) ||
            jobUntil<=o.t) itemJob=0;
        if (!itemJob) {
            if (hpRunner==0 && (hpValue>2400 || hpDist<8100) && safePickup(hpItem,1,hpDist)) itemJob=1;
            if (!itemJob && spRunner==0 && hpFrac>0.45 && safePickup(spItem,2,spDist)) itemJob=2;
            if (itemJob) jobUntil=o.t+80;
        }
        if (itemJob) return itemJob==1 ? hpItem : spItem;

        if (retreat && o.left>180) {
            winZone=false;
            if (goHp && hpDist<31000 && nearEnemy(hpItem)>12000 && (hpRunner==0 || hpRunner<0)) {
                itemJob=1;
                jobUntil=o.t+35;
                return hpItem;
            }
            if (p[0].y<zone.y-(cfg.hex_h+zone.y)*0.49 || outnumbered ||
                (me.hp<2300 && nearest<14000)) return home;
        }
        if (p[0].y<-cfg.hex_h+cfg.spawn_r-3500 &&
            hpFrac<0.76 && me.spawn_haste_t==0 && nearest>14000 && o.left>160) return home;

        double lateral=seat==0 ? -7200 : seat==1 ? 8200 : -400;
        double depth=seat==0 ? -5150 : seat==1 ? -4400 : -10700;
        if (bladePressure && !bladeFront(kit)) {
            lateral=seat==0 ? -12200 : seat==1 ? 11800 : -600;
            depth=seat==0 ? -9650 : seat==1 ? -10400 : -15300;
        }
        Vec goal=zone+Vec{lateral,depth};
        if (outnumbered && nearest<19500 && !timeToContest && o.my_score+35>=o.opp_score)
            goal=zone+Vec{lateral,-17800};
        if (bladeFront(kit) && nearTarget>=0 && !retreat) {
            int hunt=nearTarget;
            if (focus>=3 && alive(focus) && dist(start,p[focus])<nearest+5000) hunt=focus;
            double zoneDistance=dist(p[hunt],zone);
            if (zoneDistance<22000 || (buffer && zoneDistance<46000 && o.units[hunt].hp<5500)) {
                Vec toward=forecast(hunt,cap((dist(start,p[hunt])-4300)/max(350.0,speed),4.0,22.0));
                double desired=me.hp>5400 ? 2650 : 3750;
                goal=toward+(start-toward).unit()*desired;
            } else goal=zone+Vec{seat==0 ? -3300.0 : 3600.0,600};
        } else if (!outnumbered && !retreat && o.t>=110 && nearest<51000) {
            const bool push=needZone && allies>=2 && nearest>10000;
            if (!centralCover && seat==1 && alive(anchor) && nearTarget>=0 &&
                dist(p[anchor],zone)<cfg.zone_r*1.24 && dist(start,p[anchor])<31500 &&
                dist(p[nearTarget],p[anchor])<28000) {
                const Vec front=(p[nearTarget]-p[anchor]).unit();
                const Vec side{-front.y,front.x};
                const Vec left=p[anchor]-front*7400+side*7200;
                const Vec right=p[anchor]-front*7400-side*7200;
                auto support=[&](Vec at) {
                    if (!nav.legal(at) || !inZone(at,0)) return -1e10;
                    const bool open=!NavGrid::segment_hits_wall(cfg,i64(at.x),i64(at.y),
                                                               i64(p[nearTarget].x),i64(p[nearTarget].y),470);
                    return 1.15*open-dist(start,at)/12600.0-positionDanger(at,12)*0.5;
                };
                if (support(left)>support(goal)) goal=left;
                if (support(right)>support(goal)) goal=right;
            }
            goal=selectFiringPosition(goal,push);
        } else if (inZone(0) && nearest<34000 && theirs>0 && !needZone && enemies) {
            const Vec away=(start-enemyCenter).unit();
            goal=dist(start,zone)<cfg.zone_r*0.80 ? start : zone+away*(cfg.zone_r*0.66);
        }
        return goal;
    }

    Order move(Vec goal, double& dangerGain) const {
        Vec route=nav.waypoint(start,goal);
        Vec desired=route-start;
        double horizon=9;
        double look=speed*horizon;
        i64 base=desired.sq()>250*250 ? angle(desired) : me.dir;
        double stay=(sniperCount>0 ? 2.10*dodgeRisk({},0) : 1.58*projectileDanger(start,{},0))+
                    positionDanger(start,12)+hazard(start,{},0);
        double best=-stay;
        Order answer;
        for (int k=0;k<16;++k) {
            i64 d=norm_mdeg(base+k*22500);
            Vec dir=fromAngle(d);
            double step=speed;
            if (k==0 && desired.len()<look) step=max(55.0,desired.len()/5.0);
            step=min(step,speed);
            Vec next=start+dir*step;
            if (!nav.legal(next)) continue;
            Vec future=next;
            double bestLength=step*horizon;
            if (k==0) bestLength=min(bestLength,desired.len());
            for (double length : {bestLength,bestLength*0.60,bestLength*0.30}) {
                Vec end=start+dir*length;
                if (nav.legal(end) && nav.clear(start,end)) {
                    future=end;
                    break;
                }
            }
            double progress=(desired.len()-dist(future,route))/2050.0;
            double risk=(sniperCount>0 ? 2.10*dodgeRisk(dir*step,0) : 1.58*projectileDanger(start,dir*step,0))+
                        positionDanger(future,12)+hazard(start,dir*step,0);
            double zoneGain=0;
            if (!itemJob && !retreat) {
                const bool wasIn=inZone(start,0), willBeIn=inZone(future,0);
                if (wasIn && !willBeIn) zoneGain=holdZone ? -4.8*zoneUrgency : -1.55;
                if (!wasIn && willBeIn) zoneGain=holdZone ? 4.6*zoneUrgency : 2.6;
                if (holdZone && !wasIn && !willBeIn)
                    zoneGain=cap((dist(start,zone)-dist(future,zone))/2350.0,-1.7,1.7);
            }
            double crowd=0;
            for (int i=1;i<3;++i)
                if (alive(i)) {
                    double sep=dist(future,forecast(i,8));
                    crowd+=max(0.0,(radius+r[i]+1000-sep)/1800.0);
                }
            double value=progress+zoneGain-risk-crowd-0.03;
            if (value>best) {
                best=value;
                dangerGain=stay-risk;
                answer={ACT_MOVE,d,i64(cap(step*1000.0/max(1.0,speed),1.0,1000.0))};
            }
        }
        return answer;
    }

    double nearEnemy(Vec from) const {
        double d=1e9;
        for (int i=3;i<6;++i) if (alive(i)) d=min(d,dist(from,p[i]));
        return d;
    }

    Order deflect() const {
        double best=0;
        i64 direction=me.dir;
        for (const auto& pr:o.projs) {
            if (pr.team==me.team || !reflectable(pr.kind)) continue;
            Vec v{double(pr.vx),double(pr.vy)}, rel=start-pos(pr);
            double at=rel.dot(v)/max(1.0,v.sq());
            double offset=dist(rel,v*at);
            if (at<4.9 || at>16 || offset>radius+pr.radius+420) continue;
            if (NavGrid::segment_hits_wall(cfg,pr.x,pr.y,i64(start.x),i64(start.y),pr.radius)) continue;
            double value=projectileWeight(pr.kind)/(1+0.12*at);
            if (value>best) best=value,direction=angle(v*-1);
        }
        for (int i=3;i<6;++i) {
            if (!alive(i)) continue;
            const auto& u=o.units[i];
            if (u.windup_kind==5 && u.windup_t>=6 && u.windup_t<=14 && me.unstop_t<u.windup_t) {
                Vec target{double(u.windup_arg0),double(u.windup_arg1)};
                if (dist(start,target)<3150+radius && best<4.0) {
                    best=4.0;
                    direction=angle(p[i]-start);
                }
            }
            if (hasWeapon(los[i],WEP_BLADE) && me.unstop_t<5 && !u.invuln_t) {
                Vec future=forecast(i,8);
                double current=dist(p[i],start), predicted=dist(future,start);
                bool mainReady=los[i].main_w==WEP_BLADE && o.t-track[i].lastMainBlade>=31;
                bool subReady=los[i].sub_w==WEP_BLADE && o.t-track[i].lastSubBlade>=67;
                if ((mainReady || subReady) && current<11800 && predicted<8600 &&
                    (u.windup_t==0 || u.windup_t>4) && u.stun_t<=5 && best<2.65) {
                    best=2.65;
                    direction=angle(future-start);
                }
            }
            if (u.windup_t<5 || u.windup_t>10) continue;
            if (u.windup_kind==3 || u.windup_kind==4) {
                Vec rel=start-p[i], v=fromAngle(u.windup_arg0);
                if (rel.dot(v)>0 && rel.len()<51000 && std::abs(rel.cross(v))<3650 &&
                    !NavGrid::segment_hits_wall(cfg,u.x,u.y,i64(start.x),i64(start.y),400) && best<1.3)
                    best=1.3,direction=angle(p[i]-start);
            }
        }
        return best>0.80 ? Order{ACT_DEF_SKILL,direction} : Order{};
    }

    double helpingRisk(int ally, Vec from) const {
        double pressure=0;
        for (int i=3;i<6;++i) {
            if (!alive(i)) continue;
            const auto& foe=o.units[i];
            const double d=dist(from,forecast(i,9));
            if (foe.windup_kind==7 && foe.windup_arg0==ally && foe.windup_t<=15)
                pressure=max(pressure,3.0);
            if (foe.windup_kind==8 && foe.windup_arg0==ally && foe.windup_t<=9)
                pressure=max(pressure,2.15);
            if (bladeFront(los[i]) && d<13900 && foe.stun_t<10 && foe.laser_t<6) {
                const double close=cap((14300-d)/4800.0,0.0,1.25);
                pressure=max(pressure,close*(foe.recovery_t>3 ? 0.72 : 1.40));
            }
        }
        for (const auto& pr:o.projs) {
            if (pr.team==me.team) continue;
            const Vec delta=from-pos(pr);
            if (pr.kind==3) {
                if (pr.target_slot==ally && delta.len()<38000) pressure=max(pressure,3.1);
                continue;
            }
            if (pr.kind!=1 && pr.kind!=2) continue;
            const Vec velocity{double(pr.vx),double(pr.vy)};
            const double arrive=delta.dot(velocity)/max(1.0,velocity.sq());
            if (arrive<4 || arrive>15 || (delta-velocity*arrive).len()>r[ally]+820) continue;
            if (NavGrid::segment_hits_wall(cfg,pr.x,pr.y,i64(from.x),i64(from.y),pr.radius)) continue;
            pressure=max(pressure,1.35);
        }
        return pressure;
    }

    Shot staffHeal() const {
        Shot best;
        for (int i=0;i<3;++i) {
            if (!alive(i) || dist(start,forecast(i,3))>39400) continue;
            const auto& u=o.units[i];
            double amount=min<double>(u.max_hp-u.hp, staff_base_heal(u.max_hp)*(u.grievous_t>4?0.60:1.0));
            double urgency=1.0+max(0.0,0.9-double(u.hp)/u.max_hp)*0.72;
            const double enemy=nearEnemy(p[i]);
            if (i==0 && me.growth_t>18 && enemy>15000) urgency*=0.72;
            if (i!=0 && inZone(i) && enemy<19500 && u.hp<u.max_hp*0.68) urgency+=0.28;
            if (u.stun_t>4 && enemy<19000) urgency+=0.32;
            if (u.hp<0.72*u.max_hp && u.bless_t<12 && u.invuln_t<7) {
                const double threat=helpingRisk(i,forecast(i,6));
                urgency+=min(1.15,threat*0.54);
            }
            if (dist(p[i],{0,-double(cfg.hex_h)})<cfg.spawn_r-1700) urgency*=0.3;
            if (amount*urgency>best.value) best={i,amount*urgency,i,p[i]};
        }
        return best;
    }

    Shot trap() const {
        Shot best;
        for (int i=3;i<6;++i) {
            if (!alive(i)) continue;
            const auto& u=o.units[i];
            if (u.unstop_t>11 || u.deflect_t>12 || u.stun_t>29 || u.invuln_t>12) continue;
            Vec ahead=forecast(i,13);
            if (dist(start,ahead)>59000) continue;
            double rating=1.1+0.7*inZone(i)+0.55*(u.windup_t>8 || u.stun_t>8);
            for (int j=0;j<3;++j) {
                if (!alive(j)) continue;
                const auto& ally=o.units[j];
                const Vec point=j==0 ? start : forecast(j,13);
                if (dist(ahead,point)>3100+r[j]) continue;
                rating+=min<double>(ally.max_hp-ally.hp,1000+ally.max_hp*0.05)*0.00042;
                if (ally.grievous_t>13) rating+=0.55;
            }
            double d=dist(start,ahead);
            if (d<16500) rating+=0.35;
            for (int j=3;j<6;++j)
                if (j!=i && alive(j) && o.units[j].unstop_t<13 && dist(ahead,forecast(j,13))<3900) rating+=1.0;
            if (d>38000) rating-=0.4;
            if (track[i].moving>=6 && los[i].body==BODY_SMALL) rating-=0.4;
            if (rating>best.value) best={0,rating,i,ahead};
        }
        return best;
    }

    Vec laserForecast(int i, int dt) const {
        const auto& e=o.units[i];
        if (e.unstop_t>8 || e.deflect_t>8) return forecast(i,dt);
        for (int j=1;j<3;++j) {
            const auto& ally=o.units[j];
            if (!alive(j) || ally.windup_kind!=5 || ally.windup_t<1 || ally.windup_t>dt) continue;
            int at=int(ally.windup_t)-1;
            Vec landing=forecast(i,at);
            if (dist(landing,{double(ally.windup_arg0),double(ally.windup_arg1)})<r[i]+2700 &&
                dt<at+37) return landing;
        }
        return forecast(i,dt);
    }

    Shot aimLaser(bool active, bool preparing=false) const {
        int first=active ? 3 : preparing ? max(3,int(me.windup_t)-1) : 23;
        int horizon=active ? min<int>(34,me.laser_t-1) : preparing ? first+36 : 59;
        const i64 facing=preparing ? me.windup_arg0 : me.dir;
        const i64 turn=LASER_STEER_MDEG*max(1,first-2);
        double best=0;
        i64 bestDir=me.dir;
        int bestTarget=-1;
        array<array<Vec,16>,6> future{};
        int samples=0;
        for (int d=first;d<=horizon;d+=3) {
            for (int i=3;i<6;++i)
                if (alive(i)) future[i][samples]=laserForecast(i,d);
            ++samples;
        }
        for (int main=3;main<6;++main) {
            if (!alive(main)) continue;
            double d=dist(start,p[main]);
            if (d>91000 || d<1000) continue;
            for (int slice=0;slice<samples;slice+=2) {
                Vec rel=future[main][slice]-start;
                i64 centered=angle(rel);
                i64 width=atan2_mdeg(1930,i64(max(100.0,rel.len())));
                for (int offset=-1;offset<=1;++offset) {
                    i64 aim=norm_mdeg(centered+offset*width);
                    if (active || preparing) {
                        i64 diff=angle_diff_mdeg(facing,aim);
                        aim=norm_mdeg(facing+iclamp(diff,-turn,turn));
                    }
                    Vec dir=fromAngle(aim);
                    double value=0;
                    for (int i=3;i<6;++i) {
                        if (!alive(i)) continue;
                        const UnitObs& e=o.units[i];
                        double points=0;
                        for (int k=0;k<samples;++k) {
                            int t=first+k*3;
                            if (e.invuln_t>=t || (e.bless_t>=t && e.hp<2000)) continue;
                            Vec rpos=future[i][k]-start;
                            double forward=rpos.dot(dir)-radius;
                            if (forward<600 || forward>139000) continue;
                            double separation=std::abs(rpos.cross(dir));
                            double slack=4000+r[i]-180;
                            double aimLimit=active?std::min(2800.0,forward*k*0.0054):0;
                            double decay=std::exp(-(active ? 0.073 : 0.072)*k);
                            double chance=cap((slack+aimLimit+850-separation)/2700.0,0,1);
                            if (!active && e.stun_t<t && e.windup_t<t) {
                                double avoid=body_base_speed(los[i].body)*std::abs(vel[i].unit().cross(dir));
                                chance*=1/(1+avoid*0.00075*(k+1));
                            }
                            if (e.deflect_t>t && fromAngle(e.deflect_dir).dot(dir*-1)>0.25) chance*=0.2;
                            points+=3000*chance*decay;
                        }
                        double hp=e.hp+e.shield;
                        value+=min(hp+1000.0,points)*(0.95+0.025*e.bounty);
                        if (points>=hp && e.bless_t<first+12) value+=2400+e.bounty*70;
                    }
                    if (active || preparing) value-=0.045*std::abs(angle_diff_mdeg(aim,facing));
                    if (value>best) best=value,bestDir=aim,bestTarget=main;
                }
            }
        }
        return {bestDir,best,bestTarget,{}};
    }

    Order ultimate() {
        if (me.sp+(me.sp>0 ? 15 : 0)<cfg.sp_max || o.left<8) return {};
        for (const Order& a:queue) if (a.act==ACT_ULT) return {};
        if (kit.ult_s==ULT_BLESS) {
            double heal=0, best=0;
            int who=-1;
            for (int i=0;i<3;++i) {
                if (!alive(i)) continue;
                const auto& u=o.units[i];
                heal+=min<double>(u.max_hp-u.hp,u.max_hp*0.30)*(u.grievous_t>4 ? 0.60 : 1.0);
                if (u.ult_target_cd[ULT_BLESS]>4 || dist(start,p[i])>58000 || u.bless_t>15) continue;
                double enemy=nearEnemy(p[i]);
                double threat=(u.max_hp-u.hp)*(enemy<22000 ? 1.0 : 0.39);
                threat+=min<i64>(u.stun_t,38)*100+u.bounty*110;
                if (u.hp<4500 && enemy<18000) threat+=3600;
                for (int j=3;j<6;++j) {
                    const auto& e=o.units[j];
                    if (alive(j) && e.windup_t>0 && (e.windup_kind==7 || e.windup_kind==8) &&
                        e.windup_arg0==i) threat+=4600;
                }
                for (const auto& pr:o.projs)
                    if (pr.team!=me.team && pr.kind==3 && pr.target_slot==i) threat+=5700;
                if (threat>best) best=threat,who=i;
            }
            if (who<0 && heal>7500 && me.ult_target_cd[ULT_BLESS]<=4) who=0;
            if (who>=0 && (best>8200 || heal>5900 || (o.left<100 && heal>2500))) return {ACT_ULT,who};
            return {};
        }
        if (o.left<30) return {};
        if (kit.ult_s==ULT_LASER) {
            Shot line=aimLaser(false);
            double nearby=nearEnemy(start);
            double minValue=nearby<11000 ? 15700 : 10400;
            if (me.bless_t>30) minValue-=3800;
            if (nearby<7500 && me.hp<8500 && me.bless_t<=25) return {};
            if (line.value>minValue && positionDanger(start,13)<3.4)
                return {ACT_ULT,line.dir};
            return {};
        }
        double best=0;
        int target=-1;
        bool death=kit.ult_s==ULT_DEATH;
        for (int i=3;i<6;++i) {
            if (!alive(i)) continue;
            const auto& u=o.units[i];
            double d=dist(start,forecast(i,3));
            if (d>(death?77500:58700) || u.ult_target_cd[kit.ult_s]>4 || u.invuln_t>20 || u.bless_t>25) continue;
            bool claimed=false;
            for (int j=1;j<3;++j)
                if (los[j].ult_s==kit.ult_s && (((o.units[j].msg>>3)&7)==i+1)) claimed=true;
            if (claimed) continue;
            if (!death && u.unstop_t>15) continue;
            double score=targetWeight(i)+max(0.0,(61000-d)/52000);
            if (death && los[i].move_s==MOVE_STEALTH) score-=0.80;
            if (death && u.hp+u.shield<12800) score+=0.85;
            if (death && u.hp+u.shield<3000) score-=0.80;
            if (death && u.y>44000 && vel[i].y>220) score-=1.0;
            if (!death && u.hp<6800) score+=0.40;
            if (!death && bladeFront(kit) && los[i].main_w==WEP_STAFF && d<44500) score+=0.46;
            if (!death && u.y>cfg.hex_h-cfg.spawn_r) score-=2.0;
            if (score>best) best=score,target=i;
        }
        if (target>=0 && best>(o.left<210 && heavyBlades<2 ? (death?1.72:1.53) : (death?2.10:1.82)) &&
            (nearEnemy(start)>9400 || me.hp>6800 || me.bless_t>25) && positionDanger(start,14)<3.5) {
            message|=(target+1)<<3;
            return {ACT_ULT,target};
        }
        return {};
    }

    bool pending(int act) const {
        for (const auto& a:queue) if (a.act==act) return true;
        return false;
    }

    Order choose() {
        observe();
        if (sniperCount>0) scanThreats();
        updateMotion();
        focus=-1;
        message=0;
        retreat=false;
        winZone=false;
        holdZone=false;
        if (!me.alive) {
            itemJob=0;
            return {};
        }

        for (const Order& a:queue) {
            if (a.act==ACT_ULT && kit.ult_s!=ULT_LASER && kit.ult_s!=ULT_BLESS && a.a>=3 && a.a<=5)
                message|=(int(a.a)+1)<<3;
        }
        if (me.laser_t>3) {
            Shot shot=aimLaser(true);
            focus=shot.target;
            return {ACT_ULT,focus>=0 ? shot.dir : me.dir};
        }
        if (me.stun_t>3 || me.dash_t>3) return {};
        if (me.windup_t>0) {
            if (me.windup_kind==WINDUP_DOUBLE_SNIPER) {
                if (me.windup_t<=INPUT_DELAY) return {};
                const int fullCharge=min(8,firstShotCharge+2);
                Shot full=aimBullet(start,int(me.windup_t)-1,3000+250*fullCharge,
                                    48000+4000*fullCharge,sniperDamage(fullCharge),true);
                if (me.windup_t>4) {
                    const int earlyCharge=min(8,firstShotCharge+6-int(me.windup_t));
                    Shot early=aimBullet(start,3,3000+250*earlyCharge,
                                         48000+4000*earlyCharge,sniperDamage(earlyCharge),true);
                    if (early.target>=0 && early.value>2400 &&
                        (early.value>full.value*1.08 ||
                         (o.units[early.target].hp<sniperDamage(earlyCharge) &&
                          (nearEnemy(start)<12500 || early.value>full.value*0.88)))) {
                        focus=early.target;
                        return {ACT_PRIMARY,early.dir,1};
                    }
                }
                if (full.value<430 && projectileDanger(start,{},0,12)>3.8 &&
                    !pending(ACT_PRIMARY)) return {ACT_MOVE,me.dir};
                focus=full.target;
                return {ACT_PRIMARY,focus>=0 ? full.dir : me.windup_arg0};
            }
            if (me.windup_kind==6) {
                if (me.windup_t<=INPUT_DELAY || pending(ACT_CANCEL_LASER)) return {};
                Shot line=aimLaser(false,true);
                if (line.value<1800 && nearEnemy(start)<13000 && me.hp<9000)
                    return {ACT_CANCEL_LASER};
                focus=line.target;
                return {ACT_ULT,focus>=0 ? line.dir : me.windup_arg0};
            }
            if (me.windup_kind==1 || me.windup_kind==2) {
                if (me.windup_t<=3) return {};
                const int act=me.windup_kind+1;
                const bool powered=me.windup_kind==1 && empoweredWindup;
                Shot shot=aimBlade(start,int(me.windup_t)-1,powered);
                i64 facing=me.windup_arg0;
                for (int k=0;k<INPUT_DELAY;++k) {
                    const Order& a=queue[(o.t+k)%INPUT_DELAY];
                    if (a.act==act)
                        facing=norm_mdeg(facing+iclamp(angle_diff_mdeg(facing,a.a),-30000,30000));
                }
                if (shot.target>=0) {
                    focus=shot.target;
                    i64 direction=norm_mdeg(facing+iclamp(angle_diff_mdeg(facing,shot.dir),-30000,30000));
                    Vec step=fromAngle(direction)*speed*0.35;
                    if (dist(shot.impact,start)>3500 && nav.legal(start+step) && nav.clear(start,start+step))
                        return {act,direction,700};
                    return {act,direction};
                }
                return {act,facing};
            }
            if (me.windup_kind==3 || me.windup_kind==4) {
                if (me.windup_t>5 && kit.move_s==MOVE_STEALTH && me.cd_move<=4 &&
                    wantsDeathEscape() && me.bless_t<20 && !pending(ACT_MOVE_SKILL)) {
                    return {ACT_MOVE_SKILL};
                }
                if (me.windup_t>5 && kit.def_s==DEF_DEFLECT && me.cd_def<=4 &&
                    !pending(ACT_DEF_SKILL) && hazard(start,{},0)>3.0) {
                    Order def=deflect();
                    if (def.act) return def;
                }
                int kind=me.windup_kind-1;
                for (const Order& a:queue)
                    if (a.act!=ACT_NONE && a.act!=kind) return {};
                if (me.windup_t<=3) {
                    if (kind==ACT_PRIMARY && empoweredSniper) {
                        Shot next=aimBullet(start,int(me.windup_t)+4,5000,80000,sniperDamage(),true);
                        focus=next.target;
                        return {ACT_PRIMARY,next.target>=0?next.dir:me.windup_arg0,0};
                    }
                    return {};
                }
                Shot full=aimBullet(start,int(me.windup_t)-1,5000,80000,sniperDamage(),false);
                int charged=20-int(me.windup_t);
                if (charged>=8 && charged<16) {
                    int k=charged-8;
                    Shot early=aimBullet(start,3,3000+250*k,48000+4000*k,sniperDamage(k),false);
                    if (early.target>=0) {
                        const auto& e=o.units[early.target];
                        double close=nearEnemy(start);
                        bool urgent=close<(bladePressure?12300:9500) || projectileDanger(start,{},0,11)>3.1;
                        bool lethal=e.hp+e.shield<=(sniperDamage(k)) && !e.bless_t;
                        if ((lethal && early.value>3500) || (urgent && early.value>2750 &&
                            early.value>=full.value*0.77) ||
                            (early.value>2500 && early.value>full.value*1.15 && k>=1)) {
                            focus=early.target;
                            return {kind,early.dir,1};
                        }
                    }
                }
                if (me.windup_t>6 && me.hp+me.shield<me.max_hp*0.48 &&
                    me.bless_t<10 && nearEnemy(start)<14500 && positionDanger(start,9)>1.35) {
                    double gain=0;
                    const Order escape=move(strategicGoal(),gain);
                    if (escape.act && gain>0.95 && full.value<3300) return escape;
                }
                if (sniperCount>0) {
                    double shotRisk=dodgeRisk({},0,min<int>(13,me.windup_t+4));
                    if (me.windup_t>5 &&
                        ((shotRisk>3.05 && (full.value<3050 || me.hp<6200)) ||
                         (full.value<650 && !inZone(0)))) {
                        double gain=0;
                        Order escape=move(strategicGoal(),gain);
                        if (escape.act && (gain>1.55 || full.value<490)) return escape;
                    }
                } else if (me.windup_t>6 && (full.value<740 || me.hp<4800) &&
                    (projectileDanger(start,{},0,13)+hazard(start,{},0)>3.1 ||
                     (full.value<440 && !inZone(0)))) {
                    double gain=0;
                    Order escape=move(strategicGoal(),gain);
                    if (escape.act && (gain>1.0 || full.value<410)) return escape;
                }
                focus=full.target;
                return {kind,full.target>=0?full.dir:me.windup_arg0,0};
            }
            return {};
        }
        if (me.recovery_t>3 || me.laser_t>4) return {};

        // Queued starts will reach the engine before this command.
        if (pending(ACT_PRIMARY) || pending(ACT_SECONDARY)) {
            if (me.cd_main<=4 && !me.cd_gcd && kit.main_w==WEP_SNIPER && pending(ACT_PRIMARY)) {
                Shot shot=aimBullet(start,16,5000,80000,sniperDamage(),false);
                focus=shot.target;
                return {ACT_PRIMARY,focus>=0?shot.dir:me.dir};
            }
            if (me.cd_sub<=4 && !me.cd_gcd && kit.sub_w==WEP_SNIPER && pending(ACT_SECONDARY)) {
                Shot shot=aimBullet(start,16,5000,80000,sniperDamage(),false);
                focus=shot.target;
                return {ACT_SECONDARY,focus>=0?shot.dir:me.dir};
            }
            return {};
        }
        if (pending(ACT_MOVE_SKILL) || pending(ACT_ULT)) return {};

        double near=nearEnemy(start);
        Vec goal=strategicGoal();
        double dangerGain=0;
        Order moving=move(goal,dangerGain);
        bool opening=o.t<240 && !inZone(0) && !itemJob;
        if (opening && moving.act && near>(bladePressure?20100:24500) &&
            !(kit.move_s==MOVE_HASTE && me.cd_move<=4 && me.haste_t==0)) return moving;

        if (kit.move_s==MOVE_STEALTH && me.cd_move<=4 && wantsDeathEscape() && me.bless_t<20) {
            return {ACT_MOVE_SKILL};
        }
        Order ult=ultimate();
        if (ult.act && (kit.ult_s==ULT_BLESS || dangerGain<3.4)) return ult;

        if (me.cd_def<=4 && !pending(ACT_DEF_SKILL) && me.stealth_t<4) {
            if (kit.def_s==DEF_DEFLECT) {
                Order def=deflect();
                if (def.act) return def;
            } else if (kit.def_s==DEF_GROWTH) {
                bool disengaged=near>24500 && o.t-max(lastCombat,lastBodyLoss)>=27;
                const bool underPressure=near<22500 && (bladeCount>0 || wantsDeathEscape());
                i64 minimumMissing=disengaged ? 2450 : underPressure ?
                    max<i64>(2200,me.max_hp*16/100) : max<i64>(3100,me.max_hp*24/100);
                if (me.max_hp-me.hp>minimumMissing &&
                    me.hp>1100 && (me.grievous_t<28 || me.hp<me.max_hp*0.49) &&
                    (dist(start,home)>cfg.spawn_r || near<14000)) return {ACT_DEF_SKILL};
            } else if (kit.def_s==DEF_SHIELD) {
                int who=-1;
                double score=0;
                for (int i=0;i<3;++i) {
                    const auto& u=o.units[i];
                    if (!alive(i) || u.shield>700 || dist(start,forecast(i,3))>15100 || u.bless_t>25) continue;
                    double d=nearEnemy(p[i]);
                    double v=(u.max_hp-u.hp)*0.001 + (18000-d)*0.00035;
                    if (d<26500 && u.hp>2300 && v>score) score=v,who=i;
                }
                if (who>=0 && score>2.0) return {ACT_DEF_SKILL,who};
            }
        }

        if (me.cd_move<=4 && moving.act && !pending(ACT_MOVE_SKILL)) {
            double d=dist(start,goal);
            if (kit.move_s==MOVE_HASTE && me.spawn_haste_t<=11 &&
                ((d>21800 && (near>12200 || itemJob || retreat)) ||
                 (winZone && d>10200 && near>10000) ||
                 (d>8500 && me.slow_t>11) || (bladeFront(kit) && near>7700 && near<25000 && d>7000))) {
                return {ACT_MOVE_SKILL};
            }
            if (kit.move_s==MOVE_DASH && me.spawn_haste_t<=7 && (d>26000 || dangerGain>2.2 || me.slow_t>13)) {
                Vec end=start+fromAngle(moving.a)*(P2_DASH_SPEED*P2_DASH_TICKS);
                if (nav.legal(end) && !NavGrid::segment_hits_wall(cfg,i64(start.x),i64(start.y),i64(end.x),i64(end.y),radius-4))
                    return {ACT_MOVE_SKILL,moving.a};
            }
        }

        double station=(sniperCount>0 ? dodgeRisk({},0,12) : projectileDanger(start,{},0,12))+
                       0.65*hazard(start,{},0);
        if (moving.act && ((dangerGain>2.6 && station>2.2) || dangerGain>5.3)) return moving;
        if (moving.act && near<14800 && me.hp+me.shield<me.max_hp*0.53 && me.bless_t<12 &&
            positionDanger(start,9)>1.4 && dangerGain>1.25) return moving;
        if (itemJob && moving.act && near>21800 && dist(start,goal)>cfg.item_r*1.3)
            return moving;

        Shot best;
        int use=0;
        if (me.cd_gcd<=4) {
            for (int which=0;which<2;++which) {
                i64 cd = which ? me.cd_sub : me.cd_main;
                if (cd>4) continue;
                int weapon=which ? kit.sub_w : kit.main_w;
                Shot shot;
                if (weapon==WEP_STAFF) {
                    shot=staffHeal();
                    shot.value*=1.23;
                    if (shot.value<1050) continue;
                } else if (weapon==WEP_ENERGY) {
                    shot=aimBullet(start,3,2000,50000,1000,false);
                    shot.value*=1.25;
                    if (shot.value<475) continue;
                } else if (weapon==WEP_BLADE) {
                    shot=aimBlade(start,7,!which && me.empower_blade_t>4);
                    if (shot.value<1450) continue;
                } else if (weapon==WEP_SNIPER) {
                    shot=aimBullet(start,19,5000,80000,sniperDamage(),false);
                    double factor = near<11800 ? 0.61 : 1.0;
                    if (!which && me.double_ready_t>4) factor*=1.55;
                    if (which && me.cd_main<10 && kit.main_w==WEP_SNIPER) factor*=0.69;
                    shot.value*=factor;
                    if (shot.value<650 || (near<7500 && station>2.0)) continue;
                    if (bladePressure && near<12500 && me.hp>8500) shot.value*=1.15;
                }
                if (itemJob && near>13000 && weapon!=WEP_STAFF) shot.value*=0.46;
                if (bladeFront(kit) && weapon==WEP_SNIPER && near<17500) shot.value*=0.52;
                if (shot.value>best.value) {
                    best=shot;
                    use=which+ACT_PRIMARY;
                }
            }
        }

        if (me.cd_skill<=4 && !pending(ACT_SKILL) && me.stealth_t<4) {
            if (kit.main_w==WEP_SNIPER && me.cd_main<=12 && near>8500 && near<62000 &&
                !itemJob && aimBullet(start,20,5000,80000,sniperDamage(),false).value>650) return {ACT_SKILL};
            if (kit.main_w==WEP_ENERGY && near<40500 && !itemJob &&
                aimBullet(start,4,2000,50000,1000,false).value>440) return {ACT_SKILL};
            if (kit.main_w==WEP_BLADE && me.cd_main<=24 && near<18000 && !itemJob) {
                bool readyHit=aimBlade(start,9,true).value>1600;
                if (near>7800 || (readyHit && (me.hp>2800 || me.bless_t>9))) return {ACT_SKILL};
            }
            if (kit.main_w==WEP_STAFF && !itemJob && near>8300 && dangerGain<1.9) {
                Shot shot=trap();
                if (shot.value>1.64 && (best.value<2460 || shot.value>2.75)) {
                    focus=shot.target;
                    return {ACT_SKILL,i64(shot.impact.x),i64(shot.impact.y)};
                }
            }
        }

        if (best.target>=0 && use) {
            bool staff=(use==ACT_PRIMARY ? kit.main_w : kit.sub_w)==WEP_STAFF;
            bool travel=(dist(start,goal)>14000 && (itemJob || retreat || start.y<zone.y-cfg.zone_r*1.35)) ||
                        (winZone && dist(start,goal)>5600);
            double threshold=travel && moving.act ? (staff?2500:2580) : 0;
            if (retreat && moving.act && !staff) threshold=max(threshold,2700.0);
            if (moving.act && dangerGain>1.4) threshold+=470*dangerGain;
            if (winZone && moving.act && !staff && dist(start,goal)>6300) threshold+=700*zoneUrgency;
            if (best.value>=threshold) {
                focus=staff ? -1 : best.target;
                return {use,best.dir};
            }
        }
        if (me.deflect_t>4 && station>0.8 && near<45000) {
            double risk=projectileDanger(start,fromAngle(moving.a)*speed,0);
            if (risk>0.55 && dangerGain<0.9) return {};
        }
        return moving;
    }
};

void readLoadout(Loadout& l) {
    std::cin>>l.body>>l.main_w>>l.sub_w>>l.move_s>>l.def_s>>l.ult_s;
}
void writeLoadout(const Loadout& l) {
    std::cout<<l.body<<' '<<l.main_w<<' '<<l.sub_w<<' '<<l.move_s<<' '<<l.def_s<<' '<<l.ult_s<<std::endl;
}

} // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    std::string magic;
    int ver,team,seat,stepBudget,firstBudget;
    if (!(std::cin>>magic>>ver)) return 0;
    Config cfg;
    std::cin>>cfg.steps>>cfg.hex_r>>cfg.hex_h>>cfg.spawn_r>>cfg.zone_x>>cfg.zone_y>>cfg.zone_r
            >>cfg.hp_item_x>>cfg.sp_item_x>>cfg.item_r;
    std::cin>>team>>seat>>stepBudget>>firstBudget;
    size_t walls,waters;
    std::cin>>walls>>waters;
    cfg.walls.resize(walls);
    cfg.waters.resize(waters);
    for (Rect& w:cfg.walls) std::cin>>w.x0>>w.y0>>w.x1>>w.y1;
    for (Rect& w:cfg.waters) std::cin>>w.x0>>w.y0>>w.x1>>w.y1;
    i64 round,previous,opposing;
    array<Loadout,6> history{},base{},actual{};
    std::cin>>round>>previous>>opposing;
    for (Loadout& l:history) readLoadout(l);
    writeLoadout(initial(seat));
    for (Loadout& l:base) readLoadout(l);
    std::cout<<0<<std::endl;
    int ignored;
    std::cin>>ignored>>ignored>>ignored;
    // The agreed BP captain is a different process. Retain the official series base.
    writeLoadout(base[0]);
    for (Loadout& l:actual) readLoadout(l);

    Bot bot(cfg,actual,seat);
    Obs& o=bot.o;
    size_t projectiles;
    o.projs.reserve(64);
    while (std::cin>>o.t>>o.left>>o.my_score>>o.opp_score>>o.zone_owner>>o.zone_prog
                   >>o.hp_item_on>>o.hp_item_timer>>o.sp_item_on>>o.sp_item_timer>>projectiles) {
        for (auto& u:o.units) {
            std::cin>>u.vis_slot>>u.team>>u.visible>>u.alive>>u.x>>u.y>>u.dir
                    >>u.hp>>u.max_hp>>u.shield>>u.sp
                    >>u.stun_t>>u.windup_t>>u.windup_kind>>u.recovery_t>>u.dash_t>>u.laser_t
                    >>u.deflect_t>>u.invuln_t>>u.unstop_t>>u.stealth_t>>u.respawn_t>>u.bless_t
                    >>u.cd_main>>u.cd_sub>>u.cd_gcd>>u.cd_skill>>u.cd_move>>u.cd_def
                    >>u.bounty>>u.msg>>u.deflect_dir>>u.windup_arg0>>u.windup_arg1
                    >>u.slow_t>>u.spawn_haste_t>>u.overload_t>>u.empower_blade_t>>u.double_fire_cd
                    >>u.ult_target_cd[0]>>u.ult_target_cd[1]>>u.ult_target_cd[2]>>u.ult_target_cd[3]
                    >>u.haste_t>>u.phantom_t>>u.double_ready_t>>u.shield_t>>u.growth_t>>u.grievous_t;
        }
        o.projs.resize(projectiles);
        for (auto& p:o.projs) std::cin>>p.kind>>p.team>>p.x>>p.y>>p.vx>>p.vy>>p.radius>>p.target_slot;
        const Order a=bot.choose();
        // Bits 0-2 identify the focus, 3-5 reserve an ultimate target,
        // and 6-7 advertise an item run.
        const int job=bot.itemJob && bot.jobUntil>o.t && bot.me.alive ? bot.itemJob : 0;
        const int msg=bot.message | (bot.focus>=3 ? bot.focus+1 : 0) | (job<<6);
        bot.queue[o.t%3]=a;
        std::cout<<a.act<<' '<<a.a<<' '<<a.b<<" 0 "<<msg<<std::endl;
    }
}
