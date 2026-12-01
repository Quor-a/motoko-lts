# Motoko host bridge (M2)

This is the boundary between the in-process guest kernel (`kernel/mk`) and
the Android framework.  It is **not** a new kernel and **not** a sandbox.

```text
guest ELF
  -> native/mini.c                 x86_64 interpreter
  -> kernel/mk/kernel.c            syscall 500 "motoko host ABI"
  -> kernel/host/host.c            default libc provider or registered provider
  -> android-app/.../host_jni.c    JNI provider
  -> HostApi.nativeDispatch()      Java framework calls
  -> Binder / Android system services
```

## Guest ABI

Linux syscall number `500` is reserved for Motoko host calls.  It is not a
Linux syscall and must not be confused with one.

```text
rax = 500
rdi = op
rsi = NUL-terminated request (max 255 bytes)
rdx = guest response buffer
r10 = response capacity (clamped to 4096)
return = bytes written, or -errno
```

Operations:

Both CPU engines use the same semantics:

- x86_64: `rax=500`, `rdi/rsi/rdx/r10`.
- AArch64: `x8=500`, `x0/x1/x2/x3`.

| op | name | request | response |
|---|---|---|---|
| 0 | info | ignored | `sysname=...`, `machine=...`, `uid=...` |
| 1 | clock | ignored | `realtime_ns=...`, `monotonic_ns=...` |
| 2 | random | byte count | lowercase hex |
| 3 | android | `action[:query]` | `HostApi.call` text |

The kernel copies the request through `guest_str` and the response through
`guest_ptr`; it never passes a guest pointer to the host provider.  The
provider receives only bounded C strings.

## Providers

`kernel/host/host.c` contains the default provider used by build-host tests:

- `info` uses `uname(2)` and `getuid(2)`;
- `clock` uses `clock_gettime(2)`;
- `random` uses `getrandom(2)` (on Android, the `__NR_getrandom` syscall);
- `android` returns `-ENOSYS` because there is no framework on a Linux host.

`host_jni.c` registers a JNI provider.  It caches a global `HostApi` class
reference and the static `nativeDispatch(int, String)` method.  If a call
arrives on a native thread that is not attached, the provider attaches it,
then detaches it after the call.  Java exceptions are cleared and reported
as `-EIO`, never silently treated as success.

## Build and verify (build host)

```sh
make -C native mini tests/hostcall.elf
MOTOKO_GUEST_ROOT=/tmp/motoko-guest-root ./native/mini native/tests/hostcall.elf
```

The x86_64 guest probe calls `info`, `clock`, `random(16)` and
`android("battery")`. On the build host the first three return text and the
last returns `-ENOSYS`; the probe exits 0 only if that contract holds.

The AArch64 twin is `native/tests/a64_hostcall.elf`:

```sh
make -C native a64mini
make -C native a64hostcall \
  A64_ASM_CC=$ANDROID_SDK/ndk/29.0.14206865/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android24-clang
```

It proves the host ABI is not x86_64-only; it does not prove the AArch64
engine is ready for an APK user space.

Android library build (NDK 29, both ABIs):

```sh
TC=$ANDROID_SDK/ndk/29.0.14206865/toolchains/llvm/prebuilt/linux-x86_64/bin
$TC/aarch64-linux-android24-clang -shared -fPIC -O2 \
  -Iandroid-app/app/src/main/cpp \
  -o libmotoko_host.so android-app/app/src/main/cpp/host_jni.c kernel/host/host.c
```

The APK build script does this automatically and packages
`lib/arm64-v8a/libmotoko_host.so` and `lib/x86_64/libmotoko_host.so`.

## Device probe

`android_api` action `native` calls `NativeHost.probe`, which runs the full
C -> JNI -> Java -> C path and returns text:

```text
native info
native clock
native random:16
native android:battery
```

This is the first thing to run on a real device.  A successful `native info`
proves the library is loaded and the provider is registered.  It does **not**
prove that a guest can use syscall 500 inside the APK, because the current
APK still runs the existing execution layer; `kernel/mk` is not yet wired
into the Android app's guest entry point.

## Security boundary

- Request max 255 bytes, response max 4096 bytes.
- Only four op codes; `android` requests go through the same action allowlist
  as `HostApi.call`.
- No guest path, host path, file descriptor, or host pointer crosses JNI.
- `setting` writes still require Android permission; `SecurityException` is
  returned as text, not converted into a fake success.
- This is not a security sandbox.  The native library and the app share the
  same uid and process.  Do not claim otherwise.

## Still missing

- The x86_64 `mk` kernel is a build-host prototype; the APK does not run it.
- The AArch64 interpreter (`native/a64mini.c`) does not yet share
  `kernel/mk`; an Android guest path needs that unification first.
- No process/thread/fork/exec, signals, PTY, netns or cgroup in `mk`.
- No instrumented device test for `android_api native`.
