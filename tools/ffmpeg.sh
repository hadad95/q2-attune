#!/bin/sh
# FFmpeg 4.2's headers for the device build: tools/ffmpeg.sh [DIR], DIR by default
# ~/.cache/q2/ffmpeg-4.2. The Q2 has FFmpeg 4.2's shared libraries (libavcodec 58.54.100, in Q2 Pod's
# rootfs, which tools/sysroot.sh copies) and Attune links those; this gives it the matching headers
# in DIR/include-q2, with avconfig.h as a little-endian MIPS has it. Only configure runs: nothing
# is compiled. Adapted from q2-videos' tools/ffmpeg.sh (GPL-3.0). Does nothing once they are there.
# Needs curl, cc and make.
set -eu
VER=4.2.11
SHA256=d53f0ec8ebb8b03a9ca1efcb93f38ba3f1137b3dcc4ad3239809d511553c97f8
OUT=${1:-$HOME/.cache/q2/ffmpeg-4.2}
[ -f "$OUT/include-q2/libavutil/avconfig.h" ] && exit 0

tar=$OUT/dl/ffmpeg-$VER.tar.xz
mkdir -p "$OUT/dl"
if [ ! -f "$tar" ]; then
    curl -fL -o "$tar.part" "https://ffmpeg.org/releases/ffmpeg-$VER.tar.xz"
    mv "$tar.part" "$tar"
fi
echo "$SHA256  $tar" | sha256sum -c - >/dev/null || { echo "$tar: not the pinned release" >&2; exit 1; }

rm -rf "$OUT/src" "$OUT/build" "$OUT/include-q2"
mkdir -p "$OUT/src" "$OUT/build"
tar -xJf "$tar" -C "$OUT/src"
src=$OUT/src/ffmpeg-$VER
grep -q 'LIBAVCODEC_VERSION_MINOR *54$' "$src/libavcodec/version.h" ||
    { echo "$src: not libavcodec 58.54" >&2; exit 1; }

(cd "$OUT/build" && "$src/configure" --prefix="$OUT/headers" --disable-autodetect --disable-x86asm \
    --disable-doc --disable-programs && make install-headers) >"$OUT/build.log" 2>&1 ||
    { tail -n 30 "$OUT/build.log" >&2; echo "FFmpeg $VER headers failed: $OUT/build.log" >&2; exit 1; }

mv "$OUT/headers/include" "$OUT/include-q2"
rm -rf "$OUT/build" "$OUT/src" "$OUT/headers"
sed -i -e 's/^#define AV_HAVE_BIGENDIAN .*/#define AV_HAVE_BIGENDIAN 0/' \
    -e 's/^#define AV_HAVE_FAST_UNALIGNED .*/#define AV_HAVE_FAST_UNALIGNED 0/' \
    "$OUT/include-q2/libavutil/avconfig.h"
echo "FFmpeg $VER headers in $OUT/include-q2"
