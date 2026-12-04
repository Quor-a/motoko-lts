package dev.motoko.lts;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.graphics.Color;
import android.os.Bundle;
import android.text.InputType;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.TextView;
import android.widget.Toast;

import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * Model control. Field-for-field compatible with ChengYan's OpenAI-compatible model profile:
 * provider, Base URL, key, model, temperature, max/context tokens, thinking, tools.
 * Visual language is MoAgent: numbered chapters, underline fields and real state.
 */
public class ModelConfigActivity extends Activity {
    private final ExecutorService worker = Executors.newSingleThreadExecutor();
    private AiConfig cfg;
    private LinearLayout providerRow, thinkRow, profilesBox;
    private EditText baseUrl, apiKey, model, maxTokens, contextWindow, systemPrompt;
    private TextView providerValue, tempValue, status, testState;
    private SeekBar temp;
    private TextView reveal;
    private boolean keyVisible;
    private String thinking = "default";
    private boolean tools = true, autoRun = true;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_HIDDEN
                | WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
        cfg = AiConfig.load(this);
        thinking = cfg.thinking;
        tools = cfg.toolsEnabled;
        autoRun = cfg.autoRun;
        build();
    }

    private void build() {
        LinearLayout root = MoUi.root(this);
        LinearLayout content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setBackground(MoUi.grid(this));

        MoUi.header(this, content, "MOAGENT / MODEL", t("模型", "model"),
                t("一个端点，一把钥匙，剩下的交给代理。", "one endpoint. one key. the agent does the rest."),
                t("设置", "settings"), this::finish);

        LinearLayout actions = MoUi.horizontal(this);
        actions.setPadding(0, 0, 0, 6);
        actions.addView(MoUi.action(this, t("测试", "test"), false, this::test), new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        View spacer = new View(this);
        actions.addView(spacer, new LinearLayout.LayoutParams(0, 1, 1f));
        actions.addView(MoUi.action(this, t("保存", "save"), true, this::saveAndFinish), new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        content.addView(actions);

        // 01 provider
        MoUi.section(content, "01", t("服务商", "provider"), t("OPENAI 兼容", "OPENAI COMPATIBLE"), 0);
        providerValue = MoUi.text(this, cfg.label(), MoUi.INK2, 11f, false);
        providerValue.setPadding(0, 0, 0, 6);
        content.addView(providerValue);
        providerRow = MoUi.horizontal(this);
        providerRow.setPadding(0, 0, 0, 2);
        content.addView(MoUi.hscroll(this, providerRow));
        TextView providerHint = MoUi.text(this, t("← 左右滑动查看更多端点 →", "swipe → for all endpoints"), MoUi.FAINT, 9f, false);
        providerHint.setLetterSpacing(0.12f);
        providerHint.setPadding(0, 0, 0, dp(10));
        content.addView(providerHint);
        renderProviders();

        // 02 connection
        MoUi.section(content, "02", t("连接", "connection"), t("地址 / 密钥", "URL / SECRET"), 1);
        MoUi.Field base = MoUi.fieldBlock(this, content, t("接口地址", "BASE URL"), "https://api.example.com/v1",
                cfg.baseUrl, false);
        baseUrl = base.edit;
        baseUrl.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI
                | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);

        MoUi.Field key = MoUi.fieldBlock(this, content, t("API 密钥", "API KEY"), t("sk-...（本地端点可留空）", "sk-...  (local endpoints may omit)"),
                cfg.apiKey, true);
        apiKey = key.edit;
        reveal = MoUi.text(this, t("显示", "REVEAL"), MoUi.MUTED, 9f, false);
        reveal.setLetterSpacing(0.1f);
        reveal.setPadding(dp(10), dp(5), dp(10), dp(5));
        reveal.setClickable(true);
        reveal.setOnClickListener(v -> {
            keyVisible = !keyVisible;
            apiKey.setTransformationMethod(keyVisible ? null : android.text.method.PasswordTransformationMethod.getInstance());
            apiKey.setInputType(InputType.TYPE_CLASS_TEXT
                    | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
                    | (keyVisible ? 0 : InputType.TYPE_TEXT_VARIATION_PASSWORD));
            reveal.setText(keyVisible ? t("隐藏", "HIDE") : t("显示", "REVEAL"));
            reveal.setTextColor(keyVisible ? MoUi.GREEN : MoUi.MUTED);
            apiKey.setSelection(apiKey.length());
        });
        key.view.addView(reveal, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        // 03 model
        MoUi.section(content, "03", t("模型", "model"), t("名称 / 采样", "NAME / SAMPLING"), 2);
        MoUi.Field m = MoUi.fieldBlock(this, content, t("模型名称", "MODEL NAME"), "deepseek-chat", cfg.model, false);
        model = m.edit;
        LinearLayout modelActions = MoUi.horizontal(this);
        modelActions.setPadding(0, dp(2), 0, dp(2));
        modelActions.addView(MoUi.action(this, t("获取模型列表", "fetch model list"), false, this::fetchModels));
        modelActions.addView(MoUi.action(this, t("测试连接", "test connection"), false, this::test));
        content.addView(modelActions);

        LinearLayout tempHead = MoUi.horizontal(this);
        tempHead.setPadding(0, dp(14), 0, 0);
        TextView l = MoUi.micro(this, t("温度", "TEMPERATURE"), MoUi.MUTED);
        tempHead.addView(l, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        tempValue = MoUi.text(this, String.format(java.util.Locale.US, "%.2f", cfg.temperature),
                MoUi.GREEN, 11f, true);
        tempHead.addView(tempValue);
        content.addView(tempHead);
        temp = new SeekBar(this);
        temp.setMax(100);
        temp.setProgress((int) (cfg.temperature * 100));
        temp.setPadding(0, dp(2), 0, 0);
        temp.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            public void onProgressChanged(SeekBar s, int p, boolean fromUser) {
                tempValue.setText(String.format(java.util.Locale.US, "%.2f", p / 100f));
            }
            public void onStartTrackingTouch(SeekBar s) {}
            public void onStopTrackingTouch(SeekBar s) {}
        });
        content.addView(temp);

        LinearLayout tokenRow = MoUi.horizontal(this);
        MoUi.Field max = MoUi.fieldBlock(this, tokenRow, t("最大 Token", "MAX TOKENS"), "4096",
                String.valueOf(cfg.maxTokens), false);
        maxTokens = max.edit;
        max.edit.setInputType(InputType.TYPE_CLASS_NUMBER);
        max.view.setLayoutParams(new LinearLayout.LayoutParams(0,
                ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        max.view.setPadding(0, 0, dp(8), 0);
        MoUi.Field ctx = MoUi.fieldBlock(this, tokenRow, t("上下文窗口", "CONTEXT WINDOW"), "131072",
                String.valueOf(cfg.contextWindow), false);
        contextWindow = ctx.edit;
        ctx.edit.setInputType(InputType.TYPE_CLASS_NUMBER);
        ctx.view.setLayoutParams(new LinearLayout.LayoutParams(0,
                ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        ctx.view.setPadding(dp(8), 0, 0, 0);
        content.addView(tokenRow, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        LinearLayout thinkHead = MoUi.horizontal(this);
        thinkHead.setPadding(0, dp(14), 0, 0);
        TextView sh = MoUi.micro(this, t("思考模式", "THINKING"), MoUi.MUTED);
        thinkHead.addView(sh, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        content.addView(thinkHead);
        thinkRow = MoUi.horizontal(this);
        content.addView(MoUi.hscroll(this, thinkRow));
        renderThinking();

        // 04 behavior
        MoUi.section(content, "04", t("行为", "behavior"), t("提示词 / 策略", "PROMPT / POLICY"), 3);
        TextView pl = MoUi.micro(this, t("系统提示词", "SYSTEM PROMPT"), MoUi.MUTED);
        pl.setPadding(0, dp(6), 0, dp(4));
        content.addView(pl);
        systemPrompt = MoUi.field(this, t("系统提示词", "system prompt"), cfg.systemPrompt, false);
        systemPrompt.setSingleLine(false);
        systemPrompt.setMinLines(3);
        systemPrompt.setGravity(Gravity.TOP);
        systemPrompt.setBackgroundColor(Color.TRANSPARENT);
        systemPrompt.setPadding(0, dp(5), 0, dp(5));
        content.addView(systemPrompt, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        boolean[] toolsState = {tools};
        MoUi.Row toolsRow = MoUi.row(content, this, "01", t("终端工具", "terminal tool"),
                toolsState[0] ? t("已开启  ·  代理可以执行命令", "on  ·  agent may run commands")
                        : t("已关闭  ·  仅对话", "off  ·  chat only"), null);
        toolsRow.value.setTextColor(toolsState[0] ? MoUi.GREEN : MoUi.MUTED);
        toolsRow.view.setClickable(true); toolsRow.view.setFocusable(true);
        toolsRow.view.setOnClickListener(v -> {
            MoUi.haptic(v);
            toolsState[0] = !toolsState[0];
            tools = toolsState[0];
            toolsRow.value.setText(tools ? t("已开启  ·  代理可以执行命令", "on  ·  agent may run commands")
                    : t("已关闭  ·  仅对话", "off  ·  chat only"));
            toolsRow.value.setTextColor(tools ? MoUi.GREEN : MoUi.MUTED);
        });

        boolean[] autoState = {autoRun};
        MoUi.Row autoRow = MoUi.row(content, this, "02", t("自动执行命令", "auto-run commands"),
                autoState[0] ? t("已开启  ·  无需确认直接执行", "on  ·  execute without a tap")
                        : t("已关闭  ·  执行前确认", "off  ·  confirm before run"), null);
        autoRow.value.setTextColor(autoState[0] ? MoUi.GREEN : MoUi.MUTED);
        autoRow.view.setClickable(true); autoRow.view.setFocusable(true);
        autoRow.view.setOnClickListener(v -> {
            MoUi.haptic(v);
            autoState[0] = !autoState[0];
            autoRun = autoState[0];
            autoRow.value.setText(autoRun ? t("已开启  ·  无需确认直接执行", "on  ·  execute without a tap")
                    : t("已关闭  ·  执行前确认", "off  ·  confirm before run"));
            autoRow.value.setTextColor(autoRun ? MoUi.GREEN : MoUi.MUTED);
        });

        // 05 profiles
        MoUi.section(content, "05", t("保存的配置", "saved profiles"), t("快速切换", "QUICK SWITCH"), 4);
        LinearLayout profileActions = MoUi.horizontal(this);
        profileActions.addView(MoUi.action(this, t("保存为配置", "save as profile"), false, this::saveProfile));
        content.addView(profileActions);
        profilesBox = new LinearLayout(this);
        profilesBox.setOrientation(LinearLayout.VERTICAL);
        content.addView(profilesBox);
        renderProfiles();

        status = MoUi.text(this, "", MoUi.MUTED, 10f, false);
        status.setPadding(0, dp(12), 0, 0);
        content.addView(status);

        MoUi.footer(this, content);
        root.addView(MoUi.scroll(this, content),
                new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        setContentView(root);
        root.setFocusableInTouchMode(true);
        root.requestFocus();
        hideKeyboardOnLaunch();
    }

    private void renderProviders() {
        providerRow.removeAllViews();
        for (AiConfig.Provider p : AiConfig.PROVIDERS) {
            final AiConfig.Provider pp = p;
            TextView t = MoUi.choice(this, p.label, cfg.provider.equals(p.id), () -> {
                cfg.applyProvider(pp);
                providerValue.setText(cfg.label());
                if (pp.baseUrl.length() > 0) baseUrl.setText(cfg.baseUrl);
                if (pp.model.length() > 0) model.setText(cfg.model);
                renderProviders();
                toast(t("已切换 · " + p.label, "Switched · " + p.label));
            });
            providerRow.addView(t, new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        }
    }

    private void renderThinking() {
        thinkRow.removeAllViews();
        String[][] vals = {{"default", t("默认", "default")}, {"off", t("关闭", "off")},
                {"low", t("低", "low")}, {"high", t("高", "high")}};
        for (String[] v : vals) {
            final String id = v[0];
            TextView choice = MoUi.choice(this, v[1], thinking.equals(id), () -> {
                thinking = id;
                renderThinking();
            });
            thinkRow.addView(choice, new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        }
    }

    private void renderProfiles() {
        profilesBox.removeAllViews();
        List<AiConfig.Saved> list = AiConfig.loadProfiles(this);
        if (list.isEmpty()) {
            MoUi.note(profilesBox, t("还没有保存的配置。把当前字段保存下来即可快速切换。",
                    "no saved profiles yet. current fields can become one."), MoUi.MUTED, 9f);
            return;
        }
        for (AiConfig.Saved s : list) {
            final AiConfig.Saved ss = s;
            MoUi.Row r = MoUi.row(profilesBox, this, "·", s.name,
                    s.provider + "  ·  " + MoUi.ellipsis(s.model, 30), () -> {
                        cfg.provider = ss.provider;
                        cfg.baseUrl = ss.baseUrl;
                        cfg.apiKey = ss.apiKey;
                        cfg.model = ss.model;
                        baseUrl.setText(cfg.baseUrl);
                        apiKey.setText(cfg.apiKey);
                        model.setText(cfg.model);
                        providerValue.setText(cfg.label());
                        renderProviders();
                        toast(t("已应用 · " + ss.name, "Applied · " + ss.name));
                    });
            r.value.setTextColor(MoUi.INK2);
        }
    }

    private void saveProfile() {
        final EditText input = new EditText(this);
        input.setHint(t("配置名称", "profile name"));
        input.setTextColor(MoUi.INK);
        input.setHintTextColor(MoUi.MUTED);
        input.setSingleLine(true);
        AlertDialog.Builder b = new AlertDialog.Builder(this, R.style.MoDialog);
        b.setTitle(t("保存配置", "save profile"));
        b.setView(input);
        b.setNegativeButton(t("取消", "cancel"), null);
        b.setPositiveButton(t("保存", "save"), (d, w) -> {
            String name = input.getText().toString().trim();
            if (name.length() == 0) name = cfg.label() + " / " + MoUi.ellipsis(cfg.model, 16);
            collect();
            List<AiConfig.Saved> list = AiConfig.loadProfiles(this);
            for (int i = 0; i < list.size(); i++) {
                if (list.get(i).name.equals(name)) { list.remove(i); break; }
            }
            list.add(0, cfg.toSaved(name));
            AiConfig.saveProfiles(this, list);
            renderProfiles();
            toast(t("已保存 · " + name, "Saved · " + name));
        });
        b.show();
    }

    private void fetchModels() {
        collect();
        if (!cfg.configured()) { toast(t("请先填写接口地址 / API 密钥 / 模型", "Fill in base URL / API key / model first")); return; }
        status.setText(t("正在获取模型列表…", "fetching model list…"));
        status.setTextColor(MoUi.YELLOW);
        worker.execute(() -> {
            List<String> models = AiClient.fetchModels(cfg);
            runOnUiThread(() -> {
                if (models.isEmpty()) {
                    status.setText(t("未取到模型列表 · 检查端点或权限", "No model list · check endpoint or access"));
                    status.setTextColor(MoUi.RED);
                    toast(t("未取到模型列表", "No model list returned"));
                    return;
                }
                status.setText(t("已获取 " + models.size() + " 个模型", "fetched " + models.size() + " models"));
                status.setTextColor(MoUi.GREEN);
                String[] arr = models.toArray(new String[0]);
                new AlertDialog.Builder(this, R.style.MoDialog).setTitle(t("选择模型", "select model"))
                        .setItems(arr, (d, which) -> { model.setText(arr[which]); cfg.model = arr[which]; })
                        .setNegativeButton(t("取消", "cancel"), null).show();
            });
        });
    }

    private void test() {
        collect();
        if (!cfg.configured()) { toast(t("连接参数不完整", "Connection settings are incomplete")); return; }
        status.setText(t("正在测试连接…", "testing connection…"));
        status.setTextColor(MoUi.YELLOW);
        worker.execute(() -> {
            String result = AiClient.test(cfg);
            runOnUiThread(() -> {
                status.setText(result);
                status.setTextColor(result.startsWith("连接成功") ? MoUi.GREEN : MoUi.RED);
                new AlertDialog.Builder(this, R.style.MoDialog).setTitle(t("连接测试", "connection test"))
                        .setMessage(result).setPositiveButton(t("好", "ok"), null).show();
            });
        });
    }

    private void collect() {
        cfg.provider = cfg.provider == null ? "CUSTOM" : cfg.provider;
        cfg.baseUrl = baseUrl.getText().toString().trim();
        cfg.apiKey = apiKey.getText().toString().trim();
        cfg.model = model.getText().toString().trim();
        cfg.temperature = temp.getProgress() / 100f;
        cfg.maxTokens = clampInt(maxTokens.getText().toString(), 4096, 1, 65536);
        cfg.contextWindow = clampInt(contextWindow.getText().toString(), 131072, 1024, 1048576);
        cfg.thinking = thinking;
        cfg.toolsEnabled = tools;
        cfg.autoRun = autoRun;
        String prompt = systemPrompt.getText().toString();
        if (!TextUtils.isEmpty(prompt)) cfg.systemPrompt = prompt;
    }

    private int clampInt(String s, int def, int min, int max) {
        try {
            int v = Integer.parseInt(s.trim());
            return Math.max(min, Math.min(max, v));
        } catch (Exception e) { return def; }
    }

    private void saveAndFinish() {
        collect();
        if (!cfg.configured()) { toast(t("接口地址 / 模型为空，至少填一个可用端点",
                "Base URL / model is empty; fill in a usable endpoint")); return; }
        cfg.save(this);
        toast(t("配置已保存", "Settings saved"));
        finish();
    }

    private void toast(String s) { Toast.makeText(this, s, Toast.LENGTH_SHORT).show(); }

    private boolean zh() { return Lang.zh(this); }
    private String t(String zh, String en) { return Lang.t(this, zh, en); }

    private int dp(int v) { return MoUi.dp(this, v); }

    @Override public void onBackPressed() {
        collect();
        if (cfg.configured()) cfg.save(this);
        super.onBackPressed();
    }

    @Override protected void onDestroy() {
        worker.shutdownNow();
        super.onDestroy();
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
