# Motoko LTS 许可与来源说明

- 本项目自有的构建脚本、品牌层（`build/`、`overlay/`、`android/`、`docs/`）采用 MIT 许可。
- 镜像中的二进制程序来自 Ubuntu 24.04 LTS（noble）官方 arm64 软件仓库，
  各自遵循其原始许可证（GPL、LGPL、BSD、Apache-2.0、MIT 等）。
- “Motoko”是发行版名称，不代表对 Ubuntu 商标的任何主张；镜像为 Ubuntu 的
  衍生用户态（derivative），保留 `UBUNTU_CODENAME=noble` 以维持 apt 仓库兼容。
- 本项目不分发内核。运行时使用设备自带的 Android/Linux 内核。
