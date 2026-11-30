package com.limelight.porta;

import static com.limelight.porta.PortaViews.*;

import android.content.Context;
import android.content.SharedPreferences;
import android.view.Gravity;
import android.widget.*;
import com.google.android.material.button.MaterialButton;
import com.limelight.R;

/** Android is a client: only its capture settings belong in this compact page. */
public final class PortaSettingsView extends LinearLayout {
    private final java.util.Map<String, android.widget.Switch> controls = new java.util.HashMap<>();
    private final SharedPreferences prefs;
    public PortaSettingsView(Context c, Runnable back, Runnable advanced, Runnable licenses) {
        super(c);
        setOrientation(VERTICAL);
        setBackgroundColor(color(c, R.color.porta_background));
        LinearLayout bar = row(c);
        bar.setPadding(dp(c, 16), 0, dp(c, 10), 0);
        MaterialButton devices = button(c, R.string.porta_devices, false);
        devices.setText("←  " + c.getString(R.string.porta_devices));
        devices.setOnClickListener(v -> back.run());
        bar.addView(devices, size(c, -2, 48));
        addView(bar, size(c, -1, 56));
        ScrollView scroll = new ScrollView(c);
        addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1));
        LinearLayout page = column(c);
        page.setPadding(dp(c, 14), dp(c, 20), dp(c, 14), dp(c, 20));
        scroll.addView(page, new ScrollView.LayoutParams(-1, -2));
        LinearLayout group = column(c);
        group.setBackground(panel(c, R.color.porta_surface_container_high, 18));
        page.addView(group, size(c, -1, -2));
        prefs =
                android.preference.PreferenceManager.getDefaultSharedPreferences(c);
        toggle(group, prefs, "checkbox_phone_microphone", R.string.porta_mic);
        toggle(group, prefs, "checkbox_phone_camera", R.string.porta_camera);
        space(page, 20);
        MaterialButton more = button(c, R.string.porta_advanced, false);
        more.setOnClickListener(v -> advanced.run());
        page.addView(more, size(c, -1, 52));
        space(page, 12);
        MaterialButton legal = button(c, R.string.title_licenses, false);
        legal.setOnClickListener(v -> licenses.run());
        page.addView(legal, size(c, -1, 52));
    }
    public void refreshPreferences() {
        for (java.util.Map.Entry<String, android.widget.Switch> entry : controls.entrySet()) {
            boolean checked = prefs.getBoolean(entry.getKey(), true);
            if (entry.getValue().isChecked() != checked) entry.getValue().setChecked(checked);
        }
    }
    private void toggle(LinearLayout group, SharedPreferences prefs, String key, int label) {
        Context c = group.getContext();
        LinearLayout row = row(c);
        row.setPadding(dp(c, 18), dp(c, 10), dp(c, 16), dp(c, 10));
        row.setMinimumHeight(dp(c, 62));
        TextView text = text(c, c.getString(label), 14, true);
        text.setTextSize(14.5f);
        row.addView(text, new LinearLayout.LayoutParams(0, -2, 1));
        android.widget.Switch control = new PortaSwitch(c);
        controls.put(key, control);
        control.setShowText(false);
        control.setChecked(prefs.getBoolean(key, true));
        control.setContentDescription(c.getString(label));
        control.setOnCheckedChangeListener((b, on) -> prefs.edit().putBoolean(key, on).apply());
        row.addView(control, size(c, 52, 48));
        text.setOnClickListener(v -> control.setChecked(!control.isChecked()));
        group.addView(row, size(c, -1, -2));
    }
}
