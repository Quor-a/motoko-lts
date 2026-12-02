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

## 对象存储（rootfs 只读层）

`MOTOKO_OBJSTORE=<container.mobj>` 设置后，`mk` 惰性加载一个对象容器，把
rootfs 抽象成**内存节点表 + 对象句柄**。guest 路径只在节点表里解析，
`openat` 命中的只读文件不再拼接宿主路径、不再走 `realpath` 前缀校验；
宿主只提供"按对象偏移读字节"这一个原语（`mkobj_read`）。

- 容器格式与实现：`kernel/mk/objstore.{h,c}`（Motoko 自己的格式，
  `.mobj`，节点记录 256 字节 + 对象数据区）。
- 打包工具：`tools/mkobjstore.c`（`./tools/mkobjstore <root-dir> <out.mobj>`）。
- 可写挂载点（`/tmp /workspace /root /home /dev /proc /sys /run /var /data
  /mnt /media /srv /opt /sdcard`）仍走宿主目录层；其余路径只读，写操作
  返回 `EROFS`，未命中返回 `ENOENT`。

构建机 AArch64 验收（对象存储打开时）：

```sh
make -C native a64mk
./tools/mkobjstore /tmp/motoko-guest-root /tmp/root.mobj
MOTOKO_OBJSTORE=/tmp/root.mobj MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root \
    ./native/a64mk native/tests/a64_cat.elf        # hello from object store
```

`a64_cat`/`a64_getdents`/`a64_stat`/`a64_cwd` 走对象存储退出 0；读容器外
路径返回 `ENOENT`（不会落到宿主 `/etc/passwd`）；`open(..., O_WRONLY)` 对
只读对象返回 `EROFS`。

## 明确没有做

- 对象存储目前是**只读快照**，写操作返回 `EROFS`；还没有页粒度 COW 或
  可写的对象层（可写数据暂时落在宿主可写挂载点）。
- 没有进程/线程/fork/exec、信号、PTY、netns、cgroup。
- 没有页粒度 COW、强制页权限、文件页缓存；`mmap` 是快照/共享映射的
  早期实现。
- 解释器是稀疏 x86_64；AArch64 另有 `native/a64mini.c`，已通过 `a64mk`
  共用这套 syscall 入口，但 `stat`/`mmap` 的 ABI 布局转换仍在其引擎路径。
- 不是安全沙箱；不要对外宣称隔离 uid 或隔离宿主。

## AArch64 engine shares this syscall entry

`native/a64mk` links `a64mini.c`, `mini.c` (engine-only) and this kernel. The
AArch64 engine fills a temporary `cpu` and calls `mk_syscall` for syscalls whose
ABI layouts match (`read/write/openat/close/chdir/getcwd/...`). Calls with
architecture-specific layouts (`stat`, `statx`, `mmap`, `brk`) stay on their
engine path until explicit translation exists. This is a second consumer of the
same VFS/syscall entry, not a second kernel.
