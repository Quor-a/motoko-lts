# mk：Motoko 的用户态 syscall 内核（M1）

`mk` 不是 Linux kernel，也不是 QEMU。它和 `native/mini.c` 里的 x86_64
解释器一起构成一个**进程内**运行时：

```text
guest ELF
  -> native/mini.c        取指、解码、访存、把 syscall 交给内核
  -> kernel/mk/kernel.c   fd 表、guest 路径、rootfs 门禁、syscall 语义
```

guest 不 `execve`，不跑宿主 syscall；`syscall` 指令直接进入
`mk_syscall(cpu *)`。

## 边界

- `native/mini.c` 只负责 CPU：解码、寄存器、guest 内存映射、`step`。
- `kernel/mk/kernel.c` 负责 syscall：`openat/open/read/write/writev/close/
  lseek/fstat/stat/lstat/statx/getdents64/getcwd/chdir/fchdir/readlink/
  mkdir/rmdir/unlink/rename/symlink/link/access/mmap/brk/futex/...`。
- `native/mini.h` 是两个编译单元之间的接口：`cpu` 状态和 guest 访存原语。
- guest 指针先经过 `guest_ptr` 的 VMA 范围检查，内核不会把 guest 地址直接
  当宿主地址解引用（解释器自身仍与宿主同进程，这不是硬件隔离）。

## 为什么不是 ptrace

`kernel/mkernel` 是 M0 诊断原型：用 `PTRACE_SYSCALL` 截宿主子进程，适合
验证路径门禁，但它依赖宿主 ptrace，不能作为 Android 产品路径。
`mk` 走的是 Appine 同类的进程内模型：guest 指令由解释器执行，syscall 由
本文内核直接服务。没有 VM，没有 QEMU，没有 ptrace 运行时依赖。

## 构建与回归

```sh
make -C native mini
mkdir -p /tmp/motoko-guest-root/dir1
printf 'hello from guest rootfs\n' > /tmp/motoko-guest-root/hello.txt
printf 'nested\n' > /tmp/motoko-guest-root/dir1/nested.txt
ln -sfn hello.txt /tmp/motoko-guest-root/alias
ln -sfn /etc /tmp/motoko-guest-root/outside
MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./native/mini native/tests/cat.elf /hello.txt
MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./native/mini native/tests/ls.elf /
MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./native/mini native/tests/symlink.elf
```

构建机已验证 `hello`、静态 musl `cat`、`ls`、`relopen`、`cwdread`、
`symlink`、`openat2`、`statx`、`mmapfile`、`sharedmap`、`mremap`、`statfs`、
`pipe`、`fsops` 均退出 0；`/outside -> /etc` 被拒绝。

## 明确没有做

- rootfs 仍是 `MOTOKO_GUEST_ROOT` 宿主目录，不是 Appine 式对象存储；
  宿主路径由 guest 路径拼接后做 `realpath` 前缀校验，结构上仍可被未来
  的宿主侧改动影响。
- 没有进程/线程/fork/exec、信号、PTY、netns、cgroup。
- 没有页粒度 COW、强制页权限、文件页缓存；`mmap` 是快照/共享映射的
  早期实现。
- 解释器是稀疏 x86_64；AArch64 另有 `native/a64mini.c`，尚未共用这套
  kernel 接口。
- 不是安全沙箱；不要对外宣称隔离 uid 或隔离宿主。

## AArch64 engine shares this syscall entry

`native/a64mk` links `a64mini.c`, `mini.c` (engine-only) and this kernel. The
AArch64 engine fills a temporary `cpu` and calls `mk_syscall` for syscalls whose
ABI layouts match (`read/write/openat/close/chdir/getcwd/...`). Calls with
architecture-specific layouts (`stat`, `statx`, `mmap`, `brk`) stay on their
engine path until explicit translation exists. This is a second consumer of the
same VFS/syscall entry, not a second kernel.
