package dev.motoko.lts;

import android.content.Context;
import android.database.Cursor;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.pdf.PdfRenderer;
import android.media.MediaMetadataRetriever;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/** Copies picked files into private storage and extracts model-readable content. */
public final class AttachmentReader {
    private AttachmentReader() {}

    public static Attachment fromUri(Context ctx, Uri uri) throws Exception {
        String name = "附件";
        long size = 0;
        try (Cursor c = ctx.getContentResolver().query(uri, null, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                int ni = c.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                int si = c.getColumnIndex(OpenableColumns.SIZE);
                if (ni >= 0) name = c.getString(ni);
                if (si >= 0) size = c.getLong(si);
            }
        } catch (Exception ignored) {}
        String mime = ctx.getContentResolver().getType(uri);
        if (mime == null) mime = guess(name);
        String ext = ext(name);
        File dir = new File(ctx.getFilesDir(), "attachments");
        if (!dir.exists()) dir.mkdirs();
        File dest = new File(dir, System.currentTimeMillis() + "-" + safe(name));
        try (InputStream in = ctx.getContentResolver().openInputStream(uri);
             FileOutputStream out = new FileOutputStream(dest)) {
            if (in == null) throw new Exception("无法打开所选文件");
            byte[] buf = new byte[8192];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        }
        if (size == 0) size = dest.length();
        return describe(ctx, dest, name, mime, size);
    }

    public static Attachment fromPath(Context ctx, File f) {
        try {
            String mime = guess(f.getName());
            return describe(ctx, f, f.getName(), mime, f.length());
        } catch (Exception e) {
            Attachment a = new Attachment();
            a.name = f.getName(); a.path = f.getAbsolutePath(); a.size = f.length(); a.kind = "file";
            return a;
        }
    }

    private static Attachment describe(Context ctx, File f, String name, String mime, long size) throws Exception {
        Attachment a = new Attachment();
        a.name = name; a.mime = mime; a.path = f.getAbsolutePath(); a.size = size; a.kind = kind(mime, name);
        String lower = name.toLowerCase(Locale.US);
        if (a.kind.equals("image")) {
            a.visualPath = compress(ctx, f, "img-" + System.currentTimeMillis() + ".jpg");
        } else if (a.kind.equals("video")) {
            a.visualPath = videoFrame(ctx, f);
            a.text = videoMeta(ctx, f);
        } else if (lower.endsWith(".pdf")) {
            a.kind = "document";
            a.text = "PDF 文档：" + name + "（已渲染首页作为图像参考）";
            a.visualPath = pdfFirstPage(ctx, f);
        } else if (lower.endsWith(".docx") || lower.endsWith(".pptx") || lower.endsWith(".xlsx")) {
            a.text = officeText(f, lower);
        } else if (a.kind.equals("document") || mime.startsWith("text/") || lower.endsWith(".md")
                || lower.endsWith(".json") || lower.endsWith(".csv") || lower.endsWith(".log")
                || lower.endsWith(".xml") || lower.endsWith(".java") || lower.endsWith(".js")) {
            if (f.length() < 2_000_000) {
                StringBuilder b = new StringBuilder();
                try (BufferedReader r = new BufferedReader(new InputStreamReader(
                        new FileInputStream(f), StandardCharsets.UTF_8))) {
                    String line; int lines = 0;
                    while ((line = r.readLine()) != null && lines++ < 4000) b.append(line).append('\n');
                }
                a.text = b.toString();
                if (a.text.length() > 30000) a.text = a.text.substring(0, 30000) + "\n[已截断]";
            }
        }
        return a;
    }

    private static String kind(String mime, String name) {
        String m = mime == null ? "" : mime.toLowerCase(Locale.US);
        String n = name.toLowerCase(Locale.US);
        if (m.startsWith("image/") || n.matches(".*\\.(png|jpg|jpeg|webp|gif|bmp|heic)$")) return "image";
        if (m.startsWith("video/") || n.matches(".*\\.(mp4|mkv|mov|webm|3gp)$")) return "video";
        if (m.startsWith("audio/") || n.matches(".*\\.(mp3|wav|m4a|ogg|flac)$")) return "audio";
        if (m.startsWith("text/") || n.matches(".*\\.(txt|md|json|csv|log|xml|html|pdf|docx|pptx|xlsx|java|js|py|sh)$")) return "document";
        return "file";
    }

    private static String compress(Context ctx, File f, String outName) {
        try {
            Bitmap bm = BitmapFactory.decodeFile(f.getAbsolutePath());
            if (bm == null) return f.getAbsolutePath();
            int max = 1600;
            int w = bm.getWidth(), h = bm.getHeight();
            if (Math.max(w, h) > max) {
                float s = max / (float) Math.max(w, h);
                bm = Bitmap.createScaledBitmap(bm, Math.round(w * s), Math.round(h * s), true);
            }
            File dir = new File(ctx.getFilesDir(), "attachments");
            if (!dir.exists()) dir.mkdirs();
            File out = new File(dir, outName);
            try (FileOutputStream os = new FileOutputStream(out)) {
                bm.compress(Bitmap.CompressFormat.JPEG, 82, os);
            }
            return out.getAbsolutePath();
        } catch (Exception e) { return f.getAbsolutePath(); }
    }

    private static String videoFrame(Context ctx, File f) {
        MediaMetadataRetriever r = new MediaMetadataRetriever();
        try {
            r.setDataSource(f.getAbsolutePath());
            Bitmap bm = r.getFrameAtTime(1_000_000, MediaMetadataRetriever.OPTION_CLOSEST_SYNC);
            if (bm == null) return "";
            File dir = new File(ctx.getFilesDir(), "attachments");
            if (!dir.exists()) dir.mkdirs();
            File out = new File(dir, "frame-" + System.currentTimeMillis() + ".jpg");
            try (FileOutputStream os = new FileOutputStream(out)) {
                bm.compress(Bitmap.CompressFormat.JPEG, 82, os);
            }
            return out.getAbsolutePath();
        } catch (Exception e) { return ""; }
        finally { try { r.release(); } catch (Exception ignored) {} }
    }

    private static String videoMeta(Context ctx, File f) {
        MediaMetadataRetriever r = new MediaMetadataRetriever();
        try {
            r.setDataSource(f.getAbsolutePath());
            String dur = r.extractMetadata(MediaMetadataRetriever.METADATA_KEY_DURATION);
            String w = r.extractMetadata(MediaMetadataRetriever.METADATA_KEY_VIDEO_WIDTH);
            String h = r.extractMetadata(MediaMetadataRetriever.METADATA_KEY_VIDEO_HEIGHT);
            return "视频：" + f.getName() + "，" + (w == null ? "?" : w) + "×" + (h == null ? "?" : h)
                    + "，" + (dur == null ? "?" : (Long.parseLong(dur) / 1000)) + " 秒。已抽取首帧供视觉查看。";
        } catch (Exception e) { return "视频：" + f.getName(); }
        finally { try { r.release(); } catch (Exception ignored) {} }
    }

    private static String pdfFirstPage(Context ctx, File f) {
        ParcelFileDescriptor pfd = null;
        PdfRenderer renderer = null;
        try {
            pfd = ParcelFileDescriptor.open(f, ParcelFileDescriptor.MODE_READ_ONLY);
            renderer = new PdfRenderer(pfd);
            PdfRenderer.Page page = renderer.openPage(0);
            Bitmap bm = Bitmap.createBitmap(page.getWidth() * 2, page.getHeight() * 2, Bitmap.Config.ARGB_8888);
            Canvas c = new Canvas(bm);
            c.drawColor(Color.WHITE);
            page.render(bm, null, null, PdfRenderer.Page.RENDER_MODE_FOR_DISPLAY);
            page.close();
            File dir = new File(ctx.getFilesDir(), "attachments");
            if (!dir.exists()) dir.mkdirs();
            File out = new File(dir, "pdf-" + System.currentTimeMillis() + ".jpg");
            try (FileOutputStream os = new FileOutputStream(out)) {
                bm.compress(Bitmap.CompressFormat.JPEG, 84, os);
            }
            return out.getAbsolutePath();
        } catch (Exception e) { return ""; }
        finally {
            if (renderer != null) try { renderer.close(); } catch (Exception ignored) {}
            if (pfd != null) try { pfd.close(); } catch (Exception ignored) {}
        }
    }

    private static String officeText(File f, String lower) {
        StringBuilder out = new StringBuilder();
        try (ZipFile zip = new ZipFile(f)) {
            java.util.Enumeration<? extends ZipEntry> en = zip.entries();
            while (en.hasMoreElements()) {
                ZipEntry e = en.nextElement();
                String n = e.getName();
                boolean wanted = lower.endsWith(".docx") && n.equals("word/document.xml")
                        || lower.endsWith(".pptx") && n.matches("ppt/slides/slide\\d+\\.xml")
                        || lower.endsWith(".xlsx") && (n.equals("xl/sharedStrings.xml") || n.matches("xl/worksheets/sheet\\d+\\.xml"));
                if (!wanted) continue;
                String xml = new String(read(zip.getInputStream(e)), StandardCharsets.UTF_8);
                String text = xml.replaceAll("(?s)<[^>]+>", " ")
                        .replaceAll("\\s+", " ").trim();
                if (text.length() > 0) out.append(text).append("\n\n");
                if (out.length() > 30000) break;
            }
        } catch (Exception e) { return "无法解析 Office 文档：" + e.getMessage(); }
        return out.length() == 0 ? "（文档内没有可提取的文字）" : out.toString();
    }

    private static byte[] read(InputStream in) throws Exception {
        java.io.ByteArrayOutputStream b = new java.io.ByteArrayOutputStream();
        byte[] buf = new byte[8192]; int n;
        while ((n = in.read(buf)) > 0) b.write(buf, 0, n);
        in.close();
        return b.toByteArray();
    }

    private static String ext(String name) {
        int i = name.lastIndexOf('.');
        return i < 0 ? "" : name.substring(i + 1).toLowerCase(Locale.US);
    }

    private static String guess(String name) {
        String e = ext(name);
        switch (e) {
            case "png": return "image/png"; case "jpg": case "jpeg": return "image/jpeg";
            case "webp": return "image/webp"; case "gif": return "image/gif";
            case "mp4": return "video/mp4"; case "mov": return "video/quicktime";
            case "pdf": return "application/pdf";
            case "docx": return "application/vnd.openxmlformats-officedocument.wordprocessingml.document";
            case "pptx": return "application/vnd.openxmlformats-officedocument.presentationml.presentation";
            case "xlsx": return "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet";
            case "txt": case "md": case "log": case "csv": return "text/plain";
            case "json": return "application/json"; case "html": return "text/html";
            default: return "application/octet-stream";
        }
    }

    private static String safe(String name) {
        return name.replaceAll("[^a-zA-Z0-9._\\-\\u4e00-\\u9fa5]", "_");
    }
}
