package dev.motoko.lts;

import android.system.ErrnoException;
import android.system.Os;

import java.io.*;
import java.nio.charset.StandardCharsets;

/** Minimal USTAR/GNU tar extractor for the Motoko rootfs (symlinks, hardlinks, modes). */
public final class TarExtractor {
    private final File dest;
    private int entries;
    private long lastReport;
    private final Progress progress;

    public interface Progress { void onProgress(int entries); }

    public TarExtractor(File dest, Progress progress) {
        this.dest = dest;
        this.progress = progress;
    }

    public int extract(InputStream in) throws IOException {
        byte[] hdr = new byte[512];
        String longName = null, longLink = null, paxPath = null;
        while (true) {
            int n = readFully(in, hdr);
            if (n == 0) break;
            if (n != 512) throw new IOException("tar header truncated");
            if (allZero(hdr)) break;

            String name = cstr(hdr, 0, 100);
            String link = cstr(hdr, 157, 100);
            long size = octal(hdr, 124, 12);
            int mode = (int) octal(hdr, 100, 7);
            byte type = hdr[156];
            String prefix = cstr(hdr, 345, 155);

            if (type == 'L') { longName = readData(in, size); continue; }
            if (type == 'K') { longLink = readData(in, size); continue; }
            if (type == 'x' || type == 'X') {
                String pax = readData(in, size);
                String p = paxValue(pax, "path");
                if (p != null) paxPath = p;
                continue;
            }
            if (type == 'g') { skipData(in, size); continue; }

            if (longName != null) { name = longName; longName = null; }
            if (longLink != null) { link = longLink; longLink = null; }
            if (paxPath != null) { name = paxPath; paxPath = null; }
            if (prefix.length() > 0 && !name.startsWith("/")) name = prefix + "/" + name;

            File out = safe(name);
            if (out == null) { skipData(in, size); continue; }

            if (type == '5') {
                out.mkdirs();
                chmod(out, mode);
                skipData(in, size);
            } else if (type == '2') {
                out.getParentFile().mkdirs();
                try { Os.symlink(link, out.getAbsolutePath()); }
                catch (ErrnoException e) {
                    // If the link already exists, replace it.
                    if (!out.delete()) throw new IOException("symlink " + out, e);
                    try { Os.symlink(link, out.getAbsolutePath()); }
                    catch (ErrnoException e2) { throw new IOException("symlink " + out, e2); }
                }
                skipData(in, size);
            } else if (type == '1') {
                File target = safe(link);
                out.getParentFile().mkdirs();
                try { Os.link(target.getAbsolutePath(), out.getAbsolutePath()); }
                catch (ErrnoException e) {
                    // Fall back to copying if hardlink is not supported.
                    copyFile(target, out);
                }
                skipData(in, size);
            } else if (type == '0' || type == 0 || type == '7') {
                out.getParentFile().mkdirs();
                FileOutputStream fos = new FileOutputStream(out);
                copyRange(in, fos, size);
                fos.close();
                chmod(out, mode);
            } else {
                skipData(in, size);
            }
            entries++;
            if (progress != null && entries - lastReport >= 500) {
                lastReport = entries;
                progress.onProgress(entries);
            }
        }
        if (progress != null) progress.onProgress(entries);
        return entries;
    }

    private File safe(String name) throws IOException {
        while (name.startsWith("./")) name = name.substring(2);
        if (name.isEmpty() || name.equals(".")) return dest;
        if (name.startsWith("/")) name = name.substring(1);
        File f = new File(dest, name);
        String root = dest.getCanonicalPath();
        String path = f.getCanonicalPath();
        if (!path.equals(root) && !path.startsWith(root + File.separator)) {
            throw new IOException("path escapes rootfs: " + name);
        }
        return f;
    }

    private void chmod(File f, int mode) {
        if (mode == 0) return;
        try { Os.chmod(f.getAbsolutePath(), mode & 07777); } catch (Exception ignored) {}
    }

    private void copyFile(File src, File dst) throws IOException {
        try (FileInputStream in = new FileInputStream(src);
             FileOutputStream out = new FileOutputStream(dst)) {
            byte[] b = new byte[8192];
            int n;
            while ((n = in.read(b)) > 0) out.write(b, 0, n);
        }
    }

    private static String readData(InputStream in, long size) throws IOException {
        byte[] b = new byte[(int) size];
        readFully(in, b);
        skipPadding(in, size);
        return new String(b, StandardCharsets.UTF_8);
    }

    private static void skipData(InputStream in, long size) throws IOException {
        skipFully(in, size);
        skipPadding(in, size);
    }

    private static void skipPadding(InputStream in, long size) throws IOException {
        long pad = (512 - (size % 512)) % 512;
        if (pad > 0) skipFully(in, pad);
    }

    private static void copyRange(InputStream in, OutputStream out, long size) throws IOException {
        byte[] b = new byte[8192];
        long left = size;
        while (left > 0) {
            int n = in.read(b, 0, (int) Math.min(b.length, left));
            if (n < 0) throw new IOException("unexpected EOF");
            out.write(b, 0, n);
            left -= n;
        }
        skipPadding(in, size);
    }

    private static void skipFully(InputStream in, long n) throws IOException {
        byte[] b = new byte[8192];
        while (n > 0) {
            int r = in.read(b, 0, (int) Math.min(b.length, n));
            if (r < 0) throw new IOException("unexpected EOF");
            n -= r;
        }
    }

    private static int readFully(InputStream in, byte[] b) throws IOException {
        int off = 0;
        while (off < b.length) {
            int n = in.read(b, off, b.length - off);
            if (n < 0) break;
            off += n;
        }
        return off;
    }

    private static String paxValue(String pax, String key) {
        for (String rec : pax.split("\n")) {
            int sp = rec.indexOf(' ');
            if (sp <= 0) continue;
            String kv = rec.substring(sp + 1);
            if (kv.startsWith(key + "=")) return kv.substring(key.length() + 1);
        }
        return null;
    }

    private static boolean allZero(byte[] b) {
        for (byte x : b) if (x != 0) return false;
        return true;
    }

    private static String cstr(byte[] b, int off, int len) {
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < len && b[off + i] != 0; i++) sb.append((char) b[off + i]);
        return sb.toString();
    }

    private static long octal(byte[] b, int off, int len) {
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < len; i++) {
            char c = (char) b[off + i];
            if (c == 0 || c == ' ') break;
            if (c >= '0' && c <= '7') sb.append(c);
        }
        if (sb.length() == 0) return 0;
        try { return Long.parseLong(sb.toString(), 8); } catch (NumberFormatException e) { return 0; }
    }
}
