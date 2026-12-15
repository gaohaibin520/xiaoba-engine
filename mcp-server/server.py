#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Xiaoba 环境引擎 MCP Server

把 xiaoba-daemon 的 Unix socket 封装成 MCP 工具。
支持 Unix socket（设备本地）与 TCP（adb forward 到 PC）两种传输。

环境变量：
  XIAOBA_SOCK  Unix socket 路径，默认 /data/adb/xiaoba/daemon.sock
  XIAOBA_HOST  若设置则走 TCP，例如 127.0.0.1
  XIAOBA_PORT  配合 XIAOBA_HOST，例如 9377
"""
import json
import os
import socket
import sys

try:
    from mcp.server.fastmcp import FastMCP
except ImportError:
    sys.stderr.write("缺少 mcp 依赖：pip install mcp\n")
    raise

SOCK_PATH = os.environ.get("XIAOBA_SOCK", "/data/adb/xiaoba/daemon.sock")
HOST = os.environ.get("XIAOBA_HOST", "")
PORT = int(os.environ.get("XIAOBA_PORT", "9377"))

mcp = FastMCP("xiaoba")


def call(cmd: str, **kwargs) -> dict:
    """向 daemon 发一行请求，读一行 JSON 回复。"""
    payload = (cmd + " " + json.dumps(kwargs, ensure_ascii=False) + "\n").encode("utf-8")

    if HOST:
        s = socket.create_connection((HOST, PORT), timeout=300)
    else:
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.settimeout(300)
        s.connect(SOCK_PATH)

    try:
        s.sendall(payload)
        buf = b""
        while not buf.endswith(b"\n"):
            chunk = s.recv(65536)
            if not chunk:
                break
            buf += chunk
    finally:
        s.close()

    text = buf.decode("utf-8", errors="replace").strip()
    if not text:
        return {"ok": False, "error": "empty_reply", "message": "daemon 未返回内容"}
    try:
        return json.loads(text)
    except json.JSONDecodeError:
        return {"ok": False, "error": "bad_json", "raw": text[:2000]}


# ---------------- 环境管理 ----------------

@mcp.tool()
def env_create(pkg: str, fp_id: str = "", geo_id: str = "",
               proxy_id: str = "", note: str = "", isolation: str = "SLOT") -> dict:
    """创建一个全新的干净 App 环境。

    会为该环境分配一套此前从未使用过的机型指纹（IMEI/AndroidID/MAC/机型全字段自洽），
    目标 App 在该环境内首次启动即处于"未登录的崭新状态"。

    Args:
        pkg: 目标应用包名，如 com.ss.android.ugc.aweme
        fp_id: 指定指纹ID，留空则自动分配全新的
        geo_id: 定位配置ID，留空为不改位置
        proxy_id: 代理配置ID，留空为直连
        note: 备注（账号名等）
        isolation: SLOT（槽位隔离，推荐）或 USER（多用户隔离）
    """
    return call("env_create", pkg=pkg, fpId=fp_id, geoId=geo_id,
                proxyId=proxy_id, note=note, isolation=isolation)


@mcp.tool()
def env_list(pkg: str = "", state: str = "", page: int = 1, size: int = 50) -> dict:
    """列出环境。

    Args:
        pkg: 按包名过滤，空为全部
        state: CLEAN / LOGIN_READY / SNAPSHOT_READY / ACTIVE / ARCHIVED
        page: 页码，从 1 开始
        size: 每页数量，1~500
    """
    return call("env_list", pkg=pkg, state=state, page=page, size=size)


@mcp.tool()
def env_get(env_id: str) -> dict:
    """环境详情，含快照链、指纹、定位、代理、槽位、状态。"""
    return call("env_get", envId=env_id)


@mcp.tool()
def env_activate(env_id: str) -> dict:
    """一键切换环境（换号）。

    一次调用完成：归档当前环境 → 解目标快照到槽位 → bind mount 到 App 数据目录
    → 原子切换指纹 → 切换代理/定位 → 拉起 App。
    返回各阶段耗时（毫秒）。

    不含 App 冷启动通常 < 800ms。
    """
    return call("env_activate", envId=env_id)


@mcp.tool()
def env_snapshot(env_id: str, level: int = 1, note: str = "") -> dict:
    """给环境拍快照。

    Args:
        env_id: 环境ID
        level: 0=全量基线，1=增量（只打包比上次快照新的文件）
        note: 备注
    """
    return call("env_snapshot", envId=env_id, level=level, note=note)


@mcp.tool()
def env_restore(env_id: str, snapshot_id: str = "") -> dict:
    """把环境还原到指定快照（不传 snapshot_id 走最新），还原后 App 免登录直接可用。"""
    return call("env_restore", envId=env_id, snapshotId=snapshot_id)


@mcp.tool()
def env_archive(env_id: str) -> dict:
    """归档环境：拍一次增量快照后释放槽位，仅保留快照文件。"""
    return call("env_archive", envId=env_id)


@mcp.tool()
def env_delete(env_id: str) -> dict:
    """彻底删除环境及其全部快照。"""
    return call("env_delete", envId=env_id)


@mcp.tool()
def env_status(env_id: str) -> dict:
    """查询环境运行状态：是否当前激活、App 进程是否存活、PID。"""
    return call("env_status", envId=env_id)


@mcp.tool()
def env_bind(env_id: str, account_label: str) -> dict:
    """给环境绑定账号备注（如手机号、昵称）。"""
    return call("env_bind", envId=env_id, accountLabel=account_label)


# ---------------- 指纹 ----------------

@mcp.tool()
def fingerprint_current() -> dict:
    """读取当前系统实际生效的指纹（active_fp）。"""
    return call("fingerprint_current")


@mcp.tool()
def fingerprint_reset() -> dict:
    """立即生成并应用一套全新指纹（无需重启，LSPosed 侧实时生效）。"""
    return call("fingerprint_reset")


# ---------------- 预留 ----------------

@mcp.tool()
def script_run(env_id: str, script_id: str, args: dict = None) -> dict:
    """（预留）在指定环境内运行自动化脚本（登录/上号）。

    当前 runner 未接入，会返回 SCRIPT_ENGINE_NOT_INSTALLED。
    接口与参数已固定，后续接入实现时调用方无需改动。
    """
    return call("script_run", envId=env_id, scriptId=script_id, args=args or {})


@mcp.tool()
def ping() -> dict:
    """检查 daemon 是否在线，返回版本与 PID。"""
    return call("ping")


if __name__ == "__main__":
    mcp.run(transport="stdio")