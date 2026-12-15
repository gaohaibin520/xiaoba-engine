#include "xiaoba.h"

/* ============================================================
 * apps.c —— App 列表 / 设备信息 / 指纹模板 / 定位模板 / 代理模板
 *
 * 设计原则：
 *   - 全部只读查询，绝不改动任何系统状态
 *   - 优先用 cmd package 一次性批量取，避免 N 次 fork
 *   - 失败时降级到 pm list packages（兼容老系统 / 极简 ROM）
 *   - 结果按 App 名做拼音之外的简单排序（保持稳定性），前端再做搜索过滤
 * ============================================================ */

/* ---------- JSON 字符串转义 ---------- */
void json_escape(const char *src, char *out, int outsz) {
    int o = 0;
    if (!src) { out[0] = 0; return; }
    for (const unsigned char *p = (const unsigned char *)src; *p && o < outsz - 2; p++) {
        switch (*p) {
            case '"':  out[o++] = '\\'; out[o++] = '"';  break;
            case '\\': out[o++] = '\\'; out[o++] = '\\'; break;
            case '\n': out[o++] = '\\'; out[o++] = 'n';  break;
            case '\r': out[o++] = '\\'; out[o++] = 'r';  break;
            case '\t': out[o++] = '\\'; out[o++] = 't';  break;
            default:
                if (*p < 0x20) {
                    o += snprintf(out + o, (size_t)(outsz - o), "\\u%04x", *p);
                } else {
                    out[o++] = (char)*p;
                }
        }
    }
    out[o] = 0;
}

int pkg_is_installed(const char *pkg) {
    if (!pkg || !pkg[0]) return 0;
    char out[64] = {0};
    run_get_output("pm list packages --user 0 2>/dev/null | grep -c '^package:%s$'", out, sizeof out, pkg);
    return atoi(out) > 0;
}

int pkg_apk_path(const char *pkg, char *out, int outsz) {
    out[0] = 0;
    char buf[1024];
    if (run_get_output("pm path '%s' 2>/dev/null | head -1", buf, sizeof buf, pkg) != 0) return -1;
    if (strncmp(buf, "package:", 8) != 0) return -1;
    snprintf(out, (size_t)outsz, "%s", buf + 8);
    return out[0] ? 0 : -1;
}

/* ---------- 名称缓存：APK 解析不便宜，缓存到文件，一次解析长期复用 ---------- */
#define LBL_CACHE_FILE  XB_ROOT "/apps/labels.json"
#define LBL_CACHE_MAX   48000

static char  g_lbl_cache[LBL_CACHE_MAX];
static int   g_lbl_loaded = 0;

static void lbl_cache_load(void) {
    if (g_lbl_loaded) return;
    g_lbl_loaded = 1;
    if (read_file(LBL_CACHE_FILE, g_lbl_cache, sizeof g_lbl_cache) <= 0)
        snprintf(g_lbl_cache, sizeof g_lbl_cache, "{}");
}

/* 缓存是扁平对象 {"pkg":"名",...}，直接按 "pkg" 查 */
static int lbl_cache_get(const char *pkg, char *out, int outsz) {
    out[0] = 0;
    lbl_cache_load();
    if (js_get_str(g_lbl_cache, pkg, out, outsz) == 0 && out[0]) return 0;
    return -1;
}

static void lbl_cache_put(const char *pkg, const char *label) {
    lbl_cache_load();
    char epkg[512], elbl[600], tail[1200];
    if (!label || !label[0]) return;
    json_escape(pkg, epkg, sizeof epkg);
    json_escape(label, elbl, sizeof elbl);

    /* 已存在则替换那条，避免 JSON 里出现重复键 */
    int len = (int)strlen(g_lbl_cache);
    char pat[600];
    snprintf(pat, sizeof pat, "\"%s\":\"", epkg);
    const char *h = strstr(g_lbl_cache, pat);
    if (h) {
        const char *vbeg = h + strlen(pat);
        const char *v = vbeg;
        while (*v && *v != '"') { if (*v == '\\' && v[1]) v++; v++; }
        if (*v == '"') {
            const char *vend = v + 1;
            /* 去掉后面的逗号（若有） */
            const char *after = vend;
            if (*after == ',') after++;
            char rebuilt[LBL_CACHE_MAX];
            int pre = (int)(h - g_lbl_cache);
            snprintf(rebuilt, sizeof rebuilt, "%.*s%s\"%s\"%s%s",
                     pre, g_lbl_cache, pat, elbl, vend, after);
            snprintf(g_lbl_cache, sizeof g_lbl_cache, "%s", rebuilt);
            atomic_write(LBL_CACHE_FILE, g_lbl_cache, (int)strlen(g_lbl_cache));
            return;
        }
    }
    /* 新增 */
    if (len > 2 && g_lbl_cache[len - 1] == '}') {
        snprintf(tail, sizeof tail, "%s,\"%s\":\"%s\"}",
                 len > 2 ? g_lbl_cache : "", epkg, elbl);
        if (len > 2) {
            g_lbl_cache[len - 1] = 0;
            snprintf(tail, sizeof tail, "%s,\"%s\":\"%s\"}", g_lbl_cache, epkg, elbl);
        } else {
            snprintf(tail, sizeof tail, "{\"%s\":\"%s\"}", epkg, elbl);
        }
        snprintf(g_lbl_cache, sizeof g_lbl_cache, "%s", tail);
        atomic_write(LBL_CACHE_FILE, g_lbl_cache, (int)strlen(g_lbl_cache));
    }
}

/* App 显示名：三级回退
 *   1) 缓存
 *   2) 直接解析 APK（AndroidManifest + resources.arsc）—— 最准，拿中文名
 *   3) dumpsys nonLocalizedLabel
 *   4) 包名最后一段首字母大写
 */
int pkg_label(const char *pkg, char *out, int outsz) {
    out[0] = 0;
    if (!pkg || !pkg[0]) return -1;

    if (lbl_cache_get(pkg, out, outsz) == 0) return 0;

    /* APK 解析 */
    char apk[MAXPATH];
    if (pkg_apk_path(pkg, apk, sizeof apk) == 0) {
        if (apk_label(apk, out, outsz) == 0 && out[0]) {
            lbl_cache_put(pkg, out);
            return 0;
        }
    }

    /* dumpsys */
    char cmd[512], buf[4096];
    snprintf(cmd, sizeof cmd,
        "dumpsys package '%s' 2>/dev/null | grep -m1 nonLocalizedLabel=", pkg);
    if (run_get_output("%s", buf, sizeof buf, cmd) == 0 && buf[0]) {
        const char *q = strstr(buf, "nonLocalizedLabel=");
        if (q) {
            q += 18;
            int i = 0;
            while (*q && *q != '\n' && *q != ' ' && i < outsz - 1) out[i++] = *q++;
            out[i] = 0;
            if (out[0]) { lbl_cache_put(pkg, out); return 0; }
        }
    }

    /* 包名尾段 */
    const char *p = strrchr(pkg, '.');
    const char *b = p ? p + 1 : pkg;
    int i = 0;
    for (const char *q = b; *q && i < outsz - 1; q++) out[i++] = *q;
    out[i] = 0;
    if (i > 0 && out[0] >= 'a' && out[0] <= 'z') out[0] = (char)(out[0] - 32);
    return 0;
}

/* 后台批量预热名称缓存（可选，让第一次打开界面更快） */
void *lbl_warm_thread(void *arg) {
    (void)arg;
    char pkgs[MAXBIG];
    if (run_get_output("pm list packages -3 --user 0 2>/dev/null", pkgs, sizeof pkgs, NULL) < 0)
        return NULL;
    char *save = NULL;
    char *line = strtok_r(pkgs, "\n", &save);
    char tmp[256];
    while (line) {
        if (strncmp(line, "package:", 8) == 0 && line[8]) {
            const char *pkg = line + 8;
            if (lbl_cache_get(pkg, tmp, sizeof tmp) != 0) {
                pkg_label(pkg, tmp, sizeof tmp);
            }
        }
        line = strtok_r(NULL, "\n", &save);
    }
    xb_log("label cache warmed");
    return NULL;
}

/* ---------- 系统 App 判定 ---------- */
static int is_system_pkg_flags(const char *flags_line) {
    /* dumpsys flags 里出现 [ SYSTEM ] 或 pkgFlags=[ ... SYSTEM ... ] */
    return strstr(flags_line, "SYSTEM") != NULL;
}

/* ---------- App 列表 ---------- */
int cmd_app_list(const char *json, char **reply) {
    char filter[192];
    long only_user = js_get_int(json, "userOnly", 1);   /* 默认只列第三方 */
    long with_label = js_get_int(json, "label", 1);     /* 默认带名字 */
    js_get_str(json, "q", filter, sizeof filter);

    /* 1) 拿包名列表（-3 只第三方，-s 只系统） */
    const char *flag = only_user ? "-3" : "";
    char pkgs[MAXBIG];
    char cmd[512];
    snprintf(cmd, sizeof cmd, "pm list packages --user 0 %s 2>/dev/null", flag);
    if (run_get_output("%s", pkgs, sizeof pkgs, cmd) < 0 || !pkgs[0]) {
        /* 降级：直接全量 */
        run_get_output("pm list packages 2>/dev/null", pkgs, sizeof pkgs);
    }

    /* 2) 收集「本引擎已建环境」的包名 → 统计每个包有几个环境 */
    char mine[4096] = {0};
    {
        DIR *d = opendir(XB_ENVS);
        if (d) {
            struct dirent *de;
            while ((de = readdir(d)) != NULL) {
                if (de->d_name[0] == '.') continue;
                char p[MAXPATH];
                snprintf(p, sizeof p, XB_ENVS "/%s/meta.json", de->d_name);
                char j[MAXBUF];
                if (read_file(p, j, sizeof j) <= 0) continue;
                char pk[192];
                if (js_get_str(j, "pkg", pk, sizeof pk) == 0 && pk[0]) {
                    size_t ln = strlen(mine);
                    snprintf(mine + ln, sizeof mine - ln, "\n%s\n", pk);
                }
            }
            closedir(d);
        }
    }

    char *buf = malloc(MAXBIG);
    if (!buf) { reply_err(reply, "oom", "out of memory"); return 0; }

    int off = snprintf(buf, MAXBIG, "{\"ok\":true,\"items\":[");
    int cnt = 0, first = 1;

    char *save = NULL;
    char *line = strtok_r(pkgs, "\n", &save);
    while (line && off < MAXBIG - 1024) {
        if (strncmp(line, "package:", 8) == 0) {
            const char *pkg = line + 8;
            if (pkg[0]) {
                /* 关键词过滤 */
                if (filter[0] && !strstr(pkg, filter)) { line = strtok_r(NULL, "\n", &save); continue; }

                /* 环境数 */
                int envcnt = 0;
                if (mine[0]) {
                    char pat[256];
                    snprintf(pat, sizeof pat, "\n%s\n", pkg);
                    const char *m = mine;
                    size_t pl = strlen(pat);
                    while ((m = strstr(m, pat)) != NULL) { envcnt++; m += pl; }
                }

                char lbl[256] = {0};
                if (with_label) {
                    pkg_label(pkg, lbl, sizeof lbl);
                } else {
                    snprintf(lbl, sizeof lbl, "%s", pkg);
                }

                char elbl[512], epkg[512];
                json_escape(lbl, elbl, sizeof elbl);
                json_escape(pkg, epkg, sizeof epkg);

                /* 判断系统 App：以 com.android. / com.google. / android 开头视为系统 */
                int sys = (strncmp(pkg, "com.android.", 12) == 0 ||
                           strncmp(pkg, "com.google.", 11) == 0 ||
                           strncmp(pkg, "android", 7) == 0);

                off += snprintf(buf + off, (size_t)(MAXBIG - off),
                    "%s{\"pkg\":\"%s\",\"label\":\"%s\",\"envCount\":%d,\"system\":%s}",
                    first ? "" : ",", epkg, elbl, envcnt, sys ? "true" : "false");
                first = 0;
                cnt++;
            }
        }
        line = strtok_r(NULL, "\n", &save);
    }

    off += snprintf(buf + off, (size_t)(MAXBIG - off), "],\"total\":%d}", cnt);
    *reply = buf;
    return 0;
}

/* ---------- 设备信息 ---------- */
int cmd_device_info(const char *json, char **reply) {
    (void)json;
    char model[96] = {0}, brand[96] = {0}, man[96] = {0}, device[96] = {0};
    char rel[32] = {0}, sdk[16] = {0}, abi[64] = {0}, fp[256] = {0};
    char rootm[64] = {0}, kernel[128] = {0};

    run_get_output("getprop ro.product.model",        model,  sizeof model,  NULL);
    run_get_output("getprop ro.product.brand",        brand,  sizeof brand,  NULL);
    run_get_output("getprop ro.product.manufacturer", man,    sizeof man,    NULL);
    run_get_output("getprop ro.product.device",       device, sizeof device, NULL);
    run_get_output("getprop ro.build.version.release",rel,    sizeof rel,    NULL);
    run_get_output("getprop ro.build.version.sdk",    sdk,    sizeof sdk,    NULL);
    run_get_output("getprop ro.product.cpu.abi",      abi,    sizeof abi,    NULL);
    run_get_output("getprop ro.build.fingerprint",    fp,     sizeof fp,     NULL);
    run_get_output("getprop ro.kernel.qemu",          rootm,  sizeof rootm,  NULL);
    run_get_output("uname -r",                        kernel, sizeof kernel, NULL);

    /* 当前生效指纹（引擎侧） */
    char curfp[MAXBUF] = {0};
    int has_active = (fp_current(curfp, sizeof curfp) == 0);

    char emodel[256], ebrand[256], eman[256], edevice[256], efp[600], eabi[256], ek[300];
    json_escape(model,  emodel,  sizeof emodel);
    json_escape(brand,  ebrand,  sizeof ebrand);
    json_escape(man,    eman,    sizeof eman);
    json_escape(device, edevice, sizeof edevice);
    json_escape(fp,     efp,     sizeof efp);
    json_escape(abi,    eabi,    sizeof eabi);
    json_escape(kernel, ek,      sizeof ek);

    int root = (getuid() == 0) ? 1 : 0;

    char *buf = malloc(MAXBIG);
    if (!buf) { reply_err(reply, "oom", "oom"); return 0; }
    snprintf(buf, MAXBIG,
        "{\"ok\":true,\"device\":{\"model\":\"%s\",\"brand\":\"%s\",\"manufacturer\":\"%s\","
        "\"device\":\"%s\",\"release\":\"%s\",\"sdk\":\"%s\",\"abi\":\"%s\","
        "\"fingerprint\":\"%s\",\"kernel\":\"%s\"},"
        "\"engine\":{\"version\":\"%s\",\"pid\":%d,\"root\":%s,\"hasActiveFp\":%s},"
        "\"fingerprint\":%s}",
        emodel, ebrand, eman, edevice, rel, sdk, eabi, efp, ek,
        XB_VER, (int)getpid(), root ? "true" : "false",
        has_active ? "true" : "false",
        has_active ? curfp : "null");
    *reply = buf;
    return 0;
}

/* ---------- 指纹机型模板 ----------
 * 直接读 fp.c 里的真实模板表，绝不在这里重复维护一份（避免两处不一致）。
 */
int cmd_fp_templates(const char *json, char **reply) {
    (void)json;
    extern int fp_template_dump(char *out, int outsz);
    char *buf = malloc(MAXBIG);
    if (!buf) { reply_err(reply, "oom", "oom"); return 0; }
    if (fp_template_dump(buf, MAXBIG) < 0) {
        free(buf);
        reply_err(reply, "internal", "template dump failed");
        return 0;
    }
    *reply = buf;
    return 0;
}

/* ---------- 定位模板列表 ---------- */
int cmd_geo_list(const char *json, char **reply) {
    (void)json;
    char *buf = malloc(MAXBIG);
    if (!buf) { reply_err(reply, "oom", "oom"); return 0; }
    int off = snprintf(buf, MAXBIG, "{\"ok\":true,\"items\":[");
    int first = 1;

    DIR *d = opendir(XB_ROOT "/geo");
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (de->d_name[0] == '.') continue;
            size_t ln = strlen(de->d_name);
            if (ln < 6 || strcmp(de->d_name + ln - 5, ".json")) continue;
            char id[96];
            snprintf(id, sizeof id, "%.*s", (int)(ln - 5), de->d_name);

            char p[MAXPATH], j[MAXBUF];
            snprintf(p, sizeof p, XB_ROOT "/geo/%s", de->d_name);
            if (read_file(p, j, sizeof j) <= 0) continue;

            char name[128] = {0}, lat[32] = {0}, lng[32] = {0}, addr[256] = {0};
            js_get_str(j, "name", name, sizeof name);
            js_get_str(j, "address", addr, sizeof addr);
            js_get_str(j, "lat", lat, sizeof lat);
            js_get_str(j, "lng", lng, sizeof lng);
            if (!name[0]) snprintf(name, sizeof name, "%s", id);

            char eid[128], en[256], ea[512], elat[64], elng[64];
            json_escape(id, eid, sizeof eid);
            json_escape(name, en, sizeof en);
            json_escape(addr, ea, sizeof ea);
            json_escape(lat, elat, sizeof elat);
            json_escape(lng, elng, sizeof elng);

            /* city/district/accuracy 给地图界面显示用（v2.2.4） */
            char city[64] = {0}, dist[64] = {0}, acc[32] = {0};
            js_get_str(j, "city", city, sizeof city);
            js_get_str(j, "district", dist, sizeof dist);
            js_get_str(j, "accuracy", acc, sizeof acc);
            char ecity[128], edist[128], eacc[64];
            json_escape(city, ecity, sizeof ecity);
            json_escape(dist, edist, sizeof edist);
            json_escape(acc, eacc, sizeof eacc);

            off += snprintf(buf + off, (size_t)(MAXBIG - off),
                "%s{\"geoId\":\"%s\",\"name\":\"%s\",\"address\":\"%s\","
                "\"lat\":\"%s\",\"lng\":\"%s\",\"city\":\"%s\",\"district\":\"%s\","
                "\"accuracy\":\"%s\"}",
                first ? "" : ",", eid, en, ea, elat, elng, ecity, edist, eacc);
            first = 0;
        }
        closedir(d);
    }
    snprintf(buf + off, (size_t)(MAXBIG - off), "]}");
    *reply = buf;
    return 0;
}

/* ---------- 代理模板列表 ---------- */
int cmd_proxy_list(const char *json, char **reply) {
    (void)json;
    char *buf = malloc(MAXBIG);
    if (!buf) { reply_err(reply, "oom", "oom"); return 0; }
    int off = snprintf(buf, MAXBIG, "{\"ok\":true,\"items\":[");
    int first = 1;

    DIR *d = opendir(XB_ROOT "/proxy");
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (de->d_name[0] == '.') continue;
            size_t ln = strlen(de->d_name);
            if (ln < 6 || strcmp(de->d_name + ln - 5, ".json")) continue;
            char id[96];
            snprintf(id, sizeof id, "%.*s", (int)(ln - 5), de->d_name);

            char p[MAXPATH], j[MAXBUF];
            snprintf(p, sizeof p, XB_ROOT "/proxy/%s", de->d_name);
            if (read_file(p, j, sizeof j) <= 0) continue;

            char name[128] = {0}, type[32] = {0}, host[128] = {0}, port[16] = {0};
            js_get_str(j, "name", name, sizeof name);
            js_get_str(j, "type", type, sizeof type);
            js_get_str(j, "host", host, sizeof host);
            js_get_str(j, "port", port, sizeof port);
            if (!name[0]) snprintf(name, sizeof name, "%s", id);

            char eid[128], en[256], et[64], eh[256], ep[32];
            json_escape(id, eid, sizeof eid);
            json_escape(name, en, sizeof en);
            json_escape(type, et, sizeof et);
            json_escape(host, eh, sizeof eh);
            json_escape(port, ep, sizeof ep);

            /* localPort：REDIRECT 真正打到的本地端口（v2.2.4） */
            long lp = js_get_int(j, "localPort", 0);
            char euser[128] = {0}, epass[128] = {0};
            js_get_str(j, "user", euser, sizeof euser);
            js_get_str(j, "pass", epass, sizeof epass);
            char eu[256], epw[256];
            json_escape(euser, eu, sizeof eu);
            json_escape(epass, epw, sizeof epw);

            off += snprintf(buf + off, (size_t)(MAXBIG - off),
                "%s{\"proxyId\":\"%s\",\"name\":\"%s\",\"type\":\"%s\","
                "\"host\":\"%s\",\"port\":\"%s\",\"localPort\":%ld,"
                "\"user\":\"%s\",\"hasPass\":%s}",
                first ? "" : ",", eid, en, et, eh, ep, lp, eu, epass[0] ? "true" : "false");
            first = 0;
        }
        closedir(d);
    }
    snprintf(buf + off, (size_t)(MAXBIG - off), "]}");
    *reply = buf;
    return 0;
}