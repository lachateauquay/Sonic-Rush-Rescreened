#ifdef SDL_GPU
#ifdef __spirv__
[[vk::combinedImageSampler]]
#endif
Texture2D image : register(t0, space2);
#ifdef __spirv__
[[vk::combinedImageSampler]]
#endif
SamplerState nearest : register(s0, space2);
#define PARAMS register(b0, space3)
#else
Texture2D image : register(t0);
#define PARAMS register(b0)
#endif
cbuffer Display : PARAMS { float2 size; float pitch; float cell; float outputHeight; float detail; };

struct Point { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
Point vertex(uint id : SV_VertexID) {
    Point p;
    p.uv=float2((id<<1)&2,id&2);
    p.pos=float4(p.uv*float2(2,-2)+float2(-1,1),0,1);
    return p;
}

float4 pixel(Point p) : SV_Target {
#ifdef SDL_GPU
    float3 rgb=image.SampleLevel(nearest,p.uv,0).rgb;
#else
    float2 texels=size*detail;
    float3 rgb=image.Load(int3(min(floor(p.uv*texels),texels-1),0)).rgb;
#endif
    if(pitch>0) {
        // Same aperture as Display.java. Fixed pitches count from the lower left.
        float2 phase=6.2831853*(cell>0 ? p.uv*size/cell :
            (float2(p.pos.x,outputHeight-p.pos.y)-0.5)/pitch);
        float2 grid=0.5+0.5*cos(phase);
        rgb*=1-smoothstep(1.5,2.5,pitch)*dot(grid,float2(0.08,0.13));
        rgb*=1+0.055*smoothstep(3,5,pitch)*cos(phase.x-float3(1.0472,3.14159,5.236));
    }
    return float4(rgb,1);
}
