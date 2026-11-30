package com.limelight.binding.video;

/** Per-stream choice initialized from preferences, then retained across rotation. */
public final class CameraState {
    public enum Unavailable { NONE, FRONT_CAMERA, BACK_CAMERA, MODE_720P, CAPTURE_FAILED }
    private boolean requested;
    private Unavailable unavailable = Unavailable.NONE;
    public CameraState(boolean restoredRequested) { requested = restoredRequested; }
    public CameraState(boolean restoredRequested, String restoredUnavailable) {
        this(restoredRequested);
        if (restoredUnavailable != null) unavailable(Unavailable.valueOf(restoredUnavailable));
    }
    public boolean requested() { return requested; }
    public Unavailable unavailable() { return unavailable; }
    public void unavailable(Unavailable reason) { unavailable = reason; if (reason != Unavailable.NONE) off(); }
    public void toggle() { requested = !requested; unavailable = Unavailable.NONE; }
    public void off() { requested = false; }
    public boolean shouldCapture(boolean connected, boolean supported, boolean foreground,
                                 boolean stopped, boolean reconnecting, boolean pip) {
        return requested && connected && supported && foreground && !stopped && !reconnecting && !pip;
    }
    /** Clockwise sensor-to-display transform, without front-camera mirroring. */
    public static int rotation(int sensor, int display, boolean front) {
        return (sensor + (front ? display : -display) + 360) % 360;
    }
}
