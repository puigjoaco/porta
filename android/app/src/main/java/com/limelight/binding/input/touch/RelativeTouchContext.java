package com.limelight.binding.input.touch;

import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.view.View;
import android.view.ViewConfiguration;

import com.limelight.nvstream.NvConnection;
import com.limelight.nvstream.input.MouseButtonPacket;
import com.limelight.preferences.PreferenceConfiguration;

public class RelativeTouchContext implements TouchContext {
    private int lastTouchX = 0;
    private int lastTouchY = 0;
    private int lastMotionX, lastMotionY;
    private int originalTouchX = 0;
    private int originalTouchY = 0;
    private long originalTouchTime = 0;
    private boolean cancelled;
    private boolean confirmedMove;
    private boolean confirmedDrag;
    private boolean confirmedLongPress;
    private boolean doubleTap;
    private long lastTapTime;
    private int lastTapX, lastTapY;
    private long lastLeftReleaseTime;
    private long dragPressTime;
    private int pendingDragX, pendingDragY;
    private boolean pendingDragMoved;
    private boolean confirmedScroll;
    private double distanceMoved;
    private double xFactor, yFactor;
    private int pointerCount;
    private int maxPointerCountInGesture;

    private final NvConnection conn;
    private final int actionIndex;
    private final int referenceWidth;
    private final int referenceHeight;
    private final View targetView;
    private final PreferenceConfiguration prefConfig;
    private final Handler handler;
    private final TrackpadMomentum momentum = new TrackpadMomentum();
    private long lastMomentumFrame;
    private double momentumRemainderX, momentumRemainderY;
    private byte pendingTapButton;
    private final int tapMovementThreshold;
    private final int tapDistanceThreshold;
    private final int doubleTapDistanceThreshold;

    private final Runnable momentumFrame = new Runnable() {
        @Override
        public void run() {
            if (!momentum.isActive()) {
                return;
            }
            long now = SystemClock.uptimeMillis();
            TrackpadMomentum.Delta delta = momentum.step(now - lastMomentumFrame);
            lastMomentumFrame = now;
            momentumRemainderX += delta.x;
            momentumRemainderY += delta.y;
            int x = (int) Math.round(momentumRemainderX);
            int y = (int) Math.round(momentumRemainderY);
            momentumRemainderX -= x;
            momentumRemainderY -= y;
            if (x != 0 || y != 0) {
                conn.sendTouchAsMouseMove((short) x, (short) y,
                        (short) targetView.getWidth(), (short) targetView.getHeight());
            }
            if (momentum.isActive()) {
                handler.postDelayed(this, 16);
            }
        }
    };

    private void cancelMomentum() {
        handler.removeCallbacks(momentumFrame);
        momentum.cancel();
        momentumRemainderX = momentumRemainderY = 0;
    }

    private final Runnable dragTimerRunnable = new Runnable() {
        @Override
        public void run() {
            if (cancelled || confirmedDrag || confirmedLongPress || confirmedMove || pointerCount != 1 || maxPointerCountInGesture != 1) return;
            cancelMomentum();
            if (!doubleTap) {
                // A stationary hold is a complete right click, without an earlier left click.
                confirmedLongPress = true;
                conn.sendMouseButtonDown(MouseButtonPacket.BUTTON_RIGHT);
                pendingTapButton = MouseButtonPacket.BUTTON_RIGHT;
                handler.postDelayed(buttonUpRunnables[pendingTapButton - 1], TAP_RELEASE_DELAY);
            } else {
                long remaining = dragPressTime - SystemClock.uptimeMillis();
                if (remaining > 0) {
                    handler.postDelayed(this, remaining);
                    return;
                }
                confirmedDrag = true;
                conn.sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
                if (pendingDragMoved) {
                    touchMoveEvent(pendingDragX, pendingDragY, SystemClock.uptimeMillis());
                }
            }
        }
    };

    // Indexed by MouseButtonPacket.BUTTON_XXX - 1
    private final Runnable[] buttonUpRunnables = new Runnable[] {
            new Runnable() {
                @Override
                public void run() {
                    conn.sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
                    lastLeftReleaseTime = SystemClock.uptimeMillis();
                    pendingTapButton = 0;
                }
            },
            new Runnable() {
                @Override
                public void run() {
                    conn.sendMouseButtonUp(MouseButtonPacket.BUTTON_MIDDLE);
                    pendingTapButton = 0;
                }
            },
            new Runnable() {
                @Override
                public void run() {
                    conn.sendMouseButtonUp(MouseButtonPacket.BUTTON_RIGHT);
                    pendingTapButton = 0;
                }
            },
            new Runnable() {
                @Override
                public void run() {
                    conn.sendMouseButtonUp(MouseButtonPacket.BUTTON_X1);
                    pendingTapButton = 0;
                }
            },
            new Runnable() {
                @Override
                public void run() {
                    conn.sendMouseButtonUp(MouseButtonPacket.BUTTON_X2);
                    pendingTapButton = 0;
                }
            }
    };

    private static final int TAP_TIME_THRESHOLD = 250;
    private static final int DRAG_TIME_THRESHOLD = 600;
    private static final int DOUBLE_TAP_THRESHOLD = 300;
    private static final int DOUBLE_TAP_HOLD_THRESHOLD = 100;
    // KDE/Qt defaults to a 400 ms double-click interval. Wait 450 ms after
    // the first release (50 ms margin), then press before replaying motion.
    // Single taps stay immediate; only a held second tap pays this delay.
    private static final int DOUBLE_TAP_DRAG_RELEASE_INTERVAL = 450;
    // Keep a full 60 Hz polling interval (16.7 ms), with scheduling margin,
    // without adding the old 100 ms hold to event-driven desktop clicks.
    private static final int TAP_RELEASE_DELAY = 20;

    private static final int SCROLL_SPEED_FACTOR = 5;

    public RelativeTouchContext(NvConnection conn, int actionIndex,
                                int referenceWidth, int referenceHeight,
                                View view, PreferenceConfiguration prefConfig)
    {
        this.conn = conn;
        this.actionIndex = actionIndex;
        this.referenceWidth = referenceWidth;
        this.referenceHeight = referenceHeight;
        this.targetView = view;
        this.prefConfig = prefConfig;
        this.handler = new Handler(Looper.getMainLooper());
        ViewConfiguration config = ViewConfiguration.get(view.getContext());
        tapMovementThreshold = config.getScaledTouchSlop();
        // Allow small back-and-forth jitter inside the touch slop before it
        // counts as intentional movement accumulated over the whole gesture.
        tapDistanceThreshold = tapMovementThreshold * 3;
        doubleTapDistanceThreshold = config.getScaledDoubleTapSlop();
    }

    @Override
    public int getActionIndex()
    {
        return actionIndex;
    }

    private boolean isWithinTapBounds(int touchX, int touchY)
    {
        int xDelta = Math.abs(touchX - originalTouchX);
        int yDelta = Math.abs(touchY - originalTouchY);
        return xDelta <= tapMovementThreshold &&
                yDelta <= tapMovementThreshold;
    }

    private boolean isTap(long eventTime)
    {
        if (confirmedDrag || confirmedLongPress || confirmedMove || confirmedScroll || pendingDragMoved) {
            return false;
        }

        // If this input wasn't the last finger down, do not report
        // a tap. This ensures we don't report duplicate taps for each
        // finger on a multi-finger tap gesture
        if (actionIndex + 1 != maxPointerCountInGesture) {
            return false;
        }

        long timeDelta = eventTime - originalTouchTime;
        return isWithinTapBounds(lastTouchX, lastTouchY) && timeDelta <= TAP_TIME_THRESHOLD;
    }

    private byte getMouseButtonIndex()
    {
        if (actionIndex == 1) {
            return MouseButtonPacket.BUTTON_RIGHT;
        }
        else {
            return MouseButtonPacket.BUTTON_LEFT;
        }
    }

    @Override
    public boolean touchDownEvent(int eventX, int eventY, long eventTime, boolean isNewFinger)
    {
        cancelMomentum();
        // Get the view dimensions to scale inputs on this touch
        boolean portraitRelative = !prefConfig.absoluteMouseMode && targetView.getHeight() > targetView.getWidth();
        xFactor = (portraitRelative ? referenceHeight : referenceWidth) / (double)targetView.getWidth();
        yFactor = portraitRelative ? xFactor : referenceHeight / (double)targetView.getHeight();

        originalTouchX = lastTouchX = eventX;
        originalTouchY = lastTouchY = eventY;
        lastMotionX = eventX;
        lastMotionY = eventY;
        momentum.addSample(eventX, eventY, eventTime);

        if (isNewFinger) {
            maxPointerCountInGesture = pointerCount;
            originalTouchTime = eventTime;
            doubleTap = actionIndex == 0 && pointerCount == 1 &&
                    lastTapTime != 0 && eventTime - lastTapTime <= DOUBLE_TAP_THRESHOLD &&
                    Math.hypot(eventX - lastTapX, eventY - lastTapY) <= doubleTapDistanceThreshold;
            pendingDragX = eventX;
            pendingDragY = eventY;
            pendingDragMoved = false;
            dragPressTime = Math.max(SystemClock.uptimeMillis() + DOUBLE_TAP_HOLD_THRESHOLD,
                    lastLeftReleaseTime + DOUBLE_TAP_DRAG_RELEASE_INTERVAL);
            lastTapTime = 0;
            cancelled = confirmedDrag = confirmedLongPress = confirmedMove = confirmedScroll = false;
            distanceMoved = 0;

            if (actionIndex == 0) {
                // Start the timer for engaging a drag
                startDragTimer();
            }
        }

        return true;
    }

    @Override
    public void touchUpEvent(int eventX, int eventY, long eventTime)
    {
        if (cancelled) {
            return;
        }

        // Cancel the drag timer
        cancelDragTimer();

        byte buttonIndex = getMouseButtonIndex();

        if (confirmedDrag) {
            cancelMomentum();
            // Raise the button after a drag
            conn.sendMouseButtonUp(buttonIndex);
            lastLeftReleaseTime = SystemClock.uptimeMillis();
            confirmedDrag = false;
        }
        else if (isTap(eventTime))
        {
            cancelMomentum();
            if (maxPointerCountInGesture == 1) {
                lastTapTime = eventTime;
                lastTapX = eventX;
                lastTapY = eventY;
            }
            // Lower the mouse button
            conn.sendMouseButtonDown(buttonIndex);
            pendingTapButton = buttonIndex;

            // Briefly hold the button for apps that poll its state.
            Runnable buttonUpRunnable = buttonUpRunnables[buttonIndex - 1];
            handler.removeCallbacks(buttonUpRunnable);
            handler.postDelayed(buttonUpRunnable, TAP_RELEASE_DELAY);
        }
        else if (actionIndex == 0 && prefConfig.absoluteMouseMode && confirmedMove &&
                maxPointerCountInGesture == 1 && !confirmedScroll && !confirmedLongPress && !doubleTap && pendingTapButton == 0 &&
                momentum.start(eventTime)) {
            lastMomentumFrame = SystemClock.uptimeMillis();
            handler.postDelayed(momentumFrame, 16);
        }
        else {
            cancelMomentum();
        }
    }

    private void startDragTimer() {
        cancelDragTimer();
        handler.postDelayed(dragTimerRunnable, doubleTap ?
                Math.max(0, dragPressTime - SystemClock.uptimeMillis()) : DRAG_TIME_THRESHOLD);
    }

    private void cancelDragTimer() {
        handler.removeCallbacks(dragTimerRunnable);
    }

    private void checkForConfirmedMove(int eventX, int eventY) {
        // If we've already confirmed something, get out now
        if (confirmedMove || confirmedDrag) {
            return;
        }

        // If it leaves the tap bounds before the drag time expires, it's a move.
        if (!isWithinTapBounds(eventX, eventY)) {
            confirmedMove = true;
            cancelDragTimer();
            return;
        }

        // Check if we've exceeded the maximum distance moved
        distanceMoved += Math.hypot(eventX - lastMotionX, eventY - lastMotionY);
        if (distanceMoved >= tapDistanceThreshold) {
            confirmedMove = true;
            cancelDragTimer();
            return;
        }
    }

    private void checkForConfirmedScroll() {
        // Enter scrolling mode if we've already left the tap zone
        // and we have 2 fingers on screen. Leave scroll mode if
        // we no longer have 2 fingers on screen
        confirmedScroll = (actionIndex == 0 && pointerCount == 2 && confirmedMove && !confirmedDrag);
    }

    @Override
    public boolean touchMoveEvent(int eventX, int eventY, long eventTime)
    {
        if (cancelled || confirmedLongPress) {
            return true;
        }

        if (doubleTap && !confirmedDrag) {
            // Leave the remote cursor on the first tap's target until its
            // double-click window closes. Replay the net displacement after down.
            pendingDragX = eventX;
            pendingDragY = eventY;
            pendingDragMoved |= !isWithinTapBounds(eventX, eventY);
            return true;
        }

        if (actionIndex == 0 && pointerCount == 1 && maxPointerCountInGesture == 1 && !confirmedDrag) {
            momentum.addSample(eventX, eventY, eventTime);
        }

        if (eventX != lastMotionX || eventY != lastMotionY) {
            checkForConfirmedMove(eventX, eventY);
            lastMotionX = eventX;
            lastMotionY = eventY;
            checkForConfirmedScroll();
        }

        if (eventX != lastTouchX || eventY != lastTouchY)
        {

            // Hold desktop tap jitter until a move is confirmed, so a tap cannot move the cursor.
            if (prefConfig.absoluteMouseMode && actionIndex == 0 && pointerCount == 1 &&
                    !confirmedMove && !confirmedDrag) {
                return true;
            }

            // We only send moves and drags for the primary touch point
            if (actionIndex == 0) {
                int deltaX = eventX - lastTouchX;
                int deltaY = eventY - lastTouchY;

                // Remote desktop packets below use the view dimensions as their reference,
                // so their deltas must also be in view pixels. Scaling these to 1280x720
                // first distorts the axes in portrait and loses slow movement to rounding.
                // Keep upstream sensitivity for game input and two-finger scrolling.
                if ((pointerCount == 2 && !confirmedDrag) || !prefConfig.absoluteMouseMode) {
                    deltaX = (int) Math.round((double) Math.abs(deltaX) * xFactor);
                    deltaY = (int) Math.round((double) Math.abs(deltaY) * yFactor);

                    if (eventX < lastTouchX) {
                        deltaX = -deltaX;
                    }
                    if (eventY < lastTouchY) {
                        deltaY = -deltaY;
                    }
                }

                if (pointerCount == 2 && !confirmedDrag) {
                    if (confirmedScroll) {
                        conn.sendMouseHighResScroll((short)(deltaY * SCROLL_SPEED_FACTOR));
                    }
                } else {
                    if (prefConfig.absoluteMouseMode) {
                        conn.sendTouchAsMouseMove(
                                (short) deltaX,
                                (short) deltaY,
                                (short) targetView.getWidth(),
                                (short) targetView.getHeight());
                    }
                    else {
                        conn.sendMouseMove((short) deltaX, (short) deltaY);
                    }
                }

                // If the scaling factor ended up rounding deltas to zero, wait until they are
                // non-zero to update lastTouch that way devices that report small touch events often
                // will work correctly
                if (deltaX != 0) {
                    lastTouchX = eventX;
                }
                if (deltaY != 0) {
                    lastTouchY = eventY;
                }
            }
            else {
                lastTouchX = eventX;
                lastTouchY = eventY;
            }
        }

        return true;
    }

    @Override
    public void cancelTouch() {
        cancelled = true;
        lastTapTime = 0;
        doubleTap = false;
        cancelMomentum();

        // Cancel the drag timer
        cancelDragTimer();

        // If it was a confirmed drag, we'll need to raise the button now
        if (confirmedDrag) {
            conn.sendMouseButtonUp(getMouseButtonIndex());
            lastLeftReleaseTime = SystemClock.uptimeMillis();
            confirmedDrag = false;
        }
        releasePendingTap();
    }

    private void releasePendingTap() {
        if (pendingTapButton != 0) {
            handler.removeCallbacks(buttonUpRunnables[pendingTapButton - 1]);
            conn.sendMouseButtonUp(pendingTapButton);
            if (pendingTapButton == MouseButtonPacket.BUTTON_LEFT) {
                lastLeftReleaseTime = SystemClock.uptimeMillis();
            }
            pendingTapButton = 0;
        }
    }

    @Override
    public boolean isCancelled() {
        return cancelled;
    }

    @Override
    public boolean isDragging() {
        return confirmedDrag && !cancelled;
    }

    @Override
    public void setPointerCount(int pointerCount) {
        // Game broadcasts new-finger counts to every context before accepting the touch.
        // End a polling click from any prior gesture before that finger can move the cursor.
        if (pointerCount > this.pointerCount) {
            releasePendingTap();
        }
        if (pointerCount > 1 && !confirmedDrag) {
            lastTapTime = 0;
            doubleTap = false;
            cancelDragTimer();
        }
        this.pointerCount = pointerCount;
        // Called for every context on any new finger, including the secondary one.
        if (pointerCount > 0) {
            cancelMomentum();
        }

        if (pointerCount > maxPointerCountInGesture) {
            maxPointerCountInGesture = pointerCount;
        }
    }
}
