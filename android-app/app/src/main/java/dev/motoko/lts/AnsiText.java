package dev.motoko.lts;

import android.graphics.Color;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.style.ForegroundColorSpan;
import android.text.style.StyleSpan;
import android.graphics.Typeface;

/** Minimal ANSI SGR renderer for terminal output. */
public final class AnsiText {
    private static final int[] BASE = {
            0xFF1B1D1E, 0xFFE06C75, 0xFF98C379, 0xFFE5C07B,
            0xFF61AFEF, 0xFFC678DD, 0xFF56B6C2, 0xFFD7DEDA,
            0xFF5C6370, 0xFFF07A7A, 0xFF9BE58A, 0xFFF3D27A,
            0xFF7CC7FF, 0xFFD99BFF, 0xFF7CE4E0, 0xFFFFFFFF
    };

    private AnsiText() {}

    public static CharSequence render(String s) {
        if (s == null) return "";
        SpannableStringBuilder out = new SpannableStringBuilder();
        int fg = -1;
        boolean bold = false;
        boolean dim = false;
        int segStart = 0;
        int i = 0;
        while (i < s.length()) {
            char c = s.charAt(i);
            if (c == '\u001b') {
                apply(out, segStart, out.length(), fg, bold, dim);
                i++;
                if (i < s.length() && s.charAt(i) == '[') {
                    i++;
                    int start = i;
                    while (i < s.length()) {
                        char f = s.charAt(i);
                        if (f >= 0x40 && f <= 0x7e) break;
                        i++;
                    }
                    String body = s.substring(start, Math.min(i, s.length()));
                    char finalChar = i < s.length() ? s.charAt(i) : 'm';
                    i++;
                    if (finalChar == 'm') {
                        int[] st = sgr(body, fg, bold, dim);
                        fg = st[0];
                        bold = st[1] != 0;
                        dim = st[2] != 0;
                    }
                    segStart = out.length();
                    continue;
                }
                if (i < s.length() && s.charAt(i) == ']') {
                    i++;
                    while (i < s.length() && s.charAt(i) != '\u0007') i++;
                    if (i < s.length()) i++;
                    segStart = out.length();
                    continue;
                }
                segStart = out.length();
                continue;
            }
            if (c == '\r') {
                i++;
                continue;
            }
            if (c == '\b') {
                if (out.length() > segStart) out.delete(out.length() - 1, out.length());
                i++;
                continue;
            }
            out.append(c);
            i++;
        }
        apply(out, segStart, out.length(), fg, bold, dim);
        return out;
    }

    private static int[] sgr(String body, int fg, boolean bold, boolean dim) {
        int[] result = {fg, bold ? 1 : 0, dim ? 1 : 0};
        if (body.length() == 0) body = "0";
        String[] parts = body.split(";");
        int i = 0;
        while (i < parts.length) {
            int n;
            try {
                n = parts[i].length() == 0 ? 0 : Integer.parseInt(parts[i]);
            } catch (NumberFormatException e) {
                n = 0;
            }
            if (n == 0) {
                result[0] = -1;
                result[1] = 0;
                result[2] = 0;
            } else if (n == 1) {
                result[1] = 1;
            } else if (n == 2) {
                result[2] = 1;
            } else if (n == 22) {
                result[1] = 0;
                result[2] = 0;
            } else if (n >= 30 && n <= 37) {
                result[0] = BASE[n - 30];
            } else if (n == 39) {
                result[0] = -1;
            } else if (n >= 90 && n <= 97) {
                result[0] = BASE[8 + (n - 90)];
            } else if (n == 38 && i + 1 < parts.length) {
                int mode = parseInt(parts[i + 1]);
                if (mode == 5 && i + 2 < parts.length) {
                    result[0] = xterm(parseInt(parts[i + 2]));
                    i += 2;
                } else if (mode == 2 && i + 4 < parts.length) {
                    int r = parseInt(parts[i + 2]);
                    int g = parseInt(parts[i + 3]);
                    int b = parseInt(parts[i + 4]);
                    result[0] = Color.rgb(clamp(r), clamp(g), clamp(b));
                    i += 4;
                }
            } else if (n == 48 && i + 1 < parts.length) {
                int mode = parseInt(parts[i + 1]);
                if (mode == 5) i += 2;
                else if (mode == 2) i += 4;
            }
            i++;
        }
        return result;
    }

    private static int parseInt(String s) {
        try { return Integer.parseInt(s); } catch (Exception e) { return -1; }
    }

    private static int clamp(int v) { return Math.max(0, Math.min(255, v)); }

    private static int xterm(int n) {
        if (n < 0) return BASE[7];
        if (n < 16) return BASE[n];
        if (n < 232) {
            int x = n - 16;
            int r = x / 36;
            int g = (x / 6) % 6;
            int b = x % 6;
            int[] v = {0, 95, 135, 175, 215, 255};
            return Color.rgb(v[r], v[g], v[b]);
        }
        int gray = 8 + (n - 232) * 10;
        return Color.rgb(gray, gray, gray);
    }

    private static void apply(SpannableStringBuilder out, int start, int end, int fg, boolean bold, boolean dim) {
        if (start >= end) return;
        int color = fg;
        if (color < 0 && dim) color = 0xFF65716B;
        if (color != -1) {
            out.setSpan(new ForegroundColorSpan(color), start, end, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        }
        if (bold) {
            out.setSpan(new StyleSpan(Typeface.BOLD), start, end, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        }
    }
}
