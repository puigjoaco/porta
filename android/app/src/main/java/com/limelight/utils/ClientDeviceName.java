package com.limelight.utils;

import android.content.Context;
import android.os.Build;
import android.provider.Settings;

/** Human-readable pairing label; independent of the persistent client identity. */
public final class ClientDeviceName {
    private static final int MAX_CODE_POINTS = 64;
    private ClientDeviceName() {}

    public static String read(Context context) {
        String name = null;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N_MR1) {
            try {
                name = Settings.Global.getString(context.getContentResolver(), Settings.Global.DEVICE_NAME);
            } catch (SecurityException ignored) {
                // Some device policies prevent reading the user-visible name.
            }
        }
        return normalize(name, Build.MODEL);
    }

    public static String normalize(String preferred, String model) {
        String name = preferred == null ? "" : preferred.trim();
        if (name.isEmpty()) name = model == null ? "" : model.trim();
        if (name.isEmpty()) name = "Android";
        int count = name.codePointCount(0, name.length());
        if (count > MAX_CODE_POINTS) name = name.substring(0, name.offsetByCodePoints(0, MAX_CODE_POINTS));
        return name.trim();
    }
}
