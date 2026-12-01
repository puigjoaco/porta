package com.limelight.porta;

import android.app.Activity;
import android.os.Looper;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.LinearLayout;
import com.limelight.R;
import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.PairingManager.PairState;
import java.util.Arrays;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.android.controller.ActivityController;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.LooperMode;
import org.robolectric.util.ReflectionHelpers;

import static org.junit.Assert.*;
import static org.mockito.Mockito.*;
import static org.robolectric.Shadows.shadowOf;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 28, qualifiers = "w420dp-h880dp-mdpi")
@LooperMode(LooperMode.Mode.PAUSED)
public class PortaHomeKeyboardTest {
    private ActivityController<Activity> controller;
    private PortaHomeView view;
    private PortaHomeView.Actions actions;
    private ComputerDetails first, second;
    private LinearLayout rows;

    @Before public void setUp() {
        controller = Robolectric.buildActivity(Activity.class);
        Activity activity = controller.get();
        activity.setTheme(R.style.Theme_Porta);
        controller.setup().visible();
        actions = mock(PortaHomeView.Actions.class);
        when(actions.name(any())).thenAnswer(call -> ((ComputerDetails) call.getArgument(0)).name);
        view = new PortaHomeView(activity, actions);
        first = host("a", "A");
        second = host("b", "B");
        view.update(Arrays.asList(first, second), first.uuid);
        activity.setContentView(view);
        view.measure(View.MeasureSpec.makeMeasureSpec(420, View.MeasureSpec.EXACTLY),
                View.MeasureSpec.makeMeasureSpec(880, View.MeasureSpec.EXACTLY));
        view.layout(0, 0, 420, 880);
        rows = ReflectionHelpers.getField(view, "rows");
        clearInvocations(actions);
    }

    @After public void tearDown() {
        controller.pause().stop().destroy();
    }

    private ComputerDetails host(String id, String name) {
        ComputerDetails host = new ComputerDetails();
        host.uuid = id;
        host.name = name;
        host.state = ComputerDetails.State.ONLINE;
        host.pairState = PairState.PAIRED;
        host.activeAddress = new ComputerDetails.AddressTuple("127.0.0.1", 47989);
        return host;
    }

    private ViewGroup row(int index) { return (ViewGroup) rows.getChildAt(index + 1); }

    private void focus(View target) {
        target.setFocusableInTouchMode(true);
        assertTrue(target.requestFocus());
        assertSame(target, view.findFocus());
    }

    private void key(int key) {
        view.dispatchKeyEvent(new KeyEvent(KeyEvent.ACTION_DOWN, key));
        view.dispatchKeyEvent(new KeyEvent(KeyEvent.ACTION_UP, key));
        shadowOf(Looper.getMainLooper()).idle();
    }

    @Test public void enterActivatesSettingsAndAddWithoutConnecting() {
        ViewGroup toolbar = (ViewGroup) view.getChildAt(0);
        focus(toolbar.getChildAt(3));
        key(KeyEvent.KEYCODE_ENTER);
        verify(actions).settings();
        verify(actions, never()).primary(any(), any());

        focus(toolbar.getChildAt(2));
        key(KeyEvent.KEYCODE_ENTER);
        verify(actions).add();
        verify(actions, never()).primary(any(), any());
    }

    @Test public void enterOnMoreKeepsItsHostAndDoesNotRunPrimary() {
        View more = row(1).getChildAt(3);
        focus(more);
        key(KeyEvent.KEYCODE_ENTER);
        verify(actions).more(more, second);
        verify(actions, never()).primary(any(), any());
        assertEquals(first.uuid, view.selectedId());
    }

    @Test public void enterOnRowActionConnectsThatHost() {
        focus(row(1).getChildAt(2));
        key(KeyEvent.KEYCODE_ENTER);
        verify(actions).primary(second, view.primaryButton());
        assertEquals(second.uuid, view.selectedId());
    }

    @Test public void verticalArrowsOutsideRowsDoNotChangeDeviceSelection() {
        ViewGroup toolbar = (ViewGroup) view.getChildAt(0);
        focus(toolbar.getChildAt(3));
        key(KeyEvent.KEYCODE_DPAD_DOWN);
        assertEquals(first.uuid, view.selectedId());
        EditText search = ReflectionHelpers.getField(view, "search");
        focus(search);
        key(KeyEvent.KEYCODE_DPAD_DOWN);
        assertEquals(first.uuid, view.selectedId());
        focus(row(0).getChildAt(3));
        key(KeyEvent.KEYCODE_DPAD_DOWN);
        assertEquals(first.uuid, view.selectedId());
        verify(actions, never()).primary(any(), any());
    }

    @Test public void rowShortcutsMoveFocusAndEnterConnectsTheFocusedHost() {
        focus(row(0));
        key(KeyEvent.KEYCODE_DPAD_DOWN);
        assertEquals(second.uuid, view.selectedId());
        assertSame(row(1), view.findFocus());
        key(KeyEvent.KEYCODE_ENTER);
        verify(actions).primary(second, view.primaryButton());
        key(KeyEvent.KEYCODE_DPAD_UP);
        assertEquals(first.uuid, view.selectedId());
        assertSame(row(0), view.findFocus());
    }

    @Test public void rowShortcutsRespectTheSearchFilter() {
        EditText search = ReflectionHelpers.getField(view, "search");
        search.setText("B");
        focus(row(0));
        key(KeyEvent.KEYCODE_DPAD_DOWN);
        assertEquals(second.uuid, view.selectedId());
        key(KeyEvent.KEYCODE_ENTER);
        verify(actions).primary(second, view.primaryButton());
    }
}
