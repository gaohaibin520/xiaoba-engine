#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""截真机 UI 图 —— 数据直连 adb forward 出去的引擎

前置：
  adb forward tcp:19377 tcp:9377   （已在挂）
  dist/ui_preview.html 里 API 基址已改到 http://127.0.0.1:19377/api

用法：python tools/shot_ui.py
"""
import asyncio
import os
import sys
import urllib.parse

from playwright.async_api import async_playwright

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
OUTDIR = os.path.join(ROOT, "dist", "shots")
PREVIEW = os.path.join(ROOT, "dist", "ui_preview.html")
URL = "file:///" + PREVIEW.replace("\\", "/").lstrip("/")

# 手机尺寸：一加 PKX110 逻辑分辨率 1260x2800 @453dpi → CSS 约 393x874
VP_W, VP_H = 393, 874


async def main() -> int:
    os.makedirs(OUTDIR, exist_ok=True)
    async with async_playwright() as p:
        browser = await p.chromium.launch()
        ctx = await browser.new_context(
            viewport={"width": VP_W, "height": VP_H},
            device_scale_factor=2,      # 2x 出图，看着清楚
            locale="zh-CN",
            timezone_id="Asia/Shanghai",
        )
        page = await ctx.new_page()
        page.on("console", lambda m: print(f"  [console] {m.type}: {m.text}"))
        page.on("pageerror", lambda e: print(f"  [pageerror] {e}"))

        print(f"open {URL}")
        await page.goto(URL)
        await page.wait_for_timeout(2500)   # 等 fetch 回来 + 渲染

        # 1. App 列表
        f1 = os.path.join(OUTDIR, "01_apps.png")
        await page.screenshot(path=f1, full_page=True)
        print(f"saved {f1}")

        # 统计页面上出现了多少个 App 行
        rows = await page.eval_on_selector_all(
            "[data-pkg], .app-row, .row, li",
            "els => els.map(e => e.innerText).filter(t => t && t.includes('.')).slice(0, 5)"
        )
        print(f"  前 5 行：{rows}")

        # 2. 点第一个 App，进环境列表
        clicked = False
        for sel in ("[data-pkg]", ".app-row", ".row"):
            try:
                el = await page.query_selector(sel)
                if el:
                    await el.click()
                    clicked = True
                    break
            except Exception:
                continue
        if clicked:
            await page.wait_for_timeout(1800)
            f2 = os.path.join(OUTDIR, "02_envs.png")
            await page.screenshot(path=f2, full_page=True)
            print(f"saved {f2}")

        # 3. 打开「新建环境」弹层
        opened = False
        for sel in ("text=新建环境", "text=＋ 新建", ".fab"):
            try:
                el = await page.query_selector(sel)
                if el:
                    await el.click()
                    opened = True
                    break
            except Exception:
                continue
        if opened:
            await page.wait_for_timeout(1500)
            f3 = os.path.join(OUTDIR, "03_create.png")
            await page.screenshot(path=f3, full_page=True)
            print(f"saved {f3}")

        await browser.close()
    return 0


if __name__ == "__main__":
    sys.exit(asyncio.run(main()))