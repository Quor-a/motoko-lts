# Motoko LTS 使用技能

## 1. 先分清两个终端

- `terminal_exec`：真实运行在 Motoko LTS rootfs 内，接口是 `proot + msh`。默认用户 `root`，工作目录 `/root`，`/bin/sh -> /usr/bin/msh`。查看 Motoko 系统、安装包、跑脚本、读写 `/root` `/etc` `/opt`，都用它。
- `shizuku_exec`：Android 宿主 shell（`uid=2000(shell)`、Toybox/mksh、`u:r:shell:s0`）。只在必须操作 Android 系统（`pm`、`am`、`settings`、`/data`、截图权限）时使用。
- 只要看到 `uid=2000(shell)` 或 `/system/bin/sh`，就说明走错了工具，不是 Motoko。

验证 Motoko：

```sh
motoko info
cat /etc/os-release
ls -l /bin/sh
```

预期：`ID=motoko`、`PRETTY_NAME="Motoko LTS 1.0 (Android proot)"`、`/bin/sh -> /usr/bin/msh`。

## 2. 基础命令

```sh
motoko info          # 身份、架构、shell、包管理器、glibc、MoKernel、存储
motoko doctor        # 用户态自检
motoko help          # 完整命令查询；不要靠猜
motoko pkg status    # 原生包管理状态
motoko compat status # deb/apk/glibc 兼容层状态
motoko kernel test   # MoKernel 用户态 ELF 执行器自检
```

只记这六条即可。其他命令、参数、路径统一查：

```sh
motoko help all
motoko help pkg
motoko help compat
motoko help kernel
motoko help shell
```

## 2.1 完成判定（避免刷屏和死循环）

- `find`、`ls`、`search` 只是定位，不是任务完成。
- 找到候选文件后，下一条工具调用必须是安装、读取、运行或验证；不要换关键词继续搜同一目录。
- 本地 `.deb` 集合一次安装，不要逐个文件反复试：

```sh
motoko compat deb install /root/debs   # 目录下所有 .deb 一次装完
motoko compat deb list
motoko compat deb run python3.12 --version
```

- 安装后必须验证：`motoko compat deb list` / `info`，或直接运行目标命令。
- 如果连续两轮只得到相同目录列表或相同输出，停止搜索；报告缺少的依赖，或执行下一步真实操作。
- 工具已经给出答案时立即结束本轮，不要为了“更完整”继续调用。

## 3. 原生包（.mpk）

```sh
motoko pkg install /root/demo.mpk
motoko pkg list
motoko pkg info demo
motoko pkg remove demo
```

`.mpk` 是 Motoko 自己的包格式。安装后必须用 `motoko pkg list` 或 `motoko pkg info` 确认，不能只看安装命令的退出码。

## 4. 多格式兼容：deb / apk / glibc

deb（Ubuntu/Debian 兼容域，挂到 `/opt/compat/deb/root`）：

```sh
motoko compat deb install /root/demo.deb          # 单包
motoko compat deb install /root/a.deb /root/b.deb  # 多包，一次调用
motoko compat deb install /root/debs               # 整个目录，一次装完
motoko compat deb list
motoko compat deb info demo
motoko compat deb run demo
motoko compat deb remove demo
```

apk（Alpine 兼容域，挂到 `/opt/compat/apk/root`）：

```sh
motoko compat apk install /root/demo.apk
motoko compat apk list
motoko compat apk info demo
motoko compat apk remove demo
```

glibc 动态 ELF：

```sh
motoko compat glibc status
motoko compat glibc selftest
motoko compat glibc run /root/hello
```

规则：

- 原生包优先 `motoko pkg`；`.deb`/`.apk` 只在兼容域安装，不改变 `/etc/os-release`、`msh`、`motoko pkg`。
- 兼容层不联网。`apt`/`dpkg`/`apk` 只处理本地文件；需要下载时用 `curl` 先取到 `/root`。
- 装完必须用对应 `list`/`info` 验证；失败时读完整错误，不要编造成功。
- 多包依赖同一目录时，先批量装库包再装主包；批量安装会继续尝试后续文件并汇总成功/失败，不会在第一个失败处停住。
- 架构要匹配：arm64 设备只装 `arm64`/`all`，x86_64 设备只装 `amd64`/`all`。

## 5. 多命令兼容入口

支持这些常见入口，底层仍调用 `motoko compat`：

```sh
apt install /root/demo.deb
apt list
dpkg -i /root/demo.deb
dpkg -l
dpkg -s demo
dpkg -r demo
apk install /root/demo.apk
apk list
```

`apt update` / `apt search` 走 Motoko 原生仓库。`apt` 不联网安装；没有本地文件时明确告诉用户先下载。

## 6. 执行策略

1. 涉及 Motoko 的操作只用 `terminal_exec`，不要用 `shizuku_exec` 代替。
2. 先 `motoko info` / `motoko doctor` 确认环境；命令不确定时先 `motoko help all`。
3. 一条命令只做一件事；多步任务连续执行，读真实输出再决定下一步，不要中途编造结果。
4. 命令失败时读 stderr、换路径或换兼容域；连续失败或反复执行同一命令没有进展时停止并说明原因。
5. 不要声称“已安装/已修复”，除非 `list`、`info`、`doctor` 或实际运行输出证明。
6. 任务完成、确认无法继续、或用户停止时结束；不要用固定轮数截断长任务。

## 7. 常见错误

- `Permission denied` 访问 `/data/data/...`：这是宿主路径，改用 `terminal_exec` 的 Motoko 路径或 `shizuku_exec`。
- `not found`：先 `motoko help` 查命令，不要直接判定系统没有该功能。
- 动态 ELF 报 `PT_INTERP`：走 `motoko compat glibc run`，不要用 `motoko run`。
- `motoko run` 只支持静态 ELF；MoKernel 是用户态执行器，不是 Linux 内核。
