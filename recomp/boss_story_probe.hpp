#pragma once

// Sample the final single-screen compositor, including scene handoffs.
struct BossStoryProbe {
    std::unique_ptr<FILE,decltype(&fclose)> stream{nullptr,fclose};
    SonicScene last=SonicScene::Other;
    unsigned age=0;
    bool finished=false;
    unsigned tick=0;
    static BossStoryProbe& instance() {
        static BossStoryProbe probe;
        return probe;
    }
    static void arm() {
        auto& probe=instance();
        probe.stream.reset(std::remove("boss-story.once")==0?fopen("boss-story.bin","wb"):nullptr);
        if(!probe.stream) {
            SingleScreen::frameProbe=nullptr;
            return;
        }
        probe.last=SonicScene::Other;
        probe.age=probe.tick=0;
        probe.finished=false;
        SingleScreen::frameProbe=[](const SingleScreen& view,int lcd,const uint32_t* composite) {
            auto& probe=instance();
            const int width=view.wideMenuWidth();
            const auto* pixels=width?view.wideMenu():composite?composite:nds_gpu2d_framebuffer(lcd==1);
            probe.sample(probe.tick++,view,lcd,pixels,width?width:256,width?view.menuHeight():192);
        };
    }
    [[gnu::noinline]] void sample(unsigned tick,const SingleScreen& view,int lcd,const uint32_t* pixels,int width,int height) {
        if(!stream || !pixels) return;
        const auto scene=view.current();
        if(scene==SonicScene::BossBattle) finished=true;
        if(scene!=last) age=0;
        last=scene;
        const auto stage=sonic_arm9_word(guest::usaRev0.stageSelection.address);
        const bool story=scene==SonicScene::BossTransition || scene==SonicScene::BossEntry ||
            scene==SonicScene::BossVictory || scene==SonicScene::BossBattle ||
            (finished && (scene==SonicScene::Results || scene==SonicScene::ZoneDialog));
        if(!story) return;
        ++age;
        // Early handoff frames are consecutive. Keep isolated samples of
        // the rest so the complete campaign still fits in a small capture.
        int portraitX=0;
        const bool crossing=scene==SonicScene::ZoneDialog && android_map_portrait(112,portraitX) &&
            portraitX>0 && portraitX<176;
        if(age<=8 || crossing || (scene==SonicScene::BossBattle ? age==90 : age%15==0)) {
            const int info[]={int(tick),int(scene),lcd,width,height,int(stage&65535),
                int(sonic_arm9_word(0x022c4da0)&65535),view.bossOverlayShown()};
            fwrite(info,sizeof(info),1,stream.get());
            fwrite(pixels,sizeof(*pixels),width*height,stream.get());
            fflush(stream.get());
        }
    }
};
