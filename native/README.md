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
`puts` need: `read`, `write`, `writev`, `ioctl`, `mprotect`, `brk`,
`arch_prctl` (`ARCH_SET_FS` / `ARCH_GET_FS`), `set_tid_address`,
`set_robust_list`, `futex`, `rseq`, `openat`/`open`, `close`, `lseek` and
`exit`/`exit_group`. `futex` is a single-threaded stub: it does not block and
it clears a waiting lock so the prototype can make progress; it is not a real
futex implementation.

## N2 first slice: guest fd table and root-scoped paths

Guest fds 0/1/2 map to the host stdin/stdout/stderr. `openat`/`open` assign
fds 3..15, and `read`/`write`/`writev`/`close`/`lseek` go through that table.
Absolute guest paths are prefixed with `MOTOKO_GUEST_ROOT`; `..` components are
rejected before the host is called. This is a path prefix, not a complete VFS:
symlink hardening, `getdents64`, `newfstatat` and directory-relative opens are
still missing.

```bash
mkdir -p /tmp/motoko-guest-root
printf 'hello from guest rootfs\n' > /tmp/motoko-guest-root/hello.txt
musl-gcc -static -O2 -o tests/readpath.elf tests/readpath.c

MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./mini tests/readpath.elf /hello.txt
# hello from guest rootfs
# mini: guest exited 0

MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./mini tests/readpath.elf /../etc/passwd
# DENIED
# mini: guest exited 2
```

## Current limits, on purpose

- x86_64 host and x86_64 guest only; there is no aarch64 backend yet.
- the instruction decoder is still sparse. It covers the instructions reached
  by the current tests, not a full x86_64 ISA.
- the guest image is still mapped RWX. W^X, a soft-MMU and per-guest VMA
  permissions come with N2/N5.
- the path layer is a prefix check, not a VFS; symlink escape and directory
  relative opens are not hardened yet.
- no process model, signals, PTY or `getdents64`.
- no Android integration. `mini` has only run on the build host; there is no
  device or emulator result to report, and none should be claimed.
- the host `write`/`read` implementations stand in for the syscall layer; guest
  code still cannot call the host kernel itself.

The next gate is N2: a path-scoped `openat`/`read`/`close` table and a
root-directory mapping, then a static `cat`, `ls` or `echo` that never sees
Android's real `/data`.
