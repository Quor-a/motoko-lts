package dev.motoko.lts;

import android.content.Context;

import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/** The audited license index shipped with the APK. */
public final class LicenseCatalog {
    public static final class Pkg {
        public final String name, version, license, path;
        Pkg(String name, String version, String license, String path) {
            this.name = name; this.version = version; this.license = license; this.path = path;
        }
    }

    public static final class Component {
        public final String name, license, source, note;
        Component(String name, String license, String source, String note) {
            this.name = name; this.license = license; this.source = source; this.note = note;
        }
    }

    public static final Component[] BUNDLED = {
            new Component("PRoot", "GPL-2.0-or-later", "https://github.com/proot-me/proot",
                    "用户态 chroot/proot 执行器，随 APK 分发。"),
            new Component("PRoot loader", "GPL-2.0-or-later", "https://github.com/proot-me/proot",
                    "PRoot 的 Android loader，随 APK 分发。"),
            new Component("talloc", "LGPL-3.0-or-later", "https://git.samba.org/?p=samba.git;a=tree;f=lib/talloc",
                    "PRoot 依赖的 talloc 共享库，随 APK 分发。"),
            new Component("libandroid-shmem", "BSD-3-Clause", "https://github.com/termux/libandroid-shmem",
                    "Android 共享内存兼容库，随 APK 分发。"),
            new Component("XZ for Java 1.9", "0BSD", "https://tukaani.org/xz/java.html",
                    "rootfs 的 xz 解压实现，随 APK 分发。"),
            new Component("Motoko LTS userland", "Apache-2.0 / GPL / MIT / BSD",
                    "https://motoko.dev/", "Motoko 自有用户态：msh + motoko pkg；Ubuntu/Alpine/Debian 只作为兼容层。"),
            new Component("Android framework", "Apache-2.0", "https://source.android.com/",
                    "Android 系统运行时，不随 APK 重新分发。")
    };

    private LicenseCatalog() {}

    public static List<Pkg> packages(Context ctx) {
        List<Pkg> out = new ArrayList<>();
        try (BufferedReader r = new BufferedReader(new InputStreamReader(
                ctx.getAssets().open("licenses/motoko-packages.tsv"), StandardCharsets.UTF_8))) {
            String line;
            while ((line = r.readLine()) != null) {
                String[] f = line.split("\t", -1);
                if (f.length >= 4) out.add(new Pkg(f[0], f[1], f[2], f[3]));
            }
        } catch (Exception e) {
            // A missing index should not crash About/Licenses; the component list still works.
        }
        return out;
    }

    public static Map<String, Integer> families(Context ctx) {
        Map<String, Integer> m = new LinkedHashMap<>();
        for (Pkg p : packages(ctx)) {
            for (String s : p.license.split(" \\| ")) {
                String k = s.trim();
                if (k.length() == 0) continue;
                m.put(k, (m.containsKey(k) ? m.get(k) : 0) + 1);
            }
        }
        return m;
    }

    public static String familiesLine(Context ctx) {
        StringBuilder b = new StringBuilder();
        for (Map.Entry<String, Integer> e : families(ctx).entrySet()) {
            if (b.length() > 0) b.append(" · ");
            b.append(e.getKey()).append(" ×").append(e.getValue());
        }
        return b.toString();
    }
}
