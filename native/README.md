# Motoko native runtime prototype

This directory is the build-host lab for the staged runtime described in
`docs/native-runtime-roadmap.md`. It is not installed in the APK and it does not
replace proot.

`mini` is a deliberately narrow x86_64 interpreter. It loads one static ELF
`PT_LOAD`, decodes only the instructions used by `tests/hello.S`, and implements
`write` and `exit` in Motoko's own syscall entry. The guest never executes a host
syscall and is never `execve`d.

```bash
make
make run
```

Expected:

```text
native hello from Motoko interpreter
mini: guest exited 0
```

Current limits, on purpose:

- x86_64 host only; no aarch64 backend yet.
- no libc, no stack initialization, no `mmap`/`brk`/file syscalls.
- guest image is mapped RWX; W^X and soft-MMU come later.
- the `write` handler uses the host for output; that is the syscall layer's
  implementation, not guest code calling the host.

The next gate is a Linux-shaped initial stack plus a static musl `hello`, then a
path-scoped `openat`/`read`.
