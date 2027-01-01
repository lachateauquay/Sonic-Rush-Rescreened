#pragma once
#include "layout.hpp"
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include "display.inc"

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
    bool sync=false;
    int width=0,height=0,tx=0,ty=0;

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
    bool init(HWND window,bool vsync,bool triple) {
        sync=vsync;
        DXGI_SWAP_CHAIN_DESC desc{};
        desc.BufferDesc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount=triple?3:2;
        desc.Windowed=TRUE;
        desc.OutputWindow=window;
        desc.SampleDesc.Count=1;
        desc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;
        if(FAILED(D3D11CreateDeviceAndSwapChain(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,
            nullptr,0,D3D11_SDK_VERSION,&desc,&chain,&device,nullptr,&ctx))) return false;
        ComPtr<IDXGIDevice1> dxgi;
        if(FAILED(device.As(&dxgi)) || FAILED(dxgi->SetMaximumFrameLatency(triple?2:1))) return false;
        ComPtr<IDXGIFactory> factory;
        if(SUCCEEDED(chain->GetParent(IID_PPV_ARGS(&factory))))
            factory->MakeWindowAssociation(window,DXGI_MWA_NO_ALT_ENTER);
        D3D11_BUFFER_DESC d{};
        d.ByteWidth=32;
        d.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        return SUCCEEDED(device->CreateVertexShader(vertexCode,sizeof(vertexCode),nullptr,&vs)) &&
               SUCCEEDED(device->CreatePixelShader(pixelCode,sizeof(pixelCode),nullptr,&ps)) &&
               SUCCEEDED(device->CreateBuffer(&d,nullptr,&params));
    }

    bool draw(const uint32_t* pixels,int cols,int rows,int w,int h,bool menu,int mode,bool probe,int introFrame,int scale) {
        Layout layout(cols,rows,w,h,menu);
        cols*=scale; rows*=scale;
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
        D3D11_VIEWPORT vp{float(layout.x()),float(layout.y()),float(layout.cw),float(layout.ch),0,1};
        ctx->RSSetViewports(1,&vp);
        ctx->OMSetRenderTargets(1,target.GetAddressOf(),nullptr);
        const float black[]={0,0,0,1};
        ctx->ClearRenderTargetView(target.Get(),black);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(vs.Get(),nullptr,0);
        ctx->PSSetShader(ps.Get(),nullptr,0);
        ctx->PSSetShaderResources(0,1,view.GetAddressOf());
        ctx->PSSetConstantBuffers(0,1,params.GetAddressOf());
        auto render=[&](int m) {
            auto values=layout.uniforms(m,scale);
            ctx->UpdateSubresource(params.Get(),0,nullptr,values.data(),0,0);
            ctx->Draw(3,0);
        };
        if(probe) for(int m=0;m<=6;m++) {
            render(m);
            if(!capture(m)) return false;
        }
        render(mode);
        if(introFrame && !capture(introFrame)) return false;
        return SUCCEEDED(chain->Present(sync?1:0,0));
    }
};
}
