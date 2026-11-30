package com.limelight.porta;

import static com.limelight.porta.PortaViews.*;

import android.content.Context;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.view.Gravity;
import android.view.View;
import android.widget.*;
import com.limelight.R;

public final class PairingViews {
    private PairingViews() {}
    public static GradientDrawable digitBackground(Context c, boolean error) {
        int base = color(c, R.color.porta_surface_container_high);
        GradientDrawable bg = new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM,
                new int[] {androidx.core.graphics.ColorUtils.blendARGB(
                                   base, 0xFFFF5A1F, error ? .1f : .2f),
                        androidx.core.graphics.ColorUtils.blendARGB(base, 0xFFFFA04A, .1f)});
        bg.setCornerRadii(new float[] {dp(c, 30), dp(c, 30), dp(c, 30), dp(c, 30), dp(c, 10),
                dp(c, 10), dp(c, 10), dp(c, 10)});
        bg.setStroke(dp(c, 1.5f),
                error ? color(c, R.color.porta_warning)
                      : androidx.core.graphics.ColorUtils.setAlphaComponent(
                                color(c, R.color.porta_primary), 153));
        return bg;
    }
    public static LinearLayout code(Context c, String value) {
        LinearLayout digits = row(c);
        digits.setGravity(Gravity.CENTER);
        digits.setContentDescription(c.getString(R.string.porta_pin_accessible) + ": " + value);
        for (char ch : value.toCharArray()) {
            TextView digit = text(c, String.valueOf(ch), 34, true);
            digit.setGravity(Gravity.CENTER);
            digit.setPadding(0, dp(c, 8), 0, 0);
            digit.setFontFeatureSettings("\"tnum\"");
            digit.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
            digit.setBackground(digitBackground(c, false));
            LinearLayout.LayoutParams lp = size(c, 56, 74);
            lp.leftMargin = digits.getChildCount() == 0 ? 0 : dp(c, 10);
            digits.addView(digit, lp);
        }
        return digits;
    }
}
