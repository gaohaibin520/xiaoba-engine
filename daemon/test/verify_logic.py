#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""与 C 源码同逻辑的验证器：逐条复现 util.c 的 JSON 解析与 http.c 的路由，
用于在没有本机 C 编译器的情况下验证算法正确性。"""

import re
import sys
from urllib.parse import unquote_plus

WS = " \t\r\n"


# ---------- 复现 util.c: find_key ----------
def find_key(js, key, base=0):
    pat = '"%s"' % key
    start = base
    while True:
        i = js.find(pat, start)
        if i < 0:
            return None
        j = i + len(pat)
        while j < len(js) and js[j] in WS:
            j += 1
        if j < len(js) and js[j] == ':':
            j += 1
            while j < len(js) and js[j] in WS:
                j += 1
            return j
        start = i + len(pat)
    return None


# ---------- 复现 util.c: find_key_path ----------
def find_key_path(js, path, base=0):
    if "." not in path:
        return find_key(js, path, base)
    seg, rest = path.split(".", 1)
    pos = find_key(js, seg, base)
    if pos is None or js[pos] != "{":
        return None
    return find_key(js, rest, pos)


# ---------- 复现 util.c: js_get_str ----------
def js_get_str(js, key):
    if js is None:
        return None
    pos = find_key_path(js, key, 0)
    if pos is None:
        return None
    if js[pos] == '"':
        pos += 1
        out = []
        while pos < len(js) and js[pos] != '"':
            if js[pos] == "\\" and pos + 1 < len(js):
                pos += 1
                c = js[pos]
                out.append({"n": "\n", "t": "\t", "r": "\r"}.get(c, c))
            else:
                out.append(js[pos])
            pos += 1
        return "".join(out)
    out = []
    while pos < len(js) and js[pos] not in ",}":
        out.append(js[pos])
        pos += 1
    return "".join(out).rstrip(WS)


# ---------- 复现 http.c 的 path/query 拆分 ----------
def split_path_query(raw):
    i = raw.find("?")
    if i < 0:
        return raw, ""
    return raw[:i], raw[i + 1:]


def query_get(query, key):
    if not query:
        return ""
    pat = key + "="
    start = 0
    while True:
        i = query.find(pat, start)
        if i < 0:
            return ""
        if i == 0 or query[i - 1] == "&":
            j = i + len(pat)
            k = j
            while k < len(query) and query[k] != "&":
                k += 1
            return unquote_plus(query[j:k])
        start = i + len(pat)


# ---------- 测试框架 ----------
passed = 0
failed = 0


def ck(name, got, want):
    global passed, failed
    if got == want:
        passed += 1
    else:
        failed += 1
        print("  FAIL %-30s got=[%s] want=[%s]" % (name, got, want))


def cki(name, got, want):
    global passed, failed
    if got == want:
        passed += 1
    else:
        failed += 1
        print("  FAIL %-30s got=%r want=%r" % (name, got, want))


def section(t):
    print("\n=== %s ===" % t)


# ================= 测试开始 =================
section("JSON 解析（复现 util.c）")

j1 = '{"pkg":"com.a.b","level":0}'
ck("flat string", js_get_str(j1, "pkg"), "com.a.b")
ck("flat number", js_get_str(j1, "level"), "0")

j2 = ('{"fpId":"fp_x","build":{"MODEL":"SM-G9910","BRAND":"samsung"},'
      '"screen":{"width":1080}}')
ck("nested top", js_get_str(j2, "fpId"), "fp_x")
ck("nested MODEL", js_get_str(j2, "build.MODEL"), "SM-G9910")
ck("nested BRAND", js_get_str(j2, "build.BRAND"), "samsung")
ck("nested width", js_get_str(j2, "screen.width"), "1080")

j3 = '{"note":"a\\"b"}'
ck("escape quote", js_get_str(j3, "note"), 'a"b')

cki("missing key", js_get_str(j2, "nothere"), None)

ck("num before brace", js_get_str('{"n":42}', "n"), "42")
ck("num before comma", js_get_str('{"n":42,"m":1}', "n"), "42")
ck("empty value", js_get_str('{"e":""}', "e"), "")
ck("key boundary", js_get_str('{"xpkg":"BAD","pkg":"GOOD"}', "pkg"), "GOOD")

# 真实的 fp.json（fp.c 生成的结构）
fp_json = (
    '{"fpId":"e_test_001#0#1700000000",'
    '"build":{"MODEL":"22127RK46C","BRAND":"Redmi","MANUFACTURER":"Xiaomi",'
    '"DEVICE":"mondrian","PRODUCT":"mondrian","HARDWARE":"qcom",'
    '"BOARD":"kalama","SDK":34,"ABILIST":"arm64-v8a,armeabi-v7a",'
    '"FINGERPRINT":"Redmi/mondrian/mondrian:34/UKQ1.231003.002/V816.0.4.0.UMOMIXM:user/release-keys",'
    '"TAGS":"release-keys","TYPE":"user"},'
    '"screen":{"width":1220,"height":2712,"dpi":446,"density":446,"refreshRate":120},'
    '"net":{"wlanMac":"a4:50:46:12:34:56","androidId":"eb0f12aac2cbef27",'
    '"serial":"GZU720B8YSU6VUPA"}}'
)
ck("real fp MODEL", js_get_str(fp_json, "build.MODEL"), "22127RK46C")
ck("real fp BRAND", js_get_str(fp_json, "build.BRAND"), "Redmi")
ck("real fp SDK", js_get_str(fp_json, "build.SDK"), "34")
ck("real fp width", js_get_str(fp_json, "screen.width"), "1220")
ck("real fp wlanMac", js_get_str(fp_json, "net.wlanMac"), "a4:50:46:12:34:56")
ck("real fp fingerprint[0]", js_get_str(fp_json, "build.FINGERPRINT").split("/")[0], "Redmi")

section("HTTP 路由拆分（复现 http.c）")

for raw, ep, eq in [
    ("/api/envs?pkg=com.a&size=10", "/api/envs", "pkg=com.a&size=10"),
    ("/api/ping", "/api/ping", ""),
    ("/api/envs?state=ACTIVE", "/api/envs", "state=ACTIVE"),
    ("/?x=1", "/", "x=1"),
]:
    p, q = split_path_query(raw)
    ck("path  " + raw, p, ep)
    ck("query " + raw, q, eq)

section("query 取值")

ck("pkg", query_get("pkg=com.a&size=10", "pkg"), "com.a")
ck("size", query_get("pkg=com.a&size=10", "size"), "10")
ck("state", query_get("state=ACTIVE", "state"), "ACTIVE")
ck("missing", query_get("pkg=a", "nope"), "")
ck("url decode", query_get("pkg=com%2Ea%2Eb", "pkg"), "com.a.b")
ck("key boundary", query_get("xpkg=BAD&pkg=GOOD", "pkg"), "GOOD")

section("指纹生成自洽性（复现 fp.c 的模板约束）")

# 与 fp.c 的 tpls[] 一一对应（model, brand, manufacturer, device, sdk, w, h, renderer）
TPL = [
    ("2211133C", "Xiaomi", "Xiaomi", "fuxi", 34, 1080, 2400, "Adreno (TM) 740"),
    ("22127RK46C", "Redmi", "Xiaomi", "mondrian", 34, 1220, 2712, "Adreno (TM) 730"),
    ("PJC110", "OPPO", "OPPO", "OP4E1D", 34, 1080, 2412, "Adreno (TM) 710"),
    ("V2309A", "vivo", "vivo", "PD2309", 34, 1260, 2800, "Adreno (TM) 750"),
    ("REA-AN00", "HONOR", "HONOR", "REA-AN00", 33, 1224, 2700, "Adreno (TM) 644"),
    ("SM-S9110", "samsung", "samsung", "dm1q", 34, 1080, 2340, "Adreno (TM) 740"),
    ("Pixel 7", "google", "Google", "panther", 34, 1080, 2400, "Mali-G710"),
    ("PHB110", "OnePlus", "OnePlus", "OP5929L1", 34, 1440, 3216, "Adreno (TM) 740"),
    ("23127PN0CC", "Xiaomi", "Xiaomi", "houji", 34, 1200, 2670, "Adreno (TM) 750"),
    ("23049RAD8C", "Redmi", "Xiaomi", "marble", 33, 1080, 2400, "Adreno (TM) 642L"),
]

print("  模板数: %d" % len(TPL))
ck("模板数", len(TPL), 10)

# 每个模板必须自洽：品牌-厂商配对正确、屏幕比例合理、SDK 在 33~34
BAD = []
for m, br, man, dev, sdk, w, h, gpu in TPL:
    if br == "Redmi" and man != "Xiaomi":
        BAD.append((m, "Redmi 必须是 Xiaomi 出品"))
    if br in ("Xiaomi", "Redmi") and sdk not in (33, 34):
        BAD.append((m, "小米系 SDK 异常"))
    if not (2.0 <= h / w <= 2.4):
        BAD.append((m, "屏幕比例异常 %.2f" % (h / w)))
    if sdk == 34 and "Adreno (TM) 6" in gpu:
        BAD.append((m, "SDK34 配了老 GPU"))
    if m == "Pixel 7" and "Adreno" in gpu:
        BAD.append((m, "Pixel 用 Mali 不是 Adreno"))

cki("模板自洽问题数", len(BAD), 0)
for b in BAD:
    print("     -", b)

section("IMEI Luhn 校验（复现 fp.c）")


def luhn_imei(seed_digits14):
    s = 0
    for i, d in enumerate(seed_digits14):
        if i % 2 == 1:
            d *= 2
            if d > 9:
                d -= 9
        s += d
    return (10 - s % 10) % 10


def luhn_valid(imei15):
    s = 0
    for i, c in enumerate(imei15):
        d = int(c)
        if i % 2 == 1:
            d *= 2
            if d > 9:
                d -= 9
        s += d
    return s % 10 == 0


samples = [
    [8, 6, 9, 0, 1, 2, 3, 4, 9, 3, 2, 9, 3, 5],
    [3, 5, 1, 2, 3, 4, 5, 6, 7, 8, 9, 0, 1, 2],
    [8, 6, 4, 0, 5, 5, 0, 0, 1, 2, 3, 4, 5, 6],
]
for s14 in samples:
    chk = luhn_imei(s14)
    full = "".join(str(x) for x in s14) + str(chk)
    cki("Luhn 校验通过 " + full[:8] + "...", luhn_valid(full), True)

section("结果")
print("通过 %d，失败 %d" % (passed, failed))
sys.exit(0 if failed == 0 else 1)