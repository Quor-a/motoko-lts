package dev.motoko.lts;

import org.json.JSONObject;

/** A file the user attached, or a file the agent returned. Stored on device. */
public final class Attachment {
    public String name = "file";
    public String mime = "application/octet-stream";
    public String path = "";
    public String kind = "file"; // image | video | audio | document | file
    public long size;
    /** Text extracted from text / docx / pptx / xlsx / pdf for the model. */
    public String text = "";
    /** First frame of a video, or first page of a pdf, used as visual input. */
    public String visualPath = "";

    public boolean isImage() { return "image".equals(kind); }
    public boolean isVideo() { return "video".equals(kind); }
    public boolean isDocument() { return "document".equals(kind); }

    public String meta() {
        String s = name + " · " + mime + " · " + human(size);
        return s;
    }

    public JSONObject toJson() throws Exception {
        JSONObject o = new JSONObject();
        o.put("name", name); o.put("mime", mime); o.put("path", path);
        o.put("kind", kind); o.put("size", size);
        o.put("text", text == null ? "" : text);
        o.put("visualPath", visualPath == null ? "" : visualPath);
        return o;
    }

    public static Attachment from(JSONObject o) {
        Attachment a = new Attachment();
        a.name = o.optString("name", "file");
        a.mime = o.optString("mime", "application/octet-stream");
        a.path = o.optString("path", "");
        a.kind = o.optString("kind", "file");
        a.size = o.optLong("size", 0);
        a.text = o.optString("text", "");
        a.visualPath = o.optString("visualPath", "");
        return a;
    }

    public static String human(long bytes) {
        if (bytes < 1024) return bytes + " B";
        if (bytes < 1024 * 1024) return String.format(java.util.Locale.US, "%.1f KB", bytes / 1024f);
        return String.format(java.util.Locale.US, "%.1f MB", bytes / (1024f * 1024f));
    }
}
