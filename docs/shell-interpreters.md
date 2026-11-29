# Ubuntu 24.04 LTS 的 shell 与解释器分析（对照 Motoko LTS）

## 分析对象与方法

- 官方参考：`ubuntu-base-24.04.5-base-arm64.tar.gz`（cdimage.ubuntu.com，29 MB gzip）
- 方法：只解包 `var/lib/dpkg/status` 读取包清单与版本，不把 base 用作构建输入（Motoko 仍走自研 bootstrap）
- 官方 base 共 **91 个包**

## 官方 base 里到底有什么

| 角色 | 包 | 版本 | 说明 |
|---|---|---|---|
| POSIX shell | dash | 0.5.12-6ubuntu5 | `/bin/sh` 指向它 |
| 交互 shell | bash | 5.2.21-2ubuntu4 | 系统默认登录 shell |
| awk 解释器 | mawk | 1.3.4.20240123-1build1 | Ubuntu 默认 awk，不是 gawk |
| Perl 运行时 | perl-base | 5.38.2-3.2ubuntu0.4 | 最小运行时，非完整 perl |
| 流编辑器 | sed | 4.9-2ubuntu0.24.04.1 | 文本处理核心 |

**官方 base 明确没有**：python3、python3-minimal、gawk、bc、zsh、ksh、tcsh、lua、busybox。
也就是说，Ubuntu 24.04 base 的“解释器全家桶”就是 **bash + dash + mawk + perl-base + sed**，其中真正的语言解释器只有 mawk 和 perl-base。

## Motoko 1.8 对齐情况

| 组件 | ubuntu-base 24.04 | Motoko 1.8 (lean) | 状态 |
|---|---|---|---|
| bash | 5.2.21 | 5.2.21 | 一致 |
| dash（/bin/sh） | 0.5.12 | 0.5.12 | 一致 |
| mawk（awk/nawk） | 1.3.4 | 1.3.4 | 一致 |
| perl-base | 5.38.2 | 5.38.2 | 1.8 补齐 |
| sed | 4.9 | 4.9 | 一致 |
| python3 | 无 | 无（按“不内置开发工具”策略） | 一致 |
| gawk / bc / zsh | 无 | 无 | 一致 |

结论：**Motoko 1.8 的 shell 与解释器集合与 ubuntu-base 24.04 完全对齐**；多出来的只是 bash 交互层（readline、bash-completion、Motoko bashrc），这些不增加解释器种类。

## bash 能力矩阵（1.8 实测）

`motoko interp` 会逐项探测：

- 数组、`[[ ]]` 与 `=~` 正则
- 进程替换 `<(...)`、here-string `<<<`
- `mapfile`/`readarray`
- 花括号展开、扩展 glob `extglob`
- 行编辑/历史/补全（readline + bash-completion 136 条规则）

## 设计取舍

1. **`/bin/sh` 保持 dash**：POSIX 脚本走 dash，bash 扩展不污染系统脚本，这是 Debian/Ubuntu 的既定约定。
2. **perl-base 是运行时，不是开发工具链**：它不带编译器、不带 CPAN 客户端；需要完整 perl 或编译模块时 `motoko pkg install perl`（会带回 58 MB 的 perl 全家桶）。
3. **不预装 python3**：ubuntu-base 也没有；用户明确要求不内置开发工具，需要时 `motoko pkg install python3`。
4. **awk 保持 mawk**：与 Ubuntu 默认一致；需要 gawk 特性时 `motoko pkg install gawk`。
5. **体积代价**：perl-base 约 8.1 MB 解包，压缩后约 1–2 MB；换来与官方 base 的解释器对齐。

## 复现

```bash
motoko interp          # 版本 + bash 能力矩阵 + 缺失提示
motoko shell           # 交互层（readline/补全/别名/提示符）自检
```
