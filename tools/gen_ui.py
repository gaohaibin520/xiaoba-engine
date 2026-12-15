#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""把 daemon/web/index.html 转成 daemon/src/ui.h（C 字符串常量）

为什么要有这一步：
  daemon 是静态二进制，没有文件系统依赖，前端必须编进二进制里。
  直接把 HTML 塞进 printf 风格的字符串会踩坑：
    - 里面的 " 会把 C 字符串切断
    - 里面的 \\n 会被 C 解释成换行，JS 里的正则就废了
  所以逐行转义，一行一个 C 字符串字面量，靠相邻字面量自动拼接。

用法：python tools/gen_ui.py [--check]
  --check 只对比，不写文件；内容一致返回 0，不一致返回 1
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SRC = os.path.join(ROOT, "daemon", "web", "index.html")
DST = os.path.join(ROOT, "daemon", "src", "ui.h")


def escape_line(s):
    out = []
    for ch in s:
        if ch == "\\":
            out.append("\\\\")
        elif ch == '"':
            out.append('\\"')
        elif ch == "\t":
            out.append("\\t")
        else:
            out.append(ch)
    return "".join(out)


def build():
    with open(SRC, "r", encoding="utf-8", newline="") as f:
        html = f.read()
    # 统一成 \n，避免 CRLF 混进 C 字符串
    html = html.replace("\r\n", "\n").replace("\r", "\n")
    lines = html.split("\n")

    buf = []
    buf.append('/* ============================================================')
    buf.append(' * ui.h —— Web 前端单页（自动生成，请勿手改）')
    buf.append(' *')
    buf.append(' * 源文件：web/index.html')
    buf.append(' * 重新生成：python tools/gen_ui.py')
    buf.append(' *')
    buf.append(' * 前端三段式导航：App 列表 → 该 App 的环境列表 → 环境详情')
    buf.append(' * v2.2.4 新增：高德地图选点、代理填写/测端口')
    buf.append(' * ============================================================ */')
    buf.append('')
    buf.append('#ifndef XIAOBA_UI_H')
    buf.append('#define XIAOBA_UI_H')
    buf.append('')
    buf.append('static const char *UI_HTML =')
    for i, ln in enumerate(lines):
        tail = "\\n" if i < len(lines) - 1 else ""
        buf.append('    "%s%s"' % (escape_line(ln), tail))
    # 结尾补分号
    buf[-1] = buf[-1] + ";"
    buf.append('')
    buf.append('#endif')
    buf.append('')
    return "\n".join(buf)


def main():
    if not os.path.exists(SRC):
        print("missing source:", SRC)
        return 2
    new = build()
    old = None
    if os.path.exists(DST):
        with open(DST, "r", encoding="utf-8", newline="") as f:
            old = f.read()
    if "--check" in sys.argv:
        if old == new:
            print("ui.h up to date")
            return 0
        print("ui.h DIFFERS from web/index.html")
        return 1
    with open(DST, "w", encoding="utf-8", newline="") as f:
        f.write(new)
    print("wrote %s (%d bytes)" % (DST, len(new.encode("utf-8"))))
    return 0


if __name__ == "__main__":
    sys.exit(main())