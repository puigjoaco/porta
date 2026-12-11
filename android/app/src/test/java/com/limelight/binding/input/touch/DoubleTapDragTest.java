package com.limelight.binding.input.touch;

import android.os.Looper;
import android.os.SystemClock;
import android.view.View;
import android.view.ViewConfiguration;

import com.limelight.nvstream.NvConnection;
import com.limelight.nvstream.input.MouseButtonPacket;
import com.limelight.preferences.PreferenceConfiguration;

import org.junit.Test;
import org.junit.runner.RunWith;
import org.mockito.InOrder;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.RuntimeEnvironment;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.LooperMode;

import java.time.Duration;

import static org.junit.Assert.*;
import static org.mockito.Mockito.*;
import static org.robolectric.Shadows.shadowOf;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 28, qualifiers = "600dpi")
@LooperMode(LooperMode.Mode.PAUSED)
public class DoubleTapDragTest {
    private NvConnection connection;
    private static final byte LEFT = MouseButtonPacket.BUTTON_LEFT;
    private static final byte RIGHT = MouseButtonPacket.BUTTON_RIGHT;

    private TouchContext context(boolean trackpad) {
        connection = mock(NvConnection.class);
        View view = new View(RuntimeEnvironment.getApplication());
        view.layout(0, 0, 1440, 3120);
        assertEquals(600, view.getResources().getDisplayMetrics().densityDpi);
        assertTrue(ViewConfiguration.get(view.getContext()).getScaledDoubleTapSlop() >= 300);
        PreferenceConfiguration prefs = new PreferenceConfiguration();
        prefs.absoluteMouseMode = true;
        return trackpad ? new RelativeTouchContext(connection, 0, 1280, 720, view, prefs) :
                new AbsoluteTouchContext(connection, 0, view);
    }

    private void idle(long millis) {
        shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(millis));
    }

    private void down(TouchContext touch, int x, int y) {
        touch.setPointerCount(1);
        touch.touchDownEvent(x, y, SystemClock.uptimeMillis(), true);
    }

    private void up(TouchContext touch, int x, int y) {
        touch.touchUpEvent(x, y, SystemClock.uptimeMillis());
        touch.setPointerCount(0);
    }

    private void firstTap(TouchContext touch) {
        down(touch, 400, 400);
        idle(30);
        up(touch, 400, 400);
        verifyNoInteractions(connection);
    }

    private void verifyTarget(InOrder order, boolean trackpad) {
        if (!trackpad) order.verify(connection).sendTouchAsMousePosition(
                (short)400, (short)400, (short)1440, (short)3120);
    }

    @Test public void singleTapSendsExactlyOneClickAfterThePlatformTimeout() {
        for (boolean trackpad : new boolean[]{true, false}) {
            TouchContext touch = context(trackpad);
            firstTap(touch);
            idle(ViewConfiguration.getDoubleTapTimeout() - 1);
            verifyNoInteractions(connection);
            idle(1);
            verify(connection).sendMouseButtonDown(LEFT);
            verify(connection, never()).sendMouseButtonUp(LEFT);
            idle(20);
            InOrder order = inOrder(connection);
            verifyTarget(order, trackpad);
            order.verify(connection).sendMouseButtonDown(LEFT);
            order.verify(connection).sendMouseButtonUp(LEFT);
            idle(1000);
            verifyNoMoreInteractions(connection);
        }
    }

    @Test public void twoReleasedTapsSendTwoClicksOnlyAfterTheSecondRelease() {
        for (boolean trackpad : new boolean[]{true, false}) {
            TouchContext touch = context(trackpad);
            firstTap(touch);
            idle(100);
            down(touch, 700, 400); // 12.7 mm apart at 600 dpi, still inside double-tap slop.
            idle(30);
            verifyNoInteractions(connection);
            up(touch, 700, 400);
            idle(40);
            InOrder order = inOrder(connection);
            verifyTarget(order, trackpad);
            for (int i = 0; i < 2; i++) {
                order.verify(connection).sendMouseButtonDown(LEFT);
                order.verify(connection).sendMouseButtonUp(LEFT);
            }
            idle(1000);
            assertFalse(touch.isDragging());
            verifyNoMoreInteractions(connection);
        }
    }

    @Test public void secondHoldConsumesBothTapsAndPressesOnlyOnceUntilLift() {
        for (boolean trackpad : new boolean[]{true, false}) {
            TouchContext touch = context(trackpad);
            firstTap(touch);
            idle(100);
            down(touch, 700, 400);
            idle(249);
            assertFalse(touch.isDragging());
            verifyNoInteractions(connection);
            idle(1);
            assertTrue(touch.isDragging());
            idle(700); // Neither the first-tap deadline nor the right-click timer may fire.
            touch.touchMoveEvent(800, 450, SystemClock.uptimeMillis());
            up(touch, 800, 450);
            InOrder order = inOrder(connection);
            verifyTarget(order, trackpad);
            order.verify(connection).sendMouseButtonDown(LEFT);
            if (trackpad) order.verify(connection).sendTouchAsMouseMove(
                    (short)100, (short)50, (short)1440, (short)3120);
            else order.verify(connection).sendTouchAsMousePosition(
                    (short)800, (short)450, (short)1440, (short)3120);
            order.verify(connection).sendMouseButtonUp(LEFT);
            idle(1000);
            verifyNoMoreInteractions(connection);
        }
    }

    @Test public void secondMotionStartsDragImmediatelyBeforeSendingTheMotion() {
        for (boolean trackpad : new boolean[]{true, false}) {
            TouchContext touch = context(trackpad);
            firstTap(touch);
            down(touch, 700, 400);
            touch.touchMoveEvent(800, 450, SystemClock.uptimeMillis());
            assertTrue(touch.isDragging());
            InOrder order = inOrder(connection);
            verifyTarget(order, trackpad);
            order.verify(connection).sendMouseButtonDown(LEFT);
            if (trackpad) order.verify(connection).sendTouchAsMouseMove(
                    (short)100, (short)50, (short)1440, (short)3120);
            else order.verify(connection).sendTouchAsMousePosition(
                    (short)800, (short)450, (short)1440, (short)3120);
            touch.cancelTouch();
            touch.cancelTouch();
            order.verify(connection).sendMouseButtonUp(LEFT);
            idle(1000);
            verifyNoMoreInteractions(connection);
        }
    }

    @Test public void secondTapNearTheFirstDeadlineStillGetsItsFullDecisionWindow() {
        for (boolean trackpad : new boolean[]{true, false}) {
            TouchContext touch = context(trackpad);
            firstTap(touch);
            idle(ViewConfiguration.getDoubleTapTimeout() - 1);
            down(touch, 400, 400);
            idle(249);
            verifyNoInteractions(connection);
            up(touch, 400, 400);
            idle(1000);
            verify(connection, times(2)).sendMouseButtonDown(LEFT);
            verify(connection, times(2)).sendMouseButtonUp(LEFT);
            verify(connection, never()).sendMouseButtonDown(RIGHT);
        }
    }

    @Test public void cancellingEitherUndecidedStageDropsAllTimersAndClicks() {
        for (boolean trackpad : new boolean[]{true, false}) {
            for (boolean secondDown : new boolean[]{false, true}) {
                TouchContext touch = context(trackpad);
                firstTap(touch);
                if (secondDown) down(touch, 400, 400);
                touch.cancelTouch();
                touch.cancelTouch();
                idle(1000);
                verifyNoInteractions(connection);
                // A reset context accepts a fresh ordinary tap.
                firstTap(touch);
                idle(ViewConfiguration.getDoubleTapTimeout() + 20);
                verify(connection).sendMouseButtonDown(LEFT);
                verify(connection).sendMouseButtonUp(LEFT);
            }
        }
    }

    @Test public void newFingerFlushesTheFirstTapBeforeTheMultiFingerGesture() {
        for (boolean trackpad : new boolean[]{true, false}) {
            TouchContext touch = context(trackpad);
            firstTap(touch);
            down(touch, 400, 400);
            touch.setPointerCount(2);
            InOrder order = inOrder(connection);
            verifyTarget(order, trackpad);
            order.verify(connection).sendMouseButtonDown(LEFT);
            order.verify(connection).sendMouseButtonUp(LEFT);
            if (trackpad) {
                touch.touchMoveEvent(400, 530, SystemClock.uptimeMillis());
                order.verify(connection).sendMouseHighResScroll(anyShort());
            }
            touch.cancelTouch();
            idle(1000);
            verifyNoMoreInteractions(connection);
        }
    }

    @Test public void aDistantSecondTouchFlushesTheFirstTapAndStartsAnIndependentHold() {
        for (boolean trackpad : new boolean[]{true, false}) {
            TouchContext touch = context(trackpad);
            firstTap(touch);
            down(touch, 1200, 1200);
            verify(connection).sendMouseButtonDown(LEFT);
            verify(connection).sendMouseButtonUp(LEFT);
            idle(600);
            verify(connection).sendMouseButtonDown(RIGHT);
            verify(connection, times(1)).sendMouseButtonDown(LEFT);
            touch.cancelTouch();
        }
    }

    @Test public void highDensitySingleHoldAllowsJitterAndRightClicksAt600ms() {
        for (boolean trackpad : new boolean[]{true, false}) {
            TouchContext touch = context(trackpad);
            down(touch, 400, 400);
            idle(100);
            touch.touchMoveEvent(420, 400, SystemClock.uptimeMillis());
            idle(499);
            verifyNoInteractions(connection);
            idle(1);
            idle(20);
            up(touch, 420, 400);
            InOrder order = inOrder(connection);
            verifyTarget(order, trackpad);
            order.verify(connection).sendMouseButtonDown(RIGHT);
            order.verify(connection).sendMouseButtonUp(RIGHT);
            idle(1000);
            verifyNoMoreInteractions(connection);
        }
    }
}
