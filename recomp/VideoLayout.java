package org.rescreened.rush;

/** Shared with viewport.hpp and bridge.cpp. A positive packed grid is a
 * request. A negative grid selects an appended world or menu plane.
 * Selectors -1, 0 and 1 are reserved for stacked and individual LCDs.
 */
final class VideoLayout {
    static final int MAX_WORLD_ROWS=384, WORLD_LIMIT=896;
    static final int WIDTH_MASK=(1<<10)-1, MENU_FLAG=1<<20;

    private VideoLayout() {}

    // Native map pixels, including the card and guide. Cap the shared
    // panorama at the rasterizer limit, keeping an even LCD margin.
    static int mapGrid(int w,int h) {
        int zoom=Math.min(w/320, h/240);
        if(zoom<1) return 0;
        int cols=Math.min(448,w/zoom)&~1, rows=240;
        return rows<<10|cols;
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
