#pragma once
#include "layout.hpp"
#include <SDL3/SDL.h>
#include "modern.inc"

namespace desktop {
// SDL owns the API-specific command queues and resource transitions, while
// Win32 retains the window, input, saves, and the original guest clock.
class Modern {
    SDL_Window* window=nullptr;
    SDL_GPUDevice* dev=nullptr;
    SDL_GPUGraphicsPipeline* pipe=nullptr;
    SDL_GPUTexture* texture=nullptr;
    SDL_GPUSampler* sampler=nullptr;
    SDL_GPUTransferBuffer* upload=nullptr;
    SDL_GPUTextureFormat format{};
    int tx=0,ty=0;
    bool claimed=false, video=false;

    bool image(int cols,int rows) {
        if(texture) SDL_ReleaseGPUTexture(dev,texture);
        if(upload) SDL_ReleaseGPUTransferBuffer(dev,upload);
        SDL_GPUTextureCreateInfo desc{};
        desc.type=SDL_GPU_TEXTURETYPE_2D;
        desc.format=SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;
        desc.usage=SDL_GPU_TEXTUREUSAGE_SAMPLER;
        desc.width=tx=cols; desc.height=ty=rows;
        desc.layer_count_or_depth=desc.num_levels=1;
        texture=SDL_CreateGPUTexture(dev,&desc);
        SDL_GPUTransferBufferCreateInfo info{};
        info.usage=SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        info.size=cols*rows*4;
        upload=SDL_CreateGPUTransferBuffer(dev,&info);
        return texture && upload;
    }

    void render(SDL_GPUCommandBuffer* cmd,SDL_GPUTexture* dest,int w,int h,bool menu,int mode) {
        Layout layout(tx,ty,w,h,menu);
        SDL_GPUViewport vp{float(layout.x()),float(layout.y()),float(layout.cw),float(layout.ch),0,1};
        SDL_GPUColorTargetInfo target{};
        target.texture=dest;
        target.load_op=SDL_GPU_LOADOP_CLEAR;
        target.store_op=SDL_GPU_STOREOP_STORE;
        target.clear_color.a=1;
        auto pass=SDL_BeginGPURenderPass(cmd,&target,1,nullptr);
        SDL_BindGPUGraphicsPipeline(pass,pipe);
        SDL_SetGPUViewport(pass,&vp);
        SDL_GPUTextureSamplerBinding binding{texture,sampler};
        SDL_BindGPUFragmentSamplers(pass,0,&binding,1);
        auto vars=layout.uniforms(mode);
        SDL_PushGPUFragmentUniformData(cmd,0,vars.data(),sizeof(vars));
        SDL_DrawGPUPrimitives(pass,3,1,0,0);
        SDL_EndGPURenderPass(pass);
    }

    bool capture(int w,int h,bool menu) {
        SDL_GPUTextureCreateInfo d{};
        d.type=SDL_GPU_TEXTURETYPE_2D;
        d.format=format; d.usage=SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
        d.width=w; d.height=h; d.layer_count_or_depth=d.num_levels=1;
        auto target=SDL_CreateGPUTexture(dev,&d);
        SDL_GPUTransferBufferCreateInfo info{};
        info.usage=SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
        info.size=w*h*4;
        auto buffer=SDL_CreateGPUTransferBuffer(dev,&info);
        bool ok=target && buffer;
        for(int mode=0;ok && mode<=6;mode++) {
            auto cmd=SDL_AcquireGPUCommandBuffer(dev);
            if(!cmd) {ok=false;break;}
            render(cmd,target,w,h,menu,mode);
            SDL_GPUTextureRegion src{target,0,0,0,0,0,Uint32(w),Uint32(h),1};
            SDL_GPUTextureTransferInfo dst{buffer,0,Uint32(w),Uint32(h)};
            auto copy=SDL_BeginGPUCopyPass(cmd);
            SDL_DownloadFromGPUTexture(copy,&src,&dst);
            SDL_EndGPUCopyPass(copy);
            if(!SDL_SubmitGPUCommandBuffer(cmd) || !SDL_WaitForGPUIdle(dev)) {ok=false;break;}
            auto data=static_cast<Uint8*>(SDL_MapGPUTransferBuffer(dev,buffer,false));
            if(!data) {ok=false;break;}
            if(format==SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM)
                for(int i=0;i<w*h;i++) std::swap(data[i*4],data[i*4+2]);
            auto file=fopen(("lcd-"+std::to_string(mode)+".raw").c_str(),"wb");
            if(file) {
                fwrite(&w,4,1,file); fwrite(&h,4,1,file);
                ok=fwrite(data,4,w*h,file)==size_t(w*h);
                fclose(file);
            } else ok=false;
            SDL_UnmapGPUTransferBuffer(dev,buffer);
        }
        if(buffer) SDL_ReleaseGPUTransferBuffer(dev,buffer);
        if(target) SDL_ReleaseGPUTexture(dev,target);
        return ok;
    }

public:
    bool init(HWND hwnd,const char* api,bool vsync,bool triple) {
        // The hidden DS compute context can outlive a presenter switch.
        video=SDL_InitSubSystem(SDL_INIT_VIDEO);
        if(!video) return false;
        auto props=SDL_CreateProperties();
        SDL_SetPointerProperty(props,SDL_PROP_WINDOW_CREATE_WIN32_HWND_POINTER,hwnd);
        window=SDL_CreateWindowWithProperties(props);
        SDL_DestroyProperties(props);
        bool vk=!strcmp(api,"vulkan");
        auto fmt=vk?SDL_GPU_SHADERFORMAT_SPIRV:SDL_GPU_SHADERFORMAT_DXIL;
        dev=SDL_CreateGPUDevice(fmt,false,api);
        if(!window || !dev || !SDL_ClaimWindowForGPUDevice(dev,window)) return false;
        claimed=true;
        // SDL owns the swapchain images. Cap pending frames behind
        // the displayed image to one (double) or two (triple).
        auto present=vsync?SDL_GPU_PRESENTMODE_VSYNC:SDL_GPU_PRESENTMODE_IMMEDIATE;
        // Mailbox shows whole images without stalling a high refresh simulation.
        if(vsync && SDL_WindowSupportsGPUPresentMode(dev,window,SDL_GPU_PRESENTMODE_MAILBOX))
            present=SDL_GPU_PRESENTMODE_MAILBOX;
        if(!SDL_WindowSupportsGPUPresentMode(dev,window,present) ||
           !SDL_SetGPUSwapchainParameters(dev,window,SDL_GPU_SWAPCHAINCOMPOSITION_SDR,present) ||
           !SDL_SetGPUAllowedFramesInFlight(dev,triple?2:1)) return false;
        format=SDL_GetGPUSwapchainTextureFormat(dev,window);
        auto shader=[&](bool pixel) {
            SDL_GPUShaderCreateInfo info{};
            info.format=fmt;
            info.stage=pixel?SDL_GPU_SHADERSTAGE_FRAGMENT:SDL_GPU_SHADERSTAGE_VERTEX;
            info.num_samplers=info.num_uniform_buffers=pixel?1:0;
            info.entrypoint=pixel?"pixel":"vertex";
            info.code=vk?(pixel?pixel_spirv:vertex_spirv):(pixel?pixel_dxil:vertex_dxil);
            info.code_size=vk?(pixel?sizeof(pixel_spirv):sizeof(vertex_spirv)):
                              (pixel?sizeof(pixel_dxil):sizeof(vertex_dxil));
            return SDL_CreateGPUShader(dev,&info);
        };
        SDL_GPUGraphicsPipelineCreateInfo p{};
        p.vertex_shader=shader(false);
        p.fragment_shader=shader(true);
        p.primitive_type=SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        SDL_GPUColorTargetDescription color{};
        color.format=format;
        p.target_info.color_target_descriptions=&color;
        p.target_info.num_color_targets=1;
        if(p.vertex_shader && p.fragment_shader) pipe=SDL_CreateGPUGraphicsPipeline(dev,&p);
        if(p.vertex_shader) SDL_ReleaseGPUShader(dev,p.vertex_shader);
        if(p.fragment_shader) SDL_ReleaseGPUShader(dev,p.fragment_shader);
        SDL_GPUSamplerCreateInfo s{};
        s.min_filter=s.mag_filter=SDL_GPU_FILTER_NEAREST;
        s.address_mode_u=s.address_mode_v=s.address_mode_w=SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        sampler=SDL_CreateGPUSampler(dev,&s);
        return pipe && sampler;
    }

    bool draw(const uint32_t* pixels,int cols,int rows,int w,int h,bool menu,int mode,bool probe) {
        if((cols!=tx || rows!=ty) && !image(cols,rows)) return false;
        auto dst=SDL_MapGPUTransferBuffer(dev,upload,true);
        if(!dst) return false;
        memcpy(dst,pixels,cols*rows*4);
        SDL_UnmapGPUTransferBuffer(dev,upload);
        auto cmd=SDL_AcquireGPUCommandBuffer(dev);
        if(!cmd) return false;
        SDL_GPUTextureTransferInfo from{upload,0,Uint32(cols),Uint32(rows)};
        SDL_GPUTextureRegion to{texture,0,0,0,0,0,Uint32(cols),Uint32(rows),1};
        auto copy=SDL_BeginGPUCopyPass(cmd);
        SDL_UploadToGPUTexture(copy,&from,&to,true);
        SDL_EndGPUCopyPass(copy);
        if(probe) {
            if(!SDL_SubmitGPUCommandBuffer(cmd) || !capture(w,h,menu)) return false;
            cmd=SDL_AcquireGPUCommandBuffer(dev);
            if(!cmd) return false;
        }
        SDL_GPUTexture* back=nullptr;
        Uint32 width,height;
        if(!SDL_WaitAndAcquireGPUSwapchainTexture(cmd,window,&back,&width,&height)) {
            SDL_CancelGPUCommandBuffer(cmd);
            return false;
        }
        if(back) render(cmd,back,width,height,menu,mode);
        return SDL_SubmitGPUCommandBuffer(cmd);
    }

    ~Modern() {
        if(dev) {
            SDL_WaitForGPUIdle(dev);
            if(upload) SDL_ReleaseGPUTransferBuffer(dev,upload);
            if(texture) SDL_ReleaseGPUTexture(dev,texture);
            if(sampler) SDL_ReleaseGPUSampler(dev,sampler);
            if(pipe) SDL_ReleaseGPUGraphicsPipeline(dev,pipe);
            if(claimed) SDL_ReleaseWindowFromGPUDevice(dev,window);
            SDL_DestroyGPUDevice(dev);
        }
        if(window) SDL_DestroyWindow(window);
        if(video) SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
};
}
