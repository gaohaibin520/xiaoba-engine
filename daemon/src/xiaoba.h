#ifndef XIAOBA_H
#define XIAOBA_H

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <dirent.h>
#include <ctype.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/mount.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/wait.h>
#include <time.h>

#define XB_ROOT      "/data/adb/xiaoba"
#define XB_SOCK      XB_ROOT "/daemon.sock"
#define XB_ENVS      XB_ROOT "/envs"
#define XB_SLOTS     XB_ROOT "/slots"
#define XB_ACTIVE_ENV   XB_ROOT "/active.env"
#define XB_ACTIVE_FP    XB_ROOT "/active_fp"
#define XB_ACTIVE_GEO   XB_ROOT "/active_geo"
#define XB_ACTIVE_NET   XB_ROOT "/active_net"
#define XB_GLOCK     XB_ROOT "/.glock"
#define XB_LOG       XB_ROOT "/daemon.log"
#define XB_VER       "2.2.4"

#define MAXPATH  512
#define MAXBUF   8192
#define MAXBIG   262144   /* 大列表缓冲（App 列表 / 环境列表） */

/* ---------- 极简 JSON ---------- */
/* 只支持 flat object: {"k":"v","n":1} 和读取嵌套一层 "k.v" */
int  js_get_str(const char *json, const char *key, char *out, int outsz);
long js_get_int(const char *json, const char *key, long def);

/* ---------- 工具 ---------- */
int  ensure_dir(const char *path);
int  atomic_write(const char *path, const char *data, int len);
int  atomic_copy(const char *src, const char *dst);
int  read_file(const char *path, char *buf, int bufsz);
int  run_get_output(const char *fmt, char *out, int outsz, ...);
int  run_async(const char *fmt, ...);
void xb_log(const char *fmt, ...);
long now_ms(void);
void mkdirs_range(const char *base, const char *prefix, int n);

/* ---------- 环境 ---------- */
typedef enum { ST_CLEAN, ST_LOGIN_READY, ST_SNAPSHOT_READY, ST_ACTIVE, ST_ARCHIVED } env_state;
const char *state_name(env_state s);
env_state   state_parse(const char *s);

typedef struct {
    char env_id[96];
    char pkg[192];
    char fp_id[96];
    char geo_id[96];
    char proxy_id[96];
    char slot[64];
    char note[256];
    env_state state;
    long created_at;
    long updated_at;
} env_t;

int  env_save(const env_t *e);
int  env_load(const char *env_id, env_t *e);
int  env_delete_dir(const char *env_id);

/* 指纹 */
typedef struct { char json[4096]; } fp_t;
int  fp_apply(const char *fp_json_path);
int  fp_current(char *out, int outsz);
int  fp_alloc(const char *env_id, char *out, int outsz);
int  fp_materialize(const char *env_id, const char *fp_id);
int  fp_materialize_model(const char *env_id, const char *fp_id,
                          const char *model, const char *seed);
void fp_gen_random(const char *seed, char *out, int outsz);
int  fp_template_dump(char *out, int outsz);

/* 快照 */
int  snap_write(const char *env_id, int level, const char *note, char *out_id, int outsz);
int  snap_list(const char *env_id, char *out, int outsz);
int  snap_extract_latest(const char *env_id, const char *dest);

/* 槽位（v2：目录交换，非挂载） */
int  slot_prepare(const char *slot);
int  slot_bind(const char *slot, const char *pkg);
int  slot_unbind(const char *pkg);
int  slot_assign(const char *pkg, char *slot_out, int outsz);
void restore_owner_selinux(const char *dir, const char *pkg);
void env_data_dir(const char *env_id, char *out, int outsz);
void app_real_dir(const char *pkg, char *out, int outsz);
int  env_swap_save(const char *env_id, const char *pkg);
int  env_swap_load(const char *env_id, const char *pkg);

/* 网络 */
int  net_apply(const char *proxy_id, const char *geo_id, const char *pkg);
int  pkg_to_uid(const char *pkg);

/* 命令 */
int cmd_env_create(const char *json, char **reply);
int cmd_env_list(const char *json, char **reply);
int cmd_env_get(const char *json, char **reply);
int cmd_env_activate(const char *json, char **reply);
int cmd_env_snapshot(const char *json, char **reply);
int cmd_env_restore(const char *json, char **reply);
int cmd_env_archive(const char *json, char **reply);
int cmd_env_delete(const char *json, char **reply);
int cmd_env_status(const char *json, char **reply);
int cmd_env_bind(const char *json, char **reply);
int cmd_env_rename(const char *json, char **reply);
int cmd_env_clone(const char *json, char **reply);
int cmd_script_run(const char *json, char **reply);

/* App 列表 / 设备信息 / 指纹模板（v2.2 新增） */
int cmd_app_list(const char *json, char **reply);
int cmd_device_info(const char *json, char **reply);
int cmd_fp_templates(const char *json, char **reply);
int cmd_geo_list(const char *json, char **reply);
int cmd_proxy_list(const char *json, char **reply);
int cmd_env_setopt(const char *json, char **reply);

/* 模板增删改（v2.2.4 地图选点 / 代理填写） */
int cmd_geo_save(const char *json, char **reply);
int cmd_geo_delete(const char *json, char **reply);
int cmd_proxy_save(const char *json, char **reply);
int cmd_proxy_delete(const char *json, char **reply);
int cmd_proxy_test(const char *json, char **reply);

/* 查询类工具 */
int  pkg_is_installed(const char *pkg);
int  pkg_label(const char *pkg, char *out, int outsz);
void json_escape(const char *src, char *out, int outsz);

/* APK 解析取 App 真名 */
int  apk_label(const char *apk_path, char *out, int outsz);
int  pkg_apk_path(const char *pkg, char *out, int outsz);
void *lbl_warm_thread(void *arg);

void reply_ok(char **out, const char *fmt, ...);
void reply_err(char **out, const char *code, const char *msg);

/* HTTP 服务 */
void *xb_http_thread(void *arg);

#endif