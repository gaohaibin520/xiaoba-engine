#!/bin/sh
# 编译 xiaoba-daemon —— aarch64 Android 静态二进制
set -e

NDK=${NDK:-/c/Users/gao/WorkBuddy/2026-12-15-16-12-31/toolchain/android-ndk-r27}
TC=$NDK/toolchains/llvm/prebuilt/windows-x86_64/bin
CC=${CC:-$TC/aarch64-linux-android30-clang}

SRC="src/util.c src/env.c src/fp.c src/snap.c src/slot.c src/apklabel.c src/apps.c src/tpl.c src/cmd.c src/http.c src/main.c"
OUT=../module/bin/xiaoba-daemon

CFLAGS="-Os -flto -fPIC -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function"
LDFLAGS="-static -s -Wl,--gc-sections -Wl,-z,now -lz"

mkdir -p ../module/bin

echo "[1/2] compile..."
$CC $CFLAGS $SRC -o "$OUT.tmp" $LDFLAGS

echo "[2/2] strip..."
"$TC/llvm-strip" --strip-all "$OUT.tmp" 2>/dev/null || true
mv "$OUT.tmp" "$OUT"

SIZE=$(stat -c %s "$OUT" 2>/dev/null || wc -c < "$OUT")
echo "done: $OUT  ($SIZE bytes)"
echo "$(wc -c < "$OUT") bytes"