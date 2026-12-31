// Included in border, next to the Rescreened camera's tile renderer.
// Render the sorted polygons again at their subpixel positions. Only these
// scratch copies are scaled. DS scanout, capture and polygon RAM stay native.
static void detailTile(GPU& gpu,Polygon** src,int count,int width,int x,int y,bool center) {
    using namespace margins;
    if(!quality.current || !count) return;
    const int s=quality.scale, samples=quality.samples;
    static std::unique_ptr<SoftRenderer> raster;
    if(!raster) {
        raster=std::make_unique<SoftRenderer>();
        raster->SetThreaded(false,gpu);
        raster->Reset(gpu);
    }
    raster->SetTileSize(width*s,192*s);
    static std::vector<Packet> scratch;
    scratch.resize(count);
    Polygon* list[2048];
    auto& tile=quality.current->tiles.emplace_back();
    tile.x=x; tile.y=y; tile.width=width;
    tile.left=center?0:inset(x,strideX);
    tile.right=center?width:width-inset(-x,strideX);
    tile.top=center?0:inset(y,strideY);
    tile.bottom=center?192:192-inset(-y,strideY);
    // The 4-bit vertex fraction permits several coverage tests per output
    // pixel without a second, even larger depth buffer. Blend transparent
    // edges in premultiplied colour, then return to the DS RGB6/A5 format.
    struct Sum { uint16_t r,g,b,a; };
    static std::vector<Sum> sums;
    tile.rgba.resize(width*s*192*s);
    if(samples>1) sums.assign(tile.rgba.size(),{});
    static constexpr int offsets[4][4][2]={
        {{0,0}}, {{-4,-4},{4,4}}, {{-5,3},{0,-6},{5,3}},
        {{-6,-2},{2,-6},{6,2},{-2,6}}
    };
    for(int pass=0;pass<samples;pass++) {
        auto offset=offsets[samples-1][pass];
        int n=0,first=192*s,end=0;
        for(int i=0;i<count;i++) {
            const Polygon& source=*src[i];
            if(source.Degenerate || returnedRopeMaterial(source.Attr,source.TexParam)) continue;
            auto& copy=scratch[n];
            auto& p=copy.p;
            p=source;
            p.YTop=192*s;
            p.YBottom=p.XBottom=0;
            for(unsigned j=0;j<p.NumVertices;j++) {
                auto& v=copy.v[j];
                v=*source.Vertices[j];
                p.Vertices[j]=&v;
                for(int k=0;k<2;k++)
                    v.FinalPosition[k]=std::clamp((v.HiresPosition[k]*s+8+offset[k])>>4,0,(k?192:width)*s);
                int px=v.FinalPosition[0],py=v.FinalPosition[1];
                if(py<p.YTop) { p.YTop=py; p.XTop=px; p.VTop=j; }
                if(py>p.YBottom || (py==p.YBottom && px>p.XBottom)) {
                    p.YBottom=py; p.XBottom=px; p.VBottom=j;
                }
            }
            if(p.YTop>=192*s) continue;
            first=std::min(first,p.YTop);
            end=std::max(end,std::max(p.YTop+1,p.YBottom));
            list[n++]=&p;
        }
        if(!n) continue;
        if(gpu.GPU3D.RenderClearAttr1&0x1f0000) { first=0; end=192*s; }
        raster->RenderTileRows(gpu,list,n,first,end);
        for(int row=first;row<end;row++) {
            const auto* line=raster->GetLine(row);
            int base=row*width*s;
            if(samples==1) std::copy_n(line,width*s,tile.rgba.data()+base);
            else for(int col=0;col<width*s;col++) {
                uint32_t c=line[col],a=(c>>24)&31;
                auto& sum=sums[base+col];
                sum.r+=(c&63)*a; sum.g+=((c>>8)&63)*a; sum.b+=((c>>16)&63)*a; sum.a+=a;
            }
        }
    }
    if(samples>1) for(size_t i=0;i<sums.size();i++) {
        const auto& c=sums[i];
        if(!c.a) continue;
        auto average=[&](unsigned v){ return (v+c.a/2)/c.a; };
        tile.rgba[i]=average(c.r)|(average(c.g)<<8)|(average(c.b)<<16)|(((c.a+samples/2)/samples)<<24);
    }
}

static void detailFrame(GPU& gpu) {
    using namespace margins;
    quality.current.reset();
    if(!quality.enabled() || (!active && !quality.panorama) || (gpu.GPU3D.RenderDispCnt&0x4000)) return;
    auto& geo=gpu.GPU3D.DrawingGeometry();
    if(!geo.RenderNumPolygons) return;
    const int width=gpu.GPU3D.GetRenderWidth();
    if(width<256 || width>448) return;
    quality.current=std::make_shared<DetailFrame>();
    quality.current->scale=quality.scale;
    quality.current->samples=quality.samples;
    quality.current->wide=!active;
    detailTile(gpu,geo.RenderPolygonRAM.data(),geo.RenderNumPolygons,width,0,0,true);
}
