# Motoko LTS 1.0 (arm64)

Android 上的 Linux 发行版用户态：Ubuntu 24.04.5 LTS (noble) 底座，proot 运行，无需 root。
**本版本不内置开发工具链**（无 gcc/g++/make/gdb/python3），需要时 `motoko pkg install build-essential python3`。

## 资产

| 文件 | 说明 |
|---|---|
| `motoko-lts-1.0-arm64.tar.xz` | arm64 rootfs，xz 压缩 |
| `.sha256` | 镜像校验和 |
| `.json` | 命令数、包数、大小、构建时间 |
| `install.sh` | Termux 安装器（自动校验 + 解包 + 装启动器） |
| `termux-launcher.sh` | proot 启动器（伪 root、/sdcard、DNS、link2symlink） |
| `verify.txt` | 构建验证记录 |

## 安装

```bash
pkg install -y proot tar zstd curl
bash install.sh https://<本 Release 资产地址>/motoko-lts-1.0-arm64.tar.xz
motoko info
motoko cmd check
```

## 校验

```bash
sha256sum -c SHA256SUMS
```
