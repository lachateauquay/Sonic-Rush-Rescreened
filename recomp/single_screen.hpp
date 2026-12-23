extern const uint32_t* android_map_portrait(int,int&);
extern const uint32_t* android_map_landscape(int&,int&,const uint32_t*&);
extern bool android_world_black();
// The original detector samples Sonic's nameplate and zone label. Blaze
// uses a different palette for both. Require the entire matching pair
// and every common frame pixel, including the retry fade guard colors.
inline bool rush_boss_panel(const uint32_t* p) {
    return sonic_boss_panel(p) || (p && p[76*256+20]==0xffe3ba92u &&
        p[91*256+45]==0xff690800u && p[87*256+9]==0xfffbfbfbu &&
        p[82*256+12]==0xfffbfbe3u && p[78*256+15]==0xfffbfbe3u &&
        p[97*256+54]==0xff696969u && p[102*256+70]==0xff696969u &&
        p[131*256+115]==0xff696969u);
}

// Native DS canvas. The presenter independently scales it to the Android surface.
class SingleScreen {
    static constexpr int W=256,H=192;
    using Frame=std::array<uint32_t,W*H>;
    Frame canvas{};
    const uint32_t* panel=nullptr;
    SonicScene scene=SonicScene::Other;
    uint32_t sceneWork=0;
    bool prompt=false;
    bool readyScanout=false, lastCard=false, loadingWhite=false;
    bool fadedOut=false;
    bool bossPanelReady=false;
    bool bossOverlay=false;
    bool showBossPanel(const uint32_t* status) {
        if(!rush_boss_panel(status)) return false;
        // On retry the status LCD briefly restores its normal palette
        // before the arena has finished fading. Only gate initial entry,
        // so later attack flashes cannot reset a live counter.
        if(!bossPanelReady) {
            for(auto reg : {0x0400006cu,0x0400106cu}) {
                const auto brightness=nds_gpu2d_read(reg,2);
                if((brightness&31) && ((brightness>>14)==1 || (brightness>>14)==2))
                    return false;
            }
            bossPanelReady=true;
        }
        bossOverlay=true;
        return true;
    }
    static constexpr int menuRows=288;
    int menuCenter=0,menuTop=0;

    bool columnMenu=true;
    int rootRow=-1;
    // USA TitleMenu_OpenRootPage builds Game, Battle, [Time Attack], Options.
    // Compact the page once before its buttons enter. Keep each slot's own
    // animation and move its label, action, fade and transition together.
    static void singlePlayerRoot(uint32_t work) {
        constexpr unsigned first=0x24, stride=0x3c, transitions=0x194;
        constexpr unsigned battle=10, attack=11, options=12, empty=20;
        const auto item=[&](unsigned i){ return work+first+i*stride; };
        if(sonic_arm9_word(item(1))!=battle) return;
        const bool unlocked=sonic_arm9_word(item(2))==attack;
        const unsigned last=unlocked?3:2;
        if(sonic_arm9_word(item(last))!=options ||
           (!unlocked && sonic_arm9_word(item(3))!=empty)) return;
        for(unsigned i=1;i<last;++i) {
            for(unsigned field:{0u,4u,0x34u,0x38u})
                bus_device_write32(9,item(i)+field,sonic_arm9_word(item(i+1)+field));
            bus_device_write32(9,work+transitions+i*4,sonic_arm9_word(work+transitions+(i+1)*4));
        }
        bus_device_write32(9,item(last),empty);
        bus_device_write32(9,item(last)+0x38,0);
        bus_device_write16(9,work+0x12,unlocked?48:64);
        const auto selection=sonic_arm9_word(work+4);
        if(selection>0 && selection<=last) bus_device_write32(9,work+4,selection-1);
    }
    void updateMenuPage() {
        // USA TitleMenu_CreatePageTask copies the first item ID to work+0x24.
        // Keep the previous page through gaps between the native animation tasks.
        constexpr unsigned stride=0x1c;
        std::array<uint32_t,256*stride/4> tasks{};
        if(!bus_debug_copy(9,0x022b49a8,reinterpret_cast<uint8_t*>(tasks.data()),
                           sizeof(tasks))) return;
        for(unsigned offset=0;offset<tasks.size();offset+=stride/4) {
            const unsigned update=tasks[offset+2]&~1u;
            if(update!=0x022d8b54 && update!=0x022d8938 && update!=0x022d8798 &&
               update!=0x022d86b0 && update!=0x022d85d0) continue;
            const auto work=tasks[offset+4];
            if((tasks[offset+5]&1) || work<0x02000000 || work>0x023ffe58) continue;
            // The root and Time Attack pages share the button plane.
            const auto first=sonic_arm9_word(work+0x24);
            if(first==9 && update==0x022d8b54) singlePlayerRoot(work);
            columnMenu=first==9 || first==15;
            rootRow=first==9 ? int(sonic_arm9_word(work+0x10)>>16) : -1;
            return;
        }
    }
    void menuColumns(const uint32_t* fg,const uint32_t* top,int width) {
        mapWidth=width;
        menuCenter=width-std::min(width/4,130);
        menuTop=32;
        auto* out=mapCanvas.data();
        // A zigzag crosses the right LCD boundary during the reveal.
        // Extending each scanline independently turns its tips into long
        // horizontal bars. Continue the outer background colour instead.
        const int artWidth=std::min(width,W*menuRows/H);
        for(int y=0;y<menuRows;++y) {
            auto* row=top+(y*H/menuRows)*W;
            for(int x=0;x<artWidth;++x)
                out[y*width+x]=row[x*H/menuRows];
            std::fill(out+y*width+artWidth,out+(y+1)*width,top[W-1]);
        }
        if(!fg) return;
        // The two (or three after unlock) root buttons enter independently.
        // Keep clipped art flush left. Once all 128 pixels have entered,
        // distribute the extra travel over the native 64 pixels to rest.
        const int offset=menuCenter-136;
        std::array<int,H> shift;
        shift.fill(offset);
        if(rootRow==64 || rootRow==48) {
            for(int row=rootRow;row<=128;row+=32) {
                const auto* line=fg+(row+12)*W;
                int right=W;
                while(right && (line[right-1]>>24)!=255) --right;
                if(right && right<192)
                    std::fill_n(shift.begin()+row-4,32,offset*std::max(0,right-128)/64);
            }
        }
        for(int y=0;y<H;++y) for(int x=0;x<W;++x) {
            const auto pixel=fg[y*W+x];
            if(!(pixel>>24)) continue;
            // The foreground pass tags the actual Back sprite before clipping.
            const bool back=(pixel>>24)==0xfe;
            const int dx=back?x:x+shift[y];
            const int dy=back?y+menuRows-128:y+menuTop;
            if(dx<width && dy<menuRows) out[dy*width+dx]=pixel|0xff000000u;
        }
    }

    static uint32_t fadeFromWhite(uint32_t color,unsigned opacity) {
        auto mix=[&](unsigned v){return 255u-((255u-(v&255))*opacity>>4);};
        return 0xff000000u|(mix(color>>16)<<16)|(mix(color>>8)<<8)|mix(color);
    }
    int carouselRows=0;
    int fadeStep=0;
    void carousel(const uint32_t* art,int pitch,const uint32_t* fg,const uint32_t* top,int width) {
        // Give the orbit its full source span. Place the large portrait
        // behind it, using BG0 ownership instead of a rectangular crop.
        mapWidth=std::max(432,width);
        carouselRows=menuRows*mapWidth/width;
        const int footer=carouselRows-50;
        const int portraitWidth=mapWidth-192;
        menuCenter=mapWidth-W/2;
        menuTop=(footer-H)/2;
        auto* out=mapCanvas.data();
        if(!fadeStep) {
            for(int y=16;y<H;y+=16) for(int x=16;x<pitch;x+=16)
                if(((art[y*pitch+x]>>24)&31)==1 && (art[y*pitch+x]&0xffffffu)<0xe0e0e0u)
                    fadeStep=1;
            if(!fadeStep) {
                std::fill_n(out,mapWidth*carouselRows,0xffffffffu);
                return;
            }
        } else fadeStep=std::min(16,fadeStep+1);

        // Hide the first portrait scanline under the ticker's lower rule.
        constexpr int bannerHeight=35, orbit=96, orbitY=88;
        const int portraitHeight=std::min(footer-bannerHeight+1,portraitWidth*H/W);
        const int bannerTop=footer-portraitHeight-bannerHeight+1;
        // PlayerSelectMenu_BrightnessFade_Main fades both LCDs. The portrait,
        // models and prompt already carry it. Only our generated art needs it.
        const unsigned master=nds_gpu2d_read(0x0400006c,2);
        const unsigned brighten=fadeStep==16 && (master>>14)==1 ? std::min(16u,master&31) : 0;
        auto distanceSquared=[](int x,int y) { return x*x+y*y; };
        for(int y=0;y<carouselRows;y++) {
            const int sy=H-1-(footer-1-y)*H/portraitHeight;
            const int ry=y-menuTop-orbitY;
            for(int x=0;x<mapWidth;x++) {
                const int rx=x-menuCenter;
                const int radius=distanceSquared(rx,ry);
                // A common field of speed stripes and concentric rings
                // connects the portrait, orbit and original selector.
                const int band=(x+y/2)%48;
                uint32_t color=band<24?0xff009ae3:0xff008adb;
                if((x+y)%6==0 && y%3==0) color=0xff30bafb;
                if(radius<164*164) color=band<24?0xff0061c3:0xff0059ba;
                if(radius<152*152) color=0xff00d3fb;
                if(radius<147*147) color=0xfffbfbfb;
                if(radius<139*139) color=band<24?0xff103482:0xff102860;
                if(radius<121*121 && (x+y)%6==0 && y%3==0) color=0xff18499a;
                const int strip=y-bannerTop;
                if(strip>=0 && strip<bannerHeight) {
                    const int col=(pitch-W)/2+(x%W);
                    const bool ink=art[strip*pitch+col]&0x80000000u;
                    color=(strip<4 || strip>=30 || ink)?0xfffbfbfb:0xff081031;
                }
                if(radius<(orbit+6)*(orbit+6)) color=0xff008acb;
                if(radius<(orbit+3)*(orbit+3)) color=0xfffbfbfb;
                if(radius<orbit*orbit) color=0xff00bafb;
                if(radius<70*70) color=0xff0069ba;
                if(radius<60*60) color=0xff009adb;
                if(y>=footer) color=y==footer?0xfffbfbfb:y<footer+4?0xff00d3fb:
                    (x+y)%6==0 && y%3==0?0xff183470:0xff102458;
                if(brighten) color=fadeFromWhite(color,16-brighten);
                // BG0 stops at the native LCD boundary. Pin that edge
                // to the canvas so sliding art exits through the bezel.
                const int sx=(pitch-W)/2+x*H/portraitHeight;
                if(y<footer && strip>=bannerHeight && radius>=(orbit+6)*(orbit+6) && unsigned(sy)<H && unsigned(sx)<unsigned(pitch)) {
                    const auto pixel=art[sy*pitch+sx];
                    if(((pixel>>24)&31)==1) color=pixel|0xff000000u;
                }
                out[y*mapWidth+x]=color;
            }
        }
        // Preserve the cartridge's localized prompt, including its border.
        for(int y=154;y<182;y++) for(int x=4;x<252;x++) {
            const int inset=std::max(0, std::abs(2*y-335)/2-3);
            if(x>=4+inset && x<252-inset)
                out[(footer+13+y-154)*mapWidth+mapWidth/2-128+x]=top[y*W+x];
        }
        // Only move Back when its border is actually visible. A moving
        // hand can cross the same rectangle while the icon is hidden.
        bool back=true;
        for(int y=83;y<101;y++)
            if((fg[y*W+8]&0xffffffu)!=0 || !(fg[y*W+8]>>24)) back=false;
        for(int y=0;y<H;y++) for(int x=0;x<W;x++) {
            auto pixel=fg[y*W+x];
            if(!(pixel>>24)) continue;
            bool icon=back && x>=8 && x<40 && y>=76 && y<108;
            // Mask the orbiting models at the inner rim. The lower
            // navigation bar and relocated Back button sit above the rim.
            const bool selector=y>=148 && std::abs(x-W/2)<=76;
            if(!icon && !selector && distanceSquared(x-W/2,y-orbitY)>=orbit*orbit) continue;
            int dx=icon?x+6:menuCenter+x-128;
            int dy=icon?carouselRows-116+y:menuTop+y;
            out[dy*mapWidth+dx]=pixel;
        }
        if(fadeStep<16) for(int i=0;i<mapWidth*carouselRows;i++)
            out[i]=fadeFromWhite(out[i],fadeStep);
    }
    int previous=-1;
    static constexpr int maxMapWidth=448;
    std::vector<uint32_t> mapCanvas=std::vector<uint32_t>(maxMapWidth*menuRows/H*336);
    int mapWidth=0;

    static void openingFrame(const uint32_t* src,uint32_t* out,int span) {
        const int margin=(span-W)/2;
        auto solid=[&](int x,uint32_t c) {
            for(int y=0;y<H;++y) if(src[y*W+x]!=c) return false;
            return true;
        };
        const auto bg=src[W/2];
        int left=margin,gap=0;
        if(solid(W/2,bg) && solid(W/2-1,bg)) {
            // The two figures enter together. Close the extra space as
            // they move inward, before ink reaches the central seam.
            int clear=0;
            while(clear<W/2 && solid(clear,bg) && solid(W-1-clear,bg)) ++clear;
            int middle=0;
            while(middle<W/2 && solid(W/2+middle,bg) && solid(W/2-1-middle,bg)) ++middle;
            if(clear+middle) left=margin*clear/(clear+middle);
            gap=span-W-2*left;
        } else {
            // Each solo portrait bleeds into just one edge.
            const bool blankLeft=solid(0,bg),blankRight=solid(W-1,bg);
            if(blankLeft!=blankRight) left=blankLeft?span-W:0;
        }
        for(int y=0;y<H;++y,src+=W,out+=span) {
            std::fill_n(out,span,bg);
            std::copy_n(src,W/2,out+left);
            std::copy_n(src+W/2,W/2,out+left+W/2+gap);
        }
    }
    void overlay(const uint32_t* src,int pitch,int w,int h,int dx,int dy,int dw,int dh,
                 uint32_t key=0,uint32_t* output=nullptr,int stride=W) {
        if(!src) return;
        if(!output) output=canvas.data();
        for(int y=0;y<dh;++y) for(int x=0;x<dw;++x) {
            uint32_t pixel=src[(y*h/dh)*pitch+x*w/dw];
            if((pixel>>24) && pixel!=key) output[(dy+y)*stride+dx+x]=pixel;
        }
    }
    std::vector<uint32_t> promptLayers;
    int promptDelay=0;
    void specialIntro(const uint32_t* logo,const uint32_t* fg,const uint32_t* wide,
                      int span,const uint32_t* native,bool resized) {
        // Two polygon lists in flight still use the previous raster center.
        // The model also overlaps the prompt and scrolling panorama. Use
        // the last coherent native layers until both lists have drained.
        if(resized && !promptDelay) {
            promptLayers.resize(2*W*H);
            std::copy_n(fg,W*H,promptLayers.data());
            std::copy_n(native,W*H,promptLayers.data()+W*H);
        }
        if(promptDelay) {
            fg=promptLayers.data();
            native=fg+W*H;
            wide=nullptr;
            --promptDelay;
        }
        if(resized) promptDelay=2;
        // The scroll and player share the touch LCD. Keep the model at
        // native size and put the other LCD's logo above the prompt.
        const int left=(span-W)/2;
        mapWidth=span;
        auto* out=mapCanvas.data();
        for(int y=0;y<H;y++) {
            auto* line=out+y*span;
            if(wide && y<51) std::copy_n(wide+y*span,span,line);
            else std::fill_n(line,span,logo[y*W]);
        }
        const int logoWidth=std::min(158,left+120);
        const int center=(left+126)/2;
        const int logoHeight=logoWidth*116/240;
        // Copy only ink. The striped backing stays at the same phase in
        // both margins and never scales with the lettering.
        for(int j=0;j<logoHeight;j++) {
            const auto* line=logo+(42+j*116/logoHeight)*W;
            for(int i=0;i<logoWidth;i++) {
                const auto c=line[8+i*240/logoWidth];
                if(c!=line[0]) out[(52+j)*span+center-logoWidth/2+i]=c;
            }
        }
        // A width change can leave one frame without a matching panorama.
        if(!wide) {
            for(int y=0;y<53;y++) {
                auto* line=out+y*span;
                const auto* src=native+y*W;
                // Continue the scrolling message rail through the gutters.
                // White lettering can cross either edge. Sample the dark
                // backing from the half without the player model.
                if(left && y<51) std::fill_n(line,span,*std::min_element(src,src+126));
                std::copy_n(src,W,line+left);
            }
        }
        overlay(fg+126,W,130,H,left+126,0,130,H,0,out,span);
        overlay(native+69*W+8,W,116,113,center-36,126,72,65,0,out,span);
    }

    // Sample the status LCD before downsampling. A one-source-pixel
    // outline separates the yellow counter from bright track colours.
    static bool counterInk(const uint32_t* p) {
        unsigned rgb=*p&0xffffffu;
        if(rgb) return rgb<0x808080u || rgb!=(rgb&255)*0x10101u;
        for(int row=-W;row<=W;row+=W)
            for(int x=-1;x<=1;x++) {
                unsigned c=p[row+x]&0xffffffu;
                if(c!=(c&255)*0x10101u) return true;
            }
        return false;
    }

    void specialHud(const uint32_t* status,uint32_t* out,int span) {
        for(int y=0;y<20;y++) for(int x=0;x<98;x++) {
            const auto* p=status+(101+2*y)*W+24+2*x;
            if(counterInk(p)) out[(y+4)*span+x+5]=*p;
        }
        // The background alternates horizontally. Sample the same phase
        // outside the bar, trimming only the exterior of each column.
        for(int x=0;x<238;x+=2) {
            int first=26,last=-1;
            for(int y=0;y<26;y++) {
                int dy=y-13,dx=std::min(std::abs(x-15),std::abs(x-223));
                if(!((x>=15 && x<=223 && std::abs(dy)<=8) || dx*dx+dy*dy<=169 ||
                     (x>=106 && x<=132 && std::abs(dy)<=11))) continue;
                const auto* line=status+(159+y)*W;
                const auto matte=y<5 ? line[65]==line[97]?line[65]:line[161] : line[1];
                if(line[9+x]!=matte) {
                    first=std::min(first,y);
                    last=y;
                }
            }
            for(int y=(first+1)&~1;y<=last;y+=2)
                out[(y/2+7)*span+span-124+x/2]=status[(159+y)*W+x+9];
        }
    }

    static constexpr int mapRail=W/2;
    int mapSpan=0,mapRows=menuRows,mapX=0,mapY=0,cornerY=-1;
    // Keep screen-space controls independent of the scrolling world.
    // BG2 ownership comes from the same completed frame as the art.
    std::vector<uint32_t> mapUnderlay;
    int lastMapSpan=0;
    bool mapCardReady=false;
    bool mapPanel(const uint32_t* src,int pitch,int span) {
        if(scene==SonicScene::ZoneDialog || pitch!=span || lastMapSpan!=span || mapUnderlay.size()!=size_t(span*mapRows)) return false;
        const int margin=(span-W)/2;
        const auto* lcd=src+margin;
        int first=H,last=-1;
        for(int y=0;y<H;++y) for(int x=0;x<W;++x)
            if(lcd[y*pitch+x]>>24==0xfe) {
                first=std::min(first,y);
                last=y;
                break;
            }
        if(last<0) return false;
        auto* out=mapCanvas.data();
        std::copy_n(mapUnderlay.data(),span*mapRows,out);
        const bool pause=scene==SonicScene::ZonePause;
        mapX=margin;
        mapY=pause?0:(mapRows-H)/2;
        for(int y=first;y<=last;++y) for(int x=0;x<W;++x) {
            auto pixel=lcd[y*pitch+x];
            if(pixel>>24!=0xfe) continue;
            int dx=x,dy=y;
            if(!pause) {
                // Trim blank stripes inside the frame, retaining the
                // original outline, glyphs and Yes/No hit regions.
                if(x<26) dx+=14;
                else if(x>=W-26) dx-=14;
                else if(x<40 || x>=W-40) continue;
            }
            out[(dy+mapY)*span+dx+mapX]=pixel|0xff000000u;
        }
        return true;
    }
    // ZoneMap_UpdateView stores the character's LCD-relative Q12 position
    // in the same subtask as the map camera. Validate its node backpointer.
    int mapPlayerX=0,mapPlayerY=0;
    void mapHud(const uint32_t* backdrop,int pitch,int span,bool leaving=false) {
        const auto hud=nds_gpu2d_sonic_world_map_hud();
        mapWidth=mapSpan=span;
        auto* out=mapCanvas.data();
        int cameraX=0,cameraY=0;
        const uint32_t* corner=nullptr;
        cornerY=-1;
        if(mapPanel(backdrop,pitch,span)) return;
        if(scene==SonicScene::ZonePause && lastMapSpan==span && mapUnderlay.size()==size_t(span*mapRows)) {
            std::copy_n(mapUnderlay.data(),span*mapRows,out);
            return;
        }
        const auto* landscape=pitch==span ? android_map_landscape(cameraX,cameraY,corner) : nullptr;
        // During a white fade the map task can precede the landscape by
        // several scanouts. Never expose the empty surround around the LCD.
        if(!landscape && (backdrop[0]&0xffffff)==0xffffff &&
           std::all_of(backdrop,backdrop+pitch*H,[](uint32_t c){return (c&0xffffff)==0xffffff;})) {
            std::fill_n(out,span*mapRows,0xffffffffu);
            return;
        }
        const int margin=(span-W)/2;
        // Leave the right side for the card and guide. Keep authored
        // conversation portraits entirely inside the viewport.
        const bool navigating=leaving || scene==SonicScene::ZoneMap;
        const int anchor=navigating ? std::min(margin,span-356) : margin;
        const int left=std::clamp(cameraX-anchor,0,648-span);
        mapX=landscape?cameraX-left:margin;
        mapY=landscape?std::clamp(cameraY,0,240-H):24;
        const int dx=mapX-(pitch-W)/2;
        const int begin=std::max(0,dx),end=std::min(span,dx+pitch);
        for(int y=0;y<mapRows;++y) {
            auto* row=out+y*span;
            if(landscape && y<240) std::copy_n(landscape+y*648+left,span,row);
            else std::fill_n(row,span,0xff17142fu);
            if(y>=mapY && y<mapY+H && begin<end) {
                const auto* source=backdrop+(y-mapY)*pitch;
                // Keep supplemental cloud pixels outside the original LCD.
                for(int x=begin;x<end;++x)
                    if((row[x]>>24)!=0xfd) row[x]=source[x-dx];
                // The purple dialogue strip and its borders are solid
                // across both panorama edges. Extend only those rows.
                if(scene==SonicScene::ZoneDialog && source[0]==source[pitch-1] &&
                   source[0]==source[4] && source[0]==source[pitch-5]) {
                    std::fill_n(row,begin,source[0]);
                    std::fill(row+end,row+span,source[0]);
                }
            }
            if(scene==SonicScene::ZoneDialog && y>=mapY && y<mapY+H) {
                int x;
                if(const auto* art=android_map_portrait(y-mapY,x)) {
                    // Scale the slide distance, never the artwork. Map scroll
                    // can leave different amounts of space on the two sides.
                    const int gap=x<0 ? mapX : span-W-mapX;
                    const int travel=x<0 ? x : x-(W-80);
                    const int dest=mapX+x+travel*gap/80;
                    for(int i=std::max(0,-dest);i<80 && dest+i<span;++i)
                        if(art[i]) row[dest+i]=art[i];
                }
            }
            for(int x=0;x<span;++x)
                if((row[x]>>24)==0xfd) row[x]|=0xff000000u;
        }
        if(navigating) {
            lastMapSpan=span;
            mapUnderlay.assign(out,out+span*mapRows);
            if(corner) {
                cornerY=mapRows-40;
                overlay(corner,32,32,32,8,cornerY,32,32,0,out,span);
            }
            const int playerX=mapX+mapPlayerX,playerY=mapY+mapPlayerY;
            if(hud.stats) {
                overlay(hud.stats+mapRail,W,mapRail,176,span-mapRail,mapRows-176,mapRail,176,0,out,span);
                // At the eastern map limit the camera cannot pan any farther.
                // Slide the card out and back from the opposite edge.
                const int travel=std::clamp(playerX-(span-170),0,40);
                const int hidden=std::min(travel,40-travel)*124/20;
                const int cardX=travel<20 ? span-123 : 5;
                // Hold the card during entry until the guide is visible.
                // Guide animation and guide-less maps must not hide it thereafter.
                if(!mapCardReady && landscape) {
                    const unsigned fade=nds_gpu2d_read(0x0400006c,2);
                    mapCardReady=!(fade&31) || (fade>>14)!=1 ||
                        (hud.guide && std::any_of(hud.guide,hud.guide+88*W,[](uint32_t c){return c!=0;}));
                }
                if(mapCardReady)
                    overlay(hud.stats+(8+hidden)*W+9,W,118,124-hidden,
                        cardX,5,118,124-hidden,0,out,span);
            }
            if(hud.guide) {
                // Narrow maps need room for the zone labels. Trim only
                // repeated padding above and below the two text lines.
                // The bottom path to Cream's house runs underneath the guide.
                // Move only the bubble, preserving the map scale and touch targets.
                const bool above=playerY>mapRows-94;
                int dest=above?mapRows/2:mapRows;
                const int x=std::max(0,span-(above?296:271));
                for(int y=87;y>=0;--y) {
                    const auto* line=hud.guide+y*W;
                    if(span<384 && ((y>=16 && y<21) || (y>=59 && y<64)) &&
                       std::equal(line,line+W,line-W)) continue;
                    overlay(line,W,W,1,x,--dest,W,1,0,out,span);
                }
            }
        }
    }
    void title(const uint32_t* bottom) {
        auto src=bottom+79*W+40;
        auto rgb=[&](int x,int y){return src[y*W+x]&0xffffffu;};
        // The border brightens with the title. Test its contrast, so the
        // native button fades with the logo right up to white.
        const auto border=rgb(24,2);
        if(border!=(border&255)*0x010101u || rgb(88,2)!=border || rgb(150,2)!=border ||
           rgb(88,22)!=border || rgb(24,4)<=border) return;
        for(int y=0;y<26;++y) {
            auto gray=[&](int x){return rgb(x,y)==(rgb(x,y)&255)*0x010101u;};
            int l=0,r=175;
            while(l<=r && !gray(l)) ++l;
            while(r>l && !gray(r)) --r;
            if(l<=r) std::copy_n(src+y*W+l,r-l+1,canvas.data()+(126+y)*W+40+l);
        }
        prompt=true;
    }
public:
    int menuHeight() const { return carouselRows?carouselRows:mapSpan?mapRows:menuCenter?menuRows:H; }
    // Preserve white loading frames between the native LCD and wide cards.
    // Call only after ruling out an expanded world or a composed menu.
    void extendLoading(const uint32_t* src,int width) {
        width=std::clamp(width,W,maxMapWidth);
        if(!src || (src[0]&0xffffff)!=0xffffff ||
           !std::all_of(src,src+W*H,[&](uint32_t c){return c==src[0];})) return;
        loadingWhite=true;
        if(width==W) return;
        mapWidth=width;
        std::fill_n(mapCanvas.data(),width*H,src[0]);
    }
    // Boss battles bypass the expanded stage canvas. Use the resolved
    // panorama, or copy the native frame before adding the shortcut tags.
    const uint32_t* bossHints(const uint32_t* frame,int lcd,int rows,int camera,int filter,
                              const unsigned char* font) {
        auto* out=mapCanvas.data();
        int width=mapWidth?mapWidth:W;
        if(!mapWidth) std::copy_n(frame?frame:nds_gpu2d_framebuffer(lcd==1),W*H,out);
        pauseHints(out,width,H,rows,camera,filter,font);
        return mapWidth?frame:out;
    }
    // Regular stages already draw R3 in the world pass. Bosses need all three.
    static void pauseHints(uint32_t* out,int width,int height,int bossRows,int camera,int filter,
                           const unsigned char* font) {
        auto tag=[&](int y,const char* text,int shortcut) {
            static constexpr char letters[]="ABCDEFGHIJKLMNOPRSTUVWXYZ0123456789";
            auto advance=[](char c) {
                return c==' ' || c=='1' || c=='.'?4:c=='C' || c=='E' || c=='F'?6:7;
            };
            int size=5;
            for(auto p=text;*p;++p) size+=advance(*p);
            for(int j=0;j<14;++j) {
                auto* line=out+(y+j)*width+width/2+4-size/2;
                int inset=j==0 || j==13?2:0;
                for(int x=inset;x<size-inset;++x) line[x]=x<shortcut?0xff0052bd:0xff081031;
                if(j<3 || j>=11) continue;
                int pen=3;
                for(auto p=text;*p;++p) {
                    auto glyph=std::find(letters,letters+35,*p);
                    int mask=glyph!=letters+35?font[(glyph-letters)*8+j-3]:(*p=='.' && j>=9?3:0);
                    for(int b=0;b<8;++b) if(mask&(1<<b)) line[pen+b-(*p=='1')]=0xffffffff;
                    pen+=advance(*p);
                }
            }
        };
        static constexpr const char* zoom[]={"R3 1X","R3 1.04X","R3 1.09X","R3 1.14X","R3 1.19X"};
        static constexpr const char* cameras[]={"L3 ADAPT","L3 DS","L3 CENTER"};
        static constexpr const char* filters[]={"L2 R2 LCD OFF","L2 R2 LCD ADAPT","L2 R2 LCD 2 PX",
            "L2 R2 LCD 3 PX","L2 R2 LCD 4 PX","L2 R2 LCD 5 PX","L2 R2 LCD 6 PX"};
        if(bossRows) tag(height/2+19,zoom[std::clamp((bossRows-192)/48,0,4)],18);
        tag(height/2+36,cameras[std::clamp(camera,0,2)],18);
        tag(height/2+53,filters[std::clamp(filter,0,6)],36);
    }
    int wideMenuWidth() const { return mapWidth; }
    const uint32_t* wideMenu() const { return mapCanvas.data(); }
    uint32_t workAddress() const { return sceneWork; }
    const uint32_t* bossPanel() const { return panel; }
    bool bossOverlayShown() const { return bossOverlay; }
    // Replay input follows guest time even while the renderer presents
    // the final Ready scanout on the first gameplay tick.
    SonicScene guestScene() const { return lastCard?SonicScene::Gameplay:scene; }
    SonicScene current() const { return scene; }
    bool stage() const { return scene==SonicScene::Gameplay; }
    bool playing() const { return scene==SonicScene::Gameplay || scene==SonicScene::BossBattle; }
    int touch(int keys) const {
        if(!(keys&(1<<28))) return keys;
        int x=(keys>>12)&255,y=(keys>>20)&255;
        // Display.touch already normalizes 192-row canvases to their
        // central 256 columns. Only expanded menu grids need inversion.
        if(mapSpan) {
            x=x*mapWidth/W;
            y=y*mapRows/H;
            if(cornerY>=0 && unsigned(x-8)<32 && unsigned(y-cornerY)<32)
                return (keys&4095)|(1<<28)|(24<<12)|(168<<20);
            x-=mapX;
            y-=mapY;
            if(cornerY>=0 && unsigned(x-8)<32 && unsigned(y-152)<32) return keys&4095;
            if(x<0 || x>=W || y<0 || y>=H) return keys&4095;
            return (keys&4095)|(1<<28)|(x<<12)|(y<<20);
        }
        if(menuCenter) {
            x=x*mapWidth/W;
            y=y*menuHeight()/H;
            if(scene==SonicScene::CharacterSelect) {
                if(x<52 && y>=carouselRows-56) {
                    x-=6;
                    y-=carouselRows-116;
                } else {
                    x+=128-menuCenter;
                    y-=menuTop;
                    // The native Back sprite has moved to the lower left.
                    if(x<44 && y>=72 && y<112) return keys&4095;
                }
            } else if(x<52 && y>=menuRows-56) {
                y-=menuRows-56-72;
            } else {
                x+=136-menuCenter;
                y-=menuTop;
                if(x<52) return keys&4095;
            }
            if(x<0 || x>=W || y<0 || y>=H) return keys&4095;
            return (keys&4095)|(1<<28)|(x<<12)|(y<<20);
        }
        if(!prompt) return keys;
        if(x<40 || x>=216 || y<126 || y>=152) return keys&4095;
        return keys-(47<<20);
    }
    const uint32_t* frame(int mode,int& lcd,int effects,uint64_t now,int requestedMapWidth,
                          int bossZoomRows,int bossOverride=0) {
        panel=nullptr;
        mapWidth=mapSpan=carouselRows=0;
        const int grid=requestedMapWidth>>10;
        const int cardWidth=std::clamp(requestedMapWidth&1023,W,maxMapWidth);
        requestedMapWidth=cardWidth&~1;
        mapRows=grid?std::clamp(grid>>10,240,336):menuRows;
        SonicScene next;
        auto view=sonic_frame_view(false,false,nds_gpu2d_presented_main_screen(),now,next,sceneWork);
        // The runner samples guest tasks one scanout ahead of the finished LCD.
        // Keep the live final Ready pose, never the uninitialized world buffer.
        fadedOut=!mode && next==SonicScene::Other &&
            (scene==SonicScene::Gameplay ? android_world_black() : fadedOut);
        const bool firstReady=loadingWhite && !readyScanout && next==SonicScene::StageReady;
        loadingWhite=false;
        lastCard=!mode && readyScanout && next==SonicScene::Gameplay;
        readyScanout=!mode && next==SonicScene::StageReady;
        if(lastCard) {
            next=SonicScene::StageReady;
            view.focus=nds_gpu2d_presented_main_screen();
            view.stage_ready_art=true;
        }
        if(next==SonicScene::StageReady) requestedMapWidth=cardWidth;
        // BG1/BG2 stay enabled after the last TalkDemo on Water Palace.
        // Dialogue and navigation share a grid. Hide the guide only while
        // the TalkDemo task is alive.
        if(next==SonicScene::ZonePause) view.map_stats=true;
        if(next==SonicScene::ZoneDialog) {
            auto task=sonic_arm9_word(0x022c4da4);
            if(task<0x02000000 || task>0x023fffe8 || (sonic_arm9_word(task+0x14)&1)) {
                next=SonicScene::ZoneMap;
            }
            view.map_stats=true;
        }
        if(next!=SonicScene::CharacterSelect) fadeStep=0;
        // The new task precedes the last outgoing map scanout.
        const bool lastMapPanel=!mode && scene==SonicScene::ZoneMap && next==SonicScene::ZoneActSelect;
        margins::mapInsetY=0;
        if(!lastMapPanel) mapPlayerX=mapPlayerY=0;
        if(next==SonicScene::ZoneMap && sceneWork>=0x02000000 &&
           sceneWork<0x023fe000 && sonic_arm9_word(sceneWork+0x101c)==sceneWork+4) {
            mapPlayerX=int32_t(sonic_arm9_word(sceneWork+0x199c))>>12;
            mapPlayerY=int32_t(sonic_arm9_word(sceneWork+0x19a0))>>12;
            if(mapPlayerY>=0) margins::mapInsetY=std::clamp(46-mapPlayerY,0,14);
        }
        margins::characterSelect=!mode && next==SonicScene::CharacterSelect;
        margins::resultsInset=!mode && next==SonicScene::Results ? std::min(16,(requestedMapWidth-W)/4) : 0;
        margins::resultsSlide=0;
        if(margins::resultsInset && sceneWork>=0x02000000u && sceneWork<=0x023ffe98u) {
            // USA ClearDemoModel_State_Move. Follow the guest interpolation
            // so a skip goes straight to the settled pose without a host timer.
            const auto state=sonic_arm9_word(sceneWork+0x10);
            if(state==0x02046a55u || state==0x02046cf5u || state==0x02046d21u) {
                const int t=state==0x02046a55u ? int(sonic_arm9_word(sceneWork+0x164)>>16) : 0;
                // For the first quarter the model still intersects the left
                // clip plane. Pin it to the display edge, then ease away.
                constexpr int travel=3*4096/4;
                const int remaining=std::clamp(4096-t,0,travel);
                const int distance=(requestedMapWidth-W)/2+(requestedMapWidth-W)/4+margins::resultsInset;
                margins::resultsSlide=(distance*remaining*remaining+travel*travel/2)/(travel*travel);
            }
        }
        bool automatic=mode==0;
        const bool arena=automatic && next==SonicScene::BossBattle;
        bossOverlay=false;
        if(!arena) bossPanelReady=false;
        // Keep the original 1x perspective. The arena needs a gentler
        // pullback than tile stages so distant attack cues stay readable.
        margins::bossScale=arena ? (bossOverride ? std::clamp(bossOverride,75,100)
                                                : 100-4*std::clamp((bossZoomRows-H)/48,0,4)) : 100;
        const bool special=automatic && (next==SonicScene::SpecialStageIntro ||
            next==SonicScene::SpecialStagePlay || next==SonicScene::SpecialStageEmeralds);
        if(!special || !view.special_intro_art) {
            promptDelay=0;
            promptLayers.clear();
        }
        const int raster=(arena || special) ? (requestedMapWidth+63)&~63 : W;
        const bool resizing=nds_gpu3d_output_width()!=raster;
        if(resizing && !nds_gpu3d_resize_output(raster))
            requestedMapWidth=W;
        const bool turtle=automatic && view.boss_panel &&
            (sonic_arm9_word(0x022c457c)&65535)==0x0201 && !(sonic_arm9_word(0x022c4560)&255);
        const bool launch=special && next==SonicScene::SpecialStageIntro && !view.special_intro_art;
        const auto layers=special && next==SonicScene::SpecialStageIntro?0x40:
                          turtle?0x02:view.foreground_layers();
        nds_gpu2d_set_menu_foreground(automatic && layers ?
            layers | (next==SonicScene::MainMenu?0x80:0) : 0);
        nds_gpu2d_set_sonic_world_map_hud(automatic && view.map_stats);
        // Composite native artwork from resolved pixels. Gameplay retains the GLES effects path.
        android_effect_mode(!automatic || next==SonicScene::Gameplay ? effects : 0);
        menuCenter=0;
        prompt=false;
        lcd=automatic?view.focus:mode==3?-1:mode-1;
        if(automatic && next==SonicScene::BossTransition) {
            // Both cameras now follow the model. Present the fresh 3D frame.
            const int main=nds_gpu2d_presented_main_screen();
            if(main>=0) lcd=main;
        }
        if(automatic && next==SonicScene::Options) lcd=1;
        const bool mapScene=next==SonicScene::ZoneMap || next==SonicScene::ZoneDialog ||
                            next==SonicScene::ZonePause;
        if(!mapScene && !lastMapPanel) { lastMapSpan=0; mapCardReady=false; mapUnderlay.clear(); }
        auto panorama=NdsSonicPanorama::None;
        if(automatic && lcd>=0) {
            if(special && requestedMapWidth>W)
                panorama=next==SonicScene::SpecialStageIntro?NdsSonicPanorama::Special:
                    next==SonicScene::SpecialStagePlay?NdsSonicPanorama::SpecialTrack:
                    NdsSonicPanorama::SpecialEmeralds;
            else if(arena && requestedMapWidth>W) panorama=NdsSonicPanorama::BossBattle;
            else if(next==SonicScene::Results && requestedMapWidth>W) panorama=NdsSonicPanorama::Results;
            else if(view.character_art) panorama=NdsSonicPanorama::CharacterArt;
            else if(mapScene && (requestedMapWidth>W || (view.map_stats && (grid&1023)>W))) panorama=NdsSonicPanorama::WorldMap;
        }
        const int wide=std::clamp(requestedMapWidth,W,maxMapWidth);
        const int menuWidth=wide*menuRows/H;
        const int panelWidth=grid?(grid&1023):menuWidth;
        const int span=view.map_stats?std::clamp(panelWidth&~1,W,maxMapWidth):wide;
        const int backdropLcd=view.character_art?0:lcd;
        nds_gpu2d_set_sonic_panorama(panorama,panorama!=NdsSonicPanorama::None?1u<<backdropLcd:0,
                                    panorama!=NdsSonicPanorama::None?span:W,0);
        if(panorama==NdsSonicPanorama::WorldMap) nds_gpu2d_set_sonic_world_map(sceneWork);
        if(automatic && next==SonicScene::Other && previous>=0) lcd=previous;
        // The map task resumes one scanout before the Act Select LCD
        // finishes fading. Arm the panorama above, but present that final
        // panel at its original size on both confirmation and Back.
        const bool lastActPanel=scene==SonicScene::ZoneActSelect && next==SonicScene::ZoneMap;
        if(next==SonicScene::MainMenu) {
            if(scene!=next) { columnMenu=true; rootRow=-1; }
            updateMenuPage();
        }
        if(next!=scene || previous!=lcd) {
            if(next!=SonicScene::BossTransition || scene!=next)
                fprintf(stderr,"layout scene=%d lcd=%d mode=%d\n",int(next),lcd,mode);
            scene=next;
            previous=lcd;
        }
        if(!automatic || lcd<0 || scene==SonicScene::Gameplay) return nullptr;
        auto top=nds_gpu2d_framebuffer(0), bottom=nds_gpu2d_framebuffer(1);
        if(lastMapPanel && lastMapSpan) {
            uint16_t published=0;
            const auto* backdrop=nds_gpu2d_sonic_panorama(lcd,NdsSonicPanorama::WorldMap,&published);
            if(backdrop && published==lastMapSpan) {
                mapHud(backdrop,published,lastMapSpan,true);
                return nullptr;
            }
        }
        if(scene==SonicScene::ZoneActSelect || lastActPanel) {
            if(wide>W) {
                // The native selection panel remains the touch grid. Extend
                // its striped backdrop into the display margins during fades.
                const auto* src=lcd?bottom:top;
                const int left=(wide-W)/2;
                for(int y=0;y<H;++y) {
                    const auto* pixels=src+y*W;
                    auto* row=mapCanvas.data()+y*wide;
                    std::fill_n(row,wide,pixels[0]);
                    std::copy_n(pixels,W,row+left);
                }
                mapWidth=wide;
            }
            return nullptr;
        }
        // After the world reaches black, the LCDs can still hold a dim
        // previous-life HUD. Keep black only until fresh loading art arrives.
        if(fadedOut) {
            const auto* src=lcd?bottom:top;
            fadedOut=std::all_of(src,src+W*H,[](uint32_t c){return !(c&0xc0c0c0u);});
            if(fadedOut) {
                mapWidth=cardWidth;
                std::fill_n(mapCanvas.data(),mapWidth*H,0xff000000u);
                return nullptr;
            }
        }
        if(special) {
            uint16_t published=0;
            const auto* backdrop=wide>W?nds_gpu2d_sonic_panorama(lcd,panorama,&published):nullptr;
            if(published!=wide) backdrop=nullptr;
            const auto* fg=view.special_intro_art?nds_gpu2d_menu_foreground():nullptr;
            if(fg) specialIntro(top,fg,backdrop,wide,bottom,resizing && nds_gpu3d_output_width()==raster);
            else {
                mapWidth=wide;
                auto* out=mapCanvas.data();
                const auto* source=lcd?bottom:top;
                if(backdrop) std::copy_n(backdrop,wide*H,out);
                else for(int y=0;y<H;y++) {
                    auto* line=out+y*wide;
                    std::fill_n(line,wide,source[y*W]);
                    std::copy_n(source+y*W,W,line+(wide-W)/2);
                }
                const auto* status=lcd?top:bottom;
                // BG2 keeps the old touch button through the white fade.
                // Replace its backing while the runner crosses it in 3D.
                if(launch && lcd==1) {
                    if(const auto* model=nds_gpu2d_menu_foreground())
                        for(int y=69;y<182;++y) for(int x=8;x<124;++x)
                            if(!model[y*W+x])
                                out[y*wide+(wide-W)/2+x]=source[y*W+255];
                }
                if(view.special_stage_play && sonic_rings_panel(status)) specialHud(status,out,wide);
            }
            return nullptr;
        }
        if(panorama!=NdsSonicPanorama::None) {
            uint16_t published=0;
            const auto* backdrop=nds_gpu2d_sonic_panorama(backdropLcd,panorama,&published);
            const auto* foreground=view.character_art?nds_gpu2d_menu_foreground():nullptr;
            if(backdrop && published==span && (!view.character_art || foreground)) {
                if(arena) {
                    mapWidth=published;
                    auto* out=mapCanvas.data();
                    std::copy_n(backdrop,published*H,out);
                    const auto* status=lcd?top:bottom;
                    if(showBossPanel(status)) {
                        overlay(status+81*W+18,W,98,47,published-77,3,74,36,0xff696969u,out,published);
                        if(turtle && lcd==0)
                            overlay(nds_gpu2d_menu_foreground(),W,W,H-16,published-W/2,H-(H-16)/2,
                                    W/2,(H-16)/2,0,out,published);
                    }
                    return nullptr;
                }
                if(foreground) {
                    carousel(backdrop,published,foreground,top,menuWidth);
                    return nullptr;
                }
                if(view.map_stats) mapHud(backdrop,published,span);
                else {
                    std::copy_n(backdrop,published*H,mapCanvas.data());
                    mapWidth=published;
                }
                return nullptr;
            }
        }
        // The opening uses the bottom LCD for both portraits and models.
        // At native width the generic menu overlay would replace the
        // portraits with the top LCD's animated logo.
        if(scene==SonicScene::OpeningAnimation) {
            if(wide==W) return bottom;
            mapWidth=wide;
            openingFrame(bottom,mapCanvas.data(),wide);
            return nullptr;
        }
        if(wide>W && scene==SonicScene::PublisherSplash) {
            const auto* src=lcd?bottom:top;
            mapWidth=wide;
            const int left=(wide-W)/2;
            for(int y=0;y<H;++y) {
                auto* row=mapCanvas.data()+y*wide;
                auto surround=[&](int x) {
                    unsigned r=0,g=0,b=0;
                    for(int j=-16;j<16;++j) {
                        auto c=src[std::clamp(y+j,0,H-1)*W+x];
                        r+=c&255; g+=(c>>8)&255; b+=(c>>16)&255;
                    }
                    return 0xff000000u | (r/32) | ((g/32)<<8) | ((b/32)<<16);
                };
                if(left) std::fill_n(row,left,surround(0));
                std::copy_n(src+y*W,W,row+left);
                if(left+W<wide) std::fill_n(row+left+W,wide-W-left,surround(W-1));
            }
            return nullptr;
        }
        if(view.title_prompt) {
            std::copy_n(top,W*H,canvas.data());
            title(bottom);
            lcd=1;
            if(wide>W) {
                // The scrolling zigzag wraps at 256 columns. Its first 16
                // rows are free of artwork and mirror down each 32-row tile.
                mapWidth=wide;
                const int left=(wide-W)/2, right=wide-W-left;
                for(int y=0;y<H;++y) {
                    auto* row=mapCanvas.data()+y*wide;
                    const auto* tile=top+std::min(y%32,31-y%32)*W;
                    std::copy_n(tile+W-left,left,row);
                    std::copy_n(canvas.data()+y*W,W,row+left);
                    std::copy_n(tile,right,row+left+W);
                }
                return nullptr;
            }
        } else if(view.menu_art) {
            auto fg=nds_gpu2d_menu_foreground();
            if(scene==SonicScene::MainMenu && columnMenu) {
                menuColumns(fg,top,menuWidth);
                return nullptr;
            }
            if(!fg) return nullptr;
            std::copy_n(top,W*H,canvas.data());
            overlay(fg,W,W,H,0,0,W,H);
            lcd=1;
        } else if(view.map_stats) {
            // Keep the panel and touch grid fixed until the wider backdrop arrives.
            mapHud(bottom,W,span);
            return nullptr;
        } else if(view.stage_ready_art) {
            // After a checkpoint reload the first Ready task still exposes
            // the old, dark gameplay LCD for one scanout between white frames.
            if(firstReady) {
                mapWidth=cardWidth;
                std::fill_n(mapCanvas.data(),cardWidth*H,0xffffffffu);
                return nullptr;
            }
            auto art=lcd?top:bottom;
            std::copy_n(lcd?bottom:top,W*H,canvas.data());
            const auto& labels=sonic_stage_ready_labels(art);
            // Keep the thin act number at native size below the silhouette.
            constexpr int w=kSonicStageLabelsWidth;
            constexpr int h=kSonicStageLabelsHeight;
            overlay(labels.data(),w,w,52,W-w/2-4,46,w/2,26);
            overlay(labels.data()+74*w,w,w,h-74,(W-w)/2,120,w,h-74);
            const bool ticker=(art[149*W+8]&0xffffff)>=0xe0e0e0 && !(art[153*W+8]&0xffffff) &&
                (art[179*W+8]&0xffffff)>=0xe0e0e0;
            if(ticker)
                std::copy_n(art+148*W,W*32,canvas.data()+160*W);
            if(scene==SonicScene::StageReady && wide>W) {
                // The ticker scrolls two texels per frame and wraps every
                // 128 frames. Continue the same tile across both margins.
                const int left=(wide-W)/2;
                for(int y=0;y<H;++y) {
                    const auto* src=canvas.data()+y*W;
                    auto* row=mapCanvas.data()+y*wide;
                    const int right=wide-W-left;
                    if(ticker && y>=160) {
                        std::copy_n(src+W-left,left,row);
                        std::copy_n(src,right,row+left+W);
                    } else {
                        std::fill_n(row,left,src[0]);
                        std::fill_n(row+left+W,right,src[W-1]);
                    }
                    std::copy_n(src,W,row+left);
                }
                mapWidth=wide;
                return nullptr;
            }
        } else if(view.boss_panel) {
            for(int i=0;i<2;++i) {
                auto status=i?bottom:top;
                if(!showBossPanel(status)) continue;
                lcd=1-i;
                std::copy_n(i?top:bottom,W*H,canvas.data());
                // Keep every source texel until the final surface scale.
                {
#ifdef _WIN32
                    overlay(status+81*W+18,W,98,47,W-77,3,74,36,0xff696969u);
#else
                    panel=status+81*W;
#endif
                    // BG1 carries the animated partner, independently of
                    // the blue BG2 wallpaper, speech and health counter.
                    if(turtle && i==1)
                        // The final 16 rows are a blank footer on the status LCD.
                        overlay(nds_gpu2d_menu_foreground(),W,W,H-16,W/2,H-(H-16)/2,W/2,(H-16)/2);
                }
                return canvas.data();
            }
            return nullptr;
        } else return nullptr;
        return canvas.data();
    }
};
