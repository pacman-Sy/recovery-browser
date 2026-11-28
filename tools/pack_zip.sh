#!/bin/sh
# pack_zip.sh — assemble the flashable zip.
# usage: tools/pack_zip.sh [abi...]   (default: host arch, or both if present)
set -e
cd "$(dirname "$0")/.."

ROOT=$(pwd)
STAGE="$ROOT/build/zip-stage"
OUT="$ROOT/build/rbrowse-recovery.zip"

rm -rf "$STAGE"
mkdir -p "$STAGE/META-INF/com/google/android"
cp zip/META-INF/com/google/android/update-binary "$STAGE/META-INF/com/google/android/"
cp zip/META-INF/com/google/android/updater-script "$STAGE/META-INF/com/google/android/"
chmod 755 "$STAGE/META-INF/com/google/android/update-binary"

mkdir -p "$STAGE/assets/rbrowse"
cp assets/Roboto-Regular.ttf assets/cacert.pem "$STAGE/assets/rbrowse/"

ABIS="$*"
if [ -z "$ABIS" ]; then
    ABIS=""
    [ -f build/arm64-v8a/rbrowse ] && ABIS="$ABIS arm64-v8a"
    [ -f build/armeabi-v7a/rbrowse ] && ABIS="$ABIS armeabi-v7a"
    [ -z "$ABIS" ] && ABIS="arm64-v8a"
fi

for abi in $ABIS; do
    bin="build/$abi/rbrowse"
    [ -f "$bin" ] || { echo "missing $bin"; exit 1; }
    mkdir -p "$STAGE/assets/rbrowse/$abi"
    cp "$bin" "$STAGE/assets/rbrowse/$abi/rbrowse"
    chmod 755 "$STAGE/assets/rbrowse/$abi/rbrowse"
done

mkdir -p "$ROOT/build"
rm -f "$OUT"
( cd "$STAGE" && zip -r -9 -q "$OUT" . )
echo "packed: $OUT"
unzip -l "$OUT" | tail -5
