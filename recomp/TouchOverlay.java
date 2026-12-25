package org.rescreened.rush;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.os.SystemClock;
import android.view.DisplayCutout;
import android.view.View;
import android.view.WindowInsets;
import java.util.ArrayList;
import java.util.function.Consumer;
import static org.rescreened.rush.TouchPad.*;

/** Android-only UI drawn over the game surface, with a shared draw and hit layout. */
final class TouchOverlay extends View {
    private final Visibility visibility=new Visibility();
    private boolean preview;
    private final Runnable updateAlpha=()->refreshAlpha(SystemClock.uptimeMillis());
    private int opacity=DEFAULT_OPACITY, size=DEFAULT_SIZE;
    private final Paint paint=new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Drawable dpad, face, bar;
    private final Consumer<String> trace;
    private final ArrayList<Key> keys=new ArrayList<>();
    private int scene, tracedMode=-1, left, top, right, bottom, held;
    private float padX,padY,padRadius;

    private static final class Key {
        final int action;
        final String label;
        final float x,y,rx,ry;
        final boolean round;

        Key(int action,String label,float x,float y,float rx,float ry,boolean round) {
            this.action=action;
            this.label=label;
            this.x=x;
            this.y=y;
            this.rx=rx;
            this.ry=ry;
            this.round=round;
        }

        boolean hit(float px,float py) {
            float dx=(px-x)/rx,dy=(py-y)/ry;
            return round?dx*dx+dy*dy<=1.44f:Math.abs(dx)<=1.06f && Math.abs(dy)<=1.26f;
        }
    }

    TouchOverlay(Context context,Consumer<String> trace) {
        super(context);
        this.trace=trace;
        dpad=graphic("touch_pad");
        face=graphic("touch_face");
        bar=graphic("touch_bar");
        paint.setTypeface(Typeface.create(Typeface.MONOSPACE,Typeface.BOLD));
        paint.setTextAlign(Paint.Align.CENTER);
        setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        setAlpha(0);
    }

    private Drawable graphic(String name) {
        return getContext().getDrawable(getResources().getIdentifier(name,"drawable",getContext().getPackageName()));
    }

    void scene(int mode,boolean enabled,boolean preview) {
        visibility.enabled(enabled);
        int next=TouchPad.layout(mode,scene,enabled,preview);
        boolean layoutChanged=scene!=next || this.preview!=preview;
        if(layoutChanged) {
            this.preview=preview;
            scene=next;
            rebuild();
        }
        if(trace!=null && (mode!=tracedMode || layoutChanged)) {
            tracedMode=mode;
            long now=SystemClock.uptimeMillis();
            trace.accept("visibility scene="+scene+" level="+visibility.level(now)+
                " remaining="+visibility.untilFade(now)+" mode="+mode);
        }
    }

    void appearance(int opacity,int size) {
        int nextOpacity=TouchPad.opacity(opacity);
        int next=TouchPad.size(size);
        if(this.opacity==nextOpacity && this.size==next) return;
        this.opacity=nextOpacity;
        if(this.size!=next) {
            this.size=next;
            rebuild();
        } else refreshAlpha(SystemClock.uptimeMillis());
    }

    void pointerDown(int id) {
        long now=SystemClock.uptimeMillis();
        visibility.down(id,now);
        refreshAlpha(now);
    }

    void pointerUp(int id) {
        long now=SystemClock.uptimeMillis();
        visibility.up(id,now);
        refreshAlpha(now);
    }

    void cancelTouches() {
        long now=SystemClock.uptimeMillis();
        visibility.cancel(now);
        refreshAlpha(now);
    }

    private void refreshAlpha(long now) {
        removeCallbacks(updateAlpha);
        float level=keys.isEmpty()?0:preview?1:visibility.level(now);
        setAlpha(level*opacity/100f);
        if(preview || level==0) return;
        long remaining=visibility.untilFade(now);
        if(remaining>0) postDelayed(updateAlpha,remaining);
        else if(remaining==0) postOnAnimation(updateAlpha);
    }

    @Override protected void onDetachedFromWindow() {
        removeCallbacks(updateAlpha);
        super.onDetachedFromWindow();
    }

    @Override protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        refreshAlpha(SystemClock.uptimeMillis());
    }

    void held(int keys) {
        if(held==keys) return;
        held=keys;
        invalidate();
    }

    @Override public WindowInsets onApplyWindowInsets(WindowInsets insets) {
        DisplayCutout cutout=insets.getDisplayCutout();
        left=cutout==null?0:cutout.getSafeInsetLeft();
        right=cutout==null?0:cutout.getSafeInsetRight();
        top=cutout==null?0:cutout.getSafeInsetTop();
        bottom=cutout==null?0:cutout.getSafeInsetBottom();
        rebuild();
        return insets;
    }

    @Override protected void onSizeChanged(int w,int h,int oldW,int oldH) { rebuild(); }

    private void rebuild() {
        keys.clear();
        int w=getWidth()-left-right,h=getHeight()-top-bottom;
        if(scene==HIDDEN || w<=0 || h<=0) {
            refreshAlpha(SystemClock.uptimeMillis());
            invalidate();
            return;
        }
        float baseUnit=Math.min(h*.12f,Math.max(h*.087f,44*getResources().getDisplayMetrics().density));
        float u=TouchPad.layoutUnit(w,h,baseUnit,size);
        float base=getHeight()-bottom, mid=left+w/2f;
        padRadius=1.2f*u;
        padX=left+1.55f*u;
        padY=base-1.54f*u;
        float actions=getWidth()-right-1.63f*u;
        keys.add(new Key(A,"A",actions+.83f*u,padY,.46f*u,.46f*u,true));
        keys.add(new Key(B,"B",actions,padY+.83f*u,.46f*u,.46f*u,true));
        keys.add(new Key(TouchPad.X,"X",actions,padY-.83f*u,.46f*u,.46f*u,true));
        keys.add(new Key(TouchPad.Y,"Y",actions-.83f*u,padY,.46f*u,.46f*u,true));
        keys.add(new Key(L,"L",padX,padY-1.75f*u,.79f*u,.29f*u,false));
        keys.add(new Key(R,"R",actions,padY-1.75f*u,.79f*u,.29f*u,false));
        if(scene==PLAY) {
            keys.add(new Key(CAMERA,"CAMERA",mid-.94f*u,base-1.79f*u,.84f*u,.33f*u,false));
            keys.add(new Key(ZOOM,"ZOOM",mid+.94f*u,base-1.79f*u,.84f*u,.33f*u,false));
        }
        keys.add(new Key(SELECT,"SELECT",mid-.94f*u,base-.72f*u,.73f*u,.33f*u,false));
        keys.add(new Key(START,scene==PLAY?"PAUSE":"START",mid+.94f*u,base-.72f*u,.73f*u,.33f*u,false));
        if(trace!=null) {
            StringBuilder layout=new StringBuilder("layout ").append(scene)
                .append(' ').append(PAD).append(':').append(Math.round(padX+.75f*padRadius))
                .append(',').append(Math.round(padY));
            for(Key key:keys)
                layout.append(' ').append(key.action).append(':').append(Math.round(key.x))
                    .append(',').append(Math.round(key.y));
            trace.accept(layout.toString());
        }
        long now=SystemClock.uptimeMillis();
        visibility.firstDisplay(now);
        refreshAlpha(now);
        invalidate();
    }

    int hit(float x,float y) {
        if(keys.isEmpty()) return 0;
        if(Math.abs(x-padX)<=padRadius && Math.abs(y-padY)<=padRadius) return PAD;
        int hit=0;
        for(Key key:keys) if(key.hit(x,y)) {
            if(!key.round) return key.action;
            hit|=key.action;
        }
        return hit;
    }

    int direction(float x,float y) {
        return padRadius==0?0:TouchPad.directions((x-padX)/padRadius,(y-padY)/padRadius);
    }

    private void drawShape(Canvas c,Drawable image,float x,float y,float rx,float ry) {
        image.setBounds(Math.round(x-rx),Math.round(y-ry),Math.round(x+rx),Math.round(y+ry));
        image.draw(c);
    }

    @Override protected void onDraw(Canvas c) {
        if(keys.isEmpty()) return;
        drawShape(c,dpad,padX,padY,padRadius,padRadius);
        paint.setColor(0xfff8f4ff);
        float tick=padRadius*.11f, push=padRadius*.64f;
        if((held&LEFT)!=0) c.drawRect(padX-push-tick,padY-tick,padX-push+tick,padY+tick,paint);
        if((held&RIGHT)!=0) c.drawRect(padX+push-tick,padY-tick,padX+push+tick,padY+tick,paint);
        if((held&UP)!=0) c.drawRect(padX-tick,padY-push-tick,padX+tick,padY-push+tick,paint);
        if((held&DOWN)!=0) c.drawRect(padX-tick,padY+push-tick,padX+tick,padY+push+tick,paint);
        for(Key key:keys) {
            drawShape(c,key.round?face:bar,key.x,key.y,key.rx,key.ry);
            paint.setTextSize(key.ry*(key.round?1.10f:.77f));
            paint.setColor((held&key.action)!=0?0xffffdf83:0xfff8f4ff);
            c.drawText(key.label,key.x,key.y-(paint.ascent()+paint.descent())/2,paint);
        }
    }
}
