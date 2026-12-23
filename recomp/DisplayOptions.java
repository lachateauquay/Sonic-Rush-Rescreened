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
                case BOSS_ZOOM: return "SHOW MORE OF THE BOSS ARENA";
                case ZOOM: return "HIGHER VALUES SHOW MORE TERRAIN";
                default: throw new AssertionError(this);
            }
        }

        int next(int current, int step) {
            return Math.floorMod(current+step, count);
        }
    }

    interface Host {
        int menuColumns(int rows);
        int value(Setting setting);
        void cycle(Setting setting, int step);
    }

    static int worldRows(int index) { return WORLD_ROWS[index]; }

    private static final int WIDTH=200, HEIGHT=22;
    private final Setting[] settings=Setting.values();
    private final Host host;
    private final int[][][] bars=new int[settings.length][][];
    private final int[] steps=new int[settings.length];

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
    private final int[] barStart=new int[settings.length];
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
        // Retain the animated Back button on its original pixel grid.
        for(int y=72;y<120;y++) for(int x=8;x<52;x++) {
            int c=pixels[(192+y)*256+x];
            if(c!=pixels[backgroundLine(y)+x])
                pixels[base+(y+24)*columns+x+shift/2]=c|0xff000000;
        }
        // Do not stretch a moving highlight down the entire rail.
        int bottom=first+(progress>0?HEIGHT+(ROWS-2*first-HEIGHT)*progress/(guestRows*24):0);
        for(int y=first-10;bottom>first && y<bottom+10;y++) {
            int inset=Math.max(0,Math.max(first-y-1,y-bottom));
            for(int x=inset;x<10;x++)
                pixels[base+(y+1)*columns-10+x]=x<inset+2?0xff000000:0xfffbfbfb;
        }
    }

    private void heading(int[] pixels,int base) {
        String title="OPTIONS";
        int width=tagWidth(title), x=(columns-width)/2;
        drawTag(pixels,base,columns,x,5,title,width);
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
        int end=Math.min(246+extension,columns-10-shift-offset);
        for(int j=0;j<HEIGHT;j++) {
            int src=(192+srcY+j)*256, bg=backgroundLine(srcY+j);
            int dst=base+(dstY+j)*columns;
            for(int x=left;x<end;x++) {
                int u=x<left+100?x:x<left+100+extension?left+100+(x-left)%2:x-extension;
                if(u>=246 || u-left>=WIDTH) break;
                int color=bar==null?pixels[src+u]:bar[j*WIDTH+u-left];
                if(bar==null?color!=pixels[bg+u]:color!=0)
                    pixels[dst+shift+offset+x]=color|0xff000000;
            }
            if(end>left && shift+offset+end<columns-10)
                java.util.Arrays.fill(pixels,dst+shift+offset+end,dst+columns-10,
                                      pixels[dst+shift+offset+end-1]);
        }
    }

    // IDs from displayOption in bridge.cpp. Apply the same inverse
    // layout to pixels and touches so native hits stay on their artwork.
    private static final int DATA=1, DIFFICULTY=2, TIME=3, SOUND=4,
                             ERASE=5, LOCKED=6, RECORDS=7, TIME_ATTACK=8;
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
            drawTag(pixels,256*192,256,(256-width)/2,89,"LOCKED",width);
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

    synchronized int present(int[] pixels,int option,int lcd) {
        page=option<0?-option:0;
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
        for(int row=0;row<bars.length;row++) {
            boolean active=selected && cursor==row;
            steps[row]=Math.max(0,Math.min(slide.length-1,steps[row]+(active?1:-1)));
            int left=entering?option>>10:slide[steps[row]];
            int value=host.value(settings[row]);
            int index=value+(active?bars[row].length/2:0);
            drawRow(pixels,base,guestRows+row,bars[row][index],left);
        }
        heading(pixels,base);
        if(!entering) {
            if(firstVisible>0) scrollArrow(pixels,base,60,-1);
            if(firstVisible<bars.length-EXTRA_ROWS) scrollArrow(pixels,base,180,1);
        }
        if(selected && !entering) {
            Setting setting=settings[cursor];
            String hint=setting.hint(host.value(setting));
            int width=tagWidth(hint);
            drawTag(pixels,base,columns,(columns-width)/2,ROWS-19,hint,width);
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
        if(point==0) return 0;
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
        if(top==0 || reveal==0) return false;
        int x=canvasX(point),y=canvasY(point);
        if(Math.abs(x-30-shift/2)<22) {
            if(Math.abs(y-60)<22 && firstVisible>0) touchScroll=0;
            else if(Math.abs(y-180)<22 && firstVisible<bars.length-EXTRA_ROWS)
                touchScroll=bars.length-EXTRA_ROWS;
            else return false;
            sound=4;
            return true;
        }
        if(x<shift+56 || x>=columns-10 || y<top) return false;
        int row=(y-top)/pitch;
        if(row>=EXTRA_ROWS+firstVisible || row>=bars.length || (y-top)%pitch>=HEIGHT) return false;
        if(x<barStart[row]) return false;
        if(selected) cursor=row;
        host.cycle(settings[row],1);
        sound=0;
        return true;
    }

    synchronized int input(int keys) {
        int pressed=keys&~previous;
        previous=keys;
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
            if(!selected) cursor=up?bars.length-1:0;
            else if(next>=0 && next<bars.length) {
                cursor=next;
                sound=4;
                return keys;
            }
            return keys|(up?64:128);
        }
        if(!selected) return keys;
        if((pressed&49)!=0) {
            int step=(pressed&32)!=0?-1:1;
            host.cycle(settings[cursor],step);
            sound=(pressed&1)!=0?0:4;
        }
        return keys&~49;
    }

    void drawPauseSettings(int[] pixels,int lcd) {
        int width=-lcd&1023;
        int base=worldBase(pixels);
        String camera="L3 "+CAMERA_NAMES[host.value(Setting.CAMERA)];
        String label="L2 R2 LCD "+LCD_NAMES[host.value(Setting.LCD)];
        int center=width/2+4, y=(-lcd>>11)+36;
        int size=tagWidth(camera);
        drawTag(pixels,base,width,center-size/2,y,camera,size);
        size=tagWidth(label);
        drawTag(pixels,base,width,center-size/2,y+17,label,size);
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

    private void drawTag(int[] pixels,int base,int width,int x,int y,String label,int size) {
        int shortcut=label.startsWith("L2")?36:label.startsWith("L3")?18:0;
        for(int row=0;row<14;row++) {
            int line=base+(y+row)*width+x;
            int inset=row==0 || row==13?2:0;
            for(int i=inset;i<size-inset;i++) pixels[line+i]=i<shortcut?0xff0052bd:0xff081031;
            if(row<3 || row>=11) continue;
            int pen=line+3;
            for(int i=0;i<label.length();i++) {
                int glyph=LCD_GLYPHS.indexOf(label.charAt(i));
                int mask=glyph<0?0:lcdFont[glyph*8+row-3];
                for(int bit=0;bit<8;bit++)
                    if((mask&(1<<bit))!=0) pixels[pen+bit-(label.charAt(i)=='1'?1:0)]=0xffffffff;
                pen+=advance(label.charAt(i));
            }
        }
    }

}
