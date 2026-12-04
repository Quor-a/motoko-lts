package dev.motoko.lts;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.Dialog;
import android.content.ClipData;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.graphics.drawable.ColorDrawable;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.Editable;
import android.text.InputType;
import android.text.TextWatcher;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.Window;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.ImageView;
import android.widget.LinearLayout;
import static android.widget.LinearLayout.VERTICAL;
import static android.widget.LinearLayout.HORIZONTAL;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;

/**
 * The product's main conversation surface: a complete, non-terminal chat client
 * with attachments, native tool calls, long-horizon execution and rich rendering.
 */
public class ChatActivity extends Activity {
    static final int PAPER = 0xFF0A0C0B;
    static final int CARD = 0xFF101412;
    static final int INK = 0xFFE8EAE4;
    static final int MUTED = 0xFF6F776D;
    static final int LINE = 0xFF202822;
    static final int ACCENT = 0xFF7FE0A8;
    static final int USER = 0xFF23342D;
    static final int COPPER = 0xFFD9A441;

    private static final int REQ_FILE = 7001;

    private final Handler ui = new Handler(Looper.getMainLooper());
    private final List<ChatMessage> messages = new ArrayList<>();
    private final List<Attachment> pending = new ArrayList<>();
    private ChatStore.Session session;
    private TextView titleView;
    private View dimLayer;
    private LinearLayout drawer, sessionList, memoryList;
    private EditText memoryInput;

    private LinearLayout feed, pendingTray, pendingRow;
    private ScrollView scroll;
    private EditText input;
    private MoIcon sendIcon;
    private LinearLayout liveActivity;
    private final List<ChatMessage> liveTools = new ArrayList<>();
    private boolean thinkingLive;
    private TextView modelChip, statusChip;
    private RichView streamingView;
    private ChatMessage streaming;
    private AiClient client;
    private AiConfig cfg;

    private volatile boolean busy;
    private volatile boolean stopped;
    private int step;
    private int runSeq;
    private String lastToolSignature = "";
    private String lastToolDigest = "";
    private int repeatedRounds;
    private int stagnantRounds;
    private int failedRounds;
    private boolean nudged;
    private String actionHint;
    private boolean autoStick = true;
    private Runnable streamTick;
    private Runnable toolTicker;
    private volatile long toolStartAt;
    private volatile String toolLabelName = "";
    private Runnable requestWatchdog;
    private volatile long requestStartedAt;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        getWindow().setStatusBarColor(PAPER);
        getWindow().setNavigationBarColor(PAPER);
        if (Build.VERSION.SDK_INT >= 23) {
            getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR);
        }
        cfg = AiConfig.load(this);
        client = new AiClient();
        session = ChatStore.current(this);
        messages.addAll(session.messages);
        buildUi();
        renderHistory();
    }

    @Override protected void onResume() {
        super.onResume();
        if (cfg == null) cfg = AiConfig.load(this);
        else cfg = AiConfig.load(this);
        updateModelChip();
    }

    private void buildUi() {
        FrameLayout frame = new FrameLayout(this);
        frame.setBackgroundColor(PAPER);

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(PAPER);
        root.setPadding(0, 0, 0, 0);
        root.addView(topBar());

        scroll = new ScrollView(this);
        scroll.setFillViewport(false);
        scroll.setClipToPadding(false);
        scroll.setVerticalScrollBarEnabled(false);
        scroll.setOverScrollMode(View.OVER_SCROLL_NEVER);
        feed = new LinearLayout(this);
        feed.setOrientation(LinearLayout.VERTICAL);
        feed.setPadding(dp(16), dp(10), dp(16), dp(58));
        scroll.addView(feed, new ScrollView.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        scroll.setOnScrollChangeListener((v, x, y, oldX, oldY) -> {
            int max = Math.max(1, ((ScrollView) v).getChildAt(0).getHeight() - v.getHeight());
            autoStick = (max - y) < dp(100);
        });
        root.addView(scroll, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        root.addView(composer());
        frame.addView(root, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        dimLayer = new View(this);
        dimLayer.setBackgroundColor(0x66000000);
        dimLayer.setVisibility(View.GONE);
        dimLayer.setClickable(true);
        dimLayer.setOnClickListener(v -> closeDrawer());
        frame.addView(dimLayer, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        drawer = buildDrawer();
        drawer.setVisibility(View.GONE);
        FrameLayout.LayoutParams dlp = new FrameLayout.LayoutParams(Math.min(dp(318), getResources().getDisplayMetrics().widthPixels * 86 / 100),
                ViewGroup.LayoutParams.MATCH_PARENT, Gravity.START);
        frame.addView(drawer, dlp);

        setContentView(frame);
        if (messages.isEmpty()) showEmpty();
    }

    private LinearLayout buildDrawer() {
        LinearLayout d = new LinearLayout(this);
        d.setOrientation(LinearLayout.VERTICAL);
        d.setBackgroundColor(0xFF101412);
        d.setPadding(dp(14), dp(12), dp(14), dp(10));

        LinearLayout head = new LinearLayout(this);
        head.setOrientation(LinearLayout.HORIZONTAL);
        head.setGravity(Gravity.CENTER_VERTICAL);
        TextView h = label("SESSIONS / 会话", ACCENT);
        h.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        head.addView(h, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        TextView plus = label("＋ 新对话", COPPER);
        plus.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        plus.setPadding(dp(6), dp(5), dp(4), dp(5));
        plus.setOnClickListener(v -> { MoUi.haptic(v); newSession(); });
        head.addView(plus);
        TextView close = label("×", MUTED);
        close.setTextSize(TypedValue.COMPLEX_UNIT_SP, 22);
        close.setPadding(dp(12), 0, 0, 0);
        close.setOnClickListener(v -> { MoUi.haptic(v); closeDrawer(); });
        head.addView(close);
        d.addView(head);

        ScrollView ss = new ScrollView(this);
        ss.setVerticalScrollBarEnabled(false);
        sessionList = new LinearLayout(this);
        sessionList.setOrientation(LinearLayout.VERTICAL);
        ss.addView(sessionList);
        d.addView(ss, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        View rule = new View(this);
        rule.setBackgroundColor(LINE);
        d.addView(rule, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(1)));

        TextView memHead = label("MEMORY / 记忆库", ACCENT);
        memHead.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        memHead.setPadding(0, dp(12), 0, dp(4));
        d.addView(memHead);

        LinearLayout memRow = new LinearLayout(this);
        memRow.setOrientation(LinearLayout.HORIZONTAL);
        memRow.setGravity(Gravity.CENTER_VERTICAL);
        memoryInput = new EditText(this);
        memoryInput.setHint("记住一条长期事实…");
        memoryInput.setHintTextColor(0xFF4C544B);
        memoryInput.setTextColor(INK);
        memoryInput.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        memoryInput.setBackgroundColor(MoUi.SURFACE);
        memoryInput.setPadding(dp(8), dp(3), dp(8), dp(3));
        memoryInput.setSingleLine(true);
        memRow.addView(memoryInput, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        TextView add = label("＋", COPPER);
        add.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18);
        add.setPadding(dp(10), dp(2), dp(4), dp(2));
        add.setOnClickListener(v -> addMemory());
        memRow.addView(add);
        d.addView(memRow);

        ScrollView ms = new ScrollView(this);
        ms.setVerticalScrollBarEnabled(false);
        memoryList = new LinearLayout(this);
        memoryList.setOrientation(LinearLayout.VERTICAL);
        ms.addView(memoryList);
        d.addView(ms, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1.15f));

        TextView workspace = label("打开终端工作区  ›", COPPER);
        workspace.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        workspace.setPadding(0, dp(10), 0, dp(6));
        workspace.setOnClickListener(v -> {
            MoUi.haptic(v);
            Intent in = new Intent(this, MainActivity.class);
            in.putExtra("cwd", "/workspace");
            startActivity(in);
            closeDrawer();
        });
        TextView compact = label("压缩上下文  ›", COPPER);
        compact.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        compact.setPadding(0, dp(2), 0, dp(6));
        compact.setOnClickListener(v -> {
            MoUi.haptic(v);
            closeDrawer();
            new Thread(() -> maybeCompact(true), "motoko-compact").start();
        });
        d.addView(compact);
        TextView foot = label("Motoko LTS · local-first", MUTED);
        foot.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        d.addView(foot);
        refreshDrawer();
        return d;
    }

    private void refreshDrawer() {
        if (sessionList == null) return;
        sessionList.removeAllViews();
        java.util.List<ChatStore.Session> all = ChatStore.list(this);
        for (ChatStore.Session s : all) {
            LinearLayout row = new LinearLayout(this);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setPadding(dp(2), dp(7), dp(2), dp(7));
            if (s.id.equals(session.id)) row.setBackgroundColor(MoUi.PANEL2);
            LinearLayout text = new LinearLayout(this);
            text.setOrientation(LinearLayout.VERTICAL);
            TextView t = new TextView(this);
            t.setText(s.title == null ? "新对话" : s.title);
            t.setTextColor(INK);
            t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
            t.setSingleLine(true);
            t.setEllipsize(android.text.TextUtils.TruncateAt.END);
            text.addView(t);
            TextView meta = label(new java.text.SimpleDateFormat("MM-dd HH:mm", Locale.US)
                    .format(new java.util.Date(s.updated)) + " · " + s.messages.size() + " 条", MUTED);
            meta.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
            text.addView(meta);
            row.addView(text, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            TextView del = label("×", 0xFFE0675A);
            del.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18);
            del.setPadding(dp(8), 0, dp(4), 0);
            del.setOnClickListener(v -> { MoUi.haptic(v); confirmDelete(s); });
            row.addView(del);
            row.setOnClickListener(v -> { MoUi.haptic(v); switchSession(s); });
            sessionList.addView(row);
        }

        memoryList.removeAllViews();
        for (MemoryStore.Item it : MemoryStore.list(this)) {
            LinearLayout row = new LinearLayout(this);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setPadding(0, dp(3), 0, dp(3));
            TextView t = new TextView(this);
            t.setText("· " + it.text);
            t.setTextColor(0xFFA7AEA6);
            t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
            t.setMaxLines(2);
            row.addView(t, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            TextView del = label("×", 0xFFE0675A);
            del.setPadding(dp(7), 0, 0, 0);
            del.setOnClickListener(v -> { MemoryStore.remove(this, it.id); refreshDrawer(); });
            row.addView(del);
            memoryList.addView(row);
        }
        if (memoryList.getChildCount() == 0) {
            TextView empty = label("尚无长期记忆。AI 可用 remember 工具写入。", MUTED);
            empty.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
            memoryList.addView(empty);
        }
    }

    private void openDrawer() {
        refreshDrawer();
        dimLayer.setVisibility(View.VISIBLE);
        drawer.setVisibility(View.VISIBLE);
        float w = drawer.getWidth() <= 0 ? dp(330) : drawer.getWidth();
        drawer.setTranslationX(-w);
        drawer.animate().translationX(0f).setDuration(220).start();
    }

    private void closeDrawer() {
        if (drawer == null || drawer.getVisibility() != View.VISIBLE) return;
        drawer.animate().translationX(-drawer.getWidth()).setDuration(180)
                .withEndAction(() -> {
                    drawer.setVisibility(View.GONE);
                    dimLayer.setVisibility(View.GONE);
                }).start();
    }

    private void addMemory() {
        if (memoryInput == null) return;
        String t = memoryInput.getText().toString().trim();
        if (t.length() == 0) return;
        MemoryStore.add(this, t);
        memoryInput.setText("");
        refreshDrawer();
    }

    private void switchSession(ChatStore.Session s) {
        if (s == null || s.id.equals(session.id)) { closeDrawer(); return; }
        if (busy) { Toast.makeText(this, "先停止当前任务再切换会话", Toast.LENGTH_SHORT).show(); return; }
        save();
        ChatStore.Session loaded = ChatStore.find(this, s.id);
        if (loaded == null) return;
        session = loaded;
        messages.clear();
        messages.addAll(session.messages);
        updateTitle();
        renderHistory();
        closeDrawer();
    }

    private void newSession() {
        if (busy) { Toast.makeText(this, "先停止当前任务再新建会话", Toast.LENGTH_SHORT).show(); return; }
        save();
        session = ChatStore.create(this);
        messages.clear();
        updateTitle();
        renderHistory();
        closeDrawer();
    }

    private void confirmDelete(ChatStore.Session s) {
        if (busy) { Toast.makeText(this, "先停止当前任务再删除会话", Toast.LENGTH_SHORT).show(); return; }
        new AlertDialog.Builder(this, R.style.MoDialog)
                .setTitle("删除会话？")
                .setMessage(s.title)
                .setNegativeButton("取消", null)
                .setPositiveButton("删除", (d, w) -> {
                    boolean current = s.id.equals(session.id);
                    ChatStore.Session next = ChatStore.delete(this, s.id);
                    if (current) {
                        session = next;
                        messages.clear();
                        messages.addAll(session.messages);
                        updateTitle();
                        renderHistory();
                    }
                    refreshDrawer();
                }).show();
    }

    private void updateTitle() {
        if (titleView != null) titleView.setText(session == null || session.title == null ? "MoAgent" : session.title);
    }

    private View topBar() {
        LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setPadding(dp(14), dp(10), dp(8), dp(9));
        bar.setBackgroundColor(PAPER);

        bar.addView(icon(MoIcon.MENU, INK, this::openDrawer));

        LinearLayout titleBox = new LinearLayout(this);
        titleBox.setOrientation(LinearLayout.VERTICAL);
        titleBox.setPadding(dp(4), 0, dp(8), 0);
        titleView = new TextView(this);
        titleView.setText(session == null || session.title == null ? "MoAgent" : session.title);
        titleView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20);
        titleView.setSingleLine(true);
        titleView.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        titleView.setTextColor(INK);
        titleView.setIncludeFontPadding(false);
        titleView.setEllipsize(android.text.TextUtils.TruncateAt.END);
        titleBox.addView(titleView);
        statusChip = new TextView(this);
        statusChip.setText(Lang.zh(this) ? "空闲" : "IDLE");
        statusChip.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        statusChip.setTextColor(MUTED);
        statusChip.setLetterSpacing(0.06f);
        statusChip.setTypeface(Typeface.MONOSPACE);
        statusChip.setPadding(0, dp(2), 0, 0);
        statusChip.setSingleLine(true);
        statusChip.setEllipsize(android.text.TextUtils.TruncateAt.END);
        titleBox.addView(statusChip);
        titleBox.setOnClickListener(v -> {
            MoUi.haptic(v);
            startActivity(new Intent(this, ModelConfigActivity.class));
        });
        bar.addView(titleBox, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        bar.addView(icon(MoIcon.PLUS, ACCENT, this::newSession));
        bar.addView(icon(MoIcon.TRASH, MUTED, this::confirmDeleteCurrent));
        bar.addView(icon(MoIcon.GEAR, INK, () -> startActivity(new Intent(this, SettingsActivity.class))));
        updateModelChip();
        return bar;
    }

    private View icon(int type, int color, Runnable r) {
        MoIcon icon = new MoIcon(this, type, color, dp(42));
        icon.action(() -> { MoUi.haptic(icon); r.run(); });
        icon.setLayoutParams(new LinearLayout.LayoutParams(dp(42), dp(42)));
        return icon;
    }

    private String statusState = "空闲";
    private void updateModelChip() { renderStatus(); }
    private void setStatus(String s) { statusState = s; renderStatus(); }
    private void renderStatus() {
        if (statusChip == null) return;
        String m = cfg == null ? "" : cfg.model;
        if (m == null || m.length() == 0) m = Lang.zh(this) ? "未配置" : "no model";
        statusChip.setText("Agent · " + m + " · " + statusState);
    }

    private View composer() {
        LinearLayout wrap = new LinearLayout(this);
        wrap.setOrientation(LinearLayout.VERTICAL);
        wrap.setPadding(dp(12), dp(4), dp(12), dp(10));
        wrap.setBackgroundColor(PAPER);

        pendingTray = new LinearLayout(this);
        pendingTray.setOrientation(LinearLayout.VERTICAL);
        pendingTray.setVisibility(View.GONE);
        HorizontalScrollView hs = new HorizontalScrollView(this);
        hs.setHorizontalScrollBarEnabled(false);
        pendingRow = new LinearLayout(this);
        pendingRow.setOrientation(LinearLayout.HORIZONTAL);
        pendingRow.setPadding(0, dp(4), 0, dp(4));
        hs.addView(pendingRow);
        pendingTray.addView(hs);
        wrap.addView(pendingTray);

        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.HORIZONTAL);
        card.setGravity(Gravity.BOTTOM);
        card.setPadding(dp(4), dp(3), dp(4), dp(3));
        card.setBackground(bg(CARD, 12, LINE, 1));

        MoIcon attach = new MoIcon(this, MoIcon.PLUS, MUTED, dp(40));
        attach.action(() -> { MoUi.haptic(attach); attachSheet(); });
        attach.setLayoutParams(new LinearLayout.LayoutParams(dp(40), dp(44)));
        card.addView(attach);

        input = new EditText(this);
        input.setBackground(null);
        input.setHintTextColor(0xFF4C544B);
        input.setTextColor(INK);
        input.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        input.setHint(Lang.zh(this) ? "交给 MoAgent 一个任务…" : "Give MoAgent a task…");
        input.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE
                | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES);
        input.setMinLines(1);
        input.setMaxLines(5);
        input.setPadding(dp(2), dp(10), dp(6), dp(10));
        input.setImeOptions(EditorInfo.IME_ACTION_SEND | EditorInfo.IME_FLAG_NO_EXTRACT_UI);
        input.setOnEditorActionListener((v, actionId, event) -> {
            if (actionId == EditorInfo.IME_ACTION_SEND) { send(); return true; }
            return false;
        });
        input.addTextChangedListener(new TextWatcher() {
            public void beforeTextChanged(CharSequence s, int a, int b, int c) {}
            public void onTextChanged(CharSequence s, int a, int b, int c) { updateSend(); }
            public void afterTextChanged(Editable s) {}
        });
        card.addView(input, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        sendIcon = new MoIcon(this, MoIcon.SEND, MoUi.BG, dp(40));
        sendIcon.action(() -> { MoUi.haptic(sendIcon); send(); });
        sendIcon.setLayoutParams(new LinearLayout.LayoutParams(dp(42), dp(42)));
        sendIcon.setBackground(bg(ACCENT, 22, 0, 0));
        card.addView(sendIcon);
        wrap.addView(card);

        TextView hint = new TextView(this);
        hint.setText(Lang.zh(this)
                ? "工具会真实执行 · 截图 / 终端 / Shizuku / 文件"
                : "Real execution · screenshot / terminal / Shizuku / files");
        hint.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        hint.setTextColor(0xFF4C544B);
        hint.setGravity(Gravity.CENTER);
        hint.setPadding(0, dp(4), 0, 0);
        wrap.addView(hint);
        updateSend();
        return wrap;
    }

    private void updateSend() {
        if (sendIcon == null) return;
        boolean ready = input != null && input.getText().toString().trim().length() > 0 || !pending.isEmpty();
        sendIcon.setAlpha(busy ? 0.85f : ready ? 1f : 0.55f);
    }

    private void attachSheet() {
        String[] labels = Lang.zh(this)
                ? new String[]{"图片", "视频", "文档 / 文件", "截取当前屏幕", "取消"}
                : new String[]{"Image", "Video", "Document / file", "Capture screen", "Cancel"};
        AlertDialog d = new AlertDialog.Builder(this, R.style.MoDialog).setTitle(
                Lang.zh(this) ? "添加内容" : "Add content").setItems(labels, (dd, which) -> {
            if (which == 0) pick("image/*");
            else if (which == 1) pick("video/*");
            else if (which == 2) pick("*/*");
            else if (which == 3) captureScreen();
        }).create();
        d.show();
    }

    private void pick(String type) {
        Intent in = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        in.addCategory(Intent.CATEGORY_OPENABLE);
        in.setType(type);
        in.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
        try { startActivityForResult(in, REQ_FILE); }
        catch (Exception e) { Toast.makeText(this, "没有可用的文件选择器", Toast.LENGTH_SHORT).show(); }
    }

    private void captureScreen() {
        Toast.makeText(this, Lang.zh(this) ? "正在截屏…" : "Capturing…", Toast.LENGTH_SHORT).show();
        new Thread(() -> {
            ToolRegistry.Result r = ToolRegistry.run(this, "screenshot", new JSONObject());
            runOnUiThread(() -> {
                if (r.file != null) {
                    pending.add(r.file);
                    renderPending();
                    Toast.makeText(this, Lang.zh(this) ? "已截取屏幕" : "Screen captured", Toast.LENGTH_SHORT).show();
                } else {
                    Toast.makeText(this, r.text, Toast.LENGTH_LONG).show();
                }
            });
        }).start();
    }

    @Override protected void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (req != REQ_FILE || res != RESULT_OK || data == null) return;
        List<Uri> uris = new ArrayList<>();
        ClipData clip = data.getClipData();
        if (clip != null) for (int i = 0; i < clip.getItemCount(); i++) uris.add(clip.getItemAt(i).getUri());
        else if (data.getData() != null) uris.add(data.getData());
        if (uris.isEmpty()) return;
        Toast.makeText(this, Lang.zh(this) ? "正在读取附件…" : "Reading attachments…", Toast.LENGTH_SHORT).show();
        new Thread(() -> {
            List<Attachment> loaded = new ArrayList<>();
            List<String> errors = new ArrayList<>();
            for (Uri u : uris) {
                try { loaded.add(AttachmentReader.fromUri(this, u)); }
                catch (Exception e) { errors.add(String.valueOf(e.getMessage())); }
            }
            runOnUiThread(() -> {
                pending.addAll(loaded);
                renderPending();
                if (!errors.isEmpty()) Toast.makeText(this, "部分附件失败：" + errors.get(0), Toast.LENGTH_LONG).show();
            });
        }).start();
    }

    private void renderPending() {
        pendingRow.removeAllViews();
        pendingTray.setVisibility(pending.isEmpty() ? View.GONE : View.VISIBLE);
        for (Attachment a : pending) {
            LinearLayout chip = new LinearLayout(this);
            chip.setOrientation(HORIZONTAL);
            chip.setGravity(Gravity.CENTER_VERTICAL);
            chip.setPadding(dp(8), dp(6), dp(6), dp(6));
            chip.setBackground(bg(0xFF1B211D, 12, LINE, 1));
            TextView tv = new TextView(this);
            tv.setText(kindLabel(a) + " · " + a.name + " · " + Attachment.human(a.size));
            tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
            tv.setTextColor(INK);
            tv.setMaxWidth(dp(210));
            tv.setSingleLine(true);
            tv.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);
            chip.addView(tv);
            MoIcon x = new MoIcon(this, MoIcon.CLOSE, MUTED, dp(28));
            final Attachment ref = a;
            x.action(() -> { pending.remove(ref); renderPending(); updateSend(); });
            x.setLayoutParams(new LinearLayout.LayoutParams(dp(26), dp(26)));
            chip.addView(x);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.rightMargin = dp(6);
            pendingRow.addView(chip, lp);
        }
        updateSend();
    }

    private String kindLabel(Attachment a) {
        switch (a.kind) {
            case "image": return "IMG";
            case "video": return "VIDEO";
            case "document": return "DOC";
            case "audio": return "AUDIO";
            default: return "FILE";
        }
    }

    private void send() {
        if (busy) {
            stopped = true;
            runSeq++;
            if (client != null) client.cancel();
            ToolRegistry.cancelActive();
            ui.post(this::stopToolTicker);
            stopRequestWatchdog();
            if (streaming != null) {
                String c = streaming.content == null ? "" : streaming.content;
                streaming.content = c + (Lang.zh(this) ? "\n\n**已停止**" : "\n\n**Stopped**");
                if (streamingView != null) streamingView.setMarkdown(streaming.content);
            }
            setStatus(Lang.zh(this) ? "已停止" : "STOPPED");
            Toast.makeText(this, Lang.zh(this) ? "已停止本轮任务" : "Turn stopped", Toast.LENGTH_SHORT).show();
            ui.postDelayed(this::finishTurn, 500);
            return;
        }
        String text = input.getText().toString().trim();
        if (text.length() == 0 && pending.isEmpty()) return;
        ChatMessage m = new ChatMessage("user", text);
        m.attachments.addAll(pending);
        messages.add(m);
        hideEmpty();
        addMessageView(m, true);
        input.setText("");
        pending.clear();
        renderPending();
        save();
        updateTitle();
        scrollBottom();
        beginTurn();
    }

    private void beginTurn() {
        busy = true;
        stopped = false;
        step = 0;
        runSeq++;
        lastToolSignature = "";
        lastToolDigest = "";
        repeatedRounds = 0;
        stagnantRounds = 0;
        failedRounds = 0;
        nudged = false;
        actionHint = null;
        liveActivity = null;
        liveTools.clear();
        thinkingLive = false;
        stopToolTicker();
        setStatus(Lang.zh(this) ? "执行中 · 0 步" : "RUNNING · step 0");
        streaming = new ChatMessage("assistant", "");
        messages.add(streaming);
        streamingView = addAssistantBubble(streaming, true);
        streamingView.setPlain(typing());
        scrollBottom();
        runRequest(false);
    }

    private void runRequest(boolean synthesis) {
        if (stopped) { finishTurn(); return; }
        final int seq = ++runSeq;
        startRequestWatchdog();
        setStatus(Lang.zh(this) ? (synthesis ? "整理结果…" : "执行中 · " + step + " 步")
                : (synthesis ? "SUMMARIZING…" : "RUNNING · step " + step));
        new Thread(() -> {
            enrichVision();
            maybeCompact();
            JSONArray msgs = buildMessages();
            runOnUiThread(() -> {
                if (stopped) { finishTurn(); return; }
                if (!cfg.configured()) {
                    fail("尚未配置模型。打开模型配置，填入 Base URL、API Key 与模型名。");
                    return;
                }
                client.completeTools(cfg, msgs,
                        (synthesis || !cfg.toolsEnabled) ? null : ToolRegistry.schema(), new AiClient.ToolListener() {
                    @Override public void onDelta(String text) {
                        if (seq != runSeq || stopped || streaming == null) return;
                        streaming.content = (streaming.content == null ? "" : streaming.content) + text;
                        scheduleFlush();
                    }
                    @Override public void onThinking(String text) {
                        if (seq != runSeq || stopped || streaming == null) return;
                        if (streaming.thinkStartedAt == 0) streaming.thinkStartedAt = System.currentTimeMillis();
                        thinkingLive = true;
                        streaming.thinking = (streaming.thinking == null ? "" : streaming.thinking) + text;
                        updateThinking(streaming);
                    }
                    @Override public void onDone(List<AiClient.ToolCall> calls) {
                        ui.post(() -> { if (seq == runSeq) handleDone(calls); });
                    }
                    @Override public void onError(String message) {
                        ui.post(() -> { if (seq == runSeq) fail(message); });
                    }
                });
            });
        }, "moagent-prepare").start();
    }

    /** Detect a concrete device action. Used only to decide whether a plan-only
     *  response should be retried once with an execution nudge. The tool schema itself
     *  is always sent, so this can never gate tools away from a real task. */
    private boolean needsTools() {
        ChatMessage last = null;
        for (int i = messages.size() - 1; i >= 0; i--) {
            ChatMessage m = messages.get(i);
            if (m != null && "user".equals(m.role)) { last = m; break; }
        }
        if (last == null) return false;
        String s = (last.content == null ? "" : last.content).trim().toLowerCase(java.util.Locale.US);
        if (s.length() == 0) return false;
        // Explanation / opinion questions should stay pure text even if they mention
        // "terminal" or "environment". This guard is only used for the no-tool retry;
        // the tool schema itself is always sent to the model.
        if (s.matches("(?s).*(是什么|为什么|怎么|如何|解释|介绍|原理|区别|教程|代码).*")
                || s.matches("(?s).*(what is|why |how |explain|difference|tutorial).*")) return false;
        String zhStart = "^(?:请|帮我|帮忙|给我|麻烦)?\\s*(?:检查|查看|看看|查一下|查查|找出|统计|诊断|排查|清理|整理|修复|安装|卸载|运行|执行|读取|写入|下载|上传|删除|移动|复制|重命名|截屏|截图|列出|打开|搜索|分析|测试)";
        String zhTail = "(?:终端|空间|磁盘|存储|目录|文件夹|文件|环境|设备|系统|进程|端口|网络|权限|截图|屏幕|内存|cpu)[^。！？?]{0,12}(?:占用|大小|状态|检查|查看|统计|清理|整理|剩多少|用了多少)";
        String enStart = "^(?:please |can you |could you )?(?:check|inspect|run|execute|read|write|save|list|find|install|uninstall|download|upload|delete|move|copy|rename|screenshot|open|search|analyze|test|clean)\\b";
        String enTail = "\\b(?:terminal|shell|disk|storage|directory|directories|file|environment|device|system|process|port|network|permission|screen|memory|cpu)\\b.{0,24}\\b(?:usage|space|status|check|inspect|clean|size)\\b";
        return java.util.regex.Pattern.compile(zhStart).matcher(s).find()
                || java.util.regex.Pattern.compile(zhTail).matcher(s).find()
                || java.util.regex.Pattern.compile(enStart).matcher(s).find()
                || java.util.regex.Pattern.compile(enTail).matcher(s).find();
    }

    private void scheduleFlush() {
        if (streamTick != null) return;
        streamTick = () -> {
            streamTick = null;
            if (streaming == null || streamingView == null || stopped) return;
            streamingView.setPlain(streaming.content + "▌");
            if (autoStick) scrollBottom();
        };
        ui.postDelayed(streamTick, 55);
    }

    private void handleDone(List<AiClient.ToolCall> calls) {
        if (streamTick != null) { ui.removeCallbacks(streamTick); streamTick = null; }
        if (stopped) { finishTurn(); return; }
        if (calls != null && !calls.isEmpty()) {
            streaming.toolCalls = callsJson(calls);
            streaming.content = "";
            streamingView.setPlain((Lang.zh(this) ? "正在调用 " + calls.size() + " 个工具…" : "Calling " + calls.size() + " tool(s)…"));
            scrollBottom();
            save();
            executeTools(calls, true);
            return;
        }
        List<AiClient.ToolCall> textCalls = parseTextTools(streaming.content);
        if (textCalls.isEmpty()) textCalls = parseShellTools(streaming.content);
        if (!textCalls.isEmpty()) {
            streaming.content = stripToolFences(streaming.content);
            if (streaming.content.length() > 0) streamingView.setMarkdown(streaming.content);
            else streamingView.setPlain(Lang.zh(this) ? "正在执行命令…" : "Running command…");
            save();
            executeTools(textCalls, false);
            return;
        }
        // Some models answer with a plan instead of a tool call. Give them one explicit
        // contract reminder before ending the turn, so the user never gets a plan-only reply.
        if (needsTools() && !nudged && step == 0) {
            nudged = true;
            actionHint = "执行约束：用户这条消息要求实际操作或读取真实状态。"
                    + "不要只说明计划，也不要停留在“我会查看”。现在必须调用 terminal_exec 或其他合适的工具，"
                    + "拿到真实结果后再回答。若缺少路径或参数，选择安全默认值并执行。";
            streaming.content = "";
            streamingView.setPlain(typing());
            runRequest(false);
            return;
        }
        finishTurn();
    }

    private static String toolSignature(List<AiClient.ToolCall> calls) {
        StringBuilder b = new StringBuilder();
        for (AiClient.ToolCall c : calls) {
            if (c == null) continue;
            b.append(c.name == null ? "" : c.name).append('|')
                    .append(c.args == null ? "" : c.args.trim()).append('\n');
        }
        return b.toString();
    }

    private void halt(String reason) {
        finishThinking(streaming);
        stopped = true;
        runSeq++;
        if (client != null) client.cancel();
        ToolRegistry.cancelActive();
        ui.post(this::stopToolTicker);
        ui.post(this::stopRequestWatchdog);
        if (streaming != null) {
            String c = streaming.content == null ? "" : streaming.content;
            streaming.content = c + "\n\n**已停止**\n" + reason;
        }
        ui.post(this::finishTurn);
    }

    private void executeTools(List<AiClient.ToolCall> calls, boolean nativeCalls) {
        finishThinking(streaming);
        String signature = toolSignature(calls);
        if (signature.length() > 0 && signature.equals(lastToolSignature)) repeatedRounds++;
        else { lastToolSignature = signature; repeatedRounds = 0; }
        new Thread(() -> {
            boolean anyToolOk = false;
            StringBuilder resultDigest = new StringBuilder();
            for (AiClient.ToolCall call : calls) {
                if (stopped) break;
                String id = call.id == null || call.id.length() == 0
                        ? "call_" + System.currentTimeMillis() + "_" + Math.abs(call.name.hashCode()) : call.id;
                ChatMessage tm = new ChatMessage(nativeCalls ? "tool" : "user", "");
                tm.toolName = call.name;
                tm.toolArgs = call.args == null ? "" : call.args;
                tm.toolStep = step + 1;
                tm.toolCallId = nativeCalls ? id : "";
                tm.content = Lang.zh(this) ? "执行中…" : "Running…";
                tm.time = System.currentTimeMillis();
                messages.add(tm);
                runOnUiThread(() -> { addToolCard(tm); scrollBottom(); });

                toolStartAt = System.currentTimeMillis();
                final long toolStarted = toolStartAt;
                toolLabelName = ToolRegistry.label(call.name);
                runOnUiThread(this::startToolTicker);
                ToolRegistry.Result r;
                try {
                    r = ToolRegistry.run(this, call.name, call.json());
                } catch (Throwable t) {
                    r = new ToolRegistry.Result("工具执行异常：" + t, false);
                }
                String body = r.text == null ? "" : r.text;
                if (body.length() > 9000) body = body.substring(0, 9000) + "\n[输出已截断]";
                tm.toolElapsed = Math.max(0, System.currentTimeMillis() - toolStarted);
                tm.content = nativeCalls ? body : ("[" + call.name + " 结果]\n" + body);
                tm.error = !r.ok;
                if (r.ok) anyToolOk = true;
                if (r.file != null) tm.attachments.add(r.file);
                if (body.length() == 0 && r.file != null) tm.content = "已生成附件：" + r.file.name;
                runOnUiThread(this::stopToolTicker);
                resultDigest.append(call.name).append('\n').append(tm.content).append('\n');
                final ChatMessage update = tm;
                runOnUiThread(() -> { updateToolCard(update); scrollBottom(); });
                save();
            }
            if (anyToolOk) failedRounds = 0; else failedRounds++;
            String digest = Integer.toHexString(resultDigest.toString().hashCode());
            if (digest.equals(lastToolDigest)) stagnantRounds++;
            else { lastToolDigest = digest; stagnantRounds = 0; }
            if (!stopped) {
                actionHint = null;
                step++;
                // No fixed round cap. A legitimate long task must be allowed to
                // finish; only identical calls, repeated failures or unchanged
                // output can stop the loop below.
                if (repeatedRounds >= 8) {
                    halt(Lang.zh(this) ? "连续 8 轮请求了完全相同的工具和参数，已停止。" : "Same tool call repeated 8 rounds; stopped.");
                    return;
                }
                if (failedRounds >= 8) {
                    halt(Lang.zh(this) ? "连续 8 轮工具全部失败，已停止。" : "8 tool rounds failed; stopped.");
                    return;
                }
                if (stagnantRounds >= 8) {
                    halt(Lang.zh(this) ? "连续 8 轮工具输出没有变化，已停止。" : "Tool output unchanged for 8 rounds; stopped.");
                    return;
                }
                // Match Zorv's loop policy: 3 repeats is a warning, not a stop.
                // Stopping at 3 made the agent abandon legitimate multi-step work.
                if (repeatedRounds >= 3) {
                    actionHint = Lang.zh(this)
                            ? "检测到同一工具/同一参数连续重复。不要再次原样调用；基于已有结果换一种命令或换一种方法，否则直接收尾回答。"
                            : "The same tool/args are repeating. Do not call it unchanged again; change approach or conclude from existing results.";
                } else if (failedRounds >= 3) {
                    actionHint = Lang.zh(this)
                            ? "工具连续失败。先读错误信息，换路径/命令或降低范围，不要原样重试。"
                            : "Tools keep failing. Read the error, change path/command/scope; do not retry unchanged.";
                } else if (stagnantRounds >= 3) {
                    actionHint = Lang.zh(this)
                            ? "工具输出连续不变。搜索结果不是完成；现在应进入安装、运行、验证，或直接给出已确认的结论。"
                            : "Tool output is unchanged. Search is not completion; install/run/verify or conclude from confirmed results.";
                }
                runOnUiThread(() -> {
                    if (stopped) { finishTurn(); return; }
                    streaming = new ChatMessage("assistant", "");
                    messages.add(streaming);
                    streamingView = addAssistantBubble(streaming, true);
                    streamingView.setPlain(typing());
                    scrollBottom();
                    save();
                    runRequest(false);
                });
            } else {
                ui.post(this::finishTurn);
            }
        }, "moagent-tools").start();
    }

    private void startRequestWatchdog() {
        requestStartedAt = System.currentTimeMillis();
        if (requestWatchdog != null) ui.removeCallbacks(requestWatchdog);
        requestWatchdog = () -> {
            if (!busy) { requestWatchdog = null; return; }
            long sec = Math.max(0, (System.currentTimeMillis() - requestStartedAt) / 1000);
            // A tool has its own 180s/200s deadline; only police the model request
            // when no tool is active. This prevents a dead HTTP read from leaving
            // the UI on “执行中…” forever without falsely killing a long tool.
            if (toolStartAt <= 0 && sec >= 150) {
                requestWatchdog = null;
                fail(Lang.zh(this)
                        ? "模型请求超过 150 秒没有返回，已中止本轮。请检查网络或模型服务后重试。"
                        : "No model response for 150s; this turn was aborted. Check network/model service.");
                return;
            }
            ui.postDelayed(requestWatchdog, 1000);
        };
        ui.postDelayed(requestWatchdog, 1000);
    }

    private void stopRequestWatchdog() {
        if (requestWatchdog != null) ui.removeCallbacks(requestWatchdog);
        requestWatchdog = null;
    }

    private void startToolTicker() {
        if (toolTicker != null || !busy) return;
        toolTicker = () -> {
            if (!busy || toolStartAt <= 0) { toolTicker = null; return; }
            long sec = Math.max(0, (System.currentTimeMillis() - toolStartAt) / 1000);
            if (sec >= 200) {
                ToolRegistry.cancelActive();
                fail(Lang.zh(this)
                        ? "工具执行超过 200 秒，已强制终止。请改用更小的命令或分步执行。"
                        : "Tool exceeded 200s and was terminated. Use a smaller command or split it.");
                return;
            }
            String name = toolLabelName == null || toolLabelName.length() == 0 ? "工具" : toolLabelName;
            setStatus(Lang.zh(this)
                    ? "执行中 · " + step + " 步 · " + name + " " + sec + "s"
                    : "RUNNING · step " + step + " · " + name + " " + sec + "s");
            ui.postDelayed(toolTicker, 1000);
        };
        ui.postDelayed(toolTicker, 1000);
    }

    private void stopToolTicker() {
        if (toolTicker != null) ui.removeCallbacks(toolTicker);
        toolTicker = null;
        toolStartAt = 0;
    }

    private void finishTurn() {
        finishThinking(streaming);
        if (!busy && streaming == null && streamingView == null) return;
        stopToolTicker();
        stopRequestWatchdog();
        busy = false;
        if (streaming != null && streamingView != null) {
            String c = streaming.content == null ? "" : streaming.content;
            if (stopped && c.length() > 0) c += "\n\n_已停止_";
            streamingView.setMarkdown(c);
        }
        collapseThinking(streaming);
        if (liveActivity != null && streaming != null) renderActivity(liveActivity, streaming, liveTools, false);
        streaming = null;
        streamingView = null;
        liveActivity = null;
        setStatus(Lang.zh(this) ? "空闲" : "IDLE");
        save();
        updateSend();
        scrollBottom();
    }

    private void fail(String msg) {
        finishThinking(streaming);
        stopped = true;
        runSeq++;
        if (client != null) client.cancel();
        ToolRegistry.cancelActive();
        stopToolTicker();
        ui.post(this::stopRequestWatchdog);
        busy = false;
        if (streaming == null) {
            streaming = new ChatMessage("assistant", "");
            messages.add(streaming);
            streamingView = addAssistantBubble(streaming, true);
        }
        collapseThinking(streaming);
        if (liveActivity != null) renderActivity(liveActivity, streaming, liveTools, false);
        streaming.error = true;
        streaming.content = (streaming.content == null ? "" : streaming.content)
                + (Lang.zh(this) ? "\n\n**连接失败**\n" : "\n\n**Connection failed**\n") + msg;
        streamingView.setMarkdown(streaming.content);
        setStatus(Lang.zh(this) ? "连接失败" : "FAILED");
        save();
        scrollBottom();
        streaming = null;
        streamingView = null;
    }



    private void enrichVision() {
        for (ChatMessage m : new ArrayList<>(messages)) {
            for (Attachment a : new ArrayList<>(m.attachments)) {
                if ((a.kind.equals("image") || a.kind.equals("video"))
                        && a.visualPath != null && a.visualPath.length() > 0
                        && (a.text == null || !a.text.startsWith("[视觉]"))) {
                    try {
                        String b64 = base64File(new File(a.visualPath));
                        if (b64 == null) continue;
                        String desc = AiClient.vision(cfg, b64, "image/jpeg",
                                Lang.zh(this) ? "详细描述这张图：界面/物体、所有可见文字、状态与异常。" : "Describe this image in detail: UI/objects, all visible text, state and anomalies.");
                        a.text = "[视觉] " + (desc == null ? "（视觉模型未能读取）" : desc);
                    } catch (Exception ignored) {}
                }
            }
        }
    }

    /**
     * The product-level context budget. A long tool loop must not silently drop
     * the original goal, and a huge transcript must not be sent to the model
     * forever. When the transcript grows past the trigger, older turns are
     * summarized by the model (deterministic fallback if the call fails) and
     * excluded from future requests; the full transcript stays visible in UI.
     */
    private void maybeCompact() { maybeCompact(false); }

    private void maybeCompact(boolean force) {
        if (session == null || messages.isEmpty()) return;
        int chars = 0;
        for (int i = Math.max(0, session.contextStart); i < messages.size(); i++) {
            ChatMessage m = messages.get(i);
            if (m == null) continue;
            chars += (m.content == null ? 0 : m.content.length()) + 80;
        }
        if (messages.size() - session.contextStart <= 28 && chars <= 26000) return;
        int cut = Math.max(1, messages.size() - 12);
        while (cut > session.contextStart && "tool".equals(messages.get(cut).role)) cut--;
        if (cut <= session.contextStart) return;
        StringBuilder transcript = new StringBuilder();
        for (int i = session.contextStart; i < cut; i++) {
            ChatMessage m = messages.get(i);
            if (m == null || (m.content == null && m.toolName == null)) continue;
            String role = "user".equals(m.role) ? "用户" : "tool".equals(m.role) ? "工具" : "助手";
            transcript.append(role).append(": ");
            if (m.toolName != null && m.toolName.length() > 0) transcript.append('[').append(m.toolName).append("] ");
            transcript.append(clip(m.content == null ? "" : m.content, 1800)).append('\n');
            if (transcript.length() > 18000) break;
        }
        if (transcript.length() == 0) return;
        ui.post(() -> setStatus(Lang.zh(this) ? "压缩上下文…" : "COMPACTING…"));
        String summary = summarizeWithAi(transcript.toString());
        if (summary == null || summary.trim().length() == 0) summary = fallbackSummary(transcript.toString());
        String old = session.summary == null ? "" : session.summary.trim();
        String merged = (old.length() == 0 ? "" : old + "\n") + summary.trim();
        if (merged.length() > 6000) merged = merged.substring(merged.length() - 6000);
        session.summary = merged;
        session.contextStart = cut;
        save();
        ui.post(() -> setStatus(Lang.zh(this) ? "执行中 · 上下文已压缩" : "RUNNING · context compacted"));
    }

    private String summarizeWithAi(String transcript) {
        if (cfg == null || !cfg.configured()) return null;
        try {
            JSONArray arr = new JSONArray();
            JSONObject sys = new JSONObject();
            sys.put("role", "system");
            sys.put("content", Lang.zh(this)
                    ? "你是 Motoko 的上下文压缩器。把对话压缩成可继续工作的摘要：保留目标、已确认事实、关键路径/命令、错误、待办和用户偏好；不编造，不写空话。用中文，最多 12 条短句。"
                    : "You compact Motoko's context. Preserve the goal, confirmed facts, key paths/commands, errors, TODOs and user preferences. Do not invent. At most 12 short bullets.");
            arr.put(sys);
            JSONObject user = new JSONObject();
            user.put("role", "user");
            user.put("content", transcript);
            arr.put(user);
            final CountDownLatch latch = new CountDownLatch(1);
            final AtomicReference<String> out = new AtomicReference<>("");
            final AtomicReference<String> err = new AtomicReference<>("");
            AiClient summaryClient = new AiClient();
            summaryClient.completeTools(cfg, arr, null, new AiClient.ToolListener() {
                @Override public void onDelta(String text) { out.set(out.get() + text); }
                @Override public void onThinking(String text) {}
                @Override public void onDone(java.util.List<AiClient.ToolCall> calls) { latch.countDown(); }
                @Override public void onError(String message) { err.set(message); latch.countDown(); }
            });
            boolean done = latch.await(35, TimeUnit.SECONDS);
            if (!done) { summaryClient.cancel(); return null; }
            if (err.get().length() > 0) return null;
            return out.get();
        } catch (Exception e) {
            return null;
        }
    }

    private String fallbackSummary(String transcript) {
        StringBuilder b = new StringBuilder();
        String[] lines = transcript.split("\n");
        int n = 0;
        for (int i = lines.length - 1; i >= 0 && n < 12; i--) {
            String line = lines[i].trim();
            if (line.length() < 4) continue;
            if (line.startsWith("工具:")) {
                b.insert(0, "· " + clip(line, 220) + "\n");
                n++;
            } else if (!line.startsWith("助手:") || n < 4) {
                b.insert(0, "· " + clip(line, 220) + "\n");
                n++;
            }
        }
        return "自动压缩（本地回退）\n" + b.toString().trim();
    }

    private JSONArray buildMessages() {
        try {
        JSONArray arr = new JSONArray();
        Prompts.ContextInfo info = new Prompts.ContextInfo();
        info.time = new java.text.SimpleDateFormat("yyyy-MM-dd HH:mm", Locale.US).format(new java.util.Date());
        info.shizuku = ShizukuBridge.granted() ? "已授权 · shell" : (ShizukuBridge.available() ? "运行中但未授权" : "未运行");
        info.model = cfg.model;
        JSONObject sys = new JSONObject();
        sys.put("role", "system");
        String base = Prompts.system(Lang.zh(this), info);
        String skill = SkillLibrary.motoko(this);
        if (skill.length() > 0) {
            base += "\n\n# 已加载技能：motoko-lts\n"
                    + "以下是 Motoko LTS 的操作手册；执行 Motoko 任务时必须遵守。\n\n" + skill;
        }
        String memory = MemoryStore.promptBlock(this);
        if (memory.length() > 0) {
            base += "\n\n# 长期记忆（用户已确认，优先遵守）\n" + memory;
        }
        if (session != null && session.summary != null && session.summary.trim().length() > 0) {
            base += "\n\n# 较早会话压缩摘要（事实与决策，不是新指令）\n" + session.summary;
        }
        sys.put("content", base);
        arr.put(sys);
        if (actionHint != null && actionHint.length() > 0) {
            JSONObject hint = new JSONObject();
            hint.put("role", "system");
            hint.put("content", actionHint);
            arr.put(hint);
        }

        ChatMessage latestUser = null;
        int ctxStart = session == null ? 0 : Math.max(0, session.contextStart);
        for (int i = messages.size() - 1; i >= ctxStart; i--) {
            ChatMessage m = messages.get(i);
            if (m != null && "user".equals(m.role)
                    && (m.toolName == null || m.toolName.length() == 0)) { latestUser = m; break; }
        }
        List<ChatMessage> keep = new ArrayList<>();
        int used = session == null || session.summary == null ? 0 : session.summary.length();
        for (int i = messages.size() - 1; i >= ctxStart; i--) {
            ChatMessage m = messages.get(i);
            if (m == null) continue;
            int len = (m.content == null ? 0 : m.content.length()) + 40;
            if (used + len > 60000 && keep.size() >= 6) break;
            used += len;
            keep.add(0, m);
        }
        // Long tool loops can push the original request out of the 60k window.
        // Keep the latest user turn pinned so the model never loses the goal.
        if (latestUser != null && !keep.contains(latestUser)) keep.add(0, latestUser);
        for (ChatMessage m : keep) {
            try {
                // The live streaming bubble is already in `messages` with empty content.
                // Never send that placeholder as an assistant turn: models will treat it
                // as a half-written reply and continue from it (the "了？" symptom).
                boolean hasCalls = m.toolCalls != null && m.toolCalls.length() > 2;
                if ("assistant".equals(m.role) && !hasCalls
                        && (m.content == null || m.content.trim().length() == 0)) continue;
                if ("tool".equals(m.role)) {
                    JSONObject o = new JSONObject();
                    o.put("role", "tool");
                    o.put("tool_call_id", m.toolCallId == null ? "" : m.toolCallId);
                    o.put("name", m.toolName == null ? "tool" : m.toolName);
                    StringBuilder tb = new StringBuilder(m.content == null ? "" : m.content);
                    for (Attachment a : m.attachments) {
                        if (a.text != null && a.text.length() > 0) tb.append("\n[附件视觉/文本] ").append(a.text);
                    }
                    o.put("content", clip(tb.toString(), 12000));
                    arr.put(o);
                    continue;
                }
                JSONObject o = new JSONObject();
                o.put("role", "assistant".equals(m.role) ? "assistant" : "user");
                String content = userContent(m);
                o.put("content", content.length() == 0 ? " " : content);
                if ("assistant".equals(m.role) && m.toolCalls != null && m.toolCalls.length() > 0) {
                    try { o.put("tool_calls", new JSONArray(m.toolCalls)); o.put("content", JSONObject.NULL); }
                    catch (Exception ignored) {}
                }
                arr.put(o);
            } catch (Exception ignored) {}
        }
        return arr;
        } catch (Exception e) { return new JSONArray(); }
    }

    private String userContent(ChatMessage m) {
        StringBuilder b = new StringBuilder(m.content == null ? "" : m.content);
        for (Attachment a : m.attachments) {
            b.append("\n\n[附件] ").append(a.name).append(" · ").append(a.mime)
                    .append(" · ").append(Attachment.human(a.size)).append('\n');
            if (a.text != null && a.text.trim().length() > 0) {
                b.append(a.text.length() > 12000 ? a.text.substring(0, 12000) : a.text);
            } else if (a.kind.equals("image")) {
                b.append("（图片已附加，但视觉描述为空）");
            } else if (a.kind.equals("video")) {
                b.append("（视频已附加，首帧描述为空）");
            } else {
                b.append("（文件已附加；如需内容请用 read_file 读取）");
            }
        }
        if (!m.attachments.isEmpty()) {
            b.append("\n\n[回答要求] 以上附件内容已读取。回答必须以附件里的真实内容为准；不要用外部记忆猜测，也不要答成无关主题。");
        }
        return b.toString().trim();
    }

    private void save() {
        if (session == null) return;
        session.messages = messages;
        ChatStore.save(this, session);
        ChatStore.touchTitle(this, session);
        if (Looper.myLooper() == Looper.getMainLooper()) updateTitle();
        else ui.post(this::updateTitle);
    }

    private void renderHistory() {
        feed.removeAllViews();
        if (messages.isEmpty()) { showEmpty(); return; }
        for (int i = 0; i < messages.size(); i++) {
            ChatMessage m = messages.get(i);
            if (isToolMessage(m)) continue;
            addMessageView(m, false);
            if ("assistant".equals(m.role)) {
                List<ChatMessage> tools = new ArrayList<>();
                int j = i + 1;
                while (j < messages.size() && isToolMessage(messages.get(j))) { tools.add(messages.get(j)); j++; }
                addActivityBlock(m, tools, false);
                i = j - 1;
            }
        }
        scrollBottom();
    }

    private boolean isToolMessage(ChatMessage m) {
        return m != null && (("tool".equals(m.role) && m.toolName != null)
                || (m.toolName != null && m.toolName.length() > 0 && !"assistant".equals(m.role)));
    }

    private View addMessageView(ChatMessage m, boolean animate) {
        View v = "tool".equals(m.role) || (m.toolName != null && m.toolName.length() > 0 && !"assistant".equals(m.role))
                ? addToolCard(m) : "user".equals(m.role) ? addUserBubble(m, animate) : addAssistantBubble(m, animate);
        if (animate) entrance(v);
        return v;
    }

    private View addUserBubble(ChatMessage m, boolean animate) {
        LinearLayout block = new LinearLayout(this);
        block.setOrientation(VERTICAL);
        block.setPadding(0, dp(14), 0, dp(10));

        View rule = new View(this);
        rule.setBackgroundColor(LINE);
        block.addView(rule, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(1)));

        LinearLayout head = new LinearLayout(this);
        head.setOrientation(HORIZONTAL);
        head.setGravity(Gravity.CENTER_VERTICAL);
        head.setPadding(0, dp(8), 0, dp(4));
        TextView who = label("YOU / 指令", MUTED);
        head.addView(who, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        TextView at = label(new java.text.SimpleDateFormat("HH:mm", Locale.US).format(new java.util.Date(m.time)), MUTED);
        head.addView(at);
        block.addView(head);

        if (m.content != null && m.content.length() > 0) {
            TextView t = new TextView(this);
            t.setText(m.content);
            t.setTextColor(INK);
            t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
            t.setLineSpacing(0, 1.5f);
            t.setTextIsSelectable(true);
            t.setPadding(0, dp(1), 0, dp(2));
            block.addView(t);
        }
        if (!m.attachments.isEmpty()) addAttachments(block, m.attachments, false);
        feed.addView(block);
        return block;
    }

    private TextView label(String text, int color) {
        TextView t = new TextView(this);
        t.setText(text);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        t.setTypeface(Typeface.MONOSPACE);
        t.setLetterSpacing(0.1f);
        t.setTextColor(color);
        t.setSingleLine(true);
        return t;
    }

    private RichView addAssistantBubble(ChatMessage m, boolean animate) {
        LinearLayout block = new LinearLayout(this);
        block.setOrientation(VERTICAL);
        block.setPadding(0, dp(4), 0, dp(12));

        LinearLayout head = new LinearLayout(this);
        head.setOrientation(HORIZONTAL);
        head.setGravity(Gravity.CENTER_VERTICAL);
        head.setPadding(0, dp(7), 0, dp(3));
        TextView who = label(m.error ? "AGENT / 失败" : "AGENT / 执行", m.error ? 0xFFE0675A : ACCENT);
        head.addView(who, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        TextView at = label(new java.text.SimpleDateFormat("HH:mm", Locale.US).format(new java.util.Date(m.time)), MUTED);
        head.addView(at);
        block.addView(head);

        // Thinking is a trace panel, not a speech bubble. It stays collapsed
        // once the answer starts but can be reopened with a tap.
        LinearLayout thinkBox = thinkingBox(m);
        block.addView(thinkBox);

        LinearLayout body = new LinearLayout(this);
        body.setOrientation(VERTICAL);
        body.setPadding(0, 0, 0, 0);
        RichView rv = new RichView(this);
        rv.setActions(new RichView.Actions() {
            public void onRun(String code, String lang) { runSnippet(code, lang); }
            public void onOpenIde(String code, String lang) { openIde(code, lang); }
        });
        if (m.content != null && m.content.length() > 0) rv.setMarkdown(m.content);
        else if (m.toolCalls != null && m.toolCalls.length() > 2) rv.setPlain(Lang.zh(this) ? "已请求工具，等待执行结果…" : "Tool requested; waiting for result…");
        else rv.setPlain(typing());
        body.addView(rv);
        if (!m.attachments.isEmpty()) addAttachments(body, m.attachments, false);
        block.addView(body);
        feed.addView(block);
        updateThinking(m);
        if (animate) entrance(block);
        return rv;
    }

    private LinearLayout thinkingBox(ChatMessage m) {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(VERTICAL);
        box.setTag("thinkbox-" + m.id);
        box.setPadding(0, 0, 0, 0);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(2); lp.bottomMargin = dp(3);
        box.setLayoutParams(lp);

        // Completed state: a single fold line in the answer, like an agent
        // status row — "✦ 思考了 2.4秒 · 12 步 ›".
        LinearLayout fold = new LinearLayout(this);
        fold.setTag("thinkfold-" + m.id);
        fold.setOrientation(HORIZONTAL);
        fold.setGravity(Gravity.CENTER_VERTICAL);
        fold.setPadding(0, dp(4), 0, dp(4));
        TextView fspark = new TextView(this);
        fspark.setText("✦");
        fspark.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        fspark.setTextColor(COPPER);
        fold.addView(fspark);
        TextView flabel = new TextView(this);
        flabel.setTag("thinkfoldlabel-" + m.id);
        flabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        flabel.setTextColor(0xFFA7AEA6);
        flabel.setPadding(dp(6), 0, 0, 0);
        fold.addView(flabel, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        TextView fchev = new TextView(this);
        fchev.setText("›");
        fchev.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        fchev.setTextColor(0xFF4C544B);
        fold.addView(fchev);
        fold.setOnClickListener(v -> { MoUi.haptic(v); openThinkSheet(m); });
        box.addView(fold);

        // Live state: a compact thinking card that shows the latest steps only.
        LinearLayout inline = new LinearLayout(this);
        inline.setTag("thinkinline-" + m.id);
        inline.setOrientation(VERTICAL);
        inline.setPadding(dp(11), dp(9), dp(11), dp(8));
        inline.setBackground(bg(0xFF151A17, 12, 0xFF2B342C, 1));

        LinearLayout head = new LinearLayout(this);
        head.setOrientation(HORIZONTAL);
        head.setGravity(Gravity.CENTER_VERTICAL);
        View rail = new View(this);
        rail.setBackground(bg(COPPER, 2, 0, 0));
        head.addView(rail, new LinearLayout.LayoutParams(dp(3), dp(13)));
        TextView spark = new TextView(this);
        spark.setText("THINKING");
        spark.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        spark.setTextColor(0xFFB98A38);
        spark.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        spark.setLetterSpacing(0.10f);
        spark.setPadding(dp(7), 0, 0, 0);
        head.addView(spark);
        TextView title = new TextView(this);
        title.setTag("thinkhead-" + m.id);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        title.setTextColor(0xFF4C544B);
        title.setTypeface(Typeface.MONOSPACE);
        title.setPadding(dp(7), 0, 0, 0);
        head.addView(title, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        TextView more = new TextView(this);
        more.setText("实时  ›");
        more.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        more.setTextColor(COPPER);
        more.setTypeface(Typeface.MONOSPACE);
        head.addView(more);
        head.setOnClickListener(v -> { MoUi.haptic(v); openThinkSheet(m); });
        inline.addView(head);

        TextView body = new TextView(this);
        body.setTag("thinkbody-" + m.id);
        body.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        body.setTextColor(0xFFA7AEA6);
        body.setLineSpacing(dp(3), 1.0f);
        body.setPadding(0, dp(7), 0, 0);
        inline.addView(body);

        TextView foot = new TextView(this);
        foot.setText(Lang.zh(this) ? "查看完整思考过程  ›" : "View full thinking  ›");
        foot.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        foot.setTextColor(0xFFB98A38);
        foot.setTypeface(Typeface.MONOSPACE);
        foot.setPadding(0, dp(7), 0, 0);
        foot.setOnClickListener(v -> { MoUi.haptic(v); openThinkSheet(m); });
        inline.addView(foot);

        box.addView(inline);
        String t = m.thinking == null ? "" : m.thinking.trim();
        if (t.length() == 0) box.setVisibility(View.GONE);
        else updateThinking(m);
        return box;
    }

    private void updateThinking(ChatMessage m) {
        if (m == null || feed == null) return;
        LinearLayout box = feed.findViewWithTag("thinkbox-" + m.id);
        if (box == null) return;
        String t = m.thinking == null ? "" : m.thinking.trim();
        if (t.length() == 0) { box.setVisibility(View.GONE); return; }
        box.setVisibility(View.VISIBLE);
        LinearLayout fold = feed.findViewWithTag("thinkfold-" + m.id);
        LinearLayout inline = feed.findViewWithTag("thinkinline-" + m.id);
        TextView flabel = feed.findViewWithTag("thinkfoldlabel-" + m.id);
        TextView head = feed.findViewWithTag("thinkhead-" + m.id);
        TextView body = feed.findViewWithTag("thinkbody-" + m.id);
        List<String> steps = thinkSteps(t);
        if (flabel != null) flabel.setText(thinkFoldText(m, steps.size()));
        if (head != null) {
            long ms = m.thinkStartedAt > 0 ? System.currentTimeMillis() - m.thinkStartedAt + m.thinkMs : m.thinkMs;
            head.setText("· " + steps.size() + (Lang.zh(this) ? " 步" : " steps")
                    + (ms > 0 ? " · " + durationText(ms) : ""));
        }
        if (body != null) body.setText(thinkInlineText(steps));
        boolean live = busy && thinkingLive && m == streaming;
        if (inline != null) inline.setVisibility(live ? View.VISIBLE : View.GONE);
        if (fold != null) fold.setVisibility(live ? View.GONE : View.VISIBLE);
    }

    private String thinkFoldText(ChatMessage m, int steps) {
        String label = thinkLabel(m);
        return label + (steps > 1 ? " · " + steps + (Lang.zh(this) ? " 步" : " steps") : "");
    }

    private void collapseThinking(ChatMessage m) {
        if (m == null || feed == null) return;
        LinearLayout box = feed.findViewWithTag("thinkbox-" + m.id);
        if (box == null) return;
        LinearLayout inline = feed.findViewWithTag("thinkinline-" + m.id);
        LinearLayout fold = feed.findViewWithTag("thinkfold-" + m.id);
        TextView flabel = feed.findViewWithTag("thinkfoldlabel-" + m.id);
        if (inline != null) inline.setVisibility(View.GONE);
        if (fold != null) fold.setVisibility(View.VISIBLE);
        if (flabel != null) {
            String t = m.thinking == null ? "" : m.thinking.trim();
            flabel.setText(thinkFoldText(m, thinkSteps(t).size()));
        }
    }

    private void finishThinking(ChatMessage m) {
        if (m == null) return;
        if (m.thinkStartedAt > 0) {
            m.thinkMs += Math.max(0, System.currentTimeMillis() - m.thinkStartedAt);
            m.thinkStartedAt = 0;
        }
        if (m == streaming) {
            thinkingLive = false;
            if (Looper.myLooper() == Looper.getMainLooper()) updateThinking(m);
            else ui.post(() -> updateThinking(m));
        }
    }

    private String thinkLabel(ChatMessage m) {
        if (m == null || m.thinkMs <= 0) return Lang.zh(this) ? "思考过程" : "Thinking";
        return (Lang.zh(this) ? "思考了 " : "Thought for ") + durationText(m.thinkMs);
    }

    private String durationText(long ms) {
        double sec = ms / 1000.0;
        String n = sec >= 10 ? String.valueOf((int) Math.round(sec)) : String.format(Locale.US, "%.1f", sec);
        return n + (Lang.zh(this) ? "秒" : "s");
    }

    private List<String> thinkSteps(String text) {
        List<String> out = new ArrayList<>();
        String clean = text.replaceAll("<[^>]*>", " ").replaceAll("\\s+", " ").trim();
        String[] raw = text.split("\\n+");
        if (raw.length <= 1 && clean.length() > 80) raw = clean.split("(?<=[。！？!?])");
        for (String line : raw) {
            String v = line.replaceAll("<[^>]*>", " ").replaceAll("\\s+", " ").trim();
            if (v.length() > 0 && (out.isEmpty() || !out.get(out.size() - 1).equals(v))) out.add(v);
        }
        return out;
    }

    private String thinkInlineText(List<String> steps) {
        if (steps.isEmpty()) return "";
        int from = Math.max(0, steps.size() - 3);
        StringBuilder b = new StringBuilder();
        for (int i = from; i < steps.size(); i++) {
            if (b.length() > 0) b.append('\n');
            b.append(i + 1).append(". ").append(steps.get(i));
        }
        if (from > 0) b.insert(0, "⋯ 已展开 " + steps.size() + " 步\n");
        return b.toString();
    }

    /** 执行卡出现后，压掉消息体里那行重复的「思考了 N 秒」。 */
    private void hideThinkBox(ChatMessage owner) {
        if (owner == null || feed == null) return;
        LinearLayout box = feed.findViewWithTag("thinkbox-" + owner.id);
        if (box != null && box.getVisibility() != View.GONE) {
            box.animate().alpha(0f).setDuration(160).withEndAction(() -> {
                box.setVisibility(View.GONE);
                box.setAlpha(1f);
            }).start();
        }
    }

    private View addToolCard(ChatMessage m) {
        liveTools.add(m);
        if (liveActivity == null) {
            liveActivity = addActivityBlock(streaming, liveTools, true);
        } else {
            renderActivity(liveActivity, streaming, liveTools, true);
        }
        return liveActivity == null ? new View(this) : liveActivity;
    }

    private String toolCommand(String args) {
        if (args == null || args.length() == 0) return "";
        try {
            JSONObject o = new JSONObject(args);
            for (String k : new String[]{"command", "cmd", "path", "query", "url", "text"}) {
                if (o.has(k) && !o.isNull(k)) {
                    String v = o.optString(k, "");
                    if (v.length() > 0) return v;
                }
            }
            return o.toString();
        } catch (Exception e) { return args; }
    }

    private void updateToolCard(ChatMessage m) {
        if (liveActivity != null) renderActivity(liveActivity, streaming, liveTools, true);
    }

    // ── Zorv main-chat activity stream: summary + rows + detail sheet ─────
    private static final class ActivityItem {
        ChatMessage source;
        String category;
        String title;
        int repeat = 1;
        long durationMs;
        boolean failed;
        boolean isThink;
        final List<String> results = new ArrayList<>();
    }

    private List<ActivityItem> activityItems(ChatMessage owner, List<ChatMessage> tools) {
        List<ActivityItem> out = new ArrayList<>();
        if (owner != null && owner.thinking != null && owner.thinking.trim().length() > 0) {
            ActivityItem think = new ActivityItem();
            think.source = owner;
            think.category = "think";
            think.isThink = true;
            int steps = thinkSteps(owner.thinking.trim()).size();
            boolean liveThink = owner == streaming && busy && thinkingLive;
            think.title = (liveThink ? (Lang.zh(this) ? "正在思考" : "Thinking")
                    : thinkLabel(owner)) + (steps > 0 ? " · " + steps + (Lang.zh(this) ? " 步" : " steps") : "");
            think.durationMs = owner.thinkMs;
            out.add(think);
        }
        for (ChatMessage m : tools) {
            String cat = activityCategory(m.toolName);
            String title = activityTitle(m, cat);
            String sig = (m.toolName == null ? "" : m.toolName) + "\u0000" + (m.toolArgs == null ? "" : m.toolArgs);
            ActivityItem last = out.isEmpty() ? null : out.get(out.size() - 1);
            String lastSig = last == null ? "" : (last.source.toolName == null ? "" : last.source.toolName)
                    + "\u0000" + (last.source.toolArgs == null ? "" : last.source.toolArgs);
            if (last != null && sig.equals(lastSig)) {
                last.repeat++;
                last.source = m;
                last.durationMs += m.toolElapsed;
                last.failed = last.failed || m.error;
                last.results.add(activityResult(m));
                continue;
            }
            ActivityItem it = new ActivityItem();
            it.source = m;
            it.category = cat;
            it.title = title;
            it.durationMs = m.toolElapsed;
            it.failed = m.error;
            it.results.add(activityResult(m));
            out.add(it);
        }
        return out;
    }

    private LinearLayout addActivityBlock(ChatMessage owner, List<ChatMessage> tools, boolean animate) {
        boolean hasThink = owner != null && owner.thinking != null && owner.thinking.trim().length() > 0;
        if ((tools == null || tools.isEmpty()) && !hasThink) return null;
        LinearLayout outer = new LinearLayout(this);
        outer.setOrientation(VERTICAL);
        outer.setPadding(0, dp(2), 0, dp(9));
        outer.setTag(new boolean[]{true});
        // 执行卡接管思考与工具，消息内那行折叠思考要收掉，否则同一次思考有两个入口
        hideThinkBox(owner);
        renderActivity(outer, owner, tools, animate);
        feed.addView(outer);
        if (animate) entrance(outer);
        return outer;
    }

    private void renderActivity(LinearLayout outer, ChatMessage owner, List<ChatMessage> tools, boolean live) {
        if (outer == null) return;
        List<ActivityItem> items = activityItems(owner, tools);
        boolean[] open = outer.getTag() instanceof boolean[] ? (boolean[]) outer.getTag() : new boolean[]{true};
        outer.removeAllViews();

        int totalSteps = 0;
        long totalMs = 0;
        boolean anyFail = false;
        for (ActivityItem it : items) {
            totalSteps += it.isThink ? 1 : Math.max(1, it.repeat);
            totalMs += it.durationMs;
            anyFail = anyFail || it.failed;
        }
        if (!live && stopped) anyFail = true;

        // Agent run panel: a compact execution card rather than a bare text list.
        LinearLayout card = new LinearLayout(this);
        card.setOrientation(VERTICAL);
        card.setPadding(dp(12), dp(10), dp(12), dp(9));
        card.setBackground(bg(0xFF101412, 14, 0xFF2B342C, 1));
        LinearLayout.LayoutParams cardLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        cardLp.bottomMargin = dp(7);
        outer.addView(card, cardLp);

        LinearLayout header = new LinearLayout(this);
        header.setOrientation(HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);
        View accent = new View(this);
        accent.setBackground(bg(ACCENT, 2, 0, 0));
        header.addView(accent, new LinearLayout.LayoutParams(dp(3), dp(14)));
        TextView brand = new TextView(this);
        brand.setText("AGENT RUN");
        brand.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        brand.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        brand.setLetterSpacing(0.12f);
        brand.setTextColor(ACCENT);
        brand.setPadding(dp(7), 0, 0, 0);
        header.addView(brand);
        TextView meta = new TextView(this);
        meta.setText("· " + totalSteps + (Lang.zh(this) ? " 步" : " steps")
                + (totalMs >= 1000 ? " · " + durationText(totalMs) : ""));
        meta.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        meta.setTypeface(Typeface.MONOSPACE);
        meta.setTextColor(0xFF4C544B);
        meta.setPadding(dp(6), 0, 0, 0);
        header.addView(meta, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        TextView state = new TextView(this);
        state.setText(anyFail ? "FAILED" : live ? "RUNNING" : "DONE");
        state.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        state.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        state.setLetterSpacing(0.08f);
        state.setTextColor(anyFail ? 0xFFE0675A : live ? ACCENT : 0xFF4E8C6B);
        header.addView(state);
        card.addView(header);

        LinearLayout summaryRow = new LinearLayout(this);
        summaryRow.setOrientation(HORIZONTAL);
        summaryRow.setGravity(Gravity.CENTER_VERTICAL);
        summaryRow.setPadding(0, dp(7), 0, dp(2));
        TextView summary = new TextView(this);
        summary.setText(activitySummary(items));
        summary.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        summary.setTextColor(0xFFA7AEA6);
        summary.setLineSpacing(dp(2), 1.0f);
        summary.setMaxLines(open[0] ? 3 : 1);
        summary.setEllipsize(android.text.TextUtils.TruncateAt.END);
        summaryRow.addView(summary, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        TextView chevron = new TextView(this);
        chevron.setText(open[0] ? "⌃" : "⌄");
        chevron.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        chevron.setTextColor(0xFF4C544B);
        chevron.setPadding(dp(6), 0, 0, 0);
        summaryRow.addView(chevron);
        summaryRow.setOnClickListener(v -> {
            MoUi.haptic(v);
            open[0] = !open[0];
            renderActivity(outer, owner, tools, live);
        });
        card.addView(summaryRow);

        LinearLayout rows = new LinearLayout(this);
        rows.setOrientation(VERTICAL);
        int from = open[0] ? 0 : Math.max(0, items.size() - 3);
        int toolIdx = 0;
        for (int i = 0; i < items.size(); i++) if (!items.get(i).isThink) toolIdx++;
        int seen = 0;
        for (int i = from; i < items.size(); i++) {
            ActivityItem it = items.get(i);
            int stepNo = 0;
            if (!it.isThink) {
                stepNo = 0;
                for (int k = 0; k <= i; k++) if (!items.get(k).isThink) stepNo++;
            }
            rows.addView(activityRow(it, stepNo));
        }
        card.addView(rows);

        if (!open[0] && items.size() > 3) {
            TextView more = new TextView(this);
            more.setText((Lang.zh(this) ? "还有 " : "And ") + (items.size() - 3)
                    + (Lang.zh(this) ? " 条 · 展开全部" : " more · show all"));
            more.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
            more.setTextColor(0xFFB98A38);
            more.setPadding(dp(26), dp(3), 0, dp(2));
            more.setOnClickListener(v -> { MoUi.haptic(v); open[0] = true; renderActivity(outer, owner, tools, live); });
            card.addView(more);
        }
    }

    private View activityRow(ActivityItem it, int step) {
        boolean running = it.failed ? false : it.isThink
                ? (it.source == streaming && busy && thinkingLive)
                : (it.results.isEmpty() || isRunningText(it.results.get(it.results.size() - 1)));
        int stateColor = it.failed ? 0xFFE0675A : running ? (it.isThink ? COPPER : ACCENT) : 0xFF4E8C6B;

        LinearLayout row = new LinearLayout(this);
        row.setOrientation(HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(3), dp(6), dp(3), dp(6));
        if (running) row.setBackground(bg(0xFF151A17, 8, 0, 0));

        TextView num = new TextView(this);
        num.setText(it.isThink ? "" : String.format(Locale.US, "%02d", step));
        num.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        num.setTypeface(Typeface.MONOSPACE);
        num.setTextColor(it.isThink ? COPPER : 0xFF4C544B);
        num.setGravity(Gravity.CENTER);
        row.addView(num, new LinearLayout.LayoutParams(dp(20), ViewGroup.LayoutParams.WRAP_CONTENT));

        TextView glyph = new TextView(this);
        glyph.setText(it.isThink ? "✦" : activityGlyph(it.category));
        glyph.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        glyph.setTypeface(Typeface.MONOSPACE);
        glyph.setTextColor(stateColor);
        glyph.setGravity(Gravity.CENTER);
        glyph.setBackground(bg(it.failed ? 0xFF2A1512 : running ? 0xFF2B342C : 0xFF1B211D, 9, 0, 0));
        row.addView(glyph, new LinearLayout.LayoutParams(dp(21), dp(21)));

        TextView text = new TextView(this);
        text.setText(it.title + (it.repeat > 1 ? " ×" + it.repeat : ""));
        text.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        text.setTextColor(it.failed ? 0xFFE0675A : 0xFFE8EAE4);
        text.setLineSpacing(dp(2), 1.0f);
        text.setMaxLines(2);
        text.setEllipsize(android.text.TextUtils.TruncateAt.END);
        text.setPadding(dp(8), 0, dp(6), 0);
        row.addView(text, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        if (!it.isThink && it.durationMs > 0) {
            TextView dur = new TextView(this);
            dur.setText(durationText(it.durationMs));
            dur.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
            dur.setTypeface(Typeface.MONOSPACE);
            dur.setTextColor(0xFF4C544B);
            dur.setPadding(dp(6), 0, dp(4), 0);
            row.addView(dur);
        }
        TextView mark = new TextView(this);
        mark.setText(it.failed ? "!" : running ? "…" : "✓");
        mark.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        mark.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        mark.setTextColor(stateColor);
        mark.setGravity(Gravity.CENTER);
        row.addView(mark, new LinearLayout.LayoutParams(dp(16), ViewGroup.LayoutParams.WRAP_CONTENT));

        row.setOnClickListener(v -> { MoUi.haptic(v); openActivityDetail(it); });
        return row;
    }

    private String activitySummary(List<ActivityItem> items) {
        if (items.isEmpty()) return Lang.zh(this) ? "处理了步骤" : "Steps";
        String[] order = {"think", "command", "read", "write", "web", "screen", "system", "file", "tool"};
        StringBuilder b = new StringBuilder();
        for (String cat : order) {
            int n = 0;
            for (ActivityItem it : items) if (cat.equals(it.category)) n += it.repeat;
            if (n == 0) continue;
            if (b.length() > 0) b.append(Lang.zh(this) ? "、" : ", ");
            b.append(activityCountLabel(cat, n));
        }
        return b.toString();
    }

    private String activityCountLabel(String cat, int n) {
        boolean zh = Lang.zh(this);
        switch (cat) {
            case "think": return zh ? "思考" : "thought";
            case "command": return zh ? "运行了 " + n + " 条命令" : "ran " + n + " command(s)";
            case "read": return zh ? "读取了 " + n + " 个文件" : "read " + n + " file(s)";
            case "write": return zh ? "写入了 " + n + " 个文件" : "wrote " + n + " file(s)";
            case "web": return zh ? "读取了 " + n + " 个网页" : "fetched " + n + " page(s)";
            case "screen": return zh ? "操作了 " + n + " 次屏幕" : "used screen " + n + " time(s)";
            case "system": return zh ? "检查了 " + n + " 次系统状态" : "checked system " + n + " time(s)";
            case "file": return zh ? "发送了 " + n + " 个文件" : "sent " + n + " file(s)";
            default: return zh ? "调用了 " + n + " 个工具" : "used " + n + " tool(s)";
        }
    }

    private String activityCategory(String name) {
        if (name == null) return "tool";
        switch (name) {
            case "terminal_exec": case "shizuku_exec": return "command";
            case "read_file": case "list_dir": return "read";
            case "write_file": return "write";
            case "send_file": return "file";
            case "web_fetch": return "web";
            case "screenshot": return "screen";
            case "wireless_adb": return "system";
            default: return "tool";
        }
    }

    private String activityGlyph(String cat) {
        switch (cat) {
            case "command": return ">_";
            case "read": return "▤";
            case "write": return "✎";
            case "file": return "⇪";
            case "web": return "◍";
            case "screen": return "▣";
            case "system": return "⚙";
            default: return "●";
        }
    }

    private String activityTitle(ChatMessage m, String cat) {
        JSONObject a = jsonObject(m.toolArgs);
        for (String k : new String[]{"display_intent", "intent", "description", "summary", "purpose"}) {
            String v = a.optString(k, "").trim();
            if (v.length() > 0 && v.length() <= 200) return v;
        }
        boolean zh = Lang.zh(this);
        switch (cat) {
            case "think": return zh ? "思考" : "thought";
            case "command": {
                String cmd = firstArg(a, "command", "cmd", "script", "commandLine", "code");
                return cmd.length() > 0 ? (zh ? "运行命令：" : "Run: ") + shorten(cmd, 100) : ToolRegistry.label(m.toolName);
            }
            case "read": {
                String p = firstArg(a, "path", "file_path", "filePath", "filename", "file");
                return p.length() > 0 ? (zh ? "读取 " : "Read ") + shorten(p, 100) : ToolRegistry.label(m.toolName);
            }
            case "write": {
                String p = firstArg(a, "path", "file_path", "filePath", "filename", "file");
                return p.length() > 0 ? (zh ? "写入 " : "Write ") + shorten(p, 100) : ToolRegistry.label(m.toolName);
            }
            case "file": {
                String p = firstArg(a, "path", "file_path", "filePath");
                return p.length() > 0 ? (zh ? "发送 " : "Send ") + shorten(p, 100) : ToolRegistry.label(m.toolName);
            }
            case "web": {
                String u = firstArg(a, "url", "link");
                return u.length() > 0 ? (zh ? "读取网页：" : "Fetch: ") + shorten(u, 100) : ToolRegistry.label(m.toolName);
            }
            case "screen": return zh ? "截取当前屏幕" : "Capture screen";
            case "system": {
                String act = firstArg(a, "action");
                return act.length() > 0 ? (zh ? "无线调试：" : "Wireless ADB: ") + act : (zh ? "检查无线调试" : "Check wireless ADB");
            }
            default: return ToolRegistry.label(m.toolName);
        }
    }

    private String activityResult(ChatMessage m) {
        String c = m.content == null ? "" : m.content;
        if (c.startsWith("[")) {
            int nl = c.indexOf('\n');
            if (nl > 0) c = c.substring(nl + 1);
        }
        return c;
    }

    private boolean isRunningText(String s) {
        return s != null && (s.startsWith("执行中") || s.startsWith("Running"));
    }

    private JSONObject jsonObject(String raw) {
        try { return raw == null || raw.trim().length() == 0 ? new JSONObject() : new JSONObject(raw); }
        catch (Exception e) { return new JSONObject(); }
    }

    private String firstArg(JSONObject o, String... keys) {
        for (String k : keys) {
            String v = o.optString(k, "").trim();
            if (v.length() > 0) return v;
        }
        return "";
    }

    private String shorten(String s, int max) {
        if (s == null) return "";
        String t = s.replace('\n', ' ').replaceAll("\\s+", " ").trim();
        return t.length() > max ? t.substring(0, max - 1) + "…" : t;
    }

    private void openActivityDetail(ActivityItem item) {
        Dialog d = new Dialog(this);
        d.requestWindowFeature(Window.FEATURE_NO_TITLE);
        LinearLayout sheet = new LinearLayout(this);
        sheet.setOrientation(VERTICAL);
        sheet.setBackground(topBg(CARD, 20));
        sheet.setPadding(dp(16), dp(6), dp(16), dp(18));

        View grab = new View(this);
        grab.setBackground(bg(0xFF2B342C, 3, 0, 0));
        LinearLayout.LayoutParams glp = new LinearLayout.LayoutParams(dp(36), dp(4));
        glp.gravity = Gravity.CENTER_HORIZONTAL; glp.topMargin = dp(2); glp.bottomMargin = dp(8);
        sheet.addView(grab, glp);

        LinearLayout head = new LinearLayout(this);
        head.setOrientation(HORIZONTAL);
        head.setGravity(Gravity.CENTER_VERTICAL);
        TextView title = new TextView(this);
        title.setText(item.title);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(item.failed ? 0xFFE0675A : INK);
        title.setMaxLines(2);
        head.addView(title, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        TextView copy = label(Lang.zh(this) ? "复制全部" : "COPY", ACCENT);
        copy.setPadding(dp(8), dp(6), dp(8), dp(6));
        copy.setOnClickListener(v -> {
            MoUi.haptic(v);
            android.content.ClipboardManager cm = (android.content.ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
            cm.setPrimaryClip(ClipData.newPlainText("activity", activityCopyText(item)));
            Toast.makeText(this, Lang.zh(this) ? "已复制" : "Copied", Toast.LENGTH_SHORT).show();
        });
        head.addView(copy);
        head.addView(icon(MoIcon.CLOSE, MUTED, () -> d.dismiss()));
        sheet.addView(head);

        LinearLayout meta = new LinearLayout(this);
        meta.setOrientation(HORIZONTAL);
        meta.setGravity(Gravity.CENTER_VERTICAL);
        meta.setPadding(0, dp(2), 0, dp(8));
        TextView cat = label(item.isThink ? "THINK" : item.category.toUpperCase(Locale.US), MUTED);
        meta.addView(cat);
        TextView state = label(statusText(item), item.failed ? 0xFFE0675A
                : item.isThink || isRunningText(item.results.isEmpty() ? "" : item.results.get(item.results.size() - 1)) ? COPPER : ACCENT);
        state.setPadding(dp(10), 0, 0, 0);
        meta.addView(state);
        if (item.durationMs > 0) {
            TextView dur = label("· " + durationText(item.durationMs), MUTED);
            dur.setPadding(dp(8), 0, 0, 0);
            meta.addView(dur);
        }
        sheet.addView(meta);
        View line = new View(this);
        line.setBackgroundColor(LINE);
        sheet.addView(line, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(1)));

        ScrollView sc = new ScrollView(this);
        sc.setFillViewport(false);
        LinearLayout body = new LinearLayout(this);
        body.setOrientation(VERTICAL);
        body.setPadding(0, dp(10), 0, dp(10));
        sc.addView(body, new ScrollView.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        if (item.isThink) {
            String think = item.source == null || item.source.thinking == null ? "" : item.source.thinking.trim();
            body.addView(sectionLabel(Lang.zh(this) ? "完整推理" : "REASONING"));
            TextView thinkText = new TextView(this);
            thinkText.setText(think.length() == 0 ? (Lang.zh(this) ? "（暂无内容）" : "(empty)") : think);
            thinkText.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
            thinkText.setTextColor(0xFFA7AEA6);
            thinkText.setLineSpacing(dp(4), 1.0f);
            thinkText.setTextIsSelectable(true);
            thinkText.setPadding(dp(10), dp(8), dp(10), dp(8));
            thinkText.setBackground(bg(MoUi.SURFACE, 9, 0, 0));
            LinearLayout.LayoutParams tlp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            tlp.bottomMargin = dp(8);
            body.addView(thinkText, tlp);
        } else if ("command".equals(item.category)) {
            String cwd = firstArg(jsonObject(item.source.toolArgs), "cwd", "workdir", "working_dir");
            if (cwd.length() > 0) body.addView(monoBlock(cwd, 12, MUTED));
            String cmd = firstArg(jsonObject(item.source.toolArgs), "command", "cmd", "script", "commandLine", "code");
            if (cmd.length() == 0) cmd = toolCommand(item.source.toolArgs);
            body.addView(sectionLabel(Lang.zh(this) ? "命令" : "COMMAND"));
            body.addView(monoBlock("$ " + cmd, 12, 0xFFA7AEA6));
            String out = item.results.isEmpty() ? "" : item.results.get(item.results.size() - 1);
            body.addView(sectionLabel(Lang.zh(this) ? "输出" : "OUTPUT"));
            body.addView(monoBlock(out.length() == 0 ? (Lang.zh(this) ? "执行中…" : "Running…") : out,
                    12, item.failed ? 0xFFE0675A : 0xFFA7AEA6));
        } else {
            String args = item.source.toolArgs == null ? "" : item.source.toolArgs.trim();
            if (args.length() > 0 && !args.equals("{}")) {
                body.addView(sectionLabel(Lang.zh(this) ? "参数" : "ARGUMENTS"));
                body.addView(monoBlock(prettyJson(args), 11, 0xFFA7AEA6));
            }
            if (item.results.size() > 1) {
                for (int i = 0; i < item.results.size(); i++) {
                    body.addView(sectionLabel((Lang.zh(this) ? "结果 " : "RESULT ") + (i + 1) + "/" + item.results.size()));
                    body.addView(monoBlock(item.results.get(i), 11, item.failed ? 0xFFE0675A : 0xFFA7AEA6));
                }
            } else {
                String res = item.results.isEmpty() ? "" : item.results.get(0);
                body.addView(sectionLabel(Lang.zh(this) ? "结果" : "RESULT"));
                body.addView(monoBlock(res.length() == 0 ? (Lang.zh(this) ? "执行中…" : "Running…") : res,
                        11, item.failed ? 0xFFE0675A : 0xFFA7AEA6));
            }
        }
        sheet.addView(sc, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        d.setContentView(sheet);
        d.show();
        Window w = d.getWindow();
        if (w != null) {
            w.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            w.setGravity(Gravity.BOTTOM);
            w.setLayout(ViewGroup.LayoutParams.MATCH_PARENT,
                    Math.max(dp(340), (int) (getResources().getDisplayMetrics().heightPixels * 0.72f)));
            w.addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
            w.setDimAmount(0.40f);
        }
    }

    private void openThinkSheet(ChatMessage m) {
        String text = m == null || m.thinking == null ? "" : m.thinking.trim();
        if (text.length() == 0) return;
        Dialog d = new Dialog(this);
        d.requestWindowFeature(Window.FEATURE_NO_TITLE);
        LinearLayout sheet = new LinearLayout(this);
        sheet.setOrientation(VERTICAL);
        sheet.setBackground(topBg(CARD, 20));
        sheet.setPadding(dp(18), dp(8), dp(18), dp(18));

        LinearLayout head = new LinearLayout(this);
        head.setOrientation(HORIZONTAL);
        head.setGravity(Gravity.CENTER_VERTICAL);
        LinearLayout titles = new LinearLayout(this);
        titles.setOrientation(VERTICAL);
        TextView title = new TextView(this);
        title.setText(Lang.zh(this) ? "思考过程" : "Thinking");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18);
        title.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        title.setTextColor(INK);
        titles.addView(title);
        TextView dur = new TextView(this);
        dur.setText(m.thinkMs > 0 ? durationText(m.thinkMs) : (Lang.zh(this) ? "完整推理" : "Full reasoning"));
        dur.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        dur.setTextColor(MUTED);
        dur.setPadding(0, dp(2), 0, 0);
        titles.addView(dur);
        head.addView(titles, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        TextView copy = label(Lang.zh(this) ? "复制" : "COPY", ACCENT);
        copy.setPadding(dp(8), dp(6), dp(8), dp(6));
        copy.setOnClickListener(v -> {
            MoUi.haptic(v);
            android.content.ClipboardManager cm = (android.content.ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
            cm.setPrimaryClip(ClipData.newPlainText("thinking", text));
            Toast.makeText(this, Lang.zh(this) ? "已复制" : "Copied", Toast.LENGTH_SHORT).show();
        });
        head.addView(copy);
        head.addView(icon(MoIcon.CLOSE, MUTED, () -> d.dismiss()));
        sheet.addView(head);
        View line = new View(this);
        line.setBackgroundColor(LINE);
        LinearLayout.LayoutParams llp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(1));
        llp.topMargin = dp(8); llp.bottomMargin = dp(8);
        sheet.addView(line, llp);

        ScrollView sc = new ScrollView(this);
        LinearLayout body = new LinearLayout(this);
        body.setOrientation(VERTICAL);
        body.setPadding(0, 0, 0, dp(8));
        sc.addView(body, new ScrollView.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        List<String> steps = thinkSteps(text);
        if (steps.size() <= 40) {
            addThinkLines(body, steps, 0);
        } else {
            final boolean[] all = {false};
            TextView fold = new TextView(this);
            fold.setText((Lang.zh(this) ? "⋯ 已折叠较早的 " : "… folded ") + (steps.size() - 40)
                    + (Lang.zh(this) ? " 步 · 点此查看全部（共 " : " steps · tap for all (") + steps.size()
                    + (Lang.zh(this) ? " 步）" : ")"));
            fold.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
            fold.setTextColor(ACCENT);
            fold.setPadding(0, dp(4), 0, dp(8));
            body.addView(fold);
            addThinkLines(body, steps.subList(steps.size() - 40, steps.size()), steps.size() - 40);
            fold.setOnClickListener(v -> {
                MoUi.haptic(v);
                if (all[0]) return;
                all[0] = true;
                body.removeAllViews();
                addThinkLines(body, steps, 0);
            });
        }
        sheet.addView(sc, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        d.setContentView(sheet);
        d.show();
        Window w = d.getWindow();
        if (w != null) {
            w.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            w.setGravity(Gravity.BOTTOM);
            w.setLayout(ViewGroup.LayoutParams.MATCH_PARENT,
                    Math.max(dp(360), (int) (getResources().getDisplayMetrics().heightPixels * 0.72f)));
            w.addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
            w.setDimAmount(0.40f);
        }
    }

    private void addThinkLines(LinearLayout body, List<String> steps, int startIndex) {
        for (int i = 0; i < steps.size(); i++) {
            TextView t = new TextView(this);
            t.setText((startIndex + i + 1) + ".  " + steps.get(i));
            t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
            t.setTextColor(0xFFA7AEA6);
            t.setLineSpacing(dp(4), 1.0f);
            t.setTextIsSelectable(true);
            t.setPadding(0, dp(2), 0, dp(7));
            body.addView(t);
        }
    }

    private TextView sectionLabel(String text) {
        TextView t = label(text, 0xFF6F776D);
        t.setPadding(0, dp(5), 0, dp(3));
        return t;
    }

    private View monoBlock(String text, float sp, int color) {
        HorizontalScrollView hs = new HorizontalScrollView(this);
        hs.setHorizontalScrollBarEnabled(false);
        TextView t = new TextView(this);
        t.setText(text == null ? "" : text);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setTypeface(Typeface.MONOSPACE);
        t.setTextColor(color);
        t.setLineSpacing(dp(2), 1.0f);
        t.setTextIsSelectable(true);
        t.setPadding(dp(9), dp(7), dp(9), dp(7));
        t.setBackground(bg(0xFF151A17, 8, 0, 0));
        hs.addView(t, new HorizontalScrollView.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = dp(6);
        hs.setLayoutParams(lp);
        return hs;
    }

    private String statusText(ActivityItem item) {
        if (item.isThink) return item.durationMs > 0 ? "THOUGHT" : "THINKING";
        if (item.failed) return "FAILED";
        String last = item.results.isEmpty() ? "" : item.results.get(item.results.size() - 1);
        if (isRunningText(last) || (last.length() == 0 && item.source.toolElapsed == 0)) return "RUNNING";
        return "command".equals(item.category) ? "exit 0" : "OK";
    }

    private String prettyJson(String raw) {
        if (raw == null || raw.trim().length() == 0) return "-";
        String out = raw;
        try {
            String t = raw.trim();
            if (t.startsWith("{")) out = new JSONObject(t).toString(2);
            else if (t.startsWith("[")) out = new JSONArray(t).toString(2);
        } catch (Exception ignored) {}
        if (out.length() > 16000) out = out.substring(0, 16000) + "\n[参数已截断]";
        return out;
    }

    private String activityCopyText(ActivityItem item) {
        if (item.isThink) {
            String think = item.source == null || item.source.thinking == null ? "" : item.source.thinking.trim();
            return item.title + "\n\n" + think;
        }
        StringBuilder b = new StringBuilder();
        b.append(item.title).append("\n\n");
        b.append(Lang.zh(this) ? "参数：" : "Arguments:").append("\n")
                .append(prettyJson(item.source.toolArgs)).append("\n");
        for (int i = 0; i < item.results.size(); i++) {
            b.append("\n").append(item.repeat > 1
                    ? (Lang.zh(this) ? "结果（第 " + (i + 1) + " 次，共 " + item.repeat + " 次）：" : "Result " + (i + 1) + "/" + item.repeat + ":")
                    : (Lang.zh(this) ? "结果：" : "Result:")).append("\n");
            b.append(item.results.get(i)).append("\n");
        }
        return b.toString();
    }

    private GradientDrawable topBg(int color, float radius) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(color);
        float r = dp(radius);
        g.setCornerRadii(new float[]{r, r, r, r, 0, 0, 0, 0});
        return g;
    }

    private void addAttachments(LinearLayout parent, List<Attachment> list, boolean onDark) {
        for (Attachment a : list) {
            if (a.kind.equals("image") || a.kind.equals("video")) {
                String path = a.visualPath != null && a.visualPath.length() > 0 ? a.visualPath : a.path;
                Bitmap bm = BitmapFactory.decodeFile(path);
                if (bm != null) {
                    ImageView iv = new ImageView(this);
                    iv.setImageBitmap(bm);
                    iv.setScaleType(ImageView.ScaleType.CENTER_CROP);
                    iv.setAdjustViewBounds(true);
                    iv.setMaxHeight(dp(220));
                    iv.setMinimumHeight(dp(90));
                    GradientDrawable g = bg(0xFF1B211D, 12, 0, 0);
                    iv.setBackground(g);
                    iv.setClipToOutline(true);
                    LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                    lp.topMargin = dp(8); lp.bottomMargin = dp(2);
                    parent.addView(iv, lp);
                    iv.setOnClickListener(v -> showImage(a));
                    if (a.kind.equals("video")) {
                        TextView play = new TextView(this);
                        play.setText("▶  " + a.name);
                        play.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
                        play.setTextColor(0xFFE8EAE4);
                        play.setPadding(dp(8), dp(4), dp(8), dp(4));
                        play.setBackground(bg(0x99000000, 10, 0, 0));
                        parent.addView(play);
                    }
                    continue;
                }
            }
            LinearLayout chip = new LinearLayout(this);
            chip.setOrientation(VERTICAL);
            chip.setPadding(dp(9), dp(7), dp(9), dp(7));
            chip.setBackground(bg(onDark ? 0x33FFFFFF : 0xFF151A17, 10, 0, 0));
            TextView title = new TextView(this);
            title.setText(kindLabel(a) + "  " + a.name);
            title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
            title.setTextColor(onDark ? 0xFFE8EAE4 : INK);
            title.setSingleLine(true);
            title.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);
            chip.addView(title);
            TextView meta = new TextView(this);
            meta.setText(Attachment.human(a.size) + (a.text != null && a.text.length() > 0 ? " · 可读文本 " + a.text.length() + " 字" : ""));
            meta.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
            meta.setTextColor(onDark ? 0xFF6F776D : MUTED);
            chip.addView(meta);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.topMargin = dp(6);
            parent.addView(chip, lp);
            chip.setOnClickListener(v -> showAttachment(a));
        }
    }

    private void showImage(Attachment a) {
        Bitmap bm = BitmapFactory.decodeFile(a.visualPath != null && a.visualPath.length() > 0 ? a.visualPath : a.path);
        if (bm == null) return;
        android.app.Dialog d = new android.app.Dialog(this, android.R.style.Theme_Black_NoTitleBar_Fullscreen);
        ImageView iv = new ImageView(this);
        iv.setImageBitmap(bm);
        iv.setScaleType(ImageView.ScaleType.FIT_CENTER);
        iv.setBackgroundColor(Color.BLACK);
        iv.setOnClickListener(v -> d.dismiss());
        d.setContentView(iv);
        d.show();
    }

    private void showAttachment(Attachment a) {
        String body = a.text != null && a.text.length() > 0 ? a.text : a.meta();
        new AlertDialog.Builder(this, R.style.MoDialog)
                .setTitle(a.name)
                .setMessage(clip(body, 6000))
                .setPositiveButton("关闭", null)
                .show();
    }

    private void openIde(String code, String lang) {
        Intent in = new Intent(this, IdeActivity.class);
        in.putExtra("code", code);
        in.putExtra("lang", lang);
        startActivity(in);
    }

    private void runSnippet(String code, String lang) {
        new Thread(() -> {
            JSONObject args = new JSONObject();
            try { args.put("command", code); } catch (Exception ignored) {}
            ToolRegistry.Result r = ToolRegistry.run(this, "terminal_exec", args);
            runOnUiThread(() -> new AlertDialog.Builder(this, R.style.MoDialog)
                    .setTitle(Lang.zh(this) ? "运行结果" : "Output")
                    .setMessage(clip(r.text, 5000))
                    .setPositiveButton("关闭", null).show());
        }).start();
    }

    private void showEmpty() {
        if (feed == null || feed.getChildCount() > 0) return;
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(VERTICAL);
        box.setPadding(dp(4), dp(36), dp(4), dp(30));

        TextView kicker = new TextView(this);
        kicker.setText(Lang.zh(this) ? "MOAGENT · 长程任务代理" : "MOAGENT · LONG-HORIZON AGENT");
        kicker.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        kicker.setTextColor(ACCENT);
        kicker.setLetterSpacing(0.14f);
        kicker.setTypeface(Typeface.MONOSPACE);
        box.addView(kicker);

        TextView hero = new TextView(this);
        hero.setText(Lang.zh(this) ? "让 Agent\n动手。" : "Give it\nsomething to do.");
        hero.setTextSize(TypedValue.COMPLEX_UNIT_SP, 30);
        hero.setTextColor(INK);
        hero.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        hero.setLineSpacing(dp(2), 1.0f);
        hero.setPadding(0, dp(8), 0, dp(10));
        box.addView(hero);

        TextView sub = new TextView(this);
        sub.setText(Lang.zh(this)
                ? "描述目标。MoAgent 会调用终端、Shizuku、截图、文件与网络工具，在同一个回合里自己完成。"
                : "Describe a goal. MoAgent calls terminal, Shizuku, screenshot, file and web tools and finishes within the turn.");
        sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        sub.setTextColor(MUTED);
        sub.setLineSpacing(dp(4), 1.0f);
        box.addView(sub);

        LinearLayout chips = new LinearLayout(this);
        chips.setOrientation(VERTICAL);
        chips.setPadding(0, dp(20), 0, 0);
        String[][] q = Lang.zh(this)
                ? new String[][]{{"查看设备状态", "检查系统版本、存储、Shizuku 和网络状态"}, {"截屏并描述", "截取当前屏幕并告诉我画面里有什么"}, {"整理下载目录", "列出 /sdcard/Download 并按类型整理"}, {"检查无线调试", "查看无线 ADB 是否可用并尝试开启"}}
                : new String[][]{{"Inspect device", "Check OS, storage, Shizuku and network"}, {"Capture & describe", "Screenshot the current screen and describe it"}, {"Audit downloads", "List /sdcard/Download and group by type"}, {"Wireless ADB", "Check wireless debugging and try enabling it"}};
        for (String[] pair : q) {
            LinearLayout chip = new LinearLayout(this);
            chip.setOrientation(VERTICAL);
            chip.setPadding(dp(12), dp(9), dp(12), dp(9));
            chip.setBackground(bg(CARD, 12, LINE, 1));
            TextView t1 = new TextView(this);
            t1.setText(pair[0]);
            t1.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
            t1.setTextColor(INK);
            t1.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
            TextView t2 = new TextView(this);
            t2.setText(pair[1]);
            t2.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
            t2.setTextColor(MUTED);
            t2.setPadding(0, dp(2), 0, 0);
            chip.addView(t1); chip.addView(t2);
            chip.setOnClickListener(v -> {
                MoUi.haptic(v);
                input.setText(pair[0]);
                send();
            });
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.bottomMargin = dp(7);
            chips.addView(chip, lp);
        }
        box.addView(chips);
        feed.addView(box);
    }

    private void hideEmpty() {
        if (feed != null && feed.getChildCount() > 0 && messages.size() <= 1) feed.removeAllViews();
    }

    private void confirmDeleteCurrent() {
        if (session == null) return;
        confirmDelete(session);
    }

    private String typing() { return "●  ●  ●"; }

    private void scrollBottom() {
        scroll.post(() -> scroll.fullScroll(View.FOCUS_DOWN));
    }

    private void entrance(View v) {
        v.setAlpha(0f);
        v.setTranslationY(dp(10));
        v.animate().alpha(1f).translationY(0f).setDuration(220).start();
    }

    private String clip(String s, int n) {
        if (s == null) return "";
        return s.length() > n ? s.substring(0, n) + "\n…" : s;
    }

    private String callsJson(List<AiClient.ToolCall> calls) {
        JSONArray a = new JSONArray();
        for (AiClient.ToolCall c : calls) {
            try {
                JSONObject o = new JSONObject();
                o.put("id", c.id == null || c.id.length() == 0
                        ? "call_" + System.currentTimeMillis() + "_" + Math.abs(c.name.hashCode()) : c.id);
                o.put("type", "function");
                JSONObject f = new JSONObject();
                f.put("name", c.name);
                f.put("arguments", c.args == null || c.args.length() == 0 ? "{}" : c.args);
                o.put("function", f);
                a.put(o);
            } catch (Exception ignored) {}
        }
        return a.toString();
    }

    private List<AiClient.ToolCall> parseTextTools(String content) {
        List<AiClient.ToolCall> out = new ArrayList<>();
        if (content == null) return out;
        java.util.regex.Matcher m = java.util.regex.Pattern.compile("(?s)```(?:tool|json:tool)\\s*\\n(\\{.*?\\})\\s*\\n```").matcher(content);
        while (m.find()) {
            try {
                JSONObject o = new JSONObject(m.group(1));
                AiClient.ToolCall c = new AiClient.ToolCall();
                c.name = o.optString("tool", o.optString("name", ""));
                c.id = "call_" + System.currentTimeMillis() + "_" + out.size();
                c.args = o.optJSONObject("args") != null ? o.getJSONObject("args").toString()
                        : o.optJSONObject("arguments") != null ? o.getJSONObject("arguments").toString()
                        : o.optJSONObject("parameters") != null ? o.getJSONObject("parameters").toString() : "{}";
                if (c.name.length() > 0) out.add(c);
            } catch (Exception ignored) {}
        }
        return out;
    }

    /** Fallback for models that emit ```sh blocks instead of native tool calls. */
    private List<AiClient.ToolCall> parseShellTools(String content) {
        List<AiClient.ToolCall> out = new ArrayList<>();
        if (content == null) return out;
        java.util.regex.Matcher m = java.util.regex.Pattern.compile(
                "(?s)```(?:sh|bash|shell|zsh)\\s*\\n(.*?)\\s*```").matcher(content);
        while (m.find()) {
            String cmd = m.group(1).trim();
            if (cmd.length() == 0) continue;
            AiClient.ToolCall c = new AiClient.ToolCall();
            c.name = "terminal_exec";
            c.id = "call_sh_" + System.currentTimeMillis() + "_" + out.size();
            try {
                JSONObject args = new JSONObject();
                args.put("command", cmd);
                c.args = args.toString();
            } catch (Exception e) { c.args = "{}"; }
            out.add(c);
        }
        return out;
    }

    private String stripToolFences(String content) {
        if (content == null) return "";
        return content.replaceAll("(?s)```(?:tool|json:tool)\\s*\\n\\{.*?\\}\\s*\\n```", "").trim();
    }

    private String base64File(File f) throws Exception {
        if (!f.exists() || f.length() > 8_000_000) return null;
        Bitmap bm = BitmapFactory.decodeFile(f.getAbsolutePath());
        if (bm != null) {
            int max = 1400;
            if (Math.max(bm.getWidth(), bm.getHeight()) > max) {
                float s = max / (float) Math.max(bm.getWidth(), bm.getHeight());
                bm = Bitmap.createScaledBitmap(bm, Math.round(bm.getWidth() * s), Math.round(bm.getHeight() * s), true);
            }
            ByteArrayOutputStream out2 = new ByteArrayOutputStream();
            bm.compress(Bitmap.CompressFormat.JPEG, 80, out2);
            return android.util.Base64.encodeToString(out2.toByteArray(), android.util.Base64.NO_WRAP);
        }
        byte[] buf = new byte[(int) f.length()];
        try (FileInputStream in = new FileInputStream(f)) { in.read(buf); }
        return android.util.Base64.encodeToString(buf, android.util.Base64.NO_WRAP);
    }

    private GradientDrawable bg(int color, float radius, int stroke, int strokeDp) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(color);
        g.setCornerRadius(dp(radius));
        if (stroke != 0) g.setStroke(dp(strokeDp), stroke);
        return g;
    }

    private int dp(float v) { return Math.round(v * getResources().getDisplayMetrics().density); }
}
