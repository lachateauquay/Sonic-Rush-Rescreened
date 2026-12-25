package org.rescreened.rush;

import java.util.Arrays;

/** Touch ownership and button pulses are independent of the Android view. */
final class TouchPad {
    static final int HIDDEN=0, MENU=1, PLAY=2, STYLUS=3;
    static final int LEFT=32, RIGHT=16, UP=64, DOWN=128, DIRECTIONS=240;
    static final int A=1, B=2, SELECT=4, START=8, R=256, L=512, X=1024, Y=2048, FACE=A|B|X|Y;
    static final int PAD=4096, CAMERA=8192, ZOOM=16384;
    static final int DEFAULT_OPACITY=78, MIN_OPACITY=25, MAX_OPACITY=100;
    static final int DEFAULT_SIZE=100, MIN_SIZE=75, MAX_SIZE=125;
    private final int[] targets=new int[32];
    private final int[] held=new int[32];
    private int pending, guest=-1;

    static boolean visible(int scene,boolean enabled) {
        return enabled && (scene==MENU || scene==PLAY);
    }

    static int layout(int mode,int current,boolean enabled,boolean preview) {
        if(!enabled || mode==STYLUS) return HIDDEN;
        if(preview) return PLAY;
        return mode==HIDDEN?current:mode;
    }

    static int opacity(int percent) { return Math.max(MIN_OPACITY,Math.min(MAX_OPACITY,percent)); }
    static int size(int percent) { return Math.max(MIN_SIZE,Math.min(MAX_SIZE,percent)); }

    static float layoutUnit(int width,int height,float base,int size) {
        return Math.min(base*size(size)/100f,Math.min(width/11f,height/4f));
    }

    /** Only a touch gesture or an explicit enable change can restart the idle clock. */
    static final class Visibility {
        static final long IDLE_MS=3500, FADE_MS=280;
        private boolean enabled=true;
        private long fadeAt=-1;
        private int fingers;

        void enabled(boolean value) {
            if(enabled==value) return;
            enabled=value;
            fadeAt=-1;
            fingers=0;
        }

        void firstDisplay(long now) {
            if(enabled && fadeAt<0) fadeAt=now+IDLE_MS;
        }

        void down(int id,long now) {
            if(!enabled) return;
            firstDisplay(now);
            fingers|=1<<id;
        }

        void up(int id,long now) {
            int remaining=fingers&~(1<<id);
            if(fingers!=0 && remaining==0) fadeAt=now+IDLE_MS;
            fingers=remaining;
        }

        void cancel(long now) {
            if(fingers!=0) fadeAt=now+IDLE_MS;
            fingers=0;
        }

        float level(long now) {
            if(!enabled || fadeAt<0) return 0;
            if(fingers!=0 || now<=fadeAt) return 1;
            return Math.max(0,1-(now-fadeAt)/(float)FADE_MS);
        }

        long untilFade(long now) {
            return enabled && fadeAt>=0 && fingers==0?Math.max(0,fadeAt-now):-1;
        }
    }

    static int directions(float x,float y) {
        if(Math.abs(x)>1.7f || Math.abs(y)>1.7f) return 0;
        return (x>.27f?RIGHT:x<-.27f?LEFT:0)|(y>.27f?DOWN:y<-.27f?UP:0);
    }

    boolean press(int id,int target,int direction) {
        targets[id]=target;
        if(target==0 && guest<0) {
            guest=id;
            return true;
        }
        if(target==PAD) held[id]=direction;
        else if(target>0 && target<4096) held[id]=target;
        pending|=held[id];
        return false;
    }

    void move(int id,int target,int direction) {
        if(targets[id]==PAD) held[id]=direction;
        else if((targets[id]&FACE)!=0) held[id]=target&FACE;
    }

    int guest() { return guest; }

    boolean release(int id) {
        held[id]=targets[id]=0;
        if(guest!=id) return false;
        guest=-1;
        return true;
    }

    int held() {
        int result=0;
        for(int mask:held) result|=mask;
        return result;
    }

    int poll() {
        int result=held();
        if((result&(LEFT|RIGHT))!=0) pending&=~(LEFT|RIGHT);
        if((result&(UP|DOWN))!=0) pending&=~(UP|DOWN);
        result|=pending;
        pending=0;
        if((result&(LEFT|RIGHT))==(LEFT|RIGHT)) result&=~(LEFT|RIGHT);
        if((result&(UP|DOWN))==(UP|DOWN)) result&=~(UP|DOWN);
        return result;
    }

    void clear() {
        Arrays.fill(held,0);
        Arrays.fill(targets,0);
        pending=0;
        guest=-1;
    }
}
