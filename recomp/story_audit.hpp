#pragma once
#include "rom_symbols.hpp"

// USA menu checkpoints. Only explicit catalogue runs redirect script resources
// in guest RAM. All audit runs use a separate cartridge save.
class StoryAudit {
    static constexpr uint32_t heapStart=0x02000000,heapEnd=0x02400000;
    static bool valid(uint32_t address,unsigned size) {
        return address>=heapStart && address<=heapEnd-size && !(address&3);
    }
    static uint32_t word(uint32_t address) { return sonic_arm9_word(address); }

    uint32_t mapState=0,talkTask=0;
    unsigned selection=~0u,choices=0,page=~0u,pageCount=0,id=0;
    bool carouselReady=false,pageReady=false,extraStarted=false;
    unsigned advanceAt=0;
    std::vector<unsigned char> catalogue;
    size_t nextScript=0;
    uint32_t mapWork=0;

    void sampleMenu(unsigned frame,SonicScene scene,uint32_t work) {
        constexpr unsigned stride=0x1c;
        std::array<uint32_t,256*stride/4> tasks{};
        if(!bus_debug_copy(9,guest::usaRev0.tasks.address,reinterpret_cast<uint8_t*>(tasks.data()),
                           sizeof(tasks))) return;
        uint32_t currentMapState=0;
        bool ready=false;
        for(unsigned offset=0;offset<tasks.size();offset+=stride/4) {
            if(tasks[offset+5]&1) continue;
            const auto update=tasks[offset+2]&~1u;
            if(update==0x022e7504) mapWork=tasks[offset+4];
            if(update==0x02358ed0 && tasks[offset+4]==work) ready=true;
            if(update==0x022e7c50 || update==0x022e7f64 ||
               update==0x022e7308 || update==0x022e7274 || update==0x022e6ed0)
                currentMapState=update;
        }
        if(scene==SonicScene::CharacterSelect && valid(work,0x1c)) {
            const auto choice=word(work+0x14),count=word(work+0x10);
            if(choice!=selection || count!=choices || ready!=carouselReady) {
                fprintf(stderr,"story carousel %u %u %u %d\n",frame,choice,count,int(ready));
                selection=choice;
                choices=count;
                carouselReady=ready;
            }
        } else {
            selection=~0u;
            carouselReady=false;
        }
        if(currentMapState!=mapState && currentMapState) {
            const char* phase="prompt";
            if(currentMapState==0x022e7c50) phase="path";
            if(currentMapState==0x022e7f64) phase="ready";
            fprintf(stderr,"story map %u %u %s\n",frame,word(0x022c4560),phase);
        }
        mapState=currentMapState;
    }

public:
    void chooseScript() const {
        // Set the ID before TalkDemo initializes sound, script and message tables.
        if(nextScript<catalogue.size())
            bus_device_write16(9,0x022c4da0,catalogue[nextScript]);
    }

    bool loadCatalogue() {
        auto file=fopen("storyqa.bin","rb");
        if(!file) return false;
        int script;
        while((script=fgetc(file))!=EOF) {
            if((script>=1 && script<=16) || (script>=21 && script<=29) ||
               (script>=40 && script<=47) || (script>=51 && script<=57))
                catalogue.push_back(script);
        }
        fclose(file);
        return !catalogue.empty() && catalogue.size()<=40;
    }

    bool advance(unsigned frame) const {
        return advanceAt && frame==advanceAt;
    }

    void sample(unsigned frame,const SingleScreen& view,int lcd,const uint32_t* composite) {
        const auto scene=view.current();
        if(scene==SonicScene::ZoneDialog && view.wideMenuWidth() && view.menuHeight()==240) {
            // USA Water Palace TalkDemo. Track the visible ink on a solid
            // purple row while a portrait slides across the map.
            const int width=view.wideMenuWidth();
            const auto* line=view.wideMenu()+113*width;
            int x=0;
            if(android_map_portrait(112,x) && line[width/2]==0xffaa9af3u) {
                int first=0,last=width-1;
                while(first<width && line[first]==0xffaa9af3u) ++first;
                while(last>=0 && line[last]==0xffaa9af3u) --last;
                fprintf(stderr,"story slide %u %d %d %d %d\n",frame,x,first,last,width);
            }
        }
        if(!extraStarted && scene==SonicScene::BossVictory &&
           (word(guest::usaRev0.stageSelection.address)&0xffff)==0x0208) {
            fprintf(stderr,"story extra %u 8 2\n",frame);
            extraStarted=true;
        }
        if(scene==SonicScene::CharacterSelect || scene==SonicScene::ZoneMap ||
           scene==SonicScene::ZoneDialog)
            sampleMenu(frame,scene,view.workAddress());

        if(advanceAt && frame>=advanceAt) advanceAt=0;
        const auto mainTask=word(0x022c4da4);
        if(!valid(mainTask,0x18) || (word(mainTask+0x14)&1)) {
            if(talkTask) {
                fprintf(stderr,"story talk end %u %u %u\n",frame,id,pageCount);
                talkTask=0;
                if(nextScript<catalogue.size()) {
                    ++nextScript;
                    // Re-arm the map's one-shot conversation request while
                    // it is still in ZoneMap_State_PlayTalkDemo.
                    if(nextScript<catalogue.size() && valid(mapWork,0x90) &&
                       word(mapWork+0x88)==1)
                        bus_device_write16(9,mapWork+0x88,0);
                }
            }
            return;
        }
        const auto sceneTask=word(0x022c4da8);
        if(!valid(sceneTask,0x18) || word(sceneTask+8)!=0x02062bb1 ||
           (word(sceneTask+0x14)&1)) return;
        const auto work=word(sceneTask+0x10);
        if(!valid(work,0x84)) return;
        const auto count=word(work+0x78);
        if(!count || count>255) return;
        if(talkTask!=mainTask) {
            const auto script=word(work+0x68);
            if(!valid(script,28) || word(script)!=0x4b544223) return;
            id=word(script+12);
            if(id!=(word(0x022c4da0)&0xffff)) {
                fprintf(stderr,"story talk mismatch %u %u\n",frame,id);
                return;
            }
            fprintf(stderr,"story talk start %u %u %u %u\n",frame,word(0x022c4560),id,count);
            talkTask=mainTask;
            page=~0u;
            pageCount=count;
        }
        const auto number=word(work+0x74);
        const auto scriptPage=word(work+0x68)+28+number*52;
        if(number>=count || !valid(scriptPage,52)) return;
        if(number!=page) {
            fprintf(stderr,"story talk page %u %u %u %u\n",frame,id,number,word(scriptPage+4));
            page=number;
            pageReady=false;
        }
        const auto state=word(work);
        const bool timed=(state==0x020628c5 && word(scriptPage+0x28)==3) ||
                         state==0x02062405 || state==0x020626f9;
        if(!pageReady && (state==0x02062885 || timed)) {
            const auto* pixels=view.wideMenuWidth()?view.wideMenu():
                               composite?composite:nds_gpu2d_framebuffer(lcd==1);
            const int pitch=view.wideMenuWidth()?view.wideMenuWidth():256;
            unsigned hash=2166136261u;
            for(int i=0;i<pitch*192;i+=127) hash=(hash^pixels[i])*16777619u;
            fprintf(stderr,"story talk %s %u %u %u %u %d\n",
                    timed?"timed":"ready",frame,id,page,hash,pitch);
            // Leave the first and last prompts for Android input and screenshots.
            // Pulse A on intervening pages only after the guest accepts input.
            if(!timed && page>0 && page+1<count) advanceAt=frame+3;
            pageReady=true;
        }
    }
};
