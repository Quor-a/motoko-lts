package dev.motoko.lts;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Typeface;
import android.os.Bundle;
import android.text.InputType;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;

/** 深色工作面 C：代码编辑器。与纸面共用字阶与信号色，只是换成墨底。 */
public class IdeActivity extends Activity {
    private EditText editor;
    private TextView gutter, status;
    private String lang;
    private TextView run;
    private boolean dirty;
    private static final float CODE_SP = 14f;
    private static final float CODE_LH = 1.42f;

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        getWindow().setStatusBarColor(MoUi.TERM_BG);
        getWindow().setNavigationBarColor(MoUi.TERM_BG);
        if (android.os.Build.VERSION.SDK_INT >= 23) {
            getWindow().getDecorView().setSystemUiVisibility(0);
        }
        String code = getIntent().getStringExtra("code");
        lang = getIntent().getStringExtra("lang");
        if (lang == null) lang = "text";

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(MoUi.TERM_BG);

        LinearLayout bar = new LinearLayout(this);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setPadding(dp(14), dp(10), dp(10), dp(9));
        bar.setBackgroundColor(MoUi.TERM_BAR);
        TextView close = new TextView(this);
        close.setText("‹");
        close.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16f);
        close.setTextColor(MoUi.TERM_INK);
        close.setPadding(0, dp(6), dp(14), dp(6));
        close.setClickable(true);
        close.setOnClickListener(v -> { MoUi.haptic(v); finish(); });
        bar.addView(close);

        LinearLayout titleBox = new LinearLayout(this);
        titleBox.setOrientation(LinearLayout.VERTICAL);
        TextView title = new TextView(this);
        title.setText("IDE · " + lang.toUpperCase());
        title.setTextColor(MoUi.TERM_INK);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        title.setTypeface(Typeface.MONOSPACE);
        title.setLetterSpacing(0.12f);
        title.setIncludeFontPadding(false);
        titleBox.addView(title);
        TextView sub = new TextView(this);
        sub.setText("本地编辑 · 可直接运行或保存");
        sub.setTextColor(MoUi.TERM_MUTED);
        sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        sub.setIncludeFontPadding(false);
        sub.setPadding(0, dp(3), 0, 0);
        titleBox.addView(sub);
        bar.addView(titleBox, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        bar.addView(act("保存", MoUi.TERM_INK, this::save));
        run = act("运行", MoUi.TERM_ACCENT, this::run);
        bar.addView(run);
        root.addView(bar);
        View hair = new View(this);
        hair.setBackgroundColor(MoUi.TERM_LINE);
        root.addView(hair, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(1)));

        LinearLayout body = new LinearLayout(this);
        body.setOrientation(LinearLayout.HORIZONTAL);
        gutter = new TextView(this);
        gutter.setTextSize(TypedValue.COMPLEX_UNIT_SP, CODE_SP);
        gutter.setLineSpacing(0, CODE_LH);
        gutter.setTypeface(Typeface.MONOSPACE);
        gutter.setTextColor(MoUi.TERM_FAINT);
        gutter.setIncludeFontPadding(false);
        gutter.setPadding(dp(12), dp(12), dp(10), dp(12));
        gutter.setGravity(Gravity.TOP | Gravity.END);
        body.addView(gutter, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.MATCH_PARENT));

        ScrollView vs = new ScrollView(this);
        editor = new EditText(this);
        editor.setText(code == null ? "" : code);
        editor.setTextSize(TypedValue.COMPLEX_UNIT_SP, CODE_SP);
        editor.setLineSpacing(0, CODE_LH);
        editor.setTypeface(Typeface.MONOSPACE);
        editor.setTextColor(MoUi.TERM_INK);
        editor.setHintTextColor(MoUi.TERM_FAINT);
        editor.setHint("在此输入代码…");
        editor.setBackground(null);
        editor.setIncludeFontPadding(false);
        editor.setPadding(dp(0), dp(12), dp(14), dp(120));
        editor.setGravity(Gravity.TOP | Gravity.START);
        editor.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE
                | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS | InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD);
        editor.setHorizontallyScrolling(false);
        vs.addView(editor, new ScrollView.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        body.addView(vs, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));
        root.addView(body, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        View fhair = new View(this);
        fhair.setBackgroundColor(MoUi.TERM_LINE);
        root.addView(fhair, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(1)));
        status = new TextView(this);
        status.setTextColor(MoUi.TERM_MUTED);
        status.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        status.setTypeface(Typeface.MONOSPACE);
        status.setLetterSpacing(0.1f);
        status.setIncludeFontPadding(false);
        status.setPadding(dp(14), dp(9), dp(14), dp(11));
        root.addView(status);

        updateGutter();
        editor.addTextChangedListener(new android.text.TextWatcher() {
            public void beforeTextChanged(CharSequence s, int a, int b2, int c) {}
            public void onTextChanged(CharSequence s, int a, int b2, int c) {
                dirty = true;
                updateGutter();
            }
            public void afterTextChanged(android.text.Editable s) {}
        });
        setContentView(root);
    }

    private void updateGutter() {
        String text = editor.getText().toString();
        int lines = text.split("\n", -1).length;
        StringBuilder b = new StringBuilder();
        for (int i = 1; i <= lines; i++) b.append(i).append('\n');
        gutter.setText(b.toString());
        status.setText((dirty ? "● 未保存" : "○ 已保存") + "  ·  " + lines + " 行  ·  "
                + text.length() + " 字节  ·  " + lang.toLowerCase());
    }

    private TextView act(String label, int color, Runnable r) {
        TextView t = new TextView(this);
        t.setText(label);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        t.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        t.setTextColor(color);
        t.setPadding(dp(12), dp(8), dp(12), dp(8));
        t.setClickable(true);
        t.setOnClickListener(v -> { MoUi.haptic(v); r.run(); });
        return t;
    }

    private void save() {
        try {
            File dir = new File(getFilesDir(), "ide");
            if (!dir.exists()) dir.mkdirs();
            File f = new File(dir, "snippet-" + System.currentTimeMillis() + ext());
            try (FileOutputStream o = new FileOutputStream(f)) {
                o.write(editor.getText().toString().getBytes(StandardCharsets.UTF_8));
            }
            dirty = false;
            updateGutter();
            Toast.makeText(this, "已保存 " + f.getName(), Toast.LENGTH_LONG).show();
        } catch (Exception e) { Toast.makeText(this, "保存失败：" + e, Toast.LENGTH_LONG).show(); }
    }

    private void run() {
        String code = editor.getText().toString();
        String l = lang.toLowerCase();
        if (l.equals("html") || l.equals("htm")) {
            Intent in = new Intent(this, HtmlPreviewActivity.class);
            in.putExtra("html", code);
            startActivity(in);
            return;
        }
        if (!(l.equals("sh") || l.equals("bash") || l.equals("shell"))) {
            Toast.makeText(this, "当前只支持运行 shell；" + l + " 可以先复制到终端", Toast.LENGTH_LONG).show();
            return;
        }
        run.setEnabled(false);
        new Thread(() -> {
            String out = ShizukuBridge.granted() ? ShizukuBridge.exec(code) : fallback(code);
            runOnUiThread(() -> {
                run.setEnabled(true);
                new android.app.AlertDialog.Builder(this, R.style.MoDialog)
                        .setTitle("运行结果")
                        .setMessage(out)
                        .setPositiveButton("关闭", null)
                        .show();
            });
        }).start();
    }

    private String fallback(String code) {
        try {
            Process p = new ProcessBuilder("sh", "-c", code).redirectErrorStream(true).start();
            java.io.BufferedReader r = new java.io.BufferedReader(new java.io.InputStreamReader(p.getInputStream()));
            StringBuilder b = new StringBuilder(); String s;
            while ((s = r.readLine()) != null) b.append(s).append('\n');
            return b + "\nexit " + p.waitFor();
        } catch (Exception e) { return "运行失败：" + e; }
    }

    private String ext() {
        if (lang.equals("html")) return ".html";
        if (lang.equals("sh") || lang.equals("bash")) return ".sh";
        if (lang.equals("js")) return ".js";
        if (lang.equals("java")) return ".java";
        if (lang.equals("py")) return ".py";
        return ".txt";
    }
    private int dp(float v) { return Math.round(v * getResources().getDisplayMetrics().density); }
}
