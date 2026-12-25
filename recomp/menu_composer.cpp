#include "menu_composer.hpp"

#include <algorithm>

void menu::composeOpeningFrame(const uint32_t* src,uint32_t* out,int span) {
    constexpr int W=256,H=192;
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

menu::CarouselLayout menu::carouselLayout(int width,int menuRows) {
    constexpr int W=256,H=192;
    const int mapWidth=std::max(432,width);
    const int rows=menuRows*mapWidth/width;
    return {mapWidth,rows,mapWidth-W/2,(rows-50-H)/2};
}

static uint32_t fadeFromWhite(uint32_t color,unsigned opacity) {
    auto mix=[&](unsigned v){return 255u-((255u-(v&255))*opacity>>4);};
    return 0xff000000u|(mix(color>>16)<<16)|(mix(color>>8)<<8)|mix(color);
}

void menu::composeCarousel(const uint32_t* art,int pitch,const uint32_t* fg,const uint32_t* top,
                           CarouselLayout layout,unsigned master,int& fadeStep,uint32_t* out) {
    constexpr int W=256,H=192;
    const auto [mapWidth,carouselRows,menuCenter,menuTop]=layout;
    const int footer=carouselRows-50;
    const int portraitWidth=mapWidth-192;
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
    for(int y=0;y<H;y++) for(int x=0;x<W;x++) {
        auto pixel=fg[y*W+x];
        if(!(pixel>>24)) continue;
        const bool icon=(pixel>>24)==menu::relocatedBack;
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
