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

/**
 * The product's main conversation surface: a complete, non-terminal chat client
 * with attachments, native tool calls, long-horizon execution and rich rendering.
 */
public class ChatActivity extends Activity {
    static final int PAPER = 0xFFF6F2E8;
    static final int CARD = 0xFFFFFDF7;
    static final int INK = 0xFF20241E;
    static final int MUTED = 0xFF71766B;
    static final int LINE = 0xFFE5DECF;
    static final int ACCENT = 0xFF2E5B4E;
    static final int USER = 0xFF23342D;
    static final int COPPER = 0xFFA96F43;

    private static final int REQ_FILE = 7001;

    private final Handler ui = new Handler(Looper.getMainLooper());
    private final List<ChatMessage> messages = new ArrayList<>();
    private final List<Attachment> pending = new ArrayList<>();

    private LinearLayout feed, pendingTray, pendingRow;
    private ScrollView scroll;
    private EditText input;
    private MoIcon sendIcon;
    private TextView traceFab;
    private Dialog traceDialog;
    private LinearLayout traceBody;
    private ScrollView traceScroll;
    private TextView traceSummary;
    private final TextView[] traceTabs = new TextView[3];
    private int traceTab = 0;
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
        messages.addAll(ChatStore.load(this));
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
        FrameLayout stage = new FrameLayout(this);
        stage.addView(scroll, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        traceFab = new TextView(this);
        traceFab.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10);
        traceFab.setTypeface(Typeface.MONOSPACE);
        traceFab.setTextColor(0xFFF5F1E6);
        traceFab.setLetterSpacing(0.06f);
        traceFab.setGravity(Gravity.CENTER);
        traceFab.setPadding(dp(12), dp(7), dp(12), dp(7));
        traceFab.setBackground(bg(0xFF2E5B4E, 999, 0, 0));
        traceFab.setElevation(dp(4));
        traceFab.setVisibility(View.GONE);
        traceFab.setOnClickListener(v -> { MoUi.haptic(v); openTrace(); });
        FrameLayout.LayoutParams flp = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.BOTTOM | Gravity.END);
        flp.rightMargin = dp(14); flp.bottomMargin = dp(12);
        stage.addView(traceFab, flp);

        root.addView(stage, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        root.addView(composer());
        setContentView(root);
        if (messages.isEmpty()) showEmpty();
    }

    private View topBar() {
        LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setPadding(dp(10), dp(8), dp(10), dp(8));
        bar.setBackgroundColor(PAPER);

        bar.addView(icon(MoIcon.BACK, INK, () -> finish()));

        LinearLayout titleBox = new LinearLayout(this);
        titleBox.setOrientation(LinearLayout.VERTICAL);
        titleBox.setPadding(dp(4), 0, dp(8), 0);
        TextView title = new TextView(this);
        title.setText("MoAgent");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 19);
        title.setSingleLine(true);
        title.setTypeface(Typeface.create("serif", Typeface.BOLD));
        title.setTextColor(INK);
        title.setIncludeFontPadding(false);
        titleBox.addView(title);
        statusChip = new TextView(this);
        statusChip.setText(Lang.zh(this) ? "空闲" : "IDLE");
        statusChip.setTextSize(TypedValue.COMPLEX_UNIT_SP, 9);
        statusChip.setTextColor(MUTED);
        statusChip.setLetterSpacing(0.08f);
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

        bar.addView(icon(MoIcon.TRASH, MUTED, this::confirmClear));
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
        card.setBackground(bg(CARD, 24, LINE, 1));

        MoIcon attach = new MoIcon(this, MoIcon.PLUS, MUTED, dp(40));
        attach.action(() -> { MoUi.haptic(attach); attachSheet(); });
        attach.setLayoutParams(new LinearLayout.LayoutParams(dp(40), dp(44)));
        card.addView(attach);

        input = new EditText(this);
        input.setBackground(null);
        input.setHintTextColor(0xFF9B9F94);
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

        sendIcon = new MoIcon(this, MoIcon.SEND, Color.WHITE, dp(40));
        sendIcon.action(() -> { MoUi.haptic(sendIcon); send(); });
        sendIcon.setLayoutParams(new LinearLayout.LayoutParams(dp(42), dp(42)));
        sendIcon.setBackground(bg(ACCENT, 22, 0, 0));
        card.addView(sendIcon);
        wrap.addView(card);

        TextView hint = new TextView(this);
        hint.setText(Lang.zh(this)
                ? "工具会真实执行 · 截图 / 终端 / Shizuku / 文件"
                : "Real execution · screenshot / terminal / Shizuku / files");
        hint.setTextSize(TypedValue.COMPLEX_UNIT_SP, 9);
        hint.setTextColor(0xFF9B9F94);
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
        AlertDialog d = new AlertDialog.Builder(this).setTitle(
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
            chip.setBackground(bg(0xFFEDE6D7, 12, LINE, 1));
            TextView tv = new TextView(this);
            tv.setText(kindLabel(a) + " · " + a.name + " · " + Attachment.human(a.size));
            tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10);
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
                        streaming.thinking = (streaming.thinking == null ? "" : streaming.thinking) + text;
                        updateThinking(streaming);
                        updateTraceFab();
                        scheduleTraceRefresh();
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
                if (step >= 80) {
                    halt(Lang.zh(this) ? "本轮已执行 80 步，停止以避免无限循环。" : "80 steps reached; stopped.");
                    return;
                }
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
        if (!busy && streaming == null && streamingView == null) return;
        stopToolTicker();
        stopRequestWatchdog();
        busy = false;
        if (streaming != null && streamingView != null) {
            String c = streaming.content == null ? "" : streaming.content;
            if (stopped && c.length() > 0) c += "\n\n_已停止_";
            streamingView.setMarkdown(c);
        }
        streaming = null;
        streamingView = null;
        setStatus(Lang.zh(this) ? "空闲" : "IDLE");
        updateTraceFab();
        scheduleTraceRefresh();
        save();
        updateSend();
        scrollBottom();
    }

    private void fail(String msg) {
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
        streaming.error = true;
        streaming.content = (streaming.content == null ? "" : streaming.content)
                + (Lang.zh(this) ? "\n\n**连接失败**\n" : "\n\n**Connection failed**\n") + msg;
        streamingView.setMarkdown(streaming.content);
        setStatus(Lang.zh(this) ? "连接失败" : "FAILED");
        updateTraceFab();
        scheduleTraceRefresh();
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
        sys.put("content", base);
        arr.put(sys);
        if (actionHint != null && actionHint.length() > 0) {
            JSONObject hint = new JSONObject();
            hint.put("role", "system");
            hint.put("content", actionHint);
            arr.put(hint);
        }

        ChatMessage latestUser = null;
        for (int i = messages.size() - 1; i >= 0; i--) {
            ChatMessage m = messages.get(i);
            if (m != null && "user".equals(m.role)
                    && (m.toolName == null || m.toolName.length() == 0)) { latestUser = m; break; }
        }
        List<ChatMessage> keep = new ArrayList<>();
        int used = 0;
        for (int i = messages.size() - 1; i >= 0; i--) {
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

    private void save() { ChatStore.save(this, messages); }

    private void renderHistory() {
        feed.removeAllViews();
        if (messages.isEmpty()) { showEmpty(); return; }
        for (ChatMessage m : messages) addMessageView(m, false);
        updateTraceFab();
        scrollBottom();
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
        TextView who = label("YOU / 指令", COPPER);
        head.addView(who, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        TextView at = label(new java.text.SimpleDateFormat("HH:mm", Locale.US).format(new java.util.Date(m.time)), MUTED);
        head.addView(at);
        block.addView(head);

        if (m.content != null && m.content.length() > 0) {
            TextView t = new TextView(this);
            t.setText(m.content);
            t.setTextColor(INK);
            t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
            t.setLineSpacing(dp(4), 1.0f);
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
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 9);
        t.setTypeface(Typeface.MONOSPACE);
        t.setLetterSpacing(0.08f);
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
        TextView who = label(m.error ? "AGENT / 失败" : "AGENT / 执行", m.error ? 0xFFC05A4B : ACCENT);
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
        if (animate) entrance(block);
        updateTraceFab();
        return rv;
    }

    private LinearLayout thinkingBox(ChatMessage m) {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(VERTICAL);
        box.setTag("thinkbox-" + m.id);
        box.setPadding(dp(10), dp(8), dp(10), dp(8));
        box.setBackground(bg(0xFFF0EADB, 10, 0, 0));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(3); lp.bottomMargin = dp(4);
        box.setLayoutParams(lp);

        LinearLayout head = new LinearLayout(this);
        head.setOrientation(HORIZONTAL);
        head.setGravity(Gravity.CENTER_VERTICAL);
        TextView title = label("THINKING / 思考", MUTED);
        head.addView(title, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        TextView hint = label("展开/收起", 0xFF9A9486);
        head.addView(hint);
        box.addView(head);

        TextView body = new TextView(this);
        body.setTag("think-" + m.id);
        body.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        body.setTypeface(Typeface.MONOSPACE);
        body.setTextColor(0xFF5D6357);
        body.setLineSpacing(dp(2), 1.0f);
        body.setTextIsSelectable(true);
        body.setPadding(0, dp(4), 0, 0);
        body.setMaxLines(8);
        body.setEllipsize(android.text.TextUtils.TruncateAt.END);
        String t = m.thinking == null ? "" : m.thinking.trim();
        body.setText(t);
        box.addView(body);

        if (t.length() == 0) box.setVisibility(View.GONE);
        box.setOnClickListener(v -> {
            MoUi.haptic(v);
            body.setMaxLines(body.getMaxLines() == Integer.MAX_VALUE ? 8 : Integer.MAX_VALUE);
            body.setEllipsize(body.getMaxLines() == Integer.MAX_VALUE ? null : android.text.TextUtils.TruncateAt.END);
            if (body.getMaxLines() == Integer.MAX_VALUE) scrollBottom();
        });
        return box;
    }

    private void updateThinking(ChatMessage m) {
        if (m == null || feed == null) return;
        LinearLayout box = feed.findViewWithTag("thinkbox-" + m.id);
        if (box == null) return;
        TextView body = feed.findViewWithTag("think-" + m.id);
        String t = m.thinking == null ? "" : m.thinking.trim();
        if (t.length() == 0) { box.setVisibility(View.GONE); return; }
        box.setVisibility(View.VISIBLE);
        if (body != null) body.setText(t);
    }

    private View addToolCard(ChatMessage m) {
        // Execution trace, not a chat bubble: a left rail, a step header,
        // the actual command, then a collapsible monospace output block.
        LinearLayout outer = new LinearLayout(this);
        outer.setOrientation(HORIZONTAL);
        outer.setTag("msg-" + m.id);
        LinearLayout.LayoutParams op = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        op.topMargin = dp(3); op.bottomMargin = dp(5);
        outer.setLayoutParams(op);

        View rail = new View(this);
        boolean running = m.content != null && (m.content.startsWith("执行中") || m.content.startsWith("Running"));
        rail.setBackgroundColor(m.error ? 0xFFC05A4B : (running ? COPPER : ACCENT));
        LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(dp(3), ViewGroup.LayoutParams.MATCH_PARENT);
        rlp.rightMargin = dp(10);
        outer.addView(rail, rlp);

        LinearLayout col = new LinearLayout(this);
        col.setOrientation(VERTICAL);
        col.setPadding(0, dp(2), 0, dp(2));

        LinearLayout head = new LinearLayout(this);
        head.setOrientation(HORIZONTAL);
        head.setGravity(Gravity.CENTER_VERTICAL);
        String stepText = m.toolStep > 0 ? String.format(Locale.US, "STEP %02d", m.toolStep) : "TOOL";
        TextView step = label(stepText, MUTED);
        step.setPadding(0, 0, dp(8), 0);
        head.addView(step);
        TextView title = label(ToolRegistry.label(m.toolName), INK);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        head.addView(title, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        String state;
        if (running) state = "RUNNING";
        else state = m.error ? "FAILED" : "OK";
        if (m.toolElapsed > 0) state += " · " + String.format(Locale.US, "%.1fs", m.toolElapsed / 1000.0);
        TextView st = label(state, m.error ? 0xFFC05A4B : (state.startsWith("RUNNING") ? COPPER : MUTED));
        head.addView(st);
        col.addView(head);

        String cmd = toolCommand(m.toolArgs);
        if (cmd.length() > 0) {
            TextView c = new TextView(this);
            c.setText("$ " + cmd);
            c.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10);
            c.setTypeface(Typeface.MONOSPACE);
            c.setTextColor(0xFF3D493F);
            c.setLineSpacing(dp(2), 1.0f);
            c.setPadding(dp(8), dp(5), dp(8), dp(5));
            c.setBackground(bg(0xFFEDE6D6, 7, 0, 0));
            c.setMaxLines(3);
            c.setEllipsize(android.text.TextUtils.TruncateAt.END);
            c.setTextIsSelectable(true);
            LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            clp.topMargin = dp(5); clp.bottomMargin = dp(4);
            col.addView(c, clp);
        }

        String bodyText = m.content == null ? "" : m.content;
        if (bodyText.startsWith("执行中")) bodyText = Lang.zh(this) ? "等待工具输出…" : "Waiting for output…";
        TextView outLabel = label("OUTPUT", 0xFF9A9486);
        outLabel.setPadding(0, dp(1), 0, dp(1));
        col.addView(outLabel);
        TextView body = new TextView(this);
        body.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10);
        body.setTypeface(Typeface.MONOSPACE);
        body.setTextColor(m.error ? 0xFF8E3F34 : 0xFF4D574C);
        body.setLineSpacing(dp(2), 1.0f);
        body.setText(bodyText);
        body.setPadding(0, dp(2), 0, dp(2));
        body.setMaxLines(10);
        body.setEllipsize(android.text.TextUtils.TruncateAt.END);
        body.setTextIsSelectable(true);
        col.addView(body);
        col.setOnClickListener(v -> {
            MoUi.haptic(v);
            body.setMaxLines(body.getMaxLines() == Integer.MAX_VALUE ? 10 : Integer.MAX_VALUE);
            body.setEllipsize(body.getMaxLines() == Integer.MAX_VALUE ? null : android.text.TextUtils.TruncateAt.END);
            if (body.getMaxLines() == Integer.MAX_VALUE) scrollBottom();
        });

        if (!m.attachments.isEmpty()) addAttachments(col, m.attachments, false);
        outer.addView(col, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        feed.addView(outer);
        updateTraceFab();
        scheduleTraceRefresh();
        return outer;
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
        updateTraceFab();
        scheduleTraceRefresh();
        View v = feed.findViewWithTag("msg-" + m.id);
        if (v == null) return;
        // Rebuild in place: compact cards are cheap and keep state truthful.
        int idx = feed.indexOfChild(v);
        feed.removeView(v);
        View fresh = addToolCard(m);
        feed.removeView(fresh);
        feed.addView(fresh, Math.min(idx, feed.getChildCount()));
    }

    // ── Zorv-style trace drawer: thinking / tools / raw output ────────────
    private final Runnable traceRefresh = () -> { if (traceDialog != null && traceDialog.isShowing()) refreshTrace(); };

    private void scheduleTraceRefresh() {
        if (traceDialog == null || !traceDialog.isShowing()) return;
        ui.removeCallbacks(traceRefresh);
        ui.postDelayed(traceRefresh, 220);
    }

    private ChatMessage currentAssistant() {
        if (streaming != null) return streaming;
        for (int i = messages.size() - 1; i >= 0; i--) {
            ChatMessage m = messages.get(i);
            if ("assistant".equals(m.role)) return m;
        }
        return null;
    }

    private List<ChatMessage> traceTools() {
        List<ChatMessage> out = new ArrayList<>();
        long since = 0;
        for (int i = messages.size() - 1; i >= 0; i--) {
            ChatMessage m = messages.get(i);
            String c = m.content == null ? "" : m.content;
            if ("user".equals(m.role) && (m.toolName == null || m.toolName.length() == 0) && !c.startsWith("[")) {
                since = m.time;
                break;
            }
        }
        for (ChatMessage m : messages) {
            if (m.toolName != null && m.toolName.length() > 0 && !"assistant".equals(m.role) && m.time >= since) out.add(m);
        }
        return out;
    }

    private int traceStepCount(ChatMessage cur, List<ChatMessage> tools) {
        int n = tools.size();
        if (cur != null && cur.thinking != null && cur.thinking.trim().length() > 0) n++;
        if (cur != null && cur.content != null && cur.content.trim().length() > 0) n++;
        return n;
    }

    private void updateTraceFab() {
        if (traceFab == null) return;
        ChatMessage cur = currentAssistant();
        int n = traceStepCount(cur, traceTools());
        if (busy) {
            traceFab.setVisibility(View.VISIBLE);
            traceFab.setText(n > 0
                    ? "● " + (Lang.zh(this) ? "思考 · " + n : "TRACE · " + n)
                    : "● " + (Lang.zh(this) ? "思考中…" : "THINKING…"));
        } else if (n > 0) {
            traceFab.setVisibility(View.VISIBLE);
            traceFab.setText((Lang.zh(this) ? "思考 · " : "TRACE · ") + n);
        } else {
            traceFab.setVisibility(View.GONE);
        }
    }

    private void openTrace() {
        if (traceDialog != null && traceDialog.isShowing()) { refreshTrace(); return; }
        Dialog d = new Dialog(this);
        d.requestWindowFeature(Window.FEATURE_NO_TITLE);
        LinearLayout sheet = new LinearLayout(this);
        sheet.setOrientation(VERTICAL);
        sheet.setBackground(topBg(CARD, 22));
        sheet.setPadding(0, dp(6), 0, 0);

        View grab = new View(this);
        grab.setBackground(bg(0xFFD8D1C2, 3, 0, 0));
        LinearLayout.LayoutParams glp = new LinearLayout.LayoutParams(dp(38), dp(4));
        glp.gravity = Gravity.CENTER_HORIZONTAL;
        glp.topMargin = dp(4); glp.bottomMargin = dp(8);
        sheet.addView(grab, glp);

        LinearLayout head = new LinearLayout(this);
        head.setOrientation(HORIZONTAL);
        head.setGravity(Gravity.CENTER_VERTICAL);
        head.setPadding(dp(18), 0, dp(12), dp(6));
        LinearLayout titles = new LinearLayout(this);
        titles.setOrientation(VERTICAL);
        titles.addView(label("AGENT TRACE", COPPER));
        TextView title = new TextView(this);
        title.setText(Lang.zh(this) ? "思考与执行" : "Thinking & Execution");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 22);
        title.setTypeface(Typeface.create("serif", Typeface.BOLD));
        title.setTextColor(INK);
        title.setIncludeFontPadding(false);
        title.setPadding(0, dp(3), 0, dp(3));
        titles.addView(title);
        traceSummary = new TextView(this);
        traceSummary.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10);
        traceSummary.setTextColor(MUTED);
        traceSummary.setTypeface(Typeface.MONOSPACE);
        titles.addView(traceSummary);
        head.addView(titles, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        head.addView(icon(MoIcon.CLOSE, MUTED, () -> { Dialog dd = traceDialog; if (dd != null) dd.dismiss(); }));
        sheet.addView(head);

        LinearLayout tabs = new LinearLayout(this);
        tabs.setOrientation(HORIZONTAL);
        tabs.setPadding(dp(14), dp(4), dp(14), 0);
        String[] names = Lang.zh(this)
                ? new String[]{"思考过程", "工具调用", "原始输出"}
                : new String[]{"THINKING", "TOOLS", "RAW"};
        for (int i = 0; i < 3; i++) {
            final int idx = i;
            TextView tab = new TextView(this);
            tab.setText(names[i]);
            tab.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
            tab.setGravity(Gravity.CENTER);
            tab.setPadding(0, dp(9), 0, dp(9));
            tab.setOnClickListener(v -> { MoUi.haptic(v); switchTraceTab(idx); });
            traceTabs[i] = tab;
            tabs.addView(tab, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        }
        sheet.addView(tabs);
        View tabLine = new View(this);
        tabLine.setBackgroundColor(LINE);
        sheet.addView(tabLine, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(1)));

        traceScroll = new ScrollView(this);
        traceScroll.setFillViewport(false);
        traceScroll.setClipToPadding(false);
        traceScroll.setVerticalScrollBarEnabled(false);
        traceBody = new LinearLayout(this);
        traceBody.setOrientation(VERTICAL);
        traceBody.setPadding(dp(16), dp(12), dp(16), dp(22));
        traceScroll.addView(traceBody, new ScrollView.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        sheet.addView(traceScroll, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        d.setContentView(sheet);
        d.setOnDismissListener(dd -> {
            traceDialog = null; traceBody = null; traceScroll = null; traceSummary = null;
        });
        traceDialog = d;
        d.show();
        Window w = d.getWindow();
        if (w != null) {
            w.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            w.setGravity(Gravity.BOTTOM);
            w.setLayout(ViewGroup.LayoutParams.MATCH_PARENT,
                    Math.max(dp(360), (int) (getResources().getDisplayMetrics().heightPixels * 0.82f)));
            w.addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
            w.setDimAmount(0.42f);
        }
        switchTraceTab(0);
    }

    private void switchTraceTab(int idx) {
        traceTab = idx;
        for (int i = 0; i < 3; i++) {
            TextView t = traceTabs[i];
            if (t == null) continue;
            boolean on = i == idx;
            t.setTextColor(on ? ACCENT : MUTED);
            t.setTypeface(Typeface.MONOSPACE, on ? Typeface.BOLD : Typeface.NORMAL);
            t.setBackground(on ? bg(0xFFEDF2ED, 0, 0, 0) : null);
        }
        refreshTrace();
    }

    private void refreshTrace() {
        if (traceBody == null || traceDialog == null || !traceDialog.isShowing()) return;
        int keepY = traceScroll == null ? 0 : traceScroll.getScrollY();
        traceBody.removeAllViews();
        ChatMessage cur = currentAssistant();
        List<ChatMessage> tools = traceTools();
        if (traceSummary != null) {
            int n = traceStepCount(cur, tools);
            traceSummary.setText((busy ? (Lang.zh(this) ? "执行中" : "RUNNING") : (Lang.zh(this) ? "本轮完成" : "COMPLETE"))
                    + " · " + n + (Lang.zh(this) ? " 步" : " steps"));
        }
        if (traceTab == 0) traceThoughtTab(cur, tools);
        else if (traceTab == 1) traceToolsTab(tools);
        else traceRawTab(cur, tools);
        if (traceScroll != null) {
            final int y = keepY;
            traceScroll.post(() -> traceScroll.scrollTo(0, y));
        }
    }

    private void traceThoughtTab(ChatMessage cur, List<ChatMessage> tools) {
        String thinking = cur == null || cur.thinking == null ? "" : cur.thinking.trim();
        String answer = cur == null || cur.content == null ? "" : cur.content.trim();
        int total = traceStepCount(cur, tools);
        if (total == 0) {
            traceBody.addView(traceEmpty(Lang.zh(this) ? "本轮还没有思考或工具记录。" : "No thinking or tool records yet."));
            return;
        }
        int done = 0;
        for (ChatMessage t : tools) if (!isToolRunning(t)) done++;
        if (thinking.length() > 0 && !busy) done++;
        if (answer.length() > 0 && !busy) done++;
        traceBody.addView(traceChainHeader(done, total, busy));

        if (thinking.length() > 0) {
            traceBody.addView(traceStepCard("THINK", Lang.zh(this) ? "模型推理" : "Model reasoning",
                    thinking, busy ? 1 : 2, null, false));
        }
        for (ChatMessage t : tools) {
            String body = isToolRunning(t)
                    ? (Lang.zh(this) ? "执行中…" : "Running…")
                    : (t.content == null ? "" : t.content);
            traceBody.addView(traceStepCard("TOOL" + (t.toolStep > 0 ? " " + String.format(Locale.US, "%02d", t.toolStep) : ""),
                    ToolRegistry.label(t.toolName), body, t.error ? 3 : (isToolRunning(t) ? 1 : 2), t, false));
        }
        if (answer.length() > 0) {
            traceBody.addView(traceStepCard("OUTPUT", Lang.zh(this) ? "最终回答" : "Final answer",
                    answer, busy ? 1 : 2, null, false));
        }
    }

    private void traceToolsTab(List<ChatMessage> tools) {
        if (tools.isEmpty()) {
            traceBody.addView(traceEmpty(Lang.zh(this) ? "本轮还没有工具调用。" : "No tool calls this turn."));
            return;
        }
        traceBody.addView(traceSmallLabel(Lang.zh(this)
                ? "共 " + tools.size() + " 次调用 · 点击展开参数与结果"
                : tools.size() + " calls · tap to expand arguments and result"));
        for (ChatMessage t : tools) traceBody.addView(traceToolRecord(t));
    }

    private void traceRawTab(ChatMessage cur, List<ChatMessage> tools) {
        StringBuilder b = new StringBuilder();
        if (cur != null && cur.thinking != null && cur.thinking.trim().length() > 0) {
            b.append("[thinking]\n").append(cur.thinking.trim()).append("\n\n");
        }
        if (cur != null && cur.content != null && cur.content.trim().length() > 0) {
            b.append("[assistant]\n").append(cur.content.trim()).append("\n\n");
        }
        for (ChatMessage t : tools) {
            b.append("[").append(t.toolName).append("] STEP ")
                    .append(String.format(Locale.US, "%02d", Math.max(1, t.toolStep))).append("\n");
            String cmd = toolCommand(t.toolArgs);
            if (cmd.length() > 0) b.append("$ ").append(cmd).append("\n");
            if (t.toolArgs != null && t.toolArgs.trim().length() > 0) b.append(prettyArgs(t.toolArgs)).append("\n");
            b.append(t.content == null ? "" : t.content).append("\n\n");
        }
        if (b.length() == 0) {
            traceBody.addView(traceEmpty(Lang.zh(this) ? "本轮没有原始输出。" : "No raw output this turn."));
            return;
        }
        TextView raw = new TextView(this);
        raw.setText(b.toString());
        raw.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10);
        raw.setTypeface(Typeface.MONOSPACE);
        raw.setTextColor(0xFF4D544B);
        raw.setLineSpacing(dp(2), 1.0f);
        raw.setTextIsSelectable(true);
        raw.setPadding(dp(11), dp(10), dp(11), dp(10));
        raw.setBackground(bg(0xFFF0EADB, 10, LINE, 1));
        traceBody.addView(raw);
    }

    private View traceChainHeader(int done, int total, boolean running) {
        LinearLayout card = new LinearLayout(this);
        card.setOrientation(HORIZONTAL);
        card.setGravity(Gravity.CENTER_VERTICAL);
        card.setPadding(dp(12), dp(10), dp(12), dp(10));
        card.setBackground(bg(0xFFEDF2ED, 12, 0, 0));
        TextView spark = new TextView(this);
        spark.setText("✦");
        spark.setTextSize(TypedValue.COMPLEX_UNIT_SP, 17);
        spark.setTextColor(COPPER);
        spark.setGravity(Gravity.CENTER);
        card.addView(spark, new LinearLayout.LayoutParams(dp(32), dp(32)));
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(VERTICAL);
        col.setPadding(dp(7), 0, 0, 0);
        TextView title = new TextView(this);
        title.setText(Lang.zh(this) ? "Agent 思考链" : "Agent thought chain");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(INK);
        col.addView(title);
        TextView sub = new TextView(this);
        sub.setText(done + "/" + total + (Lang.zh(this) ? " 步 · " : " steps · ")
                + (running ? (Lang.zh(this) ? "进行中" : "running") : (Lang.zh(this) ? "已完成" : "complete")));
        sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10);
        sub.setTextColor(MUTED);
        sub.setPadding(0, dp(2), 0, 0);
        col.addView(sub);
        card.addView(col, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = dp(8);
        card.setLayoutParams(lp);
        return card;
    }

    private View traceStepCard(String code, String title, String body, int status, ChatMessage tool, boolean raw) {
        int dot = status == 3 ? 0xFFC05A4B : status == 1 ? COPPER : ACCENT;
        LinearLayout card = new LinearLayout(this);
        card.setOrientation(VERTICAL);
        card.setPadding(dp(11), dp(9), dp(11), dp(9));
        card.setBackground(bg(0xFFFBF8F0, 10, LINE, 1));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = dp(6);

        LinearLayout head = new LinearLayout(this);
        head.setOrientation(HORIZONTAL);
        head.setGravity(Gravity.CENTER_VERTICAL);
        TextView statusDot = new TextView(this);
        statusDot.setText(status == 2 ? "●" : status == 3 ? "●" : "●");
        statusDot.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        statusDot.setTextColor(dot);
        head.addView(statusDot, new LinearLayout.LayoutParams(dp(14), ViewGroup.LayoutParams.WRAP_CONTENT));
        TextView codeView = label(code, MUTED);
        head.addView(codeView, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        TextView titleView = new TextView(this);
        titleView.setText(title == null ? "" : title);
        titleView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        titleView.setTypeface(Typeface.DEFAULT_BOLD);
        titleView.setTextColor(status == 3 ? 0xFFC05A4B : INK);
        titleView.setSingleLine(true);
        titleView.setEllipsize(android.text.TextUtils.TruncateAt.END);
        titleView.setPadding(dp(8), 0, 0, 0);
        head.addView(titleView, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        TextView state = label(status == 1 ? "RUNNING" : status == 3 ? "FAILED" : "OK", dot);
        head.addView(state);
        card.addView(head);

        if (tool != null) {
            String cmd = toolCommand(tool.toolArgs);
            if (cmd.length() > 0) {
                TextView c = new TextView(this);
                c.setText("$ " + cmd);
                c.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10);
                c.setTypeface(Typeface.MONOSPACE);
                c.setTextColor(0xFF536B5F);
                c.setPadding(0, dp(5), 0, 0);
                c.setSingleLine(false);
                c.setMaxLines(2);
                c.setEllipsize(android.text.TextUtils.TruncateAt.END);
                card.addView(c);
            }
        }

        TextView bodyView = new TextView(this);
        String text = body == null ? "" : body.trim();
        bodyView.setText(text);
        bodyView.setTextSize(TypedValue.COMPLEX_UNIT_SP, raw ? 10 : 11);
        bodyView.setTypeface(raw ? Typeface.MONOSPACE : Typeface.DEFAULT);
        bodyView.setTextColor(0xFF5D6357);
        bodyView.setLineSpacing(dp(2), 1.0f);
        bodyView.setTextIsSelectable(true);
        bodyView.setPadding(0, dp(5), 0, 0);
        bodyView.setMaxLines(6);
        bodyView.setEllipsize(android.text.TextUtils.TruncateAt.END);
        card.addView(bodyView);

        TextView hint = label(Lang.zh(this) ? "展开全文" : "EXPAND", 0xFF9A9486);
        hint.setPadding(0, dp(5), 0, 0);
        card.addView(hint);
        card.setOnClickListener(v -> {
            MoUi.haptic(v);
            boolean full = bodyView.getMaxLines() != Integer.MAX_VALUE;
            bodyView.setMaxLines(full ? Integer.MAX_VALUE : 6);
            bodyView.setEllipsize(full ? null : android.text.TextUtils.TruncateAt.END);
            hint.setText(full ? (Lang.zh(this) ? "收起" : "COLLAPSE") : (Lang.zh(this) ? "展开全文" : "EXPAND"));
        });
        card.setLayoutParams(lp);
        return card;
    }

    private View traceToolRecord(ChatMessage m) {
        boolean running = isToolRunning(m);
        int color = m.error ? 0xFFC05A4B : running ? COPPER : ACCENT;
        LinearLayout card = new LinearLayout(this);
        card.setOrientation(VERTICAL);
        card.setPadding(dp(11), dp(9), dp(11), dp(9));
        card.setBackground(bg(CARD, 10, LINE, 1));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = dp(6);

        LinearLayout head = new LinearLayout(this);
        head.setOrientation(HORIZONTAL);
        head.setGravity(Gravity.CENTER_VERTICAL);
        TextView badge = new TextView(this);
        badge.setText(m.error ? "×" : running ? "•" : "✓");
        badge.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        badge.setGravity(Gravity.CENTER);
        badge.setTextColor(0xFFFFFFFF);
        badge.setBackground(bg(color, 999, 0, 0));
        head.addView(badge, new LinearLayout.LayoutParams(dp(22), dp(22)));
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(VERTICAL);
        col.setPadding(dp(8), 0, dp(6), 0);
        TextView name = new TextView(this);
        name.setText(ToolRegistry.label(m.toolName));
        name.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        name.setTypeface(Typeface.DEFAULT_BOLD);
        name.setTextColor(INK);
        name.setSingleLine(true);
        name.setEllipsize(android.text.TextUtils.TruncateAt.END);
        col.addView(name);
        TextView meta = label("STEP " + String.format(Locale.US, "%02d", Math.max(1, m.toolStep)) + " · "
                + new SimpleDateFormat("HH:mm:ss", Locale.US).format(new Date(m.time)), MUTED);
        meta.setPadding(0, dp(2), 0, 0);
        col.addView(meta);
        head.addView(col, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        String state = running ? "RUNNING" : m.error ? "FAILED" : "OK";
        if (!running && m.toolElapsed > 0) state += String.format(Locale.US, " · %.1fs", m.toolElapsed / 1000.0);
        head.addView(label(state, color));
        card.addView(head);

        TextView hint = label(Lang.zh(this) ? "展开参数与结果" : "EXPAND ARGS & RESULT", 0xFF9A9486);
        hint.setPadding(0, dp(6), 0, 0);
        card.addView(hint);

        LinearLayout detail = new LinearLayout(this);
        detail.setOrientation(VERTICAL);
        detail.setVisibility(View.GONE);
        detail.setPadding(0, dp(7), 0, 0);
        String cmd = toolCommand(m.toolArgs);
        if (cmd.length() > 0) {
            detail.addView(traceSmallLabel("COMMAND"));
            TextView cv = new TextView(this);
            cv.setText("$ " + cmd);
            cv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10);
            cv.setTypeface(Typeface.MONOSPACE);
            cv.setTextColor(0xFF536B5F);
            cv.setTextIsSelectable(true);
            cv.setPadding(dp(8), dp(6), dp(8), dp(6));
            cv.setBackground(bg(0xFFEFE9DA, 7, 0, 0));
            LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            clp.bottomMargin = dp(6);
            detail.addView(cv, clp);
        }
        detail.addView(traceSmallLabel(Lang.zh(this) ? "参数" : "ARGUMENTS"));
        TextView args = new TextView(this);
        args.setText(prettyArgs(m.toolArgs));
        args.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10);
        args.setTypeface(Typeface.MONOSPACE);
        args.setTextColor(0xFF5D6357);
        args.setTextIsSelectable(true);
        args.setPadding(dp(8), dp(6), dp(8), dp(6));
        args.setBackground(bg(0xFFEFE9DA, 7, 0, 0));
        LinearLayout.LayoutParams alp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        alp.bottomMargin = dp(6);
        detail.addView(args, alp);
        detail.addView(traceSmallLabel(Lang.zh(this) ? "结果" : "RESULT"));
        TextView result = new TextView(this);
        result.setText(running ? (Lang.zh(this) ? "执行中…" : "Running…") : (m.content == null ? "" : m.content));
        result.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10);
        result.setTypeface(Typeface.MONOSPACE);
        result.setTextColor(m.error ? 0xFFC05A4B : 0xFF5D6357);
        result.setTextIsSelectable(true);
        result.setPadding(dp(8), dp(6), dp(8), dp(6));
        result.setBackground(bg(0xFFEFE9DA, 7, 0, 0));
        detail.addView(result);
        card.addView(detail);
        card.setOnClickListener(v -> {
            MoUi.haptic(v);
            boolean show = detail.getVisibility() != View.VISIBLE;
            detail.setVisibility(show ? View.VISIBLE : View.GONE);
            hint.setText(show ? (Lang.zh(this) ? "收起参数与结果" : "COLLAPSE ARGS & RESULT")
                    : (Lang.zh(this) ? "展开参数与结果" : "EXPAND ARGS & RESULT"));
            if (show) scheduleTraceRefresh();
        });
        card.setLayoutParams(lp);
        return card;
    }

    private TextView traceSmallLabel(String text) {
        TextView t = label(text, 0xFF8A8478);
        t.setPadding(0, dp(1), 0, dp(3));
        return t;
    }

    private View traceEmpty(String text) {
        TextView t = new TextView(this);
        t.setText(text);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        t.setTextColor(MUTED);
        t.setGravity(Gravity.CENTER);
        t.setPadding(dp(8), dp(36), dp(8), dp(36));
        return t;
    }

    private boolean isToolRunning(ChatMessage m) {
        String c = m.content == null ? "" : m.content;
        return c.startsWith("执行中") || c.startsWith("Running");
    }

    private String prettyArgs(String raw) {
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
                    GradientDrawable g = bg(0xFFE8E1D2, 12, 0, 0);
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
                        play.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10);
                        play.setTextColor(0xFFF5F1E6);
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
            chip.setBackground(bg(onDark ? 0x33FFFFFF : 0xFFF4EFE3, 10, 0, 0));
            TextView title = new TextView(this);
            title.setText(kindLabel(a) + "  " + a.name);
            title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10);
            title.setTextColor(onDark ? 0xFFF5F1E6 : INK);
            title.setSingleLine(true);
            title.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);
            chip.addView(title);
            TextView meta = new TextView(this);
            meta.setText(Attachment.human(a.size) + (a.text != null && a.text.length() > 0 ? " · 可读文本 " + a.text.length() + " 字" : ""));
            meta.setTextSize(TypedValue.COMPLEX_UNIT_SP, 9);
            meta.setTextColor(onDark ? 0xFFC9C4B7 : MUTED);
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
        new AlertDialog.Builder(this)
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
            runOnUiThread(() -> new AlertDialog.Builder(this)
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
        kicker.setTextSize(TypedValue.COMPLEX_UNIT_SP, 9);
        kicker.setTextColor(COPPER);
        kicker.setLetterSpacing(0.14f);
        kicker.setTypeface(Typeface.MONOSPACE);
        box.addView(kicker);

        TextView hero = new TextView(this);
        hero.setText(Lang.zh(this) ? "让 Agent\n动手。" : "Give it\nsomething to do.");
        hero.setTextSize(TypedValue.COMPLEX_UNIT_SP, 34);
        hero.setTextColor(INK);
        hero.setTypeface(Typeface.create("serif", Typeface.BOLD));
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
            t1.setTypeface(Typeface.create("serif", Typeface.BOLD));
            TextView t2 = new TextView(this);
            t2.setText(pair[1]);
            t2.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10);
            t2.setTextColor(MUTED);
            t2.setPadding(0, dp(2), 0, 0);
            chip.addView(t1); chip.addView(t2);
            chip.setOnClickListener(v -> {
                MoUi.haptic(v);
                input.setText(pair[1]);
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

    private void confirmClear() {
        new AlertDialog.Builder(this)
                .setTitle(Lang.zh(this) ? "清空对话？" : "Clear conversation?")
                .setMessage(Lang.zh(this) ? "本地记录会删除，设备上的文件保留。" : "Local transcript is deleted; files on device stay.")
                .setNegativeButton(Lang.zh(this) ? "取消" : "Cancel", null)
                .setPositiveButton(Lang.zh(this) ? "清空" : "Clear", (d, w) -> {
                    messages.clear();
                    ChatStore.clear(this);
                    renderHistory();
                }).show();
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
