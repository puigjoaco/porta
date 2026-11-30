package com.limelight.porta;

import static org.junit.Assert.*;
import static org.robolectric.Shadows.shadowOf;

import android.app.Activity;
import android.content.Context;
import android.graphics.*;
import android.os.Looper;
import android.provider.Settings;
import android.view.*;
import android.widget.*;
import com.google.android.material.button.MaterialButton;
import com.limelight.R;
import com.limelight.PcView;
import com.limelight.preferences.StreamSettings;
import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.PairingManager.PairState;
import java.io.*;
import java.time.Duration;
import java.util.*;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.*;
import org.robolectric.android.controller.ActivityController;
import org.robolectric.annotation.*;
import org.robolectric.util.ReflectionHelpers;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 35, qualifiers = "es-w420dp-h880dp-mdpi")
@LooperMode(LooperMode.Mode.PAUSED)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
public class PortaRedesignTest {
    private ActivityController<Activity> controller;
    private Activity activity;
    private void setup(boolean dark) {
        RuntimeEnvironment.setQualifiers(
                "es-w420dp-h880dp-" + (dark ? "night" : "notnight") + "-mdpi");
        controller = Robolectric.buildActivity(Activity.class);
        activity = controller.get();
        activity.setTheme(R.style.Theme_Porta);
        controller.setup();
        Settings.Global.putFloat(
                activity.getContentResolver(), Settings.Global.ANIMATOR_DURATION_SCALE, 0);
    }
    private ComputerDetails host(
            String id, String name, ComputerDetails.State state, PairState pair) {
        ComputerDetails c = new ComputerDetails();
        c.uuid = id;
        c.name = name;
        c.state = state;
        c.pairState = pair;
        c.macAddress = "00:11:22:33:44:55";
        c.lastUsed = System.currentTimeMillis() - 3 * 3600000;
        c.localAddress = new ComputerDetails.AddressTuple("192.168.1.3", 47989);
        c.activeAddress = c.localAddress;
        return c;
    }
    private PortaHomeView home() {
        return new PortaHomeView(activity, new PortaHomeView.Actions() {
            public String name(ComputerDetails c) {
                return c.name;
            }
            public void primary(ComputerDetails c, MaterialButton b) {}
            public void more(View v, ComputerDetails c) {}
            public void add() {}
            public void settings() {}
        });
    }
    private void layout(View view, int width, int height) {
        view.measure(View.MeasureSpec.makeMeasureSpec(width, View.MeasureSpec.EXACTLY),
                View.MeasureSpec.makeMeasureSpec(height, View.MeasureSpec.EXACTLY));
        view.layout(0, 0, width, height);
    }
    private void capture(View view, String name) throws Exception {
        capture(view, name, 420, 880);
    }
    private void capture(View view, String name, int width, int height) throws Exception {
        if (view.getParent() == null) activity.setContentView(view);
        layout(view, width, height);
        shadowOf(Looper.getMainLooper()).idle();
        layout(view, width, height);
        writeCapture(view, name, width, height);
    }
    private void writeCapture(View view, String name, int width, int height) throws Exception {
        Bitmap image = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
        view.draw(new Canvas(image));
        File directory = new File(
                System.getProperty("user.home"), ".cache/agent-scratch/porta/android-v3/shots");
        assertTrue(directory.isDirectory() || directory.mkdirs());
        try (FileOutputStream out = new FileOutputStream(new File(directory, name + ".png"))) {
            assertTrue(image.compress(Bitmap.CompressFormat.PNG, 100, out));
        }
    }
    @Test
    public void homeDarkAndLightCapturesIncludeSelectionAndPerRowActions() throws Exception {
        for (boolean dark : new boolean[] {true, false}) {
            setup(dark);
            PortaHomeView view = home();
            List<ComputerDetails> hosts = Arrays.asList(
                    host("torre", "torre", ComputerDetails.State.ONLINE, PairState.PAIRED),
                    host("msi", "Portátil MSI", ComputerDetails.State.ONLINE, PairState.PAIRED),
                    host("oficina", "Oficina", ComputerDetails.State.OFFLINE, PairState.PAIRED),
                    host("mini", "mini-pc", ComputerDetails.State.ONLINE, PairState.NOT_PAIRED));
            view.update(hosts, "torre");
            capture(view, "home-" + (dark ? "dark" : "light") + "-narrow");
            assertEquals("torre", view.selectedId());
            assertTrue(view.primaryButton().isEnabled());
            view.update(hosts, "msi");
            assertEquals("torre", view.selectedId());
            EditText search = ReflectionHelpers.getField(view, "search");
            search.setText("PORTATIL");
            LinearLayout rows = ReflectionHelpers.getField(view, "rows");
            assertEquals(2, rows.getChildCount());
            search.setText("ninguno");
            assertTrue(contains(view, "Nada con «ninguno»"));
            controller.pause().stop().destroy();
        }
    }
    @Test
    public void emptyOfflineLongNamesSettingsAndPairingCaptures() throws Exception {
        for (boolean dark : new boolean[] {true, false}) {
            setup(dark);
            String theme = dark ? "dark" : "light";
            capture(home(), "empty-" + theme + "-narrow");
            PortaHomeView offline = home();
            offline.update(Collections.singletonList(host("off", "Oficina",
                                   ComputerDetails.State.OFFLINE, PairState.PAIRED)),
                    null);
            capture(offline, "off-" + theme + "-narrow");
            assertTrue(offline.primaryButton().isEnabled());
            PortaHomeView longName = home();
            longName.update(Collections.singletonList(host("long",
                                    "El computador de la oficina con un nombre muy largo",
                                    ComputerDetails.State.ONLINE, PairState.PAIRED)),
                    null);
            capture(longName, "long-" + theme + "-narrow");
            capture(new PortaSettingsView(activity, () -> {}, () -> {}, () -> {}),
                    "settings-" + theme + "-narrow");
            LinearLayout pairing = PortaViews.column(activity);
            pairing.setGravity(Gravity.CENTER);
            pairing.setBackgroundColor(PortaViews.color(activity, R.color.porta_background));
            pairing.addView(PairingViews.code(activity, "4826"));
            capture(pairing, "pair-" + theme + "-narrow");
            controller.pause().stop().destroy();
        }
    }
    @Test
    public void reducedMotionPortalIsImmediateAndReflowsAtNewSize() throws Exception {
        setup(true);
        FrameLayout layer = new FrameLayout(activity);
        activity.setContentView(layer);
        layout(layer, 420, 880);
        boolean[] cancelled = {false};
        PortaPortal portal = new PortaPortal(activity, "torre", "Misma red",
                new RectF(150, 90, 270, 250), () -> cancelled[0] = true, () -> {});
        layer.addView(portal, new FrameLayout.LayoutParams(-1, -1));
        layout(layer, 420, 880);
        assertEquals(PortaPortal.Phase.WAITING, portal.phase());
        capture(layer, "portal-waiting-dark-narrow");
        layout(layer, 640, 360);
        PortaDoorView door = ReflectionHelpers.getField(portal, "door");
        RectF opening = ReflectionHelpers.getField(door, "opening");
        assertEquals(360, opening.bottom, .01);
        assertEquals(Math.round(640 * .92f), opening.width(), .01);
        portal.error(null);
        assertEquals(PortaPortal.Phase.ERROR, portal.phase());
        assertEquals(0f, (Float) ReflectionHelpers.getField(door, "angle"), .01);
        capture(layer, "portal-error-dark-narrow");
        portal.close(() -> cancelled[0] = true);
        assertTrue(cancelled[0]);
        assertEquals(0, layer.getChildCount());
        controller.pause().stop().destroy();
    }
    @Test
    public void cancelDuringOpeningReversesCurrentRectangleWithoutLaunching() {
        setup(true);
        Settings.Global.putFloat(
                activity.getContentResolver(), Settings.Global.ANIMATOR_DURATION_SCALE, 1);
        ReflectionHelpers.callStaticMethod(android.animation.ValueAnimator.class,
                "setDurationScale", ReflectionHelpers.ClassParameter.from(float.class, 1f));
        FrameLayout layer = new FrameLayout(activity);
        activity.setContentView(layer);
        layout(layer, 420, 880);
        PortaPortal portal = new PortaPortal(
                activity, "torre", "Misma red", new RectF(150, 90, 270, 250), () -> {}, () -> {});
        layer.addView(portal, new FrameLayout.LayoutParams(-1, -1));
        layout(layer, 420, 880);
        boolean[] launched = {false}, closed = {false};
        portal.whenOpened(() -> launched[0] = true);
        android.animation.ValueAnimator opening = ReflectionHelpers.getField(portal, "animation");
        assertEquals(900, opening.getDuration());
        opening.setCurrentPlayTime(300);
        float before = ReflectionHelpers.getField(portal, "fraction");
        assertTrue("Opening fraction was " + before, before > 0 && before < 1);
        portal.close(() -> closed[0] = true);
        assertEquals(before, (Float) ReflectionHelpers.getField(portal, "fraction"), .02);
        android.animation.ValueAnimator closing = ReflectionHelpers.getField(portal, "animation");
        assertEquals(450, closing.getDuration());
        closing.end();
        assertTrue(closed[0]);
        assertFalse(launched[0]);
        assertEquals(0, layer.getChildCount());
        controller.pause().stop().destroy();
    }
    @Test
    public void settingsPreserveDefaultOnKeysAndChipIgnoresTheme() throws Exception {
        setup(false);
        PortaSettingsView settings = new PortaSettingsView(activity, () -> {}, () -> {}, () -> {});
        List<android.widget.Switch> switches = new ArrayList<>();
        collectSwitches(settings, switches);
        assertEquals(2, switches.size());
        assertTrue(switches.get(0).isChecked());
        assertTrue(switches.get(1).isChecked());
        switches.get(0).setChecked(false);
        assertFalse(android.preference.PreferenceManager.getDefaultSharedPreferences(activity)
                        .getBoolean("checkbox_phone_microphone", true));
        FrameLayout remote = new FrameLayout(activity);
        remote.setBackgroundColor(0xFF64786B);
        CaptureChip chip = new CaptureChip(activity);
        FrameLayout.LayoutParams lp =
                new FrameLayout.LayoutParams(-2, -2, Gravity.TOP | Gravity.CENTER_HORIZONTAL);
        lp.topMargin = 14;
        remote.addView(chip, lp);
        chip.microphone(true, false, () -> {});
        chip.camera(true, true, false, () -> {});
        chip.setActive(true);
        capture(remote, "capture-chip-light");
        assertTrue(contains(chip, "Micrófono: encendido"));
        shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(5001));
        assertEquals(View.GONE, chip.getVisibility());
        controller.pause().stop().destroy();
    }
    @Test
    public void errorBeforeLayoutPersistsAndRetryRestoresTheOriginalRoute() {
        setup(true);
        FrameLayout layer = new FrameLayout(activity);
        activity.setContentView(layer);
        boolean[] retried = {false};
        PortaPortal portal = new PortaPortal(
                activity, "torre", "Misma red", null, () -> {}, () -> retried[0] = true);
        portal.error(null);
        layer.addView(portal, new FrameLayout.LayoutParams(-1, -1));
        layout(layer, 420, 880);
        assertEquals(PortaPortal.Phase.ERROR, portal.phase());
        assertTrue(contains(portal, "No hubo respuesta"));
        MaterialButton retry = ReflectionHelpers.getField(portal, "retry");
        retry.performClick();
        assertTrue(retried[0]);
        assertEquals(PortaPortal.Phase.WAITING, portal.phase());
        assertTrue(contains(portal, "Misma red"));
        assertFalse(contains(portal, "No hubo respuesta"));
        assertTrue(portal.consumeRetry());
        assertFalse(portal.consumeRetry());
        boolean[] through = {false};
        portal.through(() -> through[0] = true);
        assertTrue(through[0]);
        controller.pause().stop().destroy();
    }

    @Test
    public void discoveryUpdatesKeepRowFocusAndBindLatestHostWithoutDetaching() {
        setup(true);
        PortaHomeView view = home();
        ComputerDetails first = host("first", "A", ComputerDetails.State.ONLINE, PairState.PAIRED);
        ComputerDetails second = host("second", "B", ComputerDetails.State.ONLINE, PairState.PAIRED);
        view.update(Arrays.asList(first, second), "first");
        activity.setContentView(view);
        layout(view, 420, 880);
        LinearLayout rows = ReflectionHelpers.getField(view, "rows");
        ViewGroup row = (ViewGroup) rows.getChildAt(2);
        View more = row.getChildAt(3);
        more.setFocusableInTouchMode(true);
        assertTrue(more.requestFocus());
        int[] detached = {0};
        more.addOnAttachStateChangeListener(new View.OnAttachStateChangeListener() {
            public void onViewAttachedToWindow(View v) {}
            public void onViewDetachedFromWindow(View v) { detached[0]++; }
        });
        view.update(Arrays.asList(new ComputerDetails(first), new ComputerDetails(second)), null);
        assertSame(row, rows.getChildAt(2));
        assertSame(more, view.findFocus());
        assertEquals(0, detached[0]);
        ComputerDetails renamed = new ComputerDetails(second);
        renamed.name = "0 renamed";
        view.update(Arrays.asList(first, renamed), null);
        assertSame(row, rows.getChildAt(1));
        assertSame(more, view.findFocus());
        assertEquals(0, detached[0]);
        assertTrue(more.getContentDescription().toString().contains("0 renamed"));
        assertSame(renamed, ReflectionHelpers.getField(row, "host"));
        controller.pause().stop().destroy();
    }

    @Test
    @Config(shadows = com.limelight.preferences.PreferenceConfigurationTest.ShadowMoonBridge.class)
    public void compactSettingsRefreshBothKeysWhenReturningFromAdvanced() {
        setup(false);
        ActivityController<StreamSettings> settingsController = Robolectric.buildActivity(StreamSettings.class);
        StreamSettings screen = settingsController.get();
        screen.setTheme(R.style.Theme_Porta);
        settingsController.setup();
        List<android.widget.Switch> switches = new ArrayList<>();
        collectSwitches(screen.findViewById(android.R.id.content), switches);
        assertEquals(2, switches.size());
        assertTrue(switches.get(0).isChecked());
        assertTrue(switches.get(1).isChecked());
        settingsController.pause().stop();
        android.content.SharedPreferences prefs =
                android.preference.PreferenceManager.getDefaultSharedPreferences(screen);
        prefs.edit().putBoolean("checkbox_phone_microphone", false)
                .putBoolean("checkbox_phone_camera", false).commit();
        settingsController.start().resume();
        assertFalse(switches.get(0).isChecked());
        assertFalse(switches.get(1).isChecked());
        settingsController.pause().stop();
        prefs.edit().putBoolean("checkbox_phone_microphone", true)
                .putBoolean("checkbox_phone_camera", true).commit();
        settingsController.start().resume();
        assertTrue(switches.get(0).isChecked());
        assertTrue(switches.get(1).isChecked());
        settingsController.pause().stop().destroy();
        controller.pause().stop().destroy();
    }

    @Test
    public void errorRecoveryControlsScrollIntoViewInShortLandscapeWithLargeFonts() throws Exception {
        setup(true);
        android.content.res.Configuration config = new android.content.res.Configuration(
                activity.getResources().getConfiguration());
        config.fontScale = 2f;
        activity.getResources().updateConfiguration(config, activity.getResources().getDisplayMetrics());
        FrameLayout layer = new FrameLayout(activity);
        PortaPortal portal = new PortaPortal(activity, "El computador de la oficina",
                "Misma red", null, () -> {}, () -> {});
        layer.addView(portal, new FrameLayout.LayoutParams(-1, -1));
        activity.setContentView(layer);
        layout(layer, 640, 240);
        portal.error("Revisa que el equipo esté encendido y conectado a la misma red.");
        capture(layer, "portal-error-dark-short-large-font", 640, 240);
        ScrollView scroll = ReflectionHelpers.getField(portal, "contentScroll");
        LinearLayout content = ReflectionHelpers.getField(portal, "content");
        MaterialButton retry = ReflectionHelpers.getField(portal, "retry");
        MaterialButton back = ReflectionHelpers.getField(portal, "back");
        assertEquals(0, scroll.getPaddingTop());
        assertTrue(content.getHeight() > scroll.getHeight());
        for (MaterialButton button : new MaterialButton[] {retry, back}) {
            Rect rect = new Rect(0, 0, button.getWidth(), button.getHeight());
            scroll.offsetDescendantRectToMyCoords(button, rect);
            scroll.scrollTo(0, rect.bottom - scroll.getHeight());
            Rect visible = new Rect();
            assertTrue(button.getGlobalVisibleRect(visible));
            assertEquals(button.getHeight(), visible.height());
        }
        writeCapture(layer, "portal-error-dark-short-large-font-scrolled", 640, 240);
        controller.pause().stop().destroy();
    }

    private boolean contains(View view, String value) {
        if (view instanceof TextView && value.contentEquals(((TextView) view).getText()))
            return true;
        if (view instanceof ViewGroup) {
            ViewGroup g = (ViewGroup) view;
            for (int n = 0; n < g.getChildCount(); n++)
                if (contains(g.getChildAt(n), value))
                    return true;
        }
        return false;
    }
    private void collectSwitches(View view, List<android.widget.Switch> result) {
        if (view instanceof android.widget.Switch)
            result.add((android.widget.Switch) view);
        if (view instanceof ViewGroup) {
            ViewGroup g = (ViewGroup) view;
            for (int n = 0; n < g.getChildCount(); n++) collectSwitches(g.getChildAt(n), result);
        }
    }
}
