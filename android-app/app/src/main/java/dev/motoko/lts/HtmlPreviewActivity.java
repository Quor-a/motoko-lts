package dev.motoko.lts;

import android.app.Activity;
import android.graphics.Color;
import android.graphics.Typeface;
import android.os.Bundle;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.widget.LinearLayout;
import android.widget.TextView;

/** 深色工作面 C：Agent 产出的 HTML 在沙箱里预览。 */
public class HtmlPreviewActivity extends Activity {
    private WebView web;
    private String html;

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        getWindow().setStatusBarColor(MoUi.TERM_BG);
        getWindow().setNavigationBarColor(MoUi.TERM_BG);

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(MoUi.TERM_BG);

        LinearLayout bar = new LinearLayout(this);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setPadding(dp(14), dp(10), dp(10), dp(9));
        bar.setBackgroundColor(MoUi.TERM_BAR);
        TextView back = new TextView(this);
        back.setText("‹");
        back.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16f);
        back.setTextColor(MoUi.TERM_INK);
        back.setPadding(0, dp(6), dp(14), dp(6));
        back.setClickable(true);
        back.setOnClickListener(v -> { MoUi.haptic(v); finish(); });
        bar.addView(back);

        LinearLayout titleBox = new LinearLayout(this);
        titleBox.setOrientation(LinearLayout.VERTICAL);
        TextView title = new TextView(this);
        title.setText("HTML 预览");
        title.setTextColor(MoUi.TERM_INK);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.5f);
        title.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        title.setIncludeFontPadding(false);
        titleBox.addView(title);
        TextView sub = new TextView(this);
        sub.setText("沙箱渲染 · 不联网 · 仅本地");
        sub.setTextColor(MoUi.TERM_MUTED);
        sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        sub.setIncludeFontPadding(false);
        sub.setPadding(0, dp(3), 0, 0);
        titleBox.addView(sub);
        bar.addView(titleBox, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        TextView reload = new TextView(this);
        reload.setText("刷新");
        reload.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        reload.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        reload.setTextColor(MoUi.TERM_ACCENT);
        reload.setPadding(dp(12), dp(8), dp(12), dp(8));
        reload.setClickable(true);
        reload.setOnClickListener(v -> { MoUi.haptic(v); load(); });
        bar.addView(reload);
        root.addView(bar);

        View hair = new View(this);
        hair.setBackgroundColor(MoUi.TERM_LINE);
        root.addView(hair, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(1)));

        web = new WebView(this);
        WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setAllowFileAccess(true);
        s.setDomStorageEnabled(true);
        s.setBuiltInZoomControls(true);
        s.setDisplayZoomControls(false);
        web.setBackgroundColor(Color.WHITE);
        html = getIntent().getStringExtra("html");
        if (html == null) html = "<h1>没有内容</h1>";
        root.addView(web, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        setContentView(root);
        load();
    }

    private void load() {
        web.loadDataWithBaseURL("https://local.moagent/", html, "text/html", "UTF-8", null);
    }

    private int dp(float v) { return Math.round(v * getResources().getDisplayMetrics().density); }
}
