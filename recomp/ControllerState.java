package org.rescreened.rush;

// Each Android input device owns its own held buttons and trigger edges.
final class ControllerState {
    private int held, pending, hat, stick, rawX, rawY;
    private final int[] triggers = new int[2];

    boolean trigger(int side, int source, boolean down) {
        boolean pressed = down && triggers[side] == 0;
        triggers[side] = down ? triggers[side] | source : triggers[side] & ~source;
        return pressed;
    }

    void key(int bit, boolean down) {
        if (down) {
            held |= bit;
            pending |= bit;
        } else held &= ~bit;
    }

    private static int axes(float x, float y, float threshold) {
        return (x > threshold ? 16 : x < -threshold ? 32 : 0)
             | (y > threshold ? 128 : y < -threshold ? 64 : 0);
    }

    void motion(float hx, float hy, float x, float y) {
        motion(hx,hy,x,y,0);
    }

    void motion(float hx, float hy, float x, float y, int level) {
        rawX = Math.round(Math.max(-1f,Math.min(1f,x))*127);
        rawY = Math.round(Math.max(-1f,Math.min(1f,y))*127);
        hat = axes(hx,hy,.46f);
        stick = axes(x,y,level==1?.25f:level==2?.65f:.46f);
    }

    int digital() {
        int keys = held | pending | hat;
        pending = 0;
        return keys;
    }

    // High word of Game.input(): digital buttons, signed X/Y, connected.
    int stylusSample(int digital) {
        return (digital & (3|240|256)) | (rawX & 255) << 12 | (rawY & 255) << 20 | 1 << 28;
    }

    int withStick(int keys) {
        if ((keys & 48) == 0) keys |= stick & 48;
        if ((keys & 192) == 0) keys |= stick & 192;
        return keys;
    }
}
