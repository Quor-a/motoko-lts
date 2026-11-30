# Motoko LTS Android App

一个直接把 Motoko LTS arm64 rootfs 跑起来的安卓 App，不依赖 Termux，也不要求设备 root。

## 架构

```
APK assets
 ├── motoko-rootfs.tar.xz       交叉组装好的 arm64 用户空间 rootfs
 └── proot/                     Android arm64 交叉编译的 PRoot 运行层
      ├── proot
      ├── loader               静态 aarch64 loader
      └── lib/{libtalloc,libandroid-shmem}.so

首次启动
  assets → filesDir/motoko/rootfs    Java 解包（XZ + tar，保留符号链接/权限）
  assets → filesDir/motoko/proot     chmod 700，供 exec

运行命令
  proot --kill-on-exit --link2symlink -0
        -r filesDir/motoko/rootfs
        -b /proc -b /dev -b /sys -b /storage/emulated/0:/sdcard
        /bin/bash -lc "<命令>"
```

- **单一 rootfs**：直接使用 `motoko-lts-3.0-arm64.tar.xz`，一个 bash、一个 `motoko pkg`。
- **无 qemu**：手机本身就是 arm64，rootfs 与设备同架构，只做路径/权限翻译。
- **targetSdk 28**：保留 `exec` 应用私有目录的旧行为，这是免 root 运行 PRoot 的关键。
- **PRoot 交叉编译**：APK 内是 Android bionic 的 arm64 PRoot（Termux 构建链产物），不是 x86 模拟器。

## 构建

需要 Android SDK build-tools 34、JDK 17。

```bash
# 1. 准备 rootfs 资产（从 GitHub Release 拉取）
mkdir -p app/src/main/assets
curl -fL -o app/src/main/assets/motoko-rootfs.tar.xz \
  https://github.com/Quor-a/motoko-lts/releases/download/v3.0/motoko-lts-3.0-arm64.tar.xz

# 2. 准备 proot 资产（见 tools/fetch-proot.sh）
tools/fetch-proot.sh

# 3. 构建 debug APK
ANDROID_SDK_ROOT=$HOME/android-sdk JAVA_HOME=/path/to/jdk17 ./build-apk.sh
```

产物：`build/motoko-lts-app-debug.apk`。

当前版本：versionCode 4，versionName 3.0.1。

## 模拟器实测（2026-11-30）

在 x86_64 Android 10（API 28）软件模拟器上安装并启动，修复了两个问题：

1. `classes.dex` 原来打进 `dex/classes.dex`，Android 只认 APK 根目录的 `classes.dex`，会报 `INSTALL_FAILED_INVALID_APK: code is missing`；已改为根目录。
2. 升级安装时 `proot/` 已存在就不会覆盖，导致旧 PRoot 被继续使用；现在按 `PROOT_VERSION` 清理重装。

已通过：APK 安装、Activity 启动、首次解包、命令控制台点击、`/sdcard` 权限流程。

模拟器是 x86_64，无法执行 APK 里的 arm64 PRoot；PRoot 5.1.107 的 x86_64 分支在 Android 模拟器上执行非 bionic 子进程会触发 `IS_IN_SYSENTER` 断言。因此 arm64 真机上的 PRoot 执行仍需真机验收。

## 当前能力与限制

- 已实现：首次解包、PRoot 启动、命令执行、输出滚动、外置存储 `/sdcard` 绑定。
- 终端是命令控制台（管道 stdin/stdout），不是完整 PTY；`vim`、`top` 这类强交互程序需要下一步接原生 `openpty`。
- 首次启动解包约 1–2 分钟，之后直接进系统。
- 真机安装前需允许「安装未知来源应用」；APK 使用 debug 签名。
