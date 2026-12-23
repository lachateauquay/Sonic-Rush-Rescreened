// Android presentation only. Called inline on scanline zero, never by a worker.
// Color words are opaque ARGB. Transparent words address the resolved LCD pair.
#include <climits>
#include "cells.inc"
#include "sprite_pass.hpp"

static objects::Registry objectRegistry;

static bool useObjectRegistry() {
    static const bool enabled=[] {
        auto* file=std::fopen("objects-legacy.on","rb");
        const bool legacy=file!=nullptr;
        if(file) std::fclose(file);
        std::fprintf(stderr,"object renderer %s\n",legacy?"legacy":"registry");
        return !legacy;
    }();
    return enabled;
}

static objects::Task readPlacementTask(objects::Family family,uint32_t address) {
    if(cell_read<uint8_t>(address)!=255) return {};
    if(family==objects::Family::Vine) return {true,false,0};
    const auto work=placement_task(0x51,address);
    if(!work) return {};
    return {true,!(cell_read<uint32_t>(work+0x58)&0x2000),
            (cell_read<int32_t>(work+0x14)>>8)+cell_read<int8_t>(work+7)};
}
#include "pause.hpp"
#include "viewport.hpp"
static StageFraming framing;

// Hold resolved colors rather than tile and palette references. The guest
// is free to reuse OBJ memory as soon as it unloads a decoration.
struct CachedDecorationCell {
    uint32_t entry,seen;
    int x,y,w,h;
    uint8_t priority;
    std::vector<uint32_t> colors;
};
struct OpaqueBounds {
    int left=INT_MAX,top=INT_MAX,right=INT_MIN,bottom=INT_MIN;

    void include(int x,int y) {
        left=std::min(left,x);
        top=std::min(top,y);
        right=std::max(right,x);
        bottom=std::max(bottom,y);
    }

    void include(const CachedDecorationCell& image) {
        for(int y=0;y<image.h;++y) for(int x=0;x<image.w;++x)
            if(image.colors[y*image.w+x]>>31) include(image.x+x,image.y+y);
    }

    bool empty() const { return left==INT_MAX; }
};

static std::vector<CachedDecorationCell> decorationCells;
static std::vector<uint32_t> previewedSprings;
// Keep a destroyed wall out of the margins until it leaves view or respawns.
static std::vector<uint32_t> brokenWalls;
static uint8_t lastCheckpoint=0;
static uint32_t markerStart=0;
static int activatedMarker=-1;
static uint32_t decorationFrame=0,decorationClock=0;
static bool frozenSubmission=false;
static unsigned pauseScanouts=0;
static SpriteOrigin pausedOrigin[2];
static int viewportStage=-1;
static uint32_t readyClock=0;
static bool viewportArtEnabled=true;

struct ViewportPlacement {
    uint8_t image;
    bool object;
    uint16_t x,y;
    uint32_t offset;
    uint16_t frame,passed;
    struct Step { unsigned until; uint16_t frame; };
    std::vector<Step> activation;
    objects::Oscillator motion{};
    bool changingBounds=false;
};

struct ViewportArt {
    uint8_t pauseFont[12][8]{};
    std::vector<CachedDecorationCell> frames;
    std::array<std::vector<ViewportPlacement>,14> placements;
};

static ViewportArt loadViewportArt() {
    ViewportArt art;
    if(auto file=std::fopen("viewport-art.bin","rb")) {
        char signature[4];
        uint32_t count=0;
        bool ok=std::fread(signature,1,4,file)==4 &&
                !std::memcmp(signature,"VP12",4) &&
                std::fread(&count,4,1,file)==1 && count<=1024;
        for(unsigned i=0;ok && i<count;++i) {
            uint8_t header[2];
            int16_t bounds[4]{};
            ok=std::fread(header,1,2,file)==2 && std::fread(bounds,2,4,file)==4 &&
               header[0]<4 && header[1]==0 &&
               bounds[2]>0 && bounds[2]<=256 && bounds[3]>0 && bounds[3]<=256;
            if(i<2 && (bounds[2]!=16 || bounds[3]!=16)) ok=false;
            if(!ok) break;
            auto& cell=art.frames.emplace_back();
            cell.x=bounds[0];
            cell.y=bounds[1];
            cell.w=bounds[2];
            cell.h=bounds[3];
            cell.priority=header[0];
            cell.colors.resize(cell.w*cell.h);
            ok=std::fread(cell.colors.data(),4,cell.colors.size(),file)==cell.colors.size();
        }
        for(auto& placements:art.placements) {
            uint32_t total=0;
            ok=ok && std::fread(&total,4,1,file)==1 && total<=4096;
            for(unsigned i=0;ok && i<total;++i) {
                uint8_t identity[2];
                uint16_t position[2],frame,passed;
                uint32_t offset=0;
                ok=std::fread(identity,1,2,file)==2 && std::fread(position,2,2,file)==2 &&
                   std::fread(&offset,4,1,file)==1 && identity[1]<=1 && offset<0x100000 &&
                   std::fread(&frame,2,1,file)==1 && frame<art.frames.size() &&
                   std::fread(&passed,2,1,file)==1 && passed<art.frames.size();
                if(ok) placements.push_back({identity[0],bool(identity[1]),position[0],position[1],offset,frame,passed,{}});
                if(ok) {
                    if(identity[1] && (is_land(identity[0]) || objects::piston(identity[0]))) {
                        auto& motion=placements.back().motion;
                        ok=std::fread(&motion.cx,2,1,file)==1 && std::fread(&motion.cy,2,1,file)==1 &&
                           std::fread(&motion.rx,1,1,file)==1 && std::fread(&motion.ry,1,1,file)==1 &&
                           std::fread(&motion.phase,1,1,file)==1 && std::fread(&motion.speed,1,1,file)==1 &&
                           motion.speed>0 && motion.speed<=7 && !(motion.rx && motion.ry);
                        if(!ok) break;
                    }
                    const int steps=std::fgetc(file);
                    ok=steps>=0 && steps<=64;
                    unsigned time=0;
                    for(int j=0;ok && j<steps;++j) {
                        const int ticks=std::fgetc(file);
                        ok=ticks>0 && std::fread(&frame,2,1,file)==1 && frame<count;
                        if(ok) {
                            auto& p=placements.back();
                            p.activation.push_back({time+=ticks,frame});
                            p.changingBounds|=scenery::differentBounds(art.frames[p.frame],art.frames[frame]);
                        }
                    }
                }
            }
        }
        if(ok) ok=std::fread(art.pauseFont,1,sizeof art.pauseFont,file)==sizeof art.pauseFont;
        std::fclose(file);
        if(ok) return art;
    }
    fprintf(stderr,"viewport art unavailable\n");
    return {};
}
static const ViewportArt& viewportArt() {
    static const auto art=loadViewportArt();
    return art;
}

struct WorldFrame {
    int width=0,height=0,main=0;
    int worldLeft=0,worldTop=0;
    uint16_t worldExtent[2]{};
    bool pauseHud=false, pauseSprites=false;
    unsigned stageClock=0;
    uint8_t openingAlpha=0, flightWhite=0, fadeBlack=0;
    struct HudPixel { int at; uint32_t color; };
    std::vector<HudPixel> openingPixels;
    bool openingHud=false;
    uint32_t stageDecorationMap=0,stageObjectMap=0;
    bool stableDecorations=false;
    uint8_t nativeSkip[2][128]{};
    struct LivePlacement {
        uint32_t address;
        std::vector<CachedDecorationCell> cells;
    };
    std::vector<LivePlacement> livePlacements;
    // Recycle scratch storage only within its owning scanout buffer. Each
    // cell is reset to transparent before decoding the current OBJ tiles.
    std::vector<std::vector<uint32_t>> scratchColors;
    void allocateColors(std::vector<uint32_t>& colors,size_t size) {
        if(!scratchColors.empty()) {
            colors.swap(scratchColors.back());
            scratchColors.pop_back();
        }
        if(margins::measuring) {
            margins::Timer timer{margins::costs.allocate};
            margins::costs.buffers+=colors.capacity()<size;
            margins::costs.decoded+=size;
            colors.assign(size,0);
        } else colors.assign(size,0);
    }
    inline static std::vector<std::vector<CachedDecorationCell>> spriteCache;
    inline static objects::SharedCycle falls[2];
    inline static std::array<int,4> sceneryOffsets;

    // DecShared_Create selects one parent per slot within the act. Once seeded,
    // keep its phase through camera exits and task recreation.
    unsigned sceneryTime(const ViewportPlacement& p) const {
        const unsigned period=p.activation.back().until;
        int slot=-1;
        if(p.image>=0x4a && p.image<=0x4c) slot=p.image-0x4a; // sand
        if(p.image==0x95) slot=0; // pillar
        if(p.image==0x53 || p.image==0xe7) slot=3; // water or laser
        if(slot<0) return stageClock%period;
        auto& offset=sceneryOffsets[slot];
        if(offset<0) {
            const unsigned native=sharedTime(slot);
            offset=native<period ? (native+period-stageClock%period)%period : 0;
        }
        return (stageClock+offset)%period;
    }

    // USA ov000 DecShared_Create. Slot 1 drives the vertical sheets and
    // slot 3 drives both slopes. The parent advances in sixteenths of a tick.
    static unsigned sharedTime(unsigned slot) {
        auto word=cell_read<uint32_t>;
        const auto task=word(0x0236a660+4*slot);
        if(task<0x02000000 || task>0x023fffe0 || word(task+12)!=0x02322d14) return ~0u;
        const auto work=word(task+16);
        if(work<0x02000000 || work>0x023ffe60 || word(work+8)!=slot ||
           word(work+0x68)!=0x02322d44) return ~0u;
        return cell_read<uint16_t>(work+0x94+0x0e)>>4;
    }
    std::vector<objects::Pose> resolved;
    std::vector<const ViewportPlacement*> submergedObjects, wheelFallbacks;
    objects::SpritePass spritePass;
    bool gliderBank=false;
    int waterRow=INT_MAX;
    bool drawSurface=false;
    CachedDecorationCell surfaceStrip{0,0,0,0,64,8,0,{}};
    // The two display buffers alternate, but the submitted OBJ list advances
    // every frame. Keep just the previous tagged cells for scanout.
    inline static std::vector<StageCell> previousCells;
    inline static std::vector<StageCell> unfinishedParts;
    inline static std::vector<StageCell> pausedCells;
    inline static uint32_t previousEventMap=0;
    // Temporary baseline for A/B replays with objects-legacy.on.
    struct PlatformPose { uint32_t address; int y; bool live,hidden; };
    std::vector<PlatformPose> platforms;
    inline static std::vector<uint32_t> dropped;
    const PlatformPose* platform(uint32_t address) const {
        for(const auto& pose:platforms) if(pose.address==address) return &pose;
        return nullptr;
    }
    // GmkLand keeps the same tile data after gravity takes over. The task
    // remains authoritative even if both LCDs have culled its OBJ cells.
    void trackPlatform(uint32_t address,int y,bool inView) {
        const auto work=cell_read<uint8_t>(address)==255?placement_task(0x51,address):0;
        const bool falling=work && !(cell_read<uint32_t>(work+0x58)&0x2000);
        auto prev=std::find(dropped.begin(),dropped.end(),address);
        const bool wasFalling=prev!=dropped.end();
        if(falling && !wasFalling) dropped.push_back(address);
        if(!falling && wasFalling && (work || !inView)) dropped.erase(prev);
        // Unloading can restore the map byte while the old spawn point is
        // still visible. Wait for a real respawn or a fresh viewport entry.
        if(work) y=(cell_read<int32_t>(work+0x14)>>8)+cell_read<int8_t>(work+7);
        platforms.push_back({address,y,work!=0,!work && wasFalling && inView});
    }
    // A looping sprite can unload on any animation frame. Keep its last
    // resolved colors only while the same pose stays continuously visible.
    struct TrailingPose {
        uint32_t address,seen;
        uint16_t frame;
        std::vector<CachedDecorationCell> cells;
    };
    inline static std::vector<TrailingPose> trailingPoses;
    std::vector<uint32_t> managedPlacements;
    std::vector<uint32_t> traceOwners;
    uint32_t currentPlacement=0;
    // Both scanout buffers consume the same sequence of guest submissions.
    inline static std::vector<CachedDecorationCell> cannonExit;
    struct CraneTip {
        struct Texel { int x,y; uint32_t color; uint8_t layer; };
        uint32_t entry;
        std::vector<Texel> texels;
    };
    inline static std::vector<CraneTip> craneTips;
    std::vector<std::pair<uint32_t,int>> craneSprites;
    // Optional event-local diagnostic. Small tags are non-guest layers,
    // high bit identifies a native engine and OAM slot.
    static unsigned writerOffset() {
        static unsigned offset=[] {
            unsigned id=0;
            if(auto* f=std::fopen("writer.on","r")) {
                if(std::fscanf(f,"%u",&id)!=1 || id>=0x100000) id=0;
                std::fclose(f);
            }
            return id;
        }();
        return offset;
    }
    struct Writer {
        uint32_t address=0;
        int x=0,y=0,w=0,h=0,source=0;
        unsigned submitted=0,prior=0,slots=0,oldSlots=0,skipped=0,painted=0;
    } writer;


    void inspectWriter(const LineJob& job) {
        const auto address=stageObjectMap+writerOffset();
        auto& w=writer;
        const auto& cat=viewportArt().placements[viewportStage];
        for(unsigned i=0;i<resolved.size();++i) {
            if(resolved[i].address!=address || !cat[i].object) continue;
            const auto& p=resolved[i];
            const auto& f=viewportArt().frames[p.frame];
            w={address,p.x+f.x-worldLeft,p.y+f.y-worldTop,f.w,f.h,int(p.source)};
            break;
        }
        auto inspect=[&](const auto& batch,unsigned& count,unsigned& matches) {
            for(const auto& s:batch) if(s.decoration==address && job.oam[s.engine]) {
                ++count;
                for(int n=0;n<128;n++) {
                    auto obj=job.oam[s.engine]+8*n;
                    if(view16(obj,0)!=(s.oam[0]|(s.y&255)) ||
                       view16(obj,2)!=(s.oam[1]|(s.x&511)) || view16(obj,4)!=s.oam[2]) continue;
                    ++matches;
                    w.skipped+=nativeSkip[s.engine][n];
                }
            }
        };
        inspect(pending_cells,w.submitted,w.slots);
        inspect(previousCells,w.prior,w.oldSlots);
    }

    void reportWriter() const {
        const auto& w=writer;
        if(!w.address || traceOwners.empty()) return;
        unsigned host=0,native=0,other=0,poly=0,hud=0;
        int slot=-1;
        for(int y=std::max(0,w.y);y<std::min(height,w.y+w.h);++y)
        for(int x=std::max(0,w.x);x<std::min(width,w.x+w.w);++x) {
            const auto id=traceOwners[y*width+x];
            if(id==w.address) ++host;
            else if(id>>31) { ++native; slot=id&255; }
            else if(id==3) ++poly;
            else if(id==4) ++hud;
            else if(id) ++other;
        }
        fprintf(stderr,"writer %u %u %d %u %u %u %u %u %u %u %u %d %u %u %u\n",
            stageClock,writerOffset(),w.source,w.submitted,w.prior,w.slots,w.oldSlots,
            w.skipped,w.painted,host,native,slot,other,poly,hud);
    }
    int dx[2]{},dy[2]{}; // indexed by graphics engine
    int projectionX=0,projectionY=0;
    int modelX=0,modelY=0;
    bool projected3D=false, cartRide=false;
    uint8_t engineByRow[2][192]{};
    uint8_t mask[2][192][256]{};
    uint32_t pixels[WorldViewport::maxWidth*WorldViewport::maxHeight]{};
    uint8_t layers[WorldViewport::maxWidth*WorldViewport::maxHeight]{}; // priority in high bits, BLDCNT target below

    template<class T> static bool read(uint32_t address,T& value) {
        return address>=0x02000000 && address<=0x02400000-sizeof(T) &&
            bus_debug_copy(9,address,reinterpret_cast<uint8_t*>(&value),sizeof(T));
    }

    // The arena normally crops the status LCD down to the boss gauge.
    // Keep only the submitted label cells, with their own engine's tiles.
    struct DemoLabel {
        uint8_t cells[128*8];
        int engine=0,count=0;
    } labels[2];
    bool bossDemo=false;
    void prepareBossDemo(const LineJob& job) {
        bossDemo=false;
        if(cell_read<uint32_t>(0x022c4570)!=3 || cell_read<uint8_t>(0x022c457d)!=2) return;
        std::memset(nativeSkip,0,sizeof(nativeSkip));
        anchorDemo(job);
        for(auto& label:labels) label.count=0;
        for(int e=0;e<2;++e) for(int n=0;n<128;++n) {
            auto& tag=nativeSkip[e][n];
            if(tag!=6 && tag!=7) continue;
            auto& label=labels[tag-6];
            if(label.count && label.engine!=e) continue;
            label.engine=e;
            std::memcpy(label.cells+8*label.count++,job.oam[e]+8*n,8);
            tag=8; // suppress the copy inside the original gauge crop
            bossDemo=true;
        }
    }
    bool demoRow(const LineJob& job,Pixel* row) const {
        const auto& label=labels[job.y>=96];
        const int e=label.engine;
        const int y=job.y+(job.y<96?48:-48);
        if(!label.count || !job.palette[e] || !job.vram[e]) return false;
        render_obj_line(job.unit[e],e,y,row,256,label.cells,job.palette[e],*job.vram[e],
                        nullptr,false,-1,0,256,label.count);
        return true;
    }
    void begin(const LineJob& job,int requested) {
        prepareBossDemo(job);
        margins::active=false;
        margins::Timer timer{margins::scene};
        width=0;
        struct Reset {
            ~Reset() {
                pending_cells.clear();
                if(!unfinishedParts.empty()) pending_cells.swap(unfinishedParts);
                submittedDecorations.clear();
                spriteOrigin[0]=spriteOrigin[1]={};
                playerDrawFocus={};
            }
        } reset;
        constexpr uint32_t camera=0x0236aad8;
        uint32_t maps[3],player;
        int32_t focus[2],pos[2][2];
        int8_t shake[2];
        uint16_t extent[2],dims[2][2];
        uint8_t zone,act;
        margins::returningVine=false;
        const auto viewport=WorldViewport::decode(requested);
        if(!viewport.width) {
            frozenSubmission=false;
            pauseScanouts=0;
            previousCells.clear();
            heldGripEntry=heldRopeEntry=0;
            objectRegistry.reset();
            framing.reset();
            decorationCells.clear();
            craneTips.clear();
            cannonExit.clear();
            trackPlacements=false;
            return;
        }
        if(!read(0x022c457c,zone) || !read(0x022c457d,act) || act>=2 ||
           !read(camera+0x130,maps) || !read(camera+0x10e,extent) ||
           !read(0x0236ac60,player) || !read(player+16,focus) ||
           !read(0x022c4eec,shake) || !read(camera+4,pos[0]) || !read(camera+0x68,pos[1])) return;
        const Unit& u=job.unit[0];
        if(!job.vram[0]) return;
        if(bg_kind(u,1)!=BgKind::Text || bg_kind(u,2)!=BgKind::Extended) return;
        for(int p=0;p<2;p++)
            if(!read(maps[p+1],dims[p]) || !dims[p][0] || dims[p][0]>1024 ||
               !dims[p][1] || dims[p][1]>1024) return;

        if(!job.engine_active[0] || !job.engine_active[1]) return;
        const int stage=zone*2+act;
        trackPlacements=zone<7 && (viewportArtEnabled || zone==0);
        uint32_t clock=0;
        if(!read(0x022c4580,clock) || !trackPlacements || stage!=viewportStage ||
           clock<decorationClock) {
            decorationCells.clear();
            previewedSprings.clear();
            brokenWalls.clear();
            previousCells.clear();
            heldGripEntry=heldRopeEntry=0;
            objectRegistry.reset();
            dropped.clear();
            trailingPoses.clear();
            craneTips.clear();
            cannonExit.clear();
            lastCheckpoint=cell_read<uint8_t>(0x022c45a5);
            activatedMarker=-1;
        }
        const auto checkpoint=cell_read<uint8_t>(0x022c45a5);
        if(checkpoint!=lastCheckpoint) {
            activatedMarker=checkpoint>lastCheckpoint?int(checkpoint):-1;
            markerStart=clock;
            lastCheckpoint=checkpoint;
        }
        if(stage!=viewportStage || clock<decorationClock) pauseScanouts=0;
        const bool resumeSubmission=frozenSubmission && clock==decorationClock && stage==viewportStage;
        decorationClock=clock;
        stageClock=clock;
        // Checkpoints restore elapsed time. Only the camera and zoom use
        // time since Ready. Keep the simulation and animation clocks intact.
        const auto reveal=clock>=readyClock?clock-readyClock:clock;
        const auto opening=viewport.opening(reveal);
        width=opening.width;
        height=opening.height;
        openingAlpha=0;
        flightWhite=(stage==10 || u.master_bright==job.unit[1].master_bright) &&
                    (u.master_bright>>14)==1 ?
            std::min(16,int(u.master_bright&31)):0;
        // Both engines fade out together on death. A single LCD can
        // independently dim during other effects, so require agreement.
        fadeBlack=(u.master_bright>>14)==2 && u.master_bright==job.unit[1].master_bright ?
            std::min(16,int(u.master_bright&31)):0;
        stageDecorationMap=0;
        stageObjectMap=0;
        if(trackPlacements) {
            read(0x0236aaa4,stageDecorationMap);
            read(0x0236aa9c,stageObjectMap);
        }
        drawSurface=false;
        stableDecorations=trackPlacements && viewportArtEnabled && (stageDecorationMap || stageObjectMap);
        std::memset(nativeSkip,0,sizeof(nativeSkip));
        openingPixels.clear();
        // Go! can remain submitted after the white overlay ends.
        // The restored checkpoint timer can already be minutes into the
        // act. Identify the reveal from the display state on either life.
        openingHud=stableDecorations && (clock<90 || u.bldcnt==0x3e41) && captureOpeningHud(job);
        writer={};
        for(auto& batch:livePlacements) for(auto& cell:batch.cells)
            if(scratchColors.size()<64) scratchColors.push_back(std::move(cell.colors));
        livePlacements.clear();
        resolved.clear();
        submergedObjects.clear();
        wheelFallbacks.clear();
        craneSprites.clear();
        if(!stableDecorations) {
            heldGripEntry=heldRopeEntry=0;
            objectRegistry.reset();
        }
        platforms.clear();
        managedPlacements.clear();
        if(traceFile() || colorFile() || sweepFile()) traceOwners.assign(width*height,0);
        viewportStage=stage;
        ++decorationFrame;
        pauseHud=stage_pause_active();
        // PauseMenu_Main draws once more before destroying its task. Its
        // OAM can survive two scanouts. Only keep the sprite anchor, never
        // the pause shortcuts, camera freeze or any previously drawn pixels.
        if(pauseHud) pauseScanouts=2;
        pauseSprites=pauseHud || pauseScanouts!=0;
        if(!pauseHud && pauseScanouts) --pauseScanouts;
        // Resume can move the guest camera before the paused OAM is
        // replaced. Keep the original world origin until the tick changes.
        // Reapply the current framing so paused zoom still works.
        frozenSubmission=pauseHud || resumeSubmission;
        main=job.screen[0];
        std::memset(mask,0,sizeof(mask));
        std::memset(engineByRow[main],0,192);
        std::memset(engineByRow[1-main],1,192);
        // The player can advance again before scanout. Frame the position
        // submitted for this image so reversals do not pull the view ahead.
        const auto& pose=margins::visiblePlayer;
        projected3D=pose.valid && (u.dispcnt&0x108u)==0x108u;
        const int32_t* drawnFocus=projected3D ? pose.position :
                                  playerDrawFocus.valid ? playerDrawFocus.position : focus;
        const int playerX=drawnFocus[0]>>8,playerY=drawnFocus[1]>>8;
        const int nativeLeft=projected3D ? pose.origin[0] :
                             spriteOrigin[0].valid ? spriteOrigin[0].x : (pos[0][0]>>8);
        const int nativeTop=projected3D ? pose.origin[1] :
                            spriteOrigin[0].valid ? spriteOrigin[0].y : (pos[0][1]>>8);
        int top=framing.origin(height,extent[1],zone,act,playerX,playerY,
                                     main,playerY-nativeTop);
        int left=playerX-width/2;
        // The silhouette finishes in the original LCD's coordinate space.
        // Match the displayed origin before handing control to framing.
        if(reveal<20) {
            left+=(nativeLeft-(width-256)/2-left)*int(20-reveal)/20;
            top+=(nativeTop-(height-192)/2-top)*int(20-reveal)/20;
        }
        const auto owner=cell_read<uint32_t>(player+0x3e8);
        const auto entry=owner?cell_read<uint32_t>(owner+0x1e0):0;
        const bool swinging=stageObjectMap && entry>=stageObjectMap &&
            entry-stageObjectMap<0x100000 && cell_read<uint16_t>(entry+2)==0x7a;
        // USA GmkTable_State_Main. Follow the submitted camera, since the
        // rider can jump and move independently of the deck on inclines.
        cartRide=owner>=0x02000000 && owner<0x023fff94 &&
                 cell_read<uint32_t>(owner+0x68)==0x02319c34;
        const int cameraX=cartRide && projected3D ? pose.camera[0] : nativeLeft;
        const int cameraY=cartRide && projected3D ? pose.camera[1] : nativeTop;
        framing.ride(swinging || cartRide,cameraX-(width-256)/2,cameraY-(height-192)/2,left,top);
        left=std::clamp(left,0,std::max(0,extent[0]-width));
        top=std::clamp(top,0,std::max(0,extent[1]-height));
        // USA Player_Action_ReachGoal stores the goal task on the player.
        // Other clear sequences (including bosses) must not trigger this pan.
        const bool cleared=(cell_read<uint32_t>(player+0x32c)&0x200000)!=0;
        const bool ring=cleared && entry>=0x02000000 && entry<=0x023ffff4 &&
                        cell_read<uint16_t>(entry+2)==0x71;
        const int goalX=ring?cell_read<int32_t>(owner+0x10)>>8:0;
        const int goalY=ring?cell_read<int32_t>(owner+0x14)>>8:0;
        framing.track(clock,width,height,reveal<20 || cleared || pauseHud || framing.rideWeight,left,top);
        framing.finish(cleared,ring,goalX,goalY,width,height,left,top);
        worldLeft=left;
        worldTop=top;
        worldExtent[0]=extent[0];
        worldExtent[1]=extent[1];
        static unsigned samples, capturedFocus, movedFocus;
        capturedFocus+=playerDrawFocus.valid;
        movedFocus+=playerDrawFocus.valid && (playerX!=(focus[0]>>8) || playerY!=(focus[1]>>8));
        if(++samples%120==0) {
            fprintf(stderr,"framing mode=%d lcd=%d row=%d bias=%d override=%d draw_focus=%u moved_focus=%u\n",
                    framing.mode,main,playerY-top,framing.bias,int(framing.overridden),capturedFocus,movedFocus);
            capturedFocus=movedFocus=0;
        }
        for(int e=0;e<2;e++) {
            auto drawn=spriteOrigin[e];
            if(!drawn.valid) drawn={true,(pos[e][0]>>8)-shake[0],(pos[e][1]>>8)-shake[1]};
            if(resumeSubmission) drawn=pausedOrigin[e];
            else if(pauseHud) pausedOrigin[e]=drawn;
            // Reproject both the resolved OAM and its offscreen cells from
            // the camera that produced them onto the current world view.
            dx[e]=drawn.x-left;
            dy[e]=drawn.y-top;
        }

        projectionX=projected3D ? cameraX-worldLeft : dx[0];
        projectionY=projected3D ? cameraY-worldTop : dy[0];
        modelX=pose.screen[0]+projectionX;
        modelY=pose.screen[1]+projectionY;
        if(margins::tracePlayer() && margins::visiblePlayer.valid) {
            const auto& p=margins::visiblePlayer;
            fprintf(stderr,"motion world %u %u %d %d %d %d %d %d %d %d %d %d %d\n",
                    stageClock,p.clock,playerX,playerY,worldLeft,worldTop,dx[0],dy[0],
                    p.origin[0]-worldLeft,p.origin[1]-worldTop,main,projectionX,projectionY);
        }
        const auto& vram=*job.vram[0];
        // ZoneFx_Zone2_BuildPalettes keeps normal and tinted copies in
        // gZoneFxWork. The physical LCD DMA state at line zero does not
        // describe the rows above and below the expanded camera's surface.
        uint16_t terrain[2][256],sky[2][256];
        waterRow=zone==1?int(cell_read<uint16_t>(0x0236ab3a))-worldTop:INT_MAX;
        const auto fx=zone==1?cell_read<uint32_t>(0x0236ac18):0u;
        const bool split=fx>=0x02000000 && fx<=0x023ff6b0 &&
            read(fx+0xac,terrain) && read(fx+0x4ac,sky);
        if(split) for(auto& palette:sky)
            std::memcpy(palette+240,job.palette[0]+480,32);
        const auto lut=rgb32_lut();
        // Like Trilogy, travel from the top to the bottom of a single
        // backdrop as the player traverses the level vertically. Wrapping
        // this axis would put the sky underneath the forest.
        std::fill_n(layers,width*height,((u.bgcnt[1]&3)<<5)|2);
        // Both USA Altitude Limit BBGs reserve rows 30..39 between the
        // two cloud layers. Scroll through the artwork, excluding the gap.
        const bool cloudSky=zone==5 && (u.bgcnt[1]&0x8000);
        constexpr int gap=80, overlap=16, join=240-overlap;
        const int sourceHeight=cloudSky?512-gap-overlap:((u.bgcnt[1]&0x8000)?512:256);
        const int visible=std::min(sourceHeight,height);
        const int skyTop=top*(sourceHeight-visible)/std::max(1,extent[1]-height);
        // Keep the same parallax sample beneath a translucent OBJ when
        // the surface changes width. At native width this is left/8.
        const int overscan=width/2-128;
        const int skyX=(left+overscan)/8-overscan-int(u.bgx[1]);
        // Dead Line's 256 columns are half of one planet. Pan across the
        // available crop over the stage, then scale once with nearest samples
        // on wider displays. Never wrap the horizon into a second planet.
        uint8_t skyColumn[WorldViewport::maxWidth];
        if(cloudSky) {
            for(int x=0;x<width;++x) skyColumn[x]=uint8_t((2*x+1)*128/width);
        } else if(zone==6) {
            const int span=std::min(width,512);
            const int travel=std::max(1,extent[0]-width);
            const int start=std::clamp(left,0,travel)*(512-span)/travel;
            for(int x=0;x<width;++x) {
                const int column=start+(2*x+1)*span/(2*width);
                skyColumn[x]=uint8_t(std::min(column,511-column));
            }
        }
        for(int y=0;y<height;y++) {
            const auto pal=split?reinterpret_cast<const uint8_t*>(sky[y>=waterRow]):job.palette[0];
            const int rowY=skyTop+y*visible/height;
            const int sourceY=cloudSky && rowY>=240?rowY+gap+overlap:rowY;
            // Both Dead Line maps contain half a planet above tile row 23.
            // Use the absolute artwork row, independent of LCD scroll. The
            // machinery below already tiles seamlessly without reflection.
            if(zone==1 || (zone==6 && sourceY<184)) {
                // Only the Water Palace coastline repeats horizontally.
                BgLine strip;
                decode_text_line(u,0,1,sourceY-int(u.bgy[1]),pal,vram,strip,-int(u.bgx[1]),256);
                const int origin=skyX+int(u.bgx[1]);
                for(int x=0;x<width;++x) {
                    const int column=(origin+x)&511;
                    const auto c=strip.color[zone==6?skyColumn[x]:std::min(column,511-column)];
                    pixels[y*width+x]=lut[(c?c:view16(pal,0))&32767];
                }
                continue;
            }
            // The cloud strip wraps at 256. Sample exactly one period
            // around the same camera center and blend before expanding.
            for(int x=0;x<width;x+=256) {
                BgLine row;
                const int count=cloudSky?256:std::min(256,width-x);
                const int offset=cloudSky?skyX+overscan:x+skyX;
                decode_text_line(u,0,1,sourceY-int(u.bgy[1]),
                                 pal,vram,row,offset,count);
                auto decode=[&](const BgLine& line,int i) {
                    return lut[(line.color[i]?line.color[i]:view16(pal,0))&32767];
                };
                uint32_t strip[256];
                auto* dst=cloudSky?strip:pixels+y*width+x;
                if(cloudSky && rowY>=join && rowY<240) {
                    // The two authored edges have different cloud contours.
                    // Overlap two tile rows on the same logical pixel grid.
                    BgLine lower;
                    decode_text_line(u,0,1,rowY+gap+overlap-int(u.bgy[1]),
                                     pal,vram,lower,offset,count);
                    const unsigned alpha=2*(rowY-join);
                    for(int i=0;i<count;++i)
                        dst[i]=to_rgb32(blend5(world_rgb6(decode(lower,i)),
                                               world_rgb6(decode(row,i)),alpha));
                } else {
                    for(int i=0;i<count;++i) dst[i]=decode(row,i);
                }
                if(cloudSky) {
                    for(int i=0;i<width;++i)
                        pixels[y*width+i]=strip[skyColumn[i]];
                    break;
                }
            }
        }
        // Resolve complete stage metatiles, including those outside the DS
        // tile streaming window. Only the visible rectangle is visited.
        // USA Altitude Limit BG2 uses a solid filler tile both as sky
        // padding and as the interior of the Act 1 diagonal cloud bank.
        // Keep the bank intact behind flight geometry. Limit the special
        // priority to its world columns, independent of the camera width.
        const bool altitudePlane=zone==5 && u.bgcnt[2]==0x8010;
        uint32_t action=0;
        gliderBank=altitudePlane && act==0 && read(player+0x68,action) &&
            (action==0x0234ee38 || action==0x0234ec78);
        const int back=(u.bgcnt[2]&3)>(u.bgcnt[3]&3)?2:3;
        for(int bg:{back,5-back}) {
            if(!(u.dispcnt&(0x100u<<bg))) continue;
            const auto [cols,rows]=dims[bg-2];
            const uint32_t base=((u.bgcnt[bg]&60u)<<12)+((u.dispcnt&0x07000000u)>>8);
            uint32_t colors[4096]{};
            const auto pal=job.palette[0];
            const int right=framing.goalFrame?left+width:std::min(left+width,cols*64);
            const int bottom=framing.goalFrame?top+height:std::min(top+height,rows*64);
            for(int by=top/64;by*64<bottom;by++) {
                // Some finishes have less than half a viewport of authored
                // terrain to the right. Continue the final repeating metatiles
                // without extending the object map or reading into another row.
                const int row=std::min(by,int(rows)-1);
                const auto address=maps[bg-1]+4+2*row*cols;
                int period=1;
                if(right>cols*64 && cols>=10) {
                    uint16_t tail[10];
                    if(read(address+2*(cols-10),tail))
                        for(int n=1;n<=8;++n)
                            if(tail[8-n]==tail[8] && tail[9-n]==tail[9]) { period=n; break; }
                }
                for(int bx=left/64;bx*64<right;bx++) {
                    const int column=bx<cols?bx:cols-period+(bx-cols)%period;
                    const bool bank=bg==2 && gliderBank && bx>=11456/64 && bx<12672/64;
                    const int priority=bank?2:(u.bgcnt[bg]&3);
                    uint16_t id,block[64];
                    if(!read(address+2*column,id) ||
                       !read(maps[0]+128*id,block)) continue;
                    for(int i=0;i<64;i++) {
                        const int x=bx*64+8*(i%8)-left,y=by*64+8*(i/8)-top;
                        if(x<=-8 || x>=width || y<=-8 || y>=height) continue;
                        const int tile=block[i];
                        for(int r=std::max(0,-y);r<8 && y+r<height;r++) {
                            auto data=bg_view64(vram,0,base+64*(tile&1023)+8*((tile&2048)?7-r:r));
                            if(!data) continue;
                            for(int c=std::max(0,-x);c<8 && x+c<width;c++) {
                                uint8_t index=data>>(8*((tile&1024)?7-c:c));
                                if(!index) continue;
                                int key=index+((tile>>12)<<8);
                                uint32_t color;
                                if(split && key<240) {
                                    const auto& palette=(u.dispcnt&0x40000000u)?terrain:sky;
                                    color=lut[palette[y+r>=waterRow][index]&32767];
                                } else {
                                    auto& cached=colors[key];
                                    if(!cached) cached=lut[32767&((u.dispcnt&0x40000000u)?
                                        nds_vram_read_bg_extpal(0,bg*8192+2*key,2):view16(pal,2*index))];
                                    color=cached;
                                }
                                if(altitudePlane && bg==2 && !bank && (tile&1023)==0x3e5 &&
                                   index==113 && color==lut[0x7bff]) continue;
                                int at=(y+r)*width+x+c;
                                pixels[at]=color;
                                layers[at]=(priority<<5)|(1<<bg);
                            }
                        }
                    }
                }
            }
        }
        margins::active=true;
        margins::left=-projectionX-32; margins::top=-projectionY-32;
        margins::right=width-projectionX+32; margins::bottom=height-projectionY+32;
        { margins::Timer cost{margins::cells};
          // The LCD's OAM belongs to the completed submission. Match its
          // tick on both sides of the edge, including multipart tasks that
          // are still drawing links when scanline zero interrupts the CPU.
          if(stableDecorations && useObjectRegistry() && stageClock && !pauseHud) {
              auto tail=std::remove_if(pending_cells.begin(),pending_cells.end(),[&](const StageCell& s) {
                  if(s.decoration && !s.livePart) return false;
                  if(s.submission!=stageClock) return stageClock-s.submission!=1;
                  unfinishedParts.push_back(s);
                  return true;
              });
              pending_cells.erase(tail,pending_cells.end());
          }
          // Paused tasks stop submitting cells outside the native LCDs.
          // Keep their draw commands with the frozen OAM, not a screenshot:
          // zoom and framing still reproject them. Queue new submissions
          // above before restoring the final frozen frame on resume.
          if(resumeSubmission) pending_cells=pausedCells;
          else if(pauseHud) pausedCells=pending_cells;
          else pausedCells.clear();
          if(stableDecorations) prepareLivePlacements(job);
          if(stableDecorations && colorFile() && !resolved.empty()) auditNative(job);
          if(colorFile() && writerOffset()) inspectWriter(job);
          previousCells.clear();
          if(!resolved.empty() || (viewportStage/2==1 && colorFile())) {
              for(const auto& s:pending_cells) if(s.decoration || s.enemyEntry)
                  previousCells.push_back(s);
          }
          if(stableDecorations) {
              anchorEnemyRoom(job);
              anchorDemo(job);
          }
          // ItemBox_CreatePart_ov000_0230d5d4 creates a screen-space
          // reward at (128,184). Match the task and its actual OAM tile,
          // leaving the in-world box icon on its original projection.
          const auto task=cell_read<uint32_t>(0x0236a018);
          if(stableDecorations && job.oam[0] && task>=0x02000000 && task<=0x023fffe0 &&
             cell_read<uint32_t>(task+12)==0x0230d5b8) {
              const auto work=cell_read<uint32_t>(task+16);
              if(work>=0x02000000 && work<=0x023ffe00) {
                  const auto anim=work+0x94;
                  const auto tile=(cell_read<uint32_t>(anim+52)-cell_read<uint32_t>(0x02072c70))
                                  >>(5+((job.unit[0].dispcnt>>20)&3));
                  for(int n=0;n<128;++n) {
                      auto* obj=job.oam[0]+8*n;
                      const auto a=view16(obj,0),b=view16(obj,2),c=view16(obj,4);
                      // Shake offsets the HUD sprite by a few pixels.
                      if((c&4095)!=tile || (a&0xc300) || (b&0xc000)!=0x4000 ||
                         std::abs(int(b&511)-120)>8) continue;
                      nativeSkip[0][n]=2;
                      if(colorFile()) fprintf(stderr,"reward %u %d %d %d\n",stageClock,b&511,a&255,c&1023);
                  }
              }
          }
          extend(job);
          paintTrailingDecorations(job);
          if(stableDecorations) {
              paintMapRings(job);
              if(drawSurface) paintWaterSurface(job);
          }
        }
        { margins::Timer cost{margins::blend}; paint3D(job); }
    }

    // EnemyRoomHud_Create gives the label and both digits one OBJ allocation.
    // Keep their native animation relative to the centre of the visible grid,
    // independent of which LCD contains the player or how far it has scrolled.
    void anchorEnemyRoom(const LineJob& job) {
        const auto task=cell_read<uint32_t>(0x0236a988);
        if(task<0x02000000 || task>0x023fffe0 || cell_read<uint32_t>(task+12)!=0x0232d5e4) return;
        const auto work=cell_read<uint32_t>(task+16);
        if(work<0x02000000 || work>0x023ffd80 || cell_read<uint32_t>(work+0x70)!=0x0232d4c8) return;
        for(int e=0;e<2;e++) {
            if(!job.oam[e]) continue;
            const auto anim=work+0x94+e*0x48;
            const auto start=cell_read<uint32_t>(anim+52)-cell_read<uint32_t>(0x02072c70+4*e);
            const unsigned shift=5+((job.unit[e].dispcnt>>20)&3);
            const auto palette=cell_read<uint16_t>(anim+68);
            for(int n=0;n<128;n++) {
                const auto c=view16(job.oam[e]+8*n,4);
                if((c&0xc00) || (c>>12)!=palette) continue;
                // The tens and units animators start at +0x280 and +0x380.
                if(((c&1023u)<<shift)-start<0x480u) nativeSkip[e][n]=4;
            }
        }
    }

    // DemoPlay_Main alternates the engines used by its two DS animators.
    // Match their actual OBJ allocations on either LCD, only while submitted.
    void anchorDemo(const LineJob& job) {
        if(cell_read<uint32_t>(0x022c4570)!=3) return;
        for(unsigned i=0;i<256;++i) {
            const auto task=0x022b49a8u+i*28;
            if(cell_read<uint32_t>(task+8)!=0x02048898 ||
               cell_read<uint32_t>(task+12)!=0x02048ad4 ||
               (cell_read<uint32_t>(task+20)&1)) continue;
            const auto work=cell_read<uint32_t>(task+16);
            if(work<0x02000000 || work>0x023ffefc) continue;
            for(int e=0;e<2;e++) {
                if(!job.oam[e]) continue;
                const auto base=cell_read<uint32_t>(0x02072c70+4*e);
                const unsigned shift=5+((job.unit[e].dispcnt>>20)&3);
                for(int label=0;label<2;++label) {
                    const auto anim=work+12+label*0x7c;
                    const auto start=cell_read<uint32_t>(anim+0x5c+4*e)-base;
                    if(start>=0x40000) continue;
                    const auto palette=cell_read<uint16_t>(anim+0x74+2*e);
                    for(int n=0;n<128;n++) {
                        const auto obj=job.oam[e]+8*n;
                        const auto c=view16(obj,4);
                        if((c&0xc00) || (c>>12)!=palette || (view16(obj,0)&0x300)) continue;
                        if(((c&1023u)<<shift)-start<(label?0xc00u:0x600u))
                            nativeSkip[e][n]=6+label;
                    }
                }
            }
            return;
        }
    }

    // StageTitleCard_InitSprites allocates animation 0x18 dynamically.
    // Only the exact main-LCD Go! cell should follow the HUD.
    bool titleGo(const LineJob& job,unsigned a,unsigned b,unsigned c) {
        if(a!=0x4026 || b!=0xc060 || (c&0xc00)) return false;
        const auto card=cell_read<uint32_t>(0x022c4d98);
        if(card<0x02000000 || card>0x023ff730) return false;
        const auto anim=card+0x424;
        const auto base=cell_read<uint32_t>(0x02072c70);
        const unsigned shift=5+((job.unit[0].dispcnt>>20)&3);
        return base && cell_read<uint16_t>(anim+0x44)==(c>>12) &&
               cell_read<uint32_t>(anim+0x34)-base==((c&1023u)<<shift);
    }

    // On the USA Go! transition the HUD temporarily uses OBJ priority 2.
    // Extract those sprites before the white polygon blends over them, then
    // apply the same fade at their final HUD anchors, once per presentation.
    bool captureOpeningHud(const LineJob& job) {
        if(!job.oam[0]) return false;
        alignas(4) uint8_t oam[1024];
        std::memcpy(oam,job.oam[0],sizeof(oam));
        bool found=false;
        for(int engine=0;engine<2;++engine) {
            if(!job.oam[engine]) continue;
            for(int i=0;i<128;++i) {
                const auto* obj=job.oam[engine]+i*8;
                if(!engine && titleGo(job,view16(obj,0),view16(obj,2),view16(obj,4)))
                    nativeSkip[0][i]=3;
                if((view16(obj,4)&0xfc00)==0x1800 && (view16(obj,0)&0x300)!=0x200) {
                    nativeSkip[engine][i]=1;
                    if(!engine) {
                        found=true;
                        oam[i*8+5]&=~12; // normal priority for HUD classification
                    }
                } else if(!engine) oam[i*8+1]=2;
            }
        }
        if(!found) return false;
        const WorldViewport viewport{width,height};
        for(int y=0;y<192;++y) {
            Pixel line[256];
            render_obj_line(job.unit[0],0,y,line,256,oam,job.palette[0],*job.vram[0]);
            for(int x=0;x<256;++x) if(line[x].valid && line[x].hud) {
                openingPixels.push_back({viewport.hudIndex(line[x].hud,x,y),line[x].color});
            }
        }
        return true;
    }

    bool compose3DPixel(const Unit& unit,int x,int y,uint32_t color) {
        const uint8_t alpha=(color>>24)&31;
        if(!alpha || unsigned(x)>=unsigned(width) || unsigned(y)>=unsigned(height)) return false;
        // The raft remains under the enemies even when Sonic jumps off.
        // Test the submitted deck and shadow quads throughout that ride.
        if((cartRide || viewportStage==5) &&
           margins::visibleCart.spill(x-projectionX,y-projectionY,color)) return false;
        const int at=y*width+x;
        const auto layer=layers[at];
        const uint8_t priority=unit.bgcnt[0]&3;
        if(priority>(layer>>5) || (priority==(layer>>5) && (layer&16))) return false;
        Pixel under{};
        under.color=world_rgb6(pixels[at]);
        under.target=layer&31;
        Pixel front{color&0x003f3f3fu,1,0,priority,1,true,alpha};
        pixels[at]=to_rgb32(compose(unit,front,under));
        if(projected3D) layers[at]=(priority<<5)|1;
        if(!traceOwners.empty()) traceOwners[at]=3;
        return true;
    }

    void paint3D(const LineJob& job) {
        for(auto sample:margins::samples) {
            const int x=sample.x+projectionX,y=sample.y+projectionY;
            if(!projected3D && unsigned(x-dx[1])<256 && unsigned(y-dy[1])<192) continue;
            if(compose3DPixel(job.unit[0],x,y,sample.rgba)) ++margins::painted;
        }
    }

    void paintProjectedLine(const LineJob& job) {
        // The USA stage reveal is a white BG0 polygon covering the LCD.
        // Its alpha follows the running silhouette, independently of BG1-3.
        if(!job.y && job.bg0_3d && job.line3d &&
           job.unit[0].bldcnt==0x3e41 && job.line3d[0]==job.line3d[255] &&
           (job.line3d[0]&0x003f3f3f)==0x003f3f3f)
            openingAlpha=(job.line3d[0]>>24)&31;
        if(!projected3D || margins::replacementCenter || !job.bg0_3d || !job.line3d) return;
        const int y=job.y+projectionY;
        if(unsigned(y)>=unsigned(height)) return;
        for(int x=std::max(0,-projectionX);x<std::min(256,width-projectionX);++x) {
            // An opaque guard-band sample has already resolved BG0 at
            // this edge. Do not blend its clipped native outline over it.
            if((x==0 || x==255 || job.y==0 || job.y==191) &&
               (layers[y*width+x+projectionX]&31)==1) continue;
            compose3DPixel(job.unit[0],x+projectionX,y,job.line3d[x]);
        }
    }

    CachedDecorationCell* remember(const StageCell& cell) {
        if(!trackPlacements || !cell.decoration || cell.w>64 || cell.h>64 ||
           is_dash_panel(cell_read<uint16_t>(cell.decoration+2)) ||
           (cell.decoration>=stageObjectMap && cell.decoration-stageObjectMap<0x100000 &&
            interactive_preview(cell_read<uint16_t>(cell.decoration+2)))) return nullptr;
        const int x=cell.decorationX,y=cell.decorationY;
        for(auto& entry:decorationCells) {
            if(entry.entry!=cell.decoration || entry.x!=x || entry.y!=y ||
               entry.w!=cell.w || entry.h!=cell.h) continue;
            // Prefer the first engine when both submit identical cells.
            if(entry.seen==decorationFrame) return nullptr;
            entry.seen=decorationFrame;
            return &entry;
        }
        CachedDecorationCell fresh{cell.decoration,decorationFrame,x,y,cell.w,cell.h,
                                   uint8_t((cell.oam[2]>>10)&3),{}};
        // 256 cells of at most 64x64 RGBA words bound storage to 4 MiB.
        // Keep visited art on reversal and only evict an offscreen cell.
        if(decorationCells.size()<256) {
            decorationCells.push_back(std::move(fresh));
            return &decorationCells.back();
        }
        CachedDecorationCell* oldest=nullptr;
        for(auto& entry:decorationCells) {
            const int px=entry.x-worldLeft,py=entry.y-worldTop;
            if(px+entry.w>0 && px<width && py+entry.h>0 && py<height) continue;
            if(!oldest || entry.seen<oldest->seen) oldest=&entry;
        }
        if(oldest) *oldest=std::move(fresh);
        return oldest;
    }

    static uint32_t underwaterColor(uint32_t color) {
        // ObjDraw_LoadPaletteRow applies (-10,-1,0) to BGR555.
        return color-std::min(20u,color&63u)-std::min(0x200u,color&0x3f00u);
    }

    void extendRaftWater(const ViewportPlacement& p,const CachedDecorationCell& cell) {
        // Each USA dec_table_water frame ends in the same opaque flat row.
        // Continue only this placement's span, behind foreground terrain.
        const int x=p.x+cell.x-worldLeft;
        const int start=std::max(0,x),end=std::min(width,x+cell.w);
        const int bottom=p.y+cell.y+cell.h-worldTop;
        if(start>=end || bottom>=height) return;
        const auto color=to_rgb32(cell.colors.back()&0x003f3f3fu);
        for(int y=std::max(0,bottom);y<height;++y) {
            for(int at=y*width+start;at<y*width+end;++at) {
                if((layers[at]>>5)<cell.priority) continue;
                pixels[at]=color;
                layers[at]=(cell.priority<<5)|2;
            }
        }
    }

    void paintDecorationCell(const LineJob& job,const CachedDecorationCell& cell,
                             int x,int y,unsigned& painted,unsigned& restoredNative,int tintFrom=INT_MAX,bool marginsOnly=false,
                             bool flightCloud=false, bool cloudShadow=false) {
        const uint8_t priority=flightCloud?2:cell.priority;
        if(x+cell.w<=0 || x>=width || y+cell.h<=0 || y>=height) return;
        for(int j=std::max(0,-y);j<cell.h && y+j<height;++j) {
            for(int i=std::max(0,-x);i<cell.w && x+i<width;++i) {
                const int px=x+i,py=y+j;
                uint32_t color=cell.colors[j*cell.w+i];
                if(!(color>>31)) continue;
                if(py>=tintFrom) color=underwaterColor(color);
                const int at=py*width+px;
                // Preserve the native BG2 occlusion of the rear cloud
                // sprites even though the bank now yields to flight models.
                if(cloudShadow && (layers[at]&4)) continue;
                if(priority>(layers[at]>>5) ||
                   (priority==(layers[at]>>5) && (layers[at]&16))) continue;
                if((unsigned(px-dx[0])<256 && unsigned(py-dy[0])<192) ||
                   (unsigned(px-dx[1])<256 && unsigned(py-dy[1])<192))
                {
                    if(marginsOnly) continue;
                    ++restoredNative;
                }
                Pixel under{};
                under.color=world_rgb6(pixels[at]);
                under.target=layers[at]&31;
                Pixel front{color&0x003f3f3fu,16,0,priority,0,true};
                pixels[at]=to_rgb32(compose(job.unit[0],front,under));
                layers[at]=(priority<<5)|16;
                if(!traceOwners.empty()) {
                    traceOwners[at]=currentPlacement;
                    if(writer.address && currentPlacement==writer.address) ++writer.painted;
                }
                ++painted;
            }
        }
    }

    void auditNative(const LineJob& job) const {
        unsigned candidates=0,leaks=0;
        auto inspect=[&](const std::vector<StageCell>& batch) {
            for(const auto& s:batch) {
                if(!s.decoration || !job.oam[s.engine]) continue;
                const auto it=std::find_if(resolved.begin(),resolved.end(),
                    [&](const auto& p){return p.address==s.decoration;});
                if(it==resolved.end()) continue;
                const auto& image=viewportArt().frames[it->frame];
                const int x=it->x+image.x-worldLeft,y=it->y+image.y-worldTop;
                if(x+image.w<=0 || y+image.h<=0 || x>=width || y>=height) continue;
                if(std::count(managedPlacements.begin(),managedPlacements.end(),it->address)!=1) ++leaks;
                for(int i=0;i<128;++i) {
                    const auto* native=job.oam[s.engine]+8*i;
                    if(view16(native,0)!=(s.oam[0]|(s.y&255)) ||
                       view16(native,2)!=(s.oam[1]|(s.x&511)) || view16(native,4)!=s.oam[2]) continue;
                    // Same tiles, palette and wrapped Y need not identify
                    // the same event. Require a distinct, direct LCD match.
                    const auto& claim=spritePass.claims[s.engine][i];
                    if((s.y+s.h<=0 || s.y>=192) && claim.owner &&
                       !claim.ambiguous && claim.owner!=s.decoration) {
                        fprintf(stderr,"slot alias %u %d %d %u %u %d\n",stageClock,s.engine,i,
                                s.decoration,claim.owner,s.y);
                        continue;
                    }
                    ++candidates;
                    if(!nativeSkip[s.engine][i]) {
                        ++leaks;
                        fprintf(stderr,"unmatched slot %u %u %u %d %d %d %d %d %d %d\n",
                                stageClock,it->address,viewportArt().placements[viewportStage][it-resolved.begin()].image,
                                s.engine,i,s.x,s.y,s.w,s.h,int(it->source));
                    }
                }
            }
        };
        inspect(pending_cells);
        inspect(previousCells);
        if(candidates || leaks) fprintf(stderr,"native audit %u %u %u\n",stageClock,candidates,leaks);
    }

    objects::Task movingTask(const ViewportPlacement& p,uint32_t address) const {
        const auto& m=p.motion;
        const unsigned clock=cell_read<uint32_t>(0x022c4584);
        const unsigned phase=m.angle(clock);
        const auto work=cell_read<uint8_t>(address)==255?placement_task(p.image,address):0;
        const int ox=work?cell_read<int8_t>(work+6):0;
        // StageObj_Draw2DEx consumes the transient contact offset before
        // scanout. Outside the LCDs follow GmkLand_State_Oscillate's rider.
        int oy=0;
        if(work) {
            const auto rider=cell_read<uint32_t>(work+0x1bc);
            if(rider && cell_read<uint32_t>(rider+0x80)==work)
                oy=(cell_read<uint16_t>(work+0x5c)&2)?-2:2;
            for(const auto& cell:previousCells) if(cell.decoration==address) {
                oy=cell.drawOffsetY;
                break;
            }
        }
        if(colorFile() || (sweepFile() && work)) {
            const int sine=cell_read<int16_t>(0x0206e470+phase*16);
            const int x=m.x(p.x,sine),y=m.y(p.y,sine);
            const int tx=work?cell_read<int32_t>(work+0x10)>>8:x;
            const int ty=work?cell_read<int32_t>(work+0x14)>>8:y;
            fprintf(stderr,"osc %u %u %u %u %d %d %d %d %d %d %d %d\n",
                stageClock,p.offset,clock,phase,x,y,tx,ty,ox,oy,work!=0,
                work?int(cell_read<uint16_t>(work+12)):-1);
        }
        // At allocation the task still contains the spawn coordinates. A
        // scanline can also catch one axis before its next update. Keep the
        // same oscillator on both sides of the handoff and apply contact sway.
        const int drawn=cell_read<int16_t>(0x0206e470+m.angle(clock-1)*16);
        return {work!=0,false,m.y(p.y,drawn)+oy,m.x(p.x,drawn)+ox};
    }

    static bool wheelShaft(const ViewportPlacement& p) {
        return !p.object && (p.image==0x4d || p.image==0x4e);
    }

    // Read only live USA tasks. Placement identity comes from the parent,
    // including for the eight independently moving fish in a school.
    inline static std::vector<scenery::History> sceneryHistory;
    std::vector<scenery::Actor> sceneryActors;
    std::vector<scenery::Part> sceneryParts;

    void collectScenery() {
        sceneryActors.clear();
        sceneryParts.clear();
        if(viewportStage/2!=1 && viewportStage/2!=3) return;
        const auto word=cell_read<uint32_t>;
        const auto tail=word(0x022b4580);
        auto task=word(0x022b457c);
        for(int n=0;n<256 && task && task!=tail;++n,task=word(task+4)) {
            if(task<0x02000000 || task>0x023fffe0) break;
            const auto work=word(task+16);
            if(work<0x02000000 || work>0x023ffec0) continue;
            const bool child=word(task+12)!=0x023265d8;
            if(child && !sceneryChild(word(work+0x68))) continue;
            const auto parent=child?word(work+0x88):work;
            if(parent<0x02000000 || parent>0x023ffe60) continue;
            const auto entry=word(parent+0x184);
            if(entry<stageDecorationMap || entry>0x023ffffc || !entry) continue;
            const auto kind=cell_read<uint16_t>(entry+2);
            if(child ? (kind==0xad || kind==0xae) :
               (scenery::sign(kind) || (kind>=0xa5 && kind<=0xac)))
                sceneryActors.push_back({entry,word(work+8),word(work+12),
                    cell_read<int32_t>(work+16)>>8,cell_read<int32_t>(work+20)>>8,
                    cell_read<uint16_t>(work+0x9c),cell_read<uint16_t>(work+0xa2),
                    cell_read<uint16_t>(work+0x5c),
                    cell_read<int32_t>(work+16),cell_read<int32_t>(work+20),
                    cell_read<int16_t>(work+0x2e),cell_read<int16_t>(work+0x30)});
        }
    }

    void drawSceneryParts(unsigned i,const ViewportPlacement& p,uint32_t address,
                           const objects::ViewBounds& view,bool inView) {
        const auto& frames=viewportArt().frames;
        auto& history=sceneryHistory[i];
        const auto kind=p.image;
        const unsigned start=sceneryParts.size();
        if(scenery::sign(kind)) {
            if(!inView || p.activation.size()!=24) return;
            uint32_t mask=scenery::previewMask(kind,stageClock+history.maskOffset);
            for(const auto& actor:sceneryActors) if(actor.entry==address) {
                mask=actor.mask;
                if(kind==0xef) history.maskOffset=actor.age-1-stageClock;
                break;
            }
            for(unsigned j=0;j<24;++j) {
                const bool second=j>=12;
                if((kind==0xec && second) || (kind==0xee && !second)) continue;
                if(mask&(1u<<(j%12+16*second)))
                    sceneryParts.push_back({p.x,p.y+int(j%12)*8-48,p.activation[j].frame});
            }
        } else {
            if(p.activation.size()!=10) return;
            unsigned count=0;
            for(const auto& actor:sceneryActors) if(actor.entry==address && count<8) {
                const int anim=actor.animation;
                const int bank=(actor.flags&1)?5:0;
                const int elapsed=actor.elapsed>>4;
                const int frame=(anim&1)?2+elapsed%6/2:elapsed%6/3;
                const int x=actor.x,y=actor.y;
                auto& f=history.poses[count++];
                const bool steer=kind>=0xad && f.tick+1==stageClock && history.count>=count &&
                                 !actor.vx && !actor.vy && abs(actor.fx-f.fx)<1024 && abs(actor.fy-f.fy)<1024;
                f={x,y,bank,actor.fx,actor.fy,steer?actor.fx-f.fx:actor.vx,
                   steer?actor.fy-f.fy:actor.vy,stageClock,unsigned(elapsed%6)};
                sceneryParts.push_back({x,y,p.activation[bank+frame].frame});
            }
            if(count) history.count=count;
            else {
                // Continue released fish in render space. Resume the
                // map formation only after all its members leave the view.
                if(!history.count && !inView && (kind<0xad ||
                   p.x+24<worldLeft || p.x-24>=worldLeft+width ||
                   p.y+24<worldTop || p.y-24>=worldTop+height)) return;
                const unsigned size=history.count ? history.count : kind>=0xad?8:1;
                for(unsigned j=0;j<size;++j) {
                    scenery::FishPose f{p.x,p.y,0};
                    if(history.count) {
                        auto& last=history.poses[j];
                        if(!pauseHud) last.advance(stageClock,worldTop+waterRow+8,size>1,j);
                        f=last;
                        if(sweepFile()) fprintf(stderr,"fish-exit %u %u %u %d %d %d %u\n",
                            stageClock,p.offset,j,f.x,f.y,f.bank,f.phase);
                    }
                    else if(size>1) {f.x+=scenery::school[j][0]; f.y+=scenery::school[j][1];}
                    const auto index=p.activation[f.bank+(history.count?f.phase/3:(stageClock/3)%2)].frame;
                    if(view.intersects(f.x,f.y,frames[index])) sceneryParts.push_back({f.x,f.y,index});
                }
                // A reversal must not reset a fish just because a narrower
                // surface clipped it sooner. Retire only beyond the largest
                // supported view, including a change of vertical framing.
                if(start==sceneryParts.size() && !inView && history.count) {
                    constexpr int rows=WorldViewport::maxHeight;
                    const auto retention=view.zoomEnvelope(WorldViewport::maxWidth,rows,
                                                           framing.bias,StageFraming::maxBias(rows));
                    bool nearby=retention.intersects(p.x,p.y,frames[p.frame]);
                    for(unsigned j=0;j<history.count && !nearby;++j) {
                        const auto& f=history.poses[j];
                        nearby=retention.intersects(f.x,f.y,frames[p.activation[f.bank].frame]);
                    }
                    if(!nearby) history.count=0;
                }
            }
        }
        const unsigned total=unsigned(sceneryParts.size())-start;
        if(!total && !inView) return;
        resolved[i]={total?objects::Source::Map:objects::Source::Hidden,address,p.x,p.y,p.frame,-1};
        spritePass.commands.push_back({i,waterRow,0,0,start,total});
    }

    void prepareLivePlacements(const LineJob& job) {
        const auto& art=viewportArt();
        if(art.placements[viewportStage].empty()) {
            stableDecorations=false;
            return;
        }
        margins::MeasureObjects measure(art.placements[viewportStage].size());
        std::vector<uint32_t> stillBroken;
        const auto& catalogue=art.placements[viewportStage];
        const bool registry=useObjectRegistry();
        if(previousEventMap!=stageObjectMap) previousCells.clear();
        previousEventMap=stageObjectMap;
        if(viewportStage/2==1) {
            if(colorFile()) fprintf(stderr,"water %u %d %d\n",stageClock,waterRow,worldTop);
            drawSurface=registry && job.vram[0] && resolveSurface(job);
            if(drawSurface) {
                for(int e:{0,1}) for(int i=0;i<128;++i) {
                    const auto* obj=job.oam[e]+8*i;
                    if(surfaceTile(e,view16(obj,0),view16(obj,2),view16(obj,4)))
                        nativeSkip[e][i]=1;
                }
            }
        }
        if(registry) {
            if(objectRegistry.begin({viewportStage,stageObjectMap,stageDecorationMap},stageClock,catalogue,pauseHud)) {
                previousCells.clear();
                falls[0]=falls[1]={};
                paletteStates={};
                sceneryOffsets.fill(-1);
                sceneryHistory.assign(catalogue.size(),{});
                spriteCache.clear();
                spriteCache.resize(catalogue.size());
            }
            resolved.resize(catalogue.size());
            spritePass.begin();
            collectScenery();
            spritePass.includeParts(pending_cells,worldLeft,worldTop,width,height,dx,dy);
            spritePass.includeParts(previousCells,worldLeft,worldTop,width,height,dx,dy);
        }
        unsigned flow[2]{};
        if(registry && viewportStage/2==1) {
            for(unsigned j=0;j<2;++j)
                flow[j]=falls[j].sample(stageClock,24,sharedTime(1+2*j));
        }
        std::array<int,PaletteCount> paletteTicks;
        paletteTicks.fill(-1);
        const objects::ViewBounds view{worldLeft,worldTop,width,height};
        for(unsigned i=0;i<catalogue.size();++i) {
            const auto& placement=catalogue[i];
            const uint32_t map=placement.object?stageObjectMap:stageDecorationMap;
            if(!map) continue;
            const uint32_t address=map+placement.offset;
            const auto& frame=art.frames[placement.frame];
            // Animated scenery frames change both bounds and pivot. Cull
            // the actual BAC frame, including its overhang at the screen edge.
            const auto type=placement.image;
            if(viewportStage==5 && !placement.object && type==0x53)
                extendRaftWater(placement,frame);
            const bool scenery=registry && !placement.object &&
                (viewportStage/2==2 || viewportStage/2==5 || (type>=0xe5 && type<=0xe7) ||
                 type==0x41 || type==0x4f || type==0x50 || type==0x90 ||
                 (viewportStage/2==3 && type!=0xcf));
            auto frameIndex=placement.frame;
            bool inView=view.intersects(placement.x,placement.y,frame);
            if(placement.object && type==0x82) {
                if(registry && inView) wheelFallbacks.push_back(&placement);
                continue;
            }
            if(placement.object && objects::approachOnly(type)) {
                if(!registry) continue;
                int previewY=placement.y;
                if(objects::piston(type)) {
                    const auto& m=placement.motion;
                    const unsigned clock=cell_read<uint32_t>(0x022c4584);
                    previewY=m.y(placement.y,cell_read<int16_t>(0x0206e470+m.angle(clock-1)*16));
                    inView=view.intersects(placement.x,previewY,frame);
                }
                if((type==0x81 || type==0x85 || type==0x9e) && inView &&
                   viewportStage/2==1 && waterRow!=INT_MAX && placement.y+frame.y+frame.h>worldTop+waterRow)
                    submergedObjects.push_back(&placement);
                if(type==0x9e && !objects::specialAvailable(cell_read<uint32_t>(0x022c4560),
                                                          cell_read<uint32_t>(0x022c4570))) continue;
                auto& anchor=objectRegistry.approach(i);
                if(!inView && !anchor.tracked) {
                    if(type==0x7f) objectRegistry.spentMine(i,false,false,false);
                    continue;
                }
                const bool claimed=cell_read<uint8_t>(address)==255;
                if(type==0x7f) {
                    const auto mine=claimed?placement_task(type,address):0;
                    if(objectRegistry.spentMine(i,mine!=0,
                       mine && cell_read<uint32_t>(mine+0x68)==0x0231c444)) continue;
                }
                const auto actor=(type<=18 || type==142 || type==170) && claimed?placement_task(type,address):0;
                bool handoff=false;
                if(actor) {
                    const int ax=cell_read<int32_t>(actor+16)>>8,ay=cell_read<int32_t>(actor+20)>>8;
                    if(type>18) anchor.observe(ax,ay);
                    else {
                        const auto player=cell_read<uint32_t>(0x0236ac60);
                        const bool valid=player>=0x02000000 && player<=0x023fffe0;
                        handoff=anchor.follow(actor,stageClock,ax,ay,
                            valid?cell_read<int32_t>(player+16)>>8:ax,
                            valid?cell_read<int32_t>(player+20)>>8:ay,
                            !(cell_read<uint16_t>(actor+0x5c)&0x20) &&
                            !(cell_read<uint32_t>(actor+0x1f4)&0x10));
                        const bool startsLeft=!(cell_read<uint16_t>(address+4)&0x10);
                        anchor.turned=bool(cell_read<uint16_t>(actor+0x5c)&1)!=startsLeft;
                        anchor.seed=cell_read<uint16_t>(actor+0xa2)>>4;
                        anchor.sampled=stageClock;
                    }
                }
                if(type<=18 && inView && sweepFile())
                    fprintf(stderr,"enemy %u %u %u %u\n",stageClock,placement.offset,actor,
                            actor?cell_read<uint32_t>(actor+0x1f4):0);
                const int px=anchor.tracked?anchor.x:placement.x;
                const int py=anchor.tracked?anchor.y:previewY;
                auto pose=uint16_t(anchor.frame(placement.activation,stageClock,placement.frame));
                if(type==0xbe || type==0xbf) {
                    const auto slot=cell_read<uint8_t>(address+6);
                    if(slot<16 && cell_read<uint16_t>(0x0236a2bc+2*slot)) pose=placement.passed;
                }
                const bool visible=view.intersects(px,py,art.frames[pose]);
                if(!visible && !inView) anchor.leave(objectRegistry.paused());
                // During enemy unload the guest stops drawing one tick
                // before releasing the map record. Preserve the last pose
                // only for visible, undefeated actors on that final tick.
                const bool retiring=actor && type<=18 && objects::retiringEnemy(
                    cell_read<uint32_t>(actor+0x54),cell_read<uint16_t>(actor+0x5c),
                    cell_read<uint32_t>(actor+0x1f4));
                const bool preview=visible && (handoff || retiring || objectRegistry.previewUntilClaim(i,claimed));
                if(preview && type<=18) {
                    for(auto* batch:{&pending_cells,&previousCells})
                        for(auto& cell:*batch) if(cell.enemyEntry==address) cell.decoration=address;
                }
                if(preview) {
                    resolved[i]={objects::Source::Map,address,px,py,pose,-1};
                    spritePass.commands.push_back({i,waterRow});
                }
                if(preview && type<=18 && anchor.tracked && sweepFile())
                    fprintf(stderr,"trail %u %u %u %u %u %d %u\n",stageClock,placement.offset,
                            anchor.sampled,anchor.seed,pose,int(anchor.turned),actor);
                if((inView || visible) && sweepFile())
                    fprintf(stderr,"approach %u %u %u %d %d %d %d %d %d\n",stageClock,type,placement.offset,
                            placement.x,placement.y,int(claimed),int(preview),px,py);
                continue;
            }
            const bool changingBounds=placement.changingBounds;
            if(registry && !placement.object && (scenery::fish(type) || scenery::sign(type))) {
                resolved[i]={};
                drawSceneryParts(i,placement,address,view,inView);
                continue;
            }
            if(scenery && (inView || changingBounds) && !placement.activation.empty() &&
               decorationPalette(placement.image)==PaletteCount) {
                const unsigned t=sceneryTime(placement);
                for(const auto& step:placement.activation)
                    if(t<step.until) { frameIndex=step.frame; break; }
                if(changingBounds)
                    inView=view.intersects(placement.x,placement.y,art.frames[frameIndex]);
            }
            if(!inView && registry && objectRegistry.sprite(i)) {
                inView=spritePass.hasPart(address);
                if(!inView && objectRegistry.hasTrailing(i)) {
                    for(const auto& cell:spriteCache[i]) {
                        const int cx=cell.x-worldLeft,cy=cell.y-worldTop;
                        if(cx<width && cx+cell.w>0 && cy<height && cy+cell.h>0) {
                            inView=true;
                            break;
                        }
                    }
                }
            }
            // Wheel shafts switch between flat OBJ and projected 3D. Only
            // supply the rest image until the first complete submission.
            // Once live, even transparent edges belong to the rotating model.
            if(wheelShaft(placement)) {
                if(!registry || !inView) continue;
                if(placement.y+frame.y+frame.h>worldTop+waterRow)
                    submergedObjects.push_back(&placement);
                wheelFallbacks.push_back(&placement);
                if(!objectRegistry.previewUntilClaim(i,cell_read<uint8_t>(address)==255)) continue;
            }
            if(!registry && (placement.object ? leaf_breakable(placement.image) :
                                                 perched_bird(placement.image) || water_decoration(placement.image))) continue;
            if(!registry && placement.motion.active()) {
                if(colorFile()) movingTask(placement,address);
                continue;
            }
            if(registry) resolved[i]=objectRegistry.resolve(i,placement,inView,
                [&](objects::Family kind,uint32_t entry) {
                    return kind==objects::Family::Moving ? movingTask(placement,entry)
                                                         : readPlacementTask(kind,entry);
                });
            const bool sprite=registry && objectRegistry.sprite(i);
            PreviewState bird=PreviewState::Available;
            if(sprite && objectRegistry.kind(i)==objects::Family::Bird &&
               (inView || objectRegistry.departing(address))) {
                uint32_t actor=0;
                bird=bird_state(address,&actor);
                objects::BirdFlight sample;
                if(actor) {
                    sample={address,stageClock,cell_read<int32_t>(actor+16),cell_read<int32_t>(actor+20),
                            cell_read<int16_t>(actor+0x2e),cell_read<int16_t>(actor+0x30),
                            unsigned(cell_read<uint16_t>(actor+0x94+14)>>4)%9};
                }
                auto pose=objectRegistry.fly(i,placement,sample,view,art.frames);
                if(pose.owned()) {
                    if(colorFile()) fprintf(stderr,"flight %u %u %u %d %d %u\n",stageClock,
                        placement.offset,unsigned(actor!=0),pose.x,pose.y,pose.frame);
                    resolved[i]=pose;
                    spritePass.commands.push_back({i,INT_MAX});
                    continue;
                }
            }
            if(sprite && !inView) {
                objectRegistry.resolveSprite(i,placement,false,{});
                continue;
            }
            // These decorations have immutable pivots and share OBJ tiles.
            // Resolve the same BAC image on either side of a guest claim.
            if(sprite && objectRegistry.kind(i)==objects::Family::Water) {
                objects::SpriteFacts facts;
                facts.elapsed=flow[placement.image!=0x42];
                resolved[i]=objectRegistry.resolveSprite(i,placement,true,facts);
            }
            if(sprite && objectRegistry.kind(i)==objects::Family::Swing) {
                objects::SpriteFacts facts;
                const auto owner=cell_read<uint32_t>(cell_read<uint32_t>(0x0236ac60)+0x3e8);
                facts.attached=owner && cell_read<uint32_t>(owner+0x1e0)==address;
                facts.submitted=std::find(submittedDecorations.begin(),submittedDecorations.end(),address)
                                !=submittedDecorations.end();
                resolved[i]=objectRegistry.resolveSprite(i,placement,true,facts);
            }
            if(registry && placement.object && is_land(type) && !placement.activation.empty()) {
                auto& tick=paletteTicks[Land];
                if(tick<0) tick=paletteTime(placement,Land);
                for(const auto& step:placement.activation) if(unsigned(tick)<step.until) {
                    resolved[i].frame=step.frame;
                    break;
                }
            }
            // Shared palette clocks belong to the stage. Sample each clock
            // once before culling so a wider camera cannot lock in a
            // different phase by seeing the first decoration earlier.
            if(registry && !placement.object && !placement.activation.empty()) {
                const auto id=decorationPalette(type);
                if(id!=PaletteCount && paletteTicks[id]<0)
                    paletteTicks[id]=paletteTime(placement,id);
            }
            const bool legacyLand=!registry && placement.object && placement.image==0x51;
            if(legacyLand) trackPlatform(address,placement.y,inView);
            // A moving pose can be visible even when its spawn is offscreen.
            if(!legacyLand && !inView && !(registry && placement.object && resolved[i].owned())) continue;
            if(scenery) {
                const bool off=scenery::switched(type) && !cell_read<uint16_t>(0x0236a2bc);
                resolved[i]={off?objects::Source::Hidden:objects::Source::Map,
                             address,placement.x,placement.y,frameIndex,-1};
            }
            // A new palette task starts from zero even when another arrow
            // is still visible. Keep one phase until the act resets.
            if(registry && !placement.object && !placement.activation.empty()) {
                const auto id=decorationPalette(placement.image);
                if(id!=PaletteCount) {
                    const auto tick=paletteTicks[id];
                    for(const auto& step:placement.activation) {
                        if(unsigned(tick)>=step.until) continue;
                        resolved[i]={objects::Source::Map,address,placement.x,placement.y,step.frame,-1};
                        break;
                    }
                }
            }
            if(registry && resolved[i].owned()) {
                spritePass.commands.push_back({i,
                    sprite && objectRegistry.kind(i)!=objects::Family::Water ? INT_MAX : waterRow});
                continue;
            }
            if(legacyLand || (placement.object && placement.image==0x7a) ||
               (!registry && !placement.object && placement.image>=0x19 && placement.image<=0x34)) {
                // Suppress both native copies. Vine cells use the fixed BAC
                // pivot even when DecVine_OnHit adds a one-pixel offset.
                managedPlacements.push_back(address);
                auto suppress=[&](const std::vector<StageCell>& batch) {
                    for(const auto& s:batch) if(s.decoration==address) {
                        const auto* oam=job.oam[s.engine];
                        if(!oam) continue;
                        for(int slot=0;slot<128;++slot) {
                            const auto* obj=oam+8*slot;
                            if((view16(obj,0)&255)==(s.y&255) && (view16(obj,2)&511)==(s.x&511) &&
                                view16(obj,4)==s.oam[2]) nativeSkip[s.engine][slot]=1;
                        }
                    }
                };
                suppress(pending_cells);

                continue;
            }
            const bool dynamic=placement.object && interactive_preview(placement.image);
            const auto previous=livePlacements.size();
            std::vector<unsigned> slots;
            for(int engine=0;engine<2;++engine) {
                if(!job.oam[engine] || !job.vram[engine]) continue;
                // Both engines may submit the same placement. Once a complete
                // batch wins, the registry matches both OAM sets separately.
                if(registry && previous!=livePlacements.size()) break;
                LivePlacement candidate{address,{}};
                const bool compositeBox=placement.object && placement.image==0x30;
                unsigned expected[2]{},received[2]{};
                size_t iconStart=0;
                OpaqueBounds liveBounds;
                bool sameAnchor=true;
                if(margins::measuring) margins::costs.scanned+=pending_cells.size();
                for(const auto& s:pending_cells) {
                    if(s.decoration!=address || s.engine!=engine) continue;
                    const int part=s.boxIcon?1:0;
                    expected[part]=s.decorationFrameCells;
                    sameAnchor&=std::abs(s.decorationX-(s.x+dx[engine]+worldLeft))<=2 &&
                                std::abs(s.decorationY-(s.y+dy[engine]+worldTop))<=2;
                    const uint16_t a=s.oam[0]|(s.y&255),b=s.oam[1]|(s.x&511);
                    if(!registry && s.x<256 && s.x+s.w>0 && s.y<192 && s.y+s.h>0) {
                        for(unsigned slot=0;slot<128;++slot) {
                            const auto* native=job.oam[engine]+8*slot;
                            if(view16(native,0)==a && view16(native,2)==b &&
                               view16(native,4)==s.oam[2]) slots.push_back(128*engine+slot);
                        }
                    }
                    if(!expected[part] || s.w>64 || s.h>64) continue;
                    CachedDecorationCell cell{address,0,s.decorationX,s.decorationY,s.w,s.h,
                                               uint8_t((s.oam[2]>>10)&3),{}};
                    allocateColors(cell.colors,s.w*s.h);
                    for(int row=0;row<s.h;++row) {
                        Pixel line[64];
                        render_obj_line(job.unit[engine],engine,row,line,s.w,
                            reinterpret_cast<const uint8_t*>(s.oam),job.palette[engine],
                            *job.vram[engine],nullptr,false,-1,0,256,1);
                        for(int col=0;col<s.w;++col) {
                            const auto& pixel=line[col];
                            if(!pixel.valid || pixel.alpha || pixel.alpha5) continue;
                            cell.colors[row*s.w+col]=0x80000000u|pixel.color;
                            liveBounds.include(cell.x+col,cell.y+row);
                        }
                    }
                    if(s.boxIcon && !received[1]) iconStart=candidate.cells.size();
                    ++received[part];
                    candidate.cells.push_back(std::move(cell));
                }
                if(!expected[0] || received[0]!=expected[0] ||
                   (compositeBox && (!expected[1] || received[1]!=expected[1])) ||
                   liveBounds.empty() || !sameAnchor ||
                   std::any_of(livePlacements.begin(),livePlacements.end(),
                               [address](const auto& item){return item.address==address;})) continue;

                if((!placement.object && placement.image>=0x0f && placement.image<0x19) ||
                   (placement.object && is_dash_panel(placement.image&0x7f))) {
                    // The live animator can use a different pivot. Align
                    // matching static silhouettes to the authored image.
                    OpaqueBounds authored;
                    authored.include(frame);
                    if(authored.empty() || liveBounds.right-liveBounds.left!=authored.right-authored.left ||
                       liveBounds.bottom-liveBounds.top!=authored.bottom-authored.top) continue;
                    const int shiftX=placement.x+authored.left-liveBounds.left;
                    const int shiftY=placement.y+authored.top-liveBounds.top;
                    if(std::abs(shiftX)>4 || std::abs(shiftY)>4) continue;
                    for(auto& cell:candidate.cells) {
                        cell.x+=shiftX;
                        cell.y+=shiftY;
                    }
                }
                // Icon tasks follow their parent. Equal-priority OBJ pixels
                // are first-wins, so composite the icon before the box.
                if(compositeBox && iconStart)
                    std::rotate(candidate.cells.begin(),candidate.cells.begin()+iconStart,candidate.cells.end());
                livePlacements.push_back(std::move(candidate));
            }
            if(sprite) {
                objects::SpriteFacts facts;
                const auto kind=objectRegistry.kind(i);
                if(previous!=livePlacements.size()) facts.live=int(previous);
                if(kind==objects::Family::Bird) {
                    const auto state=bird;
                    facts.missing=state==PreviewState::Missing;
                    facts.broken=state==PreviewState::Broken;
                } else if(leaf_breakable(placement.image) && cell_read<uint8_t>(address)==255) {
                    const auto work=placement_task(placement.image,address);
                    facts.missing=!work;
                    const bool debris=work && cell_read<uint32_t>(work+0x70)==0x0230f1d8;
                    facts.broken=work && ((cell_read<uint32_t>(work+0x1f4)&0x10) || debris);
                    // GmkLand_Draw starts with zero piece offsets. Those OAM
                    // entries can match the previous frame's intact cells exactly.
                    // Relinquish the old claim before collecting native slots.
                    if(debris && kind==objects::Family::Crumble) {
                        previousCells.erase(std::remove_if(previousCells.begin(),previousCells.end(),
                            [address](const auto& s){ return s.decoration==address; }),previousCells.end());
                    }
                } else if(dynamic) {
                    const auto state=preview_state(placement.image,address);
                    facts.missing=state==PreviewState::Missing;
                    facts.broken=state==PreviewState::Broken;
                }
                if(kind==objects::Family::Wall || kind==objects::Family::Crumble || kind==objects::Family::Stump) {
                    const auto player=cell_read<uint32_t>(0x0236ac60);
                    facts.nearPlayer=std::abs((cell_read<int32_t>(player+16)>>8)-placement.x)<=96 &&
                                     std::abs((cell_read<int32_t>(player+20)>>8)-placement.y)<=96;
                }
                if(kind==objects::Family::Fixture && !placement.activation.empty()) {
                    facts.elapsed=stageClock%placement.activation.back().until;
                } else if(kind==objects::Family::Marker) {
                    facts.passed=passed_marker(address);
                    if(cell_read<uint8_t>(address+4)==activatedMarker) facts.elapsed=stageClock-markerStart;
                } else if(kind==objects::Family::Wall && !placement.activation.empty()) {
                    auto& paletteTick=paletteTicks[Wall];
                    if(paletteTick<0) paletteTick=paletteTime(placement,Wall);
                    facts.elapsed=paletteTick;
                }
                auto& pose=resolved[i];
                pose=objectRegistry.resolveSprite(i,placement,true,facts);
                if(pose.cache==objects::Cache::Save) spriteCache[i]=livePlacements[previous].cells;
                if(margins::measuring && pose.cache!=objects::Cache::None)
                    for(const auto& cell:spriteCache[i]) margins::costs.copied+=cell.colors.size();
                if(pose.cache==objects::Cache::Reuse) {
                    pose.cells=int(livePlacements.size());
                    livePlacements.push_back({address,spriteCache[i]});
                }
            } else if(dynamic && previous==livePlacements.size()) {
                const auto state=preview_state(placement.image,address);
                if(placement.image==0x77 && (state==PreviewState::Broken ||
                   std::find(brokenWalls.begin(),brokenWalls.end(),address)!=brokenWalls.end())) {
                    stillBroken.push_back(address);
                    continue;
                }
                if(state!=PreviewState::Available) continue;
            }
            if(registry) {
                // Remaining static decorations have no task lifecycle.
                if(!sprite) {
                    const int batch=previous==livePlacements.size()?-1:int(previous);
                    resolved[i]={batch<0?objects::Source::Map:objects::Source::Task,
                                 address,placement.x,placement.y,placement.frame,batch};
                }
                spritePass.commands.push_back({i,wheelShaft(placement)?waterRow:INT_MAX});
                continue;
            }
            managedPlacements.push_back(address);
            for(unsigned slot:slots) nativeSkip[slot/128][slot%128]=1;
        }
        if(registry) {
            for(const auto& cmd:spritePass.commands)
                managedPlacements.push_back(resolved[cmd.index].address);
            // OAM may show the preceding batch while the guest submits
            // another. Resolve both before the native and margin passes.
            auto readSlot=[&](int engine,unsigned offset) -> uint16_t {
                return job.oam[engine]?view16(job.oam[engine],offset):0xffff;
            };
            auto draws=[&](uint32_t entry) {
                return std::find(managedPlacements.begin(),managedPlacements.end(),entry)!=managedPlacements.end();
            };
            // One live task owns all its parts. Claim only exact native slots
            // from the two LCDs and use the primary animator for the world.
            for(const auto& s:pending_cells) if(s.livePart && !s.engine && !draws(s.decoration))
                managedPlacements.push_back(s.decoration);
            spritePass.collect(pending_cells,readSlot,draws);
            spritePass.collect(previousCells,readSlot,draws);
            for(int e=0;e<2;++e) for(int n=0;n<128;++n) {
                const auto& claim=spritePass.claims[e][n];
                if(claim.ambiguous && colorFile())
                    fprintf(stderr,"%s slot %u %d %d\n",claim.managed?"ambiguous":"native-only",stageClock,e,n);
                if(claim.managed && !claim.ambiguous) nativeSkip[e][n]=1;
            }
        }
        heldRopeEntry=registry?objectRegistry.heldGrip():0;
        heldGripEntry=registry?objectRegistry.queuedGrip():0;
        margins::returningVine=registry && objectRegistry.returningVine();
        brokenWalls.swap(stillBroken);
    }

    // USA PaletteAnim_Main tasks share a clock per table, including when
    // several instances of the same decoration enter different LCDs.
    enum Palette { Wall, Ball, Pillar, Star, Arrow, Light, Land, PaletteCount };
    struct PaletteState { unsigned offset; bool synced; };
    inline static std::array<PaletteState,PaletteCount> paletteStates{};
    static Palette decorationPalette(uint8_t kind) {
        if(kind>=0xd0 && kind<=0xd5) return Light;
        if(kind==0xc3) return Ball;
        if(kind==0xc4) return Pillar;
        if(kind==0xe9 || kind==0xea) return Star;
        if(kind>=0x88 && kind<=0x8f) return Arrow;
        return PaletteCount;
    }

    unsigned paletteTime(const ViewportPlacement& placement,Palette id) const {
        constexpr uint32_t tables[]={0x023644c4,0x02364568,0x0236454c,0x02364558,0x0236457c,0x0236459c,0x02364424};
        const auto& cycle=placement.activation;
        const unsigned period=cycle.back().until;
        auto& state=paletteStates[id];
        // The legacy A/B path bypasses objectRegistry.begin().
        if(id==Wall && !useObjectRegistry()) {
            static unsigned previousClock=0;
            static int previousStage=-1;
            if(previousStage!=viewportStage || stageClock<previousClock) state={};
            previousStage=viewportStage;
            previousClock=stageClock;
        }
        if(id!=Wall && id!=Land && state.synced) return (stageClock+state.offset)%period;
        for(int slot=0;slot<16;++slot) {
            if(!cell_read<uint16_t>(0x022c4418+slot*2)) continue;
            const auto task=cell_read<uint32_t>(0x022c4438+slot*4);
            if(task<0x02000000 || task>0x023fffe0) continue;
            const auto work=cell_read<uint32_t>(task+16);
            if(work<0x02000000 || work>0x023ffff0 || cell_read<uint32_t>(work+12)!=tables[id]) continue;
            unsigned phase=cell_read<uint16_t>(work+6);
            unsigned left=cell_read<uint16_t>(work+10);
            if(phase>=cycle.size() || left>cycle[phase].until) continue;
            // PaletteAnim_Main already decremented the timer for the next
            // vblank. Scanout still uses the previous tick's palette.
            state.offset=(cycle[phase].until-left+2*period-1-stageClock%period)%period;
            state.synced=true;
            break;
        }
        // When a guest task has not started, keep the stage phase. A
        // later task creation must not restart an already visible cycle.
        if(id!=Wall && id!=Land) state.synced=true;
        return state.synced ? (stageClock+state.offset)%period : 0;
    }

    void reportPlacement(const ViewportPlacement& placement,uint32_t address,
                         const std::vector<CachedDecorationCell>* cells,const CachedDecorationCell& pose,
                         bool managed,bool active,unsigned written,unsigned native) {
        if(!placement.object) return;
        const auto& frame=viewportArt().frames[placement.frame];
        const int x=placement.x+frame.x-worldLeft,y=placement.y+frame.y-worldTop;
        if(x+frame.w<=0 || x>=width || y+frame.h<=0 || y>=height) return;
        if(placement.object && interactive_preview(placement.image)) {
            static bool audit=[] {
                auto* f=std::fopen("handoff.on","rb");
                if(f) std::fclose(f);
                return f!=nullptr;
            }();
            if(audit) {
                OpaqueBounds bounds;
                if(cells) for(const auto& cell:*cells) bounds.include(cell);
                else {
                    bounds.include(pose);
                    bounds.left+=placement.x;
                    bounds.top+=placement.y;
                }
                fprintf(stderr,"handoff %u %u %u %u %u %d %d %u %u %d\n",
                    stageClock,placement.image,placement.offset,active?1u:managed?0u:2u,written,
                    bounds.left-placement.x,bounds.top-placement.y,native,
                    unsigned(cell_read<uint8_t>(address)),x>=0 && x+frame.w<=width && y>=0 && y+frame.h<=height);
            }
        }
        if(!written) return;
        if(is_viewport_spring(placement.image) && !cells &&
           std::find(previewedSprings.begin(),previewedSprings.end(),address)==previewedSprings.end()) {
            previewedSprings.push_back(address);
            fprintf(stderr,"spring preview %u %u %d %d\n",decorationClock,
                    unsigned(placement.image),placement.x*256,placement.y*256);
        }
    }

    void drawSpritePass(const LineJob& job,unsigned& total) {
        const auto& art=viewportArt();
        spritePass.draw(resolved,[&](objects::Command& cmd,const objects::Pose& pose) {
            currentPlacement=pose.address;
            if(cmd.partCount) {
                for(unsigned j=0;j<cmd.partCount;++j) {
                    const auto& part=sceneryParts[cmd.firstPart+j];
                    const auto& cell=art.frames[part.frame];
                    paintDecorationCell(job,cell,part.x+cell.x-worldLeft,part.y+cell.y-worldTop,
                                        cmd.written,cmd.inside,cmd.tintFrom);
                }
            } else if(pose.cells>=0) {
                for(const auto& cell:livePlacements[pose.cells].cells)
                    paintDecorationCell(job,cell,cell.x-worldLeft,cell.y-worldTop,
                                        cmd.written,cmd.inside,cmd.tintFrom);
            } else {
                const auto& cell=art.frames[pose.frame];
                // The textured crest is a separate OBJ on Android. It
                // must sit behind the glider along with the solid BG2 fill.
                const auto& p=art.placements[viewportStage][cmd.index];
                const bool bank=gliderBank && !p.object && p.x>=11456 && p.x<12672;
                const bool cloud=bank && p.image==0x97;
                const bool shadow=bank && p.image>=0xdd && p.image<=0xe0;
                paintDecorationCell(job,cell,pose.x+cell.x-worldLeft,pose.y+cell.y-worldTop,
                                    cmd.written,cmd.inside,cmd.tintFrom,false,cloud,shadow);
            }
            currentPlacement=0;
            total+=cmd.written;
        });
        for(const auto& cmd:spritePass.commands) {
            const auto& pose=resolved[cmd.index];
            reportPlacement(art.placements[viewportStage][cmd.index],pose.address,
                            pose.cells<0?nullptr:&livePlacements[pose.cells].cells,art.frames[pose.frame],
                            pose.source!=objects::Source::Hidden,pose.source==objects::Source::Task,
                            cmd.written,cmd.inside);
        }
    }

    void paintLegacyPlacements(const LineJob& job,unsigned& total) {
        const auto& art=viewportArt();
        int wallTick=-1;
        const auto& catalogue=art.placements[viewportStage];
        for(unsigned i=0;i<catalogue.size();++i) {
            const auto& placement=catalogue[i];
            if((placement.object && objects::approachOnly(placement.image)) ||
               wheelShaft(placement) || (!placement.object && water_decoration(placement.image)) ||
               placement.motion.active() ||
               (placement.object ? leaf_breakable(placement.image) : perched_bird(placement.image)))
                continue; // These records rely on native slots in the legacy renderer.
            const auto& frame=art.frames[placement.frame];
            const auto* land=placement.object && placement.image==0x51 ?
                platform(stageObjectMap+placement.offset):nullptr;
            if(land && land->hidden) continue;
            const int baseX=placement.x-worldLeft,baseY=(land?land->y:placement.y)-worldTop;
            const int x=baseX+frame.x,y=baseY+frame.y;
            if(frame.colors.empty() || x+frame.w<=0 || x>=width ||
               y+frame.h<=0 || y>=height) continue;
            const uint32_t map=placement.object?stageObjectMap:stageDecorationMap;
            if(!map) continue;
            const uint32_t address=map+placement.offset;
            if(placement.object && placement.image==0x7a) {
                // The guest claims the event before the first sprite submission.
                // Keep the rest pose until the grip draws or the player attaches.
                const auto owner=cell_read<uint32_t>(cell_read<uint32_t>(0x0236ac60)+0x3e8);
                if((owner && cell_read<uint32_t>(owner+0x1e0)==address) ||
                   std::find(submittedDecorations.begin(),submittedDecorations.end(),address)
                       !=submittedDecorations.end()) continue;
            }
            const auto live=std::find_if(livePlacements.begin(),livePlacements.end(),
                                        [address](const auto& item){return item.address==address;});
            unsigned native=0;
            const unsigned before=total;
            const bool managed=!placement.object || !interactive_preview(placement.image) ||
                std::find(managedPlacements.begin(),managedPlacements.end(),address)!=managedPlacements.end();
            const bool passed=placement.object && placement.image==0x6e && passed_marker(address);
            uint16_t poseIndex=passed?placement.passed:placement.frame;
            if(passed && cell_read<uint8_t>(address+4)==activatedMarker) {
                for(const auto& step:placement.activation) {
                    if(stageClock-markerStart<step.until) {
                        poseIndex=step.frame;
                        break;
                    }
                }
            }
            if(placement.object && placement.image==0x77 && !placement.activation.empty()) {
                if(wallTick<0) wallTick=paletteTime(placement,Wall);
                for(const auto& step:placement.activation)
                    if(unsigned(wallTick)<step.until) { poseIndex=step.frame; break; }
            }
            const auto& pose=art.frames[poseIndex];
            const auto* cells=live==livePlacements.end()?nullptr:&live->cells;
            if(managed && placement.object && (mounted_spike(placement.image) ||
               placement.image==0x31 || placement.image==0x6e)) {
                auto prior=std::find_if(trailingPoses.begin(),trailingPoses.end(),
                    [address](const auto& item){return item.address==address;});
                if(cells) {
                    if(prior==trailingPoses.end())
                        trailingPoses.push_back({address,decorationFrame,poseIndex,*cells});
                    else {
                        prior->seen=decorationFrame;
                        prior->frame=poseIndex;
                        prior->cells=*cells;
                    }
                } else if(prior!=trailingPoses.end() && prior->seen+1==decorationFrame &&
                          prior->frame==poseIndex) {
                    prior->seen=decorationFrame;
                    cells=&prior->cells;
                }
            }
            currentPlacement=address;
            if(cells) {
                for(const auto& cell:*cells)
                    paintDecorationCell(job,cell,cell.x-worldLeft,cell.y-worldTop,total,native);
            } else if(managed) {
                paintDecorationCell(job,pose,baseX+pose.x,baseY+pose.y,total,native);
            }
            currentPlacement=0;
            reportPlacement(placement,address,cells,pose,managed,live!=livePlacements.end(),total-before,native);
        }
        trailingPoses.erase(std::remove_if(trailingPoses.begin(),trailingPoses.end(),
            [](const auto& p){return p.seen!=decorationFrame;}),trailingPoses.end());
    }

    // Stage_IsGravityFlipped and Stage_GetSplitLineY, using the live camera map.
    bool invertedRing(int x,int y) const {
        if(viewportStage!=12 && viewportStage!=13) return false;
        const auto map=cell_read<uint32_t>(0x0236aad8+0x13c);
        const int w=cell_read<uint16_t>(map),h=cell_read<uint16_t>(map+2);
        if(!w || w>1024 || h>1024) return false;
        int start=-1,split=0;
        for(int row=0;row<h;++row) {
            const int i=row*w+std::min(x/64,w-1);
            const int value=(cell_read<uint8_t>(map+4+i/4)>>(2*(i%4)))&3;
            if(value && start<0) start=row;
            if(value==1) { split=(start+row)*32; break; }
        }
        return viewportStage==12 ? y>split : y<split;
    }

    // Only the 2D manager uses ac_itm_ring.bac. All eight frames use one
    // 16x16 OBJ anchored at (8,16). Sample its current VRAM once per pose.
    void paintMapRings(const LineJob& job) {
        const auto word=cell_read<uint32_t>;
        const auto half=cell_read<uint16_t>;
        const auto map=word(0x0236aaa0),work=word(word(0x0236ac80)+16);
        if(!map || !work || word(work+4)!=0x0235ab48 || (word(work)&1)) return;
        const int cols=half(map),rows=half(map+2);
        if(cols<=0 || cols>256 || rows<=0 || rows>256) return;
        const auto anim=work+0x14;
        const auto tile=(word(anim+52)-word(0x02072c70))>>(5+((job.unit[0].dispcnt>>20)&3));
        if(tile>=1024) return;
        CachedDecorationCell poses[2]{};
        unsigned painted=0,native=0;
        auto draw=[&](uint32_t address,int x,int y,bool flip) {
            const int left=x-worldLeft-8;
            if(left<=-16 || left>=width || y<worldTop-16 || y>=worldTop+height+16) return;
            auto& cell=poses[flip];
            if(cell.colors.empty()) {
                cell.w=cell.h=16;
                cell.priority=(word(anim+44)>>17)&3;
                cell.colors.resize(256);
                const uint16_t oam[]={0,uint16_t(flip?0x6000:0x4000),
                    uint16_t(tile|(cell.priority<<10)|(half(anim+68)<<12)),0};
                for(int row=0;row<16;++row) {
                    Pixel line[16]{};
                    render_obj_line(job.unit[0],0,row,line,16,
                        reinterpret_cast<const uint8_t*>(oam),job.palette[0],
                        *job.vram[0],nullptr,false,-1,0,256,1);
                    for(int col=0;col<16;++col)
                        if(line[col].valid) cell.colors[row*16+col]=0x80000000u|line[col].color;
                }
                // No ring task has animated yet on a cold approach. The
                // reserved tile may still be blank or contain another OBJ.
                const auto& frames=viewportArt().frames;
                if(frames.size()>=2 && (!(word(anim+44)&1) ||
                   std::none_of(cell.colors.begin(),cell.colors.end(),[](uint32_t c){return c!=0;})))
                    cell.colors=frames[flip].colors;
            }
            currentPlacement=address;
            paintDecorationCell(job,cell,left,y-worldTop-(flip?0:16),painted,native);
            currentPlacement=0;
        };
        // The map can be claimed one submission before the first native OBJ.
        // Fill uncovered pixels only for stationary, map-backed pool entries.
        // paintDecorationCell preserves existing equal-priority OBJ pixels.
        for(int i=0;i<64;++i) {
            const auto slot=work+0x1a0+i*28;
            if(half(slot+16)!=0x80 || (half(slot+18)&0x7fff)!=0x620) continue;
            const auto address=word(slot+24);
            if(address<map || address-map>=0x100000) continue;
            draw(address,int32_t(word(slot))>>8,int32_t(word(slot+4))>>8,half(slot+18)&0x8000);
        }
        for(int by=std::max(0,worldTop-16)/256;by<rows && by*256<worldTop+height+16;++by)
        for(int bx=std::max(0,worldLeft-8)/256;bx<cols && bx*256<worldLeft+width+8;++bx) {
            const auto offset=word(map+4+4*(by*cols+bx));
            if(!offset || offset>=0x100000) continue;
            const int count=half(map+offset);
            if(count>256) continue;
            for(int i=0;i<count;++i) {
                const auto address=map+offset+2+i*2;
                const auto local=cell_read<uint8_t>(address);
                // PlaceRing claims the entry. Only an offscreen unload restores
                // X, so collected and magnetized rings never get a second copy.
                if(local==255) continue;
                const int x=bx*256+local,y=by*256+cell_read<uint8_t>(address+1);
                draw(address,x,y,invertedRing(x,y));
            }
        }
    }

    void paintTrailingDecorations(const LineJob& job) {
        if(!trackPlacements) return;
        unsigned painted=0,restoredNative=0;
        if(!stableDecorations) for(const auto& cell:decorationCells) {
            if(cell.seen==decorationFrame ||
               std::find(submittedDecorations.begin(),submittedDecorations.end(),cell.entry)!=submittedDecorations.end())
                continue;
            paintDecorationCell(job,cell,cell.x-worldLeft,cell.y-worldTop,painted,restoredNative);
        }
        static unsigned total=0,totalNative=0,totalAhead=0;
        total+=painted;
        totalNative+=restoredNative;
        if(stableDecorations) {
            if(resolved.empty()) paintLegacyPlacements(job,totalAhead);
            else drawSpritePass(job,totalAhead);
        }
        if(decorationFrame%120==0) {
            fprintf(stderr,"trailing decorations cells=%zu pixels=%u native=%u ahead=%u\n",
                    decorationCells.size(),total,totalNative,totalAhead);
            total=totalNative=totalAhead=0;
        }
    }

    // Water Palace reserves the first two 32x8 OBJ tiles in palette 3.
    // The guest submits eight tiles per LCD and may omit both LCDs in the gap.
    // ZoneFx_Zone2_LoadSprites allocates after the attract-mode labels.
    // Resolve both animators before suppressing any native crest cells.
    unsigned surfaceAttr[2]{}, surfaceStep[2]{};
    bool resolveSurface(const LineJob& job) {
        const auto fx=cell_read<uint32_t>(0x0236ac18);
        if(fx<0x02000000 || fx>0x023ff6b0) return false;
        for(int e:{0,1}) {
            const auto anim=fx+0x8bc+e*0x48;
            const auto base=cell_read<uint32_t>(0x02072c70+4*e);
            const auto offset=cell_read<uint32_t>(anim+0x34)-base;
            const auto bank=cell_read<uint16_t>(anim+0x44);
            const unsigned stride=32u<<((job.unit[e].dispcnt>>20)&3);
            if(!base || bank>15 || stride>128 || offset%stride || offset>1024*stride-256)
                return false;
            surfaceAttr[e]=(bank<<12)|(offset/stride);
            surfaceStep[e]=128/stride;
        }
        return true;
    }

    bool surfaceTile(int e,unsigned a,unsigned b,unsigned c) const {
        return (a&0xff00)==0x4000 && (b&0xfe00)==0x4000 &&
               (c==surfaceAttr[e] || c==surfaceAttr[e]+surfaceStep[e]);
    }

    void paintWaterSurface(const LineJob& job) {
        const int top=waterRow-4;
        if(top>=height || top+8<=0) return;
        auto& strip=surfaceStrip;
        strip.colors.assign(64*8,0);
        for(int part=0;part<2;++part) {
            alignas(4) uint16_t obj[]={0x4000,0x4000,uint16_t(surfaceAttr[0]+part*surfaceStep[0]),0};
            for(int row=0;row<8;++row) {
                Pixel line[32]{};
                render_obj_line(job.unit[0],0,row,line,32,reinterpret_cast<const uint8_t*>(obj),
                                job.palette[0],*job.vram[0],nullptr,false,-1,0,256,1);
                for(int x=0;x<32;++x) if(line[x].valid)
                    strip.colors[row*64+part*32+x]=0x80000000u|line[x].color;
            }
        }
        unsigned painted=0,native=0;
        for(int x=(dx[0]&63)-64;x<width;x+=64)
            paintDecorationCell(job,strip,x,top,painted,native);
    }

    // The projected OBJ path may use a dry palette even after native
    // scanout has switched underwater. Match the cell against the actual
    // idle artwork before tinting. Never recolour animation or reused VRAM.
    const CachedDecorationCell* dryReference(int x,int y,const StageCell& cell,int& offset) const {
        if(submergedObjects.empty() || y+cell.h<=waterRow) return nullptr;
        for(const auto* p:submergedObjects) {
            const auto& frame=viewportArt().frames[p->frame];
            const int col=x+worldLeft-p->x-frame.x, row=y+worldTop-p->y-frame.y;
            if(col<0 || row<0 || col+cell.w>frame.w || row+cell.h>frame.h) continue;
            if(!p->object && (cell.w!=frame.w || cell.h!=frame.h)) continue;
            offset=row*frame.w+col;
            return &frame;
        }
        return nullptr;
    }

    void extend(const LineJob& job) {
        // Preserve native occlusion on both LCDs. Process A before B
        // so equal-priority copies of one object only blend once.
        static unsigned frames,painted,edges,whole,left,right,above,below;
        // Never read freed guest tiles. Keep only the last complete draw
        // while it crosses the margin, replacing it on any live submission.
        // Retire the whole group at once. Reversing at the edge must not
        // bring back a barrel whose base was already clipped away.
        std::vector<uint32_t> visibleCannons;
        for(const auto& c:cannonExit) {
            if(c.x+c.w<=worldLeft || c.y+c.h<=worldTop || c.x>=worldLeft+width ||
               c.y>=worldTop+height) continue;
            if(std::find(visibleCannons.begin(),visibleCannons.end(),c.entry)!=visibleCannons.end())
                continue;
            if(std::none_of(pending_cells.begin(),pending_cells.end(),
                            [&](const auto& s){return s.cannon==c.entry;}))
                visibleCannons.push_back(c.entry);
        }
        cannonExit.erase(std::remove_if(cannonExit.begin(),cannonExit.end(),[&](const auto& c){
            return std::find(visibleCannons.begin(),visibleCannons.end(),c.entry)==visibleCannons.end();
        }),cannonExit.end());
        const size_t retired=cannonExit.size();
        order_projected_cells(pending_cells);
        // The two cameras can differ by a few pixels. Extend the entire
        // SwingSky bubble from the LCD nearest its submitted origin.
        int promptEngine=-1,nearestPrompt=INT_MAX;
        for(const auto& s:pending_cells) {
            if(s.promptDistance<0) continue;
            // A high swing puts the bubble in the timer band. Preserve the
            // matching native OBJ as a world sprite on either LCD. Match
            // submitted coordinates and tile, never the shared HUD palette alone.
            const int e=s.engine;
            if(job.oam[e]) for(int n=0;n<128;++n) {
                const auto* obj=job.oam[e]+8*n;
                if(!nativeSkip[e][n] && view16(obj,4)==s.oam[2] &&
                   (view16(obj,0)&255)==(s.y&255) && (view16(obj,2)&511)==(s.x&511))
                    nativeSkip[e][n]=5;
            }
            if(s.promptDistance<nearestPrompt) {
                nearestPrompt=s.promptDistance;
                promptEngine=s.engine;
            }
        }
        for(int e:{0,1}) for(const auto& s:pending_cells) {
            if(e!=s.engine) continue;
            if(s.promptDistance>=0 && e!=promptEngine) continue;
            if(drawSurface && surfaceTile(e,s.oam[0],s.oam[1],s.oam[2])) continue;
            if(openingHud && (s.oam[2]&0xfc00)==0x1800) continue;
            const bool managed=s.decoration && std::find(managedPlacements.begin(),managedPlacements.end(),
                                                        s.decoration)!=managedPlacements.end();
            if(managed && (!s.livePart || e)) continue;
            const int x=managed?s.decorationX-worldLeft:s.x+dx[e];
            const int y=managed?s.decorationY-worldTop:s.y+dy[e];
            if(!job.vram[e]) continue;
            if(!s.cannon && (x>=width || x+s.w<=0 || y>=height || y+s.h<=0)) continue;
            int texelOffset=0;
            const auto* dry=dryReference(x,y,s,texelOffset);
            auto* cached=s.livePart?nullptr:remember(s);
            if(s.cannon && e==0 && cannonExit.size()<64) {
                cannonExit.push_back({s.cannon,decorationFrame,worldLeft+x,worldTop+y,s.w,s.h,
                                      uint8_t((s.oam[2]>>10)&3),{}});
                cached=&cannonExit.back();
            }
            if(cached) cached->colors.assign(s.w*s.h,0);
            const unsigned before=painted;
            const int firstRow=cached?0:std::max(0,-y);
            const int lastRow=cached?s.h:std::min(s.h,height-y);
            for(int row=firstRow;row<lastRow;++row) {
                Pixel line[128];
                render_obj_line(job.unit[e],e,row,line,s.w,
                    reinterpret_cast<const uint8_t*>(s.oam),job.palette[e],*job.vram[e],
                    nullptr,false,-1,0,256,1);
                if(dry && y+row>=waterRow &&
                   std::equal(line,line+s.w,dry->colors.begin()+texelOffset+row*dry->w,
                       [](const Pixel& p,uint32_t color) {
                           return p.valid ? (p.color|0x80000000u)==color : !(color&0x80000000u);
                       })) {
                    for(int i=0;i<s.w;++i) if(line[i].valid) line[i].color=underwaterColor(line[i].color);
                }
                if(cached) for(int i=0;i<s.w;++i) {
                    const auto& pixel=line[i];
                    if(pixel.valid && !pixel.alpha && !pixel.alpha5)
                        cached->colors[row*s.w+i]=0x80000000u|pixel.color;
                }
                if(unsigned(y+row)>=unsigned(height)) continue;
                for(int i=std::max(0,-x);i<s.w && x+i<width;i++) {
                    const int px=x+i,py=y+row;
                    // Both LCDs own their full native rectangles, including
                    // transparent texels. A second projection can be a frame
                    // ahead and leave a displaced outline around the native
                    // sprite. Only explicitly claimed tasks replace native OBJ.
                    if(!line[i].valid) continue;
                    if(!managed && ((unsigned(px-dx[0])<256 && unsigned(py-dy[0])<192) ||
                                    (unsigned(px-dx[1])<256 && unsigned(py-dy[1])<192))) continue;
                    int at=py*width+px;
                    auto layer=layers[at];
                    const unsigned priority=layer>>5;
                    if(line[i].priority>priority || (line[i].priority==priority && (layer&16))) continue;
                    Pixel under{};
                    under.color=world_rgb6(pixels[at]);
                    under.target=layer&31;
                    pixels[at]=to_rgb32(compose(job.unit[e],line[i],under));
                    layers[at]=(line[i].priority<<5)|16;
                    if(s.crane) craneSprites.emplace_back(s.crane,at);
                    if(!traceOwners.empty()) traceOwners[at]=sweepFile()?(managed?5u:6u+e):2u;
                    painted++;
                    left+=px<dx[0]; right+=px>=dx[0]+256;
                    above+=py<dy[0]; below+=py>=dy[0]+192;
                }
            }
            if(painted!=before) {
                if(s.x<256 && s.x+s.w>0 && s.y<192 && s.y+s.h>0) ++edges;
                else ++whole;
            }
        }
        for(size_t i=0;i<retired;++i) {
            const auto& c=cannonExit[i];
            unsigned ignored=0;
            currentPlacement=6;
            paintDecorationCell(job,c,c.x-worldLeft,c.y-worldTop,painted,ignored,INT_MAX,true);
            currentPlacement=0;
        }
        if(++frames%120==0) {
            fprintf(stderr,"cells whole=%u edges=%u pixels=%u left=%u right=%u above=%u below=%u\n",
                    whole,edges,painted,left,right,above,below);
            painted=edges=whole=left=right=above=below=0;
        }
    }

    static std::FILE* traceFile() {
        static std::FILE* trace=[] {
            auto* enabled=std::fopen("viewport-trace.on","rb");
            if(!enabled) return static_cast<std::FILE*>(nullptr);
            std::fclose(enabled);
            auto* out=std::fopen("viewport-trace.bin","wb");
            if(out) std::fwrite("VPT2",4,1,out);
            return out;
        }();
        return trace;
    }

    inline static std::vector<unsigned> colorStops;
    static std::FILE* colorFile() {
        static std::FILE* out=[] {
            auto* flag=std::fopen("colors.on","rb");
            if(!flag) return static_cast<std::FILE*>(nullptr);
            unsigned tick;
            while(std::fscanf(flag,"%u",&tick)==1) colorStops.push_back(tick);
            std::fclose(flag);
            return std::fopen("colors.bin","wb");
        }();
        return out;
    }

    // Post-overlay RGB in placement-local coordinates. Only pixels that
    // survived both native LCDs and the projected 3D pass retain ownership.
    void traceColors() const {
        auto* out=colorFile();
        if(!out || !stageClock || !stableDecorations || !stageObjectMap || traceOwners.empty()) return;
        // The last frame has been sent to Android. Hold the next submission
        // until the host captures the Surface, with a bounded timeout.
        static unsigned previous=0;
        if(std::find(colorStops.begin(),colorStops.end(),previous)!=colorStops.end()) {
            if(auto* ready=std::fopen("colors.ready","w")) {
                std::fprintf(ready,"%u",previous);
                std::fclose(ready);
                for(int i=0;i<500;++i) {
                    auto* waiting=std::fopen("colors.ready","r");
                    if(!waiting) break;
                    std::fclose(waiting);
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
                }
            }
        }
        previous=stageClock;
        const auto player=cell_read<uint32_t>(0x0236ac60);
        auto record=[&](int kind,int offset,int wx,int wy,uint32_t address,int source,uint32_t slot=0) {
            const int x=wx-worldLeft,y=wy-worldTop;
            const int32_t header[]={int(stageClock),viewportStage,width,height,kind,offset,
                wx,wy,x,y,source,slot?int(cell_read<uint16_t>(slot+18)):int(cell_read<uint8_t>(address)),
                cell_read<int32_t>(player+16),cell_read<int32_t>(player+20),
                cell_read<uint16_t>(player+0x3ae),cell_read<uint16_t>(slot?slot+16:player+0x350)};
            uint32_t crop[80][32]{};
            for(int j=std::max(0,40-y);j<80 && y+j-40<height;++j)
                for(int i=std::max(0,16-x);i<32 && x+i-16<width;++i) {
                    const int at=(y+j-40)*width+x+i-16;
                    crop[j][i]=(pixels[at]&0xffffffu)|(traceOwners[at]==address?0xff000000u:0u);
                }
            std::fwrite(header,sizeof(header),1,out);
            std::fwrite(crop,sizeof(crop),1,out);
        };
        // An optional swing probe follows the grip through the map-to-task
        // handoff and records attachment independently of the rendered cells.
        static unsigned swingOffset=[] {
            auto* file=std::fopen("swing.on","r");
            unsigned offset=0;
            if(file) {
                if(std::fscanf(file,"%u",&offset)!=1) offset=0;
                std::fclose(file);
            }
            return offset;
        }();
        if(swingOffset && swingOffset<0x100000) {
            for(const auto& p:viewportArt().placements[viewportStage]) {
                if(!p.object || p.image!=0x7a || p.offset!=swingOffset) continue;
                const auto address=stageObjectMap+p.offset;
                const auto owner=cell_read<uint32_t>(player+0x3e8);
                const bool attached=owner && cell_read<uint32_t>(owner+0x1e0)==address;
                record(p.image,p.offset,p.x-144,p.y+64,address,
                       attached?2:cell_read<uint8_t>(address)==255?1:0);
            }
            std::fflush(out);
            return;
        }
        static int rx=0,ry=0,entry=0,dynamic=0;
        static const bool ring=[] {
            auto* f=std::fopen("ring.on","r");
            if(!f) return false;
            const bool ok=std::fscanf(f,"%d%d%d%d",&rx,&ry,&entry,&dynamic)>=3;
            std::fclose(f);
            return ok;
        }();
        if(ring) {
            const auto address=cell_read<uint32_t>(0x0236aaa0)+entry;
            const auto work=cell_read<uint32_t>(cell_read<uint32_t>(0x0236ac80)+16);
            int source=cell_read<uint8_t>(address)==255?2:0;
            for(unsigned i=0;i<64;++i) {
                const auto slot=work+0x1a0+28*i;
                if(!cell_read<uint16_t>(slot+16)) continue;
                const auto origin=cell_read<uint32_t>(slot+24);
                if(origin==address) source=1;
                // In dynamic probes, also follow each attracted or lost ring.
                // Keep its slot, flags and lifetime alongside the final RGB.
                if(dynamic && (cell_read<uint16_t>(slot+18)&0x3000))
                    record(257,i,cell_read<int32_t>(slot)>>8,cell_read<int32_t>(slot+4)>>8,
                           origin,origin==address?1:0,slot);
            }
            record(256,entry,rx,ry,address,source);
        } else for(unsigned index=0;index<viewportArt().placements[viewportStage].size();++index) {
            const auto& p=viewportArt().placements[viewportStage][index];
            const bool decoration=!p.object && ((p.image>=0x31 && p.image<=0x34) || water_decoration(p.image));
            const bool extra=p.object?leaf_breakable(p.image):perched_bird(p.image);
            if(extra && resolved.empty()) continue;
            if(!extra && !decoration && (!p.object || (!interactive_preview(p.image) &&
                                                   !is_viewport_spring(p.image)))) continue;
            if(!resolved.empty() && resolved[index].owned()) {
                const auto& pose=resolved[index];
                const int x=pose.x-worldLeft,y=pose.y-worldTop;
                if(x+16>0 && x-16<width && y+40>0 && y-40<height)
                    record(p.image,p.offset,pose.x,pose.y,pose.address,int(pose.source));
                continue;
            }
            const auto address=(p.object?stageObjectMap:stageDecorationMap)+p.offset;
            const auto* land=p.object && p.image==0x51?platform(address):nullptr;
            const int wx=p.x,wy=land?land->y:p.y;
            const int x=wx-worldLeft,y=wy-worldTop;
            if(x+16<=0 || x-16>=width || y+40<=0 || y-40>=height) continue;
            if(land || decoration) {
                record(p.image,p.offset,wx,wy,address,land?(land->hidden?2:land->live?1:0):
                       (cell_read<uint8_t>(address)==255?1:0));
                continue;
            }
            const bool live=std::any_of(livePlacements.begin(),livePlacements.end(),
                [address](const auto& item){return item.address==address;});
            const bool managed=std::find(managedPlacements.begin(),managedPlacements.end(),
                                         address)!=managedPlacements.end();
            record(p.image,p.offset,p.x,p.y,address,live?1:managed?0:2);
        }
        std::fflush(out);
    }

    // Disposable emulator probe. The high byte identifies the winning
    // layer on the final world grid, independent of Android output scaling.
    inline static std::vector<unsigned> sweepStops;
    inline static bool sweepLayers=false;
    inline static bool sweepTasks=false;
    static std::FILE* sweepFile() {
        static auto* out=[]() -> std::FILE* {
            auto* flag=std::fopen("sweep.once","r");
            if(!flag) return nullptr;
            unsigned tick;
            while(std::fscanf(flag,"%u",&tick)==1) sweepStops.push_back(tick);
            const int mode=std::fgetc(flag);
            sweepLayers=mode=='L';
            sweepTasks=mode=='A';
            std::fclose(flag);
            std::remove("sweep.once");
            return std::fopen("sweep.bin","wb");
        }();
        return out;
    }
    // Sample independently of drawing and of the selected image ticks.
    // USA task work points to the map record or, for children, its parent.
    void traceAssemblyTasks() const {
        const auto word=cell_read<uint32_t>;
        const auto tail=word(0x022b4580);
        auto task=word(0x022b457c);
        fprintf(stderr,"assembly-clock %u %d %d\n",stageClock,worldLeft,worldTop);
        const auto rider=word(0x0236ac60);
        if(rider>=0x02000000 && rider<=0x023ffc00)
            fprintf(stderr,"assembly-rider %u %u %d %d\n",stageClock,word(rider+0x3e8),
                    cell_read<int32_t>(rider+16),cell_read<int32_t>(rider+20));
        for(int n=0;n<256 && task!=tail;++n,task=word(task+4)) {
            if(task<0x02000000 || task>0x023fffe0) break;
            auto work=word(task+16);
            if(work<0x02000000 || work>0x023ffe10) continue;
            if((viewportStage==6 || viewportStage==7) &&
               (word(work+0x68)==0x0232f53c || word(work+0x70)==0x023180d8))
                fprintf(stderr,"sky %u %x %x %d %d %d %d %x %x\n",stageClock,work,word(work+0x68),
                    int(word(work+16))>>8,int(word(work+20))>>8,int(word(work+28))>>8,
                    int(word(work+32))>>8,word(work+0x54),word(work+0x88));
            for(auto owner:{work,word(work+0x88)}) {
                if(owner<0x02000000 || owner>0x023ffe10) continue;
                const bool dc=owner==work && word(task+12)==0x023265d8;
                const auto base=dc?stageDecorationMap:stageObjectMap;
                const auto entry=word(owner+(dc?0x184:0x1e0));
                if(!base || entry<base || entry-base>=65536 || entry>0x023ffffc) continue;
                const auto kind=cell_read<uint16_t>(entry+2);
                if(dc ? (kind!=0x41 && kind!=0xe8) :
                    (kind!=0x7f && kind!=0x82 && kind!=0xa0 && kind!=0xa1 &&
                     kind!=0xa8 && kind!=0xae)) continue;
                fprintf(stderr,"assembly-task %u %u %u %u %u %u %d %d %u\n",
                        stageClock,unsigned(kind),entry-base,owner,work,word(work+0x70),
                        cell_read<int32_t>(work+16),cell_read<int32_t>(work+20),word(work+8));
                break;
            }
        }
    }
    void traceSweep() const {
        auto* out=sweepFile();
        if(out && sweepTasks && !sweepStops.empty()) traceAssemblyTasks();
        if(!out || traceOwners.empty() || sweepStops.empty() || stageClock<sweepStops.back()) return;
        sweepStops.pop_back();
        if(viewportStage/2==1 || viewportStage/2==3) {
            fprintf(stderr,"scenery %u %d %u\n",stageClock,waterRow,cell_read<uint16_t>(0x0236a2bc));
            for(const auto& actor:sceneryActors) {
                fprintf(stderr,"actor-dc %u %u %d %d %u %u\n",stageClock,actor.entry-stageDecorationMap,
                        actor.x,actor.y,actor.mask,actor.animation);
            }
        }
        if(viewportStage/2==3 && stageObjectMap) {
            auto task=cell_read<uint32_t>(0x022b457c);
            const auto tail=cell_read<uint32_t>(0x022b4580);
            for(int i=0;i<256 && task!=tail && task>=0x02000000 && task<=0x023fffe4;
                ++i,task=cell_read<uint32_t>(task+4)) {
                if(cell_read<uint32_t>(task+12)!=0x02319390) continue;
                const auto work=cell_read<uint32_t>(task+16);
                if(work<0x02000000 || work>0x023ffe08) continue;
                const auto entry=cell_read<uint32_t>(work+0x1e0);
                if(entry<stageObjectMap || entry>0x023ffff4) continue;
                fprintf(stderr,"switch-task %u %u %d %d %u %u\n",stageClock,entry-stageObjectMap,
                    cell_read<int32_t>(work+16),cell_read<int32_t>(work+20),
                    cell_read<uint32_t>(work+0x1f4),unsigned(cell_read<uint16_t>(work+0x5c)));
            }
        }
        if(viewportStage/2==2 || viewportStage/2==5) {
            // Count hidden and activated glider tasks independently of pixels.
            unsigned hidden=0,active=0;
            auto task=cell_read<uint32_t>(0x022b457c);
            const auto tail=cell_read<uint32_t>(0x022b4580);
            for(int i=0;i<256 && task!=tail && task>=0x02000000 && task<=0x023fffe4;
                ++i,task=cell_read<uint32_t>(task+4)) {
                const auto destructor=cell_read<uint32_t>(task+12);
                if(destructor!=0x022fb9c8 && destructor!=0x023142e8) continue;
                const auto work=cell_read<uint32_t>(task+16);
                if(work<0x02000000 || work>0x023ffe08) continue;
                const auto state=cell_read<uint32_t>(work+0x68);
                if(destructor==0x023142e8 || state==0x0230c1c8 || state==0x0230c2d0) {
                    const auto entry=cell_read<uint32_t>(work+0x1e0);
                    if(entry>=stageObjectMap && entry-stageObjectMap<0x100000 && entry<=0x023ffff4)
                        fprintf(stderr,"depth %u %u %u %d %d %d %u\n",stageClock,entry-stageObjectMap,
                            cell_read<uint16_t>(entry+2),cell_read<int32_t>(work+16),cell_read<int32_t>(work+20),
                            cell_read<int32_t>(work+24),unsigned(cell_read<uint16_t>(work+0x5c)&0x20));
                }
                if(state==0x0230c2d0) ++hidden;
                if(state==0x0230c1c8) ++active;
            }
            fprintf(stderr,"glider %u %d %u %u\n",stageClock,cell_read<int16_t>(0x022c4ef8),hidden,active);
        }
        const int info[]={viewportStage,int(stageClock),width,height,worldLeft,worldTop,dx[0],dy[0],dx[1],dy[1]};
        std::fwrite(info,sizeof(info),1,out);
        std::vector<uint32_t> image(width*height);
        for(int i=0;i<width*height;++i) {
            auto id=traceOwners[i];
            unsigned tag=(id>>31)?(8+((id>>7)&1)):(id>=0x02000000?10:id);
            // Opt-in evidence for occlusion checks. Keep default sweep bytes unchanged.
            if(sweepLayers) tag|=(layers[i]>>5)<<4;
            image[i]=(pixels[i]&0xffffff)|(tag<<24);
        }
        std::fwrite(image.data(),4,image.size(),out);
        if(sweepStops.empty()) {
            std::fflush(out);
            std::fprintf(stderr,"sweep complete\n");
        }
    }
    void tracePlacements() const {
        traceSweep();
        if(margins::tracePlayer() && projected3D) {
            // The next pose may have latched during scanout.
            const int cx=modelX,cy=modelY;
            int visible=0;
            for(int y=std::max(cy-20,0);y<std::min(cy+20,height);++y)
                for(int x=std::max(cx-20,0);x<std::min(cx+20,width);++x)
                    visible+=(layers[y*width+x]&31)==1;
            fprintf(stderr,"motion coverage %u %d %d %d %d %d\n",
                stageClock,cx,cy,cx-projectionX,cy-projectionY,visible);
        }
        reportWriter();
        traceColors();
        auto* trace=traceFile();
        if(!trace || !stageDecorationMap || viewportStage!=0) return;
        const bool reversal=stageClock>=960 && stageClock<=1900;
        const bool springSection=stageClock>=4520 && stageClock<=5320;
        if(!reversal && !springSection) return;
        constexpr int size=48;
        const auto player=cell_read<uint32_t>(0x0236ac60);
        const int32_t playerX=cell_read<int32_t>(player+16),playerY=cell_read<int32_t>(player+20);
        const int playerRings=cell_read<uint16_t>(player+0x3ae);
        const int playerSpeed=cell_read<int16_t>(player+0x34);
        // Map offset and authored world position for the reversal route.
        struct Probe { int offset,x,y; bool object; };
        constexpr Probe reversals[]={{8828,6416,2104,false},{8840,6424,2048,false},
                                     {8808,6456,2168,false},{7888,6544,1984,true}};
        constexpr Probe springs[]={{8082,11384,1920,true},{8094,11264,1832,true},
                                   {8694,11776,2096,true},{9408,13096,2304,true}};
        const auto& probes=reversal?reversals:springs;
        for(const auto& probe:probes) {
            const int x=probe.x-worldLeft-size/2,y=probe.y-worldTop-size/2;
            uint8_t entryX=0;
            const uint32_t address=(probe.object?stageObjectMap:stageDecorationMap)+probe.offset;
            read(address,entryX);
            const int cached=std::count_if(decorationCells.begin(),decorationCells.end(),
                                            [address](const auto& cell){return cell.entry==address;});
            int screen=0;
            for(int engine=0;engine<2;++engine) {
                if(x+size/2>=dx[engine] && x+size/2<dx[engine]+256 &&
                   y+size/2>=dy[engine] && y+size/2<dy[engine]+192) screen|=1<<engine;
            }
            const bool live=std::any_of(livePlacements.begin(),livePlacements.end(),
                                        [address](const auto& item){return item.address==address;});
            const int32_t header[]={int32_t(stageClock),probe.offset,x,y,width,height,screen,entryX==255,cached,
                                    playerX,playerY,playerRings,playerSpeed,live};
            std::fwrite(header,sizeof(header),1,trace);
            uint32_t crop[size]{};
            for(int row=0;row<size;++row) {
                for(int col=0;col<size;++col) {
                    const bool inside=unsigned(y+row)<unsigned(height) && unsigned(x+col)<unsigned(width);
                    const int at=(y+row)*width+x+col;
                    const bool owner=inside && !traceOwners.empty() && traceOwners[at]==address;
                    crop[col]=inside ? (pixels[at]&0x00ffffffu)|(owner?0xff000000u:0) : 0;
                }
                std::fwrite(crop,sizeof(crop),1,trace);
            }
        }
        std::fflush(trace);
    }

    // After both LCDs and the projected polygons have resolved, fill any
    // missing shaft cells. Use the USA flat wheel only when no live blade
    // is present. Never paint through the holes of a rotating model.
    void finishWheels() {
        if(wheelFallbacks.empty()) return;
        const auto& art=viewportArt();
        for(const auto* p:wheelFallbacks) {
            const auto& f=art.frames[p->frame];
            const int cx=p->x-worldLeft, cy=p->y-worldTop;
            const int left=cx+f.x, top=cy+f.y;
            const int x0=std::max(0,left), x1=std::min(width,left+f.w);
            const int y0=std::max(0,top), y1=std::min(height,top+f.h);
            if(p->object) {
                // A nearby player or bubble also writes BG0. Require
                // substantial coverage of the visible blade area, excluding
                // the shaft, before handing the entire wheel to the model.
                int blade=0,area=0;
                for(int y=y0;y<y1;++y) for(int x=x0;x<x1;++x) {
                    if(std::abs(x-cx)<=18 || !(f.colors[(y-top)*f.w+x-left]>>31)) continue;
                    ++area;
                    if((layers[y*width+x]&31)==1) ++blade;
                }
                if(area && blade*6>=area) continue;
            }
            for(int y=y0;y<y1;++y) for(int x=x0;x<x1;++x) {
                const int at=y*width+x;
                const auto layer=layers[at];
                // The hub covers the shaft, including the OBJ/3D changeover.
                // Outside that strip preserve foreground models and sprites.
                const bool hub=p->object && std::abs(x-cx)<=17 && (layer>>5)>0;
                if(!hub && ((layer&31)==1 || (layer>>5)<f.priority ||
                   ((layer&16) && (layer>>5)==f.priority))) continue;
                auto color=f.colors[(y-top)*f.w+x-left];
                if(!(color>>31)) continue;
                if(y>=waterRow) color=underwaterColor(color);
                pixels[at]=to_rgb32(color&0x3f3f3f);
                layers[at]=(f.priority<<5)|16;
                if(!traceOwners.empty())
                    traceOwners[at]=(p->object?stageObjectMap:stageDecorationMap)+p->offset;
            }
        }
    }

    // CranePartED_Draw submits a 3D arm and a separate OBJ cable. Its
    // parent can retire while the tip still crosses the expanded margin.
    // Keep only the last outward pose, never guest VRAM or a background.
    void finishCraneTips() {
        if(viewportStage/2!=4 || !stableDecorations || !stageObjectMap) {
            craneTips.clear();
            return;
        }
        const auto word=cell_read<uint32_t>;
        const auto tail=word(0x022b4580);
        auto task=word(0x022b457c);
        std::vector<uint32_t> live;
        for(int n=0;n<256 && task!=tail;++n,task=word(task+4)) {
            if(task<0x02000000 || task>0x023fffe0) break;
            const auto work=word(task+16);
            if(work<0x02000000 || work>0x023ffe10 || word(work+0x70)!=0x02305914) continue;
            const auto parent=word(work+0x88);
            if(parent<0x02000000 || parent>0x023ffe10) continue;
            const auto entry=word(parent+0x1e0);
            if(entry<stageObjectMap || entry-stageObjectMap>=65536 || entry>0x023ffff4 ||
               cell_read<uint16_t>(entry+2)!=0xa8) continue;
            live.push_back(entry);
            auto old=std::find_if(craneTips.begin(),craneTips.end(),
                [entry](const auto& tip){return tip.entry==entry;});
            const int x=(cell_read<int32_t>(work+16)>>8)-worldLeft;
            const int y=(cell_read<int32_t>(parent+20)>>8)-worldTop;
            const int hook=(cell_read<int32_t>(work+20)>>8)-worldTop;
            const auto angle=cell_read<uint16_t>(work+8);
            const int dir=angle==0?-1:1;
            // Ignore rotating arms and any pose near the player. The
            // 116-pixel cable radius comes from CranePartED_Draw.
            const int beyond=dir<0?x-width:-x;
            if((angle!=0 && angle!=0x8000) || beyond<0 || beyond>=128) {
                if(old!=craneTips.end()) craneTips.erase(old);
                continue;
            }
            CraneTip next{entry,{}};
            // Only collect OBJ texels submitted by this crane's animators.
            // Nearby rings, enemies and scenery can overlap its envelope.
            for(const auto& [owner,at]:craneSprites) {
                const int radius=(at%width-x)*dir;
                if(owner==parent && radius>=96 && radius<130 && (layers[at]&31)==16)
                    next.texels.push_back({worldLeft+at%width,worldTop+at/width,pixels[at],layers[at]});
            }
            if(next.texels.empty()) continue;
            // Restrict the projected arm to its beam and hook. The narrow
            // vertical run between them belongs exclusively to the OBJ.
            for(int row=std::max(0,y-44);row<std::min(height,hook+14);++row) {
                const bool arm=row<y-18;
                if(!arm && row<hook-32) continue;
                for(int r=std::max(beyond,arm?0:100);r<130;++r) {
                    const int col=x+dir*r;
                    if(unsigned(col)>=unsigned(width)) continue;
                    const int at=row*width+col;
                    const auto layer=layers[at];
                    const auto target=layer&31;
                    if(target!=1) continue;
                    next.texels.push_back({worldLeft+col,worldTop+row,pixels[at],layer});
                }
            }
            if(old==craneTips.end()) craneTips.push_back(std::move(next));
            else *old=std::move(next);
        }
        craneTips.erase(std::remove_if(craneTips.begin(),craneTips.end(),[&](const CraneTip& tip){
            if(std::find(live.begin(),live.end(),tip.entry)!=live.end()) return false;
            bool visible=false;
            for(const auto& p:tip.texels) {
                const int x=p.x-worldLeft,y=p.y-worldTop;
                if(unsigned(x)>=unsigned(width) || unsigned(y)>=unsigned(height)) continue;
                if(x>=130 && x<width-130) continue;
                visible=true;
                const int at=y*width+x;
                if((layers[at]&17) || (layers[at]>>5)<(p.layer>>5)) continue;
                pixels[at]=p.color;
                layers[at]=p.layer;
                if(!traceOwners.empty()) traceOwners[at]=tip.entry;
            }
            return !visible;
        }),craneTips.end());
    }

    void targetHint() {
        if(!rush_hud::reticle || pauseHud || openingAlpha || fadeBlack || flightWhite) return;
        const unsigned player=cell_read<uint32_t>(0x0236ac60);
        if(player<0x02000000 || player>0x023ffc00 || (player&3) ||
           cell_read<uint32_t>(player+0x32c)&0x40 || cell_read<uint32_t>(player+0x58)&1) return;
        const unsigned target=cell_read<uint32_t>(player+0x3dc);
        if(target<0x02000000 || target>0x023ffe80 || (target&3) ||
           cell_read<uint8_t>(target)!=2 || cell_read<uint32_t>(target+0x54)&4) return;
        const int x=cell_read<int32_t>(target+16),y=cell_read<int32_t>(target+20);
        const int dx=int((int64_t(x)-cell_read<int32_t>(player+16))>>8);
        const int dy=int((int64_t(y)-cell_read<int32_t>(player+20))>>8);
        if(!rush_hud::inRange(dx,dy,cell_read<uint8_t>(player+5))) return;
        int cx=(x>>8)-worldLeft,cy=(y>>8)-worldTop;
        // Map objects often originate at their feet. Only use an owned
        // ObjRect to center the artwork. Range still uses the guest origin.
        const auto box=target+0x134;
        if(cell_read<uint32_t>(box+0x18)==target) {
            const int mx=(cell_read<int16_t>(box+12)+cell_read<int16_t>(box+16))/2;
            const int my=(cell_read<int16_t>(box+14)+cell_read<int16_t>(box+18))/2;
            const auto flip=cell_read<uint16_t>(target+0x5c);
            cx+=(flip&1)?-mx:mx;
            cy+=(flip&2)?-my:my;
        }
        rush_hud::brackets(pixels,width,height,cx,cy);
    }

    void overlay() {
        finishCraneTips();
        if(openingAlpha) {
            // BG0 already carries the white transition. High-priority stage
            // tiles and the reconstructed surface can sit above it even
            // inside the original LCD, unlike the title and player.
            for(int y=0;y<height;++y) for(int x=0;x<width;++x) {
                const auto layer=layers[y*width+x]&31;
                const bool surface=drawSurface && layer==16 && unsigned(y-waterRow+4)<8;
                if(unsigned(x-projectionX)<256 && unsigned(y-projectionY)<192 &&
                   (layer==1 || (layer==16 && !surface))) continue;
                auto& c=pixels[y*width+x];
                c=to_rgb32(blend5(0x003f3f3f,world_rgb6(c),openingAlpha));
            }
        }
        targetHint(); // Observe the fade before its strength is consumed.
        // Native HUD texels receive master brightness during LCD scanout.
        // Apply the same fade once to the expanded world underneath.
        if(fadeBlack) {
            for(int i=0;i<width*height;++i)
                pixels[i]=to_rgb32(darken(world_rgb6(pixels[i]),fadeBlack,15u));
            fadeBlack=0;
        }
        if(flightWhite && !openingAlpha) {
            for(int i=0;i<width*height;++i)
                pixels[i]=to_rgb32(brighten(world_rgb6(pixels[i]),flightWhite,0u));
            flightWhite=0;
        }
        const WorldViewport viewport{width,height};
        // Unprojected LCD actors can overlap relocated HUD texels. Finish
        // both actor layers first. Projected frames have no actor mask.
        for(int pass=projected3D?1:0;pass<2;++pass) for(int lcd:{1-main,main}) {
            for(int y=0;y<192;y++) for(int x=0;x<256;x++) {
                const int kind=mask[lcd][y][x];
                if(!kind || (kind>=2)!=bool(pass)) continue;
                int at;
                if(kind>=2) {
                    at=viewport.hudIndex(kind,x,y);
                } else {
                    const int engine=engineByRow[lcd][y];
                    const int ax=x+dx[engine],ay=y+dy[engine];
                    if(unsigned(ax)>=unsigned(width) || unsigned(ay)>=unsigned(height)) continue;
                    at=ay*width+ax;
                }
                pixels[at]=effect_mode ? (lcd*192+y)*256+x : g_fb[g_front][lcd][y*256+x];
                if(!traceOwners.empty()) traceOwners[at]=4;
            }
        }
        if(pauseHud) viewport.drawZoomHint(pixels,viewportArt().pauseFont);
        for(const auto& p:openingPixels) {
            pixels[p.at]=to_rgb32(openingAlpha?blend5(0x003f3f3f,p.color,openingAlpha):p.color);
            if(!traceOwners.empty()) traceOwners[p.at]=4;
        }
    }
};
static WorldFrame worlds[2];
