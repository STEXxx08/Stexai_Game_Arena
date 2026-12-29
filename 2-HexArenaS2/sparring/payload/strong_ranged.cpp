// HexArena S2 Payload facility revision: strong_ranged
// 双能量加一刀；守方刀与能量，前者先拦车，后者早炮后先右后左开双哨兵；进攻让重席吸火力保车上人数。
#define PAYLOAD_STYLE 6
#define PAYLOAD_ROSTER 30
#define PAYLOAD_DEF_STYLE 6
#define PAYLOAD_DEF_ROSTER 30
#define PAYLOAD_EXACT_MAP 1
#define PAYLOAD_OPENING_PLAN 9
#define PAYLOAD_ASSAULT_PLAN 3
#define PAYLOAD_ASSAULT_BP 0
#define PAYLOAD_PIERCE_POLISH 0
#define PAYLOAD_MID_TUNE 0
#define PAYLOAD_ADAPT_ARMS 0
#define PAYLOAD_PATH_POLISH 0
#define PAYLOAD_STRIKE_POLISH 0
#define PAYLOAD_RING_CONTROL 0
#define PAYLOAD_BOLT_CONTROL 0
#define PAYLOAD_INTERCEPT_CONTROL 0
#define PAYLOAD_RESERVE_QUICK 0
#define PAYLOAD_RESERVE_HEAL 0
#define PAYLOAD_BALANCED_BP 0
#define PAYLOAD_BALANCED_BP_BLADE 0
// baseline.cpp — HexArena 3 unified baseline sparring bot (classic / payload / crown).
// Uses ONLY public HEXARENA 3 observations (no hidden-enemy or cart-count cheating).
// Features full obstacle-aware 2D A* navigation (hex walls, water rects, annular lake + 3 bridges,
// circular spawn gates, payload one-way ledges, and movable cart solid body), plus mode mechanics:
//   - payload: push/contest cart ring, deploy/rebuild sentries, fire/rebuild mortar, ledge-aware routing
//   - crown:   bridge-aware lake nav, contest/carry crown, grass kite, fire/rebuild mortar
#include "hexarena.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <charconv>
#include <utility>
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


namespace {

inline i64 d2(i64 x0, i64 y0, i64 x1, i64 y1) {
    const i64 dx = x1 - x0, dy = y1 - y0;
    return dx * dx + dy * dy;
}

inline i64 seg_circle_dist2(i64 ax, i64 ay, i64 bx, i64 by, i64 cx, i64 cy) {
    const i64 vx = bx - ax, vy = by - ay;
    const i64 wx = cx - ax, wy = cy - ay;
    const i64 l2 = vx * vx + vy * vy;
    if (l2 == 0) return wx * wx + wy * wy;
    const i64 dot = wx * vx + wy * vy;
    if (dot <= 0) return wx * wx + wy * wy;
    if (dot >= l2) return d2(bx, by, cx, cy);
    const double t = double(dot) / double(l2);
    const double px = double(ax) + double(vx) * t - double(cx);
    const double py = double(ay) + double(vy) * t - double(cy);
    return i64(px * px + py * py);
}

inline i64 unit_rad(int body) {
    return body == BODY_LARGE ? 1500 : (body == BODY_MEDIUM ? 1000 : 600);
}

struct SiteInfo {
    int id = 0, kind = 0, owner_vis = -1;
    i64 x = 0, y = 0, hp = 25000, ready = 0;
};

struct NoticeInfo {
    i64 tick = 0, phase = 0, x = 0, y = 0, radius = 0;
    int who_vis = -1;
};

struct BridgeCfg {
    bool on = false;
    i64 cx = 0, cy = 0, inner = 21700, outer = 45000, half = 4700;
    i64 angles[3]{90000, 210000, 330000};
};

struct GrassCfg {
    i64 x = 0, y = 0, rx = 0, ry = 0;
};

struct GateCfg {
    i64 x = 0, y = 0, r = 0;
    int proj_out = 0;
};

struct DynCart {
    bool on = false;
    i64 x = 0, y = 0, body = 3700, radius = 15500;
};

static std::string next_line() {
    std::string s;
    if (!std::getline(std::cin, s)) std::exit(0);
    if (!s.empty() && s.back() == '\r') s.pop_back();
    return s;
}

static bool point_wet(const BridgeCfg& lk, i64 x, i64 y, i64 rad) {
    if (!lk.on) return false;
    const i64 dx = x - lk.cx, dy = y - lk.cy;
    const i64 r2 = dx * dx + dy * dy;
    if (r2 <= (lk.inner - rad) * (lk.inner - rad) || r2 >= (lk.outer + rad) * (lk.outer + rad)) return false;
    for (int k = 0; k < 3; ++k) {
        const i64 c = cos_mdeg(lk.angles[k]), s = sin_mdeg(lk.angles[k]);
        if (dx * c + dy * s >= 0 && iabs(-dx * s + dy * c) <= (lk.half - rad) * TRIG_SCALE) return false;
    }
    return true;
}

static bool seg_wet(const BridgeCfg& lk, i64 ax, i64 ay, i64 bx, i64 by, i64 rad) {
    if (!lk.on) return false;
    const i64 len = isqrt(d2(ax, ay, bx, by));
    const int steps = std::max(1, int((len + 799) / 800));
    for (int i = 1; i <= steps; ++i) {
        const i64 x = ax + (bx - ax) * i / steps;
        const i64 y = ay + (by - ay) * i / steps;
        if (point_wet(lk, x, y, rad)) return true;
    }
    return false;
}

static bool ledge_blocks_seg(const std::vector<std::array<i64, 5>>& ledges,
                             i64 ax, i64 ay, i64 bx, i64 by, i64 radius, bool shot, bool dash) {
    if (ledges.empty() || (ax == bx && ay == by)) return false;
    auto ori = [](i64 x0, i64 y0, i64 x1, i64 y1, i64 x2, i64 y2) -> i64 {
        return (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
    };
    const i64 r2 = imax(1LL, radius) * imax(1LL, radius);
    for (const auto& e : ledges) {
        const i64 lx = e[0], ly = e[1], rx = e[2], ry = e[3], side = e[4];
        const i64 da = ori(lx, ly, rx, ry, ax, ay) * side;
        const i64 db = ori(lx, ly, rx, ry, bx, by) * side;
        if ((shot || dash) && db >= da) continue;
        const i64 d0 = seg_circle_dist2(lx, ly, rx, ry, ax, ay);
        const i64 d1 = seg_circle_dist2(lx, ly, rx, ry, bx, by);
        if (d0 < r2 && d1 >= d0 && ((da == 0) || (db == 0) || ((da > 0) == (db > 0)))) continue;
        if (da == db && d0 == d1) continue;
        if (((da > 0 && db <= 0) || (da < 0 && db >= 0)) &&
            ((ori(ax, ay, bx, by, lx, ly) <= 0 && ori(ax, ay, bx, by, rx, ry) >= 0) ||
             (ori(ax, ay, bx, by, lx, ly) >= 0 && ori(ax, ay, bx, by, rx, ry) <= 0))) return true;
        if (std::min({d0, d1, seg_circle_dist2(ax, ay, bx, by, lx, ly),
                      seg_circle_dist2(ax, ay, bx, by, rx, ry)}) < r2) return true;
    }
    return false;
}

static bool gate_blocks_seg(const std::vector<GateCfg>& gates,
                            i64 ax, i64 ay, i64 bx, i64 by, i64 radius, bool shot) {
    if (gates.empty() || (ax == bx && ay == by)) return false;
    for (const auto& g : gates) {
        const i64 inner = imax(0LL, g.r - radius);
        const i64 outer = g.r + radius;
        const i64 da = d2(ax, ay, g.x, g.y);
        const i64 db = d2(bx, by, g.x, g.y);
        if (shot && !g.proj_out) {
            if (da < g.r * g.r && db > g.r * g.r) return true;
            if (da > g.r * g.r && seg_circle_dist2(ax, ay, bx, by, g.x, g.y) < outer * outer) return true;
            continue;
        }
        if (da < inner * inner) {
            // Inside gate: allowed to move outward
            if (db < da) continue;
            continue;
        }
        if (da < outer * outer) {
            // In gate rim: only allowed to move strictly outward
            if (db <= da) return true;
            continue;
        }
        // Outside gate: cannot enter gate radius + unit radius
        if (seg_circle_dist2(ax, ay, bx, by, g.x, g.y) < outer * outer) return true;
    }
    return false;
}

static bool cart_blocks_seg(const DynCart& cart, i64 ax, i64 ay, i64 bx, i64 by, i64 rad) {
    if (!cart.on) return false;
    const i64 reach = cart.body + rad;
    const i64 da = d2(ax, ay, cart.x, cart.y);
    const i64 db = d2(bx, by, cart.x, cart.y);
    if (da < reach * reach && db > da) return false; // allow escaping if clipped
    return seg_circle_dist2(ax, ay, bx, by, cart.x, cart.y) < reach * reach;
}

static bool point_static_legal(const Config& cfg, const BridgeCfg& lk, i64 x, i64 y, i64 rad, bool allow_water) {
    if (!NavGrid::inside_hex(cfg, x, y, rad)) return false;
    for(auto z:cfg.payload.towers)if(d2(x,y,z[0],z[1])<(1800+rad)*(1800+rad))return false;
    for (const Rect& w : cfg.walls) {
        if (x >= w.x0 - rad && x <= w.x1 + rad && y >= w.y0 - rad && y <= w.y1 + rad) return false;
    }
    if (!allow_water) {
        for (const Rect& w : cfg.waters) {
            if (x >= w.x0 - rad && x <= w.x1 + rad && y >= w.y0 - rad && y <= w.y1 + rad) return false;
        }
        if (point_wet(lk, x, y, rad)) return false;
    }
    return true;
}

static bool seg_legal(const Config& cfg, const BridgeCfg& lk,
                      const std::vector<GateCfg>& gates,
                      const std::vector<std::array<i64, 5>>& ledges,
                      const DynCart& cart,
                      i64 ax, i64 ay, i64 bx, i64 by, i64 rad, bool dash) {
    if (!point_static_legal(cfg, lk, bx, by, rad, dash)) return false;
    for(auto z:cfg.payload.towers)
        if(seg_circle_dist2(ax,ay,bx,by,z[0],z[1])<(1800+rad)*(1800+rad))return false;
    if (NavGrid::segment_hits_obstacle(cfg, ax, ay, bx, by, rad, !dash)) return false;
    if (!dash && seg_wet(lk, ax, ay, bx, by, rad)) return false;
    if (ledge_blocks_seg(ledges, ax, ay, bx, by, rad, false, dash)) return false;
    if (gate_blocks_seg(gates, ax, ay, bx, by, rad, false)) return false;
    if (cart_blocks_seg(cart, ax, ay, bx, by, rad)) return false;
    return true;
}

static bool los_clear(const Config& cfg, const std::vector<GateCfg>& gates,
                      const std::vector<std::array<i64, 5>>& ledges, const DynCart& cart,
                      i64 x0, i64 y0, i64 x1, i64 y1, i64 rad = 250) {
    if (NavGrid::segment_hits_wall(cfg, x0, y0, x1, y1, rad)) return false;
    if (ledge_blocks_seg(ledges, x0, y0, x1, y1, rad, true, false)) return false;
    if (gate_blocks_seg(gates, x0, y0, x1, y1, rad, true)) return false;
    if (cart.on && seg_circle_dist2(x0, y0, x1, y1, cart.x, cart.y) < (cart.body + rad) * (cart.body + rad)) return false;
    return true;
}

// Fast obstacle-aware 2D navigation grid with directed edge bitmasks (handles thin ledges & one-way spawn gates).
struct NavPlanner {
    static constexpr i64 STEP = 3000;
    static constexpr i64 X0 = -99000, Y0 = -84000;
    static constexpr int W = 67, H = 57, N = W * H;
    static constexpr int DX[8] = {1, -1, 0, 0, 1, 1, -1, -1};
    static constexpr int DY[8] = {0, 0, 1, -1, 1, -1, 1, -1};
    static constexpr int COST[8] = {10, 10, 10, 10, 14, 14, 14, 14};

    std::array<uint8_t, N> walk{};
    std::array<uint8_t, N> adj{};
    std::array<int, N> gscore{}, parent{}, stamp{};
    int cur_stamp = 1;
    i64 nav_rad = 1250;
    std::vector<std::pair<int,int>> nav_heap;

    static inline int idx(int gx, int gy) { return gy * W + gx; }
    static inline i64 cell_x(int gx) { return X0 + gx * STEP; }
    static inline i64 cell_y(int gy) { return Y0 + gy * STEP; }

    void build(const Config& cfg, const BridgeCfg& lk,
               const std::vector<GateCfg>& gates,
               const std::vector<std::array<i64, 5>>& ledges, i64 unit_r) {
        nav_rad = unit_r + 220;
        DynCart no_cart{};
        for (int gy = 0; gy < H; ++gy) {
            for (int gx = 0; gx < W; ++gx) {
                const i64 x = cell_x(gx), y = cell_y(gy);
                walk[size_t(idx(gx, gy))] = point_static_legal(cfg, lk, x, y, nav_rad, false) ? 1 : 0;
            }
        }
        for (int gy = 0; gy < H; ++gy) {
            for (int gx = 0; gx < W; ++gx) {
                const int id = idx(gx, gy);
                uint8_t mask = 0;
                if (!walk[size_t(id)]) { adj[size_t(id)] = 0; continue; }
                const i64 ax = cell_x(gx), ay = cell_y(gy);
                for (int dir = 0; dir < 8; ++dir) {
                    const int nx = gx + DX[dir], ny = gy + DY[dir];
                    if (nx < 0 || nx >= W || ny < 0 || ny >= H) continue;
                    const int nid = idx(nx, ny);
                    if (!walk[size_t(nid)]) continue;
                    const i64 bx = cell_x(nx), by = cell_y(ny);
                    if (seg_legal(cfg, lk, gates, ledges, no_cart, ax, ay, bx, by, nav_rad, false)) {
                        mask |= uint8_t(1u << dir);
                    }
                }
                adj[size_t(id)] = mask;
            }
        }
    }

    int nearest_walkable(i64 x, i64 y, const DynCart& cart) const {
        const int gx0 = std::clamp(int((x - X0 + STEP / 2) / STEP), 0, W - 1);
        const int gy0 = std::clamp(int((y - Y0 + STEP / 2) / STEP), 0, H - 1);
        int best = -1;
        i64 best_d2 = (1LL << 62);
        const i64 cart_r2 = cart.on ? (cart.body + nav_rad) * (cart.body + nav_rad) : 0;
        for (int r = 0; r <= 6; ++r) {
            for (int dy = -r; dy <= r; ++dy) {
                for (int dx = -r; dx <= r; ++dx) {
                    if (r > 0 && std::max(std::abs(dx), std::abs(dy)) != r) continue;
                    const int gx = gx0 + dx, gy = gy0 + dy;
                    if (gx < 0 || gx >= W || gy < 0 || gy >= H) continue;
                    const int id = idx(gx, gy);
                    if (!walk[size_t(id)] || adj[size_t(id)] == 0) continue;
                    const i64 cx = cell_x(gx), cy = cell_y(gy);
                    if (cart.on && d2(cx, cy, cart.x, cart.y) < cart_r2) continue;
                    const i64 dd = d2(x, y, cx, cy);
                    if (dd < best_d2) { best_d2 = dd; best = id; }
                }
            }
            if (best >= 0) return best;
        }
        return best;
    }

    std::pair<i64, i64> next_waypoint(
        const Config& cfg, const BridgeCfg& lk,
        const std::vector<GateCfg>& gates,
        const std::vector<std::array<i64, 5>>& ledges,
        const DynCart& cart, i64 sx, i64 sy, i64 tx, i64 ty, i64 rad) {
        if (seg_legal(cfg, lk, gates, ledges, cart, sx, sy, tx, ty, rad + 150, false)) {
            return {tx, ty};
        }
        const int start = nearest_walkable(sx, sy, DynCart{});
        const int goal = nearest_walkable(tx, ty, cart);
        if (start < 0 || goal < 0 || start == goal) return {tx, ty};

        ++cur_stamp;
        if (cur_stamp >= 1000000000) { stamp.fill(0); cur_stamp = 1; }
        const int gtx = goal % W, gty = goal / W;
        auto heur = [&](int id) -> int {
            const int dx = std::abs((id % W) - gtx);
            const int dy = std::abs((id / W) - gty);
            return 10 * (dx + dy) - 6 * std::min(dx, dy);
        };

        using QItem = std::pair<int, int>;
        auto& pq=nav_heap;pq.clear();if(pq.capacity()<4096)pq.reserve(4096);
        auto enqueue=[&](QItem v){pq.push_back(v);std::push_heap(pq.begin(),pq.end(),std::greater<QItem>());};
        stamp[size_t(start)] = cur_stamp;
        gscore[size_t(start)] = 0;
        parent[size_t(start)] = -1;
        enqueue({heur(start), start});

        const i64 cart_r2 = cart.on ? (cart.body + nav_rad) * (cart.body + nav_rad) : 0;
        int best_node = start;
        int best_h = heur(start);
        bool reached = false;
        int expanded = 0;

        while (!pq.empty() && expanded < 1600) {
            std::pop_heap(pq.begin(),pq.end(),std::greater<QItem>());
            auto [f,u]=pq.back();pq.pop_back();
            if (u == goal) { reached = true; best_node = u; break; }
            if (f - heur(u) > gscore[size_t(u)]) continue;
            ++expanded;
            const int hu = heur(u);
            if (hu < best_h) { best_h = hu; best_node = u; }
            const int ux = u % W, uy = u / W;
            const uint8_t mask = adj[size_t(u)];
            for (int dir = 0; dir < 8; ++dir) {
                if (!(mask & (1u << dir))) continue;
                const int vx = ux + DX[dir], vy = uy + DY[dir];
                const int v = idx(vx, vy);
                if (cart.on && v != goal && d2(cell_x(vx), cell_y(vy), cart.x, cart.y) < cart_r2) continue;
                const int ng = gscore[size_t(u)] + COST[dir];
                if (stamp[size_t(v)] != cur_stamp || ng < gscore[size_t(v)]) {
                    stamp[size_t(v)] = cur_stamp;
                    gscore[size_t(v)] = ng;
                    parent[size_t(v)] = u;
                    enqueue({ng + heur(v), v});
                }
            }
        }

        const int end_node = reached ? goal : best_node;
        if (end_node == start) return {tx, ty};

        std::vector<int> path;
        for (int cur = end_node; cur >= 0 && cur != start; cur = parent[size_t(cur)]) {
            path.push_back(cur);
            if (path.size() > 256) break;
        }
        std::reverse(path.begin(), path.end());
        if (path.empty()) return {tx, ty};

        // String-pulling: pick the farthest node along the path that has clean direct segment clearance.
        int chosen = path[0];
        const size_t max_look = std::min<size_t>(path.size(), 10);
        for (size_t i = 0; i < max_look; ++i) {
            const int id = path[i];
            const i64 wx = cell_x(id % W), wy = cell_y(id / W);
            if (seg_legal(cfg, lk, gates, ledges, cart, sx, sy, wx, wy, rad + 150, false)) {
                chosen = id;
            } else {
                break;
            }
        }
        return {cell_x(chosen % W), cell_y(chosen / W)};
    }
};

static i64 safe_move_dir(const Config& cfg, const BridgeCfg& lk,
                         const std::vector<GateCfg>& gates,
                         const std::vector<std::array<i64, 5>>& ledges,
                         const DynCart& cart,
                         i64 x, i64 y, i64 want_d, i64 rad, i64 step_len, bool dash = false) {
    static const i64 offs[] = {0, 18000, -18000, 36000, -36000, 60000, -60000, 90000, -90000, 125000, -125000, 160000, -160000};
    const i64 probe = std::max<i64>(step_len * 2, 1200);
    for (i64 off : offs) {
        const i64 d = norm_mdeg(want_d + off);
        const i64 nx = x + tdiv(probe * cos_mdeg(d), TRIG_SCALE);
        const i64 ny = y + tdiv(probe * sin_mdeg(d), TRIG_SCALE);
        if (seg_legal(cfg, lk, gates, ledges, cart, x, y, nx, ny, rad + 80, dash)) return d;
    }
    for (i64 off : offs) {
        const i64 d = norm_mdeg(want_d + off);
        const i64 nx = x + tdiv(step_len * cos_mdeg(d), TRIG_SCALE);
        const i64 ny = y + tdiv(step_len * sin_mdeg(d), TRIG_SCALE);
        if (seg_legal(cfg, lk, gates, ledges, cart, x, y, nx, ny, rad, dash)) return d;
    }
    return norm_mdeg(want_d);
}

static std::pair<i64, i64> cart_stand_point(
    const Config& cfg, const BridgeCfg& lk,
    const std::vector<GateCfg>& gates,
    const std::vector<std::array<i64, 5>>& ledges,
    const DynCart& cart, i64 sx, i64 sy, i64 rad, int slot_in_team) {
    const i64 base_ang = atan2_mdeg(sy - cart.y, sx - cart.x);
    const i64 ring_r = cart.body + rad + 2600;
    const i64 slot_bias = (slot_in_team == 0 ? 0 : (slot_in_team == 1 ? 35000 : -35000));
    static const i64 tries[] = {0, 35000, -35000, 75000, -75000, 120000, -120000, 180000};
    for (i64 off : tries) {
        const i64 a = norm_mdeg(base_ang + slot_bias + off);
        const i64 px = cart.x + tdiv(ring_r * cos_mdeg(a), TRIG_SCALE);
        const i64 py = cart.y + tdiv(ring_r * sin_mdeg(a), TRIG_SCALE);
        if (point_static_legal(cfg, lk, px, py, rad + 250, false) &&
            !ledge_blocks_seg(ledges, cart.x, cart.y, px, py, rad, false, false) &&
            !gate_blocks_seg(gates, px, py, px, py, rad, false)) {
            return {px, py};
        }
    }
    return {cart.x, cart.y};
}

}  // namespace

#ifndef PAYLOAD_STYLE
#define PAYLOAD_STYLE 4
#endif
#ifndef PAYLOAD_ROSTER
#define PAYLOAD_ROSTER PAYLOAD_STYLE
#endif
#ifndef PAYLOAD_DEF_STYLE
#define PAYLOAD_DEF_STYLE PAYLOAD_STYLE
#endif
#ifndef PAYLOAD_DEF_ROSTER
#define PAYLOAD_DEF_ROSTER PAYLOAD_ROSTER
#endif
#ifndef PAYLOAD_PIERCE_POLISH
#define PAYLOAD_PIERCE_POLISH 0
#endif
#ifndef PAYLOAD_MID_TUNE
#define PAYLOAD_MID_TUNE 0
#endif
#ifndef PAYLOAD_ADAPT_ARMS
#define PAYLOAD_ADAPT_ARMS 0
#endif
#ifndef PAYLOAD_PATH_POLISH
#define PAYLOAD_PATH_POLISH 0
#endif
#ifndef PAYLOAD_ASSAULT_BP
#define PAYLOAD_ASSAULT_BP 0
#endif
#ifndef PAYLOAD_EXACT_MAP
#define PAYLOAD_EXACT_MAP 1
#endif
#ifndef PAYLOAD_OPENING_PLAN
#define PAYLOAD_OPENING_PLAN -1
#endif
#ifndef PAYLOAD_ASSAULT_PLAN
#define PAYLOAD_ASSAULT_PLAN 0
#endif
#ifndef PAYLOAD_BALANCED_BP
#define PAYLOAD_BALANCED_BP 0
#endif
#ifndef PAYLOAD_BALANCED_BP_BLADE
#define PAYLOAD_BALANCED_BP_BLADE 0
#endif
#ifndef PAYLOAD_RESERVE_QUICK
#define PAYLOAD_RESERVE_QUICK 0
#endif
#ifndef PAYLOAD_RESERVE_HEAL
#define PAYLOAD_RESERVE_HEAL 0
#endif
#ifndef PAYLOAD_INTERCEPT_CONTROL
#define PAYLOAD_INTERCEPT_CONTROL 0
#endif
#ifndef PAYLOAD_RING_CONTROL
#define PAYLOAD_RING_CONTROL 0
#endif
#ifndef PAYLOAD_BOLT_CONTROL
#define PAYLOAD_BOLT_CONTROL 0
#endif
#ifndef PAYLOAD_STRIKE_POLISH
#define PAYLOAD_STRIKE_POLISH 0
#endif
namespace {
using Pt=std::array<i64,2>;
constexpr int E=WEP_ENERGY,N=WEP_SNIPER,B=WEP_BLADE,F=WEP_STAFF,PIERCE=4;
constexpr int L=BODY_LARGE,M=BODY_MEDIUM,S=BODY_SMALL;
constexpr int D=MOVE_DASH,H=MOVE_HASTE,I=MOVE_STEALTH;
constexpr int V=DEF_DEFLECT,Q=DEF_SHIELD,G=DEF_GROWTH;
constexpr int Z=ULT_LASER,K=ULT_DEATH,P=ULT_PHANTOM,T=ULT_BLESS;
constexpr Loadout ld(int a,int b,int c,int d,int e,int f){return {a,b,c,d,e,f,true};}
constexpr Loadout ATT[][3]={
 {ld(M,E,F,D,Q,Z),ld(M,B,E,D,G,K),ld(S,E,N,H,Q,K)},
 {ld(L,B,E,D,V,Z),ld(M,E,N,H,Q,K),ld(S,F,E,D,G,T)},
 {ld(M,B,B,D,G,P),ld(M,F,E,D,Q,T),ld(M,N,E,D,Q,K)},
 {ld(L,E,F,H,G,K),ld(S,E,B,D,V,Z),ld(S,B,E,D,Q,P)},
 {ld(L,E,F,D,G,K),ld(L,B,E,D,Q,P),ld(S,F,E,D,V,T)},
 {ld(L,B,B,D,V,Z),ld(M,B,F,D,G,P),ld(S,F,E,D,Q,T)},
 {ld(L,E,F,H,G,K),ld(M,E,B,D,V,Z),ld(S,F,N,D,Q,T)},
 {ld(L,B,F,D,G,T),ld(M,N,F,D,V,Z),ld(S,N,E,I,Q,K)},
 {ld(L,B,F,D,G,P),ld(M,N,E,D,V,K),ld(M,E,F,H,Q,T)},
 {ld(L,B,B,D,G,P),ld(M,B,F,D,V,P),ld(S,B,F,D,Q,T)},
 {ld(M,E,F,D,G,K),ld(M,E,F,H,V,Z),ld(S,E,N,D,Q,K)},
 {ld(L,N,F,D,G,K),ld(M,N,F,D,V,Z),ld(S,N,E,I,Q,K)},
 {ld(L,B,F,D,G,P),ld(M,E,F,D,Q,Z),ld(S,F,N,D,V,T)},
 {ld(M,B,B,D,V,P),ld(L,B,F,D,G,T),ld(M,N,E,D,Q,K)},
 {ld(L,B,F,D,G,P),ld(S,N,F,D,V,K),ld(S,E,F,D,Q,T)},
 {ld(S,B,F,D,V,P),ld(S,E,F,D,G,K),ld(S,N,F,D,Q,T)},
 {ld(L,B,F,D,G,P),ld(M,E,N,D,Q,K),ld(M,F,N,D,V,T)},
 {ld(L,B,F,D,G,P),ld(M,B,N,D,V,Z),ld(S,E,F,D,Q,T)},
 {ld(L,E,F,D,G,Z),ld(M,N,E,D,V,K),ld(M,E,F,H,Q,T)},
 {ld(L,B,B,D,G,Z),ld(M,E,N,D,Q,K),ld(M,E,F,D,V,T)},
 {ld(M,E,B,D,V,Z),ld(L,E,F,H,G,K),ld(M,E,F,D,Q,T)},
 {ld(L,E,N,D,G,K),ld(M,E,F,D,Q,Z),ld(S,E,B,D,V,P)},
 {ld(L,B,B,D,G,T),ld(M,F,N,D,Q,Z),ld(S,F,E,D,V,T)},
 {ld(M,N,E,D,V,Z),ld(L,B,B,D,G,P),ld(M,N,F,I,Q,K)},
 {ld(L,B,F,D,G,T),ld(L,E,B,D,V,Z),ld(M,E,F,D,Q,K)},
 {ld(M,N,F,D,G,K),ld(M,E,B,D,V,Z),ld(S,F,B,D,Q,T)},
 {ld(L,B,B,D,G,P),ld(L,B,F,D,V,Z),ld(M,F,N,D,Q,T)},
 {ld(L,E,B,D,G,Z),ld(M,E,N,H,V,K),ld(S,F,E,D,Q,T)},
 {ld(L,E,F,D,G,K),ld(L,B,E,H,Q,P),ld(S,F,E,D,V,T)},
 {ld(L,B,B,H,G,P),ld(M,B,F,D,V,P),ld(S,B,F,D,Q,T)},
 {ld(L,B,B,D,G,Z),ld(M,E,N,H,Q,K),ld(M,E,F,D,V,T)},
 {ld(L,B,F,D,G,P),ld(S,N,F,D,V,K),ld(S,E,F,H,Q,T)}
};
constexpr Loadout DEF[][2]={
 {ld(M,E,F,D,Q,Z),ld(M,B,E,D,G,K)},
 {ld(L,B,E,D,V,Z),ld(M,E,N,D,Q,K)},
 {ld(L,B,F,D,G,T),ld(M,N,F,D,Q,K)},
 {ld(M,E,B,D,V,Z),ld(S,B,E,D,Q,P)},
 {ld(L,B,F,D,G,T),ld(M,E,F,H,Q,K)},
 {ld(L,B,B,D,G,Z),ld(M,B,F,D,V,P)},
 {ld(L,E,F,D,G,Z),ld(M,E,F,D,Q,K)},
 {ld(L,B,F,D,G,T),ld(M,N,E,D,V,K)},
 {ld(L,B,F,D,V,Z),ld(M,E,F,D,G,K)},
 {ld(L,B,B,D,G,Z),ld(M,B,F,D,V,P)},
 {ld(L,E,F,D,G,Z),ld(M,E,F,D,V,K)},
 {ld(L,N,F,D,G,K),ld(M,N,F,D,V,Z)},
 {ld(L,B,F,D,G,T),ld(M,F,E,D,V,Z)},
 {ld(L,B,B,D,G,T),ld(M,N,F,D,V,K)},
 {ld(L,B,F,D,G,P),ld(S,N,F,D,V,K)},
 {ld(S,B,F,D,V,P),ld(S,E,F,D,G,K)},
 {ld(L,B,F,D,G,P),ld(M,N,F,D,V,K)},
 {ld(L,B,F,D,G,Z),ld(M,B,F,D,V,P)},
 {ld(L,E,F,D,G,Z),ld(M,N,F,D,V,K)},
 {ld(L,B,B,D,G,Z),ld(M,E,F,D,V,K)},
 {ld(L,E,B,D,G,T),ld(M,E,F,D,V,Z)},
 {ld(L,E,B,D,G,Z),ld(M,E,N,H,V,K)},
 {ld(L,B,F,D,G,T),ld(M,F,E,D,Q,Z)},
 {ld(L,B,B,D,G,Z),ld(M,N,F,D,V,K)},
 {ld(L,E,B,D,G,Z),ld(M,E,F,D,Q,K)},
 {ld(M,N,E,D,V,K),ld(M,E,B,D,G,Z)},
 {ld(L,B,B,D,G,Z),ld(L,B,F,D,V,P)},
 {ld(L,E,B,D,G,T),ld(M,N,E,D,V,Z)},
 {ld(L,B,F,D,G,T),ld(M,F,E,D,V,Z)},
 {ld(L,B,B,H,G,Z),ld(M,B,F,D,V,P)},
 {ld(M,E,B,D,G,Z),ld(M,E,F,D,V,K)},
 {ld(L,B,B,D,G,T),ld(M,N,F,H,V,K)}
};
struct Reader{std::istream* input=&std::cin; explicit Reader(std::istream& x=std::cin):input(&x){} std::string s;bool line(){while(std::getline(*input,s)){if(!s.empty()&&s.back()=='\r')s.pop_back();if(!s.empty())return true;}return false;}
 const char* p=nullptr;void reset(){p=s.data();}void tag(){auto i=s.find(' ');p=i==s.npos?s.data()+s.size():s.data()+i+1;}
 i64 n(){const char* end=s.data()+s.size();while(p<end&&*p==' ')++p;i64 out=0;auto a=std::from_chars(p,end,out);p=a.ptr;return out;}
 int n_i(){return int(n());}
};
static Loadout read_lo(Reader& r){r.line();r.reset();Loadout l;l.body=r.n_i();l.main_w=r.n_i();l.sub_w=r.n_i();l.move_s=r.n_i();l.def_s=r.n_i();l.ult_s=r.n_i();return l;}
static void load_out(const Loadout& l,bool tower=false){std::cout<<l.body<<' '<<l.main_w<<' '<<l.sub_w<<' '<<l.move_s<<' '<<l.def_s<<' '<<l.ult_s<<(tower?" TURRET_AI":"")<<'\n' <<std::flush;}
static Pt xy(const UnitObs& u){return {u.x,u.y};}
static i64 dist(Pt a,Pt b){return isqrt(d2(a[0],a[1],b[0],b[1]));}
static i64 sq(Pt a,Pt b){return d2(a[0],a[1],b[0],b[1]);}
static i64 aim(Pt a,Pt b){return atan2_mdeg(b[1]-a[1],b[0]-a[0]);}
static Pt offset(Pt a,i64 d,i64 l){return {a[0]+l*cos_mdeg(d)/10000,a[1]+l*sin_mdeg(d)/10000};}
static i64 sim_cross(Pt a,Pt b,i64 vx,i64 vy){return iabs((b[0]-a[0])*vy-(b[1]-a[1])*vx);}
static bool in(Pt pos,Pt c,i64 r){return sq(pos,c)<=r*r;}
// Per-deployment state. No player messages or shared memory.
struct TowerPolicy {
    Config map;
    Pt last[3]{}, velocity[3]{};
    bool tracked[3]{}, initialized=false;
    int focus=-1;
    int operator()(const turret::Observation& o) {
        if (!initialized) {
            map.walls.clear();
            for (const auto& w:o.walls) map.walls.push_back({w[0],w[1],w[2],w[3]});
            initialized=true;
        }
        const Pt origin{o.x,o.y}, cart{o.cart_x,o.cart_y};
        const bool high=o.burst==3;
        const i64 speed=high?SENTRY_HIGH_SPEED:2000;
        const DynCart cover{!high,o.cart_x,o.cart_y};
        i64 best=-1;
        int chosen=-1,dir=turret::HOLD;
        for(int j=0;j<3;++j){
            const auto& u=o.units[j];
            if(!u.visible){tracked[j]=false;continue;}
            Pt p{u.x,u.y},&v=velocity[j];
            if(!tracked[j]||dist(last[j],p)>1400||u.stun)v={0,0};
            else for(int k=0;k<2;++k)v[k]=(v[k]*2+3*(p[k]-last[j][k]))/5;
            tracked[j]=true;last[j]=p;
            const i64 d=dist(origin,p);
            if(u.spawn||d>65000||u.invulnerable>d/speed||u.deflect>d/speed)continue;
            Pt target=p;
            for(int n=0;n<3;++n){
                const i64 dt=imin(27,(dist(origin,target)+speed/2)/speed);
                for(int k=0;k<2;++k)target[k]=p[k]+v[k]*dt*(dt>16?4:5)/5;
            }
            auto clear=[&](Pt q){return dist(origin,q)<=65000 &&
                los_clear(map,{},o.ledges,cover,o.x,o.y,q[0],q[1],high?SENTRY_HIGH_RADIUS:map.rad_energy);};
            if(!clear(target)){
                if(!clear(p)||o.burst==3)continue;
                target=p;
            }
            i64 ally=200000;
            for(int k=3;k<=4;++k)if(o.units[k].visible)
                ally=imin(ally,dist(p,{o.units[k].x,o.units[k].y}));
            const i64 vitality=u.hp+u.shield;
            i64 value=33000-d/5-vitality/2+(j==focus?1700:0);
            if(in(p,cart,15500))value+=6500;
            if(u.stun>d/speed)value+=8500;
            if(high){
                // Favour a second target on the same unobstructed firing line.
                Pt end=offset(origin,aim(origin,target),65000);
                for(int k=0;k<3;++k)if(k!=j&&o.units[k].visible&&!o.units[k].invulnerable){
                    const auto& other=o.units[k];
                    if(seg_circle_dist2(o.x,o.y,end[0],end[1],other.x,other.y)<
                       (unit_rad(other.body)+SENTRY_HIGH_RADIUS-100)*(unit_rad(other.body)+SENTRY_HIGH_RADIUS-100)&&clear({other.x,other.y}))value+=10500;
                }
            }
            if(vitality<=(high?SENTRY_HIGH_DAMAGE:ENERGY_BOLT_DAMAGE))value+=16000;
            if(u.main_weapon==WEP_STAFF)value+=3500;
            // Blade follows its frontline; ranged protects the backline;
            // sniper finishes wounded targets; balanced controls the ring.
            if(PAYLOAD_STYLE==5 && ally<10500)value+=11000;
            if(PAYLOAD_STYLE==6 && ally<20000)value+=7500;
            if(PAYLOAD_STYLE==7 && vitality<5000)value+=9000;
            if(PAYLOAD_STYLE==4 && in(target,cart,15500))value+=4500;
            if(o.burst==3 && (u.deflect>0||u.invulnerable>0||d>57000&&dist(target,p)>8500))continue;
            if(value>best){best=value;chosen=j;dir=int(norm_mdeg(aim(origin,target)));}
        }
        if(chosen>=0)focus=chosen;
        return dir;
    }
};

struct GameView{
 Config cfg;BridgeCfg lk{};std::vector<GateCfg> gates;std::vector<std::array<i64,5>> ledges;std::vector<Pt> track;std::vector<i64> arc;
 SiteInfo site[3]{};std::vector<NoticeInfo> warns;DynCart cart{};
 std::array<UnitObs,6> u{};std::array<Loadout,6> los{};
 std::vector<ProjObs> shots;std::array<Pt,6> vs{},old{};
 std::array<bool,6> oldvis{};std::string mask;NavPlanner nav;int nav_body=-1;
 int opening=PAYLOAD_OPENING_PLAN,assault=PAYLOAD_ASSAULT_PLAN,assault_bp=PAYLOAD_ASSAULT_BP,opening_job=0,opening_site=-1,active_opening=-1,regroup_mode=0;bool opening_submitted=false,map_exact=PAYLOAD_EXACT_MAP;Pt opening_goal{};int laser_facility=-1;
 int style=PAYLOAD_STYLE,roster=PAYLOAD_ROSTER, defstyle=PAYLOAD_DEF_STYLE,defroster=PAYLOAD_DEF_ROSTER,role=0,side=0,round=0,mx=1,level=0;
 i64 t=0,limit=0,cp=0,best=0,self_sc=0,opp_sc=0;bool hp_on=false,sp_on=false,payload=true,pierce_polish=PAYLOAD_PIERCE_POLISH,mid_tune=PAYLOAD_MID_TUNE,adapt_arms=PAYLOAD_ADAPT_ARMS,path_polish=PAYLOAD_PATH_POLISH,strike_polish=PAYLOAD_STRIKE_POLISH,ring_control=PAYLOAD_RING_CONTROL,bolt_control=PAYLOAD_BOLT_CONTROL,intercept_control=PAYLOAD_INTERCEPT_CONTROL,reserve_quick=PAYLOAD_RESERVE_QUICK,reserve_heal=PAYLOAD_RESERVE_HEAL,balanced_bp=PAYLOAD_BALANCED_BP,balanced_bp_blade=PAYLOAD_BALANCED_BP_BLADE;
 std::array<i64,24> progress_log{};i64 recent_delta=0;
 i64 cr=15500,warning=25000,flight=60,prev_progress=-1,no_progress=0;Pt previous_goal{},wp{};i64 wp_t=-100;int stuck=0;
 struct LineMemo {Pt a{},b{};i64 tick=-1;bool ignores_cart=false,ok=false;};
 struct PtMemo {Pt p{};i64 tick=-1;};
 mutable std::array<LineMemo,128> line_memo{};
 mutable std::array<std::array<PtMemo,96>,6> prediction_memo{};
 mutable std::array<PtMemo,4> own_memo{};
 Action queued[3]{};int last_enemy=-1,opp_blades=0,opp_energy=0,opp_snipe=0,opp_staff=0;
 bool active(int s) const {return s>=0&&s<6&&mask[s]=='1'&&u[s].visible&&u[s].alive&&u[s].hp>0;}
 Pt pos(int s)const{return xy(u[s]);}
 bool spawn(int s)const{return in(pos(s),{0,s<3?-cfg.hex_h:cfg.hex_h},cfg.spawn_r);}
 bool line(Pt a,Pt b,int kind=E)const{
   const bool thin=kind==PIERCE;
   const u64 key=(u64(a[0])*0x9e3779b1ULL)^(u64(a[1])*0x85ebca6bULL)^(u64(b[0])*0xc2b2ae35ULL)^(u64(b[1])*0x27d4eb2fULL)^(thin?31:0);
   auto& slot=line_memo[(key^(key>>17))&127];
   if(slot.tick==t&&slot.a==a&&slot.b==b&&slot.ignores_cart==thin)return slot.ok;
   const DynCart cover=thin?DynCart{}:cart;
   const bool result=los_clear(cfg,gates,ledges,cover,a[0],a[1],b[0],b[1]);
   slot={a,b,t,thin,result};
   return result;
 }
 bool laser_line(Pt a,Pt b)const{(void)a;(void)b;return true;}
 bool legal(Pt a,Pt b,i64 rad,bool dash=false) const {
   return (!dash||point_static_legal(cfg,lk,b[0],b[1],rad,false))&&seg_legal(cfg,lk,gates,ledges,cart,a[0],a[1],b[0],b[1],rad,dash);
 }
 bool valid(Pt p,i64 rad)const{return point_static_legal(cfg,lk,p[0],p[1],rad,false)&&!in(p,{cart.x,cart.y},cart.body+rad+160);}
 Pt predict_uncached(int s,int n)const{
    Pt p=pos(s);
    if(!oldvis[s]||level<=1||u[s].stun_t>n||u[s].laser_t>n||u[s].windup_t>n&&u[s].windup_kind>=3)return p;
    auto v=vs[s];if(level==2)n=std::min(n,mid_tune?13:8);else n=std::min(n,31);
    Pt q{p[0]+v[0]*n,p[1]+v[1]*n};
    int rad=unit_rad(los[s].body);
    for(int j=0;j<3;++j){if(legal(p,q,rad))return q;q={(p[0]+q[0])/2,(p[1]+q[1])/2};}
    return p;
 }
 Pt predict(int s,int n)const{
    if(n<0||n>=int(prediction_memo[0].size())||s<0||s>=6)return predict_uncached(s,n);
    auto& slot=prediction_memo[s][n];
    if(slot.tick!=t){slot.tick=t;slot.p=predict_uncached(s,n);}
    return slot.p;
 }
 Pt future_cart(i64 n=0)const{
   if(n==0||track.empty())return {cart.x,cart.y};
   i64 d=iclamp((cp+n)*arc.back()/1600,0,arc.back());auto it=std::lower_bound(arc.begin(),arc.end(),d);size_t j=it-arc.begin();
   if(j==0)return track[0];
   return {track[j-1][0]+(track[j][0]-track[j-1][0])*(d-arc[j-1])/(arc[j]-arc[j-1]),
           track[j-1][1]+(track[j][1]-track[j-1][1])*(d-arc[j-1])/(arc[j]-arc[j-1])};
 }
 void initialize_map(Reader& r){
   r.line();r.reset();cfg.steps=r.n();cfg.hex_r=r.n();cfg.hex_h=r.n();cfg.spawn_r=r.n();cfg.zone_x=r.n();cfg.zone_y=r.n();cfg.zone_r=r.n();cfg.hp_item_x=r.n();cfg.sp_item_x=r.n();cfg.item_r=r.n();
   r.line();r.reset();side=r.n_i();role=r.n_i();if(side&&payload){style=defstyle;roster=defroster;}if(!payload){side=0;cart={false,cfg.zone_x,cfg.zone_y,0,cfg.zone_r};cr=cfg.zone_r;}r.line();mask=r.s;r.line();r.reset();int nw=r.n_i(),nw2=r.n_i();
   // The public MAP reply is authoritative; a default-constructed Config already contains Classic obstacles.
   if(map_exact){ cfg.walls.clear();cfg.waters.clear(); }
   for(int j=0;j<nw+nw2;++j){r.line();r.reset();Rect q;q.x0=r.n();q.y0=r.n();q.x1=r.n();q.y1=r.n();(j<nw?cfg.walls:cfg.waters).push_back(q);}
   r.line();r.reset();int nx=r.n_i(); for(int j=0;j<nx;++j){
     r.line();r.tag();
     if(r.s.rfind("VARIANT ",0)==0){r.n();mx=r.n()?-1:1;}
     if(r.s.rfind("ITEM_POS ",0)==0){cfg.hp_item_x=r.n();cfg.hp_item_y=r.n();cfg.sp_item_x=r.n();cfg.sp_item_y=r.n();}
     if(r.s.rfind("LEDGE ",0)==0){int k=r.n_i();for(int i=0;i<k;++i){r.line();r.reset();std::array<i64,5> z{};for(auto& x:z)x=r.n();ledges.push_back(z);++j;}}
     if(r.s.rfind("TRACK ",0)==0){int k=r.n_i();for(int i=0;i<k;++i){r.line();r.reset();Pt z{r.n(),r.n()};track.push_back(z);++j;}}
     if(r.s.rfind("SITES ",0)==0){int k=r.n_i();for(int i=0;i<k;++i){r.line();r.reset();int id=r.n_i();site[id].id=id;site[id].x=r.n();site[id].y=r.n();site[id].kind=r.n_i();if(id<2)cfg.payload.towers.push_back({site[id].x,site[id].y});++j;}}
     if(r.s.rfind("MORTAR_SPEC ",0)==0){warning=r.n();flight=r.n();}
   }
   r.line();r.reset();round=r.n_i();for(int j=0;j<6;++j)r.line();
   arc.push_back(0);for(size_t j=1;j<track.size();++j)arc.push_back(arc.back()+dist(track[j],track[j-1]));
   level=style<=0?0:style==1?1:style<=3?2:style<=7?3:4;
 }
 Loadout initial_lo()const{return side?DEF[roster][role%2]:ATT[roster][role];}
 Loadout draft_lo(int& cand)const{
   Loadout l=initial_lo();
   int blades=0,ranged=0,heavy=0,energy=0,snipe=0,staff=0;
   for(int k=3;k<6;++k)if(mask[k]=='1'){blades+=los[k].main_w==B;ranged+=los[k].main_w==E||los[k].main_w==N;energy+=los[k].main_w==E;snipe+=los[k].main_w==N;staff+=los[k].main_w==F;heavy+=los[k].body==L;}
   cand=0;
   if(level>=3 && role==1){
     if(style==4&&blades>=2){l.sub_w=B;l.def_s=V;cand=1;}
     if(style==4&&side&&balanced_bp&&energy>=2){
         // Two ranged Energy mains call for a return-fire screen rather than
         // a pure support second seat. Heavy Blade anchor never changes.
         l=balanced_bp_blade?ld(M,E,B,D,V,Z):ld(M,E,F,D,V,K);
         cand=10;
     }
     if(style==5&&ranged>=2){l.def_s=V;l.move_s=D;cand=2;}
     if(style==6&&blades>=2){l.sub_w=B;l.def_s=G;cand=3;}
     if(style==7&&blades>=2){l.sub_w=B;l.def_s=V;cand=3;}
     if(style>=8&&blades>=2){l.sub_w=B;l.def_s=V;cand=3;}
     if(style>=8&&blades<2&&heavy>=2){l.ult_s=Z;cand=4;}
     if(adapt_arms&&style>=8){
        // Opponent preset archetypes are part of the legal pre-draft data.
        // Never use opposing executables, previous test results, or player names.
        if(!side&&energy>0&&blades>0&&heavy>0&&l.body==S){
           l.body=M;l.def_s=V;
           if(style>=17)l.sub_w=F;
           cand=6;
        }
        if(side&&energy>=2){
           l=ld(M,E,B,D,V,K);cand=7;
        }
        if(side&&intercept_control&&staff>=1&&snipe==0&&energy==1&&blades>=1){
           // Public mixed one-tank / one-healer escort: cover ahead of the cart
           // with mid-range crossfire rather than follow it with two close blades.
           if(reserve_quick)l=ld(S,E,F,D,Q,K);
           else if(reserve_heal)l=ld(M,F,E,D,V,Z);
           else l=ld(M,E,F,D,V,K);
           cand=9;
        }
        if(side&&snipe>=2&&l.body==S){
           l=ld(M,B,F,D,G,P);cand=8;
        }
     }
   }
   if(!side&&payload&&role==1&&level>=3&&assault_bp>0){
     // Only public initial loadouts influence this single-slot draft.
     if(assault_bp==1&&snipe>0)l=ld(M,B,F,D,V,Z),cand=11;
     if(assault_bp==2&&snipe+energy>=1&&blades>=1)l=ld(M,E,F,D,V,Z),cand=12;
     if(assault_bp==3&&(snipe>0||energy>=2))l=ld(M,B,F,D,V,Z),cand=11;
     else if(assault_bp==3&&energy==1&&blades>=1)l=ld(M,E,F,D,V,Z),cand=12;
     if(assault_bp==4&&blades>=1&&l.main_w==F)l.sub_w=B,cand=13;
     if(assault_bp==5&&blades>=1&&staff==0)l=ld(M,B,F,D,G,Z),cand=14;
     if(assault_bp==6&&snipe>0&&l.main_w==F)l.sub_w=E,l.def_s=V,cand=15;
     // Reconnaissance comes only from the public announced enemy weapon mix.
     // Preserve the base melee switch for other matchups, and nominate only
     // one attack seat. Do not read opponents' identity or private state.
     if(assault_bp>=7&&assault_bp<=14){
       const bool side_seat_only=assault_bp<=11;
       if((!snipe||side_seat_only)&&blades>=1&&l.main_w==F)l.sub_w=B,cand=13;
       if(snipe){
         if(assault_bp==7)l=ld(M,E,F,D,V,Z),cand=16;
         if(assault_bp==8)l=ld(M,N,F,D,V,Z),cand=17;
         if(assault_bp==9)l=ld(M,B,F,D,V,Z),cand=18;
         if(assault_bp==10)l=ld(L,F,B,D,V,Z),cand=19;
         if(assault_bp==11)l=ld(M,F,E,D,V,Z),cand=20;
       }
     }
   }
   if(!side&&payload&&level>=3&&snipe>0){
      if(assault_bp==12&&role==2)l=ld(M,F,E,D,V,T),cand=21;
      if(assault_bp==13&&role==0)l=ld(L,B,F,D,V,T),cand=22;
      if(assault_bp==14&&role==2)l=ld(S,E,F,D,V,Z),cand=23;
   }
   return l;
 }
 void prepare_nav(int body){
   if(nav_body!=body){nav.build(cfg,lk,gates,ledges,unit_rad(body));nav_body=body;}
 }
 void finalize(){
   prepare_nav(los[0].body);
   for(int j=3;j<6;++j)if(mask[j]=='1'){opp_blades+=los[j].main_w==B;opp_energy+=los[j].main_w==E;opp_snipe+=los[j].main_w==N;opp_staff+=los[j].main_w==F;}
   if(!side&&assault>=26){
      if(opp_snipe>0)regroup_mode=assault-25;
      assault=6;
   }
   if(!side&&assault>=20){
      const auto r=assault;
      assault=opp_snipe>0?(r==20?4:r==21?17:r==22?14:r==23?3:r==24?16:r==25?0:6):6;
   }
   active_opening=opening;
   // Public, generic archetype adaptation; no identity, seed or round scores.
   if(opening==24)active_opening=opp_blades>=2?3:opp_energy>=2?8:opp_snipe>0?9:8;
   if(opening==25)active_opening=opp_blades>=2?8:opp_energy>=2?3:opp_staff>=1?9:3;
   if(opening==26)active_opening=opp_blades>=2?9:opp_energy>=2?8:opp_snipe>0?3:8;
   if(opening==27)active_opening=opp_blades>=2?22:opp_energy>=2?8:opp_snipe>0?9:8;
   if(opening==28)active_opening=opp_blades>=2?3:opp_energy>=2?8:opp_snipe>0?9:8;
   if(opening==29)active_opening=opp_blades>=2?23:opp_energy>=2?21:opp_staff>=1?4:3;
   if(opening==30)active_opening=8;  // same opening as split dual + early, conditional field maintenance afterward
   if(opening==31)active_opening=16; // same, but wait until the launch corridor has observable motion
   if(opening==32)active_opening=9;
   if(opening==33)active_opening=0;
   if(opening==34)active_opening=2;
   if(opening==35)active_opening=3;
   if(opening==36)active_opening=8;
   if(opening==37)active_opening=9;
   if(opening==38)active_opening=opp_blades>=2?4:opp_energy>=2?8:opp_snipe>0?16:8;
   if(opening==39)active_opening=opp_blades>=2?3:opp_energy>=2?16:opp_snipe>0?4:8;
   if(opening==40)active_opening=opp_snipe>0?4:8;
   if(opening==41)active_opening=opp_snipe>0?5:8;
   if(opening==42)active_opening=opp_snipe>0?16:8;
   if(side && level>=3) {
      // A staff-backed line can hold the first bend while the second
      // defender uses the mortar. Against rushes deploy both guns in parallel.
      active_opening=style==6?8:(style==5?3:10);
      if(style==4 && opp_blades<2 && !opp_snipe && opp_energy>=1)active_opening=9;
   }

 }
 void setup(Reader& r){
   initialize_map(r);load_out(initial_lo(),side && payload && level>=3);
   for(auto& x:los)x=read_lo(r);
   int cand=0;const auto l=draft_lo(cand);
   std::cout<<cand<<'\n'<<std::flush;r.line();
   // Perform deterministic map preprocessing inside the draft allowance.
   // If the judge accepts a different body, finalize() still uses the confirmed one.
   prepare_nav(l.body);load_out(l);
   for(auto& x:los)x=read_lo(r);
   finalize();
 }
 int exitPlan=0;std::array<int,6> repairPad{},repairTicks{};
 i64 exitStarted=0,spTimer=0,cartSlow=0;
 void update_unit(int j){
      bool live=active(j);auto cur=pos(j);
      Pt d{cur[0]-old[j][0],cur[1]-old[j][1]};
      if(!live||!oldvis[j]||d[0]*d[0]+d[1]*d[1]>2400LL*2400LL){vs[j]={0,0};}
      else for(int k=0;k<2;++k)vs[j][k]=(vs[j][k]+d[k]*3)/4;
      if(j==0&&live&&!oldvis[j]){
         for(auto& a:queued)a={};raid=siegeAim=-1;gunUntil=siegeUntil=-1;wp_t=-100;exitStarted=t;exitPlan=-1;
         if(t>100){opening_job=3;flankDone=true;}
      }
      if(j==0)stuck=live&&oldvis[j]&&d[0]*d[0]+d[1]*d[1]<10000?stuck+1:0;
      oldvis[j]=live;old[j]=cur;
 }
 bool read(Reader& r){
   if(!r.line())return false;r.reset();t=r.n();limit=r.n();int nt=r.n_i();
   self_sc=r.n();opp_sc=r.n();for(int i=2;i<nt;++i)r.n();
   r.n();r.n();hp_on=r.n();r.n();sp_on=r.n();spTimer=r.n();int np=r.n_i(),ne=r.n_i();
   for(int j=0;j<6;++j){
      auto& a=u[j];r.line();r.reset(); a.vis_slot=r.n_i();a.team=r.n_i();a.visible=r.n_i();a.alive=r.n_i();
      a.x=r.n();a.y=r.n();a.dir=r.n();a.hp=r.n();a.max_hp=r.n();a.shield=r.n();a.sp=r.n();a.stun_t=r.n();a.windup_t=r.n();a.windup_kind=r.n_i();
      a.recovery_t=r.n();a.dash_t=r.n();a.laser_t=r.n();a.deflect_t=r.n();a.invuln_t=r.n();a.unstop_t=r.n();a.stealth_t=r.n();a.respawn_t=r.n();a.bless_t=r.n();
      a.cd_main=r.n();a.cd_sub=r.n();a.cd_gcd=r.n();a.cd_skill=r.n();a.cd_move=r.n();a.cd_def=r.n();a.bounty=r.n();a.msg=r.n();a.deflect_dir=r.n();
      a.windup_arg0=r.n();a.windup_arg1=r.n();a.slow_t=r.n();a.spawn_haste_t=r.n();a.overload_t=r.n();a.empower_blade_t=r.n();a.double_fire_cd=r.n();
      for(auto& c:a.ult_target_cd)c=r.n();a.haste_t=r.n();a.phantom_t=r.n();a.double_ready_t=r.n();a.shield_t=r.n();a.growth_t=r.n();a.grievous_t=r.n();
      update_unit(j);
   }
   shots.resize(np);for(auto& x:shots){r.line();r.reset();x.kind=r.n_i();x.team=r.n_i();x.x=r.n();x.y=r.n();x.vx=r.n();x.vy=r.n();x.radius=r.n();x.target_slot=r.n_i();}
   repairPad.fill(-1);repairTicks.fill(0);
   for(int i=0;i<ne;++i){r.line();r.tag();
     if(r.s.rfind("REPAIR ",0)==0){
        int j=r.n_i(),pad=r.n_i(),ticks=r.n_i();
        if(j>=0&&j<6){repairPad[j]=pad;repairTicks[j]=ticks;}
     }
     if(r.s.rfind("CART ",0)==0){cart.on=true;cart.x=r.n();cart.y=r.n();cart.body=r.n();cart.radius=r.n();cp=r.n();best=r.n();r.n();cartSlow=r.n();}
     if(r.s.rfind("SITE ",0)==0){int id=r.n_i();if(id>=0&&id<3){auto& q=site[id];q.kind=r.n_i();q.hp=r.n();q.ready=r.n();q.owner_vis=r.n_i();}}
     if(r.s.rfind("NOTICE ",0)==0){NoticeInfo w;w.tick=r.n();w.phase=r.n_i();w.x=r.n();w.y=r.n();w.radius=r.n();w.who_vis=r.n_i();if(w.phase==1)warns.push_back(w);}
   }
   finish_read();
   return true;
 }
 void finish_read(){
   while(!warns.empty()&&t>warns.front().tick+flight)warns.erase(warns.begin());
   if(intercept_control||opening>=0){const auto idx=size_t(t%int(progress_log.size()));recent_delta=cp-progress_log[idx];progress_log[idx]=cp;}
   no_progress=cp==prev_progress?no_progress+1:0;prev_progress=cp;
 }
 Pt own_uncached(int n=3)const {
   if(level<3)return pos(0);
   auto p=pos(0);i64 rad=unit_rad(los[0].body);const auto& me=u[0];
   i64 speed=body_base_speed(los[0].body)*(100+50*(me.haste_t>0)+50*(me.spawn_haste_t>0)+25*(me.empower_blade_t>0))/100;if(me.slow_t>0)speed=speed*4/5;
   for(int k=0;k<3&&k<n;++k)if(queued[k].kind==1){auto x=offset(p,queued[k].arg0,speed*queued[k].arg1/1000);if(legal(p,x,rad))p=x;}
   return p;
 }
 Pt own(int n=3)const {
    if(level<3)return pos(0);
    if(n<0||n>=4)return own_uncached(n);
    auto& slot=own_memo[n];
    if(slot.tick!=t){slot.tick=t;slot.p=own_uncached(n);}
    return slot.p;
 }
 bool my_front_threat(Pt a,int b)const {
   if(los[b].main_w!=B||!in(a,pos(b),19500))return false;
   for(int j=1;j<3;++j)if(active(j)&&in(pos(j),pos(b),9000)&&u[j].hp<6200)return true;
   return false;
 }
 // Prefer the most advanced public channel, including reconstruction at zero HP.
 int first_repairer()const{
    if(!payload||side||level<3||cp>630)return -1;
    int best=-1;
    for(int j=3;j<6;++j)if(active(j)&&repairPad[j]==0&&repairTicks[j]>0&&
      (best<0||repairTicks[j]>repairTicks[best]))best=j;
    return best;
 }
 int target(i64 maxd,int weapon=-1)const {
   Pt a=own();int ix=-1; i64 sc=-999999999;
   for(int b=3;b<6;++b)if(active(b)){
      auto d=dist(a,pos(b));if(d>maxd)continue;Pt tp=predict(b,3);
      if(weapon==E||weapon==N||weapon==PIERCE){if(!line(a,tp,weapon)&&!line(a,pos(b),weapon))continue;}
      if(u[b].invuln_t>4||u[b].bless_t>8&&u[b].hp<2500)continue;
      if((weapon==E||weapon==N)&&u[b].deflect_t>=4&&iabs(angle_diff_mdeg(u[b].deflect_dir,aim(tp,a)))<74000)continue;
      i64 val=70000-d;
      if(level>=1){val-=(u[b].hp+u[b].shield)*(style==5?1:2);if(in(tp,{cart.x,cart.y},cart.radius+1500))val+=side?20000:15500;if(spawn(b))val-=12000;}
      if(level>=2)for(int j=1;j<3;++j)if(active(j)&&u[j].msg==70+b)val+=level>=3?3500:2200;
      if(level>=3){if(b==last_enemy)val+=2500;
        if(b==first_repairer()&&d<90000)val+=85000;
        if(payload&&side&&cp<430&&t<465&&isolated(b))val+=los[b].main_w==N?30000:17000;
        if(los[b].main_w==F)val+=6600;if(u[b].windup_kind==6||u[b].laser_t>0)val+=21000;
        if(style>=17&&my_front_threat(a,b))val+=7600;if(los[b].main_w==B&&d<12200)val+=7000;
      }
      if(val>sc){sc=val;ix=b;}
   }return ix;
 }
 i64 lead_bolt(int e,Pt a)const {
    // Fit a public-frame velocity hypothesis to contact time (muzzle offset plus exact bolt speed).
    auto z=pos(e);i64 range=dist(a,z);
    const auto own_radius=unit_rad(los[0].body);
    if(range<6500)return aim(a,predict(e,4));
    const int n=3+int(std::max<i64>(0,range-own_radius-500)/2000);
    std::array<Pt,3> samples{predict(e,3),predict(e,n),predict(e,std::min(32,n+4))};
    i64 best=-1000000, ret=aim(a,samples[1]);
    for(int i:{1,0,2})for(i64 bias:{0,-1250,1250}){
        auto d=norm_mdeg(aim(a,samples[i])+bias);
        if(!line(a,samples[i],E))continue;
        i64 value=0;
        for(int j=0;j<3;++j){
            i64 off=iabs(angle_diff_mdeg(d,aim(a,samples[j])));
            i64 miss=dist(a,samples[j])*iabs(sin_mdeg(off))/10000;
            value+=std::max<i64>(0,unit_rad(los[e].body)+500-miss)*(j==1?5:2);
        }
        if(value>best){best=value;ret=d;}
    }
    return ret;
 }
 i64 shot_dir(int e,int w,int extra=0)const{
   if(e<0)return u[0].dir;
   Pt a=own(),p=pos(e);
   if(bolt_control&&w==E)return lead_bolt(e,a);
   if(level>=2){int speed=w==E?2000:6700, travel=int(dist(a,p)/speed);p=predict(e,3+travel+extra);
       if((style==6||style>=12)&&(w==E||w==N)){travel=int(dist(a,p)/speed);p=predict(e,3+travel+extra);}

       if((w==E||w==N||w==PIERCE)&&!line(a,p,w))p=pos(e);}
   return aim(a,p);
 }
 bool can_hit_blade(int e,int left)const {
   auto a=own();auto p=predict(e,left);i64 reach=5900+unit_rad(los[0].body)+unit_rad(los[e].body);
   if(level>=3 && u[e].stun_t<=left)reach-=level==4?150:550;
   if(left>4&&style>=4)reach+=400;
   return in(a,p,reach)&&!NavGrid::segment_hits_wall(cfg,a[0],a[1],p[0],p[1],120)&&
       !ledge_blocks_seg(ledges,a[0],a[1],p[0],p[1],100,true,false);
 }
 Action navigate(Pt goal,bool stop=false){
    Pt p=pos(0);auto& me=u[0];auto my=los[0];i64 r=unit_rad(my.body),spd=body_base_speed(my.body);
    i64 ds=dist(p,goal);if((stop&&ds<600)||ds<240)return {};
    i64 dir=aim(p,goal);
    if(my.move_s==D&&me.cd_move<=2&&level>=2&&ds>5500){
       Pt dash=offset(p,dir,6000);
       bool saves=(ds>26000&&me.spawn_haste_t>0)||(style>=5&&my.main_w==B&&ds<22000&&ds>8500)||style>=8&&me.slow_t>0;
       if((saves||!legal(p,dash,r))&&legal(p,dash,r,true))return {5,dir};
    }
    if(my.move_s==H&&me.cd_move<=2&&level>=1&&!me.haste_t&&!me.spawn_haste_t&&(ds>(level>=3?14500:22000)||(me.slow_t>2&&ds>5000)))return {5,0};
    if(my.move_s==I&&me.cd_move<=2&&level>=3&&ds>16000&&my.main_w==B)return {5,0};
    if(level>0 && !legal(p,goal,r+100)){
       if(t-wp_t>=8||sq(goal,previous_goal)>6500LL*6500LL||sq(p,wp)<2100LL*2100LL||stuck>6){
          auto pv=nav.next_waypoint(cfg,lk,gates,ledges,cart,p[0],p[1],goal[0],goal[1],r);
          wp={pv.first,pv.second};previous_goal=goal;wp_t=t;
       }
       dir=aim(p,wp);
    }
    if(stuck>8)dir=norm_mdeg(dir+(side*61+role*17+t/18)%2*110000-55000);
    i64 d=safe_move_dir(cfg,lk,gates,ledges,cart,p[0],p[1],dir,r,spd);
    return {1,d,ds<spd*2?iclamp(ds*800/spd,220,1000):1000};
 }
 std::pair<int,i64> incoming(Pt pos0,int horizon=13)const{
    int score=0;i64 from=0;const auto a=los[0];const i64 rr=unit_rad(a.body);
    for(auto& pr:shots)if(pr.team!=u[0].team&&pr.vx*pr.vx+pr.vy*pr.vy>0){
       Pt q{pr.x,pr.y};if(sq(q,pos0)>((pr.kind==1||pr.kind==2)?110000LL*110000:31000LL*31000))continue;
       const i64 vv=pr.vx*pr.vx+pr.vy*pr.vy;
       i64 n=((pos0[0]-q[0])*pr.vx+(pos0[1]-q[1])*pr.vy)/vv;
       if(n<3||n>horizon)continue;
       auto crs=sim_cross(q,pos0,pr.vx,pr.vy); i64 ex=rr+pr.radius+(level>=3?650:300);
       if(crs>ex*isqrt(vv))continue;
       if(pr.kind!=3&&!line(q,pos0,pr.kind==5?PIERCE:pr.kind==2?(pierce_polish?PIERCE:N):E))continue;
       int v=(pr.kind==3?40:pr.kind==5?22:pr.kind==1||pr.kind==2?18:8)*14/int(4+n);
       if(v>score){score=v;from=aim(pos0,q);}
    }
    for(int j=3;level>=2&&j<6;++j)if(active(j)){
       const auto& e=u[j];Pt q=pos(j);i64 d=dist(q,pos0),a=aim(q,pos0);
       if((e.windup_kind==3||e.windup_kind==4||e.windup_kind==9)&&e.windup_t>=3&&e.windup_t<=horizon&&d>0&&d<80000&&line(q,pos0,e.windup_kind==9&&pierce_polish?PIERCE:E)&&
          iabs(angle_diff_mdeg(e.windup_arg0,a))<5000&&score<11){score=11;from=aim(pos0,q);}
       if((e.windup_kind==6||e.laser_t>0)&&d<138000){
          const i64 beam=e.laser_t>0?e.dir:e.windup_arg0;
          const i64 angle=iabs(angle_diff_mdeg(beam,a)), sideDist=iabs(d*sin_mdeg(angle)/10000);
          if(angle<90000&&sideDist<rr+4400+std::min<i64>(1300,d/45)&&score<38){score=38;from=norm_mdeg(beam+180000);}
       }
    }return {score,from};
 }
 i64 projected_risk(Pt from,Pt next,int horizon)const{
    i64 v=0;const i64 rr=unit_rad(los[0].body);
    for(const auto& pr:shots){
        if(pr.team==u[0].team)continue;
        if(sq({pr.x,pr.y},from)>((pr.kind==1||pr.kind==2)?110000LL*110000:37500LL*37500))continue;
        const auto dir=atan2_mdeg(pr.vy,pr.vx);
        const i64 size=rr+pr.radius+(pr.kind==0||pr.kind==4?480:360);
        // Opponent bolts in flight. Only compare the part that exists after the
        // three queued ticks; do not treat a piercer as ordinary cart cover.
        for(int n=0;n<=horizon;n+=2){
            const int lead=n+3;
            Pt b{pr.x+pr.vx*lead,pr.y+pr.vy*lead};
            Pt a{from[0]+(next[0]-from[0])*n/horizon,from[1]+(next[1]-from[1])*n/horizon};
            auto toward=offset(b,dir,(iabs(pr.vx)+iabs(pr.vy))*2);
            if(seg_circle_dist2(b[0],b[1],toward[0],toward[1],a[0],a[1])>size*size)continue;
            if(pr.kind!=3&&!line({pr.x,pr.y},a,(pr.kind==2||pr.kind==5)?PIERCE:E))continue;
            v+=(pr.kind==3?16000:pr.kind==5?9700:pr.kind==1||pr.kind==2?8700:4300);
            break;
        }
    }
    return v;
 }
 int objective_friends(Pt c)const{
    int n=0;for(int j=1;j<3;++j)if(active(j)&&in(predict(j,6),c,cr-1100))++n;return n;
 }
 int objective_foes(Pt c)const{
    int n=0;for(int j=3;j<6;++j)if(active(j)&&in(predict(j,6),c,cr+600))++n;return n;
 }
 bool against_live_site(int id)const{
    return payload&&!side&&id<2&&site[id].hp>0;
 }
 i64 site_threat_cost(Pt z,bool protect=true)const{
    if(!payload||side||assault==0||assault==4||assault==10||assault==11||assault==12||assault==15||assault==16)return 0;
    const auto my=los[0];const auto& me=u[0];i64 out=0;
    for(int id=0;id<2;++id)if(against_live_site(id)&&site[id].owner_vis>=0){
       Pt tower{site[id].x,site[id].y};
       auto d=dist(z,tower);
       if(d>65500)continue;
       if(!line(tower,z,E)){
          // Sentry preferentially shoots the closest valid attacker. Only
          // offer a covered lure if it still occupies the ring beside allies.
          if(assault==14&&in(z,{cart.x,cart.y},cr-500)){
             bool nearer=false;
             for(int j=1;j<3;++j)if(active(j)&&in(pos(j),{cart.x,cart.y},cr-700)&&dist(tower,pos(j))>d+2500)nearer=true;
             if(nearer)out-=4500;
          }
          continue;
       }
       i64 risk=std::max<i64>(2700,7700-d/9);
       if(me.hp<me.max_hp*5/8)risk+=3000;
       if(me.shield>1400)risk=risk*2/3;
       if(my.main_w==B&&me.hp>6500)risk=risk*2/3;
       if((assault==3||assault==17)&&role==0&&me.hp>8600&&me.cd_def<=14)risk=risk*2/5;
       if(assault==6&&d>50000)risk=risk/2;
       if(protect)for(int j=1;j<3;++j)if(active(j)&&in(pos(j),z,4100))risk+=3100;
       out+=risk;
    }
    return out;
 }
 int beam_site(int e)const{
    if(!payload||side||!(assault==8||assault==9||assault==10||assault==13||assault==19)||los[0].ult_s!=Z||u[0].sp<10000)return -1;
    const Pt p=own();const auto& me=u[0];
    if(e>=0&&in(p,pos(e),15800)&&los[e].main_w==B&&me.hp<me.max_hp*9/10)return -1;
    int best=-1;i64 hi=0;
    for(int i=0;i<2;++i)if(against_live_site(i)){
       const Pt q{site[i].x,site[i].y};const i64 d=dist(p,q);
       if(d>131000||d<7500||site[i].hp<6500)continue;
       if(!in(q,future_cart(115),65000)&&!in(q,future_cart(36),56500))continue;
       const i64 aim_q=aim(p,q);
       i64 val=27000-d/15+site[i].hp/4;bool align_enemy=false;
       for(int j=3;j<6;++j)if(active(j)){
          const Pt k=predict(j,22);const auto err=iabs(angle_diff_mdeg(aim(p,k),aim_q));
          if(err<90000&&dist(p,k)<139000){
             const auto off=iabs(dist(p,k)*sin_mdeg(err)/10000);
             if(off<3400){val+=10800;align_enemy=true;}
          }
       }
       if((assault==10||assault==13||assault==19)&&!align_enemy)continue;
       if(e>=0&&u[e].hp<3500&&in(p,pos(e),40000))val-=20100;
       if(val>hi){hi=val;best=i;}
    }
    return hi>=23000?best:-1;
 }
 // Siege assignments are elected from the same team-relative observations.
 int siegeAim=-1,siegeWeapon=-1,raid=-1;
 i64 siegeUntil=-1,raidUntil=-1,gunUntil=-1,gunIssued=-100;
 int seatOf(int j)const{return j==0?role:(j<=role?j-1:j);}
 int specialist(Pt pad,bool gun)const{
    int winner=-1;i64 best=INT64_MAX;
    for(int j=0;j<3;++j)if(active(j)&&u[j].hp*3>=u[j].max_hp){
       auto l=los[j];i64 d=dist(pos(j),pad);
       i64 cost=d*1000/body_base_speed(l.body);
       if(!gun){
          if(l.body==BODY_LARGE||(l.main_w!=B&&l.sub_w!=B))continue;
          cost=d+(l.body==BODY_SMALL?0:30000)+(l.main_w==B?0:6000);
       }
       if(gun&&l.main_w==N)cost+=6500;
       cost=cost*4+seatOf(j);
       if(cost<best){best=cost;winner=j;}
    }
    return winner;
 }
 // Fire at the ledge exit, not the spawn center. Flight takes 60 ticks:
 // defenders will usually have crossed the lip by the time the shell lands.
 Action raid_mortar(){
    const auto& gun=site[2];const Pt z{gun.x,gun.y},p=pos(0);
    if(gun.hp<=0||t<gunIssued+8||t>gunUntil||cp>1440)return {};
    if(!in(p,z,5500)||!line(p,z,E))return navigate(z,true);
    if(gun.ready>t+3)return {};
    i64 high=0;Pt chosen{};
    for(int dx:{0,9000,-9000,19000,-19000,28500,-28500})for(int y:{65500,56000,47500,38000,30000}){
       Pt at{mx*dx,y};
       if(in(at,{cart.x,cart.y},warning+1000)||in(at,future_cart(45),warning+1000)||
          in(at,future_cart(95),warning+1000)||in(p,at,warning+3000))continue;
       bool unsafe=false;
       for(int j=1;j<3;++j)if(active(j)&&(in(at,pos(j),warning+1200)||in(at,predict(j,30),warning+2500)))unsafe=true;
       if(unsafe)continue;
       i64 score=0;
       for(int j=3;j<6;++j)if(mask[j]=='1'){
          Pt expected{0,67000};
          if(!u[j].alive){
             i64 travel=imax(0,flight+3-u[j].respawn_t);
             expected[1]=iclamp(78000-travel*body_base_speed(los[j].body)*3/2,45000,72500);
          }else if(active(j)&&pos(j)[1]>22000){
             expected=predict(j,30);
             if(spawn(j))expected[1]=55000;
             else if(dist(pos(j),expected)<4000)expected=offset(pos(j),aim(pos(j),future_cart(60)),9000);
          }else continue;
          score+=imax(0,warning-dist(at,expected));
       }
       if(score>high){high=score;chosen=at;}
    }
    if(high>5000){gunIssued=t;gunUntil=-1;return {9,2,chosen[0],chosen[1]};}
    gunUntil=-1;return {};
 }
 // Use confirmed loadouts and absolute team slots, never the local observation order.
 int advance_slot()const{
    int best=10000,slot=-1;
    for(int j=0;j<3;++j){
       const auto l=los[j];
       bool scope=l.main_w==N||l.sub_w==N;
       if(!scope&&l.main_w!=E&&l.sub_w!=E)continue;
       if(l.body==BODY_LARGE)continue;
       int rank=(scope?0:20)+(l.body==BODY_SMALL?0:10)+seatOf(j);
       if(rank<best){best=rank;slot=seatOf(j);}
    }
    return slot;
 }
 bool isolated(int j)const{
    return active(j)&&!in(pos(j),{cart.x,cart.y},34000)&&
       in(pos(j),{site[0].x,site[0].y},73500);
 }
 Action advance_lane(int risk,i64 near){
    const auto& me=u[0];const auto my=los[0];
    const Pt p=own(),z{site[0].x,site[0].y},c{cart.x,cart.y};
    if(t>430||cp>=407||me.hp*2<me.max_hp||risk>=22||near<22500)return {};
    int scout=advance_slot();if(scout<0)return {};
    // Two fast bodies reach the cart before the heavy. Hand it over at the bend.
    int fast=0;for(int j=0;j<3;++j)fast+=los[j].body==BODY_SMALL;
    if(fast>=2&&t<91)return {};
    if(role!=scout){
       if(!in(p,c,cr-3600)&&near>34000)return navigate(future_cart(10),true);
       return {};
    }
    if(!active(1)||!active(2))return {};
    // After chipping, a small support should regroup before another turret burst.
    if(my.main_w==F&&site[0].hp<25000)return in(p,c,cr)?Action{}:navigate(future_cart(16),true);
    if(t>145&&!in(pos(1),c,cr+6500)&&!in(pos(2),c,cr+6500))return {};
    bool scope=my.main_w==N||my.sub_w==N;
    i64 d=dist(p,z);
    Pt anchor{z[0]+mx*(scope?15500:6500),z[1]-(scope?68500:43800)};
    if(against_live_site(0)&&me.cd_gcd<=2){
       for(int w:{N,E}){
          int k=my.main_w==w?0:my.sub_w==w?1:-1;
          if(k<0||(k?me.cd_sub:me.cd_main)>2||d>(w==N?78500:48500)||!line(p,z,w))continue;
          if(!k&&w==N&&me.cd_skill<=2&&!me.double_ready_t)return {4,0};
          siegeAim=0;siegeWeapon=w;siegeUntil=t+(w==N?28:0);
          return {2+k,aim(p,z),0};
       }
    }
    if(!in(p,anchor,2300))return navigate(anchor,true);
    if(scope&&near>51000&&t<325)return {1,aim(p,z),0};
    return {};
 }
 // The light blade intercepts the approaching deployer. The other two keep the rail.
 bool flankDone=false,baited=false;
 i64 pullUntil=-1;
 Action flank_first(int risk){
    const auto& me=u[0];Pt p=own(),z{site[0].x,site[0].y},c{cart.x,cart.y};
    const auto& st=site[0];
    if(flankDone||t>625||cp>=635||st.hp<=0)return {};
    if(me.hp<2200||t>185&&me.spawn_haste_t>0){flankDone=true;return {};}
    i64 near=200000,front=200000;
    int mark=-1;
    for(int j=3;j<6;++j)if(active(j)){
       near=imin(near,dist(p,pos(j)));
       i64 f=dist(c,pos(j));if(f<front){front=f;mark=j;}
    }
    // Cut across the open end of the lower ledge to meet the first deployer.
    // Only use public positions and the map's mirrored tower coordinate.
    if(st.owner_vis<0&&cp<420&&t<460&&!baited){
       Pt meet{z[0]+mx*31000,z[1]+7000};
       int guard=-1;i64 best=80000;
       for(int j=3;j<6;++j)if(active(j)){
          i64 d=dist(pos(j),z);
          if(d<best&&dist(predict(j,9),z)<d+300){guard=j;best=d;}
       }
       if(near<9500){
          if(me.hp<3400||me.cd_main>14){
             Pt retreat{z[0]+mx*11000,z[1]-19500};
             return navigate(retreat,true);
          }
          return {};
       }
       if(guard>=0&&best<49000){
          Pt intercept=predict(guard,iclamp(dist(p,pos(guard))/1050,3,18));
          if(me.cd_skill<=2&&!me.empower_blade_t&&near<17000)return {4,0};
          return navigate(intercept,true);
       }
       if(!in(p,meet,1700))return navigate(meet,true);
       return {1,aim(p,z),0};
    }
    // Collapse on the engaged defender from behind, not on the spawn lane.
    if(!baited&&mark>=0&&front<(st.hp<25000?34500:26500)&&cp>350&&in(p,pos(mark),50500)){
       if(near<10500){flankDone=true;return {};}
       return navigate(predict(mark,5),true);
    }
    Pt hide{z[0]-mx*28000,z[1]-13800};
    Pt rear{z[0]-mx*3800,z[1]+3000};
    i64 d=dist(p,z);
    if(st.owner_vis>=0&&los[0].def_s==Q&&me.cd_def<=2&&me.shield==0&&d<18000&&st.ready<=t+8)return {6,0};
    // After drawing the anchor, break line of sight on the outside of the crates.
    if(near<14500||risk>=25)pullUntil=t+30;
    if(st.hp<25000&&st.owner_vis>=0&&cp<435&&(near<20000||t<pullUntil||me.hp<5000))baited=true;
    if(baited){
       bool contact=false;
       for(int j=1;j<=2;++j)if(active(j))
          for(int k=3;k<6;++k)if(active(k)&&in(pos(j),pos(k),14000))contact=true;
       // A scoped defender needs to be pressured before the next windup.
       if(!contact&&cp<(opp_snipe?420:505)&&front>(opp_snipe?28500:15500)){
          Pt cover{z[0]-mx*28500,z[1]-18500};
          if(in(p,cover,2400))return {1,aim(p,z),0};
          return navigate(cover,true);
       }
       if(mark>=0&&near>10000)return navigate(predict(mark,5),true);
       flankDone=true;return {};
    }
    if(t<pullUntil){
       Pt cover{z[0]-mx*28400,z[1]-12700};
       if(in(p,cover,6500)||p[1]<cover[1])cover={z[0]-mx*14500,z[1]-32500};
       return navigate(cover,true);
    }
    if(d>7800||!line(p,z,E)){
       if(d<22500&&me.cd_skill<=2&&!me.empower_blade_t)return {4,0};
       return navigate(rear,true);
    }
    if(me.cd_main<=2&&me.cd_gcd<=2){
       if(me.cd_skill<=2&&!me.empower_blade_t)return {4,0};
       siegeAim=0;siegeWeapon=B;siegeUntil=t+9;
       return {2,aim(p,z),0};
    }
    if(d>4400)return navigate(offset(z,aim(z,p),3350),true);
    for(int turn:{39000,-39000}){
       Pt q=offset(z,aim(z,p)+turn,3600);
       if(legal(p,q,unit_rad(los[0].body)))return {1,aim(p,q),1000};
    }
    return navigate(hide,true);
 }
 Action siege(int risk){
    const auto& me=u[0];const auto my=los[0];const Pt p=own(),c{cart.x,cart.y};
    int dead=0; i64 near=200000,front=200000,resp=0;
    for(int j=3;j<6;++j)if(mask[j]=='1'){
       if(!u[j].alive){++dead;resp=imax(resp,u[j].respawn_t);}
       else if(active(j)){near=imin(near,dist(p,pos(j)));front=imin(front,dist(c,pos(j)));}
    }
    if(cp>=1500||limit<75)return {};
    if(style==5&&my.body==BODY_SMALL&&my.main_w==B){
       Action a=flank_first(risk);if(a.kind)return a;
    }
    int tech=first_repairer();
    if(tech>=0&&near>16000&&risk<17){
       Pt q=pos(tech),z{site[0].x,site[0].y};
       for(int k:{0,1}){
          int w=k?my.sub_w:my.main_w;
          if((w!=E&&w!=N)||!in(p,q,w==N?85000:49000)||!line(p,q,w))continue;
          // A body behind the base is screened. Keep burning down the base in that case.
          if(dist(p,z)<dist(p,q)&&seg_circle_dist2(p[0],p[1],q[0],q[1],z[0],z[1])<2300LL*2300)continue;
          if(me.cd_gcd<=2&&(k?me.cd_sub:me.cd_main)<=2){
             siegeAim=-1;last_enemy=tech;return {2+k,aim(p,q),0};
          }
       }
    }
    if(cp<407&&t<=430){Action a=advance_lane(risk,near);if(a.kind)return a;}
    if(t<=gunUntil&&site[2].hp>0&&site[2].ready<=t+3&&in(p,{site[2].x,site[2].y},5500)){
       Action fire=raid_mortar();if(fire.kind)return fire;
    }
    if(near<11800||risk>=28)return {};
    int support=objective_friends(c);
    const bool clear=dead==2||(front>30000&&near>25000);
    const bool pushing=in(p,c,cr);
    if(cp>=985&&cp<=1290&&dead&&(style!=5||dead==2)&&front>17500&&site[2].hp>0&&support>=1&&gunUntil<t){
       Pt pad{site[2].x,site[2].y};
       i64 eta=imax(0,dist(p,pad)-5000)/body_base_speed(my.body);
       if((dead==2||!against_live_site(1)||support==2&&front>30000)&&eta<=resp+65&&site[2].ready<=t+eta+5&&
          specialist(pad,true)==0&&me.hp>=3200)gunUntil=t+eta+65;
    }
    if(gunUntil>=t&&near>12500&&(support||in(p,{site[2].x,site[2].y},27500))){
       Action a=raid_mortar();if(a.kind)return a;
    }
    for(int id:{1,0})if(against_live_site(id)){
       const auto& st=site[id];Pt z{st.x,st.y};const i64 d=dist(p,z),dc=dist(c,z);
       const bool second=id==1,returning=!pushing&&dist(p,c)>23500&&cp>650;
       // Save long windups and cross-map detours for the second fight.
       if(!second&&returning&&risk<10&&near>32000&&front>15000&&d<48500&&me.cd_gcd<=2&&line(p,z,E)){
          if(my.main_w==E&&me.cd_main<=2)return {2,aim(p,z)};
          if(my.sub_w==E&&me.cd_sub<=2)return {3,aim(p,z)};
       }
       if(!second&&cp>=750&&st.hp>5500&&(d>28500||pushing))continue;
       if(d>81000||(!second&&cp>1390&&d>12500)||(second&&cp>1360))continue;
       bool won=clear&&dc<43500&&support>=1;
       bool cleanup=returning&&d<(second?29500:18000)&&st.hp<=(second?10500:5500)&&near>21500;
       if(raid==id&&((!second&&cp>750)||t>raidUntil||near<15000||!support||front<17500||me.hp<2400))raid=-1;
       // A blade-only trio has no ranged cover for a long solo siege.
       const bool covered=style!=5||st.hp<=10500||(dead==2&&support==2&&resp>=45&&d<28500);
       if(style==5&&!covered&&raid!=id)continue;
       if(covered&&raid<0&&my.body!=BODY_LARGE&&(second||cleanup||(cp<730&&d<23500&&(dead==2||st.hp<=8500)))&&(my.main_w==B||my.sub_w==B)&&near>19000&&d<36500&&me.hp>3500&&
          ((won&&(support==2||second)&&specialist(z,false)==0)||(cleanup&&specialist(z,false)==0))){
          raid=id;raidUntil=t+(cleanup?65:115);
       }
       bool detach=raid==id&&t<=raidUntil;
       bool focus=won||detach||cleanup;
       if(!focus&&near<23500&&st.hp>3500)continue;
       if(!focus&&front<17500&&near<37000&&st.hp>5500)continue;
       if(my.ult_s==Z&&me.sp>=10000&&d<71000&&st.hp>11000&&clear&&support>=1&&dc<52000){
          laser_facility=id;return {7,aim(p,z)};
       }
       if(me.cd_gcd<=2){
          for(int k=0;k<2;++k){
             int w=k?my.sub_w:my.main_w;
             if((k?me.cd_sub:me.cd_main)>2||w==F)continue;
             if(w==B){
                if(d>7400+unit_rad(my.body)||!line(p,z,E))continue;
             }else{
                if(d>(w==N?79500:48900)||!line(p,z,w))continue;
                if(w==N&&!focus&&(near<36500||(!support&&!pushing)||(!pushing&&d>53000&&cp<300)))continue;
                if(w==E&&!focus&&near<30000&&st.hp>5000)continue;
             }
             if(!k&&me.cd_skill<=2&&st.hp>4500&&
               ((w==N&&!me.double_ready_t)||(w==B&&!me.empower_blade_t)||(w==E&&!me.overload_t&&focus)))return {4,0};
             siegeAim=id;siegeWeapon=w;siegeUntil=t+(w==N?28:w==B?9:0);
             return {2+k,aim(p,z),0};
          }
       }
       // Large blades only step into reach if the cart itself covers the strike point.
       if(second&&won&&my.body==BODY_LARGE&&my.main_w==B&&pushing&&
          me.hp>me.max_hp/2&&me.cd_main<=8&&d>8700&&d<20000){
          Pt edge=offset(z,aim(z,c),7750);
          if(in(edge,c,cr-1600)&&legal(p,edge,unit_rad(my.body)))return navigate(edge,true);
       }
       if(detach){
          if(d>4600)return navigate(offset(z,aim(z,p),3300),true);
          // Circle the pad during blade cooldown instead of standing in the barrel.
          for(int turn:{39000,-39000}){
             Pt q=offset(z,aim(z,p)+turn,3600);
             if(legal(p,q,unit_rad(my.body)))return {1,aim(p,q),1000};
          }
       }
    }
    return {};
 }
 Action crack_site(int e,int risk){
    if(side||!(assault==2||assault==5||assault==7||assault==9||assault==11||assault==13)||!payload)return {};
    const auto p=own();auto my=los[0];const auto& me=u[0];
    if(me.cd_gcd>2||risk>=23||e>=0&&in(p,pos(e),10500))return {};
    int cover_count=0;
    for(int j=1;j<3;++j)if(active(j)&&in(pos(j),{cart.x,cart.y},cr-2400))++cover_count;
    const bool in_circle=in(p,{cart.x,cart.y},cr-1000);
    i64 best=-1;Action choice;
    for(int id=0;id<2;++id)if(against_live_site(id)){
       Pt z{site[id].x,site[id].y};
       const i64 d=dist(p,z);
       if(d>67000||!in(z,future_cart(125),71000))continue;
       if(assault==7&&site[id].hp>9000&&d>22000)continue;
       if((assault==11||assault==13)&&site[id].hp>6800&&!(cover_count==2&&d<27000&&e<0))continue;
       if(!in_circle&&cover_count==0&&d>11000)continue;
       const bool projected_exposure=in(z,future_cart(65),64000)&&line(z,future_cart(34),E);
       for(int a=0;a<2;++a){
          int w=a==0?my.main_w:my.sub_w;if((a==0?me.cd_main:me.cd_sub)>2)continue;
          if(w==E&&d>48600||w==N&&d>67000||w==B&&d>7250||w==F)continue;
          if(w!=B&&!line(p,z,w))continue;
          if(w==B&&NavGrid::segment_hits_wall(cfg,p[0],p[1],z[0],z[1],120))continue;
          if(w==N&&e>=0&&in(p,pos(e),19000))continue;
          i64 value=6000+(projected_exposure?5400:0)-d/10+std::max<i64>(0,12000-site[id].hp)/2;
          if(w==B)value+=5100;
          if(a==0&&w==E&&me.overload_t>0)value+=2100;
          if(e>=0&&in(p,pos(e),35000))value-=4700;
          if(e>=0&&u[e].hp<5000&&in(p,pos(e),42000))value-=6000;
          if(value>best){best=value;choice={2+a,aim(p,z),w==B&&d>=4200?1000:0};}
       }
    }
    return best>3800?choice:Action{};
 }
 std::pair<bool,Pt> mortar_leave_lane(const NoticeInfo& w,Pt goal,int rest)const{
    const auto p=own();const i64 myrad=unit_rad(los[0].body),speed=body_base_speed(los[0].body);
    const Pt c{w.x,w.y};const auto approach=aim(c,p);i64 best=-99999999;Pt chosen=goal;
    const auto future=future_cart(std::max(10,rest*3/2));
    const auto ring_now=Pt{cart.x,cart.y};
    const bool in_now=in(p,ring_now,cr);
    for(i64 s:{0,-27000,27000,-55000,55000,-82000,82000,-110000,110000,-140000,140000,180000}){
       Pt z=offset(c,norm_mdeg(approach+mx*s),w.radius+1250);
       if(!valid(z,myrad+150)||!legal(p,offset(p,aim(p,z),speed*4),myrad))continue;
       i64 ds=dist(p,z);bool straight=legal(p,z,myrad);
       i64 value=-ds*2-dist(z,goal)/7;
       if(in(z,future,cr-400))value+=13500;
       if(in_now&&in(z,ring_now,cr-400))value+=2200;
       if(!straight)value-=11500;
       if(ds>speed*rest+(u[0].cd_move<=2&&los[0].move_s==D?5500:0))value-=18000;
       for(int j=1;j<3;++j)if(active(j)&&in(z,predict(j,rest),4200))value-=3600;
       if(value>best){chosen=z;best=value;}
    }
    return {best>-99999999,chosen};
 }

 // On the way back from spawn, clear the water corner before turning
 // toward the open end of the one-way slope. Dodge along this route.
 Action rejoin_lane(i64 enemy){
    const auto p=own();const auto& me=u[0];auto my=los[0];
    const i64 x=p[0]*mx,y=p[1],r=unit_rad(my.body),v=body_base_speed(my.body);
    Pt c{cart.x,cart.y},z{site[0].x,site[0].y};
    if(exitStarted<100||cp<740||enemy<26000||in(p,c,32000)||y>=-8500||y<-40300||
       x>-12200||x<-66500||c[1]<-6500)return {};
    for(int j=3;j<6;++j)if(active(j)&&(u[j].laser_t>0||u[j].windup_kind==6)&&in(pos(j),p,138000))return {};
    for(const auto& w:warns)if(w.tick+flight-t<36&&in(p,{w.x,w.y},w.radius+5500))return {};
    Pt goal{-20700*mx,-6500};
    if(y<-22300&&x<-44000)goal={-49800*mx,-20500};
    else if(x>-21700)goal={-18500*mx,-4900};
    i64 heading=aim(p,goal);
    if(my.move_s==D&&me.cd_move<=2&&dist(p,goal)>7200&&legal(p,offset(p,heading,6000),r,true))
       return {5,heading};
    // Count only the part of a projectile path that overlaps the moving player.
    i64 best=INT64_MIN,dir=0;
    for(int turn:{0,19000,-19000,38000,-38000,58000,-58000,78000,-78000}){
       i64 a=norm_mdeg(heading+turn);
       Pt next=offset(p,a,v*8);
       if(!legal(p,next,r))continue;
       i64 score=dist(p,goal)-dist(next,goal)-projected_risk(p,next,8)*2;
       if(score>best){best=score;dir=a;}
    }
    if(best==INT64_MIN)return navigate(goal,true);
    if(best<=0)return {};
    if(against_live_site(0)&&me.cd_gcd<=2&&in(p,z,48400)&&line(p,z,E)&&
       !projected_risk(p,p,6)){
       if(my.main_w==E&&me.cd_main<=2)return {2,aim(p,z)};
       if(my.sub_w==E&&me.cd_sub<=2)return {3,aim(p,z)};
    }
    return {1,dir,1000};
 }
 Action evade(Pt goal){
    if(!level)return {};
    const auto& me=u[0];auto my=los[0];auto p=own();i64 spd=body_base_speed(my.body),rr=unit_rad(my.body);
    for(auto& w:warns){
       Pt center{w.x,w.y};i64 rest=w.tick+flight-t,d=dist(center,p);
       if(rest<2||d>w.radius+(level>=3?800:1800))continue;
       if(level>=3&&rest>iclamp((w.radius-d+1800)/spd,8,60)+5&&d>w.radius*2/3)continue;
       if(!side&&assault>=1&&assault!=6&&assault!=10&&assault!=11){
          if((assault==12||assault==15)&&my.body==L&&me.hp+me.shield>9700&&d>w.radius*88/100&&in(p,{cart.x,cart.y},cr-1700))continue;
          auto [ok,z]=mortar_leave_lane(w,goal,int(rest));
          if(ok){
             i64 a=aim(p,z), deficit=dist(p,z)-spd*(rest-4);
             if(my.move_s==D&&me.cd_move<=2&&rest<22&&deficit>350&&legal(p,offset(p,a,6000),rr,true))return {5,a};
             return navigate(z);
          }
       }
       auto a=aim(center,p);if(d<100)a=aim(center,goal);
       if(my.move_s==D&&me.cd_move<=2&&rest<20&&legal(p,offset(p,a,6000),rr,true))return {5,a};
       Pt q=offset(center,a,w.radius+2800);
       for(i64 of:{0,35000,-35000,68000,-68000,100000,-100000}){
            Pt z=offset(center,norm_mdeg(a+of),w.radius+2400);
            if(valid(z,rr)&&legal(p,offset(p,aim(p,z),spd*2),rr)){q=z;break;}
       }return navigate(q);
    }
    auto [risk,a]=incoming(p,level==1?7:level==2?10:14);
    if(risk<=0||me.invuln_t>5||me.bless_t>10)return {};
    if(path_polish&&risk<28){
       const i64 still=projected_risk(p,p,10);
       if(still==0&&risk<15)return {};
       if(still<=4500&&me.hp>6500&&my.main_w==B&&in(p,{cart.x,cart.y},cr-1000))return {};
    }
    if((level>=3||mid_tune)&&risk<7&&me.hp+me.shield>9500&&in(p,{cart.x,cart.y},cr-6000)&&(my.main_w==B||style==6||style>=14))return {};
    if(my.move_s==I&&me.cd_move<=2&&risk>=25)return {5,0};
    if(my.def_s==V&&me.cd_def<=2&&risk>=(side?9:11)&&risk<35)return {6,a};
    i64 pick=0,best=-1000000;
    for(i64 of:{90000,-90000,65000,-65000,115000,-115000,140000,-140000}){
        i64 dir=norm_mdeg(a+of);Pt q=offset(p,dir,spd*6);
        if(!legal(p,q,rr))continue;
        int e=incoming(q,15).first;
        i64 sc=-1800*e-dist(q,goal)/4;
        if(path_polish){
           auto q2=offset(p,dir,spd*10);
           if(!legal(p,q2,rr))q2=q;
           sc+=-3*projected_risk(p,q2,10)+std::min<i64>(4000,dist(p,goal)-dist(q2,goal));
        }
        if(in(p,{cart.x,cart.y},cr)&&!in(q,{cart.x,cart.y},cr))sc-=900;
        if(!side&&assault>0)sc-=site_threat_cost(q,false);
        if(sc>best){best=sc;pick=dir;}
    }
    if(best==-1000000)return {};
    if(my.move_s==D&&me.cd_move<=2&&risk>=17&&legal(p,offset(p,pick,6000),rr,true))return {5,pick};
    return {1,pick,1000};
 }
 Pt cart_goal(int e){
    auto p=pos(0);auto my=los[0];i64 r=unit_rad(my.body);Pt c{cart.x,cart.y};
    Pt lead=future_cart(28);i64 forward=(track.empty()?90000:(lead==c?aim(c,track.back()):aim(c,lead)));
    i64 focus=(e<0?norm_mdeg(forward+(side?0:180000)):aim(c,pos(e)));
    std::array<i64,3> aa{(side?0:85000),mx*80000,-mx*80000};
    if(level==0){auto q=cart_stand_point(cfg,lk,gates,ledges,cart,p[0],p[1],r,role);return {q.first,q.second};}
    i64 desired=(my.main_w==B?7000:my.main_w==N?12800:my.main_w==F?12100:10800);
    if(style>=12&&!side&&role==0)desired=9400;
    if(style>=14&&payload&&side&&e>=0&&my.main_w!=B)desired=13600;
    if(side&&my.main_w==B)desired=8000;
    if(e<0&&side)desired=my.main_w==B?cr+1200:cr+2900;
    if(style>=8){
       if(side){aa[0]=0;aa[1]=mx*(style==11?120000:75000);}
       else {aa[0]=my.main_w==B?mx*40000:mx*90000;aa[1]=-mx*78000;aa[2]=mx*138000;}
    }
    i64 base=norm_mdeg(focus+aa[role]), bestsc=-999999999;Pt q{c[0],c[1]};
    for(i64 ang:{0,30000,-30000,62000,-62000,95000,-95000,120000,-120000,180000}){
       auto z=offset(c,norm_mdeg(base+mx*ang),desired);
       if(!valid(z,r+100))continue;
       i64 sc=-dist(p,z)/2-iabs(ang)/20;
       if(level>=3){
          if(style>=12&&payload){
             int close_friends=0,close_foes=0;
             for(int j=1;j<3;++j)if(active(j)&&in(z,pos(j),22000))++close_friends;
             for(int j=3;j<6;++j)if(active(j)&&in(z,pos(j),8400))++close_foes;
             sc+=close_friends*(style==16?3900:1900)-close_foes*(my.main_w==B?1350:4200);
             if(side&&role==0&&cp>850&&in(z,future_cart(72),cr+800))sc+=4400;
             if(!side&&cp<1510&&in(z,future_cart(40),cr+1200))sc+=4200;
          }
          if(side&&e>=0&&my.main_w!=B&&line(z,pos(e)))sc+=5500;
          if(!side&&e>=0&&my.main_w==B&&line(z,pos(e)))sc+=5000;
          if(e>=0&&my.main_w!=B&&in(pos(e),z,9000))sc-=6000;
          for(int k=1;k<3;++k)if(active(k)&&in(z,pos(k),3800))sc-=4000;
       }
       if(!legal(p,z,r))sc-=level>=3?2800:1300;
       if((adapt_arms||path_polish)&&payload&&opp_energy>=1){
          int screened=0;
          for(int k=3;k<6;++k)if(active(k)&&los[k].main_w==E&&in(z,pos(k),48500)&&!line(pos(k),z,E))++screened;
          sc+=screened*(side?3300:5100);
          if(my.main_w==B&&e>=0&&in(pos(e),z,14600))sc+=3600;
       }
       if(!side&&assault>0)sc-=site_threat_cost(z);
       if(sc>bestsc){bestsc=sc;q=z;}
    }
    if(bestsc==-999999999){auto b=cart_stand_point(cfg,lk,gates,ledges,cart,p[0],p[1],r,role);q={b.first,b.second};}
    return q;
 }
 Pt ring_goal(Pt fallback,int e,int allies)const {
    if(e<0||!payload)return fallback;
    const auto my=los[0];const auto& me=u[0];Pt p=own(),c{cart.x,cart.y};
    const i64 pd=dist(p,c),r=unit_rad(my.body),spd=body_base_speed(my.body);
    if(pd>cr+13700)return fallback;
    const bool blade=my.main_w==B;
    const bool frontline=blade&&me.hp>=3300;
    const i64 direction=aim(c,pos(e));
    const i64 base=norm_mdeg(direction+(frontline?mx*29000:(role%2==0?1:-1)*mx*82000));
    const i64 desired=frontline?8400:my.main_w==F?12100:13200;
    const bool need_body=(allies==0||me.hp>=4200||side);
    const Pt shift=future_cart(side?38:25);
    std::array<Pt,6> projected{};
    for(int j=0;j<6;++j)if(active(j))projected[j]=predict(j,9);
    i64 high=-999999999;Pt best=fallback;
    auto score=[&](Pt z,i64 lane) {
      if(!valid(z,r+100))return;
      if(dist(p,z)>10500&&!legal(p,offset(p,aim(p,z),spd*5),r))return;
      const i64 radius=dist(z,c);
      if(need_body&&radius>cr-300)return;
      i64 v=-dist(z,p)/2-lane;
      if(!legal(p,z,r))v-=8200;
      if(radius<=cr-400)v+=need_body?7800:2100;
      if(in(z,shift,cr+300))v+=2200;
      if(!side&&allies==0&&dist(z,shift)>cr+1000)v-=3200;
      if(side&&role==0&&me.hp>=5300&&radius<10000)v+=1300;
      if(frontline&&in(z,projected[e],11700))v+=me.hp>=6000?5900:3600;
      if(!blade&&my.main_w!=F&&line(z,projected[e],my.main_w))v+=2600;
      for(int j=1;j<3;++j)if(active(j)){
        const i64 d=dist(z,projected[j]);
        if(d<4300)v-=3*(4300-d);
        if(d<9600&&my.main_w==F&&u[j].hp*3<u[j].max_hp*2)v+=1500;
      }
      for(int j=3;j<6;++j)if(active(j)){
        const i64 d=dist(z,projected[j]);
        if(los[j].main_w==B&&d<12800){
          const i64 risk=12800-d;
          v-=frontline?risk/(u[j].cd_main<9?2:4):risk*(u[j].cd_main<9?3:2);
        }else if(los[j].main_w==E&&d<36000&&!line(projected[j],z,E))v+=3000;
        else if(los[j].main_w==N&&d<54000&&!line(projected[j],z,N))v+=1700;
      }
      for(const auto& w:warns)if(w.tick+flight-t<28&&in(z,{w.x,w.y},w.radius))v-=18000;
      if(v>high){high=v;best=z;}
    };
    score(p,500);
    score(fallback,0);
    for(i64 d:{0,-33000,33000,-63000,63000,-94000,94000,-125000,125000,180000}) {
       score(offset(c,norm_mdeg(base+mx*d),desired),iabs(d)/40);
       score(offset(c,norm_mdeg(base+mx*d),frontline?12000:10200),iabs(d)/40+900);
    }
    return best;
 }
 Pt intercept(Pt base,int e)const{
    if(!side||!payload||reserve_quick&&role==0||reserve_heal&&role==1||opp_staff<1||opp_snipe>0||opp_energy==0||cp<48||cp>1558||recent_delta<16)return base;
    const auto my=los[0];const auto& me=u[0];const auto p=own();const Pt c{cart.x,cart.y};
    if(in(p,c,cr+7500)||e>=0&&in(p,pos(e),15800))return base;
    const i64 rad=unit_rad(my.body);i64 speed=body_base_speed(my.body);
    i64 winner=-999999999;Pt point=base;
    for(i64 look:{50,85,125,165,205,265,325,395}){
       if(cp+look>1585)continue;
       const auto z=future_cart(look);auto ahead=future_cart(look+18);
       i64 course=aim(z,ahead);
       for(i64 ag:{0,48000,-48000}){
          auto q=offset(z,norm_mdeg(course+mx*(role==0?ag:-ag)),my.main_w==B?7100:9500);
          if(!valid(q,rad+70))continue;
          i64 d=dist(p,q), arrival=(d-(me.cd_move<9?3500:0))/speed;
          if(!legal(p,q,rad))arrival=arrival*142/100+13;
          if(me.spawn_haste_t>10)arrival-=std::min<i64>(me.spawn_haste_t*24/100,arrival/4);
          const i64 cart_eta=look*24/std::min<i64>(36,std::max<i64>(19,recent_delta));
          i64 margin=cart_eta-arrival;
          i64 score=35000-60*cart_eta-84*std::max<i64>(0,margin-42)-720*std::max<i64>(0,-margin-9)-iabs(ag)/80;
          if(!legal(p,offset(p,aim(p,q),speed*5),rad))score-=3700;
          if(e>=0&&in(q,predict(e,25),9500))score-=1700;
          if(score>winner){winner=score;point=q;}
       }
    }
    return winner>10000?point:base;
 }
 Pt frontline_intercept(Pt old,int e)const{
    if(!payload||!side||opening<33||opening>39||cp<10||cp>1450)return old;
    auto p=own();auto my=los[0];auto& me=u[0];const i64 r=unit_rad(my.body);
    if(in(p,{cart.x,cart.y},cr+3200)||e>=0&&in(p,pos(e),17500))return old;
    if(recent_delta<15&&t>160)return old;
    const i64 speed=body_base_speed(my.body);
    Pt best=old;i64 hi=-50000;
    for(i64 n:{44,64,86,110,155,205,264,330}){
      if(cp+n>1585)continue;
      auto base=future_cart(n);auto ahead=future_cart(n+16);const auto a=aim(base,ahead);
      for(i64 d:{0,-54000,54000}){
        if(role==1&&d==0)continue;
        auto z=offset(base,norm_mdeg(a+mx*d),role==0?7700:11800);
        if(!valid(z,r+180))continue;
        const auto route=dist(p,z);
        const i64 eta=(std::max<i64>(0,route-(me.cd_move<6?4400:0))*(legal(p,z,r)?100:130))/(speed*100);
        const i64 arrival=n*24/std::clamp<i64>(recent_delta,22,36);
        const i64 after=arrival-eta;
        i64 score=51000-108*arrival-1000*std::max<i64>(0,-after-9)-140*std::max<i64>(0,after-44)-iabs(d)/15;
        const auto direction=aim(p,z);
        if(!legal(p,offset(p,direction,speed*6),r))score-=3800;
        for(int id=0;id<2;++id)if(site[id].owner_vis>=0&&site[id].hp>0&&in(z,{site[id].x,site[id].y},51000))score+=1100;
        if(score>hi){hi=score;best=z;}
      }
    }
    return hi>=19000?best:old;
 }
 bool separated(Pt p,int e) const{
    if(!regroup_mode||!payload||side||cp<135||role==0||e>=0&&in(p,pos(e),18200))return false;
    const Pt c{cart.x,cart.y};
    if(in(p,c,30000))return false;
    for(int j=1;j<3;++j)if(active(j)&&in(pos(j),c,26000)&&!in(p,pos(j),33000))return true;
    return false;
 }
 Pt against_scoped_line(Pt p,Pt original,int e){
    if(!regroup_mode||!payload||side||cp<145)return original;
    const auto& me=u[0];const i64 rad=unit_rad(los[0].body);const Pt c{cart.x,cart.y};
    const auto ed=e<0?999999:dist(p,pos(e));
    if(ed<9700)return original;
    if(separated(p,e))return cart_goal(e);
    if(regroup_mode==4||!in(p,c,cr+9500))return original;
    int near=0,wait=999,snipe=-1;
    for(int j=1;j<3;++j){
      if(active(j)&&in(predict(j,9),c,cr+5200))++near;
      if(!u[j].alive&&u[j].max_hp>0)wait=std::min<int>(wait,int(u[j].respawn_t));
    }
    for(int j=3;j<6;++j)if(active(j)&&los[j].main_w==N&&in(p,pos(j),92500)){
       if(snipe<0||dist(p,pos(j))<dist(p,pos(snipe)))snipe=j;
    }
    if(snipe<0)return original;
    if(regroup_mode>=5&&role==0&&near>=1&&in(p,c,cr+5800)&&!in(original,c,cr-900)&&
          (e<0||!in(pos(e),c,cr+5500))&&me.hp+me.shield>=5100){
       const auto c0=cart_goal(e);
       if(in(c0,c,cr-400))original=c0;
    }
    if(regroup_mode==1&&near==0&&wait<=42&&!in(p,c,cr-700)&&me.hp<me.max_hp*4/5){
       const auto q=offset(c,aim(c,p),cr+1600);
       if(valid(q,rad)&&!line(pos(snipe),q,N))return q;
    }
    if(regroup_mode<3||near==0&&!in(p,c,cr-450)||ed<12300)return original;
    const auto goal=future_cart(9), sni=pos(snipe);
    if(in(original,goal,cr-650)&&!line(sni,original,N))return original;
    Pt best=original; i64 top=-9999999;
    const i64 path=aim(goal,p);
    for(i64 delta:{0,-28000,28000,-57000,57000,-90000,90000,-122000,122000,180000}){
      Pt q=offset(goal,norm_mdeg(path+mx*delta),cr-2800);
      if(!valid(q,rad)||!legal(p,q,rad))continue;
      i64 score=-dist(p,q)-dist(original,q)/2;
      if(!line(sni,q,N))score+=16700;
      if(ed<23000&&e>=0&&los[e].main_w==B&&!in(q,pos(e),12600))score+=6800;
      for(int j=1;j<3;++j)if(active(j)&&in(q,predict(j,9),4300))score-=4000;
      if(score>top){top=score;best=q;}
    }
    if(top<=-9999999||line(sni,best,N)&&in(original,goal,cr-650))return original;
    return best;
 }
 Pt move_goal(int e){
    auto p=pos(0);auto my=los[0];const auto& me=u[0];Pt c{cart.x,cart.y},q=cart_goal(e);
    i64 ed=e<0?999999:dist(p,pos(e)),pd=dist(p,c);
    int allies=0;for(int j=1;j<3;++j)if(active(j)&&in(pos(j),c,cr-1500))++allies;
    if(e>=0&&my.main_w==B&&level>=2){
        i64 max_chase=(style==5?23000:17000)+(side?0:3000);
        if(style>=8)max_chase=side?19500:24000;
        if(style==9||style==12)max_chase=side?16500:21500;
        if(style==10||style==13)max_chase=side?21500:26500;
        if(style>=17)max_chase=(side?17800:24000)+(style==19?3600:0);
        if(ed<max_chase&&in(pos(e),c,max_chase+4000)&&(side||style>=5||allies>=1)&&!(side&&role==0&&pd>cr+2200)){
            Pt pred=predict(e,5);const i64 reach=5300+unit_rad(my.body)+unit_rad(los[e].body);
            if(ed>reach-1000||!line(p,pred))q=offset(pred,aim(pred,p),reach-1800);
            else if(level>=3&&u[e].stun_t>8&&side&&in(p,c,cr))q=p;
        }
    }
    if(e>=0&&level>=3&&my.main_w!=B){
       const bool ranged_lane=style==6||style==7||style==9||style>=11;
       if(los[e].main_w==B&&ed<(ranged_lane?15600:13500)&&(ranged_lane||me.hp<me.max_hp*9/10)){
          const i64 away=aim(pos(e),p), rad=unit_rad(my.body);
          Pt z=offset(p,away,side?14500:10500);
          if(style==6||style>=14){
            Pt threat=predict(e,12); i64 ms=-99999999;
            // Sideways kite: trade angular separation for keeping a body in the objective.
            for(i64 off:{-85000,85000,-55000,55000,-30000,30000,0}){
              auto m=norm_mdeg(away+mx*off);Pt zz=offset(p,m,style>=14?10500:9300);
              if(!valid(zz,rad)||!legal(p,zz,rad))continue;
              i64 score=std::min<i64>(19000,dist(threat,zz))*2;
              if(in(zz,c,cr-500))score+=13800;
              else if(in(p,c,cr)&&me.hp<2500)score-=1500;
              if(line(zz,pos(e)))score+=2200;
              for(int j=1;j<3;++j)if(active(j)&&in(zz,pos(j),4500))score-=4700;
              if(score>ms){ms=score;z=zz;}
            }
          }
          if((side||allies>0||ed<8500||style==6)&&valid(z,rad))q=z;
       } else if(my.main_w==N && (side||allies>=2) && pd<(side?20700:15800)&&ed>18000&&ed<67000&&line(p,pos(e),N)){
          q=p;
       }
    }
    if(ring_control&&e>=0&&ed<28500)q=ring_goal(q,e,allies);
    if(opening<0&&level&&side&&payload&&!(style==4||style==5||style==2||style>=9)&&ed>14500){
       int id=role==0?0:1;
       i64 sd=dist(p,{site[id].x,site[id].y});
       if(level>1&&role==1&&t<280&&site[id].owner_vis<0&&sd<(mid_tune?17000:30000)&&cp<245)q={site[id].x,site[id].y};
       else if(role==1&&style!=7&&t>=140&&cp>300&&site[2].hp>0&&site[2].ready<=t+40&&dist(p,{site[2].x,site[2].y})<(style>=8?19500:mid_tune?0:14500)&&cp<1450)
          q={site[2].x,site[2].y};
    }
    if(opening<0&&side&&payload&&style==14&&role==1&&ed>20000&&cp<430&&t<400){
       for(int id:{1,0})if(site[id].owner_vis<0&&dist(p,{site[id].x,site[id].y})<31000){q={site[id].x,site[id].y};break;}
    }
    if((level>=3||mid_tune) && (!side||role==1) && ed>9500){
       for(int k=0;k<2;++k){
         Pt item=k?Pt{cfg.sp_item_x,cfg.sp_item_y}:Pt{cfg.hp_item_x,cfg.hp_item_y};
         if(!(k?sp_on:hp_on))continue;
         i64 d=dist(p,item);if(d>(style>=8?24000:17000)||(!side&&allies==0&&d>9000&&pd<cr))continue;
         if(k?me.sp<9000:me.hp*3<me.max_hp*2){
           bool nearest=true;for(int j=1;j<3;++j)if(active(j)&&dist(pos(j),item)+1500<d)nearest=false;
           if(nearest)q=item;
         }
       }
    }if(style>=17&&payload){
       int foes=0,friends=0,resp=999;const i64 rad=unit_rad(my.body);
       for(int j=3;j<6;++j)if(active(j)&&in(pos(j),c,cr+3600))++foes;
       for(int j=1;j<3;++j){
         if(active(j)&&in(pos(j),c,cr+3100))++friends;
         if(!u[j].alive&&u[j].max_hp>0)resp=std::min(resp,int(u[j].respawn_t));
       }
       if(!side&&style==17&&friends==0&&foes>=2&&resp<24&&ed>9500&&cp<1440&&pd<31000){
           Pt hold=offset(c,aim(c,p),cr+1500);
           if(valid(hold,rad))q=hold;
       }
       if(!side&&(style==18||style==19)&&no_progress>42&&foes>=1&&friends>=1&&role>0&&my.main_w!=B){
           i64 bias=(role==1?1:-1)*mx*88000, a=aim(c,e>=0?pos(e):p);
           Pt flank=offset(c,norm_mdeg(a+bias),cr-1700);
           if(valid(flank,rad)&&(!in(flank,p,2500)||!line(p,pos(e>=0?e:0))))q=flank;
       }
       if(side&&style>=18&&role==0&&foes>=2&&pd<cr+6000&&cp>750&&ed>9000){
           Pt z=future_cart(55);i64 a=aim(z,p);auto stop=offset(z,a,6800);
           if(valid(stop,rad)&&in(stop,c,cr-500))q=stop;
       }
    }
    if(!side&&payload&&assault>=16&&pd<cr+14500&&cp<1585){
       Pt need=future_cart(18);
       const int total=objective_friends(need),opp=objective_foes(need);
       if(total<2||opp>0){
          if(in(p,c,cr-600)&&!in(q,need,cr-500)&&(ed>8100||my.main_w!=B))q=cart_goal(e);
          if(!in(p,c,cr-600)&&dist(p,q)>8000&&ed>10000&&!in(q,need,cr-800))q=cart_goal(e);
          if(assault==18&&role==2&&total<=1&&ed>17500){
             const i64 path=aim(c,need);
             auto hold=offset(need,norm_mdeg(path+mx*72000),cr-4400);
             if(valid(hold,unit_rad(my.body)))q=hold;
          }
       }
    }
    if(intercept_control)q=intercept(q,e);
    if(opening>=33&&opening<40)q=frontline_intercept(q,e);
    if(payload&&side&&active_opening>=21&&active_opening<=23&&e<0&&pd>cr+7800&&cp<710){
       // Anticipate the meeting point; do not follow a moving cart from behind.
       const i64 ahead=std::clamp<i64>(dist(p,c)/450,65,270);
       auto future=future_cart(ahead);
       const auto pp=offset(future,aim(future,p),role==0?10300:14000);
       if(valid(pp,unit_rad(my.body)))q=pp;
    }
    return against_scoped_line(p,q,e);
 }
 // Defensive opening variants are deliberately isolated from the tactical engine.
 // A queued job blocks normal actions only before its time/progress cap.
 int choose_opening_job() const{
    if(opening<0||!side)return -1;
    static constexpr int S=-1, left=0, right=1, early=2;
    static constexpr int jobs[][2][3]={
      {{S,S,S},{S,S,S}},                         // 0 direct/direct
      {{left,S,S},{S,S,S}},                      // 1 left anchor, secondary direct
      {{S,S,S},{right,S,S}},                     // 2 right support, anchor direct
      {{left,S,S},{right,S,S}},                  // 3 split dual
      {{S,S,S},{right,left,S}},                  // 4 secondary owns both, right first
      {{S,S,S},{left,right,S}},                  // 5 secondary owns both, left first
      {{S,S,S},{early,S,S}},                     // 6 early mortar only
      {{left,S,S},{early,S,S}},                  // 7 left + early
      {{left,S,S},{early,right,S}},              // 8 split dual + early
      {{S,S,S},{early,right,left}},              // 9 solo dual + early
      {{left,S,S},{right,S,S}},                  // 10 split with front protection
      {{left,S,S},{early,right,S}},              // 11 split+early with front protection
      {{S,S,S},{early,right,left}},              // 12 solo early, cut slow second deployment
      {{S,S,S},{right,left,S}},                  // 13 solo right-left, cut slow second deployment
      {{right,S,S},{left,S,S}},                  // 14 role-crossed split dual
      {{S,S,S},{early,left,right}},              // 15 solo early, left before right
      {{left,S,S},{early,right,S}},              // 16 delayed aim, same split jobs as f8
      {{S,S,S},{early,S,S}},                     // 17 delayed aim, mortar only
      {{left,S,S},{early,right,S}},              // 18 early shot leads a longer advance
      {{S,S,S},{early,right,left}},              // 19 early ahead, solo dual
      {{left,S,S},{early,S,S}},                  // 20 early ahead, lone left
      {{S,S,S},{S,S,S}},                         // 21 forward interception only
      {{S,S,S},{right,S,S}},                     // 22 anchor forward + single right
      {{left,S,S},{right,S,S}}                   // 23 split, forward after setup
    };
    if(active_opening<0||active_opening>=int(std::size(jobs))||opening_job>=3)return -1;
    return jobs[active_opening][role%2][opening_job];
 }
 Pt facility_goal(int id) const{
    const Pt p=pos(0),q{site[id].x,site[id].y};
    const i64 radial=unit_rad(los[0].body)+200, step=id==2?100:700;
    Pt best=q;i64 cost=INT64_MAX;
    for(i64 x=q[0]-5200;x<=q[0]+5200;x+=step)for(i64 y=q[1]-5200;y<=q[1]+5200;y+=step){
      Pt w{x,y};const i64 d=sq(p,w);
      if(d>=cost||!in(q,w,5200)||!valid(w,radial))continue;
      if(NavGrid::segment_hits_wall(cfg,x,y,q[0],q[1],1)||
         ledge_blocks_seg(ledges,x,y,q[0],q[1],1,false,false))continue;
      cost=d;best=w;
    }
    return best;
 }
 Pt aim_early_mortar()const{
    // Open broadcast and the 60-tick fall time are both public; aim at
    // the reachable rail corridor instead of where enemies stood at launch.
    i64 lead=std::clamp<i64>(recent_delta,9,36)*63/24;
    if(cartSlow>0)lead=lead*(630-3*imin(63,cartSlow))/630;
    if(cp<=7&&t<85)lead=91;
    if(active_opening>=18&&active_opening<=20)lead=std::min<i64>(135,lead+24);
    std::array<Pt,5> aim_points{future_cart(lead),future_cart(lead-14),future_cart(lead+15),future_cart(lead+32),future_cart(lead-34)};
    i64 best=-1;Pt chosen=aim_points[0];
    for(auto z:aim_points){
       i64 points=0;
       for(int j:{-38,-20,0,20,40}){
          const i64 d=dist(z,future_cart(lead+j));
          points+=(j==0?4:j==20||j==-20?3:1)*imax(0,warning-d);
       }
       for(int k=1;k<3;++k)if(active(k)&&in(z,predict(k,30),warning-4000))points-=13500;
       if(points>best){best=points;chosen=z;}
    }
    return chosen;
 }
 i64 refreshStart=0;bool firstRefreshed=false;
 std::pair<bool,Action> use_opening(int e){
    if(opening<0||!side||!payload)return {false,{}};
    const auto p=pos(0);const auto my=los[0];const i64 r=unit_rad(my.body);
    auto advance=[&](){++opening_job;opening_site=-1;};
    for(int n=0;n<3;++n){
      int id=choose_opening_job();if(id<0)return {false,{}};
      auto& st=site[id];Pt z{st.x,st.y};const i64 d=dist(p,z), ed=e<0?999999:dist(p,pos(e));
      // Hold a single protected channel before the first team fight.
      if(level>=3&&id==0&&st.owner_vis>=0&&cp<400&&ed>26000&&
         d<=5600&&st.hp<=18000&&!firstRefreshed){
         if(!refreshStart)refreshStart=t;
         if(t-refreshStart<116)return {true,Action{10,0}};
         firstRefreshed=true;
      }
      if(id==0&&refreshStart)firstRefreshed=true;
      if(id<2&&st.owner_vis>=0||id==2&&opening_submitted&&st.ready>t+100){advance();continue;}
      if(id==2&&(t>220||cp>265||st.hp<=0)){
         advance();continue;
      }
      if(id<2&&t>720){advance();continue;}
      if(id<2&&(active_opening==10||active_opening==11||active_opening==12||active_opening==13)&&
           (ed<12700&&d>6100||cp>(id==0?650:1110)&&d>11300)){
         advance();continue;
      }
      const bool contact=d<=5600&&
        !NavGrid::segment_hits_wall(cfg,p[0],p[1],z[0],z[1],1)&&
        !ledge_blocks_seg(ledges,p[0],p[1],z[0],z[1],1,false,false);
      if(contact){
         if(id==2){
           if(st.ready>t+2){advance();continue;}
           if((active_opening==16||active_opening==17)&&t<103)return {true,Action{}};
           opening_submitted=true;auto q=aim_early_mortar();return {true,Action{9,2,q[0],q[1]}};
         }
         return {true,Action{st.hp>0?9:10,id}};
      }
      if(opening_site!=id){opening_site=id;opening_goal=facility_goal(id);}
      if(id==2&&t<110&&opening_job==0&&role==1&&my.move_s==D){
        const i64 yaw=aim(p,opening_goal);Pt dash_pos=offset(p,yaw,6000);
        if(u[0].cd_move<=2&&!legal(p,dash_pos,r)&&legal(p,dash_pos,r,true))return {true,Action{5,yaw}};
        return {true,Action{1,yaw,1000}};
      }
      if(id<2&&opening>=35&&opening<40&&my.move_s==D&&u[0].cd_move<=2&&d>13600&&legal(p,opening_goal,r)){
         i64 yaw=aim(p,opening_goal);
         if(legal(p,offset(p,yaw,6000),r,true))return {true,Action{5,yaw}};
      }
      return {true,navigate(opening_goal,true)};
    }
    return {false,{}};
 }

 bool clear_future(Pt dest,int w)const{return line(own(),dest,w);}
 Action facility(int e){
   Pt p=pos(0);if(level<=0||!payload||side&&opening>=0)return {};
   for(int i=0;i<3;++i){const auto& st=site[i];Pt z{st.x,st.y};
      if(!in(p,z,5550)||NavGrid::segment_hits_wall(cfg,p[0],p[1],z[0],z[1],1)||ledge_blocks_seg(ledges,p[0],p[1],z[0],z[1],1,false,false))continue;
      if(i<2&&!side)continue;
      if(st.hp<=0){if(e<0||dist(p,pos(e))>32500)return {10,i};continue;}
      if(i<2&&st.owner_vis<0)return {9,i};
      if(i==2&&e>=0&&t+2>=st.ready){
         Pt c{cart.x,cart.y};
         if(level<3){Pt q=pos(e);return {9,2,q[0],q[1]};}
         Pt b{};i64 ba=-1;
         std::vector<Pt> cand{c,future_cart(55),future_cart(110)};
         for(int j=3;j<6;++j)if(active(j)){cand.push_back(predict(j,25));cand.push_back(pos(j));}
         for(auto q:cand){
             if(!NavGrid::inside_hex(cfg,q[0],q[1],500))continue;
             i64 v=0;for(int j=0;j<6;++j)if(active(j)){
               i64 d=dist(predict(j,j<3?20:36),q);if(d>=warning)continue;
               v+=(j>=3?1:-2)*(warning-d+7200);
             }
             if(side&&in(q,c,warning))v+=11000;
             if(v>ba){ba=v;b=q;}
         }
         if(ba>0)return {9,2,b[0],b[1]};
      }
   }return {};
 }
 // Defender frame, Y increases out of spawn. Commit the dash only if
 // the whole body will clear the ledge after the three queued moves.
 std::pair<bool,Action> sortie(i64 ed){
    auto& me=u[0];const Pt p=pos(0),q=own();
    const i64 age=t-exitStarted,r=unit_rad(los[0].body);
    auto stop=[&](){exitPlan=0;return std::pair<bool,Action>{false,{}};};
    if(!exitPlan||age>175||(exitPlan>2&&ed<14500)||ledges.size()<2||los[0].move_s!=D)return stop();
    const Pt gun{site[2].x,site[2].y},item{cfg.sp_item_x,cfg.sp_item_y};
    const bool loaded=site[2].hp>0&&site[2].ready<=t+65;
    const bool bonus=(sp_on||spTimer<100)&&me.sp<8500;
    if(exitPlan<0){
       if(me.cd_move>40)return stop();
       const bool openingRight=t<100 && (choose_opening_job()==2||choose_opening_job()==1);
       const bool flank=t>100&&cp>=710&&cp<1310&&(loaded||bonus||cp<1140)&&
           (role==1||!active(1)||!in(pos(1),p,15000));
       exitPlan=openingRight||flank?2:1;
    }
    if(exitPlan<=2){
       const auto& l=ledges[exitPlan-1];
       const i64 dx=l[2]-l[0],dy=l[3]-l[1],len=isqrt(dx*dx+dy*dy);
       if(!len)return stop();
       const i64 yaw=atan2_mdeg(dx*l[4],-dy*l[4]);
       auto gap=[&](Pt z){return ((z[1]-l[1])*dx-(z[0]-l[0])*dy)*l[4]/len;};
       if(gap(p)>r){
          if(exitPlan==1)return stop();
          exitPlan=3;
       }else{
          if(me.dash_t||std::any_of(queued,queued+3,[](Action a){return a.kind==5;}))return {true,Action{}};
          if(age>93||me.cd_move>45)return stop();
          Pt cross=exitPlan==2?Pt{(l[0]+l[2])/2,(l[1]+l[3])/2}:Pt{role?4500:-4500,l[1]};
          const Pt takeoff=offset(cross,yaw+180000,2800);
          const Pt landing=offset(q,yaw,6000);
          if(gap(q)<0&&gap(landing)>r+350&&gap(offset(p,yaw,6000))>r+150&&me.cd_move<=2&&legal(q,landing,r,true))
             return {true,Action{5,yaw}};
          if(in(q,takeoff,750))return {true,Action{}};
          return {true,Action{1,aim(q,takeoff),1000}};
       }
    }
    if(exitPlan==3){
       if(site[2].hp>0&&site[2].ready<=t+3&&cp<1370){
          const Pt target=aim_early_mortar();
          if(!active(1)||!in(predict(1,25),target,warning-1500)){
             if(in(p,gun,5500)&&line(p,gun,E))return {true,Action{9,2,target[0],target[1]}};
             return {true,navigate(gun,true)};
          }
       }
       exitPlan=4;
    }
    if(exitPlan==4&&bonus&&cp<1330&&(sp_on||spTimer<dist(p,item)/500+5)&&!in(p,item,1400))
        return {true,navigate(item,true)};
    return stop();
 }
 Action decide(){
   const auto& me=u[0];const auto my=los[0];Pt p=pos(0);
   if(!active(0)||me.stun_t>2||me.dash_t>2)return {};
   // Never spend the reserved exit dash on a sideways dodge inside spawn.
   if(level>=3&&side&&payload&&exitPlan&&!me.windup_t&&!me.laser_t&&me.recovery_t<=2){
      int closest=target(15000);
      auto travel=sortie(closest<0?999999:dist(p,pos(closest)));
      if(travel.first)return travel.second;
   }
   if(level>=2){
      auto save=s2_evade::rescue(u,0,my.move_s,my.def_s,my.ult_s,shots);
      if(save.kind)return save;
      Pt predicted=own();
      auto clear=[&](i64 x,i64 y,bool dash){return legal(predicted,{x,y},unit_rad(my.body),dash);};
      auto dodge=s2_evade::sniper(me,shots,my.body,my.move_s,my.def_s,predicted[0],predicted[1],0,
        clear,
        [&](const ProjObs& b,i64 x,i64 y){return line({b.x,b.y},{x,y},(b.kind==2||b.kind==5)?PIERCE:N);},level>=3?16:10);
      if(dodge.kind)return dodge;
      dodge=s2_evade::telegraph(u,0,level,my.body,my.move_s,predicted[0],predicted[1],clear,
        [&](const UnitObs& e,bool pierce){return line({e.x,e.y},predicted,pierce?PIERCE:N);});
      if(dodge.kind)return dodge;
   }
   int e=target(125000);i64 ed=e<0?999999:dist(p,pos(e));
   if(!side&&level>=3&&siegeAim>=0&&t<=siegeUntil&&against_live_site(siegeAim)){
      int wk=me.windup_kind;const auto& tower=site[siegeAim];
      if((me.windup_t&&((siegeWeapon==B&&(wk==1||wk==2))||(siegeWeapon==N&&(wk==3||wk==4||wk==9))))||
         (siegeWeapon==N&&me.double_fire_cd>0))
         return {wk==2||wk==4?3:2,aim(p,{tower.x,tower.y}),0};
   }
   if(me.laser_t>0){
      if(laser_facility>=0&&against_live_site(laser_facility))return {7,aim(p,{site[laser_facility].x,site[laser_facility].y})};
      laser_facility=-1;return e<0?Action{}:Action{7,shot_dir(e,N,1)};
   }
   if(me.windup_t>0){
     const int wk=me.windup_kind;
     if(wk==1||wk==2){
       int b=target(16000);if(b<0)b=e;
       if(b>=0)return {wk==1?2:3,shot_dir(b,B,int(std::min<i64>(me.windup_t,7))),level>=3&&dist(p,pos(b))<=4300?0:1000};
     }
     if(wk==3||wk==4){
       int b=target(110000,N);if(b<0)b=e;
       if(b>=0){
          i64 d=shot_dir(b,N,int(std::max<i64>(0,me.windup_t-3)));
          bool early=level>=3&&me.windup_t<=7&&(u[b].stun_t>4&&u[b].hp<3100||dist(p,pos(b))<7600&&style>=6);
          return {wk==3?2:3,d,early?1:0};
       }
     }
     if(wk==9||me.double_fire_cd>0){
       int k=pierce_polish?target(104000,PIERCE):e;
       if(k<0)k=e;
       return k>=0?Action{2,shot_dir(k,pierce_polish?PIERCE:N,2)}:Action{};
     }
     if(wk==6){
       if(laser_facility>=0&&against_live_site(laser_facility))return {7,aim(p,{site[laser_facility].x,site[laser_facility].y})};
       laser_facility=-1;
       if(e>=0)return {7,shot_dir(e,N,5)}; if(level>=3&&me.windup_t>4&&me.windup_t<12)return {8};
     }
     return {};
   }
   if(me.double_fire_cd>0){
     int k=pierce_polish?target(104000,PIERCE):e;
     if(k<0)k=e;
     return k>=0?Action{2,shot_dir(k,pierce_polish?PIERCE:N,2)}:Action{};
   }
   if(me.recovery_t>2)return {};
   auto ax=use_opening(e);if(ax.first)return ax.second;
   if(side && level>=3){
      const Pt first{site[0].x,site[0].y},rear{site[1].x,site[1].y};
      // Only the first anchor screens an isolated shooter. Keep the second job intact.
      if(payload&&role==0&&cp<390&&t<440&&e>=0&&isolated(e)&&site[0].owner_vis>=0&&ed>31000){
         Pt screen=offset(first,aim(first,pos(e)),15500);
         bool canFire=(my.main_w==N&&ed<77500||my.main_w==E&&ed<46500)&&me.cd_main<=2&&line(p,pos(e),my.main_w);
         if(!canFire&&!in(p,screen,2500)&&valid(screen,unit_rad(my.body)))return navigate(screen,true);
      }
      if((style==5 || opp_snipe>0) && cp<505 && ed>23500 && !in(p,first,26000)){
         const Pt meeting=future_cart(580-cp);
         Pt rally=offset(first,aim(first,meeting),13000);
         if(valid(rally,unit_rad(my.body)))return navigate(rally,true);
      }
      // Rebuild only when the lane will remain defensible for the channel.
      for(int id=0;id<2;++id){
         const bool refresh=site[id].owner_vis>=0&&site[id].hp<11500&&ed>51000&&
             in(p,id?rear:first,9000)&&cp<(id?1030:440)&&!in({cart.x,cart.y},id?rear:first,43000);
         if((site[id].owner_vis>=0&&!refresh) || (id==0?cp>720:cp<610||cp>1360))continue;
         const Pt pad=id?rear:first;
         const bool repair=site[id].hp<=0||refresh;
         if(repair && (ed<37000 || dist(p,pad)>23000 || (id==0?cp>470:cp>1080)))continue;
         if(!repair && ed<13500 && !in(p,pad,5500))continue;
         if(active(1)&&dist(pos(1),pad)+(role?2400:-2400)<dist(p,pad))continue;
         if(in(p,pad,5550)&&line(p,pad,E))return {repair?10:9,id};
         if(dist(p,pad)<31500 || (role==1&&ed>28500&&cp<940))return navigate(facility_goal(id),true);
      }
   }
   if(side&&payload&&(opening==28||opening>=30&&opening<40)&&ed>31500&&in(p,{cart.x,cart.y},42000)){
      for(int sid=0;sid<2;++sid){
         Pt q{site[sid].x,site[sid].y};
         if(site[sid].hp<=0&&in(p,q,5600)&&!NavGrid::segment_hits_wall(cfg,p[0],p[1],q[0],q[1],1)
                    &&!ledge_blocks_seg(ledges,p[0],p[1],q[0],q[1],1,false,false))return {10,sid};
      }
   }
   if(side&&payload&&opening>=30&&opening<40&&t>=530&&cp>500&&cp<1510&&role==1&&site[2].hp>0&&site[2].ready<=t+3&&ed>22000){
      const Pt pad{site[2].x,site[2].y};const i64 d=dist(p,pad);
      bool distant_ally=true;
      const auto q=aim_early_mortar();
      for(int j=0;j<3;++j)if(active(j)&&in(q,predict(j,j==0?3:21),warning-3000))distant_ally=false;
      if(d<=5450&&distant_ally&&
        !NavGrid::segment_hits_wall(cfg,p[0],p[1],pad[0],pad[1],1)&&
        !ledge_blocks_seg(ledges,p[0],p[1],pad[0],pad[1],1,false,false))return {9,2,q[0],q[1]};
      if(d>5400&&d<13100&&distant_ally&&!in(p,{cart.x,cart.y},cr-2000))return navigate(pad);
   }
   if(!side&&level>=3&&payload&&cp>=965&&cp<1440&&site[2].ready<=t+3&&
      in(p,{site[2].x,site[2].y},5500)){
      gunUntil=t+5;Action fire=raid_mortar();if(fire.kind)return fire;
   }
   auto fac=(!side&&level>=3&&payload&&style!=5)?Action{}:facility(e);if(fac.kind&&fac.kind!=10)return fac;
   auto [risk,origin]=incoming(own(),level>=3?14:8);
   if(my.def_s==G&&me.cd_def<=2&&level>=1&&me.hp<me.max_hp*(level==1?50:73)/100&&me.grievous_t<30){
      if(ed<20000||me.hp*2<me.max_hp)return {6,0};
   }
   if(my.def_s==Q&&me.cd_def<=2&&level>=1){
      int ri=-1;i64 bs=0;
      for(int j=0;j<3;++j)if(active(j)&&in(p,pos(j),15500)&&u[j].shield<750){
          i64 s=(u[j].max_hp-u[j].hp)*2+(in(pos(j),{cart.x,cart.y},cr)?3700:0)-(j?2500:0);
          if(j==0&&risk>=10)s+=6500;
          if(ed<20500)s+=4200;
          if(s>bs&&u[j].hp>1200){bs=s;ri=j;}
      }if(ri>=0&&bs>(level<=1?12800:11500))return {6,ri};
   }
   if(my.ult_s==T&&me.sp>=10000&&level>=1){
      int ri=-1;i64 bs=0,total=0;
      for(int j=0;j<3;++j)if(active(j)){
        total+=std::min<i64>(u[j].max_hp-u[j].hp,u[j].max_hp*3/10);
        i64 k=(u[j].max_hp-u[j].hp)*3+std::max<i64>(0,4600-u[j].hp)*7+u[j].stun_t*200;
        if(in(pos(j),{cart.x,cart.y},cr))k+=6500;
        if(u[j].ult_target_cd[T]==0&&in(p,pos(j),59000)&&k>bs){bs=k;ri=j;}
      }
      if(ri>=0&&(total>4500||bs>19500))return {7,ri};
   }
   if(fac.kind==10&&risk<4)return fac;
   Pt obj=move_goal(e);
   bool regroup=false;
   if(side && payload && level>=3 && cp<1470){
      const Pt cartNow{cart.x,cart.y};
      int tower=-1; i64 bestRange=1000000;
      // Prefer the live gun covering the next engagement, not a passed checkpoint.
      const Pt next=future_cart(70);
      for(int j=0;j<2;++j){
         if(site[j].hp<=0||site[j].owner_vis<0)continue;
         Pt pad{site[j].x,site[j].y};
         const i64 d=dist(pad,cartNow),future=dist(pad,next);
         if(d>62000&&future>d)continue;
         if(future<bestRange){tower=j;bestRange=future;}
      }
      if(tower>=0){
         Pt pad{site[tower].x,site[tower].y};
         const bool allyNear=active(1)&&in(pos(1),p,24500);
         const bool fragile=me.hp*3<me.max_hp || !allyNear;
         int pressure=0;
         for(int j=3;j<6;++j)if(active(j)&&in(pos(j),cartNow,31000))++pressure;
         // Hold a forward arc until the cart enters gun range; give up a few
         // metres to meet a respawning ally rather than stagger both deaths.
         const i64 d=dist(pad,cartNow);
         const bool wait=fragile && pressure>=2 && cp<1340 && (!active(1)?u[1].respawn_t<85:true);
         // Stage at a rail intercept inside gun coverage. Frontline screens
         // the rail; ranged takes a lateral firing lane with sight to the bend.
         if(d>56500&&dist(pad,next)<d&&ed>17500){
            i64 high=-1000000;
            for(int lead=25;lead<=300;lead+=25){
               Pt intercept=future_cart(lead);i64 range=dist(pad,intercept);
               if(range>50500||!line(pad,intercept,E))continue;
               for(int bias:{-1,1}){
                  Pt stand=offset(intercept,aim(intercept,pad)+bias*(my.main_w==B?46000:30000),
                                  my.main_w==B?8200:17300);
                  if(!valid(stand,unit_rad(my.body)+250)||!line(pad,stand,E)||!line(stand,intercept,E))continue;
                  i64 merit=-lead*100-dist(p,stand)/3+(bias==(role?1:-1)?3500:0)
                      -(active(1)&&in(stand,pos(1),7500)?8500:0);
                  if(merit>high){obj=stand;high=merit;regroup=true;}
               }
            }
         }
         if(!regroup&&(d>56500 || wait || (d>30000 && pressure>=2 && my.main_w!=B))){
            const i64 anchor=wait?imin(24000,d/2):imin(47000,imax(6000,d-(my.main_w==B?8000:14200)));
            for(int off:{0,11000,-11000,22000,-22000}){
               Pt hold=offset(pad,aim(pad,cartNow)+off+(role?4500:-4500),anchor);
               if(!valid(hold,unit_rad(my.body))||!line(pad,hold,E))continue;
               obj=hold;
               regroup=wait || d>56500;
               break;
            }
         }
      }
   }
   if(!side&&level>=3&&payload&&risk<17){
      Action join=rejoin_lane(ed);if(join.kind)return join;
   }
   Action dod=evade(obj);
   bool mortar_soon=false;
   for(auto& w:warns)if(w.tick+flight-t<16&&in(p,{w.x,w.y},w.radius))mortar_soon=true;
   if(dod.kind&&!(level>=3&&!mortar_soon&&my.main_w==B&&e>=0&&can_hit_blade(e,5)&&risk<10&&me.cd_main<=2&&me.hp>4300))return dod;
   if(!side&&payload&&level>=3&&!mortar_soon){
      Action hit=siege(risk);if(hit.kind)return hit;
   }
   // Rejoin within roughly one visible traverse before spending windup
   // time in an isolated firefight. Emergencies and projectile response
   // above still take precedence, and no teammate need wait indefinitely.
   if(regroup&&risk<10&&ed>9000&&!in(p,obj,4200))return navigate(obj);
   if(regroup_mode>=2&&separated(p,e)&&risk<11&&!in(p,obj,5200))return navigate(obj);
   int facility_beam=beam_site(e);
   if(facility_beam>=0){laser_facility=facility_beam;return {7,aim(own(),{site[facility_beam].x,site[facility_beam].y})};}
   if(me.sp>=10000&&level>=1&&e>=0){
     if(my.ult_s==Z&&ed<72000&&(ed>13500||u[e].stun_t>10||side&&in(pos(e),{cart.x,cart.y},cr))){
        int be=e;i64 merit=-1;
        for(int j=3;j<6;++j)if(active(j)&&in(p,pos(j),86000)&&!spawn(j)){
           i64 val=(u[j].stun_t>12||u[j].windup_kind>=3&&u[j].windup_kind<=6?11000:0)+
               (in(pos(j),{cart.x,cart.y},cr)?8000:0)+dist(p,pos(j))/5+(u[j].hp<4600?6000:0);
           if(val>merit){merit=val;be=j;}
        }
        if(merit>0){
           i64 ang=shot_dir(be,N,13);
           if(level>=3){
              i64 high=-100000;
              for(int bb=3;bb<6;++bb)if(active(bb))for(int dur:{14,23,32})for(int shift:{-2500,0,2500}){
                  auto c=norm_mdeg(aim(own(),predict(bb,dur))+shift);
                  i64 sum=0;
                  for(int k=3;k<6;++k)if(active(k)&&!spawn(k))for(int z:{20,32,48}){
                      Pt dest=predict(k,z);auto ad=iabs(angle_diff_mdeg(aim(own(),dest),c));i64 dd=dist(p,dest);
                      if(ad<90000&&dd<139000){i64 cross=iabs(dd*sin_mdeg(ad)/10000);
                         if(cross<5200)sum+=5100-cross+(in(dest,{cart.x,cart.y},cr)?5200:1500);
                      }
                  }
                  if(sum>high){high=sum;ang=c;}
              }
           }
           return {7,ang};
        }
     }
     if(my.ult_s==K||my.ult_s==P){
        int be=-1;i64 mer=-1;
        for(int j=3;j<6;++j)if(active(j)&&u[j].ult_target_cd[my.ult_s]==0&&in(p,pos(j),my.ult_s==K?78000:58000)&&!spawn(j)){
          if(payload&&level>=3&&my.ult_s==P){
             // Three queued actions plus the 16-tick Phantom windup.
             bool unsafe=false;
             for(const auto& w:warns){
                i64 left=w.tick+flight-t;
                if(left<18||left>32)continue;
                Pt center{w.x,w.y};
                i64 reach=w.radius+unit_rad(my.body)+unit_rad(los[j].body)+900;
                if(in(pos(j),center,reach)||in(predict(j,19),center,reach))unsafe=true;
             }
             if(unsafe)continue;
          }
          if(my.ult_s==K&&los[j].move_s==I&&level>=3&&u[j].hp>6000)continue;
          i64 val=(my.ult_s==K?13500-u[j].hp/2:15000-u[j].hp/2)+(in(pos(j),{cart.x,cart.y},cr)?8000:0)
             +std::min<i64>(4000,dist(p,pos(j))/10)+(last_enemy==j?1700:0);
          if(val>mer){mer=val;be=j;}
        }
        if(be>=0&&(my.ult_s!=P||my.main_w==B&&ed>7200 || u[be].hp<4300))return {7,be};
     }
   }
   if(!side&&payload&&assault>=16&&cp<1585){
      Pt c{cart.x,cart.y};const auto pd=dist(p,c);
      if(pd>=cr-400&&pd<=cr+16700&&ed>11200&&risk<18&&
             (e<0||u[e].hp>2500)&&(objective_friends(future_cart(9))<2||objective_foes(future_cart(9))>0)){
        if(in(obj,future_cart(18),cr+2200))return navigate(obj,true);
      }
   }
   auto demolition=crack_site(e,risk);
   if(demolition.kind)return demolition;
   if(me.cd_gcd<=2){
     const bool secondary_first=strike_polish&&my.main_w==B&&my.sub_w==B&&me.empower_blade_t>8&&me.cd_sub<=2&&e>=0&&u[e].hp>3500&&(me.hp*4>=me.max_hp*3||u[e].shield>1000);
     for(int z=0;z<2;++z){int a=secondary_first?1-z:z;if((a==0?me.cd_main:me.cd_sub)>2 || (a==0?my.main_w:my.sub_w)!=B)continue;
        int j=target(strike_polish?12400:11100);
        bool fallow=false;
        if(strike_polish&&j>=0&&e>=0) {
           auto end=offset(own(),shot_dir(j,B,3),body_base_speed(my.body)*2);
           auto ep=predict(j,7);const i64 test=5600+unit_rad(my.body)+unit_rad(los[j].body);
           fallow=legal(own(),end,unit_rad(my.body))&&in(end,ep,test)&&line(own(),ep,B);
        }
        if(j>=0&&(can_hit_blade(j,7)||fallow)){
            if(a==0&&me.cd_skill<=2&&me.empower_blade_t==0&&u[j].stun_t>8&&level>=2)return {4,0};
            last_enemy=j;return {2+a,shot_dir(j,B,3),dist(p,pos(j))<4200?0:1000};
        }
     }
     for(int a=0;a<2;++a)if((a==0?me.cd_main:me.cd_sub)<=2 && (a==0?my.main_w:my.sub_w)==F&&level>=1){
        int h=-1;i64 val=level==1?1250:level==2?1050:850;
        for(int j=0;j<3;++j)if(active(j)&&in(p,pos(j),38800)){
          i64 v=imin(u[j].max_hp-u[j].hp,staff_base_heal(u[j].max_hp));
          if(u[j].grievous_t>3)v=v*6/10;
          if(u[j].hp*3<u[j].max_hp)v+=4500;if(j!=0&&in(pos(j),{cart.x,cart.y},cr))v+=750;
          if(v>val&&u[j].hp<u[j].max_hp-900){val=v;h=j;}
        }
        if(h>=0)return {2+a,h};
     }
   }
   if(my.move_s==H&&me.cd_move<=2&&level>=2&&!me.haste_t&&!me.spawn_haste_t&&e>=0&&!spawn(e)&&((my.main_w==B&&ed>6800&&ed<22500)||(my.main_w!=B&&ed<16500)||(me.slow_t>2&&ed<28000)))return {5,0};
   if(strike_polish&&my.main_w==B&&my.move_s==D&&me.cd_move<=2&&e>=0&&ed>=9400&&ed<15800&&!spawn(e)){
      Pt ep=predict(e,7),a=own();i64 angle=aim(a,ep);Pt out=offset(a,angle,6000);
      if(in(out,ep,7950)&&legal(a,out,unit_rad(my.body),true)&&
          (!payload||in(out,{cart.x,cart.y},cr+(side?1500:4900))))return {5,angle};
   }
   if(me.cd_skill<=2&&e>=0&&level>=1){
      if(my.main_w==B&&ed<=(level>=3?17500:13500)&&me.empower_blade_t==0)return {4,0};
      if(my.main_w==E&&me.overload_t==0&&target(level>=3?49500:44500,E)>=0)return {4,0};
      if(my.main_w==N&&me.double_ready_t==0&&target(95000,pierce_polish?PIERCE:N)>=0&&level>=2)return {4,0};
      if(my.main_w==F&&level>=2&&(ed<34500||side&&in(p,{cart.x,cart.y},60000))){
          Pt q=predict(e,24);if(side&&in(pos(e),{cart.x,cart.y},12500))q=pos(e);
          if(style>=12&&payload){
            Pt c=future_cart(15);
            if(in(pos(e),{cart.x,cart.y},12500)&&in(p,c,52000))q=c;
            for(int j=0;j<3;++j)if(active(j)&&u[j].hp*2<u[j].max_hp&&in(pos(j),c,cr)&&in(p,pos(j),52000)){q=predict(j,10);break;}
          }
          for(auto& w:warns)if(in(q,{w.x,w.y},w.radius))return navigate(obj);
          if(mid_tune&&in(pos(e),{cart.x,cart.y},cr/2)&&in(p,{cart.x,cart.y},49000))q=future_cart(8);
          if(strike_polish){
             std::vector<Pt> cand;
             if(payload){cand.push_back({cart.x,cart.y});cand.push_back(future_cart(16));}
             for(int j=0;j<6;++j)if(active(j)){
               if(j<3&&u[j].hp>u[j].max_hp*3/4&&u[j].grievous_t<=5)continue;
               cand.push_back(predict(j,13));cand.push_back(predict(j,9));
             }
             i64 high=0;
             for(auto x:cand){
                if(!in(own(),x,59200)||!NavGrid::inside_hex(cfg,x[0],x[1],200))continue;
                i64 val=0;
                for(int k=0;k<6;++k)if(active(k)){
                   for(int n:{10,13,16}){
                     i64 w=dist(x,predict(k,n));if(w>3650)continue;
                     i64 add=3650-w;
                     if(k<3)val+=add*(1+(u[k].hp<u[k].max_hp*2/3)+(u[k].grievous_t>10));
                     else if(u[k].unstop_t<8&&!spawn(k))val+=add*(3+(los[k].main_w==B)+(in(pos(k),{cart.x,cart.y},cr)));
                   }
                }
                if(val>high){q=x;high=val;}
             }
             if(high<3700)return navigate(obj,true);
          }
          return {4,q[0],q[1]};
      }
   }
   if(me.cd_gcd<=2){
      for(int a=0;a<2;++a)if((a?me.cd_sub:me.cd_main)<=2){int w=a?my.sub_w:my.main_w;
        if(w!=E&&w!=N)continue;
        i64 nmax=w==N?(level>=3?106000:72000):(level>=3?49000:44500);
        if(w==N&&level>=2&&ed<9000)continue;
        int j=target(nmax,w);
        if(j<0&&pierce_polish&&a==0&&w==N&&me.double_ready_t>4&&nmax>49000&&ed>8500&&ed<71000)
           j=target(71000,PIERCE);
        if(j>=0){if(!side&&level>=3&&w==N&&role!=0&&dist(p,{cart.x,cart.y})>cr+11500&&e>=0&&ed>21500)continue;
          if((style>=12||style==6)&&!side&&dist(p,{cart.x,cart.y})>cr+(style>=17?1800:3500)&&ed>15500&&(cp>0||style==18)&&role!=1&&me.hp>me.max_hp/2)
              return navigate(obj,true);
          last_enemy=j;return {2+a,shot_dir(j,w,w==N?11:0)};}
        if(!side&&level>=3&&w==E&&ed>10500){
          for(int s=0;s<2;++s){Pt q{site[s].x,site[s].y};if(site[s].hp>0&&in(p,q,47000)&&line(p,q))return {2+a,aim(p,q)};}
        }
      }
   }
   return navigate(obj,true);
 }
 // Keep the three pending inputs and the next stride outside the blast circle.
 Action guard_blast(Action a){
    if(!payload||level<3||!active(0)||warns.empty())return a;
    const auto p=own();const auto& me=u[0];const auto my=los[0];
    i64 speed=body_base_speed(my.body)*(100+50*(me.haste_t>0)+50*(me.spawn_haste_t>0)+25*(me.empower_blade_t>0))/100;
    for(const auto& w:warns){
       i64 left=w.tick+flight-t;if(left<0||left>17)continue;
       Pt center{w.x,w.y};i64 d=dist(center,p);
       bool dash=a.kind==5&&my.move_s==D;
       i64 step=dash?6000:a.kind==1?speed*a.arg1/1000:0;
       if(d>w.radius+step+speed*3+800)continue;
       Pt next=offset(p,a.arg0,step);
       if(d>w.radius+1300&&(!step||seg_circle_dist2(p[0],p[1],next[0],next[1],center[0],center[1])>(w.radius+1100)*(w.radius+1100)))continue;
       if(step&&dist(next,center)>d+step/3)continue;
       if(d>w.radius+1300)return {};
       auto away=aim(center,p);i64 rad=unit_rad(my.body);
       for(int turn:{0,30000,-30000,60000,-60000,83000,-83000}){
          i64 dir=norm_mdeg(away+turn);
          if(my.move_s==D&&me.cd_move<=2&&d<w.radius&&d+speed*imax(0,left-3)<w.radius+450&&
             legal(p,offset(p,dir,6000),rad,true))return {5,dir};
          if(my.move_s==H&&me.cd_move<=2&&!me.haste_t&&d<w.radius&&d+speed*imax(0,left-3)<w.radius+450)return {5,0};
          if(legal(p,offset(p,dir,speed),rad))return {1,dir,1000};
       }
       return d>w.radius?Action{}:a;
    }
    return a;
 }
 Action tick(){
   Action a=guard_blast(decide());
   queued[0]=queued[1];queued[1]=queued[2];queued[2]=a;
   if(last_enemy>=3&&active(last_enemy)&&in(pos(0),pos(last_enemy),80000))a.msg=70+last_enemy;
   else if(level>=2){int focus=target(62000);if(focus>=3)a.msg=70+focus;}
   return a;
 }
};}
int main(int argc,char** argv){
 std::ios::sync_with_stdio(false);std::cin.tie(nullptr);
 Reader r;if(!r.line())return 0;
 if(r.s=="HEXARENA_TURRET 1")return turret::run(TowerPolicy{});
 GameView g;
#ifdef PAYLOAD_EXPERIMENT
 g.payload=r.s=="HEXARENA 3 payload 1";
 if(!g.payload&&r.s!="HEXARENA 3 classic 1")return 0;
#else
 if(r.s!="HEXARENA 3 payload 1")return 0;
#endif
#ifdef PAYLOAD_EXPERIMENT
 std::string arg=argv[0];auto p=arg.find_last_of('/');if(p!=std::string::npos)arg.erase(0,p+1);
 if(arg.size()>2&&arg[0]=='s'){
   size_t fi=arg.find('f'), ai=arg.find('a'), bi=arg.find('b');if(bi!=arg.npos)g.assault_bp=std::stoi(arg.substr(bi+1));g.map_exact=arg.find('z')==std::string::npos;
   if(fi!=std::string::npos)g.opening=std::stoi(arg.substr(fi+1));
   if(ai!=std::string::npos)g.assault=std::stoi(arg.substr(ai+1));
   g.pierce_polish=arg.find('p')!=std::string::npos;g.mid_tune=arg.find('m')!=std::string::npos;g.adapt_arms=arg.find('q')!=std::string::npos;g.path_polish=arg.find('x')!=std::string::npos;g.strike_polish=arg.find('t')!=std::string::npos;g.ring_control=arg.find('h')!=std::string::npos;g.bolt_control=arg.find('e')!=std::string::npos;g.intercept_control=arg.find('j')!=std::string::npos;g.reserve_quick=arg.find('u')!=std::string::npos;g.reserve_heal=arg.find('w')!=std::string::npos;g.balanced_bp=arg.find('g')!=std::string::npos;g.balanced_bp_blade=arg.find('y')!=std::string::npos;p=arg.find('r');if(p!=std::string::npos){
   auto defpos=arg.find('d',p+1),vs=arg.find('v',p+1);
   g.style=std::stoi(arg.substr(1,p-1));g.roster=std::stoi(arg.substr(p+1));
   g.defroster=defpos!=std::string::npos?std::stoi(arg.substr(defpos+1)):g.roster;
   g.defstyle=vs!=std::string::npos?std::stoi(arg.substr(vs+1)):g.style;
   if(g.style<0||g.style>19||g.roster<0||g.roster>=int(std::size(ATT))||g.defstyle<0||g.defstyle>19||g.defroster<0||g.defroster>=int(std::size(ATT)))return 4;}}
#else
 (void)argc;(void)argv;
#endif
 g.setup(r);
 while(g.read(r)){
   auto a=g.tick();std::cout<<a.kind<<' '<<a.arg0<<' '<<a.arg1<<' '<<a.arg2<<' '<<a.msg<<'\n'<<std::flush;
 }
 return 0;
}

