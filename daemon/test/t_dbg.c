#include "xiaoba.h"

/* 调试版：把每一步的中间值都打出来 */
static unsigned int d16(const unsigned char *p) { return (unsigned)p[0] | ((unsigned)p[1] << 8); }
static unsigned int d32(const unsigned char *p) {
    return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

int main(int argc, char **argv) {
    if (argc < 2) { printf("usage: dbg <apkpath>\n"); return 1; }
    const char *path = argv[1];

    int fd = open(path, O_RDONLY);
    if (fd < 0) { printf("open fail %d\n", errno); return 1; }
    struct stat st;
    fstat(fd, &st);
    printf("size = %ld\n", (long)st.st_size);

    size_t n = (size_t)st.st_size;
    unsigned char *buf = malloc(n);
    if (!buf) { printf("oom\n"); return 1; }
    size_t got = 0;
    while (got < n) {
        ssize_t r = read(fd, buf + got, n - got);
        if (r <= 0) break;
        got += (size_t)r;
    }
    close(fd);
    printf("read = %zu\n", got);

    /* EOCD 搜索 */
    long eocd = -1;
    size_t scan = n > 66000 ? n - 66000 : 0;
    for (long i = (long)n - 22; i >= (long)scan; i--) {
        if (d32(buf + i) == 0x06054b50UL) { eocd = i; break; }
    }
    printf("eocd = %ld\n", eocd);
    if (eocd < 0) { free(buf); return 1; }

    unsigned long cds = d32(buf + eocd + 12);
    unsigned long cdo = d32(buf + eocd + 16);
    unsigned long cnt = d16(buf + eocd + 10);
    printf("cd_size=%lu cd_off=%lu entries=%lu\n", cds, cdo, cnt);

    /* 遍历目录，找 AndroidManifest.xml */
    unsigned long p = cdo;
    int found = 0;
    for (unsigned long i = 0; i < cnt && p + 46 <= n; i++) {
        if (d32(buf + p) != 0x02014b50UL) { printf("bad cd sig at %lu: %08x\n", p, d32(buf+p)); break; }
        unsigned int method = d16(buf + p + 10);
        unsigned long cs = d32(buf + p + 20);
        unsigned long us = d32(buf + p + 24);
        unsigned int fnl = d16(buf + p + 28);
        unsigned int exl = d16(buf + p + 30);
        unsigned int cml = d16(buf + p + 32);
        unsigned long lho = d32(buf + p + 42);
        if (fnl < 200 && p + 46 + fnl <= n) {
            char fn[256];
            memcpy(fn, buf + p + 46, fnl); fn[fnl] = 0;
            if (!strcmp(fn, "AndroidManifest.xml") || !strcmp(fn, "resources.arsc")) {
                printf("FOUND %s method=%u csize=%lu usize=%lu lho=%lu\n", fn, method, cs, us, lho);
                if (!strcmp(fn, "AndroidManifest.xml")) {
                    unsigned int lfnl = d16(buf + lho + 26);
                    unsigned int lex  = d16(buf + lho + 28);
                    unsigned long dstart = lho + 30 + lfnl + lex;
                    printf("  data_off=%lu first8=%02x%02x%02x%02x\n", dstart,
                           buf[dstart], buf[dstart+1], buf[dstart+2], buf[dstart+3]);
                            
                    /* 解析 AXML 的 chunk 头 */
                    const unsigned char *m = buf + dstart;
                    size_t ml = cs;
                    size_t q = 8;
                    int pools = 0;
                    while (q + 8 <= ml) {
                        unsigned int t = d16(m + q);
                        unsigned int hsz = d16(m + q + 2);
                        unsigned int csz = d32(m + q + 4);
                        printf("  chunk 0x%04x hsz=%u sz=%u\n", t, hsz, csz);
                        if (csz < 8 || q + csz > ml) break;
                        if (t == 0x0001) pools++;
                        if (t == 0x0102) {
                            unsigned int ni = d32(m + q + hsz + 4);
                            printf("   START_TAG name_idx=%u\n", ni);
                        }
                        q += csz;
                    }
                    printf("  pools=%d\n", pools);
                    found = 1;
                }
            }
        }
        p += 46 + fnl + exl + cml;
    }
    if (!found) printf("manifest not found\n");
    free(buf);
    return 0;
}