# 更新日志

本项目遵循 [语义化版本](https://semver.org/lang/zh-CN/)，版本号对应 `module.prop` 的 `version` 与 `versionCode`（`2.2.4` → `20204`）。

---

## [2.2.4] — 2026-12-15

地图选点 + 代理填写。同时修掉三个会导致「配了不生效」的真 bug。

### 新增

- **高德地图拖拽选点**：不依赖任何外部 JS 库，纯 `<img>` 拼瓦片，离线也能开
  - 拖动地图，正中央准星即目标坐标
  - 缩放 4~19 级，支持双指捏合与滚轮
  - 松手 420 ms 后自动反查地址并填入（失败静默降级成手填）
  - 「用我的位置」快速起跳（只用于跳转，不写进模板）
  - 北京 / 上海 / 深圳 一键跳转
  - 手填 WGS-84 原始坐标 → 自动转 GCJ-02 再跳过去
  - 精度 / 海拔 / 城市 / 区县可编辑
  - 下方列出全部已有模板，支持选 / 改 / 删
- **代理在线填写**
  - 本机监听端口放第一行（默认 7893），带说明为什么是它
  - 类型：HTTP / SOCKS5 / 直连
  - 远端地址、端口、用户名、密码（只落盘本机，界面只回 `hasPass` 布尔值）
  - 一键探本机端口是否在监听
  - 列表内选 / 改 / 删
- 新增 API：`/api/geo/save`、`/api/geo/delete`、`/api/proxy/save`、`/api/proxy/delete`、`/api/proxy/test`
- 新增 `tools/gen_ui.py --check`：比对 `ui.h` 与 `web/index.html` 是否同步

### 修复

- **`pkg_to_uid` 在 Android 14+ 永远返回 -1**
  旧实现靠 `dumpsys package | grep userId=`，新系统输出已变。改为三级回退：
  `pm list packages -U` → `dumpsys` 认 `userId=` 与 `appId=` → `/data/system/packages.list`
- **iptables 规则根本没下发**
  清理旧规则写的是 `--to-ports 1-65535`，端口范围非法 → 整条报错，后面的 `-A` 也一起失败。
  另外 `| while read r` 在 `system()` 的 sh 里 stdin 被管道占住，循环一次都不执行。
  改为 `sed` 抽端口后 `for` 遍历删除，并加 `-w 5` 拿 xtables 锁。
- **REDIRECT 目标端口取错**
  原来直接拿 `port`（远端代理端口）当 `--to-ports`，填 10800 就重定向到没人听的端口 → App 断网。
  改为优先 `localPort`，没有才退回 `port`，都没有就跳过并记日志。
- **改定位 / 代理不实时生效**
  `setopt` 原来只改 `meta.json`。现在若改的正是 ACTIVE 环境，立刻重新 `net_apply`，返回 `liveApplied`。
- **`geo/save` 覆盖已有模板时会丢 `wifi` / `cell`**
  改为从旧文件里原样抠出这两段保留。
- `geo_list` / `proxy_list` 补 `city` / `district` / `accuracy` / `localPort` / `user` / `hasPass` 字段

### 安全

- 模板 ID 白名单校验（仅 `A-Za-z0-9_-`，长度 ≤ 64），阻挡 `../../` 路径穿越
- 经纬度范围校验（lat −90~90，lng −180~180），端口 1~65535
- 预置模板（3 个定位、`direct`）禁止删除，防止已有环境切过去变成空配置
- 删除时回报 `usedBy` 引用计数，让用户知道影响面

---

## [2.2.3] — 2026-12-15

### 新增

- **模块卡片【操作】按钮**（`action.sh`）
  点一下 = 起引擎（没在跑的话）→ 等端口就绪（最多 3 秒）→ `am start` 用浏览器打开 `127.0.0.1:9377`
- 模块 WebUI 顶部新增「打开操作界面」按钮，引擎没跑时自动先拉起来

### 说明

- 为什么用 `am start` 而不是再写一个 App：引擎本身就是本地 HTTP 服务，浏览器直接打开就是完整界面，
  不用装第二个 APK、不用申请任何权限
- `action.sh` 永远 `exit 0`，不让模块卡片报错影响开机判断

---

## [2.2.2] — 2026-12-15

### 新增

- **开机自启**（文件开关）
  - 开关是 `/data/adb/xiaoba/autostart` 这个文件：存在 = 开，不存在 = 关
  - `/data/adb/xiaoba/autostart.off` 记录「用户是主动关的」，重刷模块不会偷偷打开
  - 首次安装默认开启
- 模块 WebUI：自启开关、启停引擎、实时状态表（运行状态 / PID / 版本 / 运行时长 /
  当前环境 / 环境数 / 端口）、操作日志、5 秒自动刷新

### 说明

- 为什么用文件而不改脚本：`service.sh` 在模块目录里，改动会被下次刷模块覆盖；
  开关文件在 `/data` 下，重启不丢，误删就是关，不会有副作用
- 自启失败不会 bootloop：daemon 用 `nohup &` 完全脱离，`service.sh` 不等它、不看返回值，
  1 秒内必然 `exit 0`

---

## [2.2.1] — 2026-12-15

### 修复

- **同机型建多个环境，IMEI / MAC / AndroidID 全撞车**
  根因是所有字段都走 `fnv1a(seed)` 派生，同一秒建出相同 seed 就全一样。
  改为全部从 `/dev/urandom` 独立取熵（`rnd_bytes` / `rnd64` / `rnd_below`）
- **Serial 只有 10 位**
  一次 `rnd64` 反复 `/34`，64 位只够 12 个 base 字符，中途补熵还把余数抹掉了。
  改为每字符 `rnd_below` 独立取熵
- **`fp_alloc` 从不写 `fp.json`**
  只返回 `fpId` 字符串，导致环境列表读不到指纹。补 `ensure_dir` + `atomic_write`
- **传 `Xiaomi 14` 却生成 OPPO / Pixel**
  `env_create` 里 `fp=auto` 无条件先调 `fp_alloc` 覆盖 `e.fp_id`，`fp.json` 与 `meta.json` 不一致。
  合并成单分支，生成后回读 `fp.json` 校正
- 中文备注变 `u5c0fu53f7`
  `seed` 直接 `snprintf` 进 `fpId` 没走 `json_escape`。补 `seed_esc`

### 变更

- IMEI 改为真实结构：TAC（8 位，按机型分配）+ 序列号（6 位随机）+ Luhn 校验位（1 位）
- 蓝牙 MAC = WiFi 前 5 字节相同 + 末字节独立（模拟真机同芯片行为）
- 不指定机型时，从「使用次数最少」的机型里随机挑，避免连续建环境时反复用同一型号

---

## [2.2.0] — 2026-12-15

### 新增

- 完整 App 列表 UI，显示中文名（`apklabel.c` 手写 AXML / ARSC 解析，58 个 App 名称全对）
- 机型 / 定位 / 代理三项可选
- 环境复制（可带数据）、改备注
- 前端单页三段式导航：App 列表 → 环境列表 → 环境详情

### 修复

- 指纹串（`FINGERPRINT`）自洽性
- `uptimeMs` 计算错误

---

## [2.1.0] — 2026-12-15

### 变更

- 改为 B 型安装模块：**只装不跑**，安装时只负责铺文件，运行由用户或开机脚本触发
- 精简到「C daemon + CLI」两个二进制

---

## [2.0.0] — 2026-12-15

### 变更

- **彻底去掉 `mount --bind`**，改用目录交换
  v1 把环境目录 bind mount 到 `/data/user/0/<pkg>`，环境目录状态一旦不干净，
  `/data` 在开机时挂不上 → 直接 bootloop。这个坑踩过一次，代价是数据全没。
- v2 的切换流程变成纯文件操作，可回滚、可中断、不需要卸载任何东西：

```
force-stop App
→ 把 App 真实数据目录 tar 到 envs/<当前>/data/
→ 把 envs/<目标>/data/ tar 回 App 数据目录
→ 改属主为 App 自己的 uid / SELinux context
→ 写 active_fp / active_geo / active_net
→ 拉起 App
```

---