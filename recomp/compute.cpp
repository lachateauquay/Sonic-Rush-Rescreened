// GLES 3.1 backend for the native-resolution melonDS tile rasterizer.
#include "android_gl.hpp"
#include <EGL/egl.h>
#include "ComputeHost.h"
#include "NDS.h"
#include "GPU3D_Soft.h"
#include <memory>
#include <cstdlib>
#include "gpu3d.h"
#include "OpenGLSupport.h"
#include <cstdio>

namespace {
EGLDisplay display=EGL_NO_DISPLAY;
EGLContext context=EGL_NO_CONTEXT;
EGLSurface surface=EGL_NO_SURFACE;
std::unique_ptr<melonDS::SoftRenderer> reference;
unsigned compared, mismatch, visible, fills;
bool pending;
struct Binding {GLuint program; GLint loc[2];};
Binding slots[33];
bool active;
unsigned indexGL, draws, polygonCount, batches, reads;
const char* const shaders[]={
#include "android_shaders.inc"
};
static_assert(sizeof(shaders)/sizeof(*shaders)==33);

bool initialize() {
    display=eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if(!eglInitialize(display,nullptr,nullptr)) return false;
    EGLConfig cfg;
    EGLint count;
    const EGLint options[]={EGL_RENDERABLE_TYPE,EGL_OPENGL_ES3_BIT,EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_NONE};
    if(!eglChooseConfig(display,options,&cfg,1,&count) || !count) return false;
    const EGLint attrs[]={EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE};
    const EGLint dims[]={EGL_WIDTH,1,EGL_HEIGHT,1,EGL_NONE};
    context=eglCreateContext(display,cfg,EGL_NO_CONTEXT,attrs);
    surface=eglCreatePbufferSurface(display,cfg,dims);
    if(!nds_compute_host_make_current()) return false;
    GLint minor=0, bindings=0, blocks=0, images=0;
    glGetIntegerv(GL_MINOR_VERSION,&minor);
    if(minor<1) return false;
    glGetIntegerv(GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS,&bindings);
    glGetIntegerv(GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS,&blocks);
    glGetIntegerv(GL_MAX_COMPUTE_IMAGE_UNIFORMS,&images);
    fprintf(stderr,"[gles] %s %s bindings=%d blocks=%d images=%d\n",
            glGetString(GL_VERSION),glGetString(GL_RENDERER),bindings,blocks,images);
    if(bindings<8 || blocks<7 || images<1) return false;

    return nds_gpu3d_use_compute_renderer();
}
}

bool melonDS::OpenGL::CompileComputeProgram(GLuint& result,const std::string&,const std::string& name) {
    unsigned i=indexGL++%33;
    GLuint shader=glCreateShader(GL_COMPUTE_SHADER);
    glShaderSource(shader,1,&shaders[i],nullptr);
    glCompileShader(shader);
    GLint ok=0;
    char log[2048]={};
    glGetShaderiv(shader,GL_COMPILE_STATUS,&ok);
    if(!ok) glGetShaderInfoLog(shader,sizeof(log),nullptr,log);
    else {
        result=glCreateProgram();
        glAttachShader(result,shader);
        glLinkProgram(result);
        glGetProgramiv(result,GL_LINK_STATUS,&ok);
        if(!ok) glGetProgramInfoLog(result,sizeof(log),nullptr,log);
    }
    glDeleteShader(shader);
    if(ok) slots[i]={result,{glGetUniformLocation(result,"CurVariant"),glGetUniformLocation(result,"InvTextureSize")}};
    if(!ok) Platform::Log(Platform::Error,"OpenGL: failed to compile %s [%u] %s\n",name.c_str(),i,log);
    return ok;
}

GLint android_uniform(GLuint shader,unsigned loc) {
    for(auto& s:slots) if(s.program==shader) return s.loc[loc];
    return -1;
}
void android_submit() { ++reads; }
void android_reference(melonDS::GPU& gpu) {
    pending=false;
    const char* verify=std::getenv("RUSH_COMPARE");
    if(!verify || !gpu.GPU3D.RenderNumPolygons || (*verify!='a' && draws%12)) return;
    if(!reference) {
        reference=std::make_unique<melonDS::SoftRenderer>();
        reference->SetThreaded(false,gpu);
        reference->Reset(gpu);
    }
    bool identical=gpu.GPU3D.RenderFrameIdentical;
    gpu.GPU3D.RenderFrameIdentical=false;
    reference->RenderFrame(gpu);
    gpu.GPU3D.RenderFrameIdentical=identical;
    pending=true;
}
void android_compare(const unsigned* pixels) {
    if(!pending) return;
    pending=false;
    for(int y=0;y<192;y++) {
        auto* row=reference->GetLine(y);
        for(int x=0;x<256;x++) {
            unsigned a=row[x]&0x1f3f3f3fu,b=pixels[y*256+x]&0x1f3f3f3fu;
            if((a|b)>>24) {
                visible++;
                fills+=bool(b>>24);
                if(a!=b) {
                    if(mismatch<5) fprintf(stderr,"[polygon] at %d,%d cpu=%08x gpu=%08x\n",x,y,a,b);
                    mismatch++;
                }
            }
            ++compared;
        }
    }
}
void android_dispatch_stats(unsigned polygons,unsigned variants) {
    ++draws;
    polygonCount+=polygons;
    batches+=variants;
}
void android_compute_report(){
    if(active) {
        NdsGpu3dProfile p{};
        nds_gpu3d_profile(&p);
        fprintf(stderr,"[polygon] checked=%u visible=%u gpu=%u diff=%u map_ms=%.3f\n",compared,visible,fills,mismatch,
            p.compute_readback_ns/1e6/(p.compute_readback_calls?p.compute_readback_calls:1));
    }
    if(active) fprintf(stderr,"[gles] draws=%u polygons=%u batches=%u readbacks=%u failed=%d\n",
        draws,polygonCount,batches,reads,nds_gpu3d_compute_runtime_failed());
}
bool nds_compute_host_make_current() {
    return context!=EGL_NO_CONTEXT && surface!=EGL_NO_SURFACE &&
        eglMakeCurrent(display,surface,surface,context);
}
bool nds_compute_host_wait_on_fence(void* f) {
    auto status=glClientWaitSync(static_cast<GLsync>(f),GL_SYNC_FLUSH_COMMANDS_BIT,1000000000);
    return status==GL_ALREADY_SIGNALED || status==GL_CONDITION_SATISFIED;
}
bool nds_compute_host_has_visible_context(){return false;}
bool nds_compute_host_active(){return active;}
NdsGlProc nds_compute_host_gl_proc(const char*){return nullptr;}
const char* nds_compute_host_gl_renderer(){return active?(const char*)glGetString(GL_RENDERER):"";}
const char* nds_compute_host_gl_vendor(){return active?(const char*)glGetString(GL_VENDOR):"";}
const char* nds_compute_host_gl_version(){return active?(const char*)glGetString(GL_VERSION):"";}
void nds_compute_host_stop(){
    if(active) nds_gpu3d_restore_soft_renderer();

    if(display!=EGL_NO_DISPLAY) {
        eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
        if(surface!=EGL_NO_SURFACE) eglDestroySurface(display,surface);
        if(context!=EGL_NO_CONTEXT) eglDestroyContext(display,context);
    }
    context=EGL_NO_CONTEXT;
    surface=EGL_NO_SURFACE;
    active=false;
}
bool nds_compute_host_start(SDL_Window*,bool,void*) {
    active=initialize();
    if(!active) {
        fprintf(stderr,"[gles] software fallback egl=%x\n",eglGetError());
        nds_compute_host_stop();
        nds_gpu3d_restore_soft_renderer();
    } else fprintf(stderr,"[gles] polygon renderer ready\n");
    return active;
}
