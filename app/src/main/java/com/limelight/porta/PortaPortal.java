package com.limelight.porta;

import static com.limelight.porta.PortaViews.*;

import android.animation.*;
import android.content.Context;
import android.graphics.RectF;
import android.view.*;
import android.view.animation.PathInterpolator;
import android.widget.*;
import com.google.android.material.button.MaterialButton;
import com.limelight.R;

/** Shared doorway for the Home → Game handoff. All geometry follows the current viewport. */
public final class PortaPortal extends FrameLayout {
    public enum Phase { OPENING, WAITING, THROUGH, CLOSING, ERROR }
    private final PortaDoorView door;
    private final View background;
    private final LinearLayout content;
    private final ScrollView contentScroll;
    private final Runnable cancelAction;
    private final TextView route, title, detail;
    private final ProgressBar progress;
    private final MaterialButton retry, back;
    private final String name, routeName;
    private boolean errorBeforeLayout;
    private String queuedError;
    private RectF source;
    private float sourceWidth, sourceHeight, fraction, angle = 70, illumination = 1, sceneScale = 1;
    private Phase phase = Phase.OPENING;
    private ValueAnimator animation;
    private boolean cancelled;
    private Runnable opened, retryAction;
    private boolean retryRequested;

    public PortaPortal(Context c, String name, String routeName, RectF source, Runnable cancel,
            Runnable retryAction) {
        super(c);
        cancelAction = cancel;
        this.name = name;
        this.routeName = routeName;
        this.retryAction = retryAction;
        this.source = source == null ? null : new RectF(source);
        setClickable(true);
        setFocusableInTouchMode(true);
        setClipChildren(false);
        setContentDescription(c.getString(R.string.porta_connecting_host, name));
        setAccessibilityLiveRegion(ACCESSIBILITY_LIVE_REGION_POLITE);
        background = new View(c);
        background.setBackgroundColor(color(c, R.color.porta_background));
        addView(background, new LayoutParams(-1, -1));
        door = new PortaDoorView(c, false);
        addView(door, new LayoutParams(-1, -1));
        content = column(c);
        content.setGravity(Gravity.CENTER);
        content.setPadding(dp(c, 24), dp(c, 12), dp(c, 24), dp(c, 12));
        contentScroll = new ScrollView(c);
        contentScroll.setFillViewport(true);
        contentScroll.setClipToPadding(false);
        contentScroll.addView(content, new ScrollView.LayoutParams(-1, -2));
        addView(contentScroll, new LayoutParams(-1, -1));
        route = text(c, routeName, 13, true);
        route.setGravity(Gravity.CENTER);
        content.addView(route, size(c, -1, -2));
        space(content, 10);
        title = text(c, c.getString(R.string.porta_opening, name), 36, true);
        title.setGravity(Gravity.CENTER);
        content.addView(title, size(c, -1, -2));
        detail = text(c, "", 15, false);
        detail.setGravity(Gravity.CENTER);
        detail.setVisibility(GONE);
        content.addView(detail, size(c, -1, -2));
        space(content, 24);
        progress = new ProgressBar(c, null, android.R.attr.progressBarStyleHorizontal);
        progress.setIndeterminate(!reducedMotion(c));
        progress.setMax(100);
        progress.setProgress(40);
        if (android.os.Build.VERSION.SDK_INT >= 21) {
            progress.setProgressTintList(android.content.res.ColorStateList.valueOf(0xBF170700));
            progress.setIndeterminateTintList(
                    android.content.res.ColorStateList.valueOf(0xBF170700));
            progress.setProgressBackgroundTintList(
                    android.content.res.ColorStateList.valueOf(0x26170700));
        }
        content.addView(progress, size(c, 220, 3));
        space(content, 24);
        retry = button(c, R.string.porta_retry, true);
        retry.setVisibility(GONE);
        retry.setOnClickListener(v -> {
            retryRequested = true;
            reopen();
            this.retryAction.run();
        });
        content.addView(retry, size(c, -2, 48));
        space(content, 8);
        back = button(c, R.string.porta_cancel, false);
        back.setOnClickListener(v -> cancel());
        content.addView(back, size(c, -2, 48));
        setOnKeyListener((v, key, event) -> {
            if ((key == KeyEvent.KEYCODE_ESCAPE || key == KeyEvent.KEYCODE_BACK)
                    && event.getAction() == KeyEvent.ACTION_UP) {
                cancel();
                return true;
            }
            return false;
        });
        content.setAlpha(0);
        requestFocus();
        addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> {
            if (sourceWidth == 0 && getWidth() > 0) {
                sourceWidth = getWidth();
                sourceHeight = getHeight();
                if (this.source == null) {
                    fraction = 1;
                    angle = 88;
                    waiting();
                } else
                    opening();
            }
            updateGeometry();
            if (errorBeforeLayout) {
                errorBeforeLayout = false;
                error(queuedError);
            }
        });
    }
    public Phase phase() {
        return phase;
    }
    public void setRetryAction(Runnable action) {
        retryAction = action;
    }
    public boolean consumeRetry() {
        boolean pending = retryRequested;
        retryRequested = false;
        return pending;
    }
    public boolean isCancelled() {
        return cancelled;
    }
    public void whenOpened(Runnable ready) {
        if (phase == Phase.WAITING)
            ready.run();
        else
            opened = ready;
    }
    private RectF start() {
        if (source == null)
            return target();
        float sx = getWidth() / Math.max(1, sourceWidth),
              sy = getHeight() / Math.max(1, sourceHeight);
        return new RectF(source.left * sx, source.top * sy, source.right * sx, source.bottom * sy);
    }
    private RectF target() {
        float w = Math.round(getWidth()
                * (getWidth() / getResources().getDisplayMetrics().density <= 720 ? .92f : .78f));
        w = Math.min(w, dp(getContext(), 760));
        float top = dp(getContext(),
                getWidth() / getResources().getDisplayMetrics().density <= 720 ? 40 : 56);
        return new RectF((getWidth() - w) / 2, top, (getWidth() + w) / 2, getHeight());
    }
    private void updateGeometry() {
        RectF s = start(), t = target();
        RectF r = new RectF(s.left + (t.left - s.left) * fraction,
                s.top + (t.top - s.top) * fraction, s.right + (t.right - s.right) * fraction,
                s.bottom + (t.bottom - s.bottom) * fraction);
        door.setPortal(r, angle, illumination, sceneScale);
    }
    @Override
    protected void onMeasure(int widthSpec, int heightSpec) {
        // Keep the original offset when there is room. Taller content starts at the top
        // of a bounded viewport so all recovery controls can be reached by scrolling.
        int available = Math.max(0, MeasureSpec.getSize(heightSpec)
                - getPaddingTop() - getPaddingBottom());
        content.measure(MeasureSpec.makeMeasureSpec(Math.max(0, MeasureSpec.getSize(widthSpec)
                                - getPaddingLeft() - getPaddingRight()), MeasureSpec.EXACTLY),
                MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED));
        int spare = Math.max(0, available - content.getMeasuredHeight());
        int offset = Math.min(Math.round(available * .09f), spare / 2);
        contentScroll.setPadding(0, offset * 2, 0, 0);
        super.onMeasure(widthSpec, heightSpec);
    }

    private void animate(long duration,
            android.animation.ValueAnimator.AnimatorUpdateListener update, Runnable done,
            boolean doorCurve) {
        if (animation != null)
            animation.cancel();
        if (reducedMotion(getContext())) {
            ValueAnimator instant = ValueAnimator.ofFloat(0, 1);
            instant.setDuration(0);
            instant.addUpdateListener(update);
            instant.start();
            instant.setCurrentPlayTime(1);
            updateGeometry();
            done.run();
            return;
        }
        animation = ValueAnimator.ofFloat(0, 1);
        animation.setDuration(duration);
        animation.setInterpolator(new PathInterpolator(
                doorCurve ? .75f : .2f, doorCurve ? 0 : .8f, doorCurve ? .15f : .2f, 1));
        animation.addUpdateListener(v -> {
            update.onAnimationUpdate(v);
            updateGeometry();
        });
        animation.addListener(new AnimatorListenerAdapter() {
            boolean stopped;
            @Override
            public void onAnimationCancel(Animator a) {
                stopped = true;
            }
            @Override
            public void onAnimationEnd(Animator a) {
                if (!stopped)
                    done.run();
            }
        });
        animation.start();
    }
    private void opening() {
        phase = Phase.OPENING;
        background.setAlpha(0);
        content.setAlpha(0);
        animate(900, v -> {
            float f = (float) v.getAnimatedValue();
            fraction = f;
            angle = 70 + 18 * f;
            background.setAlpha(Math.min(1, f * 1.5f));
        }, this::waiting, true);
    }
    public void waiting() {
        phase = Phase.WAITING;
        fraction = 1;
        angle = 88;
        illumination = 1;
        sceneScale = 1;
        background.setAlpha(1);
        route.setText(routeName);
        route.setTextColor(0x9E170700);
        title.setTextColor(0xFF170700);
        title.setText(getContext().getString(R.string.porta_opening, name));
        title.setTextSize(36);
        detail.setVisibility(GONE);
        retry.setVisibility(GONE);
        progress.setVisibility(VISIBLE);
        back.setText(R.string.porta_cancel);
        back.setTextColor(0xFF170700);
        back.setBackgroundTintList(android.content.res.ColorStateList.valueOf(0x52FFFFFF));
        back.setStrokeColor(android.content.res.ColorStateList.valueOf(0x26170700));
        updateGeometry();
        content.animate().cancel();
        content.setAlpha(reducedMotion(getContext()) ? 1 : 0);
        content.animate().alpha(1).setDuration(reducedMotion(getContext()) ? 0 : 400).start();
        if (opened != null) {
            Runnable ready = opened;
            opened = null;
            ready.run();
        }
    }
    private void reopen() {
        phase = Phase.OPENING;
        content.setAlpha(0);
        float a0 = angle, l0 = illumination;
        animate(900, v -> {
            float f = (float) v.getAnimatedValue();
            angle = a0 + (88 - a0) * f;
            illumination = l0 + (1 - l0) * Math.min(1, f * 2);
        }, this::waiting, true);
    }
    public void error(String message) {
        if (sourceWidth == 0) {
            errorBeforeLayout = true;
            queuedError = message;
            return;
        }
        if (cancelled)
            return;
        phase = Phase.ERROR;
        opened = null;
        float initial = angle, initialFraction = fraction;
        content.animate().cancel();
        content.setAlpha(0);
        route.setText(R.string.porta_no_answer);
        route.setTextColor(color(getContext(), R.color.porta_error));
        title.setText(getContext().getString(R.string.porta_could_not_open, name));
        title.setTextSize(32);
        title.setTextColor(color(getContext(), R.color.porta_on_surface));
        detail.setText(message == null ? getContext().getString(R.string.porta_check_host, name)
                                       : message);
        detail.setTextColor(color(getContext(), R.color.porta_on_surface_variant));
        detail.setVisibility(VISIBLE);
        progress.setVisibility(GONE);
        retry.setVisibility(VISIBLE);
        back.setText(R.string.porta_back);
        back.setTextColor(color(getContext(), R.color.porta_on_surface));
        back.setBackgroundTintList(android.content.res.ColorStateList.valueOf(
                color(getContext(), R.color.porta_surface_container_high)));
        animate(700, v -> {
            float f = (float) v.getAnimatedValue();
            fraction = initialFraction + (1 - initialFraction) * f;
            angle = initial * (1 - f);
            illumination = 1 - Math.max(0, (f - 3f / 7) * 7f / 4);
            content.setAlpha(Math.max(0, (f - 450f / 700) * 700 / 250));
        }, () -> content.setAlpha(1), true);
    }
    public void cancel() {
        close(cancelAction);
    }
    public void close(Runnable done) {
        if (cancelled)
            return;
        cancelled = true;
        phase = Phase.CLOSING;
        opened = null;
        content.animate().cancel();
        content.setAlpha(0);
        float f0 = fraction, a0 = angle, l0 = illumination, b0 = background.getAlpha();
        animate(450,
                v
                -> {
                    float f = (float) v.getAnimatedValue();
                    fraction = f0 * (1 - f);
                    angle = a0 + (70 - a0) * f;
                    illumination = l0 + (1 - l0) * f;
                    background.setAlpha(b0 * (1 - Math.max(0, (f - 1f / 3) * 1.5f)));
                },
                ()
                        -> {
                    if (getParent() instanceof android.view.ViewGroup)
                        ((android.view.ViewGroup) getParent()).removeView(this);
                    done.run();
                },
                false);
    }
    public void through(Runnable done) {
        phase = Phase.THROUGH;
        content.animate().cancel();
        content.setAlpha(0);
        animate(950, v -> {
            float f = (float) v.getAnimatedValue();
            sceneScale = 1 + 3 * Math.min(1, f * 950 / 800);
            angle = 88 + 2 * f;
            setAlpha(1 - Math.max(0, (f - 350f / 950) * 950 / 600));
        }, done, true);
    }
    @Override
    protected void onDetachedFromWindow() {
        content.animate().cancel();
        if (animation != null)
            animation.cancel();
        opened = null;
        super.onDetachedFromWindow();
    }
}
