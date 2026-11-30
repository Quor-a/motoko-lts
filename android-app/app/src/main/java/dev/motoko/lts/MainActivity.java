package dev.motoko.lts;

import android.Manifest;
import android.app.Activity;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.Typeface;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.*;

import java.io.File;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

public class MainActivity extends Activity {
    private static final int REQ_STORAGE = 1001;

    private final ExecutorService worker = Executors.newSingleThreadExecutor();
    private final Handler ui = new Handler(Looper.getMainLooper());

    private TextView status, output;
    private EditText input;
    private Button bootBtn, runBtn, clearBtn;
    private ScrollView scroll;

    private Bootstrap bs;
    private ShellRunner runner;
    private volatile boolean busy;
    private boolean ready;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        buildUi();
        bs = new Bootstrap(this);
        runner = new ShellRunner(this, bs);

        if (Build.VERSION.SDK_INT >= 23) {
            if (checkSelfPermission(Manifest.permission.READ_EXTERNAL_STORAGE) != PackageManager.PERMISSION_GRANTED) {
                requestPermissions(new String[]{Manifest.permission.READ_EXTERNAL_STORAGE,
                        Manifest.permission.WRITE_EXTERNAL_STORAGE}, REQ_STORAGE);
            }
        }
        prepare();
    }

    private void buildUi() {
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(Color.rgb(14, 19, 17));
        root.setPadding(dp(10), dp(10), dp(10), dp(10));

        status = new TextView(this);
        status.setText("准备中…");
        status.setTextColor(Color.rgb(126, 224, 194));
        status.setTextSize(12);
        status.setTypeface(Typeface.MONOSPACE);
        status.setPadding(0, 0, 0, dp(6));
        root.addView(status, new LinearLayout.LayoutParams(-1, -2));

        scroll = new ScrollView(this);
        output = new TextView(this);
        output.setTextColor(Color.rgb(226, 232, 229));
        output.setBackgroundColor(Color.rgb(8, 12, 10));
        output.setTextSize(12);
        output.setTypeface(Typeface.MONOSPACE);
        output.setPadding(dp(8), dp(8), dp(8), dp(8));
        output.setTextIsSelectable(true);
        scroll.addView(output, new ScrollView.LayoutParams(-1, -2));
        root.addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1));

        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setPadding(0, dp(6), 0, 0);
        input = new EditText(this);
        input.setHint("输入命令，例如 motoko info");
        input.setSingleLine(true);
        input.setInputType(InputType.TYPE_CLASS_TEXT);
        input.setTextColor(Color.WHITE);
        input.setHintTextColor(Color.rgb(120, 130, 126));
        input.setTypeface(Typeface.MONOSPACE);
        row.addView(input, new LinearLayout.LayoutParams(0, -2, 1));

        runBtn = new Button(this);
        runBtn.setText("运行");
        row.addView(runBtn, new LinearLayout.LayoutParams(-2, -2));
        root.addView(row, new LinearLayout.LayoutParams(-1, -2));

        LinearLayout actions = new LinearLayout(this);
        actions.setOrientation(LinearLayout.HORIZONTAL);
        actions.setPadding(0, dp(4), 0, 0);
        bootBtn = new Button(this);
        bootBtn.setText("启动 Motoko");
        clearBtn = new Button(this);
        clearBtn.setText("清屏");
        actions.addView(bootBtn, new LinearLayout.LayoutParams(0, -2, 1));
        actions.addView(clearBtn, new LinearLayout.LayoutParams(0, -2, 1));
        root.addView(actions, new LinearLayout.LayoutParams(-1, -2));

        setContentView(root);

        runBtn.setOnClickListener(v -> runCommand(input.getText().toString()));
        input.setOnEditorActionListener((v, actionId, event) -> {
            runCommand(input.getText().toString());
            return true;
        });
        bootBtn.setOnClickListener(v -> runCommand("motoko info"));
        clearBtn.setOnClickListener(v -> output.setText(""));
    }

    private void prepare() {
        setBusy(true);
        setStatus("首次启动：安装 proot 与 rootfs…");
        worker.execute(() -> {
            try {
                bs.ensure(text -> ui.post(() -> setStatus(text)));
                ready = true;
                ui.post(() -> {
                    setBusy(false);
                    append("\nMotoko LTS 3.0 已就绪。\n");
                    runCommand("motoko info");
                });
            } catch (Exception e) {
                ui.post(() -> {
                    setBusy(false);
                    append("\n启动失败：" + e + "\n");
                    setStatus("初始化失败");
                });
            }
        });
    }

    private void runCommand(String cmd) {
        cmd = cmd == null ? "" : cmd.trim();
        if (cmd.isEmpty()) return;
        if (!ready) { append("系统尚未就绪，请稍候。\n"); return; }
        if (busy) { append("上一条命令仍在运行。\n"); return; }

        append("\n$ " + cmd + "\n");
        input.setText("");
        setBusy(true);
        String finalCmd = cmd;
        worker.execute(() -> {
            try {
                int code = runner.run(finalCmd, line -> ui.post(() -> append(line + "\n")));
                ui.post(() -> append("[退出码 " + code + "]\n"));
            } catch (Exception e) {
                ui.post(() -> append("执行失败：" + e + "\n"));
            } finally {
                ui.post(() -> setBusy(false));
            }
        });
    }

    private void setBusy(boolean b) {
        busy = b;
        runBtn.setEnabled(!b);
        bootBtn.setEnabled(!b);
    }

    private void setStatus(String s) { status.setText(s); }

    private void append(String s) {
        output.append(s);
        if (output.length() > 200000) {
            output.setText(output.getText().subSequence(output.length() - 150000, output.length()));
        }
        scroll.post(() -> scroll.fullScroll(View.FOCUS_DOWN));
    }

    private int dp(int v) { return (int) (v * getResources().getDisplayMetrics().density); }

    @Override public void onRequestPermissionsResult(int req, String[] perms, int[] res) {
        super.onRequestPermissionsResult(req, perms, res);
        // Storage permission only affects the /sdcard bind; boot continues either way.
    }

    @Override protected void onDestroy() {
        worker.shutdownNow();
        super.onDestroy();
    }
}
