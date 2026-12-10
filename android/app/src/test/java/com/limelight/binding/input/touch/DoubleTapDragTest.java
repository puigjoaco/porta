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

    private void firstTap(TouchContext touch) {
        touch.setPointerCount(1);
        touch.touchDownEvent(400, 400, SystemClock.uptimeMillis(), true);
        idle(30);
        touch.touchUpEvent(400, 400, SystemClock.uptimeMillis());
        touch.setPointerCount(0);
        // The single click is already down, without waiting for another tap.
        verify(connection).sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
    }

    private void secondDown(TouchContext touch) {
        touch.setPointerCount(1);
        // 300 physical pixels (12.7 mm at 600 dpi) from the first tap,
        // exercising the requested separation as well as the smaller 5 mm case.
        touch.touchDownEvent(700, 400, SystemClock.uptimeMillis(), true);
    }

    @Test public void secondTapAt300PixelsDragsOnlyAfter450msFromFirstRelease() {
        for (boolean trackpad : new boolean[]{true, false}) {
            TouchContext touch = context(trackpad);
            firstTap(touch);
            idle(20);
            verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
            // Already spend 80 ms of the interval before the second finger down.
            idle(80);
            secondDown(touch);
            clearInvocations(connection);
            idle(369);
            assertFalse(touch.isDragging());
            verifyNoInteractions(connection);
            idle(1);
            assertTrue(touch.isDragging());
            verify(connection).sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
            verifyNoMoreInteractions(connection);
            touch.touchUpEvent(700, 400, SystemClock.uptimeMillis());
            touch.setPointerCount(0);
            verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
        }
    }

    @Test public void motionWaitsThenReplaysAfterLeftDownFromTheOriginalTarget() {
        for (boolean trackpad : new boolean[]{true, false}) {
            TouchContext touch = context(trackpad);
            firstTap(touch);
            idle(20);
            secondDown(touch);
            clearInvocations(connection);
            touch.touchMoveEvent(800, 450, SystemClock.uptimeMillis());
            idle(100);
            touch.touchMoveEvent(840, 480, SystemClock.uptimeMillis());
            idle(349);
            verifyNoInteractions(connection);
            idle(1);
            InOrder order = inOrder(connection);
            order.verify(connection).sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
            if (trackpad) {
                // A second finger landing elsewhere must not move the cursor;
                // only movement since that second down is replayed.
                order.verify(connection).sendTouchAsMouseMove((short)140, (short)80,
                        (short)1440, (short)3120);
            } else {
                order.verify(connection).sendTouchAsMousePosition((short)840, (short)480,
                        (short)1440, (short)3120);
            }
            verifyNoMoreInteractions(connection);
            touch.cancelTouch();
            verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
        }
    }

    @Test public void rapidSecondDownUsesTheActualEarlyReleaseAsItsDeadline() {
        for (boolean trackpad : new boolean[]{true, false}) {
            TouchContext touch = context(trackpad);
            firstTap(touch);
            idle(5); // The polling release has not fired yet.
            secondDown(touch);
            verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
            clearInvocations(connection);
            idle(449);
            verifyNoInteractions(connection);
            idle(1);
            verify(connection).sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
            touch.cancelTouch();
            verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
            idle(50); // The cancelled polling release cannot release the new drag.
            verifyNoMoreInteractions(connection);
        }
    }

    @Test public void earlyLiftOrCancelDiscardsBufferedDragWithoutAClickOrStuckButton() {
        for (boolean trackpad : new boolean[]{true, false}) {
            for (boolean cancel : new boolean[]{false, true}) {
                TouchContext touch = context(trackpad);
                firstTap(touch);
                idle(20);
                secondDown(touch);
                clearInvocations(connection);
                touch.touchMoveEvent(800, 500, SystemClock.uptimeMillis());
                idle(100);
                if (cancel) touch.cancelTouch();
                else touch.touchUpEvent(800, 500, SystemClock.uptimeMillis());
                touch.setPointerCount(0);
                idle(600);
                assertFalse(touch.isDragging());
                verifyNoInteractions(connection);
            }
        }
    }

    @Test public void repeatedAbsoluteHoldMeasuresFromTheMostRecentLeftRelease() {
        TouchContext touch = context(false);
        firstTap(touch);
        idle(20);
        idle(280); // The second down is still within the 300 ms double-tap window.
        secondDown(touch);
        idle(170);
        assertTrue(touch.isDragging());
        idle(20);
        touch.touchUpEvent(700, 400, SystemClock.uptimeMillis());
        touch.setPointerCount(0);
        idle(10);
        secondDown(touch);
        clearInvocations(connection);
        idle(439);
        assertFalse(touch.isDragging());
        verifyNoInteractions(connection);
        idle(1);
        verify(connection).sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
        touch.cancelTouch();
        verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
    }

    @Test public void highDensityHoldAllowsSubMillimeterJitterAndStillRightClicksAt600ms() {
        for (boolean trackpad : new boolean[]{true, false}) {
            TouchContext touch = context(trackpad);
            touch.setPointerCount(1);
            touch.touchDownEvent(400, 400, SystemClock.uptimeMillis(), true);
            idle(100);
            touch.touchMoveEvent(420, 400, SystemClock.uptimeMillis());
            idle(499);
            verifyNoInteractions(connection);
            idle(1);
            verify(connection).sendMouseButtonDown(MouseButtonPacket.BUTTON_RIGHT);
            verify(connection, never()).sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
            idle(20);
            verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_RIGHT);
            touch.touchUpEvent(420, 400, SystemClock.uptimeMillis());
            touch.setPointerCount(0);
        }
    }
}
