// Included inside melonDS after ClipPolygon. Copies never enter guest polygon RAM.
namespace border {
// Leave a guard band around each auxiliary target. DS edge marking
// and antialiasing otherwise treat a tile cut as a silhouette.
constexpr int guard=4;
constexpr int strideX=256-2*guard, strideY=192-2*guard;
// Adjacent tiles supply the one-pixel outline of the native target.
// The native renderer remains authoritative everywhere else.
constexpr int inset(int offset,int stride) {
    return offset==0 ? 1 : offset==stride ? 2*guard-1 : guard;
}
struct Packet { Vertex v[10]; Polygon p; };
struct Bin { std::vector<Packet> packets; int x,y; };
struct Frame { Bin bins[25]; };
static Frame writing,display;
static bool manualSort;
static void latch(u32 flags){
    manualSort=flags&1;
    std::swap(margins::visibleCart,margins::submittedCart);
    auto& cart=margins::submittedCart;
    if(cart.present) std::fill_n(cart.deck,2*cart.half,margins::CartSurface::Span{});
    cart.present=false;
    cart.shadows.clear();
    margins::visiblePlayer=margins::submittedPlayer;
    margins::submittedPlayer={};
    std::swap(writing,display);
    for(auto& b:writing.bins) b.packets.clear();
}
static void capture(GPU3D& gpu,const Vertex* src,int count,u32 CurPolygonAttr,
                    u32 TexParam,u32 TexPalette,u32 FlushAttributes,bool facingview) {
    // Most submissions are entirely inside the original viewport.
    bool inside=true;
    for(int i=0;i<count;i++){
        const auto& a=src[i].Position;
        if(a[3]<=0 || a[3]>0xffffff) return;
        inside &= std::abs(s64(a[0]))*128 < s64(a[3])*127 &&
                  std::abs(s64(a[1]))*96 < s64(a[3])*95;
    }
    const bool deck=CurPolygonAttr==0x031f0087 && (TexParam>>16)==0x0d40;
    const bool shadow=CurPolygonAttr==0x001f0080 && (TexParam>>16)==0x6c20 && count==4;
    if(inside && !deck && !shadow) return;
    int l=9999,t=9999,r=-9999,b=-9999;
    for(int i=0;i<count;i++){
        const auto& a=src[i].Position;
        int x=int(std::clamp<s64>(s64(a[0])*128/a[3],-8192,8192))+128;
        int y=96-int(std::clamp<s64>(s64(a[1])*96/a[3],-8192,8192));
        l=std::min(l,x); r=std::max(r,x);
        t=std::min(t,y); b=std::max(b,y);
    }
    if(deck) {
        for(int i=0;i<count;++i) {
            const auto& a=src[i].Position;
            const auto& z=src[(i+1)%count].Position;
            margins::submittedCart.edge(128+128.f*a[0]/a[3],96-96.f*a[1]/a[3],
                                        128+128.f*z[0]/z[3],96-96.f*z[1]/z[3]);
        }
    }
    if(shadow) margins::submittedCart.shadows.push_back({l-1,t-1,r+1,b+1});
    if(inside) return;
    if(l>0 && r<256 && t>0 && b<192) return;
    for(int j=-2;j<=2;j++) for(int k=-2;k<=2;k++){
        int x=k*strideX,y=j*strideY;
        if((!j&&!k) || r<=x || l>=x+256 || b<=y || t>=y+192) continue;
        // The viewport bounds describe the displayed batch. On an LCD
        // switch the next batch can move by a full screen plus the gap.
        // Keep the adjacent vertical bins until the new projection latches.
        if(x>=margins::right || x+256<=margins::left) continue;
        if((j<-1 || j>1) && (y>=margins::bottom || y+192<=margins::top)) continue;
        auto& bin=writing.bins[(j+2)*5+k+2];
        if(bin.packets.size()>=2048) continue;
        Vertex clipped[10]{};
        for(int i=0;i<count;i++){
            clipped[i]=src[i];
            auto& a=clipped[i].Position;
            a[0]=s32(s64(a[0])-s64(x)*a[3]/128);
            a[1]=s32(s64(a[1])+s64(y)*a[3]/96);
        }
        int nverts=ClipPolygon<true>(gpu,clipped,count,0);
        if(nverts<3) continue;
        bin.x=x; bin.y=y;
        auto& packet=bin.packets.emplace_back();
        auto* poly=&packet.p;
        poly->NumVertices=nverts;
        for(int i=0;i<nverts;i++){
            auto* vtx=poly->Vertices[i]=&packet.v[i];
            *vtx=clipped[i];
            auto& a=vtx->Position;
            int w=a[3], shift=w>65535;
            if(w<=0){ nverts=0; break; }
            vtx->FinalPosition[0]=((a[0]+w)>>shift)*128u/(w>>shift);
            vtx->FinalPosition[1]=((w-a[1])>>shift)*96u/(w>>shift);
#ifdef _WIN32
            if(margins::quality.enabled()) {
                vtx->HiresPosition[0]=int(s64(a[0]+w)*2048/w);
                vtx->HiresPosition[1]=int(s64(w-a[1])*1536/w);
            }
#endif
            for(int c=0;c<3;c++){
                auto value=vtx->Color[c]>>12;
                vtx->FinalColor[c]=value ? value*16+15 : 0;
            }
        }
        if(!nverts){ bin.packets.pop_back(); continue; }
        #include "margin_setup.inc"
        if(ybot<=ytop || poly->Degenerate) bin.packets.pop_back();
    }
}
#ifdef _WIN32
#include "desktop/detail_raster.inc"
#endif
static void render(GPU& gpu){
#ifdef _WIN32
    detailFrame(gpu);
#endif
    using namespace margins;
    samples.clear();
    replacementCenter=false;
    if(!active || (gpu.GPU3D.RenderClearAttr1&0x1f0000) || (gpu.GPU3D.RenderDispCnt&0x4000)) return;
    Timer timer{raster};
    static std::unique_ptr<SoftRenderer> soft;
    auto renderer=[&]() -> SoftRenderer& {
        if(!soft){
            soft=std::make_unique<SoftRenderer>();
            soft->SetThreaded(false,gpu);
            soft->Reset(gpu);
        }
        return *soft;
    };
    // Never edit the native display list. Only the expanded world needs
    // another center tile during the vine release delay. Use the native sort
    // order so that foreground models still occlude each other correctly.
    if(returningVine) {
        Polygon* world[2048];
        unsigned count=0;
        const auto& engine=gpu.GPU3D;
        for(unsigned i=0;i<engine.RenderNumPolygons;++i) {
            auto* p=engine.RenderPolygonRAM[i];
            if(!returnedRopeMaterial(p->Attr,p->TexParam)) world[count++]=p;
        }
        if(count<engine.RenderNumPolygons) {
            replacementCenter=true;
            if(count) {
                renderer().RenderTile(gpu,world,count);
                ++tiles;
                polys+=count;
                for(int y=0;y<192;++y) {
                    auto row=soft->GetLine(y);
                    for(int x=0;x<256;++x) if(row[x]&0x1f000000)
                        samples.push_back({x,y,row[x]});
                }
            }
        }
    }
    for(auto& bin:display.bins){
        if(bin.packets.empty()) continue;
        Polygon* list[2048];
        int n=0,lo=192,hi=0;
        for(auto& packet:bin.packets){
            Polygon& p=packet.p;
            // Decide visibility when displaying both tiles. The state at
            // geometry submission can be a tick behind the centre tile.
            if(returnedRopeMaterial(p.Attr,p.TexParam)) continue;
            for(int i=0;i<p.NumVertices;i++) p.Vertices[i]=packet.v+i;
            lo=std::min(lo,int(p.YTop)); hi=std::max(hi,int(p.YBottom));
            list[n++]=&p;
        }
        if(!n) continue;
        std::stable_sort(list,list+n,[](auto a,auto b){
            if(manualSort && a->Translucent && b->Translucent) return false;
            return a->SortKey<b->SortKey;
        });
#ifdef _WIN32
        if(quality.current) detailTile(gpu,list,n,256,bin.x,bin.y,false);
#endif
        renderer().RenderTileRows(gpu,list,n,lo,hi);
        tiles++; polys+=n;
        // Each tile owns a disjoint half-open rectangle. Keep the
        // central LCD intact except its outermost line of clipped edges.
        const int x0=inset(bin.x,strideX), x1=256-inset(-bin.x,strideX);
        const int y0=inset(bin.y,strideY), y1=192-inset(-bin.y,strideY);
        for(int y=std::max(lo,y0);y<std::min(hi,y1);y++){
            auto row=soft->GetLine(y);
            for(int x=x0;x<x1;x++) if(row[x]&0x1f000000) {
                const int sx=bin.x+x, sy=bin.y+y;
                if(unsigned(sx)<256 && unsigned(sy)<192) {
                    if(replacementCenter || (row[x]&0x1f000000)!=0x1f000000) continue;
                }
                samples.push_back({sx,sy,row[x]});
            }
        }
    }
}
}
