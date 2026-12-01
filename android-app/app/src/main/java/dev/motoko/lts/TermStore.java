package dev.motoko.lts;

import android.content.Context;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.List;

/** Terminal sessions. The log is plain text; ANSI styling is not replayed. */
public final class TermStore {
    private static final String PREF = "motoko.term.sessions";
    private static final String KEY = "sessions";
    private static final String CURRENT = "current";
    private static final int MAX = 8;

    private TermStore() {}

    public static final class Session {
        public String id = "";
        public String title = "";
        public String cwd = "/root";
        public String log = "";
        public List<String> history = new ArrayList<>();
        public long updated;
    }

    public static Session current(Context c) {
        List<Session> all = list(c);
        String id = c.getSharedPreferences(PREF, Context.MODE_PRIVATE).getString(CURRENT, "");
        for (Session s : all) if (s.id.equals(id)) return s;
        if (!all.isEmpty()) return all.get(0);
        return create(c);
    }

    public static List<Session> list(Context c) {
        List<Session> out = new ArrayList<>();
        String raw = c.getSharedPreferences(PREF, Context.MODE_PRIVATE).getString(KEY, null);
        if (raw == null) return out;
        try {
            JSONArray a = new JSONArray(raw);
            for (int i = 0; i < a.length(); i++) {
                JSONObject o = a.getJSONObject(i);
                Session s = new Session();
                s.id = o.optString("id", "");
                s.title = o.optString("title", "");
                s.cwd = o.optString("cwd", "/root");
                s.log = o.optString("log", "");
                s.updated = o.optLong("updated", 0);
                JSONArray h = o.optJSONArray("history");
                if (h != null) for (int j = 0; j < h.length(); j++) s.history.add(h.optString(j));
                if (s.id.length() > 0) out.add(s);
            }
        } catch (Exception ignored) {}
        Collections.sort(out, new Comparator<Session>() {
            @Override public int compare(Session a, Session b) { return Long.compare(b.updated, a.updated); }
        });
        return out;
    }

    public static Session create(Context c) {
        Session s = new Session();
        s.id = "t" + System.currentTimeMillis() + Integer.toHexString((int) (Math.random() * 0xffff));
        s.title = "terminal " + (list(c).size() + 1);
        s.cwd = "/workspace";
        s.updated = System.currentTimeMillis();
        save(c, s);
        return s;
    }

    public static void save(Context c, Session s) {
        if (s == null) return;
        s.updated = System.currentTimeMillis();
        if (s.log != null && s.log.length() > 60000) s.log = s.log.substring(s.log.length() - 60000);
        List<Session> all = list(c);
        boolean found = false;
        for (int i = 0; i < all.size(); i++) if (all.get(i).id.equals(s.id)) { all.set(i, s); found = true; break; }
        if (!found) all.add(0, s);
        Collections.sort(all, new Comparator<Session>() {
            @Override public int compare(Session a, Session b) { return Long.compare(b.updated, a.updated); }
        });
        while (all.size() > MAX) all.remove(all.size() - 1);
        JSONArray a = new JSONArray();
        for (Session one : all) {
            try {
                JSONObject o = new JSONObject();
                o.put("id", one.id); o.put("title", one.title); o.put("cwd", one.cwd);
                o.put("log", one.log == null ? "" : one.log);
                o.put("updated", one.updated);
                JSONArray h = new JSONArray();
                for (String line : one.history) h.put(line);
                o.put("history", h);
                a.put(o);
            } catch (Exception ignored) {}
        }
        c.getSharedPreferences(PREF, Context.MODE_PRIVATE).edit()
                .putString(KEY, a.toString()).putString(CURRENT, s.id).apply();
    }

    public static Session delete(Context c, String id) {
        List<Session> all = list(c);
        for (int i = all.size() - 1; i >= 0; i--) if (all.get(i).id.equals(id)) all.remove(i);
        JSONArray a = new JSONArray();
        for (Session one : all) {
            try {
                JSONObject o = new JSONObject();
                o.put("id", one.id); o.put("title", one.title); o.put("cwd", one.cwd);
                o.put("log", one.log == null ? "" : one.log); o.put("updated", one.updated);
                JSONArray h = new JSONArray();
                for (String line : one.history) h.put(line);
                o.put("history", h);
                a.put(o);
            } catch (Exception ignored) {}
        }
        c.getSharedPreferences(PREF, Context.MODE_PRIVATE).edit()
                .putString(KEY, a.toString()).remove(CURRENT).apply();
        return all.isEmpty() ? create(c) : all.get(0);
    }
}
