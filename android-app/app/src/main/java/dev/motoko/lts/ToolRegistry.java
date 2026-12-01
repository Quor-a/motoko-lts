package dev.motoko.lts;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.os.Environment;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.TimeUnit;

/**
 * The agent's real tool surface. Every entry here is callable by the model and
 * executes against the device - no simulated output.
 */
public final class ToolRegistry {
    private static volatile ShellRunner activeRunner;

    public static void cancelActive() {
        ShellRunner r = activeRunner;
        if (r != null) r.cancel();
    }
    public static final String[] NAMES = {
            "terminal_exec", "shizuku_exec", "android_api", "screenshot", "wireless_adb",
            "read_file", "write_file", "list_dir", "send_file", "web_fetch", "remember"
    };

    public static final class Result {
        public String text = "";
        public Attachment file;
        public boolean ok = true;
        public Result(String t) { text = t; }
        public Result(String t, boolean good) { text = t; ok = good; }
    }

    private ToolRegistry() {}

    public static String label(String name) {
        switch (name) {
            case "terminal_exec": return "终端·Motoko";
            case "shizuku_exec": return "Shizuku";
            case "android_api": return "Android·宿主";
            case "screenshot": return "屏幕截图";
            case "wireless_adb": return "无线调试";
            case "read_file": return "读取文件";
            case "write_file": return "写入文件";
            case "list_dir": return "目录浏览";
            case "send_file": return "发送文件";
            case "web_fetch": return "网页读取";
            case "remember": return "长期记忆";
            default: return name;
        }
    }

    public static JSONArray schema() {
        JSONArray tools = new JSONArray();
        tools.put(fn("terminal_exec", "在 Motoko LTS rootfs 内通过 proot/msh 执行 shell 命令，返回 stdout/stderr 与退出码；不是 Android 宿主 Toybox。用于查看 Motoko 系统、运行脚本、调试。",
                "command", "string", "要执行的 Motoko shell 命令"));
        tools.put(fn("shizuku_exec", "通过 Shizuku 的 Android shell UID 执行宿主命令，拥有高于普通应用的权限。仅用于 Android 系统操作、/data、系统设置、截图；不是 Motoko 终端。",
                "command", "string", "要执行的 shell 命令"));
        tools.put(fn("android_api", "直接调用 Android 宿主 API（不经过 proot/Shizuku）：info、battery、display、packages、setting、storage、network、power、user、vibrate；native 用于验证 C->JNI->Java 宿主桥。只读优先；写 setting 需要对应权限，失败会明确返回。",
                "action", "string", "info / battery / display / packages / setting / storage / network / power / user / vibrate / native",
                "query", "string", "可选：setting 用 system:key 或 secure:key[=value]；packages 用过滤词；vibrate 用毫秒；native 用 info/clock/random:N/android:action"));
        tools.put(fn("screenshot", "截取当前屏幕，返回一张 PNG 图片附件，可直接查看。无需参数。",
                null, null, null));
        tools.put(fn("wireless_adb", "管理无线 ADB 调试：status / enable / disable。Android 11+ 才支持无线调试开关。",
                "action", "string", "status、enable 或 disable"));
        tools.put(fn("read_file", "读取设备上的文本文件，返回前 20000 字符。",
                "path", "string", "绝对路径"));
        tools.put(fn("write_file", "把文本写入设备文件，必要时创建父目录。",
                "path", "string", "绝对路径", "content", "string", "文件内容"));
        tools.put(fn("list_dir", "列出目录内容与权限、大小。",
                "path", "string", "绝对路径，默认 /sdcard"));
        tools.put(fn("send_file", "把一个已存在的文件作为附件发给用户，图片会直接预览。",
                "path", "string", "绝对路径"));
        tools.put(fn("web_fetch", "抓取网页并返回纯文本（截断），用于查资料。",
                "url", "string", "http/https 地址"));
        tools.put(fn("remember", "写入一条跨会话长期记忆。只在用户明确要求记住、或确认了长期偏好/稳定事实时使用；不要保存密码、token 或一次性任务。",
                "text", "string", "要记住的稳定事实或偏好"));
        return tools;
    }

    private static JSONObject fn(String name, String desc, String... pairs) {
        JSONObject o = new JSONObject();
        try {
            o.put("type", "function");
            JSONObject f = new JSONObject();
            f.put("name", name);
            f.put("description", desc);
            JSONObject p = new JSONObject();
            p.put("type", "object");
            JSONObject props = new JSONObject();
            JSONArray req = new JSONArray();
            for (int i = 0; i + 2 < pairs.length + 1 && i + 1 < pairs.length; i += 2) {
                String key = pairs[i];
                String type = pairs[i + 1];
                if (key == null) continue;
                JSONObject one = new JSONObject();
                one.put("type", type);
                one.put("description", i + 2 < pairs.length ? pairs[i + 2] : key);
                props.put(key, one);
                req.put(key);
                if (i + 2 < pairs.length) i++;
                i--;
            }
            p.put("properties", props);
            p.put("required", req);
            f.put("parameters", p);
            o.put("function", f);
        } catch (Exception ignored) {}
        return o;
    }

    /** Execute on a worker thread; never call from the UI thread. */
    public static Result run(Context ctx, String name, JSONObject args) {
        try {
            switch (name == null ? "" : name) {
                case "terminal_exec": return terminal(ctx, args.optString("command", ""), false);
                case "shizuku_exec": return terminal(ctx, args.optString("command", ""), true);
                case "android_api": return new Result(HostApi.call(ctx, args.optString("action", "info"), args.optString("query", "")));
                case "screenshot": return screenshot(ctx);
                case "wireless_adb": return wireless(ctx, args.optString("action", "status"));
                case "read_file": return read(ctx, args.optString("path", ""));
                case "write_file": return write(ctx, args.optString("path", ""), args.optString("content", ""));
                case "list_dir": return list(ctx, args.optString("path", "/sdcard"));
                case "send_file": return send(ctx, args.optString("path", ""));
                case "web_fetch": return web(args.optString("url", ""));
                case "remember": {
                    String t = args.optString("text", "").trim();
                    if (t.length() == 0) return new Result("text 为空", false);
                    MemoryStore.add(ctx, t);
                    return new Result("已写入长期记忆：" + t);
                }
                default: return new Result("未知工具：" + name, false);
            }
        } catch (Throwable t) {
            return new Result("工具执行异常：" + t, false);
        }
    }

    private static Result terminal(Context ctx, String command, boolean forceShizuku) {
        if (command == null || command.trim().length() == 0) return new Result("command 为空", false);
        if (forceShizuku) {
            if (!ShizukuBridge.available()) return new Result("Shizuku 未运行", false);
            if (!ShizukuBridge.granted()) return new Result("Shizuku 未授权：请到 设置 · 权限中心 授权", false);
            String out = ShizukuBridge.exec(command);
            boolean ok = out.contains("\nexit 0") && !out.startsWith("Shizuku exec failed");
            return new Result(out, ok);
        }
        return motokoTerminal(ctx, command);
    }

    private static Result motokoTerminal(Context ctx, String command) {
        if (!Bootstrap.rootfsReady(ctx)) {
            return new Result("Motoko rootfs 尚未就绪：请先完成首次启动初始化，再执行终端命令。", false);
        }
        Bootstrap bs = new Bootstrap(ctx);
        ShellRunner runner = new ShellRunner(ctx, bs);
        activeRunner = runner;
        final StringBuilder b = new StringBuilder();
        try {
            int code = runner.run(command, line -> {
                if (b.length() < 12000) b.append(line).append('\n');
            });
            String out = b.toString();
            if (b.length() >= 12000) out += "[输出已截断]\n";
            return new Result("Motoko LTS · msh · proot\n" + out + "exit " + code, code == 0);
        } catch (Exception e) {
            return new Result("Motoko 终端执行失败：" + e, false);
        } finally {
            if (activeRunner == runner) activeRunner = null;
        }
    }

    private static Result screenshot(Context ctx) {
        File dir = ctx.getExternalFilesDir(null);
        if (dir == null) dir = new File(ctx.getFilesDir(), "shots");
        if (!dir.exists()) dir.mkdirs();
        File shot = new File(dir, "shot-" + System.currentTimeMillis() + ".png");
        String path = shot.getAbsolutePath();
        if (!ShizukuBridge.granted()) {
            return new Result("截图需要 Shizuku 授权：请先到设置 · 权限中心授权 Shizuku。", false);
        }
        String b64 = ShizukuBridge.execLarge("screencap -p | base64 -w0", 14_000_000);
        if (b64 != null && b64.length() > 100) {
            try {
                String payload = b64.replaceAll("(?s)\\nexit\\s+\\d+\\s*$", "").replaceAll("\\s+", "");
                byte[] png = android.util.Base64.decode(payload, android.util.Base64.DEFAULT);
                try (FileOutputStream os = new FileOutputStream(shot)) { os.write(png); }
            } catch (Exception e) {
                String out = ShizukuBridge.exec("screencap -p " + q(path) + " && echo OK");
                if (!shot.exists() || shot.length() == 0) return new Result("截图失败：" + out + " / " + e, false);
            }
        } else {
            String out = ShizukuBridge.exec("screencap -p " + q(path) + " && echo OK");
            if (!shot.exists() || shot.length() == 0) return new Result("截图失败：" + out, false);
        }
        Bitmap bm = BitmapFactory.decodeFile(path);
        if (bm == null) return new Result("截图已生成但无法解码：" + path, false);
        Attachment a = new Attachment();
        a.name = "屏幕截图.png"; a.mime = "image/png"; a.path = path; a.kind = "image";
        a.size = shot.length(); a.visualPath = path;
        Result r = new Result("已截取当前屏幕 · " + bm.getWidth() + "×" + bm.getHeight());
        r.file = a;
        return r;
    }

    private static Result wireless(Context ctx, String action) {
        String a = action == null ? "status" : action.toLowerCase();
        if (ShizukuBridge.granted()) {
            if ("enable".equals(a)) {
                String out = ShizukuBridge.exec("settings put global adb_wifi_enabled 1; svc wifi adb start 2>&1; settings get global adb_wifi_enabled");
                return new Result("无线 ADB 开启尝试完成\n" + out);
            }
            if ("disable".equals(a)) {
                String out = ShizukuBridge.exec("settings put global adb_wifi_enabled 0; svc wifi adb stop 2>&1; settings get global adb_wifi_enabled");
                return new Result("无线 ADB 关闭尝试完成\n" + out);
            }
            String out = ShizukuBridge.exec("settings get global adb_wifi_enabled; getprop ro.build.version.sdk; ip -f inet addr show wlan0 2>/dev/null | grep inet");
            return new Result("无线调试状态\n" + out);
        }
        return new Result("无线调试需要 Shizuku 授权。当前可用：“设置 · 权限中心”。", false);
    }

    private static File resolve(Context ctx, String path) {
        if (path == null || path.length() == 0) return new File("");
        if (path.equals("/sdcard") || path.startsWith("/sdcard/")
                || path.equals("/storage") || path.startsWith("/storage/")
                || path.equals("/data") || path.startsWith("/data/")
                || path.equals("/proc") || path.startsWith("/proc/")
                || path.equals("/dev") || path.startsWith("/dev/")
                || path.equals("/sys") || path.startsWith("/sys/")) {
            return new File(path);
        }
        Bootstrap bs = new Bootstrap(ctx);
        if (Bootstrap.rootfsReady(ctx)) return new File(bs.rootfs, path.replaceFirst("^/+", ""));
        return new File(path);
    }

    private static Result read(Context ctx, String path) {
        if (path == null || path.length() == 0) return new Result("path 为空", false);
        File f = resolve(ctx, path);
        if (f.exists() && f.canRead() && f.length() < 2_000_000) {
            try {
                String s = readText(f);
                return new Result(s.length() > 20000 ? s.substring(0, 20000) + "\n[已截断]" : s);
            } catch (Exception ignored) {}
        }
        if (ShizukuBridge.granted()) {
            String out = ShizukuBridge.exec("cat " + q(path) + " | head -c 20000");
            return new Result(out);
        }
        return new Result("无法读取：" + path, false);
    }

    private static Result write(Context ctx, String path, String content) {
        if (path == null || path.length() == 0) return new Result("path 为空", false);
        try {
            File f = resolve(ctx, path);
            File parent = f.getParentFile();
            if (parent != null && !parent.exists()) parent.mkdirs();
            try (FileOutputStream o = new FileOutputStream(f)) {
                o.write(content.getBytes(StandardCharsets.UTF_8));
            }
            return new Result("已写入 " + path + " · " + Attachment.human(f.length()));
        } catch (Exception e) {
            if (ShizukuBridge.granted()) {
                String b64 = android.util.Base64.encodeToString(content.getBytes(StandardCharsets.UTF_8), android.util.Base64.NO_WRAP);
                String parent = new File(path).getParent();
                String out = ShizukuBridge.exec("mkdir -p " + q(parent) + "; echo '" + b64 + "' | base64 -d > " + q(path) + "; wc -c " + q(path));
                return new Result("通过 Shizuku 写入\n" + out);
            }
            return new Result("写入失败：" + e, false);
        }
    }

    private static Result list(Context ctx, String path) {
        if (path == null || path.length() == 0) path = "/sdcard";
        File f = resolve(ctx, path);
        if (f.exists() && f.canRead()) {
            File[] files = f.listFiles();
            StringBuilder b = new StringBuilder(path).append("\n");
            if (files != null) for (File x : files) {
                b.append(x.isDirectory() ? "d " : "- ").append(x.getName())
                        .append("  ").append(x.isDirectory() ? "" : Attachment.human(x.length())).append('\n');
                if (b.length() > 12000) break;
            }
            return new Result(b.toString());
        }
        if (ShizukuBridge.granted()) return new Result(ShizukuBridge.exec("ls -la " + q(path)));
        return new Result("无法列出：" + path, false);
    }

    private static Result send(Context ctx, String path) {
        File f = resolve(ctx, path == null ? "" : path);
        if (!f.exists()) return new Result("文件不存在：" + path, false);
        Attachment a = AttachmentReader.fromPath(ctx, f);
        Result r = new Result("已附加 " + a.name + " · " + Attachment.human(a.size));
        r.file = a;
        return r;
    }

    private static Result web(String url) {
        if (url == null || !(url.startsWith("http://") || url.startsWith("https://"))) {
            return new Result("url 必须是 http/https", false);
        }
        HttpURLConnection c = null;
        try {
            c = (HttpURLConnection) new URL(url).openConnection();
            c.setConnectTimeout(12000); c.setReadTimeout(25000);
            c.setRequestProperty("User-Agent", "Mozilla/5.0 MoAgent");
            int code = c.getResponseCode();
            InputStream in = code < 400 ? c.getInputStream() : c.getErrorStream();
            String raw = readAll(in);
            String text = raw.replaceAll("(?is)<script.*?</script>", " ")
                    .replaceAll("(?is)<style.*?</style>", " ")
                    .replaceAll("(?s)<[^>]+>", " ")
                    .replaceAll("&nbsp;", " ").replaceAll("&amp;", "&")
                    .replaceAll("&lt;", "<").replaceAll("&gt;", ">")
                    .replaceAll("\\s+", " ").trim();
            if (text.length() > 12000) text = text.substring(0, 12000) + "\n[已截断]";
            return new Result("HTTP " + code + "\n" + text, code < 400);
        } catch (Exception e) {
            return new Result("抓取失败：" + e, false);
        } finally { if (c != null) c.disconnect(); }
    }

    private static String readAll(InputStream in) throws Exception {
        if (in == null) return "";
        StringBuilder b = new StringBuilder();
        try (BufferedReader r = new BufferedReader(new InputStreamReader(in, StandardCharsets.UTF_8))) {
            String line;
            while ((line = r.readLine()) != null) {
                b.append(line).append('\n');
                if (b.length() > 400000) break;
            }
        }
        return b.toString();
    }

    private static String readText(File f) throws Exception {
        StringBuilder b = new StringBuilder();
        try (BufferedReader r = new BufferedReader(new InputStreamReader(
                new java.io.FileInputStream(f), StandardCharsets.UTF_8))) {
            String line;
            while ((line = r.readLine()) != null) b.append(line).append('\n');
        }
        return b.toString();
    }

    private static String q(String s) { return "'" + (s == null ? "" : s.replace("'", "'\\''")) + "'"; }

    public static String oneLine(String s) {
        if (s == null) return "";
        s = s.replace('\n', ' ');
        return s.length() > 90 ? s.substring(0, 90) + "…" : s;
    }
}
