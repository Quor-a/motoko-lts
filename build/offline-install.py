#!/usr/bin/env python3
"""offline-install.py — 不依赖 guest 端 dpkg 的离线装包器（交叉构建用）

背景：在 x86_64 主机上用 proot+qemu 跑 arm64 的 dpkg 时，
dpkg-deb 调用的 tar 子进程会在模拟下崩溃（double free）。
本脚本在**宿主机**完成解包与 dpkg 数据库重建，产物与 `apt install` 等价：

  - 解包 data.tar 到 rootfs
  - 写 /var/lib/dpkg/info/<pkg>.{list,md5sums,postinst,...}
  - 在 /var/lib/dpkg/status 中新增/替换对应 stanza（含 Conffiles 与状态）

用法：offline-install.py <rootfs> <deb-dir>
"""
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOTFS = os.path.abspath(sys.argv[1])
DEBDIR = os.path.abspath(sys.argv[2])
INFO = os.path.join(ROOTFS, "var/lib/dpkg/info")
STATUS = os.path.join(ROOTFS, "var/lib/dpkg/status")

# dpkg status 字段顺序（与真实 dpkg 写出的顺序大体一致）
ORDER = ["Package", "Status", "Priority", "Section", "Installed-Size", "Origin",
         "Maintainer", "Bugs", "Architecture", "Multi-Arch", "Source", "Version",
         "Replaces", "Provides", "Pre-Depends", "Depends", "Recommends",
         "Suggests", "Breaks", "Conflicts", "Enhances", "Conffiles",
         "Description", "Homepage"]


def parse_control(text):
    fields, key = {}, None
    for line in text.splitlines():
        if not line.strip():
            continue
        if line[0] in " \t" and key:
            fields[key] += "\n" + line
        else:
            m = re.match(r"^([A-Za-z0-9-]+):\s?(.*)$", line)
            if m:
                key = m.group(1)
                fields[key] = m.group(2)
    return fields


def read_status():
    if not os.path.exists(STATUS):
        return {}
    stanzas = {}
    for block in open(STATUS, encoding="utf-8", errors="replace").read().split("\n\n"):
        if not block.strip():
            continue
        f = parse_control(block)
        if "Package" in f:
            stanzas[f["Package"]] = f
    return stanzas


def md5(path):
    h = hashlib.md5()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def list_paths(deb):
    out = subprocess.check_output(["dpkg-deb", "-c", deb], text=True, errors="replace")
    paths = []
    for line in out.splitlines():
        parts = line.split(None, 5)
        if len(parts) < 6:
            continue
        p = parts[5]
        if p == "./":
            paths.append("/.")
        elif p.startswith("./"):
            paths.append("/" + p[2:])
    return paths


def install(deb, stanzas):
    with tempfile.TemporaryDirectory() as ctl:
        pkg = subprocess.check_output(
            ["dpkg-deb", "-f", deb, "Package"], text=True).strip()
        subprocess.run(["dpkg-deb", "-x", deb, ROOTFS], check=True)
        subprocess.run(["dpkg-deb", "-e", deb, ctl], check=True)
        control = parse_control(open(os.path.join(ctl, "control"), encoding="utf-8").read())

        # 维护脚本与元数据写入 info/
        for name in os.listdir(ctl):
            src, dst = os.path.join(ctl, name), os.path.join(INFO, f"{pkg}.{name}")
            shutil.copy2(src, dst)
            if name in ("preinst", "postinst", "prerm", "postrm", "config"):
                os.chmod(dst, 0o755)

        # .list
        with open(os.path.join(INFO, f"{pkg}.list"), "w") as fh:
            fh.write("\n".join(list_paths(deb)) + "\n")

        # Conffiles（取包内自带文件的 md5，等价于“未被本地修改”）
        conffiles = []
        cf = os.path.join(ctl, "conffiles")
        if os.path.exists(cf):
            for line in open(cf):
                p = line.strip()
                if not p:
                    continue
                full = os.path.join(ROOTFS, p.lstrip("/"))
                conffiles.append(f" {p} {md5(full)}" if os.path.exists(full) else f" {p}")

        st = dict(control)
        st["Status"] = "install ok installed"
        if conffiles:
            st["Conffiles"] = "\n".join(conffiles)
        stanzas[pkg] = st
        return pkg


def write_status(stanzas):
    blocks = []
    for pkg in sorted(stanzas):
        f = stanzas[pkg]
        lines = []
        for key in ORDER:
            if key in f:
                if key == "Conffiles":
                    # dpkg 要求 Conffiles 为「字段名单独一行 + 每行一个前导空格」
                    lines.append("Conffiles:")
                    lines.append(f[key].lstrip("\n"))
                else:
                    lines.append(f"{key}: {f[key]}")
        for key, val in f.items():
            if key not in ORDER:
                lines.append(f"{key}: {val}")
        blocks.append("\n".join(lines))
    open(STATUS, "w").write("\n\n".join(blocks) + "\n")


def main():
    os.makedirs(INFO, exist_ok=True)
    stanzas = read_status()
    debs = sorted(f for f in os.listdir(DEBDIR) if f.endswith(".deb"))
    done = 0
    for i, name in enumerate(debs, 1):
        install(os.path.join(DEBDIR, name), stanzas)
        done += 1
        if i % 25 == 0:
            print(f"  {i}/{len(debs)} …", flush=True)
    write_status(stanzas)
    print(f"完成：{done} 个包，状态库 {len(stanzas)} 条")


if __name__ == "__main__":
    main()
