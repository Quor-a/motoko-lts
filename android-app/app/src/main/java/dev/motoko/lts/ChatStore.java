package dev.motoko.lts;

import android.content.Context;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.List;

/**
 * Private on-device conversation store. A session owns its transcript plus the
 * context boundary and compressed summary used for long-running work. Kept
 * deliberately small and disposable; no server-side account is involved.
 */
public final class ChatStore {
    private static final String PREF = "moagent.chat.sessions";
    private static final String KEY = "sessions";
    private static final String CURRENT = "current";
    private static final String LEGACY_PREF = "moagent.chat";
    private static final String LEGACY_KEY = "messages";
    private static final int MAX_SESSIONS = 24;
    private static final int MAX_MESSAGES = 240;

    private ChatStore() {}

    public static final class Session {
        public String id = "";
        public String title = "";
        public long created;
        public long updated;
        /** Older messages below this index stay visible but are not sent to the model. */
        public int contextStart;
        public String summary = "";
        public List<ChatMessage> messages = new ArrayList<>();

        public JSONObject toJson() throws Exception {
            JSONObject o = new JSONObject();
            o.put("id", id);
            o.put("title", title == null ? "" : title);
            o.put("created", created);
            o.put("updated", updated);
            o.put("contextStart", contextStart);
            o.put("summary", summary == null ? "" : summary);
            JSONArray a = new JSONArray();
            int start = Math.max(0, messages.size() - MAX_MESSAGES);
            for (int i = start; i < messages.size(); i++) {
                ChatMessage m = messages.get(i);
                if (m == null) continue;
                boolean hasTools = m.toolCalls != null && m.toolCalls.length() > 2;
                if ((m.content == null || m.content.length() == 0)
                        && (m.attachments == null || m.attachments.isEmpty()) && !hasTools) continue;
                try { a.put(m.toJson()); } catch (Exception ignored) {}
            }
            o.put("messages", a);
            return o;
        }

        public static Session from(JSONObject o) {
            Session s = new Session();
            s.id = o.optString("id", "");
            s.title = o.optString("title", "");
            s.created = o.optLong("created", 0);
            s.updated = o.optLong("updated", 0);
            s.contextStart = o.optInt("contextStart", 0);
            s.summary = o.optString("summary", "");
            JSONArray a = o.optJSONArray("messages");
            if (a != null) for (int i = 0; i < a.length(); i++) {
                try { s.messages.add(ChatMessage.from(a.getJSONObject(i))); } catch (Exception ignored) {}
            }
            if (s.id == null || s.id.length() == 0) s.id = newId();
            if (s.title == null || s.title.length() == 0) s.title = "新对话";
            return s;
        }
    }

    public static Session blank() {
        Session s = new Session();
        s.id = newId();
        s.title = "新对话";
        s.created = s.updated = System.currentTimeMillis();
        return s;
    }

    public static Session current(Context c) {
        List<Session> all = list(c, true);
        if (all.isEmpty()) {
            Session legacy = migrateLegacy(c);
            if (legacy != null && !legacy.messages.isEmpty()) {
                save(c, legacy);
                c.getSharedPreferences(PREF, Context.MODE_PRIVATE).edit()
                        .putString(CURRENT, legacy.id).apply();
                return legacy;
            }
            Session s = blank();
            save(c, s);
            c.getSharedPreferences(PREF, Context.MODE_PRIVATE).edit()
                    .putString(CURRENT, s.id).apply();
            return s;
        }
        String id = c.getSharedPreferences(PREF, Context.MODE_PRIVATE)
                .getString(CURRENT, "");
        for (Session s : all) if (s.id.equals(id)) return s;
        return all.get(0);
    }

    public static Session find(Context c, String id) {
        if (id == null) return null;
        for (Session s : list(c, true)) if (id.equals(s.id)) return s;
        return null;
    }

    /** Metadata order is newest first. */
    public static List<Session> list(Context c) {
        List<Session> all = list(c, false);
        Collections.sort(all, new Comparator<Session>() {
            @Override public int compare(Session a, Session b) {
                return Long.compare(b.updated, a.updated);
            }
        });
        return all;
    }

    private static List<Session> list(Context c, boolean full) {
        List<Session> out = new ArrayList<>();
        String raw = c.getSharedPreferences(PREF, Context.MODE_PRIVATE).getString(KEY, null);
        if (raw == null) return out;
        try {
            JSONArray a = new JSONArray(raw);
            for (int i = 0; i < a.length(); i++) {
                Session s = Session.from(a.getJSONObject(i));
                out.add(s);
            }
        } catch (Exception ignored) {}
        return out;
    }

    public static void save(Context c, Session s) {
        if (s == null) return;
        if (s.title == null || s.title.length() == 0) s.title = autoTitle(s);
        s.updated = System.currentTimeMillis();
        List<Session> all = list(c, true);
        boolean replaced = false;
        for (int i = 0; i < all.size(); i++) {
            if (all.get(i).id.equals(s.id)) { all.set(i, s); replaced = true; break; }
        }
        if (!replaced) all.add(0, s);
        Collections.sort(all, new Comparator<Session>() {
            @Override public int compare(Session a, Session b) {
                return Long.compare(b.updated, a.updated);
            }
        });
        while (all.size() > MAX_SESSIONS) all.remove(all.size() - 1);
        JSONArray a = new JSONArray();
        for (Session one : all) {
            try { a.put(one.toJson()); } catch (Exception ignored) {}
        }
        c.getSharedPreferences(PREF, Context.MODE_PRIVATE).edit()
                .putString(KEY, a.toString()).putString(CURRENT, s.id).apply();
    }

    public static Session create(Context c) {
        Session s = blank();
        save(c, s);
        return s;
    }

    /** Delete a session and return the next one, creating a blank if needed. */
    public static Session delete(Context c, String id) {
        List<Session> all = list(c, true);
        for (int i = all.size() - 1; i >= 0; i--) {
            if (all.get(i).id.equals(id)) all.remove(i);
        }
        JSONArray a = new JSONArray();
        for (Session one : all) {
            try { a.put(one.toJson()); } catch (Exception ignored) {}
        }
        c.getSharedPreferences(PREF, Context.MODE_PRIVATE).edit()
                .putString(KEY, a.toString()).remove(CURRENT).apply();
        if (!all.isEmpty()) {
            Session next = all.get(0);
            c.getSharedPreferences(PREF, Context.MODE_PRIVATE).edit()
                    .putString(CURRENT, next.id).apply();
            return next;
        }
        return create(c);
    }

    public static void clear(Context c, String id) {
        Session s = find(c, id);
        if (s == null) return;
        s.messages.clear();
        s.contextStart = 0;
        s.summary = "";
        save(c, s);
    }

    public static void touchTitle(Context c, Session s) {
        if (s == null) return;
        if ("新对话".equals(s.title) || s.title == null || s.title.length() == 0) {
            s.title = autoTitle(s);
            save(c, s);
        }
    }

    private static String autoTitle(Session s) {
        for (ChatMessage m : s.messages) {
            if (m == null || !"user".equals(m.role) || m.content == null) continue;
            String text = m.content.replaceAll("\\s+", " ").trim();
            if (text.length() == 0) continue;
            return text.length() > 28 ? text.substring(0, 28) + "…" : text;
        }
        return "新对话";
    }

    private static String newId() {
        return "s" + System.currentTimeMillis() + Integer.toHexString((int) (Math.random() * 0xffff));
    }

    private static Session migrateLegacy(Context c) {
        String raw = c.getSharedPreferences(LEGACY_PREF, Context.MODE_PRIVATE).getString(LEGACY_KEY, null);
        if (raw == null) return null;
        try {
            Session s = blank();
            JSONArray a = new JSONArray(raw);
            for (int i = 0; i < a.length(); i++) s.messages.add(ChatMessage.from(a.getJSONObject(i)));
            s.title = autoTitle(s);
            s.created = s.updated = System.currentTimeMillis();
            c.getSharedPreferences(LEGACY_PREF, Context.MODE_PRIVATE).edit().remove(LEGACY_KEY).apply();
            return s;
        } catch (Exception e) {
            return null;
        }
    }
}
