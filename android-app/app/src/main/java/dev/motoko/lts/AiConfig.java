package dev.motoko.lts;

import android.content.Context;
import android.content.SharedPreferences;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.List;

/** Model connection profile, mirroring the cloud fields used by ChengYan. */
public final class AiConfig {
    public static final String PREF = "moagent.ai";
    private static final String KEY_CONFIG = "config";
    private static final String KEY_PROFILES = "profiles";

    public String provider = "UNISOUND";
    public String baseUrl = "https://maas-api.unisound.com/v1";
    public String apiKey = "";
    public String model = "u2-flash";
    public String systemPrompt = "你是 MoAgent，一名运行在 Android 终端中的操作员。"
            + "先给结论，再给必要步骤。你可以直接在终端执行命令：需要执行时，单独输出一个 ```sh 代码块，"
            + "每行一条命令；应用会把真实输出回填给你。不要编造命令结果。回答使用中文。";
    public float temperature = 0.7f;
    public int maxTokens = 4096;
    public int contextWindow = 131072;
    public String thinking = "default"; // off | default | low | high
    public boolean toolsEnabled = true;
    public boolean autoRun = true;

    public static final class Provider {
        public final String id;
        public final String label;
        public final String baseUrl;
        public final String model;
        public final boolean needsKey;

        Provider(String id, String label, String baseUrl, String model, boolean needsKey) {
            this.id = id; this.label = label; this.baseUrl = baseUrl;
            this.model = model; this.needsKey = needsKey;
        }
    }

    public static final List<Provider> PROVIDERS = new ArrayList<>();
    static {
        PROVIDERS.add(new Provider("DEEPSEEK", "DeepSeek", "https://api.deepseek.com/v1", "deepseek-chat", true));
        PROVIDERS.add(new Provider("UNISOUND", "云知声 UniSound", "https://maas-api.unisound.com/v1", "u2-flash", true));
        PROVIDERS.add(new Provider("SILICONFLOW", "SiliconFlow", "https://api.siliconflow.cn/v1", "deepseek-ai/DeepSeek-V3", true));
        PROVIDERS.add(new Provider("ALIYUN", "Qwen / 通义", "https://dashscope.aliyuncs.com/compatible-mode/v1", "qwen-plus", true));
        PROVIDERS.add(new Provider("OPENAI", "OpenAI", "https://api.openai.com/v1", "gpt-4o-mini", true));
        PROVIDERS.add(new Provider("ZHIPU", "智谱 GLM", "https://open.bigmodel.cn/api/paas/v4", "glm-4.5", true));
        PROVIDERS.add(new Provider("MOONSHOT", "Kimi", "https://api.moonshot.cn/v1", "moonshot-v1-128k", true));
        PROVIDERS.add(new Provider("DOUBAO", "豆包 / 火山", "https://ark.cn-beijing.volces.com/api/v3", "Doubao-pro-4k", true));
        PROVIDERS.add(new Provider("BAICHUAN", "百川", "https://api.baichuan-ai.com/v1", "baichuan4", true));
        PROVIDERS.add(new Provider("MIMO", "小米 MiMo", "https://api.xiaomimimo.com/v1", "mimo-v2.5-pro", true));
        PROVIDERS.add(new Provider("MISTRAL", "Mistral", "https://codestral.mistral.ai/v1", "codestral-latest", true));
        PROVIDERS.add(new Provider("OPENROUTER", "OpenRouter", "https://openrouter.ai/api/v1", "google/gemini-pro", true));
        PROVIDERS.add(new Provider("INFINIAI", "无问芯穹", "https://cloud.infini-ai.com/maas/v1", "infini-mini", true));
        PROVIDERS.add(new Provider("NVIDIA", "NVIDIA NIM", "https://integrate.api.nvidia.com/v1", "nvidia/nemotron-3-nano-30b-a3b", true));
        PROVIDERS.add(new Provider("IFLOW", "iFlow", "https://apis.iflow.cn/v1", "TBStars2-200B-A13B", true));
        PROVIDERS.add(new Provider("NOVITA", "Novita AI", "https://api.novita.ai/v3/openai", "", true));
        PROVIDERS.add(new Provider("LMSTUDIO", "LM Studio 本地", "http://10.0.2.2:1234/v1", "", false));
        PROVIDERS.add(new Provider("OLLAMA", "Ollama 本地", "http://10.0.2.2:11434/v1", "qwen2.5:7b", false));
        PROVIDERS.add(new Provider("OPENAI_LOCAL", "OpenAI 兼容本地", "http://10.0.2.2:8000/v1", "", false));
        PROVIDERS.add(new Provider("CUSTOM", "自定义端点", "", "", false));
    }

    public static Provider providerOf(String id) {
        for (Provider p : PROVIDERS) if (p.id.equals(id)) return p;
        return PROVIDERS.get(PROVIDERS.size() - 1);
    }

    public boolean configured() {
        return baseUrl != null && baseUrl.trim().length() > 0
                && model != null && model.trim().length() > 0
                && (apiKey != null && apiKey.trim().length() > 0 || !providerOf(provider).needsKey
                || isLocal(baseUrl));
    }

    public static boolean isLocal(String url) {
        String u = url == null ? "" : url.toLowerCase();
        return u.contains("10.0.2.2") || u.contains("127.0.0.1") || u.contains("localhost")
                || u.contains(":11434") || u.contains(":1234") || u.contains(":8000");
    }

    public String label() {
        Provider p = providerOf(provider);
        return p.label;
    }

    public void applyProvider(Provider p) {
        if (p == null) return;
        provider = p.id;
        if (p.baseUrl.length() > 0) baseUrl = p.baseUrl;
        if (p.model.length() > 0) model = p.model;
    }

    public AiConfig copy() {
        AiConfig c = new AiConfig();
        c.provider = provider; c.baseUrl = baseUrl; c.apiKey = apiKey; c.model = model;
        c.systemPrompt = systemPrompt; c.temperature = temperature; c.maxTokens = maxTokens;
        c.contextWindow = contextWindow; c.thinking = thinking;
        c.toolsEnabled = toolsEnabled; c.autoRun = autoRun;
        return c;
    }

    public static AiConfig load(Context context) {
        AiConfig c = new AiConfig();
        String raw = context.getSharedPreferences(PREF, Context.MODE_PRIVATE)
                .getString(KEY_CONFIG, null);
        if (raw == null) return c;
        try {
            JSONObject o = new JSONObject(raw);
            c.provider = o.optString("provider", c.provider);
            c.baseUrl = o.optString("baseUrl", c.baseUrl);
            c.apiKey = AiCrypto.decrypt(o.optString("apiKey", c.apiKey));
            c.model = o.optString("model", c.model);
            c.systemPrompt = o.optString("systemPrompt", c.systemPrompt);
            c.temperature = (float) o.optDouble("temperature", c.temperature);
            c.maxTokens = o.optInt("maxTokens", c.maxTokens);
            c.contextWindow = o.optInt("contextWindow", c.contextWindow);
            c.thinking = o.optString("thinking", c.thinking);
            c.toolsEnabled = o.optBoolean("toolsEnabled", c.toolsEnabled);
            c.autoRun = o.optBoolean("autoRun", c.autoRun);
        } catch (Exception ignored) {}
        return c;
    }

    public void save(Context context) {
        try {
            JSONObject o = new JSONObject();
            o.put("provider", provider);
            o.put("baseUrl", baseUrl);
            o.put("apiKey", AiCrypto.encrypt(apiKey));
            o.put("model", model);
            o.put("systemPrompt", systemPrompt);
            o.put("temperature", temperature);
            o.put("maxTokens", maxTokens);
            o.put("contextWindow", contextWindow);
            o.put("thinking", thinking);
            o.put("toolsEnabled", toolsEnabled);
            o.put("autoRun", autoRun);
            context.getSharedPreferences(PREF, Context.MODE_PRIVATE).edit()
                    .putString(KEY_CONFIG, o.toString()).apply();
        } catch (Exception ignored) {}
    }

    public static final class Saved {
        public String name = "";
        public String provider = "";
        public String baseUrl = "";
        public String apiKey = "";
        public String model = "";

        public JSONObject toJson() throws Exception {
            JSONObject o = new JSONObject();
            o.put("name", name); o.put("provider", provider);
            o.put("baseUrl", baseUrl); o.put("apiKey", AiCrypto.encrypt(apiKey)); o.put("model", model);
            return o;
        }

        public static Saved from(JSONObject o) {
            Saved s = new Saved();
            s.name = o.optString("name"); s.provider = o.optString("provider");
            s.baseUrl = o.optString("baseUrl"); s.apiKey = o.optString("apiKey");
            s.model = o.optString("model");
            return s;
        }
    }

    public static List<Saved> loadProfiles(Context context) {
        List<Saved> list = new ArrayList<>();
        String raw = context.getSharedPreferences(PREF, Context.MODE_PRIVATE)
                .getString(KEY_PROFILES, null);
        if (raw == null) return list;
        try {
            JSONArray a = new JSONArray(AiCrypto.decrypt(raw));
            for (int i = 0; i < a.length(); i++) list.add(Saved.from(a.getJSONObject(i)));
        } catch (Exception ignored) {}
        return list;
    }

    public static void saveProfiles(Context context, List<Saved> list) {
        JSONArray a = new JSONArray();
        for (Saved s : list) {
            try { a.put(s.toJson()); } catch (Exception ignored) {}
        }
        context.getSharedPreferences(PREF, Context.MODE_PRIVATE).edit()
                .putString(KEY_PROFILES, AiCrypto.encrypt(a.toString())).apply();
    }

    public Saved toSaved(String name) {
        Saved s = new Saved();
        s.name = name; s.provider = provider; s.baseUrl = baseUrl;
        s.apiKey = apiKey; s.model = model;
        return s;
    }
}
