// Included in GPU2D after the Rescreened compositor. Reuse its priorities,
// windows and colour math. A late write (HUD, pause, cursor) owns the full texel.
namespace {
struct DetailOutput {
    const uint32_t* native;
    int width,height,s;
    std::vector<uint32_t> image;

    void prepare(const uint32_t* pixels,int w,int h,int scale) {
        native=pixels; width=w; height=h; s=scale;
        image.resize(w*h*s*s);
        for(int y=0;y<h;y++) {
            auto* row=image.data()+y*w*s*s;
            for(int x=0;x<w;x++) std::fill_n(row+x*s,s,pixels[y*w+x]);
            for(int i=1;i<s;i++) std::copy_n(row,w*s,row+i*w*s);
        }
    }

    void stage(const WorldFrame& world,const margins::DetailTile& tile) {
        const int dx=world.projectionX+tile.x,dy=world.projectionY+tile.y;
        const auto& unit=world.detailUnit;
        const uint8_t priority=unit.bgcnt[0]&3;
        for(int y=std::max(tile.top,-dy);y<std::min(tile.bottom,height-dy);y++) {
            for(int x=std::max(tile.left,-dx);x<std::min(tile.right,width-dx);x++) {
                const int at=(y+dy)*width+x+dx;
                const auto& under=world.underlay[at];
                if(native[at]!=under.composite || priority>(under.layer>>5) ||
                   (priority==(under.layer>>5) && (under.layer&16))) continue;
                Pixel base{world_rgb6(under.base),uint8_t(under.layer&31)};
                for(int i=0;i<s;i++) {
                    auto* dst=image.data()+((y+dy)*s+i)*width*s+(x+dx)*s;
                    auto* src=tile.rgba.data()+(y*s+i)*tile.width*s+x*s;
                    for(int j=0;j<s;j++) {
                        const auto c=src[j];
                        uint8_t a=(c>>24)&31;
                        if((tile.x || tile.y) && unsigned(x+tile.x)<256 && unsigned(y+tile.y)<192 && a!=31)
                            continue;
                        if((world.cartRide || viewportStage==5) &&
                           margins::visibleCart.spill(x+tile.x,y+tile.y,c)) continue;
                        Pixel model{c&0x003f3f3fu,1,0,priority,1,true,a};
                        dst[j]=a?to_rgb32(compose(unit,model,base)):under.base;
                    }
                }
            }
        }
    }

    static Pixel layer(const uint32_t* p) {
        auto m=p[1];
        return {p[0],uint8_t(m&63),uint8_t(m>>8),uint8_t(m>>16),uint8_t(m>>24),true};
    }
    void panorama(const PcRasterLayers& layers,const margins::DetailTile& tile,int lcd) {
        const auto* original=width==256?g_fb[g_front][lcd].data():
            g_sonic_panorama_pixels[g_front][lcd].data();
        for(int y=0;y<192;y++) {
            const auto* cfg=layers.scanlines.data()+y*4;
            if((cfg[2]&3)!=unsigned(lcd+1)) continue;
            Unit u{};
            u.bldcnt=cfg[0]; u.eva=cfg[3]; u.evb=cfg[3]>>8; u.evy=cfg[3]>>16;
            const auto priority=uint8_t(cfg[2]>>24);
            const int scroll=(cfg[2]>>8)&511;
            const int strength=std::min(16u,cfg[1]&31u);
            for(int x=0;x<width;x++) {
                const int at=y*width+x;
                const auto flags=layers.top[2*at+1];
                if(native[at]!=original[at] || !(flags&64)) continue;
                const int col=layers.left+x-(scroll>=256?scroll-512:scroll);
                if(unsigned(col)>=unsigned(tile.width)) continue;
                const Pixel front=layer(layers.top.data()+2*at);
                const Pixel back=layer(layers.below.data()+2*at);
                auto above=[&](const Pixel& p){ return priority<p.priority ||
                    (priority==p.priority && p.order>1); };
                if(!above(back) && !above(front)) continue;
                for(int i=0;i<s;i++) {
                    auto* dst=image.data()+(y*s+i)*width*s+x*s;
                    auto* src=tile.rgba.data()+(y*s+i)*tile.width*s+col*s;
                    for(int j=0;j<s;j++) {
                        auto top=front,below=back;
                        const auto c=src[j];
                        const uint8_t a=(c>>24)&31;
                        if(a) {
                            Pixel model{c&0x003f3f3fu,1,0,priority,1,true,a};
                            if(above(front)) { below=front; top=model; }
                            else below=model;
                        }
                        auto rgb=compose(u,top,below,flags&128);
                        if((cfg[1]>>14)==1) rgb=brighten(rgb,strength,0u);
                        if((cfg[1]>>14)==2) rgb=darken(rgb,strength,15u);
                        dst[j]=to_rgb32(rgb);
                    }
                }
            }
        }
    }
};
}

int rush_detail_frame(const uint32_t*& pixels,int width,int height,bool expanded,int lcd) {
    const auto& frame=margins::quality.frames[g_front];
    if(!frame || frame->tiles.empty() || frame->scale!=margins::quality.scale ||
       frame->samples!=margins::quality.samples) return 1;
    static DetailOutput output;
    if(expanded) {
        const auto& world=worlds[g_front];
        if(world.width!=width || world.height!=height || world.underlay.empty() ||
           world.openingAlpha || frame->wide || frame->tiles.front().width!=256) return 1;
        output.prepare(pixels,width,height,frame->scale);
        for(const auto& tile:frame->tiles) output.stage(world,tile);
    } else {
        if(!frame->wide || height!=192 || unsigned(lcd)>1) return 1;
        const auto& layers=width==256?g_pc_layers[g_front]:g_pc_wide_layers[g_front];
        if(width!=layers.width || frame->tiles.front().width!=layers.raster_width ||
           width>layers.raster_width) return 1;
        output.prepare(pixels,width,height,frame->scale);
        output.panorama(layers,frame->tiles.front(),lcd);
    }
    pixels=output.image.data();
    return frame->scale;
}
