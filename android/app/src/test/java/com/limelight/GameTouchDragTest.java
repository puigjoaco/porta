package com.limelight;

import android.os.Looper;
import android.view.InputDevice;
import android.view.MotionEvent;

import com.limelight.binding.input.ControllerHandler;
import com.limelight.binding.input.touch.AbsoluteTouchContext;
import com.limelight.binding.input.touch.RelativeTouchContext;
import com.limelight.binding.input.touch.TouchContext;
import com.limelight.nvstream.NvConnection;
import com.limelight.nvstream.input.MouseButtonPacket;
import com.limelight.preferences.PreferenceConfiguration;
import com.limelight.ui.StreamView;

import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.LooperMode;
import org.robolectric.util.ReflectionHelpers;

import java.time.Duration;

import static org.junit.Assert.*;
import static org.mockito.Mockito.*;
import static org.robolectric.Shadows.shadowOf;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 28)
@LooperMode(LooperMode.Mode.PAUSED)
public class GameTouchDragTest {
    private Game game;
    private StreamView view;
    private NvConnection connection;
    private TouchContext primary;
    private long eventTime;

    private void setup(boolean trackpad, boolean desktop) {
        game = Robolectric.buildActivity(Game.class).get();
        connection = mock(NvConnection.class);
        view = mock(StreamView.class);
        when(view.getContext()).thenReturn(game);
        when(view.getWidth()).thenReturn(1280);
        when(view.getHeight()).thenReturn(720);
        PreferenceConfiguration prefs = new PreferenceConfiguration();
        prefs.touchscreenTrackpad = trackpad;
        prefs.absoluteMouseMode = desktop;
        ReflectionHelpers.setField(game, "prefConfig", prefs);
        ReflectionHelpers.setField(game, "conn", connection);
        ReflectionHelpers.setField(game, "streamView", view);
        ReflectionHelpers.setField(game, "controllerHandler", mock(ControllerHandler.class));
        TouchContext[] contexts = ReflectionHelpers.getField(game, "touchContextMap");
        for (int i = 0; i < contexts.length; i++) {
            contexts[i] = trackpad ? new RelativeTouchContext(connection, i, 1280, 720, view, prefs) :
                    new AbsoluteTouchContext(connection, i, view);
        }
        primary = contexts[0];
        eventTime = 1000;
    }

    // Each point is {stable pointer id, x, y}; the index can change as fingers lift.
    private void dispatch(int action, int actionIndex, int[]... points) {
        MotionEvent.PointerProperties[] properties = new MotionEvent.PointerProperties[points.length];
        MotionEvent.PointerCoords[] coords = new MotionEvent.PointerCoords[points.length];
        for (int i = 0; i < points.length; i++) {
            properties[i] = new MotionEvent.PointerProperties();
            properties[i].id = points[i][0];
            properties[i].toolType = MotionEvent.TOOL_TYPE_FINGER;
            coords[i] = new MotionEvent.PointerCoords();
            coords[i].x = points[i][1];
            coords[i].y = points[i][2];
        }
        MotionEvent event = MotionEvent.obtain(1000, eventTime, action | (actionIndex <<
                MotionEvent.ACTION_POINTER_INDEX_SHIFT), points.length, properties, coords,
                0, 0, 1, 1, 0, 0, InputDevice.SOURCE_TOUCHSCREEN, 0);
        try {
            assertTrue(game.onGenericMotion(view, event));
        } finally {
            event.recycle();
        }
        eventTime += 20;
    }

    private void beginDrag(boolean trackpad, boolean desktop) {
        setup(trackpad, desktop);
        dispatch(MotionEvent.ACTION_DOWN, 0, new int[]{10, 100, 200});
        dispatch(MotionEvent.ACTION_UP, 0, new int[]{10, 100, 200});
        shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(20));
        dispatch(MotionEvent.ACTION_DOWN, 0, new int[]{10, 100, 200});
        shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(250));
        assertTrue(primary.isDragging());
        verify(connection).sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
        verify(connection, never()).sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
        clearInvocations(connection);
    }

    @Test public void secondAndThirdFingerCannotClickScrollOrCancelDragInEitherMode() {
        for (boolean trackpad : new boolean[]{false, true}) {
            beginDrag(trackpad, true);
            dispatch(MotionEvent.ACTION_POINTER_DOWN, 1,
                    new int[]{10, 100, 200}, new int[]{20, 800, 500});
            dispatch(MotionEvent.ACTION_POINTER_DOWN, 2,
                    new int[]{10, 100, 200}, new int[]{20, 800, 500}, new int[]{30, 600, 400});
            dispatch(MotionEvent.ACTION_MOVE, 0,
                    new int[]{10, 100, 200}, new int[]{20, 850, 600}, new int[]{30, 700, 600});
            if (!trackpad) {
                // Direct mode may repeat the unchanged primary position.
                verify(connection).sendTouchAsMousePosition((short)100, (short)200, (short)1280, (short)720);
                clearInvocations(connection);
            }
            shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(700));
            dispatch(MotionEvent.ACTION_POINTER_UP, 2,
                    new int[]{10, 100, 200}, new int[]{20, 850, 600}, new int[]{30, 700, 600});
            dispatch(MotionEvent.ACTION_POINTER_UP, 1,
                    new int[]{10, 100, 200}, new int[]{20, 850, 600});
            assertTrue(primary.isDragging());
            verifyNoInteractions(connection);
            dispatch(MotionEvent.ACTION_UP, 0, new int[]{10, 100, 200});
            assertFalse(primary.isDragging());
            verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
            verifyNoMoreInteractions(connection);
        }
    }

    @Test public void dragSwitchesFingersRepeatedlyWithoutJumpAndReleasesOnlyOnLastLift() {
        for (boolean trackpad : new boolean[]{false, true}) {
            for (boolean desktop : new boolean[]{false, true}) {
                beginDrag(trackpad, desktop);
                dispatch(MotionEvent.ACTION_POINTER_DOWN, 1,
                        new int[]{10, 100, 200}, new int[]{20, 800, 500});
                dispatch(MotionEvent.ACTION_POINTER_UP, 0,
                        new int[]{10, 100, 200}, new int[]{20, 800, 500});
                verifyNoInteractions(connection);
                dispatch(MotionEvent.ACTION_MOVE, 0, new int[]{20, 810, 515});
                if (trackpad && !desktop) {
                    verify(connection).sendMouseMove((short)10, (short)15);
                } else {
                    verify(connection).sendTouchAsMouseMove((short)10, (short)15, (short)1280, (short)720);
                }
                clearInvocations(connection);
                dispatch(MotionEvent.ACTION_POINTER_DOWN, 1,
                        new int[]{20, 810, 515}, new int[]{30, 300, 100});
                dispatch(MotionEvent.ACTION_POINTER_UP, 0,
                        new int[]{20, 810, 515}, new int[]{30, 300, 100});
                verifyNoInteractions(connection);
                dispatch(MotionEvent.ACTION_MOVE, 0, new int[]{30, 295, 90});
                if (trackpad && !desktop) {
                    verify(connection).sendMouseMove((short)-5, (short)-10);
                } else {
                    verify(connection).sendTouchAsMouseMove((short)-5, (short)-10, (short)1280, (short)720);
                }
                verify(connection, never()).sendMouseButtonUp(anyByte());
                dispatch(MotionEvent.ACTION_UP, 0, new int[]{30, 295, 90});
                verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
                verifyNoMoreInteractions(connection);
            }
        }
    }

    @Test public void primaryMovesWhileExtraFingerIsDownAndCancelReleasesIt() {
        for (boolean trackpad : new boolean[]{false, true}) {
            beginDrag(trackpad, true);
            dispatch(MotionEvent.ACTION_POINTER_DOWN, 1,
                    new int[]{10, 100, 200}, new int[]{20, 800, 500});
            dispatch(MotionEvent.ACTION_MOVE, 0,
                    new int[]{10, 150, 225}, new int[]{20, 850, 600});
            if (trackpad) {
                verify(connection).sendTouchAsMouseMove((short)50, (short)25, (short)1280, (short)720);
            } else {
                verify(connection).sendTouchAsMousePosition((short)150, (short)225, (short)1280, (short)720);
            }
            dispatch(MotionEvent.ACTION_CANCEL, 0,
                    new int[]{10, 150, 225}, new int[]{20, 850, 600});
            assertFalse(primary.isDragging());
            verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_LEFT);
            verifyNoMoreInteractions(connection);
        }
    }

    @Test public void backgroundAndDisconnectDiscardPendingTapDecisions() {
        for (boolean trackpad : new boolean[]{true, false}) {
            for (boolean secondDown : new boolean[]{true, false}) {
                for (boolean background : new boolean[]{true, false}) {
                    setup(trackpad, true);
                    dispatch(MotionEvent.ACTION_DOWN, 0, new int[]{10, 100, 200});
                    dispatch(MotionEvent.ACTION_UP, 0, new int[]{10, 100, 200});
                    if (secondDown) dispatch(MotionEvent.ACTION_DOWN, 0, new int[]{10, 100, 200});
                    verifyNoInteractions(connection);
                    if (background) game.onPause();
                    else ReflectionHelpers.callInstanceMethod(game, "stopConnection");
                    shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(1000));
                    verifyNoInteractions(connection);
                    assertFalse(primary.isDragging());
                    assertTrue(primary.isCancelled());
                }
            }
        }
    }

    @Test public void twoFingerRightTapStillWorksOutsideADrag() {
        setup(true, true);
        dispatch(MotionEvent.ACTION_DOWN, 0, new int[]{10, 100, 200});
        dispatch(MotionEvent.ACTION_POINTER_DOWN, 1,
                new int[]{10, 100, 200}, new int[]{20, 800, 500});
        dispatch(MotionEvent.ACTION_POINTER_UP, 1,
                new int[]{10, 100, 200}, new int[]{20, 800, 500});
        dispatch(MotionEvent.ACTION_UP, 0, new int[]{10, 100, 200});
        shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(20));
        verify(connection).sendMouseButtonDown(MouseButtonPacket.BUTTON_RIGHT);
        verify(connection).sendMouseButtonUp(MouseButtonPacket.BUTTON_RIGHT);
        verifyNoMoreInteractions(connection);
    }
}
