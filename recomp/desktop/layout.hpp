#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace desktop {
// Keep the aperture locked to the game's texels when the window changes size.
struct Layout {
    int cols,rows,w,h,cw,ch;
    float scale,cell;
    Layout(int cols,int rows,int w,int h,bool menu):cols(cols),rows(rows),w(w),h(h) {
        scale=std::min(float(w)/cols,float(h)/rows);
        cw=int(cols*scale+.5f);
        ch=int(rows*scale+.5f);
        // The opening rounds twice, first to world columns and then to
        // the eased height. Allow up to one texel of accumulated error.
        // The 192-row intro rounds to even columns. The 288-row root
        // menu scales that same width by 3/2, including its rounding error.
        const bool openingGrid=menu && (rows==192 || rows==288);
        const float tolerance=openingGrid ? rows/128.f : menu ? .5f : 1.f;
        if(std::abs(cols-float(w)*rows/h)<=tolerance) { cw=w; ch=h; }
        cell=menu && scale<3.75f?2.f:1.f;
    }
    int x() const {return (w-cw)/2;}
    int y() const {return (h-ch)/2;}
    std::array<float,8> uniforms(int mode,int detail=1) const {
        return {float(cols),float(rows),mode==1?scale*cell:float(mode),mode==1?cell:0.f,float(h),float(detail)};
    }
};
}
