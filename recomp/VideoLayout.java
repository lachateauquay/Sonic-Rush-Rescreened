package org.rescreened.rush;

/** Shared with viewport.hpp and bridge.cpp. A positive packed grid is a
 * request. A negative grid selects an appended world or menu plane.
 * Selectors -1, 0 and 1 are reserved for stacked and individual LCDs.
 */
final class VideoLayout {
    static final int MAX_WORLD_ROWS=384, WORLD_LIMIT=896;
    static final int WIDTH_MASK=(1<<10)-1, MENU_FLAG=1<<20;

    private VideoLayout() {}

    // Keep the 240-row map and its HUD at a uniform scale. The HUD needs a
    // 320-column canvas and the panorama supports at most 448 columns.
    // Even columns give the native LCD equal margins on both sides.
    static int mapGrid(int w,int h) {
        if(w<=0 || h<=0) return 0;
        final int rows=240;
        long cols=2*(((long)w*rows+h)/(2L*h));
        return rows<<10 | (int)Math.max(320,Math.min(448,cols));
    }

    static int mapRequest(int w,int h) {
        return (mapGrid(w,h)<<10) | Math.min(448,worldGrid(w,h,192)&WIDTH_MASK);
    }

    // GL measures the viewport from the bottom. Touch uses the top edge
    // and must give the same side the extra pixel when the bars are odd.
    static int touchTop(int surfaceHeight,int viewportHeight) {
        int spare=surfaceHeight-viewportHeight;
        return spare-spare/2;
    }

    static int worldGrid(int width,int height,int rows) {
        if(width<=0 || height<=0) return 0;
        int columns=Math.max(256,Math.min(WORLD_LIMIT,Math.round((float)rows*width/height)));
        return (rows<<10)|columns;
    }

    static int menuPlane(int columns,int rows) {
        return -(MENU_FLAG|(rows<<10)|columns);
    }

    static boolean fillsMenuSurface(int columns,int rows,int width,int height) {
        // Both opening and root menu widths start on the even 192-row grid.
        // Scale its maximum 1.5-column rounding error with the canvas height.
        return (rows==192 || rows==288) &&
            Math.abs((long)columns*height-(long)width*rows)*128L<=(long)rows*height;
    }

    static int worldBase(int[] pixels) {
        return pixels.length-WORLD_LIMIT*MAX_WORLD_ROWS;
    }
}
