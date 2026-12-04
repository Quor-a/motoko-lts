package dev.motoko.lts;

import android.content.Context;
import android.content.res.AssetManager;
import android.os.Build;
import android.system.Os;
import android.util.Log;

import org.tukaani.xz.XZInputStream;

import java.io.*;

/** First-run setup: copy proot, unpack the ABI-matched Motoko LTS rootfs. */
public final class Bootstrap {
    private static final String TAG = "MotokoBootstrap";
    private static final String APPLET_TARGET = "/usr/lib/motoko/bin/motoko-mo";
    public static final String ROOTFS_VERSION = "5.7";
    private static final String PROOT_VERSION = "5.0";
    private static final String TMUX_VERSION = "3.4-1build1-r2";

    public final File base, rootfs, prootDir, tmp, data, security, selinuxfs;
    private final Context ctx;

    public Bootstrap(Context ctx) {
        this.ctx = ctx.getApplicationContext();
        this.base = new File(ctx.getFilesDir(), "motoko");
        this.rootfs = new File(base, "rootfs");
        this.prootDir = new File(base, "proot");
        this.tmp = new File(base, "tmp");
        this.data = new File(base, "data");
        this.security = new File(data, "motoko/security");
        this.selinuxfs = new File(security, "selinuxfs");
    }

    public interface Progress { void onStep(String text); }

    /** Remove QEMU/guest-kernel state left by 5.5.7 and earlier. */
    private void cleanupLegacyVm() {
        for (String name : new String[]{"vm", "qemu"}) {
            File old = new File(base, name);
            if (old.exists()) {
                deleteTree(old);
                Log.i(TAG, "removed legacy VM state: " + old);
            }
        }
    }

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
        cleanupLegacyVm();
        ensureData();
        installProot(p);
        if (isReady()) {
            ensureRuntimeDirs();
            installOverlay();
            installTmux();
            installShims();
            repairShellAndEnvironment();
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
        installTmux();
        writeText(marker, ROOTFS_VERSION);
        installShims();
        repairShellAndEnvironment();
        rebrandRootfs();
        p.onStep("rootfs 就绪");
    }

    /** Remove the old distribution name from the terminal image. */
    /** ABI-matched rootfs: arm64-v8a -> arm64, x86_64 -> x86_64. */
    public static boolean isArm() {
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
            makeWritable(f);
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

    /** Proot bind targets must exist in the guest tree. */
    private void ensureRuntimeDirs() {
        new File(rootfs, "data").mkdirs();
        new File(rootfs, "dev").mkdirs();
        new File(rootfs, "sys/fs/selinux").mkdirs();
        new File(rootfs, "run/motoko").mkdirs();
        new File(rootfs, "workspace").mkdirs();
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
        copyAssetTree("motoko-overlay", rootfs, "", true);
        forceExecTree(new File(rootfs, "usr/lib/motoko/bin"));
    }

    /** 墨语言工具链必须可执行：assets 复制不保留 unix mode，显式补。 */
    private void forceExecTree(File dir) {
        File[] kids = dir.listFiles();
        if (kids == null) return;
        for (File f : kids) {
            if (f.isDirectory()) {
                forceExecTree(f);
            } else {
                chmod(f, 0755);
            }
        }
    }

    /**
     * tmux is a larger per-ABI bundle (binary + glibc libraries). Install it
     * once and reuse it across launches; do not rewrite 6 MB every boot.
     */
    private void installTmux() {
        String abi = isArm() ? "arm64" : "x86_64";
        File parent = new File(rootfs, "opt/motoko/tmux");
        File target = new File(parent, abi);
        File binary = new File(target, "usr/bin/tmux");
        File marker = new File(base, "tmux.version");
        try {
            String have = marker.isFile() ? readText(marker).trim() : "";
            if (binary.isFile() && TMUX_VERSION.equals(have)) return;
            deleteTree(target);
            copyAssetTree("motoko-overlay/opt/motoko/tmux/" + abi, parent, abi);
            writeText(marker, TMUX_VERSION);
            Log.i(TAG, "tmux bundle installed for " + abi);
        } catch (Exception e) {
            // A missing tmux bundle must not prevent the terminal from starting.
            Log.w(TAG, "tmux bundle not installed: " + e.getMessage());
        }
    }

    private void copyAssetTree(String assetPath, File outRoot, String rel) throws IOException {
        copyAssetTree(assetPath, outRoot, rel, false);
    }

    private void copyAssetTree(String assetPath, File outRoot, String rel, boolean skipTmux) throws IOException {
        if (skipTmux && rel.startsWith("opt/motoko/tmux")) return;
        AssetManager am = ctx.getAssets();
        String[] kids = am.list(assetPath);
        if (kids == null || kids.length == 0) {
            File out = new File(outRoot, rel);
            out.getParentFile().mkdirs();
            // Never reset the administrator's SELinux mode on every launch.
            if (rel.equals("etc/selinux/config") && out.isFile()) return;
            copyAssetForce(assetPath, out, 0644);
            boolean exec = rel.startsWith("usr/bin/") || rel.startsWith("usr/local/bin/")
                    || rel.startsWith("usr/lib/motoko/bin/")
                    || rel.startsWith("bin/") || rel.startsWith("opt/motoko/tmux/")
                    || (rel.startsWith("usr/lib/motoko/security/") && rel.endsWith(".sh"));
            chmod(out, exec ? 0755 : 0644);
            return;
        }
        for (String kid : kids) {
            String childAsset = assetPath + "/" + kid;
            String childRel = rel.length() == 0 ? kid : rel + "/" + kid;
            if (skipTmux && childRel.startsWith("opt/motoko/tmux")) continue;
            File child = new File(outRoot, childRel);
            if (am.list(childAsset).length > 0) {
                child.mkdirs();
                copyAssetTree(childAsset, outRoot, childRel, skipTmux);
            } else {
                child.getParentFile().mkdirs();
                if (childRel.equals("etc/selinux/config") && child.isFile()) continue;
                copyAssetForce(childAsset, child, 0644);
                boolean exec = childRel.startsWith("usr/bin/") || childRel.startsWith("usr/local/bin/")
                        || childRel.startsWith("usr/lib/motoko/bin/")
                        || childRel.startsWith("bin/") || childRel.startsWith("opt/motoko/tmux/")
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
    /**
     * Repair the parts of the rootfs that a previous in-app agent or an
     * incompatible overlay update could have broken. This is intentionally
     * idempotent and runs on every launch, not only on a fresh install.
     *
     * The shell is the one thing the terminal cannot recover from without
     * Java being alive: /bin/sh points at /usr/bin/msh. If that script is
     * missing, the terminal can never start. Re-copy it from the APK and
     * recreate the symlinks before the first ShellRunner is constructed.
     */
    private void repairShellAndEnvironment() {
        File bin = new File(rootfs, "bin");
        bin.mkdirs();

        File msh = new File(rootfs, "usr/bin/msh");
        if (!msh.isFile() || msh.length() == 0) {
            try {
                msh.getParentFile().mkdirs();
                if (isSymlink(msh)) msh.delete();
                copyAssetForce("motoko-overlay/usr/bin/msh", msh, 0755);
                Log.i(TAG, "restored missing /usr/bin/msh from APK assets");
            } catch (Exception e) {
                Log.w(TAG, "could not restore /usr/bin/msh: " + e.getMessage());
            }
        } else {
            chmod(msh, 0755);
        }

        // /bin/msh is kept for scripts that assume it is a real path rather
        // than a command.
        // /bin/sh has to stay a POSIX shell. msh is the Motoko shell, but it is
        // a Mo-language parser, not a POSIX one, and every #!/bin/sh script in
        // the image (profile.d, compat shims, deb postinst) depends on POSIX.
        // So sh points at bash (compatibility layer) and msh stays the
        // interactive entry point selected by ShellRunner.
        ensureSymlink(new File(bin, "sh"), "/bin/bash");
        ensureSymlink(new File(bin, "msh"), "/usr/bin/msh");
        ensureSymlink(new File(rootfs, "usr/bin/sh"), "/bin/bash");

        repairApplets();

        // Repair the core busybox/coreutils links that make a terminal usable.
        // Never replace an existing regular file: some images intentionally
        // carry a copy instead of a symlink.
        String[] coreutils = {"ls", "cat", "cp", "mv", "rm", "mkdir", "rmdir",
                "ln", "chmod", "chown", "date", "echo", "false", "true",
                "touch", "stat"};
        File coreutilsBin = new File(rootfs, "usr/bin/coreutils");
        if (coreutilsBin.isFile()) {
            for (String name : coreutils) {
                ensureSymlink(new File(bin, name), "../usr/bin/coreutils");
            }
        }
        File busybox = new File(bin, "busybox");
        if (busybox.isFile()) {
            for (String name : new String[]{"kill", "ps", "sed", "grep"}) {
                ensureSymlink(new File(bin, name), "/bin/busybox");
            }
        }

        repairTimezone();
    }

    /**
     * 26 个系统命令在发行版里是 motoko-mo 的符号链接（busybox 形态，逻辑全在墨语言里）。
     * APK 的 assets 存不住符号链接：AGP 会把它们解析成 26 份 152KB 的实体副本，白白胖 4MB。
     * 所以打包侧排除这些路径，安装后在这里按发行版原样重建。
     */
    private void repairApplets() {
        String[] usrBin = {"apk", "apt", "apt-get", "dpkg", "dpkg-query",
                "mouser", "mux", "sysinfo", "tmux", "msh-mo"};
        String[] localBin = {"chcon", "getenforce", "id", "locale", "ls", "matchpathcon",
                "restorecon", "rish", "runcon", "selinuxenabled", "sestatus",
                "setenforce", "systemctl", "tmux", "uptime"};
        for (String n : usrBin) ensureSymlink(new File(rootfs, "usr/bin/" + n), APPLET_TARGET);
        for (String n : localBin) ensureSymlink(new File(rootfs, "usr/local/bin/" + n), APPLET_TARGET);
        ensureSymlink(new File(rootfs, "usr/lib/motoko/bin/tmux-entry"), APPLET_TARGET);
    }

    private void repairTimezone() {
        String tz = deviceTimezone();
        if (!validZone(tz)) tz = readSavedTimezone();
        if (!validZone(tz)) tz = "Asia/Shanghai";

        File zone = new File(rootfs, "usr/share/zoneinfo/" + tz);
        if (!zone.isFile()) {
            File utc = new File(rootfs, "usr/share/zoneinfo/Etc/UTC");
            if (utc.isFile()) tz = "Etc/UTC";
            else return;
        }

        File tzFile = new File(rootfs, "etc/timezone");
        try {
            tzFile.getParentFile().mkdirs();
            // If an old symlink (or a dangling link) points somewhere, replace
            // it with a plain file. readText must never follow an unknown link.
            if (isSymlink(tzFile)) tzFile.delete();
            if (!tzFile.isFile()) {
                writeText(tzFile, tz + "\n");
            } else {
                String old = readAllText(tzFile).trim();
                if (!tz.equals(old)) writeText(tzFile, tz + "\n");
            }
        } catch (Exception e) {
            Log.w(TAG, "could not write /etc/timezone: " + e.getMessage());
        }

        // proot has no /etc/localtime from the host; use the bundled tzdata.
        forceSymlink(new File(rootfs, "etc/localtime"), "/usr/share/zoneinfo/" + tz);

        // Old images (and some in-app repairs) hard-coded Asia/Shanghai in
        // /etc/profile before profile.d runs. Remove the hard-code so the
        // dynamic value from profile.d is authoritative.
        File profile = new File(rootfs, "etc/profile");
        if (profile.isFile()) {
            try {
                String text = readAllText(profile);
                String fixed = text
                        .replace("export TZ=${TZ:-Asia/Shanghai}", "# TZ is resolved at runtime; see /etc/profile.d/50-motoko-environment.sh")
                        .replace("export TZ=Asia/Shanghai", "# TZ is resolved at runtime; see /etc/profile.d/50-motoko-environment.sh");
                if (!fixed.equals(text)) writeText(profile, fixed);
            } catch (Exception e) {
                Log.w(TAG, "could not patch /etc/profile TZ: " + e.getMessage());
            }
        }
    }

    /** Read the device timezone from Android; never from /etc/localtime. */
    private static String deviceTimezone() {
        try {
            Process p = new ProcessBuilder("/system/bin/getprop", "persist.sys.timezone")
                    .redirectErrorStream(true).start();
            StringBuilder sb = new StringBuilder();
            try (BufferedReader r = new BufferedReader(new InputStreamReader(p.getInputStream(), "UTF-8"))) {
                String line;
                while ((line = r.readLine()) != null) {
                    if (sb.length() > 0) sb.append('\n');
                    sb.append(line);
                }
            }
            p.waitFor();
            return sb.toString().trim();
        } catch (Exception e) {
            return "";
        }
    }

    private String readSavedTimezone() {
        try {
            File f = new File(rootfs, "etc/timezone");
            return f.isFile() ? readAllText(f).trim() : "";
        } catch (Exception e) {
            return "";
        }
    }

    /** A conservative IANA-zone check; rejects absolute or traversal paths. */
    private static boolean validZone(String tz) {
        return tz != null && !tz.isEmpty() && tz.length() < 80
                && !tz.startsWith("/") && !tz.contains("..")
                && tz.matches("[A-Za-z0-9_+./-]+");
    }

    private static boolean isSymlink(File f) {
        try {
            Os.readlink(f.getAbsolutePath());
            return true;
        } catch (Exception e) {
            return false;
        }
    }

    /**
     * Create a symlink only when the path is missing, broken, or already a
     * symlink with another target. A real file at the path is left alone.
     */
    private void ensureSymlink(File link, String target) {
        try {
            File parent = link.getParentFile();
            if (parent != null) parent.mkdirs();
            String current = null;
            try {
                current = Os.readlink(link.getAbsolutePath());
            } catch (Exception ignored) {}
            if (current != null) {
                if (target.equals(current)) return;
                link.delete();
            } else if (link.exists()) {
                return;
            }
            Os.symlink(target, link.getAbsolutePath());
        } catch (Exception e) {
            Log.w(TAG, "symlink failed " + link + " -> " + target + ": " + e.getMessage());
        }
    }

    /** Replace a symlink unconditionally; used for the device timezone. */
    private void forceSymlink(File link, String target) {
        try {
            File parent = link.getParentFile();
            if (parent != null) parent.mkdirs();
            if (link.exists() || isSymlink(link)) link.delete();
            Os.symlink(target, link.getAbsolutePath());
        } catch (Exception e) {
            Log.w(TAG, "symlink failed " + link + " -> " + target + ": " + e.getMessage());
        }
    }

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
        // A file may have been made read-only at runtime (rish chmod 400s its
        // dex so Android 14 app_process accepts it). FileOutputStream would
        // then fail with EACCES on the next boot overlay pass, before we can
        // chmod it back. Make the destination writable first.
        makeWritable(out);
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

    private static void makeWritable(File f) {
        if (f != null && f.isFile()) chmod(f, 0600);
    }

    private static String readText(File f) throws IOException {
        try (FileInputStream in = new FileInputStream(f)) {
            byte[] b = new byte[(int) Math.min(f.length(), 4096)];
            int n = in.read(b);
            return n <= 0 ? "" : new String(b, 0, n, "UTF-8");
        }
    }

    private static String readAllText(File f) throws IOException {
        try (FileInputStream in = new FileInputStream(f)) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] b = new byte[8192];
            int n;
            while ((n = in.read(b)) > 0) out.write(b, 0, n);
            return new String(out.toByteArray(), "UTF-8");
        }
    }

    private static void writeText(File f, String s) throws IOException {
        makeWritable(f);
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
