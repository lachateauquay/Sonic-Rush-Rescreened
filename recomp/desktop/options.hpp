#pragma once

namespace desktop {
struct Options {
    enum { LCD, Camera, Zoom, BossZoom, Volume, Stick, Reticle, Resolution, Backend, Mode, VSync, Buffer, Count };
    static constexpr int modes[][2]={
#include "resolutions.inc"
    };
    static constexpr int resolutions=sizeof(modes)/sizeof(modes[0]);
    static constexpr int counts[]={7,3,5,5,6,3,2,resolutions,3,3,2,2};
    static constexpr const char* drivers[]={"D3D11","direct3d12","vulkan"};
    enum { Windowed, Borderless, Fullscreen };
    static constexpr int displayBar=resolutions+3+3+2+2;
    static constexpr int desktopSizeBar=displayBar+1, desktopBars=desktopSizeBar+1;
    bool displayPage=false, consumeBack=false;
    int volume=5,stick=0,reticle=0;
    static constexpr int commonBars=7+3+5+5+6+3+2;
    int resolution=3,backend=0,mode=Windowed;
    bool vsync=false,triple=false;
    int cursor=0,age=0,previous=0,notice=0;
    int steps[Count]{};
    int reveal=32;
    bool selected=false,visible=false,ready=false;
    std::vector<uint32_t> canvas,android,desktop;
    unsigned char font[35*8]{};
    static constexpr int height=288,barSize=200*22;
    int columns=0;
    const char* message=nullptr;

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
        ready=load("lcd-font.bin",android,commonBars,true) &&
              load("desktop-bars.bin",desktop,desktopBars,false);
        return ready;
    }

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
            }
        }
        fclose(f);
    }
    void warn(const char* text) { notice=120; message=text; }
    void save(int lcd,int camera,int zoom,int bossZoom) {
        auto f=fopen("display.cfg.tmp","w");
        if(!f) { warn("CANNOT SAVE SETTINGS"); return; }
        int bytes=fprintf(f,"v1 %d %d %d %d %d %d %d %d %d %d %d %d\n",resolution,backend,lcd,camera,zoom,mode,int(vsync),int(triple),bossZoom,volume,stick,reticle);
        if(fclose(f) || bytes<0 || !MoveFileExA("display.cfg.tmp","display.cfg",MOVEFILE_REPLACE_EXISTING))
            warn("CANNOT SAVE SETTINGS");
    }

    // Borrow the hidden Download Demo slot. The guest manages every original
    // row and submenu. Only consume pulses while traversing the new rows.
    int sound=-1;
    unsigned input(unsigned keys,int& delta) {
        sound=-1;
        int pressed=keys&~previous;
        previous=keys;
        if(!visible) { age=0; return keys; }
        if(!(keys&2)) consumeBack=false;
        if(displayPage && (pressed&2)) {
            displayPage=false;
            consumeBack=true;
            sound=1;
            cursor=Resolution;
            notice=0;
        }
        if(consumeBack) return keys&~(2|1|192|48);
        int vertical=keys&192;
        if(!vertical || (pressed&192)) age=0;
        if(vertical) {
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
            if(!selected) cursor=up?Resolution:0;
            else if(next>=0 && next<=Resolution) {
                cursor=next;
                sound=4;
                return keys;
            }
            return keys|(up?64:128);
        }
        if(!selected) return keys;
        if(!displayPage && cursor==Resolution) {
            if(pressed&49) { displayPage=true; sound=0; }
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
    void tag(int y,const char* text) {
        int width=5;
        for(auto p=text;*p;p++) width+=advance(*p);
        const char* letters="ABCDEFGHIJKLMNOPRSTUVWXYZ0123456789";
        for(int j=0;j<14;j++) {
            auto line=&canvas[(y+j)*columns+(columns-width)/2];
            int inset=(j==0 || j==13)?2:0;
            std::fill(line+inset,line+width-inset,0xff081031);
            if(j<3 || j>=11) continue;
            int pen=3;
            for(auto p=text;*p;p++) {
                auto glyph=strchr(letters,*p);
                int mask=glyph?font[(glyph-letters)*8+j-3]:0;
                for(int bit=0;bit<8;bit++) if(mask&(1<<bit))
                    line[pen+bit-(*p=='1')]=0xffffffff;
                pen+=advance(*p);
            }
        }
    }
    bool draw(int option,int w,int h,int lcd,int camera,int zoom,int bossZoom) {
        visible=ready && option>0;
        selected=visible && (option&1);
        if(!selected) displayPage=false;
        if(!visible) { cursor=0; std::fill_n(steps,Count,0); return false; }
        const auto* src=nds_gpu2d_framebuffer(1);
        const bool entering=option&2;
        if(entering) reveal=0;
        else if(reveal<40) ++reveal;
        const int guest=(((option>>2)&255)==144)?5:4;
        columns=std::clamp((w*height/h)&~1,320,640);
        canvas.resize(columns*height);
        int extension=std::min(96,columns-256),shift=(columns-256-extension)/2;
        const int scroll=displayPage?guest+Resolution:selected?std::max(0,cursor-4):0;
        const int rows=displayPage?Count-Resolution:guest+5;
        const int pitch=displayPage?34:guest==5?24:26;
        const int first=(height-(rows-1)*pitch-22)/2;
        auto background=[](int y){return (144+((y-144)&31))*256;};
        for(int y=0;y<height;y++) for(int x=0;x<columns;x++) {
            int u=x%480;
            canvas[y*columns+x]=src[background(y)+(u<240?u:479-u)];
        }
        for(int y=72;y<120;y++) for(int x=8;x<52;x++) {
            auto c=src[y*256+x];
            if(c!=src[background(y)+x]) canvas[(y+48)*columns+x+shift/2]=c;
        }
        // The native rail shares scanlines with the moving highlights.
        // Rebuild its two-pixel outline and diagonal caps on the menu grid.
        const int progress=entering?std::clamp((option>>10)-24,0,guest*24):guest*24;
        const int bottom=first+(progress?22+(height-2*first-22)*progress/(guest*24):0);
        for(int y=first-10;bottom>first && y<bottom+10;y++) {
            const int inset=std::max({0,first-y-1,y-bottom});
            for(int x=inset;x<10;x++)
                canvas[(y+1)*columns-10+x]=x<inset+2?0xff000000:0xfffbfbfb;
        }
        int values[]={lcd,camera,(zoom+4)%5,(bossZoom+4)%5,volume,stick,reticle,resolution,backend,mode,vsync,triple};
        constexpr int slide[]={64,61,58,57,56};
        for(int index=scroll;index<scroll+rows;index++) {
            // Only Player Data has a complete source during the unfold.
            // The last stacked scanout trails the guest task by two frames.
            const int age=index==0 ? (entering?progress/2:12) :
                displayPage?12:reveal-2-(index-1)*2;
            if(age<=0) continue;
            int sy=24+index*24,left=54,row=index-guest;
            const uint32_t* bar=nullptr;
            if(row<0) {
                while(left<246 && src[(sy+10)*256+left]==src[background(sy+10)+left]) ++left;
            } else {
                bool active=selected && cursor==row;
                steps[row]=std::clamp(steps[row]+(active?1:-1),0,4);
                left=slide[steps[row]];
                int offset=values[row];
                for(int n=row<Resolution?0:Resolution;n<row;n++) offset+=counts[n];
                if(row==Resolution && !displayPage) offset=displayBar;
                else if(row==Resolution && mode==Fullscreen) offset=desktopSizeBar;
                if(active) offset+=row<Resolution?commonBars:desktopBars;
                bar=(row<Resolution?android:desktop).data()+offset*barSize;
            }
            if(left>=246) continue;
            const int remaining=std::max(0,12-age);
            const int offset=(columns-10-shift-left)*remaining*remaining/144;
            for(int j=0;j<22;j++) {
                auto line=canvas.data()+(first+(index-scroll)*pitch+j)*columns;
                const int end=std::min(246+extension,columns-10-shift-offset);
                for(int x=left;x<end;x++) {
                    int u=x<left+100?x:x<left+100+extension?left+100+(x-left)%2:x-extension;
                    if(u>=246 || u-left>=200) break;
                    auto c=bar?bar[j*200+u-left]:src[(sy+j)*256+u];
                    if(bar?c!=0:c!=src[background(sy+j)+u]) line[shift+offset+x]=c;
                }
                if(end>left && shift+offset+end<columns-10)
                    std::fill(line+shift+offset+end,line+columns-10,line[shift+offset+end-1]);
            }
        }
        tag(7,displayPage?"DISPLAY":"OPTIONS");
        for(int y=0;y<14;y++) {
            int reach=8-std::abs(2*y-13)/2;
            auto line=canvas.data()+(7+y)*columns;
            for(int d=0;d<reach+10;d++) {
                if(d==reach || d==reach+4 || d==reach+8) continue;
                line[columns/2-25-d]=line[columns/2+24+d]=
                    d<reach?0xff081031:d<reach+4?0xff0052bd:0xff00d8f8;
            }
        }
        const char* help[]={"CHANGE THE LCD GRID","CHANGE CAMERA FRAMING","SHOW MORE OR LESS TERRAIN","SHOW MORE OF THE BOSS ARENA",
                            "SET THE GAME VOLUME","SET THE ANALOG STICK DEAD ZONE","MARK HOMING ATTACK TARGETS",
                            mode==Fullscreen?"FULLSCREEN USES DESKTOP SIZE":"CHANGE WINDOW SIZE",
                            "CHANGE GRAPHICS BACKEND","CHANGE WINDOW MODE",
                            "SYNC TO THE MONITOR","TRIPLE CAN ADD INPUT DELAY"};
        if(notice>0) { --notice; tag(height-21,message); }
        else if(selected && !entering) tag(height-21,!displayPage && cursor==Resolution?"OPEN DISPLAY SETTINGS":help[cursor]);
        return true;
    }
};
}
