#pragma once
#include "rom_symbols.hpp"
#include "portal_probe.hpp"
// Local test fixture only. Never enabled outside an explicitly isolated run.
struct SceneProbe {
    int id=0,portalMode=0;
    PortalProbe portal;
    unsigned entered=0;
    unsigned arenaHp=0,arenaScript=0;
    bool arenaSeeded=false, lastLife=false, portalExit=false;
    unsigned fallFrame=0;
    FILE* log=nullptr;
    void open(bool allowed) {
        if(!allowed) return;
        if(auto f=fopen("scene.once","r")) {
            if(fscanf(f,"%d",&id)!=1) id=0;
            if(id==1 && (fscanf(f,"%d",&portalMode)!=1 || portalMode<1 || portalMode>4)) portalMode=0;
            if(id==1 && portalMode>=3) {
                lastLife=portalMode==3;
                portalExit=portalMode==4;
                portalMode=0;
            }
            if(id==31 && (fscanf(f,"%u",&arenaHp)!=1 || arenaHp>8)) arenaHp=0;
            if(id==31 && arenaHp && fscanf(f,"%u",&arenaScript)!=1) arenaScript=0;
            fclose(f);
            std::remove("scene.once");
            if(id) log=fopen("scene.csv","w");
            if(!log) id=0;
        }
    }
    static void mapRoute(unsigned i,unsigned p) {
        if(p>=0x02000000 && p<0x023fe000 && sonic_arm9_word(p+0x101c)==p+4) {
            auto r=[](unsigned a){return sonic_arm9_word(a);};
            // The private Sonic route starts from earned Night Carnival.
            // Reveal only the in-memory map layer, never save progression.
            if(i==1490 && r(p+4)==177 && r(p+8)==34) {
                for(unsigned n:{7,8,9,12,13,14}) {
                    const auto state=p+0x674+n*16+12;
                    if(r(state)==3) bus_device_write16(9,state,n==7||n==9?2:0);
                }
                for(unsigned path=3;path<=8;++path) {
                    const auto group=p+0x784+path*100;
                    const unsigned count=r(group);
                    if(count<=24) for(unsigned j=1;j<=count;++j)
                        bus_device_write16(9,group+4*j,0);
                }
            }
            if(i==1520) {
                const auto nodes=p+0x674;
                for(unsigned n=0;n<17;++n) {
                    const auto node=nodes+16*n;
                    fprintf(stderr,"map-node %u %d %d %u %u\n",n,int(r(node)),int(r(node+4)),
                            r(node+8),r(node+12));
                }
                for(unsigned n=0;n<8;++n)
                    fprintf(stderr,"map-label %u %u\n",n,r(0x023162f8+4*n));
                for(unsigned n=0;n<22;++n) {
                    const auto group=nodes+0x110+n*100;
                    const auto count=std::min(r(group),8u);
                    for(unsigned j=0;j<count;++j)
                        fprintf(stderr,"map-dot %d %d %u\n",int(r(group+36+8*j)),
                                int(r(group+40+8*j)),r(group+4+4*j));
                }
                for(unsigned n=0;n<7;++n) {
                    const auto cloud=nodes+0xf94+16*n;
                    fprintf(stderr,"map-cloud %u %d %d %u\n",n,int(r(cloud)),
                            int(r(cloud+4)),r(cloud+12));
                }
            }
            if(i>=1520 && i%10==0)
                fprintf(stderr,"map-phase %u %u\n",i,r(p+0x674+0x131c));
            fprintf(stderr,"pos %u %u %u %d %d\n",i,r(p+4),r(p+8),
                    int32_t(r(p+0x199c))>>12,int32_t(r(p+0x19a0))>>12);
        }
    }

    static void traceMapDebris(unsigned frame) {
        const auto tail=sonic_arm9_word(0x022b4580);
        auto task=sonic_arm9_word(0x022b457c);
        for(int i=0;i<256 && task!=tail && task>=0x02000000 && task<=0x023fffe4;
            ++i,task=sonic_arm9_word(task+4)) {
            if(sonic_arm9_word(task+8)!=0x02061701 || (sonic_arm9_word(task+0x14)&1)) continue;
            const auto work=sonic_arm9_word(task+16);
            if(work<0x02000000 || work>0x023ffea0) return;
            fprintf(stderr,"map debris %u %u",frame,sonic_arm9_word(work+0xc));
            for(int n=0;n<6;++n)
                fprintf(stderr," %d %d",int32_t(sonic_arm9_word(work+0xc8+8*n))>>8,
                                        int32_t(sonic_arm9_word(work+0xcc+8*n))>>8);
            fputc('\n',stderr);
            return;
        }
    }

    static void bombProbe(unsigned tick) {
        if(tick!=125 && tick!=178) return;
        const auto tail=sonic_arm9_word(0x022b4580);
        auto task=sonic_arm9_word(0x022b457c);
        for(int i=0;i<256 && task!=tail && task>=0x02000000 && task<=0x023fffe4;
            ++i,task=sonic_arm9_word(task+4)) {
            const auto work=sonic_arm9_word(task+16);
            if(work<0x02000000 || work>0x023ffe00) continue;
            if(tick==178) {
                const auto state=sonic_arm9_word(work+0x68);
                const auto collision=sonic_arm9_word(work+0x58);
                if(state!=0x022ff770 || collision&0x100) continue;
                bus_device_write32(9,work+0x58,collision|1);
                fprintf(stderr,"bomb contact seeded %u\n",tick);
                return;
            }
            if(sonic_arm9_word(work+16)!=16764*256) continue;
            const auto entry=sonic_arm9_word(work+0x1e0);
            if(entry<0x02000000 || entry>0x023fffec || (sonic_arm9_word(entry)>>16)!=0xc) continue;
            // Start at the native BombHawk release frame. The actual bomb
            // spawn, collision, blast and screen flash all run in the guest.
            bus_device_write32(9,work+0x68,0x02300338);
            bus_device_write32(9,work+8,96);
            bus_device_write32(9,work+0x1f4,sonic_arm9_word(work+0x1f4)&~1u);
            bus_device_write16(9,work+0xa2,0xc0);
            fprintf(stderr,"bomb release seeded %u\n",tick);
            return;
        }
    }

    static void roomProbe(unsigned tick) {
        const auto tail=sonic_arm9_word(0x022b4580);
        auto task=sonic_arm9_word(0x022b457c);
        for(int i=0;i<256 && task!=tail && task>=0x02000000 && task<=0x023fffe4;
            ++i,task=sonic_arm9_word(task+4)) {
            const auto work=sonic_arm9_word(task+16);
            if(work<0x02000000 || work>0x023ffd80 || sonic_arm9_word(work+0x68)!=0x023090e8) continue;
            const auto x=sonic_arm9_word(work+16)>>8;
            if(x<19308 || x>19676) continue;
            const auto enemy=sonic_arm9_word(work+8);
            if(enemy<0x02000000 || enemy>0x023ffea8) continue;
            const auto flags=sonic_arm9_word(enemy+0x54);
            if(flags&4) continue;
            bus_device_write32(9,enemy+0x54,flags|4);
            fprintf(stderr,"room defeat seeded %u %u\n",tick,x);
            return;
        }
    }

    // Stage boot fixture. Physical DS buttons only, including the four beam sweeps.
    static unsigned fullFight(unsigned f) {
        constexpr unsigned right=16, left=32, down=128;
        const unsigned jump=1+(f&1);
        if(f<9942) {
            struct Step { unsigned until, buttons; };
            const Step steps[]={
                {2500,jump},{3600,jump|right},{3655,jump|left},{4015,jump},
                {4412,jump|right},{4770,jump},{4836,jump|left},{4920,jump|right},
                {5220,jump},{5440,jump|right},{5470,down},{5475,down|jump},
                {5765,jump|right},{5991,down},{5992,down|jump},{6240,jump|right},
                {6960,jump|left},{7690,jump|right},{8300,jump|left},{8580,jump|right},
                {9010,jump|left},{9450,jump|right},{9942,jump|left}
            };
            for(auto step:steps) if(f<step.until) return step.buttons;
        }
        // Alternate acceleration and coasting to stay inside the moving gap.
        auto sweep=[f](unsigned start, unsigned direction) {
            return f>=start && (f<start+34 || (f-start-34)%18>=5) ? direction : 0u;
        };
        if(f<10237) return f<9987 ? right : 0;
        if(f<10294) return right;
        if(f<10398) return f>=10304 && (f-10304)%18<13 ? right : 0;
        if(f<10579) return sweep(10438,left);
        if(f<10762) return f<10597 ? left : sweep(10631,right);
        if(f<10946) return f<10793 ? right : sweep(10832,left);
        if(f<11410) return jump|left;
        if(f<11880) return jump|right;
        if(f<12120) return jump|left;
        if(f<12380) return jump|right;
        if(f<12520) return jump|left;
        if(f<12952) return jump|(((f-12520)%260<130) ? right : left);
        if(f<13020) return left;
        if(f<13100) return jump|left;
        if(f<13434) return jump|right;
        if(f<13750) return down;
        if(f<13755) return down|jump;
        if(f<13961) return jump|right;
        return jump;
    }

    unsigned input(unsigned frame,unsigned keys,bool liveSpecial=false) {
        if(!id || frame<1200) return keys;
        const auto t=sonic_arm9_word(guest::usaRev0.stageTimer.address), p=sonic_arm9_word(guest::usaRev0.playerWork.address);
        if(lastLife) {
            if(!fallFrame && t==90 && p>=0x02000000 && p<=0x023ff000) {
                fallFrame=frame;
                bus_device_write16(9,0x022c45a4,sonic_arm9_word(0x022c45a4)&0xff00);
                bus_device_write32(9,p+20,4500*256);
            }
            return 0;
        }
        if(id==4) return frame>=1755 && frame%45<5 ? (1<<28)|(128<<12)|(96<<20)|1 : 0;
        if(id==31) {
            // Seed a late attack once. Guest code handles contact, damage and victory.
            if(!arenaHp) return 0;
            if(arenaHp<8 && !arenaSeeded && t==1 && sonic_arm9_word(0x02369ac8)==0x80008) {
                bus_device_write16(9,0x02369ac8,arenaHp);
                arenaSeeded=true;
            }
            if(arenaScript!=1) return keys;
            if(frame<1570) return 0;
            if(arenaHp==8) return fullFight(frame);
            if(arenaHp==1) return 1+(frame&1);
            if(arenaHp==2) return (frame-1570)%10<5;
            return keys;
        }
        if(id==1 && portalMode) return portal.input(frame,t,p,portalMode,log);
        if(id==1 && (sonic_arm9_word(0x022c4578)&64) && !entered) entered=frame;
        if(liveSpecial && id==1 && entered) return keys;
        // Use a live portal so the guest can restore the act after GO BACK.
        if(portalExit && entered && frame>=entered+560) {
            // Quit the unearned challenge, then quit the resumed act.
            const unsigned age=frame-entered;
            for(unsigned pause:{920u,1420u}) {
                if(age-pause<4) return 8;
                if(age-pause-60<4) return 128;
                if(age-pause-120<4) return 1;
            }
            return 0;
        }
        if(entered && !(sonic_arm9_word(0x022c4578)&64)) return 0;
        if(entered) return (frame%45<6?(1<<28)|(128<<12)|(96<<20):0)|(frame%30<4);
        if(p<0x02000000 || p>0x023ff000 || !t) return 0;
        if(id==1) {
            if(t==235) bus_device_write16(9,p+0x350,4096);
            if(t>=150 && t<=235) {
                bus_device_write32(9,p+16,(t<235?12448:12608)*256);
                bus_device_write32(9,p+20,2350*256);
            }
            return t>=245?2048:0;
        }
        int x=0,y=0;
        switch(id) {
            case 5:x=3816;y=2112;break;
            case 6:x=8180;y=1982;break;
            case 9:x=20816;y=3740;break;
            case 10:x=8056;y=4270;break;
            case 17:x=4912;y=2160;break;
            case 18:x=4080;y=2550;break;
            case 21:x=11456;y=544;break;
            case 22:x=23672;y=1952;break;
            case 25:x=12648;y=3000;break;
            case 26:x=17792;y=1856;break;
            default:return keys;
        }
        if(t>=10 && t<=670) {
            int step=std::clamp(int(t),430,670)-536;
            bus_device_write16(9,p+0x3c4,2);
            bus_device_write32(9,p+16,(x+2*step)*256);
            bus_device_write32(9,p+20,(y-100+(step+26)*3/2)*256);
        }
        return 0;
    }
    // Sample the first contact between scheduler rounds. The usual host
    // snapshot can precede the orbit update within this guest tick.
    void traceContact(uint64_t target) {
        if(id!=1) return;
        auto clock=sonic_arm9_word(guest::usaRev0.stageTimer.address);
        const bool returning=portalMode && (clock==504 || clock==964);
        if(!returning && (clock<236 || clock>238) &&
           (!portalMode || clock<695 || clock>963)) return;
        int lastX=0,lastY=0;
        unsigned lastTick=0;
        while(scheduler_system_timestamp()<target) {
            if(scheduler_cpu_terminal_halted(0) && scheduler_cpu_terminal_halted(1)) return;
            scheduler_run_round();
            const unsigned tick=sonic_arm9_word(guest::usaRev0.stageTimer.address);
            if(returning && (tick!=clock || sonic_arm9_word(0x022c4578)!=1)) continue;
            unsigned p=sonic_arm9_word(guest::usaRev0.playerWork.address);
            if(p<0x02000000 || p>0x023ff000) continue;
            if(portalMode && tick==695) {
                portal.approach(p);
                continue;
            }
            int x=int(sonic_arm9_word(p+16))/256,y=int(sonic_arm9_word(p+20))/256;
            if(x==lastX && y==lastY && tick==lastTick) continue;
            if(returning)
                fprintf(stderr,"portal-return %u %d %d %u\n",tick,x,y,sonic_arm9_word(p+0x3e8));
            else
                fprintf(stderr,"orbit %u %d %d\n",tick,x,y);
            lastX=x;
            lastY=y;
            lastTick=tick;
        }
    }
    void sample(unsigned frame,int scene,const uint32_t* pixels,int w,int h) {
        if(!id || frame<1100) return;
        auto t=sonic_arm9_word(guest::usaRev0.stageTimer.address),p=sonic_arm9_word(guest::usaRev0.playerWork.address);
        const bool live=p>=0x02000000 && p<=0x023ff000;
        fprintf(log,"%u,%u,%d,%u,%d,%d,%u,%u,%d,%d\n",frame,t,scene,sonic_arm9_word(0x022c4578),
          live?int(sonic_arm9_word(p+16))/256:0,live?int(sonic_arm9_word(p+20))/256:0,
          id==31 && arenaHp?sonic_arm9_word(0x02369ac4):live?sonic_arm9_word(p+0x3e8):0,
          id==31 && arenaHp?sonic_arm9_word(0x02369ac8):live?sonic_arm9_word(p+0x3f4):0,w,h);
        if(frame%30==0) fflush(log);
        if(id==31 && frame%60==0) {
            NdsGpu3dProfile gpu{};
            nds_gpu3d_profile(&gpu);
            fprintf(stderr,"arena frame=%u raster=%u reads=%llu wait_ns=%llu failed=%d\n",frame,
                unsigned(nds_gpu3d_output_width()),(unsigned long long)gpu.compute_readback_calls,
                (unsigned long long)gpu.compute_readback_ns,int(nds_gpu3d_compute_runtime_failed()));
        }
        bool save=id==4?(frame==2300||frame==2550):id==31?((frame>=1600&&frame<=(arenaHp?5000u:2450u)&&frame%50==0) || (arenaHp && frame>5000 && frame%250==0)):
                  id!=1&&(t==510||t==536||t==590||t==641);
        if(portalExit && entered) {
            const auto age=frame-entered;
            if(age%10==0) fprintf(stderr,"exit-check %u %u %u %u %u\n",age,
                sonic_arm9_word(0x022c4588)&65535, sonic_arm9_word(0x022c45a4)&255,
                sonic_arm9_word(0x022c468c)>>24,sonic_arm9_word(0x022c4578));
            save=age>=900 && age<=1780 && age%20==0;
        }
        if(lastLife) save=fallFrame && frame-fallFrame<=920 && (frame-fallFrame)%5==0;
        if(save && pixels && w && h) {
            char path[48];
            snprintf(path,sizeof path,"probe%u.raw",portalExit?frame-entered:lastLife?frame-fallFrame:id==4||id==31?frame:t);
            if(auto f=fopen(path,"wb")) {
                fwrite(&w,4,1,f); fwrite(&h,4,1,f); fwrite(pixels,4,w*h,f); fclose(f);
            }
        }
    }
    ~SceneProbe(){ if(log) fclose(log); }
};
