#include "xiaoba.h"
#include <stdarg.h>
#include <signal.h>
#include <pthread.h>

static volatile int g_run = 1;
static unsigned long g_boot_ms = 0;

void reply_ok(char **out, const char *fmt, ...) {
    char buf[MAXBUF];
    va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    char *r = malloc(strlen(buf) + 2);
    if (r) strcpy(r, buf);
    *out = r;
}

void reply_err(char **out, const char *code, const char *msg) {
    char buf[1024];
    snprintf(buf, sizeof buf, "{\"ok\":false,\"error\":\"%s\",\"message\":\"%s\"}", code, msg);
    char *r = malloc(strlen(buf) + 2);
    if (r) strcpy(r, buf);
    *out = r;
}

static void on_sig(int s) { (void)s; g_run = 0; }

/* 一行一个请求：CMD {json}
 * 返回：一行一个 JSON
 */
static void *serve_client(void *arg) {
    int fd = (int)(long)arg;
    char line[MAXBUF];
    ssize_t n = read(fd, line, sizeof line - 1);
    if (n <= 0) { close(fd); return NULL; }
    line[n] = 0;

    /* 去掉换行 */
    for (int i = (int)n - 1; i >= 0 && (line[i] == '\n' || line[i] == '\r'); i--) line[i] = 0;

    char cmd[64] = {0};
    char *rest = line;
    int ci = 0;
    while (*rest && *rest != ' ' && ci < 63) cmd[ci++] = *rest++;
    cmd[ci] = 0;
    while (*rest == ' ') rest++;

    char *reply = NULL;

    if (!strcmp(cmd, "ping")) {
        reply_ok(&reply, "{\"ok\":true,\"pong\":true,\"version\":\"%s\",\"pid\":%d,\"uptimeMs\":%lu}",
                 XB_VER, (int)getpid(), g_boot_ms ? (now_ms() - g_boot_ms) : 0UL);
    } else if (!strcmp(cmd, "env_create")) {
        cmd_env_create(rest, &reply);
    } else if (!strcmp(cmd, "env_list")) {
        cmd_env_list(rest, &reply);
    } else if (!strcmp(cmd, "env_get")) {
        cmd_env_get(rest, &reply);
    } else if (!strcmp(cmd, "env_activate")) {
        cmd_env_activate(rest, &reply);
    } else if (!strcmp(cmd, "env_snapshot")) {
        cmd_env_snapshot(rest, &reply);
    } else if (!strcmp(cmd, "env_restore")) {
        cmd_env_restore(rest, &reply);
    } else if (!strcmp(cmd, "env_archive")) {
        cmd_env_archive(rest, &reply);
    } else if (!strcmp(cmd, "env_delete")) {
        cmd_env_delete(rest, &reply);
    } else if (!strcmp(cmd, "env_status")) {
        cmd_env_status(rest, &reply);
    } else if (!strcmp(cmd, "env_bind")) {
        cmd_env_bind(rest, &reply);
    } else if (!strcmp(cmd, "env_rename")) {
        cmd_env_rename(rest, &reply);
    } else if (!strcmp(cmd, "env_clone")) {
        cmd_env_clone(rest, &reply);
    } else if (!strcmp(cmd, "env_setopt")) {
        cmd_env_setopt(rest, &reply);
    } else if (!strcmp(cmd, "app_list")) {
        cmd_app_list(rest, &reply);
    } else if (!strcmp(cmd, "device_info")) {
        cmd_device_info(rest, &reply);
    } else if (!strcmp(cmd, "fp_templates")) {
        cmd_fp_templates(rest, &reply);
    } else if (!strcmp(cmd, "geo_list")) {
        cmd_geo_list(rest, &reply);
    } else if (!strcmp(cmd, "proxy_list")) {
        cmd_proxy_list(rest, &reply);
    } else if (!strcmp(cmd, "script_run")) {
        cmd_script_run(rest, &reply);
    } else if (!strcmp(cmd, "fingerprint_current")) {
        char fp[MAXBUF];
        if (fp_current(fp, sizeof fp) == 0) reply_ok(&reply, "{\"ok\":true,\"fp\":%s}", fp);
        else reply_err(&reply, "no_active", "no active fingerprint");
    } else if (!strcmp(cmd, "fingerprint_reset")) {
        char fp[MAXBUF];
        char seed[128];
        snprintf(seed, sizeof seed, "reset#%ld#%d", (long)time(NULL), (int)(getpid() % 1000));
        fp_gen_random(seed, fp, sizeof fp);
        atomic_write(XB_ACTIVE_FP, fp, (int)strlen(fp));
        reply_ok(&reply, "{\"ok\":true,\"fp\":%s}", fp);
    } else if (!strcmp(cmd, "version")) {
        reply_ok(&reply, "{\"ok\":true,\"version\":\"%s\"}", XB_VER);
    } else {
        reply_err(&reply, "unknown_cmd", cmd);
    }

    if (!reply) reply_err(&reply, "internal", "no reply generated");

    size_t len = strlen(reply);
    size_t sent = 0;
    while (sent < len) {
        ssize_t w = write(fd, reply + sent, len - sent);
        if (w <= 0) break;
        sent += (size_t)w;
    }
    write(fd, "\n", 1);
    free(reply);
    close(fd);
    return NULL;
}

/* 启动防护：清扫 v1 可能遗留的 /data/user/0 挂载
 * v1 曾用 bind mount 挂载 App 数据目录，会导致 system_server 崩溃。
 * 这里在 daemon 启动第一步就把所有可疑挂载解掉，防止历史残留拖死开机。
 */
static void scrub_legacy_mounts(void) {
    char mounts[65536];
    int n = read_file("/proc/mounts", mounts, sizeof mounts - 1);
    if (n <= 0) return;

    char *line = mounts;
    char targets[32][256];
    int cnt = 0;

    while (line && *line && cnt < 32) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;

        /* /proc/mounts 格式: dev mntpoint fstype opts dump pass */
        char dev[256] = {0}, mnt[256] = {0};
        if (sscanf(line, "%255s %255s", dev, mnt) == 2) {
            /* 只处理我们关心的：挂载点位于 /data/user/ 或 /data/data/ */
            if ((strncmp(mnt, "/data/user/", 11) == 0 ||
                 strncmp(mnt, "/data/data/", 11) == 0) &&
                strstr(dev, XB_ROOT) != NULL) {
                snprintf(targets[cnt], sizeof targets[cnt], "%s", mnt);
                cnt++;
            }
        }
        line = nl ? nl + 1 : NULL;
    }

    for (int i = 0; i < cnt; i++) {
        if (umount2(targets[i], MNT_DETACH) == 0) {
            xb_log("boot-guard: detached legacy mount %s", targets[i]);
        }
    }
    if (cnt == 0) xb_log("boot-guard: no legacy mounts found");
}

/* 等待系统完全启动，boot 阶段不做任何数据操作 */
static int wait_boot_completed(int max_sec) {
    for (int i = 0; i < max_sec; i++) {
        char v[8] = {0};
        if (run_get_output("getprop sys.boot_completed", v, sizeof v, NULL) >= 0 &&
            v[0] == '1') return 0;
        sleep(1);
    }
    return -1;
}

/* 客户端模式：xiaoba-daemon --client CMD JSON */
static int client_mode(const char *cmd, const char *json) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) { fprintf(stderr, "socket fail\n"); return 1; }

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", XB_SOCK);

    if (connect(fd, (struct sockaddr *)&addr, sizeof addr) < 0) {
        fprintf(stderr, "connect %s fail: %s\n", XB_SOCK, strerror(errno));
        return 1;
    }

    char line[MAXBUF];
    int n = snprintf(line, sizeof line, "%s %s\n", cmd, json && json[0] ? json : "{}");
    if (write(fd, line, (size_t)n) < 0) { close(fd); return 1; }

    char buf[MAXBUF];
    ssize_t r = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (r <= 0) { fprintf(stderr, "no reply\n"); return 1; }
    buf[r] = 0;
    fputs(buf, stdout);
    if (buf[r-1] != '\n') fputc('\n', stdout);
    return 0;
}

int main(int argc, char **argv) {
    int foreground = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-f") || !strcmp(argv[i], "--foreground")) foreground = 1;
        else if (!strcmp(argv[i], "--client")) {
            const char *c = (i + 1 < argc) ? argv[i + 1] : "";
            const char *j = (i + 2 < argc) ? argv[i + 2] : "{}";
            return client_mode(c, j);
        }
        else if (!strcmp(argv[i], "-v") || !strcmp(argv[i], "--version")) {
            printf("xiaoba-daemon %s\n", XB_VER);
            return 0;
        } else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            printf("xiaoba-daemon %s\n"
                   "usage: xiaoba-daemon [-f] [-v]\n"
                   "socket: %s\n", XB_VER, XB_SOCK);
            return 0;
        }
    }

    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, on_sig);
    signal(SIGINT,  on_sig);

    ensure_dir(XB_ROOT);
    ensure_dir(XB_ENVS);
    ensure_dir(XB_SLOTS);
    ensure_dir(XB_ROOT "/apps");
    ensure_dir(XB_ROOT "/geo");
    ensure_dir(XB_ROOT "/proxy");

    xb_log("=== xiaoba-daemon %s starting (pid=%d) ===", XB_VER, (int)getpid());
    g_boot_ms = now_ms();

    /* 第一件事：清理 v1 遗留挂载，绝不带着历史隐患启动 */
    scrub_legacy_mounts();

    /* 等系统完全起来，boot 阶段不做任何数据操作 */
    if (wait_boot_completed(180) < 0) {
        xb_log("warn: boot_completed not reached, continuing in limited mode");
    } else {
        xb_log("boot_completed reached, daemon ready");
    }

    /* 单实例 */
    int lockfd = open(XB_ROOT "/.daemon.lock", O_CREAT | O_RDWR, 0600);
    if (lockfd >= 0 && flock(lockfd, LOCK_EX | LOCK_NB) < 0) {
        fprintf(stderr, "another daemon already running\n");
        return 1;
    }

    if (!foreground) {
        pid_t pid = fork();
        if (pid < 0) return 1;
        if (pid > 0) return 0;
        setsid();
        int dn = open("/dev/null", O_RDWR);
        if (dn >= 0) { dup2(dn, 0); dup2(dn, 1); dup2(dn, 2); if (dn > 2) close(dn); }
    }

    unlink(XB_SOCK);
    int sfd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (sfd < 0) { xb_log("socket() fail"); return 1; }

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", XB_SOCK);

    if (bind(sfd, (struct sockaddr *)&addr, sizeof addr) < 0) {
        xb_log("bind() fail errno=%d", errno);
        return 1;
    }
    chmod(XB_SOCK, 0666);

    if (listen(sfd, 64) < 0) { xb_log("listen fail"); return 1; }

    xb_log("daemon start pid=%d version=%s sock=%s", (int)getpid(), XB_VER, XB_SOCK);

    /* 启动 HTTP 服务（127.0.0.1:9377，浏览器访问） */
    {
        pthread_t th;
        if (pthread_create(&th, NULL, xb_http_thread, NULL) == 0)
            pthread_detach(th);
        else
            xb_log("http thread create fail");
    }

    /* 后台预热 App 名称缓存（只读 APK，不改任何东西） */
    {
        pthread_t th;
        if (pthread_create(&th, NULL, lbl_warm_thread, NULL) == 0)
            pthread_detach(th);
    }

    while (g_run) {
        int cfd = accept(sfd, NULL, NULL);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            break;
        }
        pthread_t th;
        if (pthread_create(&th, NULL, serve_client, (void *)(long)cfd) == 0)
            pthread_detach(th);
        else
            close(cfd);
    }

    close(sfd);
    unlink(XB_SOCK);
    xb_log("daemon stop");
    return 0;
}