    // Water Palace reserves the first two 32x8 OBJ tiles in palette 3.
    // The guest submits eight tiles per LCD and may omit both LCDs in the gap.
    // ZoneFx_Zone2_LoadSprites allocates after the attract-mode labels.
    // Resolve both animators before suppressing any native crest cells.
    unsigned surfaceAttr[2]{}, surfaceStep[2]{};
    bool resolveSurface(const LineJob& job) {
        const auto fx=cell_read<uint32_t>(guest::usaRev0.zoneEffects.address);
        if(fx<0x02000000 || fx>0x023ff6b0) return false;
        for(int e:{0,1}) {
            const auto anim=fx+0x8bc+e*0x48;
            const auto base=cell_read<uint32_t>(0x02072c70+4*e);
            const auto offset=cell_read<uint32_t>(anim+0x34)-base;
            const auto bank=cell_read<uint16_t>(anim+0x44);
            const unsigned stride=32u<<((job.unit[e].dispcnt>>20)&3);
            if(!base || bank>15 || stride>128 || offset%stride || offset>1024*stride-256)
                return false;
            surfaceAttr[e]=(bank<<12)|(offset/stride);
            surfaceStep[e]=128/stride;
        }
        return true;
    }

    bool surfaceTile(int e,unsigned a,unsigned b,unsigned c) const {
        return (a&0xff00)==0x4000 && (b&0xfe00)==0x4000 &&
               (c==surfaceAttr[e] || c==surfaceAttr[e]+surfaceStep[e]);
    }

    void paintWaterSurface(const LineJob& job) {
        const int top=waterRow-4;
        if(top>=height || top+8<=0) return;
        auto& strip=surfaceStrip;
        strip.colors.assign(64*8,0);
        for(int part=0;part<2;++part) {
            alignas(4) uint16_t obj[]={0x4000,0x4000,uint16_t(surfaceAttr[0]+part*surfaceStep[0]),0};
            for(int row=0;row<8;++row) {
                Pixel line[32]{};
                render_obj_line(job.unit[0],0,row,line,32,reinterpret_cast<const uint8_t*>(obj),
                                job.palette[0],*job.vram[0],nullptr,false,-1,0,256,1);
                for(int x=0;x<32;++x) if(line[x].valid)
                    strip.colors[row*64+part*32+x]=0x80000000u|line[x].color;
            }
        }
        unsigned painted=0,native=0;
        for(int x=(dx[0]&63)-64;x<width;x+=64)
            paintDecorationCell(job,strip,x,top,painted,native);
    }

    // The projected OBJ path may use a dry palette even after native
    // scanout has switched underwater. Match the cell against the actual
    // idle artwork before tinting. Never recolour animation or reused VRAM.
    const CachedDecorationCell* dryReference(int x,int y,const StageCell& cell,int& offset) const {
        if(submergedObjects.empty() || y+cell.h<=waterRow) return nullptr;
        for(const auto* p:submergedObjects) {
            const auto& frame=viewportArt().frames[p->frame];
            const int col=x+worldLeft-p->x-frame.x, row=y+worldTop-p->y-frame.y;
            if(col<0 || row<0 || col+cell.w>frame.w || row+cell.h>frame.h) continue;
            if(!p->object && (cell.w!=frame.w || cell.h!=frame.h)) continue;
            offset=row*frame.w+col;
            return &frame;
        }
        return nullptr;
    }
