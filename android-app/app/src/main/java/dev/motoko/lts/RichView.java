package dev.motoko.lts;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.graphics.Typeface;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.style.BackgroundColorSpan;
import android.text.style.ForegroundColorSpan;
import android.text.style.StyleSpan;
import android.text.style.TypefaceSpan;
import android.text.style.UnderlineSpan;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;

/** Lightweight, offline Markdown renderer with real code cards, IDE and HTML preview. */
public final class RichView extends LinearLayout {
    public interface Actions {
        void onRun(String code, String lang);
        void onOpenIde(String code, String lang);
    }

    public static final int INK = 0xFFE8EAE4;
    public static final int MUTED = 0xFF6F776D;
    public static final int ACCENT = 0xFF7FE0A8;
    public static final int COPPER = 0xFFD9A441;
    public static final int LINE = 0xFF202822;
    public static final int CARD = 0xFF101412;
    public static final int CODE = 0xFF101412;

    private final Activity activity;
    private Actions actions;
    private String markdown = "";

    public RichView(Activity a) {
        super(a);
        this.activity = a;
        setOrientation(VERTICAL);
        setLayoutParams(new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
    }

    public void setActions(Actions a) { actions = a; }

    public void setMarkdown(String s) {
        markdown = s == null ? "" : s;
        removeAllViews();
        render(markdown);
    }

    public void setPlain(String s) {
        removeAllViews();
        TextView t = body(s == null ? "" : s, 15, INK);
        t.setTextIsSelectable(true);
        addView(t);
    }

    private void render(String src) {
        String[] lines = src.replace("\r", "").split("\n", -1);
        StringBuilder para = new StringBuilder();
        int i = 0;
        while (i < lines.length) {
            String line = lines[i];
            String trim = line.trim();
            if (trim.startsWith("```")) {
                flush(para);
                String lang = trim.substring(3).trim();
                StringBuilder code = new StringBuilder();
                i++;
                while (i < lines.length && !lines[i].trim().startsWith("```")) {
                    code.append(lines[i]).append('\n');
                    i++;
                }
                i++;
                addCode(code.toString().replaceAll("\n$", ""), lang);
                continue;
            }
            if (trim.startsWith("|") && i + 1 < lines.length && lines[i + 1].contains("-")) {
                flush(para);
                StringBuilder table = new StringBuilder();
                while (i < lines.length && lines[i].trim().startsWith("|")) {
                    table.append(lines[i].trim()).append('\n');
                    i++;
                }
                addTable(table.toString());
                continue;
            }
            if (trim.startsWith("#")) {
                flush(para);
                int level = 0;
                while (level < trim.length() && trim.charAt(level) == '#') level++;
                String text = trim.substring(Math.min(level, trim.length())).trim();
                TextView h = new TextView(activity);
                h.setText(inline(text));
                h.setTextSize(TypedValue.COMPLEX_UNIT_SP, level <= 1 ? 21 : level == 2 ? 18 : 16);
                h.setTypeface(Typeface.create("serif", Typeface.BOLD));
                h.setTextColor(INK);
                h.setIncludeFontPadding(false);
                h.setPadding(0, dp(level <= 1 ? 12 : 8), 0, dp(4));
                addView(h);
                i++;
                continue;
            }
            if (trim.equals("---") || trim.equals("***")) {
                flush(para);
                View rule = new View(activity);
                rule.setBackgroundColor(LINE);
                addView(rule, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(1)));
                i++;
                continue;
            }
            if (trim.startsWith(">")) {
                flush(para);
                TextView q = body(trim.substring(1).trim(), 14, MUTED);
                q.setBackgroundColor(0xFF151A17);
                q.setPadding(dp(12), dp(8), dp(10), dp(8));
                addView(q);
                i++;
                continue;
            }
            if (trim.length() == 0) {
                flush(para);
                i++;
                continue;
            }
            if (para.length() > 0) para.append('\n');
            para.append(line);
            i++;
        }
        flush(para);
    }

    private void flush(StringBuilder para) {
        if (para.length() == 0) return;
        String s = para.toString().trim();
        para.setLength(0);
        if (s.length() == 0) return;
        TextView t = body(s, 15, INK);
        t.setText(inline(s));
        t.setTextIsSelectable(true);
        addView(t);
    }

    private TextView body(String s, float size, int color) {
        TextView t = new TextView(activity);
        t.setText(s);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, size);
        t.setTextColor(color);
        t.setIncludeFontPadding(false);
        t.setLineSpacing(dp(5), 1.0f);
        t.setPadding(0, dp(2), 0, dp(2));
        return t;
    }

    private SpannableStringBuilder inline(String src) {
        SpannableStringBuilder out = new SpannableStringBuilder();
        int i = 0;
        while (i < src.length()) {
            if (src.startsWith("**", i)) {
                int close = src.indexOf("**", i + 2);
                if (close > i + 2) {
                    int at = out.length();
                    out.append(src.substring(i + 2, close));
                    out.setSpan(new StyleSpan(Typeface.BOLD), at, out.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
                    i = close + 2;
                    continue;
                }
            }
            if (src.charAt(i) == '`') {
                int close = src.indexOf('`', i + 1);
                if (close > i + 1) {
                    int at = out.length();
                    out.append(src.substring(i + 1, close));
                    out.setSpan(new TypefaceSpan("monospace"), at, out.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
                    out.setSpan(new BackgroundColorSpan(0x337FE0A8), at, out.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
                    out.setSpan(new ForegroundColorSpan(ACCENT), at, out.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
                    i = close + 1;
                    continue;
                }
            }
            if (src.charAt(i) == '[') {
                int mid = src.indexOf("](", i);
                int close = mid < 0 ? -1 : src.indexOf(')', mid + 2);
                if (mid > i && close > mid) {
                    int at = out.length();
                    out.append(src.substring(i + 1, mid));
                    out.setSpan(new UnderlineSpan(), at, out.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
                    out.setSpan(new ForegroundColorSpan(ACCENT), at, out.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
                    i = close + 1;
                    continue;
                }
            }
            if (src.charAt(i) == '*' && i + 1 < src.length()) {
                int close = src.indexOf('*', i + 1);
                if (close > i + 1) {
                    int at = out.length();
                    out.append(src.substring(i + 1, close));
                    out.setSpan(new StyleSpan(Typeface.ITALIC), at, out.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
                    i = close + 1;
                    continue;
                }
            }
            out.append(src.charAt(i));
            i++;
        }
        return out;
    }

    private void addCode(String code, String lang) {
        LinearLayout card = new LinearLayout(activity);
        card.setOrientation(VERTICAL);
        card.setBackgroundColor(MoUi.PANEL);
        card.setPadding(dp(1), dp(1), dp(1), dp(1));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(8); lp.bottomMargin = dp(8);
        card.setLayoutParams(lp);

        LinearLayout head = new LinearLayout(activity);
        head.setOrientation(HORIZONTAL);
        head.setGravity(Gravity.CENTER_VERTICAL);
        head.setPadding(dp(10), dp(6), dp(6), dp(6));
        head.setBackgroundColor(MoUi.PANEL2);
        TextView tag = new TextView(activity);
        tag.setText(lang.length() == 0 ? "code" : lang.toUpperCase());
        tag.setTextColor(0xFF9FB3A4);
        tag.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        tag.setTypeface(Typeface.MONOSPACE);
        tag.setLetterSpacing(0.12f);
        head.addView(tag, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        head.addView(act("复制", () -> {
            android.content.ClipboardManager cm = (android.content.ClipboardManager)
                    activity.getSystemService(Context.CLIPBOARD_SERVICE);
            cm.setPrimaryClip(android.content.ClipData.newPlainText("code", code));
            toast("已复制");
        }));
        if ("html".equalsIgnoreCase(lang) || "htm".equalsIgnoreCase(lang)) {
            head.addView(act("预览", () -> {
                Intent in = new Intent(activity, HtmlPreviewActivity.class);
                in.putExtra("html", code);
                activity.startActivity(in);
            }));
        }
        if ("sh".equalsIgnoreCase(lang) || "bash".equalsIgnoreCase(lang) || "shell".equalsIgnoreCase(lang)) {
            head.addView(act("运行", () -> { if (actions != null) actions.onRun(code, lang); }));
        }
        head.addView(act("IDE", () -> { if (actions != null) actions.onOpenIde(code, lang); }));
        card.addView(head);

        HorizontalScrollView hs = new HorizontalScrollView(activity);
        hs.setHorizontalScrollBarEnabled(false);
        TextView tv = new TextView(activity);
        tv.setText(highlight(code, lang));
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        tv.setTypeface(Typeface.MONOSPACE);
        tv.setTextColor(0xFFE6E1D5);
        tv.setIncludeFontPadding(false);
        tv.setPadding(dp(12), dp(10), dp(12), dp(12));
        tv.setLineSpacing(dp(3), 1.0f);
        tv.setTextIsSelectable(true);
        hs.addView(tv);
        card.addView(hs);
        addView(card);
    }

    private TextView act(String label, Runnable r) {
        TextView t = new TextView(activity);
        t.setText(label);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        t.setTextColor(0xFFC9D6CB);
        t.setPadding(dp(8), dp(4), dp(8), dp(4));
        t.setClickable(true);
        t.setOnClickListener(v -> { MoUi.haptic(v); r.run(); });
        t.setOnTouchListener((v, e) -> {
            if (e.getAction() == android.view.MotionEvent.ACTION_DOWN) v.animate().scaleX(0.94f).scaleY(0.94f).setDuration(80).start();
            if (e.getAction() == android.view.MotionEvent.ACTION_UP || e.getAction() == android.view.MotionEvent.ACTION_CANCEL)
                v.animate().scaleX(1f).scaleY(1f).setDuration(120).start();
            return false;
        });
        return t;
    }

    private SpannableStringBuilder highlight(String code, String lang) {
        SpannableStringBuilder b = new SpannableStringBuilder(code);
        int base = 0xFFE6E1D5;
        b.setSpan(new ForegroundColorSpan(base), 0, b.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        String l = lang == null ? "" : lang.toLowerCase();
        if (l.equals("json")) {
            color(b, "\\\"([^\\\"]*)\\\"\\s*:", 0xFFB9D7C4);
            color(b, ":\\s*\\\"([^\\\"]*)\\\"", 0xFFD9C08F);
            color(b, "(true|false|null|\\d+)", 0xFFD6A77A);
        } else {
            color(b, "(^|\\s)(#.*)$", 0xFF7F9C85);
            color(b, "\\b(if|then|else|fi|for|do|done|while|case|esac|function|return|export|local|in)\\b", 0xFFC7A6D9);
            color(b, "\\b(echo|cd|ls|cat|grep|awk|sed|curl|wget|mkdir|rm|cp|mv|chmod|adb|am|pm|settings|getprop|screencap)\\b", 0xFF9CC7E0);
        }
        color(b, "\"([^\"\\n]*)\"|'([^'\\n]*')", 0xFFD9C08F);
        color(b, "\\b(\\d+)\\b", 0xFFD6A77A);
        return b;
    }

    private void color(SpannableStringBuilder b, String regex, int color) {
        java.util.regex.Matcher m = java.util.regex.Pattern.compile(regex, java.util.regex.Pattern.MULTILINE).matcher(b);
        while (m.find()) {
            int s = m.start(1) >= 0 ? m.start(1) : m.start();
            int e = m.end(m.groupCount());
            if (s >= 0 && e <= b.length() && s < e) b.setSpan(new ForegroundColorSpan(color), s, e, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        }
    }

    private void addTable(String table) {
        LinearLayout box = new LinearLayout(activity);
        box.setOrientation(VERTICAL);
        box.setBackgroundColor(0xFF151A17);
        box.setPadding(dp(8), dp(6), dp(8), dp(6));
        TextView tv = new TextView(activity);
        tv.setText(table);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        tv.setTypeface(Typeface.MONOSPACE);
        tv.setTextColor(INK);
        tv.setHorizontallyScrolling(true);
        HorizontalScrollView hs = new HorizontalScrollView(activity);
        hs.addView(tv);
        box.addView(hs);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(6); lp.bottomMargin = dp(6);
        addView(box, lp);
    }

    private void toast(String s) { android.widget.Toast.makeText(activity, s, android.widget.Toast.LENGTH_SHORT).show(); }
    private int dp(float v) { return Math.round(v * getResources().getDisplayMetrics().density); }
}
