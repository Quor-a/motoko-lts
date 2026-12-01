# Motoko LTS 终端与用户空间操作手册

## 0. 先建立正确模型

Motoko LTS 不是“一个 Android 终端皮肤”，也不是“另一个 Ubuntu 发行版”。它是 Android 应用里的 Linux 用户空间：

- 用户看到的是 **MoAgent 终端页**；AI 通过 **`terminal_exec`** 操作它。
- 默认会话是 **proot 用户空间**，共享 Android 内核，不是虚拟机。
- 5.4.0 另有一个 **`vm` 层**：从终端页输入 `vm`，启动真实 guest Linux 内核（QEMU TCG），但 AI 的工具不能启动它。
- `mmk`/`motoko run` 只是用户态 ELF 执行器，不是内核，也不是 VM。

执行任何 Motoko 任务前，先判断当前在哪一层。层判断错，后面的命令全会错。

**三条硬规则（优先于下文所有细节）：**

1. 先完成用户当前请求；不要为了“理解架构”去翻 rootfs、`/proc`、`/opt` 做环境考古。
2. 用户说“总结 / 汇总 / 结论 / 停一下 / 别查了 / 只回答”时，**立即停止调用工具**，用已有结果直接回答；不要开始新一轮检查。
3. 产品不设固定轮数上限。AI 自己按任务设预算：普通任务 8 次、复杂安装/构建 12 次；超过预算后，只有每次都有新证据才继续，否则总结阻塞点并收尾。不要靠无上限刷命令代替结论。

## 0.1 两个界面，两套会话

- **终端页**（`MainActivity`）：给人用的交互终端。默认 `motoko@moagent:~$`，`cd` 和 `export` 在同一个终端页会话内延续；但每条命令仍是新 proot 进程，后台进程不会跨命令存活。
- **聊天页**（`ChatActivity`）：AI 的界面。`terminal_exec` 每次调用新建 `ShellRunner`，默认 `/root`，不继承终端页的 `cd`、环境或历史。
- 两者共享同一份 rootfs、`/data`、`/sdcard`，但**不共享 shell 状态**。AI 看不到终端页缓冲区，用户在终端页看到的输出不会自动进入聊天上下文；需要用户粘贴、截图，或 AI 自己用 `terminal_exec` 重新执行。
- 因此不要说“我看到你终端里的输出”，也不要用聊天里的 `cd` 去影响终端页。

实现映射（排障时用）：终端页 `MainActivity`；聊天工具 `ChatActivity -> ToolRegistry`；proot `ShellRunner`；VM `VmRunner`；首次解包与路径 `Bootstrap`；系统命令 `overlay-motoko/usr/bin/motoko`。

## 1. 四层执行模型

| 层 | 入口 | 内核 | 隔离程度 | 适合做什么 | AI 能否直接用工具启动 |
|---|---|---|---|---|---|
| proot 用户空间 | `terminal_exec`；终端页默认提示符 `motoko@moagent:~$` | 共享 Android 内核 | 路径/uid 映射；无 PID/net/mount namespace | 日常 Linux 命令、包、文件、脚本、开发 | 是 |
| Android 宿主 | `shizuku_exec` | Android 内核 | Android `shell` UID，`u:r:shell:s0` | `pm`、`am`、`settings`、截图、Android `/data` | 是，但需 Shizuku 已授权 |
| VM 用户空间 | 终端页输入 `vm`；提示符 `motoko-vm #` | guest Linux 内核（QEMU TCG） | guest `/proc` `/sys` `/dev`；9p 共享 rootfs 与 `/data` | 需要独立内核视图、测试 guest 内核、隔离 Linux 环境 | **否**，只能由用户在终端页启动 |
| MoKernel | `motoko kernel run` / `motoko run` | 仍用 Android 内核 | 无，用户态 ELF loader | 运行静态 ELF 测试程序 | 是，但不是虚拟机 |

记法：

```text
terminal_exec  ->  proot  ->  msh -lc  ->  Motoko rootfs
shizuku_exec   ->  Shizuku -> Android shell
终端页 vm      ->  QEMU TCG -> guest kernel -> initramfs -> 9p rootfs -> guest shell
motoko run     ->  mmk -> mmap ELF -> 跳 entry（不换内核）
```

`motoko linux status` 描述的是 **proot 基础层**，输出里仍写“共享 Android 内核 / 非虚拟机”。不要拿这一条去否认终端页的 `vm` 层；两者是同一产品的不同入口。

## 2. `terminal_exec` 的真实语义

AI 调用的 `terminal_exec` 不是持久 SSH 会话，而是“一次调用 = 一次 proot 进程”：

- 默认用户 `root`（proot 的 `-0` 假 root），默认目录 `/root`；终端工作区是 `/workspace`（rootfs 内的独立目录，不是手机 `/sdcard`）。
- 每次调用都重新启动 `proot + msh -lc`。**上一条命令里的 `cd`、`export`、`alias`、函数不会带到下一条命令。**
- 需要连续状态时，把步骤写进同一条命令，用 `&&`、`;` 或子 shell 串起来。
- 单条命令超时 **180 秒**；超时返回 `exit 124`，并提示进程已终止。
- 输出上限约 **12,000 字符**，超出显示 `[输出已截断]`。大文件不要整份 `cat`，用 `head`、`sed -n`、`grep`、`wc`、`tail`。
- 返回文本以 `Motoko LTS · msh · proot` 开头，末尾是 `exit <code>`；以退出码判断成败。
- 交互式程序、全屏 TUI、需要持续 stdin 的命令不适合 `terminal_exec`；它会等到超时。用非交互参数，例如 `apt-get -y`、`dpkg --force-confold`、`yes |`。
- 破坏性命令（`rm -rf`、覆盖系统文件、清空 `/data`）先说明影响；用户未授权不要执行。

`msh` 是 Motoko 的统一入口，但当前实现仍是 bash 兼容层：`/bin/sh -> /usr/bin/msh`，`msh` 交互时 exec bash。不要把 `msh` 说成“从零写的 shell parser”。

启动时 `Bootstrap` 会从 APK 资产补回缺失的 `/usr/bin/msh`，并修复 `/bin/sh`、`/bin/msh`、`/usr/bin/sh` 与核心 `/bin` 符号链接。若 APK 资产也损坏，终端会退回 `/bin/bash` 而不是直接起不来；看到“msh missing”先检查 `ls -l /usr/bin/msh /bin/sh`，不要先归因于 proot。

时区与 locale 也由源码层保证，而不是让 APK 内 AI 临时改 rootfs：

- `Bootstrap` 每次启动读取 Android `persist.sys.timezone`，写 `/etc/timezone`，重建 `/etc/localtime` 符号链接，并移除 `/etc/profile` 里旧的硬编码 `Asia/Shanghai`。
- `/etc/profile.d/50-motoko-environment.sh` 与 `/etc/motoko/mshrc` 会在 `TZ` 为空时动态读取设备时区，并设置 `LC_ALL=C.UTF-8`；显式 `TZ=...` 仍然优先。
- `C.UTF-8` 由随 APK 打包的 `/usr/lib/locale/locale-archive` 提供（glibc 2.39 可直接读取，构建机 proot 已验证）；`/usr/local/bin/locale` 是精简的查询辅助脚本（`locale`、`locale -a`），不是完整 localedef 数据库。
- `/usr/local/bin/uptime` 在 Android 拒绝 `sysinfo()` 时回退读 `/proc/uptime`；`/usr/local/bin/systemctl` 会明确报“Motoko 没有 systemd”，不会伪装成 `0 failed services`。诊断脚本不要假定 systemd。

`tmux 3.4` 已随 APK 按 ABI 打包在 `/opt/motoko/tmux/arm64` 或 `x86_64`，依赖 `libevent_core`、`libsystemd`、`libtinfo`、`libutempter`、`libgcrypt`、`libgpg-error`、`liblz4`、`liblzma`、`libzstd` 一并带在 bundle 内；`/usr/local/bin/tmux` 用 rootfs 自带的 glibc loader 启动它，不需要额外 deb 安装。若 bundle 缺失才回退 `/opt/compat/deb/root/usr/bin/tmux`。tmux 需要真实 PTY，`terminal_exec` 这类非交互调用不适合直接跑全屏会话；在终端页使用。注意：当前终端页每条命令起一次 proot，tmux server 的生命周期只覆盖同一次 proot 调用；跨两条命令 `list-sessions` 会报无 server，持久 tmux 需要后续的常驻 shell/proot 层。

### 2.1 在终端里使用 Shizuku（`rish`）

5.5.5 起 overlay 覆盖前会先把只读目标文件改回 0600：`rish` 会把 dex `chmod 400` 以通过 Android 14 的 app_process 检查，下一次启动若直接 `FileOutputStream` 覆盖会 `EACCES`。

APK 已内置官方 Shizuku 的 `rish` 和 `rish_shizuku.dex`（`/opt/motoko/rish/`），终端里可以直接：

```sh
rish -c 'id'                 # 在 Shizuku 的 shell UID 下执行
rish -c 'pm list packages | head'
rish exec /system/bin/sh     # 用指定 shell
```

前提：Shizuku 正在运行，且本应用已被授权；没授权时 `rish` 会报 permission denied，不代表终端坏了。`rish` 走的是 Android Binder，不是 proot；所以它能看到 Android 系统路径。反过来，`terminal_exec` 里的 `id` 显示 `uid=0` 是 proot 的用户空间 root，不是 Android 内核 root，不能拿它去 `mount`、`insmod` 或改 Android 系统分区。

## 3. 路径模型与工具陷阱

### 3.1 Motoko 自己的路径

```text
/                  Motoko rootfs
/root              Motoko 用户 home
/workspace         终端工作区（rootfs 内，不是手机存储）
/etc /usr /opt     Motoko rootfs 内
/data              Motoko 用户数据（App 私有目录绑定，不是 Android /data）
/sdcard            Android 共享存储（绑定）
/system /vendor …  Android 只读运行库绑定，不是 Motoko 包目录
/proc /sys /dev    共享 Android 内核的真实视图
```

`/data` 的来源是 Android App 私有目录 `filesDir/motoko/data`，由 proot 绑定到 `/data`。它独立于 rootfs，rootfs 升级不会删除；清除 App 数据会删除。它**不是** Android 系统 `/data`。

proot 绑定了 `/dev`，但 Android 不保证其中有 `/dev/shm`。源码层现在额外把 App 私有 `tmp/shm` 目录绑定到 guest `/dev/shm`（权限 1777），依赖 POSIX 共享内存、`multiprocessing.shared_memory`、Redis 共享段的程序可以使用；该绑定已在构建机用 proot 5.5 验证：guest 内可创建并读回 `/dev/shm/x`。这仍不是完整内核虚拟化，其他 `/dev` 设备仍共享 Android。

### 3.2 `read_file` / `write_file` / `list_dir` / `send_file` 的 `/data` 陷阱

这四个工具对以下路径有特殊处理，会直接落到 **Android 宿主**：

```text
/sdcard  /storage  /data  /proc  /dev  /sys
```

因此：

- `read_file /data/...` 读的是 **Android 系统 `/data`**，不是 Motoko `/data`；通常还会 `Permission denied`。
- `write_file /data/...`、`list_dir /data`、`send_file /data/...` 同样指 Android `/data`。
- 读写 Motoko `/data` 必须走 `terminal_exec`：

```sh
cat /data/motoko/config/example.conf
ls -la /data
printf '%s\n' 'content' > /data/local/tmp/example.txt
```

- 把 Motoko `/data` 的文件发给用户：先用 `terminal_exec cp /data/... /sdcard/...` 放到共享存储，再 `send_file /sdcard/...`。
- `/root`、`/etc`、`/opt` 等非特殊路径会映射到 Motoko rootfs；`read_file /etc/os-release` 是 Motoko 的，不是 Android 的。
- `/sdcard` 可能因存储权限只读；用 `[ -w /sdcard ] && echo writable` 先确认。

### 3.3 共享目录不等于 Motoko 目录

`/sdcard` 是用户与 Android 交换文件的入口。不要在里面装 Motoko 包，也不要把 `/sdcard` 当 rootfs。Motoko 的系统文件在 `/`，用户数据在 `/data`。

## 4. 先确认身份，再执行

环境不确定时，先跑一条低风险确认命令，不要凭记忆猜：

```sh
motoko info
motoko version
motoko doctor
```

预期身份：

```text
ID=motoko
PRETTY_NAME="Motoko LTS 1.0 (Android proot)"
/bin/sh -> /usr/bin/msh
```

看到 `uid=2000(shell)`、`/system/bin/sh` 或 Toybox 输出，说明当前不是 Motoko，而是 Android 宿主；应改用 `terminal_exec`，不要继续在 `shizuku_exec` 里装 Motoko 包。

## 5. `/data` 与用户空间 SELinux

### 5.1 `/data`

```sh
motoko data status
motoko data init
motoko data path
motoko data layout
motoko data usage
```

布局：

```text
/data/.motoko-data
/data/motoko/{cache,config,log,run,security}
/data/app
/data/local/tmp
/data/media/0
/data/system
```

`motoko data init` 幂等，创建缺失目录、权限和标记；不会清空已有数据。不要手工删除 `/data/.motoko-data`，否则会被当作未初始化。

### 5.2 SELinux 是“用户空间策略面”，不是 Android LSM

```sh
motoko selinux status
motoko selinux getenforce
motoko selinux setenforce 0|1
motoko selinux check /data/motoko read motoko
motoko selinux policy
motoko selinux audit 20
```

也提供标准命令面：

```sh
getenforce
setenforce 0|1
sestatus
ls -Z /data
id -Z
chcon -R -t motoko_app_data_file /data/app
restorecon -R -v /data
runcon u:r:app:s0 -- id -Z
```

必须记住边界：

- 标签保存在 `/data/motoko/security/labels.tsv`，是**虚拟标签库**，不写 Android xattr。
- `/sys/fs/selinux` 是 Motoko 私有假 selinuxfs，不是 Android 内核的 SELinux。
- `Enforcing` 只影响 `motoko selinux check` 的返回值（deny/allow）和审计记录；**不会拦截任意进程的 `open()`**。
- 无 root 的 Android 应用不能向内核加载 SELinux 策略；实际文件访问仍由 Android UID、应用沙箱和 proot 约束。
- 不要说“Motoko SELinux 已接管系统强制访问控制”；只能说“提供 SELinux 工具面/策略面兼容”。

## 6. 包管理：原生优先，兼容层隔离

### 6.1 原生 `.mpk`

```sh
motoko pkg status
motoko pkg list
motoko pkg search <关键词>
motoko pkg info <包名>
motoko pkg install /root/demo.mpk
motoko pkg remove <包名>
motoko pkg update
```

原生包安装到 Motoko rootfs，数据库是 `/var/lib/motoko/native.tsv`。安装后必须用 `motoko pkg list` 或 `motoko pkg info` 验证，不能只看 install 的退出码。

### 6.2 `.deb` / `.apk` 兼容域

```sh
motoko compat status
motoko compat deb install /root/demo.deb
motoko compat deb install /root/debs
motoko compat deb list
motoko compat deb info demo
motoko compat deb run demo --version
motoko compat deb remove demo

motoko compat apk install /root/demo.apk
motoko compat apk list
motoko compat apk info demo
motoko compat apk remove demo
```

兼容域位置：

```text
/opt/compat/deb/root
/opt/compat/apk/root
/opt/compat/glibc/<arch>
```

规则：

- `.deb` / `.apk` 只是外部格式兼容，不改变 `/etc/os-release`、`msh`、`motoko pkg`。
- 兼容层不联网。`apt` / `dpkg` / `apk` 只处理本地文件和本地索引；需要下载时先用 `curl` 取到 `/root`。
- 多包一次装目录：`motoko compat deb install /root/debs`；它会汇总成功/失败，不在第一个失败处停止。
- deb 兼容安装**不解析完整依赖图**、不跑 `postinst`、不联网。输出“未满足的 deb 依赖”时，按缺失库名继续找本地 deb，装完再用 `ldd` 或实际运行验证；不要声称它等价于 `apt install`。
- 架构必须匹配：`uname -m` 是 `aarch64` 时装 `arm64`/`all` 的 deb；`x86_64` 时装 `amd64`/`all`。Alpine apk 用 `aarch64`/`x86_64`。
- 装完必须 `list`/`info` 或实际运行目标命令验证。

### 6.3 glibc 动态 ELF 与静态 ELF

```sh
motoko compat glibc status
motoko compat glibc selftest
motoko compat glibc run /root/hello

motoko kernel status
motoko kernel test
motoko kernel run /opt/compat/mokernel/hello-static
motoko run /root/hello-static
```

判断：

- 静态 ELF（无 `PT_INTERP`）：`motoko run` / `motoko kernel run`。
- 带 `PT_INTERP` 的动态 ELF：`motoko compat glibc run`，不要用 `motoko run` 硬跑。
- `mmk` 是用户态 ELF 执行器，不是 Linux 内核；它不提供 syscall 虚拟化。

## 7. VM 层：终端页的 `vm`

### 7.1 怎么进、怎么出

在终端页默认提示符下输入：

```text
vm
vm x86_64
```

进入后提示符变成：

```text
motoko-vm #
```

此时输入会写入 QEMU serial，由 guest shell 执行，不再经过 proot。退出：

- 输入 `exit`：终端页拦截并停止 QEMU，回到 `motoko@moagent`。
- 按工具栏 `^C`：同样停止 VM。
- 不要在 guest 里期待 Android 的 `am`、`pm`、`settings`；guest 没有 Android framework。

### 7.2 VM 到底是什么

- QEMU TCG 软件虚拟化，不是 KVM/AVF 硬件加速。
- guest 有独立 Linux 内核、独立 initramfs、独立 `/proc` `/sys` `/dev`。
- rootfs 和 `/data` 通过 `virtio-9p` 共享：rootfs 是 Motoko 现有 rootfs，`/data` 是 App 私有 Motoko `/data`。
- 默认内存 1024 MB、2 vCPU；无网络（`-net none`）；无 Android `/system` 绑定；无 `/sdcard`。
- 首次 `vm` 会从 APK assets 复制约 90 MB QEMU 运行层，耗时取决于设备存储；不要重复点击。
- guest 内没有 pty/job control，交互是串行行模式；不要在里面跑全屏 TUI 或依赖 `Ctrl-Z` 的任务。
- guest 修改会写回共享 rootfs 和 `/data`；退出 VM 后仍在。不要在 proot 与 VM 同时写同一批文件。

### 7.3 AI 的硬边界

`vm` 是 **终端页内建命令**，不是 `motoko` 子命令，也不在 proot 的 `PATH` 里。

- 不能用 `terminal_exec command="vm"` 启动 VM；那会在 proot 里得到 `vm: command not found` 或跑到别的程序。
- AI 不能替用户按终端页的 `vm`。用户要求“启动 VM / 进 VM 看一下”时，明确告诉用户：在终端页输入 `vm` 或 `vm x86_64`，然后由用户把 guest 输出贴回来，或用户在终端里自己执行。
- 不要声称“我已经进入 guest 内核”或“VM 已在真机验证”。当前发布是 arm64 APK，内含 aarch64 与 x86_64 guest 内核和 arm64 QEMU；x86_64 Android 设备没有对应发行 APK。宿主 QEMU 验证过 guest 启动，不等于 Android 设备内 QEMU 进程已验证。
- `vm` 不是 Android 虚拟环境：不能安装/运行 APK，不能跑 GSI，不是 AndVM/gVisor 的复制品。

## 8. 终端页操作

用户看到的终端页由 `MainActivity` 提供，不是 `terminal_exec` 的原始输出。

首次启动会解包约 15 MB rootfs，出现 `moagent: starting rootfs` 时等待 `rootfs mounted`（约 30–60 秒）；不要中途清数据。之后启动直接进入 shell。

- 默认提示符：`motoko@moagent:~$`；`/root` 显示为 `~`，其他路径原样。
- 点击终端区域聚焦输入框；键盘上方有 `^C`、`TAB`、`↑`、`↓`、`←`、`→`、`/`、`|`、`~`、`HOME` 快捷键。
- `↑`/`↓` 翻历史命令；历史会跨启动保留。
- 内建命令只在终端页有效，不会进入 rootfs：`settings`、`agent`/`ai`、`sysinfo`、`about`、`clear`、`exit`、`vm`。
- `^C` 在 proot 命令执行中取消当前命令；在 `motoko-vm #` 中停止 VM。
- `exit` 在默认提示符退出应用；在 VM 提示符停止 guest。
- `clear` 只清终端显示，不清 shell 状态或文件。

不要对用户说“我在终端里按了某个按钮”；AI 没有终端页 UI 控制权。

## 9. 工具选择矩阵

| 用户目标 | 正确工具/入口 | 不要做什么 |
|---|---|---|
| 查看 Motoko 系统、跑 Linux 命令、装包 | `terminal_exec` | 不要用 `shizuku_exec` 代替 |
| 操作 Android `pm`/`am`/`settings`/截图/Android `/data` | `shizuku_exec` | 不要在 Motoko 里找 Android 命令 |
| 读 Motoko rootfs 文本文件 | `read_file /root/...`、`read_file /etc/...` | 不要用 `/data` 前缀读 Motoko 数据 |
| 读/写 Motoko `/data` | `terminal_exec` | 不要用 `read_file /data/...`、`write_file /data/...` |
| 与用户交换文件 | `/sdcard` + `send_file` | 不要把 rootfs 文件直接当附件 |
| 截屏 | `screenshot`（需 Shizuku） | 不要用 Motoko 的 `screencap` 猜 |
| 启动 guest 内核 | 用户自己在终端页 `vm` | AI 不要用 `terminal_exec` 跑 `vm` |
| 运行静态 ELF | `motoko run` / `motoko kernel run` | 不要说是“启动虚拟机” |
| 运行动态 ELF | `motoko compat glibc run` | 不要用 `motoko run` |

## 10. 执行协议

1. **先定层**：Motoko / Android / VM UI / MoKernel。定错层就停，不要硬试。
2. **先确认**：环境不确定时只跑 `motoko info` 或 `motoko doctor` 一条；不要同时截图、查 Shizuku、读目录。
3. **用绝对路径**：`terminal_exec` 的 `cd` 不跨调用；写 `/root/x`、`/data/x`、`/etc/x`。
4. **一条命令一个目的**：需要多步时在同一条命令里 `&&` 串联；不要把十条独立命令拆成十次调用。
5. **读真实输出**：先看 `exit`、stderr、缺失文件，再决定下一步；不要编造成功。
6. **装完就验**：原生包 `motoko pkg list`；deb/apk `compat ... list` 或实际运行；SELinux `motoko selinux status`；`/data` `motoko data status`。
7. **不刷屏**：大目录用 `ls` 定向、`find -maxdepth`、`grep`；不要反复 `find /`。
8. **不空转**：连续两轮得到相同目录/相同输出，停止搜索；报告缺什么，或执行下一条真实操作。
9. **超时就拆**：`exit 124` 说明 180 秒超时；把命令拆小、加 `timeout 30`、避免交互输入。
10. **结束要总结**：做了什么、真实结果、剩余风险；不要用“应该”“大概”“已修复”代替证据。

## 11. 常见故障

| 现象 | 判断 | 处理 |
|---|---|---|
| `uid=2000(shell)` / Toybox | 当前是 Android 宿主 | 改用 `terminal_exec`；不要在宿主编译 Motoko 包 |
| `Permission denied` 访问 `/data/data/...` | Android App 私有路径 | 用 Motoko `/data`；或 Shizuku 仅用于 Android 系统路径 |
| `motoko: command not found` | 不在 Motoko rootfs，或 PATH 异常 | `command -v motoko`；回终端页重开；不要手写替代脚本 |
| `proot: ...` / rootfs 未就绪 | 首次解包未完成 | 回终端页等 `rootfs mounted`；不要重复清数据 |
| `PT_INTERP` / `no such file or directory` 跑 ELF | 动态 ELF 缺 loader | `motoko compat glibc run <file>` |
| `exit 124` | `terminal_exec` 180 秒超时 | 拆命令；避免交互式程序；加 `timeout` |
| `read_file /data/...` 读不到 | 工具把 `/data` 当 Android | 用 `terminal_exec cat /data/...` |
| `vm: command not found` | 在 proot shell 里输入了 `vm` | 回默认提示符再输入；AI 不要用工具启动 |
| `vm: 缺少 qemu-system-*` | 当前 APK 没打包对应 QEMU | 停止，报告 APK/ABI 不匹配；不要伪造启动 |
| `cannot set terminal process group` / `no job control` | VM serial 无 pty | 用非交互命令；不要跑全屏 TUI |
| `Shizuku 未授权` | Android 工具不可用 | 提示用户去设置·权限中心授权；不要假装 root |
| `motoko linux status` 写“非虚拟机” | 该命令只描述 proot 基础层 | 不要否认终端页 `vm`；用 `vm` 入口说明 |
| `sestatus` 显示 Enforcing 但文件仍可写 | SELinux 是用户空间策略面 | 说明不接管内核 LSM；不要承诺强制拦截 |

## 12. 禁止事项

- 不要把 `terminal_exec` 说成 SSH、虚拟机、Android shell 或“我已经在 guest 内核里”。
- 不要把 proot 说成完整内核虚拟化；proot 不做 syscall 虚拟化，不隔离 PID/net/mount。
- 不要把 `mmk` 叫 Linux 内核或 VM。
- 不要把 Motoko SELinux 说成 Android 内核 SELinux，或声称能强制拦截文件访问。
- 不要把 `/data` 说成 Android 系统 `/data`；也不要用 `read_file`/`write_file` 直接操作 Motoko `/data`。
- 不要把 `.deb`/`.apk` 兼容安装说成“Motoko 原生包”。
- 不要在没有真实输出时声称“已安装、已修复、已启动、已验证”。
- 不要用固定轮数截断长任务；任务完成、确认无法继续、用户停止时才结束。

## 13. 任务预算与收尾

工具调用不是“越多越完整”。截图里最典型的坏模式是：`echo alive`、`ps`、`ls`、`find` 反复换参数，最后被旧的 80 步上限截断，用户仍没拿到结论。旧上限已经移除，但“无上限”不等于“可以刷命令”；必须反过来做：

- **先产出，再补充**：能用一个命令拿到的事实，不要拆成五个命令验证。
- **每次调用必须有新证据**：新文件、新状态、新错误、新输出；`echo`、重复 `ps`、重复 `ls` 不算证据。
- **默认预算**：状态查询 2 次；普通任务 8 次；安装/构建 12 次。到预算还没有结果，直接总结“已确认什么、卡在哪、需要用户做什么”；有真实新证据才继续。
- **总结/解释类请求不调工具**：用户要“总结、汇总、结论、架构解释、怎么看”，优先用已有输出回答；最多补 1 条只读确认命令。
- **FAILED 徽标不等于命令失败**：先读正文里的 `exit N`、stderr 和实际输出；工具卡可能因超时、空输出或 UI 状态显示 `FAILED`。不要因为一次 `echo` 显示 FAILED 就重试三次。
- **不要在 proot 里做架构考古**：`msh` 是 bash 入口（`/bin/sh -> /usr/bin/msh`），不是自研 parser；libc/shell 来源以 `motoko info`、`readlink -f /bin/sh`、`ldd --version` 的实测为准，不要从旧截图推断“musl 1.2.5”或“自定义 shell”。
- **不要用 `/system/bin` 是否可见来判断架构**：Android 系统命令走 `shizuku_exec`；Motoko 内看不到或不能调 Android API 是正常边界，不是新发现。
- **收尾模板**：三句话内给出“完成/未完成、证据、下一步”；不要用“应该、大概、可能”冒充结果。

查命令只用一个入口，不要逐个试：

```sh
motoko help all
```

终端页内建（不是 shell 命令）：`vm`、`vm x86_64`、`exit`、`clear`、`settings`、`agent`。

