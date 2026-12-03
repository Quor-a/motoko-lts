package dev.motoko.lts;

import android.content.Context;
import android.os.Environment;
import android.system.Os;

import java.io.*;
import java.util.*;
import java.util.concurrent.TimeUnit;

/** Executes commands inside the rootfs through the bundled cross-compiled proot. */
public final class ShellRunner {
    private static final String CWD_MARK = "__MOTOKO_CWD__";
    private static final String ENV_BEGIN = "__MOTOKO_ENV_BEGIN__";
    private static final String ENV_END = "__MOTOKO_ENV_END__";
    private static final long TIMEOUT_MS = 180_000;
    private final Bootstrap bs;
    private final Context ctx;
    private volatile Process proc;
    private volatile InputStream currentInput;
    private volatile boolean timedOut;
    /** Working directory carried across commands, like a real shell session. */
    public volatile String cwd = "/root";
    /** Shell declarations captured after the previous command (exports/functions). */
    private volatile String sessionEnv = "";

    public ShellRunner(Context ctx, Bootstrap bs) {
        this.ctx = ctx.getApplicationContext();
        this.bs = bs;
    }

    /**
     * The command envelope below is bash's protocol, not msh's: it relies on
     * -lc, $?, $PWD, `export -p` and `declare -f` to carry cwd and session
     * environment back to Java. msh implements $? and $VAR but not that whole
     * envelope, so the terminal runs bash inside the same proot rootfs. msh
     * stays the system's own shell and is still reachable by typing `msh`.
     */
    /**
     * 终端默认走 /usr/bin/msh —— 墨语言原生 shell（ELF 本体，不是 bash 包装）。
     * 它已经能承整套信封：-lc、$?、$PWD、export -p、declare -f、多行、glob、
     * /proc/self/environ 继承。bash 只在 msh 缺失时兜底（--bash 或旧镜像）。
     */
    private String shellEntry() {
        File msh = new File(bs.rootfs, "usr/bin/msh");
        if (msh.isFile() && msh.length() > 0) return "/usr/bin/msh";
        File bash = new File(bs.rootfs, "bin/bash");
        if (bash.isFile() && bash.length() > 0) return "/bin/bash";
        return "/bin/sh";
    }

    public interface Output { void onLine(String line); }

    /** Ask the current proot process to exit; the reader will then drain and return. */
    public void cancel() {
        Process p = proc;
        if (p == null) return;
        InputStream in = currentInput;
        if (in != null) try { in.close(); } catch (Exception ignored) {}
        try { p.destroy(); } catch (Exception ignored) {}
        final Process dead = p;
        new Thread(() -> {
            try {
                Thread.sleep(300);
                dead.destroyForcibly();
            } catch (Exception ignored) {}
        }).start();
    }

    public int run(String command, Output out) throws IOException, InterruptedException {
        // Bind sources and guest targets must exist before proot starts.
        bs.data.mkdirs();
        bs.security.mkdirs();
        bs.selinuxfs.mkdirs();
        new File(bs.rootfs, "data").mkdirs();
        new File(bs.rootfs, "sys/fs/selinux").mkdirs();
        new File(bs.rootfs, "dev").mkdirs();
        new File(bs.rootfs, "run/motoko").mkdirs();
        new File(bs.rootfs, "storage").mkdirs();
        new File(bs.rootfs, "host-sys").mkdirs();
        new File(bs.rootfs, "etc/motoko/network").mkdirs();
        new File(bs.rootfs, "opt/motoko/proot").mkdirs();
        // POSIX shared memory needs a real /dev/shm. Android does not always
        // provide one, but proot can bind an app-private directory onto it.
        File shm = new File(bs.tmp, "shm");
        shm.mkdirs();
        try { Os.chmod(shm.getAbsolutePath(), 01777); } catch (Exception ignored) {}
        for (String d : new String[]{"system", "vendor", "odm", "product", "system_ext", "apex"}) {
            new File(bs.rootfs, d).mkdirs();
        }
        List<String> cmd = new ArrayList<>();
        cmd.add(new File(bs.prootDir, "proot").getAbsolutePath());
        cmd.add("--kill-on-exit");
        cmd.add("--link2symlink");
        cmd.add("-0");
        cmd.add("-r"); cmd.add(bs.rootfs.getAbsolutePath());
        cmd.add("-w"); cmd.add(cwd == null || cwd.length() == 0 ? "/root" : cwd);
        cmd.add("-b"); cmd.add("/proc");
        // A complete Linux user-space environment: rootfs + real Linux
        // /proc, /sys and /dev from the shared Android kernel.
        cmd.add("-b"); cmd.add("/dev");
        // A writable POSIX shm mount. Tested with proot 5.5: binding a host
        // directory onto a non-existent guest /dev/shm creates the mount point.
        cmd.add("-b"); cmd.add(shm.getAbsolutePath() + ":/dev/shm");
        cmd.add("-b"); cmd.add("/sys");
        // Motoko's own /data: app-private host directory, not Android's /data.
        cmd.add("-b"); cmd.add(bs.data.getAbsolutePath() + ":/data");
        // Motoko's own selinuxfs, layered after /sys so it hides Android's.
        cmd.add("-b"); cmd.add(bs.selinuxfs.getAbsolutePath() + ":/sys/fs/selinux");
        // Expose the bundled proot + Android linker to the guest so
        // nested tools and the Android linker.
        cmd.add("-b"); cmd.add(bs.prootDir.getAbsolutePath() + ":/opt/motoko/proot");
        for (String p : new String[]{"/system", "/vendor", "/odm", "/product", "/system_ext", "/apex"}) {
            if (new File(p).isDirectory()) { cmd.add("-b"); cmd.add(p); }
        }
        File ext = Environment.getExternalStorageDirectory();
        if (ext != null && ext.isDirectory()) {
            cmd.add("-b"); cmd.add(ext.getAbsolutePath() + ":/sdcard");
        }
        cmd.add("-b"); cmd.add(bs.tmp.getAbsolutePath() + ":/tmp-host");
        cmd.add(shellEntry());
        cmd.add("-lc");
        String prelude = sessionEnv == null || sessionEnv.length() == 0 ? "" : sessionEnv + "\n";
        cmd.add(prelude + command
                + "\n__motoko_code=$?\nprintf '" + CWD_MARK + "%s\\n' \"$PWD\""
                + "\nprintf '" + ENV_BEGIN + "\\n'"
                + "\nexport -p"
                + "\ndeclare -f"
                + "\nprintf '" + ENV_END + "\\n'"
                + "\nexit $__motoko_code");

        ProcessBuilder pb = new ProcessBuilder(cmd);
        Map<String, String> env = pb.environment();
        env.clear();
        env.put("HOME", "/root");
        env.put("PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin");
        env.put("LANG", "C.UTF-8");
        env.put("LC_ALL", "C.UTF-8");
        env.put("TERM", "xterm-256color");
        env.put("TMPDIR", "/tmp");
        env.put("MOTOKO_DATA_ROOT", "/data");
        env.put("MOTOKO_SECURITY_ROOT", "/data/motoko/security");
        env.put("MOTOKO_SELINUXFS", "/sys/fs/selinux");
        env.put("PROOT_TMP_DIR", bs.tmp.getAbsolutePath());
        env.put("PROOT_NO_SECCOMP", "1");
        env.put("PROOT_LOADER", new File(bs.prootDir, "loader").getAbsolutePath());
        env.put("LD_LIBRARY_PATH", new File(bs.prootDir, "lib").getAbsolutePath());
        pb.directory(bs.rootfs);
        pb.redirectErrorStream(true);

        timedOut = false;
        final Process proc = pb.start();
        this.proc = proc;
        final InputStream pin = proc.getInputStream();
        currentInput = pin;

        // Read stdout on a separate thread. The old implementation called readLine()
        // before waitFor(), so a hung command or a child holding the pipe open blocked
        // forever and the timeout never fired.
        Thread reader = new Thread(() -> {
            try (BufferedReader r = new BufferedReader(new InputStreamReader(pin, "UTF-8"))) {
                String line;
                boolean inEnv = false;
                StringBuilder envBuf = new StringBuilder();
                while ((line = r.readLine()) != null) {
                    if (inEnv) {
                        if (line.equals(ENV_END)) { inEnv = false; sessionEnv = envBuf.toString(); }
                        else envBuf.append(line).append('\n');
                        continue;
                    }
                    if (line.equals(ENV_BEGIN)) { inEnv = true; envBuf.setLength(0); continue; }
                    int mk = line.indexOf(CWD_MARK);
                    if (mk >= 0) {
                        if (mk > 0) out.onLine(line.substring(0, mk));
                        String p = line.substring(mk + CWD_MARK.length()).trim();
                        if (p.startsWith("/")) cwd = p;
                    } else out.onLine(line);
                }
            } catch (Exception ignored) {
            }
        }, "motoko-tool-reader");
        reader.setDaemon(true);
        reader.start();

        boolean finished = false;
        try {
            finished = proc.waitFor(TIMEOUT_MS, TimeUnit.MILLISECONDS);
        } catch (InterruptedException e) {
            try { pin.close(); } catch (Exception ignored) {}
            try { proc.destroyForcibly(); } catch (Exception ignored) {}
            throw e;
        }
        if (!finished) {
            timedOut = true;
            try { pin.close(); } catch (Exception ignored) {}
            try { proc.destroy(); } catch (Exception ignored) {}
            try { Thread.sleep(250); } catch (InterruptedException ignored) {}
            try { proc.destroyForcibly(); } catch (Exception ignored) {}
        } else {
            try { pin.close(); } catch (Exception ignored) {}
        }
        try { reader.join(2500); } catch (InterruptedException ignored) {}
        if (reader.isAlive()) { try { pin.close(); } catch (Exception ignored) {} }
        this.proc = null;
        currentInput = null;

        if (timedOut) {
            out.onLine("[工具超时] 超过 " + (TIMEOUT_MS / 1000) + " 秒未结束，已终止进程。请把命令拆小或检查是否卡在交互输入。");
            return 124;
        }
        return finished ? proc.exitValue() : 124;
    }
}
