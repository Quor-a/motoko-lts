package dev.motoko.lts;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.PowerManager;
import android.provider.Settings;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import static android.widget.LinearLayout.HORIZONTAL;
import static android.widget.LinearLayout.VERTICAL;

/**
 * A calm, product-grade settings surface: grouped cards, real state, no terminal
 * decoration and no fake controls.
 */
public class SettingsActivity extends Activity {
    private static final String SHIZUKU_PKG = "moe.shizuku.privileged.api";

    private static final int PAPER = 0xFF0A0C0B;
    private static final int CARD = 0xFF101412;
    private static final int INK = 0xFFE8EAE4;
    private static final int MUTED = 0xFF6F776D;
    private static final int LINE = 0xFF202822;
    private static final int ACCENT = 0xFF7FE0A8;
    private static final int COPPER = 0xFFD9A441;

    private TextView aiValue, autoValue, keepValue, permValue, batteryValue;
    private TextView shizukuValue, wirelessValue, usbValue, versionValue;
    private TextView languageValue, heroState;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().setStatusBarColor(PAPER);
        getWindow().setNavigationBarColor(PAPER);
        if (Build.VERSION.SDK_INT >= 23) getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR);
        KeepAliveService.ensureChannel(this);
        if (Prefs.keepAlive(this)) KeepAliveService.start(this);
        build();
    }

    private void build() {
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(VERTICAL);
        root.setBackgroundColor(PAPER);
        root.addView(header());

        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(false);
        scroll.setVerticalScrollBarEnabled(false);
        LinearLayout content = new LinearLayout(this);
        content.setOrientation(VERTICAL);
        content.setPadding(dp(16), dp(6), dp(16), dp(36));

        content.addView(hero());
        content.addView(groupTitle(t("智能", "Intelligence"), t("模型与语言", "MODEL & LANGUAGE")));
        AiConfig cfg = AiConfig.load(this);
        LinearLayout g1 = group();
        LinearLayout r1 = row(MoIcon.SPARK, t("模型与连接", "Model & connection"),
                cfg.configured() ? providerName(cfg.provider) + " · " + clip(cfg.model, 22) : t("未配置", "Not configured"),
                () -> startActivity(new Intent(this, ModelConfigActivity.class)));
        aiValue = (TextView) r1.getTag();
        aiValue.setTextColor(cfg.configured() ? ACCENT : COPPER);
        addRow(g1, r1);
        addDivider(g1);
        LinearLayout r2 = row(MoIcon.CODE, t("对话与任务", "Chat & tasks"),
                t("长程 Agent · 工具调用", "Long-horizon · tool calling"),
                () -> startActivity(new Intent(this, ChatActivity.class)));
        addRow(g1, r2);
        addDivider(g1);
        LinearLayout r3 = row(MoIcon.GEAR, t("界面语言", "Language"),
                Lang.zh(this) ? "中文 · 默认" : "English · default", () -> {
            Lang.toggle(this);
            recreate();
        });
        languageValue = (TextView) r3.getTag();
        addRow(g1, r3);
        content.addView(g1);

        content.addView(groupTitle(t("权限与续航", "Access & endurance"), t("手机生命周期", "PHONE LIFECYCLE")));
        LinearLayout g2 = group();
        LinearLayout p1 = row(MoIcon.ATTACH, t("权限中心", "Permission center"), permissionSummary(),
                () -> startActivity(new Intent(this, PermissionCenterActivity.class)));
        permValue = (TextView) p1.getTag();
        addRow(g2, p1);
        addDivider(g2);
        boolean[] auto = {Prefs.autostart(this)};
        LinearLayout p2 = row(MoIcon.PLUS, t("开机自启", "Autostart"),
                auto[0] ? t("已开启 · 开机广播", "On · boot receiver") : t("已关闭", "Off"), null);
        autoValue = (TextView) p2.getTag();
        autoValue.setTextColor(auto[0] ? ACCENT : MUTED);
        p2.setOnClickListener(v -> {
            MoUi.haptic(v);
            auto[0] = !auto[0];
            Prefs.setAutostart(this, auto[0]);
            autoValue.setText(auto[0] ? t("已开启 · 开机广播", "On · boot receiver") : t("已关闭", "Off"));
            autoValue.setTextColor(auto[0] ? ACCENT : MUTED);
        });
        addRow(g2, p2);
        addDivider(g2);
        boolean[] keep = {KeepAliveService.isRunning()};
        LinearLayout p3 = row(MoIcon.PLUS, t("后台保活", "Background keepalive"),
                keep[0] ? t("前台服务运行中", "Foreground service running") : t("已停止", "Stopped"), null);
        keepValue = (TextView) p3.getTag();
        keepValue.setTextColor(keep[0] ? ACCENT : MUTED);
        p3.setOnClickListener(v -> {
            MoUi.haptic(v);
            keep[0] = !keep[0];
            Prefs.setKeepAlive(this, keep[0]);
            if (keep[0]) KeepAliveService.start(this); else KeepAliveService.stop(this);
            keepValue.setText(keep[0] ? t("前台服务运行中", "Foreground service running") : t("已停止", "Stopped"));
            keepValue.setTextColor(keep[0] ? ACCENT : MUTED);
        });
        addRow(g2, p3);
        addDivider(g2);
        LinearLayout p4 = row(MoIcon.SPARK, t("电池优化", "Battery optimization"), batteryStatus(), this::requestBattery);
        batteryValue = (TextView) p4.getTag();
        batteryValue.setTextColor(isIgnoringBattery() ? ACCENT : COPPER);
        addRow(g2, p4);
        content.addView(g2);

        content.addView(groupTitle(t("设备能力", "Device capability"), t("SHIZUKU / ADB / 系统", "SHIZUKU / ADB / SYSTEM")));
        LinearLayout g3 = group();
        LinearLayout d1 = row(MoIcon.CODE, "Shizuku", shizukuStatus(), this::showShizuku);
        shizukuValue = (TextView) d1.getTag();
        addRow(g3, d1);
        addDivider(g3);
        LinearLayout d2 = row(MoIcon.GEAR, t("无线调试", "Wireless debugging"), wirelessStatus(), this::openDeveloperSettings);
        wirelessValue = (TextView) d2.getTag();
        addRow(g3, d2);
        addDivider(g3);
        LinearLayout d3 = row(MoIcon.ATTACH, t("USB 调试", "USB debugging"), usbStatus(), this::openDeveloperSettings);
        usbValue = (TextView) d3.getTag();
        addRow(g3, d3);
        addDivider(g3);
        LinearLayout d4 = row(MoIcon.CODE, t("系统信息", "System information"), deviceSummary(),
                () -> startActivity(new Intent(this, SystemInfoActivity.class)));
        addRow(g3, d4);
        content.addView(g3);

        content.addView(groupTitle(t("关于", "About"), t("构建 / 许可 / 源码", "BUILD / LICENSE / SOURCE")));
        LinearLayout g4 = group();
        LinearLayout a1 = row(MoIcon.SPARK, t("关于 MoAgent", "About MoAgent"),
                t("版本、许可证与链接", "Version, licenses and links"),
                () -> startActivity(new Intent(this, AboutActivity.class)));
        addRow(g4, a1);
        addDivider(g4);
        LinearLayout a2 = row(MoIcon.CODE, t("构建版本", "Build"), appVersion() + " · " + Build.SUPPORTED_ABIS[0], null);
        versionValue = (TextView) a2.getTag();
        addRow(g4, a2);
        content.addView(g4);

        TextView footer = new TextView(this);
        footer.setText("MoAgent · Android agent runtime\n" + t("中文默认，可切换英文", "Chinese by default, English available"));
        footer.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        footer.setTextColor(0xFF9A9E93);
        footer.setGravity(Gravity.CENTER);
        footer.setPadding(0, dp(24), 0, 0);
        footer.setLineSpacing(dp(3), 1f);
        content.addView(footer);

        scroll.addView(content);
        root.addView(scroll, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        setContentView(root);
    }

    private View header() {
        LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setPadding(dp(10), dp(8), dp(16), dp(6));
        MoIcon back = new MoIcon(this, MoIcon.BACK, INK, dp(42));
        back.action(this::finish);
        bar.addView(back, new LinearLayout.LayoutParams(dp(42), dp(42)));
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(VERTICAL);
        TextView title = new TextView(this);
        title.setText(t("设置", "Settings"));
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 24);
        title.setTypeface(Typeface.create("serif", Typeface.BOLD));
        title.setTextColor(INK);
        title.setIncludeFontPadding(false);
        col.addView(title);
        TextView sub = new TextView(this);
        sub.setText("MOAGENT / CONTROL");
        sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        sub.setTextColor(MUTED);
        sub.setLetterSpacing(0.14f);
        sub.setTypeface(Typeface.MONOSPACE);
        sub.setPadding(0, dp(2), 0, 0);
        col.addView(sub);
        bar.addView(col, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        return bar;
    }

    private View hero() {
        LinearLayout card = new LinearLayout(this);
        card.setOrientation(VERTICAL);
        card.setPadding(dp(16), dp(14), dp(16), dp(14));
        card.setBackground(bg(MoUi.TERM_BG, 14, MoUi.TERM_LINE, 1));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = dp(18);
        card.setLayoutParams(lp);

        TextView kicker = new TextView(this);
        kicker.setText("AGENT STATUS");
        kicker.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        kicker.setTextColor(MoUi.TERM_ACCENT);
        kicker.setLetterSpacing(0.14f);
        kicker.setTypeface(Typeface.MONOSPACE);
        card.addView(kicker);
        heroState = new TextView(this);
        heroState.setText(t("随时接手一个任务", "Ready for a task"));
        heroState.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20);
        heroState.setTextColor(MoUi.TERM_INK);
        heroState.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        heroState.setPadding(0, dp(6), 0, 0);
        card.addView(heroState);
        TextView line = new TextView(this);
        line.setText(t("终端、Shizuku、截图、文件与视觉都在真实设备上执行。",
                "Terminal, Shizuku, screenshots, files and vision execute on the real device."));
        line.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        line.setTextColor(MoUi.TERM_MUTED);
        line.setPadding(0, dp(4), 0, dp(10));
        card.addView(line);

        TextView open = new TextView(this);
        open.setText(t("打开对话  →", "Open chat  →"));
        open.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        open.setTextColor(MoUi.TERM_INK);
        open.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        open.setPadding(dp(12), dp(8), dp(14), dp(8));
        open.setBackground(bg(0x14FFFFFF, 8, MoUi.TERM_LINE, 1));
        open.setOnClickListener(v -> { MoUi.haptic(v); startActivity(new Intent(this, ChatActivity.class)); });
        card.addView(open);
        return card;
    }

    private TextView groupTitle(String title, String sub) {
        TextView t = new TextView(this);
        t.setText(title.toUpperCase() + "   " + sub);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        t.setTextColor(COPPER);
        t.setLetterSpacing(0.1f);
        t.setTypeface(Typeface.MONOSPACE);
        t.setPadding(dp(2), dp(14), dp(2), dp(6));
        return t;
    }

    private LinearLayout group() {
        LinearLayout g = new LinearLayout(this);
        g.setOrientation(VERTICAL);
        g.setBackground(bg(CARD, 14, LINE, 1));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = dp(8);
        g.setLayoutParams(lp);
        return g;
    }

    private LinearLayout row(int iconType, String title, String value, Runnable action) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(12), dp(11), dp(12), dp(11));
        row.setClickable(true);
        row.setOnClickListener(v -> { MoUi.haptic(v); if (action != null) action.run(); });
        LinearLayout badge = new LinearLayout(this);
        badge.setGravity(Gravity.CENTER);
        badge.setBackground(bg(0xFF1B211D, 9, 0, 0));
        MoIcon icon = new MoIcon(this, iconType, ACCENT, dp(30));
        badge.addView(icon, new LinearLayout.LayoutParams(dp(28), dp(28)));
        LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(dp(30), dp(30));
        blp.rightMargin = dp(10);
        row.addView(badge, blp);
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(VERTICAL);
        TextView name = new TextView(this);
        name.setText(title);
        name.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.5f);
        name.setTextColor(INK);
        name.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        col.addView(name);
        TextView val = new TextView(this);
        val.setText(value);
        val.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        val.setTextColor(MUTED);
        val.setPadding(0, dp(2), 0, 0);
        val.setMaxLines(2);
        col.addView(val);
        row.addView(col, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        TextView chev = new TextView(this);
        chev.setText("›");
        chev.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16);
        chev.setTextColor(MoUi.FAINT);
        chev.setPadding(dp(6), 0, 0, 0);
        row.addView(chev);
        row.setTag(val);
        return row;
    }

    private void addRow(LinearLayout group, View row) {
        group.addView(row, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
    }

    private void addDivider(LinearLayout group) {
        View v = new View(this);
        v.setBackgroundColor(LINE);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(1));
        lp.leftMargin = dp(52);
        group.addView(v, lp);
    }

    private String providerName(String id) {
        AiConfig.Provider p = AiConfig.providerOf(id);
        if (p == null) return id;
        if ("UNISOUND".equals(p.id)) return zh() ? "云知声 / UniSound" : "UniSound";
        if ("CUSTOM".equals(p.id)) return t("自定义端点", "custom endpoint");
        return p.label;
    }

    private String clip(String s, int n) {
        if (s == null) return "";
        return s.length() > n ? s.substring(0, n) + "…" : s;
    }

    private boolean zh() { return Lang.zh(this); }
    private String t(String zh, String en) { return Lang.t(this, zh, en); }

    @Override protected void onResume() {
        super.onResume();
        refresh();
    }

    private void refresh() {
        AiConfig cfg = AiConfig.load(this);
        if (aiValue != null) {
            aiValue.setText(cfg.configured() ? cfg.label() + " · " + clip(cfg.model, 22) : t("未配置", "Not configured"));
            aiValue.setTextColor(cfg.configured() ? ACCENT : COPPER);
        }
        if (permValue != null) permValue.setText(permissionSummary());
        if (batteryValue != null) {
            batteryValue.setText(batteryStatus());
            batteryValue.setTextColor(isIgnoringBattery() ? ACCENT : COPPER);
        }
        if (autoValue != null) {
            boolean on = Prefs.autostart(this);
            autoValue.setText(on ? t("已开启 · 开机广播", "On · boot receiver") : t("已关闭", "Off"));
            autoValue.setTextColor(on ? ACCENT : MUTED);
        }
        if (keepValue != null) {
            boolean on = KeepAliveService.isRunning();
            keepValue.setText(on ? t("前台服务运行中", "Foreground service running") : t("已停止", "Stopped"));
            keepValue.setTextColor(on ? ACCENT : MUTED);
        }
        if (shizukuValue != null) shizukuValue.setText(shizukuStatus());
        if (wirelessValue != null) wirelessValue.setText(wirelessStatus());
        if (usbValue != null) usbValue.setText(usbStatus());
        if (languageValue != null) languageValue.setText(zh() ? "中文 · 默认" : "English · default");
        if (versionValue != null) versionValue.setText(appVersion() + " · " + Build.SUPPORTED_ABIS[0]);
        if (heroState != null) {
            heroState.setText(ShizukuBridge.granted() && AiConfig.load(this).configured()
                    ? t("随时接手一个任务", "Ready for a task")
                    : t("还差几步就能开工", "A few steps to ready"));
        }
    }

    private void requestBattery() {
        if (isIgnoringBattery()) {
            Toast.makeText(this, t("已忽略电池优化", "Battery optimization already ignored"), Toast.LENGTH_SHORT).show();
            return;
        }
        try {
            startActivity(new Intent(Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS,
                    Uri.parse("package:" + getPackageName())));
        } catch (ActivityNotFoundException e) { openAppDetails(); }
    }

    private boolean isIgnoringBattery() {
        try {
            PowerManager pm = (PowerManager) getSystemService(POWER_SERVICE);
            return pm != null && pm.isIgnoringBatteryOptimizations(getPackageName());
        } catch (Exception e) { return false; }
    }

    private String batteryStatus() {
        return isIgnoringBattery() ? t("不限制 · 已忽略优化", "unrestricted")
                : t("已优化 · 点击解除", "optimized · tap to exempt");
    }

    private void openAppDetails() {
        try {
            startActivity(new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS,
                    Uri.parse("package:" + getPackageName())));
        } catch (Exception e) { Toast.makeText(this, t("无法打开应用详情", "Cannot open app details"), Toast.LENGTH_SHORT).show(); }
    }

    private String deviceSummary() {
        return Build.MANUFACTURER + " " + Build.MODEL + " · Android " + Build.VERSION.RELEASE
                + " · " + Runtime.getRuntime().availableProcessors() + t(" 核", " cores");
    }

    private String appVersion() {
        try {
            PackageInfo pi = getPackageManager().getPackageInfo(getPackageName(), 0);
            return pi.versionName + " (" + (Build.VERSION.SDK_INT >= 28 ? pi.getLongVersionCode() : pi.versionCode) + ")";
        } catch (Exception e) { return "4.0.0"; }
    }

    private String shizukuStatus() {
        boolean installed; String version = "";
        try {
            PackageInfo pi = getPackageManager().getPackageInfo(SHIZUKU_PKG, 0);
            installed = true; version = pi.versionName;
        } catch (Exception e) { installed = false; }
        if (!installed) return t("未安装 · 点击查看", "not installed · inspect");
        if (!ShizukuBridge.available()) return t("已安装 ", "installed ") + version + t(" · 服务未运行", " · service off");
        if (!ShizukuBridge.granted()) return t("已安装 ", "installed ") + version + t(" · 未授权", " · not authorized");
        return t("已授权 · shell ", "authorized · shell ") + ShizukuBridge.version();
    }

    private String wirelessStatus() {
        if (Build.VERSION.SDK_INT < 30) return t("需要 Android 11+", "requires Android 11+");
        try {
            int on = Settings.Global.getInt(getContentResolver(), "adb_wifi_enabled", 0);
            String port = Settings.Global.getString(getContentResolver(), "adb_wifi_port");
            if (on == 1) return t("已开启", "enabled") + (port == null || port.length() == 0 ? "" : " · :" + port);
            return t("已关闭", "disabled");
        } catch (Exception e) { return t("无法读取", "unreadable"); }
    }

    private String usbStatus() {
        try {
            int on = Settings.Global.getInt(getContentResolver(), "adb_enabled", 0);
            return on == 1 ? t("已开启", "enabled") : t("已关闭", "disabled");
        } catch (Exception e) { return t("无法读取", "unreadable"); }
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

    private boolean hasNotifications() {
        if (Build.VERSION.SDK_INT < 33) return true;
        return checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED;
    }

    private String permissionSummary() {
        String s = t("存储 ", "storage ") + (hasStorage() ? t("正常", "ok") : t("未授权", "no"))
                + t(" · 所有文件 ", " · all files ") + (hasAllFiles() ? t("正常", "ok") : t("未授权", "no"));
        if (Build.VERSION.SDK_INT >= 33) s += t(" · 通知 ", " · notif ") + (hasNotifications() ? t("正常", "ok") : t("未授权", "no"));
        s += t(" · 自启 ", " · autostart ") + (Prefs.autostart(this) ? t("开", "on") : t("关", "off"));
        return s;
    }

    @Override public void onRequestPermissionsResult(int req, String[] perms, int[] res) {
        super.onRequestPermissionsResult(req, perms, res);
        refresh();
    }

    private void openDeveloperSettings() {
        try { startActivity(new Intent(Settings.ACTION_APPLICATION_DEVELOPMENT_SETTINGS)); }
        catch (ActivityNotFoundException e) { Toast.makeText(this, t("无法打开开发者选项", "Cannot open developer options"), Toast.LENGTH_SHORT).show(); }
    }

    private void showShizuku() {
        boolean installed; String version = "";
        try {
            PackageInfo pi = getPackageManager().getPackageInfo(SHIZUKU_PKG, 0);
            installed = true; version = pi.versionName;
        } catch (Exception e) { installed = false; }
        AlertDialog.Builder b = new AlertDialog.Builder(this, R.style.MoDialog);
        b.setTitle("Shizuku");
        if (!installed) {
            b.setMessage(t("Shizuku 未安装。\n\n它通过无线调试 / USB 调试启动 ADB 服务，为普通应用提供 shell 级能力。",
                    "Shizuku is not installed.\n\nIt starts an ADB service through wireless or USB debugging and gives apps shell-level capability."));
            b.setPositiveButton(t("打开官网", "Website"), (d, w) -> openUrl("https://shizuku.rikka.app/"));
            b.setNegativeButton(t("取消", "Cancel"), null);
        } else if (!ShizukuBridge.available()) {
            b.setMessage(t("Shizuku " + version + " 已安装，但服务没有运行。\n\n请先在 Shizuku 内启动服务（无线调试或 root 模式），再回来授权。",
                    "Shizuku " + version + " is installed but the service is not running. Start it inside Shizuku first."));
            b.setPositiveButton(t("打开 Shizuku", "Open Shizuku"), (d, w) -> openShizuku());
            b.setNegativeButton(t("取消", "Cancel"), null);
        } else if (!ShizukuBridge.granted()) {
            b.setMessage(t("Shizuku 服务运行中（" + ShizukuBridge.version() + "），MoAgent 还未授权。\n\n点击“请求授权”，系统会弹出 Shizuku 确认框。",
                    "Shizuku is running (" + ShizukuBridge.version() + "), MoAgent is not authorized. Tap request access."));
            b.setPositiveButton(t("请求授权", "Request access"), (d, w) -> requestShizuku());
            b.setNeutralButton(t("打开 Shizuku", "Open Shizuku"), (d, w) -> openShizuku());
            b.setNegativeButton(t("取消", "Cancel"), null);
        } else {
            b.setMessage(t("已授权。MoAgent 可以通过 shell UID 执行命令。\n\nShizuku 版本 " + ShizukuBridge.version(),
                    "Authorized. MoAgent can execute through the shell UID. Shizuku " + ShizukuBridge.version()));
            b.setPositiveButton(t("运行 id 测试", "Run id test"), (d, w) -> testShizuku());
            b.setNeutralButton(t("打开 Shizuku", "Open Shizuku"), (d, w) -> openShizuku());
            b.setNegativeButton(t("关闭", "Close"), null);
        }
        b.show();
    }

    private void requestShizuku() {
        Toast.makeText(this, t("正在请求 Shizuku 授权…", "Requesting Shizuku access…"), Toast.LENGTH_SHORT).show();
        ShizukuBridge.request(granted -> runOnUiThread(() -> {
            Toast.makeText(this, granted ? t("Shizuku 已授权", "Shizuku granted") : t("Shizuku 未授权", "Shizuku denied"), Toast.LENGTH_SHORT).show();
            refresh();
            showShizuku();
        }));
    }

    private void testShizuku() {
        new Thread(() -> {
            final String out = ShizukuBridge.exec("id");
            runOnUiThread(() -> new AlertDialog.Builder(this, R.style.MoDialog).setTitle("Shizuku shell").setMessage(out)
                    .setPositiveButton(t("关闭", "Close"), null).show());
        }, "moagent-shizuku-test").start();
    }

    private void openShizuku() {
        try {
            Intent i = getPackageManager().getLaunchIntentForPackage(SHIZUKU_PKG);
            if (i != null) startActivity(i); else openUrl("https://shizuku.rikka.app/");
        } catch (Exception e) { openUrl("https://shizuku.rikka.app/"); }
    }

    private void openUrl(String url) {
        try { startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url))); }
        catch (ActivityNotFoundException e) { Toast.makeText(this, "没有可用的浏览器", Toast.LENGTH_SHORT).show(); }
    }

    private GradientDrawable bg(int color, float radius, int stroke, int strokeDp) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(color);
        g.setCornerRadius(dp(radius));
        if (stroke != 0) g.setStroke(dp(strokeDp), stroke);
        return g;
    }

    private int dp(float v) { return Math.round(v * getResources().getDisplayMetrics().density); }
}
