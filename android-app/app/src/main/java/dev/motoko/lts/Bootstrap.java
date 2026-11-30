package dev.motoko.lts;

import android.content.Context;
import android.content.res.AssetManager;
import android.system.Os;
import android.util.Log;

import org.tukaani.xz.XZInputStream;

import java.io.*;
import java.util.zip.GZIPInputStream;

/** First-run setup: copy proot, unpack the arm64 Motoko rootfs. */
public final class Bootstrap {
    private static final String TAG = "MotokoBootstrap";
    public static final String ROOTFS_VERSION = "3.0";
    private static final String PROOT_VERSION = "3.0";

    public final File base, rootfs, prootDir, tmp;
    private final Context ctx;

    public Bootstrap(Context ctx) {
        this.ctx = ctx.getApplicationContext();
        this.base = new File(ctx.getFilesDir(), "motoko");
        this.rootfs = new File(base, "rootfs");
        this.prootDir = new File(base, "proot");
        this.tmp = new File(base, "tmp");
    }

    public interface Progress { void onStep(String text); }

    public boolean isReady() {
        return new File(rootfs, ".motoko-ok-" + ROOTFS_VERSION).isFile();
    }

    public synchronized void ensure(Progress p) throws IOException {
        base.mkdirs();
        tmp.mkdirs();
        installProot(p);
        if (isReady()) return;

        p.onStep("清理未完成的 rootfs…");
        deleteTree(rootfs);
        rootfs.mkdirs();
        File marker = new File(rootfs, ".motoko-ok-" + ROOTFS_VERSION);

        p.onStep("解包 rootfs（约 36 MB，首次需要 1–2 分钟）…");
        try (InputStream raw = ctx.getAssets().open("motoko-rootfs.tar.xz");
             XZInputStream xz = new XZInputStream(raw)) {
            TarExtractor tx = new TarExtractor(rootfs, n -> p.onStep("已解包 " + n + " 项…"));
            int n = tx.extract(xz);
            Log.i(TAG, "rootfs extracted: " + n + " entries");
        }
        // Proot needs the root user home present; archive has it, but be defensive.
        new File(rootfs, "root").mkdirs();
        new File(rootfs, "tmp").mkdirs();
        writeText(marker, ROOTFS_VERSION);
        p.onStep("rootfs 就绪");
    }

    private void installProot(Progress p) throws IOException {
        p.onStep("安装 proot 运行层…");
        File stamp = new File(prootDir, ".version");
        String have = stamp.isFile() ? readText(stamp).trim() : "";
        if (!PROOT_VERSION.equals(have)) {
            // APK upgrades may ship a different proot; never keep the old binary.
            deleteTree(prootDir);
        }
        prootDir.mkdirs();
        new File(prootDir, "lib").mkdirs();
        copyAsset("proot/proot", new File(prootDir, "proot"), 0700);
        copyAsset("proot/loader", new File(prootDir, "loader"), 0700);
        copyAsset("proot/lib/libtalloc.so.2", new File(prootDir, "lib/libtalloc.so.2"), 0700);
        copyAsset("proot/lib/libandroid-shmem.so", new File(prootDir, "lib/libandroid-shmem.so"), 0700);
        chmod(new File(prootDir, "proot"), 0700);
        chmod(new File(prootDir, "loader"), 0700);
        writeText(stamp, PROOT_VERSION);
    }

    private void copyAsset(String name, File out, int mode) throws IOException {
        if (out.isFile() && out.length() > 0) return;
        try (InputStream in = ctx.getAssets().open(name);
             FileOutputStream fos = new FileOutputStream(out)) {
            byte[] b = new byte[8192];
            int n;
            while ((n = in.read(b)) > 0) fos.write(b, 0, n);
        }
        chmod(out, mode);
    }

    private static void chmod(File f, int mode) {
        try { Os.chmod(f.getAbsolutePath(), mode); } catch (Exception ignored) {}
    }

    private static String readText(File f) throws IOException {
        try (FileInputStream in = new FileInputStream(f)) {
            byte[] b = new byte[(int) Math.min(f.length(), 4096)];
            int n = in.read(b);
            return n <= 0 ? "" : new String(b, 0, n, "UTF-8");
        }
    }

    private static void writeText(File f, String s) throws IOException {
        try (FileOutputStream out = new FileOutputStream(f)) {
            out.write(s.getBytes("UTF-8"));
        }
    }

    public static void deleteTree(File f) {
        if (f == null || !f.exists()) return;
        if (f.isDirectory()) {
            File[] kids = f.listFiles();
            if (kids != null) for (File k : kids) deleteTree(k);
        }
        //noinspection ResultOfMethodCallIgnored
        f.delete();
    }
}
