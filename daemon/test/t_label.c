#include "xiaoba.h"

static int get_apk(const char *pkg, char *out, int outsz) {
    out[0] = 0;
    char buf[1024];
    if (run_get_output("pm path '%s' 2>/dev/null | head -1", buf, sizeof buf, pkg) != 0) return -1;
    if (strncmp(buf, "package:", 8) != 0) return -1;
    snprintf(out, (size_t)outsz, "%s", buf + 8);
    return out[0] ? 0 : -1;
}

/* 独立测试：测 apk_label 对单个 App 的效果 */
int main(int argc, char **argv) {
    if (argc < 2) { printf("usage: t <pkg>\n"); return 1; }
    char apk[MAXPATH];
    int r = get_apk(argv[1], apk, sizeof apk);
    printf("apk path = %d '%s'\n", r, apk);

    char lbl[256];
    int lr = apk_label(apk, lbl, sizeof lbl);
    printf("apk_label = %d, label = '%s'\n", lr, lbl);
    return 0;
}