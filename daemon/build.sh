#!/bin/sh
# 编译 xiaoba-daemon —— aarch64 Android 静态二进制
set -e

# 源文件路径和 OUT 都是相对 daemon/ 的。从仓库根跑
# `sh daemon/build.sh` 会找不到 src/*.c，所以先切进来。
# 必须在读 NDK 默认值之前切，否则相对路径也一样错。
cd "$(dirname "$0")"

# NDK 宿主平台目录：Windows 本地是 windows-x86_64，
# CI（ubuntu-latest）是 linux-x86_64，macOS 是 darwin-x86_64。
# 写死一个会让另一边的 $CC 指向不存在的路径，
# 而且 set -e 下 $CC 找不到时 sh 报 "not found" 但不一定非零退出，
# 会一路跑到「无警告」误判通过。这里按实际存在的目录探测。
pick_host() {
    for h in linux-x86_64 darwin-x86_64 windows-x86_64; do
        if [ -d "$NDK/toolchains/llvm/prebuilt/$h/bin" ]; then
            echo "$h"
            return 0
        fi
    done
    return 1
}

NDK=${NDK:-/c/Users/gao/WorkBuddy/2026-12-15-16-12-31/toolchain/android-ndk-r27}
HOST=${HOST:-$(pick_host || true)}
if [ -z "$HOST" ]; then
    echo "错误：$NDK/toolchains/llvm/prebuilt/ 下没有可用的宿主目录" >&2
    ls "$NDK/toolchains/llvm/prebuilt/" 2>/dev/null >&2 || true
    echo "请设 NDK=/path/to/android-ndk-r27 或 HOST=linux-x86_64" >&2
    exit 1
fi
TC=$NDK/toolchains/llvm/prebuilt/$HOST/bin
CC=${CC:-$TC/aarch64-linux-android30-clang}

# 编译器必须真的存在，否则后面全是假阳性
if [ ! -x "$CC" ]; then
    echo "错误：找不到可执行编译器 $CC" >&2
    exit 1
fi

SRC="src/util.c src/env.c src/fp.c src/snap.c src/slot.c src/apklabel.c src/apps.c src/tpl.c src/cmd.c src/http.c src/main.c"
OUT=../module/bin/xiaoba-daemon

CFLAGS="-Os -flto -fPIC -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function"
LDFLAGS="-static -s -Wl,--gc-sections -Wl,-z,now -lz"

mkdir -p ../module/bin

echo "宿主 $HOST / $CC"
echo "[1/2] compile..."
$CC $CFLAGS $SRC -o "$OUT.tmp" $LDFLAGS

echo "[2/2] strip..."
"$TC/llvm-strip" --strip-all "$OUT.tmp" 2>/dev/null || true
mv "$OUT.tmp" "$OUT"

SIZE=$(stat -c %s "$OUT" 2>/dev/null || wc -c < "$OUT")
echo "done: $OUT  ($SIZE bytes)"