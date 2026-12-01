package dev.motoko.lts;

import java.io.*;
import java.util.ArrayList;
import java.util.List;

/**
 * Runs a real guest Linux kernel under the bundled QEMU system emulator.
 *
 * This is deliberately outside proot: proot maps paths and uids, it cannot
 * provide a guest CPU/kernel. QEMU is the virtualization layer; the kernel
 * boots the Motoko rootfs through a virtio-9p root share, and the app-private
 * /data through a second 9p share. No Android system /data is exposed.
 */
public final class VmRunner {
    private final Bootstrap bs;
    private Process proc;
    private BufferedWriter stdin;
    private volatile boolean running;
    private volatile boolean stopping;

    public interface Output {
        void onLine(String line);
        void onExit(int code);
    }

    public VmRunner(Bootstrap bs) {
        this.bs = bs;
    }

    public boolean isRunning() { return running; }

    /** target is "aarch64" or "x86_64". */
    public synchronized boolean start(String target, Output out) throws IOException {
        if (running) return false;
        bs.ensureVm(text -> {});
        String qemuArch = Bootstrap.isArm() ? "arm64" : "x86_64";
        String qemuName = target.equals("x86_64") ? "qemu-system-x86_64" : "qemu-system-aarch64";
        File qemu = new File(bs.qemuDir, "bin/" + qemuName);
        File kernel = new File(bs.vmDir, "kernel/" + target + (target.equals("x86_64") ? "/bzImage" : "/Image"));
        File initrd = new File(bs.vmDir, "initramfs/" + target + ".cpio.gz");
        if (!qemu.isFile()) throw new IOException("缺少 " + qemuName + "（本 APK 未打包该 QEMU）");
        if (!kernel.isFile()) throw new IOException("缺少内核 " + kernel);
        if (!initrd.isFile()) throw new IOException("缺少 initramfs " + initrd);

        List<String> cmd = new ArrayList<>();
        cmd.add(qemu.getAbsolutePath());
        if (target.equals("x86_64")) {
            cmd.add("-M"); cmd.add("pc");
            cmd.add("-cpu"); cmd.add("qemu64");
            cmd.add("-append"); cmd.add("console=ttyS0 rdinit=/init panic=1");
        } else {
            cmd.add("-M"); cmd.add("virt");
            cmd.add("-cpu"); cmd.add("max");
            cmd.add("-append"); cmd.add("console=ttyAMA0 rdinit=/init panic=1");
        }
        cmd.add("-m"); cmd.add("1024");
        cmd.add("-smp"); cmd.add("2");
        cmd.add("-display"); cmd.add("none");
        cmd.add("-monitor"); cmd.add("none");
        cmd.add("-serial"); cmd.add("stdio");
        cmd.add("-no-reboot");
        cmd.add("-kernel"); cmd.add(kernel.getAbsolutePath());
        cmd.add("-initrd"); cmd.add(initrd.getAbsolutePath());
        // Rootfs and /data are 9p shares backed by app-private files, not disk
        // images, so the existing Motoko user space stays the source of truth.
        cmd.add("-fsdev"); cmd.add("local,id=motoko_root,path=" + bs.rootfs.getAbsolutePath() + ",security_model=none,multidevs=remap");
        cmd.add("-device"); cmd.add("virtio-9p-pci,fsdev=motoko_root,mount_tag=root");
        cmd.add("-fsdev"); cmd.add("local,id=motoko_data,path=" + bs.data.getAbsolutePath() + ",security_model=none,multidevs=remap");
        cmd.add("-device"); cmd.add("virtio-9p-pci,fsdev=motoko_data,mount_tag=data");
        cmd.add("-net"); cmd.add("none");

        ProcessBuilder pb = new ProcessBuilder(cmd);
        pb.directory(bs.base);
        pb.redirectErrorStream(true);
        java.util.Map<String, String> env = pb.environment();
        env.put("LD_LIBRARY_PATH", new File(bs.qemuDir, "lib").getAbsolutePath());
        env.put("HOME", bs.base.getAbsolutePath());
        env.put("TMPDIR", bs.tmp.getAbsolutePath());
        env.put("QEMU_AUDIO_DRV", "none");
        env.put("PATH", "/system/bin:/system/xbin:/vendor/bin");

        stopping = false;
        proc = pb.start();
        running = true;
        stdin = new BufferedWriter(new OutputStreamWriter(proc.getOutputStream(), "UTF-8"));
        final Process p = proc;
        Thread reader = new Thread(() -> {
            int code = -1;
            try (BufferedReader r = new BufferedReader(new InputStreamReader(p.getInputStream(), "UTF-8"))) {
                String line;
                while ((line = r.readLine()) != null) out.onLine(line);
            } catch (Exception ignored) {
            } finally {
                try { code = p.waitFor(); } catch (Exception ignored) {}
                running = false;
                if (!stopping) out.onExit(code);
            }
        }, "motoko-vm-reader");
        reader.setDaemon(true);
        reader.start();
        return true;
    }

    public synchronized void feed(String line) {
        if (!running || stdin == null) return;
        try {
            stdin.write(line);
            stdin.write("\n");
            stdin.flush();
        } catch (Exception ignored) {}
        if (line.trim().equals("exit") || line.trim().equals("poweroff")) {
            // The guest shell exits; QEMU will follow. Do not destroy it here.
        }
    }

    public synchronized void stop() {
        stopping = true;
        running = false;
        try { if (stdin != null) stdin.close(); } catch (Exception ignored) {}
        Process p = proc;
        if (p != null) {
            try { p.destroy(); } catch (Exception ignored) {}
            new Thread(() -> {
                try { Thread.sleep(400); p.destroyForcibly(); } catch (Exception ignored) {}
            }).start();
        }
        proc = null;
        stdin = null;
    }
}
