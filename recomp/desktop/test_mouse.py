"""Verify Windows special-stage mouse coordinate mapping and drag lifecycle."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class DesktopSpecialMouseTest(unittest.TestCase):
    def test_special_mouse_mapping_and_lifecycle(self):
        code = r"""
#include <cassert>
#include <cmath>
#include "mouse.hpp"

namespace {
double pipeRatio(int x, int y) {
    const double dx = double(x - 128);
    const double dy = double(y - 45);
    if (dy <= 0.0)
        return dx > 0.0 ? 1.0 : -1.0;
    const double len = std::hypot(dx, dy);
    return len == 0.0 ? 0.0 : std::clamp(dx / len, -1.0, 1.0);
}

bool withinDeadzone(int x, int y) {
    return std::hypot(double(x - 128), double(y - 45)) < 75.0;
}

void unpack(unsigned keys, bool& down, int& x, int& y) {
    down = (keys & (1u << 28)) != 0;
    x = int((keys >> 12) & 255u);
    y = int((keys >> 20) & 255u);
}
}

int main() {
    using desktop::PointerStylus;
    PointerStylus mouse;
    bool down = false;
    int x = 0, y = 0;

    // Inactive outside special stages.
    mouse.setView(PointerStylus::Disabled, 340, 192, 1280, 720, true);
    assert(!mouse.onDown(640, 360));
    assert(mouse.poll(0) == 0);

    // 4:3 SpecialStagePlay (256x192 in 960x720) maps 1:1 to DS touch pixels.
    mouse.setView(PointerStylus::SpecialTrack, 256, 192, 960, 720, true);
    assert(mouse.onDown(240, 480)); // 64, 128
    assert(mouse.holding());
    unpack(mouse.poll(0), down, x, y);
    assert(down && x == 64 && y == 128);

    // Live drag updates immediately and releases with zero extra lag once >=3 polls elapsed.
    mouse.onMove(720, 480); // 192, 128
    unpack(mouse.poll(0), down, x, y);
    assert(down && x == 192 && y == 128);
    unpack(mouse.poll(0), down, x, y);
    assert(down && x == 192 && y == 128);
    assert(mouse.onUp(720, 480));
    assert(!mouse.holding());
    unpack(mouse.poll(0), down, x, y);
    assert(!down);

    // Sub-frame click (down + move jitter + up before poll) holds the press target for 3 polls.
    assert(mouse.onDown(480, 360)); // 128, 96
    mouse.onMove(520, 390);
    assert(mouse.onUp(520, 390));
    for (int i = 0; i < 3; ++i) {
        unpack(mouse.poll(2u), down, x, y);
        assert(down && x == 128 && y == 96);
    }
    unpack(mouse.poll(2u), down, x, y);
    assert(!down);

    // Rapid second click during tap retention inserts a 1-frame release so 0x40 triggers again.
    assert(mouse.onDown(240, 480));
    assert(mouse.onUp(240, 480));
    unpack(mouse.poll(0), down, x, y);
    assert(down && x == 64 && y == 128);
    assert(mouse.onDown(720, 480));
    assert(mouse.onUp(720, 480));
    unpack(mouse.poll(0), down, x, y);
    assert(!down); // 1-frame pen-up edge
    for (int i = 0; i < 3; ++i) {
        unpack(mouse.poll(0), down, x, y);
        assert(down && x == 192 && y == 128);
    }
    unpack(mouse.poll(0), down, x, y);
    assert(!down);

    // 16:9 SpecialStagePlay (340x192 in 1280x720, left margin = 42 columns):
    // Central 256 columns map 1:1, and widescreen margins preserve the pipe angle.
    mouse.setView(PointerStylus::SpecialTrack, 340, 192, 1280, 720, true);
    const int x64 = int(((42 + 64) + 0.5) * 1280 / 340);
    const int y128 = int((128 + 0.5) * 720 / 192);
    assert(mouse.onDown(x64, y128));
    unpack(mouse.poll(0), down, x, y);
    assert(down && x == 64 && y == 128);

    // Drag into the left widescreen margin (logical x=10 -> rawX=-32, y=110) and past left border (-40).
    const int marginX = int((10 + 0.5) * 1280 / 340);
    const int y110 = int((110 + 0.5) * 720 / 192);
    mouse.onMove(marginX, y110);
    unpack(mouse.poll(0), down, x, y);
    assert(down && x == 0 && !withinDeadzone(x, y));
    assert(std::abs(pipeRatio(x, y) - pipeRatio(-32, 110)) < 0.015);

    mouse.onMove(-40, -25);
    unpack(mouse.poll(0), down, x, y);
    assert(down && x == 0 && y == 0 && !withinDeadzone(x, y));

    // Pausing or leaving the scene immediately cancels an active drag.
    mouse.setView(PointerStylus::Disabled, 340, 192, 1280, 720, true);
    assert(!mouse.holding());
    unpack(mouse.poll(0), down, x, y);
    assert(!down);

    // Letterboxed window (256x192 in 1280x1024 -> 1280x960 centered at y=32..992) rejects clicks in bars.
    mouse.setView(PointerStylus::SpecialIntro, 256, 192, 1280, 1024, true);
    assert(!mouse.onDown(640, 10));
    assert(!mouse.onDown(640, 1010));
    // Ultra-wide 21:9 intro (448x192 in 2560x1080) accepts clicks on the relocated left prompt panel.
    mouse.setView(PointerStylus::SpecialIntro, 448, 192, 2560, 1080, true);
    const desktop::Layout intro(448, 192, 2560, 1080, true);
    for (const auto& mode : std::array<std::array<int,3>,4>{{
            {1280,960,256}, {1280,800,306}, {1280,720,340}, {1920,1080,340}}}) {
        const int w = mode[0], h = mode[1], cols = mode[2];
        const desktop::Layout opening(cols, 192, w, h, true);
        const desktop::Layout root(cols*3/2, 288, w, h, true);
        assert(opening.cw == w && opening.ch == h);
        assert(root.cw == w && root.ch == h);
    }
    const desktop::Layout nativeIntro(256, 192, 1280, 720, true);
    assert(nativeIntro.x() == 160 && nativeIntro.y() == 0);
    const int promptX = intro.x() + int((111 + 0.5) * intro.cw / 448);
    const int promptY = int((158 + 0.5) * 1080 / 192);
    assert(mouse.onDown(promptX, promptY));
    unpack(mouse.poll(0), down, x, y);
    assert(down && x == 66 && y == 125);
    assert(!mouse.onDown(2200, promptY));

    // A widescreen act picker keeps its centered native touch grid.
    mouse.setView(PointerStylus::Menu, 340, 192, 1280, 720, true);
    assert(!mouse.onDown(marginX, y110));
    assert(mouse.onDown(x64, y128));
    bool pressed = false;
    unpack(mouse.poll(0, &pressed), down, x, y);
    assert(pressed && down && x == 64 && y == 128);
    unpack(mouse.poll(0, &pressed), down, x, y);
    assert(!pressed && down);
    mouse.onUp(x64, y128);

    // Full menu grids include controls in the expanded margins.
    mouse.cancel();
    mouse.setView(PointerStylus::Menu, 512, 288, 1280, 720, true);
    assert(mouse.onDown(50, 660));
    unpack(mouse.poll(0, &pressed), down, x, y);
    assert(pressed && down && x == 10 && y == 176);
    mouse.setView(PointerStylus::Disabled, 512, 288, 1280, 720, true);
    assert(!mouse.holding() && !mouse.poll(0));
    return 0;
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "test_mouse.cpp"
            exe = Path(tmp) / "test_mouse.exe"
            src.write_text(code, encoding="utf8")
            subprocess.run(
                ["g++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror",
                 f"-I{ROOT / 'recomp/desktop'}", str(src), "-o", str(exe)],
                check=True,
            )
            subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    unittest.main()
