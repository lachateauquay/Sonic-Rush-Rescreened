#include "scenery.hpp"
#include "object_registry.hpp"
// Shadow the USA sprite builders before they clip cells to the LCD. This
// callback never runs a guest allocator or changes emulated registers.
struct StageCell {
    int x,y,w,h,engine;
    uint32_t decoration=0;
    int decorationX=0,decorationY=0;
    unsigned decorationFrameCells=0;
    bool boxIcon=false;
    int8_t drawOffsetY=0;
    bool livePart=false;
    uint8_t order=0;
    unsigned submission=0;
    uint32_t enemyEntry=0;
    uint32_t cannon=0;
    uint32_t crane=0;
    uint32_t edgeTrace=0;
    bool firstSky=false;
    int promptDistance=-1;
    int scatterSlot=-1;
    int16_t cloudX=0,cloudY=0; // DecCloudW lower-screen position before shake
    uint16_t oam[16]{}; // one entry and the four coefficients of affine group 0
    bool pinned=false;  // an effect the player carries
};
static std::vector<StageCell> pending_cells;
// Sprites of effects the player carries, such as the boost. They share his
// fraction of a texel, so they move with him and not with the stage.
struct PinnedSprite { uint8_t engine; uint16_t a,b,c; };
static std::vector<PinnedSprite> pinnedSprites, pinnedBefore;

struct AltitudeCloudFade {
    static constexpr int duration=12;
    static constexpr unsigned opaque=32;
    std::array<int,2> progress{};
    unsigned clock=0;
    bool started=false;

    void advance(unsigned tick,unsigned live,unsigned visible,bool paused) {
        if(started && tick<clock) *this={};
        const int elapsed=started?int(std::min(tick-clock,unsigned(duration))):1;
        started=true;
        clock=tick;
        for(unsigned row=0;row<progress.size();++row) {
            const unsigned bit=1u<<row;
            if(!(live&bit)) progress[row]=0;
            else if(!paused) {
                const int step=(visible&bit)?elapsed:-elapsed;
                progress[row]=std::clamp(progress[row]+step,0,duration);
            }
        }
    }

    unsigned opacity(unsigned row) const {
        const int t=progress[row];
        // Smoothstep in the compositor's 0..32 blend range.
        constexpr int divisor=duration*duration*duration;
        return (opaque*t*t*(3*duration-2*t)+divisor/2)/divisor;
    }
};
// The guest queues animators by OAM order, independent of task creation
// order. Preserve the submission order of ties and leave managed cells alone.
static void order_projected_cells(std::vector<StageCell>& cells) {
    for(size_t i=1;i<cells.size();++i) {
        if(cells[i].decoration) continue;
        size_t pos=i;
        for(size_t j=i;j>0;--j) {
            auto& prior=cells[j-1];
            if(prior.decoration || prior.engine!=cells[pos].engine) continue;
            if(prior.submission!=cells[pos].submission || prior.order<=cells[pos].order) break;
            std::swap(prior,cells[pos]);
            pos=j-1;
        }
    }
}
static int world_request=0;
static bool trackPlacements=false;
static bool traceDynamicEdges() {
    static const bool enabled=std::getenv("RUSH_DYNAMIC_EDGES")!=nullptr;
    return enabled;
}
static uint32_t scatterAnimator=0;
static int scatterSlot=-1;
struct ScatterExit {
    uint32_t manager=0,tick=0;
    int32_t x=0,y=0;
    int16_t vx=0,vy=0;
    uint16_t timer=0,flags=0;
};
static std::array<ScatterExit,64> scatterExits;
// Published for the next sprite submission, like the camera origin.
static uint32_t heldGripEntry=0, heldRopeEntry=0;
static std::vector<uint32_t> submittedDecorations;
// Camera coordinates at the sprite submission boundary. Scanout can
// see the following camera update while OAM still contains these sprites.
struct SpriteOrigin {
    bool valid=false;
    int x=0,y=0;
};
static SpriteOrigin spriteOrigin[2];
struct PlayerDrawFocus {
    int32_t position[2]{};
    bool valid=false;
};
static PlayerDrawFocus playerDrawFocus;

static SpriteOrigin capture_sprite_origin(unsigned engine) {
    int32_t position[2];
    int8_t shake[2];
    constexpr uint32_t camera=guest::usaRev0.stageCamera.address;
    if (!bus_debug_copy(9,camera+4+engine*0x64,reinterpret_cast<uint8_t*>(position),sizeof(position)) ||
        !bus_debug_copy(9,0x022c4eec,reinterpret_cast<uint8_t*>(shake),sizeof(shake)))
        return {};
    return {true,(position[0]>>8)-shake[0],(position[1]>>8)-shake[1]};
}

template<class T> static T cell_read(uint32_t addr) {
    T v{};
    if(addr>=0x02000000 && addr<=0x03004000-sizeof(v)) {
        if(margins::measuring) ++margins::costs.reads;
        bus_debug_copy(9,addr,reinterpret_cast<uint8_t*>(&v),sizeof(v));
    }
    return v;
}

struct DecorationAnchor {
    uint32_t entry=0;
    int x=0,y=0;
    bool boxIcon=false;
    int8_t drawOffsetY=0;
    bool livePart=false;
};

static DecorationAnchor authored_static_decoration(uint32_t animator);

static bool is_viewport_spring(unsigned type) {
    return type>=0x43 && type<=0x4c;
}

static bool is_dash_panel(unsigned type) {
    return type==0x5c || type==0x5f;
}

static bool mounted_spike(unsigned type) { return (type>=0x4d && type<=0x50) || type==0xb1 || type==0xb2; }
static bool viewport_box(unsigned type) { return type==0x30 || type==0x31; }
static bool is_land(unsigned type) { return type>=0x51 && type<=0x53; }
static bool leaf_breakable(unsigned type) { return type==0x54 || type==0x76 || type==0x6f; }
static bool perched_bird(unsigned type) { return type>=0x37 && type<=0x39; }
static bool interactive_preview(unsigned type) {
    return is_land(type) || viewport_box(type) || type==0x77 || type==0x6e || mounted_spike(type);
}

// MapObject_Init claims an entry by replacing its local X with 0xff.
// Only the guest can release it. Destroyed boxes stay claimed. A wall's
// fragments have a separate draw routine and must never restore the wall.
enum class PreviewState { Available, Missing, Broken };

static uint32_t placement_task(unsigned type,uint32_t entry) {
    // A task may already own the record a frame before its first draw,
    // or still own it after clipping. Platforms also need the task position throughout a fall.
    const auto word=cell_read<uint32_t>;
    const auto tail=word(0x022b4580);
    auto task=word(0x022b457c);
    for(int i=0;i<256 && task && task!=tail;++i,task=word(task+4)) {
        if(task<0x02000000 || task>0x023fffe4) break;
        // GmkLand has its own destructor, even before the fall starts.
        const auto destructor=type==0x7f ? 0x0231caacu :
            type==0xbd ? 0x023184e4u :
            (is_land(type) || type==0x54 || type==0x76) ? 0x0230fa20u : 0x022fb9c8u;
        if(word(task+12)!=destructor) continue;
        const auto work=word(task+16);
        if(work<0x02000000 || work>0x023ffe08 || word(work+0x1e0)!=entry) continue;
        return work;
    }
    return 0;
}

// A flying bird keeps its map identity while its position changes.
static PreviewState bird_state(uint32_t entry,uint32_t* flying=nullptr) {
    const auto word=cell_read<uint32_t>;
    if(cell_read<uint8_t>(entry)!=255) return PreviewState::Available;
    const auto tail=word(0x022b4580);
    auto task=word(0x022b457c);
    for(int i=0;i<256 && task && task!=tail;++i,task=word(task+4)) {
        if(task<0x02000000 || task>0x023fffe4) break;
        if(word(task+12)!=0x023265d8) continue;
        const auto work=word(task+16);
        if(work>=0x02000000 && work<=0x023ffe60 && word(work+0x184)==entry) {
            if(flying && (word(work+0x194)&0x10) && word(work+0x68)==0x02321c5c)
                *flying=work;
            return (word(work+0x194)&0x10)?PreviewState::Broken:PreviewState::Available;
        }
    }
    return PreviewState::Missing;
}

static PreviewState preview_state(unsigned type,uint32_t entry) {
    if((!viewport_box(type) && type!=0x77) || cell_read<uint8_t>(entry)!=0xff)
        return PreviewState::Available;
    const auto work=placement_task(type,entry);
    if(!work) return PreviewState::Missing;
    if(type==0x77 && cell_read<uint32_t>(work+0x68)==0x0231b37c) return PreviewState::Broken;
    if(viewport_box(type) && (cell_read<uint32_t>(work+0x1f4)&0x10)) return PreviewState::Broken;
    return PreviewState::Available;
}

static bool passed_marker(uint32_t entry) {
    return cell_read<uint8_t>(entry+4)<=cell_read<uint8_t>(0x022c45a5);
}

static bool is_hand_proxy(uint32_t animator) {
    const auto word=cell_read<uint32_t>;
    const auto task=word(0x022b4574);
    if(task<0x02000000 || task>0x023fffe0) return false;
    const auto work=word(task+16);
    return work>=0x02000000 && work<=0x023fff20 &&
           animator==work+0xdc && word(work+0x68)==0x0230b6a0; // USA Hand2d_State
}

static DecorationAnchor authored_decoration(uint32_t animator) {
    const auto word=cell_read<uint32_t>;
    const uint32_t task=word(0x022b4574);
    if(task<0x02000000 || task>0x023fffe0) return {};
    const uint32_t work=word(task+16);
    if(work>=0x02000000 && work<=0x023ffd60) {
        const unsigned offset=animator-work;
        if((offset==0x94 || offset==0xdc || offset==0x20c || offset==0x254) &&
           cell_read<uint8_t>(animator+0x46)==0x14) {
            const auto entry=word(work+0x1e0);
            const auto map=word(0x0236aa9c);
            if(map>=0x02000000 && entry>=map+4 && entry<=0x023ffffc &&
               entry-map<0x100000 && objects::piston(cell_read<uint16_t>(entry+2))) {
                const auto origin=capture_sprite_origin(word(animator));
                if(origin.valid) return {entry,origin.x,origin.y,false,0,true};
            }
        }
    }
    // Mine_Draw and Cargo_Draw both submit the body first, then reuse
    // animator pairs for the links and anchor. One origin per LCD keeps
    // the entire assembly on the same submission through screen changes.
    if(work>=0x02000000 && work<=0x023ffc30 &&
       ((word(task+12)==0x0231caac && word(work+0x70)==0x0231c9ac) ||
        (word(task+12)==0x02304ff4 && word(work+0x70)==0x02304a1c))) {
        const unsigned offset=animator-work;
        if(offset==0x94 || offset==0xdc || offset==0x20c || offset==0x254 ||
           offset==0x29c || offset==0x2e4) {
            const auto body=work+(word(animator)?0xdc:0x94);
            const int x=(int32_t(word(work+16))>>8)+cell_read<int8_t>(work+6)-cell_read<int16_t>(body+4);
            const int y=(int32_t(word(work+20))>>8)+cell_read<int8_t>(work+7)-cell_read<int16_t>(body+6);
            return {work,x,y,false,0,true};
        }
    }
    if(work<0x02000000 || work>0x023ffdE0 ||
       (animator!=work+0x94 && animator!=work+0xdc)) return {};
    const uint32_t objects=word(0x0236aa9c);
    // The icon is a separate task following the box at the same pivot.
    const bool icon=word(work+0x68)==0x0230d804;
    const bool resting=word(work+0x68)==0x02314b78; // RopeCSpring_State_Idle
    const bool grip=resting || word(work+0x68)==0x02314acc;
    const uint32_t parent=(icon || grip)?word(work+0x88):work;
    if(parent<0x02000000 || parent>0x023ffde0 || word(parent+0x68)==0x0231b37c)
        return {}; // WallBreak_State_Broken
    const uint32_t entry=word(parent+0x1e0);
    if(objects>=0x02000000 && entry>=objects+4 && entry<=0x02400000-6 &&
       entry-objects<0x100000) {
        const unsigned type=cell_read<uint16_t>(entry+2),flags=cell_read<uint16_t>(entry+4);
        const bool land=is_land(type) && !(flags&~0xdfu) &&
            (!(flags&0x40) || (!cell_read<uint16_t>(entry+6) && !cell_read<uint16_t>(entry+8))) &&
            !(cell_read<uint8_t>(entry+8) && cell_read<uint8_t>(entry+9));
        if(!land && (word(work+0x58)&0x2100)!=0x2100) return {};
        if(type==0x7a && word(parent+0x68)==0x02314e60) {
            if(word(parent+0x204) || entry==(grip?heldGripEntry:heldRopeEntry)) return {entry,0,0,false};
            if(resting) submittedDecorations.push_back(entry);
        }
        // GmkLand_Draw submits independent debris after the floor breaks.
        if(objects::fixedFixture(type,flags) || (leaf_breakable(type) && !flags && word(parent+0x70)!=0x0230f1d8) || land ||
           ((is_viewport_spring(type) || mounted_spike(type) || viewport_box(type)) && !flags) ||
           (is_dash_panel(type) && flags<=1) || (type==0x77 && flags<=3) || type==0x6e) {
            const int x=(int32_t(word(work+0x10))>>8)+cell_read<int8_t>(work+6)-cell_read<int16_t>(animator+4);
            const int y=(int32_t(word(work+0x14))>>8)+cell_read<int8_t>(work+7)-cell_read<int16_t>(animator+6);
            return {entry,x,y,icon,cell_read<int8_t>(work+7)};
        }
    }
    return authored_static_decoration(animator);
}

static bool water_decoration(unsigned kind) {
    return kind==0x9d || kind==0x42 || kind==0x44 || kind==0xf1;
}

static bool sceneryChild(uint32_t state) {
    return state==0x023202f8 || state==0x02320b48 || state==0x02320ce0;
}

static DecorationAnchor authored_static_decoration(uint32_t animator) {
    // Fixed anchors from DecGroup0F, DecVine and DecGroup41.
    // The default decoration state and original position exclude moving tasks.
    auto word=cell_read<uint32_t>;
    const uint32_t task=word(0x022b4574);
    if(task<0x02000000 || task>0x023fffe0) return {};
    const uint32_t work=word(task+16);
    if(word(task+12)!=0x023265d8) {
        if(work<0x02000000 || work>0x023ffec0 || !sceneryChild(word(work+0x68)) ||
           (animator!=work+0x94 && animator!=work+0xdc)) return {};
        const auto parent=word(work+0x88);
        if(parent<0x02000000 || parent>0x023ffe60) return {};
        const auto entry=word(parent+0x184);
        if(entry<0x02000000 || entry>0x023ffffc) return {};
        const auto type=cell_read<uint16_t>(entry+2);
        if(!(scenery::sign(type) || type==0xad || type==0xae)) return {};
        return {entry,(int32_t(word(work+16))>>8)-cell_read<int16_t>(animator+4),
                      (int32_t(word(work+20))>>8)-cell_read<int16_t>(animator+6)};
    }
    if(work<0x02000000 || work>0x023ffe60 || word(work+0x6c)!=0x023265a8 ||
       (word(work+0x54)&12)) return {};
    const uint32_t entry=word(work+0x184);
    if(entry<0x02000000 || entry>0x023ffffc || cell_read<uint8_t>(entry+1)==255) return {};
    const unsigned type=cell_read<uint16_t>(entry+2);
    // USA ov000 moves the decoration table 12 bytes past the EUR address.
    const bool hanging=type>=0x31 && type<=0x34;
    if((type>=0x45 && type<=0x4c) || (type>=0x53 && type<=0x66)) {
        if(word(0x023645d0+type*4)!=0x02324b9c) return {};
    } else if((type>=0x67 && type<=0x86) || (type>=0x91 && type<=0x94)) {
        if(word(0x023645d0+type*4)!=0x023240f8) return {};
    } else if(scenery::switched(type) || type==0xc3 || type==0xc4 || type==0xd8 ||
              type==0xd9 || type==0xda || type==0xe2 || (type>=0xe8 && type<=0xef)) {
        if(word(0x023645d0+type*4)!=0x02324400) return {};
    } else if(type>=0x88 && type<=0x8f) {
        if(word(0x023645d0+type*4)!=0x023234b8) return {};
    } else if((type>=0x95 && type<=0x9c) || (type>=0xc5 && type<=0xd7) ||
              (type>=0xdd && type<=0xe0) || (type>=0xe5 && type<=0xe7)) {
        if(word(0x023645d0+type*4)!=0x023236c0) return {};
    } else if(type==0xcf) {
        if(word(0x023645d0+type*4)!=0x02323074) return {};
    } else if(water_decoration(type) || type==0x41 || type==0x4f || type==0x50 ||
              type==0x90 || scenery::fish(type)) {
        if(word(0x023645d0+type*4)!=0x023254dc) return {};
    } else if(type<0x0f || type>0x40 ||
              word(0x023645d0+type*4)!=(perched_bird(type)?0x02321da4u:hanging?0x02322b38u:0x02325e60u)) return {};
    if(scenery::fish(type))
        return {entry,(int32_t(word(work+16))>>8)-cell_read<int16_t>(animator+4),
                      (int32_t(word(work+20))>>8)-cell_read<int16_t>(animator+6)};
    if(perched_bird(type) && !(word(work+0x58)&0x2000)) {
        if(word(work+0x68)!=0x02321c5c || !(word(work+0x194)&0x10)) return {};
        return {entry,int32_t(word(work+16))>>8,int32_t(word(work+20))>>8};
    }
    if((word(work+0x10)>>8)!=word(work+0x188) ||
       (word(work+0x14)>>8)!=word(work+0x18c)) return {};
    if(animator!=work+0x94 && animator!=work+0xdc) return {};
    // The inactive copy is keyed to the authored object, independent of
    // whichever camera and engine submitted the cell while it was active.
    const int baseX=int(word(work+0x188)),baseY=int(word(work+0x18c));
    const int x=baseX+cell_read<int8_t>(work+6)-cell_read<int16_t>(animator+4);
    const int y=baseY+cell_read<int8_t>(work+7)-cell_read<int16_t>(animator+6);
    return {entry,x,y};
}

// A spring launch runs synchronously inside its contact callback.
static struct {
    unsigned clock=0,type=0;
    int32_t x=0,y=0;
} springContact, dashContact;

static void trace_dash_panel(unsigned pc,const uint32_t* r) {
    const unsigned clock=cell_read<uint32_t>(guest::usaRev0.stageTimer.address);
    if(!clock || cell_read<uint8_t>(guest::usaRev0.stageSelection.address)!=0) return;
    auto word=cell_read<uint32_t>;
    if(pc==0x02307adc) {
        const unsigned type=cell_read<uint16_t>(r[0]+2);
        if(is_dash_panel(type))
            fprintf(stderr,"dash event create %u %u %d %d\n",clock,type,int32_t(r[1]),int32_t(r[2]));
    } else if(pc==0x023078f4) {
        dashContact={};
        const uint32_t object=word(r[0]+0x18);
        if(object && word(r[1]+0x18)==word(guest::usaRev0.playerWork.address)) {
            const unsigned type=cell_read<uint16_t>(word(object+0x1e0)+2);
            if(is_dash_panel(type))
                dashContact={clock,type,int32_t(word(object+0x10)),int32_t(word(object+0x14))};
        }
    } else if(dashContact.clock==clock && r[0]==word(guest::usaRev0.playerWork.address)) {
        fprintf(stderr,"dash event boost %u %u %d %d %d %d\n",clock,dashContact.type,
                dashContact.x,dashContact.y,int32_t(r[1]),int32_t(r[2]));
        dashContact={};
    }
}

static void capture_player_projection(const uint32_t* r) {
    if(!world_request && !margins::tracePlayer()) return;
    constexpr uint32_t camera=guest::usaRev0.stageCamera.address;
    const auto player=cell_read<uint32_t>(guest::usaRev0.playerWork.address);
    if(!player || cell_read<uint32_t>(r[13])!=player ||
       r[0]!=cell_read<uint32_t>(player+16) || r[1]!=cell_read<uint32_t>(player+20)) return;
    const auto drawFlags=cell_read<uint16_t>(player+0x5c);
    const auto objectFlags=cell_read<uint32_t>(0x022c4ef0);
    // Match the ordinary stage projection. Special camera transforms keep
    // their existing native composition instead of using a guessed anchor.
    if((drawFlags&0x2080) || !(objectFlags&4) || ((objectFlags&0x100) && r[2]) ||
       cell_read<uint32_t>(0x0207cf80)!=0x01000100) return;
    auto& pose=margins::submittedPlayer;
    pose.valid=true;
    pose.clock=cell_read<uint32_t>(guest::usaRev0.stageTimer.address);
    const bool integerOrigin=!r[2] && margins::integerStageCamera(cell_read<uint8_t>(guest::usaRev0.stageSelection.address));
    for(int axis=0;axis<2;++axis) {
        const int view=cell_read<int32_t>(camera+4+4*axis)+
            cell_read<int16_t>(camera+0x14+2*axis)+256*cell_read<int16_t>(camera+0x18+2*axis);
        // StageObj_Draw3DEx adds shake after converting screen Y to -Y.
        // The 2D OBJ path above uses positive screen Y on both axes.
        const int shake=drawFlags&0x4000 ?
            0 : (axis?-1:1)*cell_read<int8_t>(0x022c4eec+axis);
        pose.camera[axis]=view>>8;
        pose.position[axis]=int32_t(r[axis]);
        const int local=integerOrigin ?
            (pose.position[axis]>>8)-(view>>8) : (pose.position[axis]-view)>>8;
        pose.origin[axis]=(pose.position[axis]>>8)-local-shake;
        pose.screen[axis]=local+shake+cell_read<int8_t>(player+6+axis);
    }
}

static void collect_cell(unsigned pc,const uint32_t* r) {
    if(pc==0x0235bf00) {
        // Only the position-based unload branch reaches this store. A pickup
        // or a ring reaching the end of its timer leaves no exit sprite.
        if(!world_request) return;
        const auto work=cell_read<uint32_t>(cell_read<uint32_t>(0x0236ac80)+16);
        const auto slot=r[9],offset=slot-(work+0x1a0);
        if(!work || offset>=64*28 || offset%28) return;
        const auto flags=cell_read<uint16_t>(slot+18);
        if(!(flags&0x1000)) return;
        scatterExits[offset/28]={work,cell_read<uint32_t>(guest::usaRev0.stageTimer.address),
            cell_read<int32_t>(slot),cell_read<int32_t>(slot+4),
            cell_read<int16_t>(slot+8),cell_read<int16_t>(slot+10),
            cell_read<uint16_t>(slot+16),flags};
        return;
    }
    if(pc==0x0235ab48 || pc==0x0235abb8) {
        // RingManager_DrawRing2D is called after lifetime, pickup and blink
        // checks. Track its two native animators for this draw only.
        scatterAnimator=0;
        scatterSlot=-1;
        if(pc==0x0235ab48 && world_request) {
            const auto offset=r[1]-(r[0]+0x1a0);
            if(offset<64*28 && offset%28==0 && (cell_read<uint16_t>(r[1]+18)&0x1000)) {
                scatterAnimator=r[0]+0x14;
                scatterSlot=offset/28;
            }
        }
        return;
    }
    if(pc==0x0206a0ac) {
        if(traceDynamicEdges() && world_request && cell_read<uint8_t>(guest::usaRev0.stageSelection.address)==5) {
            const auto obj=cell_read<uint32_t>(r[13]);
            const auto entry=cell_read<uint32_t>(obj+0x1e0);
            const auto map=cell_read<uint32_t>(0x0236aa9c);
            if(map && entry>=map+4 && entry-map<0x10000 && cell_read<uint16_t>(entry+2)==0xb5)
                fprintf(stderr,"edge-gx %u %u %d %d %d\n",
                    cell_read<uint32_t>(guest::usaRev0.stageTimer.address),entry-map,
                    int32_t(r[0]),int32_t(r[1]),int32_t(r[2]));
        }
        capture_player_projection(r);
        return;
    }
    if(!world_request || pending_cells.size()>=2048) return;
    auto u32=cell_read<uint32_t>;
    auto u16=cell_read<uint16_t>;
    auto s16=cell_read<int16_t>;
    if(pc==0x02307adc || pc==0x023078f4 || pc==0x02307a80) {
        trace_dash_panel(pc,r);
        return;
    }
    if (pc==0x02316ba0 || pc==0x023168a4 || pc==0x02355b20) {
        if (u32(guest::usaRev0.stageTimer.address) && cell_read<uint8_t>(guest::usaRev0.stageSelection.address)==0) {
            const unsigned clock=u32(guest::usaRev0.stageTimer.address);
            if(pc==0x02316ba0)
                fprintf(stderr,"spring event create %u %u %d %d\n",clock,u16(r[0]+2),int32_t(r[1]),int32_t(r[2]));
            else if(pc==0x023168a4) {
                const uint32_t object=u32(r[0]+0x18);
                springContact={};
                if(object && u32(r[1]+0x18)==u32(guest::usaRev0.playerWork.address)) {
                    springContact={clock,u16(u32(object+0x1e0)+2),
                                   int32_t(u32(object+0x10)),int32_t(u32(object+0x14))};
                    fprintf(stderr,"spring event contact %u %u %d %d\n",clock,springContact.type,
                            springContact.x,springContact.y);
                }
            } else if(r[0]==u32(guest::usaRev0.playerWork.address) && springContact.clock==clock) {
                fprintf(stderr,"spring event launch %u %u %d %d %d %d\n",clock,springContact.type,
                        springContact.x,springContact.y,int32_t(r[1]),int32_t(r[2]));
                springContact={};
            }
        }
        return;
    }
    if (pc==0x02343624) {
        // Player_Draw has loaded the current player's work pointer into r5.
        // Only follow the primary player and only in the published world path.
        const uint32_t player=r[5];
        if (player>=0x02000000 && player<=0x023fff00 && player==u32(guest::usaRev0.playerWork.address))
            playerDrawFocus.valid=bus_debug_copy(9,player+16,
                reinterpret_cast<uint8_t*>(playerDrawFocus.position),sizeof(playerDrawFocus.position));
        return;
    }
    const uint32_t sp=r[13],anim=r[10],flags=u32(anim+44);
    const unsigned engine=u32(anim);
    uint32_t edgeTrace=0;
    bool firstSky=false;
    if((traceDynamicEdges() || (trackPlacements && (world_request>>10)==384)) &&
       cell_read<uint8_t>(guest::usaRev0.stageSelection.address)==3) {
        const auto task=u32(0x022b4574),work=u32(task+16);
        const auto entry=u32(work+0x1e0),map=u32(0x0236aa9c);
        if(u32(work+0x70)==0x023180d8 && map && entry>=map+4 && entry-map<0x10000 &&
           cell_read<uint16_t>(entry+2)==0xbd) {
            if(traceDynamicEdges()) {
                edgeTrace=entry-map;
                fprintf(stderr,"edge-obj %u %u %x %x %u %d %d\n",
                    u32(guest::usaRev0.stageTimer.address),entry-map,pc,anim-work,engine,
                    s16(anim+4),s16(anim+6));
            }
            firstSky=entry-map==6748 && cell_read<uint8_t>(0x022c457d)==0;
        }
    }
    if(engine>1 || (flags&0x80000)) return;
    const unsigned priority=(flags>>17)&3,palette=u16(anim+68);
    const int scatter=scatterAnimator && anim==scatterAnimator+engine*0x48 ? scatterSlot : -1;
    if (!spriteOrigin[engine].valid && (priority || palette!=1))
        spriteOrigin[engine]=capture_sprite_origin(engine);
    if(!priority && !engine && cell_read<uint8_t>(anim+0x46)==3) {
        const auto task=u32(0x0236a018);
        if(task>=0x02000000 && task<=0x023fffe0 && u32(task+12)==0x0230d5b8 &&
           u32(task+16)+0x94==anim) return;
    }
    auto decoration=trackPlacements && pc==0x02032e68 ? authored_decoration(anim) : DecorationAnchor{};
    if(trackPlacements && pc==0x020329e8) {
        // The grip switches to affine drawing on attachment. Keep the
        // existing non-affine ownership rules for other object families.
        const auto candidate=authored_decoration(anim);
        if(candidate.entry && u16(candidate.entry+2)==0x7a) decoration=candidate;
    }
    if(decoration.entry && (submittedDecorations.empty() || submittedDecorations.back()!=decoration.entry))
        submittedDecorations.push_back(decoration.entry);
    // Cannon_Draw emits three animator pairs, including the affine barrel.
    // Group by the event entry so the entire last pose retires together.
    uint32_t cannon=0,crane=0;
    const auto zone=trackPlacements?cell_read<uint8_t>(guest::usaRev0.stageSelection.address):0xff;
    if(zone==4) {
        const auto task=u32(0x022b4574);
        if(task>=0x02000000 && task<=0x023fffe0) {
            const auto work=u32(task+16);
            if(work>=0x02000000 && work<=0x023ffe10) {
                const auto draw=u32(work+0x70);
                // The idle pivot trim is drawn by the parent, the cable
                // by ED and the column by EE. All share the parent key.
                if(draw==0x02305914 || draw==0x02305450) crane=u32(work+0x88);
                else if(u32(task+12)==0x022fb9c8) {
                    const auto entry=u32(work+0x1e0);
                    if(entry>=0x02000000 && entry<=0x023ffff4 && u16(entry+2)==0xa8)
                        crane=work;
                }
                // Crane, ED and EE hide spr0 and use spr1 as flat art on
                // the LCD without 3D. Native OAM owns that substitute.
                // Only the separate cable animators extend in world space.
                if(crane && engine==1 && anim==work+0xdc) return;
            }
        }
    }
    if(zone==6) {
        const auto task=u32(0x022b4574);
        if(task>=0x02000000 && task<=0x023fffe0 && u32(task+12)==0x02304768) {
            const auto work=u32(task+16);
            if(work>=0x02000000 && work<=0x023ffcc0 && u32(work+0x70)==0x02304704)
                cannon=u32(work+0x1e0);
        }
    }
    // Glider_Create uses a 2D stand-in on the LCD without 3D. Its
    // clipped upper cells must stay with native OAM while the model
    // continues through the expanded viewport.
    if(zone==5 && engine==1) {
        const auto task=u32(0x022b4574);
        if(task>=0x02000000 && task<=0x023fffe0 && u32(task+12)==0x022fb9c8) {
            const auto work=u32(task+16);
            if(work>=0x02000000 && work<=0x023ffe08 && anim==work+0xdc) {
                const auto entry=u32(work+0x1e0);
                if(entry>=0x02000000 && entry<=0x023ffff4 && u16(entry+2)==0xb5) return;
            }
        }
    }
    // Hand2d supplies a flat stand-in for the LCD without a 3D engine.
    // Its animator is still submitted while the hand rides on the model
    // LCD. Extending that vertically clipped copy draws a second palm.
    const bool handProxy=engine==1 && is_hand_proxy(anim);
    // FixInformation's directional bubble shares the HUD palette, but
    // follows a player in world space. Keep its clipped BAC fragments
    // in the margin pass. The native LCD still owns the overlap.
    bool swingPrompt=false;
    if((pc==0x02032e68 || pc==0x020329e8) && !priority && palette==1 && anim>=0x020000dc && anim<0x023fffb8) {
        const auto work=anim-(engine?0xdc:0x94);
        const auto state=u32(work+0x68);
        // Night Carnival SwingSky and Dead Line Swing both use HUD bank 1.
        const auto owner=u32(work+0x88);
        swingPrompt=(state==0x0232f53c || state==0x0232f6f4) &&
                    owner && owner==u32(guest::usaRev0.playerWork.address);
    }
    // Keep exact OBJ ownership for patrols, including fully native cells.
    // Only a short visual handoff can claim them from the native pass.
    uint32_t enemyEntry=0;
    if(trackPlacements && !decoration.entry) {
        const auto task=u32(0x022b4574);
        if(task>=0x02000000 && task<=0x023fffe0 && u32(task+12)==0x022fb9c8) {
            const auto work=u32(task+16);
            if(work>=0x02000000 && work<=0x023ffe08 && (anim==work+0x94 || anim==work+0xdc)) {
                const auto entry=u32(work+0x1e0);
                if(entry>=0x02000000 && entry<=0x023ffff4 && u16(entry+2)<=18)
                    enemyEntry=entry;
            }
        }
    }
    bool pinned=false;
    if(g_rush_subpixel) {
        const auto task=u32(0x022b4574),player=u32(guest::usaRev0.playerWork.address);
        if(task>=0x02000000 && task<=0x023fffe0 && player) {
            const auto work=u32(task+16);
            if(work>=0x02000000 && work<=0x023ffe08 && u32(work+0x88)==player) {
                const int dx=int(u32(work+16)-u32(player+16)),dy=int(u32(work+20)-u32(player+20));
                pinned=!((dx|dy)&255) && std::abs(dx)<64*256 && std::abs(dy)<64*256;
            }
        }
    }
    unsigned decorationFrameCells=0;
    auto emit=[&](int x,int y,unsigned a,unsigned b,unsigned c,unsigned matrix=0) {
        static constexpr int widths[]={8,16,32,64,16,32,32,64,8,8,16,32};
        static constexpr int heights[]={8,16,32,64,8,8,16,32,16,32,32,64};
        int shape=((a>>14)&3)*4+((b>>14)&3);
        if(shape>=12 || (!priority && (c>>12)==1 && !swingPrompt)) return;
        int scale=(a&768)==768?2:1,w=widths[shape]*scale,h=heights[shape]*scale;
        if(handProxy && (y>=192 || y+h<=0)) return;
        if(pinned && pinnedSprites.size()<128)
            pinnedSprites.push_back({uint8_t(engine),uint16_t((a&0xff00)|(y&255)),uint16_t((b&0xfe00)|(x&511)),uint16_t(c|(priority<<10))});
        // USA DecCloudW_State_Main. Even a cell shaken entirely inside
        // the LCD is needed to complete the scrolling strip in the margins.
        const auto work=anim-0x94-engine*0x48;
        const bool cloud=zone==5 && pc==0x02032e68 && w==64 && h==64 &&
                         u32(work+0x68)==0x023208b0;
        if(!cloud && scatter<0 && !swingPrompt && !cannon && !decoration.entry && !enemyEntry &&
           x>=0 && x+w<=256 && y>=0 && y+h<=192) return;
        if(x < -1024 || x>1024 || y < -768 || y>768) return;
        StageCell cell{x,y,w,h,int(engine),decoration.entry,x+decoration.x,y+decoration.y,decorationFrameCells,decoration.boxIcon,decoration.drawOffsetY};
        if(cloud) {
            cell.cloudX=int32_t(u32(work+0x10))>>8;
            cell.cloudY=(int32_t(u32(work+0x14))>>8)-h;
        }
        cell.enemyEntry=enemyEntry;
        cell.cannon=cannon;
        cell.crane=crane;
        cell.edgeTrace=edgeTrace;
        cell.firstSky=firstSky;
        cell.scatterSlot=scatter;
        cell.pinned=pinned;
        if(swingPrompt) {
            const int origin=matrix?y+h/2:int16_t(u32(sp+20));
            cell.promptDistance=std::abs(origin-96);
        }
        cell.livePart=decoration.livePart;
        if(cell.livePart || !cell.decoration) cell.submission=u32(guest::usaRev0.stageTimer.address);
        cell.order=cell_read<uint8_t>(anim+0x46);
        cell.oam[0]=a&0xff00;
        cell.oam[1]=b&(matrix?0xc000:0xfe00);
        cell.oam[2]=c|(priority<<10);
        if(matrix) for(int i=0;i<4;i++)
            cell.oam[3+i*4]=int32_t(u32(matrix+i*4))>>4;
        pending_cells.push_back(cell);
        // For equal OBJ priority, Mine_Create gives the shackle a lower
        // draw order than the chain link at the same pivot. Keep ties stable.
        if(cell.livePart) {
            for(size_t i=pending_cells.size()-1;i>0;--i) {
                const auto& prior=pending_cells[i-1];
                if(prior.decoration!=cell.decoration || prior.submission!=cell.submission ||
                   prior.order<=cell.order) break;
                std::swap(pending_cells[i-1],pending_cells[i]);
            }
        }
    };
    auto attrs=[&](unsigned tile,unsigned source) {
        return (tile&1023)|((source+(palette<<12))&0xf000);
    };
    if(pc==0x02032e68) {
        // Whole animation, including cells that never reach the per-tile loop.
        const auto frame=r[7],cfg=r[0];
        int count=u16(frame);
        if(count>128 || (u16(frame+16)&3072)==3072) return;
        decorationFrameCells=count;
        const int shift=u16(cfg+0x94);
        if(shift>3) return;
        unsigned tile=(u32(anim+52)-u32(0x02072c70+4*engine))>>(5+shift);
        const bool indexed=u16(frame+2)&1;
        const bool large=u16(r[4]+u32(r[4]+4)+8*u16(anim+8)+8)!=0;
        const int x=u32(sp+16),y=u32(sp+20);
        const unsigned flip=u32(sp+4);
        for(int i=0;i<count;i++) {
            unsigned ptr=frame+16+8*i,a=u16(ptr),b=u16(ptr+2),c=u16(ptr+4);
            unsigned size=(a>>14)*4+(b>>14);
            if(size>=12) break;
            int w=u16(0x02072da0+size*4),h=u16(0x02072da2+size*4);
            int ox=int(b&511)-s16(frame+12),oy=int(a&255)-s16(frame+14);
            emit(x+((flip&4096)?-ox-w:ox),y+((flip&8192)?-oy-h:oy),
                 a|u32(sp),b^flip,attrs(indexed?tile+c:tile,c));
            if(!indexed) tile+=((w*h/64+(1<<shift)-1)>>shift)<<large;
        }
    } else if(pc==0x020329e8) {
        const unsigned src=r[7],c=u16(src+4);
        emit(int32_t(r[5])>>12,int32_t(r[4])>>12,u16(src)|256|u32(sp+4),
             u16(src+2),attrs(r[8]+((u16(r[9]+2)&1)?c:0),c),sp+0x90+16*r[6]);
    } else {
        const bool affine=pc==0x0206b044;
        const unsigned src=r[affine?9:6],shift=u32(sp+(affine?4:0));
        if(shift>4) return;
        unsigned tile=u32(sp+(affine?16:4))+r[affine?6:4]+
            (((u16(src+4)&1023)+u32(sp+(affine?68:56))-1)>>shift);
        emit(r[affine?5:11],r[affine?4:8],(affine?0x4100:0x4000)^u32(sp+(affine?20:8)),
             affine?0:u32(sp+12),attrs(tile,0),affine?sp+176+16*r[7]:0);
    }
}
