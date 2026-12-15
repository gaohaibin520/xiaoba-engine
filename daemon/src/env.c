#include "xiaoba.h"

/* 环境目录即数据库：/data/adb/xiaoba/envs/<envId>/meta.json */

static void env_dir(const char *env_id, char *out, int outsz) {
    snprintf(out, (size_t)outsz, XB_ENVS "/%s", env_id);
}
static void env_meta(const char *env_id, char *out, int outsz) {
    snprintf(out, (size_t)outsz, XB_ENVS "/%s/meta.json", env_id);
}

int env_save(const env_t *e) {
    char dir[MAXPATH], path[MAXPATH];
    env_dir(e->env_id, dir, sizeof dir);
    env_meta(e->env_id, path, sizeof path);
    if (ensure_dir(dir) < 0) return -1;

    char buf[MAXBUF];
    int n = snprintf(buf, sizeof buf,
        "{\"envId\":\"%s\",\"pkg\":\"%s\",\"fpId\":\"%s\",\"geoId\":\"%s\","
        "\"proxyId\":\"%s\",\"slot\":\"%s\",\"state\":\"%s\",\"note\":\"%s\","
        "\"createdAt\":%ld,\"updatedAt\":%ld}",
        e->env_id, e->pkg, e->fp_id, e->geo_id, e->proxy_id, e->slot,
        state_name(e->state), e->note, e->created_at, e->updated_at);
    return atomic_write(path, buf, n);
}

int env_load(const char *env_id, env_t *e) {
    char path[MAXPATH];
    env_meta(env_id, path, sizeof path);
    char json[MAXBUF];
    if (read_file(path, json, sizeof json) <= 0) return -1;

    memset(e, 0, sizeof *e);
    js_get_str(json, "envId",   e->env_id, sizeof e->env_id);
    js_get_str(json, "pkg",     e->pkg, sizeof e->pkg);
    js_get_str(json, "fpId",    e->fp_id, sizeof e->fp_id);
    js_get_str(json, "geoId",   e->geo_id, sizeof e->geo_id);
    js_get_str(json, "proxyId", e->proxy_id, sizeof e->proxy_id);
    js_get_str(json, "slot",    e->slot, sizeof e->slot);
    js_get_str(json, "note",    e->note, sizeof e->note);
    char st[32];
    js_get_str(json, "state", st, sizeof st);
    e->state = state_parse(st);
    e->created_at = js_get_int(json, "createdAt", 0);
    e->updated_at = js_get_int(json, "updatedAt", 0);
    return e->env_id[0] ? 0 : -1;
}

/* 递归删除 */
static void rmrf(const char *path) {
    char cmd[MAXPATH + 64];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", path);
    int rc = system(cmd);
    (void)rc;
}

int env_delete_dir(const char *env_id) {
    char dir[MAXPATH];
    env_dir(env_id, dir, sizeof dir);
    rmrf(dir);
    return 0;
}

/* ---------- 命令 ---------- */

static void gen_env_id(const char *pkg, char *out, int outsz) {
    /* 取包名最后一段做前缀，加时间戳保证唯一 */
    const char *p = strrchr(pkg, '.');
    const char *base = p ? p + 1 : pkg;
    char clean[32] = {0};
    int i = 0;
    for (const char *q = base; *q && i < 24; q++)
        if (isalnum((unsigned char)*q)) clean[i++] = *q;
    if (!i) snprintf(clean, sizeof clean, "app");
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    snprintf(out, (size_t)outsz, "e_%s_%03ld%03ld_%03d",
             clean, (long)(ts.tv_sec % 1000), (long)(ts.tv_nsec / 1000000),
             (int)(getpid() % 1000));
}

int cmd_env_create(const char *json, char **reply) {
    char pkg[192], fp[96], geo[96], proxy[96], isolation[32], note[256];
    char fp_model[96];
    if (js_get_str(json, "pkg", pkg, sizeof pkg) < 0 || !pkg[0]) {
        reply_err(reply, "missing_pkg", "pkg is required");
        return 0;
    }
    js_get_str(json, "fpId",    fp, sizeof fp);
    js_get_str(json, "geoId",   geo, sizeof geo);
    js_get_str(json, "proxyId", proxy, sizeof proxy);
    js_get_str(json, "note",    note, sizeof note);
    js_get_str(json, "fpModel", fp_model, sizeof fp_model);
    js_get_str(json, "isolation", isolation, sizeof isolation);
    if (!isolation[0]) snprintf(isolation, sizeof isolation, "SLOT");

    /* App 是否已安装 */
    if (!pkg_is_installed(pkg)) {
        reply_err(reply, "app_not_installed", "target app not installed on device");
        return 0;
    }

    env_t e;
    memset(&e, 0, sizeof e);
    gen_env_id(pkg, e.env_id, sizeof e.env_id);
    snprintf(e.pkg, sizeof e.pkg, "%s", pkg);
    snprintf(e.fp_id, sizeof e.fp_id, "%s", fp[0] ? fp : "auto");
    snprintf(e.geo_id, sizeof e.geo_id, "%s", geo[0] ? geo : "auto");
    snprintf(e.proxy_id, sizeof e.proxy_id, "%s", proxy[0] ? proxy : "auto");
    snprintf(e.note, sizeof e.note, "%s", note);
    e.state = ST_CLEAN;
    e.created_at = e.updated_at = (long)time(NULL);

    /* 分配槽位 */
    if (slot_assign(pkg, e.slot, sizeof e.slot) < 0) {
        reply_err(reply, "no_free_slot", "all slots busy; archive some envs");
        return 0;
    }

    char dir[MAXPATH];
    env_dir(e.env_id, dir, sizeof dir);
    ensure_dir(dir);
    char snaps[MAXPATH];
    snprintf(snaps, sizeof snaps, "%s/snaps", dir);
    ensure_dir(snaps);

    /* 指纹落地。
     *
     * fp=auto 且有 fpModel（用户选了机型）→ 用用户选的机型生成，fpId 由 fp_model 自己定；
     * fp=auto 且无 fpModel             → fp_alloc 随机挑一个「用得最少」的机型；
     * fp 显式给了 fpId                  → 按该 fpId 生成。
     *
     * 注意：以前这里是「先 fp_alloc 再 fp_materialize_model」，
     * 结果 fp.json 被 model 版覆盖、meta.json 里却存着 fp_alloc 的 fpId，两者对不上，
     * 前端读 env_list 的 fpId 就以为是随机机型。现在合并成一个分支，只生成一次。 */
    extern int fp_alloc(const char *env_id, char *out, int outsz);
    extern int fp_materialize(const char *env_id, const char *fp_id);
    extern int fp_materialize_model(const char *env_id, const char *fp_id,
                                    const char *model, const char *seed);

    if (!strcmp(e.fp_id, "auto")) {
        char seed[256];
        snprintf(seed, sizeof seed, "%s#%lld#%d", e.env_id,
                 (long long)time(NULL), (int)(getpid() % 1000));
        if (fp_model[0]) {
            fp_materialize_model(e.env_id, NULL, fp_model, seed);
        } else {
            char nf[96];
            if (fp_alloc(e.env_id, nf, sizeof nf) == 0)
                snprintf(e.fp_id, sizeof e.fp_id, "%s", nf);
            else
                snprintf(e.fp_id, sizeof e.fp_id, "fp_default_generic");
        }
        /* 从刚写好的 fp.json 里把真实 fpId 读回来，保证 meta.json 与 fp.json 一致 */
        char fpp[MAXPATH], fpb[MAXBUF], realid[128];
        snprintf(fpp, sizeof fpp, XB_ENVS "/%s/fp.json", e.env_id);
        if (read_file(fpp, fpb, sizeof fpb) > 0 &&
            js_get_str(fpb, "fpId", realid, sizeof realid) == 0 && realid[0])
            snprintf(e.fp_id, sizeof e.fp_id, "%s", realid);
    } else {
        fp_materialize(e.env_id, e.fp_id);
    }

    env_save(&e);
    xb_log("env_create %s pkg=%s slot=%s fp=%s model=%s",
           e.env_id, e.pkg, e.slot, e.fp_id, fp_model[0] ? fp_model : "-");

    char epkg[512], efp[256], egeo[256], eproxy[256], eslot[128];
    json_escape(e.pkg, epkg, sizeof epkg);
    json_escape(e.fp_id, efp, sizeof efp);
    json_escape(e.geo_id, egeo, sizeof egeo);
    json_escape(e.proxy_id, eproxy, sizeof eproxy);
    json_escape(e.slot, eslot, sizeof eslot);

    reply_ok(reply, "{\"ok\":true,\"env\":{\"envId\":\"%s\",\"pkg\":\"%s\","
                    "\"slot\":\"%s\",\"fpId\":\"%s\",\"geoId\":\"%s\","
                    "\"proxyId\":\"%s\",\"state\":\"%s\"}}",
             e.env_id, epkg, eslot, efp, egeo, eproxy, state_name(e.state));
    return 0;
}

int cmd_env_list(const char *json, char **reply) {
    char pkgf[192], statef[32];
    js_get_str(json, "pkg", pkgf, sizeof pkgf);
    js_get_str(json, "state", statef, sizeof statef);
    long page = js_get_int(json, "page", 1);
    long size = js_get_int(json, "size", 50);
    if (page < 1) page = 1;
    if (size < 1 || size > 500) size = 50;

    DIR *d = opendir(XB_ENVS);
    if (!d) {
        reply_ok(reply, "{\"ok\":true,\"total\":0,\"page\":%ld,\"size\":%ld,\"items\":[]}", page, size);
        return 0;
    }

    /* 收集全部 */
    char ids[2048][96];
    int cnt = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && cnt < 2048) {
        if (de->d_name[0] == '.') continue;
        snprintf(ids[cnt++], 96, "%s", de->d_name);
    }
    closedir(d);

    /* 排序：按名字（含时间戳）倒序 —— 新环境在前 */
    for (int i = 0; i < cnt; i++)
        for (int j = i + 1; j < cnt; j++)
            if (strcmp(ids[i], ids[j]) < 0) {
                char t[96]; memcpy(t, ids[i], 96);
                memcpy(ids[i], ids[j], 96); memcpy(ids[j], t, 96);
            }

    size_t cap = MAXBIG;
    char *buf = malloc(cap);
    if (!buf) { reply_err(reply, "oom", "out of memory"); return 0; }
    int off = snprintf(buf, cap, "{\"ok\":true,\"items\":[");
    int matched = 0, emitted = 0;
    char label_cache[192] = {0}, label_val[256] = {0};

    for (int i = 0; i < cnt; i++) {
        env_t e;
        if (env_load(ids[i], &e) < 0) continue;
        if (pkgf[0] && strcmp(e.pkg, pkgf)) continue;
        if (statef[0] && strcmp(state_name(e.state), statef)) continue;
        matched++;
        long idx = matched - 1;
        if (idx < (page - 1) * size || idx >= page * size) continue;

        char snaps_count[512];
        snap_list(e.env_id, snaps_count, sizeof snaps_count);
        int sc = 0;
        for (char *p = snaps_count; *p; p++) if (*p == '{') sc++;

        /* App 名（同包名只查一次） */
        if (strcmp(label_cache, e.pkg) != 0) {
            pkg_label(e.pkg, label_val, sizeof label_val);
            snprintf(label_cache, sizeof label_cache, "%s", e.pkg);
        }

        /* 机型：从 envs/<id>/fp.json 取 modelKey / modelAlias，
         * 前端要显示「Xiaomi 14」而不是一串 fpId。老环境没有这两个字段时回退 fpId。 */
        char efpk[MAXPATH], fpbuf[MAXBUF], mkey[192] = {0}, malias[192] = {0};
        snprintf(efpk, sizeof efpk, XB_ENVS "/%s/fp.json", e.env_id);
        if (read_file(efpk, fpbuf, sizeof fpbuf) > 0) {
            js_get_str(fpbuf, "modelAlias", malias, sizeof malias);
            js_get_str(fpbuf, "modelKey",   mkey,   sizeof mkey);
            if (!malias[0]) {
                char mb[96] = {0};
                js_get_str(fpbuf, "MODEL", mb, sizeof mb);
                snprintf(malias, sizeof malias, "%s", mb);
            }
        }
        if (!malias[0]) snprintf(malias, sizeof malias, "%s", e.fp_id);

        char efpmodel[400];
        json_escape(malias, efpmodel, sizeof efpmodel);

        char epkg[512], elbl[600], efp[256], egeo[256], eproxy[256], enote[600], eslot[128];
        json_escape(e.pkg, epkg, sizeof epkg);
        json_escape(label_val, elbl, sizeof elbl);
        json_escape(e.fp_id, efp, sizeof efp);
        json_escape(e.geo_id, egeo, sizeof egeo);
        json_escape(e.proxy_id, eproxy, sizeof eproxy);
        json_escape(e.note, enote, sizeof enote);
        json_escape(e.slot, eslot, sizeof eslot);

        off += snprintf(buf + off, cap - (size_t)off,
            "%s{\"envId\":\"%s\",\"pkg\":\"%s\",\"label\":\"%s\",\"fpId\":\"%s\","
            "\"model\":\"%s\","
            "\"geoId\":\"%s\",\"proxyId\":\"%s\",\"slot\":\"%s\",\"state\":\"%s\","
            "\"snapCount\":%d,\"note\":\"%s\",\"createdAt\":%ld,\"updatedAt\":%ld}",
            emitted ? "," : "", e.env_id, epkg, elbl, efp, efpmodel, egeo, eproxy,
            eslot, state_name(e.state), sc, enote, e.created_at, e.updated_at);
        emitted++;
        if (off > (int)cap - 4096) break;
    }
    snprintf(buf + off, cap - (size_t)off, "],\"total\":%d,\"page\":%ld,\"size\":%ld}", matched, page, size);
    *reply = buf;
    return 0;
}

int cmd_env_get(const char *json, char **reply) {
    char id[96];
    if (js_get_str(json, "envId", id, sizeof id) < 0) {
        reply_err(reply, "missing_envId", "envId is required");
        return 0;
    }
    env_t e;
    if (env_load(id, &e) < 0) { reply_err(reply, "not_found", "env not found"); return 0; }

    char snaps[MAXBUF];
    snap_list(e.env_id, snaps, sizeof snaps);

    char elbl[600], enote[1024];
    pkg_label(e.pkg, elbl, sizeof elbl);
    json_escape(e.note, enote, sizeof enote);

    /* 本环境自己的指纹（详情页要展示的是「这个环境的指纹」，不是全局生效的那个）
     * 全局生效的另放 activeFp，前端用来判断「本环境是否正在生效」。 */
    char fpfile[MAXPATH], envfp[MAXBUF];
    const char *fpjson = "null";
    snprintf(fpfile, sizeof fpfile, XB_ENVS "/%s/fp.json", e.env_id);
    if (read_file(fpfile, envfp, sizeof envfp) > 0 && envfp[0] == '{') fpjson = envfp;

    char active[MAXBUF];
    const char *afp = "null";
    int is_active = 0;
    if (fp_current(active, sizeof active) == 0) {
        afp = active;
        /* active_fp 就是本环境那份 → 本环境正在生效 */
        if (strstr(active, e.fp_id) != NULL) is_active = 1;
    }

    char egeo2[256], eproxy2[256];
    json_escape(e.geo_id, egeo2, sizeof egeo2);
    json_escape(e.proxy_id, eproxy2, sizeof eproxy2);

    char *buf = malloc(MAXBIG);
    if (!buf) { reply_err(reply, "oom", "oom"); return 0; }
    snprintf(buf, MAXBIG,
        "{\"ok\":true,\"env\":{\"envId\":\"%s\",\"pkg\":\"%s\",\"label\":\"%s\","
        "\"fpId\":\"%s\",\"geoId\":\"%s\",\"proxyId\":\"%s\",\"slot\":\"%s\","
        "\"state\":\"%s\",\"note\":\"%s\",\"createdAt\":%ld,\"updatedAt\":%ld,"
        "\"isActive\":%d,\"fp\":%s,\"snapshots\":%s,\"activeFp\":%s}}",
        e.env_id, e.pkg, elbl, e.fp_id, egeo2, eproxy2, e.slot,
        state_name(e.state), enote, e.created_at, e.updated_at,
        is_active, fpjson, snaps[0] ? snaps : "[]", afp);
    *reply = buf;
    return 0;
}