// Touch and pen use the Windows 8 pointer API on supported Windows 10+ builds.
#include "rom_symbols.hpp"
#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0602
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0602
#endif
#if !defined(WINVER) || WINVER < 0x0602
#undef WINVER
#define WINVER 0x0602
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>
#include <thread>
#include <string_view>

#include "gpu3d.h"
#include "melonds_compute/ComputeHost.h"
#include "margins.hpp"
#include "runner_view.hpp"
#include "../scene_probe.hpp"
#include "../special_stage_targets.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <xinput.h>
#include "controller.hpp"
#include "keyboard.hpp"
#include "display.hpp"
#include "mouse.hpp"
#include "sound.hpp"
#include "modern.hpp"
#include "options.hpp"
#include "pgo.hpp"

// The desktop GL host finishes same-frame readback inside gpu3d.cpp.
void android_finish_scanout() {}
extern "C" void android_map_script() {}
static int probeZone=-1;
static unsigned sweepEnd=0;
static bool pgoSweep=false;
static bool bombProbe=false;
static bool roomProbe=false;
static bool probeSpecial=false, probeAct=false, specialDebug=false;
#ifdef RUSH_CAMPAIGN_QA
#undef near
static void usleep(unsigned us) { Sleep(us/1000); }
constexpr int F_OK=0;
static int access(const char* name,int) {
    return GetFileAttributesA(name)==INVALID_FILE_ATTRIBUTES?-1:0;
}
#include "../scenario.hpp"
#else
extern "C" void android_story_entry(uint32_t* regs) {
    if(probeZone<0 || regs[12]!=0x0203051c || regs[0] || regs[1]!=0x0204d834) return;
    if(sweepEnd) bus_device_write32(9,0x0208fe70,12345);
    bus_device_write16(9,guest::usaRev0.stageSelection.address,(probeSpecial || probeAct || sweepEnd?0:0x200)|probeZone);
    if(probeSpecial) {
        regs[0]=1;
        regs[1]=0x0230c9f4; // USA SpecialStage_Start, same isolated entry as Android.
    }
    probeZone=-1;
}
#endif
int nds_runner_main(int, char**);

namespace {
using Clock = std::chrono::steady_clock;
constexpr int zoomRows[] = {192,240,288,336,384};
bool inBoss=false, zoomChanged=false;
bool performancePreset=false;
int zoom=3, bossZoom=3, framing=0, lcdMode=1;
void cycleZoom() {
    int& preset=inBoss?bossZoom:zoom;
    preset=(preset+1)%5;
    zoomChanged=true;
}
bool quit=false, paced=false, mouseProbe=false;
bool confirmExit=false, padInterrupted=false;
bool sendingTestMouse=false;
HWND window;
desktop::PointerStylus stylus;
desktop::Keyboard keyboard;
UINT32 contactPointer=0;
int wheelDelta=0;
bool contactCancelled=false;
const POINTER_INFO* testPointer=nullptr;

void cancelContact() {
    contactPointer=0;
    stylus.cancel();
    contactCancelled=true;
}
std::vector<uint16_t> replay;
int clientWidth=1280, clientHeight=800;
unsigned replayTick=0;
unsigned trainingTicks=0;
struct Probe { unsigned tick,x,y; };
std::vector<Probe> probes;
bool entered=false, finished=false;

unsigned replayInput(unsigned frame) {
    int timer=int(sonic_arm9_word(guest::usaRev0.stageTimer.address));
    if(!entered && timer==3) {
        // Survey launches can allocate the player at a different address.
        // Keep the canonical Leaf Storm replay's exact start condition.
        const auto player=sonic_arm9_word(guest::usaRev0.playerWork.address);
        entered=sweepEnd ? player>=0x02000000 && player<0x023ff000 : player==0x020907c0;
    }
    if(!entered) {
        auto tap=[frame](unsigned start){return frame-start<4;};
        return tap(330)||tap(920)?8:tap(1040)||tap(1160)?1:0;
    }
    if(finished) return 0;
    if(timer-3<int(replayTick) || timer-3>int(replayTick)+1) {
        fprintf(stderr,"clock discontinuity %u -> %d\n",replayTick,timer);
        quit=true;
        return 0;
    }
    replayTick=timer-3;
    if(sweepEnd) {
        static int lastBombTick=-1;
        if(bombProbe && timer!=lastBombTick) {
            SceneProbe::bombProbe(timer);
            lastBombTick=timer;
        }
        static int lastRoomTick=-1;
        if(roomProbe && timer!=lastRoomTick && timer>=180 && (timer-180)%30==0) {
            SceneProbe::roomProbe(timer);
            lastRoomTick=timer;
        }
        for(auto it=probes.rbegin();it!=probes.rend();++it) {
            if(it->tick>unsigned(timer)) continue;
            if(it->x==65535 && it->y==65535) break;
            const auto player=sonic_arm9_word(guest::usaRev0.playerWork.address);
            if(player>=0x02000000 && player<0x023ff000) {
                bus_device_write16(9,player+0x3c4,2);
                bus_device_write32(9,player+16,it->x<<8);
                bus_device_write32(9,player+20,it->y<<8);
            }
            break;
        }
    }
    return replayTick<replay.size()?replay[replayTick]:0;
}

LRESULT CALLBACK messages(HWND h, UINT msg, WPARAM key, LPARAM data) {
    if(msg==WM_CLOSE) { quit=true; return 0; }
    if(msg==WM_KEYDOWN && !(data & (1<<30))) {
        if(key==VK_F2) lcdMode=(lcdMode+1)%7;
        if(key==VK_F3) framing=(framing+1)%3;
        if(key==VK_F4) cycleZoom();
        if(key==VK_ESCAPE) confirmExit=true;
    }
    if(msg==WM_KEYDOWN || msg==WM_KEYUP || msg==WM_SYSKEYUP) {
        const auto vk=key==VK_SHIFT?MapVirtualKeyW((data>>16)&255,MAPVK_VSC_TO_VK_EX):unsigned(key);
        if(keyboard.key(vk,msg==WM_KEYDOWN,(data&(1<<30))!=0)) return 0;
    }
    auto resizePointer=[h]() {
        RECT rect{};
        GetClientRect(h,&rect);
        stylus.resizeClient(rect.right,rect.bottom);
    };
    if(msg==WM_POINTERCAPTURECHANGED) {
        if(mouseProbe && !testPointer) return 0;
        if(GET_POINTERID_WPARAM(key)==contactPointer) cancelContact();
        return 0;
    }
    if(msg==WM_MOUSEWHEEL) {
        wheelDelta+=GET_WHEEL_DELTA_WPARAM(key);
        return 0;
    }
    if(msg==WM_POINTERDOWN || msg==WM_POINTERUPDATE || msg==WM_POINTERUP) {
        if(mouseProbe && !testPointer) return 0;
        const UINT32 id=GET_POINTERID_WPARAM(key);
        POINTER_INFO pointer{};
        if(testPointer && testPointer->pointerId==id) pointer=*testPointer;
        else if(!GetPointerInfo(id,&pointer)) {
            if(id==contactPointer && msg==WM_POINTERUP) cancelContact();
            return DefWindowProcW(h,msg,key,data);
        }
        if(pointer.pointerType!=PT_TOUCH && pointer.pointerType!=PT_PEN)
            return DefWindowProcW(h,msg,key,data);
        if(pointer.pointerFlags&POINTER_FLAG_CANCELED) {
            if(id==contactPointer) cancelContact();
            return 0;
        }
        POINT pt=pointer.ptPixelLocation;
        if(!ScreenToClient(h,&pt)) return 0;
        if(msg==WM_POINTERDOWN) {
            if((pointer.pointerFlags&POINTER_FLAG_INCONTACT) && !contactPointer && !stylus.holding()) {
                resizePointer();
                if(stylus.onDown(pt.x,pt.y)) contactPointer=id;
            }
        } else if(id==contactPointer) {
            if(msg==WM_POINTERUP) {
                contactPointer=0;
                stylus.onUp(pt.x,pt.y);
            } else if(pointer.pointerFlags&POINTER_FLAG_INCONTACT) {
                stylus.onMove(pt.x,pt.y);
            } else cancelContact();
        }
        // Touch and pen get implicit pointer capture until contact ends.
        // A second contact and pen hover do not move the DS stylus.
        return 0;
    }
    if(msg==WM_LBUTTONDOWN || msg==WM_MOUSEMOVE || msg==WM_LBUTTONUP) {
        if(mouseProbe && !sendingTestMouse) return 0;
        // Windows may also promote a touch or pen packet to a legacy mouse
        // message. Keep a single stylus owner and avoid duplicate taps.
        constexpr ULONG_PTR penOrTouch=0xff515700u;
        if(contactPointer || (ULONG_PTR(GetMessageExtraInfo())&0xffffff00u)==penOrTouch) return 0;
        const int x=int(int16_t(data&0xffff)),y=int(int16_t((uint32_t(data)>>16)&0xffff));
        if(msg==WM_LBUTTONDOWN) {
            resizePointer();
            if(stylus.onDown(x,y) && !mouseProbe) SetCapture(h);
        } else if(msg==WM_MOUSEMOVE) {
            stylus.onMove(x,y);
        } else if(stylus.onUp(x,y) && !mouseProbe && GetCapture()==h) ReleaseCapture();
        return 0;
    }
    if(msg==WM_CAPTURECHANGED || msg==WM_KILLFOCUS || msg==WM_CANCELMODE ||
       (msg==WM_ACTIVATEAPP && !key)) {
        if(msg==WM_KILLFOCUS || msg==WM_ACTIVATEAPP) {
            keyboard.clear();
            padInterrupted=true;
        }
        if(mouseProbe) return 0;
        if(msg!=WM_CAPTURECHANGED || (!contactPointer && stylus.holding()))
            cancelContact();
        return 0;
    }
    return DefWindowProcW(h,msg,key,data);
}

unsigned buttons(int stick,unsigned result,special_stage::Pad& sample,
                 const XINPUT_GAMEPAD* testPad) {
    static auto next=Clock::now();
    static desktop::Controller controller;
    XINPUT_STATE state{};
    if(testPad || Clock::now()>=next) {
        const int previousSlot=controller.slot;
        auto poll=[testPad](DWORD slot,XINPUT_STATE* out)->DWORD {
            if(!testPad) return XInputGetState(slot,out);
            if(slot || testPad->wButtons==0xffff) return ERROR_DEVICE_NOT_CONNECTED;
            out->Gamepad=*testPad;
            return ERROR_SUCCESS;
        };
        if(controller.read(poll,state)) {
            const auto& pad=state.Gamepad;
            constexpr WORD masks[]={XINPUT_GAMEPAD_A,XINPUT_GAMEPAD_B,XINPUT_GAMEPAD_BACK,XINPUT_GAMEPAD_START,
                XINPUT_GAMEPAD_DPAD_RIGHT,XINPUT_GAMEPAD_DPAD_LEFT,XINPUT_GAMEPAD_DPAD_UP,XINPUT_GAMEPAD_DPAD_DOWN,
                XINPUT_GAMEPAD_RIGHT_SHOULDER,XINPUT_GAMEPAD_LEFT_SHOULDER,XINPUT_GAMEPAD_X,XINPUT_GAMEPAD_Y};
            unsigned digital=0;
            for(int i=0;i<12;++i) if(pad.wButtons&masks[i]) digital|=1u<<i;
            sample={digital,pad.sThumbLX,-int(pad.sThumbLY),true};
            if(previousSlot!=controller.slot) padInterrupted=true;
            result|=digital;
            result=controller.directions(result,pad.sThumbLX,pad.sThumbLY,stick);
            if(pad.wButtons&~controller.last&XINPUT_GAMEPAD_LEFT_THUMB) framing=(framing+1)%3;
            if(pad.wButtons&~controller.last&XINPUT_GAMEPAD_RIGHT_THUMB) cycleZoom();
            int step=(pad.bRightTrigger>128)-(pad.bLeftTrigger>128);
            if(step && !controller.trigger) lcdMode=(lcdMode+step+7)%7;
            controller.trigger=step;
            controller.last=pad.wButtons;
        } else next=Clock::now()+std::chrono::seconds(1);
    }
    return result;
}

// Keep buffers alive until the device returns them. Never wait on a missing device.
struct Sound {
    HWAVEOUT device=nullptr;
    struct Buffer { WAVEHDR header{}; short data[4096]; };
    Buffer queue[4]{};
    int pos=0;
    Sound() {
        WAVEFORMATEX fmt{WAVE_FORMAT_PCM,2,32824,32824*4,4,16,0};
        if(waveOutOpen(&device,WAVE_MAPPER,&fmt,0,0,CALLBACK_NULL)!=MMSYSERR_NOERROR) {
            device=nullptr;
            fprintf(stderr,"No Windows audio output\n");
        }
    }
    void push(const short* pcm,int frames) {
        if(!device || !frames) return;
        auto& b=queue[pos];
        auto& h=b.header;
        if(h.dwFlags&WHDR_INQUEUE) return;
        if(h.dwFlags&WHDR_PREPARED) waveOutUnprepareHeader(device,&h,sizeof(h));
        std::copy_n(pcm,frames*2,b.data);
        h={};
        h.lpData=reinterpret_cast<char*>(b.data);
        h.dwBufferLength=frames*4;
        if(waveOutPrepareHeader(device,&h,sizeof(h))==0 && waveOutWrite(device,&h,sizeof(h))==0)
            pos=(pos+1)%4;
    }
    ~Sound() {
        if(!device) return;
        waveOutReset(device);
        for(auto& b:queue) waveOutUnprepareHeader(device,&b.header,sizeof(b.header));
        waveOutClose(device);
    }
};

void present(const uint32_t* image,int cols,int rows,int w,int h,bool menu) {
    BITMAPINFO info{};
    auto& header=info.bmiHeader;
    header.biSize=sizeof(header);
    header.biWidth=cols;
    header.biHeight=-rows;
    header.biPlanes=1;
    header.biBitCount=32;
    desktop::Layout layout(cols,rows,w,h,menu);
    int width=layout.cw,height=layout.ch,x=layout.x(),y=layout.y();
    HDC dc=GetDC(window);
    SetStretchBltMode(dc,COLORONCOLOR);
    StretchDIBits(dc,x,y,width,height,0,0,cols,rows,image,&info,DIB_RGB_COLORS,SRCCOPY);
    if(x>0) {
        PatBlt(dc,0,0,x,h,BLACKNESS);
        PatBlt(dc,x+width,0,w-x-width,h,BLACKNESS);
    }
    if(y>0) {
        PatBlt(dc,0,0,w,y,BLACKNESS);
        PatBlt(dc,0,y+height,w,h-y-height,BLACKNESS);
    }
    ReleaseDC(window,dc);
}
}

int android_frontend() {
    SetProcessDPIAware();
    desktop::Options options;
    const bool testReticle=!replay.empty() && getenv("RUSH_RETICLE_TEST");
    if(testReticle) options.reticle=1;
    unsigned marked=0;
    OptionsExit exitPage;
    bool campaign=false;
#ifdef RUSH_CAMPAIGN_QA
    campaign=scenario.campaign();
#endif
    bool menuProbe=campaign || (replay.empty() && getenv("RUSH_OPTIONS_TEST")!=nullptr);
    const bool keyboardProbe=!campaign && (menuProbe || !replay.empty()) && getenv("RUSH_KEYBOARD_TEST");
    const bool padProbe=menuProbe && !campaign && getenv("RUSH_CONTROLLER_TEST");
    const char* controllerPace=padProbe?getenv("RUSH_CONTROLLER_PACE"):nullptr;
    const bool variableControllerPace=controllerPace && std::string_view(controllerPace)=="variable";
    const bool mapProbe=menuProbe && getenv("RUSH_MAP_QA");
    const bool knucklesProbe=menuProbe && getenv("RUSH_KNUCKLES_QA");
    const bool captureSelection=menuProbe && getenv("RUSH_SELECTION_TEST");
    const bool captureStage=menuProbe && getenv("RUSH_STAGE_TEST");
    const bool captureBossZoom=menuProbe && getenv("RUSH_BOSS_ZOOM_TEST");
    struct ScriptMouse { unsigned frame; int kind,x,y; UINT32 id; };
    POINTER_INPUT_TYPE testPointerType=PT_MOUSE;
    std::vector<ScriptMouse> mouseScript;
    std::vector<unsigned short> script;
    std::vector<XINPUT_GAMEPAD> padScript;
    SceneProbe test;
    test.open(menuProbe && !campaign);
    const bool pacedArena=test.id==31 && getenv("RUSH_ARENA_PACED");
    if(test.id) {
        probeZone=(test.id-1)/4+(((test.id-1)%4==1)?256:0);
        probeSpecial=test.id==4; probeAct=test.id!=31;
    }
    if(menuProbe && !campaign) {
        if(const char* boss=getenv("RUSH_BOSS_TEST"))
            if(*boss>='1' && *boss<='8' && !boss[1]) probeZone=*boss-'1';
        if(const char* stage=getenv("RUSH_SPECIAL_TEST"))
            if(*stage>='1' && *stage<='7' && !stage[1]) {
                probeZone=*stage-'1';
                probeSpecial=true;
            }
        auto f=fopen("options.inputs","rb");
        if(!f) return 1;
        unsigned short key;
        const unsigned cap=(test.id || padProbe || keyboardProbe)?20000u:(mapProbe || knucklesProbe)?5000u:3000u;
        while(script.size()<cap && fread(&key,2,1,f)==1) script.push_back(key);
        fclose(f);
        if(script.empty()) return 1;
        if(padProbe) {
            auto padFile=std::unique_ptr<FILE,decltype(&fclose)>(fopen("controller.inputs","rb"),fclose);
            if(!padFile) return 1;
            padScript.resize(script.size());
            for(auto& pad:padScript) {
                if(fread(&pad.wButtons,2,1,padFile.get())!=1 ||
                   fread(&pad.sThumbLX,2,1,padFile.get())!=1 ||
                   fread(&pad.sThumbLY,2,1,padFile.get())!=1) return 1;
            }
        }
        mouseProbe=getenv("RUSH_MOUSE_TEST")!=nullptr;
        if(mouseProbe) {
            const std::string source=getenv("RUSH_MOUSE_TEST");
            if(source=="touch") testPointerType=PT_TOUCH;
            else if(source=="pen") testPointerType=PT_PEN;
            else if(source!="1") return 1;
            auto mf=fopen("mouse.inputs","r");
            if(!mf) return 1;
            ScriptMouse evt{};
            while(fscanf(mf,"%u%d%d%d%u",&evt.frame,&evt.kind,&evt.x,&evt.y,&evt.id)==5) {
                if(evt.kind<0 || evt.kind>(testPointerType==PT_MOUSE?2:3) || !evt.id ||
                   (!mouseScript.empty() && evt.frame<mouseScript.back().frame) ||
                   mouseScript.size()>=10000) { fclose(mf); return 1; }
                mouseScript.push_back(evt);
            }
            fclose(mf);
            if(mouseScript.empty()) return 1;
        }
    }
    const bool interactivePointer=!menuProbe && replay.empty() && !test.id;
    if(replay.empty()) {
        options.load(lcdMode,framing,zoom,bossZoom);
        clientWidth=options.modes[options.resolution][0];
        clientHeight=options.modes[options.resolution][1];
    }
    if(performancePreset) { zoom=1; lcdMode=0; }
    if(!options.assets()) fprintf(stderr,"Desktop settings artwork missing\n");
    WNDCLASSEXW wc{};
    wc.cbSize=sizeof(wc);
    wc.lpfnWndProc=messages;
    wc.hInstance=GetModuleHandle(nullptr);
    wc.hCursor=LoadCursor(nullptr,IDC_ARROW);
    wc.lpszClassName=L"RushRescreened";
    auto icon=[&](int x,int y) {
        return static_cast<HICON>(LoadImageW(wc.hInstance,MAKEINTRESOURCEW(1),IMAGE_ICON,
            GetSystemMetrics(x),GetSystemMetrics(y),LR_SHARED));
    };
    wc.hIcon=icon(SM_CXICON,SM_CYICON);
    wc.hIconSm=icon(SM_CXSMICON,SM_CYSMICON);
    RegisterClassExW(&wc);
    RECT bounds{0,0,clientWidth,clientHeight};
    AdjustWindowRect(&bounds,WS_OVERLAPPEDWINDOW,FALSE);
    window=CreateWindowW(wc.lpszClassName,L"Sonic Rush Rescreened",
                         WS_OVERLAPPEDWINDOW|(pgoSweep?0:WS_VISIBLE),
                         CW_USEDEFAULT,CW_USEDEFAULT,bounds.right-bounds.left,bounds.bottom-bounds.top,
                         nullptr,nullptr,wc.hInstance,nullptr);
    if(!window) return 1;
    if(replay.empty() && !options.fit(window)) {
        // A handheld work area can be smaller than every framed preset.
        options.mode=desktop::Options::Fullscreen;
        if(!options.fit(window)) return 1;
    }
    timeBeginPeriod(1);
    android_load_framing();
    g_sonic_pc.screen_mode=1;
    nds_gpu3d_set_threaded(true);
    const char* workerSetting=getenv("RUSH_SCANOUT_WORKERS");
    const unsigned lineWorkers=workerSetting && workerSetting[0]>='0' && workerSetting[0]<='3' &&
        !workerSetting[1] ? unsigned(workerSetting[0]-'0') : 3;
    if(const char* rows=getenv("RUSH_GAMEPLAY_ROWS")) {
        const int desired=std::atoi(rows);
        for(int i=0;i<5;i++) if(zoomRows[i]==desired) zoom=i;
    }
    const bool nativeView=getenv("RUSH_NATIVE_VIEW")!=nullptr;
    const char* indexSetting=getenv("RUSH_INDEX_OAM");
    const bool indexOam=!indexSetting || std::string_view(indexSetting)!="0";
    android_index_oam(indexOam);
    std::fprintf(stderr,"scanout config workers=%u index_oam=%d native_view=%d\n",
                 lineWorkers,int(indexOam),int(nativeView));
    nds_gpu2d_set_threaded(false,lineWorkers);
    bool ordered=false;
    auto view=std::make_unique<SingleScreen>();
    std::vector<uint32_t> pauseFrame;
    std::vector<uint32_t> padCursorFrame;
    special_stage::Stylus padStylus;
    unsigned previousScriptKeys=0;
    bool leaving=false;
    SonicScene pointerScene=SonicScene::Other;
    bool pointerOptions=false;
    size_t nextMouse=0;
    if(!getenv("NDS_3D_RENDERER")) nds_gpu3d_set_renderer_preference(NdsGpu3dRendererPolicy::Soft);
    if(!nds_compute_host_start()) return 5;
    struct ComputeScope { ~ComputeScope() { nds_compute_host_stop(); } } compute;
    fprintf(stderr,"polygons=%s\n",nds_compute_host_active()?"compute":"soft");
    desktop::Audio audio(pgoSweep && paced);
    if(pgoSweep && paced && !audio.available) return 6;
    std::unique_ptr<Sound> fallback;
    auto metrics=Clock::now(), lastSubmit=metrics;
    std::vector<double> intervals;
    std::vector<double> coreTimes;
    if(paced) {
        intervals.reserve(replay.size()+1);
        coreTimes.reserve(replay.size());
    }
    const bool training=desktop_pgo::training();
    bool profileStarted=false;
    unsigned samples=0;
    bool measuring=false;
    unsigned late=0;
    std::unique_ptr<desktop::Display> screen;
    std::unique_ptr<desktop::Modern> modern;
    auto activate=[&](int index) {
        modern.reset();
        screen.reset();
        if(!index) {
            if(getenv("RUSH_GDI")) return false;
            screen=std::make_unique<desktop::Display>();
            if(!screen->init(window,options.vsync,options.triple)) { screen.reset(); return false; }
        } else {
            modern=std::make_unique<desktop::Modern>();
            if(!modern->init(window,options.drivers[index],options.vsync,options.triple)) {
                fprintf(stderr,"GPU init failed: %s\n",SDL_GetError());
                modern.reset();
                return false;
            }
        }
        fprintf(stderr,"display vsync=%d pending=%d\n",int(options.vsync),options.triple?2:1);
        options.backend=index;
        fprintf(stderr,"presenter=%s\n",options.drivers[index]);
        return true;
    };
    if(const char* api=getenv("RUSH_GPU"))
        options.backend=!strcmp(api,"vulkan")?2:!strcmp(api,"direct3d12")?1:0;
    if(!activate(options.backend) && !activate(0)) fprintf(stderr,"presenter=GDI\n");
    auto change=[&](int delta) {
        using O=desktop::Options;
        switch(options.cursor) {
            case O::LCD: lcdMode=(lcdMode+delta+7)%7; break;
            case O::Camera: framing=(framing+delta+3)%3; break;
            case O::HudSize: options.hudSize^=1; break;
            case O::PipeStick: options.pipeStick^=1; break;
            case O::BossZoom: bossZoom=(bossZoom+delta+5)%5; break;
            case O::Zoom: zoom=(zoom+delta+5)%5; break;
            case O::Volume: options.volume=(options.volume+delta+6)%6; break;
            case O::Stick: options.stick=(options.stick+delta+3)%3; break;
            case O::Reticle: options.reticle^=1; break;
            case O::Mode: {
                int old=options.mode;
                options.mode=(old+delta+3)%3;
                if(!options.fit(window)) {
                    options.mode=old;
                    options.warn("MODE UNAVAILABLE");
                    return;
                }
                break;
            }
            case O::Resolution:
                if(options.mode==O::Fullscreen) return;
                for(int n=1;n<=O::resolutions;n++)
                    if(options.resize(window,(options.resolution+n*delta+O::resolutions)%O::resolutions)) break;
                break;
            case O::Scale3D: options.scale3D=1+(options.scale3D-1+delta+4)%4; break;
            case O::Supersample: options.samples=1+(options.samples-1+delta+4)%4; break;
            case O::VSync:
            case O::Buffer:
            case O::Backend: {
                int old=options.backend;
                audio.pause();
                auto sync=options.vsync, triple=options.triple;
                if(options.cursor==O::VSync) options.vsync=!sync;
                if(options.cursor==O::Buffer) options.triple=!triple;
                int requested=options.cursor==O::Backend?(old+delta+3)%3:old;
                if(!activate(requested)) {
                    options.vsync=sync;
                    options.triple=triple;
                    if(!activate(old)) activate(0);
                    options.warn("DISPLAY SETTING UNAVAILABLE");
                    return;
                }
                break;
            }
        }
        options.save(lcdMode,framing,zoom,bossZoom);
    };
    HANDLE timer=CreateWaitableTimerExW(nullptr,nullptr,2,TIMER_ALL_ACCESS);
    const bool captureIntro=!replay.empty() && !paced && getenv("RUSH_INTRO_CAPTURE");
    const bool captureResults=!replay.empty() && !paced && getenv("RUSH_RESULTS_CAPTURE");
    const bool phaseProfile=sweepEnd && getenv("RUSH_PHASE_PROFILE");
    const bool timePhases=paced || pacedArena || phaseProfile;
    const bool pgoAudit=pgoSweep && !paced && !training && getenv("RUSH_PGO_AUDIT");
    unsigned resultsStart=0;
    auto deadline=Clock::now();
    bool wasFastBoot=specialDebug;
    unsigned specialIntroFrames=0;
    for(unsigned i=0;!quit;) {
        if(specialDebug && probeZone<0 && view->current()==SonicScene::SpecialStageIntro && specialIntroFrames<96)
            ++specialIntroFrames;
        const bool fastBoot=specialDebug && probeZone>=0;
        const bool settlingIntro=specialDebug && !fastBoot && specialIntroFrames<96;
        if(wasFastBoot && !fastBoot) {
            if(!pgoSweep) SetForegroundWindow(window);
            deadline=Clock::now();
        }
        wasFastBoot=fastBoot;
        const auto startTick=pacedArena?Clock::now():deadline;
        MSG msg;
        while(PeekMessage(&msg,nullptr,0,0,PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        if(quit) break;
        if(confirmExit) {
            confirmExit=false;
            keyboard.clear();
            padStylus.interrupt();
            cancelContact();
            if(GetCapture()==window) ReleaseCapture();
            audio.pause();
            if(MessageBoxW(window,L"Exit Sonic Rush Rescreened?",L"Sonic Rush Rescreened",
                           MB_OKCANCEL|MB_DEFBUTTON2)==IDOK) {
                quit=true;
                break;
            }
            deadline=Clock::now();
            continue;
        }
        while(mouseProbe && nextMouse<mouseScript.size() && mouseScript[nextMouse].frame==i) {
            const auto& evt=mouseScript[nextMouse++];
            if(testPointerType==PT_MOUSE) {
                const UINT message=evt.kind==1?WM_LBUTTONDOWN:evt.kind==2?WM_MOUSEMOVE:WM_LBUTTONUP;
                const WPARAM buttonsMask=evt.kind==0?0:MK_LBUTTON;
                const LPARAM coords=LPARAM(uint16_t(int16_t(evt.x)))|(LPARAM(uint16_t(int16_t(evt.y)))<<16);
                sendingTestMouse=true;
                SendMessageW(window,message,buttonsMask,coords);
                sendingTestMouse=false;
            } else {
                POINTER_INFO test{};
                test.pointerType=testPointerType;
                test.pointerId=evt.id;
                test.pointerFlags=evt.kind==0?POINTER_FLAG_UP:evt.kind==1?
                    POINTER_FLAG_DOWN|POINTER_FLAG_INCONTACT:POINTER_FLAG_UPDATE|POINTER_FLAG_INCONTACT;
                test.ptPixelLocation={evt.x,evt.y};
                ClientToScreen(window,&test.ptPixelLocation);
                const UINT message=evt.kind==1?WM_POINTERDOWN:evt.kind==2?WM_POINTERUPDATE:
                    evt.kind==3?WM_POINTERCAPTURECHANGED:WM_POINTERUP;
                testPointer=&test;
                SendMessageW(window,message,evt.id,0);
                testPointer=nullptr;
            }
        }
        RECT rect;
        GetClientRect(window,&rect);
        int w=rect.right,h=rect.bottom;
        if(!w || !h || (!fastBoot && !settlingIntro && !menuProbe && replay.empty() && (IsIconic(window) || GetForegroundWindow()!=window))) {
            keyboard.clear();
            padStylus.interrupt();
            cancelContact();
            if(!mouseProbe && GetCapture()==window) ReleaseCapture();
            audio.pause();
            Sleep(20);
            deadline=Clock::now();
            continue;
        }
        if(i==0) fprintf(stderr,"client=%dx%d\n",w,h);
        unsigned keyboardKeys=keyboardProbe?0:keyboard.sample();
        unsigned keys=0;
        special_stage::Pad pad;
        if(fastBoot) {
            auto tap=[i](unsigned start){return i-start<4;};
            keys=(tap(330)||tap(920))?8:(tap(1040)||tap(1160)||(i>1200 && i%45<4))?1:0;
        } else
#ifdef RUSH_CAMPAIGN_QA
        if(campaign) keys=scenario.input(i);
        else
#endif
        keys=padProbe?buttons(options.stick,0,pad,&padScript[i]):
             menuProbe?script[i]:replay.empty()?buttons(options.stick,keyboardKeys,pad,nullptr):replayInput(i);
        if(keyboardProbe) {
            const unsigned keyboardScript=padProbe ? script[i] : keys;
            const unsigned controllerKeys=padProbe ? keys : 0;
            constexpr unsigned aliases[]={VK_SPACE,'X',VK_BACK,'P','D','A','W','S','V','Q','E','C',VK_RIGHT,VK_LSHIFT,'Z'};
            for(unsigned bit=0;bit<std::size(aliases);++bit) {
                const unsigned mask=1u<<bit;
                if((previousScriptKeys^keyboardScript)&mask)
                    SendMessageW(window,(keyboardScript&mask)?WM_KEYDOWN:WM_KEYUP,aliases[bit],1);
            }
            if((keyboardScript&0x8000) && !(previousScriptKeys&0x8000))
                SendMessageW(window,WM_KILLFOCUS,0,0);
            previousScriptKeys=keyboardScript;
            keyboardKeys=keyboard.sample();
            keys=keyboardKeys|controllerKeys;
        }
        if(captureBossZoom && (keys&0x8000)) {
            cycleZoom();
            keys&=0x7fff;
        }
        if(zoomChanged) {
            options.save(lcdMode,framing,zoom,bossZoom);
            zoomChanged=false;
        }
        int delta=0;
        keys=options.input(keys,delta);
        options.scrollList(-wheelDelta/WHEEL_DELTA);
        wheelDelta=options.visible?wheelDelta%WHEEL_DELTA:0;
        unsigned touch=0;
        if(interactivePointer || mouseProbe) {
            bool pressed=false;
            if(contactCancelled) options.cancelPointer();
            contactCancelled=false;
            stylus.resizeClient(w,h);
            touch=stylus.poll(0,&pressed);
            if(options.visible) touch=options.pointer(touch,pressed,stylus.holding(),delta);
            else touch=view->touch(touch);
            if(mouseProbe && !probeSpecial && pressed)
                fprintf(stderr,"menu-pointer frame=%u scene=%d touch=%u tx=%u ty=%u settings=%d row=%d delta=%d\n",
                        i,int(view->current()),(touch>>28)&1u,(touch>>12)&255u,(touch>>20)&255u,
                        int(options.visible),options.cursor,delta);
        }
        if(!options.visible || options.sound>=0) pendingOptionSound=options.sound;
        if(delta) {
            change(delta);
            if(options.cursor>=desktop::Options::Resolution) deadline=Clock::now();
            GetClientRect(window,&rect);
            w=rect.right; h=rect.bottom;
        }
        if(test.id) keys=test.input(i,keys,padProbe);
        const auto inputScene=view->current();
        margins::quality.panorama=inputScene==SonicScene::BossBattle ||
            inputScene==SonicScene::BossTransition || inputScene==SonicScene::SpecialStagePlay;
        margins::quality.scale=nativeView?1:options.scale3D;
        margins::quality.samples=nativeView?1:options.samples;
        android_set_reticle(options.reticle!=0);
        margins::captureBossAtStart = (keys & 8) != 0;
        using special_stage::Phase;
        const bool inPipe=inputScene==SonicScene::SpecialStagePlay;
        const bool intro=inputScene==SonicScene::SpecialStageIntro;
        const bool pipePaused=inPipe && stage_pause_active();
        const auto phase=intro?Phase::Intro:
            inPipe?(pipePaused || (keys&special_stage::Start)?Phase::Paused:Phase::Play):Phase::Outside;
        if(padInterrupted) {
            padStylus.interrupt();
            padInterrupted=false;
        }
        const bool liveKeyboard=interactivePointer || keyboardProbe;
        if(liveKeyboard) {
            pad.connected=true;
            pad.buttons=desktop::pipe_buttons(keyboardKeys,pad.buttons);
        }
        const unsigned guestKeys=padStylus.guestKeys(phase,keys,pad,false);
        nds_set_key_mask(~guestKeys&4095);
        // Campaign taps already use native DS map coordinates.
        if(!campaign) keys=view->touch(keys);
        if(!(keys&special_stage::Contact)) keys|=touch;
        const bool pointerOwns=(keys&special_stage::Contact) || stylus.holding();
        // Scripted DS inputs can still advance the intro in legacy replays.
        if(intro && !pointerOwns && !liveKeyboard && !padProbe && (keys&1))
            keys|=special_stage::touch(128,96);
        const bool pointerPriority=options.visible || pointerOwns || (keys&special_stage::Contact);
        const auto touchTarget=phase==Phase::Play && pad.connected && !pointerPriority ?
            special_stage::usa::next_target(sonic_arm9_word,padStylus.targetRequest(pad)) : special_stage::Target{};
        const auto steering=phase==Phase::Play && pad.connected && !pointerPriority ?
            special_stage::usa::steering(sonic_arm9_word,options.pipeStick!=0) : special_stage::Steering{};
        const auto padTouch=padStylus.update(phase,pad,pointerPriority,touchTarget,steering);
        keys|=padTouch;
        nds_set_touch((keys>>12)&255,(keys>>20)&255,keys&(1<<28));
        constexpr uint64_t period=2130ull*263;
        auto target=(scheduler_system_timestamp()/period+1)*period;
        if(training && entered && !profileStarted) {
            desktop_pgo::begin();
            profileStarted=true;
        }
        const auto beforeGuest=timePhases?Clock::now():deadline;
        // Match the standalone melonDS fixture's cosmetic RNG before debris creation.
        if(knucklesProbe && i>=4150 && (sonic_arm9_word(0x022c4da0)&65535)==26)
            bus_device_write32(9,0x0208fe70,12345);
        test.traceContact(target);
        while(scheduler_system_timestamp()<target) {
            if(scheduler_cpu_terminal_halted(0)&&scheduler_cpu_terminal_halted(1)) return 2;
            scheduler_run_round();
        }
        const auto afterGuest=timePhases?Clock::now():deadline;
        if(paced && entered && !finished)
            coreTimes.push_back(std::chrono::duration<double,std::milli>(afterGuest-beforeGuest).count());
        short pcm[4096];
        int frames=nds_spu_read_output(pcm,2048);
        if(pgoAudit && entered) {
            uint32_t hash=2166136261u;
            for(int j=0;j<frames*2;++j) hash=(hash^uint16_t(pcm[j]))*16777619u;
            const auto player=sonic_arm9_word(guest::usaRev0.playerWork.address);
            if(player<0x02000000u || player>=0x023ff000u) return 6;
            fprintf(stderr,"pgo audit tick=%u clock=%u input=%u pcm=%d:%08x x=%u y=%u rings=%u\n",
                    replayTick,sonic_arm9_word(guest::usaRev0.stageTimer.address),keys,frames,hash,
                    sonic_arm9_word(player+16),sonic_arm9_word(player+20),sonic_arm9_word(player+0x3ae)&65535);
        }
        if(menuProbe && options.visible && frames>0) {
            uint32_t hash=2166136261u;
            for(int j=0;j<frames*2;++j) hash=(hash^uint16_t(pcm[j]))*16777619u;
            fprintf(stderr,"options-audio frame=%u cue=%d pcm=%08x\n",i,options.sound,hash);
        }
        rush_hud::gain(pcm,frames*2,options.volume);
        if(!fastBoot && (pacedArena || (!menuProbe && (replay.empty() || paced)))) {
            if(!fallback && !audio.push(pcm,frames,Clock::now()-deadline>std::chrono::milliseconds(13))) {
                if(pgoSweep && paced) return 6;
                audio.pause();
                fallback=std::make_unique<Sound>();
                fprintf(stderr,"audio=waveOut\n");
            }
            if(fallback) fallback->push(pcm,frames);
        }
        int lcd=-1;
        const auto now=std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch());
        auto columns=[&](int rows){return std::clamp((rows*w+h/2)/h,256,WorldViewport::maxWidth);};
        const int grid=menu::mapGrid(w,h);
        const int cardWidth=std::min(448,columns(192));
        auto composite=view->frame(0,lcd,0,now.count(),(grid<<10)|cardWidth,zoomRows[bossZoom]);
        const auto scene=view->current();
        inBoss=scene==SonicScene::BossBattle;
        if(mapProbe && scene==SonicScene::ZoneMap) SceneProbe::mapRoute(i,view->workAddress());
        if(knucklesProbe && i>=4150 && i<=4450) {
            SceneProbe::traceMapDebris(i);
            auto pair=fopen(("native-"+std::to_string(i)+".raw").c_str(),"wb");
            if(!pair) return 1;
            for(int screen=0;screen<2;screen++)
                fwrite(nds_gpu2d_framebuffer(screen),4,256*192,pair);
            fclose(pair);
        }
        transformWork=scene==SonicScene::BossTransition && view->workAddress()>=0x02000000 &&
                      view->workAddress()<=0x023ff424?view->workAddress():0;
        const bool ready=scene==SonicScene::StageReady;
        const int rows=zoomRows[zoom];
        int request=!nativeView && (ready||view->stage())?WorldViewport{columns(rows),rows}.packed():0;
        if(ordered!=bool(request)) {
            ordered=bool(request);
            nds_gpu2d_set_threaded(ordered && lineWorkers!=0,lineWorkers);
        }
        int published=0;
        bool paused=false;
        int pauseBrightness=0;
        auto world=android_world(request,published,framing,paused,view->guestScene()==SonicScene::StageReady,pauseBrightness,options.hudSize!=0);
        auto size=WorldViewport::decode(published);
        bool menu=view->wideMenuWidth()!=0;
        bool expanded=!menu && world && size.width && !ready;
        if(scene==SonicScene::BossBattle && options.ready && stage_pause_active())
            composite=view->bossHints(composite,lcd,zoomRows[bossZoom],framing,lcdMode,options.font);
        auto pixels=menu?view->wideMenu():expanded?world:composite?composite:nds_gpu2d_framebuffer(lcd==1);
        int width=menu?view->wideMenuWidth():expanded?size.width:256;
        int height=menu?view->menuHeight():expanded?size.height:192;
        if(expanded && paused && options.ready) {
            pauseFrame.assign(world,world+width*height);
            SingleScreen::pauseHints(pauseFrame.data(),width,height,0,framing,lcdMode,options.font,pauseBrightness);
            pixels=pauseFrame.data();
        }
        if(!menu && !expanded) {
            view->extendLoading(pixels,cardWidth);
            if(view->wideMenuWidth()) {
                width=view->wideMenuWidth();
                pixels=view->wideMenu();
            }
        }
        // Keep frame dumps out of timed runs. Scene and guest events still reach the trace.
        test.sample(i,int(scene),pacedArena?nullptr:pixels,width,height);
        int exitTick=-1;
        int option=options.ready && scene==SonicScene::Options && lcd==1 ? displayOption(false,&exitTick):0;
        leaving=exitPage.draw(exitTick,options.visible?options.columns:0,options.height,
            [&](uint32_t* dst,int n){std::copy_n(options.canvas.data(),n,dst);});
        if(options.draw(option,w,h,lcdMode,framing,zoom,bossZoom)) {
            menu=true;
            pixels=options.canvas.data(); width=options.columns; height=options.height;
        }
        if(leaving) {
            menu=true;
            pixels=exitPage.frame.data(); width=exitPage.width; height=exitPage.height;
        }
        if(padStylus.visible && scene==SonicScene::SpecialStagePlay &&
           height==192 && width>=256 && !stage_pause_active()) {
            padCursorFrame.assign(pixels,pixels+width*height);
            special_stage::draw_cursor(padCursorFrame.data(),width,
                padStylus.x,padStylus.y);
            pixels=padCursorFrame.data();
        }
        if(keyboardProbe && menuProbe && i>=1500) {
            const auto player=sonic_arm9_word(guest::usaRev0.playerWork.address);
            const bool live=scene==SonicScene::Gameplay && player>=0x02000000 && player<=0x023ffbd0;
            int x=0,y=0;
            if(live) {
                x=int32_t(sonic_arm9_word(player+16))>>8;
                y=int32_t(sonic_arm9_word(player+20))>>8;
            } else if(scene==SonicScene::SpecialStagePlay) {
                const auto work=sonic_arm9_word(0x0231f5c0);
                if(work>=0x02000000 && work<=0x023fffe4) {
                    const auto runner=sonic_arm9_word(work+0x18);
                    if(runner>=0x02000000 && runner<=0x023fffdc)
                        x=int32_t(sonic_arm9_word(runner+0x20));
                }
            }
            fprintf(stderr,"keyboard frame=%u scene=%d pad=%u touch=%u tx=%u ty=%u x=%d y=%d boost=%d pause=%d\n",
                    i,int(scene),keys&4095,(keys>>28)&1,(keys>>12)&255,(keys>>20)&255,x,y,
                    live && (sonic_arm9_word(player+0x32c)&0x80),stage_pause_active());
        }
#ifdef RUSH_CAMPAIGN_QA
        if(campaign) {
            scenario.sample(i,view->guestScene(),lcd,width,nds_gpu2d_framebuffer(0),view->bossOverlayShown());
            if(i>=65000) break;
        }
#endif
        if(menuProbe && !campaign && !test.id && (!mouseProbe || !probeSpecial) && i>=1000 &&
           (knucklesProbe ? i>=4150 && i<=4450 :
            captureStage || i%10==0 || (captureBossZoom && inBoss && i%10<=3) ||
            (captureSelection && scene==SonicScene::CharacterSelect))) {
            fprintf(stderr,"option frame=%u scene=%d native=%d selected=%d row=%d client=%dx%d api=%d\n",
                i,int(scene),option,options.selected,options.cursor,w,h,options.backend);
            if(captureBossZoom && inBoss)
                fprintf(stderr,"boss-zoom frame=%u clock=%u paused=%d preset=%d\n",
                        i,sonic_arm9_word(guest::usaRev0.stageTimer.address),
                        stage_pause_active(),bossZoom);
            fprintf(stderr,"display frame=%u mode=%d caption=%d sync=%d triple=%d\n",i,options.mode,
                    int((GetWindowLongPtr(window,GWL_STYLE)&WS_CAPTION)!=0),int(options.vsync),int(options.triple));
            auto file=fopen(("option-"+std::to_string(i)+".raw").c_str(),"wb");
            if(file) {
                fwrite(&width,4,1,file); fwrite(&height,4,1,file);
                fwrite(pixels,4,width*height,file); fclose(file);
                if(probeSpecial && i%30==0) {
                    auto pair=fopen(("special-"+std::to_string(i)+".raw").c_str(),"wb");
                    if(!pair) return 1;
                    for(int screen=0;screen<2;screen++)
                        fwrite(nds_gpu2d_framebuffer(screen),4,256*192,pair);
                    fclose(pair);
                }
            }
        }
        // The card is on the same DS pixel grid as the world it reveals.
        menu=menu && !ready;
        if(interactivePointer || mouseProbe) {
            using Pointer=desktop::PointerStylus;
            auto mode=Pointer::Disabled;
            if(!leaving && !expanded && !ready) {
                if(scene==SonicScene::SpecialStageIntro) mode=Pointer::SpecialIntro;
                else if(scene==SonicScene::SpecialStagePlay)
                    mode=stage_pause_active()?Pointer::Disabled:Pointer::SpecialTrack;
                else if(menu || lcd==1) mode=Pointer::Menu;
            }
            if(scene!=pointerScene || options.visible!=pointerOptions || mode==Pointer::Disabled) {
                cancelContact();
                options.cancelPointer();
            }
            pointerScene=scene;
            pointerOptions=options.visible;
            stylus.setView(mode,width,height,w,h,menu);
            if(!mouseProbe && !stylus.holding() && GetCapture()==window) ReleaseCapture();
        }
        if((mouseProbe || padProbe || keyboardProbe) && i>=1730) {
            const auto work=sonic_arm9_word(0x0231f5c0);
            const auto player=(work>=0x02000000u && work<=0x023ff000u)?sonic_arm9_word(work+0x18):0;
            const int pipeX=(player>=0x02000000u && player<=0x023ff000u)?int(sonic_arm9_word(player+0x20)):0;
            if(padProbe || keyboardProbe || i%10==0 || (keys&(1u<<28)))
                fprintf(stderr,"%s frame=%u scene=%d down=%u tx=%u ty=%u player_x=%d",
                        padProbe || keyboardProbe?"special-pad":"special-mouse",i,int(scene),(keys>>28)&1u,(keys>>12)&255u,(keys>>20)&255u,pipeX);
            if(padProbe || keyboardProbe) {
                const int state=(player>=0x02000000u && player<=0x023ff000u)?
                    int(sonic_arm9_word(player+0x228)):-1;
                const int step=touchTarget.sequence && state==10?int(sonic_arm9_word(player+0x14c)&65535):-1;
                fprintf(stderr," pause=%d pad=%u width=%d state=%d target=%08x trick=%d",
                        stage_pause_active(),keys&4095u,width,state,touchTarget.id,step);
            }
            if(padProbe || keyboardProbe || i%10==0 || (keys&(1u<<28))) fputc('\n',stderr);
            if((padProbe || keyboardProbe) && inPipe)
                special_stage::usa::trace_action(sonic_arm9_word,i,player,
                    player>=0x02000000u && player<=0x023ff000u?int(sonic_arm9_word(player+0x228)):-1,
                    pad.buttons,guestKeys,padTouch,touchTarget);
        }
        if(menuProbe && !campaign && i+1==script.size()) break;
        if(testReticle && expanded &&
           std::count(pixels,pixels+width*height,0xffffef38u)>=40) {
            ++marked;
            if(marked==1) if(auto file=fopen("reticle.raw","wb")) {
                fwrite(&width,4,1,file);
                fwrite(&height,4,1,file);
                fwrite(pixels,4,width*height,file);
                fclose(file);
            }
        }
        if(fastBoot && i%30!=0) {
            ++i;
            continue;
        }
        bool probe=!pgoSweep && !paced && expanded && replayTick==120;
        const auto beforeDraw=timePhases?Clock::now():deadline;
        const uint32_t* display=pixels;
        int scale=1;
        if(margins::quality.enabled() && !options.visible && !leaving && !nativeView &&
           (expanded || inBoss || scene==SonicScene::SpecialStagePlay || scene==SonicScene::BossTransition))
            scale=rush_detail_frame(display,width,height,expanded,lcd);
        if(modern && !modern->draw(display,width,height,w,h,menu,lcdMode,probe,scale)) {
            fprintf(stderr,"GPU draw failed: %s\\n",SDL_GetError());
            return 5;
        }
        if(captureResults && finished && !resultsStart && scene==SonicScene::Results) resultsStart=i;
        int introFrame=captureIntro && i>=1200 && i<=1610 ? i : 0;
        if(resultsStart && ((i-resultsStart>=60 && i-resultsStart<=160) || (i-resultsStart)%20==0)) introFrame=i;
        if(introFrame) fprintf(stderr,"intro %u %d %d %d %d %u\n",i,int(scene),width,height,int(menu),replayTick);
        if(pgoAudit && entered && (replayTick==36 || replayTick==276 || replayTick+1==sweepEnd)) {
            introFrame=20000+int(replayTick);
            auto raw=fopen(("pgo-world-"+std::to_string(replayTick)+".raw").c_str(),"wbx");
            if(!raw) return 6;
            const int header[]={width,height,lcd};
            const bool wrote=fwrite(header,4,3,raw)==3 &&
                fwrite(pixels,4,width*height,raw)==size_t(width*height) &&
                fwrite(nds_gpu2d_framebuffer(0),4,256*192,raw)==256*192 &&
                fwrite(nds_gpu2d_framebuffer(1),4,256*192,raw)==256*192;
            fclose(raw);
            if(!wrote) return 6;
        }
        if(screen && !screen->draw(display,width,height,w,h,menu,lcdMode,probe,introFrame,scale)) {
            fprintf(stderr,"D3D11 failed, using GDI\n");
            screen.reset();
        }
        if(!modern && !screen) present(display,width*scale,height*scale,w,h,menu);
        if(phaseProfile && entered && scene==SonicScene::Gameplay) {
            auto us=[](auto elapsed){return std::chrono::duration<double,std::micro>(elapsed).count();};
            fprintf(stderr,"phase tick=%u guest_us=%.1f compose_us=%.1f draw_us=%.1f\n",
                    replayTick+3,us(afterGuest-beforeGuest),us(beforeDraw-afterGuest),us(Clock::now()-beforeDraw));
        }
        if(phaseProfile && i%120==119) margins::report();
        if(training && trainingTicks && entered && replayTick+1==trainingTicks &&
           sonic_arm9_word(guest::usaRev0.stageTimer.address)==trainingTicks+3) {
            desktop_pgo::finish();
            fprintf(stderr,"pgo window ticks=%u\n",trainingTicks);
            break;
        }
        if(pacedArena) {
            const auto endTick=Clock::now();
            if(endTick-deadline>std::chrono::milliseconds(23)) {
                auto ms=[](auto elapsed){return std::chrono::duration<double,std::milli>(elapsed).count();};
                fprintf(stderr,"late frame=%u scene=%d wake=%.2f input=%.2f guest=%.2f mix_compose=%.2f draw=%.2f ms\n",
                    i,int(scene),ms(startTick-deadline),ms(beforeGuest-startTick),ms(afterGuest-beforeGuest),
                    ms(beforeDraw-afterGuest),ms(endTick-beforeDraw));
            }
        }
        if(captureIntro && i==1610) break;
        if(i%120==0) fprintf(stderr,"desktop frame=%u scene=%d viewport=%dx%d\n",i,int(scene),size.width,size.height);
        if(!replay.empty()) {
            if(sweepEnd && !pgoSweep) {
                if(entered && replayTick>=sweepEnd) break;
                if(i>4000) return 3;
                ++i;
                continue;
            }
            if(!pgoSweep && !paced && (i==990 || i==1120 || (world && (replayTick==120 || replayTick==900)))) {
                std::string path=std::to_string(world?replayTick:i)+".raw";
                if(auto f=fopen(path.c_str(),"wb")) {
                    fwrite(&width,4,1,f);
                    fwrite(&height,4,1,f);
                    fwrite(pixels,4,width*height,f);
                    fclose(f);
                }
            }
            if(measuring && !finished) {
                auto submitted=Clock::now();
                intervals.push_back(std::chrono::duration<double,std::milli>(submitted-lastSubmit).count());
                lastSubmit=submitted;
            }
            if(paced && entered && !measuring) {
                audio.report("startup");
                measuring=true;
                lastSubmit=metrics=Clock::now();
            }
            const bool endSweep=pgoSweep && entered && replayTick+1==sweepEnd;
            if(!finished && entered && (endSweep ||
               sonic_arm9_word(guest::usaRev0.stageTimer.address)==replay.size()+3)) {
                if(training) desktop_pgo::finish();
                auto player=sonic_arm9_word(guest::usaRev0.playerWork.address);
                fprintf(stderr,"finish clock=%u rings=%u\n",sonic_arm9_word(guest::usaRev0.stageTimer.address),sonic_arm9_word(player+0x3ae)&65535);
                if(testReticle) fprintf(stderr,"reticle frames=%u\n",marked);
                finished=true;
                if(nds_compute_host_active()) {
                    NdsGpu3dProfile gpu{};
                    nds_gpu3d_profile(&gpu);
                    fprintf(stderr,"compute readbacks=%llu failed=%d\n",
                        (unsigned long long)gpu.compute_readback_calls,int(nds_gpu3d_compute_runtime_failed()));
                }
                if(paced) {
                    audio.report("stage");
                    if(intervals.empty() || coreTimes.empty()) return 6;
                    std::sort(intervals.begin(),intervals.end());
                    double coreSum=0;
                    for(double elapsed:coreTimes) coreSum+=elapsed;
                    fprintf(stderr,"core mean_ms=%.3f frames=%zu\n",coreSum/coreTimes.size(),coreTimes.size());
                    fprintf(stderr,"submit p95_ms=%.3f\n",intervals[intervals.size()*95/100]);
                    fprintf(stderr,"submit p99_ms=%.3f max_ms=%.3f over25=%zu\n",
                        intervals[intervals.size()*99/100],intervals.back(),
                        size_t(intervals.end()-std::upper_bound(intervals.begin(),intervals.end(),25.0)));
                    double sec=std::chrono::duration<double>(Clock::now()-metrics).count();
                    fprintf(stderr,"pacing fps=%.3f frames=%u late=%u\n",samples/sec,samples,late);
                }
            }
            if(endSweep) break;
            if(finished && scene==SonicScene::Results && (!resultsStart || i==resultsStart)) {
                fprintf(stderr,"results frame=%u\n",i);
                if(!captureResults) break;
            }
            if(resultsStart && i-resultsStart>=1100) break;
            if(i>10000) return 3;
            if(!paced) { ++i; continue; }
        }
        if(pacedArena && i>=1564) {
            const auto submitted=Clock::now();
            if(i==1564) {
                audio.report("startup");
                lastSubmit=metrics=submitted;
                measuring=true;
            } else {
                intervals.push_back(std::chrono::duration<double,std::milli>(submitted-lastSubmit).count());
                lastSubmit=submitted;
            }
        }
        if(measuring && !finished) {
            ++samples;
            late+=Clock::now()>deadline+std::chrono::milliseconds(17);
        }
        ++i;
        const bool paceController=controllerPace && i>2200;
        if(fastBoot || (menuProbe && !pacedArena && !paceController)) continue;
        if(paceController && i==2201) deadline=Clock::now();
        const int frameNs=variableControllerPace && paceController?
            (i%3==0?28000000:i%3==1?11000000:15000000):16666667;
        deadline+=std::chrono::nanoseconds(frameNs);
        if(Clock::now()>deadline+std::chrono::milliseconds(50)) deadline=Clock::now();
        // Arm a relative high-resolution timer against the absolute guest clock.
        // Avoid the scheduler quantum lost by yielding just before a deadline.
        auto wake=deadline-std::chrono::microseconds(350);
        LARGE_INTEGER due{};
        due.QuadPart=std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-wake).count()/100;
        if(due.QuadPart<0) {
            if(timer && SetWaitableTimer(timer,&due,0,nullptr,nullptr,FALSE))
                WaitForSingleObject(timer,INFINITE);
            else std::this_thread::sleep_until(wake);
        }
        while(Clock::now()<deadline) YieldProcessor();
    }
    if(pacedArena && !intervals.empty()) {
        audio.report("arena");
        std::sort(intervals.begin(),intervals.end());
        const auto elapsed=std::chrono::duration<double>(lastSubmit-metrics).count();
        fprintf(stderr,"arena fps=%.3f intervals=%zu p99_ms=%.3f max_ms=%.3f over25=%zu\n",
                intervals.size()/elapsed,intervals.size(),intervals[intervals.size()*99/100],
                intervals.back(),size_t(intervals.end()-std::upper_bound(intervals.begin(),intervals.end(),25.0)));
    }
    if(timer) CloseHandle(timer);
    timeEndPeriod(1);
    modern.reset();
    DestroyWindow(window);
    return 0;
}

int main(int argc,char** argv) {
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    while(argc>=2) {
        if(std::string_view(argv[1])=="--performance") {
            performancePreset=true;
            ++argv;
            --argc;
        } else if(argc>=3 && std::string_view(argv[1])=="--gpu") {
            std::string value=argv[2];
            if(value=="d3d12") value="direct3d12";
            if(value!="d3d11" && value!="direct3d12" && value!="vulkan") return 1;
            _putenv_s("RUSH_GPU",value.c_str());
            argv+=2;
            argc-=2;
        } else if(argc>=3 && std::string_view(argv[1])=="--special") {
            const char* stage=argv[2];
            if(!stage[0] || stage[1] || stage[0]<'1' || stage[0]>'7') return 1;
            probeZone=stage[0]-'1';
            probeSpecial=true;
            specialDebug=true;
            argv+=2;
            argc-=2;
        } else break;
    }
    paced=getenv("RUSH_PACED")!=nullptr;
    freopen("desktop.log","w",stderr);
    setvbuf(stderr,nullptr,_IONBF,0);
    for(auto key:{"NDS_HOSTPROF","NDS_PROFILE_EMU","NDS_PROFILE_EMU_BUS","NDS_PROFILE_DISPATCH"})
        _putenv_s(key,"off");
    _putenv_s("NDS_GPU2D_THREADED","0");
    if(argc==5 && std::string(argv[2])=="--check-assemblies") {
        const std::string stage=argv[4];
        if(stage.size()!=3 || stage[0]!='z' || stage[1]<'1' || stage[1]>'7' ||
           stage[2]<'1' || stage[2]>'2') return 4;
        probeZone=(stage[1]-'1') | ((stage[2]-'1')<<8);
        auto f=fopen("probe.once","r");
        if(!f) return 4;
        Probe p;
        while(fscanf(f,"%u%u%u",&p.tick,&p.x,&p.y)==3) {
            if(p.x>65535 || p.y>65535 || p.tick>4000 || probes.size()>4000) return 4;
            probes.push_back(p);
        }
        fclose(f);
        f=fopen("sweep.once","r");
        if(!f || fscanf(f,"%u",&sweepEnd)!=1 || !sweepEnd || sweepEnd>2000) return 4;
        fclose(f);
        pgoSweep=getenv("RUSH_PGO_SWEEP")!=nullptr;
        if(pgoSweep) {
            // The sweep marker would activate a separate CPU image/owner consumer.
            if(std::remove("sweep.once") || !probes.empty()) return 4;
        } else paced=false;
        if(getenv("RUSH_SWEEP_2X")) zoom=4;
        bombProbe=stage=="z51" && getenv("RUSH_BOMB_QA");
        roomProbe=stage=="z52" && getenv("RUSH_ROOM_QA");
    }
    if(sweepEnd || (argc==4 && std::string(argv[2])=="--check-leaf")) {
        std::string aspect(argv[3]);
        if(aspect=="4:3") { clientWidth=768; clientHeight=576; }
        else if(aspect=="16:9") { clientWidth=1024; clientHeight=576; }
        else if(aspect!="16:10") return 4;
        auto f=fopen(sweepEnd?"scenario.once":"leaf.inputs","rb");
        if(!f) return 4;
        replay.resize(sweepEnd?4096:6915);
        auto count=fread(replay.data(),1,replay.size()*2,f);
        bool valid=count && !(count&1) && (sweepEnd || count==replay.size()*2) &&
                   fgetc(f)==EOF && !ferror(f);
        replay.resize(count/2);
        fclose(f);
        if(!valid) return 4;
    }
    if(desktop_pgo::training() && (replay.empty() || (sweepEnd && !pgoSweep) || paced ||
       getenv("RUSH_INTRO_CAPTURE") || getenv("RUSH_RESULTS_CAPTURE"))) {
        fputs("Use an unpaced Leaf Storm replay or PGO scenario sweep for training\n",stderr);
        return 4;
    }
    if(const char* limit=getenv("RUSH_PGO_TICKS")) {
        char* end=nullptr;
        const auto ticks=strtoul(limit,&end,10);
        if(!desktop_pgo::training() || *end || ticks<600 ||
           (pgoSweep ? ticks!=sweepEnd || ticks>replay.size() : ticks>=replay.size())) return 4;
        trainingTicks=static_cast<unsigned>(ticks);
    }
    if(pgoSweep && (replay.size()<sweepEnd || (desktop_pgo::training() && !trainingTicks))) return 4;
    const char* savePath=(sweepEnd || specialDebug)?"qa.sav":"rush.sav";
#ifdef RUSH_CAMPAIGN_QA
    if(!getenv("RUSH_CAMPAIGN_TEST")) return 4;
    scenario.id=1;
    scenario.exercise=5;
    if(!scenario.load()) return 4;
    savePath="campaign.sav";
#endif
    android_set_viewport_art(true);
    std::vector<std::string> args={"rush","--interactive","--rom",argc>1?argv[1]:"game.nds",
        "--freebios","--generated-firmware","--boot","direct","--config","game.toml",
        "--save-path",savePath,"--runtime-settings-path","settings.toml","--savestate-dir","states",
        "--no-coverage-manifest","--network","off","--diagnostics","off"};
    std::vector<char*> params;
    for(auto& arg:args) params.push_back(arg.data());
    params.push_back(nullptr);
    return nds_runner_main(int(args.size()),params.data());
}
