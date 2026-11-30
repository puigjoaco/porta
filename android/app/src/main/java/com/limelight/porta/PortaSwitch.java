package com.limelight.porta;

import static com.limelight.porta.PortaViews.*;

import android.animation.ValueAnimator;
import android.content.Context;
import android.graphics.*;
import android.view.animation.PathInterpolator;
import android.widget.Switch;
import com.limelight.R;

/** Uses Switch's keyboard, click and TalkBack behavior with the 50 × 30 Porta artwork. */
public final class PortaSwitch extends Switch {
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private float position;
    private ValueAnimator motion;
    public PortaSwitch(Context context) {
        super(context);
        setShowText(false);
        setFocusable(true);
    }
    @Override
    public void setChecked(boolean checked) {
        boolean previous = isChecked();
        super.setChecked(checked);
        if (motion != null)
            motion.cancel();
        float destination = checked ? 1 : 0;
        if (previous == checked || !isAttachedToWindow() || reducedMotion(getContext())) {
            position = destination;
            invalidate();
            return;
        }
        motion = ValueAnimator.ofFloat(position, destination);
        motion.setDuration(300);
        motion.setInterpolator(new PathInterpolator(.2f, .8f, .2f, 1));
        motion.addUpdateListener(v -> {
            position = (float) v.getAnimatedValue();
            invalidate();
        });
        motion.start();
    }
    @Override
    protected void onDraw(Canvas canvas) {
        float unit = getResources().getDisplayMetrics().density;
        float x = (getWidth() - 50 * unit) / 2, y = (getHeight() - 30 * unit) / 2;
        int off = color(getContext(), R.color.porta_surface_container_highest),
            on = color(getContext(), R.color.porta_primary);
        paint.setStyle(Paint.Style.FILL);
        paint.setColor(androidx.core.graphics.ColorUtils.blendARGB(off, on, position));
        paint.setAlpha(isEnabled() ? 255 : 115);
        canvas.drawRoundRect(x, y, x + 50 * unit, y + 30 * unit, 15 * unit, 15 * unit, paint);
        paint.setStyle(Paint.Style.STROKE);
        paint.setStrokeWidth(unit);
        paint.setColor(color(getContext(), R.color.porta_outline_variant));
        canvas.drawRoundRect(x, y, x + 50 * unit, y + 30 * unit, 15 * unit, 15 * unit, paint);
        paint.setStyle(Paint.Style.FILL);
        paint.setColor(Color.WHITE);
        paint.setAlpha(isEnabled() ? 255 : 115);
        canvas.drawCircle(x + (15 + 20 * position) * unit, y + 15 * unit, 12 * unit, paint);
        if (isFocused()) {
            paint.setStyle(Paint.Style.STROKE);
            paint.setColor(color(getContext(), R.color.porta_primary));
            paint.setStrokeWidth(2 * unit);
            canvas.drawRoundRect(x - 3 * unit, y - 3 * unit, x + 53 * unit, y + 33 * unit,
                    18 * unit, 18 * unit, paint);
        }
    }
    @Override
    protected void onDetachedFromWindow() {
        if (motion != null)
            motion.cancel();
        super.onDetachedFromWindow();
    }
}
