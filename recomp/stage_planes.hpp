#pragma once
#include <cstdint>

// What a display needs to place each part of a stage at its own fraction of a
// DS texel. The guest keeps positions in 1/256 texel. A whole-texel picture
// has to drop that, so a scrolling stage alternates between short and long
// steps. Nothing here is estimated: every offset is the simulated position.
struct StagePlanes {
    enum : uint32_t { Sky=1, Actor=2, Hud=4 };   // in the top byte of `world`
    const uint32_t* world;      // the stage, with what is behind actors and HUD
    int width, height;
    float camera[2];            // texels the stage and its sprites move left and up
    float actor[2];             // texels the 3D plane moves right and down
    float skyTop, waterRow;
    struct Layer { int y, rows, width; bool fade; float offset; const uint8_t* texels; };
    const Layer* layers;        // separated backdrop, none when it has one picture
    int layerCount;
    const uint8_t* order;       // 512 rows of up to 8 layers, front first, one-based
    const uint32_t* colors;     // 256 above the water, then 256 below it
};
const StagePlanes* android_stage_planes();
