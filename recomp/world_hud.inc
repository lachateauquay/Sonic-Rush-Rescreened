    void targetHint() {
        if(!rush_hud::reticle || pauseHud || openingAlpha || fadeBlack || flightWhite) return;
        const unsigned player=cell_read<uint32_t>(guest::usaRev0.playerWork.address);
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

    void overlay(bool largeHud) {
        const int pauseBrightness=int(flightWhite)-fadeBlack;
        finishCraneTips();
        if(openingAlpha) {
            fadeBehind([&](uint32_t c){return to_rgb32(blend5(0x003f3f3f,world_rgb6(c),openingAlpha));});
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
            fadeBehind([&](uint32_t c){return to_rgb32(darken(world_rgb6(c),fadeBlack,15u));});
            for(int i=0;i<width*height;++i)
                pixels[i]=to_rgb32(darken(world_rgb6(pixels[i]),fadeBlack,15u));
            fadeBlack=0;
        }
        if(flightWhite && !openingAlpha) {
            fadeBehind([&](uint32_t c){return to_rgb32(brighten(world_rgb6(c),flightWhite,0u));});
            for(int i=0;i<width*height;++i)
                pixels[i]=to_rgb32(brighten(world_rgb6(pixels[i]),flightWhite,0u));
            flightWhite=0;
        }
        const WorldViewport viewport{width,height};
        // Use the published grid, not a pending Zoom request. Repeat the
        // final colour (or effect-plane reference) in the existing HUD pass.
        const bool twice=largeHud && height==384;
        auto drawHud=[&](int kind,int x,int y,uint32_t color) {
            if(largeHud && openingAt2x && kind<=8) {
                const auto block=viewport.openingHudBlock(kind,x,y);
                for(int j=0;j<block.rows;++j) for(int i=0;i<block.cols;++i) {
                    const int at=block.at+j*width+i;
                    coverWith(at,CoverHud);
                    pixels[at]=color;
                    if(!traceOwners.empty()) traceOwners[at]=4;
                }
            } else if(twice && kind<=8) {
                const int at=viewport.doubleHudIndex(kind,x,y,roomX,roomY);
                if(at<0) return;
                for(int n:{at,at+1,at+width,at+width+1}) coverWith(n,CoverHud);
                pixels[at]=pixels[at+1]=pixels[at+width]=pixels[at+width+1]=color;
                if(!traceOwners.empty())
                    traceOwners[at]=traceOwners[at+1]=traceOwners[at+width]=traceOwners[at+width+1]=4;
            } else {
                const int at=viewport.hudIndex(kind,x,y);
                coverWith(at,CoverHud);
                pixels[at]=color;
                if(!traceOwners.empty()) traceOwners[at]=4;
            }
        };
        // Unprojected LCD actors can overlap relocated HUD texels. Finish
        // both actor layers first. Projected frames have no actor mask.
        for(int pass=projected3D?1:0;pass<2;++pass) for(int lcd:{1-main,main}) {
            for(int y=0;y<192;y++) for(int base=0;base<256;base+=8) {
                uint64_t occupied;
                std::memcpy(&occupied,mask[lcd][y]+base,sizeof(occupied));
                if(!occupied) continue;
                for(int x=base;x<base+8;++x) {
                    const int kind=mask[lcd][y][x];
                    if(!kind || (kind>=2)!=bool(pass)) continue;
                    const auto color=effect_mode ? (lcd*192+y)*256+x : g_fb[g_front][lcd][y*256+x];
                    if(kind>=2) {
                        drawHud(kind,x,y,color);
                        continue;
                    }
                    const int engine=engineByRow[lcd][y];
                    const int ax=x+dx[engine],ay=y+dy[engine];
                    if(unsigned(ax)>=unsigned(width) || unsigned(ay)>=unsigned(height)) continue;
                    const int at=ay*width+ax;
                    pixels[at]=color;
                    if(!traceOwners.empty()) traceOwners[at]=4;
                }
            }
        }
        if(pauseHud) viewport.drawZoomHint(pixels,viewportArt().pauseFont,pauseBrightness);
        for(const auto& p:openingPixels) {
            drawHud(p.kind,p.x,p.y,to_rgb32(openingAlpha?blend5(0x003f3f3f,p.color,openingAlpha):p.color));
        }
    }
