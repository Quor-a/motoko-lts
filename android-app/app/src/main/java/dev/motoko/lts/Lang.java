package dev.motoko.lts;

import android.content.Context;

/** UI language. Chinese is the product default; English is an opt-in surface. */
public final class Lang {
    private static final String PREF = "moagent.ui";
    private static final String KEY = "lang";

    private Lang() {}

    public static boolean zh(Context c) {
        return "zh".equals(c.getSharedPreferences(PREF, Context.MODE_PRIVATE)
                .getString(KEY, "zh"));
    }

    public static void setZh(Context c, boolean zh) {
        c.getSharedPreferences(PREF, Context.MODE_PRIVATE).edit()
                .putString(KEY, zh ? "zh" : "en").apply();
    }

    public static void toggle(Context c) { setZh(c, !zh(c)); }

    public static String t(Context c, String zh, String en) { return zh(c) ? zh : en; }
}
