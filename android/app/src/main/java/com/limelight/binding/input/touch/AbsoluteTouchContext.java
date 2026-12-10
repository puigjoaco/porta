package com.limelight.binding.input.touch;

import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.view.View;
import android.view.ViewConfiguration;

import com.limelight.nvstream.NvConnection;
import com.limelight.nvstream.input.MouseButtonPacket;

public class AbsoluteTouchContext implements TouchContext {
    private int lastTouchDownX = 0;
    private int lastTouchDownY = 0;
    private long lastTouchDownTime = 0;
    private int lastTouchUpX = 0;
    private int lastTouchUpY = 0;
    private long lastTouchUpTime = 0;
    private int lastTouchLocationX = 0;
    private int lastTouchLocationY = 0;
    private boolean cancelled;
    private boolean confirmedLongPress;
    private boolean confirmedTap;
    private boolean pendingTapRelease;
    private boolean pendingRightRelease;
    private boolean doubleTap;
    private boolean lastWasTap;
    private boolean dragFingerSwitched;
    private boolean pendingDragMoved;
    private boolean touchActive;
    private long lastLeftReleaseTime;
    private long dragPressTime;
    private final int touchSlop;
    private final int doubleTapSlop;

    private final Runnable longPressRunnable = new Runnable() {
        @Override
        public void run() {
            if (cancelled || confirmedTap || confirmedLongPress) return;
            cancelTapDownTimer();
            confirmedLongPress = true;
            updatePosition(lastTouchDownX, lastTouchDownY);
            conn.sendMouseButtonDown(MouseButtonPacket.BUTTON_RIGHT);
            pendingRightRelease = true;
            handler.postDelayed(rightButtonUpRunnable, TAP_RELEASE_DELAY);
        }
    };

    private final Runnable tapDownRunnable = new Runnable() {
        @Override
        public void run() {
            if (cancelled || !touchActive || !doubleTap || confirmedTap) return;
            long remaining = dragPressTime - SystemClock.uptimeMillis();
            if (remaining > 0) {
                handler.postDelayed(this, remaining);
                return;
            }
            tapConfirmed();
            if (pendingDragMoved) updatePosition(lastTouchLocationX, lastTouchLocationY);
        }
    };

    private final NvConnection conn;
    private final int actionIndex;
    private final View targetView;
    private final Handler handler;

    private final Runnable leftButtonUpRunnable = new Runnable() {
        @Override
        public void run() {
            pendingTapRelease = false;
            confirmedTap = false;
            conn.sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
            lastLeftReleaseTime = SystemClock.uptimeMillis();
        }
    };

    private final Runnable rightButtonUpRunnable = new Runnable() {
        @Override public void run() {
            pendingRightRelease = false;
            conn.sendMouseButtonUp(MouseButtonPacket.BUTTON_RIGHT);
        }
    };

    private static final int SCROLL_SPEED_FACTOR = 3;

    private static final int LONG_PRESS_TIME_THRESHOLD = 600;

    private static final int DOUBLE_TAP_TIME_THRESHOLD = 300;

    private static final int TOUCH_DOWN_DEAD_ZONE_TIME_THRESHOLD = 100;
    // Match the trackpad: exceed KDE/Qt's default 400 ms double-click interval
    // by 50 ms after release, retaining motion until the drag button is down.
    private static final int DOUBLE_TAP_DRAG_RELEASE_INTERVAL = 450;
    // One 60 Hz polling interval (16.7 ms) plus scheduling margin. This is
    // independent of the dead zone used to recognize double taps and drags.
    private static final int TAP_RELEASE_DELAY = 20;

    public AbsoluteTouchContext(NvConnection conn, int actionIndex, View view)
    {
        this.conn = conn;
        this.actionIndex = actionIndex;
        this.targetView = view;
        this.handler = new Handler(Looper.getMainLooper());
        ViewConfiguration config = ViewConfiguration.get(view.getContext());
        touchSlop = config.getScaledTouchSlop();
        doubleTapSlop = config.getScaledDoubleTapSlop();
    }

    @Override
    public int getActionIndex()
    {
        return actionIndex;
    }

    @Override
    public boolean touchDownEvent(int eventX, int eventY, long eventTime, boolean isNewFinger)
    {
        if (!isNewFinger) {
            // Continue from the cursor's current position when another finger takes over.
            lastTouchLocationX = eventX;
            lastTouchLocationY = eventY;
            dragFingerSwitched = true;
            return true;
        }

        // Finish the previous click before a rapid second tap can become a
        // drag. Its queued release must never release the new gesture.
        releasePendingTap();
        lastTouchLocationX = lastTouchDownX = eventX;
        lastTouchLocationY = lastTouchDownY = eventY;
        doubleTap = lastWasTap && eventTime - lastTouchUpTime <= DOUBLE_TAP_TIME_THRESHOLD &&
                !distanceExceeds(eventX - lastTouchUpX, eventY - lastTouchUpY, doubleTapSlop);
        pendingDragMoved = false;
        touchActive = true;
        dragPressTime = Math.max(SystemClock.uptimeMillis() + TOUCH_DOWN_DEAD_ZONE_TIME_THRESHOLD,
                lastLeftReleaseTime + DOUBLE_TAP_DRAG_RELEASE_INTERVAL);
        lastWasTap = false;
        lastTouchDownTime = eventTime;
        cancelled = confirmedTap = confirmedLongPress = dragFingerSwitched = false;

        if (actionIndex == 0) {
            // Start the timers
            if (doubleTap) startTapDownTimer();
            else startLongPressTimer();
        }

        return true;
    }

    private boolean distanceExceeds(int deltaX, int deltaY, double limit) {
        return Math.sqrt(Math.pow(deltaX, 2) + Math.pow(deltaY, 2)) > limit;
    }

    private void updatePosition(int eventX, int eventY) {
        // We may get values slightly outside our view region on ACTION_HOVER_ENTER and ACTION_HOVER_EXIT.
        // Normalize these to the view size. We can't just drop them because we won't always get an event
        // right at the boundary of the view, so dropping them would result in our cursor never really
        // reaching the sides of the screen.
        eventX = Math.min(Math.max(eventX, 0), targetView.getWidth());
        eventY = Math.min(Math.max(eventY, 0), targetView.getHeight());

        conn.sendTouchAsMousePosition((short)eventX, (short)eventY, (short)targetView.getWidth(), (short)targetView.getHeight());
    }

    @Override
    public void touchUpEvent(int eventX, int eventY, long eventTime)
    {
        if (cancelled) {
            return;
        }
        touchActive = false;

        if (actionIndex == 0) {
            // Cancel the timers
            cancelLongPressTimer();
            cancelTapDownTimer();

            // Raise the mouse buttons that we currently have down
            if (confirmedLongPress) {
                confirmedLongPress = false;
            }
            else if (confirmedTap) {
                lastWasTap = doubleTap && eventTime - lastTouchDownTime <= DOUBLE_TAP_TIME_THRESHOLD &&
                        !distanceExceeds(eventX - lastTouchDownX, eventY - lastTouchDownY, touchSlop);
                conn.sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
                lastLeftReleaseTime = SystemClock.uptimeMillis();
                confirmedTap = false;
            }
            else if (!doubleTap || (!pendingDragMoved &&
                    eventTime - lastTouchDownTime <= DOUBLE_TAP_TIME_THRESHOLD)) {
                // If we get here, this means that the tap completed within the touch down
                // deadzone time. We'll need to send the touch down and up events now at the
                // original touch down position.
                tapConfirmed();
                lastWasTap = true;

                // Briefly hold the button for apps that poll its state.
                handler.removeCallbacks(leftButtonUpRunnable);
                pendingTapRelease = true;
                handler.postDelayed(leftButtonUpRunnable, TAP_RELEASE_DELAY);
            }
        }

        lastTouchLocationX = lastTouchUpX = eventX;
        lastTouchLocationY = lastTouchUpY = eventY;
        lastTouchUpTime = eventTime;
    }

    private void startLongPressTimer() {
        cancelLongPressTimer();
        handler.postDelayed(longPressRunnable, LONG_PRESS_TIME_THRESHOLD);
    }

    private void cancelLongPressTimer() {
        handler.removeCallbacks(longPressRunnable);
    }

    private void startTapDownTimer() {
        cancelTapDownTimer();
        handler.postDelayed(tapDownRunnable, Math.max(0, dragPressTime - SystemClock.uptimeMillis()));
    }

    private void cancelTapDownTimer() {
        handler.removeCallbacks(tapDownRunnable);
    }

    private void releasePendingTap() {
        if (pendingRightRelease) {
            handler.removeCallbacks(rightButtonUpRunnable);
            rightButtonUpRunnable.run();
        }
        if (pendingTapRelease) {
            handler.removeCallbacks(leftButtonUpRunnable);
            leftButtonUpRunnable.run();
        }
    }

    private void tapConfirmed() {
        if (confirmedTap || confirmedLongPress) {
            return;
        }

        confirmedTap = true;
        cancelLongPressTimer();
        cancelTapDownTimer();

        // Left button down at original position
        if (!doubleTap) {
            // Don't reposition for finger down events within the deadzone. This makes double-clicking easier.
            updatePosition(lastTouchDownX, lastTouchDownY);
        }
        conn.sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
    }

    @Override
    public boolean touchMoveEvent(int eventX, int eventY, long eventTime)
    {
        if (cancelled || confirmedLongPress) {
            return true;
        }

        if (actionIndex == 0) {
            if (doubleTap && !confirmedTap) {
                // Do not reposition onto the second finger or move off the first
                // target before pressing. An early lift cancels an unfinished drag.
                pendingDragMoved |= distanceExceeds(eventX - lastTouchDownX, eventY - lastTouchDownY, touchSlop);
                lastTouchLocationX = eventX;
                lastTouchLocationY = eventY;
                return true;
            }
            if (distanceExceeds(eventX - lastTouchDownX, eventY - lastTouchDownY, touchSlop)) {
                // Moved too far since touch down. Cancel the long press timer.
                cancelLongPressTimer();
            }

            // Ignore motion within the deadzone period after touch down
            if (confirmedTap || distanceExceeds(eventX - lastTouchDownX, eventY - lastTouchDownY, touchSlop)) {
                tapConfirmed();
                if (dragFingerSwitched) {
                    conn.sendTouchAsMouseMove((short)(eventX - lastTouchLocationX),
                            (short)(eventY - lastTouchLocationY),
                            (short)targetView.getWidth(), (short)targetView.getHeight());
                } else {
                    updatePosition(eventX, eventY);
                }
            }
        }
        else if (actionIndex == 1) {
            conn.sendMouseHighResScroll((short)((eventY - lastTouchLocationY) * SCROLL_SPEED_FACTOR));
        }

        lastTouchLocationX = eventX;
        lastTouchLocationY = eventY;

        return true;
    }

    @Override
    public void cancelTouch() {
        cancelled = true;
        touchActive = false;
        lastWasTap = false;

        // Cancel the timers
        cancelLongPressTimer();
        cancelTapDownTimer();

        releasePendingTap();
        // Raise the mouse buttons
        if (confirmedLongPress) {
            confirmedLongPress = false;
        }
        else if (confirmedTap) {
            conn.sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
            lastLeftReleaseTime = SystemClock.uptimeMillis();
            confirmedTap = false;
        }
    }

    @Override
    public boolean isCancelled() {
        return cancelled;
    }

    @Override
    public boolean isDragging() {
        return confirmedTap && !pendingTapRelease && !cancelled;
    }

    @Override
    public void setPointerCount(int pointerCount) {
        if (actionIndex == 0 && pointerCount > 1 && !isDragging()) {
            cancelTouch();
        }
    }
}
