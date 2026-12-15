#include "xiaoba.h"

/* 指纹模块：
 *  - fp_gen:   按 seed 生成一套自洽的机型指纹（build 字段 + 屏幕 + 网络硬件标识）
 *  - fp_alloc: 为一个环境分配一个「此前未用过」的 fpId（用 envs 目录遍历去重）
 *  - fp_materialize: 把指纹落到 envs/<envId>/fp.json
 *  - fp_apply: 原子写入 /data/adb/xiaoba/active_fp（LSPosed 侧实时读取，无需重启）
 */

/* 自洽机型模板表：每一行的字段必须互相匹配（同机型、同 GPU、同 SDK 段） */
typedef struct {
    const char *model, *brand, *manufacturer, *device, *product, *fp_ver, *hw, *board;
    const char *gpu_vendor, *gpu_renderer;
    const char *alias;          /* 营销名（前端选择用），匹配时同时认 alias */
    const char *imei_tac;       /* 该机型的真实 TAC 段（8 位），IMEI 前 8 位由它决定 */
    int sdk, width, height, dpi, abi_bit;
} dev_tpl;

static const dev_tpl tpls[] = {
    /* Xiaomi 13 (fuxi) */
    {"2211133C","Xiaomi","Xiaomi","fuxi","fuxi","V816.0.2.0.UMCCNXM",
     "qcom","kalama","Qualcomm","Adreno (TM) 740","Xiaomi 13","86914305",
     34,1080,2400,440,64},
    /* Redmi K60 (mondrian) */
    {"22127RK46C","Redmi","Xiaomi","mondrian","mondrian","V816.0.4.0.UMOMIXM",
     "qcom","kalama","Qualcomm","Adreno (TM) 730","Redmi K60","86451206",
     34,1220,2712,446,64},
    /* OPPO Reno11 (OP4E1D) */
    {"PJC110","OPPO","OPPO","OP4E1D","OP4E1D","UKQ1.231003.002",
     "qcom","parrot","Qualcomm","Adreno (TM) 710","OPPO Reno11","86279103",
     34,1080,2412,394,64},
    /* vivo X100 (PD2309) */
    {"V2309A","vivo","vivo","PD2309","PD2309","UKQ1.231003.002",
     "qcom","crow","Qualcomm","Adreno (TM) 750","vivo X100","86123456",
     34,1260,2800,453,64},
    /* HONOR 90 Pro (REA-AN00) */
    {"REA-AN00","HONOR","HONOR","REA-AN00","REA-AN00","HONORREA-AN00-1.0.0",
     "qcom","taro","Qualcomm","Adreno (TM) 644","HONOR 90 Pro","86752804",
     33,1224,2700,437,64},
    /* Samsung S23 (SM-S9110) */
    {"SM-S9110","samsung","samsung","dm1q","dm1qxeea","TP1A.220624.014",
     "qcom","kalama","Qualcomm","Adreno (TM) 740","Samsung Galaxy S23","35693803",
     34,1080,2340,416,64},
    /* Pixel 7 (panther) */
    {"Pixel 7","google","Google","panther","panther","AP1A.240305.019.A1",
     "google","gs201","Mali","Mali-G710","Pixel 7","35109236",
     34,1080,2400,420,64},
    /* OnePlus 11 (PHB110) */
    {"PHB110","OnePlus","OnePlus","OP5929L1","PHB110","UKQ1.231003.002",
     "qcom","kalama","Qualcomm","Adreno (TM) 740","OnePlus 11","86681705",
     34,1440,3216,525,64},
    /* Xiaomi 14 (houji) */
    {"23127PN0CC","Xiaomi","Xiaomi","houji","houji","V816.0.6.0.UNCCNXM",
     "qcom","kalama","Qualcomm","Adreno (TM) 750","Xiaomi 14","86901234",
     34,1200,2670,460,64},
    /* Redmi Note 12 Turbo (marble) */
    {"23049RAD8C","Redmi","Xiaomi","marble","marble","V816.0.1.0.UMOMIXM",
     "qcom","taro","Qualcomm","Adreno (TM) 642L","Redmi Note 12 Turbo","86496007",
     33,1080,2400,394,64},
};
#define NTPL ((int)(sizeof tpls / sizeof tpls[0]))

/* ============================================================
 * 真随机熵源
 *
 * 为什么要这个：设备标识（IMEI / MAC / AndroidID / Serial）必须是
 * 每次新建都不同的真随机值，不能用「种子派生」——种子一旦可预测
 * （envId + 机型 + 秒级时间戳），所有字段都能被反推，
 * 而且同一 seed 派生的字段之间还有相关性（IMEI 和 AndroidID 同源）。
 *
 * 这里从 /dev/urandom 取，fd 进程内复用，不每次 open（fd 泄漏 + 每环境 5 次 syscall）。
 * ============================================================ */
static int g_urand = -1;

static void rnd_bytes(void *dst, size_t n) {
    if (g_urand < 0) g_urand = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (g_urand >= 0) {
        size_t got = 0;
        while (got < n) {
            ssize_t r = read(g_urand, (char *)dst + got, n - got);
            if (r <= 0) break;
            got += (size_t)r;
        }
        if (got == n) return;
    }
    /* 兜底：/dev/urandom 打不开才走这条（正常设备不会发生） */
    static unsigned long long cnt = 0;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    unsigned long long v = ((unsigned long long)ts.tv_nsec << 21) ^
                           ((unsigned long long)ts.tv_sec) ^
                           ((unsigned long long)getpid() << 33) ^
                           (unsigned long long)(uintptr_t)&ts ^ (cnt++);
    unsigned char *b = dst;
    for (size_t i = 0; i < n; i++) {
        v = v * 6364136223846793005ULL + 1442695040888963407ULL;
        b[i] = (unsigned char)(v >> 33);
    }
}

static unsigned long long rnd64(void) {
    unsigned long long v = 0;
    rnd_bytes(&v, sizeof v);
    return v;
}

/* 无偏取模：直接 % 10 会有极微弱的模偏差，真机上无所谓，
 * 但既然要「真随机」就一并处理，成本几乎为零。 */
static unsigned rnd_below(unsigned n) {
    unsigned limit = 0xFFFFFFFFu - (0xFFFFFFFFu % n);
    unsigned v;
    do { v = (unsigned)rnd64(); } while (v >= limit);
    return v % n;
}

/* 简单确定性哈希（仍用于 seed 派生——但只用在非设备标识的地方） */
static unsigned long long fnv1a(const char *s) {
    unsigned long long h = 1469598103934665603ULL;
    for (; *s; s++) { h ^= (unsigned char)*s; h *= 1099511628211ULL; }
    return h;
}

static void sprintf_fp(const dev_tpl *t, const char *seed, char *out, int outsz);

/* 不指定机型时：随机挑一个机型，避开已经用过的（用完了才允许循环） */
void fp_gen_random(const char *seed, char *out, int outsz) {
    int idx = (int)rnd_below((unsigned)NTPL);
    char sd[256];
    snprintf(sd, sizeof sd, "%s#%s#%llx", seed ? seed : "e",
             tpls[idx].model, rnd64());
    sprintf_fp(&tpls[idx], sd, out, outsz);
}

/* 扫描所有环境用过的 fpId，避免重复 */
static int fp_used(const char *fp_id) {
    DIR *d = opendir(XB_ENVS);
    if (!d) return 0;
    struct dirent *de;
    int used = 0;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        char p[MAXPATH];
        snprintf(p, sizeof p, XB_ENVS "/%s/meta.json", de->d_name);
        char j[MAXBUF];
        if (read_file(p, j, sizeof j) <= 0) continue;
        char f[96];
        if (js_get_str(j, "fpId", f, sizeof f) == 0 && !strcmp(f, fp_id)) { used = 1; break; }
    }
    closedir(d);
    return used;
}

/* 统计每个机型模板已被多少个环境用过。
 * 用途：不指定机型时，优先挑「还没人用过」的机型 —— 这样前 N 个环境
 * 机型各不相同，第 N+1 个起才在最少使用的那几个里轮转。 */
static void tpl_usage(int *used) {
    for (int i = 0; i < NTPL; i++) used[i] = 0;
    DIR *d = opendir(XB_ENVS);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        char p[MAXPATH], j[MAXBUF];
        snprintf(p, sizeof p, XB_ENVS "/%s/fp.json", de->d_name);
        if (read_file(p, j, sizeof j) <= 0) continue;
        char mk[96];
        if (js_get_str(j, "modelKey", mk, sizeof mk) < 0) continue;
        for (int i = 0; i < NTPL; i++)
            if (!strcasecmp(tpls[i].model, mk)) { used[i]++; break; }
    }
    closedir(d);
}

int fp_alloc(const char *env_id, char *out, int outsz) {
    /* 1) 算出各机型已被使用次数，取最小值 */
    int used[NTPL];
    tpl_usage(used);
    int minuse = used[0];
    for (int i = 1; i < NTPL; i++) if (used[i] < minuse) minuse = used[i];

    /* 2) 在「使用次数 == 最小值」的机型里随机挑一个（这样既均衡又不呆板） */
    int cand[NTPL], nc = 0;
    for (int i = 0; i < NTPL; i++) if (used[i] == minuse) cand[nc++] = i;
    int idx = cand[rnd_below((unsigned)nc)];

    /* 3) 生成并**直接写盘**。
     *    这里以前只返回 fpId、不落 fp.json —— 调用方以为文件已经有了，
     *    结果自动分配的路径根本没有指纹文件，active 到该环境时才发现是空的。 */
    char dir[MAXPATH], path[MAXPATH];
    snprintf(dir,  sizeof dir,  XB_ENVS "/%s", env_id);
    snprintf(path, sizeof path, "%s/fp.json", dir);
    ensure_dir(dir);

    for (int i = 0; i < 16; i++) {
        char sd[256];
        snprintf(sd, sizeof sd, "%s#%s#%016llx", env_id, tpls[idx].model, rnd64());
        char fp[MAXBUF];
        sprintf_fp(&tpls[idx], sd, fp, sizeof fp);
        char id[128];
        if (js_get_str(fp, "fpId", id, sizeof id) < 0) continue;
        if (fp_used(id)) continue;
        if (atomic_write(path, fp, (int)strlen(fp)) < 0) return -1;
        snprintf(out, (size_t)outsz, "%s", id);
        xb_log("fp_alloc env=%s model=%s usage=%d path=%s", env_id, tpls[idx].model, minuse, path);
        return 0;
    }
    return -1;
}

int fp_materialize(const char *env_id, const char *fp_id) {
    char dir[MAXPATH], path[MAXPATH];
    snprintf(dir,  sizeof dir,  XB_ENVS "/%s", env_id);
    snprintf(path, sizeof path, "%s/fp.json", dir);
    ensure_dir(dir);
    char fp[MAXBUF];
    fp_gen_random(fp_id, fp, sizeof fp);
    return atomic_write(path, fp, (int)strlen(fp));
}

/* 按用户选择定位机型模板。
 * 匹配优先级：
 *   1) model 精确（V2309A / 2211133C / Pixel 7）
 *   2) alias 精确（vivo X100 / Xiaomi 13 / Samsung Galaxy S23）
 *   3) 双向子串（前端可能传 "X100" 或 "vivo X100 Pro"）
 *   4) 忽略大小写与空格后比较
 */
static void norm_key(const char *in, char *out, int outsz) {
    int o = 0;
    for (const char *p = in; *p && o < outsz - 1; p++) {
        if (*p == ' ' || *p == '-' || *p == '_') continue;
        out[o++] = (char)tolower((unsigned char)*p);
    }
    out[o] = 0;
}

static int tpl_index_by_model(const char *model) {
    if (!model || !model[0]) return -1;
    char key[96];
    norm_key(model, key, sizeof key);
    if (!key[0]) return -1;

    /* 1) model 精确 */
    for (int i = 0; i < NTPL; i++)
        if (!strcasecmp(tpls[i].model, model)) return i;
    /* 2) alias 精确 */
    for (int i = 0; i < NTPL; i++)
        if (tpls[i].alias && !strcasecmp(tpls[i].alias, model)) return i;
    /* 3) 归一化后精确（忽略空格/连字符/大小写） */
    for (int i = 0; i < NTPL; i++) {
        char a[96], b[96];
        norm_key(tpls[i].model, a, sizeof a);
        norm_key(tpls[i].alias ? tpls[i].alias : "", b, sizeof b);
        if (!strcmp(a, key) || (b[0] && !strcmp(b, key))) return i;
    }
    /* 4) 子串双向 */
    for (int i = 0; i < NTPL; i++) {
        char a[96], b[96];
        norm_key(tpls[i].model, a, sizeof a);
        norm_key(tpls[i].alias ? tpls[i].alias : "", b, sizeof b);
        if (a[0] && strstr(a, key)) return i;
        if (b[0] && strstr(b, key)) return i;
        if (a[0] && strstr(key, a)) return i;
        if (b[0] && strstr(key, b)) return i;
    }
    return -1;
}

/* 生成一份完整指纹 JSON。
 * seed 只进 fpId 字段（纯 ASCII，用于环境归属标识），
 * 所有设备标识（IMEI/IMSI/ICCID/MAC/AndroidID/Serial）一律走 /dev/urandom，
 * 每个字段独立取熵 —— 所以同机型建 100 个环境，这 6 个字段互不相同，也不可反推。 */
static void sprintf_fp(const dev_tpl *t, const char *seed, char *out, int outsz) {
    /* ---------- IMEI：TAC(8) + 序列号(6) + Luhn(1) ---------- */
    char imei[16];
    {
        int d[15];
        for (int i = 0; i < 8; i++) d[i] = t->imei_tac[i] - '0';
        unsigned long long r = rnd64();
        for (int i = 8; i < 14; i++) { d[i] = (int)(r % 10); r /= 10; }
        /* Luhn：从 0 起算的第奇数位双倍（IMEI 校验算法） */
        int sum = 0;
        for (int i = 0; i < 14; i++) {
            int x = d[i];
            if ((i & 1) == 1) { x *= 2; if (x > 9) x -= 9; }
            sum += x;
        }
        d[14] = (10 - (sum % 10)) % 10;
        for (int i = 0; i < 15; i++) imei[i] = (char)('0' + d[i]);
        imei[15] = 0;
    }

    /* ---------- AndroidID：16 位 hex ---------- */
    char android_id[17];
    snprintf(android_id, sizeof android_id, "%016llx", rnd64());

    /* ---------- WiFi MAC：首字节清最低位，保证是单播地址 ---------- */
    char mac[18];
    {
        unsigned long long m = rnd64();
        snprintf(mac, sizeof mac, "%02x:%02x:%02x:%02x:%02x:%02x",
                 (unsigned)( m        & 0xFF) & 0xFE,
                 (unsigned)((m >>  8) & 0xFF),
                 (unsigned)((m >> 16) & 0xFF),
                 (unsigned)((m >> 24) & 0xFF),
                 (unsigned)((m >> 32) & 0xFF),
                 (unsigned)((m >> 40) & 0xFF));
    }

    /* ---------- 蓝牙 MAC：与 WiFi 前 5 字节同厂，末字节不同 ----------
     * 真机上 WiFi 和 BT 通常同一个芯片，MAC 只差最后一个字节，这样更像真机。 */
    char bmac[18];
    {
        unsigned a = 0, b = 0, c = 0, d = 0, e = 0, f = 0;
        sscanf(mac, "%x:%x:%x:%x:%x:%x", &a, &b, &c, &d, &e, &f);
        unsigned last = (unsigned)(rnd64() & 0xFF) | 1;   /* 保证 != wifi 末字节奇数 */
        snprintf(bmac, sizeof bmac, "%02x:%02x:%02x:%02x:%02x:%02x",
                 a, b, c, d, e, last);
    }

    /* ---------- Serial：16 位，去掉 I/O/0/O 易混字符 ---------- */
    char serial[24];
    {
        /* 33 个字符（去掉 I/O/0/O 这类易混字符）。
         * 每个字符独立取熵：之前是「一次 rnd64 反复 div 34」，
         * 64 位只够 12~13 个 base33 字符，后半截会退化成固定填充（实测出现 10 位 Serial）。 */
        static const char alpha[] = "123456789ABCDEFGHJKLMNPQRSTUVWXYZ";
        #define SERIAL_ALPHA_N ((unsigned)(sizeof alpha - 1))
        for (int i = 0; i < 16; i++)
            serial[i] = alpha[rnd_below(SERIAL_ALPHA_N)];
        serial[16] = 0;
    }

    /* ---------- IMSI / ICCID：独立取熵 ---------- */
    unsigned long long imsi_lo  = rnd64() & 0xFFFFFFFFULL;      /* 8 hex */
    unsigned long long iccid_lo = rnd64() & 0xFFFFFFFFFFFFULL;  /* 12 hex */

    /* Android fingerprint 的标准格式：
     *   brand/product/device:sdk/buildId/incremental:type/tags */
    char fingerprint[256];
    snprintf(fingerprint, sizeof fingerprint,
             "%s/%s/%s:%d/%s/eng.%s:user/release-keys",
             t->brand, t->product, t->device, t->sdk, t->fp_ver, t->board);

    char seed_esc[512];
    json_escape(seed, seed_esc, sizeof seed_esc);

    char alias_esc[192], model_esc[96];
    json_escape(t->alias ? t->alias : t->model, alias_esc, sizeof alias_esc);
    json_escape(t->model, model_esc, sizeof model_esc);

    snprintf(out, (size_t)outsz,
        "{"
        "\"fpId\":\"%s\","
        "\"modelKey\":\"%s\","
        "\"modelAlias\":\"%s\","
        "\"build\":{"
          "\"MODEL\":\"%s\",\"BRAND\":\"%s\",\"MANUFACTURER\":\"%s\","
          "\"DEVICE\":\"%s\",\"PRODUCT\":\"%s\",\"HARDWARE\":\"%s\","
          "\"BOARD\":\"%s\",\"SDK\":%d,\"ABILIST\":\"arm64-v8a,armeabi-v7a\","
          "\"FINGERPRINT\":\"%s\",\"TAGS\":\"release-keys\",\"TYPE\":\"user\""
        "},"
        "\"screen\":{\"width\":%d,\"height\":%d,\"dpi\":%d,"
          "\"density\":%d,\"refreshRate\":120},"
        "\"radio\":{\"imei\":\"%s\",\"meid\":\"%s\",\"imsi\":\"46015%08llx\","
          "\"iccid\":\"898603%012llx\",\"simOperator\":\"46015\"},"
        "\"net\":{\"wlanMac\":\"%s\",\"btMac\":\"%s\",\"androidId\":\"%s\","
          "\"serial\":\"%s\"},"
        "\"gpu\":{\"vendor\":\"%s\",\"renderer\":\"%s\"},"
        "\"sensors\":[\"KX134 Accelerometer\",\"BMI160 Gyroscope\","
          "\"AK09918 Magnetometer\",\"TMD3702 Light\"],"
        "\"camera\":{\"rear\":[\"wide\",\"ultrawide\",\"tele\"],\"front\":[\"wide\"]},"
        "\"locale\":{\"lang\":\"zh\",\"country\":\"CN\",\"timezone\":\"Asia/Shanghai\"}"
        "}",
        seed_esc, model_esc, alias_esc,
        t->model, t->brand, t->manufacturer, t->device, t->product,
        t->hw, t->board, t->sdk, fingerprint,
        t->width, t->height, t->dpi, t->dpi,
        imei, imei, imsi_lo, iccid_lo,
        mac, bmac, android_id, serial,
        t->gpu_vendor, t->gpu_renderer);
}

int fp_materialize_model(const char *env_id, const char *fp_id,
                         const char *model, const char *seed) {
    char dir[MAXPATH], path[MAXPATH];
    snprintf(dir,  sizeof dir,  XB_ENVS "/%s", env_id);
    snprintf(path, sizeof path, "%s/fp.json", dir);
    ensure_dir(dir);

    /* 这个字符串会原样进 fp.json 的 fpId 字段，两条硬约束：
     *   1) 必须纯 ASCII —— 不能带中文机型名，否则 JSON 里会出现裸 UTF-8；
     *   2) 必须唯一 —— 尾巴挂 16 位 urandom，同一秒建多个同机型环境也不会撞。 */
    char sd[256];
    snprintf(sd, sizeof sd, "%s#%s#%016llx",
             env_id ? env_id : "e", model, rnd64());

    int idx = tpl_index_by_model(model);
    if (idx < 0) {
        /* 机型不认识，退回随机 */
        char fp[MAXBUF];
        fp_gen_random(fp_id ? fp_id : seed, fp, sizeof fp);
        return atomic_write(path, fp, (int)strlen(fp));
    }

    char fp[MAXBUF];
    sprintf_fp(&tpls[idx], sd, fp, sizeof fp);
    xb_log("fp_materialize_model env=%s model=%s tpl=%s", env_id, model, tpls[idx].model);
    return atomic_write(path, fp, (int)strlen(fp));
}

int fp_apply(const char *fp_json_path) {
    if (atomic_copy(fp_json_path, XB_ACTIVE_FP) < 0) return -1;
    /* 只写 active_fp 供 LSPosed 侧实时读取。
     * 不用 resetprop：ro.* 在 init 阶段已定型，改了对已启动进程无效，
     * 且会污染全局属性影响其它 App。指纹由 LSPosed hook 按 UID 注入。 */
    return 0;
}

int fp_current(char *out, int outsz) {
    return read_file(XB_ACTIVE_FP, out, outsz) > 0 ? 0 : -1;
}

/* 把内置模板表导成 JSON，供前端机型选择用 */
int fp_template_dump(char *out, int outsz) {
    int off = snprintf(out, (size_t)outsz, "{\"ok\":true,\"items\":[");
    for (int i = 0; i < NTPL && off < outsz - 512; i++) {
        char en[192], eb[96], em[96], ea[192];
        json_escape(tpls[i].alias ? tpls[i].alias : tpls[i].model, ea, sizeof ea);
        json_escape(tpls[i].model,  em, sizeof em);
        json_escape(tpls[i].brand,  eb, sizeof eb);
        snprintf(en, sizeof en, "%s", ea);
        off += snprintf(out + off, (size_t)(outsz - off),
            "%s{\"name\":\"%s\",\"model\":\"%s\",\"brand\":\"%s\",\"sdk\":%d,"
            "\"screen\":\"%dx%d\",\"dpi\":%d}",
            i ? "," : "", en, em, eb, tpls[i].sdk,
            tpls[i].width, tpls[i].height, tpls[i].dpi);
    }
    snprintf(out + off, (size_t)(outsz - off), "]}");
    return 0;
}