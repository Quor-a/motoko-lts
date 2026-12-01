package dev.motoko.lts;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Typeface;
import android.os.Bundle;
import android.text.InputType;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;

/** A focused code editor reached from any fenced block in chat. */
public class IdeActivity extends Activity {
    private EditText editor;
    private String lang;
    private TextView run;

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        getWindow().setStatusBarColor(0xFF1E231F);
        getWindow().setNavigationBarColor(0xFF1E231F);
        String code = getIntent().getStringExtra("code");
        lang = getIntent().getStringExtra("lang");
        if (lang == null) lang = "text";
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(0xFF1E231F);

        LinearLayout bar = new LinearLayout(this);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setPadding(dp(12), dp(10), dp(10), dp(8));
        bar.setBackgroundColor(0xFF252B25);
        TextView close = new TextView(this);
        close.setText("‹");
        close.setTextSize(26);
        close.setTextColor(0xFFE7E2D6);
        close.setPadding(dp(4), 0, dp(10), dp(2));
        close.setOnClickListener(v -> finish());
        bar.addView(close);
        LinearLayout titleBox = new LinearLayout(this);
        titleBox.setOrientation(LinearLayout.VERTICAL);
        TextView title = new TextView(this);
        title.setText("IDE · " + lang.toUpperCase());
        title.setTextColor(0xFFE7E2D6);
        title.setTextSize(13);
        title.setTypeface(Typeface.MONOSPACE);
        title.setLetterSpacing(0.08f);
        titleBox.addView(title);
        TextView sub = new TextView(this);
        sub.setText("本地编辑 · 可直接运行或保存");
        sub.setTextColor(0xFF8E9B90);
        sub.setTextSize(9);
        titleBox.addView(sub);
        bar.addView(titleBox, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        bar.addView(act("保存", 0xFFB9CBBE, this::save));
        run = act("运行", 0xFF9FE3A6, this::run);
        bar.addView(run);
        root.addView(bar);

        LinearLayout body = new LinearLayout(this);
        body.setOrientation(LinearLayout.HORIZONTAL);
        TextView gutter = new TextView(this);
        gutter.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        gutter.setTypeface(Typeface.MONOSPACE);
        gutter.setTextColor(0xFF5E6A60);
        gutter.setPadding(dp(8), dp(12), dp(6), dp(12));
        gutter.setGravity(Gravity.TOP | Gravity.END);
        body.addView(gutter, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.MATCH_PARENT));

        ScrollView vs = new ScrollView(this);
        editor = new EditText(this);
        editor.setText(code == null ? "" : code);
        editor.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        editor.setTypeface(Typeface.MONOSPACE);
        editor.setTextColor(0xFFE8E3D7);
        editor.setHintTextColor(0xFF66736A);
        editor.setHint("在此输入代码…");
        editor.setBackground(null);
        editor.setPadding(dp(6), dp(10), dp(12), dp(120));
        editor.setGravity(Gravity.TOP | Gravity.START);
        editor.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE
                | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS | InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD);
        editor.setHorizontallyScrolling(false);
        vs.addView(editor);
        body.addView(vs, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));
        root.addView(body, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        updateGutter(gutter);
        editor.addTextChangedListener(new android.text.TextWatcher() {
            public void beforeTextChanged(CharSequence s, int a, int b2, int c) {}
            public void onTextChanged(CharSequence s, int a, int b2, int c) { updateGutter(gutter); }
            public void afterTextChanged(android.text.Editable s) {}
        });
        setContentView(root);
    }

    private void updateGutter(TextView g) {
        int lines = editor.getText().toString().split("\n", -1).length;
        StringBuilder b = new StringBuilder();
        for (int i = 1; i <= lines; i++) b.append(i).append('\n');
        g.setText(b.toString());
    }

    private TextView act(String label, int color, Runnable r) {
        TextView t = new TextView(this);
        t.setText(label);
        t.setTextSize(11);
        t.setTextColor(color);
        t.setPadding(dp(10), dp(5), dp(10), dp(5));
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
                new android.app.AlertDialog.Builder(this)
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
