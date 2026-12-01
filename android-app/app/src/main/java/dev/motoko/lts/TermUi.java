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

/** Shared editorial styling for secondary setting screens. */
public final class TermUi {
    public static final int BG = 0xFFF5F1E7;
    public static final int TEXT = 0xFF20241E;
    public static final int DIM = 0xFF7A8074;
    public static final int FAINT = 0xFFB0AA9C;
    public static final int GREEN = 0xFF2E5B4E;
    public static final int CYAN = 0xFF3D6B70;
    public static final int YELLOW = 0xFFA77B2E;
    public static final int RED = 0xFFB04A3E;

    public static final class Item {
        public final LinearLayout view;
        public final TextView value;
        Item(LinearLayout view, TextView value) { this.view = view; this.value = value; }
    }

    private TermUi() {}

    public static int dp(Context c, float v) {
        return (int) (v * c.getResources().getDisplayMetrics().density + 0.5f);
    }

    public static LinearLayout content(Activity a) {
        a.getWindow().setStatusBarColor(BG);
        a.getWindow().setNavigationBarColor(BG);
        if (android.os.Build.VERSION.SDK_INT >= 23) {
            a.getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR);
        }
        LinearLayout root = new LinearLayout(a);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(BG);
        root.setPadding(dp(a, 14), dp(a, 10), dp(a, 14), dp(a, 8));
        ScrollView scroll = new ScrollView(a);
        scroll.setFillViewport(false);
        scroll.setVerticalScrollBarEnabled(false);
        scroll.setOverScrollMode(View.OVER_SCROLL_NEVER);
        LinearLayout content = new LinearLayout(a);
        content.setOrientation(LinearLayout.VERTICAL);
        scroll.addView(content, new ScrollView.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        root.addView(scroll, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        a.setContentView(root);
        return content;
    }

    public static TextView text(Context c, CharSequence s, int color, float sp, boolean bold) {
        TextView t = new TextView(c);
        t.setText(s);
        t.setTextColor(color);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setTypeface(Typeface.create("sans-serif", bold ? Typeface.BOLD : Typeface.NORMAL));
        t.setIncludeFontPadding(false);
        t.setLineSpacing(dp(c, 2), 1.0f);
        return t;
    }

    public static void title(LinearLayout c, String title, String subtitle) {
        c.addView(text(c.getContext(), title, GREEN, 16f, true),
                new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                        ViewGroup.LayoutParams.WRAP_CONTENT));
        if (subtitle != null && subtitle.length() > 0) {
            TextView s = text(c.getContext(), subtitle, DIM, 11f, false);
            s.setPadding(0, dp(c.getContext(), 2), 0, 0);
            c.addView(s, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT));
        }
    }

    public static void section(LinearLayout c, String label) {
        TextView h = text(c.getContext(), "# " + label, DIM, 11f, false);
        h.setPadding(0, dp(c.getContext(), 18), 0, dp(c.getContext(), 4));
        c.addView(h, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
    }

    public static Item row(LinearLayout c, Activity a, String key, String title, String value, Runnable action) {
        LinearLayout row = new LinearLayout(a);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.TOP);
        row.setPadding(0, dp(a, 7), 0, dp(a, 7));
        if (key != null && key.length() > 0) {
            TextView k = text(a, key, action == null ? DIM : CYAN, 13f, false);
            k.setGravity(Gravity.TOP);
            LinearLayout.LayoutParams klp = new LinearLayout.LayoutParams(dp(a, 24),
                    ViewGroup.LayoutParams.WRAP_CONTENT);
            row.addView(k, klp);
        }
        LinearLayout col = new LinearLayout(a);
        col.setOrientation(LinearLayout.VERTICAL);
        TextView t = text(a, title, TEXT, 14f, false);
        col.addView(t, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        TextView v = text(a, value == null ? "" : value, DIM, 11f, false);
        v.setPadding(0, dp(a, 2), 0, 0);
        col.addView(v, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        row.addView(col, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        if (action != null) {
            TextView chevron = text(a, "›", DIM, 14f, false);
            chevron.setPadding(dp(a, 6), 0, 0, 0);
            row.addView(chevron, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT));
            row.setClickable(true);
            row.setFocusable(false);
            row.setOnClickListener(v1 -> action.run());
        }
        c.addView(row, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        return new Item(row, v);
    }

    public static Item plain(LinearLayout c, String title, String value) {
        return row(c, (Activity) c.getContext(), "", title, value, null);
    }

    public static void gap(LinearLayout c, int dp) {
        View v = new View(c.getContext());
        c.addView(v, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(c.getContext(), dp)));
    }

    public static void note(LinearLayout c, String s, int color, float sp) {
        TextView t = text(c.getContext(), s, color, sp, false);
        t.setPadding(0, dp(c.getContext(), 6), 0, dp(c.getContext(), 4));
        c.addView(t, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
    }

    public static void back(Activity a, LinearLayout c, String label) {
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
