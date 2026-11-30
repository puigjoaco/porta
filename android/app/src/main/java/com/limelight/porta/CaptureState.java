package com.limelight.porta;

/** Capture vocabulary used by the stream chip; it is independent of the app theme. */
public enum CaptureState {
    STARTING,
    ON,
    STOPPING,
    OFF,
    UNAVAILABLE,
    UNSUPPORTED;
    public static CaptureState microphone(boolean supported, boolean muted) {
        return !supported ? UNSUPPORTED : muted ? OFF : ON;
    }
    public static CaptureState camera(boolean supported, boolean requested, boolean unavailable) {
        return !supported ? UNSUPPORTED : unavailable ? UNAVAILABLE : requested ? ON : OFF;
    }
    public int color() {
        return this == UNAVAILABLE                                   ? 0xFFFFC21A
                : this == ON || this == STARTING || this == STOPPING ? 0xFFFF7A45
                                                                     : 0xB8F3F2EF;
    }
}
