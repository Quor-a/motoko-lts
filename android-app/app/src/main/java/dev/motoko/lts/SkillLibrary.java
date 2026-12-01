package dev.motoko.lts;

import android.content.Context;

import java.io.BufferedReader;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;

/** Loads the bundled Motoko LTS operator skill into the agent system prompt. */
public final class SkillLibrary {
    public static final String MOTOKO_ASSET = "skills/motoko-lts/SKILL.md";
    private SkillLibrary() {}

    public static String load(Context ctx, String asset) {
        if (ctx == null || asset == null) return "";
        try (InputStream in = ctx.getAssets().open(asset);
             BufferedReader r = new BufferedReader(new InputStreamReader(in, StandardCharsets.UTF_8))) {
            StringBuilder b = new StringBuilder();
            String line;
            while ((line = r.readLine()) != null) {
                b.append(line).append('\n');
                if (b.length() > 20000) break;
            }
            return b.toString().trim();
        } catch (Exception e) {
            return "";
        }
    }

    public static String motoko(Context ctx) {
        return load(ctx, MOTOKO_ASSET);
    }
}
