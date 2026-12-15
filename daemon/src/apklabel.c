#include "xiaoba.h"
#include <zlib.h>

/* ============================================================
 * apklabel.c —— 从 APK 里读出 App 真名
 *
 * 为什么要自己解析：
 *   dumpsys / pm 都拿不到应用显示名（只有 labelRes 资源 ID）。
 *   系统上也没有 aapt。这里直接解析：
 *     1. APK 是 zip → 找 AndroidManifest.xml（可能是 STORE 也可能是 DEFLATE）
 *     2. 解压后是二进制 AXML → 找 application 的 label 属性
 *     3. label 是资源引用（dtype=0x01）→ 去 resources.arsc 查
 *     4. arsc 的 global string pool 里取出真名
 *
 * 注意：实测微信等大厂的 AndroidManifest.xml 是 method=8（DEFLATE），
 * 所以必须带 zlib 解压，不能只处理 STORE。
 * ============================================================ */

/* ---------- 小端读取 ---------- */
static unsigned int rd16(const unsigned char *p) { return (unsigned)p[0] | ((unsigned)p[1] << 8); }
static unsigned int rd32(const unsigned char *p) {
    return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

/* ============================================================
 * 1. ZIP 目录：找到某个 entry 的 data offset / 压缩后大小 / 方法
 * ============================================================ */
typedef struct {
    int found;
    int method;        /* 0=store 8=deflate */
    unsigned long csize;
    unsigned long usize;
    unsigned long data_off;
} zip_entry;

static zip_entry zip_find(const unsigned char *buf, size_t len, const char *name) {
    zip_entry e;
    memset(&e, 0, sizeof e);
    if (len < 22) return e;

    /* 从尾部找 EOCD 签名 0x06054b50 */
    size_t scan_from = len > 66000 ? len - 66000 : 0;
    long eocd = -1;
    for (long i = (long)len - 22; i >= (long)scan_from; i--) {
        if (rd32(buf + i) == 0x06054b50UL) { eocd = i; break; }
    }
    if (eocd < 0) return e;

    unsigned long cd_size = rd32(buf + eocd + 12);
    unsigned long cd_off  = rd32(buf + eocd + 16);
    if (cd_off + cd_size > len) return e;

    size_t namelen = strlen(name);
    unsigned long p = cd_off;
    while (p + 46 <= (unsigned long)len) {
        if (rd32(buf + p) != 0x02014b50UL) break;
        unsigned int method  = rd16(buf + p + 10);
        unsigned long csize  = rd32(buf + p + 20);
        unsigned long usize  = rd32(buf + p + 24);
        unsigned int fnlen   = rd16(buf + p + 28);
        unsigned int extlen  = rd16(buf + p + 30);
        unsigned int cmtlen  = rd16(buf + p + 32);
        unsigned long lho    = rd32(buf + p + 42);

        if (fnlen == namelen && p + 46 + fnlen <= (unsigned long)len &&
            memcmp(buf + p + 46, name, namelen) == 0) {
            if (lho + 30 <= (unsigned long)len) {
                unsigned int lfnlen = rd16(buf + lho + 26);
                unsigned int lext   = rd16(buf + lho + 28);
                e.found    = 1;
                e.method   = (int)method;
                e.csize    = csize;
                e.usize    = usize;
                e.data_off = lho + 30 + lfnlen + lext;
            }
            return e;
        }
        p += 46 + fnlen + extlen + cmtlen;
    }
    return e;
}

/* ============================================================
 * 通用：把 zip entry 解出来（支持 STORE / DEFLATE）
 * 返回 malloc 的缓冲区，调用方 free；长度写进 *out_len
 * ============================================================ */
static unsigned char *zip_extract(const unsigned char *buf, size_t len,
                                 const zip_entry *e, size_t *out_len) {
    *out_len = 0;
    if (!e->found || e->data_off + e->csize > len) return NULL;

    if (e->method == 0) {
        unsigned char *p = malloc((size_t)e->usize + 1);
        if (!p) return NULL;
        memcpy(p, buf + e->data_off, (size_t)e->usize);
        *out_len = (size_t)e->usize;
        return p;
    }

    if (e->method == 8) {
        unsigned char *p = malloc((size_t)e->usize + 1);
        if (!p) return NULL;
        uLongf dlen = (uLongf)e->usize;
        /* 原始 deflate（无 zlib 头），用 inflateInit2 + 负窗口位 */
        z_stream zs;
        memset(&zs, 0, sizeof zs);
        if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) { free(p); return NULL; }
        zs.next_in  = (Bytef *)(buf + e->data_off);
        zs.avail_in = (uInt)e->csize;
        zs.next_out  = p;
        zs.avail_out = (uInt)dlen;
        int rc = inflate(&zs, Z_FINISH);
        inflateEnd(&zs);
        if (rc != Z_STREAM_END && rc != Z_OK) { free(p); return NULL; }
        *out_len = (size_t)zs.total_out;
        p[*out_len] = 0;
        return p;
    }
    return NULL;   /* 其它压缩方式（bzip2/lzma）安卓基本不用 */
}

/* ============================================================
 * 3. StringPool 解析（AXML 与 ARSC 共用）
 * ============================================================ */
/* 上一版 sp_get 需要 chunk 起点，这里重写一版更清晰的实现。
 * 关键：所有偏移一律相对 chunk 起点，绝不混用绝对偏移。 */
typedef struct {
    const unsigned char *chunk;   /* 指向 chunk 起点 */
    size_t chunk_len;             /* chunk 自身长度 */
    size_t avail;                 /* 从 chunk 起点到缓冲区末尾的可用字节 */
    unsigned int count;
    int utf8;
    size_t str_base;              /* 相对 chunk 起点的字符串数据起始 */
} pool2;

static int pool2_open(pool2 *p, const unsigned char *buf, size_t len, size_t at) {
    memset(p, 0, sizeof *p);
    if (at + 28 > len) return -1;
    if (rd16(buf + at) != 0x0001) return -1;
    unsigned int csz = rd32(buf + at + 4);
    if (csz < 28 || at + csz > len) return -1;
    if (at + 28 > at + csz) return -1;

    p->chunk     = buf + at;
    p->chunk_len = csz;
    p->avail     = len - at;
    p->count     = rd32(buf + at + 8);
    unsigned int flags  = rd32(buf + at + 16);
    unsigned int sstart = rd32(buf + at + 20);
    p->utf8     = (flags & 0x100) ? 1 : 0;
    p->str_base = sstart;          /* 相对偏移 */
    if (p->count > 400000) return -1;
    if (28 + (size_t)p->count * 4 > csz) return -1;
    if (sstart >= csz) return -1;
    return 0;
}

static int pool2_get(const pool2 *p, unsigned int idx, char *out, int outsz) {
    out[0] = 0;
    if (!p->chunk || idx >= p->count) return -1;

    const unsigned char *buf = p->chunk;
    size_t lim = p->avail;

    unsigned long o = rd32(buf + 28 + (size_t)idx * 4);
    size_t q = p->str_base + o;        /* 相对偏移 */
    if (q >= lim) return -1;

    if (p->utf8) {
        /* 两个长度：utf16 长度（1~2字节）+ utf8 长度（1~2字节） */
        q += (buf[q] & 0x80) ? 2 : 1;
        if (q >= lim) return -1;
        unsigned int n = buf[q++];
        if (n & 0x80) { if (q >= lim) return -1; n = ((n & 0x7f) << 8) | buf[q]; q++; }
        if (q + n > lim) return -1;
        int c = (int)n < outsz - 1 ? (int)n : outsz - 1;
        memcpy(out, buf + q, (size_t)c);
        out[c] = 0;
        return 0;
    }

    if (q + 2 > lim) return -1;
    unsigned int n = rd16(buf + q); q += 2;
    size_t bytes = (size_t)n * 2;
    if (q + bytes > lim) return -1;

    /* UTF-16LE → UTF-8 */
    int w = 0;
    for (unsigned int i = 0; i < n && w < outsz - 5; i++) {
        unsigned int c = rd16(buf + q + (size_t)i * 2);
        if (c < 0x80) {
            out[w++] = (char)c;
        } else if (c < 0x800) {
            out[w++] = (char)(0xC0 | (c >> 6));
            out[w++] = (char)(0x80 | (c & 0x3F));
        } else if (c >= 0xD800 && c <= 0xDBFF && i + 1 < n) {
            unsigned int c2 = rd16(buf + q + (size_t)(i + 1) * 2);
            unsigned int cp = 0x10000 + ((c - 0xD800) << 10) + (c2 - 0xDC00);
            out[w++] = (char)(0xF0 | (cp >> 18));
            out[w++] = (char)(0x80 | ((cp >> 12) & 0x3F));
            out[w++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[w++] = (char)(0x80 | (cp & 0x3F));
            i++;
        } else {
            out[w++] = (char)(0xE0 | (c >> 12));
            out[w++] = (char)(0x80 | ((c >> 6) & 0x3F));
            out[w++] = (char)(0x80 | (c & 0x3F));
        }
    }
    out[w] = 0;
    return 0;
}

/* ============================================================
 * 4. AXML：取 <application android:label="...">
 * ============================================================ */
/* 返回 1 = 字符串值（已写入 label_out），2 = 资源 ID（写入 *resid） */
static int axml_app_label(const unsigned char *buf, size_t len,
                          char *label_out, int label_sz, unsigned int *resid) {
    if (len < 8 || rd16(buf) != 0x0003) return 0;

    pool2 pool;
    int have_pool = 0;
    size_t p = 8;

    while (p + 8 <= len) {
        unsigned int t   = rd16(buf + p);
        unsigned int hsz = rd16(buf + p + 2);
        unsigned int sz  = rd32(buf + p + 4);
        if (sz < 8 || p + sz > len) break;

        if (t == 0x0001) {
            have_pool = (pool2_open(&pool, buf, len, p) == 0);
        } else if (t == 0x0102 && have_pool) {     /* START_TAG */
            unsigned int name_idx = rd32(buf + p + hsz + 4);
            char tagn[96];
            if (pool2_get(&pool, name_idx, tagn, sizeof tagn) == 0 &&
                strcmp(tagn, "application") == 0) {
                unsigned int acount   = rd16(buf + p + hsz + 12);
                unsigned int astart   = rd16(buf + p + hsz + 8);
                size_t aoff = p + hsz + astart;
                for (unsigned int i = 0; i < acount; i++) {
                    size_t q = aoff + (size_t)i * 20;
                    if (q + 20 > len) break;
                    unsigned int nm_i  = rd32(buf + q + 4);
                    unsigned int dtype = buf[q + 15];
                    unsigned int vdata = rd32(buf + q + 16);
                    char an[96];
                    if (pool2_get(&pool, nm_i, an, sizeof an) != 0) continue;
                    if (strcmp(an, "label") != 0) continue;

                    if (dtype == 0x03) {                 /* 直接字符串 */
                        if (pool2_get(&pool, vdata, label_out, label_sz) == 0 && label_out[0])
                            return 1;
                    } else if (dtype == 0x01) {          /* 资源引用 */
                        *resid = vdata;
                        return 2;
                    }
                }
                return 0;
            }
        }
        p += sz;
    }
    return 0;
}

/* ============================================================
 * 5. ARSC：按 资源ID 取字符串
 * ============================================================ */
static int arsc_find_string(const unsigned char *buf, size_t len, unsigned int resid,
                            char *out, int outsz) {
    if (len < 12 || rd16(buf) != 0x0002) return -1;

    unsigned int want_pkg = (resid >> 24) & 0xFF;
    unsigned int want_typ = (resid >> 16) & 0xFF;
    unsigned int want_ent = resid & 0xFFFF;

    unsigned int total = rd32(buf + 4);
    if (total > len) total = (unsigned int)len;

    pool2 global;
    int have_global = 0;

    size_t p = 12;
    while (p + 8 <= total) {
        unsigned int t   = rd16(buf + p);
        unsigned int hsz = rd16(buf + p + 2);
        unsigned int sz  = rd32(buf + p + 4);
        if (sz < 8 || p + sz > total) break;

        if (t == 0x0001 && !have_global) {
            have_global = (pool2_open(&global, buf, len, p) == 0);
        } else if (t == 0x0200) {                /* PACKAGE */
            unsigned int pid = rd32(buf + p + 8);
            if (pid == want_pkg) {
                /* ResTable_package 头：id(4)+name(256)+typeStrings(4)+lastPublicType(4)
                 *                  +keyStrings(4)+lastPublicKey(4) = 288 */
                if (hsz >= 288 && p + 12 + 256 + 4 <= p + sz) {
                    unsigned int typestr_off = rd32(buf + p + 12 + 256);
                    unsigned int key_off     = rd32(buf + p + 12 + 256 + 8);

                    /* 先确认 type 表里这个名字确实是 string 类型可跳过；
                     * 直接用 typeId 匹配即可 */
                    (void)typestr_off;
                    (void)key_off;

                    size_t r = p + hsz;
                    while (r + 8 <= p + sz) {
                        unsigned int ct = rd16(buf + r);
                        unsigned int ch = rd16(buf + r + 2);
                        unsigned int cs = rd32(buf + r + 4);
                        if (cs < 8 || r + cs > len) break;

                        if (ct == 0x0201) {          /* TYPE */
                            unsigned int tid = buf[r + 8];
                            if (tid == want_typ) {
                                unsigned int ecount = rd32(buf + r + 12);
                                unsigned int eoff   = rd32(buf + r + 16);
                                if (want_ent < ecount && ch + (size_t)ecount * 4 <= cs) {
                                    unsigned long o = rd32(buf + r + ch + (size_t)want_ent * 4);
                                    if (o != 0xFFFFFFFFUL) {
                                        size_t e = r + eoff + o;
                                        if (e + 8 <= len) {
                                            unsigned int esz   = rd16(buf + e);
                                            unsigned int eflag = rd16(buf + e + 2);
                                            if (!(eflag & 0x1) && esz == 8 && e + 16 <= len) {
                                                /* Res_value: size(2) res0(1) dataType(1) data(4) */
                                                unsigned int dt   = buf[e + esz + 3];
                                                unsigned int vdat = rd32(buf + e + esz + 4);
                                                if (dt == 0x03 && have_global) {
                                                    return pool2_get(&global, vdat, out, outsz);
                                                }
                                                return -2;
                                            }
                                        }
                                    }
                                }
                            }
                        }
                        r += cs;
                    }
                }
            }
        }
        p += sz;
    }
    return -1;
}

/* ============================================================
 * 对外接口
 * ============================================================ */

/* 读整个文件到内存（APK 可能几百 MB，这里只读到 arsc/manifest 附近，
 * 实际做法：先 mmap 更省，但静态链接下读全文件最稳。为控内存，
 * 超 512MB 直接放弃） */
static unsigned char *slurp(const char *path, size_t *out_len) {
    *out_len = 0;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size <= 0 || st.st_size > (512L << 20)) {
        close(fd); return NULL;
    }
    size_t n = (size_t)st.st_size;
    unsigned char *b = malloc(n);
    if (!b) { close(fd); return NULL; }
    size_t got = 0;
    while (got < n) {
        ssize_t r = read(fd, b + got, n - got);
        if (r <= 0) break;
        got += (size_t)r;
    }
    close(fd);
    if (got != n) { free(b); return NULL; }
    *out_len = n;
    return b;
}

int apk_label(const char *apk_path, char *out, int outsz) {
    out[0] = 0;
    size_t len = 0;
    unsigned char *buf = slurp(apk_path, &len);
    if (!buf) return -1;

    char label[256] = {0};
    unsigned int resid = 0;
    int kind = 0;

    /* ---- 1) AndroidManifest.xml ---- */
    {
        zip_entry e = zip_find(buf, len, "AndroidManifest.xml");
        size_t mlen = 0;
        unsigned char *m = zip_extract(buf, len, &e, &mlen);
        if (m && mlen > 8) {
            kind = axml_app_label(m, mlen, label, sizeof label, &resid);
        }
        free(m);
    }

    if (kind == 1 && label[0]) {
        snprintf(out, (size_t)outsz, "%s", label);
        free(buf);
        return 0;
    }

    /* ---- 2) resources.arsc ---- */
    if (kind == 2 && resid) {
        zip_entry e = zip_find(buf, len, "resources.arsc");
        size_t alen = 0;
        unsigned char *a = zip_extract(buf, len, &e, &alen);
        if (a && alen > 12) {
            if (arsc_find_string(a, alen, resid, label, sizeof label) == 0 && label[0]) {
                snprintf(out, (size_t)outsz, "%s", label);
                free(a);
                free(buf);
                return 0;
            }
        }
        free(a);
    }

    free(buf);
    return -1;
}