package org.rescreened.rush;

import android.content.Context;
import static org.rescreened.rush.VideoLayout.*;
import android.graphics.Rect;
import android.opengl.GLSurfaceView;
import android.util.Log;
import java.nio.*;
import javax.microedition.khronos.egl.EGLConfig;
import javax.microedition.khronos.opengles.GL10;
import static android.opengl.GLES30.*;

final class Display extends GLSurfaceView implements GLSurfaceView.Renderer {
    private final int mode;
    private final boolean dsPixels;
    private IntBuffer pending, drawing;
    private final Object swap=new Object();
    private Effects effects;
    private boolean dirty;
    private int submitted,coalesced,drawn;
    private long uploadNs,drawNs,lastDraw,gapNs;
    private volatile long surfaceSize;

    int mapRequest() {
        long size=surfaceSize;
        return VideoLayout.mapRequest((int)(size>>>32),(int)size);
    }

    int worldViewport(int rows) {
        long size=surfaceSize;
        int w=(int)(size>>>32),h=(int)size;
        return worldGrid(w,h,rows);
    }
    private int shown=-1, world;
    static IntBuffer buffer(int n) {
        return ByteBuffer.allocateDirect(n*4).order(ByteOrder.nativeOrder()).asIntBuffer();
    }
    private final Rect lower = new Rect();
    private int lcd=-1, width, height, texture, program;
    volatile int lcdMode; // 0 off, 1 adaptive, 2..6 physical pixels
    private int lcdScaleUniform, rowsUniform, spanUniform, bossUniform, worldRowsUniform;

    Display(Context context,int gpu,boolean pixels) {
        super(context);
        // The runner can reach the publisher fade before the first GL resize.
        android.util.DisplayMetrics metrics=new android.util.DisplayMetrics();
        context.getSystemService(android.view.WindowManager.class).getDefaultDisplay().getRealMetrics(metrics);
        surfaceSize=((long)metrics.widthPixels<<32)|(metrics.heightPixels&0xffffffffL);
        mode=gpu;
        dsPixels=pixels;
        pending=buffer(256*384*(1+mode)+WORLD_LIMIT*MAX_WORLD_ROWS);
        drawing=buffer(pending.capacity());
        setEGLContextClientVersion(3);
        setPreserveEGLContextOnPause(true);
        setRenderer(this);
        setRenderMode(RENDERMODE_WHEN_DIRTY);
    }

    // Direct menu canvases carry no deferred effect planes.
    private static final int READY_FLAG=1<<22;
    private static final int DIALOG_FLAG=1<<21;
    private static boolean dialogue(int frame) {
        return frame>=4 || (frame<-1 && (-frame&DIALOG_FLAG)!=0);
    }
    private static int layout(int frame) {
        return frame>=4 ? frame-4 : frame<-1 ? -(-frame&~(DIALOG_FLAG|READY_FLAG)) : frame;
    }

    void submit(int[] frame, int selected) {
        synchronized(swap) {
            submitted++;
            if(dirty) coalesced++;
            lcd=selected;
            selected=layout(selected);
            boolean boss=selected>=2;
            if(boss) selected-=2;
            pending.clear();
            boolean map=selected<-1 && (-selected&MENU_FLAG)!=0;
            if(!map && (selected>=-1 || mode!=0)) for(int i=0;i<=mode;++i)
                pending.put(frame,i*256*384+(selected==1?256*192:0),256*(selected<0?384:192));
            if(selected<-1) {
                int viewport=-selected&~MENU_FLAG;
                pending.put(frame,256*384*(1+mode),(viewport&WIDTH_MASK)*(viewport>>10));
            }
            if(boss) pending.put(frame,256*384*(1+mode),256*47);
            pending.flip();
            dirty=true;
        }
        requestRender();
    }

    int touch(int x,int y) {
        synchronized(lower) {
            if(!lower.contains(x,y)) return 0;
            return 1<<28 | ((x-lower.left)*256/lower.width())<<12
                | ((y-lower.top)*192/lower.height())<<20;
        }
    }

    private static int shader(int type,String src) {
        int shader=glCreateShader(type);
        glShaderSource(shader,"#version 300 es\n"+src);
        glCompileShader(shader);
        int[] ok=new int[1];
        glGetShaderiv(shader,GL_COMPILE_STATUS,ok,0);
        if(ok[0]==0) throw new IllegalStateException(glGetShaderInfoLog(shader));
        return shader;
    }

    static int link(String fragment) {
        int program=glCreateProgram();
        glAttachShader(program,shader(GL_VERTEX_SHADER,
            "out vec2 uv; void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"+
            "uv=vec2(p.x,1.-p.y);gl_Position=vec4(p*2.-1.,0.,1.);}"));
        glAttachShader(program,shader(GL_FRAGMENT_SHADER,fragment));
        glLinkProgram(program);
        int[] id=new int[1];
        glGetProgramiv(program,GL_LINK_STATUS,id,0);
        if(id[0]==0) throw new IllegalStateException(glGetProgramInfoLog(program));
        return program;
    }
    static int texture(int format,int height) {
        return texture(format,256,height);
    }
    static int texture(int format,int width,int height) {
        int[] id=new int[1];
        glGenTextures(1,id,0);
        int texture=id[0];
        glBindTexture(GL_TEXTURE_2D,texture);
        glTexStorage2D(GL_TEXTURE_2D,1,format,width,height);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        return texture;
    }
    public void onSurfaceCreated(GL10 gl,EGLConfig config) {
        Log.i("Recomp",glGetString(GL_RENDERER)+" "+glGetString(GL_VERSION));
        // Resolve every layer at the same logical pixel before upscaling.
        // The runner expands RGB555 to even RGB666 values. Round intermediate
        // shades on a fixed checkerboard without changing palette entries.
        String finish=dsPixels ?
            "ivec3 q=ivec3(rgb*63.+0.5);"+
            "int phase=(p.x^p.y)&1;"+
            "q=q+(q&ivec3(1))*(phase*2-1)*min(ivec3(1),63-q);"+
            "rgb=vec3((q<<2)|(q>>4))/255.;" : "";
        glDisable(GL_DITHER);
        program=link("precision highp float; precision highp int; in vec2 uv;"+
            "uniform highp sampler2D tex,stage; uniform float rows; uniform vec2 lcdScale; uniform int span,boss,worldRows;"+
            "out vec4 color; void main(){"+
            "ivec2 size=span>0?ivec2(span,worldRows):ivec2(256,int(rows*384.+0.5));"+
            "ivec2 p=clamp(ivec2(uv*vec2(size)),ivec2(0),size-1);"+
            "ivec2 addr=p; vec3 rgb; bool direct=false;"+
            (mode==0 ? "if(span>0){direct=true;rgb=texelFetch(stage,p,0).bgr;}" :
            "if(span>0){vec4 v=texelFetch(stage,p,0);direct=v.a>0.5;rgb=v.bgr;"+
            "ivec3 a=ivec3(v.rgb*255.+0.5);addr=ivec2(a.r,a.g+256*a.b);}")+
            "if(!direct)rgb=texelFetch(tex,addr,0)."+(mode==0?"bgr":"rgb")+";"+
            "if(boss==1){vec2 q=(uv*vec2(256.,192.)-vec2(179.,3.))*vec2(98./74.,47./35.5);"+
            "if(all(greaterThanEqual(q,vec2(0.)))&&all(lessThan(q,vec2(98.,47.)))){"+
            "vec4 ink=texelFetch(stage,ivec2(q)+ivec2(18,0),0);"+
            "if(ink.a>0. && any(notEqual(ivec3(ink.rgb*255.+.5),ivec3(105)))){rgb=ink.bgr;p=ivec2(q);}}}"+
            finish+
            // Anchor the aperture to the final logical image, including the HUD.
            // Fade out each frequency before it can alias at small scales.
            "if(lcdScale.x>0.){float pitch=lcdScale.x;"+
            // Anchor fixed cells to display pixels. Subtract the half-pixel
            // offset so a two-pixel period has distinct light and dark rows.
            "vec2 phase=6.2831853*(lcdScale.y>0.?uv*vec2(size)/lcdScale.y:"+
            "(gl_FragCoord.xy-vec2(.5))/pitch);"+
            "vec2 grid=.5+.5*cos(phase);"+
            "rgb*=1.-smoothstep(1.5,2.5,pitch)*dot(grid,vec2(.08,.13));"+
            "rgb*=1.+.055*smoothstep(3.,5.,pitch)*cos(phase.x-vec3(1.0472,3.14159,5.236));}"+
            "color=vec4(rgb,1.);}");
        // Resolve locations once per EGL context. Querying them during each
        // draw can synchronously wait for the emulator's host graphics driver.
        lcdScaleUniform=glGetUniformLocation(program,"lcdScale");
        rowsUniform=glGetUniformLocation(program,"rows");
        spanUniform=glGetUniformLocation(program,"span");
        bossUniform=glGetUniformLocation(program,"boss");
        worldRowsUniform=glGetUniformLocation(program,"worldRows");
        glUseProgram(program);
        glUniform1i(glGetUniformLocation(program,"tex"),0);
        glUniform1i(glGetUniformLocation(program,"stage"),1);
        world=texture(GL_RGBA8,WORLD_LIMIT,MAX_WORLD_ROWS);
        if(mode>0) effects=new Effects(mode==2);
        else texture=texture(GL_RGBA8,384);
        glClearColor(0,0,0,1);
    }
    public void onSurfaceChanged(GL10 gl,int w,int h) {
        width=w;
        height=h;
        surfaceSize=((long)w<<32)|(h&0xffffffffL);
    }
    public void onDrawFrame(GL10 gl) {
        int selected,rows;
        long start=System.nanoTime();
        if(lastDraw!=0) gapNs=Math.max(gapNs,start-lastDraw);
        lastDraw=start;
        glClear(GL_COLOR_BUFFER_BIT);
        synchronized(swap) {
            if(dirty) {
                IntBuffer tmp=drawing; drawing=pending; pending=tmp;
                shown=lcd;
                dirty=false;
            }
        }
        selected=layout(shown);
        boolean boss=selected>=2;
        if(boss) selected-=2;
        rows=selected<0?384:192;
        drawing.position(0);
        int viewport=selected<-1?(-selected&~MENU_FLAG):0;
        int span=viewport&WIDTH_MASK,worldRows=viewport>>10;
        boolean map=span>0 && (-selected&MENU_FLAG)!=0;
        if(effects!=null && !map) texture=effects.resolve(drawing,rows);
        glBindTexture(GL_TEXTURE_2D,texture);
        glUseProgram(program);
        if(effects==null && selected>=-1)
            glTexSubImage2D(GL_TEXTURE_2D,0,0,0,256,rows,GL_RGBA,GL_UNSIGNED_BYTE,drawing);
        glUniform1i(worldRowsUniform,worldRows);
        glUniform1i(spanUniform,span);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D,world);
        glUniform1i(bossUniform,boss?1:0);
        if(boss) {
            drawing.position(256*192*(1+mode));
            glTexSubImage2D(GL_TEXTURE_2D,0,0,0,256,47,GL_RGBA,GL_UNSIGNED_BYTE,drawing);
        }
        if(span>0) {
            drawing.position(map || mode==0?0:256*384*(1+mode));
            glTexSubImage2D(GL_TEXTURE_2D,0,0,0,span,worldRows,GL_RGBA,GL_UNSIGNED_BYTE,drawing);
        }
        long uploaded=System.nanoTime();
        uploadNs+=uploaded-start;
        glActiveTexture(GL_TEXTURE0);
        int columns=span>0?span:256, lines=span>0?worldRows:rows;
        float scale=Math.min(width/(float)columns,height/(float)lines);
        // Keep every text stroke a whole number of physical pixels. Only
        // trim background around the central DS dialogue and prompt.
        if(dialogue(shown)) {
            int zoom=Math.round(scale);
            if(zoom>0 && zoom*256<=width && zoom*180<=height) scale=zoom;
        }
        int w=Math.round(columns*scale), h=Math.round(lines*scale);
        if(map && !dialogue(shown) && fillsMenuSurface(columns,lines,width,height)) {
            w=width;
            h=height;
        }
        int x=(width-w)/2,y=(height-h)/2;
        synchronized(lower) {
            int top=touchTop(height,h);
            lower.set(x,top+(selected<0?h/2:0),x+w,top+h);
            if(map && worldRows>192) lower.set(x,top,x+w,top+h);
            else if(map) {
                // Derive the centered DS touch grid from the drawn width.
                int left=(columns-256)/2;
                lower.set(x+Math.round(left*(float)w/columns),top,
                          x+Math.round((left+256)*(float)w/columns),top+h);
            } else if(selected==0 || span>0) lower.setEmpty();
        }
        glViewport(x,y,w,h);
        // Only the map/menu canvas can group texels. Stage and HUD
        // share one cell per logical pixel, even at fractional zoom.
        int modeLCD=lcdMode;
        float cell=map && (-shown&READY_FLAG)==0 && scale<3.75f?2f:1f;
        glUniform2f(lcdScaleUniform,modeLCD==1?scale*cell:modeLCD,modeLCD==1?cell:0f);
        glUniform1f(rowsUniform,rows/384f);
        glDrawArrays(GL_TRIANGLES,0,3);
        drawNs+=System.nanoTime()-uploaded;
        if(++drawn%120==0) {
            int sent,lost;
            synchronized(swap) { sent=submitted; lost=coalesced; }
            Log.i("Recomp","surface sent="+sent+" coalesced="+lost+" drawn="+drawn+
                " upload_us="+uploadNs/120000+" draw_us="+drawNs/120000+" max_gap_us="+gapNs/1000);
            uploadNs=drawNs=gapNs=0;
        }
    }
}
