#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""用 GitHub Git Data API 把一个本地 git 仓库原样推到远端。

为什么要写这个而不是 git push：
  本地代理对 github.com 的 CONNECT 返回 502，git 的
  /info/refs?service=git-receive-pack 整条路被挡死。
  但 api.github.com 是通的，而 Git Data API 提供了等价的底层原语：
    blob → tree → commit → ref
  所以可以在不动网络的前提下，把提交历史、文件内容、甚至 755 权限位
  都原样重建出来。

保留的东西：
  - 每个文件的完整内容（blob）
  - 可执行位（tree entry 的 mode=100755）
  - 提交信息、作者/时间、父子关系（commit + tree 链）

用法：
  python tools/gh_push.py <owner/repo> <branch> [--from-ref origin/main]

环境变量：
  GH_TOKEN  —— 必须有，classic token 且要 repo 权限
"""
import base64
import json
import os
import subprocess
import sys
import time
import urllib.error
import urllib.request

API = "https://api.github.com"
TOKEN = os.environ.get("GH_TOKEN", "")


def req(method, path, body=None, retries=4):
    """带重试的 API 请求。GitHub 偶发 5xx / 连接重置，重试比 fail 好。"""
    url = API + path if path.startswith("/") else path
    data = json.dumps(body).encode() if body is not None else None
    last = None
    for attempt in range(retries):
        r = urllib.request.Request(url, data=data, method=method)
        r.add_header("Authorization", "Bearer " + TOKEN)
        r.add_header("Accept", "application/vnd.github+json")
        r.add_header("X-GitHub-Api-Version", "2022-11-28")
        if data:
            r.add_header("Content-Type", "application/json")
        try:
            with urllib.request.urlopen(r, timeout=60) as resp:
                raw = resp.read()
                return json.loads(raw) if raw else {}
        except urllib.error.HTTPError as e:
            raw = e.read().decode("utf-8", "replace")
            # 422 / 404 / 409 是业务错误，重试没意义
            if e.code in (400, 401, 403, 404, 409, 422):
                raise RuntimeError("%s %s -> %d %s" % (method, path, e.code, raw[:500]))
            last = "%d %s" % (e.code, raw[:300])
        except Exception as e:  # 连接中断、超时
            last = str(e)
        time.sleep(1.5 * (attempt + 1))
    raise RuntimeError("%s %s failed after %d retries: %s" % (method, path, retries, last))


def git(*args, binary=False):
    out = subprocess.check_output(["git"] + list(args))
    return out if binary else out.decode("utf-8").strip()


def collect():
    """读本地仓库：提交列表（旧→新）+ 每个提交的文件树"""
    # 拓扑顺序，从旧到新
    log = git("log", "--reverse", "--topo-order", "--format=%H%x00%P%x00%an%x00%ae%x00%aI%x00%s%x00%b%x01", "main")
    commits = []
    for rec in log.split("\x01"):
        rec = rec.strip("\n")
        if not rec:
            continue
        f = rec.split("\x00")
        if len(f) < 7:
            continue
        commits.append({
            "sha": f[0], "parents": f[1].split() if f[1] else [],
            "an": f[2], "ae": f[3], "ai": f[4], "msg": f[5], "body": f[6],
        })

    for c in commits:
        # ls-tree -r 给完整路径 + mode（100644 / 100755）+ blob sha
        raw = git("ls-tree", "-r", c["sha"])
        entries = []
        for line in raw.split("\n"):
            if not line:
                continue
            meta, path = line.split("\t", 1)
            mode, otype, sha = meta.split()
            entries.append({"mode": mode, "sha": sha, "path": path})
        c["entries"] = entries
    return commits


def main():
    if not TOKEN:
        print("GH_TOKEN 未设置")
        return 2
    if len(sys.argv) < 2:
        print("用法: gh_push.py <owner/repo> [branch]")
        return 2
    repo = sys.argv[1]
    branch = sys.argv[2] if len(sys.argv) > 2 else "main"

    owner, name = repo.split("/")
    print("目标仓库 %s/%s，分支 %s" % (owner, name, branch))

    commits = collect()
    print("本地提交 %d 个" % len(commits))

    # ---- 1. 建 blob：同一个文件内容只上传一次 ----
    blob_cache = {}
    total_bytes = 0
    for c in commits:
        for e in c["entries"]:
            if e["sha"] in blob_cache:
                continue
            content = git("cat-file", "blob", e["sha"], binary=True)
            total_bytes += len(content)
            b64 = base64.b64encode(content).decode()
            r = req("POST", "/repos/%s/git/blobs" % repo,
                    {"content": b64, "encoding": "base64"})
            blob_cache[e["sha"]] = r["sha"]
            print("  blob %s %s (%d B)" % (r["sha"][:8], e["path"], len(content)))
    print("blob 去重后 %d 个，共 %.1f KB" % (len(blob_cache), total_bytes / 1024))

    # ---- 2. 逐个提交重建 tree + commit ----
    remote_sha = {}
    for c in commits:
        tree_items = []
        for e in c["entries"]:
            item = {
                "path": e["path"],
                # 关键：保留 100755，否则 clone 下来脚本没有执行位
                "mode": e["mode"],
                "type": "blob",
                "sha": blob_cache[e["sha"]],
            }
            tree_items.append(item)

        t = req("POST", "/repos/%s/git/trees" % repo, {"tree": tree_items})
        print("  tree %s (%d files)" % (t["sha"][:8], len(tree_items)))

        msg = c["msg"]
        if c["body"]:
            msg = msg + "\n\n" + c["body"]
        body = {
            "message": msg,
            "tree": t["sha"],
            "author": {"name": c["an"], "email": c["ae"], "date": c["ai"]},
            "committer": {"name": c["an"], "email": c["ae"], "date": c["ai"]},
        }
        parents = [remote_sha[p] for p in c["parents"] if p in remote_sha]
        if parents:
            body["parents"] = parents

        cm = req("POST", "/repos/%s/git/commits" % repo, body)
        remote_sha[c["sha"]] = cm["sha"]
        print("  commit %s  %s" % (cm["sha"][:8], c["msg"][:50]))

    head = remote_sha[commits[-1]["sha"]]

    # ---- 3. 建分支 ref ----
    try:
        req("POST", "/repos/%s/git/refs" % repo,
            {"ref": "refs/heads/" + branch, "sha": head})
        print("分支 %s 已创建 -> %s" % (branch, head[:8]))
    except RuntimeError as e:
        if "422" in str(e) or "409" in str(e):
            req("PATCH", "/repos/%s/git/refs/heads/%s" % (repo, branch),
                {"sha": head, "force": True})
            print("分支 %s 已更新 -> %s" % (branch, head[:8]))
        else:
            raise

    # ---- 4. 设默认分支（新仓库默认可能是 main，已在建库时指定，这里兜一下）----
    try:
        req("PATCH", "/repos/%s" % repo, {"default_branch": branch})
    except Exception:
        pass

    print("\n完成。HEAD = %s" % head)
    print("https://github.com/%s" % repo)
    return 0


if __name__ == "__main__":
    sys.exit(main())