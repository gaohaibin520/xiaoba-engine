# 参与开发

## 这个项目在哪一层

```
┌──────────────────────────────────────┐
│  浏览器  http://127.0.0.1:9377        │  ← 改界面：daemon/web/index.html
├──────────────────────────────────────┤
│  xiaoba-daemon（静态 C 单文件二进制）  │  ← 改逻辑：daemon/src/*.c
│    ├─ HTTP 服务（只绑 127.0.0.1）      │
│    ├─ 目录交换（切环境）               │
│    ├─ 指纹生成（/dev/urandom）        │
│    └─ /data/adb/xiaoba/ 就是数据库     │
├──────────────────────────────────────┤
│  KernelSU 模块（拉起 daemon + WebUI）  │  ← 改安装/自启：module-b/
├──────────────────────────────────────┤
│  LSPosed 侧（读 active_fp 做注入）     │  ← 不在本仓库
└──────────────────────────────────────┘
```

**注意：更底层负责真正注入指纹 / 定位的 LSPosed 模块不在本仓库。**
本仓库产出的是「环境与指纹的编排层」——它负责生成自洽的指纹数据、管理环境目录、
把当前指纹写进 `active_fp`，以及提供 HTTP / CLI / MCP 接口。注入由外部模块读取这些文件完成。

## 环境准备

| 依赖 | 版本 | 说明 |
|---|---|---|
| Android NDK | r27 | 默认找 `toolchain/android-ndk-r27`，可用 `NDK=` 覆盖 |
| Python | 3.8+ | 只用于 `gen_ui.py` / `pack_module.py` |
| zlib | NDK sysroot 自带 | 静态库 `libz.a`，用于解 APK 里的 DEFLATE |

Windows 上用 Git Bash，Linux/macOS 直接跑。

## 构建

```sh
# 只有改了界面才需要这步：HTML → C 字符串头
python tools/gen_ui.py

# 编译（aarch64-linux-android30，全静态）
sh daemon/build.sh

# 只验界面是否与 ui.h 同步（CI 用）
python tools/gen_ui.py --check

# 打模块 zip
cp module/bin/xiaoba-daemon module-b/payload/bin/xiaoba-daemon
python tools/pack_module.py 2.2.4
```

### 改了界面但忘了跑 `gen_ui.py`

二进制里的界面不会变。这个坑很容易踩，所以提交前跑一次 `--check`：

```sh
python tools/gen_ui.py --check || echo "ui.h 过期了，先跑 python tools/gen_ui.py"
```

## 代码约定

### C

- C11，`-Os -flto -Wall -Wextra`，**提交前必须零警告**
- 编译目标是 `aarch64-linux-android30`，不要用 glibc 专有 API
- 静态链接（`-static`）：安卓上没有稳定 libc ABI 可指望
- 所有写文件走 `atomic_write()`（先 `.tmp` 再 `rename`），断电不留半个文件
- 所有落盘 JSON 走 `json_escape()`——中文和引号必须转义，否则前端解析炸
- 目录即数据库，不引 SQLite。文件数上百级别够用，且用户能直接看

### 前端

- 单页，**不引任何外部库**（CDN 在内网 / 代理断流时会让整页白板）
- `daemon/web/index.html` 是唯一源文件，`ui.h` 是它生成的，**别手改 ui.h**
- 所有 DOM 文本必须过 `esc()`（XSS 防护在 `esc()` 里）
- 地图那块（`MAP` / `renderMap` / `mapBind`）注释写得很细，动之前先读

### Shell（模块脚本）

- 目标 shell 是 Android 的 `mksh`，不是 bash。不要用 bash 专有语法
- `service.sh` / `action.sh` **必须 `exit 0`**：开机/操作按钮失败也不能让模块卡片报错
- 任何会删东西的脚本，先确认路径不是 `/data/adb/xiaoba` 本身

## 提交规范

```
<类型>: <一句话说明>

类型：
  feat     新功能
  fix      修复
  perf     性能
  refactor 重构（不改行为）
  docs     文档
  build    构建 / 打包
  chore    杂项
```

例子：

```
fix: pkg_to_uid 在 Android 14+ 返回 -1，改为三级回退

dumpsys 输出改版，userId= 字段消失。补 pm list packages -U
与 /data/system/packages.list 两条回退路径。
```

**每个 fix 请在 commit body 里写清「为什么会出错」**，这个项目的很多 bug 都是
「看着能跑，实际没生效」，只写「修了 X」以后没法维护。

## 测试

```sh
# 逻辑自测（纯 Python，不需要设备）
python daemon/test/verify_logic.py

# 真机（需要 root 和已装模块）
adb shell su -c '/data/adb/xiaoba/bin/xiaoba-daemon --client ping'
adb shell su -c 'curl -s http://127.0.0.1:9377/api/ping'
```

改了 `net_apply` / `pkg_to_uid` 这类东西，**必须在真机上验**，因为依赖具体系统的
`iptables` 和 `dumpsys` 输出格式，本地跑不出来。

## 设计红线

改动时不要碰这些，它们是踩过事故换来的：

1. **不用 `mount --bind`**。v1 因此 bootloop 过，数据全没。切换必须是纯文件操作。
2. **不改系统属性**（不 `resetprop`、不写 `ro.*`）。只写 `/data/adb/xiaoba/active_fp` 让外部模块读。
3. **HTTP 只绑 `127.0.0.1`**，不开监听对外。
4. **自启开关用文件**，不改 `service.sh`（会被重刷覆盖）。
5. **删任何东西前确认目标在 `/data/adb/xiaoba/` 或它正在管的那个 App 目录内**。

## 有问题

开 issue。提 bug 请带上：

- 机型 / Android 版本 / KernelSU 版本
- `adb shell su -c 'tail -50 /data/adb/xiaoba/daemon.log'`
- 复现步骤
- 如果是安装问题，附上 `/data/adb/modules/xiaoba_engine/` 的 `ls -la` 输出

如果你装了 **meta-hybrid** 之类的元模块，安装可能被它吞掉（只剩一个 `module.prop`），
这个问题请先确认模块目录里的文件数量，再提 issue。