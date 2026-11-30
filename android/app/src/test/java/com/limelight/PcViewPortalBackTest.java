package com.limelight;

import static org.junit.Assert.*;
import static org.mockito.Mockito.*;

import android.os.Build;
import android.provider.Settings;
import android.widget.FrameLayout;
import com.limelight.porta.PortaPortal;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.android.controller.ActivityController;
import org.robolectric.annotation.Config;
import org.robolectric.util.ReflectionHelpers;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = {33, 35}, shadows = com.limelight.preferences.PreferenceConfigurationTest.ShadowMoonBridge.class)
public class PcViewPortalBackTest {
    @Test public void predictiveBackCancelsPortalWithoutFinishingAndUnregistersAfterRemoval() {
        ActivityController<PcView> controller = Robolectric.buildActivity(PcView.class);
        PcView home = controller.get();
        home.getSharedPreferences("GlPreferences", 0).edit()
                .putString("Fingerprint", Build.FINGERPRINT).putString("Renderer", "test").commit();
        Settings.Global.putFloat(home.getContentResolver(), Settings.Global.ANIMATOR_DURATION_SCALE, 0);
        controller.setup().visible();
        // Capture the Android 13+ registration at the platform boundary. Robolectric does
        // not apply the manifest's per-activity predictive Back flag to its window proxy.
        android.window.OnBackInvokedDispatcher platform = mock(android.window.OnBackInvokedDispatcher.class);
        home.getOnBackPressedDispatcher().setOnBackInvokedDispatcher(platform);
        FrameLayout root = ReflectionHelpers.getField(home, "homeRoot");
        boolean[] cancelled = {false};
        PortaPortal portal = new PortaPortal(home, "torre", "Misma red", null,
                () -> {
                    cancelled[0] = true;
                    ReflectionHelpers.setField(home, "homePortal", null);
                }, () -> {});
        ReflectionHelpers.callInstanceMethod(home, "showHomePortal",
                ReflectionHelpers.ClassParameter.from(PortaPortal.class, portal));
        root.measure(android.view.View.MeasureSpec.makeMeasureSpec(420, android.view.View.MeasureSpec.EXACTLY),
                android.view.View.MeasureSpec.makeMeasureSpec(880, android.view.View.MeasureSpec.EXACTLY));
        root.layout(0, 0, 420, 880);
        assertTrue(home.getOnBackPressedDispatcher().hasEnabledCallbacks());
        org.mockito.ArgumentCaptor<android.window.OnBackInvokedCallback> callback =
                org.mockito.ArgumentCaptor.forClass(android.window.OnBackInvokedCallback.class);
        verify(platform).registerOnBackInvokedCallback(
                eq(android.window.OnBackInvokedDispatcher.PRIORITY_DEFAULT), callback.capture());
        callback.getValue().onBackInvoked();
        assertTrue(cancelled[0]);
        assertTrue(portal.isCancelled());
        assertFalse(home.isFinishing());
        assertNull(portal.getParent());
        assertFalse(home.getOnBackPressedDispatcher().hasEnabledCallbacks());
        verify(platform).unregisterOnBackInvokedCallback(callback.getValue());
        controller.pause().stop().destroy();
    }

    @Test public void backgroundingRemovesPortalBackCallback() {
        ActivityController<PcView> controller = Robolectric.buildActivity(PcView.class);
        PcView home = controller.get();
        home.getSharedPreferences("GlPreferences", 0).edit()
                .putString("Fingerprint", Build.FINGERPRINT).putString("Renderer", "test").commit();
        controller.setup().visible();
        PortaPortal portal = new PortaPortal(home, "torre", "Misma red", null, () -> {}, () -> {});
        ReflectionHelpers.callInstanceMethod(home, "showHomePortal",
                ReflectionHelpers.ClassParameter.from(PortaPortal.class, portal));
        assertTrue(home.getOnBackPressedDispatcher().hasEnabledCallbacks());
        controller.pause().stop();
        assertNull(portal.getParent());
        controller.start().resume();
        assertFalse(home.getOnBackPressedDispatcher().hasEnabledCallbacks());
        controller.pause().stop().destroy();
    }
}
