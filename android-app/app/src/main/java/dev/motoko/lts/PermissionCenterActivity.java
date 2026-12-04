package dev.motoko.lts;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.PowerManager;
import android.provider.Settings;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

/** Runtime permissions and the lifecycle switches an Android terminal actually needs. */
public class PermissionCenterActivity extends Activity {
    private static final int REQ_STORAGE = 51;
    private static final int REQ_NOTIFY = 52;

    private TextView storage, allFiles, notify, battery, auto, keep, network, shizuku, wireless;
    private static final String SHIZUKU_PKG = "moe.shizuku.privileged.api";

    private boolean zh() { return Lang.zh(this); }
    private String t(String zh, String en) { return Lang.t(this, zh, en); }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        build();
    }

    private void build() {
        LinearLayout root = MoUi.root(this);
        LinearLayout content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setBackground(MoUi.grid(this));

        MoUi.header(this, content, "MOAGENT / ACCESS", t("权限", "access"),
                t("权限不是功能，是契约。", "permission is not a feature. it is the contract."),
                t("设置", "settings"), this::finish);

        MoUi.section(content, "01", t("存储", "storage"), t("文件系统", "FILESYSTEM"), 0);
        MoUi.Row a = MoUi.row(content, this, "01", t("存储读写", "storage read / write"), statusStorage(), this::requestStorage);
        storage = a.value;
        a.order(1);
        MoUi.Row b = MoUi.row(content, this, "02", t("所有文件访问", "all files access"), statusAllFiles(), this::requestAllFiles);
        allFiles = b.value;
        b.order(2);

        MoUi.section(content, "02", t("信号", "signal"), t("网络 / 通知", "NETWORK / NOTIFY"), 1);
        MoUi.Row c = MoUi.row(content, this, "01", t("通知", "notifications"), statusNotify(), this::requestNotify);
        notify = c.value;
        c.order(3);
        network = MoUi.row(content, this, "02", t("网络", "network"),
                t("INTERNET · 始终可用", "INTERNET · always available"), null).value;
        network.setTextColor(MoUi.GREEN);

        MoUi.section(content, "03", t("生命周期", "lifecycle"), t("开机 / 电池", "BOOT / BATTERY"), 2);
        MoUi.Row d = MoUi.row(content, this, "01", t("电池优化", "battery optimization"), statusBattery(), this::requestBattery);
        battery = d.value;
        d.order(5);
        boolean[] autoState = {Prefs.autostart(this)};
        MoUi.Row e = MoUi.row(content, this, "02", t("开机自启", "autostart"),
                autoState[0] ? t("已开启  ·  开机广播", "on  ·  boot receiver")
                        : t("已关闭  ·  未启用", "off  ·  disabled"), null);
        auto = e.value;
        auto.setTextColor(autoState[0] ? MoUi.GREEN : MoUi.MUTED);
        e.view.setClickable(true); e.view.setFocusable(true);
        e.view.setOnClickListener(v -> {
            MoUi.haptic(v);
            autoState[0] = !autoState[0];
            Prefs.setAutostart(this, autoState[0]);
            auto.setText(autoState[0] ? t("已开启  ·  开机广播", "on  ·  boot receiver")
                    : t("已关闭  ·  未启用", "off  ·  disabled"));
            auto.setTextColor(autoState[0] ? MoUi.GREEN : MoUi.MUTED);
        });
        e.order(6);
        boolean[] keepState = {Prefs.keepAlive(this)};
        MoUi.Row f = MoUi.row(content, this, "03", t("后台保活", "keepalive"),
                keepState[0] ? t("已开启  ·  前台服务", "on  ·  foreground service")
                        : t("已关闭  ·  已停止", "off  ·  stopped"), null);
        keep = f.value;
        keep.setTextColor(keepState[0] ? MoUi.GREEN : MoUi.MUTED);
        f.view.setClickable(true); f.view.setFocusable(true);
        f.view.setOnClickListener(v -> {
            MoUi.haptic(v);
            keepState[0] = !keepState[0];
            Prefs.setKeepAlive(this, keepState[0]);
            keep.setText(keepState[0] ? t("已开启  ·  前台服务", "on  ·  foreground service")
                    : t("已关闭  ·  已停止", "off  ·  stopped"));
            keep.setTextColor(keepState[0] ? MoUi.GREEN : MoUi.MUTED);
        });
        f.order(7);

        MoUi.section(content, "04", t("Shizuku", "shizuku"), t("SHELL 权限", "SHELL ACCESS"), 3);
        MoUi.Row s1 = MoUi.row(content, this, "01", "Shizuku", statusShizuku(), this::shizukuAction);
        shizuku = s1.value;
        shizuku.setTextColor(ShizukuBridge.granted() ? MoUi.GREEN : MoUi.COPPER);
        s1.order(8);
        MoUi.Row s2 = MoUi.row(content, this, "02", t("无线调试", "wireless debugging"), statusWireless(),
                this::openDeveloperSettings);
        wireless = s2.value;
        s2.order(9);

        MoUi.section(content, "05", t("系统", "system"), t("已声明", "DECLARED"), 4);
        MoUi.Row g = MoUi.row(content, this, "01", t("前台服务", "foreground service"),
                t("FOREGROUND_SERVICE · 已声明", "FOREGROUND_SERVICE · declared"), null);
        g.value.setTextColor(MoUi.GREEN);
        g.order(10);
        MoUi.Row h = MoUi.row(content, this, "02", t("唤醒锁", "wake lock"),
                t("WAKE_LOCK · 已声明", "WAKE_LOCK · declared"), null);
        h.value.setTextColor(MoUi.GREEN);
        h.order(11);

        MoUi.footer(this, content);
        root.addView(MoUi.scroll(this, content),
                new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));
        setContentView(root);
    }

    @Override protected void onResume() {
        super.onResume();
        if (storage == null) return;
        storage.setText(statusStorage());
        allFiles.setText(statusAllFiles());
        notify.setText(statusNotify());
        battery.setText(statusBattery());
        auto.setText(Prefs.autostart(this) ? t("已开启  ·  开机广播", "on  ·  boot receiver")
                : t("已关闭  ·  未启用", "off  ·  disabled"));
        auto.setTextColor(Prefs.autostart(this) ? MoUi.GREEN : MoUi.MUTED);
        keep.setText(KeepAliveService.isRunning() ? t("已开启  ·  前台服务", "on  ·  foreground service")
                : t("已关闭  ·  已停止", "off  ·  stopped"));
        keep.setTextColor(KeepAliveService.isRunning() ? MoUi.GREEN : MoUi.MUTED);
        if (shizuku != null) {
            shizuku.setText(statusShizuku());
            shizuku.setTextColor(ShizukuBridge.granted() ? MoUi.GREEN : MoUi.COPPER);
        }
        if (wireless != null) wireless.setText(statusWireless());
    }


    private boolean shizukuInstalled() {
        try { getPackageManager().getPackageInfo(SHIZUKU_PKG, 0); return true; }
        catch (Exception e) { return false; }
    }

    private String statusShizuku() {
        if (!shizukuInstalled()) return t("未安装 · 点击安装", "not installed · tap to install");
        if (!ShizukuBridge.available()) return t("已安装 · 服务未运行", "installed · service off");
        if (!ShizukuBridge.granted()) return t("服务运行中 · 待授权", "running · not authorized");
        return t("已授权 · shell UID", "authorized · shell UID");
    }

    private String statusWireless() {
        if (Build.VERSION.SDK_INT < 30) return t("需要 Android 11+", "requires Android 11+");
        try {
            int on = Settings.Global.getInt(getContentResolver(), "adb_wifi_enabled", 0);
            return on == 1 ? t("已开启", "enabled") : t("已关闭 · 点击打开", "off · tap to open");
        } catch (Exception e) { return t("无法读取", "unreadable"); }
    }

    private void openShizuku() {
        Intent i = getPackageManager().getLaunchIntentForPackage(SHIZUKU_PKG);
        if (i == null) { openUrl("https://shizuku.rikka.app/"); return; }
        try { startActivity(i); } catch (Exception e) { openUrl("https://shizuku.rikka.app/"); }
    }

    private void openUrl(String url) {
        try { startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url))); } catch (Exception ignored) {}
    }

    private void shizukuAction() {
        if (!shizukuInstalled()) {
            AlertDialog.Builder b = new AlertDialog.Builder(this, R.style.MoDialog);
            b.setTitle("Shizuku");
            b.setMessage(t("还没有安装 Shizuku。它是通过无线调试或 root 启动的 ADB 服务，MoAgent 用它获得 shell 权限。\n\n安装并启动后，回到这里点“请求授权”，Shizuku 里就会出现 MoAgent。",
                    "Shizuku is not installed. It is an ADB service started via wireless debugging or root; MoAgent uses it for shell access.\n\nInstall and start it, then request access here. MoAgent will appear inside Shizuku."));
            b.setPositiveButton(t("打开官网", "Website"), (d, w) -> openUrl("https://shizuku.rikka.app/"));
            b.setNegativeButton(t("取消", "Cancel"), null);
            b.show();
            return;
        }
        if (!ShizukuBridge.available()) {
            AlertDialog.Builder b = new AlertDialog.Builder(this, R.style.MoDialog);
            b.setTitle("Shizuku");
            b.setMessage(t("Shizuku 已安装，但服务没有运行。先在 Shizuku 内启动服务（无线调试或 root），再回来授权。",
                    "Shizuku is installed but its service is off. Start it inside Shizuku (wireless debugging or root), then request access here."));
            b.setPositiveButton(t("打开 Shizuku", "Open Shizuku"), (d, w) -> openShizuku());
            b.setNegativeButton(t("取消", "Cancel"), null);
            b.show();
            return;
        }
        if (!ShizukuBridge.granted()) {
            Toast.makeText(this, t("正在请求授权，请在 Shizuku 弹窗中点允许", "Requesting access; approve the Shizuku dialog"), Toast.LENGTH_LONG).show();
            ShizukuBridge.request(granted -> runOnUiThread(() -> {
                if (shizuku != null) {
                    shizuku.setText(statusShizuku());
                    shizuku.setTextColor(granted ? MoUi.GREEN : MoUi.COPPER);
                }
                Toast.makeText(this, granted ? t("Shizuku 已授权", "Shizuku granted")
                        : t("未授权。请确认 Shizuku 服务正在运行，再试一次", "Not granted. Confirm Shizuku is running and retry"), Toast.LENGTH_LONG).show();
            }));
            return;
        }
        openShizuku();
    }

    private boolean hasStorage() {
        if (Build.VERSION.SDK_INT < 23) return true;
        boolean read = checkSelfPermission(Manifest.permission.READ_EXTERNAL_STORAGE)
                == PackageManager.PERMISSION_GRANTED;
        if (Build.VERSION.SDK_INT <= 28) {
            read = read && checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE)
                    == PackageManager.PERMISSION_GRANTED;
        }
        return read;
    }

    private boolean hasAllFiles() {
        if (Build.VERSION.SDK_INT < 30) return true;
        try { return Environment.isExternalStorageManager(); } catch (Exception e) { return false; }
    }

    private boolean hasNotify() {
        if (Build.VERSION.SDK_INT < 33) return true;
        return checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS)
                == PackageManager.PERMISSION_GRANTED;
    }

    private boolean ignoringBattery() {
        try {
            PowerManager pm = (PowerManager) getSystemService(POWER_SERVICE);
            return pm != null && pm.isIgnoringBatteryOptimizations(getPackageName());
        } catch (Exception e) { return false; }
    }

    private String statusStorage() { return hasStorage() ? t("已授权  ·  读写", "granted  ·  read + write")
            : t("未授权  ·  点击申请", "missing  ·  tap to grant"); }
    private String statusAllFiles() { return hasAllFiles() ? t("已授权  ·  所有文件", "granted  ·  all files")
            : t("未授权  ·  点击申请", "missing  ·  tap to grant"); }
    private String statusNotify() { return hasNotify() ? t("已授权  ·  通知", "granted  ·  alerts")
            : t("未授权  ·  点击申请", "missing  ·  tap to grant"); }
    private String statusBattery() { return ignoringBattery() ? t("不限制  ·  无限制", "unrestricted  ·  no limits")
            : t("已优化  ·  点击解除", "optimized  ·  tap to exempt"); }

    private void requestStorage() {
        if (hasStorage()) { Toast.makeText(this, t("存储权限已授权", "Storage permission already granted"), Toast.LENGTH_SHORT).show(); return; }
        requestPermissions(new String[]{Manifest.permission.READ_EXTERNAL_STORAGE,
                Manifest.permission.WRITE_EXTERNAL_STORAGE}, REQ_STORAGE);
    }

    private void requestAllFiles() {
        if (hasAllFiles()) { Toast.makeText(this, t("所有文件访问已授权", "All files access already granted"), Toast.LENGTH_SHORT).show(); return; }
        try {
            startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                    Uri.parse("package:" + getPackageName())));
        } catch (ActivityNotFoundException e) {
            try { startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION)); }
            catch (ActivityNotFoundException e2) { openDetails(); }
        }
    }

    private void requestNotify() {
        if (Build.VERSION.SDK_INT < 33) {
            Toast.makeText(this, t("此系统版本无需运行时通知权限", "This Android version needs no runtime notification permission"), Toast.LENGTH_SHORT).show();
            return;
        }
        requestPermissions(new String[]{Manifest.permission.POST_NOTIFICATIONS}, REQ_NOTIFY);
    }

    private void requestBattery() {
        if (ignoringBattery()) { Toast.makeText(this, t("已忽略电池优化", "Battery optimization already ignored"), Toast.LENGTH_SHORT).show(); return; }
        try {
            startActivity(new Intent(Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS,
                    Uri.parse("package:" + getPackageName())));
        } catch (ActivityNotFoundException e) { openDetails(); }
    }

    private void openDeveloperSettings() {
        try { startActivity(new Intent(Settings.ACTION_APPLICATION_DEVELOPMENT_SETTINGS)); }
        catch (ActivityNotFoundException e) { openDetails(); }
    }

    private void openDetails() {
        try {
            startActivity(new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS,
                    Uri.parse("package:" + getPackageName())));
        } catch (Exception e) { Toast.makeText(this, t("无法打开应用详情", "Cannot open app details"), Toast.LENGTH_SHORT).show(); }
    }

    @Override public void onRequestPermissionsResult(int req, String[] perms, int[] res) {
        super.onRequestPermissionsResult(req, perms, res);
        onResume();
    }
}
