#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace desktop {
struct Options {
    enum { LCD, Camera, Zoom, HudSize, PipeStick, BossZoom, Volume, Stick, Reticle, Resolution, Backend, Mode, VSync, Buffer, Scale3D, Supersample, Count };
#ifdef _WIN32
    static constexpr int firstRow=LCD,lastRow=Resolution;
    static constexpr int modes[][2]={
#include "resolutions.inc"
    };
    static constexpr int resolutions=sizeof(modes)/sizeof(modes[0]);
#else
    // SDL has no Windows presenter or display submenu. Keep the actual
    // sheet indices while exposing only the supported zoom controls.
    static constexpr int firstRow=Zoom,lastRow=PipeStick,resolutions=0;
#endif
    static constexpr int visibleRows=std::min(5,lastRow-firstRow+1);
    static constexpr int maxScroll=lastRow-firstRow+1-visibleRows;
    static constexpr int counts[]={7,3,5,2,2,5,6,3,2,resolutions,3,3,2,2,4,4};
    static constexpr const char* drivers[]={"D3D11","direct3d12","vulkan"};
    enum { Windowed, Borderless, Fullscreen };
    static constexpr int displayBar=resolutions+3+3+2+2+4+4;
    static constexpr int desktopSizeBar=displayBar+1, desktopBars=desktopSizeBar+1;
    static constexpr int displayTravel=24;
    bool displayPage=false, consumeBack=false;
    int displayFrame=displayTravel, closingSelection=Resolution;
    int displaySteps[Count-Resolution]{};
    int volume=5,stick=0,reticle=0,hudSize=1,pipeStick=0;
    static constexpr int commonBars=7+3+5+2+2+5+6+3+2;
    int resolution=3,backend=0,mode=Windowed;
    int scale3D=1,samples=1;
    bool vsync=false,triple=false;
    int cursor=firstRow,age=0,previous=0,notice=0;
    int steps[Count]{};
    int reveal=32;
    bool selected=false,visible=false,ready=false;
    std::vector<uint32_t> canvas,android,desktop;
    unsigned char font[35*8]{};
    static constexpr int height=288,barSize=200*22;
    int columns=0;
    const char* message=nullptr;
    bool pointerSelected=false;
    unsigned pointerGuestTouch=0;
    unsigned pointerGuestFrames=0;
    int pointerStartX=0,pointerStartY=0,pointerLastY=0,manualScroll=-1;
    bool pointerTracking=false,pointerDragged=false;
    struct HitBox {
        int left,top,right,bottom;
        bool contains(int x,int y) const {
            return x>=left && x<right && y>=top && y<bottom;
        }
    };
    HitBox pointerBack{};
    std::vector<HitBox> pointerRows;
    int guestRows=0, firstPointerRow=0;

#ifdef _WIN32
    bool resize(HWND window,int index) {
        MONITORINFO info{};
        info.cbSize=sizeof(info);
        if(!GetMonitorInfo(MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST),&info)) return false;
        RECT area=info.rcWork,screen=info.rcMonitor;
        int width=modes[index][0],height=modes[index][1];
        const bool borderless=mode!=Windowed;
        if(borderless) area=screen;
        if(mode==Fullscreen) {
            width=area.right-area.left;
            height=area.bottom-area.top;
        } else if(!borderless) {
            RECT frame{0,0,width,height};
            AdjustWindowRect(&frame,WS_OVERLAPPEDWINDOW,FALSE);
            width=frame.right-frame.left;
            height=frame.bottom-frame.top;
        }
        if(width>area.right-area.left || height>area.bottom-area.top) return false;
        if(IsZoomed(window)) ShowWindow(window,SW_RESTORE);
        auto old=GetWindowLongPtr(window,GWL_STYLE);
        SetWindowLongPtr(window,GWL_STYLE,(old&~(WS_POPUP|WS_OVERLAPPEDWINDOW)) |
                         (borderless?WS_POPUP:WS_OVERLAPPEDWINDOW));
        if(!SetWindowPos(window,nullptr,(area.left+area.right-width)/2,(area.top+area.bottom-height)/2,
                         width,height,SWP_FRAMECHANGED|SWP_NOZORDER|SWP_NOACTIVATE)) {
            SetWindowLongPtr(window,GWL_STYLE,old);
            return false;
        }
        resolution=index;
        return true;
    }

    bool fit(HWND window) {
        if(resize(window,resolution)) return true;
        for(int n=resolutions-1;n>=0;--n)
            if(n!=resolution && resize(window,n)) return true;
        return false;
    }

#endif
    bool assets() {
        auto load=[&](const char* name,std::vector<uint32_t>& dst,int total,bool glyphs) {
            auto f=fopen(name,"rb");
            if(!f) return false;
            dst.resize(total*2*barSize);
            bool ok=(!glyphs || fread(font,1,sizeof(font),f)==sizeof(font)) &&
                fread(dst.data(),4,dst.size(),f)==dst.size() && fgetc(f)==EOF;
            fclose(f);
            if(ok) for(auto& pixel:dst) pixel=__builtin_bswap32(pixel);
            return ok;
        };
        ready=load("lcd-font.bin",android,commonBars,true);
        if(lastRow==Resolution && ready) ready=load("desktop-bars.bin",desktop,desktopBars,false);
        return ready;
    }

    void warn(const char* text) { notice=120; message=text; }
#ifdef _WIN32
    void load(int& lcd,int& camera,int& zoom,int& bossZoom) {
        auto f=fopen("display.cfg","r");
        if(!f) return;
        int r,b,l,c,z;
        // The original five values stay readable in either version.
        if(fscanf(f,"v1 %d %d %d %d %d",&r,&b,&l,&c,&z)==5 &&
           unsigned(r)<resolutions && unsigned(b)<3 && unsigned(l)<7 &&
           unsigned(c)<3 && unsigned(z)<5) {
            int m,v,t;
            if(fscanf(f," %d %d %d",&m,&v,&t)==3 && unsigned(m)<3 && unsigned(v)<2 && unsigned(t)<2) {
                mode=m; vsync=v; triple=t;
            }
            resolution=r; backend=b; lcd=l; camera=c; zoom=z;
            int savedBoss;
            bossZoom=fscanf(f," %d",&savedBoss)==1 && unsigned(savedBoss)<5?savedBoss:z;
            int level,deadzone,mark;
            if(fscanf(f," %d %d %d",&level,&deadzone,&mark)==3 &&
               unsigned(level)<6 && unsigned(deadzone)<3 && unsigned(mark)<2) {
                volume=level; stick=deadzone; reticle=mark;
                // Appended to v1 so older profiles keep every existing index.
                int size;
                if(fscanf(f," %d",&size)==1 && unsigned(size)<2) hudSize=size;
                int savedPipe;
                if(fscanf(f," %d",&savedPipe)==1 && unsigned(savedPipe)<2) pipeStick=savedPipe;
                int scale,ss;
                if(fscanf(f," %d %d",&scale,&ss)==2 && scale>=1 && scale<=4 && ss>=1 && ss<=4) {
                    scale3D=scale;
                    samples=ss;
                }
            }
        }
        fclose(f);
    }
    void save(int lcd,int camera,int zoom,int bossZoom) {
        auto f=fopen("display.cfg.tmp","w");
        if(!f) { warn("CANNOT SAVE SETTINGS"); return; }
        int bytes=fprintf(f,"v1 %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n",resolution,backend,lcd,camera,zoom,mode,int(vsync),int(triple),bossZoom,volume,stick,reticle,hudSize,pipeStick,scale3D,samples);
        if(fclose(f) || bytes<0 || !MoveFileExA("display.cfg.tmp","display.cfg",MOVEFILE_REPLACE_EXISTING))
            warn("CANNOT SAVE SETTINGS");
    }

#endif
    // Borrow the hidden Download Demo slot. The guest manages every original
    // row and submenu. Only consume pulses while traversing the new rows.
    int sound=-1;
    void openDisplay() {
        displayPage=true;
        displayFrame=age=0;
        std::fill_n(displaySteps,Count-Resolution,0);
        displaySteps[0]=4;
        sound=0;
    }

    void closeDisplay() {
        closingSelection=cursor;
        displayPage=false;
        displayFrame=age=0;
        sound=1;
        cursor=Resolution;
        notice=0;
    }

    bool displayMoving() const { return displayFrame<displayTravel; }

    void scrollList(int step) {
        if(visible && !displayPage && !displayMoving() && step)
            manualScroll=std::clamp(firstPointerRow+step,0,maxScroll);
    }

    void cancelPointer() {
        pointerTracking=false;
        pointerGuestFrames=0;
    }

    void activatePointer(int x,int y,int& delta) {
        auto native=[&](int dsX,int dsY) {
            pointerGuestTouch=(1u<<28)|(unsigned(dsX)<<12)|(unsigned(dsY)<<20);
            pointerGuestFrames=3;
        };
        if(pointerBack.contains(x,y)) {
            if(displayPage) {
                closeDisplay();
                return;
            }
            native(24,96);
            return;
        }
        for(size_t i=0;i<pointerRows.size();++i) {
            if(!pointerRows[i].contains(x,y)) continue;
            const int index=firstPointerRow+int(i);
            if(index<guestRows) {
                pointerSelected=false;
                native(128,34+24*index);
                return;
            }
            cursor=index-guestRows+firstRow;
            pointerSelected=true;
            sound=0;
            if(cursor==Resolution && !displayPage) openDisplay();
            else delta=1;
            return;
        }
    }

    unsigned pointer(unsigned touch,bool pressed,bool holding,int& delta) {
        if(displayMoving()) {
            cancelPointer();
            return 0;
        }
        const int x=((touch>>12)&255)*columns/256,y=((touch>>20)&255)*height/192;
        if(pressed) {
            pointerTracking=true;
            pointerDragged=false;
            pointerStartX=x;
            pointerStartY=pointerLastY=y;
        }
        if(pointerTracking) {
            if(holding && touch && std::abs(y-pointerLastY)>=22) {
                scrollList((pointerLastY-y)/22);
                pointerLastY=y;
                pointerDragged=true;
            }
            if(!holding) {
                if(!pointerDragged) activatePointer(pointerStartX,pointerStartY,delta);
                pointerTracking=false;
            } else if(!touch) {
                pointerDragged=true;
            }
        }
        if(!pointerGuestFrames) return 0;
        --pointerGuestFrames;
        return pointerGuestTouch;
    }

    unsigned input(unsigned keys,int& delta) {
        sound=-1;
        int pressed=keys&~previous;
        previous=keys;
        if(!visible) { age=0; return keys; }
        if(!(keys&2)) consumeBack=false;
        if(!displayMoving() && displayPage && (pressed&2)) {
            closeDisplay();
            consumeBack=true;
        }
        if(consumeBack || displayMoving()) return keys&~(2|1|192|48);
        int vertical=keys&192;
        if(!vertical || (pressed&192)) age=0;
        if(vertical) {
            manualScroll=-1;
            int tick=age++;
            keys&=~(192|1);
            if(tick && (tick<18 || (tick-18)%6)) return keys;
            bool up=vertical&64;
            int next=cursor+(up?-1:1);
            if(displayPage) {
                sound=4;
                cursor=next<Resolution?Count-1:next==Count?Resolution:next;
                return keys;
            }
            if(!selected) cursor=up?lastRow:firstRow;
            else if(next>=firstRow && next<=lastRow) {
                cursor=next;
                sound=4;
                return keys;
            }
            else pointerSelected=false;
            return keys|(up?64:128);
        }
        if(!selected) return keys;
        if(!displayPage && cursor==Resolution) {
            if(pressed&49) openDisplay();
            return keys&~49;
        }
        if(pressed&49) {
            delta=(pressed&32)?-1:1;
            sound=(pressed&1)?0:4;
        }
        return keys&~49;
    }

    static int advance(char c) {
        switch(c) {
            case 'I':return 3;
            case ' ':case '1':return 4;
            case 'C':case 'E':case 'F':return 6;
            case 'M':case 'W':return 9;
            default:return 7;
        }
    }
    static int textWidth(const char* text) {
        int width=0;
        for(auto p=text;*p;p++) width+=advance(*p);
        return width;
    }

    void strip(int y,int left,int right,uint32_t color) {
        left=std::max(0,left);
        right=std::min(columns,right);
        if(left<right) std::fill_n(canvas.data()+y*columns+left,right-left,color);
    }

    void text(int x,int y,const char* label) {
        const char* letters="ABCDEFGHIJKLMNOPRSTUVWXYZ0123456789";
        for(auto p=label;*p;p++) {
            auto glyph=strchr(letters,*p);
            if(glyph) for(int j=0;j<8;j++) {
                int mask=font[(glyph-letters)*8+j];
                for(int bit=0;bit<8;bit++) if(mask&(1<<bit)) {
                    int col=x+bit-(*p=='1');
                    if(unsigned(col)<unsigned(columns)) canvas[(y+j)*columns+col]=0xffffffff;
                }
            }
            x+=advance(*p);
        }
    }

    void tag(int y,const char* label,int slide=0) {
        int width=textWidth(label)+5;
        int left=(columns-width)/2-slide;
        for(int j=0;j<14;j++) {
            int inset=(j==0 || j==13)?2:0;
            strip(y+j,left+inset,left+width-inset,0xff081031);
        }
        text(left+3,y+3,label);
    }

    const uint32_t* barFor(int row,int value,bool active,bool display) const {
        int index=value;
        for(int n=row<Resolution?0:Resolution;n<row;n++) index+=counts[n];
        if(row==Resolution) {
            if(!display) index=displayBar;
            else if(mode==Fullscreen) index=desktopSizeBar;
        }
        if(active) index+=row<Resolution?commonBars:desktopBars;
        return (row<Resolution?android:desktop).data()+index*barSize;
    }

    static int backgroundLine(int y) { return (144+((y-144)&31))*256; }

    void drawBack(const uint32_t* src,int x,int top) {
        for(int y=72;y<120;y++) for(int u=8;u<52;u++) {
            auto c=src[y*256+u];
            int col=x+u-8;
            if(unsigned(col)<unsigned(columns) && c!=src[backgroundLine(y)+u])
                canvas[(top+y-72)*columns+col]=c;
        }
    }

    void drawDisplay(const uint32_t* src,const int* values) {
        constexpr int top=21,bottom=274,notch=42;
        int width=std::min(420,columns-18);
        int rest=(columns-width)/2;
        int travel=columns-rest;
        int tick=displayFrame;
        int slide=travel*tick*tick/(displayTravel*displayTravel);
        int left=rest+(displayPage?travel-slide:slide);
        int right=left+width;
        constexpr uint32_t edge=0xff081031,paper=0xfff8f8f8,teal=0xff008888,mint=0xffa0f0df;
        // The original submenu has a beveled white panel, teal title and
        // footer, and a cutaway for the bottom-right Back button.
        for(int y=top;y<bottom;y++) {
            int corner=std::max({0,top+8-y,y-(bottom-9)});
            int cut=std::clamp(y-(bottom-notch-9),0,8);
            int end=right-(y>=bottom-notch?notch:corner+cut);
            strip(y,left+corner,end,edge);
            if(y>top+1 && y<bottom-2)
                strip(y,left+corner+2,end-2,paper);
        }
        for(int y=top+13;y<top+31;y++) strip(y,left+13,right-13,teal);
        for(int y=top+34;y<top+37;y++) strip(y,left+15,right-15,mint);
        for(int y=bottom-30;y<bottom-15;y++) strip(y,left+13,right-notch-3,teal);
        strip(bottom-33,left+15,right-notch-3,mint);
        text(left+(width-textWidth("DISPLAY"))/2,top+18,"DISPLAY");
        constexpr auto footer="A CHANGE   B BACK";
        text(left+(width-notch-textWidth(footer))/2,bottom-27,footer);

        const bool interactive=displayPage && !displayMoving();
        if(interactive) {
            pointerRows.resize(Count-Resolution);
            firstPointerRow=guestRows+Resolution;
            pointerBack={right-notch,bottom-45,right,bottom};
        }
        drawBack(src,right-notch-2,bottom-45);
        for(int row=Resolution;row<Count;row++) {
            int i=row-Resolution;
            bool active=(displayPage?cursor:closingSelection)==row;
            int& step=displaySteps[i];
            step=std::clamp(step+(active?1:-1),0,4);
            constexpr int nudge[]={8,5,2,1,0};
            int x=left+20+nudge[step],end=right-20;
            // Match the 24-pixel Options pitch between the title and help strip.
            int y=61+i*24;
            int extra=end-x-200;
            const auto* bar=barFor(row,values[row],active,true);
            if(interactive) pointerRows[i]={x,y,end,y+22};
            for(int j=0;j<22;j++) for(int col=std::max(0,x);col<std::min(columns,end);col++) {
                int u=col-x;
                int source=u<100?u:u<100+extra?100+(u&1):u-extra;
                auto pixel=bar[j*200+source];
                if(pixel) canvas[(y+j)*columns+col]=pixel;
            }
        }
        const char* help[]={mode==Fullscreen?"FULLSCREEN USES DESKTOP SIZE":"CHANGE WINDOW SIZE",
                            "CHANGE GRAPHICS BACKEND","CHANGE WINDOW MODE",
                            "SYNC TO THE MONITOR","TRIPLE CAN ADD INPUT DELAY",
                            "SHARPEN 3D MODELS","SMOOTH 3D EDGES"};
        const char* hint=notice>0?message:help[(displayPage?cursor:closingSelection)-Resolution];
        int hintX=left+(width-notch-textWidth(hint))/2;
        for(int y=bottom-47;y<bottom-35;y++) strip(y,left+13,right-notch-3,teal);
        text(hintX,bottom-45,hint);
        if(notice>0) --notice;
        if(displayMoving()) ++displayFrame;
    }
    bool draw(int option,int w,int h,int lcd,int camera,int zoom,int bossZoom) {
        visible=ready && option>0;
        if(!visible) {
            pointerSelected=false;
            cancelPointer();
            manualScroll=-1;
        }
        selected=visible && ((option&1) || pointerSelected);
        pointerBack={};
        pointerRows.clear();
        if(!selected) {
            displayPage=false;
            displayFrame=displayTravel;
        }
        if(!visible) { cursor=firstRow; std::fill_n(steps,Count,0); return false; }
        const auto* src=nds_gpu2d_framebuffer(1);
        const bool entering=option&2;
        if(entering) reveal=0;
        else if(reveal<40) ++reveal;
        const int guest=(((option>>2)&255)==144)?5:4;
        columns=std::clamp((w*height/h)&~1,320,640);
        canvas.resize(columns*height);
        int extension=std::min(96,columns-256),shift=(columns-256-extension)/2;
        const bool panel=displayPage || displayMoving();
        const int travelled=columns*displayFrame*displayFrame/(displayTravel*displayTravel);
        const int parentSlide=panel?(displayPage?travelled:columns-travelled):0;
        const int parentCursor=panel?Resolution:cursor;
        const int scroll=manualScroll>=0?manualScroll:selected?std::max(0,parentCursor-firstRow-visibleRows+1):0;
        const int rows=guest+visibleRows;
        const int pitch=guest==5?24:26;
        const int first=(height-(rows-1)*pitch-22)/2;
        guestRows=guest;
        firstPointerRow=scroll;
        if(!panel && !entering) {
            pointerRows.resize(rows);
            pointerBack={8+shift/2,120,52+shift/2,168};
        }
        for(int y=0;y<height;y++) for(int x=0;x<columns;x++) {
            int u=x%480;
            canvas[y*columns+x]=src[backgroundLine(y)+(u<240?u:479-u)];
        }
        drawBack(src,8+shift/2-parentSlide,120);
        // The native rail shares scanlines with the moving highlights.
        // Rebuild its two-pixel outline and diagonal caps on the menu grid.
        const int progress=entering?std::clamp((option>>10)-24,0,guest*24):guest*24;
        const int bottom=first+(progress?22+(height-2*first-22)*progress/(guest*24):0);
        for(int y=first-10;bottom>first && y<bottom+10;y++) {
            const int inset=std::max({0,first-y-1,y-bottom});
            int rail=columns-10-parentSlide;
            strip(y+1,rail+inset,std::min(rail+inset+2,rail+10),0xff000000);
            strip(y+1,rail+inset+2,rail+10,0xfffbfbfb);
        }
        int values[]={lcd,camera,(zoom+4)%5,hudSize,pipeStick,(bossZoom+4)%5,volume,stick,reticle,resolution,backend,mode,vsync,triple,scale3D-1,samples-1};
        constexpr int slide[]={64,61,58,57,56};
        for(int index=scroll;index<scroll+rows;index++) {
            // Only Player Data has a complete source during the unfold.
            // The last stacked scanout trails the guest task by two frames.
            const int age=index==0 ? (entering?progress/2:12) :
                reveal-2-(index-1)*2;
            if(age<=0) continue;
            int sy=24+index*24,left=54,row=index-guest;
            const uint32_t* bar=nullptr;
            if(row<0) {
                while(left<246 && src[(sy+10)*256+left]==src[backgroundLine(sy+10)+left]) ++left;
            } else {
                row+=firstRow;
                bool active=selected && parentCursor==row;
                steps[row]=std::clamp(steps[row]+(active?1:-1),0,4);
                left=slide[steps[row]];
                bar=barFor(row,values[row],active,false);
            }
            if(left>=246) continue;
            const int remaining=std::max(0,12-age);
            const int offset=(columns-10-shift-left)*remaining*remaining/144;
            const int y=first+(index-scroll)*pitch;
            const int origin=shift+offset-parentSlide;
            if(!panel && !entering)
                pointerRows[index-scroll]={shift+offset+left,y,columns-10,y+22};
            for(int j=0;j<22;j++) {
                auto line=canvas.data()+(y+j)*columns;
                const int end=std::min(246+extension,columns-10-shift-offset);
                for(int x=std::max(left,-origin);x<end;x++) {
                    int u=x<left+100?x:x<left+100+extension?left+100+(x-left)%2:x-extension;
                    if(u>=246 || u-left>=200) break;
                    auto c=bar?bar[j*200+u-left]:src[(sy+j)*256+u];
                    if(bar?c!=0:c!=src[backgroundLine(sy+j)+u]) line[origin+x]=c;
                }
                if(end>left && origin+end>0 && shift+offset+end<columns-10)
                    strip(y+j,origin+end,columns-10-parentSlide,line[origin+end-1]);
            }
        }
        tag(7,"OPTIONS",parentSlide);
        for(int y=0;y<14;y++) {
            int reach=8-std::abs(2*y-13)/2;
            int center=columns/2-parentSlide;
            for(int d=0;d<reach+10;d++) {
                if(d==reach || d==reach+4 || d==reach+8) continue;
                auto color=d<reach?0xff081031:d<reach+4?0xff0052bd:0xff00d8f8;
                strip(7+y,center-25-d,center-24-d,color);
                strip(7+y,center+24+d,center+25+d,color);
            }
        }
        const char* help[]={"CHANGE THE LCD GRID","CHANGE CAMERA FRAMING","SHOW MORE OR LESS TERRAIN","ONLY AT 2X ZOOM",
                            pipeStick?"HOLD YOUR PIPE POSITION":"CENTRE ON STICK RELEASE",
                            "SHOW MORE OF THE BOSS ARENA",
                            "SET THE GAME VOLUME","SET THE ANALOG STICK DEAD ZONE","MARK HOMING ATTACK TARGETS",
                            "OPEN DISPLAY SETTINGS"};
        if(panel) {
            tag(height-21,help[Resolution],parentSlide);
            drawDisplay(src,values);
        } else if(notice>0) { --notice; tag(height-21,message); }
        else if(selected && !entering) tag(height-21,help[cursor]);
        return true;
    }
};
}
