"""Compile the actual capture, clipping and projection path after port.py."""
from pathlib import Path
import subprocess
import tempfile

vendor = Path("build/recomp/host/nds/runner/vendor/melonds")
header = (vendor / "GPU3D.h").read_text(encoding="utf8")
gpu = (vendor / "GPU3D.cpp").read_text(encoding="utf8")
capture = Path("recomp/margins.inc").read_text()
source = """
#include <algorithm>
#include <cassert>
#include <cstring>
#include <memory>
#include "margins.hpp"
using s32=int32_t;
using s16=int16_t;
using s64=int64_t;
using u32=uint32_t;
struct Savestate;
struct GPU3D { u32 CurPolygonAttr=0; };
"""
source += header[header.index("struct Vertex"):header.index("class Renderer3D;")]
source += gpu[gpu.index("template<int comp, s32 plane"):gpu.index('#include "margins.inc"')]
source += """
struct GPU {
    struct {
        unsigned RenderClearAttr1=0, RenderDispCnt=0, RenderNumPolygons=0;
        Polygon* RenderPolygonRAM[3]{};
    } GPU3D;
};
struct SoftRenderer {
    static inline std::vector<Polygon*> submitted;
    static inline int rowBegin=0, rowEnd=0;
    void SetThreaded(bool, GPU&) {}
    void Reset(GPU&) {}
    void RenderTile(const GPU&, Polygon** list, int count) {
        submitted.assign(list,list+count);
    }
    void RenderTileRows(const GPU& gpu, Polygon** list, int count, int first, int end) {
        RenderTile(gpu,list,count);
        rowBegin=first;
        rowEnd=end;
    }
    const u32* GetLine(int) {
        static u32 pixels[256]={0x1f000001};
        return pixels;
    }
};
"""
source += capture
source += """
int main(){
    margins::CartAxis axis;
    assert(axis.update(80,false)==80);
    for(int t=0;t<60;++t)
        assert(axis.update(80+(t*2%5<2),true)==80);
    assert(axis.update(80,true)==80);
    assert(axis.update(81,true)==80);
    assert(axis.update(81,true)==80);
    assert(axis.update(81,true)==81);
    assert(axis.update(83,true)==82);
    assert(axis.update(81,true)==82);
    assert(axis.update(83,true)==82);
    assert(axis.update(87,true)==87);
    assert(axis.update(82,false)==82);
    // Simulate the returned rope interleaved with two unrelated models.
    // The world tile must preserve order, while the LCD retains all three.
    GPU host;
    Polygon a{},rope{},b{};
    a.Attr=rope.Attr=0x001f0087;
    b.TexParam=rope.TexParam=0x0d502e40;
    auto& native=host.GPU3D;
    native.RenderPolygonRAM[0]=&a;
    native.RenderPolygonRAM[1]=&rope;
    native.RenderPolygonRAM[2]=&b;
    native.RenderNumPolygons=3;
    margins::active=true;
    border::render(host);
    assert(!margins::replacementCenter && margins::samples.empty());
    margins::returningVine=true;
    border::render(host);
    assert(margins::replacementCenter && margins::samples.size()==192);
    assert((SoftRenderer::submitted==std::vector<Polygon*>{&a,&b}));
    assert(native.RenderNumPolygons==3 && native.RenderPolygonRAM[0]==&a &&
           native.RenderPolygonRAM[1]==&rope && native.RenderPolygonRAM[2]==&b);
    margins::returningVine=false;
    border::render(host);
    assert(!margins::replacementCenter && margins::samples.empty());
    // A cached border packet and the centre use the same release state.
    auto& side=border::display.bins[0];
    side.x=border::strideX;
    side.packets.resize(2);
    side.packets[0].p=rope;
    side.packets[1].p=b;
    side.packets[0].p.YTop=10;
    side.packets[0].p.YBottom=85;
    side.packets[1].p.YTop=63;
    side.packets[1].p.YBottom=110;
    margins::returningVine=true;
    border::render(host);
    assert(SoftRenderer::submitted.size()==1 && SoftRenderer::submitted[0]==&side.packets[1].p);
    assert(SoftRenderer::rowBegin==63 && SoftRenderer::rowEnd==110);
    margins::returningVine=false;
    border::render(host);
    assert(SoftRenderer::submitted.size()==2 && SoftRenderer::submitted[0]==&side.packets[0].p);
    assert(SoftRenderer::rowBegin==10 && SoftRenderer::rowEnd==110);
    side.packets.clear();
    // Every logical sample along a tile axis has exactly one owner.
    for(int size:{256,192}){
        int step=size-2*border::guard;
        for(int x=-step;x<step+size;x++){
            int owners=0;
            for(int i=-2;i<=2;i++){
                int origin=i*step;
                int a=origin+border::inset(origin,step);
                int b=origin+size-border::inset(-origin,step);
                if(x>=a && x<b) ++owners;
                if(i==1) assert(a==size-1);
                if(i==-1) assert(b==1);
            }
            assert(owners==1);
        }
    }
    GPU3D gpu;
    // A sloped deck with two shadows. Clip overhang and airborne pixels,
    // preserve contact and unrelated brown geometry, then retire on latch.
    {
        auto quad=[&](int x,int y,int w,int h,int slope,u32 attr,u32 texture) {
            Vertex v[4]{};
            for(int i=0;i<4;++i) {
                bool right=i==1 || i==2;
                v[i].Position[0]=3*(x+(right?w:0)-128);
                v[i].Position[1]=4*(96-y-(i>=2?h:0)+(right?slope:0));
                v[i].Position[3]=384;
            }
            border::capture(gpu,v,4,attr,texture,0,0,true);
        };
        quad(70,110,100,8,50,0x031f0087,0x0d403200);
        quad(60,110,30,10,15,0x001f0080,0x6c203400);
        quad(155,65,30,10,15,0x001f0080,0x6c203400);
        border::latch(0);
        const auto& cart=margins::visibleCart;
        const u32 brown=0x1f000713;
        for(u32 edge : {0x1f00050du,0x1f050f1bu}) {
            assert(cart.spill(65,110,edge));
            assert(!cart.spill(75,110,edge));
        }
        assert(cart.spill(65,110,brown) && cart.spill(175,60,brown));
        assert(cart.spill(80,102,brown) && !cart.spill(80,109,brown));
        assert(!cart.spill(160,67,brown) && !cart.spill(175,60,0x1f000714));
        assert(!cart.spill(125,60,brown));
        border::latch(0);
        assert(!margins::visibleCart.spill(175,60,brown));
    }
    margins::left=-170; margins::right=427;
    margins::top=-70; margins::bottom=266;
    auto submit=[&](int x,int y,int w=384){
        Vertex v[4]{}, original[4];
        for(int i=0;i<4;i++){
            v[i].Position[0]=3*(x+(i==1||i==2?8:-8)-128);
            v[i].Position[1]=4*(96-y+(i<2?8:-8));
            v[i].Position[3]=w;
        }
        memcpy(original,v,sizeof(v));
        border::capture(gpu,v,4,31u<<16,0,0,0,true);
        assert(memcmp(original,v,sizeof(v))==0);
        border::latch(0);
        int count=0;
        for(auto& bin:border::display.bins) for(auto& packet:bin.packets){
            assert(bin.x || bin.y);
            assert(packet.p.NumVertices==4);
            for(int i=0;i<4;i++){
                const auto& pos=packet.v[i].FinalPosition;
                assert(unsigned(pos[0])<=256 && unsigned(pos[1])<=192);
                assert(abs(bin.x+pos[0]-x)<=8 && abs(bin.y+pos[1]-y)<=8);
            }
            count++;
        }
        return count;
    };
    assert(submit(128,96)==0);
    assert(submit(256,96)==1 && submit(0,96)==1);
    assert(submit(128,0)==1 && submit(128,192)==1);
    assert(submit(256,192)==3 && submit(0,0)==3);
    assert(submit(-36,90)==1 && submit(288,90)==1);
    // Previous LCD excludes the new position on both loop transitions.
    margins::bottom=148;
    assert(submit(159,222)==1);
    margins::top=34;
    assert(submit(142,-31)==1);
    assert(submit(142,-250)==0);
    assert(submit(288,90,0)==0 && submit(700,90)==0);
    assert(submit(128,96)==0);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "margins.exe"
    subprocess.run(["g++", "-std=c++17", "-Irecomp", "-Ibuild/recomp/shaders",
                    "-x", "c++", "-", "-o", exe], input=source, text=True, check=True)
    subprocess.run([exe], check=True, timeout=10)
