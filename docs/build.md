# 构建说明

## 环境要求

- **构建主机**：x86_64 或 arm64 的 Linux（推荐 Ubuntu 24.04 LTS；22.04 亦可，脚本会自动补一套新 glibc 给 proot 用）。
- **不需要 root**：默认走 proot + qemu-user-static 交叉构建；若主机本身就是 arm64 且以 root 运行，脚本自动改用 chroot（更快）。
- **磁盘**：工作目录预留 1.5 GiB（下载的 deb 约 100 MB + 解包后约 430 MB + 打包临时文件）。
- **网络**：需要访问 `ports.ubuntu.com`（arm64 软件包）与 `archive.ubuntu.com`（仅当宿主机缺 ubuntu 归档密钥时取一次 keyring）。

## 一条命令

```bash
./build/build.sh all
```

分阶段执行便于调试：

```bash
./build/build.sh base       # 自研组装 rootfs（bootstrap.sh：解析清单→下载→解包→建库→骨架）
./build/build.sh image      # 品牌 overlay、命令清单、裁剪缓存、打包
```

常用变量：

```bash
WORK=/data/motoko-build ./build/build.sh all     # 自定义工作目录
MIRROR=https://mirrors.tuna.tsinghua.edu.cn/ubuntu-ports ./build/build.sh base
PROFILE=full ./build/build.sh all                # 全量档：完整 vim 运行时（+60MB）
ZSTD_LEVEL=19 JOBS=8 ./build/build.sh image      # 更小体积（更慢）
EXTRA_LISTS=build/packages.optional/dev-toolchain.list ./build/build.sh all  # 需要工具链的变体
```

## 构建做了什么

1. **自研组装**（`build/bootstrap.sh`）：不使用任何预构建发行版 rootfs。在宿主机建一个隔离的 apt 工作区（自带 sources.list 与官方归档密钥、空的 dpkg status），把 `build/packages/*.list` 当作种子清单，解析出完整依赖闭包后 `apt-get install -d` 只下载 deb；随后逐个 `dpkg-deb -x` 解包，并由 `offline-install.py` 重建 `/var/lib/dpkg/status` 与 `info/`。
2. **生成 /etc 骨架**：从 base-passwd 的 master 生成 `passwd`/`group`/`shadow`，写 `hostname`、`hosts`、`resolv.conf`、`nsswitch.conf`、`fstab`、`profile`、`bash.bashrc`、`sources.list`、`machine-id`、`timezone`，建立 `/var/lib/dpkg/arch` 等目录（等价于 Debian 安装器与各包 postinst 的关键动作）。
3. **补命令**：种子清单分四组（`00-base` / `00-core` / `01-network` / `02-text-archive`）；`build/packages.optional/` 里的开发工具链默认不参与构建。
4. **品牌化**：`overlay/` 覆盖 `/etc/os-release`、`/etc/lsb-release`、`/etc/issue`、`/etc/motoko/*`、`/etc/profile.d/00-motoko.sh`、`/usr/bin/motoko`、自带的 `which`；补 `fd`、`nc`、`awk` 等 alternatives 软链。
5. **采集清单**：生成 `/usr/lib/motoko/command-manifest.txt`（命令总表）与 `packages.txt`（包与版本快照），写入构建时间与组装来源。
6. **裁剪与打包**：删掉 `var/lib/apt/lists`（约 200 MB 的索引缓存，首启 `apt update` 会重建），再 `tar --numeric-owner --sort=name | zstd -12`（主机无 zstd 时退回 `xz -6`），产出 `dist/motoko-lts-<ver>-arm64.tar.{zst,xz}`，同时写 `.sha256` 和 `.json` 元数据。

## 交叉构建的两个坑（脚本已处理）

1. **proot 版本**：proot ≤ 5.1 不认识 glibc 2.39 使用的 `faccessat2`，会让 `dpkg` 报
   `required read/write access to the dpkg database directory`。脚本固定使用 **proot 5.4**。
2. **seccomp 加速**：proot 的 seccomp 模式与 qemu-user 组合会导致 guest 直接退出（status 182）。
   脚本统一设置 `PROOT_NO_SECCOMP=1`，牺牲一点速度换稳定。

如果宿主机 glibc < 2.38（如 Ubuntu 22.04），proot 5.4 无法直接运行，脚本会下载 noble 的
`libc6` + `libgcc-s1`，用 `ld-linux-x86-64.so.2 --library-path` 拉起 proot，不影响产物。

## 校验产物

```bash
cd dist
sha256sum -c motoko-lts-1.6-arm64.tar.xz.sha256
cat motoko-lts-1.6-arm64.json      # 命令数、包数、大小、构建时间
```

镜像内自检（装到设备后）：

```bash
motoko cmd check     # 178 项基准命令逐条验证
motoko doctor        # 架构 / 伪 root / proc / DNS / apt / locale / 存储
```

## 安装到设备

```bash
# 方式 A：推到手机，在 Termux 里安装
adb push dist/motoko-lts-1.6-arm64.tar.xz /sdcard/Download/
# Termux 中：
bash install.sh /sdcard/Download/motoko-lts-1.6-arm64.tar.xz

# 方式 B：先传到任意 HTTPS 服务器，再用 URL 安装（安装器会自动取 .sha256）
bash install.sh https://example.com/motoko-lts-1.6-arm64.tar.xz
```

## 目录约定

```
WORK=/tmp/motoko-build
├── base/          # 下载的 base tarball 与 SHA256SUMS
├── rootfs/        # 构建中的根文件系统
└── tools/         # 构建期工具（proot、qemu-aarch64-static、libtalloc）
```

构建产物与工作目录互不影响，`rm -rf $WORK` 可随时重来。
