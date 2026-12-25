#pragma once

#include <algorithm>
#include <cstdint>
#include <string_view>

namespace special_stage {
struct PromptRect {
    static constexpr int sourceX=8, sourceY=69, sourceWidth=116, sourceHeight=113;
    static constexpr int top=126, height=64;
    static constexpr int width=(height*sourceWidth+sourceHeight/2)/sourceHeight;

    static constexpr int centre(int canvasWidth) {
        return ((canvasWidth-256)/2+126)/2;
    }
    static constexpr int left(int canvasWidth) {
        return centre(canvasWidth)-width/2;
    }
};

// Render the short label on the final DS canvas so the glyphs do not
// pass through the fractional resize used for the original panel.
inline void draw_prompt_label(uint32_t* panel,int pitch) {
    using R=PromptRect;
    const auto blue=panel[10*pitch+8];
    if(((blue>>8)&255)<=((blue>>16)&255)+24) return;

    for(int y=6;y<R::height-6;++y) {
        auto* row=panel+y*pitch;
        std::fill(row+4,row+R::width-4,row[4]);
    }

    struct Glyph { char letter; uint8_t rows[7]; };
    constexpr Glyph font[]={
        {'T',{31,4,4,4,4,4,4}}, {'P',{30,17,17,30,16,16,16}},
        {'A',{14,17,17,31,17,17,17}}, {'o',{0,0,14,17,17,17,14}},
        {'u',{0,0,17,17,17,19,13}}, {'c',{0,0,14,17,16,17,14}},
        {'h',{16,16,22,25,17,17,17}}, {'r',{0,0,22,25,16,16,16}},
        {'e',{0,0,14,17,31,16,14}}, {'s',{0,0,15,16,14,1,30}},
    };
    auto draw=[&](std::string_view text,int y,int offset,uint32_t color) {
        const int left=(R::width-int(text.size()*6-1))/2;
        for(unsigned i=0;i<text.size();++i) for(const auto& glyph:font) {
            if(glyph.letter!=text[i]) continue;
            for(int row=0;row<7;++row) for(int col=0;col<5;++col)
                if(glyph.rows[row]&(16>>col))
                    panel[(y+row+offset)*pitch+left+6*i+col+offset]=color;
        }
    };
    for(int offset:{1,0}) {
        const uint32_t color=offset?0xff06182au:0xffffffffu;
        draw("Touch or",20,offset,color);
        draw("Press A",36,offset,color);
    }
}
}
