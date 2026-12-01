package dev.motoko.lts;

import android.os.Handler;
import android.os.Looper;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;

/**
 * OpenAI-compatible streaming client, ported in behavior from ChengYan's OpenAiClient:
 * SSE, abort, reasoning deltas, model discovery and a one-shot connectivity test.
 * Java-native so it fits MoAgent's existing no-Gradle build.
 */
public final class AiClient {
    public interface Listener {
        void onDelta(String text);
        void onThinking(String text);
        void onDone();
        void onError(String message);
    }

    private final Handler ui = new Handler(Looper.getMainLooper());
    private volatile HttpURLConnection conn;
    private volatile boolean canceled;
    private Thread thread;

    public void cancel() {
        canceled = true;
        HttpURLConnection c = conn;
        if (c != null) {
            try { c.disconnect(); } catch (Exception ignored) {}
        }
        if (thread != null) thread.interrupt();
    }

    public boolean isRunning() {
        return thread != null && thread.isAlive() && !canceled;
    }

    public void stream(AiConfig cfg, List<ChatMessage> history, Listener listener) {
        cancel();
        canceled = false;
        thread = new Thread(() -> {
            boolean terminal = false;
            try {
                String endpoint = endpoint(cfg.baseUrl, "/chat/completions");
                JSONObject body = new JSONObject();
                body.put("model", cfg.model);
                body.put("stream", true);
                body.put("temperature", (double) cfg.temperature);
                if (cfg.maxTokens > 0) body.put("max_tokens", cfg.maxTokens);
                if ("off".equals(cfg.thinking)) body.put("enable_thinking", false);
                else if ("low".equals(cfg.thinking)) body.put("reasoning_effort", "low");
                else if ("high".equals(cfg.thinking)) body.put("reasoning_effort", "high");
                body.put("messages", messages(cfg, history));

                HttpURLConnection c = open(endpoint, cfg.apiKey, "POST");
                conn = c;
                c.setRequestProperty("Accept", "text/event-stream");
                c.setRequestProperty("Cache-Control", "no-cache");
                byte[] bytes = body.toString().getBytes(StandardCharsets.UTF_8);
                c.setDoOutput(true);
                try (OutputStream os = c.getOutputStream()) { os.write(bytes); }

                int code = c.getResponseCode();
                if (code < 200 || code >= 300) {
                    String err = read(c.getErrorStream());
                    terminal = true;
                    String m = httpMessage(code, err);
                    ui.post(() -> listener.onError(m));
                    return;
                }
                try (BufferedReader r = new BufferedReader(new InputStreamReader(
                        c.getInputStream(), StandardCharsets.UTF_8))) {
                    String line;
                    StringBuilder data = new StringBuilder();
                    while ((line = r.readLine()) != null && !canceled) {
                        if (line.length() == 0) {
                            if (data.length() > 0) {
                                consume(data.toString(), listener);
                                data.setLength(0);
                            }
                            continue;
                        }
                        if (line.startsWith("data:")) {
                            if (data.length() > 0) data.append('\n');
                            data.append(line.substring(5).trim());
                        }
                    }
                    if (data.length() > 0 && !canceled) consume(data.toString(), listener);
                }
                if (!canceled && !terminal) {
                    terminal = true;
                    ui.post(listener::onDone);
                }
            } catch (Exception e) {
                if (!canceled && !terminal) {
                    terminal = true;
                    String msg = e.getMessage() == null ? e.toString() : e.getMessage();
                    if (msg.toLowerCase().contains("cleartext")) {
                        msg = "明文 HTTP 被系统拦截：本地服务请确认地址与网络策略";
                    }
                    final String m = msg;
                    ui.post(() -> listener.onError(m));
                }
            } finally {
                conn = null;
                if (canceled) ui.post(listener::onDone);
            }
        }, "moagent-ai");
        thread.start();
    }

    /** One tool invocation requested by the model. */
    public static final class ToolCall {
        public String id = "";
        public String name = "";
        public String args = "{}";
        public org.json.JSONObject json() {
            try { return new org.json.JSONObject(args == null || args.trim().length() == 0 ? "{}" : args); }
            catch (Exception e) { return new org.json.JSONObject(); }
        }
    }

    public interface ToolListener {
        void onDelta(String text);
        void onThinking(String text);
        void onDone(List<ToolCall> calls);
        void onError(String message);
    }

    /** Stream a fully prepared conversation, optionally exposing native function tools. */
    public void streamTools(AiConfig cfg, JSONArray messages, JSONArray tools, ToolListener listener) {
        cancel();
        canceled = false;
        thread = new Thread(() -> {
            boolean terminal = false;
            try {
                String endpoint = endpoint(cfg.baseUrl, "/chat/completions");
                JSONObject body = new JSONObject();
                body.put("model", cfg.model);
                body.put("stream", true);
                body.put("temperature", (double) cfg.temperature);
                if (cfg.maxTokens > 0) body.put("max_tokens", cfg.maxTokens);
                if ("off".equals(cfg.thinking)) body.put("enable_thinking", false);
                else if ("low".equals(cfg.thinking)) body.put("reasoning_effort", "low");
                else if ("high".equals(cfg.thinking)) body.put("reasoning_effort", "high");
                body.put("messages", messages);
                if (tools != null && tools.length() > 0) {
                    body.put("tools", tools);
                    body.put("tool_choice", "auto");
                }

                HttpURLConnection c = open(endpoint, cfg.apiKey, "POST");
                conn = c;
                c.setRequestProperty("Accept", "text/event-stream");
                c.setRequestProperty("Cache-Control", "no-cache");
                byte[] bytes = body.toString().getBytes(StandardCharsets.UTF_8);
                c.setDoOutput(true);
                try (OutputStream os = c.getOutputStream()) { os.write(bytes); }

                int code = c.getResponseCode();
                if (code < 200 || code >= 300) {
                    String err = read(c.getErrorStream());
                    terminal = true;
                    String m = httpMessage(code, err);
                    ui.post(() -> listener.onError(m));
                    return;
                }
                Map<Integer, ToolCall> calls = new TreeMap<>();
                Map<Integer, StringBuilder> args = new TreeMap<>();
                try (BufferedReader r = new BufferedReader(new InputStreamReader(
                        c.getInputStream(), StandardCharsets.UTF_8))) {
                    String line;
                    StringBuilder data = new StringBuilder();
                    while ((line = r.readLine()) != null && !canceled) {
                        if (line.length() == 0) {
                            if (data.length() > 0) {
                                consumeTools(data.toString(), listener, calls, args);
                                data.setLength(0);
                            }
                            continue;
                        }
                        if (line.startsWith("data:")) {
                            if (data.length() > 0) data.append('\n');
                            data.append(line.substring(5).trim());
                        }
                    }
                    if (data.length() > 0 && !canceled) consumeTools(data.toString(), listener, calls, args);
                }
                if (!canceled && !terminal) {
                    terminal = true;
                    List<ToolCall> out = new ArrayList<>();
                    for (Map.Entry<Integer, ToolCall> e : calls.entrySet()) {
                        ToolCall tc = e.getValue();
                        StringBuilder b = args.get(e.getKey());
                        if (b != null && b.length() > 0) tc.args = b.toString();
                        if (tc.name != null && tc.name.length() > 0) out.add(tc);
                    }
                    final List<ToolCall> result = out;
                    ui.post(() -> listener.onDone(result));
                }
            } catch (Exception e) {
                if (!canceled && !terminal) {
                    terminal = true;
                    String msg = e.getMessage() == null ? e.toString() : e.getMessage();
                    if (msg.toLowerCase().contains("cleartext")) {
                        msg = "明文 HTTP 被系统拦截：本地服务请确认地址与网络策略";
                    }
                    final String m = msg;
                    ui.post(() -> listener.onError(m));
                }
            } finally {
                conn = null;
                if (canceled) ui.post(() -> listener.onDone(new ArrayList<>()));
            }
        }, "moagent-ai-tools");
        thread.start();
    }

    private static String cleanAnswer(String raw) {
        if (raw == null) return "";
        String c = raw.replace("</think>", "").replace("<think>", "")
                .replace("</thinking>", "").replace("<thinking>", "").trim();
        int probe = Math.min(c.length(), 520);
        String head = c.substring(0, probe);
        boolean thinking = head.contains("No tools needed") || head.contains("The user")
                || head.contains("The request is") || head.contains("Actually the request")
                || head.contains("Let me think") || head.contains("I need to")
                || head.startsWith("Consumer electronics");
        if (!thinking) return c;
        int cut = -1;
        String[] marks = {"No tools needed", "Simple demo:", "Here is", "Here's", "Below is", "```", "##", "答案", "这是"};
        for (String m : marks) {
            int i = head.indexOf(m);
            if (i > 0 && (cut < 0 || i > cut)) cut = i;
        }
        if (cut > 0 && cut < probe) c = c.substring(cut).trim();
        return c;
    }

    /** Non-streaming request: most reliable with models that mishandle streamed tool calls. */
    public void completeTools(AiConfig cfg, JSONArray messages, JSONArray tools, ToolListener listener) {
        cancel();
        canceled = false;
        thread = new Thread(() -> {
            boolean terminal = false;
            try {
                String endpoint = endpoint(cfg.baseUrl, "/chat/completions");
                JSONObject body = new JSONObject();
                body.put("model", cfg.model);
                body.put("stream", false);
                body.put("temperature", (double) cfg.temperature);
                if (cfg.maxTokens > 0) body.put("max_tokens", cfg.maxTokens);
                if ("off".equals(cfg.thinking)) body.put("enable_thinking", false);
                body.put("messages", messages);
                if (tools != null && tools.length() > 0) {
                    body.put("tools", tools);
                    body.put("tool_choice", "auto");
                }
                HttpURLConnection c = open(endpoint, cfg.apiKey, "POST");
                conn = c;
                c.setRequestProperty("Accept", "application/json");
                c.setReadTimeout(120000);
                byte[] bytes = body.toString().getBytes(StandardCharsets.UTF_8);
                c.setDoOutput(true);
                try (OutputStream os = c.getOutputStream()) { os.write(bytes); }

                int code = c.getResponseCode();
                if (code < 200 || code >= 300) {
                    String err = read(c.getErrorStream());
                    terminal = true;
                    String m = httpMessage(code, err);
                    ui.post(() -> listener.onError(m));
                    return;
                }
                String raw = readAll(c.getInputStream(), 8_000_000);
                if (canceled) return;
                JSONObject o = new JSONObject(raw);
                JSONArray choices = o.optJSONArray("choices");
                if (choices == null || choices.length() == 0) {
                    terminal = true;
                    ui.post(() -> listener.onError("模型返回为空"));
                    return;
                }
                JSONObject ch = choices.optJSONObject(0);
                JSONObject msg = ch == null ? null : ch.optJSONObject("message");
                if (msg == null) {
                    terminal = true;
                    ui.post(() -> listener.onError("模型返回格式异常"));
                    return;
                }
                Object tcObj = msg.opt("content");
                String content = tcObj instanceof String ? (String) tcObj : "";
                content = cleanAnswer(content);
                if (content.length() > 0) {
                    final String cText = content;
                    ui.post(() -> listener.onDelta(cText));
                }
                String think = msg.optString("reasoning_content", "");
                if (think.length() == 0) think = msg.optString("reasoning", "");
                if (think.length() > 0) {
                    final String t = think;
                    ui.post(() -> listener.onThinking(t));
                }
                List<ToolCall> out = new ArrayList<>();
                JSONArray tcs = msg.optJSONArray("tool_calls");
                if (tcs != null) {
                    for (int i = 0; i < tcs.length(); i++) {
                        JSONObject tc = tcs.optJSONObject(i);
                        if (tc == null) continue;
                        ToolCall call = new ToolCall();
                        call.id = tc.optString("id", "call_" + i);
                        JSONObject fn = tc.optJSONObject("function");
                        if (fn == null) continue;
                        call.name = fn.optString("name", "");
                        call.args = fn.optString("arguments", "{}");
                        if (call.name.length() > 0) out.add(call);
                    }
                }
                terminal = true;
                final List<ToolCall> result = out;
                ui.post(() -> listener.onDone(result));
            } catch (Exception e) {
                if (!canceled && !terminal) {
                    terminal = true;
                    String msg = e.getMessage() == null ? e.toString() : e.getMessage();
                    final String m = msg;
                    ui.post(() -> listener.onError(m));
                }
            } finally {
                conn = null;
                if (canceled) ui.post(() -> listener.onDone(new ArrayList<>()));
            }
        }, "moagent-ai-complete");
        thread.start();
    }

    private void consumeTools(String raw, ToolListener listener, Map<Integer, ToolCall> calls,
                              Map<Integer, StringBuilder> args) {
        if (raw == null) return;
        String s = raw.trim();
        if (s.equals("[DONE]")) return;
        try {
            JSONObject o = new JSONObject(s);
            JSONArray choices = o.optJSONArray("choices");
            if (choices == null || choices.length() == 0) return;
            JSONObject ch = choices.optJSONObject(0);
            if (ch == null) return;
            JSONObject d = ch.optJSONObject("delta");
            if (d == null) d = ch.optJSONObject("message");
            if (d == null) return;
            String think = d.optString("reasoning_content", "");
            if (think.length() == 0) think = d.optString("reasoning", "");
            if (think.length() > 0) {
                final String t = think;
                ui.post(() -> listener.onThinking(t));
            }
            String content = "";
            Object co = d.opt("content");
            if (co instanceof String) content = (String) co;
            content = content.replace("</think>", "").replace("<think>", "")
                    .replace("</thinking>", "").replace("<thinking>", "");
            if (content.length() > 0) {
                final String c = content;
                ui.post(() -> listener.onDelta(c));
            }
            JSONArray tcs = d.optJSONArray("tool_calls");
            if (tcs == null) return;
            for (int i = 0; i < tcs.length(); i++) {
                JSONObject tc = tcs.optJSONObject(i);
                if (tc == null) continue;
                int idx = tc.optInt("index", i);
                ToolCall call = calls.get(idx);
                if (call == null) { call = new ToolCall(); calls.put(idx, call); }
                String id = tc.optString("id", "");
                if (id.length() > 0) call.id = id;
                JSONObject fn = tc.optJSONObject("function");
                if (fn != null) {
                    String name = fn.optString("name", "");
                    if (name.length() > 0) call.name = name;
                    String fragment = fn.optString("arguments", "");
                    if (fragment.length() > 0) {
                        StringBuilder b = args.get(idx);
                        if (b == null) { b = new StringBuilder(); args.put(idx, b); }
                        b.append(fragment);
                    }
                }
            }
        } catch (Exception ignored) {}
    }

    private void consume(String raw, Listener listener) {
        if (raw == null) return;
        String s = raw.trim();
        if (s.equals("[DONE]")) return;
        try {
            JSONObject o = new JSONObject(s);
            JSONArray choices = o.optJSONArray("choices");
            if (choices == null || choices.length() == 0) return;
            JSONObject ch = choices.optJSONObject(0);
            if (ch == null) return;
            JSONObject d = ch.optJSONObject("delta");
            if (d == null) d = ch.optJSONObject("message");
            if (d == null) return;
            String think = d.optString("reasoning_content", "");
            if (think.length() == 0) think = d.optString("reasoning", "");
            if (think.length() > 0) {
                final String t = think;
                ui.post(() -> listener.onThinking(t));
            }
            String content = "";
            Object co = d.opt("content");
            if (co instanceof String) content = (String) co;
            content = content.replace("</think>", "").replace("<think>", "")
                    .replace("</thinking>", "").replace("<thinking>", "");
            if (content.length() > 0) {
                final String c = content;
                ui.post(() -> listener.onDelta(c));
            }
        } catch (Exception ignored) {}
    }

    private JSONArray messages(AiConfig cfg, List<ChatMessage> history) throws Exception {
        JSONArray arr = new JSONArray();
        String sys = cfg.systemPrompt == null ? "" : cfg.systemPrompt.trim();
        if (cfg.toolsEnabled) {
            sys += "\n\nTerminal protocol: when a shell command is required, output a fenced block "
                    + "```sh ... ``` with one command per line. The host will execute it and return real output. "
                    + "Never fabricate output. Do not wrap commands in prose.";
        } else {
            sys += "\n\nTerminal execution is disabled; answer without command blocks.";
        }
        JSONObject sysObj = new JSONObject();
        sysObj.put("role", "system");
        sysObj.put("content", sys);
        arr.put(sysObj);

        // Trim oldest turns by a rough 4 chars/token budget while preserving the system prompt.
        List<ChatMessage> keep = new ArrayList<>();
        int budget = Math.max(2048, cfg.contextWindow * 4);
        int used = sys.length();
        for (int i = history.size() - 1; i >= 0; i--) {
            ChatMessage m = history.get(i);
            if (m == null || m.content == null) continue;
            int len = m.content.length();
            if (used + len > budget && keep.size() >= 2) break;
            used += len;
            keep.add(0, m);
        }
        for (ChatMessage m : keep) {
            JSONObject o = new JSONObject();
            if ("tool".equals(m.role)) {
                o.put("role", "user");
                o.put("content", "[terminal result]\n" + m.content);
            } else {
                o.put("role", "assistant".equals(m.role) ? "assistant" : "user");
                o.put("content", m.content);
            }
            arr.put(o);
        }
        return arr;
    }

    private HttpURLConnection open(String endpoint, String key, String method) throws Exception {
        URL url = new URL(endpoint);
        HttpURLConnection c = (HttpURLConnection) url.openConnection();
        c.setRequestMethod(method);
        c.setConnectTimeout(15000);
        c.setReadTimeout(180000);
        c.setRequestProperty("Content-Type", "application/json; charset=utf-8");
        c.setRequestProperty("User-Agent", "MoAgent/4.0 Android");
        if (key != null && key.trim().length() > 0) {
            c.setRequestProperty("Authorization", "Bearer " + key.trim());
        }
        return c;
    }

    public static String endpoint(String base, String suffix) {
        String b = base == null ? "" : base.trim();
        if (b.endsWith("/")) b = b.substring(0, b.length() - 1);
        if (b.endsWith(suffix)) return b;
        return b + suffix;
    }

    private static String readAll(InputStream in, int max) {
        if (in == null) return "";
        try (BufferedReader r = new BufferedReader(new InputStreamReader(in, StandardCharsets.UTF_8))) {
            StringBuilder b = new StringBuilder();
            char[] buf = new char[8192];
            int n;
            while ((n = r.read(buf)) > 0) {
                b.append(buf, 0, n);
                if (b.length() >= max) { b.append("\n[响应超长截断]"); break; }
            }
            return b.toString().trim();
        } catch (Exception e) { return ""; }
    }

    private static String read(InputStream in) {
        if (in == null) return "";
        try (BufferedReader r = new BufferedReader(new InputStreamReader(in, StandardCharsets.UTF_8))) {
            StringBuilder b = new StringBuilder();
            String line;
            while ((line = r.readLine()) != null) {
                b.append(line).append('\n');
                if (b.length() > 1400) break;
            }
            return b.toString().trim();
        } catch (Exception e) { return ""; }
    }

    private static String httpMessage(int code, String body) {
        if (code == 401) return "认证失败（HTTP 401）：API Key 不正确";
        if (code == 404) return "接口不存在（HTTP 404）：检查 Base URL 是否以 /v1 结尾";
        if (code == 429) return "请求过多（HTTP 429）：稍后重试或换模型";
        String tail = body == null ? "" : body;
        if (tail.length() > 180) tail = tail.substring(0, 180);
        return "请求失败（HTTP " + code + "）" + (tail.length() == 0 ? "" : "\n" + tail);
    }

    /** Describe an image with the provider's vision model. Worker thread only. */
    public static String vision(AiConfig cfg, String base64, String mime, String question) {
        HttpURLConnection c = null;
        try {
            String model = "UNISOUND".equals(cfg.provider) ? "u2-radimed" : cfg.model;
            JSONObject body = new JSONObject();
            body.put("model", model);
            body.put("max_tokens", 700);
            JSONArray msgs = new JSONArray();
            JSONObject u = new JSONObject();
            u.put("role", "user");
            JSONArray content = new JSONArray();
            JSONObject t = new JSONObject();
            t.put("type", "text");
            t.put("text", (question == null ? "描述这张图片，提取其中所有可见文字、界面元素和关键信息。" : question));
            content.put(t);
            JSONObject img = new JSONObject();
            img.put("type", "image_url");
            JSONObject url = new JSONObject();
            url.put("url", "data:" + (mime == null ? "image/jpeg" : mime) + ";base64," + base64);
            img.put("image_url", url);
            content.put(img);
            u.put("content", content);
            msgs.put(u);
            body.put("messages", msgs);
            c = openStatic(endpoint(cfg.baseUrl, "/chat/completions"), cfg.apiKey);
            c.setConnectTimeout(15000);
            c.setReadTimeout(90000);
            c.setDoOutput(true);
            try (OutputStream os = c.getOutputStream()) {
                os.write(body.toString().getBytes(StandardCharsets.UTF_8));
            }
            int code = c.getResponseCode();
            String raw = read(code < 400 ? c.getInputStream() : c.getErrorStream());
            if (code < 200 || code >= 300) return null;
            JSONObject o = new JSONObject(raw);
            JSONArray choices = o.optJSONArray("choices");
            if (choices == null || choices.length() == 0) return null;
            JSONObject m = choices.optJSONObject(0).optJSONObject("message");
            if (m == null) return null;
            String text = m.optString("content", "");
            return text.length() == 0 ? null : text.trim();
        } catch (Exception e) {
            return null;
        } finally { if (c != null) try { c.disconnect(); } catch (Exception ignored) {} }
    }

    /** One-shot connectivity check. Call from a worker thread. */
    public static String test(AiConfig cfg) {
        try {
            String endpoint = endpoint(cfg.baseUrl, "/chat/completions");
            JSONObject body = new JSONObject();
            body.put("model", cfg.model);
            body.put("max_tokens", 8);
            JSONArray arr = new JSONArray();
            JSONObject u = new JSONObject();
            u.put("role", "user"); u.put("content", "Reply with OK");
            arr.put(u);
            body.put("messages", arr);
            HttpURLConnection c = openStatic(endpoint, cfg.apiKey);
            c.setDoOutput(true);
            try (OutputStream os = c.getOutputStream()) {
                os.write(body.toString().getBytes(StandardCharsets.UTF_8));
            }
            int code = c.getResponseCode();
            if (code >= 200 && code < 300) {
                c.disconnect();
                return "连接成功 · " + cfg.model + " 可用";
            }
            String err = read(c.getErrorStream());
            c.disconnect();
            return httpMessage(code, err);
        } catch (Exception e) {
            return "连接失败：" + (e.getMessage() == null ? e.toString() : e.getMessage());
        }
    }

    private static HttpURLConnection openStatic(String endpoint, String key) throws Exception {
        URL url = new URL(endpoint);
        HttpURLConnection c = (HttpURLConnection) url.openConnection();
        c.setRequestMethod("POST");
        c.setConnectTimeout(15000);
        c.setReadTimeout(30000);
        c.setRequestProperty("Content-Type", "application/json; charset=utf-8");
        c.setRequestProperty("User-Agent", "MoAgent/4.0 Android");
        if (key != null && key.trim().length() > 0) {
            c.setRequestProperty("Authorization", "Bearer " + key.trim());
        }
        return c;
    }

    /** GET /models with an Ollama /api/tags fallback. Call from a worker thread. */
    public static List<String> fetchModels(AiConfig cfg) {
        List<String> out = new ArrayList<>();
        HttpURLConnection c = null;
        try {
            String base = cfg.baseUrl == null ? "" : cfg.baseUrl.trim();
            if (base.endsWith("/")) base = base.substring(0, base.length() - 1);
            String url = base + (base.contains(":11434") || base.toLowerCase().contains("ollama")
                    ? "/api/tags" : "/models");
            c = (HttpURLConnection) new URL(url).openConnection();
            c.setRequestMethod("GET");
            c.setConnectTimeout(15000);
            c.setReadTimeout(30000);
            c.setRequestProperty("User-Agent", "MoAgent/4.0 Android");
            if (cfg.apiKey != null && cfg.apiKey.trim().length() > 0) {
                c.setRequestProperty("Authorization", "Bearer " + cfg.apiKey.trim());
            }
            int code = c.getResponseCode();
            String text = read(code >= 200 && code < 300 ? c.getInputStream() : c.getErrorStream());
            if (code < 200 || code >= 300) return out;
            JSONObject o = new JSONObject(text);
            JSONArray data = o.optJSONArray("data");
            if (data != null) {
                for (int i = 0; i < data.length(); i++) {
                    JSONObject m = data.optJSONObject(i);
                    if (m != null) {
                        String id = m.optString("id", "");
                        if (id.length() > 0) out.add(id);
                    }
                }
            }
            JSONArray models = o.optJSONArray("models");
            if (models != null) {
                for (int i = 0; i < models.length(); i++) {
                    JSONObject m = models.optJSONObject(i);
                    if (m != null) {
                        String id = m.optString("name", m.optString("model", ""));
                        if (id.length() > 0) out.add(id);
                    }
                }
            }
        } catch (Exception ignored) {
        } finally {
            if (c != null) try { c.disconnect(); } catch (Exception ignored) {}
        }
        java.util.Collections.sort(out);
        return out;
    }
}
