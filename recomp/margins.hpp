#pragma once
#include <vector>
#include <array>
#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <cstdint>
#ifdef _WIN32
#include "desktop/quality.hpp"
#endif

namespace margins {
struct Sample { int x,y; uint32_t rgba; };
inline std::vector<Sample> samples;

struct PlayerProjection {
    bool valid=false;
    int32_t position[2]{};
    int camera[2]{}, origin[2]{}, screen[2]{};
    uint32_t clock=0;
};
inline PlayerProjection submittedPlayer, visiblePlayer;

inline bool tracePlayer() {
    static const bool enabled=[] {
        auto* marker=std::fopen("sonic-motion.on","rb");
        if(marker) std::fclose(marker);
        return marker!=nullptr;
    }();
    return enabled;
}
inline bool active=false, returningVine=false, replacementCenter=false;
inline bool integerStageCamera(unsigned stage) { return active && (stage&255)==4; }
// USA gmk_rope_c uses opaque, two-sided quads with a 256x32 indexed
// texture. Ignore the dynamic VRAM address and palette slot.
inline bool returnedRopeMaterial(uint32_t attr,uint32_t texture) {
    return returningVine && attr==0x001f0087 && (texture>>16)==0x0d50;
}
// Stabilize subpixel reversals in the cart camera's local coordinates.
// A sustained step settles after three samples. If the two ends of a
// rounding oscillation are two pixels apart, move to their midpoint.
// Never hold a jump, fall or other large movement.
struct CartAxis {
    int shown=0, candidate=0;
    unsigned repeats=0;
    int update(int pixel,bool continuous) {
        const int delta=pixel-shown;
        if(!continuous || std::abs(delta)>2 || !delta) {
            repeats=0;
            return shown=pixel;
        }
        if(std::abs(delta)==2) {
            repeats=0;
            return shown+=delta/2;
        }
        if(pixel!=candidate) { candidate=pixel; repeats=0; }
        if(++repeats==3) { repeats=0; shown=pixel; }
        return shown;
    }
};

// USA Mirage Road. Record the deck silhouette and EffShadow footprints
// before LCD clipping. Coordinates are local to the submitted 3D camera.
struct CartSurface {
    struct Span { int top=32767, bottom=-32767; };
    static constexpr int half=448; // maximum expanded width / 2
    Span deck[2*half];
    std::vector<std::array<int,4>> shadows;
    bool present=false;

    void edge(float x0,float y0,float x1,float y1) {
        if(x0>x1) { std::swap(x0,x1); std::swap(y0,y1); }
        if(x0==x1) return;
        const int start=std::max(128-half,int(std::ceil(x0-0.5f)));
        const int end=std::min(128+half,int(std::ceil(x1-0.5f)));
        for(int x=start;x<end;++x) {
            const float y=y0+(x+0.5f-x0)*(y1-y0)/(x1-x0);
            auto& span=deck[x+half-128];
            span.top=std::min(span.top,int(std::ceil(y-0.5f)));
            span.bottom=std::max(span.bottom,int(std::floor(y-0.5f)));
            present=true;
        }
    }

    bool spill(int x,int y,uint32_t color) const {
        // EffShadow body, dark contour and lighter edge. Restrict the test
        // to submitted quads so matching palette entries elsewhere survive.
        if(!present) return false;
        const auto rgb=color&0x003f3f3fu;
        if(rgb!=0x00000713u && rgb!=0x0000050du && rgb!=0x00050f1bu) return false;
        if(unsigned(x+half-128)<2*half) {
            const auto& span=deck[x+half-128];
            if(y>=span.top && y<=span.bottom) return false;
        }
        for(auto box:shadows)
            if(x>=box[0] && y>=box[1] && x<=box[2] && y<=box[3]) return true;
        return false;
    }
};
inline CartSurface visibleCart, submittedCart;

inline int bossScale=100;
inline bool bossArena=false, captureBossAtStart=false;
inline bool characterSelect=false;
inline int mapInsetY=0;
inline int resultsInset=0;
inline int resultsSlide=0;
inline int left,top,right,bottom;
inline unsigned tiles,polys,painted;
inline double renderer,handoff,paced;
inline double raster,scene,cells,blend;
struct Timer {
    double& total;
    std::chrono::steady_clock::time_point start=std::chrono::steady_clock::now();
    ~Timer(){ total+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count(); }
};
// Diagnostic runs only. Count work inside placement preparation, excluding
// other GPU reads and platform-independent terrain/HUD work.
struct ObjectCost {
    uint64_t frames=0, visits=0, reads=0, scanned=0, decoded=0, copied=0, buffers=0;
    double prepare=0, allocate=0;
};
inline ObjectCost costs;
inline ObjectCost* measuring=nullptr;
struct MeasureObjects {
    using Clock=std::chrono::steady_clock;
    Clock::time_point start{};
    explicit MeasureObjects(size_t visits) {
        static const bool enabled=[] {
            auto* f=std::fopen("object-cost.on","rb");
            if(f) std::fclose(f);
            return f!=nullptr;
        }();
        if(!enabled) return;
        measuring=&costs;
        ++costs.frames;
        costs.visits+=visits;
        start=Clock::now();
    }
    ~MeasureObjects() {
        if(!measuring) return;
        measuring=nullptr;
        costs.prepare+=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
    }
};
inline void report(){
    if(costs.frames) {
        fprintf(stderr,"object cost %llu %llu %llu %llu %llu %llu %llu %.6f %.6f\n",
            (unsigned long long)costs.frames,(unsigned long long)costs.visits,
            (unsigned long long)costs.reads,(unsigned long long)costs.scanned,
            (unsigned long long)costs.decoded,(unsigned long long)costs.copied,
            (unsigned long long)costs.buffers,costs.prepare,costs.allocate);
        costs={};
    }
    constexpr double frames=120;
    fprintf(stderr,"profile scene_ms=%.4f cells_ms=%.4f raster_ms=%.4f blend_ms=%.4f tiles=%u polys=%u painted=%u\n",
            scene/frames,cells/frames,raster/frames,blend/frames,tiles,polys,painted);
    fprintf(stderr,"pipeline renderer_ms=%.4f handoff_ms=%.4f paced_ms=%.4f\n",
            renderer/frames,handoff/frames,paced/frames);
    renderer=handoff=paced=0;
    tiles=polys=painted=0;
    scene=cells=raster=blend=0;
}
}
