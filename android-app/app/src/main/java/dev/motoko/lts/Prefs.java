package dev.motoko.lts;

import android.content.ComponentName;
import android.content.Context;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;

/** Small durable app switches. AI config lives separately in AiConfig. */
public final class Prefs {
    private static final String NAME = "moagent";
    private static final String KEEP = "keepalive";
    private static final String BOOT = "autostart";

    private Prefs() {}

    public static boolean keepAlive(Context c) {
        return c.getSharedPreferences(NAME, Context.MODE_PRIVATE).getBoolean(KEEP, true);
    }

    public static void setKeepAlive(Context c, boolean on) {
        c.getSharedPreferences(NAME, Context.MODE_PRIVATE).edit().putBoolean(KEEP, on).apply();
        if (on) KeepAliveService.start(c); else KeepAliveService.stop(c);
    }

    public static boolean autostart(Context c) {
        int state = c.getPackageManager().getComponentEnabledSetting(
                new ComponentName(c, BootReceiver.class));
        if (state == PackageManager.COMPONENT_ENABLED_STATE_DISABLED
                || state == PackageManager.COMPONENT_ENABLED_STATE_DISABLED_USER) return false;
        return c.getSharedPreferences(NAME, Context.MODE_PRIVATE).getBoolean(BOOT, true);
    }

    public static void setAutostart(Context c, boolean on) {
        c.getSharedPreferences(NAME, Context.MODE_PRIVATE).edit().putBoolean(BOOT, on).apply();
        c.getPackageManager().setComponentEnabledSetting(new ComponentName(c, BootReceiver.class),
                on ? PackageManager.COMPONENT_ENABLED_STATE_ENABLED
                        : PackageManager.COMPONENT_ENABLED_STATE_DISABLED,
                PackageManager.DONT_KILL_APP);
    }
}
