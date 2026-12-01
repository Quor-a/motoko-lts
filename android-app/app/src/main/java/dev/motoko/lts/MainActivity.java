package dev.motoko.lts;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.Rect;
import android.graphics.Typeface;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.style.ForegroundColorSpan;
import android.text.style.StyleSpan;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

public class MainActivity extends Activity {
    private static final int REQ_STORAGE = 1001;
    private static final int BG = 0xFF0B0E0D;
    private static final int PANEL = 0xFF0B0E0D;
    private static final int TEXT = 0xFFD7DEDA;
    private static final int DIM = 0xFF75827C;
    private static final int GREEN = 0xFF69E59A;
    private static final int CYAN = 0xFF7CDBD7;
    private static final int RED = 0xFFF07A7A;
    private static final int MAX_LOG = 80000;
    private static final int KEEP_LOG = 55000;
    private static final String PREF = "motoko.term";
    private static final String PREF_HISTORY = "history";
    private static final char HIST_SEP = '\u0001';

    private final ExecutorService worker = Executors.newSingleThreadExecutor();
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final SpannableStringBuilder log = new SpannableStringBuilder();
    private final List<String> history = new ArrayList<>();

    private LinearLayout root, content, inputRow, keyBar;
    private TextView screen, prompt;
    private EditText input;
    private ScrollView scroll;
    private HorizontalScrollView keyScroll;

    private Bootstrap bs;
    private ShellRunner runner;
    private TermStore.Session termSession;
    private VmRunner vm;
    private volatile boolean vmMode;
    private volatile boolean busy;
    private volatile boolean canceled;
    private boolean ready;
    private boolean retryOnTap;
    private boolean autoScroll = true;
    private boolean flushQueued;
    private final Runnable flushLog = () -> {
        flushQueued = false;
        boolean stick = autoScroll;
        screen.setText(log, TextView.BufferType.SPANNABLE);
        screen.setTextIsSelectable(true);
        if (stick) scrollDown();
    };
    private int histPos;
    private String draft = "";
    private String cwd = "/root";
    private long lastProgressAt;
    private String lastProgress = "";

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        getWindow().setStatusBarColor(BG);
        getWindow().setNavigationBarColor(BG);
        buildUi();
        loadHistory();
        termSession = TermStore.current(this);
        if (termSession.history != null && !termSession.history.isEmpty()) {
            history.clear();
            history.addAll(termSession.history);
            histPos = history.size();
        }
        if (termSession.cwd != null && termSession.cwd.length() > 0) cwd = termSession.cwd;
        if (termSession.log != null && termSession.log.length() > 0) log.append(termSession.log);
        String extra = getIntent().getStringExtra("cwd");
        if (extra != null && extra.length() > 0) cwd = extra;
        bs = new Bootstrap(this);
        runner = new ShellRunner(this, bs);
        runner.cwd = cwd;
        KeepAliveService.ensureChannel(this);
        if (Prefs.keepAlive(this)) KeepAliveService.start(this);

        if (Build.VERSION.SDK_INT >= 23) {
            if (checkSelfPermission(Manifest.permission.READ_EXTERNAL_STORAGE) != PackageManager.PERMISSION_GRANTED) {
                requestPermissions(new String[]{Manifest.permission.READ_EXTERNAL_STORAGE,
                        Manifest.permission.WRITE_EXTERNAL_STORAGE}, REQ_STORAGE);
            }
        }
        boot();
    }

    private void buildUi() {
        root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(BG);
        root.setPadding(dp(12), dp(6), dp(12), dp(4));

        scroll = new ScrollView(this);
        scroll.setFillViewport(false);
        scroll.setVerticalScrollBarEnabled(false);
        scroll.setOverScrollMode(View.OVER_SCROLL_NEVER);
        scroll.setClipToPadding(false);

        screen = new TextView(this);
        screen.setBackgroundColor(PANEL);
        screen.setTextColor(TEXT);
        screen.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        screen.setTypeface(Typeface.MONOSPACE);
        screen.setIncludeFontPadding(false);
        screen.setLineSpacing(dp(3), 1.0f);
        screen.setLetterSpacing(0.01f);
        screen.setTextIsSelectable(true);
        screen.setPadding(dp(2), dp(6), dp(2), dp(10));
        screen.setOnTouchListener(new View.OnTouchListener() {
            private float downX, downY;
            private long downAt;

            @Override public boolean onTouch(View v, android.view.MotionEvent e) {
                if (e.getAction() == android.view.MotionEvent.ACTION_DOWN) {
                    downX = e.getX();
                    downY = e.getY();
                    downAt = android.os.SystemClock.uptimeMillis();
                } else if (e.getAction() == android.view.MotionEvent.ACTION_UP) {
                    float dx = Math.abs(e.getX() - downX);
                    float dy = Math.abs(e.getY() - downY);
                    if (dx < dp(8) && dy < dp(8)
                            && android.os.SystemClock.uptimeMillis() - downAt < 280) {
                        if (retryOnTap) {
                            retryOnTap = false;
                            screen.setText("");
                            log.clear();
                            boot();
                        } else {
                            focusInput(true);
                        }
                    }
                }
                return false;
            }
        });
        content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setBackgroundColor(PANEL);
        content.addView(screen, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        scroll.addView(content, new ScrollView.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        root.addView(scroll, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        scroll.setOnTouchListener(new View.OnTouchListener() {
            private float downY;
            private long downAt;
            @Override public boolean onTouch(View v, android.view.MotionEvent e) {
                if (e.getAction() == android.view.MotionEvent.ACTION_DOWN) {
                    downY = e.getY();
                    downAt = android.os.SystemClock.uptimeMillis();
                } else if (e.getAction() == android.view.MotionEvent.ACTION_UP) {
                    if (Math.abs(e.getY() - downY) < dp(8)
                            && android.os.SystemClock.uptimeMillis() - downAt < 280) {
                        focusInput(true);
                    }
                }
                return false;
            }
        });

        inputRow = new LinearLayout(this);
        inputRow.setOrientation(LinearLayout.HORIZONTAL);
        inputRow.setBackgroundColor(PANEL);
        inputRow.setGravity(Gravity.CENTER_VERTICAL);
        inputRow.setPadding(0, dp(5), 0, dp(4));

        prompt = new TextView(this);
        prompt.setText(promptText());
        prompt.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        prompt.setTypeface(Typeface.MONOSPACE);
        prompt.setIncludeFontPadding(false);
        prompt.setSingleLine(true);
        prompt.setGravity(Gravity.BOTTOM);
        prompt.setPadding(dp(2), 0, dp(7), 0);
        prompt.setClickable(true);
        prompt.setOnClickListener(v -> focusInput(true));
        inputRow.addView(prompt, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        input = new EditText(this);
        input.setBackground(null);
        input.setPadding(0, dp(1), 0, dp(1));
        input.setMinHeight(0);
        input.setMinimumHeight(0);
        input.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        input.setTypeface(Typeface.MONOSPACE);
        input.setIncludeFontPadding(false);
        input.setSingleLine(true);
        input.setTextColor(TEXT);
        input.setHintTextColor(DIM);
        input.setHint("");
        input.setInputType(InputType.TYPE_CLASS_TEXT
                | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
                | InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD);
        input.setImeOptions(EditorInfo.IME_ACTION_GO | EditorInfo.IME_FLAG_NO_EXTRACT_UI
                | EditorInfo.IME_FLAG_NO_FULLSCREEN
                | EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING);
        input.setSelectAllOnFocus(false);
        inputRow.addView(input, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        content.addView(inputRow, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        keyBar = new LinearLayout(this);
        keyBar.setOrientation(LinearLayout.HORIZONTAL);
        keyBar.setGravity(Gravity.CENTER_VERTICAL);
        keyBar.setPadding(dp(2), 0, dp(2), dp(2));
        keyScroll = new HorizontalScrollView(this);
        keyScroll.setHorizontalScrollBarEnabled(false);
        keyScroll.setOverScrollMode(View.OVER_SCROLL_NEVER);
        keyScroll.addView(keyBar, new HorizontalScrollView.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        keyScroll.setVisibility(View.GONE);
        root.addView(keyScroll, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        addKey("^C", RED);
        addKey("TAB", DIM);
        addKey("↑", DIM);
        addKey("↓", DIM);
        addKey("←", DIM);
        addKey("→", DIM);
        addKey("/", DIM);
        addKey("|", DIM);
        addKey("~", DIM);
        addKey("HOME", DIM);

        // Persistent control strip: settings is a product surface, not a keyboard shortcut.
        LinearLayout rail = new LinearLayout(this);
        rail.setOrientation(LinearLayout.HORIZONTAL);
        rail.setGravity(Gravity.CENTER_VERTICAL);
        rail.setPadding(0, 0, 0, dp(1));
        TextView brand = new TextView(this);
        brand.setText("MOAGENT / SYSTEM");
        brand.setTextColor(DIM);
        brand.setTextSize(TypedValue.COMPLEX_UNIT_SP, 8f);
        brand.setTypeface(Typeface.MONOSPACE);
        brand.setLetterSpacing(0.16f);
        brand.setGravity(Gravity.CENTER_VERTICAL);
        brand.setPadding(dp(2), 0, dp(8), 0);
        rail.addView(brand, new LinearLayout.LayoutParams(0, dp(38), 1f));
        rail.addView(actionLabel("SESS", CYAN, this::showTermSessions),
                new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, dp(38)));
        MoIcon agentIcon = new MoIcon(this, MoIcon.SPARK, CYAN, dp(34));
        agentIcon.action(this::openAgent);
        rail.addView(agentIcon, new LinearLayout.LayoutParams(dp(36), dp(38)));
        MoIcon gearIcon = new MoIcon(this, MoIcon.GEAR, GREEN, dp(34));
        gearIcon.action(this::openSettings);
        rail.addView(gearIcon, new LinearLayout.LayoutParams(dp(36), dp(38)));
        root.addView(rail, 0, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(38)));
        View railRule = new View(this);
        railRule.setBackgroundColor(0xFF24302B);
        root.addView(railRule, 1, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 1));
        setContentView(root);

        input.setOnEditorActionListener((v, actionId, event) -> {
            if (actionId == EditorInfo.IME_ACTION_GO
                    || (event != null && event.getAction() == KeyEvent.ACTION_DOWN
                    && event.getKeyCode() == KeyEvent.KEYCODE_ENTER)) {
                submit();
                return true;
            }
            if (event != null && event.getAction() == KeyEvent.ACTION_DOWN) {
                if (event.getKeyCode() == KeyEvent.KEYCODE_DPAD_UP) {
                    historyPrev();
                    return true;
                }
                if (event.getKeyCode() == KeyEvent.KEYCODE_DPAD_DOWN) {
                    historyNext();
                    return true;
                }
            }
            return false;
        });

        scroll.setOnScrollChangeListener((v, scrollX, scrollY, oldX, oldY) -> {
            int maxScroll = Math.max(0, content.getHeight() - scroll.getHeight());
            autoScroll = (maxScroll - scrollY) <= dp(28);
        });

        root.getViewTreeObserver().addOnGlobalLayoutListener(() -> {
            Rect r = new Rect();
            root.getWindowVisibleDisplayFrame(r);
            int hidden = root.getRootView().getHeight() - r.bottom;
            boolean shown = hidden > dp(120);
            keyScroll.setVisibility(shown ? View.VISIBLE : View.GONE);
        });

        inputRow.setVisibility(View.INVISIBLE);
    }

    private TextView actionLabel(String label, int color, Runnable action) {
        TextView t = new TextView(this);
        t.setText(label);
        t.setTextColor(color);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10f);
        t.setTypeface(Typeface.MONOSPACE);
        t.setLetterSpacing(0.12f);
        t.setGravity(Gravity.CENTER);
        t.setPadding(dp(7), dp(6), dp(7), dp(6));
        t.setClickable(true);
        t.setFocusable(false);
        t.setOnTouchListener((v, e) -> {
            if (e.getAction() == android.view.MotionEvent.ACTION_DOWN) v.setAlpha(0.5f);
            else if (e.getAction() == android.view.MotionEvent.ACTION_UP
                    || e.getAction() == android.view.MotionEvent.ACTION_CANCEL) v.setAlpha(1f);
            return false;
        });
        t.setOnClickListener(v -> {
            v.performHapticFeedback(android.view.HapticFeedbackConstants.KEYBOARD_TAP);
            action.run();
        });
        return t;
    }

    private void addKey(String label, int color) {
        TextView k = new TextView(this);
        k.setText(label);
        k.setTextColor(color);
        k.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        k.setTypeface(Typeface.MONOSPACE);
        k.setGravity(Gravity.CENTER);
        k.setPadding(dp(9), dp(5), dp(9), dp(5));
        k.setClickable(true);
        k.setFocusable(false);
        k.setOnClickListener(v -> onKey(label));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.setMargins(0, 0, dp(2), 0);
        keyBar.addView(k, lp);
    }

    private void onKey(String label) {
        switch (label) {
            case "^C":
                cancelCommand();
                break;
            case "SET":
                openSettings();
                break;
            case "AGENT":
                openAgent();
                break;
            case "TAB":
                insert("\t");
                break;
            case "↑":
                historyPrev();
                break;
            case "↓":
                historyNext();
                break;
            case "←":
                moveCursor(-1);
                break;
            case "→":
                moveCursor(1);
                break;
            case "HOME":
                input.setSelection(0);
                break;
            default:
                insert(label);
                break;
        }
    }

    private void insert(String s) {
        int start = Math.max(0, input.getSelectionStart());
        int end = Math.max(0, input.getSelectionEnd());
        input.getText().replace(Math.min(start, end), Math.max(start, end), s);
        input.setSelection(Math.min(start, end) + s.length());
    }

    private void moveCursor(int delta) {
        int pos = input.getSelectionEnd();
        int len = input.length();
        input.setSelection(Math.max(0, Math.min(len, pos + delta)));
    }

    @Override protected void onPause() {
        saveTerm();
        super.onPause();
    }

    private void saveTerm() {
        if (termSession == null || log == null) return;
        termSession.cwd = cwd;
        termSession.log = log.toString();
        termSession.history = new ArrayList<>(history);
        TermStore.save(this, termSession);
    }

    private void showTermSessions() {
        java.util.List<TermStore.Session> all = TermStore.list(this);
        String[] labels = new String[all.size()];
        for (int i = 0; i < all.size(); i++) {
            TermStore.Session s = all.get(i);
            labels[i] = (s.id.equals(termSession.id) ? "● " : "○ ") + s.title
                    + "  ·  " + s.cwd + "  ·  " + (s.log.length() / 1024) + "KB";
        }
        AlertDialog.Builder b = new AlertDialog.Builder(this)
                .setTitle("终端会话")
                .setItems(labels, (d, which) -> switchTermSession(all.get(which)))
                .setPositiveButton("新会话", (d, w) -> newTermSession())
                .setNegativeButton("关闭", null);
        b.setNeutralButton("删除当前", (d, w) -> confirmDeleteTerm());
        b.show();
    }

    private void switchTermSession(TermStore.Session s) {
        if (s == null || s.id.equals(termSession.id)) return;
        if (busy) { Toast.makeText(this, "先等待当前命令结束", Toast.LENGTH_SHORT).show(); return; }
        saveTerm();
        termSession = s;
        cwd = s.cwd == null ? "/root" : s.cwd;
        history.clear();
        if (s.history != null) history.addAll(s.history);
        histPos = history.size();
        log.clear();
        if (s.log != null) log.append(s.log);
        if (runner != null) runner.cwd = cwd;
        flushNow();
        prompt.setText(promptText());
        showPrompt(true);
    }

    private void newTermSession() {
        if (busy) { Toast.makeText(this, "先等待当前命令结束", Toast.LENGTH_SHORT).show(); return; }
        saveTerm();
        termSession = TermStore.create(this);
        cwd = "/workspace";
        history.clear();
        histPos = 0;
        log.clear();
        screen.setText("");
        if (runner != null) runner.cwd = cwd;
        prompt.setText(promptText());
        showPrompt(true);
        saveTerm();
    }

    private void confirmDeleteTerm() {
        new AlertDialog.Builder(this)
                .setTitle("删除当前终端会话？")
                .setMessage(termSession.title)
                .setNegativeButton("取消", null)
                .setPositiveButton("删除", (d, w) -> {
                    TermStore.Session next = TermStore.delete(this, termSession.id);
                    termSession = next;
                    cwd = next.cwd == null ? "/root" : next.cwd;
                    history.clear();
                    if (next.history != null) history.addAll(next.history);
                    log.clear();
                    if (next.log != null) log.append(next.log);
                    if (runner != null) runner.cwd = cwd;
                    flushNow();
                    prompt.setText(promptText());
                    showPrompt(true);
                }).show();
    }

    private void boot() {
        boolean first = !bs.isReady();
        String arch = System.getProperty("os.arch");
        appendLine(green("MoAgent 5.5.6"));
        appendLine(dim("terminal agent · Motoko LTS 1.0 · " + arch + " · proot"));
        appendLine(dim("vm: 输入 vm 启动真实 Linux 内核 · vm x86_64 切换目标"));
        appendLine("");
        if (first) appendLine(dim("moagent: starting rootfs"));
        worker.execute(() -> {
            try {
                bs.ensure(text -> {
                    if (first) ui.post(() -> bootStep(text));
                });
                ready = true;
                ui.post(() -> {
                    appendLine("");
                    SpannableStringBuilder ok = new SpannableStringBuilder();
                    ok.append(green("rootfs mounted"));
                    ok.append(dim("  ·  /"));
                    appendLine(ok);
                    appendLine("");
                    showPrompt(true);
                    ui.postDelayed(() -> focusInput(true), 400);
                });
            } catch (Exception e) {
                ui.post(() -> {
                    appendLine("");
                    appendLine(red("moagent: boot failed: " + e));
                    appendLine(dim("tap the screen to retry"));
                    retryOnTap = true;
                });
            }
        });
    }

    private void bootStep(String text) {
        if (text == null || text.length() == 0) return;
        long now = System.currentTimeMillis();
        if (text.startsWith("已解包")) {
            if (now - lastProgressAt < 2500) return;
            lastProgressAt = now;
        }
        if (text.equals(lastProgress)) return;
        lastProgress = text;
        appendLine(dim(":: " + text));
    }

    private void submit() {
        if (!ready) return;
        String cmd = input.getText().toString();
        if (cmd.trim().length() == 0) {
            input.setText("");
            return;
        }
        if (vmMode && vm != null && vm.isRunning()) {
            input.setText("");
            addHistory(cmd);
            if (cmd.trim().equals("exit") || cmd.trim().equals("logout")) {
                appendLine(dim("vm: shutting down"));
                vm.stop();
                vmMode = false;
                busy = false;
                prompt.setText(promptText());
                showPrompt(true);
                focusInput(true);
                return;
            }
            append(AnsiText.render(cmd));
            append("\n");
            autoScroll = true;
            scrollDown();
            vm.feed(cmd);
            append(promptText());
            return;
        }
        if (busy) {
            input.setText("");
            return;
        }

        input.setText("");
        addHistory(cmd);
        append(promptText());
        append(AnsiText.render(cmd));
        append("\n");
        autoScroll = true;
        scrollDown();

        String builtin = cmd.trim();
        if (builtin.equals("settings")) {
            openSettings();
            return;
        }
        if (builtin.equals("agent") || builtin.equals("ai")) {
            openAgent();
            return;
        }
        if (builtin.equals("sysinfo")) {
            openActivity(SystemInfoActivity.class);
            return;
        }
        if (builtin.equals("about")) {
            openActivity(AboutActivity.class);
            return;
        }
        if (builtin.equals("clear")) {
            log.clear();
            screen.setText("");
            return;
        }
        if (builtin.equals("vm") || builtin.startsWith("vm ")) {
            startVm(builtin);
            return;
        }

        if (cmd.trim().equals("exit") || cmd.trim().equals("logout")) {
            appendLine(dim("logout"));
            finish();
            return;
        }

        busy = true;
        canceled = false;
        showPrompt(false);
        worker.execute(() -> {
            int code = 0;
            try {
                code = runner.run(cmd, line -> ui.post(() -> appendLine(AnsiText.render(line))));
            } catch (Exception e) {
                if (!canceled) ui.post(() -> appendLine(red("moagent: " + e.getMessage())));
            } finally {
                final int exit = code;
                final String newCwd = runner.cwd;
                ui.post(() -> {
                    busy = false;
                    if (!canceled && exit != 0) {
                        appendLine(dim("moagent: exit " + exit));
                    }
                    cwd = newCwd;
                    prompt.setText(promptText());
                    saveTerm();
                    flushNow();
                    showPrompt(true);
                    autoScroll = true;
                    scrollDown();
                    focusInput(true);
                });
            }
        });
    }

    private void startVm(String command) {
        String target = "aarch64";
        String lower = command.toLowerCase(java.util.Locale.ROOT);
        if (lower.contains("x86") || lower.contains("x64")) target = "x86_64";
        if (lower.contains("arm") || lower.contains("aarch64")) target = "aarch64";
        if (vm == null) vm = new VmRunner(bs);
        if (vm.isRunning()) {
            appendLine(dim("vm: already running"));
            return;
        }
        vmMode = true;
        busy = true;
        showPrompt(false);
        appendLine(green("Motoko VM · " + target + " · QEMU TCG"));
        appendLine(dim("guest kernel + virtio-9p rootfs; /data is the app-private Motoko /data"));
        final String t = target;
        worker.execute(() -> {
            try {
                vm.start(t, new VmRunner.Output() {
                    @Override public void onLine(String line) {
                        ui.post(() -> appendLine(AnsiText.render(line)));
                    }
                    @Override public void onExit(int code) {
                        ui.post(() -> {
                            vmMode = false;
                            busy = false;
                            appendLine(dim("vm: guest exited " + code));
                            prompt.setText(promptText());
                            showPrompt(true);
                            focusInput(true);
                        });
                    }
                });
                ui.post(() -> {
                    prompt.setText(promptText());
                    showPrompt(true);
                    focusInput(true);
                });
            } catch (Exception e) {
                ui.post(() -> {
                    vmMode = false;
                    busy = false;
                    appendLine(red("vm: " + e.getMessage()));
                    prompt.setText(promptText());
                    showPrompt(true);
                    focusInput(true);
                });
            }
        });
    }

    private void openSettings() {
        openActivity(SettingsActivity.class);
    }

    private void openAgent() {
        openActivity(ChatActivity.class);
    }

    private void openActivity(Class<?> cls) {
        try {
            startActivity(new Intent(this, cls));
        } catch (Exception e) {
            appendLine(red("moagent: " + e.getMessage()));
        }
    }

    private void cancelCommand() {
        if (vmMode) {
            appendLine(red("^C"));
            if (vm != null) vm.stop();
            vmMode = false;
            busy = false;
            prompt.setText(promptText());
            showPrompt(true);
            focusInput(true);
            return;
        }
        if (!busy) {
            append(promptText());
            append(" ^C\n");
            input.setText("");
            showPrompt(true);
            return;
        }
        canceled = true;
        appendLine(red("^C"));
        runner.cancel();
    }

    private void showPrompt(boolean show) {
        inputRow.setVisibility(show ? View.VISIBLE : View.INVISIBLE);
        if (!show) input.setText("");
        input.setEnabled(true);
    }

    private void focusInput(boolean keyboard) {
        if (!ready) return;
        input.requestFocus();
        if (keyboard) {
            InputMethodManager imm = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
            if (imm != null) imm.showSoftInput(input, InputMethodManager.SHOW_IMPLICIT);
            keyScroll.setVisibility(View.VISIBLE);
        }
        input.setSelection(input.length());
    }

    private CharSequence promptText() {
        if (vmMode) {
            SpannableStringBuilder v = new SpannableStringBuilder();
            v.append("motoko-vm", new ForegroundColorSpan(GREEN), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            v.append(" # ", new ForegroundColorSpan(TEXT), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            return v;
        }
        SpannableStringBuilder b = new SpannableStringBuilder();
        b.append("motoko", new ForegroundColorSpan(GREEN), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        b.append("@", new ForegroundColorSpan(DIM), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        b.append("moagent", new ForegroundColorSpan(GREEN), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        b.append(":", new ForegroundColorSpan(DIM), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        String path = cwd == null ? "/root" : cwd;
        if (path.equals("/root")) path = "~";
        else if (path.startsWith("/root/")) path = "~" + path.substring(5);
        b.append(path, new ForegroundColorSpan(CYAN), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        b.append("$ ", new ForegroundColorSpan(TEXT), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        return b;
    }

    private CharSequence green(String s) {
        SpannableStringBuilder b = new SpannableStringBuilder(s);
        b.setSpan(new ForegroundColorSpan(GREEN), 0, b.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        b.setSpan(new StyleSpan(Typeface.BOLD), 0, b.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        return b;
    }

    private CharSequence dim(String s) {
        SpannableStringBuilder b = new SpannableStringBuilder(s);
        b.setSpan(new ForegroundColorSpan(DIM), 0, b.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        return b;
    }

    private CharSequence red(String s) {
        SpannableStringBuilder b = new SpannableStringBuilder(s);
        b.setSpan(new ForegroundColorSpan(RED), 0, b.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        return b;
    }

    private void append(CharSequence s) {
        log.append(s);
        if (log.length() > MAX_LOG) {
            log.delete(0, log.length() - KEEP_LOG);
        }
        if (!flushQueued) {
            flushQueued = true;
            ui.postDelayed(flushLog, 35);
        }
    }

    private void flushNow() {
        ui.removeCallbacks(flushLog);
        flushQueued = false;
        boolean stick = autoScroll;
        screen.setText(log, TextView.BufferType.SPANNABLE);
        screen.setTextIsSelectable(true);
        if (stick) scrollDown();
    }

    private void appendLine(CharSequence s) {
        append(s);
        append("\n");
    }

    private void scrollDown() {
        scroll.post(() -> {
            int bottom = Math.max(0, content.getHeight() - scroll.getHeight());
            scroll.scrollTo(0, bottom);
        });
        scroll.postDelayed(() -> {
            int bottom = Math.max(0, content.getHeight() - scroll.getHeight());
            if (autoScroll) scroll.scrollTo(0, bottom);
        }, 120);
    }

    private void loadHistory() {
        String raw = getSharedPreferences(PREF, MODE_PRIVATE).getString(PREF_HISTORY, "");
        history.clear();
        if (raw != null && raw.length() > 0) {
            for (String s : raw.split(String.valueOf(HIST_SEP))) {
                if (s.length() > 0) history.add(s);
            }
        }
        histPos = history.size();
    }

    private void addHistory(String cmd) {
        if (history.isEmpty() || !history.get(history.size() - 1).equals(cmd)) {
            history.add(cmd);
            while (history.size() > 100) history.remove(0);
            StringBuilder b = new StringBuilder();
            for (int i = 0; i < history.size(); i++) {
                if (i > 0) b.append(HIST_SEP);
                b.append(history.get(i));
            }
            getSharedPreferences(PREF, MODE_PRIVATE).edit().putString(PREF_HISTORY, b.toString()).apply();
        }
        histPos = history.size();
        draft = "";
    }

    private void historyPrev() {
        if (history.isEmpty() || histPos <= 0) return;
        if (histPos == history.size()) draft = input.getText().toString();
        histPos--;
        input.setText(history.get(histPos));
        input.setSelection(input.length());
    }

    private void historyNext() {
        if (history.isEmpty() || histPos >= history.size()) return;
        histPos++;
        if (histPos == history.size()) {
            input.setText(draft);
        } else {
            input.setText(history.get(histPos));
        }
        input.setSelection(input.length());
    }

    private int dp(int v) { return (int) (v * getResources().getDisplayMetrics().density); }

    @Override public void onBackPressed() {
        Rect r = new Rect();
        root.getWindowVisibleDisplayFrame(r);
        if (root.getRootView().getHeight() - r.bottom > dp(120)) {
            InputMethodManager imm = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
            if (imm != null) imm.hideSoftInputFromWindow(input.getWindowToken(), 0);
            return;
        }
        super.onBackPressed();
    }

    @Override public void onRequestPermissionsResult(int req, String[] perms, int[] res) {
        super.onRequestPermissionsResult(req, perms, res);
        // Storage permission only affects the /sdcard bind; boot continues either way.
    }

    @Override protected void onDestroy() {
        if (runner != null) runner.cancel();
        worker.shutdownNow();
        super.onDestroy();
    }
}
