#pragma once
#include "layout.hpp"
#include "pacing.hpp"
#include "../stage_planes.hpp"
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include "display.inc"
#include <vector>

namespace desktop {
using Microsoft::WRL::ComPtr;

class Display {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<IDXGISwapChain> chain;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11Buffer> params;
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view;
    // The stage shader and its inputs: stage, backdrop texels, colors, row order.
    ComPtr<ID3D11PixelShader> stageShader;
    ComPtr<ID3D11Buffer> stageParams;
    struct Input {
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11ShaderResourceView> view;
        int width=0, height=0;
    } stageInput[4];
    const uint8_t* backdrop=nullptr;
    bool sync=false, triple=false, paced=false;
    ComPtr<IDXGIDevice1> timing;
    int width=0,height=0,tx=0,ty=0;
    Presenter presenter;   // stops before the chain is released

    bool resize(int w,int h) {
        ctx->OMSetRenderTargets(0,nullptr,nullptr);
        target.Reset();
        if(FAILED(chain->ResizeBuffers(0,w,h,DXGI_FORMAT_UNKNOWN,0))) return false;
        ComPtr<ID3D11Texture2D> back;
        if(FAILED(chain->GetBuffer(0,IID_PPV_ARGS(&back))) ||
           FAILED(device->CreateRenderTargetView(back.Get(),nullptr,&target))) return false;
        width=w; height=h;
        return true;
    }

    bool upload(Input& in,const void* data,int w,int h,int pixel,DXGI_FORMAT format) {
        if(in.width!=w || in.height!=h) {
            D3D11_TEXTURE2D_DESC d{};
            d.Width=w; d.Height=h; d.ArraySize=d.MipLevels=d.SampleDesc.Count=1;
            d.Format=format;
            d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            d.Usage=D3D11_USAGE_DYNAMIC;
            d.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
            in={};
            if(FAILED(device->CreateTexture2D(&d,nullptr,&in.texture)) ||
               FAILED(device->CreateShaderResourceView(in.texture.Get(),nullptr,&in.view))) return false;
            in.width=w; in.height=h;
        }
        D3D11_MAPPED_SUBRESOURCE map{};
        if(FAILED(ctx->Map(in.texture.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&map))) return false;
        for(int y=0;y<h;++y) memcpy((char*)map.pData+y*map.RowPitch,(const char*)data+size_t(y)*w*pixel,size_t(w)*pixel);
        ctx->Unmap(in.texture.Get(),0);
        return true;
    }
    bool uploadStage(const StagePlanes& s) {
        if(!stageShader || !upload(stageInput[0],s.world,s.width,s.height,4,DXGI_FORMAT_B8G8R8A8_UNORM)) return false;
        struct { float camera[2],actor[2],skyTop,waterRow,layered,unused,layer[32][4]; } v{
            {s.camera[0],s.camera[1]},{s.actor[0],s.actor[1]},s.skyTop,s.waterRow,s.layerCount?1.f:0.f,0,{}};
        int rows=0, widest=1;
        for(int n=0;n<s.layerCount;++n) {
            const auto& l=s.layers[n];
            v.layer[n][0]=float(l.y); v.layer[n][1]=float(rows);
            v.layer[n][2]=float(l.fade?-l.width:l.width); v.layer[n][3]=l.offset;
            rows+=l.rows;
            widest=std::max(widest,l.width);
        }
        if(s.layerCount) {
            if(backdrop!=s.layers[0].texels) {
                std::vector<uint8_t> atlas(size_t(widest)*rows);
                int at=0;
                for(int n=0;n<s.layerCount;++n) for(int y=0;y<s.layers[n].rows;++y,++at)
                    memcpy(atlas.data()+size_t(at)*widest,s.layers[n].texels+size_t(y)*s.layers[n].width,s.layers[n].width);
                if(!upload(stageInput[1],atlas.data(),widest,rows,1,DXGI_FORMAT_R8_UINT) ||
                   !upload(stageInput[3],s.order,8,512,1,DXGI_FORMAT_R8_UINT)) return false;
                backdrop=s.layers[0].texels;
            }
            if(!upload(stageInput[2],s.colors,256,2,4,DXGI_FORMAT_B8G8R8A8_UNORM)) return false;
        }
        ctx->UpdateSubresource(stageParams.Get(),0,nullptr,&v,0,0);
        return true;
    }

    // Only the visual regression probe copies pixels back to the CPU.
    bool capture(int mode) {
        ComPtr<ID3D11Texture2D> back,staging;
        if(FAILED(chain->GetBuffer(0,IID_PPV_ARGS(&back)))) return false;
        D3D11_TEXTURE2D_DESC d{};
        back->GetDesc(&d);
        d.Usage=D3D11_USAGE_STAGING;
        d.BindFlags=0;
        d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        if(FAILED(device->CreateTexture2D(&d,nullptr,&staging))) return false;
        ctx->CopyResource(staging.Get(),back.Get());
        D3D11_MAPPED_SUBRESOURCE map{};
        if(FAILED(ctx->Map(staging.Get(),0,D3D11_MAP_READ,0,&map))) return false;
        auto f=fopen(("lcd-"+std::to_string(mode)+".raw").c_str(),"wb");
        if(f) {
            fwrite(&width,4,1,f); fwrite(&height,4,1,f);
            for(int y=0;y<height;y++) fwrite((char*)map.pData+y*map.RowPitch,4,width,f);
            fclose(f);
        }
        ctx->Unmap(staging.Get(),0);
        return f!=nullptr;
    }

public:
    // Several frames per guest tick follow our own clock. A flip-model chain
    // without the tearing flag still shows whole images, so waiting for each
    // refresh would only stall the simulation.
    void setPaced(bool on) {
        if(on==paced) return;
        presenter.finish();
        paced=on;
        if(timing) timing->SetMaximumFrameLatency(paced?2:triple?2:1);
    }
    void report(unsigned& shown,unsigned& refreshes,unsigned& late) { presenter.report(shown,refreshes,late); }
    bool init(HWND window,bool vsync,bool tripleBuffer) {
        sync=vsync;
        triple=tripleBuffer;
        paced=false;
        DXGI_SWAP_CHAIN_DESC desc{};
        desc.BufferDesc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount=3;
        desc.Windowed=TRUE;
        desc.OutputWindow=window;
        desc.SampleDesc.Count=1;
        desc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;
        if(FAILED(D3D11CreateDeviceAndSwapChain(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,
            nullptr,0,D3D11_SDK_VERSION,&desc,&chain,&device,nullptr,&ctx))) return false;
        ComPtr<IDXGIDevice1> dxgi;
        if(FAILED(device.As(&dxgi)) || FAILED(dxgi->SetMaximumFrameLatency(triple?2:1))) return false;
        timing=dxgi;
        ComPtr<IDXGIFactory> factory;
        if(SUCCEEDED(chain->GetParent(IID_PPV_ARGS(&factory))))
            factory->MakeWindowAssociation(window,DXGI_MWA_NO_ALT_ENTER);
        D3D11_BUFFER_DESC d{};
        d.ByteWidth=32;
        d.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_BUFFER_DESC stage=d;
        stage.ByteWidth=32+32*16;
        if(FAILED(device->CreatePixelShader(stageCode,sizeof(stageCode),nullptr,&stageShader)) ||
           FAILED(device->CreateBuffer(&stage,nullptr,&stageParams))) stageShader.Reset();
        return SUCCEEDED(device->CreateVertexShader(vertexCode,sizeof(vertexCode),nullptr,&vs)) &&
               SUCCEEDED(device->CreatePixelShader(pixelCode,sizeof(pixelCode),nullptr,&ps)) &&
               SUCCEEDED(device->CreateBuffer(&d,nullptr,&params));
    }

    bool draw(const uint32_t* pixels,int cols,int rows,int w,int h,bool menu,int mode,bool probe,int introFrame=0,
              const PaceClock::time_point* showAt=nullptr,const StagePlanes* planes=nullptr,bool everyRefresh=false) {
        if(!presenter.finish()) return false;
        if((w!=width || h!=height) && !resize(w,h)) return false;
        if(cols!=tx || rows!=ty) {
            D3D11_TEXTURE2D_DESC d{};
            d.Width=cols; d.Height=rows; d.ArraySize=d.MipLevels=d.SampleDesc.Count=1;
            d.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
            d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            d.Usage=D3D11_USAGE_DYNAMIC;
            d.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
            texture.Reset(); view.Reset();
            if(FAILED(device->CreateTexture2D(&d,nullptr,&texture)) ||
               FAILED(device->CreateShaderResourceView(texture.Get(),nullptr,&view))) return false;
            tx=cols; ty=rows;
        }
        D3D11_MAPPED_SUBRESOURCE data{};
        if(FAILED(ctx->Map(texture.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&data))) return false;
        for(int y=0;y<rows;y++) memcpy((char*)data.pData+y*data.RowPitch,pixels+y*cols,cols*4);
        ctx->Unmap(texture.Get(),0);
        Layout layout(cols,rows,w,h,menu);
        D3D11_VIEWPORT vp{float(layout.x()),float(layout.y()),float(layout.cw),float(layout.ch),0,1};
        ctx->RSSetViewports(1,&vp);
        ctx->OMSetRenderTargets(1,target.GetAddressOf(),nullptr);
        const float black[]={0,0,0,1};
        ctx->ClearRenderTargetView(target.Get(),black);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(vs.Get(),nullptr,0);
        const bool staged=planes && planes->width==cols && planes->height==rows && uploadStage(*planes);
        ID3D11ShaderResourceView* const views[]={view.Get(),stageInput[0].view.Get(),stageInput[1].view.Get(),
                                                 stageInput[2].view.Get(),stageInput[3].view.Get()};
        ID3D11Buffer* const buffers[]={params.Get(),stageParams.Get()};
        ctx->PSSetShader(staged?stageShader.Get():ps.Get(),nullptr,0);
        ctx->PSSetShaderResources(0,staged?5:1,views);
        ctx->PSSetConstantBuffers(0,staged?2:1,buffers);
        auto render=[&](int m) {
            auto values=layout.uniforms(m);
            ctx->UpdateSubresource(params.Get(),0,nullptr,values.data(),0,0);
            ctx->Draw(3,0);
        };
        if(probe) for(int m=0;m<=6;m++) {
            render(m);
            if(!capture(m)) return false;
        }
        render(mode);
        if(introFrame && !capture(introFrame)) return false;
        if(paced && showAt) {
            // Let the GPU finish while the image waits for its turn.
            ctx->Flush();
            presenter.submit(chain.Get(),*showAt,everyRefresh);
            return true;
        }
        return SUCCEEDED(chain->Present(sync && !paced?1:0,0));
    }
};
}
