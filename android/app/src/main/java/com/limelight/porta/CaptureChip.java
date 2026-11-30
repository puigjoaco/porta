package com.limelight.porta;

import static com.limelight.porta.PortaViews.*;

import android.content.Context;
import android.graphics.drawable.GradientDrawable;
import android.os.Handler;
import android.os.Looper;
import android.view.*;
import android.widget.*;
import com.limelight.R;

/**
 * Five-second status announcement. Click targets keep capture toggles usable without the keyboard.
 */
public final class CaptureChip extends LinearLayout {
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final TextView microphone, camera, muted, shortcuts, separator;
    private final LinearLayout controls;
    private CaptureState mic = CaptureState.UNSUPPORTED, cam = CaptureState.UNSUPPORTED;
    private Runnable micToggle, camToggle;
    private boolean active, entry = true;
    private final Runnable hide = () -> {
        animate()
                .alpha(0)
                .translationY(-dp(getContext(), 8))
                .setDuration(reducedMotion(getContext()) ? 0 : 400)
                .withEndAction(() -> setVisibility(GONE))
                .start();
    };
    public CaptureChip(Context c) {
        super(c);
        setOrientation(VERTICAL);
        setPadding(dp(c, 12), dp(c, 8), dp(c, 12), dp(c, 8));
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0xE60E0E0F);
        bg.setCornerRadius(dp(c, 14));
        bg.setStroke(dp(c, 1), 0x1AFFFFFF);
        setBackground(bg);
        setElevation(dp(c, 8));
        setAccessibilityLiveRegion(ACCESSIBILITY_LIVE_REGION_POLITE);
        controls = row(c);
        controls.setGravity(Gravity.CENTER);
        addView(controls, new LayoutParams(-1, -2));
        microphone = text(c, "", 13, true);
        camera = text(c, "", 13, true);
        for (TextView t : new TextView[] {microphone, camera}) {
            t.setGravity(Gravity.CENTER_VERTICAL);
            t.setMinHeight(dp(c, 48));
            t.setCompoundDrawablePadding(dp(c, 6));
            t.setFocusable(true);
            controls.addView(t, new LayoutParams(-2, -2));
        }
        separator = text(c, "·", 13, false);
        separator.setTextColor(0x59F3F2EF);
        separator.setPadding(dp(c, 8), 0, dp(c, 8), 0);
        controls.addView(separator, 1, new LayoutParams(-2, -2));
        microphone.setOnClickListener(v -> {
            if (micToggle != null)
                micToggle.run();
        });
        camera.setOnClickListener(v -> {
            if (camToggle != null)
                camToggle.run();
        });
        muted = text(c, "", 13, true);
        muted.setTextColor(0xFFFFC21A);
        muted.setVisibility(GONE);
        addView(muted, new LayoutParams(-1, -2));
        shortcuts = text(c, c.getString(R.string.porta_capture_help), 11, false);
        shortcuts.setTextColor(0x8CF3F2EF);
        shortcuts.setPadding(0, dp(c, 7), 0, 0);
        addView(shortcuts, new LayoutParams(-1, -2));
        setVisibility(GONE);
    }
    public void microphone(boolean supported, boolean muted, Runnable toggle) {
        CaptureState next = CaptureState.microphone(supported, muted);
        boolean changed = next != mic;
        mic = next;
        micToggle = toggle;
        render();
        if (changed)
            showStatus();
    }
    public void camera(boolean supported, boolean requested, boolean unavailable, Runnable toggle) {
        CaptureState next = CaptureState.camera(supported, requested, unavailable);
        boolean changed = next != cam;
        cam = next;
        camToggle = toggle;
        render();
        if (changed)
            showStatus();
    }
    public void setActive(boolean active) {
        if (this.active == active)
            return;
        this.active = active;
        if (active)
            showStatus();
        else {
            handler.removeCallbacks(hide);
            animate().cancel();
            setVisibility(GONE);
        }
    }
    private void render() {
        Context c = getContext();
        microphone.setText(mic == CaptureState.UNSUPPORTED ? R.string.porta_mic_unsupported
                        : mic == CaptureState.ON           ? R.string.porta_mic_on
                                                           : R.string.porta_mic_off);
        camera.setText(cam == CaptureState.UNSUPPORTED    ? R.string.porta_cam_unsupported
                        : cam == CaptureState.UNAVAILABLE ? R.string.porta_cam_unavailable
                        : cam == CaptureState.ON          ? R.string.porta_cam_on
                                                          : R.string.porta_cam_off);
        for (TextView t : new TextView[] {microphone, camera}) {
            boolean isMic = t == microphone;
            CaptureState state = isMic ? mic : cam;
            t.setTextColor(0xFFF3F2EF);
            android.text.SpannableString styled = new android.text.SpannableString(t.getText());
            int colon = styled.toString().indexOf(':');
            if (colon >= 0) {
                styled.setSpan(new android.text.style.ForegroundColorSpan(state.color()), colon + 1,
                        styled.length(), android.text.Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
                styled.setSpan(new android.text.style.StyleSpan(android.graphics.Typeface.BOLD),
                        colon + 1, styled.length(), android.text.Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            }
            t.setText(styled);
            android.graphics.drawable.Drawable icon =
                    androidx.appcompat.content.res.AppCompatResources
                            .getDrawable(c,
                                    isMic ? (state == CaptureState.ON ? R.drawable.porta_v3_mic
                                                                      : R.drawable.porta_v3_micoff)
                                          : (state == CaptureState.ON ? R.drawable.porta_v3_cam
                                                                      : R.drawable.porta_v3_camoff))
                            .mutate();
            icon.setTint(state.color());
            icon.setBounds(0, 0, dp(c, 16), dp(c, 16));
            t.setCompoundDrawables(icon, null, null, null);
            t.setEnabled(state != CaptureState.UNSUPPORTED && (isMic ? micToggle != null : camToggle != null));
            t.setContentDescription(t.getText());
        }
        android.media.AudioManager audio =
                (android.media.AudioManager) c.getSystemService(Context.AUDIO_SERVICE);
        boolean systemMuted = audio != null && audio.isMicrophoneMute();
        muted.setVisibility(systemMuted ? VISIBLE : GONE);
        if (systemMuted)
            muted.setText(c.getResources().getConfiguration().locale.getLanguage().equals("es")
                            ? "Tu micrófono está silenciado en este equipo"
                            : "Your microphone is muted on this device");
    }
    private void showStatus() {
        if (!active)
            return;
        handler.removeCallbacks(hide);
        animate().cancel();
        shortcuts.setVisibility(entry ? VISIBLE : GONE);
        entry = false;
        setVisibility(VISIBLE);
        setAlpha(reducedMotion(getContext()) ? 1 : 0);
        setTranslationY(reducedMotion(getContext()) ? 0 : -dp(getContext(), 8));
        animate()
                .alpha(1)
                .translationY(0)
                .setDuration(reducedMotion(getContext()) ? 0 : 350)
                .start();
        handler.postDelayed(hide, 5000);
    }
    @Override
    protected void onMeasure(int widthSpec, int heightSpec) {
        int available = MeasureSpec.getSize(widthSpec) - getPaddingLeft() - getPaddingRight();
        float needed = microphone.getPaint().measureText(microphone.getText().toString())
                + camera.getPaint().measureText(camera.getText().toString()) + dp(getContext(), 62);
        boolean wrap = needed > available;
        controls.setOrientation(wrap ? VERTICAL : HORIZONTAL);
        separator.setVisibility(wrap ? GONE : VISIBLE);
        super.onMeasure(widthSpec, heightSpec);
    }
    public void close() {
        handler.removeCallbacksAndMessages(null);
        animate().cancel();
        setVisibility(GONE);
    }
    @Override
    protected void onDetachedFromWindow() {
        close();
        super.onDetachedFromWindow();
    }
}
