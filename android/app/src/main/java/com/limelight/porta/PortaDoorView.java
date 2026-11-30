package com.limelight.porta;

import android.animation.ValueAnimator;
import android.content.Context;
import android.graphics.*;
import android.view.View;
import android.view.animation.PathInterpolator;
import com.limelight.R;

/** Canvas port of B · Volumen. The opening is redrawn, never stretched during navigation. */
public final class PortaDoorView extends View {
    private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
    private final boolean small, dark;
    private final Bitmap halo, spill, leakBitmap;
    private DoorState state = DoorState.OPEN;
    private float angle = 70, light = 1, leak, glow = 1, breath = 1;
    private ValueAnimator motion, pulse;
    private RectF opening;
    private float through = 1;

    public PortaDoorView(Context context, boolean small) {
        super(context);
        this.small = small;
        dark = !getResources().getBoolean(R.bool.porta_is_light);
        halo = small ? null
                     : BitmapFactory.decodeResource(getResources(), R.drawable.porta_halo_warm);
        spill = small ? null
                      : BitmapFactory.decodeResource(getResources(), R.drawable.porta_spill_warm);
        leakBitmap = small
                ? null
                : BitmapFactory.decodeResource(getResources(), R.drawable.porta_leak_warm);
        setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
    }

    public void setState(DoorState next, boolean animate) {
        if (next == state)
            return;
        if (motion != null)
            motion.cancel();
        DoorState previous = state;
        state = next;
        if (!animate || PortaViews.reducedMotion(getContext()) || next == DoorState.DASHED
                || previous == DoorState.DASHED) {
            angle = next.angle;
            light = next.light;
            leak = next.leak;
            glow = next.glow;
            invalidate();
        } else {
            float a = angle, l = light, k = leak, g = glow;
            long duration = previous == DoorState.OFF && next == DoorState.WAKING ? 2200 : 600;
            motion = ValueAnimator.ofFloat(0, 1);
            motion.setDuration(duration);
            motion.setInterpolator(new PathInterpolator(.75f, 0, .15f, 1));
            motion.addUpdateListener(v -> {
                float f = (float) v.getAnimatedValue();
                angle = a + (next.angle - a) * f;
                // Light leads the leaf when opening, and disappears after it when closing.
                float level = next.light > l ? Math.min(1, f * 2.5f) : Math.max(0, (f - .5f) * 2);
                light = l + (next.light - l) * level;
                leak = k + (next.leak - k) * f;
                glow = g + (next.glow - g) * level;
                invalidate();
            });
            motion.start();
        }
        startBreathing();
    }

    public void setPortal(RectF rect, float leafAngle, float illumination, float scale) {
        opening = new RectF(rect);
        angle = leafAngle;
        light = illumination;
        leak = 0;
        glow = 0;
        through = scale;
        invalidate();
    }

    public RectF openingIn(View ancestor) {
        float scale = Math.min(getWidth() / 460f, getHeight() / 318f);
        int[] here = new int[2], there = new int[2];
        getLocationInWindow(here);
        ancestor.getLocationInWindow(there);
        float dx = here[0] - there[0] + (getWidth() - 460 * scale) / 2;
        float dy = here[1] - there[1] + (getHeight() - 318 * scale) / 2;
        return new RectF(dx + 134 * scale, dy + 26 * scale, dx + 326 * scale, dy + 280 * scale);
    }

    private static Path arch(float x, float top, float w, float floor, boolean close) {
        Path path = new Path();
        path.moveTo(x, floor);
        path.lineTo(x, top + w / 2);
        path.arcTo(x, top, x + w, top + w, 180, 180, false);
        path.lineTo(x + w, floor);
        if (close)
            path.close();
        return path;
    }
    private static Path polygon(float[][] points) {
        Path result = new Path();
        result.moveTo(points[0][0], points[0][1]);
        for (int i = 1; i < points.length; i++) result.lineTo(points[i][0], points[i][1]);
        result.close();
        return result;
    }
    private void fill(Canvas c, Path path, Shader shader, int color, float alpha) {
        p.setStyle(Paint.Style.FILL);
        p.setPathEffect(null);
        p.setShader(shader);
        p.setColor(color);
        p.setAlpha(Math.round(255 * Math.max(0, Math.min(1, alpha))));
        c.drawPath(path, p);
        p.setShader(null);
        p.setAlpha(255);
    }
    private static Shader vertical(float t, float b, int... colors) {
        return new LinearGradient(
                0, t, 0, Math.max(t + .01f, b), colors, null, Shader.TileMode.CLAMP);
    }
    private static Shader linear(float x0, float x1, int c0, int c1) {
        return new LinearGradient(x0, 0, Math.max(x0 + .01f, x1), 0, c0, c1, Shader.TileMode.CLAMP);
    }
    private void bitmap(Canvas c, Bitmap bitmap, RectF box, float alpha) {
        if (bitmap == null)
            return;
        p.setShader(null);
        p.setAlpha(Math.round(255 * alpha));
        c.drawBitmap(bitmap, null, box, p);
        p.setAlpha(255);
    }

    @Override
    protected void onDraw(Canvas c) {
        super.onDraw(c);
        c.save();
        float x, top, w, floor;
        if (opening != null) {
            x = opening.left;
            top = opening.top;
            w = opening.width();
            floor = opening.bottom;
        } else if (small) {
            c.scale(getWidth() / 30f, getHeight() / 40f);
            x = 1;
            top = 1;
            w = 28;
            floor = 40;
        } else {
            float s = Math.min(getWidth() / 460f, getHeight() / 318f);
            c.translate((getWidth() - 460 * s) / 2, (getHeight() - 318 * s) / 2);
            c.scale(s, s);
            x = 134;
            top = 26;
            w = 192;
            floor = 280;
        }
        DoorGeometry g = new DoorGeometry(x, top, w, floor, angle, small);
        c.scale(through, through, g.cx, g.bf);
        float u = g.u;
        Path front = arch(x, top, w, floor, true), back = arch(g.bx, g.bt, g.bw, g.bf, true);
        if (!small && opening == null) {
            p.setShader(linear(g.cx - 220 * u, g.cx + 220 * u, 0x00F3F2EF, 0x00F3F2EF));
            p.setShader(new LinearGradient(g.cx - 220 * u, 0, g.cx + 220 * u, 0,
                    new int[] {
                            0, dark ? 0x17F3F2EF : 0x170C0C0D, dark ? 0x17F3F2EF : 0x170C0C0D, 0},
                    new float[] {0, .3f, .7f, 1}, Shader.TileMode.CLAMP));
            p.setStrokeWidth(1);
            c.drawLine(g.cx - 220 * u, floor, g.cx + 220 * u, floor, p);
            p.setShader(null);
        }
        if (!small) {
            float haloLevel = opening == null ? glow * breath * (dark ? 1 : .34f)
                                              : light * (dark ? .55f : .30f);
            bitmap(c, halo,
                    new RectF(g.cx - 190 * u, floor - 211 * u, g.cx + 190 * u, floor + 131 * u),
                    haloLevel);
            bitmap(c, spill, new RectF(x - 50 * u, floor, x + w + 50 * u, floor + 56 * u),
                    glow * breath * (dark ? 1 : .62f));
            bitmap(c, leakBitmap, new RectF(g.cx - 120 * u, floor, g.cx + 120 * u, floor + 24 * u),
                    leak * breath);
        }
        if ((state == DoorState.DASHED || state == DoorState.LINKING) && opening == null) {
            p.setShader(null);
            p.setColor(state == DoorState.LINKING
                            ? PortaViews.color(getContext(), R.color.porta_primary)
                            : dark ? 0x66F3F2EF
                                   : 0x700C0C0D);
            p.setStyle(Paint.Style.STROKE);
            p.setStrokeWidth(small ? 1.5f : 1.6f * u);
            p.setPathEffect(
                    new DashPathEffect(new float[] {small ? 3 : 6 * u, small ? 3 : 6 * u}, 0));
            c.drawPath(arch(x, top, w, floor, false), p);
            p.setPathEffect(null);
            c.restore();
            return;
        }
        fill(c, front,
                vertical(
                        top, floor, dark ? 0xFF0C0C0D : 0xFFDADADE, dark ? 0xFF0F0F10 : 0xFFE2E2E6),
                Color.BLACK, 1);
        int[] rv = dark ? new int[] {0xFF351B17, 0xFF672116, 0xFFDC501E}
                        : new int[] {0xFFF5E8DD, 0xFFF9D9BD, 0xFFFFC088};
        fill(c, front,
                new LinearGradient(
                        0, top, 0, floor, rv, new float[] {0, .55f, 1}, Shader.TileMode.CLAMP),
                Color.WHITE, light);
        Path sill = polygon(
                new float[][] {{x, floor}, {x + w, floor}, {g.bx + g.bw, g.bf}, {g.bx, g.bf}});
        fill(c, sill, vertical(g.bf, floor, 0xFFFFE7CF, 0xB3FFA04A), Color.WHITE, light);
        fill(c, back, null, dark ? 0xFF0B0B0C : 0xFFD6D6DA, 1);
        fill(c, back,
                new LinearGradient(0, g.bt, 0, g.bf,
                        new int[] {0xFFD93418, 0xFFFF5A1F, 0xFFFFA04A, 0xFFFFE7CF},
                        new float[] {0, .34f, .7f, 1}, Shader.TileMode.CLAMP),
                Color.WHITE, light);
        Shader core = new RadialGradient(g.cx + 14 * u, g.bf + 6 * u, 130 * u,
                new int[] {0xFFFFF8F0, 0xE6FFE7CF, 0x59FFA04A, 0x00FFA04A},
                new float[] {0, .3f, .62f, 1}, Shader.TileMode.CLAMP);
        Matrix ellipse = new Matrix();
        ellipse.setScale(1, .78f, g.cx + 14 * u, g.bf + 6 * u);
        core.setLocalMatrix(ellipse);
        fill(c, back, core, Color.WHITE, light);
        p.setShader(null);
        p.setStyle(Paint.Style.STROKE);
        p.setColor(0xFFFFA04A);
        p.setStrokeWidth(3 * u);
        p.setAlpha(Math.round(230 * leak));
        c.drawPath(back, p);
        p.setAlpha(255);
        c.save();
        c.clipPath(back);
        Path leaf = polygon(g.leaf);
        fill(c, leaf,
                linear(g.leaf[0][0], g.edgeTop[0], dark ? 0xFF262628 : 0xFFF2F2F4,
                        dark ? 0xFF1E1E20 : 0xFFE9E9EC),
                Color.WHITE, 1);
        fill(c, leaf,
                linear(g.leaf[0][0], g.edgeTop[0], dark ? 0xFF421711 : 0xFFE9CFCA,
                        dark ? 0xFFBB441A : 0xFFFFE3C9),
                Color.WHITE, light);
        fill(c, leaf,
                new LinearGradient(0, g.bt, 0, g.bf, new int[] {0x007A1E0E, 0x00FF5A1F, 0x57FFA04A},
                        new float[] {0, .6f, 1}, Shader.TileMode.CLAMP),
                Color.WHITE, light);
        p.setColor(0xFFFFE7CF);
        p.setStrokeWidth(1.6f * u);
        p.setAlpha(Math.round(230 * light * Math.max(0, Math.min(1, (angle - 2) / 6))));
        c.drawLine(g.edgeTop[0], g.edgeTop[1], g.edgeBottom[0], g.edgeBottom[1], p);
        p.setAlpha(255);
        c.restore();
        p.setColor(0xFFFFE7CF);
        p.setStrokeWidth(2 * u);
        p.setAlpha(Math.round(255 * leak));
        c.drawLine(g.bx + 3 * u, g.bf - .5f * u, g.bx + g.bw - 3 * u, g.bf - .5f * u, p);
        p.setAlpha(255);
        if (opening == null && angle < 25 && state != DoorState.SEARCH) {
            p.setStyle(Paint.Style.FILL);
            p.setColor(dark ? 0x5CF3F2EF : 0x520C0C0D);
            p.setAlpha(Math.round((1 - angle / 25) * Color.alpha(p.getColor())));
            c.drawCircle(g.knob[0], g.knob[1], 3.6f * u, p);
            p.setAlpha(255);
        }
        p.setStyle(Paint.Style.STROKE);
        p.setStrokeWidth(small ? .5f : 1);
        p.setColor(dark ? 0x0DFFFFFF : 0x0F000000);
        c.drawPath(arch(x, top, w, floor, false), p);
        c.restore();
    }

    private void startBreathing() {
        if (pulse != null) {
            pulse.cancel();
            pulse = null;
        }
        breath = 1;
        if (!isAttachedToWindow() || small || PortaViews.reducedMotion(getContext())
                || opening != null)
            return;
        if (state != DoorState.OPEN && state != DoorState.SEARCH)
            return;
        pulse = ValueAnimator.ofFloat(state == DoorState.SEARCH ? .5f : .85f, 1);
        pulse.setDuration(state == DoorState.SEARCH ? 2400 : 7000);
        pulse.setRepeatMode(ValueAnimator.REVERSE);
        pulse.setRepeatCount(ValueAnimator.INFINITE);
        pulse.addUpdateListener(v -> {
            breath = (float) v.getAnimatedValue();
            invalidate();
        });
        pulse.start();
    }
    @Override
    protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        startBreathing();
    }
    @Override
    protected void onDetachedFromWindow() {
        if (motion != null)
            motion.cancel();
        if (pulse != null)
            pulse.cancel();
        super.onDetachedFromWindow();
    }
}
