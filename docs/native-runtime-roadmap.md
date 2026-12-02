# Motoko 原生用户态运行时路线

> 参考对象：`mthli/appine` 公开源码，提交 `095afd47195c6bd0a39473e7b3b29a2aca471e72`。
> Appine 使用 AGPL-3.0-or-later；这里只记录架构判断和 Motoko 自己的实现路线，不复制其代码、数据结构或文件名。
> 当前产品仍以 proot 为可用路径；原生运行时在 `kernel/` 下并行孵化，未通过验收前不替换 APK 的启动链路。

## 1. Appine 真正做了什么

Appine 不是“更快的 proot”，也不是 QEMU。它把 Linux 用户态放在 Android 应用进程内：

- **单进程**：所有 guest 进程共享一个 Android 进程，避开 phantom process killer。
- **同 ISA 执行**：ARM64 guest 由 ARM64 解释器 + 同 ISA DBT 执行，不 exec guest ELF，绕开 Android 的 W^X 和 Play 的“下载可执行代码”限制。
- **用户态内核**：syscall、进程/线程、信号、凭据、VFS、PTY、socket 都由 Rust 层实现；guest 的 `svc` 不直接落到 Android 内核。
- **soft-MMU**：VMA、页表、COW、TLB 都是软件结构，guest 虚拟地址不等于宿主地址。
- **终端**：libghostty-vt 只负责 VT 解析和渲染，PTY/line discipline 在用户态内核里。

Motoko 已有的 `mmk` 只完成了其中第一步：解析 ELF、`mmap` 映像、重定位、构造初始栈，然后 `jmp` 到 entry。**guest 的 syscall 仍然直接打到 Android 内核**，所以它不是用户态内核，不能做路径/uid 隔离，也不能解决 W^X 或 Play 限制。这个边界必须继续写清楚，不能因为“能跑 hello”就叫它 Appine 级运行时。

## 2. 现有基线

已确认可用：

- `mmk` 跑静态 `ET_EXEC` 和 static-pie `ET_DYN`；带 `PT_INTERP` 的 ELF 明确拒绝。
- x86_64 宿主和 aarch64 qemu 下的静态 hello 已跑通。
- Android x86_64 模拟器里 `motoko kernel test` 已跑通；arm64 真机尚未验证。

新增的开发工具 `kernel/mmtrace.c` 只用于构建机：它 fork 后让子进程 `PTRACE_TRACEME`，再 exec `mmk`，逐条打印 syscall 进入/返回。它不是运行时组件，也不安装进 rootfs。

对 `hello-static` 的实测 syscall 集合：

```text
1 write, 9 mmap, 10 mprotect, 12 brk, 17 pread64, 63 uname,
89 readlink, 102 getuid, 104 getgid, 107 geteuid, 108 getegid,
158 arch_prctl, 218 set_tid_address, 231 exit_group, 257 openat,
262 newfstatat, 273 set_robust_list, 302 prlimit64, 318 getrandom,
334 rseq
```

这组数字就是 N1 的第一张验收表。注意其中一部分来自宿主 glibc 启动 `mmk`，不是 guest 自己发的；正式实现时要把 mmk 自身的启动 syscall 与 guest 的 syscall 分开统计。

## 3. 分阶段目标

### N0：基线与诊断（本轮）

- 记录 `mmk` 能跑什么、不能跑什么。
- 增加 `mmtrace`，把 guest 真实 syscall 序列抓出来。
- 不改变 APK 行为，不把诊断工具包装成“内核”。

验收：`mmtrace ./hello-static` 能稳定输出 syscall 序列，`hello-static` 的退出码和输出不变。

### N1：Tier 0 解释器 + syscall 陷阱

目标不是先做完整内核，而是先让 **一条 guest 指令流完全由 Motoko 执行**：

- 取指、解码、执行最小整数指令集（mov/add/sub/cmp/b.cond/ldr/str/adr/svc/ret）。
- 遇到 `svc`/`syscall` 不直接交给宿主，而是进入 Motoko 的 syscall 入口。
- 先只实现 `write`、`exit`、`exit_group`、`mmap`、`munmap`、`mprotect`、`brk`。
- 第一个 guest 是手写 `_start` 的 hello，不依赖 libc；第二个才是静态 musl hello。

第一个里程碑已经落地（构建机 x86_64）：`native/mini.c` 加载一个手写静态 ELF，解释执行 `mov`/`lea`/`xor`/`syscall`，由 Motoko 的 syscall 入口处理 `write` 和 `exit`，guest 不 exec、不直接打宿主 syscall。

```bash
cd native && make run
# native hello from Motoko interpreter
# mini: guest exited 0
```

这还不是 libc 可用的运行时：映像仍是 RWX，没有 `openat`/`read` 的路径层，也没有进程模型。`mmtrace` 用来确认 guest 的 syscall 没有绕过 Motoko 入口。

### N1.5：Linux 初始栈与静态 musl hello（本轮）

已在构建机 x86_64 上补齐第一层 libc 入口：

- 1 MiB guest 栈；`argc`、`argv`、NULL 结尾的 `envp`、auxv（`AT_PHDR`/`AT_PHENT`/`AT_PHNUM`/`AT_PAGESZ`/`AT_BASE`/`AT_ENTRY`/`AT_RANDOM`/`AT_EXECFN`/`AT_PLATFORM`）。
- 16 MiB 固定 `brk` 区间；`arch_prctl` 的 `ARCH_SET_FS`/`ARCH_GET_FS`；`set_tid_address`、`set_robust_list`、`mprotect`、`rseq`。
- 单线程 `futex` 桩：不阻塞，清理等待锁；只保证当前单线程原型能继续走，不是真正 futex。
- `writev`、`read`、`ioctl` 基础入口；`puts` 的 stdio 路径已经能落到 Motoko 的 syscall 入口。

验收结果（全部是构建机结果，不是 Android 真机）：

```text
./mini tests/hello.elf              native hello from Motoko interpreter, exit 0
./mini tests/argv.elf               exit 1
./mini tests/argv.elf a b c         exit 4
./mini tests/argv_str.elf hello     prints hello, exit 2
./mini tests/hello_musl.elf         musl hello from Motoko interpreter, exit 0
```

边界：解释器仍是稀疏 x86_64 解码器，guest 映像仍 RWX，`futex` 不是并发实现，`openat` 还没有路径解析。下一道验收是 N2 的最小 fd 表与 rootfs 路径映射。

### N2：最小用户态内核

- fd 表、`openat`/`read`/`write`/`close`、`newfstatat` 的最小路径解析。
- 根目录映射到 Motoko rootfs，guest 看到的 `/` 不是 Android `/`。
- `brk`/`mmap` 的 VMA 记录；先不做 COW。
- `uname`、`getuid`、`geteuid` 等身份 syscall 返回 Motoko 自己的值。

第一批已落地（构建机原型）：

- guest fd 表：0/1/2 映射宿主标准流，3..15 由 `openat`/`open` 分配；`read`/`write`/`writev`/`close`/`lseek` 都经该表。
- `MOTOKO_GUEST_ROOT` 作为 guest `/` 的宿主前缀；绝对 guest 路径拼接前拒绝 `..`。
- `tests/readpath.c` 的静态 musl 程序读 `/hello.txt` 成功；读 `/../etc/passwd` 返回 `DENIED` 且退出 2。

第二批（N2.2）继续落地：

- 每个 guest fd 记住宿主路径；`openat` 支持 dirfd 相对路径，`AT_FDCWD` 以 guest root 为基准；N2.2 当时在解析阶段拒绝 `..`，N2.5 起改为在 guest 命名空间内折叠、在 `/` 截断。
- `newfstatat`、`fstat`、`stat`/`lstat` 和 `getdents64` 走 guest fd 表；`fcntl` 的 `F_DUPFD`/`F_DUPFD_CLOEXEC` 也分配 guest fd。
- 匿名 `mmap`/`munmap` 用独立的 guest VMA 记录，guest 地址不再等于宿主地址；文件映射、COW 尚未实现。
- 解释器补了 32 位/16 位/8 位存储宽度。此前 32 位 `mov` 按 64 位写，覆盖了 `DIR` 的相邻字段，导致 `readdir` 只看到一个目录项；这是源码修复，不是测试绕过。
- 新增 `tests/ls.c`（静态 musl 目录遍历）与 `tests/relopen.c`（dirfd 相对打开 + `..` 拒绝）。
- 打开/stat 前用 `realpath` 解析并校验目标仍在 guest root 下；`lstat` 只校验父目录、不跟随最后一级符号链接。`/outside -> /etc` 的链接被拒绝，root 内的 `alias -> hello.txt` 正常读取。

构建机验收：

```text
./mini tests/ls.elf /                dir1 dir, hello.txt file, exit 0
./mini tests/ls.elf /dir1            nested.txt file, exit 0
./mini tests/ls.elf /../etc          OPENDIRFAIL, exit 2
./mini tests/relopen.elf             nested, exit 0
./mini tests/symlink.elf             hello from guest rootfs, exit 0 (outside/passwd rejected)
./mini tests/readpath.elf /hello.txt hello from guest rootfs, exit 0
./mini tests/readpath.elf /../etc/passwd  DENIED, exit 2
```

`tests/ls.c` 是自建的静态 musl 目录遍历程序，不是 GNU `ls`；它只输出名字和 `dir`/`file`。

第三批（N2.5）补齐 guest 工作目录与符号链接读取：

- guest 增加单一 cwd，默认 `/`；`chdir`/`fchdir` 要求目标是 root 内真实目录，`getcwd` 回写 guest 路径；`AT_FDCWD` 相对路径从 cwd 起算；`..` 在 guest 命名空间内折叠、在 `/` 截断，`cd ..` 可用。
- `readlink`/`readlinkat` 先校验父目录，再读 host 符号链接；绝对宿主目标在 root 外返回拒绝，root 内目标剥回 guest 路径，相对目标用 `realpath` 复核。
- 新增 `tests/cwdread.c`、`tests/cat.c`、`tests/echo.c`；`cat`/`echo` 是静态 musl 最小验收程序，不是 coreutils 替代品。
- 修复两个真实解码 bug：`C7 /0` 的 REX.W 立即数没有符号扩展，导致 `mov rax, -1` 变成 `0x00000000ffffffff`，musl 把 syscall 错误当成功；`neg` 未更新 CF/OF，且没有 `sbb` 指令形式，影响 musl `readlink` 与 `cat` 的返回路径。两者都是源码修复。

```text
./mini tests/cwdread.elf              /dir1, nested, hello.txt, exit 0
./mini tests/cat.elf /hello.txt       hello from guest rootfs, exit 0
./mini tests/cat.elf /outside/passwd  cat: open failed, exit 3
./mini tests/echo.elf motoko native echo  motoko native echo, exit 0
```

第四批（N2.6）补 `openat2`、`..` 折叠与最小 SSE：

- `openat2` 读取 24 字节 `struct open_how`，复用 root 约束的 `do_openat`；未知 `resolve` 位返回 `EINVAL`。`RESOLVE_NO_XDEV`/`NO_MAGICLINKS`/`NO_SYMLINKS` 尚未逐项实现，root 限制是全局策略。
- `..` 改为在 guest 命名空间内词法折叠、在 `/` 截断；`/../etc` 映射到 root 内 `/etc`，`chdir("..")` 和 `openat(dir, "../hello.txt")` 可用；宿主目标仍要过 `realpath`。
- 解释器增加最小 SSE：`pxor`、`xorps`/`andps`/`orps`、`movaps`/`movups`、`movdqa` 与 `movd`/`movq`，用于静态 musl 清零 `struct open_how`；不是完整 SSE。
- `access`/`faccessat`/`faccessat2`、`getrandom`、`clock_gettime`、`gettimeofday`、`time`、`sched_yield` 接入宿主，仍做 guest 指针检查；没有 guest 调度器。
- 新增 `tests/openat2.c` 与 `tests/misc.c` 验收程序。

```text
./mini tests/openat2.elf   hello from guest rootfs, exit 0
./mini tests/misc.elf      misc ok, exit 0
```

`statx`、完整 `openat2` resolve 策略、进程/线程/PTY 和真正的 Android `/data` 隔离仍未完成；N2.7 先补 `statx` 与私有文件映射。原生运行时仍未进入 APK。

第五批（N2.7）补 `statx` 与私有文件映射：

- `statx` 从 host `stat`/`lstat` 填 256 字节 guest 缓冲，覆盖类型/权限、大小、块数、inode、uid/gid、时间与设备号；支持 `AT_SYMLINK_NOFOLLOW` 与基础 `AT_EMPTY_PATH`，忽略 sync 位。
- `mmap` 接受 `MAP_PRIVATE` 文件映射：分配匿名宿主内存，用 `pread` 从 guest fd 填充；短文件尾部保持零。它是只读私有快照，不是页缓存；`MAP_SHARED`、回写、COW 未实现，`mprotect` 仍不强制页权限。
- 新增 `tests/statx.c`、`tests/mmapfile.c`；解释器补 `66 3d`（`cmp ax, imm16`）以通过 statx 测试里的模式检查。

```text
./mini tests/statx.elf      statx ok, exit 0
./mini tests/mmapfile.elf   hello from guest rootfs, exit 0
```

第六批（N2.8）补 guest fd 管道与命名空间变更：

- `dup`/`dup2`/`dup3` 复制 guest fd 与宿主路径；`pipe`/`pipe2` 分配 guest fd 对；`pipe2` 暂忽略 `O_NONBLOCK`。
- `mkdir`/`mkdirat`、`rmdir`、`unlink`/`unlinkat`、`rename`/`renameat` 走同一 root 路径层，调用宿主前校验父目录。
- 新增 `tests/pipe.c`、`tests/fsops.c`；后者覆盖建目录、创建、改名、删除并清理测试树。
- `symlink`/`symlinkat` 对绝对 guest 目标加 root 前缀，`readlink` 再剥回 guest 路径；相对目标按原样存储，打开时复核。`link`/`linkat` 只允许 root 内硬链接。
- 新增 `tests/linkops.c`；解释器补 `0x38`/`0x3c`/`0x3d` 字节/立即数比较，musl `strcmp` 需要。
- 真正的权限执行仍未实现。

```text
./mini tests/pipe.elf    pipe ok, exit 0
./mini tests/fsops.elf   fsops ok, exit 0
./mini tests/linkops.elf linkops ok, exit 0
```

验收：静态 `cat`、`ls`、`echo` 能跑；路径不会泄漏到 Android 的真实 `/data`。

### N3：进程、线程、信号、PTY

- fork/clone、等待、退出状态、信号队列。
- 线程和 futex 的最小实现。
- PTY master/slave、termios、前台进程组；终端页不再“每条命令起一次 proot”。
- 这一步才解决 tmux server 跨命令存活的问题。

验收：交互 shell 能在同一个常驻运行时里连续执行命令，`tmux` server 在两条命令之间仍存在。

### N4：VFS 与持久化

- inode 表、目录项、权限位、符号链接、硬链接策略。
- 不要求先上 SQLite；Motoko 可以先用自己的包存储格式，后续再替换。
- `/proc`、`/dev`、`/sys` 只提供 guest 真正需要的只读视图，不伪装完整内核。

验收：包管理、`/workspace`、`/data` 在原生运行时下仍然工作。

### N5：DBT 与 Android 集成

- 同 ISA 翻译块、W^X code cache、代码失效。
- aarch64 与 x86_64 两套后端；aarch64 是 Android 主目标，x86_64 用于构建机回归。
- Kotlin 外壳只通过 JNI 调运行时，不把路径/权限逻辑散在 Activity 里。

验收：静态 Go/Node 级程序行为正确；再谈性能倍数。没有真机数据前不写“接近原生”。

## 4. 本阶段不做的事

- 不复制 Appine 的源码、模块名、结构体或测试。
- 不把 `mmk` 直接执行说成“用户态内核”。
- 不先做 ptrace syscall broker 当最终产品；ptrace 只用于诊断，性能和 Android 权限都不可靠。
- 不在 N1 就追求 JIT；先把解释器和 syscall 边界跑通。
- 不删除 proot。原生运行时通过验收前，APK 仍以 proot 启动。

### N2.9：共享文件映射、msync、mremap 与 statfs

- `MAP_SHARED` 文件映射改为宿主 `mmap(MAP_SHARED)`，guest 写入直接落回文件；`msync` 转发宿主写回。匿名 `MAP_SHARED` 仍拒绝，因为还没有进程共享模型。
- `MAP_PRIVATE` 文件映射保持快照，不是页缓存；没有 COW，也没有写回。
- `mremap` 支持匿名/私有 VMA 的缩小与 `MREMAP_MAYMOVE` 增长：新分配、拷贝、解除旧 VMA、返回新 guest 地址；`MREMAP_FIXED`/`MREMAP_DONTUNMAP` 拒绝。
- `statfs`/`fstatfs` 填 120 字节 guest `struct statfs`，包含类型、块大小/数量、inode、fsid、namelen、frsize、flags。
- 验收：`tests/sharedmap.c`、`tests/mremap.c`、`tests/statfs.c` 在构建机 exit 0。`mprotect` 仍是记录式成功，不强制页权限。

### N3.0：最小 aarch64 解释器

- 新增 `native/a64mini.c`：加载静态 AArch64 `ET_EXEC`，私有 guest 映像与栈，`svc #0` 进入 Motoko syscall 入口。
- 解码首批：`movz`/`movk`/`movn`、`adr`/`adrp`、`add`/`sub` imm（含 `sp`）、寄存器 `mov`、`b`/`bl`/`b.cond`、`cbz`/`cbnz`、字面量 `ldr`、`stp`/`ldp`、`svc`、`ret`、`br`。
- syscall：`write`、`read`、`openat`（仅绝对 guest 路径）、`close`、`uname`、`getpid`、`brk`、`set_tid_address`、`set_robust_list`、`exit`/`exit_group`。
- `openat` 折叠 `..`、加 root 前缀，并用 `realpath` 拒绝 root 外目标；仍不是完整 aarch64 用户态。
- 验收：`tests/a64_hello.S` 输出 `aarch64 hello from Motoko`；`tests/a64_cat.S` 读取 `/hello.txt` 并打印。两者均为手写汇编，不是 musl/glibc 启动。

### N3.1：aarch64 静态 musl 启动 smoke

- 加载器构造 Linux 初始栈：`argc=1`、`argv[0..1]=NULL`、`envp[0]=NULL`、`AT_PAGESZ=4096`。
- 解码补 `csel`/`csinc`、`sbfm`/`ubfm` 位移/截取别名（含 `sxtb`/`ubfiz`）、`lslv`/`lsrv`/`asrv`/`rorv`、`madd`/`mul`、`ccmp`、`tpidr_el0` 的 `mrs`/`msr`、`blr`、`ldrsw`、32 位 `stp/ldp`、寄存器偏移 `ldr`/`str`，以及 musl `memset` 用到的 NEON 子集（`dup`、`mov xD,vN.d[0]`、`str q`、`stur q`、`stp/ldp q`）。
- syscall 继续是 `write`/`read`/`openat`/`close`/`exit` 等；`openat` 走 root 前缀 + `realpath`。
- 验收：`tests/a64_hello_musl.c` 输出 `aarch64 musl hello`；`tests/a64_musl_cat.c` 读取 `/hello.txt` 并打印。均为构建机、静态 musl、窄路径，不是通用 libc。
- 明确缺口：`printf` 的格式转换/stdio 缓冲仍未对齐，旧 `brk` 分配器的 `malloc` 仍返回 null；线程、信号和大部分 SIMD 尚未跑通；`mmap` 只有最小匿名实现。

### N3.2：engine / kernel 分层（本轮）

- `native/mini.c` 只保留 x86_64 解释器、寄存器/内存映射、ELF 加载和 `step`。
- `kernel/mk/kernel.c` 接管 syscall 入口、fd 表、guest 路径、rootfs 门禁和
  `openat`/`read`/`write`/`stat`/`getdents64`/`chdir` 等语义；`native/mini.h`
  定义 `cpu` 与 guest 访存接口。
- guest `syscall` 由 `mk_syscall(c)` 直接服务，不经过 ptrace，不使用 QEMU。
- 回归：`cat`、`ls`、`cwdread`、`symlink`、`openat2`、`statx`、`mmapfile`、
  `sharedmap`、`mremap`、`statfs`、`pipe`、`fsops` 在构建机退出 0；
  `/outside -> /etc` 被拒绝。
- 明确缺口：rootfs 的**对象存储/节点表已经落地**（`kernel/mk/objstore.{h,c}`
  + `tools/mkobjstore.c`，只读快照 + 可写挂载点白名单），但仍是只读快照、
  没有页粒度 COW 或可写对象层；没有进程/信号/PTY/COW；不是安全沙箱。

## 5. 下一步

N1/N1.5/N2.2/N2.5/N2.6/N2.7/N2.8/N2.9 的构建机 x86_64 验收已经完成：静态 musl 的 `openat`/`read`、`getdents64`、`newfstatat`、`chdir`/`getcwd`、`readlink`、`openat2` 和目录相对打开都能走 Motoko 的 guest fd/路径层；`ls /` 正常列表，`ls /../etc` 在测试 root 没有 `/etc` 时 `OPENDIRFAIL`（`..` 已折叠，不再作为路径拒绝）。下一步做 N3.2：把 aarch64 推进到 `mmap`/堆和一个真正的静态 musl 程序，再做 COW 与强制 `mprotect`；不同时接 Android。
