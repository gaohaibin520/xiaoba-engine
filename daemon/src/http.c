#include "xiaoba.h"
#include <stdarg.h>
#include <pthread.h>
#include "ui.h"     /* UI_HTML 单页 */

/* 极简 HTTP 服务（v2.2）
 * 监听 127.0.0.1:9377
 *
 *  GET  /                      Web UI（App 列表 → 环境列表 → 详情）
 *  GET  /api/ping
 *  GET  /api/device            设备信息 + 当前生效指纹
 *  GET  /api/apps              已安装 App 列表（带环境数 / App 名）
 *  GET  /api/envs              环境列表（支持 pkg / state / page / size）
 *  GET  /api/env               单个环境详情
 *  GET  /api/fp                当前生效指纹
 *  GET  /api/fp/templates      内置机型指纹模板
 *  GET  /api/geo/list          定位模板列表
 *  GET  /api/proxy/list        代理模板列表
 *  GET  /api/status            引擎运行状态
 *
 *  POST /api/env/create        {"pkg","fpModel","geoId","proxyId","note"}
 *  POST /api/env/activate      {"envId"}
 *  POST /api/env/snapshot      {"envId","level"}
 *  POST /api/env/restore       {"envId"}
 *  POST /api/env/archive       {"envId"}
 *  POST /api/env/delete        {"envId"}
 *  POST /api/env/setopt        {"envId","geoId","proxyId","note"}
 *  POST /api/env/rename        {"envId","label"}
 *  POST /api/env/clone         {"envId","withData"}
 *  POST /api/fp/reset
 *
 * 只监听 127.0.0.1，不对外网暴露。
 */

#define HTTP_PORT 9377
#define MAX_REQ   65536
#define MAX_HEAD  4096

static unsigned long g_start_ms = 0;

/* ---------- 工具：读写 ---------- */
static int read_body(int fd, char *buf, int bufsz, int content_len) {
    int total = 0;
    while (total < content_len && total < bufsz - 1) {
        ssize_t n = read(fd, buf + total, (size_t)(content_len - total));
        if (n <= 0) break;
        total += (int)n;
    }
    buf[total] = 0;
    return total;
}

static void send_all(int fd, const char *data, int len) {
    int sent = 0;
    while (sent < len) {
        ssize_t w = write(fd, data + sent, (size_t)(len - sent));
        if (w <= 0) break;
        sent += (int)w;
    }
}

static const char *status_text(int code) {
    switch (code) {
        case 200: return "200 OK";
        case 204: return "204 No Content";
        case 400: return "400 Bad Request";
        case 404: return "404 Not Found";
        case 405: return "405 Method Not Allowed";
        case 500: return "500 Internal Server Error";
        default:  return "200 OK";
    }
}

static void http_respond(int fd, int code, const char *ctype, const char *body, int blen) {
    char head[512];
    int hl = snprintf(head, sizeof head,
        "HTTP/1.1 %s\r\n"
        "Content-Type: %s; charset=utf-8\r\n"
        "Content-Length: %d\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Access-Control-Allow-Headers: Content-Type\r\n"
        "Access-Control-Allow-Methods: GET,POST,OPTIONS\r\n"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n\r\n",
        status_text(code), ctype, blen);
    send_all(fd, head, hl);
    if (blen > 0) send_all(fd, body, blen);
}

static void http_json(int fd, const char *json) {
    if (!json) {
        http_respond(fd, 500, "application/json",
                     "{\"ok\":false,\"error\":\"internal\"}", 33);
        return;
    }
    http_respond(fd, 200, "application/json", json, (int)strlen(json));
}

/* 统一处理：cmd 回调返回的 reply，自动 free */
static void emit(int fd, char *reply) {
    http_json(fd, reply);
    free(reply);
}

/* URL 解码 */
static void url_decode(char *s) {
    char *o = s;
    while (*s) {
        if (*s == '%' && s[1] && s[2]) {
            char h[3] = {s[1], s[2], 0};
            char c = (char)strtol(h, NULL, 16);
            if (c) *o++ = c;
            s += 3;
        } else if (*s == '+') {
            *o++ = ' '; s++;
        } else {
            *o++ = *s++;
        }
    }
    *o = 0;
}

/* query 参数 */
static int query_get(const char *query, const char *key, char *out, int outsz) {
    out[0] = 0;
    if (!query || !query[0]) return -1;
    char pat[128];
    snprintf(pat, sizeof pat, "%s=", key);
    const char *p = query;
    size_t pl = strlen(pat);
    while ((p = strstr(p, pat)) != NULL) {
        if (p == query || p[-1] == '&') {
            p += pl;
            int i = 0;
            while (*p && *p != '&' && i < outsz - 1) out[i++] = *p++;
            out[i] = 0;
            url_decode(out);
            return 0;
        }
        p += pl;
    }
    return -1;
}

/* 构造简单 JSON 查询条件 */
static int build_query(const char *query, char *out, int outsz) {
    char pkg[192] = {0}, st[32] = {0}, pg[16] = {0}, sz[16] = {0};
    query_get(query, "pkg", pkg, sizeof pkg);
    query_get(query, "state", st, sizeof st);
    query_get(query, "page", pg, sizeof pg);
    query_get(query, "size", sz, sizeof sz);
    char epkg[512], est[128];
    json_escape(pkg, epkg, sizeof epkg);
    json_escape(st, est, sizeof est);
    return snprintf(out, (size_t)outsz,
        "{\"pkg\":\"%s\",\"state\":\"%s\",\"page\":%ld,\"size\":%ld}",
        epkg, est,
        pg[0] ? strtol(pg, NULL, 10) : 1,
        sz[0] ? strtol(sz, NULL, 10) : 200);
}

/* ---------- 请求处理 ---------- */
static void *http_client(void *arg) {
    int fd = (int)(long)arg;
    char *req = malloc(MAX_REQ);
    if (!req) { close(fd); return NULL; }

    ssize_t n = read(fd, req, MAX_REQ - 1);
    if (n <= 0) { free(req); close(fd); return NULL; }
    req[n] = 0;

    char method[16] = {0}, path[2048] = {0};
    if (sscanf(req, "%15s %2047s", method, path) < 2) { free(req); close(fd); return NULL; }

    /* Content-Length */
    int clen = 0;
    {
        const char *cl = strstr(req, "\r\nContent-Length:");
        if (!cl) cl = strstr(req, "\r\ncontent-length:");
        if (cl) clen = atoi(cl + 18);
    }

    char *body = strstr(req, "\r\n\r\n");
    if (body) body += 4; else body = (char *)"";

    int have = (int)(n - (body - req));
    if (clen > have && clen < MAX_REQ - 64) {
        int r = read_body(fd, body + have, MAX_REQ - have, clen - have);
        if (r > 0) body[have + r] = 0;
    }
    if (!body[0]) body = (char *)"{}";

    /* path / query 分离 */
    char query[1024] = {0};
    char *qm = strchr(path, '?');
    if (qm) { *qm = 0; snprintf(query, sizeof query, "%s", qm + 1); }

    char *reply = NULL;
    int is_get = !strcmp(method, "GET");
    int is_post = !strcmp(method, "POST");

    /* ---------- 静态页 ---------- */
    if (is_get && (!strcmp(path, "/") || !strcmp(path, "/index.html"))) {
        http_respond(fd, 200, "text/html", UI_HTML, (int)strlen(UI_HTML));
        free(req); close(fd); return NULL;
    }
    if (is_get && !strcmp(path, "/favicon.ico")) {
        http_respond(fd, 204, "image/x-icon", "", 0);
        free(req); close(fd); return NULL;
    }

    /* ---------- GET ---------- */
    if (is_get && !strcmp(path, "/api/ping")) {
        char b[320];
        snprintf(b, sizeof b,
            "{\"ok\":true,\"pong\":true,\"version\":\"%s\",\"pid\":%d,\"uptimeMs\":%lu}",
            XB_VER, (int)getpid(),
            g_start_ms ? (now_ms() - g_start_ms) : 0UL);
        http_json(fd, b);
        free(req); close(fd); return NULL;
    }

    if (is_get && !strcmp(path, "/api/status")) {
        char b[512];
        snprintf(b, sizeof b,
            "{\"ok\":true,\"running\":true,\"version\":\"%s\",\"pid\":%d,"
            "\"uptimeMs\":%lu,\"port\":%d}",
            XB_VER, (int)getpid(),
            g_start_ms ? (now_ms() - g_start_ms) : 0UL, HTTP_PORT);
        http_json(fd, b);
        free(req); close(fd); return NULL;
    }

    if (is_get && !strcmp(path, "/api/device")) {
        cmd_device_info("{}", &reply);
        emit(fd, reply); free(req); close(fd); return NULL;
    }

    if (is_get && !strcmp(path, "/api/apps")) {
        char js[512];
        char f[192] = {0};
        query_get(query, "q", f, sizeof f);
        char ef[512];
        json_escape(f, ef, sizeof ef);
        snprintf(js, sizeof js, "{\"q\":\"%s\",\"userOnly\":%ld,\"label\":1}",
                 ef, query_get(query, "userOnly", f, sizeof f) == 0
                     ? strtol(f, NULL, 10) : 1);
        cmd_app_list(js, &reply);
        emit(fd, reply); free(req); close(fd); return NULL;
    }

    if (is_get && !strcmp(path, "/api/envs")) {
        char js[512];
        build_query(query, js, sizeof js);
        cmd_env_list(js, &reply);
        emit(fd, reply); free(req); close(fd); return NULL;
    }

    if (is_get && !strcmp(path, "/api/env")) {
        char id[96] = {0}, js[256];
        query_get(query, "envId", id, sizeof id);
        char eid[256];
        json_escape(id, eid, sizeof eid);
        snprintf(js, sizeof js, "{\"envId\":\"%s\"}", eid);
        cmd_env_get(js, &reply);
        emit(fd, reply); free(req); close(fd); return NULL;
    }

    if (is_get && !strcmp(path, "/api/fp")) {
        char fp[MAXBUF];
        if (fp_current(fp, sizeof fp) == 0) {
            char *b = malloc(strlen(fp) + 32);
            if (b) { sprintf(b, "{\"ok\":true,\"fp\":%s}", fp); emit(fd, b); }
            else http_json(fd, "{\"ok\":false,\"error\":\"oom\"}");
        } else {
            http_json(fd, "{\"ok\":false,\"error\":\"no_active\"}");
        }
        free(req); close(fd); return NULL;
    }

    if (is_get && !strcmp(path, "/api/fp/templates")) {
        cmd_fp_templates("{}", &reply);
        emit(fd, reply); free(req); close(fd); return NULL;
    }
    if (is_get && !strcmp(path, "/api/geo/list")) {
        cmd_geo_list("{}", &reply);
        emit(fd, reply); free(req); close(fd); return NULL;
    }
    if (is_get && !strcmp(path, "/api/proxy/list")) {
        cmd_proxy_list("{}", &reply);
        emit(fd, reply); free(req); close(fd); return NULL;
    }

    /* ---------- POST ---------- */
    if (is_post && !strcmp(path, "/api/env/create"))   { cmd_env_create(body, &reply);   emit(fd, reply); free(req); close(fd); return NULL; }
    if (is_post && !strcmp(path, "/api/env/activate")) { cmd_env_activate(body, &reply); emit(fd, reply); free(req); close(fd); return NULL; }
    if (is_post && !strcmp(path, "/api/env/snapshot")) { cmd_env_snapshot(body, &reply); emit(fd, reply); free(req); close(fd); return NULL; }
    if (is_post && !strcmp(path, "/api/env/restore"))  { cmd_env_restore(body, &reply);  emit(fd, reply); free(req); close(fd); return NULL; }
    if (is_post && !strcmp(path, "/api/env/archive"))  { cmd_env_archive(body, &reply);  emit(fd, reply); free(req); close(fd); return NULL; }
    if (is_post && !strcmp(path, "/api/env/delete"))   { cmd_env_delete(body, &reply);   emit(fd, reply); free(req); close(fd); return NULL; }
    if (is_post && !strcmp(path, "/api/env/setopt"))   { cmd_env_setopt(body, &reply);   emit(fd, reply); free(req); close(fd); return NULL; }
    if (is_post && !strcmp(path, "/api/env/rename"))   { cmd_env_rename(body, &reply);   emit(fd, reply); free(req); close(fd); return NULL; }
    if (is_post && !strcmp(path, "/api/env/clone"))    { cmd_env_clone(body, &reply);    emit(fd, reply); free(req); close(fd); return NULL; }
    if (is_post && !strcmp(path, "/api/env/status"))   { cmd_env_status(body, &reply);   emit(fd, reply); free(req); close(fd); return NULL; }

    /* ---------- 定位模板增删改 ---------- */
    if (is_post && !strcmp(path, "/api/geo/save"))     { cmd_geo_save(body, &reply);     emit(fd, reply); free(req); close(fd); return NULL; }
    if (is_post && !strcmp(path, "/api/geo/delete"))   { cmd_geo_delete(body, &reply);   emit(fd, reply); free(req); close(fd); return NULL; }
    /* ---------- 代理模板增删改测 ---------- */
    if (is_post && !strcmp(path, "/api/proxy/save"))   { cmd_proxy_save(body, &reply);   emit(fd, reply); free(req); close(fd); return NULL; }
    if (is_post && !strcmp(path, "/api/proxy/delete")) { cmd_proxy_delete(body, &reply); emit(fd, reply); free(req); close(fd); return NULL; }
    if (is_post && !strcmp(path, "/api/proxy/test"))   { cmd_proxy_test(body, &reply);   emit(fd, reply); free(req); close(fd); return NULL; }

    if (is_post && !strcmp(path, "/api/fp/reset")) {
        char fp[MAXBUF];
        char seed[128];
        snprintf(seed, sizeof seed, "reset#%ld#%d", (long)time(NULL), (int)(getpid() % 1000));
        fp_gen_random(seed, fp, sizeof fp);
        atomic_write(XB_ACTIVE_FP, fp, (int)strlen(fp));
        char *b = malloc(strlen(fp) + 32);
        if (b) { sprintf(b, "{\"ok\":true,\"fp\":%s}", fp); emit(fd, b); }
        else http_json(fd, "{\"ok\":false,\"error\":\"oom\"}");
        free(req); close(fd); return NULL;
    }

    if (!strcmp(method, "OPTIONS")) {
        http_respond(fd, 204, "text/plain", "", 0);
        free(req); close(fd); return NULL;
    }

    http_respond(fd, 404, "application/json",
        "{\"ok\":false,\"error\":\"not_found\"}", 33);
    free(req); close(fd);
    return NULL;
}

/* ---------- 监听线程 ---------- */
void *xb_http_thread(void *arg) {
    (void)arg;
    g_start_ms = now_ms();

    int sfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sfd < 0) { xb_log("http: socket fail"); return NULL; }

    int one = 1;
    setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_port = htons(HTTP_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);   /* 只监听 127.0.0.1 */

    if (bind(sfd, (struct sockaddr *)&addr, sizeof addr) < 0) {
        xb_log("http: bind 127.0.0.1:%d fail errno=%d", HTTP_PORT, errno);
        close(sfd);
        return NULL;
    }
    if (listen(sfd, 64) < 0) { close(sfd); return NULL; }

    xb_log("http: listening http://127.0.0.1:%d", HTTP_PORT);

    while (1) {
        int cfd = accept(sfd, NULL, NULL);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            break;
        }
        pthread_t th;
        if (pthread_create(&th, NULL, http_client, (void *)(long)cfd) == 0)
            pthread_detach(th);
        else
            close(cfd);
    }
    close(sfd);
    return NULL;
}