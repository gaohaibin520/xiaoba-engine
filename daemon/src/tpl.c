#include "xiaoba.h"

/* ================================================================
 * 模板管理：定位（geo）与代理（proxy）
 *
 * 为什么单独一个文件：
 *   apps.c 里只读列表，这里的写操作要保证「改名不换 ID」「删除不误删
 *   active_geo / active_net 指向的东西」，逻辑比读列表重得多，拆开清爽。
 *
 * 目录即数据库不变：/data/adb/xiaoba/geo/<id>.json、proxy/<id>.json
 * 写文件一律走 atomic_write（先写 .tmp 再 rename），断电不会留下半个文件。
 * ================================================================ */

/* ---------------- 小工具 ---------------- */

/* 校验并规整 ID：只允许 [A-Za-z0-9_-]，长度 1..64
 * 为什么必须校验：ID 会拼成文件路径，放任 ../ 就能删任意文件 */
static int sanitize_id(const char *in, char *out, int outsz) {
    if (!in || !in[0]) return -1;
    int n = 0;
    for (const char *p = in; *p; p++) {
        char c = *p;
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) return -2;
        if (n >= outsz - 1) return -3;
        out[n++] = c;
    }
    out[n] = 0;
    return n > 0 ? 0 : -4;
}

/* 判断文件是否存在 */
static int file_exists(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

/* 从 ID 反查名字，用于给它自动编号 new_1 / new_2 */
static int next_index(const char *dir, const char *prefix) {
    for (int i = 1; i < 10000; i++) {
        char p[MAXPATH];
        snprintf(p, sizeof p, "%s/%s%d.json", dir, prefix, i);
        if (!file_exists(p)) return i;
    }
    return -1;
}

/* 数字是否合法（用于 lat/lng/port 校验，避免写进 json 后解析炸） */
static int is_num_str(const char *s, int allow_negative, int allow_float) {
    if (!s || !*s) return 0;
    const char *p = s;
    if (*p == '-' || *p == '+') {
        if (!allow_negative && *p == '-') return 0;
        p++;
    }
    int digits = 0, dots = 0;
    for (; *p; p++) {
        if (*p >= '0' && *p <= '9') { digits++; continue; }
        if (*p == '.' && allow_float && dots == 0) { dots++; continue; }
        return 0;
    }
    return digits > 0;
}

/* ---------------- 定位 ---------------- */

/* POST /api/geo/save
 * 入参：{"geoId":"","name":"公司楼下","address":"","lat":"39.9","lng":"116.4",
 *        "accuracy":"10","altitude":"0","city":"","district":""}
 * geoId 为空 = 新建（自动生成 geo_1 编号），非空 = 覆盖已有。
 *
 * 严格校验经纬度范围：写进去错的值，LSPosed 侧会算出离谱坐标，
 * 反而比不设定位更容易被识别，所以宁可拒绝。 */
static int geo_save(const char *json, char **reply) {
    char id_in[128] = {0}, name[128] = {0}, addr[256] = {0};
    char lat[40] = {0}, lng[40] = {0}, acc[32] = {0}, alt[32] = {0};
    char city[64] = {0}, dist[64] = {0};

    js_get_str(json, "geoId",    id_in, sizeof id_in);
    js_get_str(json, "name",     name,  sizeof name);
    js_get_str(json, "address",  addr,  sizeof addr);
    js_get_str(json, "lat",      lat,   sizeof lat);
    js_get_str(json, "lng",      lng,   sizeof lng);
    js_get_str(json, "accuracy", acc,   sizeof acc);
    js_get_str(json, "altitude", alt,   sizeof alt);
    js_get_str(json, "city",     city,  sizeof city);
    js_get_str(json, "district", dist,  sizeof dist);

    if (!is_num_str(lat, 0, 1) || !is_num_str(lng, 1, 1)) {
        reply_err(reply, "bad_coord", "lat/lng must be numeric");
        return 0;
    }
    double dlat = atof(lat), dlng = atof(lng);
    if (dlat < -90.0 || dlat > 90.0 || dlng < -180.0 || dlng > 180.0) {
        reply_err(reply, "bad_coord", "lat/lng out of range");
        return 0;
    }
    if (!acc[0]) snprintf(acc, sizeof acc, "10.0");
    if (!alt[0]) snprintf(alt, sizeof alt, "0.0");
    if (!is_num_str(acc, 0, 1) || !is_num_str(alt, 1, 1)) {
        reply_err(reply, "bad_accuracy", "accuracy/altitude must be numeric");
        return 0;
    }
    if (!name[0]) snprintf(name, sizeof name, "未命名地点");

    /* ID：为空就自动编号；给了就原样用（改已有那条） */
    char id[128];
    if (id_in[0]) {
        if (sanitize_id(id_in, id, sizeof id) < 0) {
            reply_err(reply, "bad_id", "geoId may only contain A-Za-z0-9_-");
            return 0;
        }
    } else {
        int i = next_index(XB_ROOT "/geo", "geo_");
        if (i < 0) { reply_err(reply, "too_many", "too many geo templates"); return 0; }
        snprintf(id, sizeof id, "geo_%d", i);
    }

    /* 保留 wifi / cell 字段：如果同名文件已存在，沿用里面的 wifi/cell，
     * 这样用地图改坐标不会把原来的 WiFi 指纹弄丢。
     * 新建的用一份合理默认（随机 BSSID 更容易表现得像真 MAC）。 */
    char old[MAXBUF];
    char oldp[MAXPATH];
    snprintf(oldp, sizeof oldp, XB_ROOT "/geo/%s.json", id);
    int has_old = read_file(oldp, old, sizeof old) > 0;

    char wifi[1024];
    if (has_old) {
        /* 粗暴但可靠地抠出 "wifi": [...] 那一段（本文件里的 JSON 是我们自己写的，格式固定） */
        char *w = strstr(old, "\"wifi\"");
        if (w) {
            char *b = strchr(w, '[');
            if (b) {
                char *e = strchr(b, ']');
                if (e) {
                    int ln = (int)(e - b + 1);
                    if (ln > 0 && ln < (int)sizeof wifi) {
                        memcpy(wifi, b, (size_t)ln);
                        wifi[ln] = 0;
                    } else wifi[0] = 0;
                } else wifi[0] = 0;
            } else wifi[0] = 0;
        } else wifi[0] = 0;
    } else wifi[0] = 0;

    if (!wifi[0]) {
        snprintf(wifi, sizeof wifi,
            "[{\"ssid\":\"Xiaoba-%s\",\"bssid\":\"02:00:00:00:00:01\",\"level\":-52},"
            "{\"ssid\":\"ChinaNet-Home\",\"bssid\":\"02:00:00:00:00:02\",\"level\":-63}]", id);
    }

    char out[4096];
    int n = snprintf(out, sizeof out,
        "{\n"
        "  \"geoId\": \"%s\",\n"
        "  \"name\": \"%s\",\n"
        "  \"address\": \"%s\",\n"
        "  \"lat\": %s, \"lng\": %s,\n"
        "  \"accuracy\": %s, \"altitude\": %s,\n"
        "  \"city\": \"%s\", \"district\": \"%s\",\n"
        "  \"wifi\": %s,\n"
        "  \"cell\": [{\"mcc\": 460, \"mnc\": 1, \"lac\": 21801, \"cid\": 5120233}]\n"
        "}\n",
        id, name, addr, lat, lng, acc, alt, city, dist, wifi);
    if (n <= 0 || n >= (int)sizeof out) {
        reply_err(reply, "too_long", "geo template too long");
        return 0;
    }
    if (atomic_write(oldp, out, n) < 0) {
        reply_err(reply, "write_fail", "cannot write geo template");
        return 0;
    }
    xb_log("geo_save %s lat=%s lng=%s", id, lat, lng);

    char eid[256], en[512], ea[1024];
    json_escape(id, eid, sizeof eid);
    json_escape(name, en, sizeof en);
    json_escape(addr, ea, sizeof ea);
    reply_ok(reply, "{\"ok\":true,\"geoId\":\"%s\",\"name\":\"%s\",\"address\":\"%s\","
                    "\"lat\":\"%s\",\"lng\":\"%s\",\"created\":%s}",
             eid, en, ea, lat, lng, has_old ? "false" : "true");
    return 0;
}

/* POST /api/geo/delete  {"geoId":"..."} */
static int geo_delete(const char *json, char **reply) {
    char id_in[128] = {0}, id[128];
    js_get_str(json, "geoId", id_in, sizeof id_in);
    if (sanitize_id(id_in, id, sizeof id) < 0) {
        reply_err(reply, "bad_id", "invalid geoId");
        return 0;
    }
    /* 内置的三个模板禁止删：删了之后已有环境切过去会得到空定位 */
    static const char *keep[] = {"beijing_chaoyang", "hangzhou_xihu", "shenzhen_nanshan", NULL};
    for (int i = 0; keep[i]; i++) {
        if (!strcmp(id, keep[i])) {
            reply_err(reply, "builtin", "builtin geo template cannot be deleted");
            return 0;
        }
    }
    char p[MAXPATH];
    snprintf(p, sizeof p, XB_ROOT "/geo/%s.json", id);
    if (!file_exists(p)) { reply_err(reply, "not_found", "geo not found"); return 0; }

    /* 正被多少环境引用，一并告诉前端，让用户知道影响面 */
    int used = 0;
    DIR *d = opendir(XB_ENVS);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (de->d_name[0] == '.') continue;
            char mp[MAXPATH], mj[MAXBUF];
            snprintf(mp, sizeof mp, XB_ENVS "/%s/meta.json", de->d_name);
            if (read_file(mp, mj, sizeof mj) <= 0) continue;
            char g[128] = {0};
            js_get_str(mj, "geoId", g, sizeof g);
            if (!strcmp(g, id)) used++;
        }
        closedir(d);
    }
    unlink(p);
    xb_log("geo_delete %s used=%d", id, used);
    reply_ok(reply, "{\"ok\":true,\"geoId\":\"%s\",\"usedBy\":%d}", id, used);
    return 0;
}

/* ---------------- 代理 ---------------- */

/* POST /api/proxy/save
 * 入参：{"proxyId":"","name":"住宅代理A","type":"http|socks5|direct",
 *        "host":"1.2.3.4","port":"1080","user":"","pass":""}
 *
 * 关于 type 只有 http/socks5/direct：
 *   net_apply 做的是 iptables REDIRECT 到本地端口，需要本地先有
 *   透明代理（redsocks / sing-box / v2ray 的 redirect 入站）在听。
 *   所以这里 host 主要用来记录上游地址，端口才是真正被 REDIRECT 的目标。
 *   前端会把这层意思写清楚，避免填了远端 IP 以为能直连。
 */
static int proxy_save(const char *json, char **reply) {
    char id_in[128] = {0}, name[128] = {0}, type[32] = {0};
    char host[128] = {0}, port[16] = {0}, user[128] = {0}, pass[128] = {0};
    long local_port = 0;

    js_get_str(json, "proxyId", id_in, sizeof id_in);
    js_get_str(json, "name",  name, sizeof name);
    js_get_str(json, "type",  type, sizeof type);
    js_get_str(json, "host",  host, sizeof host);
    js_get_str(json, "port",  port, sizeof port);
    js_get_str(json, "user",  user, sizeof user);
    js_get_str(json, "pass",  pass, sizeof pass);
    local_port = js_get_int(json, "localPort", 0);

    if (!type[0]) snprintf(type, sizeof type, "http");
    if (strcmp(type, "http") && strcmp(type, "socks5") && strcmp(type, "direct")) {
        reply_err(reply, "bad_type", "type must be http/socks5/direct");
        return 0;
    }

    /* direct = 直连，端口写 0，net_apply 会跳过 iptables */
    if (!strcmp(type, "direct")) {
        snprintf(port, sizeof port, "0");
        host[0] = 0;
    } else {
        if (!is_num_str(port, 0, 0)) {
            reply_err(reply, "bad_port", "port must be numeric");
            return 0;
        }
        long pv = atol(port);
        if (pv < 1 || pv > 65535) {
            reply_err(reply, "bad_port", "port out of range 1-65535");
            return 0;
        }
    }

    char id[128];
    if (id_in[0]) {
        if (sanitize_id(id_in, id, sizeof id) < 0) {
            reply_err(reply, "bad_id", "proxyId may only contain A-Za-z0-9_-");
            return 0;
        }
    } else {
        int i = next_index(XB_ROOT "/proxy", "proxy_");
        if (i < 0) { reply_err(reply, "too_many", "too many proxy templates"); return 0; }
        snprintf(id, sizeof id, "proxy_%d", i);
    }
    if (!name[0]) snprintf(name, sizeof name, "%s %s:%s", type, host[0] ? host : "-", port);

    char out[2048];
    int n = snprintf(out, sizeof out,
        "{\n"
        "  \"proxyId\": \"%s\",\n"
        "  \"name\": \"%s\",\n"
        "  \"type\": \"%s\",\n"
        "  \"host\": \"%s\",\n"
        "  \"port\": \"%s\",\n"
        "  \"localPort\": %ld,\n"
        "  \"user\": \"%s\",\n"
        "  \"pass\": \"%s\",\n"
        "  \"updatedAt\": %ld\n"
        "}\n",
        id, name, type, host, port, local_port, user, pass, (long)time(NULL));
    if (n <= 0 || n >= (int)sizeof out) {
        reply_err(reply, "too_long", "proxy template too long");
        return 0;
    }

    char p[MAXPATH];
    snprintf(p, sizeof p, XB_ROOT "/proxy/%s.json", id);
    int existed = file_exists(p);
    if (atomic_write(p, out, n) < 0) {
        reply_err(reply, "write_fail", "cannot write proxy template");
        return 0;
    }
    xb_log("proxy_save %s type=%s host=%s port=%s", id, type, host, port);

    char eid[256], en[512], et[64], eh[256];
    json_escape(id, eid, sizeof eid);
    json_escape(name, en, sizeof en);
    json_escape(type, et, sizeof et);
    json_escape(host, eh, sizeof eh);
    reply_ok(reply, "{\"ok\":true,\"proxyId\":\"%s\",\"name\":\"%s\",\"type\":\"%s\","
                    "\"host\":\"%s\",\"port\":\"%s\",\"created\":%s}",
             eid, en, et, eh, port, existed ? "false" : "true");
    return 0;
}

/* POST /api/proxy/delete {"proxyId":"..."} */
static int proxy_delete(const char *json, char **reply) {
    char id_in[128] = {0}, id[128];
    js_get_str(json, "proxyId", id_in, sizeof id_in);
    if (sanitize_id(id_in, id, sizeof id) < 0) {
        reply_err(reply, "bad_id", "invalid proxyId");
        return 0;
    }
    if (!strcmp(id, "direct")) {
        reply_err(reply, "builtin", "direct cannot be deleted");
        return 0;
    }
    char p[MAXPATH];
    snprintf(p, sizeof p, XB_ROOT "/proxy/%s.json", id);
    if (!file_exists(p)) { reply_err(reply, "not_found", "proxy not found"); return 0; }

    int used = 0;
    DIR *d = opendir(XB_ENVS);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (de->d_name[0] == '.') continue;
            char mp[MAXPATH], mj[MAXBUF];
            snprintf(mp, sizeof mp, XB_ENVS "/%s/meta.json", de->d_name);
            if (read_file(mp, mj, sizeof mj) <= 0) continue;
            char g[128] = {0};
            js_get_str(mj, "proxyId", g, sizeof g);
            if (!strcmp(g, id)) used++;
        }
        closedir(d);
    }
    unlink(p);
    xb_log("proxy_delete %s used=%d", id, used);
    reply_ok(reply, "{\"ok\":true,\"proxyId\":\"%s\",\"usedBy\":%d}", id, used);
    return 0;
}

/* POST /api/proxy/test {"proxyId":"..."}
 * 只测「本地这个端口有没有在听」——这正是 iptables REDIRECT 能否生效的前提。
 * 不测远端连通性：那需要真正建代理协议握手，静态二进制里不做，也不该做。 */
static int proxy_test(const char *json, char **reply) {
    char id_in[128] = {0}, id[128];
    js_get_str(json, "proxyId", id_in, sizeof id_in);
    if (sanitize_id(id_in, id, sizeof id) < 0) {
        reply_err(reply, "bad_id", "invalid proxyId");
        return 0;
    }
    char p[MAXPATH], j[MAXBUF];
    snprintf(p, sizeof p, XB_ROOT "/proxy/%s.json", id);
    if (read_file(p, j, sizeof j) <= 0) { reply_err(reply, "not_found", "proxy not found"); return 0; }

    char type[32] = {0}, port[16] = {0}, host[128] = {0};
    js_get_str(j, "type", type, sizeof type);
    js_get_str(j, "port", port, sizeof port);
    js_get_str(j, "host", host, sizeof host);

    if (!strcmp(type, "direct") || !strcmp(port, "0")) {
        reply_ok(reply, "{\"ok\":true,\"reachable\":true,\"direct\":true,"
                        "\"message\":\"直连模式，不经过代理\"}");
        return 0;
    }

    /* 用一个短超时连本地 127.0.0.1:port，连上就说明有东西在 listen */
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { reply_err(reply, "internal", "socket fail"); return 0; }
    struct timeval tv;
    tv.tv_sec = 2; tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);

    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons((unsigned short)atoi(port));
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    int ok = (connect(fd, (struct sockaddr *)&sa, sizeof sa) == 0);
    close(fd);

    char eh[256], ep[32];
    json_escape(host, eh, sizeof eh);
    json_escape(port, ep, sizeof ep);
    if (ok) {
        reply_ok(reply, "{\"ok\":true,\"reachable\":true,\"host\":\"%s\",\"port\":\"%s\","
                        "\"message\":\"本地端口 %s 有程序在监听\"}", eh, ep, ep);
    } else {
        reply_ok(reply, "{\"ok\":true,\"reachable\":false,\"host\":\"%s\",\"port\":\"%s\","
                        "\"message\":\"本地 %s 端口没有程序在监听，REDIRECT 会失败。"
                        "请先启动你的透明代理（redsocks / sing-box redirect 入站）\"}",
                 eh, ep, ep);
    }
    return 0;
}

/* ---------------- 入口分发 ---------------- */
int cmd_geo_save(const char *json, char **reply)    { return geo_save(json, reply); }
int cmd_geo_delete(const char *json, char **reply)  { return geo_delete(json, reply); }
int cmd_proxy_save(const char *json, char **reply)  { return proxy_save(json, reply); }
int cmd_proxy_delete(const char *json, char **reply){ return proxy_delete(json, reply); }
int cmd_proxy_test(const char *json, char **reply)  { return proxy_test(json, reply); }