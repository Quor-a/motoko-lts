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
`mprotect`, `brk`, `mmap`/`munmap` (anonymous and private file), `arch_prctl`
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
resolved against the opened descriptor's path; `..` components are rejected
before the host is called.

`newfstatat`/`fstat`/`stat`/`lstat` translate a guest `struct stat`, and
`getdents64` runs the host directory read through the guest fd. Before a host
open/stat, `realpath` resolves the path and requires the real target to remain
under `MOTOKO_GUEST_ROOT`; `lstat` deliberately checks the parent without
following the final symlink. Thus an in-root symlink is usable while a link
whose target is `/etc` is rejected. `mmap` now supports anonymous private
mappings and read-only private file snapshots in a guest VMA arena; shared
mappings, writeback and COW are not implemented. The decoder has enough integer, 16-bit, and byte-width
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

`mmap` now accepts `MAP_PRIVATE` file mappings as well as anonymous ones. It
allocates anonymous host memory and fills it with `pread` from the guest file
descriptor; a short file leaves a zero-filled tail. This is a read-only private
snapshot, not a real page cache: `MAP_SHARED`, writeback and COW are rejected or
not modelled. `mprotect` still returns success without enforcing page
permissions.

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

## Current limits, on purpose

- x86_64 host and x86_64 guest only; there is no aarch64 backend yet.
- the instruction decoder is still sparse. It covers the instructions reached
  by the current tests, not a full x86_64 ISA.
- the guest image is still mapped RWX. W^X, a soft-MMU and per-guest VMA
  permissions come with N2/N5.
- the path layer is a root-scoped prefix plus `realpath` hardening, not a VFS;
  there is still no inode table, mount table or full `openat2` resolve policy.
- no process model, signals or PTY. There is a single guest cwd, not one per
  process. `mmap` has private file snapshots but no shared mappings, writeback,
  COW or enforced page permissions.
- no Android integration. `mini` has only run on the build host; there is no
  device or emulator result to report, and none should be claimed.
- the host `write`/`read` implementations stand in for the syscall layer; guest
  code still cannot call the host kernel itself.

The next gate is N2.9: COW/writeback and enforced `mprotect`, then a small
aarch64 interpreter check and Android integration. Android integration remains
N5; none of these host results are device results.
