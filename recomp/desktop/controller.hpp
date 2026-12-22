#pragma once

namespace desktop {
// Keep the selected XInput slot until it disconnects. In particular a
// returning lower-numbered pad must not steal an active player's controls.
struct Controller {
    int slot=-1, trigger=0;
    WORD last=0;

    template<class Poll>
    bool read(Poll poll, XINPUT_STATE& state) {
        if(slot>=0 && poll(slot,&state)==ERROR_SUCCESS) return true;
        const int lost=slot;
        slot=-1;
        last=0;
        trigger=0;
        for(int i=0;i<XUSER_MAX_COUNT;++i) {
            if(i==lost || poll(i,&state)!=ERROR_SUCCESS) continue;
            slot=i;
            return true;
        }
        return false;
    }

    static unsigned directions(unsigned digital, int x, int y, int level=0) {
        const int threshold=level==1?8192:level==2?21299:15000;
        if(!(digital&48)) digital|=x>threshold?16:x<-threshold?32:0;
        if(!(digital&192)) digital|=y>threshold?64:y<-threshold?128:0;
        return digital;
    }
};
}
