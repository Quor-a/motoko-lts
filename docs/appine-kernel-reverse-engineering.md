# Appine 内核逆向分析：用户态 Linux ABI，而不是虚拟机

> 分析对象：`mthli/appine`，commit `095afd47195c6bd0a39473e7b3b29a2aca471e72`，AGPL-3.0-or-later。
> 本文只记录架构、接口边界和工程取舍，不复制其源码、模块名或结构体。Motoko 的实现必须独立命名、独立组织、独立测试。

## 1. 结论先行

Appine 的“内核”不是一个 guest Linux kernel，也不是 QEMU system emulation。它是一个跑在 Android 应用进程里的**用户态 Linux 系统调用实现**：

- guest 的 ARM64 机器码由同架构的 CPU engine 执行；engine 用同 ISA 的 DBT 加解释器兜底。
- guest 的 `svc` / syscall 不进入 Android 内核的对应语义，而是回到 Appine 的 kernel 层。
- kernel 层用宿主内存、宿主文件、宿主 socket、宿主线程实现 Linux 6.1 的用户态 ABI。
- rootfs 是 Appine 自己的 inode store，不是把 Android 目录直接 bind 给 guest。
- 终端是进程内 PTY，不是 Android 的 `/dev/pts` 透传。

因此它不需要 QEMU，也没有 guest `/proc`、guest 内核页表或 guest 调度器之外的第二套 Linux 内核。代价是：CPU、内存管理、进程、信号、VFS、网络、TTY 都要自己实现或模拟。

这正好解释了为什么 `core/kernel` 有约 8.3 万行 Rust，而 `core/engine` 还要单独实现 DBT、软 MMU 和代码缓存。

## 2. 代码地图与职责切分

从仓库的模块注册表可以还原出四层：

1. **Engine**
   - Tier 0 解释器：处理未翻译指令、CPU 状态、异常、部分原子与 SIMD。
   - Tier 1 DBT：把 ARM64 翻译成 ARM64，使用软 TLB、分组校验、块链和代码缓存。
   - 软 MMU：guest 页表、TLB 填充/失效、代码页 W^X 双映射。
   - 边界：任何 guest 内存访问都必须经过页表/宿主 fault guard，不能把 guest 指针直接当宿主指针。

2. **Kernel**
   - `process` / `task` / `kernel`：进程、线程、BKL、等待、系统调用分发、fast path。
   - `exec` / `loader`：ELF 校验、段映射、初始栈、auxv、`execve`/`execveat`。
   - `mm` / `cow` / `hostmem` / `mmu` / `oom`：VMA、匿名/文件映射、fork COW、宿主后备、内存上限与 OOM。
   - `vfs` / `store` / `overlay` / `mount`：inode store、路径解析、挂载、只读/可写 overlay、`/proc`、`/sys`、`/dev`。
   - `fd` / `fileio` / `pipe` / `locks` / `xattr`：fd table、open file description、读写、管道、锁、扩展属性。
   - `signal` / `futex` / `ptrace` / `seccomp`：信号、futex、跟踪、seccomp。
   - `tty` / `terminal`：进程内 PTY、line discipline、termios、前台进程组、控制终端。
   - `net` / `netns` / `unix` / `netlink` / `nft`：宿主 socket 透传、UNIX socket、netlink、netns 模拟与 nftables。
   - `ipc` / `poll` / `aio` / `loop` / `fuse` / `cgroup`：System V IPC、epoll/eventfd/timerfd、AIO、loop、FUSE、cgroup v2。
   - `bug` / `watchdog`：panic containment、BKL holder 采样、stall 报告。

3. **HAL**
   - 把宿主差异（Android bionic / Linux glibc）收拢为原始 errno、内存映射、文件、poll、线程、时钟、socket、路由、DNS、终端。
   - kernel 不直接依赖 Android API；Android 和 CLI 共用同一套 kernel。

4. **Android**
   - 前台 Service 持有 `Machine`，管理 tab session、通知、唤醒锁、内存 trim、2 秒事件轮询、进程被杀后的恢复。
   - JNI 层只暴露 handle 表和少量控制接口；终端渲染用 Ghostty 的 libghostty-vt。
   - DocumentsProvider 只导出受限的文件浏览/读写，不是命令执行入口。

## 3. 启动与生命周期

Appine 的启动不是“boot guest kernel”。它的链路是：

```text
Android Service / appine-run
        -> Machine::start
        -> Kernel + Shared（BKL、进程表、fd、VFS、timer）
        -> 创建 PID 1
        -> loader 映射 /init 的 ELF
        -> 构造初始栈与 auxv
        -> engine 进入 guest 入口
        -> PID 1 按 inittab 启动/停止服务
```

关键点：

- `Machine` 是宿主侧的生命周期所有者；`Kernel` 是 guest ABI 的共享状态。
- PID 1 是用户态进程，不是 Android `init`；它读 inittab，处理 power request 和 shutdown。
- 宿主可以启动一个程序（`spawn`）并创建 console；Android tab 和 CLI 都走这条路径。
- 退出/重启/关闭有超时和 kill-all；不能假设 guest 会自己体面退出。
- 内核日志、kill report、boot failure 都通过宿主通知/诊断通道暴露。

## 4. 执行模型：engine 与 kernel 的边界

Appine 的核心边界是：

```text
guest 指令 -> engine 解码/翻译 -> 访存走软 MMU
guest svc   -> engine 捕获 -> kernel syscall 分发
kernel 返回 -> engine 恢复 guest 寄存器/PC
```

设计要点：

- **同架构 DBT**：ARM64 guest 翻译成 ARM64 host 代码，不是跨架构。
- **解释器兜底**：DBT 未覆盖的指令走 Tier 0，保证正确性优先。
- **软 TLB**：guest 页表项由 kernel 的 `Mm` 填充；engine 只做地址翻译和 fault。
- **W^X**：翻译代码页和可写数据页分离，代码缓存不可写，写过的代码页要失效对应翻译。
- **BKL**：kernel 层一把大内核锁，fast path（如 futex）可以不走 BKL；BKL 释放期间禁止借用内核对象。
- **每 guest 线程一个宿主线程**：阻塞 syscall 可以阻塞宿主线程；kernel 负责唤醒和调度语义。

这不是“把 proot 换个名字”。proot 只是路径/uid 映射，guest 仍执行 Android 内核 syscall；Appine 是真正把 syscall 语义搬进进程内。

## 5. 内存模型

Appine 的内存层可以拆成四件事：

1. **地址空间与 VMA**
   - 每个进程有独立 `Mm`；VMA 记录范围、权限、类型（匿名、文件、栈、vDSO、GPU、FUSE 等）。
   - `brk`、栈增长、`mmap`/`munmap`/`mprotect`/`mremap` 都修改 VMA，不直接改宿主页表。

2. **软 MMU**
   - guest 页表由 kernel 填充；engine 在 guest 访存时查 TLB，miss 时走 fault。
   - 页表项和 TLB 的一致性由 `map_pages`、`fault_in`、`shootdown`、`quiesce` 维护。
   - 代码页变更要记录到 code-change log，并让对应 DBT 代码组失效。

3. **宿主后备**
   - 匿名页、文件页、保留区、共享内存、GPU 映射各有宿主 region。
   - 文件映射的只读页可以跨进程共享；写时复制/写时私有要分离。
   - 16 KB 对齐、预映射 fork 池、延迟 unmap、回收与 commit 统计都在这一层。

4. **COW 与 OOM**
   - fork 不是复制整份内存；按 VMA carve，页粒度 lending，写时再 materialize。
   - 全应用匿名内存有总上限；超过时由 guest OOM killer 选一个进程 SIGKILL，而不是让 Android LMK 杀整包。
   - `memory.max` / `memory.current` 也对 guest cgroup 可见。

这套设计的难点不在“能 mmap”，而在：fork COW、文件映射回写、代码页失效、TLB shootdown、OOM 统计和进程退出时的页回收。Motoko 现在只做了最小匿名映射和 `pread` 快照，离这里还很远。

## 6. 系统调用 ABI

kernel 层按 Linux 6.1 的用户态 ABI 实现 syscall，不把宿主 syscall 原样放给 guest：

- syscall 号、参数、errno、结构体布局按 guest 架构解释。
- guest 指针一律走 `UserSlice`/copy-in/copy-out，不能直接解引用。
- 未实现 syscall 返回 `ENOSYS`，而不是崩溃；有 stub 计数和策略。
- `execve` 是特殊路径：校验 ELF、拒绝 ETXTBSY、处理 `#!`、set-id/file capabilities、构建新栈和 auxv、切换 `exe_file`。
- 信号、futex、ptrace、seccomp 都在 kernel 层模拟；不是宿主信号的简单转发。
- fast path 只覆盖高频、无阻塞的调用；慢路径仍走 BKL 和通用分发。

## 7. VFS 与 rootfs

Appine 的 rootfs 不是 Android 目录树，而是一个**inode store**：

- 元数据和对象由 SQLite/对象目录组织；宿主机上只出现 `objects/<number>` 这类路径。
- guest 路径解析、symlink、hardlink、mount、overlay 都在 VFS 层完成；宿主路径不由 guest 输入拼接。
- 这是它威胁模型里的硬不变量：恶意 tar/symlink 不能构造宿主路径逃逸。
- 只读 lower + 可写 upper 的 overlay 用于系统镜像和用户修改分离。
- `/proc`、`/sys`、`/dev`、`/dev/pts`、cgroup2、mqueue 是合成文件系统，不是 Android 的真实视图。
- inotify、FUSE、loop、xattr、POSIX ACL 都在 VFS 节点上实现。

这点对 Motoko 很关键：如果继续用“guest 路径 + 宿主 realpath”做路径门禁，能防住一部分逃逸，但不是 Appine 那种结构上不可达。Motoko 的 M2 应该把 rootfs 抽象成对象存储/节点表，宿主只暴露对象句柄。

## 8. TTY 与终端

- 进程内 PTY pair：master/slave、line discipline、termios/termios2、packet mode、job control。
- 控制终端、前台进程组、后台读写的 `SIGTTIN`/`SIGTTOU`、`TIOCSPGRP` 等按 Linux 语义实现。
- Android 每个 tab 是一个宿主 console；kernel 的 console 和 tab 是独立的。
- Ghostty 的 libghostty-vt 负责 VT 解析/渲染，不负责进程和 PTY 语义。
- 这与 Motoko 现在的“每条命令起一次 proot、没有常驻 shell”是根本差异。

## 9. 网络

- TCP/UDP 主要通过宿主 socket 透传；kernel 模拟阻塞、选项、低端口映射、入站转发。
- UNIX socket 在进程内实现，支持 `SCM_RIGHTS`/`SCM_CREDENTIALS`。
- netlink、rtnetlink、nftables 是模拟控制面；netns 不是内核 netns，而是虚拟设备/路由/端口映射。
- 这样 `apk`、`git` 能工作，但 guest 看到的网络命名空间和防火墙语义是用户态近似。

## 10. 故障与安全边界

- **不是安全沙箱**：不同 guest uid 之间、guest 与宿主 app 之间没有硬件隔离。
- 硬不变量是“guest 只能通过自己的页表访存”“kernel 不把 guest 指针当宿主指针”“宿主路径不由 guest 拼接”。
- kernel/engine panic 只结束当前 guest 进程，并生成报告；BKL watchdog 检测长时间持锁。
- JIT 代码页 W^X。
- Android 只导出 launcher 和 DocumentsProvider；没有任意命令 intent。
- 低端口监听会通知用户。

这给 Motoko 的启示：不要宣称“安全虚拟机”；定位应是“用户态 Linux 兼容层 + 尽量结构化的边界”。

## 11. 性能与工程代价

- 同架构 DBT 比跨架构 QEMU TCG 快，但仍要处理代码缓存、TLB、块链、失效。
- 每 guest 线程一个宿主线程，阻塞 syscall 简单，但线程数、调度和信号会复杂。
- BKL 简化正确性，牺牲多核扩展；fast path 是必要的。
- SQLite inode store 提供事务和结构安全，但每次文件操作有额外开销；需要缓存和批量提交。
- 8 万行 kernel 不是“多写”，而是 Linux ABI 的覆盖面：进程、信号、VFS、网络、TTY、IPC、cgroup、FUSE、ptrace 每一项都能独立成模块。

## 12. Motoko 自己的内核路线

目标：**不依赖 QEMU，也不把 proot 当内核**。分阶段，不复制 Appine。

### M0：syscall gate（本轮已落地原型）

- 同架构 guest ELF 由宿主 CPU 直接执行，ptrace 捕获 syscall。
- kernel 在父进程实现 `openat`/`open`/`read`/`write`/`close`/`fstat`/`getcwd`/`chdir`。
- guest 路径先归一化，再映射到私有 root；`realpath` 校验，拒绝 root 外目标。
- 合成 guest fd 表，guest fd 不直接等于宿主 fd。
- 未处理 syscall 暂时透传；明确不是安全边界。
- 验收：静态 `cat /hello.txt` 输出；`/outside/passwd`、`/../etc/passwd` 被拒绝。
- 位置：`kernel/mkernel/`。

### M1：独立 CPU engine + kernel 分层（本轮已落地 x86_64 版）

- `native/mini.c` 现在只保留 x86_64 解释器、寄存器/guest 内存映射、ELF 加载和 `step`。
- `kernel/mk/kernel.c` 接管 syscall 入口、fd 表、guest 路径、rootfs 门禁和文件/内存 syscall 语义；`native/mini.h` 定义两者共享的 `cpu` 状态和 guest 访存原语。
- guest `syscall` 直接调用 `mk_syscall(c)`，不经过 ptrace，不使用 QEMU；这是与 M0 的本质区别。
- 当前接口仍是 `cpu *`，不是干净的 `SyscallFrame`；下一步才把 kernel 收缩到 frame + copy-in/copy-out。
- 先支持 x86_64，再把同一 ABI 复用到 AArch64 engine；AArch64 目前仍是独立的 `a64mini.c`。

### M2：inode store / VFS

- rootfs 改为对象存储 + 节点表；宿主只看到对象目录，guest 路径不参与宿主路径拼接。
- 支持 regular/dir/symlink、open file description、`getdents64`、`statx`、rename/unlink/mkdir。
- overlay lower/upper；`/proc`、`/sys`、`/dev` 先做最小合成节点。

### M3：进程、信号、TTY

- 进程/线程表、wait、exit、信号队列、futex、epoll 最小集。
- 进程内 PTY + line discipline + 前台进程组；一个常驻 shell，不再每条命令起一次 proot。
- `fork`/COW 先用“复制 VMA + 页快照”实现，再升级页粒度 COW。

### M4：Android 集成

- JNI 只暴露 handle 和 start/stop/console 接口；kernel 不直接调用 Android API。
- rootfs 首次导入、SELinux/UID 边界、前台 Service、通知、日志。
- 真机验收：arm64 APK 内跑静态 ELF、`cat`、`ls`、常驻 shell；再跑动态链接和包管理。

### 验收原则

- 构建机通过只能写“构建机通过”；Android 真机通过必须来自设备日志。
- 不使用 QEMU 作为运行时；QEMU 只保留为对照测试，不是产品路径。
- 不复制 Appine 的 AGPL 源码、模块名、结构体；架构参考可以，代码必须独立实现。
- 每阶段都要有拒绝测试：root 外路径、symlink 逃逸、fd 越界、未实现 syscall。

## 13. M0 / M1 当前实现与测试

### M0：ptrace syscall gate（诊断，不是产品路径）

`kernel/mkernel/mkernel.c` 是本轮新增的原型：

- 父进程 `fork`，子进程 `PTRACE_TRACEME` 后 `execv` 静态 ELF。
- `PTRACE_O_TRACESYSGOOD` + `PTRACE_SYSCALL`，entry 时读寄存器；处理的 syscall 把 `orig_rax` 改为 `-1`，exit 时写回结果。
- guest 内存用 `PTRACE_PEEKDATA`/`POKEDATA` 读写，不假设 `process_vm_readv` 可用（本机内核返回 ENOSYS）。
- 路径：guest 绝对路径/相对路径 -> 词法折叠 -> 私有 root -> `realpath` -> 前缀校验；`O_CREAT` 不存在时校验父目录。
- fd：宿主 fd 存在 kernel 表里，guest 拿到 `100+` 的合成 fd；`read/write/close/fstat` 按合成 fd 找宿主 fd。
- 目前明确未做：`mmap` 文件映射、COW、信号、线程、TTY、网络、动态链接、完整 stat 布局、AArch64 寄存器。

构建与 smoke：

```sh
make -C kernel/mkernel
sh kernel/mkernel/tests/smoke.sh
```

预期：

```text
hello from guest rootfs
outside denied: 3
dotdot denied: 3
```

### M1：进程内 engine + kernel（产品候选）

`native/mini.c` 与 `kernel/mk/kernel.c` 分成两个编译单元：

- engine 执行 guest 指令；`syscall` 进入 `mk_syscall(cpu *)`。
- kernel 提供 fd 表、guest 路径归一化、root 前缀 + `realpath` 门禁，以及
  `openat/open/read/write/writev/close/lseek/fstat/stat/lstat/statx/getdents64/
  getcwd/chdir/fchdir/readlink/mkdir/rmdir/unlink/rename/symlink/link/access/
  mmap/brk/futex/...`。
- guest fd 是 3..15 的合成 fd，宿主 fd 留在 kernel 表里。
- 没有 ptrace、没有 QEMU、没有 guest `execve`；guest 的 syscall 不会直接落到宿主。

构建机回归：

```sh
make -C native mini
MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./native/mini native/tests/cat.elf /hello.txt
MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./native/mini native/tests/ls.elf /
MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./native/mini native/tests/symlink.elf
```

`cat`、`ls`、`cwdread`、`symlink`、`openat2`、`statx`、`mmapfile`、`sharedmap`、
`mremap`、`statfs`、`pipe`、`fsops` 均退出 0；`/outside -> /etc` 被拒绝。

边界：rootfs 仍是宿主目录 + 前缀校验，不是对象存储；没有进程/信号/PTY/COW；
不是安全沙箱。M1 只证明“进程内 syscall 内核”这条路能走通，不证明 Appine 级覆盖。
