package dev.motoko.lts;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.TextUtils;
import android.text.style.ForegroundColorSpan;
import android.text.style.StyleSpan;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * The agent surface: a transcript that can drive the same Motoko userland as the terminal.
 * Commands are real fenced blocks; when run, output is read from a proot shell. The
 * interface stays deliberately close to a terminal, never a generic chat app.
 */
public class AgentActivity extends Activity {
    private static final Pattern FENCE = Pattern.compile(
            "(?s)```(?:sh|bash|shell|zsh)?\\s*\\n(.*?)```", Pattern.CASE_INSENSITIVE);

    private final Handler ui = new Handler(Looper.getMainLooper());
    private final ExecutorService worker = Executors.newSingleThreadExecutor();
    private final List<ChatMessage> messages = new ArrayList<>();

    private LinearLayout messageBox;
    private ScrollView scroll;
    private EditText input;
    private TextView send, status, modelStatus;
    private AiConfig cfg;
    private AiClient client;
    private Bootstrap bs;
    private ShellRunner runner;
    private ChatMessage streaming;
    private MessageView streamingView;
    private View emptyView;
    private boolean busy;
    private boolean shellReady;
    private boolean destroyed;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_HIDDEN
                | WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
        cfg = AiConfig.load(this);
        client = new AiClient();
        KeepAliveService.ensureChannel(this);
        if (Prefs.keepAlive(this)) KeepAliveService.start(this);
        bs = new Bootstrap(this);
        runner = new ShellRunner(this, bs);
        build();
        load();
        prepareShell();
    }

    private boolean zh() { return Lang.zh(this); }
    private String t(String zh, String en) { return Lang.t(this, zh, en); }

    private void build() {
        LinearLayout root = MoUi.root(this);
        root.setPadding(dp(16), dp(8), dp(16), dp(4));

        // header
        LinearLayout head = new LinearLayout(this);
        head.setOrientation(LinearLayout.VERTICAL);
        LinearLayout top = new LinearLayout(this);
        top.setOrientation(LinearLayout.HORIZONTAL);
        top.setGravity(Gravity.CENTER_VERTICAL);
        TextView back = MoUi.text(this, t("‹ 终端", "‹ terminal"), MoUi.INK2, 10f, false);
        back.setPadding(0, dp(7), dp(12), dp(7));
        back.setClickable(true);
        back.setOnClickListener(v -> { MoUi.haptic(v); finish(); });
        top.addView(back);
        LinearLayout kick = new LinearLayout(this);
        kick.setGravity(Gravity.CENTER_VERTICAL);
        TextView k = MoUi.micro(this, "MOAGENT / AGENT", MoUi.COPPER);
        kick.addView(k);
        View dot = new View(this);
        dot.setBackgroundColor(MoUi.GREEN);
        LinearLayout.LayoutParams dlp = new LinearLayout.LayoutParams(dp(4), dp(4));
        dlp.leftMargin = dp(7);
        kick.addView(dot, dlp);
        dot.setAlpha(0.3f);
        dot.animate().alpha(1f).setDuration(800).withEndAction(
                () -> dot.animate().alpha(0.3f).setDuration(1000).withEndAction(
                        () -> dot.animate().alpha(1f).setDuration(800).start()).start()).start();
        top.addView(kick, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        TextView config = MoUi.action(this, t("配置", "cfg"), false, this::openConfig);
        top.addView(config);
        TextView clear = MoUi.action(this, t("清空", "clr"), false, this::clear);
        top.addView(clear);
        head.addView(top);

        TextView title = MoUi.text(this, t("代理", "agent"), MoUi.INK, 27f, false);
        title.setPadding(0, dp(11), 0, 0);
        head.addView(title);
        modelStatus = MoUi.text(this, t("模型  ", "model  ")
                + (cfg.configured() ? cfg.model : t("未配置", "not configured")),
                cfg.configured() ? MoUi.GREEN : MoUi.YELLOW, 10f, false);
        modelStatus.setPadding(0, dp(4), 0, 0);
        head.addView(modelStatus);
        View rule = new View(this);
        rule.setBackgroundColor(MoUi.LINE2);
        LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(1));
        rlp.topMargin = dp(11);
        head.addView(rule, rlp);
        root.addView(head);

        // transcript
        messageBox = new LinearLayout(this);
        messageBox.setOrientation(LinearLayout.VERTICAL);
        messageBox.setPadding(0, dp(8), 0, dp(12));
        scroll = MoUi.scroll(this, messageBox);
        scroll.setOnTouchListener(new View.OnTouchListener() {
            private float y;
            @Override public boolean onTouch(View v, MotionEvent e) {
                if (e.getAction() == MotionEvent.ACTION_DOWN) y = e.getY();
                if (e.getAction() == MotionEvent.ACTION_UP && Math.abs(e.getY() - y) < dp(6)) focusInput(false);
                return false;
            }
        });
        root.addView(scroll, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        // input: a command line, not a composer widget
        View inputRule = new View(this);
        inputRule.setBackgroundColor(MoUi.LINE2);
        root.addView(inputRule, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(1)));

        LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setPadding(0, dp(7), 0, dp(5));
        TextView prompt = MoUi.text(this, "›", MoUi.GREEN, 18f, true);
        prompt.setPadding(0, 0, dp(7), 0);
        prompt.setGravity(Gravity.CENTER);
        bar.addView(prompt);
        input = MoUi.field(this, t("让终端执行任务…", "ask the terminal…"), "", false);
        input.setSingleLine(false);
        input.setMaxLines(4);
        input.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE
                | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        input.setImeOptions(EditorInfo.IME_ACTION_SEND | EditorInfo.IME_FLAG_NO_EXTRACT_UI);
        input.setOnEditorActionListener((v, actionId, event) -> {
            if (actionId == EditorInfo.IME_ACTION_SEND
                    || (event != null && event.getAction() == KeyEvent.ACTION_DOWN
                    && event.getKeyCode() == KeyEvent.KEYCODE_ENTER
                    && !event.isShiftPressed())) {
                sendOrStop();
                return true;
            }
            return false;
        });
        input.setFocusable(false);
        input.setFocusableInTouchMode(false);
        input.setOnTouchListener((v, e) -> {
            if (e.getAction() == MotionEvent.ACTION_DOWN) {
                input.setFocusableInTouchMode(true);
                input.setFocusable(true);
                input.requestFocus();
                InputMethodManager imm = (InputMethodManager) getSystemService(INPUT_METHOD_SERVICE);
                if (imm != null) imm.showSoftInput(input, InputMethodManager.SHOW_IMPLICIT);
            }
            return false;
        });
        input.setOnFocusChangeListener((v, has) -> {
            if (has) scrollDown();
        });
        bar.addView(input, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        send = MoUi.action(this, t("发送", "send"), true, this::sendOrStop);
        bar.addView(send);
        root.addView(bar);

        LinearLayout hint = new LinearLayout(this);
        hint.setGravity(Gravity.CENTER_VERTICAL);
        status = MoUi.text(this, t("rootfs  启动中", "rootfs  booting"), MoUi.MUTED, 9f, false);
        hint.addView(status, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        TextView glyph = MoUi.text(this, t("↵ 发送  ·  代理在 rootfs 中执行", "↵ send  ·  agent runs in rootfs"), MoUi.FAINT, 9f, false);
        hint.addView(glyph);
        hint.setPadding(0, 0, 0, dp(5));
        root.addView(hint);

        setContentView(root);
        root.setFocusableInTouchMode(true);
        root.requestFocus();
        hideKeyboardOnLaunch();
    }

    private void prepareShell() {
        worker.execute(() -> {
            try {
                bs.ensure(text -> {});
                shellReady = true;
                ui.post(() -> {
                    status.setText(t("rootfs  就绪  ·  proot", "rootfs  ready  ·  proot"));
                    status.setTextColor(MoUi.GREEN_DIM);
                });
            } catch (Exception e) {
                ui.post(() -> {
                    status.setText(t("rootfs  不可用", "rootfs  unavailable"));
                    status.setTextColor(MoUi.RED);
                });
            }
        });
    }

    private void load() {
        messages.clear();
        messages.addAll(ChatStore.current(this).messages);
        messageBox.removeAllViews();
        if (messages.isEmpty()) {
            renderEmpty();
            return;
        }
        for (ChatMessage m : messages) {
            if (m.hidden) continue;
            MessageView mv = new MessageView(m);
            messageBox.addView(mv.view);
            render(mv, m, false);
        }
        scrollDown();
    }

    private void renderEmpty() {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(0, dp(26), 0, dp(18));
        TextView mark = MoUi.serif(this, "A", MoUi.COPPER, 52f);
        mark.setAlpha(0.9f);
        box.addView(mark);
        TextView h = MoUi.text(this, t("代理就绪", "AGENT READY"), MoUi.INK, 16f, false);
        h.setLetterSpacing(0.1f);
        h.setPadding(0, dp(4), 0, dp(6));
        box.addView(h);
        TextView p = MoUi.text(this, t("给代理一个任务。它会在 Motoko 用户态里执行真实命令，\n"
                + "读取输出并继续处理；终端始终在下面。",
                "Ask for a task. The agent can run real commands in the Motoko userland,\n"
                + "read the output, and continue. The terminal is still underneath."),
                MoUi.MUTED, 11f, false);
        p.setLineSpacing(dp(3), 1.0f);
        box.addView(p);
        LinearLayout sug = new LinearLayout(this);
        sug.setOrientation(LinearLayout.HORIZONTAL);
        sug.setPadding(0, dp(16), 0, 0);
        String[] labels = {t("检查系统", "inspect system"), t("安装 figlet", "install figlet"),
                t("磁盘占用", "disk usage")};
        String[] prompts = zh() ? new String[]{
                "检查当前系统的 CPU、内存和磁盘，并用一句话总结。",
                "用 apt 安装 figlet，然后运行 figlet MoAgent 验证。",
                "检查 /root 和 /sdcard 的空间占用，找出最大的三个目录。"
        } : new String[]{
                "Inspect this system's CPU, memory and disk, then summarize in one sentence.",
                "Install figlet with apt, then run figlet MoAgent to verify it.",
                "Check space usage under /root and /sdcard; find the three largest directories."
        };
        for (int i = 0; i < labels.length; i++) {
            final String promptText = prompts[i];
            TextView b = MoUi.choice(this, labels[i], false, () -> {
                input.setText(promptText);
                input.setSelection(input.length());
                sendOrStop();
            });
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.rightMargin = dp(4);
            sug.addView(b, lp);
        }
        box.addView(sug);
        messageBox.addView(box);
        emptyView = box;
        MoUi.reveal(box, 0);
    }

    private void sendOrStop() {
        if (busy) {
            client.cancel();
            busy = false;
            send.setText(t("发送", "SEND"));
            status.setText(t("已停止  ·  ^C", "stopped  ·  ^C"));
            status.setTextColor(MoUi.RED);
            return;
        }
        if (!cfg.configured()) {
            toast(t("先配置模型", "Configure a model first"));
            openConfig();
            return;
        }
        String text = input.getText().toString().trim();
        if (text.length() == 0) return;
        input.setText("");
        if (emptyView != null) { messageBox.removeView(emptyView); emptyView = null; }
        ChatMessage user = new ChatMessage("user", text);
        messages.add(user);
        MessageView uv = new MessageView(user);
        messageBox.addView(uv.view);
        render(uv, user, false);
        save();
        scrollDown();
        stream();
    }

    private void stream() {
        busy = true;
        send.setText(t("停止", "stop"));
        send.setTextColor(MoUi.RED);
        status.setText(t("流式输出  ·  ", "streaming  ·  ") + cfg.model);
        status.setTextColor(MoUi.YELLOW);
        streaming = new ChatMessage("assistant", "");
        messages.add(streaming);
        streamingView = new MessageView(streaming);
        messageBox.addView(streamingView.view);
        render(streamingView, streaming, false);
        AiConfig request = cfg.copy();
        request.systemPrompt = request.systemPrompt == null ? "" : request.systemPrompt;
        if (zh()) request.systemPrompt = request.systemPrompt.replace("Always answer in English.", "回答使用中文。");
        else request.systemPrompt = request.systemPrompt.replace("回答使用中文。", "Always answer in English.");
        client.stream(request, messages, new AiClient.Listener() {
            @Override public void onDelta(String text) {
                if (destroyed) return;
                streaming.content += text;
                renderStreaming(streamingView, streaming);
                scrollDown();
            }

            @Override public void onThinking(String text) {
                if (destroyed) return;
                if (streaming.thinking == null) streaming.thinking = "";
                streaming.thinking += text;
                renderStreaming(streamingView, streaming);
            }

            @Override public void onDone() {
                if (destroyed) return;
                finishStream(false);
            }

            @Override public void onError(String message) {
                if (destroyed || streaming == null) return;
                ChatMessage failed = streaming;
                MessageView failedView = streamingView;
                busy = false;
                send.setText(t("发送", "send"));
                send.setTextColor(MoUi.GREEN);
                failed.error = true;
                if (TextUtils.isEmpty(failed.content)) failed.content = message;
                else failed.content += "\n\n" + message;
                render(failedView, failed, false);
                status.setText(t("错误  ·  ", "error  ·  ") + MoUi.ellipsis(message, 52));
                status.setTextColor(MoUi.RED);
                save();
                streaming = null;
                streamingView = null;
            }
        });
    }

    private void finishStream(boolean error) {
        if (!busy && streaming == null) return;
        busy = false;
        send.setText(t("发送", "send"));
        send.setTextColor(MoUi.GREEN);
        if (streaming == null) return;
        if (!error) {
            status.setText(t("就绪  ·  ", "ready  ·  ") + cfg.model);
            status.setTextColor(MoUi.GREEN_DIM);
        }
        render(streamingView, streaming, !error);
        streaming = null;
        streamingView = null;
        save();
        scrollDown();
    }

    private void renderStreaming(MessageView mv, ChatMessage m) {
        mv.body.removeAllViews();
        TextView t = MoUi.text(this, m.content == null ? "" : m.content, MoUi.INK, 13f, false);
        t.setLineSpacing(dp(3), 1.0f);
        mv.body.addView(t);
        TextView cursor = MoUi.text(this, "▍", MoUi.GREEN, 13f, false);
        cursor.setAlpha(0.4f);
        mv.body.addView(cursor);
        cursor.animate().alpha(1f).setDuration(420).withEndAction(
                () -> cursor.animate().alpha(0.2f).setDuration(420).start()).start();
        if (m.thinking != null && m.thinking.length() > 0) {
            mv.showThinking(m.thinking);
        }
    }

    private void render(MessageView mv, ChatMessage m, boolean allowAutoRun) {
        mv.body.removeAllViews();
        if ("tool".equals(m.role)) {
            mv.renderTerminal(m.content);
            return;
        }
        if ("assistant".equals(m.role)) {
            renderRich(mv.body, m.content == null ? "" : m.content, allowAutoRun);
            if (m.thinking != null && m.thinking.length() > 0) mv.showThinking(m.thinking);
            if (m.error) mv.label.setTextColor(MoUi.RED);
        } else {
            TextView t = MoUi.text(this, m.content == null ? "" : m.content, MoUi.INK, 13f, false);
            t.setLineSpacing(dp(3), 1.0f);
            mv.body.addView(t);
        }
    }

    /** Split assistant text into prose and real command blocks. */
    private void renderRich(LinearLayout parent, String text, boolean allowAutoRun) {
        Matcher m = FENCE.matcher(text == null ? "" : text);
        int last = 0;
        while (m.find()) {
            String before = text.substring(last, m.start());
            if (before.trim().length() > 0) addProse(parent, before.trim());
            String cmd = m.group(1) == null ? "" : m.group(1).trim();
            if (cmd.length() > 0) addCommand(parent, cmd, allowAutoRun);
            last = m.end();
        }
        String rest = text.substring(last);
        if (rest.trim().length() > 0) addProse(parent, rest.trim());
        if (last == 0 && text.trim().length() == 0) addProse(parent, " ");
    }

    private void addProse(LinearLayout parent, String text) {
        SpannableStringBuilder sb = new SpannableStringBuilder();
        StringBuilder clean = new StringBuilder();
        java.util.List<int[]> spans = new ArrayList<>();
        int i = 0;
        while (i < text.length()) {
            if (text.startsWith("**", i)) {
                int end = text.indexOf("**", i + 2);
                if (end > i) {
                    int start = clean.length();
                    clean.append(text, i + 2, end);
                    spans.add(new int[]{start, clean.length(), 1});
                    i = end + 2;
                    continue;
                }
            }
            if (text.charAt(i) == '`') {
                int end = text.indexOf('`', i + 1);
                if (end > i) {
                    int start = clean.length();
                    clean.append(text, i + 1, end);
                    spans.add(new int[]{start, clean.length(), 2});
                    i = end + 1;
                    continue;
                }
            }
            clean.append(text.charAt(i));
            i++;
        }
        sb.append(clean);
        for (int[] span : spans) {
            if (span[0] >= span[1]) continue;
            if (span[2] == 1) sb.setSpan(new StyleSpan(Typeface.BOLD), span[0], span[1],
                    Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            else sb.setSpan(new ForegroundColorSpan(MoUi.COPPER), span[0], span[1],
                    Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        }
        TextView t = MoUi.text(this, sb, MoUi.INK, 13f, false);
        t.setLineSpacing(dp(3), 1.0f);
        t.setPadding(0, dp(3), 0, dp(7));
        parent.addView(t);
    }

    private void addCommand(LinearLayout parent, String command, boolean allowAutoRun) {
        CommandBlock block = new CommandBlock(command);
        parent.addView(block.view);
        if (allowAutoRun && cfg.autoRun && cfg.toolsEnabled) {
            block.view.postDelayed(block::run, 280);
        }
    }

    private void save() {
        if (!messages.isEmpty()) {
            ChatStore.Session session = ChatStore.current(this);
            session.messages = messages;
            ChatStore.save(this, session);
        }
    }

    private void clear() {
        if (busy) { toast(t("请先停止当前回合", "stop the current turn first")); return; }
        messages.clear();
        ChatStore.clear(this, ChatStore.current(this).id);
        messageBox.removeAllViews();
        renderEmpty();
        scrollDown();
    }

    private void openConfig() {
        startActivity(new Intent(this, ModelConfigActivity.class));
    }

    @Override protected void onResume() {
        super.onResume();
        cfg = AiConfig.load(this);
        modelStatus.setText(t("模型  ", "model  ")
                + (cfg.configured() ? cfg.model : t("未配置", "not configured")));
        modelStatus.setTextColor(cfg.configured() ? MoUi.GREEN : MoUi.YELLOW);
    }

    private void scrollDown() {
        scroll.post(() -> scroll.fullScroll(View.FOCUS_DOWN));
        scroll.postDelayed(() -> scroll.fullScroll(View.FOCUS_DOWN), 80);
    }

    private void focusInput(boolean keyboard) {
        input.requestFocus();
        if (keyboard) {
            InputMethodManager imm = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
            if (imm != null) imm.showSoftInput(input, InputMethodManager.SHOW_IMPLICIT);
        }
    }

    private void toast(String s) { Toast.makeText(this, s, Toast.LENGTH_SHORT).show(); }

    private int dp(int v) { return MoUi.dp(this, v); }

    @Override public void onBackPressed() {
        if (getCurrentFocus() == input) {
            InputMethodManager imm = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
            if (imm != null) imm.hideSoftInputFromWindow(input.getWindowToken(), 0);
            input.clearFocus();
            return;
        }
        super.onBackPressed();
    }

    @Override protected void onDestroy() {
        destroyed = true;
        if (client != null) client.cancel();
        if (runner != null) runner.cancel();
        worker.shutdownNow();
        super.onDestroy();
    }

    private final class MessageView {
        final LinearLayout view = new LinearLayout(AgentActivity.this);
        final LinearLayout body = new LinearLayout(AgentActivity.this);
        final TextView label;
        final TextView time;
        final TextView think = MoUi.text(AgentActivity.this, "", MoUi.MUTED, 11f, false);
        final LinearLayout thinkBox = new LinearLayout(AgentActivity.this);

        MessageView(ChatMessage m) {
            view.setOrientation(LinearLayout.VERTICAL);
            view.setPadding(0, dp(10), 0, dp(11));
            LinearLayout head = new LinearLayout(AgentActivity.this);
            head.setGravity(Gravity.CENTER_VERTICAL);
            label = MoUi.micro(AgentActivity.this,
                    "assistant".equals(m.role) ? t("代理", "MOAGENT")
                            : ("tool".equals(m.role) ? t("终端", "TERMINAL") : t("你", "YOU")),
                    "assistant".equals(m.role) ? MoUi.COPPER : ("tool".equals(m.role) ? MoUi.GREEN : MoUi.GREEN_DIM));
            label.setLetterSpacing(0.16f);
            head.addView(label, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            time = MoUi.text(AgentActivity.this,
                    m.time > 0 ? new java.text.SimpleDateFormat("HH:mm", java.util.Locale.US).format(new java.util.Date(m.time)) : "",
                    MoUi.FAINT, 9f, false);
            head.addView(time);
            view.addView(head);

            body.setOrientation(LinearLayout.VERTICAL);
            body.setPadding(0, dp(5), 0, 0);
            view.addView(body, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT));

            thinkBox.setOrientation(LinearLayout.VERTICAL);
            thinkBox.setPadding(0, dp(8), 0, 0);
            TextView tl = MoUi.micro(AgentActivity.this, t("思考", "THINK"), MoUi.FAINT);
            tl.setLetterSpacing(0.14f);
            thinkBox.addView(tl);
            thinkBox.addView(think);
            thinkBox.setVisibility(View.GONE);
            view.addView(thinkBox);

            View rule = new View(AgentActivity.this);
            rule.setBackgroundColor(MoUi.LINE);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(1));
            lp.topMargin = dp(9);
            view.addView(rule, lp);
            MoUi.reveal(view, 0);
        }

        void showThinking(String text) {
            think.setText(text.trim());
            thinkBox.setVisibility(View.VISIBLE);
        }

        void renderTerminal(String output) {
            LinearLayout box = new LinearLayout(AgentActivity.this);
            box.setOrientation(LinearLayout.VERTICAL);
            box.setBackground(border(MoUi.GREEN_DIM));
            box.setPadding(dp(10), dp(8), dp(10), dp(8));
            TextView t = MoUi.text(AgentActivity.this, output == null ? "" : output, MoUi.GREEN, 11f, false);
            t.setLineSpacing(dp(2), 1.0f);
            box.addView(t);
            body.addView(box);
        }
    }

    private final class CommandBlock {
        final LinearLayout view = new LinearLayout(AgentActivity.this);
        final TextView code;
        final TextView out;
        final TextView runLabel;
        final TextView state;
        final String command;
        volatile boolean running;

        CommandBlock(String command) {
            this.command = command;
            view.setOrientation(LinearLayout.VERTICAL);
            view.setBackground(border(MoUi.COPPER_DIM));
            view.setPadding(dp(10), dp(7), dp(10), dp(8));
            view.setPadding(dp(10), dp(7), dp(10), dp(8));

            LinearLayout head = new LinearLayout(AgentActivity.this);
            head.setGravity(Gravity.CENTER_VERTICAL);
            TextView tag = MoUi.micro(AgentActivity.this, t("SH · 终端", "SH · TERMINAL"), MoUi.COPPER);
            tag.setLetterSpacing(0.12f);
            head.addView(tag, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            state = MoUi.text(AgentActivity.this, t("排队", "queued"), MoUi.MUTED, 9f, false);
            head.addView(state);
            view.addView(head);

            code = MoUi.text(AgentActivity.this, command, MoUi.INK, 12f, false);
            code.setPadding(0, dp(6), 0, dp(4));
            code.setLineSpacing(dp(2), 1.0f);
            view.addView(code);

            out = MoUi.text(AgentActivity.this, "", MoUi.GREEN, 10f, false);
            out.setLineSpacing(dp(2), 1.0f);
            out.setVisibility(View.GONE);
            view.addView(out);

            LinearLayout actions = new LinearLayout(AgentActivity.this);
            actions.setGravity(Gravity.CENTER_VERTICAL);
            runLabel = MoUi.text(AgentActivity.this, t("运行 ▶", "RUN ▶"), MoUi.GREEN, 10f, true);
            runLabel.setLetterSpacing(0.1f);
            runLabel.setPadding(0, dp(6), dp(14), dp(4));
            runLabel.setClickable(true);
            runLabel.setOnClickListener(v -> { MoUi.haptic(v); run(); });
            actions.addView(runLabel);
            TextView note = MoUi.text(AgentActivity.this, t("命令在 rootfs 中真实执行", "command runs in the real rootfs"), MoUi.FAINT, 9f, false);
            actions.addView(note);
            view.addView(actions);

            view.setPadding(dp(10), dp(7), dp(10), dp(8));
            view.setAlpha(0f);
            view.animate().alpha(1f).setDuration(260).start();
        }

        void run() {
            if (running) return;
            running = true;
            runLabel.setVisibility(View.GONE);
            state.setText(t("运行中", "running"));
            state.setTextColor(MoUi.YELLOW);
            out.setVisibility(View.VISIBLE);
            out.setText("$ " + command + "\n");
            if (cfg.toolsEnabled == false) {
                state.setText(t("工具已关闭", "tool disabled"));
                state.setTextColor(MoUi.RED);
                running = false;
                return;
            }
            worker.execute(() -> {
                int exit = 0;
                try {
                    if (!shellReady) bs.ensure(text -> {});
                    StringBuilder buf = new StringBuilder();
                    exit = runner.run(command, line -> {
                        buf.append(line).append('\n');
                        if (buf.length() > 8000) buf.delete(0, buf.length() - 8000);
                        ui.post(() -> {
                            out.setText("$ " + command + "\n" + buf.toString());
                            scrollDown();
                        });
                    });
                    final int code = exit;
                    final String snapshot = buf.toString();
                    ui.post(() -> {
                        if (snapshot.trim().length() == 0) out.setText("$ " + command + "\n");
                        out.append((snapshot.endsWith("\n") || snapshot.length() == 0 ? "" : "\n")
                                + "[exit " + code + "]");
                        state.setText(t("退出 ", "exit ") + code);
                        state.setTextColor(code == 0 ? MoUi.GREEN_DIM : MoUi.RED);
                        running = false;
                        ChatMessage context = new ChatMessage("tool",
                                "$ " + command + "\n" + snapshot + "\n[exit " + code + "]");
                        context.hidden = true;
                        messages.add(context);
                        save();
                        scrollDown();
                    });
                } catch (Exception e) {
                    ui.post(() -> {
                        out.append("\n[shell error] " + e.getMessage());
                        state.setText(t("错误", "error"));
                        state.setTextColor(MoUi.RED);
                        running = false;
                    });
                }
            });
        }
    }

    private GradientDrawable border(int color) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(0x00000000);
        g.setStroke(dp(1), color);
        g.setCornerRadius(0);
        return g;
    }

    private void hideKeyboardOnLaunch() {
        getWindow().getDecorView().postDelayed(() -> {
            View f = getCurrentFocus();
            if (f != null) f.clearFocus();
            InputMethodManager imm = (InputMethodManager) getSystemService(INPUT_METHOD_SERVICE);
            if (imm != null) {
                View v = getCurrentFocus() == null ? getWindow().getDecorView() : getCurrentFocus();
                imm.hideSoftInputFromWindow(v.getWindowToken(), 0);
            }
        }, 320);
    }

}
