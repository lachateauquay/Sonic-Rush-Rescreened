    void claimNativeCell(const LineJob& job,const StageCell& s) {
        const auto* oam=job.oam[s.engine];
        if(!oam || s.x>=256 || s.x+s.w<=0 || s.y>=192 || s.y+s.h<=0) return;
        for(int i=0;i<128;++i) {
            const auto* obj=oam+8*i;
            if(view16(obj,0)==(s.oam[0]|(s.y&255)) &&
               view16(obj,2)==(s.oam[1]|(s.x&511)) && view16(obj,4)==s.oam[2])
                nativeSkip[s.engine][i]=1;
        }
    }

    static bool playingOnLowerLCD(int32_t playerY,int32_t cameraA,int32_t cameraB,int rideType) {
        // Compare the live player and both unshaken guest cameras from the
        // same update. The LCD carrying the lower view can swap mid-frame.
        // Parachute and glider rides have their own vertical transitions.
        const int lower=std::max(cameraA,cameraB)>>8;
        return rideType!=0xb4 && rideType!=0xb5 && unsigned((playerY>>8)-lower)<192;
    }

    void anchorAltitudeClouds(const LineJob& job,bool lowerPlay,AltitudeCloudFade* fade=nullptr,
                              unsigned tick=0,bool paused=false) {
        // DecCloudW submits eight 64px cells per layer on the lower LCD.
        // Keep its visibility and bottom crop, but move the LCD's bottom
        // edge to the viewport edge. Each layer supplies its own scroll.
        constexpr int period=8*64;
        constexpr int clearRows=2; // transparent on all four ac_dec_cloud_w frames
        const size_t count=pending_cells.size();
        const auto visible=[&](const StageCell& s) {
            const int y=s.y+dy[s.engine];
            return lowerPlay || (y+clearRows<height && y+s.h>0);
        };
        if(fade) {
            unsigned live=0,target=0;
            for(const auto& s:pending_cells) if(s.cloudY) {
                const unsigned bit=1u<<(s.cloudY==164);
                live|=bit;
                if(visible(s)) target|=bit;
            }
            fade->advance(tick,live,target,paused);
        }
        for(size_t i=0;i<count;++i) {
            auto& s=pending_cells[i];
            if(!s.cloudY) continue;
            const int e=s.engine;
            // While playing on the lower LCD, framing can push the original
            // sprite positions below the viewport. Pin both live rows together.
            // Keep the original edge crossings during entry and exit.
            if(fade ? !fade->opacity(s.cloudY==164) : !visible(s)) {
                if(fade) claimNativeCell(job,s);
                continue;
            }
            claimNativeCell(job,s);
            // First intersecting copy, including a partial cell on the left.
            const int x=((s.cloudX+width/2-128+s.w-1)&(period-1))-(s.w-1);
            s.x=x-dx[e];
            s.y=height-192+s.cloudY-dy[e];
            for(int next=x+period;next<width;next+=period) {
                auto copy=pending_cells[i];
                copy.x=next-dx[e];
                pending_cells.push_back(copy);
            }
        }
    }

    std::array<int,64> claimScatteredRings(const LineJob& job) {
        std::array<int,64> engines;
        engines.fill(-1);
        if(!stableDecorations) return engines;
        for(const auto& s:pending_cells) {
            if(s.scatterSlot<0 || !job.vram[s.engine]) continue;
            auto& engine=engines[s.scatterSlot];
            if(s.x>=0 && s.x+s.w<=256) {
                // Leave the existing vertical LCD handoff in charge unless
                // both submissions lack a horizontally complete native cell.
                if(s.y<192 && s.y+s.h>0) engine=-2;
                continue;
            }
            const int x=s.x+dx[s.engine],y=s.y+dy[s.engine];
            if(engine==-1 && x<width && x+s.w>0 && y<height && y+s.h>0)
                engine=s.engine;
        }
        for(const auto& s:pending_cells) {
            // Both LCDs may have submitted the same ring. Replace their
            // exact OAM entries with one complete cell at the world edge.
            if(s.scatterSlot>=0 && engines[s.scatterSlot]>=0) claimNativeCell(job,s);
        }
        return engines;
    }
