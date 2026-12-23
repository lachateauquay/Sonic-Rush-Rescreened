#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include "layout.hpp"

namespace desktop {
// Left-click-and-drag stylus mapping for Windows special stages.
// The 192-row special canvas centers the native 256x192 DS viewport inside
// wider panoramas, while the half-pipe vanishing point sits at (128, 45).
class SpecialMouse {
    static constexpr int W = 256, H = 192;
    static constexpr int pipeCenterX = 128, pipeCenterY = 45;
    int cols_ = W, rows_ = H, clientW_ = 0, clientH_ = 0;
    int mx_ = 0, my_ = 0;
    int tapX_ = 0, tapY_ = 0;
    int tapFrames_ = 0;
    bool menu_ = false;
    bool enabled_ = false;
    bool intro_ = false;
    bool active_ = false;
    bool released_ = true;
    bool repress_ = false;

    bool mapPoint(int px, int py, bool requireInside, int& dsX, int& dsY) const {
        if (cols_ <= 0 || rows_ <= 0 || clientW_ <= 0 || clientH_ <= 0)
            return false;
        const Layout layout(cols_, rows_, clientW_, clientH_, menu_);
        if (layout.cw <= 0 || layout.ch <= 0)
            return false;
        const int rx = px - layout.x();
        const int ry = py - layout.y();
        if (requireInside && (rx < 0 || rx >= layout.cw || ry < 0 || ry >= layout.ch))
            return false;
        const int lx = int(std::floor((double(rx) + 0.5) * cols_ / layout.cw));
        const int ly = std::clamp(int(std::floor((double(ry) + 0.5) * rows_ / layout.ch)), 0, H - 1);
        const int left = (cols_ - W) / 2;
        if (intro_) {
            // In the composed intro the prompt is resized from the native
            // touch LCD rectangle (8, 69, 116, 113).
            const int promptLeft = (left + 126) / 2 - 36;
            const int x = lx - promptLeft, y = ly - 126;
            if (requireInside && (x < 0 || x >= 72 || y < 0 || y >= 65))
                return false;
            dsX = 8 + std::clamp(x, 0, 71) * 116 / 72;
            dsY = 69 + std::clamp(y, 0, 64) * 113 / 65;
            return true;
        }
        const int rawX = lx - left;
        if (rawX >= 0 && rawX < W) {
            dsX = rawX;
            dsY = ly;
            return true;
        }
        if (ly <= pipeCenterY) {
            dsX = std::clamp(rawX, 0, W - 1);
            dsY = ly;
            return true;
        }
        // Preserve the cursor's true 2D angle around the pipe center when
        // steering into the widescreen track margins or past the window edge.
        const int boundX = rawX < 0 ? 0 : W - 1;
        const double scale = double(boundX - pipeCenterX) / double(rawX - pipeCenterX);
        dsX = boundX;
        dsY = std::clamp(int(std::lround(pipeCenterY + scale * (ly - pipeCenterY))),
                         pipeCenterY, H - 1);
        return true;
    }

public:
    void cancel() {
        active_ = false;
        released_ = true;
        repress_ = false;
        tapFrames_ = 0;
    }

    bool holding() const { return active_ && !released_; }

    void resizeClient(int clientW, int clientH) {
        clientW_ = clientW;
        clientH_ = clientH;
    }

    void setView(bool enabled, bool intro, int cols, int rows, int clientW, int clientH, bool menu) {
        enabled_ = enabled;
        intro_ = intro;
        cols_ = cols;
        rows_ = rows;
        clientW_ = clientW;
        clientH_ = clientH;
        menu_ = menu;
        if (!enabled_)
            cancel();
    }

    bool onDown(int x, int y) {
        if (!enabled_)
            return false;
        int dx = 0, dy = 0;
        if (!mapPoint(x, y, true, dx, dy))
            return false;
        repress_ = active_;
        active_ = true;
        released_ = false;
        tapFrames_ = 3;
        mx_ = tapX_ = x;
        my_ = tapY_ = y;
        return true;
    }

    void onMove(int x, int y) {
        if (holding()) {
            mx_ = x;
            my_ = y;
        }
    }

    bool onUp(int x, int y) {
        const bool wasHolding = holding();
        if (wasHolding) {
            mx_ = x;
            my_ = y;
        }
        released_ = true;
        if (tapFrames_ == 0 && !repress_)
            active_ = false;
        return wasHolding;
    }

    unsigned poll(unsigned keys) {
        if (!enabled_) {
            cancel();
            return keys;
        }
        if (keys & (1u << 28))
            return keys;
        if (!active_)
            return keys;
        if (repress_) {
            repress_ = false;
            return keys & 4095u;
        }
        if (!released_) {
            tapX_ = mx_;
            tapY_ = my_;
        }
        int dsX = 0, dsY = 0;
        if (!mapPoint(tapX_, tapY_, false, dsX, dsY)) {
            cancel();
            return keys;
        }
        if (tapFrames_ > 0)
            --tapFrames_;
        if (released_ && tapFrames_ == 0)
            active_ = false;
        return (keys & 4095u) | (1u << 28) | (unsigned(dsX) << 12) | (unsigned(dsY) << 20);
    }
};
}
