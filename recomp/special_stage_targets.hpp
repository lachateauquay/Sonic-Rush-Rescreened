#pragma once

#include "special_stage_input.hpp"

#include <array>
#include <cstdio>

namespace special_stage {
namespace usa {
inline bool readable(uint32_t address,unsigned size) {
    return address>=0x02000000 && address<=0x02400000-size && !(address&3);
}

// Keep the native depth bias toward the camera on the same perspective ray
// as the parent. A world-Z-only bias adds screen-space parallax.
inline std::array<int32_t,3> reticle_position(const std::array<int32_t,3>& parent,
                                              const std::array<int32_t,3>& eye) {
    constexpr int32_t bias=0x1000; // SpecialStage_ActObjFollowParent
    const int64_t depth=int64_t(eye[2])-parent[2];
    if(depth<=bias) return parent;
    auto position=parent;
    for(int axis=0;axis<2;++axis)
        position[axis]=int32_t(parent[axis]+(int64_t(eye[axis])-parent[axis])*bias/depth);
    position[2]+=bias;
    return position;
}

struct TouchCircle {
    uint32_t object=0;
    int64_t x=0,y=0,radius=0; // Native 20.12 pixel coordinates.
    int32_t depth=0;

    bool contains(int px,int py) const {
        const auto dx=px*4096-x, dy=py*4096-y;
        if(std::abs(dx)>=radius || std::abs(dy)>=radius) return false;
        // VEC_Distance rounds the fixed-point result to the nearest integer.
        return 4*(dx*dx+dy*dy)<(2*radius-1)*(2*radius-1);
    }
};

// The guest calculates screen coordinates even outside the frustum. The
// circle can overlap the LCD edge while its centre is outside it.
template<class Read>
TouchCircle project(Read read,uint32_t object,uint32_t hitbox,int32_t depth) {
    constexpr uint32_t camera=0x02084d84, projection=0x02084d40, viewport=0x02084dd8;
    int32_t world[3], view[3];
    for(int i=0;i<3;++i) world[i]=int32_t(read(object+0x20+4*i));
    auto dot=[&](const int32_t* v,uint32_t column,int stride) {
        int64_t value=0;
        for(int i=0;i<3;++i) value+=int64_t(v[i])*int32_t(read(column+stride*i));
        return value>>12;
    };
    for(int i=0;i<3;++i)
        view[i]=int32_t(dot(world,camera+4*i,12)+int32_t(read(camera+36+4*i)));
    auto projectColumn=[&](int column) {
        return int32_t(dot(view,projection+4*column,16)+int32_t(read(projection+48+4*column)));
    };
    const auto w=uint32_t(projectColumn(3));
    const auto radius=int32_t(read(hitbox+8));
    if(!w || radius<=0 || radius>0x1000000) return {};
    const auto reciprocal=(int64_t(1)<<44)/w;
    auto normalized=[&](int column) {
        const int64_t v=projectColumn(column);
        const auto scaled=v*(reciprocal>>32)+((v*uint32_t(reciprocal)+0x80000000LL)>>32);
        return (int64_t(int32_t(scaled))+4096)/2;
    };
    const auto port=read(viewport);
    const int left=port&255, bottom=(port>>8)&255, right=(port>>16)&255, top=port>>24;
    if(right<=left || top<=bottom || top>191) return {};
    const auto px=left+((normalized(0)*(right-left)+2048)>>12);
    const auto py=191-bottom-((normalized(1)*(top-bottom)+2048)>>12);
    return {object,px*4096+int32_t(read(hitbox)),py*4096+int32_t(read(hitbox+4)),radius,depth};
}

inline Target exposed_point(const std::array<TouchCircle,256>& circles,unsigned index) {
    const auto& circle=circles[index];
    const int cx=int(std::clamp((circle.x+2048)>>12,int64_t(0),int64_t(255)));
    const int cy=int(std::clamp((circle.y+2048)>>12,int64_t(0),int64_t(191)));
    auto available=[&](int x,int y) {
        if(!circle.contains(x,y)) return false;
        // FindTouched returns the first hit in list order. Only use pixels
        // that actually select this object when another circle overlaps it.
        for(unsigned i=0;i<index;++i)
            if(circles[i].contains(x,y)) return false;
        return true;
    };
    if(available(cx,cy)) return {circle.object,cx,cy};
    const int x0=int(std::max(int64_t(0),(circle.x-circle.radius)>>12));
    const int x1=int(std::min(int64_t(255),(circle.x+circle.radius)>>12));
    const int y0=int(std::max(int64_t(0),(circle.y-circle.radius)>>12));
    const int y1=int(std::min(int64_t(191),(circle.y+circle.radius)>>12));
    int64_t nearest=INT64_MAX;
    Target best;
    for(int y=y0;y<=y1;++y) for(int x=x0;x<=x1;++x) {
        const auto dx=x*4096-circle.x, dy=y*4096-circle.y;
        // The clipped bounds can span the LCD even for a corrupt position.
        if(std::abs(dx)>=circle.radius || std::abs(dy)>=circle.radius) continue;
        const auto distance=dx*dx+dy*dy;
        if(distance<nearest && available(x,y)) {
            best={circle.object,x,y};
            nearest=distance;
        }
    }
    return best;
}

// Position steering starts from Sonic's current pipe angle. During an
// airborne move, keep the last ordinary destination for landing.
template<class Read>
Steering steering(Read read,bool holdPosition) {
    Steering mode{holdPosition,{}};
    const auto work=read(0x0231f5c0);
    if(!readable(work,0x20)) return mode;
    const auto player=read(work+0x18);
    if(readable(player,0x230) && read(player+0x22c)==0x02311bcc && read(player+0x114))
        mode.pipeAngle=int16_t(read(player+0x14)>>16);
    return mode;
}

// Read the next candidate from the guest. A trick's current index is advanced
// only by the guest's accepted touch. Course objects follow the same reach and
// touch-circle eligibility as SpecialStageGimmick_FindTouched.
template<class Read>
Target next_target(Read read,TargetRequest request) {
    const auto work=read(0x0231f5c0);
    if(!readable(work,0x20)) return {};
    const auto player=read(work+0x18);
    if(!readable(player,0x230)) return {};
    const auto handler=read(player+0x22c);
    if(handler==0x023115a4) { // SpecialStagePlayer_State_TrickInput
        constexpr uint32_t trickGlobal=0x0231f6a0;
        const auto trick=read(trickGlobal);
        const auto index=read(player+0x150)&65535;
        const auto progress=read(player+0x14c);
        const auto current=progress&65535, elapsed=progress>>16;
        if(readable(trick,0x114) && index<256 && current<8) {
            const auto sequence=read(trick+0x10c);
            const auto entry=sequence+index*40;
            if(readable(sequence,4) && readable(entry,40)) {
                const auto timing=read(entry+32);
                const auto count=timing>>16;
                if(count<=8 && current<count && elapsed<=(timing&65535)) {
                    const auto point=entry+current*4;
                    const auto xy=read(point);
                    if((xy&65535)<256 && (xy>>16)<192)
                        return {point,int(xy&65535),int(xy>>16),true};
                }
            }
        }
        return {0,0,0,true};
    }
    if(!request.scanCourse || !read(player+0x114)) return {};
    // These are the only guest handlers that call CheckTouchTarget.
    if(handler!=0x02311bcc && handler!=0x0231184c && handler!=0x02311abc) return {};
    const auto manager=read(work+0x1c);
    if(!readable(manager,4)) return {};
    const auto list=read(manager);
    if(!readable(list,0xf8)) return {};
    std::array<TouchCircle,256> circles;
    unsigned count=0;
    auto object=read(list+0xec);
    for(int i=0;i<256 && object!=list+0xf4 && readable(object,0xe0);++i) {
        const auto flags=read(object+0x60);
        const auto hitbox=read(object+0xc4);
        const auto z=int32_t(read(object+0x28));
        if(!(flags&0x109) && readable(hitbox,12) && z>=-0x82000 && z<=-0xa000 &&
           std::abs(int64_t(int32_t(read(object+0x20))))<=0x1e000 && int32_t(read(object+0x24))>=-0x19000) {
            const auto circle=project(read,object,hitbox,z);
            if(circle.object) circles[count++]=circle;
        }
        object=read(object+0xdc);
    }
    Target best;
    int32_t nearest=-0x82001;
    for(unsigned i=0;i<count;++i) {
        if(request.pinned && circles[i].object!=request.pinned) continue;
        if(circles[i].depth<=nearest) continue;
        if(const auto point=exposed_point(circles,i); point.id) {
            best=point;
            nearest=circles[i].depth;
        }
    }
    return best;
}
// Test-only trace. State 0x12 stores the guest's actual touch selection;
// state 0x13 is entered by OnAttackHit after the collision applies damage.
template<class Read>
void trace_action(Read read,unsigned frame,uint32_t player,int state,
                  unsigned rawButtons,unsigned guestKeys,unsigned padTouch,Target target) {
    if(!readable(player,0x230) || (state!=0x12 && state!=0x13 &&
       !(target.id && padTouch && !target.sequence))) return;
    const auto accepted=read(player+0x118);
    const auto object=target.id && !target.sequence ? target.id : accepted;
    const bool valid=readable(object,0x6c);
    fprintf(stderr,"special-action frame=%u buttons=%u guest=%u touch=%u selected=%08x "
                   "accepted=%08x state=%d type=%d hp=%d flags=%u\n",
            frame,rawButtons,guestKeys&4095,!!padTouch,target.sequence?0:target.id,accepted,state,
            valid?int(read(object+0x68)&65535):-1,
            valid?int(int16_t(read(object+0x5c))):-1,
            valid?read(object+0x60)&65535:0);
}

}
}
