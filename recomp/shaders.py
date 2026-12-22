"""Build native-resolution GLES compute programs from the pinned melonDS source in WSL."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import os, re, subprocess as sp, shutil

root = Path("build/recomp").resolve()
vendor = root / "host/nds/runner/vendor/melonds"
out = root / "shaders"
out.mkdir(exist_ok=True)
os.chdir(out)
cross = shutil.which("spirv-cross") or root / "cross/usr/bin/spirv-cross"
src = (vendor / "GPU3D_Compute.cpp").read_text()
header = (vendor / "GPU3D_Compute_shaders.h").read_text()
header = header.replace("layout (binding = 0, rgba16ui) uniform readonly uimageBuffer SetupIndices;",
    "layout(std430,binding=3) readonly buffer SetupIndexBlock { uvec2 pairs[]; };")
header = header.replace("uvec4 setup = imageLoad(SetupIndices, int(gl_GlobalInvocationID.x));",
    "uvec2 v=pairs[gl_GlobalInvocationID.x]; uvec4 setup=uvec4(v.x&65535u,v.x>>16,v.y&65535u,v.y>>16);")
# Write the native packed plane straight into the mapped transfer buffer.
header = header.replace("layout (binding = 1, rgba8ui) writeonly uniform uimage2D LowResFB;",
    "layout(std430,binding=4) writeonly buffer NativeOutput { uint pixels[]; };")
header = header.replace("imageStore(LowResFB, lowresCoordinate, color8);",
    "pixels[lowresCoordinate.y*NativeWidth+lowresCoordinate.x] = color8.x | (color8.y<<8) | (color8.z<<16) | (color8.w<<24);")
# Use signed fixed-point texel addresses and DS repeat/mirror semantics.
header = re.sub(r"vec2 uvf = vec2\(ivec2\(u, v\)\).*?uvec4 texcolor = texture\(.*?;", """
    int layerAndWrap = int(polygon.TextureLayer);
    ivec2 dims = textureSize(CurrentTexture, 0).xy;
    ivec2 coord = (ivec2(u,v) << 16) >> 20;
    for (int axis=0;axis<2;++axis) {
        int size=dims[axis];
        int at=coord[axis];
        if ((layerAndWrap & (1<<axis))==0) coord[axis]=clamp(at,0,size-1);
        else if ((layerAndWrap & (4<<axis))!=0 && (at & size)!=0)
            coord[axis]=size-1-(at & (size-1));
        else coord[axis]=at & (size-1);
    }
    uvec4 texcolor=texelFetch(CurrentTexture,ivec3(coord,layerAndWrap>>4),0);
""",header,flags=re.S)
assert "layerAndWrap" in header
header = header.replace("(spanL.Increment > 0x40000 ? xl : y)", "y")
header = header.replace("(spanR.Increment > 0x40000 ? xr : y)", "y")
header = header.replace("int xr = CalculateX(dxr, spanR);", """int xr = CalculateX(dxr, spanR);
    if (spanR.Increment == 0) {
        xr = spanR.X0;
        if ((spanL.Increment != 0 || xl != xr) && xr != 0) --xr;
    }
    bool reversed = xl>xr;""")
header = header.replace("bool fillAllEdges = polyalpha < 31 || (DispCnt & (3U<<4)) != 0U;", """bool fillAllEdges = isWireframe || (polyalpha < 31u && (DispCnt & 8u)!=0u) || (DispCnt & 48u)!=0u;
    bool flatBottom=y==polygon.YBot-1 && spanL.X1!=spanR.X1;
    if ((flatBottom && spanL.Increment>0x40000) ||
        (!reversed && spanL.Increment==spanR.Increment && xl+edgeLenL==xr+1))
        xspan.Flags |= XSpanSetup_FillLeft;
    if (flatBottom && spanR.Increment>0x40000) xspan.Flags |= XSpanSetup_FillRight;""")
header = re.sub(r"int InterpolateAttrLinear\(.*?\n\}", """int InterpolateAttrLinear(int a,int b,int i,int unusedRecip,int span) {
    if(span==0 || a==b) return a;
    return a<b ? a+((b-a)*i)/span : b+((a-b)*(span-i))/span;
}""",header,flags=re.S)
# Thin, reversed and degenerate spans can extend beyond vertex bounds.
header = re.sub(r"    int polygonHeight = polygon.YBot - polygon.YTop;.*?return true;\n}", """    for(int y=max(topLeft.y,polygon.YTop); y<=min(botRight.y,polygon.YBot-1); ++y) {
        int index=polygon.FirstXSpan+y-polygon.YTop;
        if(XSpanSetups[index].X0<=botRight.x && XSpanSetups[index].X1>topLeft.x)
            return true;
    }
    return false;
}""", header, count=1, flags=re.S)
# A swapped edge already carries the opposite Z and W after the span swap.
header = header.replace("EdgeParams_YMajor(true, dxl, spanR, edgeLenR, xspan.EdgeCovR);", """
    EdgeParams_YMajor(true, dxl, spanR, edgeLenR, xspan.EdgeCovR);
    if(spanL.Increment==0) xspan.EdgeCovL=0;
    if(spanR.Increment==0) xspan.EdgeCovR=0;
    if(spanL.Increment>0x40000) {
        EdgeParams_XMajor(true,dxr,spanL,edgeLenL,xspan.EdgeCovL);
        edgeLenL=1;
    }
    if(spanR.Increment>0x40000) {
        EdgeParams_XMajor(false,dxl,spanR,edgeLenR,xspan.EdgeCovR);
        edgeLenR=1;
    }""")
# X-major coverage advances only after an opaque fragment passes depth.
# Record those fragments in parallel, then count earlier successes at resolve.
header = header.replace("int CovLInitial, CovRInitial;", "int CovLInitial, CovRInitial; uint passed[8];")
header = header.replace("XSpanSetups[gl_GlobalInvocationID.x] = xspan;",
    "for(int j=0;j<8;++j) xspan.passed[j]=0u; XSpanSetups[gl_GlobalInvocationID.x] = xspan;")
header = header.replace("    ResultBuffer +", "    XSpanSetupBuffer + ResultBuffer +")
header = header.replace("void ProcessCoarseMask(", "uint owner=0u;\nvoid ProcessCoarseMask(")
header = header.replace("srcAttr |= tileAttr;", """srcAttr |= tileAttr;
    int spanId=Polygons[polygonIdx].FirstXSpan + int(gl_GlobalInvocationID.y)-Polygons[polygonIdx].YTop;
    if ((tileAttr & 3u)!=0u)
        atomicOr(XSpanSetups[spanId].passed[gl_GlobalInvocationID.x/32u],1u<<(gl_GlobalInvocationID.x%32u));
    if(!writeSecondLayer) owner=uint(spanId)+1u;""")
header = header.replace("ResultValue[ResultColorStart+resultOffset] = color.x;",
    "ResultValue[6*FramebufferStride+resultOffset]=owner; ResultValue[ResultColorStart+resultOffset] = color.x;")
header = header.replace("#ifdef EdgeMarking\n    if ((attr.x", """#ifdef AntiAliasing
    if((attr.x & 3u)!=0u && TileHasPolygons(pixel)) {
        uint id=ResultValue[6*FramebufferStride+resultOffset];
        if(id!=0u) {
            XSpanSetup sp=XSpanSetups[id-1u];
            bool left=(attr.x&1u)!=0u;
            int ec=left?sp.EdgeCovL:sp.EdgeCovR;
            if(ec<0) {
                int first=max(0,left?sp.X0:max(sp.InsideStart,sp.InsideEnd));
                int count=0;
                for(int j=first;j<pixel.x;++j)
                    count+=int((sp.passed[j/32]>>(j%32))&1u);
                int c=min(31,((left?sp.CovLInitial:sp.CovRInitial)+count*(ec&1023))>>5);
                attr.x=(attr.x&~0x1f00u) | (uint(left?c:31-c)<<8);
            }
        }
    }
#endif
#ifdef EdgeMarking
    if ((attr.x""")
# Front faces win depth ties against opaque back faces.
header = header.replace("uint srcAttr = (polygonAttr & 0x3F008000U);",
    "uint srcAttr = (polygonAttr & 0x3F008000U) | ((polygonAttr >> 27u) & 16u);")
for depth, attr in (("dstDepth","dstattr"),("depth.x","attr.x"),("depth.y","attr.y")):
    header = header.replace(f": tileDepth < {depth}", f": (tileDepth < {depth} || "
        f"(tileDepth == {depth} && (polygonAttr & 0x80000000u)==0u && ({attr} & 0x00400010u)==16u))")
# Horizontal edges retain full coverage and participate in second-layer blending.
for name in ("srcAttr", "dstattr", "attr.x"):
    header = header.replace(name+" & 0x3U)",name+" & 0xFU)")
header = header.replace("srcAttr |= tileAttr;", """srcAttr |= tileAttr;
    if ((tileAttr & 15u)!=0u && (tileAttr & 3u)==0u) srcAttr |= 31u<<8;""")
Path("shader.h").write_text(header)
variants = re.findall(r"CompileShader\([^,]+, ComputeRendererShaders::(\w+), \{(.*?)\}\);",src)
assert len(variants)==33
preamble = """#version 430 core
#define ScreenWidth 256
#define ScreenHeight 192
#define RasterWidth 256
#define RasterHeight 192
#define NativeWidth 256
#define MaxWorkTiles 12288
"""
program = '#include <fstream>\n#include "shader.h"\nusing namespace melonDS::ComputeRendererShaders;\nint main(){\n'
for i,(name,defs) in enumerate(variants):
    defines = ''.join('#define '+key+'\n' for key in re.findall(r'"(\w+)"',defs))
    program += f'std::ofstream("{i}.comp") << R"({preamble}{defines})" << Common << {name};\n'
Path("dump.cpp").write_text(program+'}\n')
sp.run(["g++","dump.cpp","-o","dump"],check=True)
sp.run(["./dump"],check=True)

def convert(i):
    sp.run(["glslangValidator","-G","--auto-map-locations",f"{i}.comp","-o",f"{i}.spv"],check=True)
    code = sp.check_output([cross,f"{i}.spv","--es","--version","310"],text=True)
    code = re.sub(r"layout\(location = \d+, binding =", "layout(binding =", code)
    Path(f"{i}.es.comp").write_text(code)
    sp.run(["glslangValidator",f"{i}.es.comp"],check=True)
    return 'R"GLSL('+code+')GLSL",\n'

with ThreadPoolExecutor(6) as pool:
    Path("android_shaders.inc").write_text("".join(pool.map(convert,range(33))))
