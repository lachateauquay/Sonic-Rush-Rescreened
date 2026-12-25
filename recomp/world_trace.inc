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
        const auto player=cell_read<uint32_t>(guest::usaRev0.playerWork.address);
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
                const auto flags=cell_read<uint16_t>(slot+18);
                if(dynamic && (flags&0x3000))
                    record(257,i,cell_read<int32_t>(slot)>>8,cell_read<int32_t>(slot+4)>>8,
                           flags&0x1000?0x04000100u+i:origin,origin==address?1:0,slot);
            }
            if(dynamic) for(unsigned i=0;i<scatterExits.size();++i) {
                const auto& exit=scatterExits[i];
                const unsigned age=stageClock-exit.tick;
                if(!work || exit.manager!=work || !age || age>=8) continue;
                const int x=(exit.x+int(age)*exit.vx)>>8;
                const int y=(exit.y+int(age)*((exit.flags&0x8000)?-exit.vy:exit.vy))>>8;
                record(258,i,x,y,0x04000000u+i,int(age),work+0x1a0+i*28);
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
        const unsigned dynamicOffset=viewportStage==6?6748:viewportStage==10?13042:viewportStage==11?14362:0;
        const auto dynamicEntry=dynamicOffset && traceDynamicEdges() && stageObjectMap?
            stageObjectMap+dynamicOffset:0;
        if(dynamicEntry)
            fprintf(stderr,"edge-map %u %u %u\n",stageClock,dynamicOffset,
                unsigned(cell_read<uint8_t>(dynamicEntry)));
        const auto rider=word(guest::usaRev0.playerWork.address);
        if(rider>=0x02000000 && rider<=0x023ffc00)
            fprintf(stderr,"assembly-rider %u %u %d %d\n",stageClock,word(rider+0x3e8),
                    cell_read<int32_t>(rider+16),cell_read<int32_t>(rider+20));
        if(viewportStage==9) {
            const auto hud=word(0x0236a988);
            if(hud>=0x02000000 && hud<=0x023fffe0 && word(hud+12)==0x0232d5e4) {
                const auto work=word(hud+16);
                if(work>=0x02000000 && work<=0x023ffd80)
                    fprintf(stderr,"room hud %u %x %u %u\n",stageClock,word(work+0x70),
                            word(work+0x268),word(work+0x26c));
            }
        }
        for(int n=0;n<256 && task!=tail;++n,task=word(task+4)) {
            if(task<0x02000000 || task>0x023fffe0) break;
            auto work=word(task+16);
            if(work<0x02000000 || work>0x023ffe10) continue;
            if(dynamicEntry && word(work+0x1e0)==dynamicEntry)
                fprintf(stderr,"edge-task %u %u %x %x %x %d %d %d %x\n",stageClock,dynamicOffset,
                    word(work+0x54),word(work+0x68),word(work+0x70),int32_t(word(work+16)),
                    int32_t(word(work+20)),int32_t(word(work+24)),word(work+0x204));
            if(viewportStage==8 && word(work+0x68)==0x022ff770)
                fprintf(stderr,"bomb task %u %d %d %x\n",stageClock,
                        int32_t(word(work+16))>>8,int32_t(word(work+20))>>8,word(work+0x58));
            if(viewportStage==9 && word(task+12)==0x023099c0 && word(work+16)==19436*256)
                fprintf(stderr,"room task %u %x %u\n",stageClock,word(work+0x68),
                        unsigned(cell_read<uint8_t>(work+0x213)));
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
                    (kind!=objects::Mine && kind!=objects::WaterWheel && kind!=objects::Piston && kind!=objects::InvertedPiston &&
                     kind!=objects::Crane && kind!=0xae)) continue;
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
        const auto player=cell_read<uint32_t>(guest::usaRev0.playerWork.address);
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
