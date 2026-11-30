package com.limelight.binding.input.touch;

import android.os.Handler;
import android.os.Looper;
import android.view.View;
import com.limelight.nvstream.NvConnection;
import com.limelight.nvstream.input.MouseButtonPacket;
import org.junit.Test;
import org.mockito.ArgumentCaptor;
import org.mockito.InOrder;
import org.mockito.MockedConstruction;
import org.mockito.MockedStatic;
import static org.mockito.Mockito.*;

public class AbsoluteTouchContextTest {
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

    @Test public void longPressPreservesLeftReleaseThenRightClickSequence() {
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
            verify(handler, times(2)).postDelayed(timer.capture(), anyLong());
            timer.getAllValues().get(0).run(); // Tap becomes left down.
            timer.getAllValues().get(1).run(); // Long press changes left into right.
            touch.touchUpEvent(100, 200, 1600);
            InOrder order = inOrder(connection);
            order.verify(connection).sendTouchAsMousePosition((short)100, (short)200, (short)1920, (short)1080);
            order.verify(connection).sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
            order.verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
            order.verify(connection).sendMouseButtonDown(MouseButtonPacket.BUTTON_RIGHT);
            order.verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_RIGHT);
        }
    }
}
