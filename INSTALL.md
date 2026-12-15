# Xiaoba 环境引擎 v2.2.4

**一句话：打开网页 → 看到手机里所有 App 的中文名 → 点一个 → 建干净环境 → 登录 → 保存 → 以后一键换号。**

---

## 一、装什么

`dist/xiaoba-engine-module-2.2.4.zip`（237 KB，一个包搞定）

**KernelSU** → 模块 → 从本地安装 → 选这个 zip
**Magisk** → 模块 → 从本地安装 → 选这个 zip

装完**不用重启**。文件已经拷到 `/data/adb/xiaoba/bin/`，**开机自启默认已开启**（不想开就进模块界面拨一下开关）。

---

## 二、开机自启（默认开启，可关）

v2.2.2 起引擎会跟着开机自动启动，**不用再手动跑命令**。

### 开关在哪

**KernelSU 管理器 → 模块 → Xiaoba 环境引擎 → 打开**

页面里是一个开关，拨一下即可：

- **开** → 写 `/data/adb/xiaoba/autostart` 文件
- **关** → 删掉它，并留一个 `autostart.off` 标记（重刷模块时尊重你的选择，不会偷偷开回来）

同一个页面还能：

| 功能 | 说明 |
|---|---|
| 启动引擎 / 停止引擎 | 不用再去终端敲命令 |
| 实时状态 | 运行中？PID？版本？已运行多久？当前哪个环境？几个环境？ |
| 操作日志 | 每次开关、启停都有记录 |
| 自动刷新 | 每 5 秒刷一次状态 |

### 命令行开关（等价操作）

```sh
# 开
su -c 'touch /data/adb/xiaoba/autostart && rm -f /data/adb/xiaoba/autostart.off'

# 关
su -c 'rm -f /data/adb/xiaoba/autostart && touch /data/adb/xiaoba/autostart.off'

# 看当前状态
su -c 'ls /data/adb/xiaoba/autostart 2>/dev/null && echo 已开启 || echo 已关闭'
```

### 手动启动（关了自启、或想立刻起来）

```sh
su
/data/adb/xiaoba/bin/xiaoba-daemon -d
/data/adb/xiaoba/bin/xiaoba-cli ping
```

`ping` 看到 `"version":"2.2.4"` 就成功了。

### 开机日志

```sh
cat /data/adb/xiaoba/logs/boot.log
```

正常会看到其中之一：

```
[时间] autostart: started pid=12345
[时间] autostart: already running (pid=12345)
[时间] autostart: disabled (no flag file)
```

### 为什么自启不会导致 bootloop

`service.sh` 里 daemon 用 `nohup ... &` 完全脱离，脚本**不等它、不检查返回值**，1 秒内必然 `exit 0`。即使 daemon 崩了、二进制坏了、`/data` 写不进去，开机流程都不受影响。最坏情况就是引擎起不来，你在模块界面点一下「启动引擎」看日志。

---

## 三、打开网页界面

三个入口，哪个顺手用哪个：

**1. 模块卡片的【操作】按钮（最省事，v2.2.3 起）**

KernelSU 管理器 → 模块 → Xiaoba 卡片上有个【操作 / Action】按钮。
点它 = 引擎没跑就先拉起来 → 等端口就绪 → 自动用浏览器打开界面。

**2. 模块界面的按钮**

KernelSU 管理器 → 模块 → Xiaoba → 打开 → 顶部绿色「打开操作界面」。
引擎没跑时会自动先启动。

**3. 手动输地址**

手机浏览器开：

```
http://127.0.0.1:9377
```

> 引擎必须先在跑。没跑的话先执行
> `su -c '/data/adb/xiaoba/bin/xiaoba-daemon -d'`

---

## 四、界面怎么用

### 第 1 屏：App 列表

- 列出手机里所有第三方 App，**显示中文名**（微信 / 闲鱼 / 小红书 / 抖音 / 支付宝 …）
- 顶部搜索框：输中文名或包名都能搜
- 两个筛选：「全部」「已有环境」
- 右边角标：`未建` 或 `3 个环境`
- 点任意一行 → 进该 App 的环境列表

### 第 2 屏：某 App 的环境列表

- 每个环境一张卡片：备注名、环境 ID、机型、定位、代理、数据份数、创建时间
- 状态标签：`CLEAN`（新环境，App 数据已清空）/ `ACTIVE`（当前生效）/ `SNAPSHOT_READY`（已保存数据）/ `ARCHIVED`
- 按钮：**切换到此环境** / **保存当前** / **详情**
- 底部固定条：**＋ 新建环境** / ← 返回 / 刷新

### 第 3 屏：环境详情

- 完整指纹明细：机型 / 品牌 / 设备代号 / Android 版本 / 分辨率 / DPI / IMEI / WiFi MAC / AndroidID / Serial / 指纹串
- 数据快照列表（带时间）
- 动作：切换 / 保存 / 改备注+定位 / 复制 / 换指纹 / 删除

### 新建环境的弹层

| 项 | 说明 |
|---|---|
| 机型指纹 | 10 个内置机型任选（Xiaomi 13/14、Redmi K60/Note12Turbo、OPPO Reno11、vivo X100、HONOR 90 Pro、三星 S23、Pixel 7、一加 11） |
| 定位 | 下拉选已有模板，或点 **🗺 选点** 进地图新建（v2.2.4） |
| 网络 | 下拉选已有代理，或点 **填代理** 直接填（v2.2.4） |
| 备注 | 账号标签，比如「主号」「小号1」 |

**建出来的环境是彻底干净的**：App 数据目录会被清空，指纹是全新一套且互相自洽（MODEL、DEVICE、SDK、分辨率、GPU、指纹串全对得上）。

### 地图选点（v2.2.4）

点「🗺 选点」弹出地图，**手指拖动地图，正中央十字准星下面就是目标坐标**。

| 操作 | 说明 |
|---|---|
| 拖动地图 | 拖动即可，松手 0.4 秒后自动反查地址填进输入框 |
| ＋ / － | 缩放，4~19 级；也支持双指捏合 |
| ⌖ | 跳到你自己当前真实位置（只用于起跳，不会写进模板） |
| 北京 / 上海 / 深圳 | 一键跳转，方便先定位到大概区域再微调 |
| 地点名称 | 自己起名，如「公司」「家」「星巴克（望京店）」 |
| 精度 / 海拔 | 默认 10 米 / 0 米，一般不用改 |
| 手填坐标 | 如果你手上有 **WGS-84 原始 GPS 坐标**，填进去会自动转成火星坐标再跳 |

**关于坐标系，这里有个容易搞错的点：**

高德地图用的就是 GCJ-02（火星坐标）本身。所以**在地图上拖到哪里，存下来的就是哪里，不需要任何转换**。
只有你手动输入 GPS 原始坐标（WGS-84）时才需要转换，那一栏就是为了这种情况。

地图下方会列出所有已有定位模板，每个都能「用这个 / 编辑 / 删」。
想改某个已有定位的坐标，点它的「编辑」进同一个地图界面，拖好保存即可 —— **原来的 WiFi / 基站指纹会保留**，不会被覆盖掉。

### 代理填写（v2.2.4）

点「填代理」进编辑面板。**第一行是「本机监听端口」，这个才是真正生效的**。

原理：引擎用 `iptables` 把该 App 的 TCP 流量重定向到**本机某个端口**。所以：

```
你手机上必须有一个透明代理在监听这个端口
        ↓
redsocks / sing-box 的 redirect 入站 / v2ray 的 tproxy 入站
        ↓
它再把流量转去你的远端代理服务器
```

| 字段 | 填什么 |
|---|---|
| **本机监听端口** | 你的透明代理监听的端口，默认 7893。**填错 = 这个 App 直接断网** |
| 类型 | HTTP / SOCKS5 / 直连 |
| 远端地址 + 端口 | 只是个记录，方便你自己核对和导出配置，不会直连 |
| 用户名 / 密码 | 只存在本机 `/data/adb/xiaoba/proxy/`，界面上只显示「已保存」 |
| 备注名 | 如「住宅IP-日本01」「机房-新加坡」 |

**「测端口」按钮**会探一下本机这个端口有没有程序在听。没听会直接告诉你 REDIRECT 会失败 —— 这是最常出错的地方，先测再保存。

想让某个 App 不走代理，选「直连」就行，会把该 App 的 iptables 规则清掉。

### 改定位 / 改代理（v2.2.4）

在第 3 屏环境详情点「改备注/定位」，里面定位和网络都能改。
**如果改的是当前正在生效的环境，会立即生效**，不用重新切换。

---

## 五、日常换号流程

```
1. 打开 http://127.0.0.1:9377
2. 点「闲鱼」→ 点某个环境 → 切换到此环境
   引擎自动：存档当前环境 → 换入目标环境 → 换指纹 → 换定位 → 拉起 App
3. App 打开，直接就是那个账号
```

实测切换耗时 **100~315ms**（取决于数据量）。实测存档 58MB 数据约 163ms。

---

## 六、命令行 / 脚本（MCP 和自动化用这套）

```sh
CLI=/data/adb/xiaoba/bin/xiaoba-cli

$CLI ping
$CLI app_list '{"userOnly":1}'
$CLI device_info
$CLI fp_templates
$CLI geo_list

$CLI env_create '{"pkg":"com.taobao.idlefish","fpModel":"vivo X100","geoId":"hangzhou_xihu","note":"号1"}'
$CLI env_list   '{"pkg":"com.taobao.idlefish"}'
$CLI env_activate '{"envId":"e_idlefish_xxx"}'
$CLI env_snapshot '{"envId":"e_idlefish_xxx","level":0}'
$CLI env_setopt '{"envId":"e_idlefish_xxx","note":"北京号","geoId":"beijing_chaoyang"}'
$CLI env_clone  '{"envId":"e_idlefish_xxx","withData":1}'
$CLI env_delete '{"envId":"e_idlefish_xxx"}'
$CLI fingerprint_reset
```

**HTTP 接口**（同一个引擎，127.0.0.1:9377）：

| 方法 | 路径 |
|---|---|
| GET | `/api/ping` `/api/status` `/api/device` |
| GET | `/api/apps?userOnly=1&q=搜词` |
| GET | `/api/envs?pkg=&state=&page=&size=` |
| GET | `/api/env?envId=` |
| GET | `/api/fp` `/api/fp/templates` `/api/geo/list` `/api/proxy/list` |
| POST | `/api/env/create` `{"pkg","fpModel","geoId","proxyId","note"}` |
| POST | `/api/env/activate` `/api/env/snapshot` `/api/env/restore` |
| POST | `/api/env/archive` `/api/env/delete` `/api/env/setopt` `/api/env/rename` `/api/env/clone` |
| POST | `/api/fp/reset` |

---

## 七、安全边界（这个模块到底动了什么）

安装时（`customize.sh`）：

1. 建 `/data/adb/xiaoba/` 目录结构
2. 拷 `xiaoba-daemon`（412KB）+ `xiaoba-cli` 到 `bin/`
3. 铺定位、代理模板
4. **清理旧版 v1 遗留挂载**

开机时（`service.sh`）：

1. 扫 `/proc/mounts`，解掉任何指向 xiaoba 的异常挂载
2. 检查 `/data/adb/xiaoba/autostart` 开关
   - 有 → `nohup daemon -d &` 后台拉起
   - 无 → 什么都不做
3. 写一行 `logs/boot.log`
4. `exit 0`（无论上面成败，绝不影响开机）

引擎运行时：

- **不做任何 mount / bind mount**（v1 用 bind mount 导致过 bootloop，v2 彻底放弃这条路）
- **不改任何系统属性**（不用 resetprop 写 `ro.*`）
- 只监听 `127.0.0.1:9377`，不对外网
- 指纹通过 `/data/adb/xiaoba/active_fp` 由 LSPosed 侧实时读取注入，重启也不需要

换环境的实质动作是**纯文件拷贝**：把 App 真实数据目录和 `/data/adb/xiaoba/envs/<envId>/data/` 互相同步，拷完把属主和 SELinux context 改回 App 自己的。

---

## 八、排错

**网页打不开**

```sh
/data/adb/xiaoba/bin/xiaoba-cli ping
```

- 报 `connect fail` → 引擎没起来，跑 `/data/adb/xiaoba/bin/xiaoba-daemon -d &`
- 有返回但浏览器白屏 → 换个浏览器，或清缓存

**App 列表显示成包名尾段的英文（Mm / Idlefish）**

说明这个 APK 的名称解析没命中。名称缓存文件在 `/data/adb/xiaoba/apps/labels.json`，删掉它并重启引擎会重新解析一次。

**切换报 `swap_fail`**

目标 App 数据目录权限不对，通常是 App 被卸载重装过（uid 变了）。删掉该环境重建一个。

**切换后 App 里还是旧账号**

先手动 `am force-stop <包名>` 再切。引擎自己会 force-stop，但如果你手动开着 App 可能抢先。

---

## 九、目录结构

```
/data/adb/xiaoba/
├── bin/
│   ├── xiaoba-daemon        412KB 引擎
│   └── xiaoba-cli           命令行客户端
├── envs/<envId>/
│   ├── meta.json            环境元数据
│   ├── fp.json              该环境的完整指纹
│   ├── data/                App 数据（切换时喂给 App 的就是这个）
│   └── snaps/               快照索引
├── apps/labels.json         App 中文名缓存
├── geo/                     定位模板
├── proxy/                   代理模板
├── slots/                   槽位（v2 仅兼容保留）
├── active.env               当前环境 ID
├── active_fp                当前生效指纹（LSPosed 实时读）
├── active_geo               当前定位
├── active_net               当前网络配置
├── daemon.sock              Unix socket
└── daemon.log               日志
```

---

## 十、版本

| 版本 | 变更 |
|---|---|
| 2.0.0 | 去掉 bind mount，改目录交换，解决 bootloop |
| 2.1.0 | B 型安装模块，只装不跑 |
| 2.2.0 | 完整 App 列表 UI（中文名）、机型/定位/代理选择、环境复制、改备注、指纹串修正、uptimeMs 修正 |
| 2.2.1 | 设备标识改真随机（/dev/urandom + 真实 TAC），修复自动分配不落盘 |
| 2.2.2 | 开机自启（文件开关）+ 模块界面按钮（开关/启停/状态/日志） |
| 2.2.3 | 模块卡片【操作】按钮，点一下直接跳浏览器打开操作界面 |
| **2.2.4** | **地图拖拽选点 + 代理在线填写；修 pkg_to_uid、iptables 下发、配置不实时生效** |

---

## 十一、源码与重新编译

```
xiaoba/
├── daemon/
│   ├── src/           C 源码（util/env/fp/snap/slot/apklabel/apps/cmd/http/main）
│   ├── web/index.html 前端源（改 UI 就改这个）
│   ├── tools/gen_ui.py   把 html 转成 src/ui.h（必须跑）
│   ├── build.sh       NDK 静态编译
│   └── test/          逻辑验证 + 名称解析测试
├── module-b/          模块打包源
├── tools/pack_module.py  打 zip（保 755 权限）
└── dist/              产物
```

改 UI：编辑 `daemon/web/index.html` → `python daemon/tools/gen_ui.py` → `sh daemon/build.sh` → `python tools/pack_module.py <版本>`