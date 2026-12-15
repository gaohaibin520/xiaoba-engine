#include "xiaoba.h"
#include <stdarg.h>
#include <ctype.h>
#include <time.h>

/* ---------- 字符串匹配器 ---------- */
static const char *skip_ws(const char *p) {
    while (*p && isspace((unsigned char)*p)) p++;
    return p;
}

/* 在 json 中找到 key 对应的 value 起点（字符串或数字）
 * v2.1 加固：按 JSON 语法扫描，跳过字符串内部，避免值里出现 "pkg": 造成误匹配
 */
static const char *find_key(const char *json, const char *key) {
    char pat[256];
    int plen = snprintf(pat, sizeof pat, "\"%s\"", key);
    if (plen <= 2) return NULL;

    const char *p = json;
    int in_str = 0;
    int esc = 0;

    while (*p) {
        /* 进入/离开字符串 */
        if (!in_str && *p == '"') {
            /* 这里可能是一个键名，检查是否匹配 */
            if (!esc && strncmp(p, pat, (size_t)plen) == 0) {
                const char *q = skip_ws(p + plen);
                if (*q == ':') return skip_ws(q + 1);
            }
            in_str = 1;
            esc = 0;
            p++;
            continue;
        }
        if (in_str) {
            if (esc) { esc = 0; }
            else if (*p == '\\') { esc = 1; }
            else if (*p == '"') { in_str = 0; }
        }
        p++;
    }
    return NULL;
}

/* 支持 "a.b" 这种往上一层找的写法：先找 a 的 object，再找 b */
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
    /* obj 指向 { 或 字符串 */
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
    /* 数字/布尔/裸值 */
    int i = 0;
    while (*v && *v != ',' && *v != '}' && i < outsz - 1) out[i++] = *v++;
    out[i] = 0;
    /* trim */
    while (i > 0 && isspace((unsigned char)out[i-1])) out[--i] = 0;
    return out[0] ? 0 : -1;
}

long js_get_int(const char *json, const char *key, long def) {
    char b[64];
    if (js_get_str(json, key, b, sizeof b) < 0) return def;
    return strtol(b, NULL, 10);
}

/* ---------- 文件/目录 ---------- */
int ensure_dir(const char *path) {
    char tmp[MAXPATH];
    snprintf(tmp, sizeof tmp, "%s", path);
    size_t len = strlen(tmp);
    if (len && tmp[len-1] == '/') tmp[len-1] = 0;
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            if (mkdir(tmp, 0700) < 0 && errno != EEXIST) return -1;
            *p = '/';
        }
    }
    if (mkdir(tmp, 0700) < 0 && errno != EEXIST) return -1;
    return 0;
}

/* 目录递归建（含末尾） */
static int mkdir_p(const char *path) { return ensure_dir(path); }

int atomic_write(const char *path, const char *data, int len) {
    char tmp[MAXPATH + 16];
    snprintf(tmp, sizeof tmp, "%s.tmp.%d", path, (int)getpid());
    int fd = open(tmp, O_CREAT | O_TRUNC | O_WRONLY, 0600);
    if (fd < 0) return -1;
    ssize_t w = write(fd, data, (size_t)len);
    if (w != len) { close(fd); unlink(tmp); return -1; }
    if (fsync(fd) < 0) { /* 忽略，非致命 */ }
    close(fd);
    if (rename(tmp, path) < 0) { unlink(tmp); return -1; }
    return 0;
}

int atomic_copy(const char *src, const char *dst) {
    char buf[MAXBUF];
    int fd = open(src, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t n = read(fd, buf, sizeof buf);
    close(fd);
    if (n < 0) return -1;
    return atomic_write(dst, buf, (int)n);
}

int read_file(const char *path, char *buf, int bufsz) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) { buf[0] = 0; return -1; }
    ssize_t n = read(fd, buf, (size_t)(bufsz - 1));
    close(fd);
    if (n < 0) n = 0;
    buf[n] = 0;
    return (int)n;
}

int run_get_output(const char *fmt, char *out, int outsz, ...) {
    char cmd[1024];
    va_list ap;
    va_start(ap, outsz);
    vsnprintf(cmd, sizeof cmd, fmt, ap);
    va_end(ap);

    out[0] = 0;
    FILE *f = popen(cmd, "r");
    if (!f) return -1;
    size_t n = fread(out, 1, (size_t)(outsz - 1), f);
    out[n] = 0;
    int rc = pclose(f);
    while (n > 0 && (out[n-1] == '\n' || out[n-1] == '\r' || out[n-1] == ' ')) out[--n] = 0;
    return rc;
}

int run_async(const char *fmt, ...) {
    char cmd[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(cmd, sizeof cmd, fmt, ap);
    va_end(ap);

    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        int dn = open("/dev/null", O_RDWR);
        if (dn >= 0) { dup2(dn, 0); dup2(dn, 1); dup2(dn, 2); if (dn > 2) close(dn); }
        setsid();
        execl("/system/bin/sh", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }
    return 0;
}

static void log_ts(char *out, int outsz) {
    time_t t = time(NULL);
    struct tm tmv;
    localtime_r(&t, &tmv);
    strftime(out, (size_t)outsz, "%Y-%m-%d %H:%M:%S", &tmv);
}

void xb_log(const char *fmt, ...) {
    char ts[32]; log_ts(ts, sizeof ts);
    char msg[1024];
    va_list ap; va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);

    int fd = open(XB_LOG, O_CREAT | O_WRONLY | O_APPEND, 0600);
    if (fd < 0) return;
    char line[1280];
    int n = snprintf(line, sizeof line, "[%s] %s\n", ts, msg);
    ssize_t w = write(fd, line, (size_t)n);
    (void)w;
    close(fd);
}

long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

/* ---------- 环境状态 ---------- */
const char *state_name(env_state s) {
    switch (s) {
        case ST_CLEAN:          return "CLEAN";
        case ST_LOGIN_READY:    return "LOGIN_READY";
        case ST_SNAPSHOT_READY: return "SNAPSHOT_READY";
        case ST_ACTIVE:         return "ACTIVE";
        case ST_ARCHIVED:       return "ARCHIVED";
    }
    return "UNKNOWN";
}

env_state state_parse(const char *s) {
    if (!strcmp(s, "CLEAN"))          return ST_CLEAN;
    if (!strcmp(s, "LOGIN_READY"))    return ST_LOGIN_READY;
    if (!strcmp(s, "SNAPSHOT_READY")) return ST_SNAPSHOT_READY;
    if (!strcmp(s, "ACTIVE"))         return ST_ACTIVE;
    if (!strcmp(s, "ARCHIVED"))       return ST_ARCHIVED;
    return ST_CLEAN;
}