package dev.motoko.lts;

import android.content.Context;
import android.content.res.Configuration;
import android.hardware.display.DisplayManager;
import android.net.ConnectivityManager;
import android.net.LinkProperties;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.os.BatteryManager;
import android.os.Build;
import android.os.PowerManager;
import android.os.storage.StorageManager;
import android.os.storage.StorageVolume;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.os.UserManager;
import android.provider.Settings;
import android.view.Display;

import java.util.List;

/**
 * Android host bridge for the Motoko agent.
 *
 * The Linux user-space kernel must not call Android framework classes directly.
 * It asks this class (or a future JNI facade with the same operations) for
 * host facts: build properties, battery, display, settings, storage, network.
 * Every call runs in the app process and uses public Android APIs; calls that
 * need signature permissions fail loudly instead of pretending to succeed.
 */
public final class HostApi {
    private HostApi() {}

    public static String call(Context ctx, String action, String query) {
        String a = action == null ? "info" : action.trim().toLowerCase();
        try {
            switch (a) {
                case "info": return info(ctx);
                case "battery": return battery(ctx);
                case "display": return display(ctx);
                case "packages": return packages(ctx, query);
                case "setting": return setting(ctx, query);
                case "storage": return storage(ctx);
                case "network": return network(ctx);
                case "power": return power(ctx);
                case "user": return user(ctx);
                case "vibrate": return vibrate(ctx, query);
                default: return "unknown android_api action: " + a
                        + "\nuse: info|battery|display|packages|setting|storage|network|power|user|vibrate";
            }
        } catch (Throwable t) {
            return "android_api " + a + " failed: " + t.getClass().getSimpleName()
                    + ": " + t.getMessage();
        }
    }

    private static String info(Context ctx) {
        StringBuilder b = new StringBuilder();
        b.append("build.manufacturer=").append(Build.MANUFACTURER).append('\n');
        b.append("build.brand=").append(Build.BRAND).append('\n');
        b.append("build.model=").append(Build.MODEL).append('\n');
        b.append("build.device=").append(Build.DEVICE).append('\n');
        b.append("build.product=").append(Build.PRODUCT).append('\n');
        b.append("build.hardware=").append(Build.HARDWARE).append('\n');
        b.append("build.fingerprint=").append(Build.FINGERPRINT).append('\n');
        b.append("build.id=").append(Build.ID).append('\n');
        b.append("build.type=").append(Build.TYPE).append('\n');
        b.append("build.tags=").append(Build.TAGS).append('\n');
        b.append("version.release=").append(Build.VERSION.RELEASE).append('\n');
        b.append("version.sdk=").append(Build.VERSION.SDK_INT).append('\n');
        b.append("version.security_patch=").append(Build.VERSION.SECURITY_PATCH).append('\n');
        b.append("abi=").append(Build.SUPPORTED_ABIS.length > 0 ? Build.SUPPORTED_ABIS[0] : "?").append('\n');
        b.append("abis=");
        for (int i = 0; i < Build.SUPPORTED_ABIS.length; i++) {
            if (i > 0) b.append(',');
            b.append(Build.SUPPORTED_ABIS[i]);
        }
        b.append('\n');
        b.append("app.package=").append(ctx.getPackageName()).append('\n');
        b.append("app.uid=").append(ctx.getApplicationInfo().uid).append('\n');
        return b.toString().trim();
    }

    private static String battery(Context ctx) {
        BatteryManager bm = (BatteryManager) ctx.getSystemService(Context.BATTERY_SERVICE);
        StringBuilder b = new StringBuilder();
        if (bm == null) return "BatteryManager unavailable";
        b.append("capacity=").append(pct(bm.getIntProperty(BatteryManager.BATTERY_PROPERTY_CAPACITY))).append('\n');
        b.append("status=").append(batteryStatus(bm.getIntProperty(BatteryManager.BATTERY_PROPERTY_STATUS))).append('\n');
        b.append("current_now_ua=").append(bm.getIntProperty(BatteryManager.BATTERY_PROPERTY_CURRENT_NOW)).append('\n');
        b.append("charge_counter_uah=").append(bm.getIntProperty(BatteryManager.BATTERY_PROPERTY_CHARGE_COUNTER)).append('\n');
        return b.toString().trim();
    }

    private static String display(Context ctx) {
        DisplayManager dm = (DisplayManager) ctx.getSystemService(Context.DISPLAY_SERVICE);
        if (dm == null) return "DisplayManager unavailable";
        Display[] ds = dm.getDisplays();
        StringBuilder b = new StringBuilder();
        b.append("count=").append(ds.length).append('\n');
        for (int i = 0; i < ds.length; i++) {
            Display d = ds[i];
            android.util.DisplayMetrics m = new android.util.DisplayMetrics();
            d.getRealMetrics(m);
            b.append("display[").append(i).append("].id=").append(d.getDisplayId()).append('\n');
            b.append("display[").append(i).append("].name=").append(d.getName()).append('\n');
            b.append("display[").append(i).append("].size=").append(m.widthPixels).append('x').append(m.heightPixels).append('\n');
            b.append("display[").append(i).append("].densityDpi=").append(m.densityDpi).append('\n');
            b.append("display[").append(i).append("].refreshHz=").append(d.getRefreshRate()).append('\n');
            if (Build.VERSION.SDK_INT >= 23) {
                Display.Mode mode = d.getMode();
                if (mode != null) {
                    b.append("display[").append(i).append("].mode=")
                            .append(mode.getPhysicalWidth()).append('x')
                            .append(mode.getPhysicalHeight()).append('@')
                            .append(mode.getRefreshRate()).append('\n');
                }
            }
        }
        Configuration c = ctx.getResources().getConfiguration();
        b.append("config.orientation=").append(c.orientation).append('\n');
        b.append("config.densityDpi=").append(c.densityDpi).append('\n');
        return b.toString().trim();
    }

    private static String packages(Context ctx, String query) {
        List<android.content.pm.PackageInfo> list =
                ctx.getPackageManager().getInstalledPackages(0);
        String q = query == null ? "" : query.trim().toLowerCase();
        StringBuilder b = new StringBuilder();
        int shown = 0;
        b.append("count=").append(list.size()).append('\n');
        for (android.content.pm.PackageInfo pi : list) {
            String name = pi.packageName;
            if (q.length() > 0 && !name.toLowerCase().contains(q)) continue;
            if (shown++ >= 80) { b.append("... truncated\n"); break; }
            b.append(name);
            if (pi.applicationInfo != null) {
                b.append(" uid=").append(pi.applicationInfo.uid);
                b.append(" sys=").append((pi.applicationInfo.flags & android.content.pm.ApplicationInfo.FLAG_SYSTEM) != 0);
            }
            b.append('\n');
        }
        return b.toString().trim();
    }

    private static String setting(Context ctx, String query) {
        // query: "system:key", "secure:key", "global:key"
        // or "system:key=value" to write. Writes need the matching permission.
        String q = query == null ? "" : query.trim();
        int colon = q.indexOf(':');
        if (colon <= 0) return "usage: setting system:key | secure:key | global:key[=value]";
        String ns = q.substring(0, colon).toLowerCase();
        String rest = q.substring(colon + 1);
        int eq = rest.indexOf('=');
        String key = eq < 0 ? rest : rest.substring(0, eq);
        String value = eq < 0 ? null : rest.substring(eq + 1);
        if (key.length() == 0) return "empty setting key";
        if (value == null) {
            String v;
            if ("system".equals(ns)) v = Settings.System.getString(ctx.getContentResolver(), key);
            else if ("secure".equals(ns)) v = Settings.Secure.getString(ctx.getContentResolver(), key);
            else if ("global".equals(ns)) v = Settings.Global.getString(ctx.getContentResolver(), key);
            else return "namespace must be system|secure|global";
            return ns + ":" + key + "=" + (v == null ? "<null>" : v);
        }
        boolean ok;
        try {
            if ("system".equals(ns)) ok = Settings.System.putString(ctx.getContentResolver(), key, value);
            else if ("secure".equals(ns)) ok = Settings.Secure.putString(ctx.getContentResolver(), key, value);
            else if ("global".equals(ns)) ok = Settings.Global.putString(ctx.getContentResolver(), key, value);
            else return "namespace must be system|secure|global";
        } catch (SecurityException se) {
            return ns + ":" + key + " write denied by Android: " + se.getMessage();
        }
        String readback = null;
        if (ok) {
            if ("system".equals(ns)) readback = Settings.System.getString(ctx.getContentResolver(), key);
            else if ("secure".equals(ns)) readback = Settings.Secure.getString(ctx.getContentResolver(), key);
            else readback = Settings.Global.getString(ctx.getContentResolver(), key);
        }
        return ns + ":" + key + " write=" + ok + " readback=" + readback;
    }

    private static String storage(Context ctx) {
        StorageManager sm = (StorageManager) ctx.getSystemService(Context.STORAGE_SERVICE);
        if (sm == null) return "StorageManager unavailable";
        List<StorageVolume> vols = sm.getStorageVolumes();
        StringBuilder b = new StringBuilder();
        b.append("volumes=").append(vols.size()).append('\n');
        for (StorageVolume v : vols) {
            b.append("volume.uuid=").append(v.getUuid()).append('\n');
            b.append("volume.description=").append(v.getDescription(ctx)).append('\n');
            b.append("volume.state=").append(v.getState()).append('\n');
            b.append("volume.primary=").append(v.isPrimary()).append('\n');
            b.append("volume.removable=").append(v.isRemovable()).append('\n');
        }
        return b.toString().trim();
    }

    private static String network(Context ctx) {
        ConnectivityManager cm = (ConnectivityManager) ctx.getSystemService(Context.CONNECTIVITY_SERVICE);
        if (cm == null) return "ConnectivityManager unavailable";
        Network n = cm.getActiveNetwork();
        if (n == null) return "active_network=<null>";
        NetworkCapabilities nc = cm.getNetworkCapabilities(n);
        LinkProperties lp = cm.getLinkProperties(n);
        StringBuilder b = new StringBuilder();
        b.append("active_network=yes\n");
        if (lp != null) b.append("interface=").append(lp.getInterfaceName()).append('\n');
        if (nc != null) {
            b.append("wifi=").append(nc.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)).append('\n');
            b.append("cellular=").append(nc.hasTransport(NetworkCapabilities.TRANSPORT_CELLULAR)).append('\n');
            b.append("ethernet=").append(nc.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)).append('\n');
            b.append("vpn=").append(nc.hasTransport(NetworkCapabilities.TRANSPORT_VPN)).append('\n');
            b.append("down_kbps=").append(nc.getLinkDownstreamBandwidthKbps()).append('\n');
            b.append("up_kbps=").append(nc.getLinkUpstreamBandwidthKbps()).append('\n');
        }
        return b.toString().trim();
    }

    private static String power(Context ctx) {
        PowerManager pm = (PowerManager) ctx.getSystemService(Context.POWER_SERVICE);
        if (pm == null) return "PowerManager unavailable";
        return "interactive=" + pm.isInteractive()
                + "\npower_save=" + pm.isPowerSaveMode()
                + "\nlow_power_standby=" + pm.isDeviceIdleMode();
    }

    private static String user(Context ctx) {
        UserManager um = (UserManager) ctx.getSystemService(Context.USER_SERVICE);
        if (um == null) return "UserManager unavailable";
        StringBuilder b = new StringBuilder();
        b.append("unlocked=").append(um.isUserUnlocked()).append('\n');
        b.append("system_user=").append(um.isSystemUser()).append('\n');
        b.append("user_count=").append(um.getUserCount()).append('\n');
        return b.toString().trim();
    }

    @SuppressWarnings("deprecation")
    private static String vibrate(Context ctx, String query) {
        Vibrator v = (Vibrator) ctx.getSystemService(Context.VIBRATOR_SERVICE);
        if (v == null || !v.hasVibrator()) return "vibrator unavailable";
        long ms = 200;
        try { if (query != null && query.trim().length() > 0) ms = Long.parseLong(query.trim()); }
        catch (NumberFormatException ignored) {}
        if (ms <= 0 || ms > 5000) ms = 200;
        if (Build.VERSION.SDK_INT >= 26) {
            v.vibrate(VibrationEffect.createOneShot(ms, VibrationEffect.DEFAULT_AMPLITUDE));
        } else {
            v.vibrate(ms);
        }
        return "vibrate=" + ms + "ms";
    }

    private static int pct(int v) { return v < 0 ? -1 : v; }
    private static String batteryStatus(int s) {
        switch (s) {
            case BatteryManager.BATTERY_STATUS_CHARGING: return "charging";
            case BatteryManager.BATTERY_STATUS_DISCHARGING: return "discharging";
            case BatteryManager.BATTERY_STATUS_FULL: return "full";
            case BatteryManager.BATTERY_STATUS_NOT_CHARGING: return "not_charging";
            default: return "unknown(" + s + ")";
        }
    }
}
