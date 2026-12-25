package org.rescreened.rush;

import java.io.DataInputStream;
import java.io.IOException;
import static org.rescreened.rush.VideoLayout.*;

/** Options, submenu projection and pause labels on the guest pixel grid.
 * The runner presents frames and polls buttons. Android touch events may
 * arrive between them. Keep layout, cursor and hit testing under one lock.
 */
final class DisplayOptions {
    private static final String[] CAMERA_HELP={
        "SMOOTH OUT DS SCREEN CHANGES",
        "FOLLOW THE ACTIVE DS SCREEN",
        "KEEP THE PLAYER AT MID HEIGHT"
    };
    private static final String[] CAMERA_NAMES={"ADAPT","DS","CENTER"};
    // Append 1x so existing saved indices keep their meaning.
    private static final int[] WORLD_ROWS={240,288,336,384,192};
    private static final String LCD_GLYPHS="ABCDEFGHIJKLMNOPRSTUVWXYZ0123456789";
    private static final String[] LCD_HELP={
        "HIDE THE LCD GRID",
        "SCALE THE GRID WITH ZOOM",
        "FIX CELL SIZE AT 2 PIXELS",
        "FIX CELL SIZE AT 3 PIXELS",
        "FIX CELL SIZE AT 4 PIXELS",
        "FIX CELL SIZE AT 5 PIXELS",
        "FIX CELL SIZE AT 6 PIXELS"
    };
    private static final String[] LCD_NAMES={"OFF","ADAPT","2 PX","3 PX","4 PX","5 PX","6 PX"};
    byte[] pauseFont() { return lcdFont; }
    private final byte[] lcdFont=new byte[LCD_GLYPHS.length()*8];

    // Order is part of the binary contract with viewport_art.py.
    enum Setting {
        LCD("lcdMode", LCD_NAMES.length),
        CAMERA("framing", CAMERA_NAMES.length),
        ZOOM("zoomIndex", WORLD_ROWS.length),
        HUD_SIZE("hudSize",2),
        PIPE_STICK("pipeStick",2),
        BOSS_ZOOM("bossZoomIndex", WORLD_ROWS.length),
        VOLUME("volume",6), STICK("stick",3), RETICLE("reticle",2);

        final String key;
        final int count;

        Setting(String key, int count) {
            this.key=key;
            this.count=count;
        }

        String hint(int value) {
            switch(this) {
                case LCD: return LCD_HELP[value];
                case CAMERA: return CAMERA_HELP[value];
                case VOLUME: return "SET THE GAME VOLUME";
                case STICK: return "SET THE ANALOG STICK DEAD ZONE";
                case RETICLE: return "MARK HOMING ATTACK TARGETS";
                case HUD_SIZE: return "ONLY AT 2X ZOOM";
                case PIPE_STICK: return value==0?"CENTRE ON STICK RELEASE":"HOLD YOUR PIPE POSITION";
                case BOSS_ZOOM: return "SHOW MORE OF THE BOSS ARENA";
                case ZOOM: return "HIGHER VALUES SHOW MORE TERRAIN";
                default: throw new AssertionError(this);
            }
        }

        int next(int current, int step) {
            return Math.floorMod(current+step, count);
        }
    }

    enum TouchSetting { ENABLED, OPACITY, SIZE, RESET }

    interface Host {
        int menuColumns(int rows);
        int value(Setting setting);
        void cycle(Setting setting, int step);
        int touchValue(TouchSetting setting);
        void adjustTouch(TouchSetting setting,int step);
        void previewTouch();
    }

    static int worldRows(int index) { return WORLD_ROWS[index]; }

    private static final int WIDTH=200, HEIGHT=22;
    private final Setting[] settings=Setting.values();
    private final Host host;
    private final int[][][] bars=new int[settings.length][][];
    private final int controlsRow=settings.length;
    private final int rowCount=controlsRow+1;
    private final int[] steps=new int[rowCount];
    private final int[][] controlsBars=new int[2][WIDTH*HEIGHT];
    private final int[][] controlsValues=new int[2][WIDTH*HEIGHT];
    private final int[][] controlsEntry=new int[2][];
    private static final TouchSetting[] TOUCH_ROWS=TouchSetting.values();
    private static final String[] TOUCH_LABELS={"TOUCH CONTROLS","OPACITY","SIZE","RESET DEFAULTS"};
    private static final int CONTROLS_TOP=39, CONTROLS_PITCH=28;
    private static final int BACK_LEFT=8, BACK_RIGHT=52, BACK_TOP=96, BACK_BOTTOM=144;
    private boolean controls;
    private int controlsCursor;

    DisplayOptions(Host host) {
        this.host=host;
        for(Setting setting:settings)
            bars[setting.ordinal()]=new int[2*setting.count][WIDTH*HEIGHT];
    }

    private static final int EXTRA_ROWS=4;
    private int firstVisible, touchScroll=-1;
    private int top, previous, verticalAge, cursor;
    private boolean selected;
    private static final int ROWS=240;
    private int columns, shift, extension, pitch, first, guestRows;
    private final int[] barStart=new int[rowCount];
    private int reveal=32, progress;
    private final int[] slide={64,61,58,57,56};

    void load(DataInputStream in) throws IOException {
        in.readFully(lcdFont);
        for(int state=0;state<2;state++) {
            for(int[][] bars:this.bars) {
                int count=bars.length/2;
                for(int i=0;i<count;i++) {
                    int[] bar=bars[state*count+i];
                    for(int j=0;j<bar.length;j++) bar[j]=in.readInt();
                }
            }
            int[] template=bars[Setting.RETICLE.ordinal()][state*Setting.RETICLE.count];
            // Keep the original frame, green label area and pink pill.
            // Replace the Reticle lettering with its adjacent blank pixels.
            for(int y=0;y<HEIGHT;y++) for(int x=0;x<WIDTH;x++) {
                int line=y*WIDTH;
                int label=x>=8 && x<64 && y>=5 && y<17?74+(x&1):x;
                int value=x>=128 && x<152 && y>=5 && y<17?122+(x&1):label;
                controlsBars[state][line+x]=template[line+(x>=106 && x<172?176:label)];
                controlsValues[state][line+x]=template[line+value];
            }
            int[] entry=controlsBars[state].clone();
            drawNativeText(entry,7*WIDTH+8,WIDTH,"CONTROLS",state==1,false);
            controlsEntry[state]=entry;
        }
    }

    // Sample the unobstructed 32-line repeat below the native list.
    private int backgroundLine(int y) {
        return (192+144+((y-144)&31))*256;
    }

    // Keep a clean tile for submenus where the frame obscures the
    // background. Both native scroll tasks advance two pixels per tick.
    private final int[] chevrons=new int[240*32];
    private int scroll;
    private boolean haveTile;

    private void backdrop(int[] pixels,int base) {
        for(int y=0;y<32;y++)
            System.arraycopy(pixels,backgroundLine(y),chevrons,y*240,240);
        haveTile=true;
        scroll=0;
        for(int y=0;y<ROWS;y++) {
            int from=backgroundLine(y), dst=base+y*columns;
            for(int x=0;x<columns;x++) {
                int u=x%480;
                pixels[dst+x]=pixels[from+(u<240?u:479-u)]|0xff000000;
            }
        }
        drawBack(pixels,base);
        // Do not stretch a moving highlight down the entire rail.
        int bottom=first+(progress>0?HEIGHT+(ROWS-2*first-HEIGHT)*progress/(guestRows*24):0);
        drawRail(pixels,base,first,bottom);
    }

    private void drawBack(int[] pixels,int base) {
        for(int y=BACK_TOP;y<BACK_BOTTOM;y++) for(int x=BACK_LEFT;x<BACK_RIGHT;x++) {
            int c=pixels[(192+y-24)*256+x];
            if(c!=pixels[backgroundLine(y-24)+x])
                pixels[base+y*columns+x+shift/2]=c|0xff000000;
        }
    }

    private void drawRail(int[] pixels,int base,int start,int bottom) {
        for(int y=start-10;bottom>start && y<bottom+10;y++) {
            int inset=Math.max(0,Math.max(start-y-1,y-bottom));
            for(int x=inset;x<10;x++)
                pixels[base+(y+1)*columns-10+x]=x<inset+2?0xff000000:0xfffbfbfb;
        }
    }

    private void heading(int[] pixels,int base,String title) {
        heading(pixels,base,title,(columns-tagWidth(title))/2);
    }

    private void heading(int[] pixels,int base,String title,int x) {
        int width=tagWidth(title);
        drawTag(pixels,base,columns,x,5,title,width,0);
        // Echo the moving chevrons with pixel-stepped ends on the title.
        for(int y=0;y<14;y++) {
            int line=base+(5+y)*columns;
            int reach=8-Math.abs(2*y-13)/2;
            for(int d=-1;d<reach+10;d++) {
                if(d==reach || d==reach+4 || d==reach+8) continue;
                int color=d<reach?0xff081031:d<reach+4?0xff0052bd:0xff00d8f8;
                pixels[line+x-1-d]=pixels[line+x+width+d]=color;
            }
        }
    }

    // Repeat only the blank two-pixel pattern between text and value.
    // Never rescale the label, player name, multiplier or moving cursor.
    private void drawRow(int[] pixels,int base,int row,int[] bar,int left) {
        // Player Data is the only complete source until the unstacked
        // scanout arrives two frames after the guest task changes.
        if(row<firstVisible || row>=firstVisible+guestRows+EXTRA_ROWS) return;
        int age=row==0?progress/2:reveal-2-(row-1)*2;
        if(age<=0) return;
        int srcY=24+row*24, dstY=first+(row-firstVisible)*pitch;
        if(bar==null) {
            int mid=(192+srcY+10)*256, bg=backgroundLine(srcY+10);
            left=54;
            while(left<246 && pixels[mid+left]==pixels[bg+left]) left++;
        }
        if(left>=246) return;
        int remaining=Math.max(0,12-age);
        int offset=(columns-10-shift-left)*remaining*remaining/144;
        if(bar!=null) barStart[row-guestRows]=shift+offset+left;
        // Pull the lower Zoom rows' value pills into the gap between the virtual
        // controls. Only the blank span before the pill changes width.
        boolean compact=row==guestRows+Setting.BOSS_ZOOM.ordinal() ||
                        row==guestRows+Setting.HUD_SIZE.ordinal();
        if(compact) {
            // The largest D-pad reaches a quarter of the safe width. Move
            // the artwork clear of it after recording the original tap area.
            int labelX=shift+offset+left+8;
            offset+=Math.max(0,(columns+3)/4+2-labelX);
        }
        int gap=compact?-38:extension;
        int seam=left+(compact?108:100);
        drawRowPixels(pixels,base,srcY,dstY,bar,left,246,shift+offset,gap,seam);
    }

    private void drawRowPixels(int[] pixels,int base,int srcY,int dstY,int[] bar,
                               int left,int right,int offset,int gap,int seam) {
        int gapStart=seam+Math.min(0,gap);
        int end=Math.min(right+gap,columns-10-offset);
        for(int j=0;j<HEIGHT;j++) {
            int src=(192+srcY+j)*256, bg=backgroundLine(srcY+j);
            int dst=base+(dstY+j)*columns;
            for(int x=left;x<end;x++) {
                int u=x<gapStart?x:x<seam+gap?seam+(x-left)%2:x-gap;
                if(u>=right || u-left>=WIDTH) break;
                int color=bar==null?pixels[src+u]:bar[j*WIDTH+u-left];
                if(bar==null?color!=pixels[bg+u]:color!=0)
                    pixels[dst+offset+x]=color|0xff000000;
            }
            if(end>left && offset+end<columns-10)
                java.util.Arrays.fill(pixels,dst+offset+end,dst+columns-10,pixels[dst+offset+end-1]);
        }
    }

    // IDs from displayOption in bridge.cpp. Apply the same inverse
    // layout to pixels and touches so native hits stay on their artwork.
    private static final int DATA=1, DIFFICULTY=2, TIME=3, SOUND=4,
                             ERASE=5, LOCKED=6, RECORDS=7, TIME_ATTACK=8;
    // The Sound Test has its own transport and Back touch buttons.
    // Keep the virtual face buttons clear of those native targets.
    static int touchMode(int option,int scene) {
        return option==-SOUND && scene==TouchPad.MENU?TouchPad.HIDDEN:scene;
    }

    private int page;
    private int expand(int v,int cut,int amount) {
        return v-Math.min(amount,Math.max(0,v-cut));
    }

    private int pageY(int y) {
        if(page==RECORDS || page==TIME_ATTACK) {
            // Five 20-line score bars, original 24-line pitch.
            if(y<12) return y;
            if(y<172) return 12+(y-12)/32*24+Math.min(23,(y-12)%32);
            return Math.max(132,y-48);
        }
        int upper=page==SOUND?60:57, lower=page==SOUND?123:121;
        return expand(expand(y,upper,24),lower,24);
    }

    private int pageX(int x,int y) {
        int extra=columns-256, half=extra/2;
        if(page==RECORDS || page==TIME_ATTACK) {
            if(y<132) return expand(x,100,extra);
            return expand(expand(x,6,half),254,extra-half);
        }
        int a=46,b=190;
        if(page==SOUND && y>=52 && y<130) {
            a=85;
            b=170;
        } else if((page==DIFFICULTY || page==TIME || page==ERASE) && y>=72 && y<120) {
            // Keep both choices clear of the middle. Preserve the
            // native gap so a tap between them cannot select either.
            int gap=Math.min(56,extra/3);
            int margin=(extra-gap)/2;
            return expand(expand(expand(x,23,margin),128,gap),232,extra-gap-margin);
        }
        return expand(expand(x,a,half),b,extra-half);
    }

    private boolean recordButtons(int x,int y) {
        int u=x-(columns-256)/2;
        return page==DATA && u>=52 && u<=202 && y>=92 && y<150;
    }

    // Time Attack can be entered without visiting Options. Its top
    // scanline contains one complete horizontal repeat of the sky.
    private int sky(int[] pixels,int x,int y) {
        int phase=y&31;
        return pixels[192*256+((x+Math.min(phase,31-phase))&255)];
    }

    private int presentPage(int[] pixels) {
        columns=Math.max(256,host.menuColumns(ROWS));
        int base=worldBase(pixels);
        scroll=(scroll+2)%480;
        if(page==LOCKED) {
            int width=tagWidth("LOCKED");
            drawTag(pixels,256*192,256,(256-width)/2,89,"LOCKED",width,0);
        }
        for(int y=0;y<ROWS;y++) {
            int v=pageY(y);
            for(int x=0;x<columns;x++) {
                int u=pageX(x,v);
                int sy=v;
                if(recordButtons(x,y)) {
                    u=x-(columns-256)/2;
                    sy=y-12;
                } else if(page==DATA && v>=80 && v<138 && u>=52 && u<=202) {
                    u=42; // White panel behind the moved buttons.
                } else if(page==SOUND && v>=60 && v<=123 &&
                          (u==85 || u==170 || ((v==60 || v==123) && u>=20 && u<236))) {
                    // The playing speaker and arrow can cross the join.
                    // Extend only the turquoise housing between them.
                    u=85;
                    sy=71;
                }
                int color=pixels[(192+sy)*256+u];
                // Only the outer margin and the records viewer expose
                // the scrolling sky. Never key out blue menu controls.
                if(page==TIME_ATTACK || page==RECORDS) {
                    if(color==sky(pixels,u,sy)) color=sky(pixels,x,y);
                } else if(haveTile && (u<18 || u>=202 || sy<22 || sy>=172)
                   && (color&0xff0000)==0 && (color&255)>=220 && ((color>>8)&255)>=124) {
                    int tx=(x+scroll)%480;
                    color=chevrons[(y&31)*240+(tx<240?tx:479-tx)];
                }
                pixels[base++]=color|0xff000000;
            }
        }
        return menuPlane(columns,ROWS);
    }

    synchronized boolean controls() { return controls; }

    private void controls(boolean open) {
        if(controls==open) return;
        controls=open;
        controlsCursor=0;
        host.previewTouch();
    }

    synchronized boolean closeControls() {
        if(!controls) return false;
        controls(false);
        sound=1;
        return true;
    }

    private String touchValue(TouchSetting setting) {
        int value=host.touchValue(setting);
        return setting==TouchSetting.ENABLED?(value==0?"OFF":"ON"):value+"%";
    }

    private int controlsValueCenter() { return columns/2+68; }

    private void drawNativeText(int[] pixels,int top,int width,String text,boolean active,boolean value) {
        int outline=value?(active?0xffa03870:0xffc06088):(active?0xff000040:0xff307068);
        int ink=active?0xfff8f8f8:0xffb8d0d8;
        drawText(pixels,top-1,width,text,outline);
        drawText(pixels,top+1,width,text,outline);
        drawText(pixels,top+width,width,text,outline);
        drawText(pixels,top,width,text,ink);
    }

    private int presentControls(int[] pixels) {
        columns=Math.max(256,host.menuColumns(ROWS));
        shift=(columns-256-(Math.min(96,columns-256)&~1))/2;
        int base=worldBase(pixels);
        scroll=(scroll+2)%480;
        for(int y=0;y<ROWS;y++) for(int x=0;x<columns;x++) {
            int u=(x+scroll)%480;
            pixels[base+y*columns+x]=chevrons[(y&31)*240+(u<240?u:479-u)]|0xff000000;
        }
        drawBack(pixels,base);
        drawRail(pixels,base,CONTROLS_TOP,CONTROLS_TOP+3*CONTROLS_PITCH+HEIGHT);
        heading(pixels,base,"CONTROLS");
        String hint=controlsCursor==TouchSetting.RESET.ordinal()?"RESTORE DEFAULT OPACITY AND SIZE":
            "LEFT OR RIGHT TO CHANGE";
        int hintWidth=tagWidth(hint);
        drawTag(pixels,base,columns,(columns-hintWidth)/2,21,hint,hintWidth,0);
        for(int i=0;i<TOUCH_ROWS.length;i++) {
            int y=CONTROLS_TOP+i*CONTROLS_PITCH;
            boolean active=i==controlsCursor;
            int left=(columns-256)/2+(active?54:58);
            TouchSetting setting=TOUCH_ROWS[i];
            boolean reset=setting==TouchSetting.RESET;
            int center=controlsValueCenter();
            int gap=center-left-140;
            int[] bar=(reset?controlsBars:controlsValues)[active?1:0];
            drawRowPixels(pixels,base,0,y,bar,left,left+WIDTH,0,gap,left+100);
            int line=base+(y+7)*columns;
            drawNativeText(pixels,line+left+8,columns,TOUCH_LABELS[i],active,false);
            if(reset) continue;
            String value=touchValue(setting);
            drawNativeText(pixels,line+center-(tagWidth(value)-5)/2,columns,value,active,true);
            for(int j=0;j<5;j++) {
                int arrow=base+(y+8+j)*columns;
                int color=active?0xfff8f8f8:0xffb8d0d8;
                pixels[arrow+center-21+Math.abs(2-j)]=color;
                pixels[arrow+center+21-Math.abs(2-j)]=color;
            }
        }
        return menuPlane(columns,ROWS);
    }

    synchronized int present(int[] pixels,int option,int lcd) {
        page=option<0?-option:0;
        if(controls) {
            if(option>0 && ((option>>2)&255)!=0) return presentControls(pixels);
            controls(false);
        }
        if(page!=0) {
            top=0;
            selected=false;
            cursor=0;
            return presentPage(pixels);
        }
        top=(option>>2)&255;
        selected=top!=0 && (option&1)!=0;
        boolean entering=(option&2)!=0;
        if(top==0 || entering) {
            touchScroll=-1;
            java.util.Arrays.fill(steps,0);
            cursor=0;
            if(top==0) return lcd;
        }
        guestRows=top==144?5:4;
        reveal=entering?0:Math.min(40,reveal+1);
        progress=entering?Math.min(guestRows*24,Math.max(0,(option>>10)-24)):guestRows*24;
        columns=Math.max(256,host.menuColumns(ROWS));
        extension=Math.min(96,columns-256)&~1;
        shift=(columns-256-extension)/2;
        pitch=guestRows==5?22:24;
        firstVisible=touchScroll>=0?touchScroll:selected?Math.max(0,cursor-EXTRA_ROWS+1):0;
        first=(ROWS-(guestRows+EXTRA_ROWS-1)*pitch-HEIGHT)/2;
        top=first+(guestRows-firstVisible)*pitch;
        int base=worldBase(pixels);
        backdrop(pixels,base);
        for(int row=0;row<guestRows;row++) drawRow(pixels,base,row,null,0);
        java.util.Arrays.fill(barStart,columns);
        for(int row=0;row<rowCount;row++) {
            boolean active=selected && cursor==row;
            steps[row]=Math.max(0,Math.min(slide.length-1,steps[row]+(active?1:-1)));
            int left=entering?option>>10:slide[steps[row]];
            int[] bar;
            if(row==controlsRow) bar=controlsEntry[active?1:0];
            else {
                int value=host.value(settings[row]);
                int index=value+(active?bars[row].length/2:0);
                bar=bars[row][index];
            }
            drawRow(pixels,base,guestRows+row,bar,left);
        }
        boolean topHint=selected && !entering &&
            (cursor==Setting.BOSS_ZOOM.ordinal() || cursor==Setting.HUD_SIZE.ordinal());
        if(topHint) {
            heading(pixels,base,"OPTIONS",20);
            String hint=cursor==Setting.HUD_SIZE.ordinal()?Setting.HUD_SIZE.hint(0):"SHOW MORE OF THE ARENA";
            int width=tagWidth(hint);
            drawTag(pixels,base,columns,columns-width-10,5,hint,width,0);
        } else heading(pixels,base,"OPTIONS");
        if(!entering) {
            if(firstVisible>0) scrollArrow(pixels,base,60,-1);
            if(firstVisible<rowCount-EXTRA_ROWS) scrollArrow(pixels,base,180,1);
        }
        if(selected && !entering && !topHint) {
            String hint=cursor==controlsRow?"ADJUST TOUCH CONTROLS":
                settings[cursor].hint(host.value(settings[cursor]));
            int width=tagWidth(hint);
            drawTag(pixels,base,columns,(columns-width)/2,ROWS-19,hint,width,0);
        }
        return menuPlane(columns,ROWS);
    }

    private void scrollArrow(int[] pixels,int base,int y,int direction) {
        for(int i=0;i<10;i++) {
            int center=base+(y+direction*(5-i))*columns+30+shift/2;
            for(int x=-i-1;x<=i+1;x++)
                pixels[center+x]=i==9 || Math.abs(x)>=i?0xff081031:0xfffbfbfb;
        }
    }

    private int canvasX(int point) { return ((point>>12)&255)*columns/256; }
    private int canvasY(int point) { return ((point>>20)&255)*ROWS/192; }

    synchronized int guestPoint(int point) {
        if(point==0 || controls) return 0;
        if(page!=0) {
            int x=canvasX(point), y=canvasY(point);
            int v=pageY(y), u=pageX(x,v);
            if(recordButtons(x,y)) {
                u=x-(columns-256)/2;
                v=y-12;
            } else if(page==DATA && v>=80 && v<138 && u>=52 && u<=202) return 0;
            if(page==SOUND && (u==85 || u==170 || v==60 || v==123)) return 0;
            return (1<<28)|(u<<12)|(v<<20);
        }
        if(top==0) return point;
        int x=canvasX(point), y=canvasY(point);
        if(x>=8+shift/2 && x<52+shift/2 && y>=96 && y<144) {
            x-=shift/2;
            y-=24;
        } else {
            if(x<shift+54 || x>=columns-10 || y<first || y>=top || (y-first)%pitch>=HEIGHT)
                return 0;
            x-=shift;
            x=Math.min(245,x-Math.max(0,Math.min(extension,x-160)));
            y=24+((y-first)/pitch+firstVisible)*24+(y-first)%pitch;
        }
        return (1<<28)|(x<<12)|(y<<20);
    }

    private int sound=-1;
    synchronized int takeSound() {
        int cue=sound;
        sound=-1;
        return cue;
    }

    synchronized boolean touch(int point) {
        if(controls) {
            int x=canvasX(point),y=canvasY(point);
            if(x>=BACK_LEFT+shift/2 && x<BACK_RIGHT+shift/2 && y>=BACK_TOP && y<BACK_BOTTOM)
                return closeControls();
            int left=(columns-256)/2+54;
            if(x<left || x>=columns-10 || y<CONTROLS_TOP) return true;
            int row=(y-CONTROLS_TOP)/CONTROLS_PITCH;
            if(row<TOUCH_ROWS.length && (y-CONTROLS_TOP)%CONTROLS_PITCH<HEIGHT) {
                controlsCursor=row;
                host.adjustTouch(TOUCH_ROWS[row],x<controlsValueCenter()?-1:1);
                sound=0;
            }
            return true;
        }
        if(top==0 || reveal==0) return false;
        int x=canvasX(point),y=canvasY(point);
        if(Math.abs(x-30-shift/2)<22) {
            if(Math.abs(y-60)<22 && firstVisible>0) touchScroll=0;
            else if(Math.abs(y-180)<22 && firstVisible<rowCount-EXTRA_ROWS)
                touchScroll=rowCount-EXTRA_ROWS;
            else return false;
            sound=4;
            return true;
        }
        if(x<shift+56 || x>=columns-10 || y<top) return false;
        int row=(y-top)/pitch;
        if(row>=EXTRA_ROWS+firstVisible || row>=rowCount || (y-top)%pitch>=HEIGHT) return false;
        if(x<barStart[row]) return false;
        if(selected) cursor=row;
        if(row==controlsRow) controls(true);
        else host.cycle(settings[row],1);
        sound=0;
        return true;
    }

    synchronized int input(int keys) {
        int pressed=keys&~previous;
        previous=keys;
        if(controls) {
            if((pressed&2)!=0) closeControls();
            else if((pressed&192)!=0) {
                controlsCursor=Math.floorMod(controlsCursor+((pressed&64)!=0?-1:1),TOUCH_ROWS.length);
                sound=4;
            } else if((pressed&49)!=0) {
                host.adjustTouch(TOUCH_ROWS[controlsCursor],(pressed&32)!=0?-1:1);
                sound=(pressed&1)!=0?0:4;
            }
            return keys&0xe0000000;
        }
        if(top==0) { sound=-1; verticalAge=0; return keys; }
        // Feed a held direction as pulses so the guest's auto-repeat
        // cannot skip the extra row or trap the cursor on it.
        int vertical=keys&192;
        if(vertical==0 || (pressed&192)!=0) verticalAge=0;
        if(vertical!=0) {
            touchScroll=-1;
            int age=verticalAge++;
            keys&=~(192|1);
            if(age!=0 && (age<18 || (age-18)%6!=0)) return keys;
            boolean up=(vertical&64)!=0;
            int next=cursor+(up?-1:1);
            if(!selected) cursor=up?rowCount-1:0;
            else if(next>=0 && next<rowCount) {
                cursor=next;
                sound=4;
                return keys;
            }
            return keys|(up?64:128);
        }
        if(!selected) return keys;
        if((pressed&49)!=0) {
            int step=(pressed&32)!=0?-1:1;
            if(cursor==controlsRow) {
                if((pressed&1)!=0) {
                    controls(true);
                    sound=0;
                }
            } else {
                host.cycle(settings[cursor],step);
                sound=(pressed&1)!=0?0:4;
            }
        }
        return keys&~49;
    }

    void drawPauseSettings(int[] pixels,int lcd,int brightness) {
        int width=-lcd&1023;
        int base=worldBase(pixels);
        String camera="L3 "+CAMERA_NAMES[host.value(Setting.CAMERA)];
        String label="L2 R2 LCD "+LCD_NAMES[host.value(Setting.LCD)];
        int center=width/2+4, y=(-lcd>>11)+36;
        int size=tagWidth(camera);
        drawTag(pixels,base,width,center-size/2,y,camera,size,brightness);
        size=tagWidth(label);
        drawTag(pixels,base,width,center-size/2,y+17,label,size,brightness);
    }

    private static int advance(char c) {
        switch(c) {
            case 'I': return 3;
            case ' ': case '1': return 4;
            case 'C': case 'E': case 'F': return 6;
            case 'M': case 'W': return 9;
            default: return 7;
        }
    }

    private static int tagWidth(String text) {
        int width=5;
        for(int i=0;i<text.length();i++) width+=advance(text.charAt(i));
        return width;
    }

    static int pauseColor(int color,int brightness) {
        if(brightness==0) return color;
        int result=0xff000000;
        for(int shift=0;shift<=16;shift+=8) {
            int source=(color >>> (shift+2))&63;
            int value=source+(brightness<0?source*brightness:(63-source)*brightness)/16;
            result|=((value<<2)|(value>>4))<<shift;
        }
        return result;
    }

    private void drawTag(int[] pixels,int base,int width,int x,int y,String label,int size,int brightness) {
        int shortcut=label.startsWith("L2")?36:label.startsWith("L3")?18:0;
        int button=pauseColor(0xff0052bd,brightness);
        int background=pauseColor(0xff081031,brightness);
        int ink=pauseColor(0xffffffff,brightness);
        for(int row=0;row<14;row++) {
            int line=base+(y+row)*width+x;
            int inset=row==0 || row==13?2:0;
            for(int i=inset;i<size-inset;i++) pixels[line+i]=i<shortcut?button:background;
            if(row<3 || row>=11) continue;
            drawTextLine(pixels,line+3,label,row-3,ink);
        }
    }

    private void drawText(int[] pixels,int top,int width,String label,int ink) {
        for(int line=0;line<8;line++) drawTextLine(pixels,top+line*width,label,line,ink);
    }

    private static final int[] PERCENT={0,0x23,0x13,0x08,0x04,0x62,0x61,0};

    private void drawTextLine(int[] pixels,int pen,String label,int line,int ink) {
        for(int i=0;i<label.length();i++) {
            char letter=label.charAt(i);
            int glyph=LCD_GLYPHS.indexOf(letter);
            int mask=letter=='%'?PERCENT[line]:glyph<0?0:lcdFont[glyph*8+line];
            for(int bit=0;bit<8;bit++)
                if((mask&(1<<bit))!=0) pixels[pen+bit-(letter=='1'?1:0)]=ink;
            pen+=advance(letter);
        }
    }
}
