package dev.motoko.lts;

import android.content.Context;
import android.content.res.AssetManager;
import android.os.Build;
import android.system.Os;
import android.util.Log;

import org.tukaani.xz.XZInputStream;

import java.io.*;
import java.util.zip.GZIPInputStream;

/** First-run setup: copy proot, unpack the ABI-matched Motoko LTS rootfs. */
public final class Bootstrap {
    private static final String TAG = "MotokoBootstrap";
    public static final String ROOTFS_VERSION = "5.7";
    private static final String PROOT_VERSION = "5.0";

    public final File base, rootfs, prootDir, tmp, data, security, selinuxfs, venv;
    private final Context ctx;

    public Bootstrap(Context ctx) {
        this.ctx = ctx.getApplicationContext();
        this.base = new File(ctx.getFilesDir(), "motoko");
        this.rootfs = new File(base, "rootfs");
        this.prootDir = new File(base, "proot");
        this.tmp = new File(base, "tmp");
        this.data = new File(base, "data");
        this.venv = new File(data, "motoko/venv");
        this.security = new File(data, "motoko/security");
        this.selinuxfs = new File(security, "selinuxfs");
    }

    public interface Progress { void onStep(String text); }

    public boolean isReady() {
        return rootfsReady(ctx);
    }

    public static boolean rootfsReady(Context ctx) {
        Bootstrap b = new Bootstrap(ctx);
        return new File(b.rootfs, ".motoko-ok-" + ROOTFS_VERSION).isFile();
    }

    public synchronized void ensure(Progress p) throws IOException {
        base.mkdirs();
        tmp.mkdirs();
        ensureData();
        ensureVenv();
        installProot(p);
        if (isReady()) {
            ensureRuntimeDirs();
            ensureVenv();
            installOverlay();
            installShims();
            rebrandRootfs();
            return;
        }

        p.onStep("清理未完成的 rootfs…");
        deleteTree(rootfs);
        rootfs.mkdirs();
        File marker = new File(rootfs, ".motoko-ok-" + ROOTFS_VERSION);

        p.onStep("解包 Motoko 用户态（约 15 MB，首次需要 30–60 秒）…");
        try (InputStream raw = ctx.getAssets().open(rootfsAsset());
             XZInputStream xz = new XZInputStream(raw)) {
            TarExtractor tx = new TarExtractor(rootfs, n -> p.onStep("已解包 " + n + " 项…"));
            int n = tx.extract(xz);
            Log.i(TAG, "rootfs extracted: " + n + " entries");
        }
        // Proot needs the root user home present; archive has it, but be defensive.
        new File(rootfs, "root").mkdirs();
        new File(rootfs, "tmp").mkdirs();
        ensureRuntimeDirs();
        installOverlay();
        writeText(marker, ROOTFS_VERSION);
        installShims();
        rebrandRootfs();
        p.onStep("rootfs 就绪");
    }

    /** Remove the old distribution name from the terminal image. */
    /** ABI-matched rootfs: arm64-v8a -> arm64, x86_64 -> x86_64. */
    private static boolean isArm() {
        String abi = Build.SUPPORTED_ABIS.length > 0 ? Build.SUPPORTED_ABIS[0] : "arm64-v8a";
        return abi.startsWith("arm64") || abi.startsWith("aarch64");
    }

    private static String rootfsAsset() {
        return isArm() ? "motoko-rootfs-arm64.tar.xz" : "motoko-rootfs-x86_64.tar.xz";
    }

    private void rebrandRootfs() {
        File os = new File(rootfs, "etc/os-release");
        if (os.isFile()) {
            try {
                writeText(os, "PRETTY_NAME=\"Motoko LTS 1.0 (Android proot)\"\n"
                        + "NAME=\"Motoko LTS\"\n"
                        + "VERSION_ID=\"1.0\"\n"
                        + "VERSION=\"1.0 (Aurora)\"\n"
                        + "VERSION_CODENAME=aurora\n"
                        + "ID=motoko\n"
                        + "ID_LIKE=linux\n"
                        + "HOME_URL=\"https://motoko.dev/\"\n"
                        + "SUPPORT_URL=\"https://motoko.dev/support\"\n"
                        + "BUG_REPORT_URL=\"https://motoko.dev/issues\"\n"
                        + "MOTOKO_BASE=\"Motoko Bootstrap\"\n"
                        + "MOTOKO_SHELL=\"msh\"\n"
                        + "MOTOKO_PACKAGE_MANAGER=\"motoko pkg\"\n");
            } catch (Exception ignored) {}
        }
        File issue = new File(rootfs, "etc/issue");
        try { writeText(issue, "Motoko LTS 1.0 \\n \\l\n"); }
        catch (Exception ignored) {}
        File hostname = new File(rootfs, "etc/hostname");
        try { writeText(hostname, "moagent\n"); } catch (Exception ignored) {}
        patchText(new File(rootfs, "etc/hosts"), "motoko", "moagent");
    }

    private void patchText(File f, String from, String to) {
        if (!f.isFile()) return;
        try {
            byte[] raw = new byte[(int) f.length()];
            try (java.io.FileInputStream in = new java.io.FileInputStream(f)) {
                int off = 0, n;
                while (off < raw.length && (n = in.read(raw, off, raw.length - off)) > 0) off += n;
                if (off != raw.length) raw = java.util.Arrays.copyOf(raw, off);
            }
            String s = new String(raw, "UTF-8");
            if (!s.contains(from)) return;
            s = s.replace(from, to);
            try (java.io.FileOutputStream out = new java.io.FileOutputStream(f)) {
                out.write(s.getBytes("UTF-8"));
            }
        } catch (Exception ignored) {}
    }

    /**
     * Motoko's own /data. It lives in the app's private files, is bound to
     * /data inside proot, and survives rootfs replacement. Android's system
     * /data is never touched or exposed here.
     */
    private void ensureData() throws IOException {
        data.mkdirs();
        boolean fresh = !new File(data, ".motoko-data").isFile();
        if (fresh) migrateRootfsData();
        String[] dirs = {
                "motoko/cache", "motoko/config", "motoko/log", "motoko/run",
                "motoko/security", "motoko/security/selinuxfs",
                "app", "local/tmp", "media/0", "system"
        };
        for (String d : dirs) new File(data, d).mkdirs();
        chmod(data, 0700);
        for (String d : new String[]{"motoko", "motoko/security", "app", "local", "local/tmp", "media", "media/0", "system"}) {
            chmod(new File(data, d), 0700);
        }
        File marker = new File(data, ".motoko-data");
        if (!marker.isFile()) {
            writeText(marker, "MOTOKO_DATA_VERSION=1\nROOT=/data\n");
        }
        File labels = new File(security, "labels.tsv");
        if (!labels.isFile()) writeText(labels, "");
        File audit = new File(security, "audit.log");
        if (!audit.isFile()) writeText(audit, "");
        File mode = new File(security, "mode");
        if (!mode.isFile()) writeText(mode, "0\n");
        writeIfMissing(new File(selinuxfs, "enforce"), "0\n");
        writeIfMissing(new File(selinuxfs, "policyvers"), "33\n");
        writeIfMissing(new File(selinuxfs, "mls"), "1\n");
        writeIfMissing(new File(selinuxfs, "checkreqprot"), "0\n");
        writeIfMissing(new File(selinuxfs, "status"), "permissive\n");
        writeIfMissing(new File(selinuxfs, "README"), "Motoko LTS user-space selinuxfs\n");
    }

    /** One-time import for users who created files in the old rootfs /data. */
    private void migrateRootfsData() {
        File old = new File(rootfs, "data");
        if (!old.isDirectory() || data.equals(old)) return;
        copyTree(old, data);
    }

    private void copyTree(File from, File to) {
        File[] kids = from.listFiles();
        if (kids == null) return;
        to.mkdirs();
        for (File f : kids) {
            File dst = new File(to, f.getName());
            if (f.isDirectory()) {
                copyTree(f, dst);
            } else if (f.isFile()) {
                try (FileInputStream in = new FileInputStream(f);
                     FileOutputStream out = new FileOutputStream(dst)) {
                    byte[] b = new byte[8192];
                    int n;
                    while ((n = in.read(b)) > 0) out.write(b, 0, n);
                } catch (Exception ignored) {}
            }
        }
    }

    private static void writeIfMissing(File f, String text) {
        if (f.isFile()) return;
        try { writeText(f, text); } catch (Exception ignored) {}
    }

    /**
     * The base user space is itself the virtual environment.  Its /sys, /dev,
     * /run, /storage and network config are Motoko-owned trees; /proc remains
     * the shared kernel view because proot cannot virtualize syscalls.
     */
    private void ensureVenv() {
        String[] dirs = {
                "sys/kernel", "sys/devices/system/cpu", "sys/class/net/lo",
                "sys/fs/cgroup", "sys/fs/selinux", "sys/block",
                "dev/pts", "dev/shm", "dev/socket",
                "proc", "run/motoko", "storage", "network", "config"
        };
        for (String d : dirs) new File(venv, d).mkdirs();
        chmod(venv, 0700);

        int cpus = Math.max(1, Runtime.getRuntime().availableProcessors());
        writeIfMissing(new File(venv, "sys/kernel/ostype"), "Linux\n");
        writeIfMissing(new File(venv, "sys/kernel/osrelease"),
                System.getProperty("os.version", "unknown") + "\n");
        writeIfMissing(new File(venv, "sys/kernel/version"), "#motoko-venv\n");
        writeIfMissing(new File(venv, "sys/kernel/hostname"), "motoko\n");
        writeIfMissing(new File(venv, "sys/devices/system/cpu/online"),
                cpus == 1 ? "0\n" : "0-" + (cpus - 1) + "\n");
        writeIfMissing(new File(venv, "sys/class/net/lo/address"), "00:00:00:00:00:00\n");
        writeIfMissing(new File(venv, "sys/class/net/lo/mtu"), "65536\n");
        writeIfMissing(new File(venv, "sys/class/net/lo/operstate"), "unknown\n");
        writeIfMissing(new File(venv, "sys/class/net/lo/type"), "772\n");
        writeIfMissing(new File(venv, "sys/README"),
                "Motoko virtual sysfs: owned by the base user space, not Android /sys.\n");
        writeIfMissing(new File(venv, "sys/fs/cgroup/README"), "virtual cgroup root\n");
        writeIfMissing(new File(venv, "sys/block/README"), "virtual block devices\n");

        writeIfMissing(new File(venv, "proc/README"),
                "Motoko virtual environment metadata.  /proc remains the kernel view.\n");
        writeIfMissing(new File(venv, "proc/version"), "Motoko virtual environment\n");
        writeIfMissing(new File(venv, "proc/cmdline"), "motoko.venv=1\n");
        writeIfMissing(new File(venv, "proc/mounts"),
                "motoko /data motoko rw 0 0\n"
                + "venv-sys /sys motoko rw 0 0\n"
                + "venv-dev /dev motoko rw 0 0\n");

        // Files are bind targets for host device nodes.  They must exist before
        // proot starts; the actual node is bound over them in ShellRunner.
        String[] nodes = {"null", "zero", "full", "random", "urandom", "tty", "console", "ptmx",
                "binder", "hwbinder", "vndbinder", "ashmem"};
        for (String n : nodes) {
            File f = new File(venv, "dev/" + n);
            if (!f.exists()) try { f.createNewFile(); chmod(f, 0666); } catch (Exception ignored) {}
        }
        symlinkIfMissing(new File(venv, "dev/fd"), "/proc/self/fd");
        symlinkIfMissing(new File(venv, "dev/stdin"), "/proc/self/fd/0");
        symlinkIfMissing(new File(venv, "dev/stdout"), "/proc/self/fd/1");
        symlinkIfMissing(new File(venv, "dev/stderr"), "/proc/self/fd/2");
        for (String n : new String[]{"camera", "microphone", "gps", "wifi", "bluetooth"}) {
            writeIfMissing(new File(venv, "dev/" + n), "virtual: provider=motoko\n");
        }
        writeIfMissing(new File(venv, "dev/README"),
                "Motoko virtual /dev. Host device nodes are bound read/write over the placeholders.\n");

        writeIfMissing(new File(venv, "network/interfaces"),
                "lo: flags=73<UP,LOOPBACK,RUNNING> mtu 65536\n"
                + "    inet 127.0.0.1 netmask 255.0.0.0\n");
        writeIfMissing(new File(venv, "network/resolv.conf"), "nameserver 127.0.0.1\n");
        writeIfMissing(new File(venv, "network/hosts"), "127.0.0.1 localhost motoko\n");
        writeIfMissing(new File(venv, "storage/README"), "Motoko virtual storage root\n");
        writeIfMissing(new File(venv, "meta"),
                "MOTOKO_VENV=1\nROOT=/\nPROC=shared-kernel\nDEV=/dev\nSYS=/sys\n");
    }

    private void symlinkIfMissing(File link, String target) {
        if (link.exists()) return;
        try { Os.symlink(target, link.getAbsolutePath()); } catch (Exception ignored) {}
    }

    /** Proot bind targets must exist in the guest tree. */
    private void ensureRuntimeDirs() {
        new File(rootfs, "data").mkdirs();
        new File(rootfs, "dev").mkdirs();
        new File(rootfs, "sys/fs/selinux").mkdirs();
        new File(rootfs, "run/motoko").mkdirs();
        new File(rootfs, "storage").mkdirs();
        new File(rootfs, "host-sys").mkdirs();
        new File(rootfs, "etc/motoko/network").mkdirs();
        new File(rootfs, "vendor").mkdirs();
        new File(rootfs, "odm").mkdirs();
        new File(rootfs, "product").mkdirs();
        new File(rootfs, "system_ext").mkdirs();
        new File(rootfs, "apex").mkdirs();
    }

    /**
     * Runtime overlay copied from APK assets. This lets an existing rootfs
     * receive the /data + SELinux layer without deleting user files.
     */
    private void installOverlay() throws IOException {
        copyAssetTree("motoko-overlay", rootfs, "");
    }

    private void copyAssetTree(String assetPath, File outRoot, String rel) throws IOException {
        AssetManager am = ctx.getAssets();
        String[] kids = am.list(assetPath);
        if (kids == null || kids.length == 0) {
            File out = new File(outRoot, rel);
            out.getParentFile().mkdirs();
            // Never reset the administrator's SELinux mode on every launch.
            if (rel.equals("etc/selinux/config") && out.isFile()) return;
            copyAssetForce(assetPath, out, 0644);
            boolean exec = rel.startsWith("usr/bin/") || rel.startsWith("usr/local/bin/")
                    || (rel.startsWith("usr/lib/motoko/security/") && rel.endsWith(".sh"));
            chmod(out, exec ? 0755 : 0644);
            return;
        }
        for (String kid : kids) {
            String childAsset = assetPath + "/" + kid;
            String childRel = rel.length() == 0 ? kid : rel + "/" + kid;
            File child = new File(outRoot, childRel);
            if (am.list(childAsset).length > 0) {
                child.mkdirs();
                copyAssetTree(childAsset, outRoot, childRel);
            } else {
                child.getParentFile().mkdirs();
                if (childRel.equals("etc/selinux/config") && child.isFile()) continue;
                copyAssetForce(childAsset, child, 0644);
                boolean exec = childRel.startsWith("usr/bin/") || childRel.startsWith("usr/local/bin/")
                        || (childRel.startsWith("usr/lib/motoko/security/") && childRel.endsWith(".sh"));
                chmod(child, exec ? 0755 : 0644);
            }
        }
    }

    /**
     * figlet from Alpine looks for fonts in /usr/share/figlet/fonts, but the
     * package installs them under /opt/alpine. A tiny /usr/local/bin wrapper
     * sets FIGLET_FONTDIR so plain `figlet Motoko` works out of the box.
     */
    private void installShims() {
        File bin = new File(rootfs, "usr/local/bin");
        File shim = new File(bin, "figlet");
        if (shim.isFile() && shim.length() > 0) return;
        try {
            bin.mkdirs();
            String s = "#!/bin/sh\n"
                    + "BIN=/opt/compat/apk/root/usr/bin/figlet\n"
                    + "if [ ! -x \"$BIN\" ]; then\n"
                    + "  echo 'figlet: not installed. run: motoko compat apk install figlet' >&2\n"
                    + "  exit 127\n"
                    + "fi\n"
                    + "FIGLET_FONTDIR=\"${FIGLET_FONTDIR:-/opt/compat/apk/root/usr/share/figlet/fonts}\"\n"
                    + "export FIGLET_FONTDIR\n"
                    + "exec \"$BIN\" \"$@\"\n";
            writeText(shim, s);
            chmod(shim, 0755);
            Log.i(TAG, "figlet shim installed");
        } catch (Exception e) {
            Log.w(TAG, "figlet shim failed: " + e.getMessage());
        }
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
        String abi = isArm() ? "arm64" : "x86_64";
        copyAsset("proot/" + abi + "/proot", new File(prootDir, "proot"), 0700);
        copyAsset("proot/" + abi + "/loader", new File(prootDir, "loader"), 0700);
        copyAsset("proot/" + abi + "/libtalloc.so.2", new File(prootDir, "lib/libtalloc.so.2"), 0700);
        copyAsset("proot/" + abi + "/libandroid-shmem.so", new File(prootDir, "lib/libandroid-shmem.so"), 0700);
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

    private void copyAssetForce(String name, File out, int mode) throws IOException {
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
