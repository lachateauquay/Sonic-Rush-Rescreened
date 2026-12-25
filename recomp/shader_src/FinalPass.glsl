/*
    Copyright 2016-2024 melonDS team

    This file is part of melonDS.

    melonDS is free software: you can redistribute it and/or modify it under
    the terms of the GNU General Public License as published by the Free
    Software Foundation, either version 3 of the License, or (at your option)
    any later version.

    melonDS is distributed in the hope that it will be useful, but WITHOUT ANY
    WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
    FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.

    You should have received a copy of the GNU General Public License along
    with melonDS. If not, see http://www.gnu.org/licenses/.
*/


const uint XSpanSetup_Linear = 1U << 0;
const uint XSpanSetup_FillInside = 1U << 1;
const uint XSpanSetup_FillLeft = 1U << 2;
const uint XSpanSetup_FillRight = 1U << 3;

struct XSpanSetup
{
    int X0, X1;

    int InsideStart, InsideEnd, EdgeCovL, EdgeCovR;

    int XRecip;

    uint Flags;

    int Z0, Z1, W0, W1;
    int ColorR0, ColorG0, ColorB0;
    int ColorR1, ColorG1, ColorB1;
    int TexcoordU0, TexcoordV0;
    int TexcoordU1, TexcoordV1;

    int CovLInitial, CovRInitial; uint passed[8];
};

#if defined(Rasterise)
int CalcYFactorX(XSpanSetup span, int x)
{
    x -= span.X0;

    if (span.X0 != span.X1)
    {
        uint numerator = uint(x) * uint(span.W0);
        uint numHi = numerator >> (32U-YFactorShift);
        uint numLo = numerator << YFactorShift;

        uint den = numerator + uint(span.X1 - span.X0 - x) * uint(span.W1);

        if (den == 0U)
            return 0;

#ifdef CompactWideTiles
        // The perspective factor normally fits in 0..256. Estimate it
        // cheaply, then verify the quotient against the original integer
        // numerator. Unexpected values use the full software division.
        if (numerator <= den)
        {
            uint estimate = uint(float(numerator) / float(den) * float(1U << YFactorShift) + 0.5);
            uint hi, lo;
            umulExtended(estimate, den, hi, lo);
            bool overshoot = hi > numHi || (hi == numHi && lo > numLo);
            uint borrow;
            lo = usubBorrow(lo, overshoot ? den : 0U, borrow);
            hi -= borrow;
            estimate -= uint(overshoot);

            uint remLo = usubBorrow(numLo, lo, borrow);
            uint remHi = numHi - hi - borrow;
            if (remHi == 0U && remLo < den)
                return int(estimate);
        }
#endif
        return int(Div64_32_32(numHi, numLo, den));
    }
    else
    {
        return 0;
    }
}
#endif

layout (std430, binding = 1) buffer XSpanSetupsBuffer
{
    XSpanSetup XSpanSetups[];
};


layout (std430, binding = 5) buffer ResultBuffer
{
    uint ResultValue[];
};

const uint ResultColorStart = 0;
const uint ResultDepthStart = ResultColorStart+ScreenWidth*ScreenHeight*2;
const uint ResultAttrStart = ResultDepthStart+ScreenWidth*ScreenHeight*2;


layout (std430, binding = 6) buffer BinResultBuffer
{
    uvec4 VariantWorkCount[MaxVariants];
    uvec4 RasterDispatch[MaxVariants];
    uint SortedWorkOffset[MaxVariants];

    uvec4 SortWorkWorkCount;

    uint BinningMaskAndOffset[];
    //uint BinnedMaskCoarse[TilesPerLine*TileLines*CoarseBinStride];
    //uint BinnedMask[TilesPerLine*TileLines*BinStride];
    //uint WorkOffsets[TilesPerLine*TileLines*BinStride];
};

const int BinningCoarseMaskStart = 0;
const int BinningMaskStart = BinningCoarseMaskStart+TilesPerLine*TileLines*CoarseBinStride;
const int BinningWorkOffsetsStart = BinningMaskStart+TilesPerLine*TileLines*BinStride;



layout (local_size_x = 32) in;

layout (binding = 0, rgba8) writeonly uniform image2D FinalFB;
layout(std430,binding=4) writeonly buffer NativeOutput { uint pixels[]; };

uint BlendFog(uint color, uint depth)
{
    uint densityid = 0, densityfrac = 0;

    if (depth >= FogOffset)
    {
        depth -= FogOffset;
        depth = (depth >> 2) << FogShift;

        densityid = depth >> 17;
        if (densityid >= 32)
        {
            densityid = 32;
            densityfrac = 0;
        }
        else
        {
            densityfrac = depth & 0x1FFFFU;
        }
    }

    uint density =
        ((ToonTable[densityid].g * (0x20000U-densityfrac)) +
         (ToonTable[densityid+1].g * densityfrac)) >> 17;
    density = min(density, 128U);

    uint colorRB = color & 0x3F003FU;
    uint colorGA = (color >> 8) & 0x3F003FU;

    uint fogRB = FogColor & 0x3F003FU;
    uint fogGA = (FogColor >> 8) & 0x1F003FU;

    uint finalColorRB = ((fogRB * density) + (colorRB * (128-density))) >> 7;
    uint finalColorGA = ((fogGA * density) + (colorGA * (128-density))) >> 7;

    finalColorRB &= 0x3F003FU;
    finalColorGA &= 0x1F003FU;

    return (DispCnt & (1U<<6)) != 0
        ? (bitfieldInsert(color, finalColorGA >> 16, 24, 8))
        : (finalColorRB | (finalColorGA << 8));
}

bool TileHasPolygons(ivec2 pixel)
{
#ifdef CompactWideTiles
    ivec2 tile = pixel / TileSize;
    int mask = BinningCoarseMaskStart + (tile.x + tile.y * TilesPerLine) * CoarseBinStride;
    return (BinningMaskAndOffset[mask] | BinningMaskAndOffset[mask + 1]) != 0U;
#else
    return true;
#endif
}

void main()
{
    int srcX = int(gl_GlobalInvocationID.x);
    if (srcX >= RasterWidth || gl_GlobalInvocationID.y >= RasterHeight)
        return;
    int resultOffset = int(srcX) + int(gl_GlobalInvocationID.y) * ScreenWidth;

    // Depth blending leaves empty tiles untouched. Reconstruct their exact
    // clear values here, including the clear polygon ID and fog attributes.
    ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
    uvec2 color = uvec2(ClearColor, 0U);
    uvec2 depth = uvec2(ClearDepth, 0U);
    uvec2 attr = uvec2(ClearAttr, 0U);
    if (TileHasPolygons(pixel))
    {
        color = uvec2(ResultValue[resultOffset+ResultColorStart], ResultValue[resultOffset+FramebufferStride+ResultColorStart]);
        depth = uvec2(ResultValue[resultOffset+ResultDepthStart], ResultValue[resultOffset+FramebufferStride+ResultDepthStart]);
        attr = uvec2(ResultValue[resultOffset+ResultAttrStart], ResultValue[resultOffset+FramebufferStride+ResultAttrStart]);
    }

#ifdef AntiAliasing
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
    if ((attr.x & 0xFU) != 0U)
    {
        uvec4 otherAttr = uvec4(ClearAttr);
        uvec4 otherDepth = uvec4(ClearDepth);

        if (srcX > 0U && (pixel.x % TileSize != 0 || TileHasPolygons(pixel + ivec2(-1, 0))))
        {
            otherAttr.x = ResultValue[resultOffset-1+ResultAttrStart];
            otherDepth.x = ResultValue[resultOffset-1+ResultDepthStart];
        }
        if (srcX < RasterWidth-1 && (pixel.x % TileSize != TileSize - 1 || TileHasPolygons(pixel + ivec2(1, 0))))
        {
            otherAttr.y = ResultValue[resultOffset+1+ResultAttrStart];
            otherDepth.y = ResultValue[resultOffset+1+ResultDepthStart];
        }
        if (gl_GlobalInvocationID.y > 0U && (pixel.y % TileSize != 0 || TileHasPolygons(pixel + ivec2(0, -1))))
        {
            otherAttr.z = ResultValue[resultOffset-ScreenWidth+ResultAttrStart];
            otherDepth.z = ResultValue[resultOffset-ScreenWidth+ResultDepthStart];
        }
        if (gl_GlobalInvocationID.y < RasterHeight-1 && (pixel.y % TileSize != TileSize - 1 || TileHasPolygons(pixel + ivec2(0, 1))))
        {
            otherAttr.w = ResultValue[resultOffset+ScreenWidth+ResultAttrStart];
            otherDepth.w = ResultValue[resultOffset+ScreenWidth+ResultDepthStart];
        }

        uint polyId = bitfieldExtract(attr.x, 24, 6);
        uvec4 otherPolyId = bitfieldExtract(otherAttr, 24, 6);

        bvec4 polyIdMismatch = notEqual(uvec4(polyId), otherPolyId);
        bvec4 nearer = lessThan(uvec4(depth.x), otherDepth);

        if ((polyIdMismatch.x && nearer.x)
            || (polyIdMismatch.y && nearer.y)
            || (polyIdMismatch.z && nearer.z)
            || (polyIdMismatch.w && nearer.w))
        {
            color.x = ToonTable[polyId >> 3].b | (color.x & 0xFF000000U);
            attr.x = (attr.x & 0xFFFFE0FFU) | 0x00001000U;
        }
    }
#endif

#ifdef Fog
    if ((attr.x & (1U<<15)) != 0U)
    {
        color.x = BlendFog(color.x, depth.x);
    }

    if ((attr.x & 0xFU) != 0 && (attr.y & (1U<<15)) != 0U)
    {
        color.y = BlendFog(color.y, depth.y);
    }
#endif

#ifdef AntiAliasing
    // resolve anti-aliasing
    if ((attr.x & 0xFU) != 0)
    {
        uint coverage = (attr.x >> 8) & 0x1FU;

        if (coverage != 0)
        {
            uint topRB = color.x & 0x3F003FU;
            uint topG = color.x & 0x003F00U;
            uint topA = bitfieldExtract(color.x, 24, 5);

            uint botRB = color.y & 0x3F003FU;
            uint botG = color.y & 0x003F00U;
            uint botA = bitfieldExtract(color.y, 24, 5);

            coverage++;

            if (botA > 0)
            {
                topRB = ((topRB * coverage) + (botRB * (32-coverage))) >> 5;
                topG = ((topG * coverage) + (botG * (32-coverage))) >> 5;

                topRB &= 0x3F003FU;
                topG &= 0x003F00U;
            }

            topA = ((topA * coverage) + (botA * (32-coverage))) >> 5;

            color.x = topRB | topG | (topA << 24);
        }
        else
        {
            color.x = color.y;
        }
    }
#endif

//    if (bitfieldExtract(color.x, 24, 8) != 0U)
//        color.x |= 0x40000000U;
//    else
//        color.x = 0U;

    //if ((gl_GlobalInvocationID.y % 8) == 7 || (gl_GlobalInvocationID.y % 8) == 7)
    //    color.x = 0x1F00001FU | 0x40000000U;

    vec4 result = vec4(bitfieldExtract(color.x, 16, 8), bitfieldExtract(color.x, 8, 8), color.x & 0x3FU, bitfieldExtract(color.x, 24, 8));
    result /= vec4(63.0, 63.0, 63.0, 31.0);
    imageStore(FinalFB, ivec2(gl_GlobalInvocationID.xy), result);

    // Select one raster sample per native pixel, including fractional scales.
    const ivec2 nativeSize = ivec2(NativeWidth, 192);
    const ivec2 rasterSize = ivec2(RasterWidth, RasterHeight);
    ivec2 source = ivec2(gl_GlobalInvocationID.xy);
    ivec2 lowresCoordinate = ((source + 1) * nativeSize - 1) / rasterSize;
    if (source == lowresCoordinate * rasterSize / nativeSize)
    {
        uvec4 color8;
        color8.x = bitfieldExtract(color.x, 0, 8);
        color8.y = bitfieldExtract(color.x, 8, 8);
        color8.z = bitfieldExtract(color.x, 16, 8);
        color8.w = bitfieldExtract(color.x, 24, 8);
        // Preserve the six-bit polygon ID for runner-side adaptive sky
        // repair without another readback surface. Each RGB channel is
        // six-bit, leaving exactly two unused high bits per byte.
        uint polygonId = bitfieldExtract(attr.x, 24, 6);
        color8.x |= (polygonId & 0x03U) << 6;
        color8.y |= ((polygonId >> 2) & 0x03U) << 6;
        color8.z |= ((polygonId >> 4) & 0x03U) << 6;
        pixels[lowresCoordinate.y*NativeWidth+lowresCoordinate.x] = color8.x | (color8.y<<8) | (color8.z<<16) | (color8.w<<24);
    }
}
