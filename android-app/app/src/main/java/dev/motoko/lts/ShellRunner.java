package dev.motoko.lts;

import android.content.Context;
import android.os.Environment;

import java.io.*;
import java.util.*;

/** Executes commands inside the rootfs through the bundled cross-compiled proot. */
public final class ShellRunner {
    private final Bootstrap bs;
    private final Context ctx;

    public ShellRunner(Context ctx, Bootstrap bs) {
        this.ctx = ctx.getApplicationContext();
        this.bs = bs;
    }

    public interface Output { void onLine(String line); }

    public int run(String command, Output out) throws IOException, InterruptedException {
        List<String> cmd = new ArrayList<>();
        cmd.add(new File(bs.prootDir, "proot").getAbsolutePath());
        cmd.add("--kill-on-exit");
        cmd.add("--link2symlink");
        cmd.add("-0");
        cmd.add("-r"); cmd.add(bs.rootfs.getAbsolutePath());
        cmd.add("-w"); cmd.add("/root");
        cmd.add("-b"); cmd.add("/proc");
        cmd.add("-b"); cmd.add("/dev");
        cmd.add("-b"); cmd.add("/sys");
        File ext = Environment.getExternalStorageDirectory();
        if (ext != null && ext.isDirectory()) {
            cmd.add("-b"); cmd.add(ext.getAbsolutePath() + ":/sdcard");
        }
        cmd.add("-b"); cmd.add(bs.tmp.getAbsolutePath() + ":/tmp-host");
        cmd.add("/bin/bash");
        cmd.add("-lc");
        cmd.add(command);

        ProcessBuilder pb = new ProcessBuilder(cmd);
        Map<String, String> env = pb.environment();
        env.clear();
        env.put("HOME", "/root");
        env.put("PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin");
        env.put("LANG", "C.UTF-8");
        env.put("LC_ALL", "C.UTF-8");
        env.put("TERM", "xterm-256color");
        env.put("TMPDIR", "/tmp");
        env.put("PROOT_TMP_DIR", bs.tmp.getAbsolutePath());
        env.put("PROOT_LOADER", new File(bs.prootDir, "loader").getAbsolutePath());
        env.put("LD_LIBRARY_PATH", new File(bs.prootDir, "lib").getAbsolutePath());
        pb.directory(bs.rootfs);
        pb.redirectErrorStream(true);

        Process proc = pb.start();
        try (BufferedReader r = new BufferedReader(new InputStreamReader(proc.getInputStream(), "UTF-8"))) {
            String line;
            while ((line = r.readLine()) != null) out.onLine(line);
        }
        return proc.waitFor();
    }
}
