# Motoko LTS 架构说明

## 1. 定位

Motoko LTS 是 **Motoko 自己的 Linux 用户态**，跑在 Android 上：

```text
Android 应用（MoAgent）
  └─ proot（路径与 uid 映射，共享 Android 内核）
      └─ Motoko rootfs
          ├─ msh（默认 shell，/bin/sh 同一入口）
          ├─ bash（兼容 shell，不是系统本体）
          ├─ motoko pkg（原生 .mpk）
          ├─ /opt/compat/deb、/opt/compat/apk、/opt/compat/glibc
          └─ /usr/bin/mmk（用户态 ELF runner）
```

Ubuntu / Debian / Alpine 不参与系统身份：`/etc/os-release` 写 `ID=motoko`，默认 shell 是 `msh`，包管理器是 `motoko pkg`。外部格式只落在 `/opt/compat`。

## 2. 启动链路

1. Android `Bootstrap` 把 ABI 对应的 `motoko-rootfs-*.tar.xz` 解到应用私有目录。
2. `Bootstrap` 安装 proot，应用以自身 UID 启动 proot；`-0` 只做 proot 内部 uid 映射，不获取 Android root。
3. rootfs 内 `/usr/bin/msh` 进入 Motoko 环境；`/bin/sh` 指向 `msh`。
4. `motoko` CLI 统一分发 `pkg`、`compat`、`kernel`、`shell`、`doctor` 等命令。

## 3. 身份与命令面

| 项 | 值 |
|---|---|
| 系统 ID | `motoko` |
| 默认 shell | `msh` |
| 兼容 shell | `/bin/bash` |
| 包管理器 | `motoko pkg` |
| 包格式 | 原生 `.mpk`；`.deb` / `.apk` 兼容 |
| 外部库 | `/opt/compat/glibc/<arch>` |

`apt`、`apt-get`、`dpkg`、`dpkg-query`、`apk` 都是兼容入口：只转发到 `motoko compat`，不接管系统。

## 4. glibc 兼容运行库

- `/opt/compat/glibc/x86_64` 与 `/opt/compat/glibc/aarch64` 各带 loader、libc、libm、libpthread、libdl、librt、libresolv、libutil、libanl、libnss、libgcc_s；arm64 另带 libstdc++。
- `motoko compat glibc run <binary>` 直接调用对应 loader，并用 `--library-path` 指向兼容库目录。
- `motoko compat deb run <cmd>` 在 deb 兼容域里找二进制，再走同一个 glibc loader。
- 这只服务外部二进制；Motoko 自身的 `/bin/sh`、`msh`、`motoko pkg` 不依赖这套 glibc。

## 5. MoKernel（用户态 ELF cell runner）

`mmk` 不是 Linux 内核，不安装内核模块，也不虚拟化 syscall。它做的是：

1. 读取 ELF64，解析 `PT_LOAD` / `PT_DYNAMIC`。
2. `mmap` 映像，复制 `p_filesz`，按 `p_memsz` 清 BSS，设置段权限。
3. 应用 `RELATIVE`、`IRELATIVE`、`RELR` 重定位。
4. 构造 `argc / argv / envp / auxv` 初始栈，清零 `%rdx`（x86_64）或 `x0`（aarch64）的 `rtld_fini` 槽。
5. 直接 `jmp` 到 ELF entry，不调用 `execve`。

支持静态 `ET_EXEC` 与 static-pie `ET_DYN`；带 `PT_INTERP` 的动态 ELF 明确拒绝，提示改用 glibc 兼容运行库。

## 6. 边界

- Android 无 root 不能替换 Linux 内核；`mmk` 是用户态执行器，不是内核替代品。
- `msh` 目前是 Motoko 入口层，交互解析仍借 bash。
- `.deb` / `.apk` 兼容安装不等于 `motoko pkg`；兼容域里的 ELF 需要显式选择 glibc 或 `mmk` 执行路径。
