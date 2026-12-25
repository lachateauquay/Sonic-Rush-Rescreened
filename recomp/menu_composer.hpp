#pragma once

#include <algorithm>
#include <cstdint>

namespace menu {
inline constexpr unsigned characterForeground=0x20;
inline constexpr unsigned relocatedBack=0xfe;

// PlayerSelectMenu submits a native 32x32 square at (8, 76). Match its
// latched OBJ attributes so fades and palette variants keep their identity.
constexpr bool characterBackObj(unsigned attr0,unsigned attr1) {
    return (attr0&0xc3ff)==76 && (attr1&0xc1ff)==0x8008;
}

inline constexpr int mapWorldWidth=648;
inline constexpr int mapWorldRows=240;

struct MapSpan { int begin,end; };

// Intersect a signed span with a map row or the visible canvas.
constexpr MapSpan clipMapSpan(int start,int size,int limit) {
    return {std::clamp(start,0,limit),std::clamp(start+size,0,limit)};
}

// InitBlazeNodes leaves one unused connector at the atlas origin.
constexpr bool unusedMapNode(int x,int y,unsigned sprite) {
    return x==0 && y==0 && sprite==0x16;
}

// Match VideoLayout.mapGrid. Use the closest even width at 240 rows,
// bounded by the HUD's minimum width and the map panorama's limit.
inline int mapGrid(int width,int height) {
    if(width<=0 || height<=0) return 0;
    const auto columns=2*((int64_t(width)*mapWorldRows+height)/(2LL*height));
    return (mapWorldRows<<10) | int(std::clamp<int64_t>(columns,320,448));
}

// Compose the two DS opening portraits on a wider output surface.
void composeOpeningFrame(const uint32_t* src,uint32_t* out,int span);

struct CarouselLayout {
    int width, rows, center, top;
};
CarouselLayout carouselLayout(int width,int menuRows);
void composeCarousel(const uint32_t* art,int pitch,const uint32_t* foreground,const uint32_t* top,
                     CarouselLayout layout,unsigned master,int& fadeStep,uint32_t* out);
} // namespace menu
