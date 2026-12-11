package com.limelight.binding.input.touch;

import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.view.View;
import android.view.ViewConfiguration;

import com.limelight.nvstream.NvConnection;
import com.limelight.nvstream.input.MouseButtonPacket;
import com.limelight.preferences.PreferenceConfiguration;

import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.mockito.MockedConstruction;
import org.mockito.MockedStatic;
import org.mockito.ArgumentCaptor;

import static org.mockito.Mockito.*;

public class RelativeTouchContextTest {
    private MockedStatic<Looper> looper;
    private MockedConstruction<Handler> handlers;
    private MockedStatic<SystemClock> clock;
    private MockedStatic<ViewConfiguration> configurations;
    private NvConnection connection;
    private View view;

    @Before public void setUp() {
        looper = mockStatic(Looper.class);
        handlers = mockConstruction(Handler.class);
        clock = mockStatic(SystemClock.class);
        configurations = mockStatic(ViewConfiguration.class);
        ViewConfiguration config = mock(ViewConfiguration.class);
        when(config.getScaledTouchSlop()).thenReturn(8);
        when(config.getScaledDoubleTapSlop()).thenReturn(100);
        configurations.when(() -> ViewConfiguration.get(any())).thenReturn(config);
        configurations.when(ViewConfiguration::getDoubleTapTimeout).thenReturn(300);
        connection = mock(NvConnection.class);
        view = mock(View.class);
    }

    @After public void tearDown() {
        handlers.close();
        configurations.close();
        clock.close();
        looper.close();
    }

    private RelativeTouchContext context(int width, int height, boolean desktop) {
        when(view.getWidth()).thenReturn(width);
        when(view.getHeight()).thenReturn(height);
        PreferenceConfiguration prefs = new PreferenceConfiguration();
        prefs.absoluteMouseMode = desktop;
        RelativeTouchContext context = new RelativeTouchContext(connection, 0, 1280, 720, view, prefs);
        context.setPointerCount(1);
        context.touchDownEvent(400, 400, 1000, true);
        return context;
    }

    @Test public void desktopDiagonalUsesViewPixelsInBothOrientations() {
        for (int[] size : new int[][] {{1440, 3120}, {3120, 1440}, {1080, 2400}, {1920, 1080}}) {
            RelativeTouchContext context = context(size[0], size[1], true);
            context.touchMoveEvent(500, 500, 1100);
            verify(connection).sendTouchAsMouseMove((short)100, (short)100,
                    (short)size[0], (short)size[1]);
            verifyNoMoreInteractions(connection);
            reset(connection);
        }
    }

    @Test public void desktopSlowMotionAndReversalLoseNoPixels() {
        RelativeTouchContext context = context(1440, 3120, true);
        context.touchMoveEvent(500, 500, 1001);
        for (int i = 1; i <= 10; i++) {
            context.touchMoveEvent(500 + i, 500 + i, 1010 + i);
        }
        verify(connection, times(10)).sendTouchAsMouseMove((short)1, (short)1,
                (short)1440, (short)3120);
        context.touchMoveEvent(500, 500, 1100);
        verify(connection).sendTouchAsMouseMove((short)100, (short)100,
                (short)1440, (short)3120);
        verify(connection).sendTouchAsMouseMove((short)-10, (short)-10,
                (short)1440, (short)3120);
        verifyNoMoreInteractions(connection);
    }

    @Test public void liftingAndReplacingFingerDoesNotMoveCursor() {
        RelativeTouchContext context = context(1440, 3120, true);
        context.touchMoveEvent(500, 500, 1100);
        context.touchUpEvent(500, 500, 1200);
        context.touchDownEvent(900, 1500, 1300, true);
        context.touchMoveEvent(930, 1530, 1310);
        verify(connection).sendTouchAsMouseMove((short)100, (short)100, (short)1440, (short)3120);
        verify(connection).sendTouchAsMouseMove((short)30, (short)30, (short)1440, (short)3120);
        verifyNoMoreInteractions(connection);
    }

    @Test public void stationaryTapClicksAtExistingCursor() {
        RelativeTouchContext context = context(1440, 3120, true);
        context.touchUpEvent(400, 400, 1100);
        verifyNoInteractions(connection);
        singleTapTimer().run();
        verify(connection).sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
        verifyNoMoreInteractions(connection);
    }

    @Test public void tapJitterNeverMovesCursor() {
        RelativeTouchContext context = context(1440, 3120, true);
        context.touchMoveEvent(405, 405, 1020);
        context.touchMoveEvent(402, 402, 1040);
        context.touchUpEvent(402, 402, 1050);
        verifyNoInteractions(connection);
        singleTapTimer().run();
        verify(connection).sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
        verifyNoMoreInteractions(connection);
        verify(handlers.constructed().get(0), never()).postDelayed(any(), eq(16L));
    }

    @Test public void tapReleasesAfterOnePollingIntervalInBothModes() {
        for (boolean desktop : new boolean[] {true, false}) {
            RelativeTouchContext touch = context(1920, 1080, desktop);
            touch.touchUpEvent(400, 400, 1050);
            verifyNoInteractions(connection);
            singleTapTimer().run();
            ArgumentCaptor<Runnable> release = ArgumentCaptor.forClass(Runnable.class);
            Handler handler = handlers.constructed().get(handlers.constructed().size() - 1);
            verify(handler).postDelayed(release.capture(), eq(20L));
            verify(connection, never()).sendMouseButtonUp(anyByte());
            release.getValue().run();
            org.mockito.InOrder order = inOrder(connection);
            order.verify(connection).sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
            order.verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
            verifyNoMoreInteractions(connection);
            reset(connection);
        }
    }

    @Test public void rapidDoubleTapSendsBothClicksOnlyAfterSecondRelease() {
        RelativeTouchContext touch = context(1920, 1080, true);
        touch.touchUpEvent(400, 400, 1005);
        touch.setPointerCount(0);
        touch.setPointerCount(1);
        touch.touchDownEvent(400, 400, 1010, true);
        verifyNoInteractions(connection);
        touch.touchUpEvent(400, 400, 1015);
        ArgumentCaptor<Runnable> release = ArgumentCaptor.forClass(Runnable.class);
        verify(handlers.constructed().get(0)).postDelayed(release.capture(), eq(20L));
        release.getValue().run();
        release.getValue().run();
        org.mockito.InOrder order = inOrder(connection);
        order.verify(connection).sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
        order.verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
        order.verify(connection).sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
        order.verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
        verifyNoMoreInteractions(connection);
    }

    private Runnable singleTapTimer() {
        ArgumentCaptor<Runnable> timer = ArgumentCaptor.forClass(Runnable.class);
        verify(handlers.constructed().get(handlers.constructed().size() - 1))
                .postDelayed(timer.capture(), eq(300L));
        return timer.getValue();
    }

    private void flick(RelativeTouchContext context) {
        context.touchMoveEvent(450, 400, 1020);
        context.touchMoveEvent(500, 400, 1040);
        context.touchUpEvent(500, 400, 1040);
        context.setPointerCount(0);
    }

    private Runnable frame() {
        ArgumentCaptor<Runnable> frame = ArgumentCaptor.forClass(Runnable.class);
        verify(handlers.constructed().get(0), atLeastOnce()).postDelayed(frame.capture(), eq(16L));
        return frame.getValue();
    }

    @Test public void flickContinuesAfterLiftAndNewFingerCancelsIt() {
        RelativeTouchContext context = context(1440, 3120, true);
        when(SystemClock.uptimeMillis()).thenReturn(2000L, 2016L);
        flick(context);
        clearInvocations(connection);
        Runnable frame = frame();
        frame.run();
        verify(connection).sendTouchAsMouseMove((short)39, (short)0, (short)1440, (short)3120);
        context.setPointerCount(1);
        context.touchDownEvent(900, 900, 1100, true);
        clearInvocations(connection);
        frame.run();
        verifyNoInteractions(connection);
    }

    @Test public void pauseBeforeLiftDoesNotStartAnimation() {
        RelativeTouchContext context = context(1440, 3120, true);
        context.touchMoveEvent(450, 400, 1020);
        context.touchMoveEvent(500, 400, 1040);
        context.touchUpEvent(500, 400, 1100);
        verify(handlers.constructed().get(0), never()).postDelayed(any(), eq(16L));
    }

    @Test public void multiFingerGestureCannotGlideAfterReturningToOneFinger() {
        RelativeTouchContext context = context(1440, 3120, true);
        context.setPointerCount(2);
        context.touchMoveEvent(450, 400, 1020);
        context.setPointerCount(1);
        context.touchMoveEvent(500, 400, 1040);
        context.touchUpEvent(500, 400, 1040);
        verify(handlers.constructed().get(0), never()).postDelayed(any(), eq(16L));
    }

    @Test public void cancellationRemovesQueuedMomentumAndStopsItsCallback() {
        RelativeTouchContext context = context(1440, 3120, true);
        flick(context);
        Runnable frame = frame();
        clearInvocations(connection);
        context.cancelTouch();
        frame.run();
        verifyNoInteractions(connection);
        verify(handlers.constructed().get(0), atLeastOnce()).removeCallbacks(frame);
    }

    @Test public void secondaryFingerImmediatelyStopsAnExistingGlide() {
        RelativeTouchContext context = context(1440, 3120, true);
        flick(context);
        Runnable frame = frame();
        clearInvocations(connection);
        context.setPointerCount(2);
        frame.run();
        verifyNoInteractions(connection);
    }

    @Test public void newGestureReleasesPendingTapBeforeAllowingInertia() {
        RelativeTouchContext context = context(1440, 3120, true);
        context.touchUpEvent(400, 400, 1010);
        context.setPointerCount(0);
        context.setPointerCount(1);
        context.touchDownEvent(400, 400, 1420, true);
        context.touchMoveEvent(450, 400, 1440);
        context.touchMoveEvent(500, 400, 1460);
        context.touchUpEvent(500, 400, 1460);
        verify(handlers.constructed().get(0)).postDelayed(any(), eq(16L));
        context.cancelTouch();
        context.cancelTouch();
        verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
    }

    @Test public void gameModeHoldRightClicksWithoutGlidingOrLeftDrag() {
        RelativeTouchContext context = context(1440, 3120, false);
        ArgumentCaptor<Runnable> timer = ArgumentCaptor.forClass(Runnable.class);
        verify(handlers.constructed().get(0)).postDelayed(timer.capture(), eq(600L));
        timer.getValue().run();
        flick(context);
        context.cancelTouch();
        verify(connection).sendMouseButtonDown(MouseButtonPacket.BUTTON_RIGHT);
        verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_RIGHT);
        verify(connection, never()).sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
        verify(handlers.constructed().get(0), never()).postDelayed(any(), eq(16L));
    }

    @Test public void relativePortraitUsesPortraitReference() {
        RelativeTouchContext context = context(720, 1280, false);
        context.touchMoveEvent(500, 500, 1040);
        verify(connection).sendMouseMove((short)100, (short)100);
        verifyNoMoreInteractions(connection);
    }

    @Test public void relativeTallPortraitUsesOneScaleForBothAxes() {
        RelativeTouchContext context = context(1440, 3120, false);
        context.touchMoveEvent(500, 500, 1040);
        verify(connection).sendMouseMove((short)50, (short)50);
        verifyNoMoreInteractions(connection);
    }

    @Test public void twoFingerTapIsReleasedBeforeAnImmediatePrimaryFlick() {
        RelativeTouchContext primary = context(1440, 3120, true);
        PreferenceConfiguration prefs = new PreferenceConfiguration();
        prefs.absoluteMouseMode = true;
        RelativeTouchContext secondary = new RelativeTouchContext(connection, 1, 1280, 720, view, prefs);
        primary.setPointerCount(2);
        secondary.setPointerCount(2);
        secondary.touchDownEvent(600, 600, 1005, true);
        secondary.touchUpEvent(600, 600, 1010);
        primary.setPointerCount(1);
        secondary.setPointerCount(1);
        primary.touchUpEvent(400, 400, 1015);
        primary.setPointerCount(0);
        secondary.setPointerCount(0);
        verify(connection).sendMouseButtonDown(MouseButtonPacket.BUTTON_RIGHT);
        verify(connection, never()).sendMouseButtonUp(MouseButtonPacket.BUTTON_RIGHT);
        ArgumentCaptor<Runnable> release = ArgumentCaptor.forClass(Runnable.class);
        verify(handlers.constructed().get(1)).postDelayed(release.capture(), eq(20L));
        clearInvocations(handlers.constructed().get(1));

        primary.setPointerCount(1);
        secondary.setPointerCount(1);
        primary.touchDownEvent(400, 400, 1020, true);
        primary.touchMoveEvent(450, 400, 1040);
        primary.touchMoveEvent(500, 400, 1060);
        primary.touchUpEvent(500, 400, 1060);
        org.mockito.InOrder order = inOrder(connection);
        order.verify(connection).sendMouseButtonDown(MouseButtonPacket.BUTTON_RIGHT);
        order.verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_RIGHT);
        order.verify(connection, times(2)).sendTouchAsMouseMove((short)50, (short)0, (short)1440, (short)3120);
        verify(handlers.constructed().get(1)).removeCallbacks(release.getValue());
        secondary.cancelTouch();
        verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_RIGHT);
        verify(handlers.constructed().get(0)).postDelayed(any(), eq(16L));
    }

    @Test public void gameModeRetainsUpstreamSensitivity() {
        RelativeTouchContext context = context(1920, 1080, false);
        context.touchMoveEvent(550, 550, 1100);
        verify(connection).sendMouseMove((short)100, (short)100);
        verifyNoMoreInteractions(connection);
    }

    @Test public void desktopTwoFingerScrollRetainsUpstreamSensitivity() {
        RelativeTouchContext context = context(1440, 3120, true);
        context.setPointerCount(2);
        context.touchMoveEvent(400, 530, 1100);
        verify(connection).sendMouseHighResScroll((short)150);
        verifyNoMoreInteractions(connection);
    }
    @Test public void desktopHoldClicksRightAt600msAndNeverMovesOrDrags() {
        RelativeTouchContext touch = context(1440, 3120, true);
        ArgumentCaptor<Runnable> hold = ArgumentCaptor.forClass(Runnable.class);
        Handler handler = handlers.constructed().get(0);
        verify(handler).postDelayed(hold.capture(), eq(600L));
        touch.touchMoveEvent(405, 405, 1200);
        hold.getValue().run();
        verify(connection).sendMouseButtonDown(MouseButtonPacket.BUTTON_RIGHT);
        verify(connection, never()).sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
        ArgumentCaptor<Runnable> release = ArgumentCaptor.forClass(Runnable.class);
        verify(handler).postDelayed(release.capture(), eq(20L));
        release.getValue().run();
        touch.touchMoveEvent(600, 600, 1700);
        touch.touchUpEvent(600, 600, 1800);
        verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_RIGHT);
        verifyNoMoreInteractions(connection);
        verify(handler, never()).postDelayed(any(), eq(16L));
    }

    @Test public void desktopDoubleTapHoldDragsLeftUntilLiftAndNeverGlides() {
        RelativeTouchContext touch = context(1440, 3120, true);
        touch.touchUpEvent(400, 400, 1050);
        touch.setPointerCount(0);
        touch.setPointerCount(1);
        touch.touchDownEvent(402, 402, 1150, true);
        Handler handler = handlers.constructed().get(0);
        ArgumentCaptor<Runnable> hold = ArgumentCaptor.forClass(Runnable.class);
        verify(handler).postDelayed(hold.capture(), eq(250L));
        hold.getValue().run();
        touch.touchMoveEvent(502, 502, 1400);
        verify(connection).sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
        verify(connection, never()).sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
        touch.touchUpEvent(502, 502, 1450);
        touch.cancelTouch();
        verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
        verify(connection, never()).sendMouseButtonDown(MouseButtonPacket.BUTTON_RIGHT);
        verify(handler, never()).postDelayed(any(), eq(16L));
    }

    @Test public void secondFingerCancelsLongHoldAndPreservesTwoFingerRightTap() {
        RelativeTouchContext primary = context(1440, 3120, true);
        ArgumentCaptor<Runnable> hold = ArgumentCaptor.forClass(Runnable.class);
        Handler handler = handlers.constructed().get(0);
        verify(handler).postDelayed(hold.capture(), eq(600L));
        primary.setPointerCount(2);
        verify(handler, atLeastOnce()).removeCallbacks(hold.getValue());
        hold.getValue().run(); // A stale callback is harmless too.
        verifyNoInteractions(connection);
        primary.setPointerCount(1);
        primary.touchUpEvent(400, 400, 1200);
        verifyNoInteractions(connection);
    }

    @Test public void movementBeyondHoldToleranceCancelsRightClick() {
        RelativeTouchContext touch = context(1440, 3120, true);
        ArgumentCaptor<Runnable> hold = ArgumentCaptor.forClass(Runnable.class);
        Handler handler = handlers.constructed().get(0);
        verify(handler).postDelayed(hold.capture(), eq(600L));
        touch.touchMoveEvent(425, 400, 1100);
        hold.getValue().run();
        touch.touchUpEvent(425, 400, 1800);
        verify(connection, never()).sendMouseButtonDown(anyByte());
        verify(handler, atLeastOnce()).removeCallbacks(hold.getValue());
    }

}
