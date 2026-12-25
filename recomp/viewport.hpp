#pragma once
#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <cmath>

namespace rush_hud {
inline bool reticle=false;

inline uint32_t pauseColor(uint32_t color,int brightness) {
    if(!brightness) return color;
    uint32_t result=0xff000000u;
    for(int shift:{0,8,16}) {
        const int source=(color>>(shift+2))&63;
        const int value=source+(brightness<0?source*brightness:(63-source)*brightness)/16;
        result|=uint32_t((value<<2)|(value>>4))<<shift;
    }
    return result;
}

inline void gain(short* pcm,int samples,int volume) {
    if(volume==5) return;
    for(int i=0;i<samples;++i) pcm[i]=short(int(pcm[i])*volume/5);
}

// Match Player_Action_HomingAttack's half-turn and squared range tests.
// Use the guest-selected target only. No additional object searches.
inline bool inRange(int dx,int dy,unsigned rotation) {
    if(dx<=-182 || dx>=182 || dy<=-182 || dy>=182 || dx*dx+dy*dy>=0x8000) return false;
    const int angle=int(std::lround(std::atan2(double(dy),double(dx))*10430.37835047));
    return uint16_t(angle+(rotation<<8))<0x8000;
}

inline void brackets(uint32_t* pixels,int w,int h,int x,int y) {
    for(int pass=1;pass>=0;--pass)
        for(int sx:{-1,1}) for(int sy:{-1,1})
            for(int i=0;i<6;++i) for(int j=-pass;j<=pass;++j)
                for(int k=-pass;k<=pass;++k) for(int axis=0;axis<2;++axis) {
                    int u=x+sx*(12-(axis?i:0))+j,v=y+sy*(12-(axis?0:i))+k;
                    if(unsigned(u)<unsigned(w) && unsigned(v)<unsigned(h))
                        pixels[v*w+u]=pass?0xff081031:0xffffef38;
                }
}
}

// JNI encodes a world frame as a negative value, leaving -1 for stacked LCDs.
struct WorldViewport {
    static constexpr int minHeight=192, maxHeight=384, maxWidth=896;
    // Ease out from the title card over the white reveal. Both endpoints
    // use the same aspect, including when the requested columns are odd.
    WorldViewport opening(unsigned clock,bool restart=false) const {
        if(restart || clock>=20 || height==192) return *this;
        int t=int(clock);
        int rows=192+((height-192)*t*t*(60-2*t)+4000)/8000;
        int columns=(width*rows+height/2)/height;
        return {columns<256?256:columns,rows};
    }
    // Pause and the stage card share the original centre anchors, but
    // are separate from the scalable clock and enemy-room counter.
    int hudIndex(int kind,int x,int y) const {
        if(kind==11) kind=3;
        if(kind==12) kind=7;
        // The attract prompts are authored around (128,96) on separate LCDs.
        if(kind==9 || kind==10) {
            x+=width/2-128;
            y=std::clamp(y-96+(kind==9?height/4:height-height/4),0,height-1);
        }
        if(kind==4) x+=width-256;
        if(kind==3 || kind==7 || kind==8) x+=(width-256)/2;
        if(kind==6 || kind==8) y+=height-192;
        if(kind==5 || kind==7) y+=(height-192)/2;
        return y*width+x;
    }
    // One translation per group, independent of the individual OBJ cells,
    // their animation bounds and which LCD currently owns the player.
    // Only called on the 384-row grid. Reject whole blocks outside the
    // viewport instead of letting an X offset wrap into an adjacent row.
    int doubleHudIndex(int kind,int x,int y,int roomX,int roomY) const {
        int left=2*x, top=2*y;
        if(kind==4) left+=width-512;
        if(kind==3 || kind==8) left+=width/2-256;
        if(kind==7) {
            // The guest animates (128,40) to (212,12). Keep that trajectory
            // and grow the label and both digits about their shared pivot.
            left+=width/2-128-roomX;
            top+=height/2-96-roomY;
        }
        if(unsigned(left)>=unsigned(width-1) || unsigned(top)>=unsigned(height-1)) return -1;
        return top*width+left;
    }
    // The first 20 frames ease from 192 to 384 rows. Round shared texel
    // boundaries once so adjacent cells never leave a hole or overlap.
    // At either endpoint this is exactly the corresponding integer grid.
    struct HudBlock { int at,cols,rows; };
    HudBlock openingHudBlock(int kind,int x,int y) const {
        const auto edge=[&](int p) { return (p*height+96)/192; };
        const int dx=kind==4 ? width-edge(256) :
                     kind==3 || kind==8 ? width/2-edge(128) : 0;
        const int left=dx+edge(x),right=dx+edge(x+1);
        const int top=edge(y),bottom=edge(y+1);
        if(left<0 || right>width) return {-1,0,0};
        return {top*width+left,right-left,bottom-top};
    }
    // Measure vertical coverage in native 192-row screens. Draw at the
    // same resolution as PAUSE before applying the final display shader.
    void drawZoomHint(uint32_t* pixels,const uint8_t (&font)[12][8],int brightness=0) const {
        if(!font[0][0]) return;
        const char* label=height==192?"1X":height==240?"1.25X":height==288?"1.5X":
                          height==336?"1.75X":height==384?"2X":nullptr;
        if(!label) return;
        int length=0;
        for(auto p=label;*p;++p) length+=*p=='.'?4:7;
        // The USA pause frame is centered four pixels right of the origin.
        const int left=(width-18-length)/2+4,top=height/2+22;
        const auto shortcut=rush_hud::pauseColor(0xff0052bdu,brightness);
        const auto background=rush_hud::pauseColor(0xff081031u,brightness);
        const auto ink=rush_hud::pauseColor(0xffffffffu,brightness);
        for(int y=-3;y<11;++y) {
            int inset=(y==-3 || y==10)?2:0;
            for(int x=-4+inset;x<18+length+4-inset;++x)
                pixels[(top+y)*width+left+x]=x<15?shortcut:background;
        }
        int x=left;
        for(auto text:{"R3",label}) {
            for(auto p=text;*p;++p) {
                if(*p=='.') {
                    for(int y=6;y<8;++y) for(int i=0;i<2;++i)
                        pixels[(top+y)*width+x+i]=ink;
                    x+=4;
                    continue;
                }
                const auto& glyph=font[*p=='R'?10:*p=='X'?11:*p-'0'];
                for(int y=0;y<8;++y) for(int i=0;i<6;++i)
                    if(glyph[y]&(1<<i)) pixels[(top+y)*width+x+i]=ink;
                x+=7;
            }
            x+=4;
        }
    }
    int width=0,height=0;
    static WorldViewport decode(int packed) {
        if(packed<=0) return {};
        WorldViewport view{packed & 1023, packed>>10};
        if(view.width<256 || view.width>maxWidth ||
           view.height<minHeight || view.height>maxHeight) return {};
        return view;
    }
    int packed() const { return (height<<10)|width; }
    int pixelCount() const { return width*height; }
};
