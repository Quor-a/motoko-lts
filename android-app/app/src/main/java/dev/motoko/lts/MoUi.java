package dev.motoko.lts;

import android.app.Activity;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.os.Build;
import android.os.SystemClock;
import android.text.InputType;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.animation.DecelerateInterpolator;
import android.widget.EditText;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;

/**
 * MoAgent editorial system: warm paper, ink, a single deep-green signal.
 * Type, rules and motion; no terminal chrome, no neon.
 */
public final class MoUi {
    public static final int BG = 0xFF0A0C0B;
    public static final int PANEL = 0xFF101412;
    public static final int PANEL2 = 0xFF1B211D;
    public static final int INK = 0xFFE8EAE4;
    public static final int INK2 = 0xFFA7AEA6;
    public static final int MUTED = 0xFF6F776D;
    public static final int FAINT = 0xFF4C544B;
    public static final int LINE = 0xFF202822;
    public static final int LINE2 = 0xFF2B342C;
    public static final int GREEN = 0xFF7FE0A8;
    public static final int GREEN_DIM = 0xFF4E8C6B;
    public static final int COPPER = 0xFFD9A441;
    public static final int COPPER_DIM = 0xFFB98A38;
    public static final int YELLOW = 0xFFD9A441;
    public static final int RED = 0xFFE0675A;

    // 深色工作面（终端 / 编辑器 / 预览）：与纸面共用同一套字阶，只换表面
    public static final int TERM_BG = 0xFF0A0C0B;
    public static final int TERM_BAR = 0xFF101412;
    public static final int TERM_INK = 0xFFE8EAE4;
    public static final int TERM_MUTED = 0xFF6F776D;
    public static final int TERM_FAINT = 0xFF4C544B;
    public static final int TERM_ACCENT = 0xFF7FE0A8;
    public static final int TERM_LINE = 0xFF2B342C;
    public static final int SURFACE = 0xFF151A17;

    public static final Typeface MONO = Typeface.MONOSPACE;
    public static final Typeface SERIF = Typeface.create("serif", Typeface.NORMAL);

    private MoUi() {}

    public static int dp(Context c, float v) {
        return (int) (v * c.getResources().getDisplayMetrics().density + 0.5f);
    }

    public static float sp(Context c, float v) {
        return TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, v,
                c.getResources().getDisplayMetrics());
    }

    public static TextView text(Context c, CharSequence s, int color, float size, boolean bold) {
        TextView t = new TextView(c);
        t.setText(s);
        t.setTextColor(color);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, size);
        t.setTypeface(Typeface.create("sans-serif", bold ? Typeface.BOLD : Typeface.NORMAL));
        t.setIncludeFontPadding(false);
        t.setLineSpacing(dp(c, 1), 1.35f);
        return t;
    }

    public static TextView serif(Context c, CharSequence s, int color, float size) {
        TextView t = new TextView(c);
        t.setText(s);
        t.setTextColor(color);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, size);
        t.setTypeface(SERIF, Typeface.NORMAL);
        t.setIncludeFontPadding(false);
        t.setLineSpacing(dp(c, 2), 1.5f);
        return t;
    }

    public static TextView micro(Context c, String s, int color) {
        TextView t = text(c, s, color, 11f, false);
        t.setLetterSpacing(0.12f);
        t.setAllCaps(true);
        return t;
    }

    public static void haptic(View v) {
        try {
            v.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP,
                    HapticFeedbackConstants.FLAG_IGNORE_GLOBAL_SETTING);
        } catch (Exception ignored) {}
    }

    public static Drawable grid(Context c) {
        final int step = dp(c, 28);
        final int color = 0x00FFFFFF;
        return new Drawable() {
            private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
            @Override public void draw(Canvas canvas) {
                p.setColor(color);
                p.setStrokeWidth(1f);
                Rect b = getBounds();
                for (int x = 0; x <= b.width(); x += step) canvas.drawLine(x, 0, x, b.height(), p);
                for (int y = 0; y <= b.height(); y += step) canvas.drawLine(0, y, b.width(), y, p);
            }
            @Override public void setAlpha(int alpha) {}
            @Override public void setColorFilter(android.graphics.ColorFilter cf) {}
            @Override public int getOpacity() { return android.graphics.PixelFormat.TRANSLUCENT; }
        };
    }

    public static LinearLayout root(Activity a) {
        a.getWindow().setStatusBarColor(BG);
        a.getWindow().setNavigationBarColor(BG);
        if (Build.VERSION.SDK_INT >= 23) {
            a.getWindow().getDecorView().setSystemUiVisibility(0);
        }
        LinearLayout root = new LinearLayout(a);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(BG);
        root.setPadding(dp(a, 20), dp(a, 10), dp(a, 20), dp(a, 8));
        return root;
    }

    public static ScrollView scroll(Activity a, LinearLayout content) {
        ScrollView s = new ScrollView(a);
        s.setFillViewport(false);
        s.setVerticalScrollBarEnabled(false);
        s.setOverScrollMode(View.OVER_SCROLL_NEVER);
        s.setClipToPadding(false);
        s.addView(content, new ScrollView.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        return s;
    }

    /** 刊头版：kicker 左、meta 右，同一基线。 */
    public static LinearLayout header(Activity a, LinearLayout parent, String kicker, String title,
                                      String subtitle, String meta, String backLabel, Runnable back) {
        LinearLayout head = header(a, parent, kicker, title, subtitle, backLabel, back);
        if (meta != null) {
            LinearLayout top = (LinearLayout) head.getChildAt(0);
            TextView m = text(a, meta, MUTED, 10f, false);
            m.setLetterSpacing(0.12f);
            top.addView(m);
        }
        return head;
    }

    /** Kicker + oversized title + volatile live dot. Returns the header container. */
    public static LinearLayout header(Activity a, LinearLayout parent, String kicker, String title,
                                      String subtitle, String backLabel, Runnable back) {
        LinearLayout head = new LinearLayout(a);
        head.setOrientation(LinearLayout.VERTICAL);
        head.setPadding(0, dp(a, 2), 0, dp(a, 12));

        LinearLayout top = new LinearLayout(a);
        top.setOrientation(LinearLayout.HORIZONTAL);
        top.setGravity(Gravity.CENTER_VERTICAL);
        if (backLabel != null) {
            TextView b = text(a, "‹ " + backLabel, INK2, 10f, false);
            b.setLetterSpacing(0.08f);
            b.setPadding(0, dp(a, 6), dp(a, 12), dp(a, 6));
            b.setClickable(true);
            b.setOnClickListener(v -> { haptic(v); back.run(); });
            top.addView(b);
        }
        LinearLayout kick = new LinearLayout(a);
        kick.setOrientation(LinearLayout.HORIZONTAL);
        kick.setGravity(Gravity.CENTER_VERTICAL);
        TextView k = micro(a, kicker, GREEN_DIM);
        kick.addView(k);
        View dot = new View(a);
        dot.setBackgroundColor(GREEN);
        LinearLayout.LayoutParams dlp = new LinearLayout.LayoutParams(dp(a, 4), dp(a, 4));
        dlp.leftMargin = dp(a, 7);
        kick.addView(dot, dlp);
        animateDot(dot);
        top.addView(kick, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        head.addView(top);

        TextView t = text(a, title, INK, 30f, false);
        t.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        t.setLetterSpacing(-0.01f);
        t.setPadding(0, dp(a, 12), 0, 0);
        head.addView(t, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        if (subtitle != null) {
            TextView s = text(a, subtitle, MUTED, 12.5f, false);
            s.setPadding(0, dp(a, 7), 0, 0);
            head.addView(s);
        }
        View rule = new View(a);
        rule.setBackgroundColor(LINE2);
        LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(a, 1));
        rlp.topMargin = dp(a, 13);
        head.addView(rule, rlp);
        parent.addView(head);
        return head;
    }

    private static void animateDot(View dot) {
        dot.setAlpha(0.25f);
        dot.animate().alpha(1f).setDuration(900).setStartDelay(200)
                .withEndAction(() -> dot.animate().alpha(0.25f).setDuration(1100)
                        .withEndAction(() -> animateDot(dot)).start()).start();
    }

    public static void section(LinearLayout parent, String num, String title, String meta, int order) {
        Context c = parent.getContext();
        LinearLayout row = new LinearLayout(c);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(0, dp(c, 18), 0, dp(c, 7));

        TextView n = text(c, num, COPPER, 11f, true);
        n.setLetterSpacing(0.06f);
        row.addView(n, new LinearLayout.LayoutParams(dp(c, 26), ViewGroup.LayoutParams.WRAP_CONTENT));
        TextView t = text(c, title, INK2, 11f, true);
        t.setLetterSpacing(0.1f);
        row.addView(t);
        View line = new View(c);
        line.setBackgroundColor(LINE);
        LinearLayout.LayoutParams llp = new LinearLayout.LayoutParams(0, dp(c, 1), 1f);
        llp.leftMargin = dp(c, 10);
        row.addView(line, llp);
        if (meta != null) {
            TextView m = text(c, meta, MUTED, 11f, false);
            m.setPadding(dp(c, 10), 0, 0, 0);
            row.addView(m);
        }
        parent.addView(row);
        reveal(row, order);
    }

    public static final class Row {
        public final LinearLayout view;
        public final TextView title;
        public final TextView value;
        public final View accent;
        private final Activity activity;
        private final Runnable action;
        private int order;

        Row(Activity a, String index, String title, String value, Runnable action) {
            this.activity = a;
            this.action = action;
            this.view = new LinearLayout(a);
            this.view.setOrientation(LinearLayout.HORIZONTAL);
            this.view.setGravity(Gravity.CENTER_VERTICAL);
            this.view.setPadding(0, dp(a, 12), 0, dp(a, 11));
            this.view.setClickable(action != null);
            this.view.setFocusable(action != null);

            accent = new View(a);
            accent.setBackgroundColor(GREEN);
            accent.setAlpha(0f);
            LinearLayout.LayoutParams alp = new LinearLayout.LayoutParams(dp(a, 2),
                    ViewGroup.LayoutParams.MATCH_PARENT);
            alp.rightMargin = dp(a, 10);
            view.addView(accent, alp);

            if (index != null && index.length() > 0) {
                TextView i = text(a, index, FAINT, 11f, false);
                i.setGravity(Gravity.TOP);
                i.setPadding(0, dp(a, 5), dp(a, 10), 0);
                view.addView(i, new LinearLayout.LayoutParams(dp(a, 24),
                        ViewGroup.LayoutParams.WRAP_CONTENT));
            }

            LinearLayout col = new LinearLayout(a);
            col.setOrientation(LinearLayout.VERTICAL);
            this.title = text(a, title, INK, 14.5f, false);
            this.title.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
            col.addView(this.title);
            this.value = text(a, value == null ? "" : value, MUTED, 12f, false);
            this.value.setPadding(0, dp(a, 3), 0, 0);
            col.addView(this.value);
            view.addView(col, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

            if (action != null) {
                TextView chev = text(a, "›", FAINT, 16f, false);
                chev.setPadding(dp(a, 8), 0, 0, 0);
                view.addView(chev);
                bindPress();
            }
        }

        public Row value(String s) { value.setText(s); return this; }

        public Row order(int o) { this.order = o; reveal(view, o); return this; }

        private void bindPress() {
            view.setOnTouchListener(new View.OnTouchListener() {
                @Override public boolean onTouch(View v, MotionEvent e) {
                    if (e.getAction() == MotionEvent.ACTION_DOWN) {
                        accent.animate().alpha(1f).setDuration(130).start();
                        v.animate().translationX(dp(activity, 3)).setDuration(130)
                                .setInterpolator(new DecelerateInterpolator()).start();
                    } else if (e.getAction() == MotionEvent.ACTION_UP
                            || e.getAction() == MotionEvent.ACTION_CANCEL) {
                        accent.animate().alpha(0f).setDuration(220).start();
                        v.animate().translationX(0f).setDuration(220).start();
                    }
                    return false;
                }
            });
            view.setOnClickListener(v -> {
                haptic(v);
                if (action != null) action.run();
            });
        }

        public void setEnabled(boolean enabled) {
            view.setEnabled(enabled);
            view.setAlpha(enabled ? 1f : 0.45f);
        }
    }

    public static Row row(LinearLayout parent, Activity a, String index, String title, String value,
                          Runnable action) {
        Row r = new Row(a, index, title, value, action);
        parent.addView(r.view, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        View hair = new View(a);
        hair.setBackgroundColor(LINE);
        parent.addView(hair, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                dp(a, 1)));
        return r;
    }

    /** A physical-feeling toggle rendered as type, not a floating pill. */
    public static Row toggle(LinearLayout parent, Activity a, String index, String title,
                             boolean on, Runnable onChanged) {
        final boolean[] state = {on};
        String value = on ? "on  ·  已启用" : "off  ·  未启用";
        Row[] ref = new Row[1];
        ref[0] = row(parent, a, index, title, value, null);
        ref[0].view.setClickable(true);
        ref[0].view.setFocusable(true);
        ref[0].accent.setBackgroundColor(on ? GREEN : MUTED);
        ref[0].view.setOnClickListener(v -> {
            haptic(v);
            state[0] = !state[0];
            ref[0].value.setText(state[0] ? "on  ·  已启用" : "off  ·  未启用");
            ref[0].value.setTextColor(state[0] ? GREEN : MUTED);
            ref[0].accent.setBackgroundColor(state[0] ? GREEN : MUTED);
            ref[0].accent.animate().alpha(1f).setDuration(140).withEndAction(
                    () -> ref[0].accent.animate().alpha(0f).setDuration(280).start()).start();
            ref[0].title.animate().alpha(0.55f).setDuration(80).withEndAction(
                    () -> ref[0].title.animate().alpha(1f).setDuration(180).start()).start();
            onChanged.run();
        });
        ref[0].value.setTextColor(on ? GREEN : MUTED);
        return ref[0];
    }

    public static TextView action(Context c, String label, boolean primary, Runnable run) {
        TextView t = text(c, label, primary ? GREEN : INK2, 13f, false);
        t.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        t.setLetterSpacing(0.02f);
        t.setGravity(Gravity.CENTER);
        t.setPadding(dp(c, 16), dp(c, 11), dp(c, 16), dp(c, 11));
        t.setClickable(true);
        if (primary) t.setBackground(bracket(c, GREEN_DIM));
        t.setOnClickListener(v -> {
            haptic(v);
            t.animate().alpha(0.55f).setDuration(70).withEndAction(
                    () -> t.animate().alpha(1f).setDuration(180).start()).start();
            run.run();
        });
        return t;
    }

    public static Drawable bracket(Context c, int color) {
        android.graphics.drawable.GradientDrawable g = new android.graphics.drawable.GradientDrawable();
        g.setColor(0x00000000);
        g.setColor(color == GREEN_DIM ? 0x1A7FE0A8 : 0x00000000);
        g.setStroke(dp(c, 1), color);
        g.setCornerRadius(dp(c, 8));
        return g;
    }

    public static EditText field(Context c, String hint, String value, boolean password) {
        EditText e = new EditText(c);
        e.setText(value == null ? "" : value);
        e.setHint(hint == null ? "" : hint);
        e.setHintTextColor(FAINT);
        e.setTextColor(INK);
        e.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        e.setTypeface(Typeface.create("sans-serif", Typeface.NORMAL));
        e.setBackgroundColor(Color.TRANSPARENT);
        e.setPadding(0, dp(c, 5), 0, dp(c, 5));
        e.setSingleLine(true);
        e.setIncludeFontPadding(false);
        e.setInputType(InputType.TYPE_CLASS_TEXT
                | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
                | (password ? InputType.TYPE_TEXT_VARIATION_PASSWORD : 0));
        if (password) e.setTransformationMethod(android.text.method.PasswordTransformationMethod.getInstance());
        return e;
    }

    public static final class Field {
        public final LinearLayout view;
        public final EditText edit;
        public final View line;
        public Field(LinearLayout view, EditText edit, View line) {
            this.view = view; this.edit = edit; this.line = line;
        }
    }

    public static Field fieldBlock(Activity a, LinearLayout parent, String label, String hint,
                                   String value, boolean password) {
        LinearLayout box = new LinearLayout(a);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(0, dp(a, 10), 0, dp(a, 2));
        TextView l = micro(a, label, MUTED);
        l.setLetterSpacing(0.12f);
        box.addView(l);
        EditText e = field(a, hint, value, password);
        box.addView(e, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        View line = new View(a);
        line.setBackgroundColor(LINE2);
        box.addView(line, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(a, 1)));
        e.setOnFocusChangeListener((v, has) -> {
            line.animate().alpha(0f).setDuration(80).withEndAction(() -> {
                line.setBackgroundColor(has ? GREEN_DIM : LINE2);
                line.animate().alpha(1f).setDuration(180).start();
            }).start();
        });
        parent.addView(box);
        return new Field(box, e, line);
    }

    public static LinearLayout horizontal(Activity a) {
        LinearLayout h = new LinearLayout(a);
        h.setOrientation(LinearLayout.HORIZONTAL);
        h.setGravity(Gravity.CENTER_VERTICAL);
        return h;
    }

    public static HorizontalScrollView hscroll(Activity a, LinearLayout row) {
        HorizontalScrollView h = new HorizontalScrollView(a);
        h.setHorizontalScrollBarEnabled(false);
        h.setOverScrollMode(View.OVER_SCROLL_NEVER);
        h.addView(row);
        return h;
    }

    public static TextView choice(Activity a, String label, boolean selected, Runnable run) {
        TextView t = text(a, label, selected ? GREEN : INK2, 12.5f, selected);
        t.setLetterSpacing(0.02f);
        t.setPadding(dp(a, 10), dp(a, 8), dp(a, 10), dp(a, 8));
        t.setBackground(selected ? bracket(a, GREEN_DIM) : null);
        t.setClickable(true);
        t.setOnClickListener(v -> { haptic(v); run.run(); });
        return t;
    }

    public static void rule(LinearLayout parent, int top) {
        View v = new View(parent.getContext());
        v.setBackgroundColor(LINE);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(parent.getContext(), 1));
        lp.topMargin = dp(parent.getContext(), top);
        parent.addView(v, lp);
    }

    public static void gap(LinearLayout parent, int dp) {
        View v = new View(parent.getContext());
        parent.addView(v, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                dp(parent.getContext(), dp)));
    }

    public static void note(LinearLayout parent, String s, int color, float size) {
        TextView t = text(parent.getContext(), s, color, size, false);
        t.setPadding(0, dp(parent.getContext(), 7), 0, dp(parent.getContext(), 5));
        parent.addView(t, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
    }

    public static void reveal(View v, int order) {
        v.setAlpha(0f);
        v.setTranslationY(dp(v.getContext(), 7));
        v.animate().alpha(1f).translationY(0f).setStartDelay(Math.min(order, 8) * 55L)
                .setDuration(420).setInterpolator(new DecelerateInterpolator()).start();
    }

    public static void footer(Activity a, LinearLayout parent) {
        gap(parent, 24);
        rule(parent, 0);
        TextView t = text(a, "MoAgent", GREEN, 12f, true);
        t.setLetterSpacing(0.08f);
        t.setPadding(0, dp(a, 12), 0, dp(a, 3));
        parent.addView(t);
        note(parent, Lang.zh(a) ? "长程任务代理。终端、Shizuku、截图与文件是它调用的能力。"
                : "A long-horizon task agent. Terminal, Shizuku, screenshots and files are capabilities it calls.", MUTED, 10f);
        gap(parent, 16);
    }

    public static String ellipsis(String s, int max) {
        if (s == null) return "";
        return s.length() <= max ? s : s.substring(0, max - 1) + "…";
    }

    public static String join(List<String> list, String sep) {
        if (list == null || list.isEmpty()) return "";
        return TextUtils.join(sep, list);
    }

    public static List<String> lines(String s) {
        List<String> out = new ArrayList<>();
        if (s == null) return out;
        for (String line : s.split("\n", -1)) out.add(line);
        return out;
    }
}
