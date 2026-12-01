# Motoko 用户空间 `/data` 与 SELinux

## 1. 定位

Motoko LTS 跑在 Android 应用内的 proot 用户态。它需要自己的数据分区和安全策略，
但不能、也不应该读写 Android 系统的 `/data` 或 Android 内核 SELinux。

因此：

- **Motoko `/data`**：App 私有目录 `filesDir/motoko/data`，通过 proot `-b <host>:/data`
  映射进用户空间；rootfs 里的 `/data` 只是绑定目标。
- **Motoko SELinux**：用户空间策略/上下文/标签/审计和标准工具面，位于
  `/etc/selinux` 与 `/data/motoko/security`，不访问 Android 的 `/sys/fs/selinux`。

## 2. `/data` 布局

```text
/data/
├── .motoko-data             初始化标记
├── motoko/
│   ├── cache/               缓存
│   ├── config/              Motoko 级配置
│   ├── log/                 日志
│   ├── run/                 运行时状态
│   └── security/            SELinux 用户空间状态
│       ├── labels.tsv       虚拟文件标签库
│       ├── audit.log        策略审计
│       ├── mode             当前模式（0/1）
│       └── selinuxfs/       挂到 /sys/fs/selinux 的假 selinuxfs
├── app/                     Motoko 应用数据
├── local/tmp/               用户空间临时目录
├── media/0/                 用户文件
└── system/                  系统级锁/状态
```

### 生命周期

- 首次启动：`Bootstrap.ensureData()` 创建目录、标记、selinuxfs。
- 普通启动：只补齐缺失目录，不清空数据。
- APK 升级：数据保留；overlay 会刷新系统脚本和策略。
- 清除 Android 应用数据/卸载：`/data` 随应用私有目录删除。
- rootfs 重解包：不再承载用户数据，`/data` 不受影响。

### 迁移

首次创建 `/data` 时，如果旧 rootfs 里的 `/data` 已有普通文件，会一次性复制到新的
App 私有 `/data`；之后 rootfs 的 `/data` 被 proot 绑定覆盖。

## 3. SELinux 用户空间层

### 文件

```text
/etc/selinux/config
/etc/selinux/motoko/contexts/files/file_contexts
/etc/selinux/motoko/policy/rules.tsv
/usr/lib/motoko/security/msp-lib.sh
/usr/local/bin/getenforce
/usr/local/bin/setenforce
/usr/local/bin/sestatus
/usr/local/bin/selinuxenabled
/usr/local/bin/chcon
/usr/local/bin/restorecon
/usr/local/bin/ls          # 只拦截 -Z/--context，其余转发 /usr/bin/ls
/usr/local/bin/id          # 只拦截 -Z/--context，其余转发 /usr/bin/id
/usr/local/bin/runcon
/usr/local/bin/matchpathcon
```

### 上下文

默认路径上下文由 `file_contexts` 决定，例如：

- `/data/motoko/security` → `u:object_r:motoko_security_file:s0`
- `/data/motoko` → `u:object_r:motoko_system_data_file:s0`
- `/data/app` → `u:object_r:motoko_app_data_file:s0`
- `/data/local/tmp` → `u:object_r:motoko_tmp_file:s0`
- `/data/media` → `u:object_r:motoko_media_file:s0`
- `/data` → `u:object_r:motoko_data_file:s0`

文件标签保存在 `/data/motoko/security/labels.tsv`（路径 + 上下文），不依赖 Android
的 `security.selinux` xattr，也不修改系统文件属性。

### 策略

`rules.tsv` 是 `domain<TAB>type<TAB>perms`：

```text
motoko	*	*
app	motoko_app_data_file	read,write,append,getattr,setattr,exec
untrusted	motoko_tmp_file	read,write,append
```

`motoko selinux check` 查询策略；`Permissive` 记录 `would_deny` 并返回 0，
`Enforcing` 返回 1 并记录 `denied`。

### 工具面

```bash
getenforce
setenforce 0|1
sestatus
selinuxenabled
chcon -R -t motoko_app_data_file /data/app
restorecon -R -v /data
ls -Z /data
id -Z
runcon u:r:app:s0 -- id -Z
matchpathcon /data/app
motoko selinux status
motoko selinux check /data/motoko read app
motoko selinux policy
motoko selinux audit 20
```

### 边界（必须明确）

Android 无 root 应用不能向内核加载 SELinux 策略，也不能接管内核 LSM。本层是
**SELinux 工具面/策略面兼容**，不是 Android 内核强制访问控制。实际文件访问由
Android 应用 UID、应用沙箱和 proot 路径映射约束；`Enforcing` 只影响本层
`check` 的返回值和审计，不会拦截任意进程的 `open()`。

`/sys/fs/selinux` 是 Motoko 私有假 selinuxfs；如果 proot 绑定成功，读该路径的工具
看到的是 Motoko 模式，不是 Android 模式。若绑定不可用，Motoko 自己的命令仍从
`/data/motoko/security/selinuxfs` 读取状态。

## 4. 自检

```bash
motoko data status
motoko data init
motoko selinux status
getenforce
sestatus
ls -Z /data
motoko selinux check /data/motoko read motoko
```
