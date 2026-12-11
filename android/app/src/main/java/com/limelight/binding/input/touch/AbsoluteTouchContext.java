package com.limelight.binding.input.touch;

import android.os.Handler;
import android.os.Looper;
import android.view.View;
import android.view.ViewConfiguration;

import com.limelight.nvstream.NvConnection;
import com.limelight.nvstream.input.MouseButtonPacket;

public class AbsoluteTouchContext implements TouchContext {
    private int lastTouchDownX, lastTouchDownY;
    private long lastTouchDownTime;
    private int lastTouchLocationX, lastTouchLocationY;
    private int pendingTapX, pendingTapY;
    private long pendingTapTime;
    private boolean pendingSingleTap;
    private boolean cancelled;
    private boolean confirmedLongPress;
    private boolean confirmedDrag;
    private boolean pendingTapRelease;
    private boolean pendingDoubleClick;
    private boolean pendingRightRelease;
    private boolean doubleTap;
    private boolean dragFingerSwitched;
    private boolean touchActive;
    private final int touchSlop;
    private final int doubleTapSlop;

    private final NvConnection conn;
    private final int actionIndex;
    private final View targetView;
    private final Handler handler;

    private static final int SCROLL_SPEED_FACTOR = 3;
    private static final int LONG_PRESS_TIME_THRESHOLD = 600;
    private static final int TAP_TIME_THRESHOLD = 250;
    // Preserve a full 60 Hz polling interval plus scheduling margin.
    private static final int TAP_RELEASE_DELAY = 20;

    private final Runnable longPressRunnable = new Runnable() {
        @Override public void run() {
            if (cancelled || !touchActive || doubleTap || confirmedDrag || confirmedLongPress) return;
            confirmedLongPress = true;
            updatePosition(lastTouchDownX, lastTouchDownY);
            conn.sendMouseButtonDown(MouseButtonPacket.BUTTON_RIGHT);
            pendingRightRelease = true;
            handler.postDelayed(rightButtonUpRunnable, TAP_RELEASE_DELAY);
        }
    };

    private final Runnable dragRunnable = new Runnable() {
        @Override public void run() {
            if (!cancelled && touchActive && doubleTap && !confirmedDrag) startDrag();
        }
    };

    private final Runnable singleTapRunnable = new Runnable() {
        @Override public void run() {
            if (pendingSingleTap && !cancelled && !doubleTap) flushSingleTap();
        }
    };

    private final Runnable leftButtonUpRunnable = new Runnable() {
        @Override public void run() {
            pendingTapRelease = false;
            conn.sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
            if (pendingDoubleClick) {
                pendingDoubleClick = false;
                click(false);
            }
        }
    };

    private final Runnable rightButtonUpRunnable = new Runnable() {
        @Override public void run() {
            pendingRightRelease = false;
            conn.sendMouseButtonUp(MouseButtonPacket.BUTTON_RIGHT);
        }
    };

    public AbsoluteTouchContext(NvConnection conn, int actionIndex, View view) {
        this.conn = conn;
        this.actionIndex = actionIndex;
        this.targetView = view;
        this.handler = new Handler(Looper.getMainLooper());
        ViewConfiguration config = ViewConfiguration.get(view.getContext());
        touchSlop = config.getScaledTouchSlop();
        doubleTapSlop = config.getScaledDoubleTapSlop();
    }

    @Override
    public int getActionIndex() {
        return actionIndex;
    }

    @Override
    public boolean touchDownEvent(int eventX, int eventY, long eventTime, boolean isNewFinger) {
        if (!isNewFinger) {
            // Rebase the new controlling finger without moving the cursor.
            lastTouchLocationX = eventX;
            lastTouchLocationY = eventY;
            dragFingerSwitched = true;
            return true;
        }

        doubleTap = actionIndex == 0 && pendingSingleTap &&
                eventTime - pendingTapTime <= ViewConfiguration.getDoubleTapTimeout() &&
                !distanceExceeds(eventX - pendingTapX, eventY - pendingTapY, doubleTapSlop);
        if (doubleTap) handler.removeCallbacks(singleTapRunnable);
        else flushSingleTap();
        releasePendingTap();
        lastTouchLocationX = lastTouchDownX = eventX;
        lastTouchLocationY = lastTouchDownY = eventY;
        lastTouchDownTime = eventTime;
        touchActive = true;
        cancelled = confirmedDrag = confirmedLongPress = dragFingerSwitched = false;

        if (actionIndex == 0) {
            handler.postDelayed(doubleTap ? dragRunnable : longPressRunnable,
                    doubleTap ? TAP_TIME_THRESHOLD : LONG_PRESS_TIME_THRESHOLD);
        }
        return true;
    }

    private boolean distanceExceeds(int deltaX, int deltaY, double limit) {
        return Math.hypot(deltaX, deltaY) > limit;
    }

    private void updatePosition(int eventX, int eventY) {
        // Android may report coordinates just outside the view on boundary events.
        eventX = Math.min(Math.max(eventX, 0), targetView.getWidth());
        eventY = Math.min(Math.max(eventY, 0), targetView.getHeight());
        conn.sendTouchAsMousePosition((short) eventX, (short) eventY,
                (short) targetView.getWidth(), (short) targetView.getHeight());
    }

    @Override
    public void touchUpEvent(int eventX, int eventY, long eventTime) {
        if (cancelled) return;
        if (actionIndex == 0) {
            // Resolve a held second tap even when delivery of its timer was delayed.
            if (!confirmedDrag && !confirmedLongPress &&
                    ((doubleTap && eventTime - lastTouchDownTime >= TAP_TIME_THRESHOLD) ||
                            distanceExceeds(eventX - lastTouchDownX, eventY - lastTouchDownY, touchSlop))) {
                startDrag();
                touchMoveEvent(eventX, eventY, eventTime);
            }
            cancelGestureTimers();
            if (confirmedDrag) {
                conn.sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
                confirmedDrag = false;
            } else if (!confirmedLongPress && eventTime - lastTouchDownTime < TAP_TIME_THRESHOLD) {
                if (doubleTap) {
                    updatePosition(pendingTapX, pendingTapY);
                    clearSingleTap();
                    click(true);
                } else {
                    pendingSingleTap = true;
                    pendingTapX = lastTouchDownX;
                    pendingTapY = lastTouchDownY;
                    pendingTapTime = eventTime;
                    handler.postDelayed(singleTapRunnable, ViewConfiguration.getDoubleTapTimeout());
                }
            }
        }
        doubleTap = false;
        touchActive = false;
        lastTouchLocationX = eventX;
        lastTouchLocationY = eventY;
    }

    private void cancelGestureTimers() {
        handler.removeCallbacks(longPressRunnable);
        handler.removeCallbacks(dragRunnable);
    }

    private void clearSingleTap() {
        handler.removeCallbacks(singleTapRunnable);
        pendingSingleTap = false;
    }

    private void flushSingleTap() {
        if (pendingSingleTap) {
            updatePosition(pendingTapX, pendingTapY);
            clearSingleTap();
            click(false);
        }
    }

    private void click(boolean twice) {
        releasePendingTap();
        pendingDoubleClick = twice;
        conn.sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
        pendingTapRelease = true;
        handler.postDelayed(leftButtonUpRunnable, TAP_RELEASE_DELAY);
    }

    private void releasePendingTap() {
        if (pendingRightRelease) {
            handler.removeCallbacks(rightButtonUpRunnable);
            rightButtonUpRunnable.run();
        }
        if (pendingTapRelease) {
            handler.removeCallbacks(leftButtonUpRunnable);
            conn.sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
            if (pendingDoubleClick) {
                conn.sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
                conn.sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
                pendingDoubleClick = false;
            }
            pendingTapRelease = false;
        }
    }

    private void startDrag() {
        if (confirmedDrag || confirmedLongPress) return;
        // Keep the first tap's target when the second finger lands nearby.
        updatePosition(doubleTap ? pendingTapX : lastTouchDownX,
                doubleTap ? pendingTapY : lastTouchDownY);
        clearSingleTap();
        cancelGestureTimers();
        confirmedDrag = true;
        conn.sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
    }

    @Override
    public boolean touchMoveEvent(int eventX, int eventY, long eventTime) {
        if (cancelled || confirmedLongPress) return true;
        if (actionIndex == 0) {
            boolean moved = distanceExceeds(eventX - lastTouchDownX, eventY - lastTouchDownY, touchSlop);
            if (!confirmedDrag && (moved || (doubleTap && eventTime - lastTouchDownTime >= TAP_TIME_THRESHOLD))) {
                startDrag();
            }
            if (confirmedDrag) {
                if (dragFingerSwitched) {
                    conn.sendTouchAsMouseMove((short) (eventX - lastTouchLocationX),
                            (short) (eventY - lastTouchLocationY),
                            (short) targetView.getWidth(), (short) targetView.getHeight());
                } else {
                    updatePosition(eventX, eventY);
                }
            }
        } else if (actionIndex == 1) {
            conn.sendMouseHighResScroll((short) ((eventY - lastTouchLocationY) * SCROLL_SPEED_FACTOR));
        }
        lastTouchLocationX = eventX;
        lastTouchLocationY = eventY;
        return true;
    }

    @Override
    public void cancelTouch() {
        cancelled = true;
        touchActive = false;
        doubleTap = false;
        clearSingleTap();
        cancelGestureTimers();
        releasePendingTap();
        confirmedLongPress = false;
        if (confirmedDrag) {
            conn.sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
            confirmedDrag = false;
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
        if (actionIndex == 0 && pointerCount > 1 && !isDragging()) {
            flushSingleTap();
            cancelTouch();
        }
    }
}
