# Motoko LTS 的 shell 层

Motoko 的默认 shell 是 `msh`（Motoko Shell），`/bin/sh` 指向同一入口；`/bin/bash` 只作为兼容 shell 存在。

| 文件 | 作用 |
|---|---|
| `/usr/bin/msh` | Motoko 登录入口，交互时进入 `/bin/bash --rcfile /etc/motoko/mshrc` |
| `/bin/sh` | 指向 `/usr/bin/msh`，保证系统脚本走 Motoko 入口 |
| `/bin/bash` | 兼容 shell，供 bash 脚本与兼容命令使用 |
| `/etc/motoko/mshrc` | Motoko 提示符、历史、别名、补全 |
| `/etc/profile.d/00-motoko.sh` | 登录环境：PATH、`MOTOKO_*`、motd |

## 交互

```bash
msh                 # 默认登录
motoko shell        # 查看当前 shell 身份
motoko shell bash   # 进入 bash 兼容模式
```

## 边界

`msh` 目前是 Motoko 的入口层，交互解析仍借 bash；它不是从零实现的 shell parser。系统身份、提示符、默认 `/bin/sh` 属于 Motoko，bash 只承担兼容执行。
