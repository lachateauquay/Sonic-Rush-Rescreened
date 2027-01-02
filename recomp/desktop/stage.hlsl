// Draws a stage from its planes. See stage_planes.hpp.
Texture2D image : register(t0);
Texture2D world : register(t1);
Texture2D<uint> texels : register(t2);
Texture2D colors : register(t3);
Texture2D<uint> order : register(t4);
cbuffer Display : register(b0) { float2 size; float pitch; float cell; float outputHeight; float3 unused; };
cbuffer Stage : register(b1) {
    float2 camera, actor;
    float skyTop, waterRow, layered, unused2;
    float4 layer[32];   // first row, row in the texture, width (negative: fades in), offset
};
struct Point { float4 pos : SV_Position; float2 uv : TEXCOORD0; };

int3 at(float2 p) { return int3(clamp(floor(p),0,size-1),0); }
uint flags(int3 t) { return uint(world.Load(t).a*255+0.5); }

float3 backdrop(float2 p,float3 flat) {
    int row=int(floor(p.y+skyTop));
    int wet=p.y+camera.y>=waterRow ? 1 : 0;
    float3 sum=0;
    float left=1;
    [loop] for(int n=0;n<8;++n) {
        uint id=order.Load(int3(n,row,0));
        if(!id) break;
        float4 l=layer[id-1];
        float width=abs(l.z);
        float x=p.x+l.w;
        x-=width*floor(x/width);
        uint t=texels.Load(int3(min(int(x),int(width)-1),int(l.y)+row-int(l.x),0));
        if(!t) continue;
        float3 c=colors.Load(int3(t,wet,0)).rgb;
        int depth=row-int(l.x);
        float cover=l.z<0 && depth<16 ? depth/16.0 : 1;
        sum+=left*cover*c;
        left*=1-cover;
        if(left<=0) return sum;
    }
    return sum+left*flat;
}

float4 pixel(Point p) : SV_Target {
    float2 t=p.uv*size;
    float3 rgb;
    int3 here=at(t), body=at(t-actor), ground=at(t+camera);
    [branch] if(flags(here)&4) rgb=image.Load(here).rgb;
    else if(flags(body)&2) rgb=image.Load(body).rgb;
    else {
        rgb=world.Load(ground).rgb;
        [branch] if(flags(ground)&1) {
            if(flags(here)&1) rgb=world.Load(here).rgb;
            if(layered>0) rgb=backdrop(t,rgb);
        }
    }
    if(pitch>0) {
        // Same aperture as display.hlsl.
        float2 phase=6.2831853*(cell>0 ? p.uv*size/cell :
            (float2(p.pos.x,outputHeight-p.pos.y)-0.5)/pitch);
        float2 grid=0.5+0.5*cos(phase);
        rgb*=1-smoothstep(1.5,2.5,pitch)*dot(grid,float2(0.08,0.13));
        rgb*=1+0.055*smoothstep(3,5,pitch)*cos(phase.x-float3(1.0472,3.14159,5.236));
    }
    return float4(rgb,1);
}
