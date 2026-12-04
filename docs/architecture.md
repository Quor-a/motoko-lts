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

## 7. 墨语言化进度（谁真的是 mo 写的）

发行版的判定标准不是"装了个 mo 解释器"，而是**系统主路径由墨语言实现**。当前状态（rootfs 5.42）：

| 组件 | 实现 | 产物 | 状态 |
|---|---|---|---|
| init 守护进程（服务表、依赖排序、SIGHUP 增量重载、PID1 subreaper） | mo | `/usr/lib/motoko/bin/moinit` | 已完成（v8） |
| `motoko init` 控制面 `status/reload/stop/restart/list/enable/disable/logs` | mo | `motoko-mo` | 已完成 |
| `motoko boot`（幂等拉起 init） | mo | `motoko-mo` | 已完成 |
| `motoko info` | mo | `motoko-mo` | 已完成 |
| 多路复用器（窗口/分屏/布局/缩放/改名/持久化 state） | mo | `/usr/lib/motoko/bin/mux` | 已完成（v31） |
| shell 主体（交互入口 `/usr/bin/msh`） | mo | `/usr/bin/msh`（ELF，84KB） | 已完成：`;`/`&&`/`||`、管道、重定向、`1>&2`/`2>&1`、glob、登录环境；**复合语句 if/while/until/for/case、`{ }` 块、子 shell `( )`、break/continue、函数、`$( )`、`$(( ))`、`${var...}` 参数展开、`"$@"` 严格分词、trap EXIT、test/[、printf 也自己做** |
| `/bin/sh`（POSIX 兼容层） | bash（alpine 二进制） | `/bin/sh` → `/bin/bash` | 明确为兼容层：msh 不是 POSIX 解析器，镜像里所有 `#!/bin/sh` 脚本仍走 bash |
| `motoko pkg`（install 依赖闭包、remove、upgrade、repo/status/build、files/owner/verify，tar+gzip 真打包） | mo | `motoko-pkg` | 已完成（v3：DEPENDS + 版本比较 + 循环检测） |
| `motoko compat`（status/deb/apk/glibc/path，ar+tar+tar.gz+tar.xz 解包） | mo | `motoko-compat` | 已完成（含 xz 载荷） |
| SELinux 兼容层（MSP：模式/上下文/labels/审批与审计/策略） | mo | `motoko-mo selinux` | 已完成（17 个命令面，含类型白名单校验） |
| `motoko` 整机入口（分派/帮助/转发/shell 启动） | mo | `/usr/bin/motoko`（ELF 本体） | 已完成：不再有 bash 入口，帮助文本在 `/usr/share/motoko/help/*.txt`；旧脚本归档 `docs/legacy/motoko.bash` |
| `/usr/local/bin` 标准命令名（chcon/restorecon/matchpathcon/runcon/getenforce/setenforce/sestatus/selinuxenabled/ls -Z） | mo | shim `exec motoko-mo selinux` | 已完成；`msp-lib.sh` 已删除 |
| `motoko doctor`（14 项自检） | mo | `motoko-mo` | 已完成 |
| `motoko init deps`（依赖表 + 拓扑） | mo | `motoko-mo` | 已完成 |
| `motoko linux`（status/doctor/init/mounts/kernel，procfs+syscall） | mo | `motoko-mo` | 已完成 |
| `motoko kernel`（status/run/test，execve mmk） | mo | `motoko-mo` | 已完成 |
| `motoko data`（status/init/path/layout/usage，du/df 自算） | mo | `motoko-mo` | 已完成 |
| 26 个系统命令名（ls -Z / id -Z / uptime / locale / rish / systemctl / apt / apt-get / dpkg / dpkg-query / apk / tmux / mouser / mux / msh-mo / sysinfo + 8 个 selinux 名） | mo（busybox 式 argv[0] 分派） | symlink → `motoko-mo` | 已完成：脚本一个不剩 |

终端信封已由 msh 承载（rootfs 5.36 / APK 5.5.49）：`-lc` 多行脚本、`$?`/`$VAR` 展开、`export`/`export -p`（`declare -x K="V"`）、`declare -x`/`declare -f`、`NAME=VALUE` 赋值、`cd` 回写 `PWD`、`/proc/self/environ` 整块继承、glob 支持目录前缀并在 builtin 之前展开。`ShellRunner.shellEntry()` 现已优先 `/usr/bin/msh`，bash 只在 msh 缺失时兜底。
踩到的坑（都在环上验证过）：`str.mo` 里 `substr()` 的堆指针与 `strcat_i64()` 的 `[24]` 局部队列同名，mo2x 按变量名记维度 → 长度 ≥24 的字符串一律 `OOB` 退出（改名 `nbuf` 解决）；mo2x 的 `print/eprint` 用 stdio 且不 flush，管道下 `echo A; printf B` 输出成 `B A`（已全部 `fflush`）；`SH_ENV` 64 槽在继承父进程 environ 后装满，`HOME/PATH/SHELL` 全被丢弃（扩到 512）；glob 只 `dir_open(".")` 且排在 builtin 之后，`echo /tmp/*.log` 永远字面。

包管理器 v3（rootfs 5.38 / APK 5.5.51）：`manifest` 支持 `DEPENDS=a,b,c`，安装库从 3 列改成 4 列（name/version/files/depends）。`install` 现在做依赖闭包——已装的跳过、仓库里递归找 `<name>-<版本>.mpk`、递归栈按名字去重（10 层上限），命中即报循环依赖而不是无限递归；缺包明确提示要往 `/usr/lib/motoko/repo` 放什么文件。递归会把全局 manifest 缓冲冲掉，所以装本层前重读一次 manifest。版本比较 `ver_cmp` 按数字段走（`1.2.10 > 1.2.9`，不是字符串序）。`repo_best` 在同名多版本里挑最高：`repo_find` 只返回目录扫描到的最后一个，实测会把 1.2.9 当成最新。`upgrade` 遍历已装包，仓库版本更高就重装。改 4 列后 `files`/`owner`/`verify`/`remove`/`list` 的行内解析统一在 TAB 处收尾，否则依赖列会被当成文件路径（`files` 会把 `libfoo,libbar` 列出来、`remove` 删不掉文件、`verify` 报假缺失）。解包临时目录复用前先 `rm_tree`，否则上一轮的 payload 残片会混进新包的文件清单。

msh 复合语句（rootfs 5.39 / APK 5.5.52）：`if/then/elif/else/fi`、`while|until ... do ... done`、`for x in ... do ... done` 全部由 mo 解析，单行写法（`if x; then y; fi`）在切行阶段拆成独立段，块逻辑只认「一段=一行」。`test`/`[` 覆盖 `-e/-f/-d/-s/-r/-w/-x`、`-z/-n`、`=`/`!=`、`-eq..-ge`、`!`、`-a`、`-o`；`printf` 支持 `%s %d %i %x %c %b %%` 和 `\n \t \r \\ \0`。glob 改成所有参数都展开并按字节序排序（原来只展开最后一个参数，`echo a* b*` 只认 b*），单引号里的 `*`/`?` 存占位、执行前才 unquote，否则 `echo '*'` 会被当通配符。

踩到的坑：`dir_open()` 对普通文件也返回成功，导致 `[ -f file ]` 恒为假 —— 改用 `dir.mo` 的 `stat_mode()` 判类型（它自带 x86/aarch64 偏移自适应）；`for` 的列表/变量名/词数组原来只有一份全局，嵌套 `for a in x y; do for b in 1 2` 外层永远停在第一轮，改成按嵌套深度分层；`sm_emit` 里曾用函数内数组装关键字表，`store64(&kws, "then")` 在 mo2x 下拿不到有效地址，改成直接顺序比较。

msh 函数 / 命令替换 / 算术（rootfs 5.40 / APK 5.5.53）：`name() { ... }` 支持多行与单行两种写法（单行在解析期按 `{` 与 `; }` 拆段，保持段顺序），参数 `$1..$9`、`$#`、`$@`/`$*` 走环境变量注入并带嵌套深度栈（8 层，`return` 逐层弹出、`$?` 取返回值）；同名函数后定义覆盖前定义。`$( ... )` 由 fork 出的子进程执行整段小脚本、经管道收回 stdout 并去掉尾部换行，`sh_split` 与 `sh_segments` 都按 `$(` 深度屏蔽内层的空格与 `;`/`&&` 切分。`$(( ... ))` 是独立的递归下降求值器：整数、`$var`/裸变量名、`+ - * / %`、`< <= > >= == !=`、`&& || !`、括号与一元负号。

踩到的坑：函数体执行会用同一块 `WB` 行缓冲，`f; g` 这种一行两段的写法里，`g` 的指针会指到函数体残留文本（实测报 `command not found: dy`）—— 调用前按嵌套深度备份 `WB` 与分段表、返回时恢复；`sm_func_head` 只认 `name()` 后跟 `{`，所以 `sm_find_name` 不能拿「0 结尾」的词比较（段首后面还有 `()`）；`for` 的列表若含 `$@` 必须先展开再切词，否则整个 `"$@"` 会被当成一个词；`put_i64` 原实现只处理非负，`$(( -5 + 2 ))` 输出空字符串，补了减号分支；`sm_emit` 尾部曾把 `;` 一并 trim，`;;` 被吃成空段导致 case 找不到分支边界，改成只去空白。

msh 块 / 子 shell / 循环控制（rootfs 5.41 / APK 5.5.54）：`{ ... }` 在当前 shell 执行（变量回流），`( ... )` fork 子进程执行、父进程取退出码、变量不回流；两种单行写法（`{ x=2; echo $x; }`、`( x=9; echo $x )`）在解析期剥出首尾括并把中间照常切段。`break`/`continue` 带层数（`break 2` 一次跳两层），靠全局计数器冒泡：内层如果体停下后，外层 sm_exec 也要停，否则 `if ...; then continue; fi` 后面的语句照旧执行。

msh 参数展开与真实脚本适配（rootfs 5.42 / APK 5.5.55）：`${var}` 一族（`:-`/`-`/`:=`/`:+`/`:?`/`#`/`##`/`%`/`%%`/`:off:len`/`${#var}`）全部落地，11 条对拍全过。三个真坑：(a) `env_get` 未命中返回 **-1**（不是 0），`memcpy(dst, ..., -1)` 会覆写整片缓冲，必须先夹成 0；(b) 子串分支把 `${a:-def}` 的 `:-` 误认成负偏移，负号必须要求后紧跟数字；(c) i64 数组用表达式下标（`SMLN[i + 1]`）在 mo2x 下不可靠，改 `load64(&SMLN + (i+1)*8)`。函数头 `name()` 与 `{` 分行的 POSIX 写法（`IsError()` 换行 `{`）要单独识别：`sm_func_head` 返回 -2，`sm_func_def` 看下一段首字节是否为 `{`，扫 `}` 时从 `{` 之后起。`"$@"` 要展开成**多个词**，改在 `lib/sh.mo` 的 `sh_split` 里逐参数推 token（`sh_set_args` 由 msh 每次分词前注入）；ARGC=0 时不能留空 token。行内 `;` 现在在解析期一律拆段（`$( )`/`$(( ))`/`;;`/`;&` 屏蔽），否则 `f() { echo x; return 3; }` 里的 `return` 会被 `sh_segments` 当普通命令。行尾 `|`/`||`/`&&` 是续行（换行当空格吞掉），但续行后是 `{` 时不合并——块留给 sm_exec 按上一条 `LAST` 决定跑不跑，这样 `A ||` 换行 `{ ... }` 的写法语义才对。

踩到的坑：函数定义扫 `}` 收尾时会把函数体里 `{ ... }` 块自己的 `}` 当函数结束，后面的 `}` 就成了孤立命令（实测报 `command not found: }`）—— 改成按 `{`/`}` 深度配对；`while` 的循环条件原来只在进入循环前拷一次到 CND，而 `if`/`case` 也拿 CND 当条件缓冲，体内有 `if` 时第二轮就拿着上一次 if 的条件去判（实测 `while [ $n -lt 5 ]` 只跑一轮）—— 改成每轮重拷。

原则：**能迁的迁，不迁的不假装**。bash 脚本只保留尚未迁移的运维子命令，且一旦对应 mo 实现就位就改成 `exec` 转发，避免两份逻辑各自漂移（`init` 已按此处理）。新写功能一律进 `motoko-mo`。

## 8. 下一步

1. ~~`selinux` 兼容入口迁 mo~~ —— 已完成，`msp-lib.sh` 已删除，bash 只剩转发 shim。
2. zstd 载荷：当前明确拒绝（报错提示先 `zstd -dc`），是否引入 zstd 解码器待定。
3. arm64 真机上补测 mo 控制面与 `motoko-compat`（xzdec 交叉编译已过，真机未跑）。
4. msh 已补齐 `case/esac`、函数、`$( )`、`$(( ))`、`{ }`、子 shell、`break/continue`；仍缺 `trap`、`select`、`"$@"` 的严格分词语义（当前按单 token 展开）、`${var:-x}` 一族参数展开。这些是把 `/bin/sh` 真正从 bash 换掉的前置。
5. 包管理器还缺：`remove` 不检查被依赖（删掉别人依赖的包只打印提示）、没有签名/校验和、没有远程仓库（只能放本地 `.mpk`）。
6. applet 的 `ls` 对目录仍要调 `/bin/ls` 取长格式（细节格式化不重复造），但语义与退出码由 mo 决定。
7. `gunzip_file` 4MB 输出上限 —— 大 deb/apk 载荷会明确失败，是否需要堆分配扩容待定。
