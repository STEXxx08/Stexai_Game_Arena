// HexArena S2 unified bot (payload + crown). Player p11.
// Single source branches on protocol mode. Forward reasoning uses official hexarena.hpp.
#include "hexarena.hpp"
#include <bits/stdc++.h>
using namespace hexarena;

// ---------------- global state ----------------
static Config cfg;
static NavGrid nav;
static int g_mode = 0;              // 0 payload, 1 crown
static int g_team = 0, g_sit = 0, g_abs = 0, g_coord = 0; static int SELF = 0;
static Loadout g_los[6];
static bool g_def = false;          // payload defender
static UnitObs u[6];
static std::vector<ProjObs> projs;
static i64 cart_x=0, cart_y=0, cart_prog=0, cart_best=0, cart_slow=0, cart_body=3700, cart_radius=15500;
static i64 site_hp[3]={25000,25000,25000}, site_ready[3]={0,0,0};
static int site_owner[3]={-1,-1,-1};
static i64 crown_x=0, crown_y=0; static int crown_holder=-1; static i64 crown_hold[3]={0,0,0};
static int m_state=0, m_hp=0, m_cd=0, m_owner=-1; static i64 m_x=0,m_y=0,m_r=0;
static int boost_on=0; static i64 boost_timer=0, boost_x=0, boost_y=0;
static i64 g_t=0, g_left=0;
static i64 g_score[3]={0,0,0};
// position history for velocity
static i64 hx[6][6], hy[6][6], ht[6][6]; static int hn[6]={0,0,0,0,0,0};

static std::string next_line(){
    std::string ln;
    while(std::getline(std::cin,ln)){
        if(!ln.empty()&&ln.back()=='\r')ln.pop_back();
        if(!ln.empty())return ln;
    }
    return {};
}
static i64 rad_of(int body){return body==0?1500:body==1?1000:600;}
static i64 dist2(i64 ax,i64 ay,i64 bx,i64 by){i64 dx=ax-bx,dy=ay-by;return dx*dx+dy*dy;}
static i64 spd_of(const UnitObs&x){return body_base_speed(x.body);}

static void push_hist(int i,i64 x,i64 y,i64 t){
    int n=hn[i];
    if(n<6){hx[i][n]=x;hy[i][n]=y;ht[i][n]=t;hn[i]=n+1;}
    else{for(int k=0;k<5;++k){hx[i][k]=hx[i][k+1];hy[i][k]=hy[i][k+1];ht[i][k]=ht[i][k+1];}
        hx[i][5]=x;hy[i][5]=y;ht[i][5]=t;}
}
static void vel(int i,i64&vx,i64&vy){
    vx=vy=0;int n=hn[i];if(n<2)return;
    i64 dt=ht[i][n-1]-ht[i][0];if(dt<=0)return;
    vx=(hx[i][n-1]-hx[i][0])/dt; vy=(hy[i][n-1]-hy[i][0])/dt;
}
static void predict(int i,i64 ticks,i64&px,i64&py){
    i64 vx,vy;vel(i,vx,vy);px=u[i].x+vx*ticks;py=u[i].y+vy*ticks;
}

// ---------------- geometry helpers ----------------
static bool seg_circle(i64 x0,i64 y0,i64 x1,i64 y1,i64 cx,i64 cy,i64 r){
    return NavGrid::seg_pt_dist2(x0,y0,x1,y1,cx,cy)<r*r;
}
static bool clear_shot(i64 sx,i64 sy,i64 tx,i64 ty,i64 rad){
    if(NavGrid::segment_hits_wall(cfg,sx,sy,tx,ty,rad))return false;
    if(NavGrid::segment_hits_proj_barrier(cfg,sx,sy,tx,ty,rad))return false;
    if(g_mode==0){
        if(seg_circle(sx,sy,tx,ty,cart_x,cart_y,cart_body+rad))return false;
        for(int j=0;j<2;++j){
            i64 qx=cfg.payload.towers[j][0],qy=cfg.payload.towers[j][1];
            if(seg_circle(sx,sy,tx,ty,qx,qy,1800+rad))return false;
        }
    }
    return true;
}
static bool step_ok(i64 x,i64 y,i64 nx,i64 ny,i64 rad,bool dash){
    if(!NavGrid::inside_hex(cfg,nx,ny,rad))return false;
    for(auto&w:cfg.walls)if(nx>=w.x0-(rad-1)&&nx<=w.x1+(rad-1)&&ny>=w.y0-(rad-1)&&ny<=w.y1+(rad-1))return false;
    if(!dash){
        if(cfg.lake.wet(nx,ny,rad))return false;
        for(auto&w:cfg.waters)if(nx>=w.x0-(rad-1)&&nx<=w.x1+(rad-1)&&ny>=w.y0-(rad-1)&&ny<=w.y1+(rad-1))return false;
    }
    if(g_mode==0){
        if(dist2(nx,ny,cart_x,cart_y)<(cart_body+rad)*(cart_body+rad))return false;
        for(int j=0;j<2;++j){i64 qx=cfg.payload.towers[j][0],qy=cfg.payload.towers[j][1];
            if(dist2(nx,ny,qx,qy)<(1800+rad)*(1800+rad))return false;}
        if(cfg.payload.v3){
            // one-way ledge: walking cannot cross either way; dash only downhill
            for(auto&e:cfg.payload.ledges){
                i64 lx=e[0],ly=e[1],rx=e[2],ry=e[3],side=e[4];
                auto ori=[&](i64 ax,i64 ay,i64 bx,i64 by,i64 cx,i64 cy){return (bx-ax)*(cy-ay)-(by-ay)*(cx-ax);};
                i64 da=ori(lx,ly,rx,ry,x,y)*side, db=ori(lx,ly,rx,ry,nx,ny)*side;
                bool cross=((da>0&&db<=0)||(da<0&&db>=0))&&
                    ((ori(x,y,nx,ny,lx,ly)<=0&&ori(x,y,nx,ny,rx,ry)>=0)||
                     (ori(x,y,nx,ny,lx,ly)>=0&&ori(x,y,nx,ny,rx,ry)<=0));
                i64 r2=rad*rad;
                bool near=std::min({NavGrid::seg_pt_dist2(lx,ly,rx,ry,x,y),
                                    NavGrid::seg_pt_dist2(lx,ly,rx,ry,nx,ny),
                                    NavGrid::seg_pt_dist2(x,y,nx,ny,lx,ly),
                                    NavGrid::seg_pt_dist2(x,y,nx,ny,rx,ry)})<r2;
                if(cross||(near&&da!=db)){
                    if(db<da)return false;        // uphill: never
                    if(!dash)return false;        // downhill: dash required
                }
            }
        }
    } else {
        // crown gates: unit_out_bullet_block -> exit freely, block entry from outside
        for(auto&g:cfg.crown_gates){
            i64 a=dist2(x,y,g.x,g.y);
            if(a<g.r*g.r)continue; // inside: free to exit
            i64 outer=g.r+rad;
            if(a<=outer*outer){
                i64 dx=g.x-x,dy=g.y-y;
                if(dx*(nx-x)+dy*(ny-y)<0)return false; // moving inward blocked
            } else if(seg_circle(x,y,nx,ny,g.x,g.y,outer))return false;
        }
    }
    return true;
}

static Action mk(int k,i64 a0=0,i64 a1=0,i64 a2=0,i64 msg=0){Action a;a.kind=k;a.arg0=a0;a.arg1=a1;a.arg2=a2;a.msg=msg;return a;}

static void bridge_pt(int k,i64 radius,i64&x,i64&y){
    x=cfg.lake.cx+radius*cos_mdeg(cfg.lake.angles[k])/TRIG_SCALE;
    y=cfg.lake.cy+radius*sin_mdeg(cfg.lake.angles[k])/TRIG_SCALE;
}
// fine-grid crown pathfinder (10-grid cells) so narrow bridges are resolvable
static const int CNX=201,CNY=175; static const i64 CCELL=1000,COX=-100000,COY=-88000;
static bool cblock[CNY][CNX]; static bool cgrid_built=false;
static void build_cgrid(){
    for(int iy=0;iy<CNY;++iy)for(int ix=0;ix<CNX;++ix){
        i64 cx=COX+ix*CCELL,cy=COY+iy*CCELL;
        bool b=!NavGrid::inside_hex(cfg,cx,cy,700);
        if(!b)for(auto&w:cfg.walls)if(cx>=w.x0-700&&cx<=w.x1+700&&cy>=w.y0-700&&cy<=w.y1+700){b=true;break;}
        if(!b)b=cfg.lake.wet(cx,cy,700);
        cblock[iy][ix]=b;
    }
    cgrid_built=true;
}
static i64 cfind_dir(i64 sx,i64 sy,i64 tx,i64 ty){
    if(!cgrid_built)build_cgrid();
    auto ix=[&](i64 x){return (int)iclamp((x-COX+CCELL/2)/CCELL,0,CNX-1);};
    auto iy=[&](i64 y){return (int)iclamp((y-COY+CCELL/2)/CCELL,0,CNY-1);};
    int six=ix(sx),siy=iy(sy),tix=ix(tx),tiy=iy(ty);
    if(cblock[tiy][tix]){
        int bd=999999,bx=tix,by=tiy;
        for(int dy=-3;dy<=3;++dy)for(int dx=-3;dx<=3;++dx){
            int nx=tix+dx,ny=tiy+dy;if(nx<0||nx>=CNX||ny<0||ny>=CNY)continue;
            if(!cblock[ny][nx]&&dx*dx+dy*dy<bd){bd=dx*dx+dy*dy;bx=nx;by=ny;}}
        tix=bx;tiy=by;
    }
    static int dist[CNY][CNX];
    for(int y=0;y<CNY;++y)for(int x=0;x<CNX;++x)dist[y][x]=-1;
    static int qx[CNX*CNY],qy[CNX*CNY];
    int head=0,tail=0;dist[tiy][tix]=0;qx[tail]=tix;qy[tail]=tiy;++tail;
    static const int DX[8]={1,-1,0,0,1,1,-1,-1},DY[8]={0,0,1,-1,1,-1,1,-1};
    while(head<tail){
        int cx=qx[head],cy=qy[head];++head;
        if(cx==six&&cy==siy)break;
        for(int k=0;k<8;++k){
            int nx=cx+DX[k],ny=cy+DY[k];
            if(nx<0||nx>=CNX||ny<0||ny>=CNY)continue;
            if(dist[ny][nx]>=0||cblock[ny][nx])continue;
            if(k>=4&&(cblock[cy][nx]||cblock[ny][cx]))continue;
            dist[ny][nx]=dist[cy][cx]+1;qx[tail]=nx;qy[tail]=ny;++tail;
        }
    }
    int bx=six,by=siy,bv=999999;
    for(int k=0;k<8;++k){
        int nx=six+DX[k],ny=siy+DY[k];
        if(nx<0||nx>=CNX||ny<0||ny>=CNY)continue;
        if(k>=4&&(cblock[siy][nx]||cblock[ny][six]))continue;
        if(dist[ny][nx]>=0&&dist[ny][nx]<bv){bv=dist[ny][nx];bx=nx;by=ny;}
    }
    if(bv<999999){i64 wx=COX+bx*CCELL,wy=COY+by*CCELL;return atan2_mdeg(wy-sy,wx-sx);}
    return atan2_mdeg(ty-sy,tx-sx);
}
static Action navigate(i64 tx,i64 ty){
    const UnitObs&me=u[SELF];i64 rad=rad_of(me.body);
    // crown: geometric shore-following to nearest bridge when crossing the ring
    if(false&&g_mode==1&&cfg.lake.on){
        i64 inner=cfg.lake.inner,outer=cfg.lake.outer;
        i64 md=dist2(me.x,me.y,cfg.lake.cx,cfg.lake.cy);
        i64 td=dist2(tx,ty,cfg.lake.cx,cfg.lake.cy);
        bool me_out=md>outer*outer, me_in=md<inner*inner;
        bool t_out=td>outer*outer, t_in=td<inner*inner;
        bool cross=(me_out&&t_in)||(me_in&&t_out)||(me_out&&t_out&&
            NavGrid::segment_hits_obstacle(cfg,me.x,me.y,tx,ty,rad,true));
        if(cross){
            i64 a=atan2_mdeg(me.y-cfg.lake.cy,me.x-cfg.lake.cx);
            int bk=0;i64 bd=LLONG_MAX;
            for(int k=0;k<3;++k){i64 d=iabs(angle_diff_mdeg(a,cfg.lake.angles[k]));if(d<bd){bd=d;bk=k;}}
            i64 ex,ey;bridge_pt(bk,me_out?outer+1500:inner-1500,ex,ey);
            i64 sp=spd_of(me);
            i64 dir=atan2_mdeg(ey-me.y,ex-me.x);
            // close to entrance -> cross radially along bridge axis
            if(dist2(me.x,me.y,ex,ey)<7000LL*7000)
                dir=norm_mdeg(cfg.lake.angles[bk]+(me_out?180000:0));
            i64 nx=me.x+sp*cos_mdeg(dir)/TRIG_SCALE,ny=me.y+sp*sin_mdeg(dir)/TRIG_SCALE;
            if(step_ok(me.x,me.y,nx,ny,rad,false))return mk(ACT_MOVE,dir,1000);
            // water/wall blocks: slide tangentially toward bridge angle
            i64 diff=angle_diff_mdeg(a,cfg.lake.angles[bk]);
            i64 tdir=norm_mdeg(a+(diff>=0?90000:-90000));
            i64 tx2=me.x+sp*cos_mdeg(tdir)/TRIG_SCALE,ty2=me.y+sp*sin_mdeg(tdir)/TRIG_SCALE;
            if(step_ok(me.x,me.y,tx2,ty2,rad,false))return mk(ACT_MOVE,tdir,1000);
            tx=ex;ty=ey; // fall through to nav
        }
    }
    if(dist2(me.x,me.y,tx,ty)<600*600)return mk(ACT_NONE);
    i64 ndir=(g_mode==1)?cfind_dir(me.x,me.y,tx,ty):nav.find_next_dir(cfg,me.x,me.y,tx,ty,rad,true);
    i64 sp=spd_of(me);
    i64 wx=me.x+sp*cos_mdeg(ndir)/TRIG_SCALE, wy=me.y+sp*sin_mdeg(ndir)/TRIG_SCALE;
    // dash across ledge/water when walking is blocked but dash is legal
    if(me.cd_move==0 && me.move_s==MOVE_DASH && !step_ok(me.x,me.y,wx,wy,rad,false)){
        i64 dx=me.x+sp*3*cos_mdeg(ndir)/TRIG_SCALE, dy=me.y+sp*3*sin_mdeg(ndir)/TRIG_SCALE;
        if(step_ok(me.x,me.y,dx,dy,rad,true)&&dist2(dx,dy,tx,ty)<dist2(me.x,me.y,tx,ty))
            return mk(ACT_MOVE_SKILL,ndir);
    }
    return mk(ACT_MOVE,ndir,1000);
}

// ---------------- targeting ----------------
static bool enemy_of(int i){return u[i].max_hp>0 && u[i].team!=u[SELF].team;}
static bool mate_of(int i){return i!=SELF && u[i].max_hp>0 && u[i].team==u[SELF].team;}
static bool in_cart_circle(int i){return dist2(u[i].x,u[i].y,cart_x,cart_y)<=cart_radius*cart_radius;}

static int combat_target(){
    // teammate focus-fire call (crown msg 10+abs_slot)
    if(g_mode==1){
        for(int i=0;i<6;++i)if(mate_of(i)){
            i64 mm=u[i].msg;
            if(mm>=10&&mm<=15){int ft=(int)mm-10;
                if(ft!=SELF&&enemy_of(ft)&&u[ft].alive&&u[ft].visible)return ft;}
        }
    }
    int best=-1;i64 bs=LLONG_MIN;
    for(int i=0;i<6;++i){
        if(!enemy_of(i)||!u[i].visible||!u[i].alive)continue;
        i64 d2=dist2(u[SELF].x,u[SELF].y,u[i].x,u[i].y);
        i64 sc=0;
        if(g_mode==1&&i==crown_holder)sc+=6000;
        if(g_mode==0&&in_cart_circle(i))sc+=2500;
        sc+=(i64)(1200*(u[i].max_hp-u[i].hp)/std::max<i64>(1,u[i].max_hp));
        sc-=isqrt(d2)/25;
        if(u[i].windup_t>0&&(u[i].windup_kind==3||u[i].windup_kind==6))sc+=400;
        if(clear_shot(u[SELF].x,u[SELF].y,u[i].x,u[i].y,500))sc+=700;
        if(sc>bs){bs=sc;best=i;}
    }
    return best;
}
static i64 aim_at(int tgt,i64 proj_speed,i64 extra){
    i64 sx=u[SELF].x,sy=u[SELF].y;
    i64 tx=u[tgt].x,ty=u[tgt].y;
    for(int it=0;it<2;++it){
        i64 d=isqrt(dist2(sx,sy,tx,ty));
        i64 ticks=extra+d/std::max<i64>(1,proj_speed);
        predict(tgt,ticks,tx,ty);
    }
    return atan2_mdeg(ty-sy,tx-sx);
}
static i64 sniper_speed(int c){int k=std::max(0,std::min(8,c-8));return 3000+250*k;}

static Action fire_weapon(int tgt,bool main){
    if(tgt<0)return mk(ACT_NONE);
    const UnitObs&me=u[SELF];
    int w=main?me.main_w:me.sub_w;
    i64 cd=main?me.cd_main:me.cd_sub;
    if(cd>0||me.cd_gcd>0)return mk(ACT_NONE);
    i64 d2=dist2(me.x,me.y,u[tgt].x,u[tgt].y);
    int act=main?ACT_PRIMARY:ACT_SECONDARY;
    if(w==WEP_ENERGY){
        if(d2>32000LL*32000)return mk(ACT_NONE);
        i64 px,py;predict(tgt,3+isqrt(d2)/2000,px,py);
        if(dist2(me.x,me.y,px,py)>50000LL*50000||!clear_shot(me.x,me.y,px,py,500))return mk(ACT_NONE);
        if(main&&me.overload_t==0&&me.cd_skill==0&&d2<35000LL*35000)return mk(ACT_SKILL);
        return mk(act,atan2_mdeg(py-me.y,px-me.x));
    }
    if(w==WEP_SNIPER){
        if(d2>78000LL*78000)return mk(ACT_NONE);
        i64 px,py;predict(tgt,3+isqrt(d2)/4000,px,py);
        if(dist2(me.x,me.y,px,py)>80000LL*80000||!clear_shot(me.x,me.y,px,py,400))return mk(ACT_NONE);
        if(main&&me.double_ready_t==0&&me.cd_skill==0&&d2<70000LL*70000)return mk(ACT_SKILL);
        return mk(act,atan2_mdeg(py-me.y,px-me.x));
    }
    if(w==WEP_BLADE){
        i64 reach=6000+rad_of(me.body)+rad_of(u[tgt].body);
        if(d2>reach*reach)return mk(ACT_NONE);
        if(main&&me.empower_blade_t==0&&me.cd_skill==0)return mk(ACT_SKILL);
        return mk(act,atan2_mdeg(u[tgt].y-me.y,u[tgt].x-me.x),1000);
    }
    if(w==WEP_STAFF){
        int t=0;i64 low=me.hp;
        for(int i=0;i<6;++i)if(mate_of(i)&&u[i].alive&&u[i].hp<low){low=u[i].hp;t=i;}
        if(low<me.max_hp*85/100)return mk(act,t);
        return mk(ACT_NONE);
    }
    return mk(ACT_NONE);
}
static Action try_attack(int tgt){
    Action a=fire_weapon(tgt,true);if(a.kind!=ACT_NONE)return a;
    return fire_weapon(tgt,false);
}

// ---------------- defense / ult ----------------
static Action try_defense(){
    const UnitObs&me=u[SELF];
    if(me.cd_def>0)return mk(ACT_NONE);
    // incoming projectile threat
    bool threat=false;i64 tdir=0;
    for(auto&p:projs){
        if(p.team==me.team)continue;
        if(p.kind==3)continue;
        i64 d2=dist2(me.x,me.y,p.x,p.y);
        if(d2>20000LL*20000)continue;
        i64 vx=p.vx,vy=p.vy;
        i64 dot=(me.x-p.x)*vx+(me.y-p.y)*vy;
        if(dot>0){threat=true;tdir=atan2_mdeg(p.y-me.y,p.x-me.x);break;}
    }
    if(me.def_s==DEF_DEFLECT&&threat)return mk(ACT_DEF_SKILL,tdir);
    if(me.def_s==DEF_SHIELD){
        if(g_mode==1){
            for(int i=0;i<6;++i)if(mate_of(i)&&crown_holder==i&&u[i].alive&&u[i].shield==0
                &&u[i].hp<u[i].max_hp*85/100&&dist2(me.x,me.y,u[i].x,u[i].y)<16000LL*16000)
                return mk(ACT_DEF_SKILL,i);
        }
        if(me.hp<me.max_hp*72/100||threat)return mk(ACT_DEF_SKILL,0);
    }
    if(me.def_s==DEF_GROWTH&&me.hp<me.max_hp*60/100&&!threat){
        bool near=false;for(int i=0;i<6;++i)if(enemy_of(i)&&u[i].alive&&dist2(me.x,me.y,u[i].x,u[i].y)<20000LL*20000)near=true;
        if(!near)return mk(ACT_DEF_SKILL);
    }
    return mk(ACT_NONE);
}
static Action try_ult(){
    const UnitObs&me=u[SELF];
    if(me.sp<10000)return mk(ACT_NONE);
    if(me.ult_s==ULT_LASER){
        int tgt=combat_target();
        if(tgt>=0&&dist2(me.x,me.y,u[tgt].x,u[tgt].y)<120000LL*120000)
            return mk(ACT_ULT,aim_at(tgt,100000,3));
    } else if(me.ult_s==ULT_DEATH){
        int best=-1;i64 low=LLONG_MAX;
        for(int i=0;i<6;++i)if(enemy_of(i)&&u[i].alive&&u[i].visible&&u[i].ult_target_cd[1]==0
            &&dist2(me.x,me.y,u[i].x,u[i].y)<80000LL*80000&&u[i].hp<low){low=u[i].hp;best=i;}
        if(best>=0)return mk(ACT_ULT,best);
    } else if(me.ult_s==ULT_PHANTOM){
        int best=-1;i64 bd=LLONG_MAX;
        for(int i=0;i<6;++i)if(enemy_of(i)&&u[i].alive&&u[i].visible&&u[i].ult_target_cd[2]==0){
            i64 d=dist2(me.x,me.y,u[i].x,u[i].y);if(d<60000LL*60000&&d<bd){bd=d;best=i;}}
        if(best>=0)return mk(ACT_ULT,best);
    } else if(me.ult_s==ULT_BLESS){
        int best=0;i64 low=me.hp;
        for(int i=0;i<6;++i)if(mate_of(i)&&u[i].alive&&u[i].hp<low&&u[i].ult_target_cd[3]==0){low=u[i].hp;best=i;}
        if(low<me.max_hp*70/100)return mk(ACT_ULT,best);
    }
    return mk(ACT_NONE);
}

// ---------------- objectives ----------------
static bool objective(i64&ox,i64&oy){
    const UnitObs&me=u[SELF];
    if(g_mode==0){
        if(!g_def){
            // attack: destroy live tower near cart path if close, else escort
            for(int j=0;j<2;++j){
                if(site_hp[j]>0){
                    i64 qx=cfg.payload.towers[j][0],qy=cfg.payload.towers[j][1];
                    if(dist2(cart_x,cart_y,qx,qy)<40000LL*40000&&dist2(me.x,me.y,qx,qy)<22000LL*22000){
                        ox=qx;oy=qy;return true;
                    }
                }
            }
            static const i64 off[3][2]={{0,6000},{-5000,-3000},{5000,-3000}};
            ox=cart_x+off[g_sit][0];oy=cart_y+off[g_sit][1];return true;
        } else {
            // defense: each deploy own tower fast, then contest cart
            int mypad=(g_sit==0)?1:0;
            if(site_owner[mypad]<0&&site_hp[mypad]>0){
                ox=cfg.payload.towers[mypad][0];oy=cfg.payload.towers[mypad][1];return true;
            }
            // repair damaged tower when safe and cart not imminent
            if(site_hp[mypad]<18000&&site_owner[mypad]>=0&&dist2(me.x,me.y,cfg.payload.towers[mypad][0],cfg.payload.towers[mypad][1])<25000LL*25000){
                bool safe=true;for(int i=0;i<6;++i)if(enemy_of(i)&&u[i].alive&&dist2(me.x,me.y,u[i].x,u[i].y)<28000LL*28000)safe=false;
                if(safe){ox=cfg.payload.towers[mypad][0];oy=cfg.payload.towers[mypad][1];return true;}
            }
            static const i64 off[2][2]={{-6000,4000},{6000,4000}};
            ox=cart_x+off[g_sit][0];oy=cart_y+off[g_sit][1];return true;
        }
    } else {
        int mate=-1;for(int i=0;i<6;++i)if(mate_of(i))mate=i;
        bool ihold=(crown_holder==g_abs);
        bool matehold=(mate>=0&&crown_holder==mate);
        if(boost_on&&dist2(me.x,me.y,boost_x,boost_y)<35000LL*35000){ox=boost_x;oy=boost_y;return true;}
        auto nearest_enemy=[&](i64 px,i64 py)->int{
            int ne=-1;i64 bd=LLONG_MAX;
            for(int i=0;i<6;++i)if(enemy_of(i)&&u[i].alive&&u[i].visible){
                i64 d=dist2(px,py,u[i].x,u[i].y);if(d<bd){bd=d;ne=i;}}
            return ne;};
        if(ihold){
            int ne=nearest_enemy(me.x,me.y);
            int cnt=0;for(int i=0;i<6;++i)if(enemy_of(i)&&u[i].alive&&u[i].visible&&dist2(me.x,me.y,u[i].x,u[i].y)<30000LL*30000)cnt++;
            if(ne>=0&&(me.hp<me.max_hp*45/100||cnt>=2)){
                // kite away from nearest enemy, stay on center island
                i64 dx=me.x-u[ne].x,dy=me.y-u[ne].y,l=isqrt(dx*dx+dy*dy);
                if(l>0){ox=me.x+dx*15000/l;oy=me.y+dy*15000/l;}else{ox=0;oy=0;}
                i64 od=dist2(ox,oy,0,0);if(od>18000LL*18000){i64 ol=isqrt(od);ox=ox*18000/ol;oy=oy*18000/ol;}
                return true;
            }
            if(ne>=0&&dist2(me.x,me.y,u[ne].x,u[ne].y)<55000LL*55000){ox=u[ne].x;oy=u[ne].y;return true;}
            ox=0;oy=0;return true;
        }
        if(matehold){
            // peel: intercept the enemy closest to the carrier mate
            int ne=nearest_enemy(u[mate].x,u[mate].y);
            if(ne>=0&&dist2(u[mate].x,u[mate].y,u[ne].x,u[ne].y)<50000LL*50000){ox=u[ne].x;oy=u[ne].y;return true;}
            ox=u[mate].x;oy=u[mate].y;return true;
        }
        if(crown_holder>=0&&enemy_of(crown_holder)&&u[crown_holder].visible){ox=u[crown_holder].x;oy=u[crown_holder].y;return true;}
        ox=crown_x;oy=crown_y;return true;
    }
}
static Action try_mortar(){
    const UnitObs&me=u[SELF];
    int tgt=combat_target();if(tgt<0)return mk(ACT_NONE);
    i64 px,py;predict(tgt,63,px,py);
    if(g_mode==1){
        if(m_hp>0&&m_cd==0&&dist2(me.x,me.y,cfg.lake.mx,cfg.lake.my)<5500LL*5500)
            return mk(9,2,px,py);
    } else {
        if(site_hp[2]>0&&site_ready[2]<=g_t&&dist2(me.x,me.y,cfg.payload.mortar[0],cfg.payload.mortar[1])<6000LL*6000)
            return mk(9,2,px,py);
    }
    return mk(ACT_NONE);
}
static Action try_facility(){
    if(g_mode!=0||!g_def)return mk(ACT_NONE);
    const UnitObs&me=u[SELF];
    int mypad=(g_sit==0)?1:0;
    i64 qx=cfg.payload.towers[mypad][0],qy=cfg.payload.towers[mypad][1];
    if(dist2(me.x,me.y,qx,qy)>6000LL*6000)return mk(ACT_NONE);
    if(site_owner[mypad]<0&&site_hp[mypad]>0)return mk(9,mypad,0,0);
    if(site_hp[mypad]<20000&&site_owner[mypad]>=0){
        bool safe=true;
        for(int i=0;i<6;++i)if(enemy_of(i)&&u[i].alive&&dist2(me.x,me.y,u[i].x,u[i].y)<30000LL*30000)safe=false;
        if(safe)return mk(10,mypad,0,0);
    }
    return mk(ACT_NONE);
}

// ---------------- main decide ----------------
static Action decide(){
    const UnitObs&me=u[SELF];
    if(!me.alive)return mk(ACT_NONE);
    // ongoing windup
    if(me.windup_t>0){
        int wk=me.windup_kind;
        if(wk==3||wk==4){
            int c=16-(int)me.windup_t;
            int tgt=combat_target();
            i64 dir=me.windup_arg0;
            if(tgt>=0)dir=aim_at(tgt,sniper_speed(c),0);
            int act=(wk==3)?ACT_PRIMARY:ACT_SECONDARY;
            bool fire=false;
            if(c>=8&&tgt>=0){
                i64 want=atan2_mdeg(u[tgt].y-me.y,u[tgt].x-me.x);
                if(iabs(angle_diff_mdeg(dir,want))<6000)fire=true;
            }
            return mk(act,dir,fire?1:0);
        }
        if(wk==1||wk==2)return mk(ACT_MOVE,me.dir,1000);
        if(wk==6){int tgt=combat_target();if(tgt>=0)return mk(ACT_ULT,aim_at(tgt,100000,0));return mk(ACT_NONE);}
        return mk(ACT_NONE);
    }
    if(me.laser_t>0){int tgt=combat_target();if(tgt>=0)return mk(ACT_ULT,aim_at(tgt,100000,0));return mk(ACT_NONE);}
    if(me.recovery_t>0||me.stun_t>0)return mk(ACT_NONE);

    Action d=try_defense();if(d.kind!=ACT_NONE)return d;
    Action ul=try_ult();if(ul.kind!=ACT_NONE)return ul;
    if(me.move_s==MOVE_HASTE&&me.cd_move==0){
        int tg=combat_target();
        if(tg>=0&&dist2(me.x,me.y,u[tg].x,u[tg].y)<55000LL*55000)return mk(ACT_MOVE_SKILL);
    }
    Action mo=try_mortar();if(mo.kind!=ACT_NONE)return mo;
    Action fa=try_facility();if(fa.kind!=ACT_NONE)return fa;

    int tgt=combat_target();
    if(tgt>=0){Action a=try_attack(tgt);if(a.kind!=ACT_NONE)return a;}

    i64 ox,oy;bool obj=objective(ox,oy);
    // payload: close on a shootable target when it is near and no urgent objective
    if(g_mode==0&&tgt>=0&&obj){
        i64 td=dist2(u[SELF].x,u[SELF].y,u[tgt].x,u[tgt].y);
        i64 od=dist2(u[SELF].x,u[SELF].y,ox,oy);
        if(td<od&&td<45000LL*45000){ox=u[tgt].x;oy=u[tgt].y;}
    }
    if(obj)return navigate(ox,oy);
    if(tgt>=0)return navigate(u[tgt].x,u[tgt].y);
    return mk(ACT_NONE);
}

// ---------------- turret AI ----------------
static constexpr bool USE_TURRET_AI=true;
static int decide_turret(const turret::Observation&o){
    static i64 lx[2][3]={},ly[2][3]={};static bool has[2][3]={};
    i64 speed=(o.burst==3)?3000:2000;
    int best=-1;i64 bs=LLONG_MAX;i64 bpx=0,bpy=0;
    for(int i=0;i<3;++i){
        auto&t=o.units[i];
        i64 vx=0,vy=0;
        if(has[o.id][i]){vx=t.x-lx[o.id][i];vy=t.y-ly[o.id][i];}
        lx[o.id][i]=t.x;ly[o.id][i]=t.y;has[o.id][i]=true;
        if(!t.visible||t.spawn||t.invulnerable)continue;
        i64 dx=t.x-o.x,dy=t.y-o.y,d2=dx*dx+dy*dy;
        if(d2>65000LL*65000)continue;
        i64 ticks=isqrt(d2)/speed;
        i64 px=t.x+vx*ticks,py=t.y+vy*ticks;
        // prefer low HP, then near
        i64 sc=t.hp*1000+isqrt(d2);
        if(sc<bs){bs=sc;best=i;bpx=px;bpy=py;}
    }
    if(best<0)return turret::HOLD;
    return (int)norm_mdeg(atan2_mdeg(bpy-o.y,bpx-o.x));
}

// ---------------- loadout choice ----------------
static Loadout choose_loadout(){
    Loadout L;
    if(g_mode==0){
        if(!g_def){
            if(g_sit==0)L={1,2,0,0,1,0,true};   // medium blade/energy shield laser
            else if(g_sit==1)L={1,2,0,0,0,1,true}; // medium blade/energy deflect death
            else L={0,2,0,0,2,2,true};           // large blade/energy growth phantom
        } else {
            if(g_sit==0)L={1,0,1,0,0,1,true};   // medium energy/sniper deflect death
            else L={1,0,1,0,1,0,true};           // medium energy/sniper shield laser
        }
    } else {
        // crown meta: small + haste + shield, mobile blade backstab
        if(g_sit==0)L={2,2,2,2,1,2,true};   // blade/blade haste shield phantom (carrier)
        else L={2,0,2,2,1,3,true};          // energy/blade haste shield bless (ranged DPS+heal)
    }
    return L;
}

// ---------------- map ext parsing ----------------
static void parse_ext(const std::vector<std::string>&ext){
    for(size_t i=0;i<ext.size();++i){
        std::istringstream iss(ext[i]);std::string tag;iss>>tag;
        auto take=[&]()->std::string{ return (i+1<ext.size())?ext[++i]:std::string(); };
        if(g_mode==0){
            if(tag=="TRACK"){int n;iss>>n;cfg.payload.track.resize(n);
                for(int k=0;k<n;++k){std::istringstream l(take());l>>cfg.payload.track[k][0]>>cfg.payload.track[k][1];}}
            else if(tag=="LEDGE"){int n;iss>>n;cfg.payload.ledges.resize(n);
                for(int k=0;k<n;++k){std::istringstream l(take());for(int j=0;j<5;++j)l>>cfg.payload.ledges[k][j];}}
            else if(tag=="SITES"){int n;iss>>n;
                for(int k=0;k<n;++k){std::istringstream l(take());int id,kind;i64 x,y;
                    l>>id>>x>>y>>kind;
                    if(id==2)cfg.payload.mortar={x,y};else if(id<2)cfg.payload.towers[id]={x,y};}}
            else if(tag=="ITEM_POS"){iss>>cfg.hp_item_x>>cfg.hp_item_y>>cfg.sp_item_x>>cfg.sp_item_y;}
        } else {
            if(tag=="LAKE"){iss>>cfg.lake.cx>>cfg.lake.cy>>cfg.lake.inner>>cfg.lake.outer>>cfg.lake.bridge_half
                >>cfg.lake.angles[0]>>cfg.lake.angles[1]>>cfg.lake.angles[2];
                cfg.lake.on=true;
                for(int k=0;k<3;++k){cfg.lake.bc[k]=cos_mdeg(cfg.lake.angles[k]);cfg.lake.bs[k]=sin_mdeg(cfg.lake.angles[k]);}}
            else if(tag=="GATES"){int n;iss>>n;cfg.crown_gates.resize(n);
                for(int k=0;k<n;++k){std::istringstream l(take());int po;l>>cfg.crown_gates[k].x>>cfg.crown_gates[k].y>>cfg.crown_gates[k].r>>po;cfg.crown_gates[k].projectile_out=(po==1);}}
            else if(tag=="GRASS"){int n;iss>>n;cfg.lake.grass.resize(n);
                for(int k=0;k<n;++k){std::istringstream l(take());l>>cfg.lake.grass[k].x>>cfg.lake.grass[k].y>>cfg.lake.grass[k].rx>>cfg.lake.grass[k].ry;}}
            else if(tag=="MORTAR"){iss>>cfg.lake.mx>>cfg.lake.my;}
            else if(tag=="BOOST_POS"){iss>>boost_x>>boost_y;cfg.crown_boost_x=boost_x;cfg.crown_boost_y=boost_y;cfg.crown_boost_enabled=true;}
        }
    }
}

static int compute_msg(){
    if(g_mode!=1)return 0;
    if(crown_holder==g_abs)return 1;
    for(int i=0;i<6;++i)if(mate_of(i)&&crown_holder==i)return 2;
    int tgt=combat_target();
    if(tgt>=0)return 10+tgt;
    return 3;
}
int main(){
    std::ios::sync_with_stdio(false);
    std::string magic,mode;int proto=0,rev=0;
    {auto h=next_line();
     if(h=="HEXARENA_TURRET 1")return turret::run(decide_turret);
     std::istringstream iss(h);if(!(iss>>magic>>proto>>mode>>rev))return 0;}
    g_mode=(mode=="crown")?1:0;
    {std::istringstream iss(next_line());
     iss>>cfg.steps>>cfg.hex_r>>cfg.hex_h>>cfg.spawn_r>>cfg.zone_x>>cfg.zone_y>>cfg.zone_r>>cfg.hp_item_x>>cfg.sp_item_x>>cfg.item_r;}
    {std::istringstream iss(next_line());
     iss>>g_team>>g_sit>>g_abs>>/*n_teams*/proto>>/*n_active*/rev>>/*step_ms*/proto>>/*first_ms*/rev>>g_coord;}
    // re-read properly (avoid aliasing)
    // (the above consumed into proto/rev; redo with dedicated vars)
    std::string active_mask=next_line();
    size_t nw=0,nwater=0;{std::istringstream iss(next_line());iss>>nw>>nwater;}
    cfg.walls.resize(nw);cfg.waters.resize(nwater);
    for(size_t i=0;i<nw;++i){std::istringstream iss(next_line());iss>>cfg.walls[i].x0>>cfg.walls[i].y0>>cfg.walls[i].x1>>cfg.walls[i].y1;}
    for(size_t i=0;i<nwater;++i){std::istringstream iss(next_line());iss>>cfg.waters[i].x0>>cfg.waters[i].y0>>cfg.waters[i].x1>>cfg.waters[i].y1;}
    size_t next=0;{std::istringstream iss(next_line());iss>>next;}
    std::vector<std::string> ext(next);for(size_t i=0;i<next;++i)ext[i]=next_line();
    if(g_mode==0){cfg.payload.enabled=true;cfg.payload.v3=true;cfg.payload.use_guns=true;cfg.payload.use_mortar=true;
        cfg.payload.tower_range=65000;cfg.payload.body=3700;cfg.payload.radius=15500;
        cfg.payload.towers.resize(2);g_def=(g_team==1);}
    else{cfg.crown=true;cfg.lake.on=true;}
    parse_ext(ext);
    nav.build(cfg);
    SELF=(g_mode==1)?g_abs:0;
    // history block
    next_line();for(int i=0;i<6;++i)next_line();

    Loadout init=choose_loadout();
    std::cout<<init.body<<' '<<init.main_w<<' '<<init.sub_w<<' '<<init.move_s<<' '<<init.def_s<<' '<<init.ult_s
             <<((USE_TURRET_AI&&g_mode==0&&g_team==1)?" TURRET_AI":"")<<std::endl;
    Loadout base[6]{};
    for(int i=0;i<6;++i){std::istringstream iss(next_line());
        iss>>base[i].body>>base[i].main_w>>base[i].sub_w>>base[i].move_s>>base[i].def_s>>base[i].ult_s;}
    std::cout<<0<<std::endl;
    next_line();
    int self_idx=(g_mode==1)?g_abs:0;
    Loadout fin=base[self_idx];
    std::cout<<fin.body<<' '<<fin.main_w<<' '<<fin.sub_w<<' '<<fin.move_s<<' '<<fin.def_s<<' '<<fin.ult_s<<std::endl;
    for(int i=0;i<6;++i){std::istringstream iss(next_line());
        iss>>g_los[i].body>>g_los[i].main_w>>g_los[i].sub_w>>g_los[i].move_s>>g_los[i].def_s>>g_los[i].ult_s;}

    std::string line;
    while(std::getline(std::cin,line)){
        if(!line.empty()&&line.back()=='\r')line.pop_back();
        if(line.empty())continue;
        std::istringstream hdr(line);
        i64 t,left;int nt;hdr>>t>>left>>nt;g_t=t;g_left=left;
        for(int i=0;i<nt&&i<3;++i)hdr>>g_score[i];
        int zo,hp_on,sp_on;i64 zp,hp_t,sp_t;size_t np,ne;
        hdr>>zo>>zp>>hp_on>>hp_t>>sp_on>>sp_t>>np>>ne;
        for(int i=0;i<6;++i){
            std::istringstream us(next_line());
            us>>u[i].vis_slot>>u[i].team>>u[i].visible>>u[i].alive>>u[i].x>>u[i].y>>u[i].dir
              >>u[i].hp>>u[i].max_hp>>u[i].shield>>u[i].sp
              >>u[i].stun_t>>u[i].windup_t>>u[i].windup_kind>>u[i].recovery_t>>u[i].dash_t>>u[i].laser_t
              >>u[i].deflect_t>>u[i].invuln_t>>u[i].unstop_t>>u[i].stealth_t>>u[i].respawn_t>>u[i].bless_t
              >>u[i].cd_main>>u[i].cd_sub>>u[i].cd_gcd>>u[i].cd_skill>>u[i].cd_move>>u[i].cd_def
              >>u[i].bounty>>u[i].msg>>u[i].deflect_dir>>u[i].windup_arg0>>u[i].windup_arg1
              >>u[i].slow_t>>u[i].spawn_haste_t>>u[i].overload_t>>u[i].empower_blade_t>>u[i].double_fire_cd
              >>u[i].ult_target_cd[0]>>u[i].ult_target_cd[1]>>u[i].ult_target_cd[2]>>u[i].ult_target_cd[3]
              >>u[i].haste_t>>u[i].phantom_t>>u[i].double_ready_t
              >>u[i].shield_t>>u[i].growth_t>>u[i].grievous_t;
            u[i].body=g_los[i].body;u[i].main_w=g_los[i].main_w;u[i].sub_w=g_los[i].sub_w;
            u[i].move_s=g_los[i].move_s;u[i].def_s=g_los[i].def_s;u[i].ult_s=g_los[i].ult_s;
            if(u[i].visible&&u[i].alive)push_hist(i,u[i].x,u[i].y,t);
        }
        projs.resize(np);
        for(size_t i=0;i<np;++i){std::istringstream ps(next_line());
            ps>>projs[i].kind>>projs[i].team>>projs[i].x>>projs[i].y>>projs[i].vx>>projs[i].vy>>projs[i].radius>>projs[i].target_slot;}
        for(size_t i=0;i<ne;++i){
            std::string e=next_line();std::istringstream iss(e);std::string tag;iss>>tag;
            if(g_mode==0){
                if(tag=="CART")iss>>cart_x>>cart_y>>cart_body>>cart_radius>>cart_prog>>cart_best>>/*fin*/cart_slow>>cart_slow;
                else if(tag=="SITE"){int id,kind,own;iss>>id>>kind>>site_hp[id]>>site_ready[id]>>own;site_owner[id]=own;}
            } else {
                if(tag=="CROWN")iss>>crown_x>>crown_y>>crown_holder>>crown_hold[0]>>crown_hold[1]>>crown_hold[2];
                else if(tag=="MORTAR")iss>>m_state>>m_hp>>m_cd>>m_owner>>m_x>>m_y>>m_r;
                else if(tag=="BOOST")iss>>boost_on>>boost_timer>>boost_x>>boost_y;
            }
        }
        Action a=decide();
        a.msg=compute_msg();
        std::cout<<a.kind<<' '<<a.arg0<<' '<<a.arg1<<' '<<a.arg2<<' '<<a.msg<<'\n'<<std::flush;
    }
    return 0;
}
