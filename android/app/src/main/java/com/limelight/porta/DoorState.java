package com.limelight.porta;

import com.limelight.nvstream.http.ComputerDetails;

/** Presentation only. Never changes discovery, pairing or streaming state. */
public enum DoorState {
    OPEN(70, 1, 0, 1),
    WAKING(70, 1, 0, 1),
    OFF(0, 0, 0, 0),
    SEARCH(0, 0, 1, 0),
    DASHED(0, 0, 0, 0),
    LINKING(0, 0, 0, 0),
    ATTN(60, 1, 0, 1);
    public final float angle, light, leak, glow;
    DoorState(float angle, float light, float leak, float glow) {
        this.angle = angle;
        this.light = light;
        this.leak = leak;
        this.glow = glow;
    }
    public static DoorState forComputer(ComputerDetails c) {
        switch (ComputerPresentation.status(c)) {
            case ONLINE:
                return OPEN;
            case UNPAIRED:
                return DASHED;
            case OFFLINE:
                return OFF;
            default:
                return SEARCH;
        }
    }
}
