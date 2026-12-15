#include "xiaoba.h"

/* 槽位模块 v2 —— 安全版
 *
 * 【重要设计变更】
 * v1 用 mount --bind 把槽位目录挂到 /data/user/0/<pkg>，会让 Android 的
 * system_server 在启动期扫描 /data/user/0 时崩溃，产生 bootloop。
 *
 * v2 彻底放弃 bind mount，改为「目录交换」：
 *   1. 每个环境的数据常驻 /data/adb/xiaoba/envs/<envId>/data/
 *   2. 切换时把 App 真实目录 /data/user/0/<pkg> 的内容与环境目录互相同步
 *   3. 全程只做文件复制，绝不修改挂载表，system_server 完全无感
 *
 * 代价：切换耗时 1~5 秒（取决于 App 数据量），换取系统零风险。
 */

static void slot_short_pkg(const char *pkg, char *out, int outsz) {
    const char *p = strrchr(pkg, '.');
    const char *b = p ? p + 1 : pkg;
    int i = 0;
    for (const char *q = b; *q && i < 32; q++)
        if ((*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z') ||
            (*q >= '0' && *q <= '9') || *q == '_') out[i++] = *q;
    out[i] = 0;
    if (!i) snprintf(out, (size_t)outsz, "app");
}

static void app_slot_file(const char *pkg, char *out, int outsz) {
    char sh[40];
    slot_short_pkg(pkg, sh, sizeof sh);
    snprintf(out, (size_t)outsz, XB_ROOT "/apps/%s.json", sh);
}

/* 环境的私有数据目录（v2 核心存储） */
void env_data_dir(const char *env_id, char *out, int outsz) {
    snprintf(out, (size_t)outsz, XB_ENVS "/%s/data", env_id);
}

/* App 真实数据目录（对外导出：删除环境时要清它） */
void app_real_dir(const char *pkg, char *out, int outsz) {
    snprintf(out, (size_t)outsz, "/data/user/0/%s", pkg);
}

int slot_assign(const char *pkg, char *slot_out, int outsz) {
    /* slot 字段在 v2 仅作兼容保留，不再用于挂载 */
    char sh[40], path[MAXPATH];
    slot_short_pkg(pkg, sh, sizeof sh);
    snprintf(slot_out, (size_t)outsz, "opt_%s", sh);

    char d[MAXPATH];
    snprintf(d, sizeof d, XB_SLOTS "/%s", slot_out);
    ensure_dir(XB_SLOTS);
    ensure_dir(d);

    app_slot_file(pkg, path, sizeof path);
    ensure_dir(XB_ROOT "/apps");
    char js[512];
    int n = snprintf(js, sizeof js,
        "{\"pkg\":\"%s\",\"slot\":\"%s\",\"mode\":\"rsync\"}", pkg, slot_out);
    atomic_write(path, js, n);
    return 0;
}

int slot_prepare(const char *slot) {
    char d[MAXPATH];
    snprintf(d, sizeof d, XB_SLOTS "/%s", slot);
    return ensure_dir(d);
}

/* v2: 只负责清理 v1 可能遗留的挂载，绝不再做新挂载 */
int slot_unbind(const char *pkg) {
    char target[MAXPATH];
    snprintf(target, sizeof target, "/data/user/0/%s", pkg);

    char mounts[MAXBUF];
    if (read_file("/proc/mounts", mounts, sizeof mounts) > 0 && strstr(mounts, target)) {
        umount2(target, MNT_DETACH);
        xb_log("slot_unbind: detached legacy xiaoba mount on %s", target);
    }
    return 0;
}

/* v2: 不做挂载，仅确认真实目录存在 */
int slot_bind(const char *slot, const char *pkg) {
    (void)slot;
    char target[MAXPATH];
    app_real_dir(pkg, target, sizeof target);
    struct stat st;
    return stat(target, &st) == 0 ? 0 : -1;
}

/* -------- 核心：安全的数据目录交换 -------- */

static void dir_owner(const char *path, int *uid, int *gid) {
    struct stat st;
    *uid = 0; *gid = 0;
    if (stat(path, &st) == 0) { *uid = st.st_uid; *gid = st.st_gid; }
}

static void clear_dir(const char *dir) {
    char cmd[1200];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'/* '%s'/.[!.]* 2>/dev/null", dir, dir);
    int r = system(cmd);
    (void)r;
}

/* 把 App 当前真实数据 → 拷进环境目录（保存） */
int env_swap_save(const char *env_id, const char *pkg) {
    char envdata[MAXPATH], real[MAXPATH];
    env_data_dir(env_id, envdata, sizeof envdata);
    app_real_dir(pkg, real, sizeof real);

    struct stat st;
    if (stat(real, &st) != 0) return -1;
    ensure_dir(envdata);

    clear_dir(envdata);

    char cmd[1200];
    snprintf(cmd, sizeof cmd,
        "tar -cf - -C '%s' . 2>/dev/null | tar -xf - -C '%s' 2>/dev/null",
        real, envdata);
    int r = system(cmd);
    if (r != 0) {
        xb_log("env_swap_save fail env=%s pkg=%s rc=%d", env_id, pkg, r);
        return -1;
    }
    xb_log("env_swap_save ok env=%s pkg=%s", env_id, pkg);
    return 0;
}

/* 把环境目录 → 覆盖到 App 真实数据目录（还原） */
int env_swap_load(const char *env_id, const char *pkg) {
    char envdata[MAXPATH], real[MAXPATH];
    env_data_dir(env_id, envdata, sizeof envdata);
    app_real_dir(pkg, real, sizeof real);

    struct stat st;
    if (stat(real, &st) != 0) return -2;

    if (stat(envdata, &st) != 0) {
        /* 环境还没有数据（全新环境）：清空真实目录 = 崭新状态 */
        clear_dir(real);
        xb_log("env_swap_load: env=%s has no data -> cleared real dir", env_id);
        return 0;
    }

    int uid, gid;
    dir_owner(real, &uid, &gid);

    clear_dir(real);

    char cmd[1200];
    snprintf(cmd, sizeof cmd,
        "tar -cf - -C '%s' . 2>/dev/null | tar -xf - -C '%s' 2>/dev/null",
        envdata, real);
    int r = system(cmd);
    if (r != 0) {
        xb_log("env_swap_load tar fail env=%s pkg=%s rc=%d", env_id, pkg, r);
        return -1;
    }

    /* 关键：属主改回 App 的 uid + SELinux context，否则 App 读写不了自身数据 */
    snprintf(cmd, sizeof cmd,
        "chown -R %d:%d '%s' 2>/dev/null; chmod 771 '%s' 2>/dev/null; "
        "restorecon -RF '%s' 2>/dev/null",
        uid, gid, real, real, real);
    int rr = system(cmd);
    (void)rr;

    xb_log("env_swap_load ok env=%s pkg=%s uid=%d gid=%d", env_id, pkg, uid, gid);
    return 0;
}

/* 保留旧函数名，供其它模块调用 */
void restore_owner_selinux(const char *dir, const char *pkg) {
    int uid, gid;
    char real[MAXPATH];
    app_real_dir(pkg, real, sizeof real);
    dir_owner(real, &uid, &gid);

    char cmd[1200];
    snprintf(cmd, sizeof cmd,
        "chown -R %d:%d '%s' 2>/dev/null; restorecon -RF '%s' 2>/dev/null",
        uid, gid, dir, dir);
    int r = system(cmd);
    (void)r;
}

/* ---------- 网络与定位 ---------- */

/* 取包名对应的 uid。
 * 为什么不用 dumpsys package | grep userId=：
 *   Android 14 之后 dumpsys 输出改版，很多机型的 userId= 消失或变成
 *   "appId=10355"，导致这条老路子直接返回 -1 → iptables 规则根本不会下发。
 * 现在按可靠度顺序试三种，任意一个成功就返回：
 *   1) pm list packages -U <pkg>   → "package:xxx uid:10355"
 *   2) dumpsys package 里找 appId=/userId= 两种写法
 *   3) /data/system/packages.list（最原始，几乎不会变）
 */
int pkg_to_uid(const char *pkg) {
    char out[256];

    /* 1) pm list packages -U  —— 当前 Android 上最稳 */
    if (run_get_output("pm list packages -U '%s' 2>/dev/null | head -1", out, sizeof out, pkg) >= 0) {
        char *u = strstr(out, "uid:");
        if (u) {
            int v = atoi(u + 4);
            if (v > 0) return v;
        }
    }

    /* 2) dumpsys 两种字段名都认 */
    if (run_get_output("dumpsys package '%s' 2>/dev/null | grep -m1 -E 'userId=|appId='", out, sizeof out, pkg) >= 0) {
        const char *u = strstr(out, "userId=");
        int skip = 7;
        if (!u) { u = strstr(out, "appId="); skip = 6; }
        if (u) {
            int v = atoi(u + skip);
            if (v > 0) return v;
        }
    }

    /* 3) packages.list：格式 "pkg 10355 0 /data/user/0/pkg ..." */
    if (run_get_output("awk '$1==\"%s\"{print $2; exit}' /data/system/packages.list 2>/dev/null",
                       out, sizeof out, pkg) >= 0) {
        int v = atoi(out);
        if (v > 0) return v;
    }
    return -1;
}

int net_apply(const char *proxy_id, const char *geo_id, const char *pkg) {
    /* ---- 定位：写 active_geo（LSPosed 实时读） ---- */
    char geop[MAXPATH], geoj[MAXBUF];
    snprintf(geop, sizeof geop, XB_ROOT "/geo/%s.json", geo_id);
    if (read_file(geop, geoj, sizeof geoj) > 0) {
        atomic_write(XB_ACTIVE_GEO, geoj, (int)strlen(geoj));
    }

    /* ---- 网络：per-uid 透明代理（可选） ---- */
    char netp[MAXPATH], netj[MAXBUF];
    snprintf(netp, sizeof netp, XB_ROOT "/proxy/%s.json", proxy_id);
    if (read_file(netp, netj, sizeof netj) > 0) {
        int uid = pkg_to_uid(pkg);
        char type[32] = {0};
        js_get_str(netj, "type", type, sizeof type);
        xb_log("net_apply detail: pkg=%s uid=%d type=%s", pkg, uid, type);

        /* 先清掉本 uid 的旧规则，避免同一 uid 累积多条 REDIRECT。
         * 踩过的坑（都写在这，省得以后重犯）：
         *   1) "-D ... --to-ports 1-65535" 端口范围非法 → iptables 整条报错
         *   2) "| while read r" 在 system() 的 sh 里 stdin 被占 → 循环一次不执行
         *   3) "for r in $(...)" 按空格分词 → 规则被拆碎，拼回去必错
         * 现在做法：只删「本 uid + 我们加过的那几种形态」，最多试 8 次。
         * 用 -w 5 拿 xtables 锁，避免和系统 netd 抢锁导致规则丢。 */
        char clr[768];
        snprintf(clr, sizeof clr,
            "for p in $(iptables -w 5 -t nat -S OUTPUT 2>/dev/null | "
            "grep 'uid-owner %d ' | sed -n 's/.*--to-ports \\([0-9][0-9]*\\).*/\\1/p'); do "
            "iptables -w 5 -t nat -D OUTPUT -p tcp -m owner --uid-owner %d "
            "-j REDIRECT --to-ports $p 2>/dev/null; done", uid, uid);
        { int r = system(clr); (void)r; }

        if (uid >= 0 && strcmp(type, "direct") != 0) {
            /* 关键：REDIRECT 的 --to-ports 必须是【本机】监听端口。
             * 原来直接取 "port"，那是远端代理端口，填了 7890 之外的值会
             * REDIRECT 到没人听的端口 → 整机该 App 直接断网。
             * 现在优先 localPort，没有就退回 port，两者都缺就跳过。 */
            long lp = js_get_int(netj, "localPort", 0);
            char port[16] = {0};
            if (lp > 0 && lp <= 65535) snprintf(port, sizeof port, "%ld", lp);
            else js_get_str(netj, "port", port, sizeof port);

            if (port[0] && strcmp(port, "0") != 0) {
                char cmd[1024];
                snprintf(cmd, sizeof cmd,
                    "iptables -w 5 -t nat -A OUTPUT -m owner --uid-owner %d -p tcp "
                    "-j REDIRECT --to-ports %s 2>/dev/null",
                    uid, port);
                int r = system(cmd);
                (void)r;
                if (r != 0)
                    xb_log("net_apply: iptables failed uid=%d port=%s (需要 iptables 可用)", uid, port);
                else
                    xb_log("net_apply: redirect uid=%d -> 127.0.0.1:%s", uid, port);
            } else {
                xb_log("net_apply: proxy=%s 无有效本地端口，跳过重定向", proxy_id);
            }
        } else if (uid >= 0) {
            xb_log("net_apply: proxy=%s 直连模式，已清空规则", proxy_id);
        }
        atomic_write(XB_ACTIVE_NET, netj, (int)strlen(netj));
    }

    xb_log("net_apply pkg=%s proxy=%s geo=%s", pkg, proxy_id, geo_id);
    return 0;
}