# Motoko native runtime prototype

## N3.2：engine / kernel 分层（本轮）

`mini.c` 现在只保留 CPU engine 和 ELF 加载；syscall、fd 表、guest 路径和
rootfs 门禁移到 `kernel/mk/kernel.c`，通过 `native/mini.h` 的 `cpu` 状态与
guest 访存接口连接。`step` 遇到 `syscall` 直接调用 `mk_syscall(c)`，不经过
宿主 ptrace，也不使用 QEMU。

这不是把代码换个目录：`native/mini.c` 从 2499 行降到约 1500 行，
`kernel/mk/kernel.c` 约 980 行，内核入口有独立编译单元。回归仍覆盖
`cat`、`ls`、`cwdread`、`symlink`、`openat2`、`statx`、`mmapfile`、
`sharedmap`、`mremap`、`statfs`、`pipe`、`fsops`；`/outside -> /etc`
仍被拒绝。

```bash
make -C native mini
MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./native/mini native/tests/cat.elf /hello.txt
```

边界：rootfs 仍是宿主目录 + `realpath` 前缀校验，不是对象存储；没有
进程/信号/PTY/COW。详见 `kernel/mk/README.md`。

## N3.3：AArch64 接同一张 host ABI

`a64mini.c` 现在也把 syscall `500` 接到 `mk_host_call()`；AArch64 用
`x0=op / x1=request / x2=out / x3=cap`，x86_64 用
`rdi/rsi/rdx/r10`，语义相同。这样宿主桥不再只存在于 x86_64 原型：

```bash
make -C native a64mini
make -C native a64hostcall A64_ASM_CC=$ANDROID_NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android24-clang
```

构建机结果：`a64_hostcall.elf` 输出 `info`、`clock`、`random(16)`；
`android` 在没有 provider 时返回 `-ENOSYS`，退出 0。

## N3.4：AArch64 通用 syscall 接进 `kernel/mk`

新增 `a64mk` 目标，把 `a64mini.c` 的 AArch64 engine 和 `mini.c` 的 x86_64
engine 链接到同一份 `kernel/mk/kernel.c`。`mk` 只拥有 syscall/VFS/fd 表，
CPU 状态由发起调用的 engine 填进临时的 `cpu`：

```bash
make -C native a64mk
mkdir -p /tmp/motoko-guest-root
printf 'hello from guest rootfs\n' > /tmp/motoko-guest-root/hello.txt
MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./native/a64mk native/tests/a64_cat.elf
# hello from guest rootfs
```

桥接只覆盖两边 ABI 布局一致的调用：`read/write/openat/close/chdir/fchdir/
getcwd/mkdirat/unlinkat/renameat/faccessat/getdents64/lseek/fcntl/dup/dup3/
pipe2/exit/exit_group/clock_gettime/uname/gettimeofday/getpid/getppid/gettid/
getrandom`。`stat`/`newfstatat`/`statx`/`mmap`/`brk` 仍留在 AArch64 自己的
路径：AArch64 的 `struct stat`、VMA 状态和 x86_64 不同，必须做显式布局转换，
不能把指针直接塞给 `mk` 假装同构。

`mini.c` 的 CLI `main` 现在用 `MOTOKO_ENGINE_ONLY` 条件编译；`a64mk` 用它
复用 x86_64 的 guest 访存和 VMA 定义，同时只保留 `a64mini.c` 的 `main`。
A64 的静态 musl `a64_musl_cat.elf` 也能通过同一条 `openat/read/write` 路径
读到 rootfs；`a64cwd` 还覆盖了 `chdir -> getcwd -> 相对 openat`，输出
`/dir1` 和 `nested`。A64 原生仍能输出 `a64mini: guest exited 0`：

```bash
make -C native a64mk a64cwd A64_ASM_CC=$ANDROID_NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android24-clang
MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./native/a64mk native/tests/a64_cwd.elf
```

`newfstatat`/`fstat` 也通过 `mk` 的 root 门禁，但 AArch64 的 stat 布局与
x86_64 不同：`a64mini.c` 把 `mk_stat_path()`/`mk_fstat_fd()` 得到的宿主
`struct stat` 转成 AArch64 generic 布局（`st_size` 在 48、`st_mode` 在 16，
时间戳在 72/88/104），不是把 x86 `struct stat` 原样 memcpy。`a64_stat.elf`
验证了 `fstat` 和 `newfstatat` 读到 24 字节文件、mode 为普通文件：

```bash
make -C native a64stat A64_ASM_CC=$ANDROID_NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android24-clang
MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./native/a64mk native/tests/a64_stat.elf
```

`a64_getdents.elf` 覆盖 `openat("/", O_DIRECTORY) -> getdents64`：返回的
dirent 缓冲区由 `mk` 写入 A64 guest 内存，验证 fd 表和目录读取也走同一
条 VFS 路径：

```bash
make -C native a64getdents A64_ASM_CC=$ANDROID_NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android24-clang
MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./native/a64mk native/tests/a64_getdents.elf
```


This directory is the build-host lab for the staged runtime described in
`docs/native-runtime-roadmap.md`. It is not installed in the APK and it does not
replace proot.

`mini` is a deliberately narrow x86_64 interpreter. It loads static `ET_EXEC`
`PT_LOAD` segments, builds a Linux-shaped initial stack, and sends every guest
`syscall` into Motoko's own syscall entry. The guest is never `execve`d and
never executes a host syscall directly.

## Milestones

N1 — hand-written static hello:

```bash
make
make run
# native hello from Motoko interpreter
# mini: guest exited 0
```

N1.5 — initial stack, argv and static musl hello:

```bash
make
./mini tests/argv.elf                 # exit 1 (argc only)
./mini tests/argv.elf a b c           # exit 4
./mini tests/argv_str.elf hello       # prints hello, exit 2

# requires an x86_64 musl toolchain; the ELF is a local test artifact
musl-gcc -static -O2 -o tests/hello_musl.elf tests/hello_musl.c
./mini tests/hello_musl.elf
# musl hello from Motoko interpreter
# mini: guest exited 0
```

The initial stack is 1 MiB. It contains `argc`, `argv`, a NULL-terminated
`envp`, and an auxv with `AT_PHDR`, `AT_PHENT`, `AT_PHNUM`, `AT_PAGESZ`,
`AT_BASE`, `AT_ENTRY`, `AT_RANDOM`, `AT_EXECFN` and `AT_PLATFORM`. The `argv`
pointer is on the guest stack, not in a host-side C array.

The current syscall entry implements the calls a static musl startup and
small file/directory programs need: `read`, `write`, `writev`, `ioctl`,
`mprotect`, `brk`, `mmap`/`munmap`/`mremap` (anonymous, private snapshot and shared file), `msync`, `statfs`/`fstatfs`, `arch_prctl`
(`ARCH_SET_FS` / `ARCH_GET_FS`), `set_tid_address`, `set_robust_list`, `futex`,
`rseq`, `openat`/`open`, `close`, `lseek`, `fcntl`, `fstat`, `stat`/`lstat`,
`newfstatat`, `getdents64`, `chdir`/`fchdir`/`getcwd`, `readlink`/`readlinkat`,
`openat2`, `statx`, `dup`/`dup2`/`dup3`, `pipe`/`pipe2`,
`mkdir`/`mkdirat`/`rmdir`, `unlink`/`unlinkat`, `rename`/`renameat`,
`symlink`/`symlinkat` and `link`/`linkat`,
`access`/`faccessat`/`faccessat2`, `getrandom`,
`clock_gettime`/`gettimeofday`/`time`, `sched_yield`, `uname`,
`getuid`/`geteuid`/`getgid`/`getegid`, `getpid`/`getppid`/`gettid` and
`exit`/`exit_group`. `futex` is a
single-threaded stub: it does not block and it clears a waiting lock so the
prototype can make progress; it is not a real futex implementation.

## N2 second slice: fd table, directory traversal and stat

Guest fds 0/1/2 map to the host stdin/stdout/stderr. `openat`/`open` assign
fds 3..15, remember the host path of each descriptor, and
`read`/`write`/`writev`/`close`/`lseek`/`fcntl` go through that table. Absolute
guest paths are prefixed with `MOTOKO_GUEST_ROOT`; dirfd-relative paths are
resolved against the opened descriptor's path; `..` components are folded in
the guest namespace and clamped at `/` before the host is called.

`newfstatat`/`fstat`/`stat`/`lstat` translate a guest `struct stat`, and
`getdents64` runs the host directory read through the guest fd. Before a host
open/stat, `realpath` resolves the path and requires the real target to remain
under `MOTOKO_GUEST_ROOT`; `lstat` deliberately checks the parent without
following the final symlink. Thus an in-root symlink is usable while a link
whose target is `/etc` is rejected. `mmap` supports anonymous private
mappings, private file snapshots and shared file mappings in a guest VMA
arena; COW and enforced page permissions are still missing. The decoder has enough integer, 16-bit, and byte-width
memory forms for static musl `opendir`/`readdir`/`lstat`, including correct
32-bit stores (writing 64 bits over adjacent struct fields was the bug that
made `readdir` see an empty buffer).

```bash
mkdir -p /tmp/motoko-guest-root/dir1
printf 'hello from guest rootfs\n' > /tmp/motoko-guest-root/hello.txt
printf 'nested\n' > /tmp/motoko-guest-root/dir1/nested.txt

make MUSL_CC=/tmp/musl/bin/musl-gcc tests/ls.elf tests/relopen.elf
MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./mini tests/ls.elf /
# dir1 dir
# hello.txt file
# mini: guest exited 0

MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./mini tests/relopen.elf
# nested
# mini: guest exited 0

MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./mini tests/ls.elf /../etc
# OPENDIRFAIL
# mini: guest exited 2

make MUSL_CC=/tmp/musl/bin/musl-gcc tests/symlink.elf
ln -sfn /etc /tmp/motoko-guest-root/outside
ln -sfn hello.txt /tmp/motoko-guest-root/alias
MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./mini tests/symlink.elf
# hello from guest rootfs
# mini: guest exited 0
```

`tests/ls.c` is a small static-musl directory walker for the gate, not GNU
`ls`. It prints a name and `dir`/`file`, not a full `ls` listing.

## N2.5: cwd, readlink and the error-return fix

The guest now has a working-directory string, defaulting to `/`. `chdir` and
`fchdir` verify the target is a directory under the guest root before changing
it; `getcwd` copies it back. `openat` with `AT_FDCWD` starts from the guest cwd,
so a shell can `chdir("/dir1")` and then open `nested.txt` by relative name.
`..` is folded lexically inside the guest namespace and clamped at `/`; `cd ..`
works while the host path is still checked by `realpath`.
`readlink`/`readlinkat` read a host symlink only after the parent passes the
root check. A target that is an absolute host path outside the root is denied;
a target already expressed as a guest path is stripped back to `/...`; a
relative target is checked by resolving it under the root.

Two real decoder bugs were found by the new tests and fixed in the interpreter:

- `mov r/m64, imm32` (`C7 /0` with REX.W) was zero-extending the immediate
  instead of sign-extending it. `mov rax, -1` therefore became
  `0x00000000ffffffff`, and musl's `__syscall_ret` treated an error as success.
  This was why the first `readlink` denial test appeared to succeed.
- `neg` did not update CF/OF, and the decoder had no `sbb` form. musl's
  `readlink` wrapper and `cat`'s return path use `neg` + `sbb`; both now follow
  the x86 flags.

```bash
make MUSL_CC=/tmp/musl/bin/musl-gcc tests/cwdread.elf tests/cat.elf tests/echo.elf
MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./mini tests/cwdread.elf
# /dir1
# nested
# hello.txt
# mini: guest exited 0

MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./mini tests/cat.elf /hello.txt
# hello from guest rootfs
# mini: guest exited 0

MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./mini tests/echo.elf motoko native echo
# motoko native echo
# mini: guest exited 0
```

`tests/cat.c` and `tests/echo.c` are minimal static-musl programs for the
syscall gate, not a full coreutils replacement. `tests/cwdread.c` checks
`chdir`/`getcwd`, relative `open`, and a denied `readlink("/outside")`.

## N2.6: openat2, dot-dot folding and SSE

`openat2` now reads a 24-byte `struct open_how`, reuses the same root-scoped
`do_openat` path, and rejects unknown `resolve` bits. It is a first version:
`RESOLVE_NO_XDEV`/`NO_MAGICLINKS`/`NO_SYMLINKS` are not individually
implemented, and the root confinement is the only global policy.

`..` is folded lexically inside the guest namespace instead of being rejected.
`/../etc` becomes `/etc` inside the root, and repeated `..` clamps at `/`; the
host target still has to pass `realpath` under `MOTOKO_GUEST_ROOT`. This makes
`chdir("..")` and `openat(dir, "../hello.txt")` work without allowing a host
escape.

The interpreter also gained a minimal SSE register file for the instructions
static musl emits around struct initialization: `pxor`, `xorps`/`andps`/`orps`,
`movaps`/`movups` load/store, `movdqa` load/store and `movd`/`movq` moves.
`pxor` + `movaps` was needed to zero `struct open_how` before the `openat2`
test. This is not a full SSE implementation.

`access`/`faccessat`/`faccessat2`, `getrandom`, `clock_gettime`,
`gettimeofday`, `time` and `sched_yield` are wired to the host with the same
guest-pointer checks. `getrandom` still blocks if the host blocks; there is no
guest scheduler to yield into.

```bash
make MUSL_CC=/tmp/musl/bin/musl-gcc tests/openat2.elf tests/misc.elf
MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./mini tests/openat2.elf
# hello from guest rootfs
# mini: guest exited 0

MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./mini tests/misc.elf
# misc ok
# mini: guest exited 0
```

## N2.7: statx and private file mappings

`statx` fills the 256-byte guest buffer from a host `stat`/`lstat`, including
type/mode, size, blocks, inode, uid/gid, times and device numbers. It honours
`AT_SYMLINK_NOFOLLOW` and a basic `AT_EMPTY_PATH`; the sync flags are ignored.

`mmap` accepts `MAP_PRIVATE` file mappings by allocating anonymous host memory
and filling it with `pread` from the guest file descriptor; a short file leaves
a zero-filled tail. It is a private snapshot, not a real page cache. `mprotect`
still returns success without enforcing page permissions.

```bash
make MUSL_CC=/tmp/musl/bin/musl-gcc tests/statx.elf tests/mmapfile.elf
MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./mini tests/statx.elf
# statx ok
# mini: guest exited 0

MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./mini tests/mmapfile.elf
# hello from guest rootfs
# mini: guest exited 0
```

The decoder also gained `66 3d` (`cmp ax, imm16`) for the static-musl mode
check in the `statx` test.

## N2.8: fd plumbing and namespace mutations

`dup`/`dup2`/`dup3` copy a guest fd together with its remembered path;
`pipe`/`pipe2` allocate a guest fd pair over a host pipe. `pipe2` ignores
`O_NONBLOCK` for now, and `dup2` to fd 0/1/2 closes the old host stream, as
Linux would.

`mkdir`/`mkdirat`, `rmdir`, `unlink`/`unlinkat` and `rename`/`renameat` all
resolve through the same guest root and check the parent with `realpath` before
calling the host. `symlink`/`symlinkat` prefix an absolute guest target with the
root so `readlink` can strip it back to `/...`; relative targets are stored as
given and still checked when opened. `link`/`linkat` make hard links only inside
the root. Permission enforcement is still missing.

```bash
make MUSL_CC=/tmp/musl/bin/musl-gcc tests/pipe.elf tests/fsops.elf
MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./mini tests/pipe.elf
# pipe ok
# mini: guest exited 0

MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./mini tests/fsops.elf
# fsops ok
# mini: guest exited 0
```

`tests/pipe.c` checks `pipe` + `dup`; `tests/fsops.c` checks
`mkdir`/create/`rename`/`unlink`/`rmdir`; `tests/linkops.c` checks relative and
absolute symlinks, read-through-link, hard link and cleanup. The decoder also
gained byte/imm8 `cmp` forms (`0x38`, `0x3c`, `0x3d`) used by musl `strcmp`.

## N2.9: shared file mappings, msync, mremap and statfs

`MAP_SHARED` file mappings now use a host `mmap(MAP_SHARED)` at the requested
file offset. A guest store through the mapping changes the backed file, and
`msync` forwards to the host for writeback. Anonymous `MAP_SHARED` is still
rejected because there is no process-sharing model. `MAP_PRIVATE` file mappings
remain snapshots, so there is still no COW or page-cache writeback.

`mremap` handles anonymous/private VMAs: shrinking updates the VMA size;
growing with `MREMAP_MAYMOVE` allocates a new anonymous range, copies the old
bytes, unmaps the old range and returns the new guest address. `MREMAP_FIXED`
and `MREMAP_DONTUNMAP` are rejected, and shared file VMAs are not growable.

`statfs`/`fstatfs` fill the 120-byte guest `struct statfs` from the host,
including type, block size/counts, inode counts, fsid, namelen, frsize and
flags.

```bash
make MUSL_CC=/tmp/musl/bin/musl-gcc tests/sharedmap.elf tests/mremap.elf tests/statfs.elf
MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./mini tests/sharedmap.elf
# sharedmap ok
MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./mini tests/mremap.elf
# mremap ok
MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./mini tests/statfs.elf
# statfs ok
```

`sharedmap` creates `/shared.txt`, writes through a shared mapping, calls
`msync`, reopens the file and verifies the byte landed. `mremap` checks a
`MAYMOVE` grow preserves the old contents. `statfs` compares path and fd
results.

## N3.0: minimal AArch64 backend

`a64mini` is a separate experimental backend. It loads a static little-endian
`ET_EXEC` AArch64 ELF into a private guest arena, builds a guest stack, and
treats `svc #0` as Motoko's syscall boundary. It is not a musl/glibc launcher
and it is not the product runtime.

The first decoder slice covers `movz`/`movk`/`movn`, `adr`/`adrp`,
`add`/`sub` immediate (including `sp`), register `mov`, `b`/`bl`/`b.cond`,
`cbz`/`cbnz`, literal `ldr`, `stp`/`ldp`, `svc`, `ret` and `br`. The syscall
entry implements `write`, `read`, `openat` (absolute guest paths only),
`close`, `uname`, `getpid`, `brk`, `set_tid_address`, `set_robust_list` and
`exit`/`exit_group`. `openat` normalizes `..` in the guest namespace, prefixes
`MOTOKO_GUEST_ROOT`, and uses `realpath` to reject a target outside the root.

```bash
make a64hello a64cat
# aarch64 hello from Motoko
# a64mini: guest exited 0
# hello from guest rootfs
# a64mini: guest exited 0

```

`tests/a64_hello.S` is a hand-written `write`/`exit` program;
`tests/a64_cat.S` opens `/hello.txt`, reads it and writes it to stdout;
`tests/a64_deny.S` opens `/outside/passwd` and exits 0 only when the path gate
rejects it. `tests/a64_ops.S` exercises stack-pointer arithmetic, `ldr`/`str`
immediate, bitmask `and`, extended `add` and `cmp`/`b.ne`. These prove the
loader, decoder and path gate, not general AArch64 program support.

## N3.1: static musl startup on AArch64

A static musl `main` can now reach `write` and exit. The loader builds a
Linux-shaped initial stack (`argc=1`, `argv[0]=NULL`, `argv[1]=NULL`,
`envp[0]=NULL`, `AT_PAGESZ=4096`), and the decoder gained the pieces musl startup and `memset` hit:
`csel`/`csinc`, `sbfm`/`ubfm` shift/extract aliases including `sxtb`/`ubfiz`,
`lslv`/`lsrv`/`asrv`/`rorv`, `madd`/`mul`, `ccmp`, `tpidr_el0` `mrs`/`msr`,
`blr`, `ldrsw`, 32-bit `stp/ldp`, register-offset `ldr`/`str`, and a small NEON
subset (`dup`, `mov xD,vN.d[0]`, `str q`, `stur q`, `stp/ldp q`).

```bash
# build-host only; needs a static AArch64 musl toolchain
make A64_MUSL_CC=/tmp/musl-a64/bin/musl-gcc a64musl a64muslcat
# aarch64 musl hello
# a64mini: guest exited 0
# hello from guest rootfs
# a64mini: guest exited 0
```

`tests/a64_hello_musl.c` checks libc startup plus `write`; `tests/a64_musl_cat.c`
checks static musl `open`/`read`/`write`/`close` through the guest path gate.
This is still a narrow smoke: `printf` format conversion currently emits a
literal format, old `brk`-backed `malloc` returns null, threads, signals and
most SIMD are not complete.

## Dynamic PIE loader, working branch

The loader now resolves musl GOT references to copy-relocated objects from the
main PIE by reading ELF dynamic/symbol tables; it does not patch applet addresses.
The integer ALU decoder also applies operand width uniformly, including 32-bit
flags and the legacy AH/CH/DH/BH register encoding. These were required for both
musl startup and correct pathname pointers.

Verified on the build host with `/tmp/rfs-full`:

    ./native/mini native/tests/alu.elf
    sh native/tests/dynamic-smoke.sh
    sh native/tests/busybox-smoke.sh

The passing set is dynamic BusyBox `cat`, `true`, `false`, and static BusyBox
`echo`, `cat`, `ls /`; all check output and exit status. Dynamic `echo` and `ls`
are not yet correct, and neither dynamic nor static `id`/`sh -c` is a supported
path yet. This branch is not merged to `main` and is not in the APK.

## Current limits, on purpose

- `mini` is x86_64-only. `a64mini` is a minimal experimental AArch64
  interpreter; it starts hand-written static ELFs and a narrow static-musl
  `write`/`open`/`read` path, but not general musl/glibc, and has no Android
  integration.
- the instruction decoder is still sparse. It covers the instructions reached
  by the current tests, not a full x86_64 ISA.
- the guest image is still mapped RWX. W^X, a soft-MMU and per-guest VMA
  permissions come with N2/N5.
- the path layer is a root-scoped prefix plus `realpath` hardening, not a VFS;
  there is still no inode table, mount table or full `openat2` resolve policy.
- no process model, signals or PTY. There is a single guest cwd, not one per
  process. `mmap` has private snapshots and shared file mappings, but no COW,
  page-cache model, anonymous shared mapping or enforced page permissions.
- no Android integration. `mini` has only run on the build host; there is no
  device or emulator result to report, and none should be claimed.
- the host `write`/`read` implementations stand in for the syscall layer; guest
  code still cannot call the host kernel itself.

The next gate is N3.2: grow the AArch64 syscall/decoder set toward mmap/heap
and a real static musl program, then COW and enforced `mprotect`, then Android
integration. Android integration remains N5; none of these host results are
device results.
