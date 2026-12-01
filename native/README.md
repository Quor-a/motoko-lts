# Motoko native runtime prototype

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
`mprotect`, `brk`, `mmap`/`munmap` (anonymous only), `arch_prctl`
(`ARCH_SET_FS` / `ARCH_GET_FS`), `set_tid_address`, `set_robust_list`, `futex`,
`rseq`, `openat`/`open`, `close`, `lseek`, `fcntl`, `fstat`, `stat`/`lstat`,
`newfstatat`, `getdents64`, `uname`, `getuid`/`geteuid`/`getgid`/`getegid`,
`getpid`/`getppid`/`gettid` and `exit`/`exit_group`. `futex` is a
single-threaded stub: it does not block and it clears a waiting lock so the
prototype can make progress; it is not a real futex implementation.

## N2 second slice: fd table, directory traversal and stat

Guest fds 0/1/2 map to the host stdin/stdout/stderr. `openat`/`open` assign
fds 3..15, remember the host path of each descriptor, and
`read`/`write`/`writev`/`close`/`lseek`/`fcntl` go through that table. Absolute
guest paths are prefixed with `MOTOKO_GUEST_ROOT`; dirfd-relative paths are
resolved against the opened descriptor's path; `..` components are rejected
before the host is called.

`newfstatat`/`fstat`/`stat`/`lstat` translate a guest `struct stat`, and
`getdents64` runs the host directory read through the guest fd. Before a host
open/stat, `realpath` resolves the path and requires the real target to remain
under `MOTOKO_GUEST_ROOT`; `lstat` deliberately checks the parent without
following the final symlink. Thus an in-root symlink is usable while a link
whose target is `/etc` is rejected. `mmap` now supports anonymous private
mappings in a guest VMA arena; file-backed mappings are not implemented. The decoder has enough integer, 16-bit, and byte-width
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

## Current limits, on purpose

- x86_64 host and x86_64 guest only; there is no aarch64 backend yet.
- the instruction decoder is still sparse. It covers the instructions reached
  by the current tests, not a full x86_64 ISA.
- the guest image is still mapped RWX. W^X, a soft-MMU and per-guest VMA
  permissions come with N2/N5.
- the path layer is a root-scoped prefix plus `realpath` hardening, not a VFS;
  there is no inode table, mount table, `readlink` or `openat2` yet.
- no process model, signals, PTY or working-directory model (`chdir`/`getcwd`).
- no Android integration. `mini` has only run on the build host; there is no
  device or emulator result to report, and none should be claimed.
- the host `write`/`read` implementations stand in for the syscall layer; guest
  code still cannot call the host kernel itself.

The next gate is N2.5: `openat2`/`readlink`, `chdir`/`getcwd`, a real static
`cat`/`echo` command set, and then the same path layer on aarch64. Android
integration remains N5; none of these host results are device results.
