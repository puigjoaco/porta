package com.limelight.porta;

/** One-point projection from final/assets/door/DoorGeometry.js (B · Volumen). */
public final class DoorGeometry {
    public final float ox, ot, ow, floor, u, cx, eye, camera, depth;
    public final float bx, bt, bw, bf;
    public final float[][] leaf;
    public final float[] edgeTop, edgeBottom, knob;

    public DoorGeometry(float x, float top, float width, float bottom, float angle, boolean icon) {
        ox = x;
        ot = top;
        ow = width;
        floor = bottom;
        u = width / 192f;
        cx = x + width / 2;
        eye = top + (bottom - top) * (icon ? 22f / 39 : 142f / 254);
        camera = width * (icon ? 98f / 28 : 720f / 192);
        depth = width * (icon ? 7.5f / 28 : 40f / 192);
        float k = camera / (camera + depth);
        bx = cx + (x - cx) * k;
        bt = eye + (top - eye) * k;
        bw = width * k;
        bf = eye + (bottom - eye) * k;
        float gap = icon ? 0 : width * 1.6f / 192;
        float lx = x + gap, lt = top + gap, lw = width - 2 * gap, radius = lw / 2;
        int steps = icon ? 16 : 28;
        leaf = new float[steps + 3][];
        leaf[0] = projectLeaf(lx, 0, bottom, angle);
        leaf[1] = projectLeaf(lx, 0, lt + radius, angle);
        for (int i = 1; i < steps; i++) {
            double a = Math.PI * i / steps;
            leaf[i + 1] = projectLeaf(lx, radius - radius * (float) Math.cos(a),
                    lt + radius - radius * (float) Math.sin(a), angle);
        }
        edgeTop = leaf[steps + 1] = projectLeaf(lx, lw, lt + radius, angle);
        edgeBottom = leaf[steps + 2] = projectLeaf(lx, lw, bottom, angle);
        knob = projectLeaf(lx, lw * .87f, lt + (bottom - lt) * .58f, angle);
    }

    private float[] projectLeaf(float x, float horizontal, float y, float angle) {
        double radians = Math.toRadians(angle);
        float z = depth + horizontal * (float) Math.sin(radians);
        float k = camera / (camera + z);
        return new float[] {
                cx + (x + horizontal * (float) Math.cos(radians) - cx) * k, eye + (y - eye) * k};
    }
}
