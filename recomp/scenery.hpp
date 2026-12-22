#pragma once
#include <array>
#include <cstdint>
#include <vector>

namespace scenery {
// BAC animation can shift the pivot without changing the image size.
template<class Frame>
bool differentBounds(const Frame& a,const Frame& b) {
    return a.x!=b.x || a.y!=b.y || a.w!=b.w || a.h!=b.h;
}

inline bool fish(unsigned kind) { return kind>=0xa5 && kind<=0xae; }
inline bool sign(unsigned kind) { return kind==0xec || kind==0xee || kind==0xef; }
inline bool switched(unsigned kind) { return (kind>=0xaf && kind<=0xbe) || kind==0xe3; }

// USA DecSonicNeon_State_BlinkPair / BlinkFull. Each bit enables a
// horizontal strip. The two colours occupy bits 0..11 and 16..27.
inline uint32_t advanceMask(unsigned kind,unsigned t,uint32_t mask) {
    if(kind!=0xef) {
        if(!(t&256)) return (!!(t&32)==(kind==0xee)) ? ~0u : 0;
        if(!(t&255)) mask=kind==0xee ? ~0xb6db6db6u : 0xb6db6db6u;
        if(!(t&((t&128)?3:15))) mask<<=1;
        return (mask&6)==6 ? mask : mask|1;
    }
    mask&=65535;
    if(t&256) {
        if(!(t&7)) {
            mask<<=1;
            if(!(mask&0x8000) || (t&255)==248) mask|=1;
        }
        if(!(t&255)) mask=65535;
    } else if(!(t&128)) {
        if(!(t&7)) mask>>=1;
        if(!(t&127)) mask=4095;
    } else if(!(t&64)) {
        if(!(t&3)) mask=(mask<<1)|unsigned(!(mask&1));
    } else if(!(t&3)) mask=(mask<<1)|1;
    return (mask&65535)|(~mask<<16);
}

inline uint32_t previewMask(unsigned kind,unsigned t) {
    static const auto table=[] {
        std::array<std::array<uint32_t,512>,3> data{};
        for(unsigned k=0;k<3;++k) {
            uint32_t mask=0;
            for(unsigned i=0;i<512;++i)
                data[k][i]=mask=advanceMask(k==0?0xec:0xed+k,i,mask);
        }
        return data;
    }();
    return table[kind==0xec?0:kind-0xed][t&511];
}

// Copy at submission. The guest can free a task before scanout telemetry.
struct Actor {
    uint32_t entry,mask,age;
    int x,y;
    uint16_t animation,elapsed,flags;
    int fx,fy,vx,vy;
};
struct Part { int x,y; uint16_t frame; };
// Keep subpixel motion after guest retirement. Never consume guest RNG.
struct FishPose {
    int x,y,bank;
    int fx=0,fy=0,vx=0,vy=0;
    unsigned tick=0,phase=0;
    void advance(unsigned now,int surface,bool school,unsigned member) {
        if(now-tick>512) tick=now;
        while(tick<now) {
            // School members steer by changing position directly. Let their
            // last displacement ease into the slow swim after release.
            if(school) {
                const int cruise=bank?-48:48;
                vx+=(cruise-vx)/16;
                vy+=(((tick+member*7)&32?24:-24)-vy)/16;
            } else if(!vx && !vy) vy=32;
            fx+=vx;
            fy+=vy;
            if(fy<surface*256) { fy=surface*256; vy=0; }
            x=fx>>8;
            y=fy>>8;
            phase=(phase+1)%6;
            ++tick;
        }
    }
};
struct History {
    std::array<FishPose,8> poses{};
    unsigned count=0;
    unsigned maskOffset=0;
};
constexpr int school[][2]={{4,4},{-8,2},{8,16},{2,-8},{-12,6},{8,8},{-6,-4},{-2,-10}};
}
