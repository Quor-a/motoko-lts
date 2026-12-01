# 构建说明

## 环境

- Linux x86_64 构建主机。
- JDK 17、Android SDK；本仓库默认路径：
  - `JAVA_HOME=/usr/lib/jvm/java-17-openjdk-amd64`
  - `ANDROID_SDK_ROOT=/home/user/android-sdk`
- 可选：Android NDK（交叉编译 aarch64 `mmk` 与测试程序）。

## 构建 APK

```bash
cd android-app
JAVA_HOME=/usr/lib/jvm/java-17-openjdk-amd64 \
ANDROID_SDK_ROOT=/home/user/android-sdk ./build-apk.sh
```

产物：

```text
android-app/build/motoko-lts-app-debug.apk
```

## rootfs 资产

应用只从 `app/src/main/assets/` 读取 ABI 对应的 rootfs：

```text
motoko-rootfs-x86_64.tar.xz
motoko-rootfs-arm64.tar.xz
```

两个构建目录：

```text
.build/motoko-x86/rootfs   # x86_64
.build/alpine/rootfs       # aarch64（目录名保留，内容为 Motoko rootfs）
```

重新打包：

```bash
A=android-app/app/src/main/assets
tar -cJf "$A/motoko-rootfs-x86_64.tar.xz" -C .build/motoko-x86/rootfs .
tar -cJf "$A/motoko-rootfs-arm64.tar.xz"   -C .build/alpine/rootfs .
```

`ROOTFS_VERSION` 在 `Bootstrap.java`；变更 rootfs 内容后必须同步递增，否则已安装应用会继续使用旧 rootfs。

## MoKernel

主机 x86_64：

```bash
cd kernel
gcc -O2 -static-pie -o mmk mmk.c entry_x86_64.S
gcc -O2 -static -no-pie -o hello-static hello_static.c
gcc -O2 -static-pie -o hello-static-pie hello_static.c
```

aarch64（NDK）：

```bash
CC=$ANDROID_SDK_ROOT/ndk/29.0.14206865/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android24-clang
$CC -O2 -static -no-pie -Wl,--image-base=0x100000000 -o mmk-arm64-high mmk.c entry_aarch64.S
$CC -O2 -static -no-pie -o hello-arm64-exec hello_static.c
```

arm64 的 `mmk` 固定在高地址（0x100000000），避免和测试/业务 ET_EXEC（通常 0x400000）冲突。

## Native runtime prototype (development only)

The staged runtime lab lives in `native/`. It is not part of the rootfs or the
APK. The first milestone is an x86_64 interpreter that runs one hand-written
static ELF without libc and handles only `write`/`exit`:

```bash
cd native
make run
```

## MoKernel syscall trace (development only)

`mmtrace` runs `mmk <guest>` under ptrace on the build host and logs every syscall
entry/exit. It is not installed in the rootfs and is not a runtime component.

```bash
cd kernel
gcc -O2 -static -o mmtrace mmtrace.c
./mmtrace ./hello-static
```

## glibc 兼容树

```text
.build/glibc-compat/x86_64
.build/glibc-compat/aarch64
```

安装到 rootfs：

```text
/opt/compat/glibc/x86_64
/opt/compat/glibc/aarch64
```

`motoko compat glibc` 按 `uname -m` 选择目录与 loader。

## 验证

```bash
# x86_64 主机
./mmk ./hello-static
./mmk ./hello-static-pie

# aarch64（qemu-user-static）
qemu-aarch64-static ./mmk-arm64-high ./hello-arm64-exec
qemu-aarch64-static -L .build/glibc-compat/aarch64/usr/lib/aarch64-linux-gnu \
  .build/glibc-compat/aarch64/usr/lib/aarch64-linux-gnu/ld-linux-aarch64.so.1 \
  --library-path .build/glibc-compat/aarch64/usr/lib/aarch64-linux-gnu \
  .build/glibc-compat/aarch64/bin/glibc-printf 'arm64 glibc ok\n'
```
