# Motoko LTS 命令与兼容对照

## 系统命令

| 命令 | 状态 | 说明 |
|---|---|---|
| `motoko info` | 可用 | 系统身份、架构、glibc、MoKernel |
| `motoko doctor` | 可用 | 身份、msh、bash、glibc、mmk、/sdcard 自检 |
| `motoko shell` | 可用 | 显示 msh；`motoko shell bash` 进 bash 兼容模式 |
| `motoko pkg ...` | 可用 | 原生 `.mpk` 包管理 |
| `motoko compat ...` | 可用 | deb / apk / glibc 兼容域 |
| `motoko kernel ...` | 可用 | 用户态 ELF 执行器状态、自检、运行 |
| `motoko run <ELF>` | 可用 | `motoko kernel run` 的简写 |

## 包管理

`motoko pkg` 子命令：

- `update` / `reindex`
- `search <词>`
- `info <包>`
- `install <包|.mpk|.deb|.apk>`
- `list`
- `remove <包>`
- `status`
- `build <目录>`
- `deb ...` / `apk ...`（转兼容域）

## 兼容命令

| 命令 | 行为 |
|---|---|
| `dpkg -i <deb>` | `motoko compat deb install` |
| `dpkg -l` | `motoko compat deb list` |
| `dpkg -s <包>` | `motoko compat deb info` |
| `dpkg -r <包>` | `motoko compat deb remove` |
| `dpkg-query -l/-s/-L` | 同上对应 |
| `apt install <deb>` | 本地 deb 兼容安装 |
| `apt list` | deb 兼容列表 |
| `apt show <包>` | deb 兼容信息 |
| `apt remove <包>` | deb 兼容卸载 |
| `apt update/search` | 转 `motoko pkg update/search` |
| `apk add <apk>` | apk 兼容安装 |
| `apk list/info` | apk 兼容列表/信息 |
| `apk del <包>` | apk 兼容卸载 |

## 外部二进制

| 类型 | 执行方式 |
|---|---|
| 静态 ELF64 `ET_EXEC` | `motoko kernel run <ELF>` |
| static-pie `ET_DYN` | `motoko kernel run <ELF>` |
| 带 `PT_INTERP` 的动态 ELF | `motoko compat glibc run <ELF>` |
| deb 兼容域里的命令 | `motoko compat deb run <命令>` |

## 已验证

- x86_64：glibc 2.39 loader 跑通 `glibc-hello`；`mmk` 跑通静态 ET_EXEC 与 static-pie；deb 安装/卸载/信息/`deb run` 跑通。
- aarch64：glibc 2.39 loader 在 qemu 下跑通 `glibc-printf`；`mmk`（高地址 ET_EXEC）在 qemu 下跑通静态 ET_EXEC。
- Android x86_64 模拟器：`motoko compat glibc selftest`、`motoko kernel test`、`motoko doctor` 在应用终端内跑通。
