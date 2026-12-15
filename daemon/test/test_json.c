#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>

/* 把 util.c 的 JSON 逻辑原样复制过来验证（与生产代码同源） */

static const char *skip_ws(const char *p) {
    while (*p && isspace((unsigned char)*p)) p++;
    return p;
}

static const char *find_key(const char *json, const char *key) {
    char pat[256];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    size_t plen = strlen(pat);
    const char *p = json;
    while ((p = strstr(p, pat)) != NULL) {
        const char *q = skip_ws(p + plen);
        if (*q == ':') return skip_ws(q + 1);
        p += plen;
    }
    return NULL;
}

static const char *find_key_path(const char *json, const char *path) {
    const char *p = json;
    char seg[128];
    const char *dot = strchr(path, '.');
    if (!dot) return find_key(json, path);
    size_t n = (size_t)(dot - path);
    if (n >= sizeof seg) return NULL;
    memcpy(seg, path, n); seg[n] = 0;
    const char *obj = find_key(p, seg);
    if (!obj) return NULL;
    if (*obj != '{') return NULL;
    return find_key(obj, dot + 1);
}

int js_get_str(const char *json, const char *key, char *out, int outsz) {
    out[0] = 0;
    if (!json) return -1;
    const char *v = find_key_path(json, key);
    if (!v) return -1;
    if (*v == '"') {
        v++;
        int i = 0;
        while (*v && *v != '"' && i < outsz - 1) {
            if (*v == '\\' && v[1]) {
                v++;
                switch (*v) {
                    case 'n': out[i++] = '\n'; break;
                    case 't': out[i++] = '\t'; break;
                    case 'r': out[i++] = '\r'; break;
                    default:  out[i++] = *v;   break;
                }
            } else out[i++] = *v;
            v++;
        }
        out[i] = 0;
        return 0;
    }
    int i = 0;
    while (*v && *v != ',' && *v != '}' && i < outsz - 1) out[i++] = *v++;
    out[i] = 0;
    while (i > 0 && isspace((unsigned char)out[i-1])) out[--i] = 0;
    return out[0] ? 0 : -1;
}

/* ---------------- 测试 ---------------- */
static int pass = 0, fail = 0;

static void ck(const char *name, const char *got, const char *want) {
    if (strcmp(got, want) == 0) { pass++; }
    else { fail++; printf("  FAIL %-28s got=[%s] want=[%s]\n", name, got, want); }
}
static void cki(const char *name, int got, int want) {
    if (got == want) { pass++; }
    else { fail++; printf("  FAIL %-28s got=%d want=%d\n", name, got, want); }
}

int main(void) {
    char b[512];

    printf("=== JSON 解析器测试 ===\n");

    /* 1. 平铺 */
    const char *j1 = "{\"pkg\":\"com.a.b\",\"level\":0}";
    js_get_str(j1, "pkg", b, sizeof b);   ck("flat string", b, "com.a.b");
    js_get_str(j1, "level", b, sizeof b); ck("flat number", b, "0");

    /* 2. 嵌套（fp.json 的真实结构） */
    const char *j2 =
      "{\"fpId\":\"fp_x\",\"build\":{\"MODEL\":\"SM-G9910\",\"BRAND\":\"samsung\"},"
      "\"screen\":{\"width\":1080}}";
    js_get_str(j2, "fpId", b, sizeof b);            ck("nested top", b, "fp_x");
    js_get_str(j2, "build.MODEL", b, sizeof b);     ck("nested MODEL", b, "SM-G9910");
    js_get_str(j2, "build.BRAND", b, sizeof b);     ck("nested BRAND", b, "samsung");
    js_get_str(j2, "screen.width", b, sizeof b);    ck("nested width", b, "1080");

    /* 3. 转义 */
    const char *j3 = "{\"note\":\"a\\\"b\"}";
    js_get_str(j3, "note", b, sizeof b);            ck("escape quote", b, "a\"b");

    /* 4. 缺失键 */
    cki("missing key", js_get_str(j2, "nothere", b, sizeof b), -1);

    /* 5. 数字后面跟 } */
    const char *j4 = "{\"n\":42}";
    js_get_str(j4, "n", b, sizeof b);               ck("num before brace", b, "42");

    /* 6. 数字后面跟 , */
    const char *j5 = "{\"n\":42,\"m\":1}";
    js_get_str(j5, "n", b, sizeof b);               ck("num before comma", b, "42");

    /* 7. 空字符串值 */
    const char *j6 = "{\"e\":\"\"}";
    js_get_str(j6, "e", b, sizeof b);               ck("empty value", b, "");

    /* 8. 键名边界：pkg 不应匹配 xpkg */
    const char *j7 = "{\"xpkg\":\"BAD\",\"pkg\":\"GOOD\"}";
    js_get_str(j7, "pkg", b, sizeof b);             ck("key boundary", b, "GOOD");

    printf("\n=== HTTP 路由逻辑测试 ===\n");

    /* 模拟 path / query 分离 */
    struct { const char *raw; const char *path; const char *query; } cases[] = {
        {"/api/envs?pkg=com.a&size=10", "/api/envs", "pkg=com.a&size=10"},
        {"/api/ping", "/api/ping", ""},
        {"/api/envs?state=ACTIVE", "/api/envs", "state=ACTIVE"},
    };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        char p[256]; snprintf(p, sizeof p, "%s", cases[i].raw);
        char *q = strchr(p, '?');
        char qs[128] = {0};
        if (q) { *q = 0; snprintf(qs, sizeof qs, "%s", q + 1); }
        ck("route path", p, cases[i].path);
        ck("route query", qs, cases[i].query);
    }

    printf("\n=== URL 解码测试 ===\n");
    {
        char s1[] = "com%2Ea%2Eb";
        char *o = s1; char *r = s1;
        while (*r) {
            if (*r == '%' && r[1] && r[2]) { char h[3] = {r[1], r[2], 0}; *o++ = (char)strtol(h, NULL, 16); r += 3; }
            else if (*r == '+') { *o++ = ' '; r++; }
            else *o++ = *r++;
        }
        *o = 0;
        ck("url decode dot", s1, "com.a.b");
    }

    printf("\n=== 结果 ===\n");
    printf("通过 %d，失败 %d\n", pass, fail);
    return fail ? 1 : 0;
}