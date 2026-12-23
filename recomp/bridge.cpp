#include <jni.h>
#include <algorithm>
#include <cstdlib>
#include <chrono>
#include "gpu3d.h"
#include "margins.hpp"
#include "ComputeHost.h"
void android_compute_report();
#include <unistd.h>
#include <sys/resource.h>
#include <dlfcn.h>
#include <link.h>
#include <pthread.h>
#include <cstdio>
#include <memory>
#include <vector>
#include "audio.hpp"
#include "runner_view.hpp"
#include "scenario.hpp"
#include "story_audit.hpp"
static int requestedBossScale=100;
static int effects, audioRate;
static bool polygons,storyAudit;
static GameAudio stream;
static StoryAudit story;
extern "C" void android_map_script() {
    if(storyAudit) story.chooseScript();
}

static thread_local JNIEnv* env;
static thread_local jobject game;
int nds_runner_main(int, char**);

extern "C" JNIEXPORT jint JNICALL Java_org_rescreened_rush_Game_boot(
    JNIEnv* e, jobject self, jstring directory, jint gpu, jint rate, jboolean raster, jboolean verify) {
    if(verify) setenv("RUSH_COMPARE","1",1);
    polygons=raster;
    effects=gpu;
    audioRate=rate;
    android_effect_mode(effects);
    setenv("NDS_HOSTPROF","off",1);
    // Upstream samples scheduler, bus and dispatch timing even with
    // diagnostics disabled. Android uses the separate frame counters.
    setenv("NDS_PROFILE_EMU","off",1);
    setenv("NDS_PROFILE_EMU_BUS","off",1);
    setenv("NDS_PROFILE_DISPATCH","off",1);
    setenv("NDS_GPU2D_THREADED","0",1);
    env = e;
    game = self;
    auto path = e->GetStringUTFChars(directory, nullptr);
    int rc = chdir(path);
    e->ReleaseStringUTFChars(directory, path);
    if (rc || !freopen("runner.log","w",stderr)) return -1;
    setvbuf(stderr,nullptr,_IONBF,0);
    auto activity=e->GetObjectClass(self);
    requestedBossScale=e->GetIntField(self,e->GetFieldID(activity,"bossScale","I"));
    android_set_viewport_art(e->GetBooleanField(self,e->GetFieldID(activity,"viewportArt","Z")));
    scenario.id=e->GetIntField(self,e->GetFieldID(activity,"scenarioId","I"));
    scenario.exercise=e->GetIntField(self,e->GetFieldID(activity,"exercise","I"));
    storyAudit=!scenario.id && e->GetBooleanField(self,e->GetFieldID(activity,"storyAudit","Z"));
    if(!scenario.load()) return -1;

    std::vector<std::string> args = {"rush","--interactive","--rom","game.nds",
        "--freebios","--generated-firmware","--boot","direct","--config","game.toml",
        "--save-path",scenario.campaign()?"campaign.sav":scenario.id?"qa.sav":storyAudit?"storyqa.sav":"rush.sav","--runtime-settings-path","settings.toml",
        "--savestate-dir","states","--no-coverage-manifest","--network","off",
        "--diagnostics","off"};
    std::vector<char*> argv;
    for (auto& a : args) argv.push_back(a.data());
    argv.push_back(nullptr);
    return nds_runner_main(args.size(), argv.data());
}

// First use of the stage overlays can fault in many disjoint code pages
// during one guest tick. Hint only this library's file-backed executable
// segment during the intro. No pinning, touching guest memory or ROM reads.
static void* warmRunnerCode(void*) {
    setpriority(PRIO_PROCESS,0,10);
    struct Range { off_t offset=0; size_t bytes=0; } code;
    dl_iterate_phdr([](dl_phdr_info* image,size_t,void* arg) {
        const auto pc=reinterpret_cast<uintptr_t>(&warmRunnerCode);
        for(unsigned n=0;n<image->dlpi_phnum;++n) {
            const auto& p=image->dlpi_phdr[n];
            const auto start=image->dlpi_addr+p.p_vaddr;
            if(p.p_type==PT_LOAD && (p.p_flags&PF_X) && (p.p_flags&PF_R) && pc>=start && pc-start<p.p_filesz) {
                *static_cast<Range*>(arg)={off_t(p.p_offset),p.p_filesz};
                return 1;
            }
        }
        return 0;
    },&code);
    Dl_info info{};
    if(!code.bytes || !dladdr(reinterpret_cast<void*>(&warmRunnerCode),&info) || !info.dli_fname)
        return nullptr;
    // Use a bounded scratch buffer instead of populating the entire text
    // mapping in the process. Android may reclaim these file cache pages.
    std::unique_ptr<FILE,decltype(&fclose)> file(fopen(info.dli_fname,"rb"),fclose);
    if(!file || fseeko(file.get(),code.offset,SEEK_SET)) return nullptr;
    unsigned char block[64*1024];
    while(code.bytes) {
        const auto count=std::min(code.bytes,sizeof(block));
        if(fread(block,1,count,file.get())!=count) break;
        code.bytes-=count;
        usleep(2000);
    }
    return nullptr;
}

int android_frontend() {
    pthread_t reader;
    if(!pthread_create(&reader,nullptr,warmRunnerCode,nullptr)) pthread_detach(reader);
    if(polygons) nds_compute_host_start();
    auto cls = env->GetObjectClass(game);
    const bool pacedReplay=env->GetBooleanField(game,env->GetFieldID(cls,"pacedReplay","Z"));
    auto layout = env->GetFieldID(cls,"mode","I");
    auto input = env->GetMethodID(cls,"input","()I");
    auto optionSound = env->GetMethodID(cls,"takeOptionSound","()I");
    auto awaitResume = env->GetMethodID(cls,"awaitResume","()V");
    auto present = env->GetMethodID(cls,"present","([II[SII)I");
    constexpr int pixels = 256*192;
    android_load_framing();
    auto volume=env->GetFieldID(cls,"volume","I");
    auto reticle=env->GetFieldID(cls,"reticle","I");
    auto framingMode=env->GetFieldID(cls,"framingMode","I");
    auto bossZoomRows=env->GetMethodID(cls,"bossZoomRows","()I");
    auto inBoss=env->GetFieldID(cls,"inBoss","Z");
    auto worldViewport=env->GetMethodID(cls,"worldViewport","()I");
    auto mapWidth=env->GetMethodID(cls,"mapWidth","()I");
    int lastMapWidth=0;
    SonicScene lastMapScene=SonicScene::Other;
    const int extra=2*pixels*(1+effects);
    auto video = env->NewIntArray(extra+WorldViewport::maxWidth*WorldViewport::maxHeight);
    bool native=false, init=true;
    double peak=0;
    int late=0;
    auto audio = env->NewShortArray(4096);
    short pcm[4096];
    constexpr uint64_t frame = 2130ull*263;
    using Clock = std::chrono::steady_clock;
    g_sonic_pc.screen_mode=1;
    SingleScreen view;
    auto pauseFilter=env->GetMethodID(cls,"pauseFilter","()I");
    auto glyphs=static_cast<jbyteArray>(env->CallObjectMethod(game,env->GetMethodID(cls,"pauseFont","()[B")));
    unsigned char pauseFont[35*8];
    env->GetByteArrayRegion(glyphs,0,sizeof(pauseFont),reinterpret_cast<jbyte*>(pauseFont));
    env->DeleteLocalRef(glyphs);
    OptionsExit exitPage;
    int previousList=0;
    if(storyAudit && scenario.exercise==1 && !story.loadCatalogue()) return 1;
    auto window = Clock::now();
    double cpu = 0;
    int previous = 0;
    bool orderedLines=false;
    // Leave CPU time for the runner, GL, audio and Android transitions on
    // smaller devices. The runner can still help at the end of each frame.
    const unsigned lineWorkers=std::clamp(sysconf(_SC_NPROCESSORS_ONLN)-3,1L,3L);
    // Use the USA stage clock and player offsets from android/melonds_capture.c.
    // Consume the fixture once so normal launches never inherit replay controls.
    const int ticks=pacedReplay ? int(scenario.pad.size()) : 6915;
    std::vector<uint16_t> route;
    if(auto file=scenario.id || storyAudit ? nullptr : fopen("leaf.once","rb")) {
        unlink("leaf.once");
        route.resize(ticks);
        bool ok=fread(route.data(),2,route.size(),file)==route.size() && fgetc(file)==EOF;
        fclose(file);
        if(!ok || std::any_of(route.begin(),route.end(),[](uint16_t key){return key>4095;})) return 1;
    }
    // Reuse the clock and audio markers with a disposable QA save. Scenario
    // supplies the pad samples. Do not write a per-tick CSV during timing.
    if(pacedReplay && (ticks<=0 || !scenario.probe.empty() || scenario.sweep || !scenario.readyStops.empty())) return 1;
    auto word=[](uint32_t addr) {
        uint32_t x=0;
        bus_debug_copy(9,addr,reinterpret_cast<uint8_t*>(&x),4);
        return x;
    };
    FILE* trace=route.empty()?nullptr:fopen("leaf.csv","w");
    if(trace) fprintf(trace,"tick,x256,y256,ground_speed256,rings\n");
    // The opt-in image audit writes the exact frame sent to the display
    // before scaling. No ADB screenshot timing or rendering barriers.
    std::unique_ptr<FILE,decltype(&fclose)> images(
        scenario.exercise==2 && !pacedReplay && !access("audit.on",F_OK)
            ? fopen("world.bin","wb") : nullptr, &fclose);
    std::unique_ptr<FILE,decltype(&fclose)> ascent(nullptr,&fclose);
    // Short differential replay only. Keep hashing out of performance runs.
    // Checkpoint skip input uses presentation age because the stage timer
    // is frozen during Ready and rewinds when the checkpoint loads.
    int restartKey=-1;
    int restartFull=0;
    if(scenario.id>=1 && scenario.id<=26 && scenario.kind()<2 && scenario.exercise==2 && !pacedReplay)
        if(auto file=fopen("restart.once","r")) {
            if(fscanf(file,"%d",&restartKey)!=1 || restartKey>2) restartKey=-1;
            if(fscanf(file,"%d",&restartFull)!=1) restartFull=0;
            fclose(file);
            unlink("restart.once");
        }
    std::unique_ptr<FILE,decltype(&fclose)> restartFrames(
        restartKey>=0?fopen("restart.bin","wb"):nullptr,fclose);
    const bool latency=scenario.id==1 && scenario.exercise==2 && !access("latency.once",F_OK);
    if(latency) unlink("latency.once");
    unsigned lastImage=0;
    int tick=-1;
    // Only timed replays collect poll-to-submit samples. Include repeated
    // guest ticks because they still consume a display interval.
    unsigned loadingFrames=0;
    bool booting=true;
    // Keep launch attribution out of the timed route and normal play.
    // CPU cost distinguishes guest work from time descheduled or blocked.
    struct EntryPeak {
        unsigned frame=0;
        long long startNs=0, wallUs=0, cpuUs=0;
        long minor=0, major=0;
    } entry;
    auto cpuUs=[](const rusage& r) {
        return 1000000LL*(r.ru_utime.tv_sec+r.ru_stime.tv_sec)
            +r.ru_utime.tv_usec+r.ru_stime.tv_usec;
    };
    std::vector<unsigned> submitUs;
    if(pacedReplay) submitUs.reserve(ticks+128);
    auto mark=[&](const char* event) {
        fprintf(stderr,"route %s ns=%lld\n",event,(long long)std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count());
        if(native) stream.report();
        android_compute_report();
        if(!polygons) fprintf(stderr,"[software] raster=cpu\n");
        if(!submitUs.empty()) {
            std::sort(submitUs.begin(),submitUs.end());
            fprintf(stderr,"poll_submit_us count=%zu p50=%u p95=%u p99=%u\n",
                submitUs.size(),submitUs[submitUs.size()/2],submitUs[submitUs.size()*95/100],
                submitUs[submitUs.size()*99/100]);
        }
    };
    // One-shot emulator probe. Capture the resolved presentation surface
    // every tick in the movie skip and title-to-menu windows.
    const bool titleTest=std::remove("title.once")==0;
    const bool selectionTest=titleTest && std::remove("selection.once")==0;
    const bool entryTest=titleTest && std::remove("entry.once")==0;
    std::vector<uint16_t> entryKeys;
    if(entryTest) {
        std::unique_ptr<FILE,decltype(&fclose)> inputFile(fopen("entry.inputs","rb"),fclose);
        if(!inputFile) return 1;
        entryKeys.resize(2220);
        if(fread(entryKeys.data(),2,entryKeys.size(),inputFile.get())!=entryKeys.size()) return 1;
    }
    std::unique_ptr<FILE,decltype(&fclose)> titleFrames(titleTest?fopen("title.bin","wb"):nullptr,fclose);
    for (unsigned i=0;;++i) {
        int keys = env->CallIntMethod(game,input);
        if (env->ExceptionCheck()) return 1;
        // Park at a completed frame. Neither the replay index nor guest
        // time advances while Android owns focus.
        while (keys < 0) {
            const auto start=Clock::now();
            if (!init) {
                if(native) stream.report();
                stream.close();
                nds_io_flush_cartridge_save();
                fprintf(stderr,"suspend frame=%u clock=%u audio=%s\n",i,word(0x022c4580),
                        native?"aaudio":"fallback");
            }
            env->CallVoidMethod(game,awaitResume);
            if(env->ExceptionCheck()) return 1;
            window+=Clock::now()-start;
            if(!init) fprintf(stderr,"resume frame=%u clock=%u\n",i,word(0x022c4580));
            init=true;
            keys=env->CallIntMethod(game,input);
            if(env->ExceptionCheck()) return 1;
        }
        if(init) {
            native=audioRate && stream.open(audioRate,i!=0);
            init=false;
        }
        if(view.current()==SonicScene::Options) {
            int cue=env->CallIntMethod(game,optionSound);
            if(cue>=0) pendingOptionSound=cue;
        } else pendingOptionSound=-1;
        int config = (keys >> 29) & 3;
        if (config != previous) {
            orderedLines=false;
            nds_gpu2d_set_threaded(config & 1, 2);
            nds_gpu3d_set_threaded(!(config & 2));
            previous = config;
        }
        auto before = Clock::now();
        if(!route.empty() || (pacedReplay && scenario.entered)) {
            // Reproducible menu timing keeps the scheduler at the same
            // point in the guest update when sampling across aspect ratios.
            if(tick<0) {
                const auto pressed=[i](unsigned start){ return i-start<4; };
                keys=pressed(330) || pressed(920) ? 8 : pressed(1040) || pressed(1160) ? 1 : 0;
            }
            // Hold the current mask across repeated vblanks.
            int timer=word(0x022c4580);
            if(tick<0 && timer==3 && (pacedReplay || word(0x0236ac60)==0x020907c0)) {
                if(std::getenv("RUSH_COMPARE")) setenv("RUSH_COMPARE","all",1);
                if(entry.wallUs) fprintf(stderr,
                    "entry_peak frame=%u start_ns=%lld wall_us=%lld cpu_us=%lld minor=%ld major=%ld\n",
                    entry.frame,entry.startNs,entry.wallUs,entry.cpuUs,entry.minor,entry.major);
                mark("begin");
                tick=0;
            }
            if(tick>=0 && tick<ticks) {
                if(timer-3<tick || timer-3>tick+1) {
                    fprintf(stderr,"route aborted at tick %d timer=%d\n",tick,timer);
                    return 1;
                }
                tick=timer-3;
                if(!pacedReplay && tick>=0 && tick<ticks) keys=route[tick];
                else if(tick==ticks) mark("end");
            }
        }
        if(scenario.id) keys=scenario.input(i);
        if(restartFrames && scenario.age>=310 && scenario.age<314) keys=restartKey;
        if(storyAudit && story.advance(i)) keys|=1;
        const int probeTick=latency ? int(word(0x022c4580))-3 : -1;
        if(titleFrames) keys=(i-330<4 || i-920<4) ? 8 : 0;
        if(selectionTest && (i-1040<3 || i-1290<3)) keys=1;
        if(i<entryKeys.size()) keys=entryKeys[i];
        android_set_reticle(env->GetIntField(game,reticle)!=0);
        nds_set_key_mask(~keys & 4095);
        // Campaign confirmation taps already use native DS map coordinates.
        if (!scenario.campaign() && !(scenario.id && scenario.special())) keys=view.touch(keys);
        nds_set_touch((keys>>12)&255,(keys>>20)&255,keys&(1<<28));
        rusage initial;
        // Start at the final menu confirmation. The stage hook can first
        // run inside the same scheduler round as the synchronous asset load.
        const bool profileEntry=pacedReplay && tick<0 && i>=1160 &&
            getrusage(RUSAGE_THREAD,&initial)==0;
        const auto schedulerStart=profileEntry ? Clock::now() : Clock::time_point{};
        auto target = (scheduler_system_timestamp()/frame+1)*frame;
        while (scheduler_system_timestamp()<target) {
            if (scheduler_cpu_terminal_halted(0) && scheduler_cpu_terminal_halted(1)) {
                fprintf(stderr,"Both CPUs halted at frame %u\n",i);
                return 2;
            }
            scheduler_run_round();
        }
        const auto finished=Clock::now();
        if(profileEntry) {
            const auto us=std::chrono::duration_cast<std::chrono::microseconds>(finished-schedulerStart).count();
            rusage end;
            if(us>entry.wallUs && getrusage(RUSAGE_THREAD,&end)==0)
                entry={i,std::chrono::duration_cast<std::chrono::nanoseconds>(schedulerStart.time_since_epoch()).count(),
                       us,cpuUs(end)-cpuUs(initial),end.ru_minflt-initial.ru_minflt,end.ru_majflt-initial.ru_majflt};
        }
        double cost=std::chrono::duration<double,std::milli>(finished-before).count();
        cpu+=cost;
        peak=std::max(peak,cost);
        late+=cost>16.667;
        if (i%120==119) {
            double sec=std::chrono::duration<double>(Clock::now()-window).count();
            fprintf(stderr,"bench config=%d fps=%.2f core_ms=%.3f peak=%.2f late=%d\n",config,120/sec,cpu/120,peak,late);
            if(native) stream.report();
            if(pacedReplay && orderedLines) {
                NdsGpu2dProfile lines{};
                nds_gpu2d_profile(&lines);
                std::fprintf(stderr,"scanout lines=%llu wait_us=%llu drains=",
                    (unsigned long long)lines.threaded_lines,(unsigned long long)(lines.fence_wait_ns/1000));
                for(auto count:lines.fence_drains) std::fprintf(stderr," %llu",(unsigned long long)count);
                std::fputc('\n',stderr);
            }
            android_compute_report();
            peak=0; late=0;
            cpu=0;
            window=Clock::now();
        }
        const int generated = 2*nds_spu_read_output(pcm,2048);
        int samples=generated;
        rush_hud::gain(pcm,samples,env->GetIntField(game,volume));
        if(native && !stream.push(pcm,samples/2)) {
            stream.close();
            native=false;
        }
        if(native) samples=-1;
        else env->SetShortArrayRegion(audio,0,samples,pcm);
        if(trace && tick>=0 && tick<ticks && word(0x022c4580)==tick+4) {
            const auto p=word(0x0236ac60);
            fprintf(trace,"%d,%d,%d,%d,%u\n",tick+1,(int)word(p+16),(int)word(p+20),
                    (int16_t)word(p+0x34),word(p+0x3ae)&65535);
            if(tick+1==ticks) { fclose(trace); trace=nullptr; }
        }
        int active=-1;
        if((!route.empty() || pacedReplay) && tick<ticks && (i%60==0 || (tick>=0 && (tick<5 || tick>=ticks-6)))) {
            const auto player=word(0x0236ac60);
            if(player>=0x02000000 && player<=0x023ffc50 && !(player&3))
                fprintf(stderr,"route frame=%u time=%u tick=%d player=%x x=%d y=%d rings=%u\n",
                i,word(0x022c4580),tick,player,(int)word(player+16),(int)word(player+20),word(player+0x3ae)&65535);
        }
        int mode=env->GetIntField(game,layout);
        const auto now=std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch());
        auto startHandoff=Clock::now();
        const int grid=env->CallIntMethod(game,mapWidth);
        int bossRows=env->CallIntMethod(game,bossZoomRows);
        auto composite=view.frame(mode,active,effects,now.count(),grid,bossRows,requestedBossScale);
        if(!mode && view.current()==SonicScene::BossBattle && stage_pause_active())
            composite=view.bossHints(composite,active,bossRows,env->GetIntField(game,framingMode),
                                     env->CallIntMethod(game,pauseFilter),pauseFont);
        env->SetBooleanField(game,inBoss,view.current()==SonicScene::BossBattle);
        // The DS initializes both LCDs white before the publisher fade.
        // Keep the Android surface black through that initial unclassified
        // interval only. Later Other scenes include real game transitions.
        if(view.current()!=SonicScene::Other) booting=false;
        static constexpr uint32_t black[pixels]={};
        if(booting) composite=black;
        // The unclassified interscene covers the synchronous overlay and
        // stage asset loads. Bound it so unsupported screens cannot keep
        // the extra reserve indefinitely.
        if(view.current()==SonicScene::Other) ++loadingFrames;
        else loadingFrames=0;
        if(native) stream.setLoading(loadingFrames>=2 && loadingFrames<=120,
                                    view.current()==SonicScene::StageReady,
                                    view.current()==SonicScene::TitleScreen);
        transformWork=!mode && view.current()==SonicScene::BossTransition &&
                      view.workAddress()>=0x02000000 && view.workAddress()<=0x023ff424 ?
                      view.workAddress():0;
        if(scenario.ascent && transformWork && active>=0) {
            const int height=int(word(transformWork+0xbd8));
            if(height>=-32*4096 && height<=32*4096 && (height!=0 || ascent)) {
                if(!ascent) ascent.reset(fopen("ascent.bin","wb"));
                if(ascent) {
                    const int header[]={int(i),active,height};
                    fwrite(header,sizeof(header),1,ascent.get());
                    fwrite(nds_gpu2d_framebuffer(active),4,256*192,ascent.get());
                }
            }
        } else if(ascent) {
            ascent.reset();
            fprintf(stderr,"ascent complete\n");
        }
        int wideMap=view.wideMenuWidth();
        if(scenario.id && scenario.kind()==2 && !scenario.exercise &&
           view.current()==SonicScene::BossBattle && word(0x022c4580)<45) {
            fprintf(stderr,"boss-panel %u %u %d %d %x %x %d\n",i,word(0x022c4580),
                    rush_boss_panel(nds_gpu2d_framebuffer(active==0)),view.bossOverlayShown(),
                    nds_gpu2d_read(0x0400006c,2),nds_gpu2d_read(0x0400106c,2),wideMap);
        }
        if(titleFrames && (entryTest ? i>=1480 : selectionTest ? i>=1290 : (i<=590 || i>=900))) {
            const int w=wideMap?wideMap:256;
            const int h=wideMap?view.menuHeight():192;
            const auto* src=wideMap?view.wideMenu():composite?composite:nds_gpu2d_framebuffer(active==1);
            const int header[]={int(i),int(view.current()),active,w,h};
            fwrite(header,sizeof(header),1,titleFrames.get());
            fwrite(src,4,w*h,titleFrames.get());
            if(i==(entryTest?entryKeys.size()-1:selectionTest?1414:1100)) { titleFrames.reset(); fprintf(stderr,"title complete\n"); }
        }
        if(storyAudit) story.sample(i,view,active,composite);
        if(wideMap!=lastMapWidth || (wideMap && view.current()!=lastMapScene)) {
            fprintf(stderr,"%s panorama width=%d scene=%d\n",view.menuHeight()==192?"map":"menu",wideMap,int(view.current()));
            lastMapWidth=wideMap;
            lastMapScene=view.current();
        }
        int publishedViewport=0;
        // The world request takes effect at the next scanline zero. Arm it
        // during StageReady so the first gameplay frame is already expanded.
        const bool ready=view.current()==SonicScene::StageReady;
        int request=!mode && !(config&1) && (ready || view.stage())?env->CallIntMethod(game,worldViewport):0;
        if(orderedLines != (request != 0)) {
            orderedLines = request != 0;
            nds_gpu2d_set_threaded(orderedLines,lineWorkers);
        }
        bool pauseHud=false;
        const auto* world=android_world(request,publishedViewport,env->GetIntField(game,framingMode),pauseHud,view.guestScene()==SonicScene::StageReady);
        if(ready) { world=nullptr; publishedViewport=0; }
        const auto viewport=WorldViewport::decode(publishedViewport);
        const int width=viewport.width;
        if(scenario.id && ready && view.guestScene()==SonicScene::Gameplay)
            fprintf(stderr,"ready handoff frame=%u width=%d\n",i,wideMap?wideMap:256);
        if(scenario.id) scenario.sample(i,view.guestScene(),active,ready?(wideMap?wideMap:256):width,
                composite?composite:nds_gpu2d_framebuffer(active==1?1:0));
        if(latency && world && probeTick>=80 && probeTick<=112) {
            auto digest=[](const void* p,size_t n) {
                auto bytes=static_cast<const unsigned char*>(p);
                unsigned hash=0;
                while(n--) hash=(hash^*bytes++)*16777619u;
                return hash;
            };
            fprintf(stderr,"response %d,%d,%u,%u,%u,%d\n",probeTick,keys&4095,
                word(word(0x0236ac60)+20),digest(world,4*viewport.pixelCount()),
                digest(pcm,generated*sizeof(*pcm)),generated/2);
        }
        if(images && world && view.stage()) {
            const unsigned clock=word(0x022c4580);
            if(clock>=60 && clock!=lastImage && (clock==60 || clock%600==0 || clock==6410 ||
                                     clock==6918 || clock==7205)) {
                const unsigned header[]={clock,unsigned(width),unsigned(viewport.height)};
                fwrite(header,sizeof(header),1,images.get());
                fwrite(world,4,viewport.pixelCount(),images.get());
                fflush(images.get());
                lastImage=clock;
            }
        }
        if(!mode && !world && !wideMap && active>=0 && !view.bossPanel()) {
            view.extendLoading(composite?composite:nds_gpu2d_framebuffer(active==1),grid&1023);
            wideMap=view.wideMenuWidth();
        }
        if(restartFrames && scenario.age>=245) {
            const int w=wideMap?wideMap:world?width:256;
            const int h=wideMap?view.menuHeight():world?viewport.height:192;
            const auto* src=wideMap?view.wideMenu():world?world:composite?composite:nds_gpu2d_framebuffer(active==1);
            const int header[]={scenario.age,int(view.current()),w,h,keys&4095};
            fwrite(header,sizeof(header),1,restartFrames.get());
            if(restartFull) {
                fwrite(src,sizeof(uint32_t),w*h,restartFrames.get());
            } else {
                uint32_t sample[48][64];
                for(int y=0;y<48;++y) for(int x=0;x<64;++x)
                    sample[y][x]=src[((2*y+1)*h/96)*w+(2*x+1)*w/128];
                fwrite(sample,sizeof(sample),1,restartFrames.get());
            }
            if(scenario.age>=650) restartFrames.reset();
        }
        if(wideMap)
            env->SetIntArrayRegion(video,extra,wideMap*view.menuHeight(),reinterpret_cast<const jint*>(view.wideMenu()));
        else if(world)
            env->SetIntArrayRegion(video,extra,viewport.pixelCount(),reinterpret_cast<const jint*>(world));
        if(request && i%300==0) fprintf(stderr,"world frame=%u width=%d rows=%d\n",i,width,viewport.height);
        for(int lcd=0;lcd<2;++lcd) {
            // Software world frames already contain the resolved native pixels.
            if(wideMap || (world && !effects)) break;
            if(!world && active>=0 && active!=lcd) continue;
            const auto *base=composite?composite:nds_gpu2d_framebuffer(lcd);
            for(int plane=0;plane<=effects;++plane) {
                const auto *src=booting ? black : plane ? android_effect_plane(lcd,plane==2) : base;
                env->SetIntArrayRegion(video,(plane*2+lcd)*pixels,pixels,
                    reinterpret_cast<const jint*>(src));
            }
        }
        if(view.bossPanel())
            env->SetIntArrayRegion(video,extra,256*47,reinterpret_cast<const jint*>(view.bossPanel()));
        auto submitted=Clock::now();
        margins::handoff+=std::chrono::duration<double,std::milli>(submitted-startHandoff).count();
        const bool dialog=view.current()==SonicScene::ZoneDialog && mode==0 && !wideMap;
        // Ready is a resolved canvas, but shares gameplay LCD pitch.
        int display=wideMap?-((1<<20)|(ready?1<<22:0)|(view.menuHeight()<<10)|wideMap):
                          world?-viewport.packed():active+(view.bossPanel()?2:dialog && active>=0?4:0);
        int exitTick=-1;
        const int option = world && pauseHud ? 2 :
            !wideMap && active==1 && view.current()==SonicScene::Options ? displayOption(false,&exitTick) :
            !wideMap && !world && active==1 && view.current()==SonicScene::Other ? displayOption(true) : 0;
        // Java composes the list in the persistent extra plane. Read it
        // once on Back, before the next menu can overwrite that plane.
        if(exitPage.draw(exitTick,previousList&1023,(previousList>>10)&1023,
                [&](uint32_t* dst,int n){env->GetIntArrayRegion(video,extra,n,reinterpret_cast<jint*>(dst));})) {
            display=-((1<<20)|(exitPage.height<<10)|exitPage.width);
            env->SetIntArrayRegion(video,extra,int(exitPage.frame.size()),
                                   reinterpret_cast<const jint*>(exitPage.frame.data()));
        }
        const int shown=env->CallIntMethod(game,present,video,display,audio,samples,option);
        previousList=option>2 && shown<-1?-shown:0;
        if(pacedReplay && tick>=0 && tick<ticks)
            submitUs.push_back(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-before).count());
        scenario.captureReady(view.current());
        margins::paced+=std::chrono::duration<double,std::milli>(Clock::now()-submitted).count();
        if(i%120==119) margins::report();
        if (env->ExceptionCheck()) return 1;
        if (i%300==0) fprintf(stderr,"frame %u lcd %d samples %d play=%d\n",
            i,active,generated,view.playing());
    }
}
