package com.limelight.porta;

import android.animation.ValueAnimator;
import android.content.Context;
import android.graphics.*;
import android.view.View;
import android.view.animation.LinearInterpolator;
import com.limelight.R;

/** Discovery placeholder. It becomes a static bar when system animations are disabled. */
final class SkeletonBar extends View {
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private ValueAnimator shimmer;
    private float position;
    SkeletonBar(Context context) {
        super(context);
        setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
    }
    @Override
    protected void onDraw(Canvas canvas) {
        int base = PortaViews.color(getContext(), R.color.porta_edge);
        paint.setColor(base);
        paint.setShader(null);
        float radius = PortaViews.dp(getContext(), 5);
        canvas.drawRoundRect(0, 0, getWidth(), getHeight(), radius, radius, paint);
        if (!PortaViews.reducedMotion(getContext())) {
            float x = (position * 2 - 1) * getWidth();
            paint.setShader(new LinearGradient(x, 0, x + getWidth(), 0, new int[] {base, 0, base},
                    null, Shader.TileMode.CLAMP));
            canvas.drawRoundRect(0, 0, getWidth(), getHeight(), radius, radius, paint);
            paint.setShader(null);
        }
    }
    @Override
    protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        if (PortaViews.reducedMotion(getContext()))
            return;
        shimmer = ValueAnimator.ofFloat(0, 1);
        shimmer.setDuration(1600);
        shimmer.setInterpolator(new LinearInterpolator());
        shimmer.setRepeatCount(ValueAnimator.INFINITE);
        shimmer.addUpdateListener(v -> {
            position = (float) v.getAnimatedValue();
            invalidate();
        });
        shimmer.start();
    }
    @Override
    protected void onDetachedFromWindow() {
        if (shimmer != null)
            shimmer.cancel();
        super.onDetachedFromWindow();
    }
}
