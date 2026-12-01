package com.limelight;

import android.content.res.Configuration;
import android.preference.PreferenceManager;
import android.view.Display;
import android.view.WindowManager;
import com.limelight.preferences.PreferenceConfiguration;
import com.limelight.preferences.PreferenceConfigurationTest.ShadowMoonBridge;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;
import org.robolectric.util.ReflectionHelpers;

import static org.junit.Assert.*;
import static org.mockito.Mockito.*;
import static org.robolectric.util.ReflectionHelpers.ClassParameter.from;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 28, shadows = ShadowMoonBridge.class)
public class GameNativeResolutionTest {
    private Game game;
    private PreferenceConfiguration prefs;

    @Before public void setUp() {
        game = spy(Robolectric.buildActivity(Game.class).get());
        WindowManager windows = mock(WindowManager.class);
        Display display = mock(Display.class);
        Display.Mode panel = ReflectionHelpers.callConstructor(Display.Mode.class,
                from(int.class, 1), from(int.class, 2400), from(int.class, 1080),
                from(float.class, 60f));
        doReturn(windows).when(game).getWindowManager();
        when(windows.getDefaultDisplay()).thenReturn(display);
        when(display.getMode()).thenReturn(panel);
        when(display.getSupportedModes()).thenReturn(new Display.Mode[] {panel});
        PreferenceManager.getDefaultSharedPreferences(game).edit().clear().commit();
    }

    private void configure(String resolution, boolean portrait) {
        PreferenceManager.getDefaultSharedPreferences(game).edit()
                .putString("list_resolution", resolution).commit();
        prefs = PreferenceConfiguration.readPreferences(game);
        ReflectionHelpers.setField(game, "prefConfig", prefs);
        game.getResources().getConfiguration().orientation = portrait
                ? Configuration.ORIENTATION_PORTRAIT : Configuration.ORIENTATION_LANDSCAPE;
        ReflectionHelpers.callInstanceMethod(game, "configureNativeResolution");
    }

    private boolean ignoresInsets() {
        return ReflectionHelpers.callInstanceMethod(game, "shouldIgnoreInsetsForResolution",
                from(int.class, prefs.width), from(int.class, prefs.height));
    }

    @Test public void savedNotchSafeNativeResolutionKeepsInsetsInBothOrientations() {
        configure("2340x1080", false);
        assertFalse(prefs.nativeResolution);
        assertEquals(2340, prefs.width);
        assertEquals(1080, prefs.height);
        assertFalse(ignoresInsets());

        configure("2340x1080", true);
        assertEquals(1080, prefs.width);
        assertEquals(2340, prefs.height);
        assertFalse(ignoresInsets());
    }

    @Test public void explicitNativeFullscreenUsesThePanelInBothOrientations() {
        configure("native_fullscreen", false);
        assertTrue(prefs.nativeResolution);
        assertEquals(2400, prefs.width);
        assertEquals(1080, prefs.height);
        assertTrue(ignoresInsets());

        configure("native_fullscreen", true);
        assertEquals(1080, prefs.width);
        assertEquals(2400, prefs.height);
        assertTrue(ignoresInsets());
    }

    @Test public void fixedPresetRemainsFixedInPortrait() {
        configure("1920x1080", true);
        assertEquals(1920, prefs.width);
        assertEquals(1080, prefs.height);
        assertFalse(ignoresInsets());
    }
}
