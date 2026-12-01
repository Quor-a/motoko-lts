# mkernel M0

A first **userspace syscall kernel** for Motoko. It does not boot a Linux kernel and does not use QEMU.

The guest ELF runs on the host CPU directly. A parent tracer stops it at syscall
boundaries, rewrites handled calls to `-1`, and services them in the parent. The
result is written back into the guest's registers on syscall exit.

This is deliberately a prototype, not a security boundary.

## Scope

- `open`, `openat`, `read`, `write`, `close`, `fstat`, `getcwd`, `chdir`.
- Guest paths are lexically folded, mapped under `MOTOKO_GUEST_ROOT`, resolved
  with `realpath`, and prefix-checked. Targets outside the root are denied.
- Guest fds are synthetic (`100+`); host fds stay in the kernel table.
- Guest memory is read/written with `PTRACE_PEEKDATA`/`POKEDATA`; this avoids a
  dependency on `process_vm_readv`.
- Unhandled syscalls pass through unchanged.

## Build / test

```sh
make -C kernel/mkernel
sh kernel/mkernel/tests/smoke.sh
```

Expected:

```text
hello from guest rootfs
outside denied: 3
dotdot denied: 3
```

`tests/smoke.sh` compiles a static glibc `cat`, creates a temporary guest root,
and checks normal read plus symlink/`..` escape rejection.

## Not done

File-backed `mmap`, COW, signals, threads, a real VFS, a PTY, networking,
AArch64 syscall layouts, dynamic linking. See
`docs/appine-kernel-reverse-engineering.md` for the staged plan.
