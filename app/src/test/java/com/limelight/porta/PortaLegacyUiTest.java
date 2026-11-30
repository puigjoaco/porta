package com.limelight.porta;

import static org.junit.Assert.*;

import android.app.Activity;
import android.graphics.RectF;
import android.provider.Settings;
import android.view.View;
import android.widget.FrameLayout;
import com.limelight.R;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 23)
public class PortaLegacyUiTest {
    @Test
    public void oldestRobolectricRuntimeCanRenderSettingsAndInstantPortal() {
        Activity activity = Robolectric.buildActivity(Activity.class).get();
        activity.setTheme(R.style.Theme_Porta);
        Settings.Global.putFloat(
                activity.getContentResolver(), Settings.Global.ANIMATOR_DURATION_SCALE, 0);
        PortaSettingsView settings = new PortaSettingsView(activity, () -> {}, () -> {}, () -> {});
        settings.measure(View.MeasureSpec.makeMeasureSpec(420, View.MeasureSpec.EXACTLY),
                View.MeasureSpec.makeMeasureSpec(880, View.MeasureSpec.EXACTLY));
        settings.layout(0, 0, 420, 880);
        PortaPortal portal = new PortaPortal(
                activity, "torre", "Misma red", new RectF(150, 90, 270, 250), () -> {}, () -> {});
        FrameLayout layer = new FrameLayout(activity);
        layer.addView(portal, new FrameLayout.LayoutParams(-1, -1));
        layer.measure(View.MeasureSpec.makeMeasureSpec(420, View.MeasureSpec.EXACTLY),
                View.MeasureSpec.makeMeasureSpec(880, View.MeasureSpec.EXACTLY));
        layer.layout(0, 0, 420, 880);
        assertEquals(PortaPortal.Phase.WAITING, portal.phase());
        portal.error(null);
        assertEquals(PortaPortal.Phase.ERROR, portal.phase());
        boolean[] cancelled = {false};
        portal.close(() -> cancelled[0] = true);
        assertTrue(cancelled[0]);
        assertEquals(0, layer.getChildCount());
    }
}
