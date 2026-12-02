package dev.motoko.lts;

import android.app.ActivityManager;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageInfo;
import android.net.ConnectivityManager;
import android.net.LinkAddress;
import android.net.LinkProperties;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.os.BatteryManager;
import android.os.Build;
import android.os.Environment;
import android.os.StatFs;
import android.os.SystemClock;
import android.util.DisplayMetrics;
import android.view.WindowManager;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.List;
import java.util.Locale;

/** Collects the device/runtime facts shown by the system info screen. */
public final class SystemInfo {
    public static final class Section {
        public final String title;
        public final List<String[]> rows = new ArrayList<>();
        Section(String title) { this.title = title; }
        void add(String k, String v) { rows.add(new String[]{k, v}); }
    }

    private SystemInfo() {}

    public static List<Section> collect(Context ctx) {
        List<Section> out = new ArrayList<>();

        Section device = new Section("设备");
        device.add("型号", Build.MANUFACTURER + " " + Build.MODEL);
        device.add("设备代号", Build.DEVICE + " / " + Build.PRODUCT);
        device.add("硬件", Build.HARDWARE + " · " + Build.BOARD);
        device.add("Android", Build.VERSION.RELEASE + "  (API " + Build.VERSION.SDK_INT + ")");
        device.add("安全补丁", safe(Build.VERSION.SECURITY_PATCH, "未知"));
        device.add("Build ID", safe(Build.ID, "未知"));
        out.add(device);

        Section cpu = new Section("处理器");
        cpu.add("ABI", join(Build.SUPPORTED_ABIS));
        cpu.add("核心", Runtime.getRuntime().availableProcessors() + " 核");
        String cpuName = cpuModel();
        if (cpuName != null) cpu.add("型号", cpuName);
        String maxFreq = cpuMaxFreq();
        if (maxFreq != null) cpu.add("最高频率", maxFreq);
        out.add(cpu);

        Section mem = new Section("内存");
        ActivityManager am = (ActivityManager) ctx.getSystemService(Context.ACTIVITY_SERVICE);
        ActivityManager.MemoryInfo mi = new ActivityManager.MemoryInfo();
        am.getMemoryInfo(mi);
        mem.add("总内存", bytes(mi.totalMem));
        mem.add("可用", bytes(mi.availMem) + "  (" + percent(mi.availMem, mi.totalMem) + " 可用)");
        mem.add("低内存阈值", bytes(mi.threshold));
        mem.add("App 堆上限", bytes(Runtime.getRuntime().maxMemory()));
        out.add(mem);

        Section storage = new Section("存储");
        storage.add("数据分区", describeFs(new File(ctx.getFilesDir().getAbsolutePath())));
        File ext = Environment.getExternalStorageDirectory();
        if (ext != null) {
            try {
                storage.add("共享存储", describeFs(ext));
            } catch (Exception e) {
                storage.add("共享存储", "不可用");
            }
        }
        out.add(storage);

        Section display = new Section("显示");
        try {
            WindowManager wm = (WindowManager) ctx.getSystemService(Context.WINDOW_SERVICE);
            DisplayMetrics dm = new DisplayMetrics();
            wm.getDefaultDisplay().getRealMetrics(dm);
            display.add("分辨率", dm.widthPixels + " × " + dm.heightPixels + " px");
            display.add("密度", dm.densityDpi + " dpi  (" + String.format(Locale.US, "%.2f", dm.density) + "x)");
            display.add("刷新率", String.format(Locale.US, "%.1f Hz", wm.getDefaultDisplay().getRefreshRate()));
        } catch (Exception e) {
            display.add("状态", "读取失败");
        }
        out.add(display);

        Section battery = new Section("电池");
        try {
            Intent b = ctx.registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
            if (b != null) {
                int level = b.getIntExtra(BatteryManager.EXTRA_LEVEL, -1);
                int scale = b.getIntExtra(BatteryManager.EXTRA_SCALE, -1);
                int pct = (level >= 0 && scale > 0) ? (level * 100 / scale) : -1;
                battery.add("电量", (pct >= 0 ? pct + "%" : "未知"));
                battery.add("状态", batteryStatus(b.getIntExtra(BatteryManager.EXTRA_STATUS, -1)));
                battery.add("健康", batteryHealth(b.getIntExtra(BatteryManager.EXTRA_HEALTH, -1)));
                int temp = b.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, -1);
                if (temp > 0) battery.add("温度", String.format(Locale.US, "%.1f °C", temp / 10.0));
                int volt = b.getIntExtra(BatteryManager.EXTRA_VOLTAGE, -1);
                if (volt > 0) battery.add("电压", volt + " mV");
            } else {
                battery.add("状态", "无数据");
            }
        } catch (Exception e) {
            battery.add("状态", "读取失败");
        }
        out.add(battery);

        Section net = new Section("网络");
        try {
            ConnectivityManager cm = (ConnectivityManager) ctx.getSystemService(Context.CONNECTIVITY_SERVICE);
            Network active = cm.getActiveNetwork();
            NetworkCapabilities caps = active == null ? null : cm.getNetworkCapabilities(active);
            if (caps == null) {
                net.add("连接", "离线");
            } else {
                net.add("连接", transports(caps));
                net.add("计费", caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_METERED) ? "不计费" : "计费网络");
                LinkProperties lp = cm.getLinkProperties(active);
                if (lp != null) {
                    net.add("地址", addresses(lp));
                    if (lp.getDnsServers() != null && !lp.getDnsServers().isEmpty()) {
                        List<String> dns = new ArrayList<>();
                        for (java.net.InetAddress a : lp.getDnsServers()) dns.add(a.getHostAddress());
                        net.add("DNS", join(dns));
                    }
                }
            }
        } catch (Exception e) {
            net.add("连接", "不可读取（缺少网络权限）");
        }
        out.add(net);

        Section runtime = new Section("运行时");
        runtime.add("MoAgent", appVersion(ctx));
        runtime.add("用户态", "Motoko LTS " + Bootstrap.ROOTFS_VERSION + " · " + join(Build.SUPPORTED_ABIS));
        runtime.add("rootfs", Bootstrap.rootfsReady(ctx) ? Bootstrap.ROOTFS_VERSION + " · 已解包" : Bootstrap.ROOTFS_VERSION + " · 未解包");
        runtime.add("软件包", installedPackages(ctx) + " motoko pkg");
        runtime.add("进程", Bootstrap.isArm() ? "mk · a64mk（自有用户态）" : "proot · " + System.getProperty("os.arch"));
        runtime.add("运行时长", uptime(SystemClock.elapsedRealtime()));
        runtime.add("Java VM", System.getProperty("java.vm.name") + " · " + System.getProperty("java.vm.version"));
        out.add(runtime);
        return out;
    }

    public static String plain(Context ctx) {
        StringBuilder b = new StringBuilder();
        for (Section s : collect(ctx)) {
            b.append("# ").append(s.title).append('\n');
            for (String[] r : s.rows) b.append(r[0]).append(": ").append(r[1]).append('\n');
            b.append('\n');
        }
        return b.toString().trim();
    }

    private static int installedPackages(Context ctx) {
        File status = new File(new Bootstrap(ctx).rootfs, "var/lib/dpkg/status");
        int n = 0;
        try (BufferedReader r = new BufferedReader(new FileReader(status))) {
            String line;
            while ((line = r.readLine()) != null) {
                if (line.startsWith("Status: install ok installed")) n++;
            }
        } catch (Exception ignored) {}
        return n;
    }

    private static String appVersion(Context ctx) {
        try {
            PackageInfo pi = ctx.getPackageManager().getPackageInfo(ctx.getPackageName(), 0);
            return pi.versionName + " (" + (Build.VERSION.SDK_INT >= 28 ? pi.getLongVersionCode() : pi.versionCode) + ")";
        } catch (Exception e) {
            return "3.3.0";
        }
    }

    private static String cpuModel() {
        String[] names = {"Hardware", "model name", "chipname"};
        try (BufferedReader r = new BufferedReader(new FileReader("/proc/cpuinfo"))) {
            String line;
            int n = 0;
            while ((line = r.readLine()) != null && n < 200) {
                n++;
                int c = line.indexOf(':');
                if (c < 0) continue;
                String k = line.substring(0, c).trim();
                for (String name : names) {
                    if (k.equalsIgnoreCase(name)) {
                        String v = line.substring(c + 1).trim();
                        if (v.length() > 0 && !v.matches("[0-9]+")) return v;
                    }
                }
            }
        } catch (Exception ignored) {}
        return null;
    }

    private static String cpuMaxFreq() {
        try (BufferedReader r = new BufferedReader(new FileReader(
                "/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq"))) {
            String s = r.readLine();
            long khz = Long.parseLong(s.trim());
            return String.format(Locale.US, "%.2f GHz", khz / 1_000_000.0);
        } catch (Exception ignored) {}
        return null;
    }

    private static String describeFs(File f) {
        try {
            StatFs s = new StatFs(f.getAbsolutePath());
            long total = s.getBlockCountLong() * s.getBlockSizeLong();
            long free = s.getAvailableBlocksLong() * s.getBlockSizeLong();
            return bytes(total) + " 总 / " + bytes(free) + " 可用";
        } catch (Exception e) {
            return "不可用";
        }
    }

    private static String bytes(long b) {
        if (b >= 1024L * 1024 * 1024) return String.format(Locale.US, "%.1f GB", b / (1024.0 * 1024 * 1024));
        if (b >= 1024L * 1024) return String.format(Locale.US, "%.0f MB", b / (1024.0 * 1024));
        return b + " B";
    }

    private static String percent(long a, long b) {
        if (b <= 0) return "0%";
        return String.format(Locale.US, "%.0f%%", a * 100.0 / b);
    }

    private static String uptime(long ms) {
        long s = ms / 1000;
        long d = s / 86400, h = (s % 86400) / 3600, m = (s % 3600) / 60;
        if (d > 0) return d + "d " + h + "h " + m + "m";
        if (h > 0) return h + "h " + m + "m";
        return m + "m";
    }

    private static String batteryStatus(int s) {
        switch (s) {
            case BatteryManager.BATTERY_STATUS_CHARGING: return "充电中";
            case BatteryManager.BATTERY_STATUS_DISCHARGING: return "放电中";
            case BatteryManager.BATTERY_STATUS_FULL: return "已充满";
            case BatteryManager.BATTERY_STATUS_NOT_CHARGING: return "未充电";
            default: return "未知";
        }
    }

    private static String batteryHealth(int h) {
        switch (h) {
            case BatteryManager.BATTERY_HEALTH_GOOD: return "良好";
            case BatteryManager.BATTERY_HEALTH_OVERHEAT: return "过热";
            case BatteryManager.BATTERY_HEALTH_DEAD: return "损坏";
            case BatteryManager.BATTERY_HEALTH_OVER_VOLTAGE: return "电压过高";
            case BatteryManager.BATTERY_HEALTH_COLD: return "过冷";
            default: return "未知";
        }
    }

    private static String transports(NetworkCapabilities c) {
        List<String> t = new ArrayList<>();
        if (c.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)) t.add("Wi-Fi");
        if (c.hasTransport(NetworkCapabilities.TRANSPORT_CELLULAR)) t.add("移动数据");
        if (c.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)) t.add("以太网");
        if (c.hasTransport(NetworkCapabilities.TRANSPORT_VPN)) t.add("VPN");
        if (c.hasTransport(NetworkCapabilities.TRANSPORT_BLUETOOTH)) t.add("蓝牙");
        if (t.isEmpty()) t.add("已连接");
        return join(t);
    }

    private static String addresses(LinkProperties lp) {
        List<String> a = new ArrayList<>();
        for (LinkAddress la : lp.getLinkAddresses()) {
            String host = la.getAddress().getHostAddress();
            if (host != null && !host.startsWith("fe80")) a.add(host);
        }
        return a.isEmpty() ? "无地址" : join(a);
    }

    private static String join(String... parts) {
        StringBuilder b = new StringBuilder();
        for (String p : parts) {
            if (p == null || p.length() == 0) continue;
            if (b.length() > 0) b.append(" · ");
            b.append(p);
        }
        return b.toString();
    }

    private static String join(List<String> parts) { return join(parts.toArray(new String[0])); }

    private static String safe(String s, String fallback) {
        return (s == null || s.length() == 0) ? fallback : s;
    }
}
