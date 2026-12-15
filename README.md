# Xiaoba 环境引擎 v2.2.4

[![build](https://github.com/gaohaibin520/xiaoba-engine/actions/workflows/build.yml/badge.svg)](https://github.com/gaohaibin520/xiaoba-engine/actions/workflows/build.yml)
[![license](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
[![platform](https://img.shields.io/badge/platform-Android%2012%2B%20arm64-green.svg)](#支持的设备)
[![size](https://img.shields.io/badge/binary-459%20KB-lightgrey.svg)](#为什么是这套设计)

Android 上的「干净环境 → 全新指纹 → 登录 → 保存 → 一键还原」引擎。

C 写的单二进制 daemon，静态编译 459 KB，常驻内存 512 KB，实测环境切换 85~315 ms。

---

## 快速开始

```sh
# 1. 装模块（KernelSU / Magisk 任一）
#    从 Releases 下载 xiaoba-engine-module-2.2.4.zip，管理器里「从本地安装」

# 2. 打开界面
#    KernelSU → 模块 → Xiaoba 卡片上的【操作】按钮
#    或者在浏览器开 http://127.0.0.1:9377

# 3. 用
#    选 App → 新建环境（选机型 / 拖地图选定位 / 填代理）→ 创建
#    → 正常登录 App → 回到界面点「保存」
#    → 想换号就点「切换到此环境」
```

装完不用重启，开机自启默认已开。详见 [INSTALL.md](INSTALL.md)。

---

## 这是什么

一句话：**一个 App 一套独立环境，一套环境一套独立指纹，切环境等于切账号。**

- 打开 `http://127.0.0.1:9377` → 看到手机里所有 App 的**中文名** → 点进去 → 建环境 → 登录 → 保存 → 以后一键切
- 上百个账号不冲突：每个环境有自己的指纹、定位、网络、App 数据
- 零 mount：换环境的实质是纯文件交换，所以**不会 bootloop**
- **模块卡片上点【操作】按钮，直接跳浏览器打开界面**（v2.2.3 起）
- 高德地图拖拽选点、代理在线填写（v2.2.4 起）

**开机自启已支持**，并且在模块界面提供开关按钮：KernelSU 管理器 → 模块 → Xiaoba → 打开。页面上能拨自启开关、启停引擎、看实时状态和日志。

---

## 支持的设备

| 项 | 要求 |
|---|---|
| 架构 | **仅 ARM64**（armeabi-v7a / x86 不编） |
| 系统 | Android 12 ~ 15（实测跑到 Android 16 也正常） |
| Root | KernelSU（推荐）或 Magisk |
| 指纹注入 | 需要 LSPosed + 读 `/data/adb/xiaoba/active_fp` 的模块 |

---

## 目录速览

```
xiaoba/
├── daemon/                 引擎源码（C11）
│   ├── src/                util / env / fp / snap / slot / apklabel / apps / tpl / cmd / http / main
│   │                       ui.h ← 自动生成，别手改
│   ├── web/index.html      前端单页（要改界面就改这个）
│   ├── build.sh            NDK 交叉编译（aarch64 静态）
│   └── test/               逻辑自测 + APK 名称解析调试工具
├── module-b/               模块打包源（当前 v2）
│   ├── module.prop
│   ├── customize.sh        安装时：拷二进制、建目录、清旧残留、默认开自启
│   ├── service.sh          开机时：解遗留挂载 + 看开关决定是否拉起 daemon
│   ├── action.sh           模块卡片的【操作】按钮：起引擎 + am start 打开界面
│   ├── webroot/index.html  模块界面（自启开关 / 启停 / 状态 / 日志 / 打开界面）
│   ├── payload/bin/        引擎二进制
│   ├── payload/xiaoba-cli  命令行客户端
│   └── payload/templates/  geo / proxy 模板
├── module/                 模块源（v1 遗留，仅作历史参考）
├── tools/
│   ├── gen_ui.py           html → src/ui.h（带 --check 比对）
│   └── pack_module.py      打 zip（手写 external_attr 保 755）
├── mcp-server/server.py    MCP 封装（stdio）
├── dist/                   产物（zip 与验证截图）
├── INSTALL.md              装机 + 使用手册
└── README.md               本文件
```

---

## 为什么是这套设计

### 1. 为什么是 C，而不是 Java/Kotlin 的 App

换环境的动作全是 `rename` / `stat` / `tar` 级别的文件操作，不需要 UI 框架。一个 412 KB 的静态二进制，常驻 512 KB，开机后内存占用可以忽略。App 形态要带一个几十 MB 的运行时，还得处理 Activity 生命周期，收益全是负的。

### 2. 为什么用「目录交换」而不是 `mount --bind`

v1 用的 bind mount，把环境目录挂到 `/data/user/0/<pkg>`。一旦环境目录状态不干净，`/data` 在开机时挂不上，直接 bootloop —— 这坑踩过一次。

v2 彻底放弃 mount：

```
切换 = force-stop App
     → 把 App 真实数据目录 tar 到 envs/<当前>/data/
     → 把 envs/<目标>/data/ tar 回 App 数据目录
     → 改属主为 App 自己的 uid / SELinux context
     → 写 active_fp / active_geo / active_net
     → 拉起 App
```

结果就是可回滚、可中断、不需要卸载任何东西。

### 3. 为什么指纹是「热切换」

指纹不写 `ro.*` 系统属性（那要 resetprop，要重启，还可能卡开机）。引擎只做一件事：把当前指纹写成 `/data/adb/xiaoba/active_fp`，LSPosed 侧实时读这个文件做注入。所以换指纹耗时 1ms 左右，不用重启。

### 4. 为什么 APK 名称要自己解析

`pm list packages` 只给包名，`dumpsys package` 给不到中文名，系统里没有 `aapt`。所以 `apklabel.c` 里手写了一条完整的解析链：

```
ZIP EOCD → 中央目录 → 找到 AndroidManifest.xml
  → zip_extract（STORE 直拷 / DEFLATE 用 zlib inflateInit2(-MAX_WBITS)）
  → AXML chunk 遍历（RES_XML_TYPE → string pool → resource map → start element）
  → StringPool（同时支持 UTF-16LE 和 UTF-8 两种内部格式）
  → application 节点的 label 属性
      ├─ 是字面量 → 直接用
      └─ 是资源引用（0x7f...） → 去 resources.arsc 的 global string pool 查
```

解析结果落 `/data/adb/xiaoba/apps/labels.json` 做缓存，`lbl_warm_thread` 后台批量预热。这就是 58 个 App 全显示中文名的原因。

### 5. 地图为什么自己拼瓦片，而不引 Leaflet（v2.2.4）

Leaflet / OpenLayers 要走 CDN。这台机器如果透明代理断流、或者在内网，页面直接白板。所以只用 `<img>` 拼 256×256 瓦片：

```
中心经纬度 → Web Mercator 瓦片坐标（浮点）
  → 算出视口需要哪几块瓦片（cols × rows）
  → 每块一个 <img>，transform: translate() 摆位
  → 滚出视口的回收，缓存上限 240 张
```

用高德栅格瓦片（`webrd0{1-4}.is.autonavi.com`，`style=8` 路网+注记）。4 个域名按 `(x*7+y*13)%4` 散列轮换 —— 同一块瓦片永远走同一域名，浏览器缓存友好，单域名限流也不会整屏空白。

**坐标系这里有个关键判断：不做 WGS84 转换。**

高德瓦片本身就是 GCJ-02（火星坐标）。系统 GPS、LSPosed 注入用的也是这一套。再转一次会偏 300~700 米，等于把定位做坏了。只有用户手填「GPS 原始坐标」时才用 `wgs2gcj()` 转进来。

实测数值（`daemon/web` 里那套函数的独立复算）：

| 项 | 结果 |
|---|---|
| 经纬度 ↔ 瓦片坐标往返误差（北京/上海/深圳/广州/拉萨 @z16） | **0.000 mm** |
| 墨卡托边界 y(85.0511°) / y(0) / y(-85.0511°) @z10 | 0.0009 / 512.0000 / 1023.9991 |
| GCJ-02 偏移：北京天安门 | 北 156 m 东 532 m（合计 554 m） |
| GCJ-02 偏移：乌鲁木齐 | 合计 265 m |
| GCJ-02 偏移：东京（境外） | **0 m，不偏移** |

反查地址用高德 `regeo`，失败静默降级成手填 —— 绝不让反查失败卡住保存流程。拖动松手 420 ms 后才发请求，避免拖的时候每帧都打接口。

### 6. 代理为什么把「本机端口」放第一行（v2.2.4）

`net_apply` 做的是：

```
iptables -t nat -A OUTPUT -m owner --uid-owner <App的uid> -p tcp \
         -j REDIRECT --to-ports <本机端口>
```

`--to-ports` 必须是**本机**监听端口。原来代码直接拿 `port`（远端代理端口）当目标，填 `10800` 就 REDIRECT 到 10800 —— 那个端口没人听，这个 App 直接没网。

现在优先取 `localPort`，没有才退回 `port`，两个都没有就跳过并记日志。界面上把「本机监听端口」放在第一行、默认 7893，就是为了不让人填错。远端 `host:port` 只是记录，用于你自己核对和导出配置。

**必须自己先在手机上跑透明代理**（redsocks / sing-box 的 redirect 入站 / v2ray 的 tproxy 入站），这个引擎只负责把 App 的流量指过去。

`proxyTest` 会用 `connect()` 探一下本地端口有没有人在听，没听就直接告诉你 REDIRECT 会失败。



---

## 指纹生成规则（v2.2.1）

设备标识全部来自 `/dev/urandom`，**不是种子派生**。所以同一机型建 100 个环境，各字段互不相同、互不可反推。

| 字段 | 生成方式 | 同机型建 N 个时 |
|---|---|---|
| 机型 MODEL / BRAND / DEVICE / PRODUCT / 分辨率 / GPU / 指纹串 | 由所选模板固定 | **全部相同**（你要的就是同一台机器） |
| TAC（IMEI 前 8 位） | 按机型分配真实 TAC 段 | 相同（同一型号就该同 TAC） |
| IMEI 序列号（第 9~14 位） | urandom | 不同，末位按 Luhn 算法算 |
| IMSI / ICCID | urandom，各自独立 | 不同 |
| WiFi MAC | urandom，首字节清最低位保单播 | 不同 |
| 蓝牙 MAC | 与 WiFi 前 5 字节相同、末字节独立 | 不同，且与 WiFi 不重叠（真机同芯片行为） |
| AndroidID | urandom，16 位 hex | 不同 |
| Serial | urandom，16 位，去掉 I/O/0/O 易混字符 | 不同 |
| fpId | `<envId>#<model>#<16位urandom>` | 不同（可反查属于哪个环境） |

**不指定机型时**：`fp_alloc` 统计各机型已被使用次数，从「使用次数最少」的机型里随机挑一个。前 10 个环境正好覆盖全部 10 个机型，第 11 个起才轮转。

TAC 分配表：

| 机型 | TAC |
|---|---|
| Xiaomi 13 | 86914305 |
| Redmi K60 | 86451206 |
| OPPO Reno11 | 86279103 |
| vivo X100 | 86123456 |
| HONOR 90 Pro | 86752804 |
| Samsung Galaxy S23 | 35693803 |
| Pixel 7 | 35109236 |
| OnePlus 11 | 86681705 |
| Xiaomi 14 | 86901234 |
| Redmi Note 12 Turbo | 86496007 |

---

## 编译

### 前置

- Android NDK r27（路径默认 `toolchain/android-ndk-r27`，可用 `NDK=` 覆盖）
- zlib 静态库 `libz.a`（NDK 自带 sysroot 里有）
- Python 3（只为 `gen_ui.py` / `pack_module.py`）

### 三步

```sh
# 1. 改了界面才需要：HTML → C 字符串头
python tools/gen_ui.py

# 2. 编译（aarch64-linux-android30，全静态）
sh daemon/build.sh

# 3. 拷二进制进模块 + 打 zip
cp daemon/../module/bin/xiaoba-daemon module-b/payload/bin/xiaoba-daemon
python tools/pack_module.py 2.2.4
```

`build.sh` 的关键参数：

```sh
CFLAGS="-Os -flto -fPIC -std=gnu11 -Wall -Wextra"
LDFLAGS="-static -s -Wl,--gc-sections -Wl,-z,now -lz"
```

`-static` 是必须的：安卓上没有稳定的 libc ABI 可指望，静态链接才能保证任何 ROM 都能跑。

### 只改文案 / 界面

```sh
python tools/gen_ui.py && sh daemon/build.sh && python tools/pack_module.py 2.2.4
```

`gen_ui.py` 逐字符转义 `\` `"` `\n` `\r` `\t`，其余 UTF-8 原样保留 —— 所以 `ui.h` 里中文是明文，不是码点数组。

### 打包为什么不用 `Compress-Archive`

两个坑：

1. PowerShell 的 `Compress-Archive` 写反斜杠路径，安卓侧解包会建出名字里带 `\` 的怪文件
2. Git Bash 的 `chmod` 在 NTFS 上不生效，zip 里的可执行位会全丢

所以 `pack_module.py` 直接用 `zipfile.ZipInfo.external_attr = mode << 16` 手写权限，打完自检打印每个关键文件的权限。

---

## 真机验证记录

设备：一加 PKX110 / Android 16 / arm64 / KernelSU

| 项 | 结果 |
|---|---|
| daemon 启动 | PID 正常，`VmRSS 512 KB`，setsid 脱离终端 |
| `/api/ping` | `{"ok":true,"version":"2.2.0","uptimeMs":...}` |
| `/api/apps` | 58 个 App，中文名全对（一加社区 / 爱奇艺 / 支付宝 / 闲鱼 / 小红书 / 抖音 / WeChat …） |
| `/api/device` | PKX110 / OnePlus / Android 16 / SDK 36 |
| `/api/fp/templates` | 10 个机型 |
| 建环境（vivo X100 + 杭州西湖） | 指纹全自洽，`vivo/PD2309/PD2309:34/UKQ1.231003.002/eng.crow:user/release-keys` |
| 切换 A→B | **106 ms**（存档 0 / 换入 48 / 指纹 1 / 网络 32 / 拉起 25） |
| 切换 B→A | **315 ms**（存档 163 / 换入 107 / 指纹 1 / 网络 28 / 拉起 16） |
| 保存数据 | 58 MB 真实数据，`{"bytes":60372992}` |
| 复制环境 | withData 拷 58 MB，成功 |
| 逻辑自测 | `daemon/test/verify_logic.py` 37 项全通过 |
| 删除生效环境 | App 目录 20M→3.5K，envs 已删，四个 active 标记全清 |
| 自启三场景 | 关开关不启动 / 开开关启动 / 已运行不重复起，全对 |

### v2.2.4 复测（同机）

| 项 | 结果 |
|---|---|
| 地图坐标往返误差 | 5 城全 **0.000 mm** |
| 墨卡托边界 | y(±85.0511°) 对称，y(0)=512.0000 |
| GCJ-02 偏移合理性 | 国内 265~624 m，境外 0 m |
| `geo/save` 校验 | `lat=999` / `lng=abc` → `bad_coord` 拒绝 |
| `geo/delete` 路径穿越 | `geoId="../../envs"` → `bad_id` 拒绝 |
| 预置模板保护 | 删 `beijing_chaoyang` / `direct` → `builtin` 拒绝 |
| 改坐标不丢 WiFi | 重存后 `wifi` / `cell` 段原样保留 |
| `pkg_to_uid` | 旧实现返回 -1；三级回退后 `tv.danmaku.bili → 10355` 正确 |
| iptables 下发 | `uid-owner 10355 → REDIRECT --to-ports 1080` 落进内核 |
| 幂等性 | 连续下发 3 次，规则条数仍为 **1** |
| 切回直连 | 规则条数 **0**，清理干净 |
| `proxy/test` | 端口无人监听时正确报「REDIRECT 会失败」 |
| `setopt` 实时生效 | 改 ACTIVE 环境的定位/代理 → `liveApplied:true`，`active_geo` 立即更新 |

---

## 接口

### HTTP（127.0.0.1:9377，只监听本机）

```
GET  /                         前端单页
GET  /api/ping  /api/status  /api/device
GET  /api/apps?userOnly=1&q=
GET  /api/envs?pkg=&state=&page=&size=
GET  /api/env?envId=
GET  /api/fp  /api/fp/templates  /api/geo/list  /api/proxy/list
POST /api/env/create            {pkg,fpModel,geoId,proxyId,note}
POST /api/env/activate  /api/env/snapshot  /api/env/restore
POST /api/env/archive   /api/env/delete    /api/env/setopt
POST /api/env/rename    /api/env/clone     /api/env/status
POST /api/fp/reset

# v2.2.4 定位 / 代理模板管理
POST /api/geo/save      {geoId?,name,address,lat,lng,accuracy,altitude,city,district}
                        geoId 空 = 新建（自动编号 geo_N），非空 = 覆盖
POST /api/geo/delete    {geoId}
POST /api/proxy/save    {proxyId?,name,type,localPort,host,port,user,pass}
POST /api/proxy/delete  {proxyId}
POST /api/proxy/test    {proxyId}   → 探本机端口是否在听
```

### CLI

```sh
CLI=/data/adb/xiaoba/bin/xiaoba-cli
$CLI ping
$CLI app_list   '{"userOnly":1}'
$CLI env_create '{"pkg":"com.taobao.idlefish","fpModel":"vivo X100","note":"号1"}'
$CLI env_activate '{"envId":"e_idlefish_xxx"}'
```

全部子命令列表见 `INSTALL.md` 第五节。

### MCP

`mcp-server/server.py` 把同一套命令封成 MCP 工具，供 AI / 自动化脚本换号。工具表见 `mcp-server/README.md`。

---

## 运行边界

这个引擎不做的事，和它做的事一样重要：

- **不做任何 `mount` / `bind mount`**
- **不改任何系统属性**（不调 resetprop，不写 `ro.*`）
- **不监听外部网络**，只绑 `127.0.0.1:9377`
- **开机自启可关**：开关是 `/data/adb/xiaoba/autostart` 这个文件，删掉就关
- 自启即使失败也不影响开机（daemon 用 `nohup &` 脱离，`service.sh` 不等它）
- 只碰 `/data/adb/xiaoba/` 和它正在管的那个 App 的数据目录

---

## 版本

| 版本 | 变更 |
|---|---|
| 2.0.0 | 去掉 bind mount，改目录交换，解决 bootloop |
| 2.1.0 | B 型安装模块，只装不跑；精简到 C daemon + CLI |
| 2.2.0 | 完整 App 列表 UI（中文名）、机型/定位/代理选择、环境复制、改备注、指纹串修正、`uptimeMs` 修正 |
| 2.2.1 | 设备标识改真随机（`/dev/urandom` + 真实 TAC 段） |
| 2.2.2 | 开机自启（文件开关）+ 模块界面按钮 |
| 2.2.3 | 模块卡片【操作】按钮：`action.sh` 一键起引擎并 `am start` 打开界面 |
| **2.2.4** | **高德地图拖拽选点（自动反查地址）+ 代理在线填写（本机端口优先 / 端口探测）；修 `pkg_to_uid` 在 Android 14+ 失效、iptables 规则下发失败、改配置不实时生效** |

---

## 装机

看 `INSTALL.md`。产物在 `dist/xiaoba-engine-module-2.2.4.zip`。