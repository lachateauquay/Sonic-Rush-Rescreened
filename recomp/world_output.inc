extern "C" void android_cell(unsigned pc,const uint32_t* regs) {
    collect_cell(pc,regs);
}
void android_load_framing() { framing.load("camera-centers.txt"); }
static bool presentedBlack=false, stagePlanesReady=false;
bool android_world_black() { return presentedBlack; }
const uint32_t* android_world(int request,int& published,int mode,bool& paused,bool ready,int& pauseBrightness,bool largeHud) {
    stagePlanesReady=false;
    if(!request) readyClock=0;
    else if(ready) readyClock=cell_read<uint32_t>(guest::usaRev0.stageTimer.address);
    framing.mode=mode;
    world_request=request;
    auto& frame=worlds[g_front];
    published=request && frame.width ? WorldViewport{frame.width,frame.height}.packed() : 0;
    // Opt-in capture on the same front buffer handed to Android. Record
    // fallback frames too, which ordinary sprite sweeps cannot see.
    static bool audit=[] {
        auto* marker=std::fopen("camera.once","r");
        if(!marker) return false;
        std::fclose(marker);
        std::remove("camera.once");
        return true;
    }();
    if(audit && request && !published)
        std::fprintf(stderr,"camera fallback %u\n",cell_read<uint32_t>(guest::usaRev0.stageTimer.address));
    presentedBlack=published && frame.fadeBlack==16;
    if(!published) return nullptr;
    paused=frame.pauseHud;
    pauseBrightness=int(frame.flightWhite)-frame.fadeBlack;
    frame.finishWheels();
    frame.finishParkedGlider();
    frame.overlay(largeHud);
    frame.tracePlacements();
    if(audit) {
        int dark=0;
        for(int y=0;y<12;++y) for(int x=0;x<16;++x) {
            int row=(2*y+1)*frame.height/24, col=(2*x+1)*frame.width/32;
            dark+=(frame.pixels[row*frame.width+col]&0xf8f8f8u)==0;
        }
        std::fprintf(stderr,"camera sample %u %d %d %d %d %d %d\n",
                     frame.stageClock,frame.worldLeft,frame.worldTop,frame.width,
                     frame.height,dark,frame.fadeBlack);
    }
    stagePlanesReady=frame.fine && !frame.pauseHud && frame.buildPlanes();
    return frame.pixels;
}
const StagePlanes* android_stage_planes() { return stagePlanesReady?&stagePlanes:nullptr; }
void android_set_reticle(bool enabled) { rush_hud::reticle=enabled; }
void android_effect_mode(int mode) { effect_mode=mode; }
void android_set_viewport_art(bool enabled) {
    viewportArtEnabled=enabled;
    // Read the catalogue during boot, before the mixer starts. First use
    // would otherwise allocate and decode it in a stage transition.
    if(enabled) (void)viewportArt();
}
const uint32_t* android_effect_plane(int lcd, bool ref) {
    return (ref ? effect_ref : effect_aux)[g_front][lcd].data();
}
// View easing advances once per guest tick. Steps between two ticks start from
// the same state and are forgotten, like the guest state they present.
static struct {
    StageFraming framing;
    AltitudeCloudFade cloudFade;
    uint32_t decorationFrame;
    unsigned pauseScanouts;
    bool frozenSubmission;
} presentationBase;
void android_presentation_save() {
    presentationBase={framing,altitudeCloudFade,decorationFrame,pauseScanouts,frozenSubmission};
}
void android_presentation_restore() {
    framing=presentationBase.framing;
    altitudeCloudFade=presentationBase.cloudFade;
    decorationFrame=presentationBase.decorationFrame;
    pauseScanouts=presentationBase.pauseScanouts;
    frozenSubmission=presentationBase.frozenSubmission;
}
