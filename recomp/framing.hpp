#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <vector>

// Shared by both presentation buffers. Positive bias places the player lower.
struct StageFraming {
    enum Mode { Adaptive, Screen, Center };
    struct Region { int zone,act,left,top,right,bottom; };
    std::vector<Region> regions;
    int mode=Adaptive, bias=0, previous=-1, stable=0, settle=0, stage=-1;
    bool overridden=false;
    float offset=0, speed=0;
    int rideWeight=0, rideX=0, rideY=0;
    // Keep normal tracking exact. On a hard reversal, let the player move
    // inside the viewport briefly instead of reversing the whole landscape.
    struct Axis {
        int position=0, velocity=0;
        int follow(int target, int span, bool reset, int unit, float part) {
            const int delta=target-position;
            int step=delta;
            if(!reset && std::abs(delta)<span/4*unit) {
                // Between two ticks only that share of a tick's motion is due.
                const int limit=int(std::max(3,span/96)*unit*part);
                const int speed=int(velocity*part);
                const bool reversed=(speed<0 && delta>0) || (speed>0 && delta<0);
                if(reversed && std::abs(delta-speed)>=12*unit*part) step=0;
                else if(std::abs(delta)>std::abs(speed)+limit)
                    step=std::clamp(delta,-std::abs(speed)-limit,std::abs(speed)+limit);
            }
            position+=step;
            velocity=reset || std::abs(delta)>=span/4*unit ? 0 : step;
            return position;
        }
    } horizontal, vertical;
    int lastWidth=0,lastHeight=0,lastUnit=1;
    unsigned lastTick=0;
    void track(unsigned tick,int width,int height,bool direct,int& x,int& y,int unit=1,float part=1) {
        // Adaptive already eases the LCD handoff. Filtering it twice adds
        // a second kick after a loop. Center must stay locked to the player.
        bool snap=mode!=Screen || direct || lastWidth!=width || lastHeight!=height || tick!=lastTick+1;
        x=horizontal.follow(x,width,snap,unit,part);
        y=vertical.follow(y,height,snap,unit,part);
        lastWidth=width;
        lastHeight=height;
        lastTick=tick;
    }
    // Positions below are kept in the caller's unit. Start over when it changes.
    void measure(int unit) {
        if(unit==lastUnit) return;
        lastUnit=unit;
        lastWidth=rideWeight=goalFrame=0;
    }
    // The DS pans toward the pivot as Sonic circles it. Following the
    // player instead would sweep the stage back and forth every revolution.
    void ride(bool attached,int nativeX,int nativeY,int& x,int& y) {
        if(attached) {
            rideX=nativeX;
            rideY=nativeY;
            rideWeight=std::min(12,rideWeight+1);
        } else rideWeight=std::max(0,rideWeight-1);
        if(!rideWeight) return;
        x+=(rideX-x)*rideWeight/12;
        y+=(rideY-y)*rideWeight/12;
    }

    // The stage clock stops at the goal. Advance the pan on scanout
    // instead, from a fixed origin even as the player runs offscreen.
    int goalFrame=0, startX=0, startY=0, goalX=0, goalY=0;
    void finish(bool cleared,bool ring,int x,int y,int width,int height,int& left,int& top,float part=1) {
        if(!cleared) { goalFrame=0; return; }
        if(!goalFrame) {
            if(!ring) return;
            startX=left;
            startY=top;
            goalX=x;
            goalY=y;
        }
        constexpr int duration=32;
        constexpr int64_t whole=duration*256;
        goalFrame=std::min(duration+1,goalFrame+1);
        const int64_t at=std::min(whole,int64_t(goalFrame-1)*256+int64_t(part*256));
        const int64_t weight=at*at*(3*whole-2*at);
        auto pan=[&](int start,int end) {
            return int(std::max<int64_t>(0,start+(end-start)*weight/(whole*whole*whole)));
        };
        left=pan(startX,goalX-width/2);
        top=pan(startY,goalY-height/2);
    }

    void load(const char* path) {
        regions.clear();
        if(auto file=std::fopen(path,"r")) {
            char line[256];
            while(std::fgets(line,sizeof(line),file)) {
                Region r{};
                if(std::sscanf(line,"%d %d %d %d %d %d",&r.zone,&r.act,
                               &r.left,&r.top,&r.right,&r.bottom)==6 &&
                   r.left<r.right && r.top<r.bottom) regions.push_back(r);
            }
            std::fclose(file);
        }
    }

    void reset() { offset=speed=0; previous=-1; stable=settle=bias=rideWeight=goalFrame=lastWidth=0; }
    static int maxBias(int height) {
        // Retain at least half a native LCD on either side of the player.
        return std::max(0,std::min(height/5,(height-192)/2));
    }
    // `part` is below one for a presentation step between two guest ticks.
    int origin(int height,int extent,int zone,int act,int x,int y,int lcd,int nativeY,float part=1) {
        int key=zone*256+act;
        if(stage!=key) { reset(); stage=key; }
        if(previous>=0 && previous!=lcd) {
            if(stable<24) settle=30;
            stable=0;
        }
        stable=std::min(24,stable+1);
        overridden=false;
        if(mode!=Center) for(const auto& r:regions) {
            if(zone==r.zone && act==r.act && x>=r.left && x<r.right &&
               y>=r.top && y<r.bottom) { overridden=true; break; }
        }
        const int travel=maxBias(height);
        int target=lcd ? travel : -travel;
        if(mode==Center || overridden) target=0;
        else if(mode==Adaptive) {
            // Distance to the inner edge in the original 192-row view.
            int gap=lcd ? nativeY : 192-nativeY;
            target=settle ? 0 : target*std::clamp(gap,0,64)/64;
        }
        if(settle) --settle;
        // Filter only LCD placement. The player and the map still use the
        // same submitted position. Keep fractional motion across scanouts.
        if(previous<0 || mode!=Adaptive) {
            int step=std::max(1,height/64);
            bias=std::clamp(bias,-travel,travel);
            offset=previous<0 ? float(target) : bias+std::clamp(target-bias,-step,step)*part;
            bias=int(offset);
            speed=0;
        } else {
            // Bound acceleration as well as speed when a fast loop reverses
            // the target. Brake before reaching the desired screen row.
            const float limit=height/112.0f;
            const float desired=std::clamp((target-offset)*0.16f,-limit,limit);
            speed+=std::clamp(desired-speed,-limit/8,limit/8);
            offset+=speed*part;
            if(offset>travel || offset< -travel) {
                offset=std::clamp(offset,-float(travel),float(travel));
                speed=0;
            }
            bias=int(offset+travel+0.5f)-travel;
        }
        previous=lcd;
        return std::clamp(y-height/2-bias,0,std::max(0,extent-height));
    }
};
