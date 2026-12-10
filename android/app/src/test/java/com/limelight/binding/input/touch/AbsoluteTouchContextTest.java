package com.limelight.binding.input.touch;

import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.view.View;
import android.view.ViewConfiguration;
import com.limelight.nvstream.NvConnection;
import com.limelight.nvstream.input.MouseButtonPacket;
import org.junit.Test;
import org.junit.Before;
import org.junit.After;
import org.mockito.ArgumentCaptor;
import org.mockito.InOrder;
import org.mockito.MockedConstruction;
import org.mockito.MockedStatic;
import static org.mockito.Mockito.*;

public class AbsoluteTouchContextTest {
    private MockedStatic<ViewConfiguration> configurations;
    private MockedStatic<SystemClock> clock;

    @Before public void setup() {
        configurations = mockStatic(ViewConfiguration.class);
        ViewConfiguration config = mock(ViewConfiguration.class);
        when(config.getScaledTouchSlop()).thenReturn(8);
        when(config.getScaledDoubleTapSlop()).thenReturn(100);
        configurations.when(() -> ViewConfiguration.get(any())).thenReturn(config);
        clock = mockStatic(SystemClock.class);
    }

    @After public void tearDown() {
        clock.close();
        configurations.close();
    }

    @Test public void shortTapKeepsRecognitionDeadZoneButReleasesAfter20Milliseconds() {
        try (MockedStatic<Looper> looper = mockStatic(Looper.class);
             MockedConstruction<Handler> handlers = mockConstruction(Handler.class)) {
            NvConnection connection = mock(NvConnection.class);
            View view = mock(View.class);
            when(view.getWidth()).thenReturn(1920);
            when(view.getHeight()).thenReturn(1080);
            AbsoluteTouchContext touch = new AbsoluteTouchContext(connection, 0, view);
            touch.touchDownEvent(100, 200, 1000, true);
            touch.touchMoveEvent(102, 202, 1010);
            verifyNoInteractions(connection);
            Handler handler = handlers.constructed().get(0);
            verify(handler, never()).postDelayed(any(), eq(100L));
            verify(handler).postDelayed(any(), eq(600L));
            touch.touchUpEvent(102, 202, 1020);
            ArgumentCaptor<Runnable> release = ArgumentCaptor.forClass(Runnable.class);
            verify(handler).postDelayed(release.capture(), eq(20L));
            verify(connection, never()).sendMouseButtonUp(anyByte());
            release.getValue().run();
            touch.cancelTouch(); // No duplicate release after the queued click finishes.
            InOrder order = inOrder(connection);
            order.verify(connection).sendTouchAsMousePosition((short)100, (short)200, (short)1920, (short)1080);
            order.verify(connection).sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
            order.verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
            verifyNoMoreInteractions(connection);
        }
    }

    @Test public void rapidSecondTapReleasesFirstClickBeforeDraggingWithoutRepositioning() {
        try (MockedStatic<Looper> looper = mockStatic(Looper.class);
             MockedConstruction<Handler> handlers = mockConstruction(Handler.class)) {
            NvConnection connection = mock(NvConnection.class);
            View view = mock(View.class);
            when(view.getWidth()).thenReturn(1920);
            when(view.getHeight()).thenReturn(1080);
            AbsoluteTouchContext touch = new AbsoluteTouchContext(connection, 0, view);
            touch.touchDownEvent(100, 200, 1000, true);
            touch.touchUpEvent(100, 200, 1005);
            Handler handler = handlers.constructed().get(0);
            ArgumentCaptor<Runnable> release = ArgumentCaptor.forClass(Runnable.class);
            verify(handler).postDelayed(release.capture(), eq(20L));
            clearInvocations(handler);
            touch.touchDownEvent(102, 202, 1010, true);
            verify(handler).removeCallbacks(release.getValue());
            touch.touchMoveEvent(200, 300, 1015);
            verify(connection, times(1)).sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
            ArgumentCaptor<Runnable> drag = ArgumentCaptor.forClass(Runnable.class);
            verify(handler).postDelayed(drag.capture(), eq(450L));
            when(SystemClock.uptimeMillis()).thenReturn(450L);
            drag.getValue().run();
            touch.touchUpEvent(200, 300, 1460);
            InOrder order = inOrder(connection);
            order.verify(connection).sendTouchAsMousePosition((short)100, (short)200, (short)1920, (short)1080);
            order.verify(connection).sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
            order.verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
            order.verify(connection).sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
            order.verify(connection).sendTouchAsMousePosition((short)200, (short)300, (short)1920, (short)1080);
            order.verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
            verifyNoMoreInteractions(connection);
        }
    }

    @Test public void secondFingerCancelsPendingClickAndScrollStillWorks() {
        try (MockedStatic<Looper> looper = mockStatic(Looper.class);
             MockedConstruction<Handler> handlers = mockConstruction(Handler.class)) {
            NvConnection connection = mock(NvConnection.class);
            AbsoluteTouchContext primary = new AbsoluteTouchContext(connection, 0, mock(View.class));
            primary.touchDownEvent(100, 200, 1000, true);
            primary.touchUpEvent(100, 200, 1005);
            ArgumentCaptor<Runnable> release = ArgumentCaptor.forClass(Runnable.class);
            verify(handlers.constructed().get(0)).postDelayed(release.capture(), eq(20L));
            primary.setPointerCount(2);
            primary.cancelTouch();
            verify(handlers.constructed().get(0), atLeastOnce()).removeCallbacks(release.getValue());
            verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
            AbsoluteTouchContext secondary = new AbsoluteTouchContext(connection, 1, mock(View.class));
            secondary.touchDownEvent(100, 200, 1010, true);
            secondary.touchMoveEvent(100, 210, 1020);
            verify(connection).sendMouseHighResScroll((short)30);
            verify(connection, never()).sendMouseButtonDown(MouseButtonPacket.BUTTON_RIGHT);
        }
    }

    @Test public void dragUsesOnlyTheExplicitTouchSourceAndReleasesLeft() {
        try (MockedStatic<Looper> looper = mockStatic(Looper.class);
             MockedConstruction<Handler> handlers = mockConstruction(Handler.class)) {
            NvConnection connection = mock(NvConnection.class);
            View view = mock(View.class);
            when(view.getWidth()).thenReturn(1920);
            when(view.getHeight()).thenReturn(1080);
            AbsoluteTouchContext touch = new AbsoluteTouchContext(connection, 0, view);
            touch.touchDownEvent(100, 200, 1000, true);
            touch.touchMoveEvent(200, 300, 1100);
            touch.touchUpEvent(200, 300, 1200);
            InOrder order = inOrder(connection);
            order.verify(connection).sendTouchAsMousePosition((short)100, (short)200, (short)1920, (short)1080);
            order.verify(connection).sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
            order.verify(connection).sendTouchAsMousePosition((short)200, (short)300, (short)1920, (short)1080);
            order.verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
            verify(connection, never()).sendMousePosition(anyShort(), anyShort(), anyShort(), anyShort());
        }
    }

    @Test public void longPressClicksRightAtHoldWithoutAnEarlierLeftClick() {
        try (MockedStatic<Looper> looper = mockStatic(Looper.class);
             MockedConstruction<Handler> handlers = mockConstruction(Handler.class)) {
            NvConnection connection = mock(NvConnection.class);
            View view = mock(View.class);
            when(view.getWidth()).thenReturn(1920);
            when(view.getHeight()).thenReturn(1080);
            AbsoluteTouchContext touch = new AbsoluteTouchContext(connection, 0, view);
            touch.touchDownEvent(100, 200, 1000, true);
            Handler handler = handlers.constructed().get(0);
            ArgumentCaptor<Runnable> timer = ArgumentCaptor.forClass(Runnable.class);
            verify(handler).postDelayed(timer.capture(), eq(600L));
            timer.getValue().run();
            ArgumentCaptor<Runnable> release = ArgumentCaptor.forClass(Runnable.class);
            verify(handler).postDelayed(release.capture(), eq(20L));
            release.getValue().run();
            verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_RIGHT);
            verify(connection, never()).sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
            touch.touchUpEvent(100, 200, 1600);
            InOrder order = inOrder(connection);
            order.verify(connection).sendTouchAsMousePosition((short)100, (short)200, (short)1920, (short)1080);
            order.verify(connection).sendMouseButtonDown(MouseButtonPacket.BUTTON_RIGHT);
            order.verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_RIGHT);
            verifyNoMoreInteractions(connection);
        }
    }
}
