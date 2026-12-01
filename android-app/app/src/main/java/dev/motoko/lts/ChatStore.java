package dev.motoko.lts;

import android.content.Context;

import org.json.JSONArray;

import java.util.ArrayList;
import java.util.List;

/** Private on-device transcript. Kept deliberately small and disposable. */
public final class ChatStore {
    private static final String PREF = "moagent.chat";
    private static final String KEY = "messages";

    private ChatStore() {}

    public static List<ChatMessage> load(Context c) {
        List<ChatMessage> list = new ArrayList<>();
        String raw = c.getSharedPreferences(PREF, Context.MODE_PRIVATE).getString(KEY, null);
        if (raw == null) return list;
        try {
            JSONArray a = new JSONArray(raw);
            for (int i = 0; i < a.length(); i++) list.add(ChatMessage.from(a.getJSONObject(i)));
        } catch (Exception ignored) {}
        return list;
    }

    public static void save(Context c, List<ChatMessage> list) {
        JSONArray a = new JSONArray();
        int start = Math.max(0, list.size() - 80);
        for (int i = start; i < list.size(); i++) {
            ChatMessage m = list.get(i);
            if (m == null) continue;
            boolean hasTools = m.toolCalls != null && m.toolCalls.length() > 2;
            if ((m.content == null || m.content.length() == 0)
                    && (m.attachments == null || m.attachments.isEmpty()) && !hasTools) continue;
            try { a.put(m.toJson()); } catch (Exception ignored) {}
        }
        c.getSharedPreferences(PREF, Context.MODE_PRIVATE).edit().putString(KEY, a.toString()).apply();
    }

    public static void clear(Context c) {
        c.getSharedPreferences(PREF, Context.MODE_PRIVATE).edit().remove(KEY).apply();
    }
}
