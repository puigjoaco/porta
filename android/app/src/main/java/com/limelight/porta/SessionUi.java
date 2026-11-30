package com.limelight.porta;

import android.app.Activity;
import android.content.res.ColorStateList;
import android.graphics.Bitmap;
import android.graphics.RenderEffect;
import android.graphics.Shader;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.view.Gravity;
import android.view.PixelCopy;
import android.view.SurfaceView;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import androidx.appcompat.app.AlertDialog;
import com.google.android.material.button.MaterialButton;
import com.google.android.material.dialog.MaterialAlertDialogBuilder;
import com.google.android.material.loadingindicator.LoadingIndicator;
import com.limelight.R;

/** Owns presentation only; Game continues to own connection and input lifecycles. */
public final class SessionUi {
    public static final class ReconnectPresentation {
        public Bitmap frame;
        public final long startedAt = SystemClock.uptimeMillis();
    }

    private final Activity activity;
    private final FrameLayout layer;
    private final SurfaceView surface;
    private final String name;
    private final Runnable cancel, retry, pairAgain;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private Runnable delayedCard;
    private AlertDialog dialog;
    private ImageView frozenFrame;
    private ReconnectPresentation reconnect;
    private boolean closed;
    private boolean showing;
    private PortaPortal portal;

    public boolean isShowing() { return showing; }

    public SessionUi(Activity activity, FrameLayout layer, SurfaceView surface, String name,
                     Runnable cancel, Runnable retry, Runnable pairAgain) {
        this.activity = activity;
        this.layer = layer;
        this.surface = surface;
        this.name = name == null || name.isEmpty() ? activity.getString(R.string.porta_computer) : name;
        this.cancel = cancel;
        this.retry = retry;
        this.pairAgain = pairAgain;
    }

    private void reset() {
        showing = true;
        handler.removeCallbacksAndMessages(null);
        layer.animate().cancel();
        layer.removeAllViews();
        portal = null;
        layer.setAlpha(1);
        layer.setBackgroundColor(android.graphics.Color.TRANSPARENT);
        layer.setClickable(true);
        layer.setFocusableInTouchMode(true);
        layer.requestFocus();
        ((android.view.inputmethod.InputMethodManager) activity.getSystemService(Activity.INPUT_METHOD_SERVICE))
                .hideSoftInputFromWindow(layer.getWindowToken(), 0);
        layer.setVisibility(View.VISIBLE);
        layer.bringToFront();
        if (dialog != null) { dialog.dismiss(); dialog = null; }
        frozenFrame = null;
    }

    public void connecting() { portal(null); }

    public void failed(SessionFailure.Cause cause) { portal(cause); }

    private void portal(SessionFailure.Cause cause) {
        if (cause != null && portal != null && portal.getParent() == layer) {
            portal.setRetryAction(cause == SessionFailure.Cause.PAIRING_REVOKED ? pairAgain : retry);
            portal.error(failureMessage(cause));
            return;
        }
        reset();
        reconnect = null;
        String route = activity.getIntent().getStringExtra("portaRoute");
        portal = new PortaPortal(activity, name, route == null ? "" : route, null,
                cancel, cause == SessionFailure.Cause.PAIRING_REVOKED ? pairAgain : retry);
        layer.addView(portal, new FrameLayout.LayoutParams(-1, -1));
        if (cause != null) portal.post(() -> portal.error(failureMessage(cause)));
    }

    private String failureMessage(SessionFailure.Cause cause) {
        switch (cause) {
            case SERVICE_UNAVAILABLE: return activity.getString(R.string.porta_service_unavailable, name);
            case PAIRING_REVOKED: return activity.getString(R.string.porta_pair_revoked, name);
            case PORTS_BLOCKED: return activity.getString(R.string.porta_ports_blocked);
            default: return activity.getString(R.string.porta_check_host, name);
        }
    }

    public ReconnectPresentation reconnecting(ReconnectPresentation retained) {
        reset();
        reconnect = retained == null ? new ReconnectPresentation() : retained;
        frozenBackground(reconnect.frame);
        if (retained == null) captureFrame(reconnect);
        delayedCard = () -> {
            if (closed || activity.isFinishing()) return;
            LinearLayout card = PortaViews.column(activity);
            card.setGravity(Gravity.CENTER);
            card.setPadding(PortaViews.dp(activity, 24), PortaViews.dp(activity, 24),
                    PortaViews.dp(activity, 24), PortaViews.dp(activity, 16));
            card.setBackground(PortaViews.background(activity, R.color.porta_surface_container_high, 28));
            LoadingIndicator indicator = PortaViews.loading(activity, 48);
            indicator.setIndicatorSize(PortaViews.dp(activity, 32));
            indicator.setContainerColor(PortaViews.color(activity, R.color.porta_primary_container));
            indicator.setContentDescription(activity.getString(R.string.porta_reconnecting));
            card.addView(indicator, PortaViews.size(activity, 48, 48));
            PortaViews.space(card, 12);
            TextView status = PortaViews.text(activity, activity.getString(R.string.porta_reconnecting), 16, true);
            status.setGravity(Gravity.CENTER);
            status.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
            card.addView(status, PortaViews.size(activity, -1, -2));
            PortaViews.space(card, 16);
            MaterialButton button = PortaViews.button(activity, R.string.porta_cancel, false);
            button.setOnClickListener(v -> cancel.run());
            card.addView(button);
            // Scroll when a short landscape window or 200% text leaves too little height.
            ScrollView scroll = new ScrollView(activity);
            scroll.addView(card);
            int width = Math.min(PortaViews.dp(activity, 240), Math.max(1, layer.getWidth() - PortaViews.dp(activity, 32)));
            FrameLayout.LayoutParams params = new FrameLayout.LayoutParams(width, -2, Gravity.CENTER);
            params.topMargin = params.bottomMargin = PortaViews.dp(activity, 16);
            layer.addView(scroll, params);
            fadeIn(scroll, 250);
        };
        handler.postDelayed(delayedCard, Math.max(0, 300 - (SystemClock.uptimeMillis() - reconnect.startedAt)));
        return reconnect;
    }

    private void frozenBackground(Bitmap bitmap) {
        frozenFrame = new ImageView(activity);
        frozenFrame.setScaleType(ImageView.ScaleType.FIT_CENTER);
        frozenFrame.setBackgroundColor(bitmap == null ? android.graphics.Color.TRANSPARENT : android.graphics.Color.BLACK);
        frozenFrame.setImageBitmap(bitmap);
        if (Build.VERSION.SDK_INT >= 31)
            frozenFrame.setRenderEffect(RenderEffect.createBlurEffect(PortaViews.dp(activity, 7),
                    PortaViews.dp(activity, 7), Shader.TileMode.CLAMP));
        layer.addView(frozenFrame, new FrameLayout.LayoutParams(-1, -1));
        View scrim = new View(activity);
        float dim = activity.getResources().getBoolean(R.bool.porta_is_light) ? .32f : .42f;
        scrim.setBackgroundColor(Math.round(255 * dim) << 24);
        layer.addView(scrim, new FrameLayout.LayoutParams(-1, -1));
    }

    private void captureFrame(ReconnectPresentation presentation) {
        if (Build.VERSION.SDK_INT < 24 || surface.getWidth() == 0 || surface.getHeight() == 0 ||
                !surface.getHolder().getSurface().isValid()) return;
        // Limit transient memory while preserving the aspect ratio on high resolution phones.
        float scale = Math.min(1f, 1280f / Math.max(surface.getWidth(), surface.getHeight()));
        Bitmap bitmap = Bitmap.createBitmap(Math.max(1, (int)(surface.getWidth() * scale)),
                Math.max(1, (int)(surface.getHeight() * scale)), Bitmap.Config.ARGB_8888);
        try {
            PixelCopy.request(surface, bitmap, result -> {
                if (result == PixelCopy.SUCCESS) {
                    presentation.frame = bitmap;
                    if (!closed && frozenFrame != null) frozenFrame.setImageBitmap(bitmap);
                } else bitmap.recycle();
            }, handler);
        } catch (IllegalArgumentException e) { bitmap.recycle(); }
    }

    public void lost() {
        reset();
        ReconnectPresentation last = reconnect == null ? new ReconnectPresentation() : reconnect;
        frozenBackground(last.frame);
        if (last.frame == null) captureFrame(last);
        ImageView icon = PortaViews.image(activity, R.drawable.ic_porta_link_off, 24, 24);
        icon.setImageTintList(ColorStateList.valueOf(PortaViews.color(activity, R.color.porta_error)));
        LinearLayout content = PortaViews.column(activity);
        content.setGravity(Gravity.CENTER);
        content.setPadding(PortaViews.dp(activity, 24), PortaViews.dp(activity, 24),
                PortaViews.dp(activity, 24), PortaViews.dp(activity, 8));
        content.addView(icon);
        PortaViews.space(content, 16);
        TextView title = PortaViews.text(activity, activity.getString(R.string.porta_connection_lost, name), 24, true);
        title.setGravity(Gravity.CENTER);
        content.addView(title, PortaViews.size(activity, -1, -2));
        ScrollView scroll = new ScrollView(activity);
        scroll.addView(content);
        dialog = new MaterialAlertDialogBuilder(activity)
                .setBackground(PortaViews.background(activity, R.color.porta_surface_container_high, 28))
                .setView(scroll)
                .setNegativeButton(R.string.porta_exit, (d, w) -> cancel.run())
                .setPositiveButton(R.string.porta_retry, (d, w) -> retry.run())
                .setCancelable(false).create();
        // The overlay already supplies the specified scrim.
        dialog.setOnShowListener(d -> {
            if (Build.VERSION.SDK_INT >= 22)
                dialog.getWindow().setElevation(activity.getResources().getBoolean(R.bool.porta_is_light)
                        ? PortaViews.dp(activity, 2) : 0);
            dialog.getWindow().clearFlags(android.view.WindowManager.LayoutParams.FLAG_DIM_BEHIND);
            android.widget.Button button = dialog.getButton(AlertDialog.BUTTON_POSITIVE);
            button.setTextColor(PortaViews.color(activity, R.color.porta_on_solid));
            button.setBackgroundTintList(ColorStateList.valueOf(PortaViews.color(activity, R.color.porta_solid)));
            if (button instanceof MaterialButton) ((MaterialButton) button).setCornerRadius(PortaViews.dp(activity, 16));
            button.setPadding(PortaViews.dp(activity, 20), 0, PortaViews.dp(activity, 20), 0);
        });
        dialog.show();
        dialog.getWindow().setSoftInputMode(android.view.WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_HIDDEN);
    }

    public void unsupportedDecoder() {
        hide();
        dialog = new MaterialAlertDialogBuilder(activity)
                .setTitle(R.string.porta_connect_failed).setMessage(R.string.porta_decoder_unsupported)
                .setPositiveButton(R.string.porta_back, (d, w) -> cancel.run())
                .setCancelable(false).show();
    }

    public void hide() {
        showing = false;
        handler.removeCallbacksAndMessages(null);
        layer.animate().cancel();
        Runnable remove = () -> { layer.setVisibility(View.GONE); layer.removeAllViews(); portal = null; };
        if (portal != null && portal.getParent() == layer) portal.through(remove);
        else layer.animate().alpha(0).setDuration(PortaViews.reducedMotion(activity) ? 0 : 150).withEndAction(remove).start();
        reconnect = null;
        if (dialog != null) { dialog.dismiss(); dialog = null; }
    }

    private static void fadeIn(View view, long duration) {
        view.setAlpha(0);
        view.animate().alpha(1).setDuration(PortaViews.reducedMotion(view.getContext()) ? 0 : duration).start();
    }

    public boolean cancelTransition() {
        if(!showing || portal==null || portal.phase()==PortaPortal.Phase.THROUGH)return false;
        portal.close(cancel);return true;
    }

    public void close() {
        closed = true;
        showing = false;
        handler.removeCallbacksAndMessages(null);
        layer.animate().cancel();
        layer.removeAllViews();
        layer.setVisibility(View.GONE);
        if (dialog != null) { dialog.dismiss(); dialog = null; }
    }
}
