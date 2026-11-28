#!/bin/sh
# build.sh — fetch deps (once), build static binaries, pack the recovery zip.
#
#   ./build.sh                 # host build + zip (for testing)
#   ./build.sh --abi arm64-v8a # cross build (needs aarch64-linux-musl-gcc)
#   CROSS=aarch64-linux-musl- ./build.sh --abi arm64-v8a
#
# Env:
#   CROSS   toolchain prefix, e.g. aarch64-linux-musl-
#   ABI     arm64-v8a | armeabi-v7a
set -e
cd "$(dirname "$0")"
ROOT=$(pwd)
TP="$ROOT/third_party"
ABI=""
CROSS="${CROSS:-}"

while [ $# -gt 0 ]; do
    case "$1" in
        --abi) ABI="$2"; shift 2 ;;
        --clean) rm -rf build; shift ;;
        *) echo "unknown arg: $1"; exit 1 ;;
    esac
done

fetch() {
    [ -f "$TP/$1" ] && return 0
    echo "fetch $1"
    curl -fsSL -o "$TP/$1" "$2"
}

mkdir -p "$TP"
fetch stb_truetype.h https://raw.githubusercontent.com/nothings/stb/master/stb_truetype.h
fetch stb_image.h    https://raw.githubusercontent.com/nothings/stb/master/stb_image.h
fetch cacert.pem     https://curl.se/ca/cacert.pem

if [ ! -d "$TP/quickjs" ]; then
    echo "fetch quickjs-ng"
    curl -fsSL -o "$TP/qjs.tar.gz" https://github.com/quickjs-ng/quickjs/archive/refs/tags/v0.10.1.tar.gz
    tar xzf "$TP/qjs.tar.gz" -C "$TP"
    mv "$TP/quickjs-0.10.1" "$TP/quickjs"
fi

if [ ! -d "$TP/mbedtls-3.6.2" ]; then
    echo "fetch mbedtls"
    curl -fsSL -o "$TP/mbedtls.tar.bz2" \
        https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.2/mbedtls-3.6.2.tar.bz2
    tar xjf "$TP/mbedtls.tar.bz2" -C "$TP"
fi

CC="${CROSS}gcc"
AR="${CROSS}ar"

if [ -n "$ABI" ]; then
    case "$ABI" in
        arm64-v8a)   TARGET=aarch64-linux-musl ;;
        armeabi-v7a) TARGET=arm-linux-musleabihf ;;
        *) echo "bad abi $ABI"; exit 1 ;;
    esac
    CC="${CROSS}gcc"
    [ -x "$(command -v "$CC" 2>/dev/null || echo /nonexistent)" ] || {
        echo "missing cross compiler: $CC"
        echo "install musl.cc toolchain or set CROSS=aarch64-linux-gnu-"
        exit 1
    }
    OUT="$ROOT/build/$ABI"
    CFLAGS="-O2 -static -fno-pie -no-pie"
else
    OUT="$ROOT/build/host"
    CFLAGS="-O2"
fi
mkdir -p "$OUT"

# mbedtls static libs (config defaults; TLS 1.2 + 1.3)
if [ ! -f "$TP/mbedtls-3.6.2/library/libmbedtls.a" ] || [ -n "$ABI" ]; then
    echo "build mbedtls"
    make -C "$TP/mbedtls-3.6.2" clean >/dev/null 2>&1 || true
    make -C "$TP/mbedtls-3.6.2" -j"$(nproc)" lib CC="$CC" AR="$AR"
fi

echo "build quickjs"
QOBJ="$OUT/qjs"
mkdir -p "$QOBJ"
for f in quickjs libregexp libunicode cutils xsum; do
    "$CC" $CFLAGS -D_GNU_SOURCE -I"$TP/quickjs" -c "$TP/quickjs/$f.c" -o "$QOBJ/$f.o"
done

echo "build rbrowse"
SRC="src/util.c src/fb.c src/font.c src/input.c src/url.c src/net.c src/tls.c \
     src/http.c src/html.c src/css.c src/layout.c src/render.c src/image.c \
     src/js.c src/ui.c src/main.c"
"$CC" $CFLAGS -D_GNU_SOURCE -DRB_VERSION='"1.0.0"' \
    -Isrc -I"$TP" -I"$TP/quickjs" -I"$TP/mbedtls-3.6.2/include" \
    $SRC "$QOBJ"/quickjs.o "$QOBJ"/libregexp.o "$QOBJ"/libunicode.o "$QOBJ"/cutils.o "$QOBJ"/xsum.o \
    "$TP/mbedtls-3.6.2/library/libmbedtls.a" \
    "$TP/mbedtls-3.6.2/library/libmbedx509.a" \
    "$TP/mbedtls-3.6.2/library/libmbedcrypto.a" \
    -lm -lpthread -latomic -o "$OUT/rbrowse"

echo "built: $OUT/rbrowse"
file "$OUT/rbrowse"

if [ -n "$ABI" ]; then
    cp assets/Roboto-Regular.ttf assets/cacert.pem "$OUT/" 2>/dev/null || true
    sh tools/pack_zip.sh "$ABI"
fi
