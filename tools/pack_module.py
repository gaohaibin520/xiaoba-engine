#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""打包 KernelSU/Magisk 模块 zip

为什么不用 Compress-Archive / zip：
  1. PowerShell 的 Compress-Archive 会写反斜杠路径，安卓侧解包会建出奇怪文件名
  2. Git Bash 的 chmod 在 NTFS 上无效，shell 脚本的可执行位会丢
  所以这里直接用 zipfile，手动写 external_attr 保住 755 / 644。

用法：python tools/pack_module.py [版本号]
"""
import os
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
MOD = os.path.join(ROOT, "module-b")
DIST = os.path.join(ROOT, "dist")

# 这些必须是 755（可执行）
EXEC_FILES = {
    "customize.sh",
    "service.sh",
    "action.sh",
    "payload/xiaoba-cli",
    "payload/bin/xiaoba-daemon",
    "META-INF/com/google/android/update-binary",
}


def add(zf, arcname, path, mode):
    zi = zipfile.ZipInfo(arcname)
    zi.date_time = (2026, 12, 15, 20, 0, 0)
    zi.compress_type = zipfile.ZIP_DEFLATED
    zi.external_attr = mode << 16
    with open(path, "rb") as f:
        zf.writestr(zi, f.read())


def main():
    ver = sys.argv[1] if len(sys.argv) > 1 else "2.2.2"
    os.makedirs(DIST, exist_ok=True)
    out = os.path.join(DIST, f"xiaoba-engine-module-{ver}.zip")
    if os.path.exists(out):
        os.remove(out)

    count = 0
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as zf:
        for base, dirs, files in os.walk(MOD):
            dirs.sort()
            for fn in sorted(files):
                full = os.path.join(base, fn)
                rel = os.path.relpath(full, MOD).replace("\\", "/")
                mode = 0o755 if rel in EXEC_FILES else 0o644
                add(zf, rel, full, mode)
                count += 1

    size = os.path.getsize(out)
    print(f"packed {count} files -> {out} ({size} bytes / {size/1024:.1f} KB)")

    # 自检：确认关键文件在包里且权限对
    with zipfile.ZipFile(out) as zf:
        need = ["module.prop", "customize.sh", "service.sh", "action.sh",
                "payload/bin/xiaoba-daemon", "payload/xiaoba-cli",
                "webroot/index.html",
                "META-INF/com/google/android/update-binary"]
        for n in need:
            try:
                info = zf.getinfo(n)
            except KeyError:
                print(f"  !! MISSING {n}")
                return 1
            perm = (info.external_attr >> 16) & 0o777
            print(f"  ok {n:46s} {perm:04o} {info.file_size:>8d}")
    return 0


if __name__ == "__main__":
    sys.exit(main())