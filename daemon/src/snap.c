#include "xiaoba.h"

/* 快照模块
 * 路径：envs/<envId>/snaps/<snapId>.tgz
 * 索引：envs/<envId>/snaps/idx.json  -> [{"id":"s_..","level":0,"parent":"", "ts":..,"note":""}]
 *
 * level 0 = 全量基线；level >=1 = 增量（仅打包比父快照更新的文件）
 * 不做加密（root 侧数据本身在 /data/adb，权限 700；如需要可后续加 AEAD）
 */

static void snap_dir(const char *env_id, char *out, int outsz) {
    snprintf(out, (size_t)outsz, XB_ENVS "/%s/snaps", env_id);
}

static void snap_idx(const char *env_id, char *out, int outsz) {
    snprintf(out, (size_t)outsz, XB_ENVS "/%s/snaps/idx.json", env_id);
}

int snap_list(const char *env_id, char *out, int outsz) {
    char p[MAXPATH];
    snap_idx(env_id, p, sizeof p);
    if (read_file(p, out, outsz) <= 0) {
        snprintf(out, (size_t)outsz, "[]");
    }
    return 0;
}

/* App 数据目录 */
static void app_data_dir(const char *pkg, char *out, int outsz) {
    /* 优先 user 0，回落到 /data/data */
    snprintf(out, (size_t)outsz, "/data/user/0/%s", pkg);
    struct stat st;
    if (stat(out, &st) != 0) snprintf(out, (size_t)outsz, "/data/data/%s", pkg);
}

/* 取父快照时间戳（用于增量） */
static long snap_parent_mtime(const char *env_id) {
    char idx[MAXBUF];
    snap_list(env_id, idx, sizeof idx);
    /* 找最后一个 "ts": */
    long ts = 0;
    char *p = idx;
    while ((p = strstr(p, "\"ts\":")) != NULL) {
        ts = strtol(p + 5, NULL, 10);
        p += 5;
    }
    return ts;
}

int snap_write(const char *env_id, int level, const char *note, char *out_id, int outsz) {
    env_t e;
    if (env_load(env_id, &e) < 0) return -1;

    char dir[MAXPATH], idx_path[MAXPATH], data[MAXPATH];
    snap_dir(env_id, dir, sizeof dir);
    snap_idx(env_id, idx_path, sizeof idx_path);
    ensure_dir(dir);
    app_data_dir(e.pkg, data, sizeof data);

    struct stat st;
    if (stat(data, &st) != 0) return -2;

    long t = (long)time(NULL);
    char sid[64];
    snprintf(sid, sizeof sid, "s_%ld_%03d", t, (int)(getpid() % 1000));

    char tgz[MAXPATH];
    snprintf(tgz, sizeof tgz, "%s/%s.tgz", dir, sid);

    int rc;
    if (level == 0) {
        /* 全量 */
        char cmd[1024];
        snprintf(cmd, sizeof cmd, "tar -czf '%s' -C '%s' . 2>/dev/null", tgz, data);
        rc = system(cmd);
        (void)rc;
    } else {
        /* 增量：只打包比父快照新的文件 */
        long pm = snap_parent_mtime(env_id);
        if (pm <= 0) {
            /* 无父快照，降级为全量 */
            char cmd[1024];
            snprintf(cmd, sizeof cmd, "tar -czf '%s' -C '%s' . 2>/dev/null", tgz, data);
            int r2 = system(cmd);
            (void)r2;
        } else {
            char cmd[1024];
            snprintf(cmd, sizeof cmd,
                "tar -czf '%s' -C '%s' --newer-mtime='@%ld' . 2>/dev/null",
                tgz, data, pm);
            int r = system(cmd);
            (void)r;
        }
    }

    /* 校验产物 */
    if (stat(tgz, &st) != 0 || st.st_size == 0) {
        /* 空数据允许（App 未产生文件时），但至少建一个空包 */
        char c[512];
        snprintf(c, sizeof c, "tar -czf '%s' --files-from /dev/null 2>/dev/null", tgz);
        int r = system(c);
        (void)r;
    }

    /* 更新索引 */
    char old[MAXBUF];
    snap_list(env_id, old, sizeof old);
    char neu[MAXBUF];
    /* 父快照 id */
    char parent[64] = {0};
    {
        char *p = old;
        while ((p = strstr(p, "\"id\":\"")) != NULL) {
            char tmp[64] = {0};
            int i = 0;
            p += 6;
            while (*p && *p != '"' && i < 63) tmp[i++] = *p++;
            snprintf(parent, sizeof parent, "%s", tmp);
            if (!*p) break;
            p++;
        }
    }
    snprintf(neu, sizeof neu,
        "{\"id\":\"%s\",\"level\":%d,\"parent\":\"%s\",\"ts\":%ld,\"note\":\"%s\"}",
        sid, level, level == 0 ? "" : parent, t, note ? note : "");

    char merged[16384];
    if (!strcmp(old, "[]") || old[0] == 0) {
        snprintf(merged, sizeof merged, "[%s]", neu);
    } else {
        int olen = (int)strlen(old);
        if (olen > 1 && old[olen-1] == ']') old[olen-1] = 0;
        snprintf(merged, sizeof merged, "%s,%s]", old, neu);
    }
    atomic_write(idx_path, merged, (int)strlen(merged));

    snprintf(out_id, (size_t)outsz, "%s", sid);
    xb_log("snapshot %s level=%d id=%s", env_id, level, sid);
    return 0;
}

/* 把 env 的最新（全量+所有增量）还原到 dest 目录 */
int snap_extract_latest(const char *env_id, const char *dest) {
    env_t e;
    if (env_load(env_id, &e) < 0) return -1;

    char dir[MAXPATH];
    snap_dir(env_id, dir, sizeof dir);

    /* 清空目标 */
    char c[1024];
    snprintf(c, sizeof c, "rm -rf '%s'/* '%s'/.[!.]* 2>/dev/null", dest, dest);
    int r = system(c);
    (void)r;
    ensure_dir(dest);

    char idx[MAXBUF];
    snap_list(env_id, idx, sizeof idx);

    /* 收集所有快照 id，按出现顺序（即时间顺序）解包 */
    char ids[256][64];
    int n = 0;
    char *p = idx;
    while ((p = strstr(p, "\"id\":\"")) != NULL && n < 256) {
        p += 6;
        int i = 0;
        while (*p && *p != '"' && i < 63) ids[n][i++] = *p++;
        ids[n][i] = 0;
        if (i > 0) n++;
    }

    if (n == 0) return -2;

    for (int i = 0; i < n; i++) {
        char tgz[MAXPATH];
        snprintf(tgz, sizeof tgz, "%s/%s.tgz", dir, ids[i]);
        struct stat st;
        if (stat(tgz, &st) != 0) continue;
        char cmd[1024];
        snprintf(cmd, sizeof cmd, "tar -xzf '%s' -C '%s' 2>/dev/null", tgz, dest);
        int rc2 = system(cmd);
        (void)rc2;
    }
    return 0;
}