package org.rescreened.rush;

final class FramePacing {
    private FramePacing() {}

    // The 120 Hz callback already publishes every other refresh. A pulse
    // older than one hardware refresh can still belong to this game frame.
    static boolean available(long published, long consumed, long now, long period) {
        return published > consumed && now - published < period;
    }
}
