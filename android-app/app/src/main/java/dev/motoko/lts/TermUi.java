package dev.motoko.lts;

import android.app.Activity;
import android.content.Context;
import android.graphics.Typeface;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.style.ForegroundColorSpan;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

/**
 * 兼容层：所有旧调用点（Licenses / SystemInfo / Settings 等）保持原签名，
 * 内部一律委托 MoUi —— 项目里曾经存在三套并行 UI（MoUi / TermUi / 各页手写），
 * 颜色相同但排版各不相同，正是"同一产品像三个 App"的根源。
 * 这里不再自己造样式，只做转发。
 */
public final class TermUi {
    public static final int BG = MoUi.BG;
    public static final int TEXT = MoUi.INK;
    public static final int DIM = MoUi.MUTED;
    public static final int FAINT = MoUi.FAINT;
    public static final int GREEN = MoUi.GREEN;
    public static final int CYAN = MoUi.GREEN_DIM;
    public static final int YELLOW = MoUi.YELLOW;
    public static final int RED = MoUi.RED;

    public static final class Item {
        public final LinearLayout view;
        public final TextView value;
        Item(LinearLayout view, TextView value) { this.view = view; this.value = value; }
    }

    private static LinearLayout lastHeadTop = null;

    private TermUi() {}

    public static int dp(Context c, float v) {
        return MoUi.dp(c, v);
    }

    public static LinearLayout content(Activity a) {
        LinearLayout root = MoUi.root(a);
        LinearLayout content = new LinearLayout(a);
        content.setOrientation(LinearLayout.VERTICAL);
        ScrollView scroll = MoUi.scroll(a, content);
        root.addView(scroll, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        a.setContentView(root);
        return content;
    }

    public static TextView text(Context c, CharSequence s, int color, float sp, boolean bold) {
        return MoUi.text(c, s, color, sp, bold);
    }

    public static void title(LinearLayout c, String title, String subtitle) {
        Activity a = (Activity) c.getContext();
        MoUi.header(a, c, "MOTOKO LTS", title, subtitle, null, null);
        LinearLayout head = (LinearLayout) c.getChildAt(c.getChildCount() - 1);
        if (head != null && head.getChildCount() > 0
                && head.getChildAt(0) instanceof LinearLayout) {
            lastHeadTop = (LinearLayout) head.getChildAt(0);
        } else {
            lastHeadTop = null;
        }
    }

    public static void section(LinearLayout c, String label) {
        Context ctx = c.getContext();
        LinearLayout row = new LinearLayout(ctx);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(0, MoUi.dp(ctx, 18), 0, MoUi.dp(ctx, 7));
        TextView t = MoUi.text(ctx, label, MoUi.INK2, 10f, true);
        t.setLetterSpacing(0.14f);
        t.setAllCaps(true);
        row.addView(t);
        View line = new View(ctx);
        line.setBackgroundColor(MoUi.LINE);
        LinearLayout.LayoutParams llp = new LinearLayout.LayoutParams(0, MoUi.dp(ctx, 1), 1f);
        llp.leftMargin = MoUi.dp(ctx, 10);
        row.addView(line, llp);
        c.addView(row);
    }

    public static Item row(LinearLayout c, Activity a, String key, String title, String value, Runnable action) {
        MoUi.Row r = MoUi.row(c, a, key, title, value, action);
        return new Item(r.view, r.value);
    }

    public static Item plain(LinearLayout c, String title, String value) {
        return row(c, (Activity) c.getContext(), "", title, value, null);
    }

    public static void gap(LinearLayout c, int dp) {
        View v = new View(c.getContext());
        c.addView(v, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                dp(c.getContext(), dp)));
    }

    public static void note(LinearLayout c, String s, int color, float sp) {
        TextView t = MoUi.text(c.getContext(), s, color, sp, false);
        t.setPadding(0, MoUi.dp(c.getContext(), 6), 0, MoUi.dp(c.getContext(), 4));
        c.addView(t, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
    }

    public static void back(Activity a, LinearLayout c, String label) {
        // 返回键放进标题行左侧，而不是在标题下面另起一行堆积
        if (lastHeadTop != null && lastHeadTop.getParent() != null) {
            TextView b = MoUi.text(a, "‹ " + label, MoUi.INK2, 10f, false);
            b.setLetterSpacing(0.08f);
            b.setPadding(0, MoUi.dp(a, 6), MoUi.dp(a, 12), MoUi.dp(a, 6));
            b.setClickable(true);
            b.setOnClickListener(v -> { MoUi.haptic(v); a.finish(); });
            lastHeadTop.addView(b, 0);
            lastHeadTop = null;
            return;
        }
        Item i = row(c, a, "‹", label, "", a::finish);
        i.value.setVisibility(View.GONE);
    }

    public static SpannableStringBuilder highlight(String s, String... parts) {
        SpannableStringBuilder b = new SpannableStringBuilder(s);
        for (String p : parts) {
            int at = s.indexOf(p);
            if (at >= 0) b.setSpan(new ForegroundColorSpan(GREEN), at, at + p.length(),
                    Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        }
        return b;
    }
}
