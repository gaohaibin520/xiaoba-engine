# Xiaoba 环境引擎 MCP Server

把 `xiaoba-daemon` 的 Unix socket 封装成 MCP 工具，供 AI / 自动化脚本一键换号。

## 位置

默认 socket：`/data/adb/xiaoba/daemon.sock`
可从环境变量 `XIAOBA_SOCK` 覆盖。

## 工具

| 工具 | 说明 |
|---|---|
| `env_create` | 新建干净环境（自动分配未用过的机型指纹） |
| `env_list` | 列出环境，按 App / 状态过滤、分页 |
| `env_get` | 环境详情（含快照链） |
| `env_activate` | **一键换号**：数据+指纹+定位+IP 一次切换，返回各阶段耗时 |
| `env_snapshot` | 拍快照（0 全量 / 1 增量） |
| `env_restore` | 还原到指定快照 |
| `env_archive` | 归档，释放槽位 |
| `env_delete` | 删除环境与快照 |
| `env_status` | 运行状态（是否 ACTIVE / 进程是否在跑） |
| `env_bind` | 给环境绑定账号备注 |
| `fingerprint_current` | 读当前生效的指纹 |
| `fingerprint_reset` | 立即换一套新指纹（不重启） |
| `script_run` | 预留：环境内自动化脚本 |

## 安装

```bash
pip install mcp
```

## 运行（stdio）

```bash
python server.py
```

在 Claude / 其他 MCP 客户端里配置：

```json
{
  "mcpServers": {
    "xiaoba": {
      "command": "python",
      "args": ["/path/to/xiaoba/mcp-server/server.py"],
      "env": { "XIAOBA_SOCK": "/data/adb/xiaoba/daemon.sock" }
    }
  }
}
```

> 手机上的 socket 需要通过 adb forward 或直接在设备上跑 Python（Termux）。  
> 若走 PC 侧，可先 `adb forward tcp:9377 localabstract:/data/adb/xiaoba/daemon.sock`，
> 然后用 `XIAOBA_HOST=127.0.0.1 XIAOBA_PORT=9377` 走 TCP。

## 典型用法

```
1. env_create    pkg=com.some.app            → e_xxx_001
2. env_activate  envId=e_xxx_001             → App 拉起，人工/脚本登录
3. env_snapshot  envId=e_xxx_001 level=0     → 保存登录态
4. env_create    pkg=com.some.app            → e_xxx_002（全新指纹）
5. env_activate  envId=e_xxx_002
6. env_snapshot  envId=e_xxx_002 level=0
7. env_activate  envId=e_xxx_001             → 回到第一个号，免登录
```