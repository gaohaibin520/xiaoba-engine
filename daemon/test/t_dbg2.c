#include "xiaoba.h"
#include <zlib.h>

static unsigned int d16(const unsigned char *p) { return (unsigned)p[0] | ((unsigned)p[1] << 8); }
static unsigned int d32(const unsigned char *p) {
    return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

typedef struct { int found; int method; unsigned long csize, usize, data_off; } ze;

static ze zfind(const unsigned char *b, size_t len, const char *name) {
    ze e; memset(&e, 0, sizeof e);
    long eocd = -1;
    size_t scan = len > 66000 ? len - 66000 : 0;
    for (long i = (long)len - 22; i >= (long)scan; i--)
        if (d32(b + i) == 0x06054b50UL) { eocd = i; break; }
    if (eocd < 0) return e;
    unsigned long cdo = d32(b + eocd + 16);
    size_t nl = strlen(name);
    unsigned long p = cdo;
    while (p + 46 <= len) {
        if (d32(b + p) != 0x02014b50UL) break;
        unsigned int fnl = d16(b + p + 28), exl = d16(b + p + 30), cml = d16(b + p + 32);
        if (fnl == nl && p + 46 + fnl <= len && !memcmp(b + p + 46, name, nl)) {
            unsigned long lho = d32(b + p + 42);
            unsigned int lfnl = d16(b + lho + 26), lex = d16(b + lho + 28);
            e.found = 1;
            e.method = d16(b + p + 10);
            e.csize = d32(b + p + 20);
            e.usize = d32(b + p + 24);
            e.data_off = lho + 30 + lfnl + lex;
            return e;
        }
        p += 46 + fnl + exl + cml;
    }
    return e;
}

int main(int argc, char **argv) {
    if (argc < 2) return 1;
    int fd = open(argv[1], O_RDONLY);
    if (fd < 0) { printf("open fail\n"); return 1; }
    struct stat st; fstat(fd, &st);
    size_t n = (size_t)st.st_size;
    unsigned char *b = malloc(n);
    size_t got = 0;
    while (got < n) { ssize_t r = read(fd, b + got, n - got); if (r <= 0) break; got += r; }
    close(fd);
    printf("size=%zu\n", n);

    ze e = zfind(b, n, "AndroidManifest.xml");
    printf("manifest found=%d method=%d csize=%lu usize=%lu off=%lu\n",
           e.found, e.method, e.csize, e.usize, e.data_off);
    if (!e.found) { free(b); return 1; }

    unsigned char *m = malloc(e.usize + 16);
    if (e.method == 0) {
        memcpy(m, b + e.data_off, e.usize);
    } else {
        z_stream zs; memset(&zs, 0, sizeof zs);
        if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) { printf("init fail\n"); return 1; }
        zs.next_in = b + e.data_off; zs.avail_in = e.csize;
        zs.next_out = m; zs.avail_out = e.usize;
        int rc = inflate(&zs, Z_FINISH);
        printf("inflate rc=%d total_out=%lu\n", rc, zs.total_out);
        inflateEnd(&zs);
        if (rc != Z_STREAM_END) { free(m); free(b); return 1; }
    }
    printf("manifest head: %02x%02x %02x%02x\n", m[0],m[1],m[2],m[3]);
    size_t ml;
    ml = e.usize;

    /* 遍历 chunk */
    size_t q = 8;
    int npool = 0, ntag = 0;
    while (q + 8 <= ml) {
        unsigned int t = d16(m + q), hsz = d16(m + q + 2), csz = d32(m + q + 4);
        if (csz < 8 || q + csz > ml) { printf("BAD chunk at %zu t=0x%04x sz=%u\n", q, t, csz); break; }
        if (t == 0x0001) {
            npool++;
            unsigned int cnt = d32(m + q + 8), flags = d32(m + q + 16), ss = d32(m + q + 20);
            printf("strpool cnt=%u flags=0x%x sstart=%u at %zu\n", cnt, flags, ss, q);
        } else if (t == 0x0102) {
            ntag++;
            unsigned int ni = d32(m + q + hsz + 4);
            unsigned int ac = d16(m + q + hsz + 12);
            unsigned int as = d16(m + q + hsz + 8);
            printf("START_TAG name_idx=%u attrcount=%u attrstart=%u hsz=%u at %zu\n",
                   ni, ac, as, hsz, q);
        } else if (t == 0x0180) {
            printf("resource map at %zu size=%u\n", q, csz);
        }
        q += csz;
    }
    printf("pools=%d tags=%d\n", npool, ntag);
    free(m); free(b);
    return 0;
}