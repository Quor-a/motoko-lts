package dev.motoko.lts;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.style.ForegroundColorSpan;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import java.util.List;
import java.util.Map;

/** Open-source notices: bundled components first, then the audited package index. */
public class LicensesActivity extends Activity {
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        LinearLayout c = TermUi.content(this);
        TermUi.title(c, Lang.t(this, "开源许可证", "open source licenses"), Lang.t(this, "随 APK 分发与 rootfs 内置的许可证索引", "licenses shipped with the APK and bundled in the rootfs"));
        TermUi.back(this, c, Lang.t(this, "关于", "about"));

        TermUi.note(c, "本页列出内置组件和 rootfs 内 91 个 dpkg 包的许可证摘要。\n"
                + "摘要由 copyright 文件自动提取；如有冲突，以 rootfs 内\n"
                + "/usr/share/doc/<package>/copyright 原文为准。", TermUi.DIM, 12f);

        TermUi.section(c, Lang.t(this, "内置组件", "bundled"));
        for (LicenseCatalog.Component comp : LicenseCatalog.BUNDLED) {
            TermUi.row(c, this, "›", comp.name, comp.license, () -> showComponent(comp));
        }

        TermUi.section(c, Lang.t(this, "许可证分类", "license families"));
        Map<String, Integer> fam = LicenseCatalog.families(this);
        StringBuilder fb = new StringBuilder();
        for (Map.Entry<String, Integer> e : fam.entrySet()) {
            if (fb.length() > 0) fb.append("  ");
            fb.append(e.getKey()).append(" ×").append(e.getValue());
        }
        TermUi.note(c, fb.toString(), TermUi.DIM, 11f);

        TermUi.section(c, Lang.t(this, "Motoko 用户态组件  ·  ", "motoko userland components  ·  ") + LicenseCatalog.packages(this).size());
        TermUi.note(c, "包名 / 版本 / 许可证 · copyright 路径见 rootfs", TermUi.FAINT, 11f);
        c.addView(packageList(), new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));

        TermUi.section(c, Lang.t(this, "许可证原文", "license texts"));
        linkRow(c, "GPL-2.0", "https://www.gnu.org/licenses/gpl-2.0.html");
        linkRow(c, "GPL-3.0", "https://www.gnu.org/licenses/gpl-3.0.html");
        linkRow(c, "LGPL-3.0", "https://www.gnu.org/licenses/lgpl-3.0.html");
        linkRow(c, "Apache-2.0", "https://www.apache.org/licenses/LICENSE-2.0");
        linkRow(c, "MIT", "https://opensource.org/licenses/MIT");
        linkRow(c, "BSD-3-Clause", "https://opensource.org/licenses/BSD-3-Clause");
        linkRow(c, "0BSD", "https://opensource.org/licenses/0BSD");

        TermUi.section(c, Lang.t(this, "可选运行时", "optional runtime"));
        TermUi.note(c, "Alpine musl (MIT) 与 figlet (BSD-3-Clause) 仅在用户执行\n"
                + "motoko pkg install 后进入 rootfs，不随 APK 分发。", TermUi.DIM, 11f);

        TermUi.gap(c, 20);
        TermUi.note(c, "MoAgent", TermUi.DIM, 12f);
    }

    private TextView packageList() {
        List<LicenseCatalog.Pkg> pkgs = LicenseCatalog.packages(this);
        SpannableStringBuilder b = new SpannableStringBuilder();
        for (LicenseCatalog.Pkg p : pkgs) {
            int start = b.length();
            b.append(p.name).append("  ").append(p.version).append('\n');
            b.setSpan(new ForegroundColorSpan(TermUi.TEXT), start, start + p.name.length(),
                    Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            int lstart = b.length();
            b.append("  ").append(p.license).append('\n');
            b.setSpan(new ForegroundColorSpan(TermUi.DIM), lstart, b.length(),
                    Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        }
        TextView t = TermUi.text(this, b, TermUi.DIM, 11f, false);
        t.setTextIsSelectable(true);
        t.setPadding(0, TermUi.dp(this, 2), 0, TermUi.dp(this, 8));
        return t;
    }

    private void linkRow(LinearLayout c, String name, String url) {
        TermUi.row(c, this, "›", name, url, () -> openUrl(url));
    }

    private void showComponent(LicenseCatalog.Component comp) {
        AlertDialog.Builder b = new AlertDialog.Builder(this, R.style.MoDialog);
        b.setTitle(comp.name);
        b.setMessage("许可证: " + comp.license + "\n\n" + comp.note
                + "\n\n来源:\n" + comp.source);
        b.setPositiveButton("打开来源", (d, w) -> openUrl(comp.source));
        b.setNegativeButton("关闭", null);
        b.show();
    }

    private void openUrl(String url) {
        try {
            startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url)));
        } catch (ActivityNotFoundException e) {
            Toast.makeText(this, "没有可用的浏览器", Toast.LENGTH_SHORT).show();
        }
    }
}
