package dev.motoko.lts;

import android.content.pm.PackageManager;
import android.os.IBinder;
import android.os.ParcelFileDescriptor;

import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;

import moe.shizuku.server.IRemoteProcess;
import moe.shizuku.server.IShizukuService;
import rikka.shizuku.Shizuku;
import rikka.shizuku.ShizukuBinderWrapper;

/** Real Shizuku client bridge, ported from ChengYan's shell-UID integration. */
public final class ShizukuBridge {
    public static final int REQUEST_CODE = 9201;
    public interface Callback { void result(boolean granted); }

    private static volatile Callback pending;
    private static Shizuku.OnRequestPermissionResultListener listener;

    private ShizukuBridge() {}

    public static boolean available() {
        try { return Shizuku.pingBinder(); }
        catch (Throwable t) { return false; }
    }

    public static boolean granted() {
        try {
            return available() && Shizuku.checkSelfPermission() == PackageManager.PERMISSION_GRANTED;
        } catch (Throwable t) { return false; }
    }

    public static int version() {
        try { return available() ? Shizuku.getVersion() : -1; }
        catch (Throwable t) { return -1; }
    }

    public static void request(Callback callback) {
        pending = callback;
        if (listener == null) {
            listener = (requestCode, grantResult) -> {
                if (requestCode != REQUEST_CODE) return;
                Callback cb = pending;
                pending = null;
                if (cb != null) cb.result(grantResult == PackageManager.PERMISSION_GRANTED);
            };
            try { Shizuku.addRequestPermissionResultListener(listener); }
            catch (Throwable ignored) {}
        }
        try { Shizuku.requestPermission(REQUEST_CODE); }
        catch (Throwable t) {
            Callback cb = pending; pending = null;
            if (cb != null) cb.result(false);
        }
    }

    /** Run a shell command through Shizuku's shell UID and return stdout/stderr. */
    public static String exec(String command) { return execLarge(command, 1600); }

    /** Same as exec, with a larger capture window for screenshots / base64 payloads. */
    public static String execLarge(String command, int limit) {
        IRemoteProcess process = null;
        try {
            IBinder binder = Shizuku.getBinder();
            if (binder == null) return "Shizuku binder unavailable";
            IShizukuService service = IShizukuService.Stub.asInterface(new ShizukuBinderWrapper(binder));
            process = service.newProcess(new String[]{"sh", "-c", command}, null, null);
            String out = read(process.getInputStream(), limit);
            String err = read(process.getErrorStream(), 2048);
            int code = process.waitFor();
            String text = (out + err).trim();
            return text + "\nexit " + code;
        } catch (Throwable t) {
            return "Shizuku exec failed: " + t;
        } finally {
            if (process != null) try { process.destroy(); } catch (Throwable ignored) {}
        }
    }

    private static String read(ParcelFileDescriptor descriptor, int limit) throws Exception {
        if (descriptor == null) return "";
        try (BufferedReader reader = new BufferedReader(new InputStreamReader(
                new ParcelFileDescriptor.AutoCloseInputStream(descriptor), StandardCharsets.UTF_8))) {
            StringBuilder text = new StringBuilder();
            String line;
            while ((line = reader.readLine()) != null) {
                text.append(line).append('\n');
                if (text.length() > limit) break;
            }
            return text.toString();
        }
    }
}
