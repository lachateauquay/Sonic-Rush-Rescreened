#pragma once
#include "rom_symbols.hpp"
// Shared USA runner hooks. Include once in the platform frontend.
// Only the game thread writes and consumes this one-shot request.
// Guest Options uses 4 for movement, 0 for accept and 1 for cancel.
static int pendingOptionSound=-1;
extern "C" int rush_take_option_sound() {
    const int cue=pendingOptionSound;
    pendingOptionSound=-1;
    if(cue>=0) fprintf(stderr,"options sound=%d\n",cue);
    return cue;
}

#include "sonic_pc_settings.h"
#include "state.h"
#include "scheduler.h"
#include "gpu2d.h"
#include "io.h"
#include "spu.h"
#include <array>
#include "android_scene.inc"
#include "pause.hpp"
#include "sonic_focus_panel.h"
void android_load_framing();
#include "viewport.hpp"
const uint32_t* android_world(int,int&,int,bool&,bool,int&,bool);
void android_set_viewport_art(bool);
void android_index_oam(bool);
uint64_t android_scanout_help_ns();
void android_set_reticle(bool);
void android_effect_mode(int);
const uint32_t* android_effect_plane(int,bool);
#include "single_screen.hpp"
#include "special_stage_targets.hpp"

// The native renderer owns the reticle's artwork, animation and lifetime.
// Apply the attachment just for its draw, including the guest's culling.
extern "C" void android_special_reticles(int entering) {
    using special_stage::usa::readable;
    struct Placement {
        uint32_t object;
        std::array<int32_t,3> original;
    };
    static std::array<Placement,32> placements; // Native active-effect capacity.
    static unsigned count=0;
    auto put=[](uint32_t object,const std::array<int32_t,3>& position) {
        for(unsigned axis=0;axis<3;++axis)
            bus_device_write32(9,object+0x20+4*axis,uint32_t(position[axis]));
    };
    if(!entering) {
        for(unsigned i=0;i<count;++i) put(placements[i].object,placements[i].original);
        count=0;
        return;
    }
    count=0;

    const auto effects=sonic_arm9_word(0x0231f5b8);
    if(!readable(effects,0x46a4)) return;
    const auto list=sonic_arm9_word(effects+0x46a0);
    if(!readable(list,0xf8)) return;
    auto position=[](uint32_t address) {
        return std::array<int32_t,3>{int32_t(sonic_arm9_word(address)),
            int32_t(sonic_arm9_word(address+4)),int32_t(sonic_arm9_word(address+8))};
    };
    const auto eye=position(0x02084f78); // NNS_G3dGlb camera position.
    auto object=sonic_arm9_word(list+0xec);
    for(unsigned i=0;i<placements.size() && object!=list+0xf4 && readable(object,0xe0);++i) {
        if((sonic_arm9_word(object+0x68)&65535)==5 && !(sonic_arm9_word(object+0x60)&5)) {
            const auto parent=sonic_arm9_word(object+0xd4);
            if(readable(parent,0xe0)) {
                placements[count++]={object,position(object+0x20)};
                put(object,special_stage::usa::reticle_position(position(parent+0x20),eye));
            }
        }
        object=sonic_arm9_word(object+0xdc);
    }
}
// StageObj_Draw3DEx receives world coordinates in 24.8. The guest rounds
// each draw separately, even when the deck is stationary on the screen.
static bool cartProjection(unsigned* r,unsigned work) {
    if((sonic_arm9_word(guest::usaRev0.stageSelection.address)&255)!=2 || work<0x02000000 || work>0x023fff94) return false;
    const auto player=sonic_arm9_word(guest::usaRev0.playerWork.address);
    if(player<0x02000000 || player>0x023ffc10 || player==work) return false;
    const auto cart=sonic_arm9_word(player+0x3e8);
    if(cart<0x02000000 || cart>0x023fff94 || sonic_arm9_word(cart+0x68)!=0x02319c34) return false;
    if(sonic_arm9_word(work+0x5c)&0x2080) return false;
    struct Draw {
        unsigned work=0,model=0,clock=0;
        margins::CartAxis axes[2];
    };
    static std::array<Draw,32> draws{};
    const unsigned model=sonic_arm9_word(r[13]+4);
    const unsigned clock=sonic_arm9_word(guest::usaRev0.stageTimer.address);
    auto* slot=&draws[0];
    for(auto& d:draws) {
        if(d.work==work && d.model==model) { slot=&d; break; }
        if(clock-d.clock>clock-slot->clock) slot=&d;
    }
    const bool same=slot->work==work && slot->model==model;
    if(same && slot->clock==clock) return true;
    const bool continuous=same && slot->clock+1==clock;
    slot->work=work; slot->model=model; slot->clock=clock;
    constexpr unsigned camera=guest::usaRev0.stageCamera.address;
    for(unsigned axis=0;axis<2;++axis) {
        const int origin=int(sonic_arm9_word(camera+4+4*axis))+
            int16_t(sonic_arm9_word(camera+0x14)>>(16*axis))+
            256*int16_t(sonic_arm9_word(camera+0x18)>>(16*axis));
        const int local=(int(r[axis])-origin)>>8;
        const int stable=slot->axes[axis].update(local,continuous);
        r[axis]+=(stable-local)*256;
    }
    return true;
}
static struct CraneFrustum {
    bool pending=false;
    int x=0,y=0;
} craneFrustum;

static int modelCameraOrigin(unsigned axis) {
    constexpr unsigned camera=guest::usaRev0.stageCamera.address;
    return int(sonic_arm9_word(camera+4+4*axis))+
        int16_t(sonic_arm9_word(camera+0x14)>>(16*axis))+
        256*int16_t(sonic_arm9_word(camera+0x18)>>(16*axis));
}

extern "C" void android_crane_frustum(const unsigned* r) {
    if(!craneFrustum.pending) return;
    craneFrustum.pending=false;
    // G3i_FrustumW_'s output. StageObj_Draw3DEx restores the shared
    // projection after the model's draw. Keep its scale and depth terms.
    const auto matrix=sonic_arm9_word(r[13]+16);
    if(matrix<0x02000000 || matrix>0x023fffc0 ||
       sonic_arm9_word(matrix+44)!=0xfffff000u) return;
    // Sample away from the integer raster boundary. Y uses thirds of a
    // matrix unit, so exact integer screen translations can otherwise
    // alternate on either side of one scanline as the camera moves.
    const int y=(craneFrustum.y-96)*128+32;
    bus_device_write32(9,matrix+32,(128-craneFrustum.x)*32+8);
    bus_device_write32(9,matrix+36,(y+(y<0?-1:1))/3);
}

// Match the fractional phase used to place the 3D plane in the expanded
// view. Only the coordinates passed to this draw are adjusted.
extern "C" void android_hand_projection(unsigned* r) {
    craneFrustum.pending=false;
    if(!margins::active) return;
    // The USA task stack can be in DTCM at 0x027e0000.
    if(r[13]<0x02000000 || r[13]>0x03003ffc) return;
    const auto work=sonic_arm9_word(r[13]);
    if(cartProjection(r,work) || r[2] || work<0x02000000 || work>0x023ffdf8) return;
    if(margins::integerStageCamera(sonic_arm9_word(guest::usaRev0.stageSelection.address))) {
        const auto flags=sonic_arm9_word(work+0x5c);
        const auto player=sonic_arm9_word(guest::usaRev0.playerWork.address);
        if(work==player) {
            // Keep the player model and the recorded projection on the
            // same integer origin, even if its task runs after the crane.
            if(!(flags&0x2080) && (sonic_arm9_word(0x022c4ef0)&4) &&
               sonic_arm9_word(0x0207cf80)==0x01000100)
                for(unsigned axis=0;axis<2;++axis)
                    r[axis]=(r[axis]&~255u)|(modelCameraOrigin(axis)&255u);
            return;
        }
        if((flags&0x2280)==0x200) {
            const auto draw=sonic_arm9_word(work+0x70);
            const auto entry=sonic_arm9_word(work+0x1e0);
            if(draw==0x02305914 || draw==0x02305450 ||
               (entry>=0x02000000 && entry<=0x023ffff4 && (sonic_arm9_word(entry)>>16)==0xa8)) {
                if(!(sonic_arm9_word(0x022c4ef0)&4) ||
                   sonic_arm9_word(0x0207cf80)!=0x01000100) return;
                const auto offset=sonic_arm9_word(work+4);
                const auto shake=sonic_arm9_word(0x022c4eec);
                int screen[2];
                for(unsigned axis=0;axis<2;++axis)
                    screen[axis]=(int(r[axis])>>8)-(modelCameraOrigin(axis)>>8)+
                        int8_t(offset>>(16+8*axis))+
                        ((flags&0x4000)?0:(axis?-1:1)*int8_t(shake>>(8*axis)));
                // The DS frustum rounds two divisions while panning the
                // centered model. Set its center from the integer world
                // projection so the pole, beam and hook stay aligned.
                craneFrustum={true,screen[0],screen[1]};
                return;
            }
        }
    }
    if((r[0]&255u) || (r[1]&255u) || sonic_arm9_word(work+0x68)!=0x0230b6a0 ||
       (sonic_arm9_word(work+0x1f4)&1) || sonic_arm9_word(work+0x204)) return;
    const auto& pose=margins::submittedPlayer;
    if(pose.valid && pose.clock==sonic_arm9_word(guest::usaRev0.stageTimer.address)) {
        for(unsigned axis=0;axis<2;++axis)
            r[axis]=(r[axis]&~255u)|(pose.position[axis]&255u);
    }
}
static uint32_t transformWork;
extern "C" void android_transform_camera(unsigned* regs) {
    if(!transformWork) return;
    // TransformDemo_SetCameraFrameA/B split the shot at the LCD gap.
    // Aim above the model origin at the closest point for headroom,
    // easing back to the original trajectory as it recedes (20.12 units).
    const int height=int(sonic_arm9_word(transformWork+0xbd8));
    const float t=std::clamp(height/(40.f*4096),-1.f,1.f);
    const float weight=1-t*t;
    // Lead the ascent slightly so the ears and shoes clear opposite edges.
    const float offset=std::max(0.f,1.625f-3.5f*t)*weight*weight;
    regs[6]=unsigned(height)+unsigned(4096*offset);
}
SonicPcPreferences g_sonic_pc{};
bool sonic_pc_battle_ipv4(const std::string&, uint32_t*) { return false; }
void sonic_pc_load(const std::string&) {}
std::string sonic_pc_settings_path(const std::string& path) { return path; }
// The USA ground checks use ANDS #3. B doubles as trick and jump.
extern "C" uint32_t sonic_ground_jump_button_mask() { return 3; }

// USA overlay 1, interpreted Thumb. Only patch the loaded Options code.
// Keep the cartridge unlock, native Act/Boss page and back animation.
static void singlePlayerOptions() {
    struct Edit { unsigned address; uint16_t original, replacement; };
    constexpr Edit edits[] = {
        // OptionsMenu_DrawItems: skip id 5 (Download Demo) as well
        // as sentinel 7. It is the last populated item on both lists.
        // Its input slot remains active. Android draws both new bars.
        {0x022cbf48,0x2807,0x2805}, // cmp r0,#5
        {0x022cbf4a,0xd03e,0xd23e}, // bhs 022cbfca
        // DrawPage0 has already computed the shared X. Skip Battle's sprite.
        {0x022cae60,0x6ae8,0xe03e}, // b 022caee0
        // Page zero has just one choice. r7 is the boolean records unlock.
        {0x022cd7d6,0x4979,0x632f}, // str r7,[r5,#0x30]
        {0x022cd7d8,0x888b,0xe038}, // b 022cd84c
        {0x022cd85c,0x4001,0x4039}, // ands r1,r7 (gate A)
        {0x022cd8f6,0x2f00,0xe01a}, // b 022cd92e (skip Battle touch)
    };
    for(auto e:edits)
        if((sonic_arm9_word(e.address&~3u)>>((e.address&2)*8)&65535)!=e.original) return;
    for(auto e:edits) bus_device_write16(9,e.address,e.replacement);
}

// Both hosts keep the resolved list at its menu pitch during Back.
// The USA task reverses the list and fades to white over its last 16 ticks.
// Slide the expanded page as a unit so the extra rows leave with the list.
struct OptionsExit {
    int width=0,height=0,frames=0;
    std::vector<uint32_t> saved,frame;
    template<class Read>
    bool draw(int tick,int columns,int rows,Read read) {
        if(tick<0) {
            if(width) fprintf(stderr,"options exit %dx%d frames=%d\n",width,height,frames);
            width=frames=0;
            return false;
        }
        const auto* src=nds_gpu2d_framebuffer(1);
        if(!width) {
            if(columns<256 || columns>896 || rows<192 || rows>384) return false;
            width=columns;
            height=rows;
            saved.resize(width*height);
            frame.resize(saved.size());
            read(saved.data(),int(saved.size()));
            // The exposed strip below the list contains the scrolling
            // chevron palette. Remove only those exact colours from the
            // snapshot so the live background continues behind the bars.
            std::vector<uint32_t> palette;
            for(int x=0;x<240;++x) {
                auto c=src[144*256+x]|0xff000000u;
                if(std::find(palette.begin(),palette.end(),c)==palette.end()) palette.push_back(c);
            }
            for(auto& c:saved)
                if(std::find(palette.begin(),palette.end(),c)!=palette.end()) c=0;
        }
        ++frames;
        const int t=std::clamp(tick,0,46);
        const int dx=width*t*t/(46*46);
        const int fade=std::max(0,t-30);
        for(int y=0;y<height;++y) {
            auto* dst=frame.data()+y*width;
            const auto* bg=src+(144+((y-144)&31))*256;
            for(int x=0;x<width;++x) {
                int u=x%480;
                dst[x]=bg[u<240?u:479-u];
            }
            for(int x=dx;x<width;++x) {
                auto c=saved[y*width+x-dx];
                if(!c) continue;
                auto mix=[&](unsigned v){return (v&255)+((255-(v&255))*fade>>4);};
                dst[x]=0xff000000u|mix(c)|(mix(c>>8)<<8)|(mix(c>>16)<<16);
            }
        }
        return true;
    }
};

// USA OptionsMenu_Create packs unlocked items into six 0x30-byte
// records. Follow Download Demo (id 5) even after Sound Test unlocks.
// The original task continues to animate the cursor and handle navigation.
static int displayOption(bool records,int* exitTick=nullptr) {
    if(!records) singlePlayerOptions();
    uint32_t tasks[256][7];
    if(!bus_debug_copy(9,guest::usaRev0.tasks.address,reinterpret_cast<uint8_t*>(tasks),sizeof(tasks))) return 0;
    for(const auto& task:tasks) {
        // Negative values identify the active USA Options page. Keep the
        // native state machine, including the erase confirmation, in charge.
        if(task[5]&1) continue;
        if(records) {
            // Keep the canvas through entry, selection, stage changes and
            // confirmation. The destructor identifies the USA Time Attack task.
            const auto update=task[2];
            if((update==0x022eb5d1 || update==0x022eb295 ||
                update==0x022eae99 || update==0x022eab79) && task[3]==0x022ebe99 &&
               task[4]>=0x02000000 && task[4]<=0x023ffff8) {
                auto mode=sonic_arm9_word(task[4]+4);
                if(mode<=1) return -8; // Playable Act / Boss
                if(mode==2 || mode==3) return -7;
            }
            continue;
        }
        // Options_Action_BackTouched precedes Options_State_Exit on touch.
        // B enters Exit directly. Neither task accepts list navigation.
        if(exitTick && (task[2]==0x022cccbd || task[2]==0x022ccc6d) &&
           task[4]>=0x02000000 && task[4]<=0x023ffc50) {
            *exitTick=task[2]==0x022cccbd?0:int(sonic_arm9_word(task[4]));
            return 0;
        }
        switch(task[2]) {
            case 0x022cd559: return -2; // Difficulty
            case 0x022cd3c9: return -3; // Time Limit
            case 0x022cd05d: return -4; // Sound Test
            case 0x022cce11: return -5; // Delete Save Data
        }
        if(task[2]==0x022cd6e9) {
            const auto work=task[4];
            if(work>=0x02000000 && work<=0x023ffc50) {
                const auto info=sonic_arm9_word(work+0x3ac);
                if(info>=0x02000000 && info<=0x023fffe8 && !sonic_arm9_word(info+0x14))
                    return -6; // Locked Player Data
                return -1; // Player Data
            }
        }
        if(task[2]!=0x022cdabd && task[2]!=0x022cdbc5) continue;
        const auto w=task[4];
        if((task[5]&1) || w<0x02000000 || w>0x023ffc50) continue;
        const auto count=sonic_arm9_word(w+12);
        if(count!=5 && count!=6) continue;
        const auto last=w+0x28c+0x30*(count-1);
        if(sonic_arm9_word(last)!=5) continue;
        const auto pos=sonic_arm9_word(last+4);
        // The guest stacks all rows at y=24 before unfolding. Keep the
        // final row count stable and pass the unfolding position separately.
        const bool entering=task[2]==0x022cdbc5;
        const int x=entering?int16_t(pos)-184:64;
        const int y=entering?int16_t(pos>>16):int(count)*24;
        if(x<0 || x>=256 || y<=0 || y>170) continue;
        return ((entering?y:64)<<10)|(int(count)*24<<2)|(entering?2:0)|int(sonic_arm9_word(w+4)==count-1);
    }
    return 0;
}
