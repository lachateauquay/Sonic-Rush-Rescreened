#pragma once
#include <cstdint>
#include <vector>
#include "object_rules.hpp"

// Pure presentation state. No guest memory, LCD coordinates or graphics handles.
// Catalogue order is immutable for the life of a stage generation.
namespace objects {
struct Maps {
    int stage;
    uint32_t events, decorations;
};

struct Task {
    bool live=false, falling=false;
    int y=0, x=0;
};

struct Oscillator {
    int16_t cx=0, cy=0;
    uint8_t rx=0, ry=0, phase=0, speed=4;
    unsigned angle(unsigned clock) const { return (clock*speed + phase*4u)&1023; }
    bool active() const { return rx || ry; }
    int x(int origin,int sine) const { return origin+cx+((rx*sine)>>12); }
    int y(int origin,int sine) const { return origin+cy+((ry*sine)>>12); }
};

// Only ordinary map spawns are packaged. The guest owns active enemies,
// course objects and dash devices, including their secondary animators.
// USA GmkSpecial_Create rejects these character and game mode combinations.
constexpr bool specialAvailable(unsigned character, unsigned mode) {
    return character!=1 && mode!=1 && mode!=2 && mode!=4;
}

constexpr bool piston(unsigned type) { return type==Piston || type==InvertedPiston; }
constexpr bool approachOnly(unsigned type) {
    if(eventLifecycle(type)==Lifecycle::Approach) return true;
    if(type==0x78 || type==0x81 || type==0x9e) return true;
    if(type==0x58 || type==0x71 || type==0x85 || type==0x88 ||
       type==0x90 || type==0x91 || type==0x93 || (type>=0xa2 && type<=0xa5) ||
       type==0xb3 || type==0xb4 || type==0x95 || type==0xa7 || type==0xbb || type==0xbc) return true;
    return type==0xbe || type==0xbf || type<=18 || (type>=85 && type<=87) || type==142 || type==170 ||
           type==99 || type==100 || type==102 || (type>=106 && type<=109);
}

inline bool fixedFixture(unsigned type, unsigned flags=0) {
    switch(type) {
        case 96: return flags<=1;
        case 103: return flags<=7 && (flags&3)!=3;
        case 166: return !(flags&~4u);
        case 171: case 173: return !(flags&~7u);
        case 172: return flags<=1;
        case 98: case 132: case 148: case 151: case 153: return flags==0;
        default: return false;
    }
}

enum class Family : uint8_t { Other, Vine, Ledge, Moving, Panel, Spring, Spike, Marker, Wall, Box, Swing, Stump, Crumble, Bird, Water, Fixture };
inline Family family(bool event, unsigned type) {
    if(event) {
        if(fixedFixture(type)) return Family::Fixture;
        const auto panel=type&0x7f;
        if(panel==0x5c || panel==0x5f) return Family::Panel;
        if(type>=0x43 && type<=0x4c) return Family::Spring;
        if((type>=0x4d && type<=0x50) || type==0xb1 || type==0xb2) return Family::Spike;
        if(type==0x6e) return Family::Marker;
        if(type==0x77) return Family::Wall;
        if(type==0x30 || type==0x31) return Family::Box;
        if(type==0x6f) return Family::Stump;
        if(type==0x76 || type==0x54) return Family::Crumble;
        if(type==0x7a) return Family::Swing;
    }
    if(!event && (type==0x9d || type==0x42 || type==0x44 || type==0xf1)) return Family::Water;
    if(!event && (type>=0x37 && type<=0x39)) return Family::Bird;
    if(event && type>=0x51 && type<=0x53) return Family::Ledge;
    if(!event && type>=0x19 && type<=0x34) return Family::Vine;
    return Family::Other;
}

enum class Source : uint8_t { Map, Task, Hidden, Unmanaged };
// A shared animator can disappear while its decorations are still in the
// expanded margins. Continue its last known phase until the next native seed.
struct SharedCycle {
    unsigned offset=0;
    unsigned sample(unsigned clock,unsigned period,unsigned native) {
        if(!period) return 0;
        if(native<period) offset=(native+period-clock%period)%period;
        return (clock%period+offset)%period;
    }
};

struct BirdFlight {
    uint32_t address=0, tick=0;
    int x=0, y=0, vx=0, vy=0;
    unsigned phase=0;
    uint32_t lastVisible=0;

    // DecBird_State_FlyAway, signed 24.8 world coordinates. The launch
    // impulse can exceed the speed cap for the first tick.
    void advance(uint32_t now) {
        while(tick<now) {
            vx=vx<0 ? (vx<=-380?-384:vx-4) : (vx>=380?384:vx+4);
            vy=vy<=-572?-576:vy-4;
            x+=vx;
            y+=vy;
            phase=(phase+1)%9;
            ++tick;
        }
    }
};

// A missing cell batch alone is never evidence of collection or destruction.
struct SpriteFacts {
    int live=-1;
    bool missing=false, broken=false, attached=false, submitted=false;
    bool passed=false, nearPlayer=false;
    unsigned elapsed=~0u;
};

enum class Cache : uint8_t { None, Save, Reuse };
struct Pose {
    Source source=Source::Unmanaged;
    uint32_t address=0;
    int x=0, y=0;
    uint16_t frame=0;
    int cells=-1; // index in this display buffer, never a pointer into guest OBJ memory
    Cache cache=Cache::None;
    bool owned() const { return source!=Source::Unmanaged; }
};

struct ViewBounds {
    int left,top,width,height;
    ViewBounds zoomEnvelope(int w,int h,int bias,int maxBias) const {
        // Undo the current LCD bias before covering both possible extremes.
        const int centerY=top+height/2+bias;
        return {left+width/2-w/2,centerY-h/2-maxBias,w,h+2*maxBias};
    }
    template<class Frame>
    bool intersects(int x,int y,const Frame& frame) const {
        const int dx=x+frame.x-left, dy=y+frame.y-top;
        return dx+frame.w>0 && dx<width && dy+frame.h>0 && dy<height;
    }
};

// Only visual state survives a guest reset or unload. One rider can
// release a grip at a time, but multiple independent flights can overlap.
class VisualExits {
    uint32_t grip=0, lastAttachment=0;
    // Hide the released rest pose for 0.75 s of stage time. Guest
    // collisions and any new attachment continue on their normal schedule.
    static constexpr uint32_t releaseTicks=45;
    std::vector<BirdFlight> flights;

public:
    void reset() { resetGrip(); flights.clear(); }
    void resetGrip() { grip=0; }
    void swing(uint32_t address,uint32_t clock,const SpriteFacts& facts) {
        if(facts.attached) {
            grip=address;
            lastAttachment=clock;
        } else if(grip==address && clock-lastAttachment>releaseTicks) {
            // Bound a blocked launch so the player can reuse the handle.
            resetGrip();
        }
    }
    bool returningVine(uint32_t clock) const {
        return heldGrip(clock) && clock!=lastAttachment;
    }
    uint32_t heldGrip(uint32_t clock) const {
        return clock-lastAttachment<=releaseTicks ? grip : 0;
    }
    bool departing(uint32_t address) const {
        for(const auto& f:flights) if(f.address==address) return true;
        return false;
    }
    template<class Placement,class Frames>
    Pose fly(uint32_t address,const Placement& p,const BirdFlight& sample,ViewBounds view,
             const Frames& frames,uint32_t clock,bool frozen) {
        auto it=flights.begin();
        while(it!=flights.end() && it->address!=address) ++it;
        if(it==flights.end()) {
            if(!sample.address) return {};
            flights.push_back(sample);
            it=flights.end()-1;
        } else if(sample.address && !frozen) {
            // A culled task can still be listed with its last coordinates.
            // FlyAway always ascends. Don't rewind to a stale submission.
            if(sample.y<it->y || !it->vy) *it=sample;
        }
        // A discontinuity cannot be extrapolated as ordinary motion.
        if(!frozen && clock-it->tick>=512) {
            flights.erase(it);
            return {};
        }
        if(!frozen) it->advance(clock);
        Pose pose{Source::Task,address,it->x>>8,it->y>>8,p.frame};
        for(const auto& step:p.activation)
            if(it->phase<step.until) { pose.frame=step.frame; break; }
        // A brief camera reversal can reveal the same flight again.
        // Retain motion for one BAC cycle without emitting clipped commands.
        if(sample.address || view.intersects(pose.x,pose.y,frames[pose.frame])) {
            if(!frozen) it->lastVisible=clock;
        } else {
            if(!frozen && clock-it->lastVisible>=9) flights.erase(it);
            return {};
        }
        return pose;
    }
};

// Track the last real patrol anchor. The map destructor restores the spawn
// byte on ordinary unload and leaves it claimed on defeat. Never extrapolate
// AI, infer death from a missing submission or re-create a defeated enemy.
constexpr bool retiringEnemy(unsigned taskFlags,unsigned displayFlags,unsigned mapFlags) {
    return (taskFlags&4) && !(displayFlags&0x20) && !(mapFlags&0x10);
}

struct Approach {
    bool tracked=false, turned=false;
    unsigned seed=0, sampled=0;
    template<class Steps>
    unsigned frame(const Steps& poses,unsigned clock,unsigned rest) const {
        if(!tracked || poses.size()<2 || poses.size()%2) return rest;
        const auto half=poses.size()/2;
        const unsigned period=poses[half-1].until;
        if(!period) return rest;
        const auto phase=(clock-sampled+seed)%period+(turned?period:0);
        for(const auto& step:poses) if(phase<step.until) return step.frame;
        return rest;
    }
    int x=0, y=0;

    void observe(int liveX, int liveY) {
        tracked=true;
        x=liveX;
        y=liveY;
    }
    // The loader can retire and replace a patrol on successive ticks
    // without ever publishing an unclaimed map byte. Follow its new motion
    // while removing the spawn displacement over ten game ticks.
    unsigned task=0, handoff=0;
    int shiftX=0, shiftY=0;
    bool follow(unsigned next, unsigned tick, int liveX, int liveY,
                int playerX, int playerY, bool drawable) {
        const auto nearPlayer=[&](int ax,int ay) {
            return ax-playerX>=-128 && ax-playerX<=128 &&
                   ay-playerY>=-96 && ay-playerY<=96;
        };
        if(!drawable || nearPlayer(liveX,liveY) || nearPlayer(x,y)) {
            shiftX=shiftY=0;
        } else if(tracked && task && next!=task) {
            shiftX=x-liveX;
            shiftY=y-liveY;
            handoff=tick;
        }
        task=next;
        const unsigned elapsed=tick-handoff;
        if(elapsed>=10) shiftX=shiftY=0;
        const int remaining=elapsed<10?10-int(elapsed):0;
        observe(liveX+shiftX*remaining/10,liveY+shiftY*remaining/10);
        return shiftX || shiftY;
    }
    void leave(bool frozen) {
        if(!frozen) {
            tracked=false;
            task=0;
            shiftX=shiftY=0;
        }
    }
};

class Registry {
    struct Entry {
        Family kind;
        uint32_t address;
        bool dropped=false, broken=false;
        uint32_t breakTick=0;
        Approach approach{};
        unsigned lastLive=0, lastPreview=~0u;
        uint16_t lastFrame=0;
    };
    Maps maps{-1,0,0};
    uint32_t clock=0;
    unsigned serial=0;
    bool frozen=false;
    VisualExits exits;
    std::vector<Entry> entries;

public:
    void reset() { exits.reset(); entries.clear(); maps={-1,0,0}; }

    template<class Catalogue>
    bool begin(Maps next,uint32_t tick,const Catalogue& catalogue,bool paused=false) {
        ++serial;
        const bool changed=next.stage!=maps.stage || next.events!=maps.events ||
           next.decorations!=maps.decorations || tick<clock || entries.size()!=catalogue.size();
        if(changed) {
            reset();
            maps=next;
            entries.reserve(catalogue.size());
            for(const auto& p:catalogue) {
                const auto base=p.object?maps.events:maps.decorations;
                const auto kind=p.motion.active()?Family::Moving:family(p.object,p.image);
                entries.push_back({kind,base?base+p.offset:0});
            }
        }
        // A paused zoom or repeated presentation cannot unload a task.
        frozen=paused || (!changed && clock==tick);
        clock=tick;
        return changed;
    }

    // The USA guest can claim map entries one tick before its first
    // complete OBJ/3D submission. Keep the last preview through that gap.
    // This uses a stage clock so a paused redraw cannot consume the grace.
    bool previewUntilClaim(unsigned i,bool claimed) {
        auto& entry=entries[i];
        if(!claimed) {
            entry.lastPreview=clock;
            return true;
        }
        return clock && entry.lastPreview==clock-1;
    }

    Approach& approach(unsigned i) { return entries[i].approach; }
    // Mine_Destructor releases the map record during the blast. Keep
    // short reversals hidden, but rearm the edge preview after 45 ticks
    // outside the view. A fresh live task always takes precedence.
    bool spentMine(unsigned i,bool live,bool dropping,bool visible=true) {
        auto& entry=entries[i];
        if(!frozen) {
            if(live) entry.broken=dropping;
            if(entry.broken && visible) entry.breakTick=clock;
            if(!visible && !live && clock-entry.breakTick>=45) entry.broken=false;
        }
        return entry.broken;
    }
    bool paused() const { return frozen; }

    bool returningVine() const { return exits.returningVine(clock); }
    uint32_t heldGrip() const { return exits.heldGrip(clock); }
    // Cell submissions populate the next display list. Allow the native
    // grip to queue one tick before its matching rope is presented.
    uint32_t queuedGrip() const { return exits.heldGrip(clock + !frozen); }
    bool departing(uint32_t address) const { return exits.departing(address); }

    template<class Placement,class Frames>
    Pose fly(unsigned i,const Placement& p,const BirdFlight& sample,ViewBounds view,const Frames& frames) {
        auto& e=entries[i];
        if(sample.address && sample.address!=e.address) return {};
        if(sample.address) e.broken=true;
        return exits.fly(e.address,p,sample,view,frames,clock,frozen);
    }

    Family kind(unsigned i) const { return entries[i].kind; }
    bool sprite(unsigned i) const { return kind(i)>=Family::Panel; }
    bool hasTrailing(unsigned i) const {
        const auto last=entries[i].lastLive;
        return last && last+1==serial;
    }

    template<class Placement>
    Pose resolveSprite(unsigned index,const Placement& p,bool visible,const SpriteFacts& facts) {
        auto& e=entries[index];
        if(!sprite(index) || !e.address) return {};
        const bool breakable=e.kind==Family::Wall || e.kind==Family::Crumble || e.kind==Family::Stump;
        // A camera crossing does not end an attachment or its release timer.
        if(e.kind==Family::Swing && !frozen) exits.swing(e.address,clock,facts);
        if(!visible) {
            // Ignore short excursions across the camera edge during impact.
            if(!frozen && (!breakable || clock-e.breakTick>=45)) e.broken=false;
            e.lastLive=0;
            return {};
        }
        // Confirmed destruction wins even over a complete stale cell batch.
        const bool live=facts.live>=0 && !facts.broken;
        Pose pose{live?Source::Task:Source::Map,e.address,p.x,p.y,p.frame};
        // The game can allocate a fresh intact task behind the player while
        // debris is still visible. Only reveal it early for a return trip.
        if(breakable && !frozen) {
            if(facts.broken) {
                if(!e.broken) e.breakTick=clock;
                e.broken=true;
            } else if(facts.nearPlayer && live) e.broken=false;
        }
        if(e.kind==Family::Bird)
            e.broken=!live && (facts.broken || e.broken);
        // A swing hands off its entire rest assembly to the original rope
        // and grip tasks together. Never leave a second grip at the pivot.
        const bool transferred=e.kind==Family::Swing && (heldGrip()==e.address || facts.submitted);
        if(facts.broken || e.broken || transferred || (!live && facts.missing)) {
            e.lastLive=0;
            pose.source=Source::Hidden;
            return pose;
        }
        if(e.kind==Family::Marker && facts.passed) pose.frame=p.passed;
        if((e.kind==Family::Marker && facts.passed) || e.kind==Family::Wall || e.kind==Family::Water || e.kind==Family::Fixture) {
            for(const auto& step:p.activation) {
                if(facts.elapsed<step.until) { pose.frame=step.frame; break; }
            }
        }
        pose.cells=facts.live;
        // Only looped art can keep a trailing pose. Never freeze a spring
        // compression, a wall palette phase, or the contents of a broken box.
        if(e.kind==Family::Spike || e.kind==Family::Marker || p.image==0x31) {
            if(live) pose.cache=Cache::Save;
            else if(hasTrailing(index) && e.lastFrame==pose.frame)
                pose.cache=Cache::Reuse;
            e.lastLive=pose.cache==Cache::None?0:serial;
            e.lastFrame=pose.frame;
        }
        return pose;
    }

    // History belongs to the stage, while each display buffer keeps its own
    // copy of the returned pose. Only the inline producer updates history.
    template<class Placement,class ReadTask>
    Pose resolve(unsigned index,const Placement& p,bool spawnVisible,ReadTask read) {
        auto& e=entries[index];
        if(e.kind==Family::Other || sprite(index) || !e.address) return {};
        const Task task=read(e.kind,e.address);
        Pose pose{task.live?Source::Task:Source::Map,e.address,p.x,p.y,p.frame};
        if(e.kind==Family::Moving) {
            pose.x=task.x;
            pose.y=task.y;
        } else if(e.kind==Family::Ledge) {
            if(task.live) {
                e.dropped=task.falling;
                pose.y=task.y;
            } else if(!spawnVisible && !frozen) {
                e.dropped=false;
            } else if(e.dropped) {
                pose.source=Source::Hidden;
            }
        }
        return pose;
    }
};
}
