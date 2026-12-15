#include "xiaoba.h"
#include <stdarg.h>

/* 命令实现：env_activate / snapshot / restore / archive / delete / status / bind / script_run */

static int global_lock(void) {
    int fd = open(XB_GLOCK, O_CREAT | O_RDWR, 0600);
    if (fd < 0) return -1;
    if (flock(fd, LOCK_EX) < 0) { close(fd); return -1; }
    return fd;
}
static void global_unlock(int fd) {
    if (fd >= 0) { flock(fd, LOCK_UN); close(fd); }
}

static int read_active_env(char *out, int outsz) {
    int n = read_file(XB_ACTIVE_ENV, out, outsz);
    if (n <= 0) out[0] = 0;
    return n;
}

/* 从 App 里找 launcher activity */
static int find_launcher(const char *pkg, char *out, int outsz) {
    char cmd[512];
    snprintf(cmd, sizeof cmd,
        "cmd package resolve-activity --brief %s 2>/dev/null | tail -1", pkg);
    if (run_get_output("%s", out, outsz, cmd) == 0 && strchr(out, '/')) return 0;
    snprintf(out, (size_t)outsz, "%s/.MainActivity", pkg);
    return 0;
}

int cmd_env_activate(const char *json, char **reply) {
    char env_id[96];
    if (js_get_str(json, "envId", env_id, sizeof env_id) < 0 || !env_id[0]) {
        reply_err(reply, "missing_envId", "envId is required");
        return 0;
    }
    env_t e;
    if (env_load(env_id, &e) < 0) { reply_err(reply, "not_found", "env not found"); return 0; }

    long t0 = now_ms();
    int gl = global_lock();
    if (gl < 0) { reply_err(reply, "lock_fail", "cannot acquire global lock"); return 0; }

    /* 1) 归档当前环境：把 App 数据存回当前环境目录 */
    char cur[96];
    read_active_env(cur, sizeof cur);
    if (cur[0] && strcmp(cur, env_id)) {
        env_t ce;
        if (env_load(cur, &ce) == 0) {
            if (env_swap_save(cur, ce.pkg) == 0) {
                ce.state = ST_SNAPSHOT_READY;
                ce.updated_at = (long)time(NULL);
                env_save(&ce);
            } else {
                xb_log("save current env %s data failed (skip)", cur);
            }
        }
    }
    long t_snap = now_ms();

    /* 2) 清理历史遗留挂载（v1 兼容） */
    const char *slot = e.slot;
    if (!slot[0]) {
        if (slot_assign(e.pkg, e.slot, sizeof e.slot) < 0) {
            global_unlock(gl);
            reply_err(reply, "no_slot", "cannot assign slot");
            return 0;
        }
        slot = e.slot;
    }
    slot_unbind(e.pkg);
    slot_prepare(slot);

    /* 3) 停 App，确保数据目录不被占用 */
    char fstop[256];
    run_get_output("am force-stop '%s' 2>/dev/null", fstop, sizeof fstop, e.pkg);
    { int r = system("true"); (void)r; }

    /* 4) 把目标环境的数据交换到 App 真实目录（纯文件操作，不碰挂载表） */
    int has_data = 0;
    {
        char ed[MAXPATH];
        env_data_dir(env_id, ed, sizeof ed);
        struct stat st;
        has_data = (stat(ed, &st) == 0);
    }
    if (env_swap_load(env_id, e.pkg) < 0) {
        global_unlock(gl);
        reply_err(reply, "swap_fail", "data swap failed");
        return 0;
    }
    long t_extract = now_ms();

    /* 5) 原子切指纹 */
    char fpp[MAXPATH];
    snprintf(fpp, sizeof fpp, XB_ENVS "/%s/fp.json", env_id);
    struct stat st;
    if (stat(fpp, &st) != 0) fp_materialize(env_id, e.fp_id);
    fp_apply(fpp);
    long t_fp = now_ms();

    /* 5) 网络 + 定位 */
    net_apply(e.proxy_id[0] ? e.proxy_id : "auto",
              e.geo_id[0] ? e.geo_id : "auto", e.pkg);
    long t_net = now_ms();

    /* 6) 记录 ACTIVE 并拉起 */
    atomic_write(XB_ACTIVE_ENV, env_id, (int)strlen(env_id));
    e.state = ST_ACTIVE;
    e.updated_at = (long)time(NULL);
    env_save(&e);

    char act[MAXPATH];
    find_launcher(e.pkg, act, sizeof act);
    run_async("sleep 0.2; am start -n '%s' 2>/dev/null || monkey -p %s -c android.intent.category.LAUNCHER 1 >/dev/null 2>&1",
              act, e.pkg);

    global_unlock(gl);

    long t_end = now_ms();
    xb_log("activate %s cost=%ldms (save=%ld swap=%ld fp=%ld net=%ld)",
           env_id, t_end - t0, t_snap - t0, t_extract - t_snap,
           t_fp - t_extract, t_net - t_fp);

    reply_ok(reply, "{\"ok\":true,\"envId\":\"%s\",\"pkg\":\"%s\",\"slot\":\"%s\","
                    "\"state\":\"ACTIVE\",\"hadData\":%s,\"mode\":\"swap\",\"costMs\":%ld,"
                    "\"breakdown\":{\"save\":%ld,\"swap\":%ld,"
                    "\"fingerprint\":%ld,\"network\":%ld,\"launch\":%ld}}",
             e.env_id, e.pkg, e.slot, has_data ? "true" : "false", t_end - t0,
             t_snap - t0, t_extract - t_snap,
             t_fp - t_extract, t_net - t_fp, t_end - t_net);
    return 0;
}

int cmd_env_snapshot(const char *json, char **reply) {
    /* v2 语义：快照 = 把 App 当前真实数据保存进该环境的 data 目录
     * 不再依赖槽位挂载，任何环境都能拍（只要它当前是 ACTIVE） */
    char env_id[96], note[256];
    if (js_get_str(json, "envId", env_id, sizeof env_id) < 0) {
        reply_err(reply, "missing_envId", "envId is required");
        return 0;
    }
    js_get_str(json, "note", note, sizeof note);
    long level = js_get_int(json, "level", 0);

    env_t e;
    if (env_load(env_id, &e) < 0) { reply_err(reply, "not_found", "env not found"); return 0; }

    int gl = global_lock();
    if (gl < 0) { reply_err(reply, "lock_fail", "lock"); return 0; }

    char cur[96];
    read_active_env(cur, sizeof cur);

    if (!cur[0] || strcmp(cur, env_id)) {
        global_unlock(gl);
        reply_err(reply, "not_active",
                  "only the active env can be saved; activate it first");
        return 0;
    }

    /* 存盘：App 真实目录 -> 环境 data 目录 */
    int rc = env_swap_save(env_id, e.pkg);
    if (rc < 0) {
        global_unlock(gl);
        reply_err(reply, "save_fail", "data save failed");
        return 0;
    }

    /* 更新元数据 */
    if (e.state == ST_ACTIVE) {
        /* 保持 ACTIVE */
    } else {
        e.state = ST_SNAPSHOT_READY;
    }
    e.updated_at = (long)time(NULL);
    env_save(&e);

    /* 统计体积 */
    long sz = 0;
    {
        char ed[MAXPATH], cmd[1200];
        env_data_dir(env_id, ed, sizeof ed);
        snprintf(cmd, sizeof cmd, "du -sk '%s' 2>/dev/null | cut -f1", ed);
        char out[64] = {0};
        run_get_output("%s", out, sizeof out, cmd);
        if (out[0]) sz = strtol(out, NULL, 10) * 1024L;
    }

    global_unlock(gl);
    xb_log("snapshot %s saved (level=%ld size=%ld)", env_id, level, sz);

    reply_ok(reply, "{\"ok\":true,\"envId\":\"%s\",\"level\":%ld,\"bytes\":%ld,"
                    "\"mode\":\"swap\",\"note\":\"%s\"}",
             env_id, level, sz, note);
    return 0;
}

int cmd_env_restore(const char *json, char **reply) {
    /* restore = activate（activate 会自动解最新快照并对齐指纹） */
    return cmd_env_activate(json, reply);
}

int cmd_env_archive(const char *json, char **reply) {
    char env_id[96];
    if (js_get_str(json, "envId", env_id, sizeof env_id) < 0) {
        reply_err(reply, "missing_envId", "envId is required");
        return 0;
    }
    env_t e;
    if (env_load(env_id, &e) < 0) { reply_err(reply, "not_found", "env not found"); return 0; }

    int gl = global_lock();
    if (gl < 0) { reply_err(reply, "lock_fail", "lock"); return 0; }

    char cur[96]; read_active_env(cur, sizeof cur);
    if (cur[0] && !strcmp(cur, env_id)) {
        /* 归档前把 App 当前数据存进环境目录 */
        env_swap_save(env_id, e.pkg);
        slot_unbind(e.pkg);
        char fstop[256];
        run_get_output("am force-stop '%s' 2>/dev/null", fstop, sizeof fstop, e.pkg);
        unlink(XB_ACTIVE_ENV);
    }
    e.state = ST_ARCHIVED;
    e.updated_at = (long)time(NULL);
    env_save(&e);
    global_unlock(gl);

    reply_ok(reply, "{\"ok\":true,\"envId\":\"%s\",\"state\":\"ARCHIVED\"}", env_id);
    return 0;
}

int cmd_env_delete(const char *json, char **reply) {
    char env_id[96];
    if (js_get_str(json, "envId", env_id, sizeof env_id) < 0) {
        reply_err(reply, "missing_envId", "envId is required");
        return 0;
    }
    int gl = global_lock();
    if (gl < 0) { reply_err(reply, "lock_fail", "lock"); return 0; }

    char cur[96]; read_active_env(cur, sizeof cur);
    env_t e;
    int loaded = (env_load(env_id, &e) == 0);
    int was_active = (loaded && cur[0] && !strcmp(cur, env_id));

    char wiped[8] = "0";
    if (was_active) {
        /* 删的是「当前正在用」的环境，光删 envs/<id>/ 不够 ——
         * App 的真实数据目录 /data/user/0/<pkg> 还留着那个账号的登录态，
         * 下次打开 App 看到的还是它，而且 active_fp 还指着这块已删的指纹。
         * 所以：force-stop → 清空真实数据目录 → 解绑槽位 → 删三个 active 标记。
         * 同时把 activeFp 一起清掉，避免 LSPosed 侧读到已删环境的指纹。 */
        char q[512];
        snprintf(q, sizeof q, "am force-stop %s 2>/dev/null", e.pkg);
        int rc1 = system(q); (void)rc1;

        char real[MAXPATH];
        app_real_dir(e.pkg, real, sizeof real);
        struct stat st;
        if (stat(real, &st) == 0) {
            char cmd[1200];
            snprintf(cmd, sizeof cmd,
                "rm -rf '%s'/* '%s'/.[!.]* 2>/dev/null", real, real);
            int rc2 = system(cmd); (void)rc2;
            snprintf(wiped, sizeof wiped, "1");
            xb_log("env_delete wipe real dir pkg=%s dir=%s", e.pkg, real);
        }
        slot_unbind(e.pkg);
        unlink(XB_ACTIVE_ENV);
        unlink(XB_ACTIVE_FP);
        unlink(XB_ACTIVE_GEO);
        unlink(XB_ACTIVE_NET);
    }
    env_delete_dir(env_id);
    global_unlock(gl);

    xb_log("env_delete %s active=%d wiped=%s", env_id, was_active, wiped);
    reply_ok(reply, "{\"ok\":true,\"envId\":\"%s\",\"deleted\":true,"
                    "\"wasActive\":%s,\"dataWiped\":%s}",
             env_id, was_active ? "true" : "false", wiped);
    return 0;
}

int cmd_env_status(const char *json, char **reply) {
    char env_id[96];
    if (js_get_str(json, "envId", env_id, sizeof env_id) < 0) {
        reply_err(reply, "missing_envId", "envId is required");
        return 0;
    }
    env_t e;
    if (env_load(env_id, &e) < 0) { reply_err(reply, "not_found", "env not found"); return 0; }

    char cur[96]; read_active_env(cur, sizeof cur);
    int is_active = cur[0] && !strcmp(cur, env_id);

    char ps[512];
    run_get_output("pidof %s 2>/dev/null", ps, sizeof ps, e.pkg);
    int running = ps[0] != 0;

    reply_ok(reply, "{\"ok\":true,\"envId\":\"%s\",\"state\":\"%s\",\"isActive\":%s,"
                    "\"appRunning\":%s,\"pid\":\"%s\",\"pkg\":\"%s\"}",
             e.env_id, is_active ? "ACTIVE" : state_name(e.state),
             is_active ? "true" : "false", running ? "true" : "false", ps, e.pkg);
    return 0;
}

int cmd_env_bind(const char *json, char **reply) {
    char env_id[96], label[192];
    if (js_get_str(json, "envId", env_id, sizeof env_id) < 0) {
        reply_err(reply, "missing_envId", "envId is required");
        return 0;
    }
    js_get_str(json, "accountLabel", label, sizeof label);
    env_t e;
    if (env_load(env_id, &e) < 0) { reply_err(reply, "not_found", "env not found"); return 0; }
    snprintf(e.note, sizeof e.note, "%s", label);
    e.updated_at = (long)time(NULL);
    env_save(&e);
    reply_ok(reply, "{\"ok\":true,\"envId\":\"%s\",\"accountLabel\":\"%s\"}", env_id, label);
    return 0;
}

int cmd_script_run(const char *json, char **reply) {
    (void)json;
    reply_err(reply, "SCRIPT_ENGINE_NOT_INSTALLED",
              "runner not enabled; reserved interface (see scripts/ dir)");
    return 0;
}

/* ---------- v2.2 新增 ---------- */

/* 改备注名（账号标签） */
int cmd_env_rename(const char *json, char **reply) {
    char env_id[96], label[256];
    if (js_get_str(json, "envId", env_id, sizeof env_id) < 0 || !env_id[0]) {
        reply_err(reply, "missing_envId", "envId is required");
        return 0;
    }
    js_get_str(json, "label", label, sizeof label);
    env_t e;
    if (env_load(env_id, &e) < 0) { reply_err(reply, "not_found", "env not found"); return 0; }
    snprintf(e.note, sizeof e.note, "%s", label);
    e.updated_at = (long)time(NULL);
    env_save(&e);

    char el[512]; json_escape(label, el, sizeof el);
    reply_ok(reply, "{\"ok\":true,\"envId\":\"%s\",\"label\":\"%s\"}", env_id, el);
    return 0;
}

/* 复制一个环境（新指纹、新 envId、数据可选一起拷） */
int cmd_env_clone(const char *json, char **reply) {
    char src[96], label[256];
    if (js_get_str(json, "envId", src, sizeof src) < 0 || !src[0]) {
        reply_err(reply, "missing_envId", "envId is required");
        return 0;
    }
    long with_data = js_get_int(json, "withData", 1);
    js_get_str(json, "label", label, sizeof label);

    env_t s;
    if (env_load(src, &s) < 0) { reply_err(reply, "not_found", "source env not found"); return 0; }

    /* 建新环境（同 app，全新指纹） */
    char js[512];
    snprintf(js, sizeof js,
        "{\"pkg\":\"%s\",\"geoId\":\"%s\",\"proxyId\":\"%s\",\"note\":\"%s\"}",
        s.pkg, s.geo_id, s.proxy_id, label);
    char *sub = NULL;
    cmd_env_create(js, &sub);
    if (!sub) { reply_err(reply, "internal", "create failed"); return 0; }
    char newid[96] = {0};
    js_get_str(sub, "env.envId", newid, sizeof newid);
    int ok = (strstr(sub, "\"ok\":true") != NULL);
    free(sub);
    if (!ok || !newid[0]) { reply_err(reply, "clone_fail", "cannot create new env"); return 0; }

    /* 拷数据 */
    if (with_data) {
        char sd[MAXPATH], dd[MAXPATH], cmd[1400];
        env_data_dir(src, sd, sizeof sd);
        env_data_dir(newid, dd, sizeof dd);
        struct stat st;
        if (stat(sd, &st) == 0) {
            ensure_dir(dd);
            snprintf(cmd, sizeof cmd,
                "tar -cf - -C '%s' . 2>/dev/null | tar -xf - -C '%s' 2>/dev/null", sd, dd);
            int r = system(cmd); (void)r;
        }
    }
    xb_log("env_clone %s -> %s (withData=%ld)", src, newid, with_data);
    reply_ok(reply, "{\"ok\":true,\"sourceEnvId\":\"%s\",\"envId\":\"%s\",\"pkg\":\"%s\","
                    "\"withData\":%s}", src, newid, s.pkg, with_data ? "true" : "false");
    return 0;
}

/* 改环境的定位 / 代理 / 备注（不影响已保存数据） */
int cmd_env_setopt(const char *json, char **reply) {
    char env_id[96];
    if (js_get_str(json, "envId", env_id, sizeof env_id) < 0 || !env_id[0]) {
        reply_err(reply, "missing_envId", "envId is required");
        return 0;
    }
    env_t e;
    if (env_load(env_id, &e) < 0) { reply_err(reply, "not_found", "env not found"); return 0; }

    char v[256];
    if (js_get_str(json, "geoId", v, sizeof v) == 0 && v[0])   snprintf(e.geo_id, sizeof e.geo_id, "%s", v);
    if (js_get_str(json, "proxyId", v, sizeof v) == 0 && v[0]) snprintf(e.proxy_id, sizeof e.proxy_id, "%s", v);
    if (js_get_str(json, "note", v, sizeof v) == 0)            snprintf(e.note, sizeof e.note, "%s", v);
    e.updated_at = (long)time(NULL);
    env_save(&e);

    /* 如果改的就是当前正在生效的环境 → 立刻把定位/代理重新下发，
     * 不然要等下次切换才生效，用户会以为改了没用。 */
    char cur[96];
    int live = 0;
    if (read_active_env(cur, sizeof cur) > 0 && !strcmp(cur, env_id)) {
        net_apply(e.proxy_id[0] ? e.proxy_id : "auto",
                  e.geo_id[0] ? e.geo_id : "auto", e.pkg);
        live = 1;
        xb_log("setopt on ACTIVE env %s, re-applied geo=%s proxy=%s",
               env_id, e.geo_id, e.proxy_id);
    }

    char eg[512], ep[512], en[1024];
    json_escape(e.geo_id, eg, sizeof eg);
    json_escape(e.proxy_id, ep, sizeof ep);
    json_escape(e.note, en, sizeof en);
    reply_ok(reply, "{\"ok\":true,\"envId\":\"%s\",\"geoId\":\"%s\",\"proxyId\":\"%s\","
                    "\"note\":\"%s\",\"liveApplied\":%s}",
             env_id, eg, ep, en, live ? "true" : "false");
    return 0;
}