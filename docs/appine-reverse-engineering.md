# Appine 1.2.0-4 逆向与架构拆解

> 对象：`mthli/appine` 公开源码 + Release APK `appine-v1.2.0-4.apk`
> APK SHA-256：`117ea7d4b021151eb2227f9c8643fb0fbb8b1a8c41f8936287c19428026a582d`
> 源码提交：`095afd47195c6bd0a39473e7b3b29a2aca471e72`（2026-11-30）
> 本文只记录架构、边界和可复用的设计思想，不复制 Appine 代码。Appine 是 AGPL-3.0-or-later。

## 1. APK 实测

`aapt2 dump badging`：

```text
package                  io.github.mthli.appine
versionCode              4
versionName              1.2.0
minSdk                   30 (Android 11)
targetSdk                37
native ABI               arm64-v8a
classes.dex              1,315,632 B
libappine.so             10,271,560 B，stripped ELF aarch64
assets/rootfs.tgz        4,029,999 B
```

权限只有网络、前台服务、通知、WakeLock、忽略电池优化、生物识别和动态接收器，没有 `INTERNET` 之外的系统级特权，也没有请求 root。

`libappine.so` 导出 **95 个 JNI 符号**，其中 `Native_*` 约 44 个，其余是 `VtNative_*`（终端 VT）和 `GpuService`。关键 JNI：

```text
Native.init / importRootfs / syncRootfs / start / boot / stop
Native.spawn / openConsole / closeConsole / read / write / resize / waitFor
Native.processes / portMappings / setRoutes / takeListens / takeKills
Native.readFile / writeFile / browse* / withStore
VtNative.create / restore / print / pump / resize / key / paste / frame / image
```

反编译 `classes.dex` 能确认 Kotlin 外壳的顶层类名，源码中对应：

```text
MainApplication, MainActivity, TerminalService, Rootfs, Native, ConsolePty
VtSession, VtView, VtNative, VtRenderer, VtScreen, VtKeys
Documents / DiagnosticProvider / GpuService / SettingsActivity
```

APK 里的 `assets/` 不是简单脚本集合，而是一个完整发行层：

```text
assets/rootfs.tgz                  Alpine minirootfs
assets/bash/*.apk                  bash + readline + ncurses + terminfo
assets/bubblewrap/*.apk            bwrap + libcap
assets/doas.apk
assets/login.sh / bashrc.sh / ashrc.sh
assets/install-openrc.sh
assets/appine-open-gpu.sh / appine-open-url
```

这说明 Appine 把“首次启动即可用的 Alpine”作为 APK 资产，Debian 则是设置里按需下载并校验 sha256 的 rootfs；两者都不是把宿主机发行版直接 bind 进来。

## 2. 一句话架构

Appine 是 **单进程、无 root、同 ISA 的 Linux 用户态运行时**：

```text
Android app process
├─ Kotlin shell
│  ├─ MainActivity / TerminalService / DocumentsProvider / Settings
│  └─ libghostty-vt + Appine 自己的 VT view
├─ Rust kernel layer (appine-kernel)
│  ├─ syscall dispatch / task / signal / cred / IPC
│  ├─ software MMU + VMA + COW
│  ├─ VFS + SQLite inode store + procfs/sysfs/devpts
│  ├─ tty/pty + line discipline
│  └─ sockets: host passthrough + AF_UNIX + netlink + DNS stub
├─ C engine (appine-engine)
│  ├─ Tier 0：aarch64 解释器
│  ├─ Tier 1：同 ISA DBT，128MB W^X code cache
│  └─ soft-MMU fast path / software TLB
└─ HAL：Android bionic / Linux glibc（开发宿主）
```

它和 proot 的根本区别：

| 维度 | Motoko 当前 proot | Appine |
|---|---|---|
| 内核 | 共享 Android 内核，proot 改路径/uid | 自己实现 Linux 用户态 ABI |
| 进程 | 每个命令一个新 proot 进程 | guest 线程映射到 host 线程，软件 fork/clone |
| 内存 | 宿主 mmap 直接映射 | soft-MMU：VMA + 软件页表 + COW |
| 文件系统 | Android 文件系统 bind | SQLite inode store + 自有 VFS |
| 执行 | 直接 exec ELF（受 Android W^X 限制） | 解释/翻译 guest aarch64 指令，不 exec |
| root | proot `-0` 假 root | guest uid 0 是软件 cred，仍不是 Android 内核 root |
| 隔离 | 进程级 | 单进程内的软件进程/命名空间 |

Appine 明确说明它不模拟 ARM 硬件页表，只做 **soft-MMU**：guest 虚拟地址到 host 指针的软件页表，2MiB 大页、按需 fault、COW、代码失效日志和 TLB shootdown。它不是 QEMU，不换内核，也不依赖 KVM。

## 3. 启动链路

### 3.1 Android 侧

1. `MainApplication` 加载 `libappine.so`，`Native.init(BuildConfig.DEBUG)`。
2. `TerminalService` 是前台服务；`Rootfs.store()` 指向 `filesDir/rootfs`。
3. 首次启动：
   - `Rootfs.importing()` 决定 Alpine/Debian；
   - `Rootfs.prepareStart()` 准备浏览器配置、OpenRC、镜像源；
   - `Native.importRootfs(store, tarball)` 把 tar.gz 导入 SQLite inode store；
   - `Native.start(store, tier, gpu)` 创建 `Machine`；
   - `Native.boot(machine)` 读 `/etc/inittab` 跑 sysinit/boot；
   - 每个终端 tab：`Native.openConsole(rows, cols)` + `Native.spawn(..., Stdio::Console)` 启动 `login.sh`。
4. 后续启动直接打开已有 store，`Rootfs.ensureOpenRc()` 做一次 OpenRC 兼容层安装。
5. `DocumentsProvider` 通过 `browse*` / `withStore` 直接读写同一个 store，不经过 guest。

### 3.2 Guest 侧

- `Machine::start` 打开 `Vfs`，创建 pid 1 的内置 init；`Machine::boot` 按 `/etc/inittab` 跑命令。
- `Machine::spawn` 从 store 读 ELF，构建 `ThreadGroup`，分配 guest 地址空间，创建 host 线程。
- 每个 guest 线程有自己的 `Task`、`Cpu`、`Dbt`；内核层用一把 BKL 保护共享对象，guest 执行时释放 BKL。
- `Terminal` 是进程内 PTY；`open_console` 创建 master/slave，guest 的 `/dev/pts/N` 指向它，tab 直接读写 master。
- 网络不是独立 netns：host socket 透传 + 软件 AF_UNIX/netlink/DNS stub；低端口映射到 10000+。

## 4. Kernel 层的关键设计

### 4.1 任务与锁

- `ThreadGroup` = guest 进程，`Task` = guest 线程；每个 guest 线程一个 host 线程。
- 一把大内核锁（BKL）；syscall 持有，运行 guest 代码释放，等待时释放。
- `TaskSync` 是 cache-line 对齐的跨线程句柄：`in_guest`、`Kicker`、`KernelEntry`；用于无锁 kick/退出。
- 等待统一走 host `poll()`：每线程 eventfd + 关注的 host fd；按 channel/object 精确唤醒，避免 pipe/文件操作唤醒所有线程。
- `fork/clone` 是软件复制 `TaskState`，不是 host fork；`execve` 在同一个 host 线程内换 ELF 和地址空间。

### 4.2 内存

- `Mm` 持有 VMA 表和软件页表；`Mmu` 是 4 级 radix tree，48-bit guest VA，2MiB 大页。
- 页表项存 host 指针 + 保护位；没有 guest 物理地址层，也没有 ARM 硬件 descriptor。
- 按需 fault：先建 VMA，再 `fault_in` 映射 host 页；文件页可 `prefill_file_ptes`。
- COW：fork 后页表共享，写 fault 时复制；`move_entries` 支持整段迁移。
- 代码失效：guest `ic ivau` 产生 `InvalidateCode` exit，内核记录 `CodeLog`，DBT 按 generation 失效翻译块。
- 多线程一致性：`CodeGroup` 让多个进程共享翻译块；`shootdown` 刷 TLB；`membarrier` 暴露给 guest。

### 4.3 文件系统

- 不是 overlay，也不是 bind：`Store` 是 SQLite 数据库，保存整个 namespace 和元数据；每个普通文件对应一个 host 文件。
- 支持 hardlink、symlink、xattr、tmpfs 树、memfd、FICLONE/reflink、copy_file_range、原子 rename、延迟提交、掉电顺序。
- `Vfs` 在其上做路径解析、dentry/inode、mount、devpts/procfs/sysfs；`DocumentsProvider` 通过 `browse*` 直接访问 store。
- 这样绕开 Android 共享存储的大小写不敏感、无权限位、不能建 symlink/hardlink 的限制。

### 4.4 网络

- host socket 透传；guest 看到的 `AF_INET` 连接到 host socket。
- `AF_UNIX`、netlink（route/link）、部分 `NFT` 在用户态实现；`RTM_GETLINK` 不直接依赖 Android 的 `NETLINK_ROUTE`。
- ICMP 通过 ping socket；没有 `CAP_NET_RAW`。
- DNS stub 走 `android_res_nsend`（API 29+），不是直接读 `/etc/resolv.conf`。
- 低端口默认映射到 10000 以上，因为 Android 应用不能 bind 低端口。

## 5. Engine 层的关键设计

- **Tier 0**：手写 aarch64 解释器，逐条指令；作为 Tier 1 的语义参考，也负责冷代码、单步、硬件断点、未翻译指令。
- **Tier 1**：同 ISA DBT，把 guest aarch64 基本块翻译成 host aarch64；128MB W^X code cache，直接链接、跳转缓存、影子返回栈。
- **soft-MMU fast path**：Tier 1 内联 4KiB TLB 检查和 2MiB STLB；失败回 Tier 0 精确异常。
- **native stubs**：SIMD/FP、CRC32、LSE 原子指令用 host 指令执行；stub cache 是全局 2MiB 代码区。
- **fault guard**：host SIGSEGV/SIGBUS/SIGILL 转成 `HOST_FAULT` exit，只杀当前 guest 进程，不拖垮 app。
- **CPU 特性**：guest 特性 = host 特性 ∩ Tier 0 实现 ∩ 白名单；不是简单透传 `HWCAP`。
- **ELF 加载**：自己读 ELF，映射 PT_LOAD，建 stack/auxv/vDSO；不调用 host `execve`。
- **W^X**：翻译代码放 W^X 双映射或 RWX 区；不依赖 Android 的 exec 权限。

## 6. Android 终端层

- `TerminalService` 持有一个 `Machine` 句柄和多个 `ConsolePty`；每个 tab 一个 console + login shell。
- `VtSession` 通过 `VtNative` 驱动 libghostty-vt 的屏幕模型；`VtView`/`VtRenderer` 负责绘制、手势、选择、图片协议。
- `ConsolePty` 的环境固定：`HOME=/root`、`PATH`、`TERM=xterm-256color`、`LANG=C.UTF-8`、`BROWSER=/usr/local/bin/xdg-open`、`NMAP_UNPRIVILEGED=1`。
- `login.sh` 以 root 运行，决定登录账号；普通用户首次登录时加入 admin 组并安装 doas/sudo。
- 文件导入/导出走 SAF + `DocumentsProvider`；不是把 `/sdcard` 直接 bind 给 guest。

## 7. 许可证与“不能抄”的边界

- Appine 是 **AGPL-3.0-or-later**；直接复制其 Rust/C/Kotlin 代码会传染整个 Motoko 项目。
- 可以复用的是**思想**：单进程用户态内核、soft-MMU、同 ISA DBT、SQLite inode store、PTY 终端、W^X code cache。
- 不能复用的是**具体实现**：代码、结构体布局、翻译模板、SQLite schema、Kotlin UI、Ghostty 集成代码。
- 如果未来要参考其源码，必须 clean-room：先写规格，再让未读过 Appine 代码的人实现；或者接受 AGPL 并开源 Motoko 全部对应源码。
- Motoko 当前是 Java + proot + QEMU，和 Appine 的许可证边界不同；不要直接把 Appine 的 `.so` 或 smali 塞进 Motoko APK。

## 8. 对 Motoko 的意义

Appine 证明了三件事：

1. Android 11+ 单进程内可以跑完整 Alpine，不需要 root、Termux 或 QEMU。
2. 不 exec guest ELF 也能跑 gcc/python/node/JVM，关键是解释器 + DBT + 用户态 syscall。
3. 真正的“用户空间内 root”不是 proot 的 `-0`，而是 guest cred 由软件内核管理；Android 内核权限仍然没有。

Motoko 现在的 proot 层能快速交付，但永远受制于：

- Android W^X：动态 ELF 不能直接 exec；
- 共享内核：不能 mount/insmod/改内核；
- proot 路径改写：`/proc`、`/dev`、`/sys` 不完整；
- 单命令进程：没有 guest fork/thread/PTY 状态。

要跨到 Appine 级别，必须自研四层，不能靠 QEMU 冒充：

```text
M1  ELF loader + aarch64 Tier 0 interpreter + write/exit/mmap syscall
M2  soft-MMU + VMA + COW + fork/clone + signal
M3  SQLite inode store + VFS + PTY + login shell
M4  Tier 1 DBT + W^X code cache + code invalidation
M5  Android service + VT UI + SAF/DocumentsProvider
```

这是一条多季度工程，不是一次 APK 更新能完成的。当前 5.5.0 只完成产品层：会话、记忆、压缩、终端会话、`/workspace`、`rish`；没有把 Motoko 变成 Appine 级运行时，也不会把“编译通过”说成“真机验证”。
