package dev.motoko.lts;

import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.os.Bundle;
import android.widget.LinearLayout;
import android.widget.Toast;

import java.util.List;

/** Read-only device report. No cards, no buttons: a terminal dump. */
public class SystemInfoActivity extends Activity {
    private LinearLayout content;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        content = TermUi.content(this);
        TermUi.title(content, Lang.t(this, "系统信息", "system info"), Lang.t(this, "只读 · 下拉查看 · 可复制", "read-only · scroll · copyable"));

        TermUi.back(this, content, Lang.t(this, "设置", "settings"));
        TermUi.section(content, Lang.t(this, "报告", "report"));
        TermUi.row(content, this, "C", Lang.t(this, "复制报告", "copy report"), Lang.t(this, "复制全部为文本", "copy all as text"), this::copyReport);

        List<SystemInfo.Section> data = SystemInfo.collect(this);
        for (SystemInfo.Section s : data) {
            TermUi.section(content, s.title);
            for (String[] r : s.rows) TermUi.plain(content, r[0], r[1]);
        }
        TermUi.gap(content, 18);
        TermUi.note(content, "MoAgent", TermUi.DIM, 12f);
    }

    private void copyReport() {
        try {
            ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
            cm.setPrimaryClip(ClipData.newPlainText("moagent system info", SystemInfo.plain(this)));
            Toast.makeText(this, "已复制", Toast.LENGTH_SHORT).show();
        } catch (Exception e) {
            Toast.makeText(this, "复制失败", Toast.LENGTH_SHORT).show();
        }
    }
}
