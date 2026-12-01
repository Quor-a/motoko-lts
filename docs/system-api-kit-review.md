# SystemApiKit 评审：它能补什么，不能补什么

> 评审对象：用户上传的 `SystemApiKit-1.zip`，项目名 `SystemApiKit`，包名
> `com.sysapi.kit`。README 明确写明：AOSP 源码部分 Apache-2.0，工程代码可自由使用。
> 本文只做架构判断和复用边界，不把它的命令表搬进 Motoko 内核。

## 1. 结论

它是**跑在 Android App 进程里的系统 shell**，不是 Linux 内核，也不是 Appine 那种
guest 用户态内核。

- 它直接调 Android Binder/AIDL、`cmd`、`settings`、`ContentProvider`，省掉
  `Runtime.exec` 和 `su`。
- 它有一个 shell 侧 `app_process` 服务端，继承 adb shell 的 uid=2000；App 通过
  exported Provider 接收服务端 Binder，校验 `callingUid == 2000`。
- 它有 native PTY：`forkpty` + `TIOCSCTTY` + 非阻塞 master + `TIOCSWINSZ` +
  前台进程组信号。
- 全部仍是 **Android 宿主 API**，没有 guest 地址空间、guest 页表、guest VFS、
  guest 进程调度、Linux syscall ABI。

所以它不能替代 `kernel/mk`，也不能替代 Appine 式 CPU engine。它最多是
Motoko 的 **Android host bridge / TTY 后端**参考。

## 2. 值得拿的三块

### 2.1 native PTY

`native/src/sysapi_pty.c` 把最容易漏的终端语义写全了：

- `forkpty()` 一次完成 `setsid`、`TIOCSCTTY`、slave dup 到 0/1/2；
- master 设 `O_NONBLOCK`，read 的 `EAGAIN` 与 `EIO` 分开处理；
- `TIOCSWINSZ` 后给前台进程组发 `SIGWINCH`；
- Ctrl-C 发给**进程组**（负 pid），不是只杀 leader；
- close 走 SIGHUP → SIGTERM → SIGKILL，并 `waitpid` 回收。

我在构建机跑了它自己的 harness：dlopen、开 PTY、`isatty(0)=1`、`stty size`
看到 resize、退出码 7、SIGINT 得到 130，全部通过。这个实现可以作为 Android
终端后端的参考，但它是**宿主 PTY**，不是 Appine 的进程内 PTY。

### 2.2 Binder shell bridge

`ShellBridgeProvider` 的模式是：

```text
adb shell app_process (uid=2000)
  -> ContentResolver.call(exported provider, "handshake", binder)
  -> App 校验 Binder.getCallingUid() == 2000
  -> App 持有 shell Binder，反向 transact
```

它比“App 去连 shell socket”更少受 ROM SELinux 差异影响，也不需要
`ServiceManager.addService`。如果 Motoko 以后需要 host 侧 shell 能力，这个
握手/版本协商/UID 校验的结构值得独立实现。

边界：must be started by the user via adb/Shizuku; shell 不是 root；不同 ROM
的 `app_process`、SELinux、hidden API 策略都不同；不能把它当成自动提权。

### 2.3 AOSP 源码索引

`aosp-sources/` 里有 `ActivityManager`、`PackageManager`、`SettingsProvider`、
`SystemServer`、AIDL 等源码。它的价值是核对方法签名、事务码、参数顺序和
`@hide` 行为，不是运行时代码。Motoko 如果要做 Android host 适配，应该用这些
源码核对接口，而不是凭反射记忆。

## 3. 不能拿的部分

- 不能把 81 个命令当成 Motoko 内核的 syscall 实现；它们是 Android API 命令，
  不是 Linux ABI。
- 不能把 `forkpty` 当成 guest PTY；guest 进程如果由解释器执行，宿主 PTY 的
  slave 并不自动成为 guest 的 `/dev/pts/N`。
- 不能把 `app_process` 服务端当成“无 root 的通用提权”；它的权限来自用户主动
  启动的 adb/Shizuku 会话，重启即失效。
- 不能把 `VMRuntime.setHiddenApiExemptions` 当成稳定能力；Android 版本、debuggable、
  ROM 策略都会影响，Play 也限制非 SDK 接口。
- 不能把它的 AOSP 源码直接编译进 APK；那只是参考，不是运行时依赖。

## 4. 对 Motoko 的接入建议

### 近期（M2/M3，内核）

- 不把 SystemApiKit 合进 `kernel/mk`。
- 继续做对象存储 rootfs、进程/信号、进程内 PTY；PTY 的 line discipline 和
  前台进程组语义可以参考它的测试点，但实现必须是我方的 guest 侧结构。
- 如果要做 Android 终端宿主后端，再单独加 `host/pty` 适配层，不污染 guest
  kernel。

### 中期（M4，Android 集成）

- 需要调用 Android 系统服务时，采用“host bridge”边界：kernel 只发请求，
  bridge 负责 Binder/权限/版本，不把 Android API 塞进 syscall 分发。
- shell 服务端只在用户明确授权（adb/Shizuku）时启动；没有授权就明确报错，
  不静默降级。
- 所有跨进程接口做版本协商和 UID 校验；不要只靠隐藏 authority。

### 不做的

- 不把 SystemApiKit 的 81 命令、AOSP 源码、README 全量塞进 APK。
- 不把它的 shell 当成 Motoko 的内核或 rootfs。
- 不把它的 PTY 实现当成 Appine 式 in-process PTY 的替代。

## 5. 一句话

**它是一套很好用的 Android 系统 API/终端工具，但不是我们要复刻的 Linux
用户态内核。** 可以借它的 PTY 语义和 Binder bridge 设计，不能借它来跳过
Motoko 自己的 syscall、VFS、进程和 MMU 工作。
