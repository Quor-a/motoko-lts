# 兼容层与外部发行版

Motoko LTS 只有一个系统身份：`ID=motoko`、`msh`、`motoko pkg`。Ubuntu / Debian / Alpine 不是底座，只是兼容格式与运行库来源。

## 三个兼容域

| 域 | 位置 | 内容 | 入口 |
|---|---|---|---|
| deb | `/opt/compat/deb/root` | Debian/Ubuntu `.deb` 载荷 | `motoko compat deb install` / `run` |
| apk | `/opt/compat/apk/root` | Alpine `.apk` 载荷 | `motoko compat apk install` / `list` |
| glibc | `/opt/compat/glibc/<arch>` | glibc loader 与运行库 | `motoko compat glibc run` |

## 规则

- 兼容层不修改 `/etc/os-release`、`/etc/shells`、`/bin/sh`、`/usr/bin/motoko`。
- `apt` / `apt-get` / `dpkg` / `dpkg-query` 是兼容入口，不是 Motoko 的包管理器。
- `.deb` 安装会记录 `Package / Version / Architecture / Source`，安装前做架构校验；`Depends` 中的基础库（libc6、libgcc-s1 等）由 glibc 兼容层覆盖，其余缺失依赖会明确告警。
- `.apk` 安装优先调用兼容域里的 `apk` 工具；没有工具时按 tar 载荷解包，并记录安装索引。
- glibc 兼容域只提供运行库，不改变 Motoko 自身 libc；外部 ELF 必须显式通过 `motoko compat glibc run` 或 `motoko compat deb run` 执行。

## 命令示例

```bash
motoko compat deb install /root/app.deb
motoko compat deb list
motoko compat deb info app
motoko compat deb run app
motoko compat deb remove app

motoko compat glibc status
motoko compat glibc selftest
motoko compat glibc run /opt/compat/deb/root/usr/bin/app

motoko compat apk install /root/tool.apk
motoko compat apk list
```
