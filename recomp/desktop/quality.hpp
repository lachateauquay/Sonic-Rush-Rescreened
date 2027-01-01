#pragma once
#include <cstdint>
#include <memory>
#include <vector>

namespace margins {
// Keep presentation polygons separate from DS capture and guest-visible VRAM.
// A frame can be displayed more than once if the game skips a geometry swap.
struct DetailTile {
    int x,y,width,left,top,right,bottom;
    std::vector<uint32_t> rgba;
};
struct DetailFrame {
    int scale=1,samples=1;
    bool wide=false;
    std::vector<DetailTile> tiles;
};
struct DisplayQuality {
    int scale=1,samples=1;
    bool panorama=false;
    bool enabled() const { return scale>1 || samples>1; }
    std::shared_ptr<DetailFrame> current,frames[2];
    void latch(int index) {
        frames[index]=current;
    }
};
inline DisplayQuality quality;
}

// Resolve only visible 3D samples over the original 2D layers. Returns the
// logical-to-texture ratio so LCD pitch and pointer coordinates stay native.
int rush_detail_frame(const uint32_t*& pixels,int width,int height,bool world,int lcd);
