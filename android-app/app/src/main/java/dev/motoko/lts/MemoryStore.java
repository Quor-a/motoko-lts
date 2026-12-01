package dev.motoko.lts;

import android.content.Context;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.List;

/** Small, explicit long-term memory. It is injected into every turn, not a hidden vector DB. */
public final class MemoryStore {
    private static final String PREF = "motoko.memory";
    private static final String KEY = "items";
    private static final int MAX = 120;

    private MemoryStore() {}

    public static final class Item {
        public String id = "";
        public String text = "";
        public long time;
    }

    public static List<Item> list(Context c) {
        List<Item> out = new ArrayList<>();
        String raw = c.getSharedPreferences(PREF, Context.MODE_PRIVATE).getString(KEY, null);
        if (raw == null) return out;
        try {
            JSONArray a = new JSONArray(raw);
            for (int i = 0; i < a.length(); i++) {
                JSONObject o = a.getJSONObject(i);
                Item it = new Item();
                it.id = o.optString("id", "");
                it.text = o.optString("text", "");
                it.time = o.optLong("time", 0);
                if (it.id.length() > 0 && it.text.length() > 0) out.add(it);
            }
        } catch (Exception ignored) {}
        return out;
    }

    public static Item add(Context c, String text) {
        if (text == null) return null;
        String t = text.replaceAll("\\s+", " ").trim();
        if (t.length() == 0) return null;
        if (t.length() > 800) t = t.substring(0, 800) + "…";
        List<Item> all = list(c);
        for (Item it : all) if (it.text.equals(t)) return it;
        Item it = new Item();
        it.id = "m" + System.currentTimeMillis() + Integer.toHexString((int) (Math.random() * 0xffff));
        it.text = t;
        it.time = System.currentTimeMillis();
        all.add(0, it);
        while (all.size() > MAX) all.remove(all.size() - 1);
        write(c, all);
        return it;
    }

    public static void remove(Context c, String id) {
        List<Item> all = list(c);
        for (int i = all.size() - 1; i >= 0; i--) if (all.get(i).id.equals(id)) all.remove(i);
        write(c, all);
    }

    public static String promptBlock(Context c) {
        List<Item> all = list(c);
        if (all.isEmpty()) return "";
        StringBuilder b = new StringBuilder();
        int n = 0;
        for (Item it : all) {
            if (n >= 16) break;
            b.append("- ").append(it.text).append('\n');
            n++;
        }
        return b.toString();
    }

    private static void write(Context c, List<Item> all) {
        JSONArray a = new JSONArray();
        for (Item it : all) {
            try {
                JSONObject o = new JSONObject();
                o.put("id", it.id); o.put("text", it.text); o.put("time", it.time);
                a.put(o);
            } catch (Exception ignored) {}
        }
        c.getSharedPreferences(PREF, Context.MODE_PRIVATE).edit().putString(KEY, a.toString()).apply();
    }
}
