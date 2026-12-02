package dev.motoko.lts;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

/** About: identity, runtime notes and the audited license index, in the same control-plane language. */
public class AboutActivity extends Activity {
    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        LinearLayout root = MoUi.root(this);
        LinearLayout content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setBackground(MoUi.grid(this));

        MoUi.header(this, content, "MOAGENT / ABOUT", t("关于", "about"),
                t("一个能用命令思考的终端。", "a terminal that can think in commands."),
                t("设置", "settings"), this::finish);

        MoUi.section(content, "01", t("身份", "identity"), t("构建", "BUILD"), 0);
        MoUi.Row app = MoUi.row(content, this, "01", t("应用", "application"), "MoAgent  ·  " + version(), null);
        app.value.setTextColor(MoUi.GREEN);
        app.order(1);
        MoUi.Row runtime = MoUi.row(content, this, "02", t("运行时", "runtime"),
                "mk · Motoko LTS " + Bootstrap.ROOTFS_VERSION + " · " + Build.SUPPORTED_ABIS[0], null);
        runtime.order(2);
        MoUi.Row rootfs = MoUi.row(content, this, "03", "rootfs",
                t("5.7.9 · msh / motoko pkg / /data 自有用户态", "5.7.9 · msh / motoko pkg / /data userland"), null);
        rootfs.order(3);

        MoUi.section(content, "02", t("代理", "agent"), t("模型 / 终端", "MODEL / TERMINAL"), 1);
        TextView p = MoUi.text(this, t("MoAgent 把终端作为主界面。代理读取任务，提出 shell 命令，"
                + "在 Motoko 用户态中真实执行，并展示原始输出。不伪造终端结果。",
                "MoAgent keeps the terminal as the primary surface. "
                + "The agent reads a task, proposes shell commands, runs them in the Motoko userland, "
                + "and shows the real output. No fabricated terminal results."), MoUi.MUTED, 11f, false);
        p.setLineSpacing(MoUi.dp(this, 3), 1.0f);
        p.setPadding(0, MoUi.dp(this, 4), 0, MoUi.dp(this, 10));
        content.addView(p);

        MoUi.section(content, "03", t("开源", "open source"), t("审计", "AUDIT"), 2);
        MoUi.Row licenses = MoUi.row(content, this, "01", t("许可证", "licenses"),
                t("内置组件 + Motoko 原生包 / 兼容层", "built-in components + Motoko native packages / compat layers"),
                () -> startActivity(new Intent(this, LicensesActivity.class)));
        licenses.value.setTextColor(MoUi.GREEN);
        licenses.order(4);
        MoUi.note(content, t("许可证索引由内置 rootfs 的 /usr/share/doc/<package>/copyright 生成。",
                "The license index is generated from /usr/share/doc/<package>/copyright inside the shipped rootfs."), MoUi.FAINT, 9f);

        MoUi.section(content, "04", t("链接", "links"), t("外部", "EXTERNAL"), 3);
        MoUi.Row project = MoUi.row(content, this, "01", t("项目", "project"), "github.com/Quor-a/motoko-lts",
                () -> openUrl("https://github.com/Quor-a/motoko-lts"));
        project.order(5);
        MoUi.Row issues = MoUi.row(content, this, "02", t("问题反馈", "issues"), "github.com/Quor-a/motoko-lts/issues",
                () -> openUrl("https://github.com/Quor-a/motoko-lts/issues"));
        issues.order(6);

        MoUi.footer(this, content);
        root.addView(MoUi.scroll(this, content),
                new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));
        setContentView(root);
    }

    private String t(String zh, String en) { return Lang.t(this, zh, en); }

    private String version() {
        try {
            PackageInfo pi = getPackageManager().getPackageInfo(getPackageName(), 0);
            return pi.versionName + " (" + (Build.VERSION.SDK_INT >= 28 ? pi.getLongVersionCode() : pi.versionCode) + ")";
        } catch (Exception e) { return "4.0.0"; }
    }

    private void openUrl(String url) {
        try { startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url))); }
        catch (ActivityNotFoundException e) { Toast.makeText(this, t("没有可用的浏览器", "No browser available"), Toast.LENGTH_SHORT).show(); }
    }
}
