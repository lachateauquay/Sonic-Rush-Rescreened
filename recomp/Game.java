package org.rescreened.rush;

import android.app.Activity;
import android.content.SharedPreferences;
import org.rescreened.rush.DisplayOptions.Setting;
import org.rescreened.rush.DisplayOptions.TouchSetting;

import android.media.*;
import android.os.Bundle;
import android.view.*;
import android.widget.FrameLayout;
import java.io.*;
import java.nio.file.*;
import java.util.concurrent.locks.LockSupport;
import static android.view.KeyEvent.*;

public final class Game extends Activity implements DisplayOptions.Host {
    static { System.loadLibrary("nds_runner"); }
    private native int boot(String dir,int gpu,int rate,boolean raster,boolean verify);
    private Display screen;
    private TouchOverlay touchOverlay;
    private final TouchPad touchPad=new TouchPad();
    private static final String TOUCH_CONTROLS="touchControls";
    private static final String TOUCH_OPACITY="touchOpacity", TOUCH_SIZE="touchSize";
    private boolean touchEnabled, touchQa;
    private volatile int touchScene;
    private int touchOpacity, touchSize;
    private AudioTrack sound;
    private volatile boolean paused=true;
    private boolean resumed, focused, suspendPending, returning;
    // Android can restore focus while the launcher is still animating over
    // our surface. Keep gameplay frozen through that transition.
    private static final long RETURN_GRACE_MS=Runtime.getRuntime().availableProcessors()<=4 ? 650 : 250;
    private long resumeAfter;
    private int bossScale;
    private int scenarioId,exercise,scanoutWorkers;
    private boolean indexOam,gpuProfile,threadedNativeScanout;
    private boolean pacedReplay;
    private int config, touch, tapFrames;
    private int specialDevice=Integer.MIN_VALUE;
    private boolean padInterrupted, gamepadSeen, firstPadPress;
    private final android.util.SparseArray<ControllerState> controllers=new android.util.SparseArray<>();
    private ControllerState gamepad(int id,boolean pressed) {
        if(specialDevice==Integer.MIN_VALUE) {
            specialDevice=id;
            firstPadPress=pressed && !gamepadSeen;
            gamepadSeen=true;
            padInterrupted|=!firstPadPress;
        }
        return controller(id);
    }
    private ControllerState controller(int id) {
        ControllerState state=controllers.get(id);
        if(state==null) controllers.put(id,state=new ControllerState());
        return state;
    }
    private final android.hardware.input.InputManager.InputDeviceListener devices=
        new android.hardware.input.InputManager.InputDeviceListener() {
            public void onInputDeviceAdded(int id) {}
            public void onInputDeviceChanged(int id) {}
            public void onInputDeviceRemoved(int id) {
                synchronized(Game.this) {
                    controllers.remove(id);
                    if(id==specialDevice) {
                        specialDevice=Integer.MIN_VALUE;
                        padInterrupted=true;
                        firstPadPress=false;
                    }
                }
            }
        };
    private volatile int mode;
    private boolean nativeView;
    private boolean viewportArt;
    private boolean storyAudit;
    private volatile int framingMode;
    private volatile int volume=5, stick, reticle;
    private static final int CAMERA_ADAPT=0;
    private volatile int zoomIndex, bossZoomIndex, hudSize, pipeStick;
    private volatile boolean inBoss;
    private byte[] pauseFont() { return options.pauseFont(); }
    private int pauseFilter() { return screen.lcdMode; }
    private int bossZoomRows() { return DisplayOptions.worldRows(bossZoomIndex); }
    private int worldViewport() {
        return nativeView ? 0 : screen.worldViewport(DisplayOptions.worldRows(zoomIndex));
    }
    private int mapWidth() {
        return nativeView ? 256 : screen.mapRequest();
    }
    private long deadline, period;
    private final Object pulse=new Object();
    private boolean syncEnabled;
    private volatile boolean dualRefresh;
    private long phase, published, consumed, lastPresented;
    private int accepted, missed;
    private final Choreographer.FrameCallback vsync=new Choreographer.FrameCallback() {
        @Override public void doFrame(long time) {
            if(paused) return;
            float hz=getWindowManager().getDefaultDisplay().getRefreshRate();
            synchronized(pulse) {
                dualRefresh=Math.abs(hz-120f)<0.5f;
                if(dualRefresh) {
                    // Count elapsed display intervals so a skipped callback preserves parity.
                    long tick=Math.round(1e9/hz);
                    if(phase==0 || time-phase>100000000L) phase=time;
                    long intervals=(time-phase+tick/2)/tick;
                    if((intervals&1)==0) {
                        phase=time;
                        published=time;
                        pulse.notifyAll();
                    }
                } else {
                    phase=published=0;
                    pulse.notifyAll();
                }
            }
            Choreographer.getInstance().postFrameCallback(this);
        }
    };
    private volatile int bufferFrames;
    private int applied, normalBuffer;
    private int presented, dropped;

    private RomImport importer;
    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        importer=new RomImport(this, this::startGame);
        importer.begin(state);
    }
    @Override protected void onSaveInstanceState(Bundle state) {
        super.onSaveInstanceState(state);
        importer.save(state);
    }
    @Override protected void onActivityResult(int request,int result,android.content.Intent data) {
        super.onActivityResult(request,result,data);
        importer.result(request,result,data);
    }
    private void startGame() {
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        WindowManager.LayoutParams attributes=getWindow().getAttributes();
        attributes.layoutInDisplayCutoutMode=WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        getWindow().setAttributes(attributes);
        getWindow().getDecorView().setSystemUiVisibility(5894);
        int gpu=Math.max(0,Math.min(2,getIntent().getIntExtra("effects",0)));
        scenarioId=getIntent().getIntExtra("scenario",0);
        bossScale=getIntent().getIntExtra("bossScale",0);
        exercise=getIntent().getIntExtra("exercise",0);
        storyAudit=scenarioId==0 && getIntent().getBooleanExtra("storyAudit",false);
        touchQa=getIntent().getBooleanExtra("touchQa",false);
        SharedPreferences touchPrefs=getPreferences(MODE_PRIVATE);
        touchEnabled=touchPrefs.getBoolean(TOUCH_CONTROLS,true);
        touchOpacity=TouchPad.opacity(touchPrefs.getInt(TOUCH_OPACITY,TouchPad.DEFAULT_OPACITY));
        touchSize=TouchPad.size(touchPrefs.getInt(TOUCH_SIZE,TouchPad.DEFAULT_SIZE));
        // Keep isolated QA save handling but exercise normal presentation and audio.
        pacedReplay=scenarioId>=1 && scenarioId<=27 && exercise==2 && getIntent().getBooleanExtra("pacedReplay",false);
        boolean nativeAudio=(scenarioId==0 || pacedReplay) && !storyAudit && getIntent().getBooleanExtra("aaudio",true);
        nativeView=getIntent().getBooleanExtra("nativeView",false);
        viewportArt=getIntent().getBooleanExtra("viewportArt",true);
        volume=Math.max(0,Math.min(5,getPreferences(MODE_PRIVATE).getInt(Setting.VOLUME.key,5)));
        stick=Math.max(0,Math.min(2,getPreferences(MODE_PRIVATE).getInt(Setting.STICK.key,0)));
        reticle=getPreferences(MODE_PRIVATE).getInt(Setting.RETICLE.key,0)==1?1:0;
        if(scenarioId!=0 && getIntent().hasExtra("reticle"))
            reticle=getIntent().getBooleanExtra("reticle",false)?1:0;
        int saved=getPreferences(MODE_PRIVATE).getInt(Setting.CAMERA.key,CAMERA_ADAPT);
        framingMode=Math.max(0,Math.min(Setting.CAMERA.count-1,getIntent().getIntExtra(Setting.CAMERA.key,saved)));
        hudSize=getPreferences(MODE_PRIVATE).getInt(Setting.HUD_SIZE.key,1)==0?0:1;
        pipeStick=getPreferences(MODE_PRIVATE).getInt(Setting.PIPE_STICK.key,0)==1?1:0;
        int savedZoom=getPreferences(MODE_PRIVATE).getInt(Setting.ZOOM.key,2);
        int savedBoss=getPreferences(MODE_PRIVATE).getInt(Setting.BOSS_ZOOM.key,savedZoom);
        bossZoomIndex=Math.max(0,Math.min(Setting.BOSS_ZOOM.count-1,savedBoss));
        if(!getPreferences(MODE_PRIVATE).contains(Setting.BOSS_ZOOM.key))
            getPreferences(MODE_PRIVATE).edit().putInt(Setting.BOSS_ZOOM.key,bossZoomIndex).apply();
        zoomIndex=Math.max(0,Math.min(Setting.ZOOM.count-1,savedZoom));
        boolean performance=getIntent().getBooleanExtra("performance",false);
        // Extra scanout workers compete with the runner on the Classic's two
        // performance cores. Other devices retain the native automatic count.
        boolean pocketClassic="Retroid Pocket Classic".equals(android.os.Build.MODEL);
        scanoutWorkers=Math.max(-1,Math.min(3,getIntent().getIntExtra("scanoutWorkers",pocketClassic?1:-1)));
        indexOam=getIntent().getBooleanExtra("indexOam",true);
        gpuProfile=getIntent().getBooleanExtra("gpuProfile",false);
        threadedNativeScanout=getIntent().getBooleanExtra("threadedNativeScanout",pocketClassic);
        int requestedRows=getIntent().getIntExtra("worldRows",performance?240:0);
        for(int i=0;i<Setting.ZOOM.count;i++)
            if(DisplayOptions.worldRows(i)==requestedRows) zoomIndex=i;
        screen=new Display(this,gpu,getIntent().getBooleanExtra("dsPixels",true));
        // QA can compare compositor output at a fixed aspect ratio on a
        // handheld without changing the device's display configuration.
        int qaWidth=getIntent().getIntExtra("qaSurfaceWidth",0);
        int qaHeight=getIntent().getIntExtra("qaSurfaceHeight",0);
        if((scenarioId!=0 || storyAudit) && qaWidth>=320 && qaWidth<=4096 && qaHeight>=240 && qaHeight<=2160)
            screen.getHolder().setFixedSize(qaWidth,qaHeight);
        int savedLcd=0;
        if(scenarioId==0 && !storyAudit) {
            android.content.SharedPreferences prefs=getPreferences(MODE_PRIVATE);
            savedLcd=prefs.getInt(Setting.LCD.key,prefs.getBoolean("lcdFilter",false)?1:0);
        }
        if(getIntent().hasExtra("lcdFilter"))
            savedLcd=getIntent().getBooleanExtra("lcdFilter",false)?1:0;
        int lcdMode=getIntent().getIntExtra(Setting.LCD.key,performance?0:savedLcd);
        screen.lcdMode=lcdMode>=0 && lcdMode<Setting.LCD.count?lcdMode:0;
        boolean localArtwork=RomImport.usesLocalArtwork(this);
        try(DataInputStream font=new DataInputStream(localArtwork?
                new FileInputStream(new File(getFilesDir(),"lcd-font.bin")):getAssets().open("lcd-font.bin"))) {
            options.load(font);
        } catch(IOException failure) { throw new IllegalStateException(failure); }
        FrameLayout layers=new FrameLayout(this);
        layers.addView(screen,new FrameLayout.LayoutParams(-1,-1));
        if((scenarioId==0 && !storyAudit) || touchQa) {
            touchOverlay=new TouchOverlay(this,touchQa?this::traceTouch:null);
            touchOverlay.appearance(touchOpacity,touchSize);
            layers.addView(touchOverlay,new FrameLayout.LayoutParams(-1,-1));
        }
        setContentView(layers);
        if(resumed) screen.onResume();
        // The DS mixer emits one stereo frame per 1024 cycles, 560190 cycles per LCD frame.
        boolean nativeClock=getIntent().getBooleanExtra("nativeClock",false);
        int rate=nativeClock?32728:32824;
        syncEnabled=(scenarioId==0 || pacedReplay) && !nativeClock && getIntent().getBooleanExtra("vsync",true);
        period=nativeClock?16715100L:16666667L;
        // Keep room for two Android mixer bursts plus one incoming DS chunk.
        AudioManager manager=(AudioManager)getSystemService(AUDIO_SERVICE);
        String burst=manager.getProperty(AudioManager.PROPERTY_OUTPUT_FRAMES_PER_BUFFER);
        String hz=manager.getProperty(AudioManager.PROPERTY_OUTPUT_SAMPLE_RATE);
        normalBuffer=1644;
        if(burst!=null && hz!=null && Integer.parseInt(hz)>0) {
            int frames=(int)Math.ceil(Double.parseDouble(burst)*rate/Integer.parseInt(hz));
            normalBuffer=Math.min(2192,Math.max(1096,2*frames+548));
        }
        bufferFrames=getIntent().getBooleanExtra("shortBuffer",false)?1096:normalBuffer;
        updateForeground();
        new Thread(null,()->{
            android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_DISPLAY);
            try {
                for(String name:localArtwork?new String[]{"game.toml"}:new String[]{"game.toml","viewport-art.bin"})
                    try(InputStream stream=getAssets().open(name)) {
                        Files.copy(stream,new File(getFilesDir(),name).toPath(),StandardCopyOption.REPLACE_EXISTING);
                    }
                if(scenarioId!=0 && exercise!=5) {
                    File seed=new File(getFilesDir(),"paceseed.once");
                    File source=pacedReplay && seed.length()==8192 ? seed : new File(getFilesDir(),"rush.sav");
                    Files.copy(source.toPath(),new File(getFilesDir(),"qa.sav").toPath(),
                               StandardCopyOption.REPLACE_EXISTING);
                    if(source==seed) Files.delete(seed.toPath());
                }
                throw new IllegalStateException("Runner exited "+boot(getFilesDir().getPath(),gpu,nativeAudio?rate:0,getIntent().getBooleanExtra("polygons",false),getIntent().getBooleanExtra("verifyPolygons",false)));
            } catch(IOException e) { throw new RuntimeException(e); }
        },"Runner",16*1024*1024).start();
    }
    private void setupTrack(int rate) {
        sound = new AudioTrack.Builder()
            .setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_GAME).build())
            .setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY)
            .setAudioFormat(new AudioFormat.Builder()
            .setSampleRate(rate).setChannelMask(AudioFormat.CHANNEL_OUT_STEREO)
            .setEncoding(AudioFormat.ENCODING_PCM_16BIT).build())
            .setBufferSizeInBytes(Math.max(16384,AudioTrack.getMinBufferSize(rate,AudioFormat.CHANNEL_OUT_STEREO,AudioFormat.ENCODING_PCM_16BIT))).build();
    }
    private int takeOptionSound() { return options.takeSound(); }

    private long input() {
        // Never hold the controller lock during a frame wait. A press that
        // arrives while pacing should affect the next update immediately.
        if(!paused && (scenarioId==0 || pacedReplay) && !storyAudit) pace();
        return pollInput();
    }
    private synchronized long pollInput() {
        if(paused || suspendPending) return -1;
        // DS stylus polling spans multiple frames. Retain very short Android
        // taps for three polls while preserving live coordinates during drags.
        int result = touch | (config<<29);
        if(touchOverlay!=null && touchEnabled) result|=touchPad.poll();
        // JNI returns the ordinary guest input in the low word and the
        // selected gamepad and pointer ownership flags in the high word.
        int pad=padInterrupted?1<<29:0;
        padInterrupted=false;
        if(firstPadPress) pad|=1<<10;
        firstPadPress=false;
        if(touchPad.guest()>=0 || touch!=0) pad|=1<<30;
        // Preserve DS B from sources independent of the selected controller.
        if((result&2)!=0) pad|=1<<11;
        for(int i=0;i<controllers.size();++i) {
            ControllerState state=controllers.valueAt(i);
            int digital=state.digital();
            result|=digital;
            if(controllers.keyAt(i)==specialDevice) pad|=state.stylusSample(digital);
            else if((digital&2)!=0) pad|=1<<11;
        }
        for(int i=0;i<controllers.size();++i) result=controllers.valueAt(i).withStick(result);
        if(tapFrames>0 && --tapFrames==0 && released) touch=0;
        return ((long)pad<<32) | Integer.toUnsignedLong(options.input(result));
    }
    // Called only by the runner, after the native mixer and cartridge have
    // stopped. Never wait on the UI thread or keep a wakeup timer running.
    private void awaitResume() {
        if(sound!=null) {
            sound.pause();
            sound.flush();
            sound.release();
            sound=null;
            applied=0;
        }
        synchronized(this) {
            suspendPending=false;
            for(;;) {
                long delay=resumeAfter-android.os.SystemClock.uptimeMillis();
                if(!paused && delay<=0) break;
                try { wait(paused ? 0 : delay); }
                catch(InterruptedException ex) {
                    Thread.currentThread().interrupt();
                    throw new IllegalStateException("Runner interrupted during suspension",ex);
                }
            }
        }
        deadline=0;
    }
    private final DisplayOptions options=new DisplayOptions(this);

    @Override public int menuColumns(int rows) {
        return screen.worldViewport(rows)&VideoLayout.WIDTH_MASK;
    }

    @Override public int value(Setting setting) {
        switch(setting) {
            case VOLUME: return volume;
            case STICK: return stick;
            case RETICLE: return reticle;
            case LCD: return screen.lcdMode;
            case CAMERA: return framingMode;
            case HUD_SIZE: return hudSize;
            case PIPE_STICK: return pipeStick;
            case BOSS_ZOOM: return bossZoomIndex;
            case ZOOM: return zoomIndex;
            default: throw new AssertionError(setting);
        }
    }

    // Menu, touch and controller shortcuts share one persistence policy.
    @Override public void cycle(Setting setting,int step) {
        int next=setting.next(value(setting),step);
        switch(setting) {
            case VOLUME: volume=next; break;
            case STICK: stick=next; break;
            case RETICLE: reticle=next; break;
            case LCD: screen.lcdMode=next; break;
            case CAMERA: framingMode=next; break;
            case HUD_SIZE: hudSize=next; break;
            case PIPE_STICK: pipeStick=next; break;
            case BOSS_ZOOM: bossZoomIndex=next; break;
            case ZOOM: zoomIndex=next; break;
            default: throw new AssertionError(setting);
        }
        if(scenarioId==0 && !storyAudit)
            getPreferences(MODE_PRIVATE).edit().putInt(setting.key,next).apply();
        if(touchQa) traceTouch(setting.key+"="+next);
    }

    private int present(int[] pixels,int lcd,short[] samples,int count,int option,int touchMode) {
        if(paused) return 0;
        touchMode=DisplayOptions.touchMode(option,touchMode);
        if(touchOverlay!=null && touchScene!=touchMode) {
            synchronized(this) {
                if(touchScene==TouchPad.STYLUS || touchMode==TouchPad.STYLUS ||
                   touchMode==TouchPad.HIDDEN) clearTouch();
                touchScene=touchMode;
            }
            if(touchQa) traceTouch("scene="+touchMode);
            runOnUiThread(this::showTouchOverlay);
        }
        if((scenarioId==0 || pacedReplay) && !storyAudit) {
            if(count>=0) writeTrack(samples,count);
        }
        lcd=options.present(pixels,option,lcd);
        if((option&1023)==2) options.drawPauseSettings(pixels,lcd,(option>>10)-16);
        screen.submit(pixels,lcd);
        return lcd;
    }
    private void writeTrack(short[] samples,int count) {
        if(sound==null) setupTrack(period==16666667L?32824:32728);
        if(applied!=bufferFrames) {
            applied=bufferFrames;
            int size=sound.setBufferSizeInFrames(applied);
            android.util.Log.i("Recomp","buffer="+size+" mode="+sound.getPerformanceMode());
            if(size<=0) size=sound.getBufferSizeInFrames();
            if(sound.getPlayState()!=AudioTrack.PLAYSTATE_PLAYING) {
                sound.write(new short[size*2],0,size*2,AudioTrack.WRITE_NON_BLOCKING);
                sound.play();
                deadline=System.nanoTime();
            }
        }
        int written=sound.write(samples,0,count,AudioTrack.WRITE_BLOCKING);
        dropped+=count-Math.max(0,written);
        if(++presented%300==0) android.util.Log.i("Recomp","underruns="+sound.getUnderrunCount()+" droppedSamples="+dropped);
    }
    private void pace() {
        if(dualRefresh) synchronized(pulse) {
            long end=System.nanoTime()+40000000L;
            while(!paused && dualRefresh && !FramePacing.available(published,consumed,System.nanoTime(),period)) {
                long remaining=end-System.nanoTime();
                if(remaining<=0) break;
                try { pulse.wait(remaining/1000000L,(int)(remaining%1000000L)); }
                catch(InterruptedException ex) { Thread.currentThread().interrupt(); return; }
            }
            if(!paused && dualRefresh && FramePacing.available(published,consumed,System.nanoTime(),period)) {
                consumed=published;
                if(lastPresented!=0 && published-lastPresented>25000000L) missed++;
                lastPresented=published;
                if(++accepted%120==0) android.util.Log.i("Recomp","vsync divisor=2 frames="+accepted+" gaps="+missed);
                deadline=0;
                return;
            }
        }
        // Bound catch-up after a stall while retaining normal scheduling jitter.
        long now=System.nanoTime();
        deadline=deadline==0?now:Math.max(now-33000000L,deadline+period);
        if(deadline>now) LockSupport.parkNanos(deadline-now);
    }
    private boolean released;
    private synchronized void traceTouch(String message) {
        if(!touchQa) return;
        try(FileOutputStream out=new FileOutputStream(new File(getFilesDir(),"touch-qa.log"),true)) {
            out.write((message+"\n").getBytes(java.nio.charset.StandardCharsets.UTF_8));
        } catch(IOException failure) { throw new IllegalStateException(failure); }
    }

    private void clearTouch() {
        touchPad.clear();
        touch=tapFrames=0;
        released=false;
    }

    private synchronized void showTouchOverlay() {
        if(touchOverlay==null) return;
        touchOverlay.held(touchPad.held());
        touchOverlay.scene(touchScene,touchEnabled,options.controls());
        touchOverlay.appearance(touchOpacity,touchSize);
    }

    @Override public int touchValue(TouchSetting setting) {
        switch(setting) {
            case ENABLED: return touchEnabled?1:0;
            case OPACITY: return touchOpacity;
            case SIZE: return touchSize;
            default: throw new AssertionError(setting);
        }
    }

    @Override public void adjustTouch(TouchSetting setting,int step) {
        switch(setting) {
            case ENABLED:
                touchEnabled=!touchEnabled;
                clearTouch();
                break;
            case OPACITY: touchOpacity=TouchPad.opacity(touchOpacity+step*5); break;
            case SIZE: touchSize=TouchPad.size(touchSize+step*5); break;
            case RESET:
                touchOpacity=TouchPad.DEFAULT_OPACITY;
                touchSize=TouchPad.DEFAULT_SIZE;
                break;
        }
        if(scenarioId==0 && !storyAudit)
            getPreferences(MODE_PRIVATE).edit().putBoolean(TOUCH_CONTROLS,touchEnabled)
                .putInt(TOUCH_OPACITY,touchOpacity).putInt(TOUCH_SIZE,touchSize).apply();
        previewTouch();
    }

    @Override public void previewTouch() {
        if(touchOverlay!=null) touchOverlay.post(()->{
            showTouchOverlay();
            if(touchQa) traceTouch("controls="+options.controls());
        });
    }

    @Override public synchronized boolean onTouchEvent(MotionEvent e) {
        if(screen==null) return super.onTouchEvent(e);
        if(paused) return true;
        final int index=e.getActionIndex();
        final int id=e.getPointerCount()>0?e.getPointerId(index):-1;
        final boolean controls=touchOverlay!=null && !options.controls() &&
            TouchPad.visible(touchScene,touchEnabled);
        if(touchOverlay!=null) showTouchOverlay();
        switch(e.getActionMasked()) {
            case MotionEvent.ACTION_CANCEL:
                clearTouch();
                if(touchOverlay!=null) touchOverlay.cancelTouches();
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
                if(touchOverlay!=null) touchOverlay.pointerUp(id);
                if(touchPad.release(id)) {
                    released=true;
                    if(tapFrames==0) touch=0;
                }
                break;
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN: {
                float x=e.getX(index), y=e.getY(index);
                int point=screen.touch((int)x,(int)y);
                boolean menuTap=touchPad.guest()<0 && point!=0 && options.touch(point);
                final int target=controls && !menuTap?touchOverlay.hit(x,y):0;
                if(controls) touchOverlay.pointerDown(id);
                if(target!=0 && released) touch=tapFrames=0;
                if(menuTap) touch=tapFrames=0;
                else if(target==TouchPad.ZOOM) cycle(inBoss?Setting.BOSS_ZOOM:Setting.ZOOM,1);
                else if(target==TouchPad.CAMERA) cycle(Setting.CAMERA,1);
                else if(touchPad.press(id,target,controls?touchOverlay.direction(x,y):0)) {
                    released=false;
                    tapFrames=3;
                    touch=options.guestPoint(point);
                }
                if(touchQa) traceTouch("down="+target+" stylus="+(touch!=0));
                break;
            }
            case MotionEvent.ACTION_MOVE:
                for(int i=0;i<e.getPointerCount();i++) {
                    int pointer=e.getPointerId(i);
                    float x=e.getX(i), y=e.getY(i);
                    if(pointer==touchPad.guest())
                        touch=options.guestPoint(screen.touch((int)x,(int)y));
                    else if(controls)
                        touchPad.move(pointer,touchOverlay.hit(x,y),touchOverlay.direction(x,y));
                }
                break;
        }
        if(touchOverlay!=null) touchOverlay.held(touchPad.held());
        return true;
    }
    // Some controllers send both button and axis events for one squeeze.
    private void trigger(ControllerState pad,int side,int source,boolean down) {
        if(pad.trigger(side,source,down)) cycle(Setting.LCD,side==0?-1:1);
    }
    private void analogTrigger(ControllerState pad,int side,float value) {
        if(value>=.6f || value<=.25f) trigger(pad,side,2,value>=.6f);
    }
    @Override public synchronized boolean onGenericMotionEvent(MotionEvent e) {
        if(screen==null) return super.onGenericMotionEvent(e);
        if(!paused && e.isFromSource(InputDevice.SOURCE_JOYSTICK) &&
           e.getActionMasked()==MotionEvent.ACTION_MOVE) {
            ControllerState pad=gamepad(e.getDeviceId(),false);
            pad.motion(e.getAxisValue(MotionEvent.AXIS_HAT_X),e.getAxisValue(MotionEvent.AXIS_HAT_Y),
                       e.getAxisValue(MotionEvent.AXIS_X),e.getAxisValue(MotionEvent.AXIS_Y),stick);
            analogTrigger(pad,0,Math.max(e.getAxisValue(MotionEvent.AXIS_LTRIGGER),e.getAxisValue(MotionEvent.AXIS_BRAKE)));
            analogTrigger(pad,1,Math.max(e.getAxisValue(MotionEvent.AXIS_RTRIGGER),e.getAxisValue(MotionEvent.AXIS_GAS)));
            return true;
        }
        return super.onGenericMotionEvent(e);
    }
    @Override public synchronized boolean dispatchKeyEvent(KeyEvent e) {
        if(screen==null || paused) return super.dispatchKeyEvent(e);
        int bit;
        switch(e.getKeyCode()) {
            case KEYCODE_BUTTON_L2: case KEYCODE_BUTTON_R2:
                if(e.getRepeatCount()==0)
                    trigger(controller(e.getDeviceId()),e.getKeyCode()==KEYCODE_BUTTON_L2?0:1,1,e.getAction()==KeyEvent.ACTION_DOWN);
                return true;
            case KEYCODE_F3: case KEYCODE_BUTTON_THUMBL:
                if(e.getAction()==0 && e.getRepeatCount()==0) cycle(Setting.CAMERA,1);
                return true;
            case KEYCODE_F5:
                if(e.getAction()==0 && e.getRepeatCount()==0) cycle(Setting.LCD,1);
                return true;
            case KEYCODE_F4: case KEYCODE_BUTTON_THUMBR:
                if(e.getAction()==0 && e.getRepeatCount()==0) cycle(inBoss?Setting.BOSS_ZOOM:Setting.ZOOM,1);
                return true;
            case KEYCODE_F2:
                if(e.getAction()==0 && e.getRepeatCount()==0) bufferFrames=bufferFrames==1096?normalBuffer:1096;
                return true;
            case KEYCODE_F1:
                if(e.getAction()==0 && e.getRepeatCount()==0) config=(config+1)%4;
                return true;
            case KEYCODE_TAB:
                if(e.getAction()==0 && e.getRepeatCount()==0) mode=(mode+1)%4;
                return true;
            case KEYCODE_Z: case KEYCODE_BUTTON_A: bit=1; break;
            case KEYCODE_X: case KEYCODE_BUTTON_B: bit=2; break;
            case KEYCODE_BUTTON_SELECT: bit=4; break;
            case KEYCODE_ENTER: case KEYCODE_BUTTON_START: bit=8; break;
            case KEYCODE_DPAD_RIGHT: bit=16; break;
            case KEYCODE_DPAD_LEFT: bit=32; break;
            case KEYCODE_DPAD_UP: bit=64; break;
            case KEYCODE_DPAD_DOWN: bit=128; break;
            case KEYCODE_BUTTON_R1: bit=256; break;
            case KEYCODE_BUTTON_L1: bit=512; break;
            case KEYCODE_BUTTON_X: bit=1024; break;
            case KEYCODE_BUTTON_Y: bit=2048; break;
            default: return super.dispatchKeyEvent(e);
        }
        final boolean down=e.getAction()==ACTION_DOWN;
        InputDevice device=e.getDevice();
        if(e.getDeviceId()==specialDevice || e.isFromSource(InputDevice.SOURCE_GAMEPAD)
           || e.isFromSource(InputDevice.SOURCE_DPAD) || e.isFromSource(InputDevice.SOURCE_JOYSTICK)
           || (device!=null && device.supportsSource(InputDevice.SOURCE_GAMEPAD))) {
            if(e.getRepeatCount()==0) gamepad(e.getDeviceId(),down).key(bit,down);
        } else controller(e.getDeviceId()).key(bit,down);
        return true;
    }
    // Activity resume may precede dismissal of the lock screen or Recents.
    // Latch short interruptions even when the runner is between input polls.
    private synchronized void updateForeground() {
        if(screen==null) return;
        boolean shouldPause=!resumed || !focused;
        if(paused==shouldPause) return;
        paused=shouldPause;
        if(!paused) {
            if(returning) {
                resumeAfter=android.os.SystemClock.uptimeMillis()+RETURN_GRACE_MS;
                returning=false;
            }
            getWindow().getDecorView().setSystemUiVisibility(5894);
            showTouchOverlay();
            if(syncEnabled) Choreographer.getInstance().postFrameCallback(vsync);
            notifyAll();
        } else {
            suspendPending=true;
            controllers.clear();
            specialDevice=Integer.MIN_VALUE;
            padInterrupted=true;
            firstPadPress=false;
            clearTouch();
            if(touchOverlay!=null) touchOverlay.cancelTouches();
            showTouchOverlay();
            Choreographer.getInstance().removeFrameCallback(vsync);
            synchronized(pulse) {
                dualRefresh=false;
                phase=published=consumed=lastPresented=0;
                pulse.notifyAll();
            }
        }
    }
    @Override public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        focused=hasFocus;
        updateForeground();
    }
    @Override protected void onPause() {
        getSystemService(android.hardware.input.InputManager.class).unregisterInputDeviceListener(devices);
        returning=screen!=null;
        resumed=false;
        updateForeground();
        if(screen!=null) screen.onPause();
        super.onPause();
    }
    @Override protected void onResume() {
        super.onResume();
        getSystemService(android.hardware.input.InputManager.class).registerInputDeviceListener(devices,null);
        if(screen!=null) screen.onResume();
        resumed=true;
        focused=hasWindowFocus();
        updateForeground();
    }
    @Override public void onBackPressed() {
        if(screen==null) finish();
        else if(!options.closeControls()) moveTaskToBack(true);
    }
    @Override protected void onDestroy() { super.onDestroy(); if(screen!=null) android.os.Process.killProcess(android.os.Process.myPid()); }
}
