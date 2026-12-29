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
        std::priority_queue<QItem, std::vector<QItem>, std::greater<QItem>> pq;
        stamp[size_t(start)] = cur_stamp;
        gscore[size_t(start)] = 0;
        parent[size_t(start)] = -1;
        pq.push({heur(start), start});

        const i64 cart_r2 = cart.on ? (cart.body + nav_rad) * (cart.body + nav_rad) : 0;
        int best_node = start;
        int best_h = heur(start);
        bool reached = false;
        int expanded = 0;

        while (!pq.empty() && expanded < 1600) {
            auto [f, u] = pq.top();
            pq.pop();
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
                    pq.push({ng + heur(v), v});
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

int main() {
    std::ios::sync_with_stdio(false);
    std::string magic, mode;
    int proto = 0, rev = 0;
    {
        std::istringstream iss(next_line());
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
    (void)active_mask; (void)n_active; (void)step_ms; (void)first_ms; (void)coord_mode;

    size_t nw = 0, nwa = 0;
    {
        std::istringstream iss(next_line());
        iss >> nw >> nwa;
    }
    cfg.walls.resize(nw);
    cfg.waters.resize(nwa);
    for (size_t i = 0; i < nw; ++i) {
        std::istringstream iss(next_line());
        iss >> cfg.walls[i].x0 >> cfg.walls[i].y0 >> cfg.walls[i].x1 >> cfg.walls[i].y1;
    }
    for (size_t i = 0; i < nwa; ++i) {
        std::istringstream iss(next_line());
        iss >> cfg.waters[i].x0 >> cfg.waters[i].y0 >> cfg.waters[i].x1 >> cfg.waters[i].y1;
    }

    // Parse MAP_EXT (including LEDGE, TRACK, SITES, LAKE, GATES, GRASS, MORTAR)
    size_t n_map_ext = 0;
    {
        std::istringstream iss(next_line());
        iss >> n_map_ext;
    }
    SiteInfo sites[3]{};
    BridgeCfg lake{};
    std::vector<GrassCfg> grass;
    std::vector<GateCfg> gates;
    std::vector<std::array<i64, 5>> ledges;
    std::vector<std::array<i64, 2>> track;
    i64 crown_mx = 0, crown_my = 0;
    bool has_crown_mortar = false;
    bool has_crown_boost = false;
    i64 crown_bx = 0, crown_by = 0;
    for (size_t i = 0; i < n_map_ext; ++i) {
        std::string ln = next_line();
        std::istringstream iss(ln);
        std::string tag;
        iss >> tag;
        if (tag == "ITEM_POS") {
            iss >> cfg.hp_item_x >> cfg.hp_item_y >> cfg.sp_item_x >> cfg.sp_item_y;
        } else if (tag == "SITES") {
            int cnt = 0; iss >> cnt;
            for (int k = 0; k < cnt && i + 1 < n_map_ext; ++k) {
                ++i;
                std::istringstream ss(next_line());
                int id = 0, kind = 0; i64 x = 0, y = 0;
                ss >> id >> x >> y >> kind;
                if (id >= 0 && id < 3) { sites[id].id = id; sites[id].x = x; sites[id].y = y; sites[id].kind = kind; }
            }
        } else if (tag == "TRACK") {
            int cnt = 0; iss >> cnt;
            for (int k = 0; k < cnt && i + 1 < n_map_ext; ++k) {
                ++i;
                std::istringstream ss(next_line());
                i64 tx = 0, ty = 0; ss >> tx >> ty;
                track.push_back({tx, ty});
            }
        } else if (tag == "LEDGE") {
            int cnt = 0; iss >> cnt;
            for (int k = 0; k < cnt && i + 1 < n_map_ext; ++k) {
                ++i;
                std::istringstream ss(next_line());
                std::array<i64, 5> e{};
                ss >> e[0] >> e[1] >> e[2] >> e[3] >> e[4];
                ledges.push_back(e);
            }
        } else if (tag == "LAKE") {
            lake.on = true;
            iss >> lake.cx >> lake.cy >> lake.inner >> lake.outer >> lake.half
                >> lake.angles[0] >> lake.angles[1] >> lake.angles[2];
        } else if (tag == "GATES") {
            int cnt = 0; iss >> cnt;
            for (int k = 0; k < cnt && i + 1 < n_map_ext; ++k) {
                ++i;
                std::istringstream ss(next_line());
                GateCfg gt; ss >> gt.x >> gt.y >> gt.r >> gt.proj_out;
                gates.push_back(gt);
            }
        } else if (tag == "GRASS") {
            int cnt = 0; iss >> cnt;
            for (int k = 0; k < cnt && i + 1 < n_map_ext; ++k) {
                ++i;
                std::istringstream ss(next_line());
                GrassCfg gr; ss >> gr.x >> gr.y >> gr.rx >> gr.ry;
                grass.push_back(gr);
            }
        } else if (tag == "MORTAR") {
            iss >> crown_mx >> crown_my;
            has_crown_mortar = true;
        } else if (tag == "BOOST_POS") {
            iss >> crown_bx >> crown_by;
            has_crown_boost = true;
        }
    }

    // History block
    next_line();
    for (int i = 0; i < 6; ++i) next_line();

    // Balanced mode-appropriate loadouts
    Loadout my_lo;
    if (mode == "payload") {
        if (team_idx == 0) {
            if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_BLADE,  WEP_ENERGY, MOVE_DASH,  DEF_DEFLECT, ULT_LASER, true};
            else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_ENERGY, WEP_SNIPER, MOVE_HASTE, DEF_SHIELD,  ULT_DEATH, true};
            else                        my_lo = {BODY_SMALL,  WEP_STAFF,  WEP_ENERGY, MOVE_DASH,  DEF_GROWTH,  ULT_BLESS, true};
        } else {
            if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_BLADE,  WEP_ENERGY, MOVE_DASH,  DEF_DEFLECT, ULT_LASER, true};
            else                        my_lo = {BODY_MEDIUM, WEP_ENERGY, WEP_SNIPER, MOVE_DASH,  DEF_SHIELD,  ULT_DEATH, true};
        }
    } else if (mode == "crown") {
        if (slot_in_team == 0) my_lo = {BODY_LARGE,  WEP_BLADE,  WEP_ENERGY, MOVE_DASH,  DEF_DEFLECT, ULT_LASER, true};
        else                   my_lo = {BODY_MEDIUM, WEP_ENERGY, WEP_SNIPER, MOVE_HASTE, DEF_SHIELD,  ULT_BLESS, true};
    } else {
        if (slot_in_team == 0)      my_lo = {BODY_LARGE,  WEP_BLADE,  WEP_ENERGY, MOVE_DASH,  DEF_DEFLECT, ULT_LASER, true};
        else if (slot_in_team == 1) my_lo = {BODY_MEDIUM, WEP_SNIPER, WEP_ENERGY, MOVE_HASTE, DEF_SHIELD,  ULT_DEATH, true};
        else                        my_lo = {BODY_SMALL,  WEP_STAFF,  WEP_ENERGY, MOVE_DASH,  DEF_GROWTH,  ULT_BLESS, true};
    }

    std::cout << my_lo.body << ' ' << my_lo.main_w << ' ' << my_lo.sub_w << ' '
              << my_lo.move_s << ' ' << my_lo.def_s << ' ' << my_lo.ult_s << std::endl;
    for (int i = 0; i < 6; ++i) next_line();
    std::cout << 0 << std::endl;
    next_line();
    std::cout << my_lo.body << ' ' << my_lo.main_w << ' ' << my_lo.sub_w << ' '
              << my_lo.move_s << ' ' << my_lo.def_s << ' ' << my_lo.ult_s << std::endl;
    for (int i=0;i<6;++i) {
        const auto line=next_line();
        if(i==(mode=="crown"?abs_slot:0)){
            std::istringstream kit(line);
            kit>>my_lo.body>>my_lo.main_w>>my_lo.sub_w>>my_lo.move_s>>my_lo.def_s>>my_lo.ult_s;
        }
    }

    // Build static obstacle-aware A* navigation grid once
    NavPlanner planner;
    planner.build(cfg, lake, gates, ledges, unit_rad(my_lo.body));

    std::vector<NoticeInfo> active_warns;
    i64 prev_x = 0, prev_y = 0, stuck_ticks = 0, unstuck_side = 1;
    i64 cached_wp_x = 0, cached_wp_y = 0, cached_goal_x = 0, cached_goal_y = 0, cached_wp_t = -100;

    std::string step_line;
    while (std::getline(std::cin, step_line)) {
        if (!step_line.empty() && step_line.back() == '\r') step_line.pop_back();
        if (step_line.empty()) continue;
        std::istringstream hdr(step_line);
        i64 t = 0, left = 0;
        int nt = 0;
        hdr >> t >> left >> nt;
        std::vector<i64> scores(nt);
        for (int i = 0; i < nt; ++i) hdr >> scores[i];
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

        DynCart cart{};
        i64 cart_prog = 0;
        i64 crown_x = 0, crown_y = 0;
        int crown_holder = -1;
        int cm_state = 0; i64 cm_hp = 25000, cm_cd = 0, cm_x = 0, cm_y = 0, cm_r = 0;
        int boost_on = 0; i64 boost_tmr = 9999, boost_x = crown_bx, boost_y = crown_by;
        for (size_t i = 0; i < n_ext; ++i) {
            std::istringstream es(next_line());
            std::string tag; es >> tag;
            if (tag == "CART") {
                i64 best = 0, fin = -1;
                cart.on = true;
                es >> cart.x >> cart.y >> cart.body >> cart.radius >> cart_prog >> best >> fin;
            } else if (tag == "SITE") {
                int id = 0, kind = 0, owner_vis = -1; i64 hp = 0, ready = 0;
                es >> id >> kind >> hp >> ready >> owner_vis;
                if (id >= 0 && id < 3) { sites[id].hp = hp; sites[id].ready = ready; sites[id].owner_vis = owner_vis; }
            } else if (tag == "NOTICE") {
                NoticeInfo nt; es >> nt.tick >> nt.phase >> nt.x >> nt.y >> nt.radius >> nt.who_vis;
                if (nt.phase == 1) active_warns.push_back(nt);
            } else if (tag == "CROWN") {
                i64 h0 = 0, h1 = 0, h2 = 0;
                es >> crown_x >> crown_y >> crown_holder >> h0 >> h1 >> h2;
            } else if (tag == "MORTAR") {
                int mowner = -1;
                es >> cm_state >> cm_hp >> cm_cd >> mowner >> cm_x >> cm_y >> cm_r;
            } else if (tag == "BOOST") {
                es >> boost_on >> boost_tmr >> boost_x >> boost_y;
                has_crown_boost = true;
            }
        }
        active_warns.erase(std::remove_if(active_warns.begin(), active_warns.end(),
                                          [&](const NoticeInfo& w) { return t > w.tick + 60; }), active_warns.end());

        const int self_idx = (mode == "crown") ? abs_slot : 0;
        const UnitObs& me = u[self_idx];
        const int my_team = me.team;
        if (!me.alive || me.stun_t > 0 || me.recovery_t > 0) {
            stuck_ticks = 0;
            std::cout << "0 0 0 0 0\n" << std::flush;
            continue;
        }
        const i64 rad = unit_rad(me.body);
        const i64 spd = body_base_speed(me.body);

        // Find priority visible enemy (prefer low-HP / close-range / healer targets)
        int best_e = -1; i64 best_ed2 = (1LL << 62);
        i64 best_prio = (1LL << 62);
        for (int i = 0; i < 6; ++i) {
            if (!u[i].alive || !u[i].visible || u[i].team == my_team) continue;
            if (mode == "payload" && u[i].max_hp == 0) continue;
            const i64 dd = d2(me.x, me.y, u[i].x, u[i].y);
            if (dd < best_ed2) best_ed2 = dd;
            const i64 dist = isqrt(dd);
            // Weight distance + remaining HP + bonus for focusing fragile targets in range
            i64 prio = dist + (u[i].hp + u[i].shield) * 2 + (u[i].invuln_t>4 ? 60000 : 0);
            if (u[i].max_hp <= 6500 && dist <= 52000) prio -= 12000;
            if (u[i].hp * 3 < u[i].max_hp) prio -= 10000;
            if (prio < best_prio) { best_prio = prio; best_e = i; }
        }
        const i64 nearest_edist = best_ed2 < (1LL << 62) ? isqrt(best_ed2) : 999999;
        const i64 edist = best_e >= 0 ? isqrt(d2(me.x, me.y, u[best_e].x, u[best_e].y)) : 999999;

        auto emit = [](Action a) {
            std::cout << a.kind << ' ' << a.arg0 << ' ' << a.arg1 << ' ' << a.arg2 << " 0\n" << std::flush;
        };
        const i64 aim = best_e<0 ? me.dir : atan2_mdeg(u[best_e].y-me.y,u[best_e].x-me.x);
        if(me.laser_t>0 || (me.windup_t && me.windup_kind==6)){
            emit({ACT_ULT,aim});continue;
        }
        // 1. Dodge active mortar warning circle
        i64 danger_x = 0, danger_y = 0, danger_r = 0;
        bool in_mortar = false;
        if (mode == "payload") {
            for (const auto& w : active_warns) {
                if (d2(me.x, me.y, w.x, w.y) <= (w.radius + 2500) * (w.radius + 2500)) {
                    danger_x = w.x; danger_y = w.y; danger_r = w.radius; in_mortar = true; break;
                }
            }
        } else if (mode == "crown" && cm_state == 2 && cm_r > 0) {
            if (d2(me.x, me.y, cm_x, cm_y) <= (cm_r + 2500) * (cm_r + 2500)) {
                danger_x = cm_x; danger_y = cm_y; danger_r = cm_r; in_mortar = true;
            }
        }
        if (in_mortar) {
            const i64 away = atan2_mdeg(me.y - danger_y, me.x - danger_x);
            const bool can_dash = (my_lo.move_s == MOVE_DASH && me.cd_move == 0);
            const i64 mv = safe_move_dir(cfg, lake, gates, ledges, cart, me.x, me.y, away, rad, spd, can_dash);
            if (can_dash) {
                std::cout << "5 " << mv << " 0 0 0\n" << std::flush;
            } else {
                std::cout << "1 " << mv << " 1000 0 0\n" << std::flush;
            }
            (void)danger_r;
            continue;
        }

        {
            auto defend=s2_evade::rescue(u,self_idx,my_lo.move_s,my_lo.def_s,my_lo.ult_s,projs);
            if(!defend.kind)defend=s2_evade::telegraph(u,self_idx,1,my_lo.body,my_lo.move_s,me.x,me.y,
                [&](i64 x,i64 y,bool dash){return seg_legal(cfg,lake,gates,ledges,cart,me.x,me.y,x,y,rad,dash);},
                [&](const UnitObs& e,bool){return los_clear(cfg,gates,ledges,cart,e.x,e.y,me.x,me.y,400);});
            if(defend.kind){emit(defend);continue;}
        }
        // 2. Dodge incoming projectile perpendicularly if close
        for (const auto& pr : projs) {
            if (pr.team == my_team) continue;
            const i64 rx = me.x - pr.x, ry = me.y - pr.y;
            const i64 pdist2 = rx * rx + ry * ry;
            if (pdist2 > 36000LL * 36000LL || pr.kind==3) continue;
            const i64 vv=pr.vx*pr.vx+pr.vy*pr.vy, dot=rx*pr.vx+ry*pr.vy;
            if(!vv || dot<3*vv || dot>8*vv || !los_clear(cfg,gates,ledges,pr.kind==5?DynCart{}:cart,pr.x,pr.y,me.x,me.y,pr.radius))continue;
            if (rx * pr.vx + ry * pr.vy <= 0) continue;
            const i64 cross = iabs(rx * pr.vy - ry * pr.vx);
            const i64 pv = isqrt(pr.vx * pr.vx + pr.vy * pr.vy);
            if (pv > 0 && cross <= (rad + pr.radius + 1600) * pv) {
                const i64 pd = atan2_mdeg(pr.vy, pr.vx);
                if(dot>=4*vv&&my_lo.def_s==DEF_DEFLECT&&me.cd_def<=3&&!me.windup_t&&(pr.kind==0||pr.kind==1)){
                    emit({ACT_DEF_SKILL,norm_mdeg(pd+180000)});goto next_tick;
                }
                const i64 dodge = safe_move_dir(cfg, lake, gates, ledges, cart, me.x, me.y,
                                                norm_mdeg(pd + (rx * pr.vy - ry * pr.vx >= 0 ? -90000 : 90000)), rad, spd);
                std::cout << "1 " << dodge << " 1000 0 0\n" << std::flush;
                goto next_tick;
            }
        }

        if(me.windup_t){
            int w=me.windup_kind;
            if(w==1||w==2||w==3||w==4||w==9)
                emit({w==2||w==4?ACT_SECONDARY:ACT_PRIMARY,aim,w<=2&&edist>4300?1000:0});
            else emit({});
            continue;
        }
        // 3. Mode-specific facility interactions (ACT 9 use, ACT 10 rebuild)
        if (mode == "payload") {
            auto pad_reachable = [&](const SiteInfo& st) -> bool {
                return d2(me.x, me.y, st.x, st.y) <= 5600LL * 5600LL &&
                       !NavGrid::segment_hits_wall(cfg, me.x, me.y, st.x, st.y, 1) &&
                       !ledge_blocks_seg(ledges, me.x, me.y, st.x, st.y, 1, false, false);
            };
            if (team_idx == 1) {
                for (int sid = 0; sid < 3; ++sid) {
                    const auto& st = sites[sid];
                    if (!pad_reachable(st)) continue;
                    if (st.hp <= 0) {
                        std::cout << "10 " << sid << " 0 0 0\n" << std::flush;
                        goto next_tick;
                    }
                    if (sid < 2 && st.hp > 0 && st.owner_vis < 0) {
                        std::cout << "9 " << sid << " 0 0 0\n" << std::flush;
                        goto next_tick;
                    }
                }
            }
            if (sites[2].hp > 0 && t >= sites[2].ready && pad_reachable(sites[2])) {
                // Aim mortar at attacker cluster near cart, or predict cart slightly ahead along track
                i64 tx = cart.x, ty = cart.y;
                if (team_idx == 1) {
                    i64 sx = 0, sy = 0; int cnt = 0;
                    for (int i = 0; i < 6; ++i) {
                        if (!u[i].alive || !u[i].visible || u[i].team == my_team || u[i].max_hp == 0) continue;
                        if (d2(u[i].x, u[i].y, cart.x, cart.y) <= 26000LL * 26000LL) {
                            sx += u[i].x; sy += u[i].y; ++cnt;
                        }
                    }
                    if (cnt > 0) {
                        tx = (sx + cart.x) / (cnt + 1);
                        ty = (sy + cart.y) / (cnt + 1);
                    } else if (track.size() >= 2) {
                        // Lead ahead along track toward cart destination
                        size_t bi = 0; i64 bd = (1LL << 62);
                        for (size_t k = 0; k < track.size(); ++k) {
                            const i64 dd = d2(cart.x, cart.y, track[k][0], track[k][1]);
                            if (dd < bd) { bd = dd; bi = k; }
                        }
                        const size_t lead = std::min(track.size() - 1, bi + 2);
                        tx = (cart.x * 2 + track[lead][0]) / 3;
                        ty = (cart.y * 2 + track[lead][1]) / 3;
                    }
                } else if (best_e >= 0) {
                    tx = u[best_e].x; ty = u[best_e].y;
                }
                if (NavGrid::inside_hex(cfg, tx, ty, 500)) {
                    std::cout << "9 2 " << tx << " " << ty << " 0\n" << std::flush;
                    goto next_tick;
                }
            }
        } else if (mode == "crown" && has_crown_mortar) {
            const bool near_m = d2(me.x, me.y, crown_mx, crown_my) <= 5200LL * 5200LL;
            if (cm_hp <= 0 && near_m && crown_holder != abs_slot) {
                std::cout << "10 2 0 0 0\n" << std::flush;
                goto next_tick;
            }
            if (cm_hp > 0 && cm_cd == 0 && near_m && crown_holder != abs_slot && best_e >= 0) {
                std::cout << "9 2 " << u[best_e].x << " " << u[best_e].y << " 0\n" << std::flush;
                goto next_tick;
            }
        }

        // 4. Defensive / Ult / Weapon skill triggers
        if (me.hp * 2 < me.max_hp && me.cd_def == 0) {
            if (my_lo.def_s == DEF_DEFLECT && best_e >= 0 && edist<24000 && u[best_e].windup_t>0) {
                const i64 dir = atan2_mdeg(u[best_e].y - me.y, u[best_e].x - me.x);
                std::cout << "6 " << dir << " 0 0 0\n" << std::flush;
                continue;
            }
            if (my_lo.def_s == DEF_SHIELD || my_lo.def_s == DEF_GROWTH) {
                std::cout << "6 " << self_idx << " 0 0 0\n" << std::flush;
                continue;
            }
        }
        if (me.sp >= 10000) {
            if (my_lo.ult_s == ULT_BLESS) {
                std::cout << "7 " << self_idx << " 0 0 0\n" << std::flush;
                continue;
            }
            if (my_lo.ult_s == ULT_DEATH && best_e >= 0 && edist <= 78000 && u[best_e].ult_target_cd[ULT_DEATH] == 0) {
                std::cout << "7 " << best_e << " 0 0 0\n" << std::flush;
                continue;
            }
            if (my_lo.ult_s == ULT_LASER && best_e >= 0 && edist <= 85000 &&
                !ledge_blocks_seg(ledges, me.x, me.y, u[best_e].x, u[best_e].y, 200, true, false)) {
                const i64 dir = atan2_mdeg(u[best_e].y - me.y, u[best_e].x - me.x);
                std::cout << "7 " << dir << " 0 0 0\n" << std::flush;
                continue;
            }
        }
        if (my_lo.main_w == WEP_ENERGY && me.cd_skill == 0 && best_e >= 0 && edist <= 48000) {
            std::cout << "4 0 0 0 0\n" << std::flush;
            continue;
        }
        if (my_lo.main_w == WEP_BLADE && me.cd_skill == 0 && best_e >= 0 && edist <= 15000) {
            std::cout << "4 0 0 0 0\n" << std::flush;
            continue;
        }

        // 5. Staff heal injured teammate
        if (my_lo.main_w == WEP_STAFF && me.cd_main == 0 && me.cd_gcd == 0) {
            int ht = -1; i64 miss_best = 400;
            for (int i = 0; i < 6; ++i) {
                if (!u[i].alive || u[i].team != my_team) continue;
                if (d2(me.x, me.y, u[i].x, u[i].y) > 40000LL * 40000LL) continue;
                const i64 heal=staff_base_heal(u[i].max_hp);
                const i64 miss=imin(u[i].max_hp-u[i].hp,u[i].grievous_t>3?heal*6/10:heal)
                    +(u[i].hp*3<u[i].max_hp?4500:0);
                if (miss > miss_best) { miss_best = miss; ht = i; }
            }
            if (ht >= 0) {
                std::cout << "2 " << ht << " 0 0 0\n" << std::flush;
                continue;
            }
        }

        if(my_lo.main_w==WEP_STAFF && me.cd_skill==0 && best_e>=0 && edist<=58000){
            emit({ACT_SKILL,u[best_e].x,u[best_e].y});continue;
        }
        // 6. Combat attacks (respecting walls, uphill ledges, cart cover, and spawn gates)
        if (best_e >= 0 && me.cd_gcd == 0) {
            const i64 dir = atan2_mdeg(u[best_e].y - me.y, u[best_e].x - me.x);
            const bool can_los = u[best_e].deflect_t<=3 && u[best_e].invuln_t<=4 && los_clear(cfg, gates, ledges, cart, me.x, me.y, u[best_e].x, u[best_e].y);
            if (my_lo.main_w == WEP_BLADE && me.cd_main == 0 && edist <= 6500 &&
                !ledge_blocks_seg(ledges, me.x, me.y, u[best_e].x, u[best_e].y, 200, true, false)) {
                std::cout << "2 " << dir << " 1000 0 0\n" << std::flush;
                continue;
            }
            if (my_lo.main_w == WEP_ENERGY && me.cd_main == 0 && edist <= 48000 && can_los) {
                std::cout << "2 " << dir << " 0 0 0\n" << std::flush;
                continue;
            }
            if (my_lo.sub_w == WEP_ENERGY && me.cd_sub == 0 && edist <= 48000 && can_los) {
                std::cout << "3 " << dir << " 0 0 0\n" << std::flush;
                continue;
            }
            if (my_lo.sub_w == WEP_SNIPER && me.cd_sub == 0 && edist <= 70000 && can_los) {
                std::cout << "3 " << dir << " 0 0 0\n" << std::flush;
                continue;
            }
        }

        // Chip a sentry from the rail when no close opponent needs attention.
        if(mode=="payload"&&team_idx==0&&me.cd_gcd==0&&nearest_edist>28000){
            int attack=my_lo.main_w==WEP_ENERGY&&!me.cd_main?2:
                       my_lo.sub_w==WEP_ENERGY&&!me.cd_sub?3:0;
            if(attack)for(int i:{1,0}){
                const auto& pad=sites[i];
                if(pad.hp<=0||d2(me.x,me.y,pad.x,pad.y)>47000LL*47000LL||
                   !los_clear(cfg,gates,ledges,cart,me.x,me.y,pad.x,pad.y))continue;
                emit({attack,atan2_mdeg(pad.y-me.y,pad.x-me.x)});
                goto next_tick;
            }
        }
        // 7. Objective navigation using obstacle-aware A* planner
        {
            i64 gx = 0, gy = 0;
            bool goal_is_cart = false;
            bool goal_is_item = false;
            auto closest_ally_to = [&](i64 ix, i64 iy) -> bool {
                const i64 my_d2 = d2(me.x, me.y, ix, iy);
                for (int i = 0; i < 6; ++i) {
                    if (i == self_idx || !u[i].alive || u[i].team != my_team) continue;
                    if (mode == "payload" && u[i].max_hp == 0) continue;
                    if (d2(u[i].x, u[i].y, ix, iy) + 1500LL * 1500LL < my_d2) return false;
                }
                return true;
            };
            if (mode == "payload") {
                goal_is_cart = true;
                auto cp = cart_stand_point(cfg, lake, gates, ledges, cart, me.x, me.y, rad, slot_in_team);
                gx = cp.first; gy = cp.second;
                if (team_idx == 1) {
                    // Defender 1: dedicated artillery & turret operator + mid-range kiter
                    if (slot_in_team == 1) {
                        const bool mortar_up = sites[2].hp > 0;
                        const bool mortar_soon = mortar_up && t + 55 >= sites[2].ready && (t >= 70 || cart_prog >= 35);
                        if (mortar_soon && nearest_edist > 13000) {
                            gx = sites[2].x; gy = sites[2].y; goal_is_cart = false;
                        } else if (sites[1].hp > 0 && sites[1].owner_vis < 0 && nearest_edist > 14000) {
                            gx = sites[1].x; gy = sites[1].y; goal_is_cart = false;
                        } else if (sites[0].hp > 0 && sites[0].owner_vis < 0 && cart_prog < 1050 && nearest_edist > 16000) {
                            gx = sites[0].x; gy = sites[0].y; goal_is_cart = false;
                        } else if (sites[2].hp <= 0 && nearest_edist > 22000 && d2(me.x, me.y, sites[2].x, sites[2].y) < 42000LL * 42000LL) {
                            gx = sites[2].x; gy = sites[2].y; goal_is_cart = false;
                        } else if (sites[1].hp <= 0 && nearest_edist > 22000 && d2(me.x, me.y, sites[1].x, sites[1].y) < 32000LL * 32000LL) {
                            gx = sites[1].x; gy = sites[1].y; goal_is_cart = false;
                        } else if (best_e >= 0 && nearest_edist < 22000 && me.hp * 10 < me.max_hp * 7) {
                            // Kite back toward defender spawn side when poked at low HP
                            const i64 back = atan2_mdeg(me.y - u[best_e].y, me.x - u[best_e].x);
                            gx = me.x + tdiv(16000 * cos_mdeg(back), TRIG_SCALE);
                            gy = me.y + tdiv(16000 * sin_mdeg(back), TRIG_SCALE);
                            goal_is_cart = false;
                        }
                    } else {
                        // Defender 0 (Heavy): deploy left turret early, opportunistically fire mortar if nearby, otherwise stall cart
                        if (sites[0].hp > 0 && sites[0].owner_vis < 0 && t < 500 && cart_prog < 550) {
                            gx = sites[0].x; gy = sites[0].y; goal_is_cart = false;
                        } else if (sites[2].hp > 0 && t >= sites[2].ready &&
                                   d2(me.x, me.y, sites[2].x, sites[2].y) < 26000LL * 26000LL && nearest_edist > 12000) {
                            gx = sites[2].x; gy = sites[2].y; goal_is_cart = false;
                        }
                    }
                } else if (team_idx == 0 && slot_in_team == 2 && sites[2].hp > 0 && t >= sites[2].ready &&
                           d2(me.x, me.y, sites[2].x, sites[2].y) < 34000LL * 34000LL) {
                    gx = sites[2].x; gy = sites[2].y; goal_is_cart = false;
                }

                // Active HP / SP item pickup in Payload (nearest teammate detours when item is active & valuable)
                const i64 hp_d2 = d2(me.x, me.y, cfg.hp_item_x, cfg.hp_item_y);
                const i64 sp_d2 = d2(me.x, me.y, cfg.sp_item_x, cfg.sp_item_y);
                bool ally_hurt = false;
                for (int i = 0; i < 6; ++i) {
                    if (u[i].alive && u[i].team == my_team && u[i].max_hp > 0 && u[i].hp * 10 < u[i].max_hp * 8) {
                        ally_hurt = true; break;
                    }
                }
                const bool free_to_leave = team_idx ? (goal_is_cart && cart_prog>360) :
                    (slot_in_team==2 || d2(me.x,me.y,cart.x,cart.y)>cart.radius*cart.radius);
                const bool want_hp = free_to_leave && hp_on && closest_ally_to(cfg.hp_item_x, cfg.hp_item_y) &&
                    ((me.hp * 10 < me.max_hp * 7 && hp_d2 < 65000LL * 65000LL) ||
                     (ally_hurt && hp_d2 < 46000LL * 46000LL) ||
                     (hp_d2 < 32000LL * 32000LL));
                const bool want_sp = free_to_leave && sp_on && closest_ally_to(cfg.sp_item_x, cfg.sp_item_y) &&
                    ((me.sp < 8500 && sp_d2 < 56000LL * 56000LL) ||
                     (sp_d2 < 34000LL * 34000LL));
                if (want_hp && (!want_sp || hp_d2 <= sp_d2 || me.hp * 2 < me.max_hp)) {
                    gx = cfg.hp_item_x; gy = cfg.hp_item_y;
                    goal_is_cart = false; goal_is_item = true;
                } else if (want_sp) {
                    gx = cfg.sp_item_x; gy = cfg.sp_item_y;
                    goal_is_cart = false; goal_is_item = true;
                }
            } else if (mode == "crown") {
                const i64 b_d2 = d2(me.x, me.y, boost_x, boost_y);
                const bool want_boost = has_crown_boost && boost_on &&
                    ((crown_holder == abs_slot && b_d2 < 36000LL * 36000LL) ||
                     (crown_holder != abs_slot && closest_ally_to(boost_x, boost_y) && b_d2 < 56000LL * 56000LL));
                if (want_boost) {
                    gx = boost_x; gy = boost_y;
                    goal_is_item = true;
                } else if (crown_holder == abs_slot) {
                    if (!grass.empty()) {
                        int bg = 0; i64 bscore = -(1LL << 60);
                        for (size_t g = 0; g < grass.size(); ++g) {
                            const i64 ed = best_e >= 0 ? isqrt(d2(grass[g].x, grass[g].y, u[best_e].x, u[best_e].y)) : 50000;
                            const i64 md = isqrt(d2(grass[g].x, grass[g].y, me.x, me.y));
                            const i64 sc = ed - md / 2;
                            if (sc > bscore) { bscore = sc; bg = int(g); }
                        }
                        gx = grass[bg].x; gy = grass[bg].y;
                    } else if (best_e >= 0) {
                        gx = me.x + (me.x - u[best_e].x);
                        gy = me.y + (me.y - u[best_e].y);
                    }
                } else if (has_crown_mortar && slot_in_team == 1 && cm_hp > 0 && cm_cd == 0 &&
                           d2(me.x, me.y, crown_mx, crown_my) < 55000LL * 55000LL && best_e >= 0) {
                    gx = crown_mx; gy = crown_my;
                } else {
                    gx = crown_x; gy = crown_y;
                }
            } else {
                gx = cfg.zone_x; gy = cfg.zone_y;
                if (hp_on && closest_ally_to(cfg.hp_item_x, cfg.hp_item_y) &&
                    d2(me.x, me.y, cfg.hp_item_x, cfg.hp_item_y) < 42000LL * 42000LL && me.hp * 10 < me.max_hp * 8) {
                    gx = cfg.hp_item_x; gy = cfg.hp_item_y; goal_is_item = true;
                } else if (sp_on && closest_ally_to(cfg.sp_item_x, cfg.sp_item_y) &&
                           d2(me.x, me.y, cfg.sp_item_x, cfg.sp_item_y) < 42000LL * 42000LL && me.sp < 8500) {
                    gx = cfg.sp_item_x; gy = cfg.sp_item_y; goal_is_item = true;
                }
            }

            if (d2(me.x, me.y, prev_x, prev_y) < 220LL * 220LL) {
                ++stuck_ticks;
                if (stuck_ticks % 16 == 0) unstuck_side = -unstuck_side;
            } else {
                stuck_ticks = 0;
            }
            prev_x = me.x; prev_y = me.y;

            const i64 stop_r = goal_is_item ? 600LL : (goal_is_cart ? 2400LL : 2600LL);
            if (d2(me.x, me.y, gx, gy) > stop_r * stop_r) {
                // Re-plan A* every 4 ticks, or if goal moved significantly, or if stuck
                if (t - cached_wp_t >= 4 || d2(gx, gy, cached_goal_x, cached_goal_y) > 4000LL * 4000LL ||
                    d2(me.x, me.y, cached_wp_x, cached_wp_y) < 2200LL * 2200LL || stuck_ticks >= 4) {
                    auto wp = planner.next_waypoint(cfg, lake, gates, ledges, cart, me.x, me.y, gx, gy, rad);
                    cached_wp_x = wp.first;
                    cached_wp_y = wp.second;
                    cached_goal_x = gx;
                    cached_goal_y = gy;
                    cached_wp_t = t;
                }
                i64 want = atan2_mdeg(cached_wp_y - me.y, cached_wp_x - me.x);

                // Opportunistic downward ledge dash when MOVE_DASH is ready and straight line to goal goes down a ledge
                if (mode == "payload" && my_lo.move_s == MOVE_DASH && me.cd_move == 0 && !ledges.empty()) {
                    const i64 direct = atan2_mdeg(gy - me.y, gx - me.x);
                    const i64 dnx = me.x + tdiv(6000 * cos_mdeg(direct), TRIG_SCALE);
                    const i64 dny = me.y + tdiv(6000 * sin_mdeg(direct), TRIG_SCALE);
                    if (ledge_blocks_seg(ledges, me.x, me.y, dnx, dny, rad, false, false) &&
                        seg_legal(cfg, lake, gates, ledges, cart, me.x, me.y, dnx, dny, rad, true)) {
                        std::cout << "5 " << direct << " 0 0 0\n" << std::flush;
                        goto next_tick;
                    }
                }

                if (stuck_ticks >= 8) want = norm_mdeg(want + unstuck_side * 65000);
                const i64 mv = safe_move_dir(cfg, lake, gates, ledges, cart, me.x, me.y, want, rad, spd);
                if (my_lo.move_s == MOVE_HASTE && me.cd_move == 0 && d2(me.x, me.y, gx, gy) > 25000LL * 25000LL) {
                    std::cout << "5 0 0 0 0\n" << std::flush;
                } else {
                    std::cout << "1 " << mv << " 1000 0 0\n" << std::flush;
                }
            } else {
                std::cout << "0 0 0 0 0\n" << std::flush;
            }
        }
    next_tick:;
    }
    return 0;
}
