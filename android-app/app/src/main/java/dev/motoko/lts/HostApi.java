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

import java.security.SecureRandom;
import java.util.List;
import java.util.Locale;

/**
 * Android host bridge for the Motoko agent.
 *
 * The Linux user-space kernel must not call Android framework classes directly.
 * It asks this class through host_jni.c for host facts: build properties,
 * battery, display, settings, storage, network.  nativeDispatch() is the
 * static JNI entry point; no guest pointer or host file descriptor crosses it.
 * Every call runs in the app process and uses public Android APIs; calls that
 * need signature permissions fail loudly instead of pretending to succeed.
 */
public final class HostApi {
    private static volatile Context appCtx;
    private static volatile boolean nativeReady;
    private static volatile String nativeError = "not_installed";
    private static final SecureRandom RNG = new SecureRandom();

    private HostApi() {}

    /** Remember the app context and register the JNI provider once. */
    private static void bind(Context ctx) {
        if (ctx != null) appCtx = ctx.getApplicationContext();
        if (nativeReady) return;
        synchronized (HostApi.class) {
            if (nativeReady) return;
            try {
                if (NativeHost.install()) {
                    nativeReady = true;
                    nativeError = "ok";
                } else {
                    nativeError = "provider_not_registered";
                }
            } catch (Throwable t) {
                nativeError = t.getClass().getSimpleName() + ": " + t.getMessage();
            }
        }
    }

    public static String nativeStatus() { return nativeError; }


    public static String call(Context ctx, String action, String query) {
        bind(ctx);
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
                case "native": return nativeProbe(query);
                default: return "unknown android_api action: " + a
                        + "\nuse: info|battery|display|packages|setting|storage|network|power|user|vibrate|native";
            }
        } catch (Throwable t) {
            return "android_api " + a + " failed: " + t.getClass().getSimpleName()
                    + ": " + t.getMessage();
        }
    }

    /** Exercise C -> JNI -> Java -> C. query: info|clock|random:N|android:action */
    private static String nativeProbe(String query) {
        String q = query == null ? "info" : query.trim();
        try {
            if (q.equals("info")) return NativeHost.probe(0, "");
            if (q.equals("clock")) return NativeHost.probe(1, "");
            if (q.startsWith("random:")) return NativeHost.probe(2, q.substring(7));
            if (q.startsWith("android:")) return NativeHost.probe(3, q.substring(8));
            return "use: native info|clock|random:N|android:action";
        } catch (Throwable t) {
            return "native bridge failed: " + t.getClass().getSimpleName() + ": " + t.getMessage();
        }
    }

    /** Static entry point used by host_jni.c. Only bounded text crosses JNI. */
    public static String nativeDispatch(int op, String request) {
        Context ctx = appCtx;
        switch (op) {
            case 0: /* host info */
                if (ctx == null) return "error=no_context";
                return call(ctx, "info", "");
            case 1: { /* clock, same key=value shape as the C default */
                long real = System.currentTimeMillis();
                long mono = System.nanoTime();
                return "realtime_ns=" + (real * 1000000L) + "\nmonotonic_ns=" + mono + "\n";
            }
            case 2: { /* entropy, request is a byte count */
                int want = 32;
                try { if (request != null && !request.trim().isEmpty()) want = Integer.parseInt(request.trim()); }
                catch (NumberFormatException ignored) { }
                if (want <= 0) return "error=bad_count";
                if (want > 64) want = 64;
                byte[] bytes = new byte[want];
                RNG.nextBytes(bytes);
                StringBuilder b = new StringBuilder(want * 2 + 1);
                for (byte v : bytes) b.append(String.format(Locale.US, "%02x", v & 0xff));
                b.append('\n');
                return b.toString();
            }
            case 3: { /* Android action[:query] */
                if (ctx == null) return "error=no_context";
                String r = request == null ? "info" : request.trim();
                int colon = r.indexOf(':');
                String action = colon < 0 ? r : r.substring(0, colon);
                String query = colon < 0 ? "" : r.substring(colon + 1);
                return call(ctx, action, query);
            }
            default:
                return "error=unknown_host_op";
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
