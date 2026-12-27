#!/bin/sh
# The Q2 sysroot the Makefile builds against: the Q2's own runtime libraries from Q2 Pod 2.0.0's
# rootfs (with FFmpeg 4.2's, for Voice), and Debian buster's headers for them (glibc 2.28, Linux,
# ALSA); and in rootfs/ the rootfs's libraries and ALSA config whole, to run a build under
# qemu-mipsel. Attune now uses glibc alone. Every download is pinned by its sha256. Adapted from
# lampsonlnguyen/q2-ambient's tools/sysroot.sh (GPL-3.0).
# Needs curl, tar, dpkg-deb and unsquashfs. Usage: tools/sysroot.sh [dir], default ~/.cache/q2/sysroot.
set -eu
out=${1:-"$HOME/.cache/q2/sysroot"}
mkdir -p "$out/lib" "$out/usr/include"
out=$(cd "$out" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

curl -fL --retry 3 --connect-timeout 20 https://github.com/DiamondBond/q2-pod/releases/download/2.0.0/update.tar -o "$tmp/update.tar"
echo "17d482cbc4487ebc3035c5a47b2ff86fcd9e4a9562ce56b288dd617d8ddbe502  $tmp/update.tar" | sha256sum -c -
tar -xOf "$tmp/update.tar" recovery-update/rootfs.squashfs > "$tmp/rootfs.squashfs"

while read -r checksum relative; do
    curl -fsSL --retry 3 "https://archive.debian.org/debian/pool/main/$relative" -o "$tmp/p.deb"
    printf '%s  %s\n' "$checksum" "$tmp/p.deb" | sha256sum -c -
    dpkg-deb --fsys-tarfile "$tmp/p.deb" | tar -xf - -C "$out" ./usr/include
done <<'PACKAGES'
e28bac8637e98d78045f0fd05613ed2ab298fb1aa6387633b6d609119774d590 g/glibc/libc6-dev_2.28-10+deb10u1_mipsel.deb
5f6ca1c34bb326b38fa44838b1ed051c33a2591bf7bfa26276e54fc85c00427c l/linux/linux-libc-dev_4.19.249-2_mipsel.deb
729cf99def60974b1c893c21dbf242fded3b8c34547e547458c33fd48a41e3e7 a/alsa-lib/libasound2-dev_1.1.8-1_mipsel.deb
PACKAGES
# The Q2's glibc is NaN-2008 hard-float; Debian's headers name that ABI's stubs differently.
cp "$out/usr/include/mipsel-linux-gnu/gnu/stubs-o32_hard.h" "$out/usr/include/mipsel-linux-gnu/gnu/stubs-o32_hard_2008.h"

unsquashfs -q -n -d "$tmp/root" "$tmp/rootfs.squashfs" lib usr/lib usr/share/alsa >/dev/null
for lib in ld-linux-mipsn8.so.1 libc.so.6 libpthread.so.0 libasound.so.2 libgcc_s.so.1 libm.so.6 \
    libavformat.so.58 libavcodec.so.58 libavutil.so.56 libswresample.so.3; do
    if [ -f "$tmp/root/lib/$lib" ]; then
        cp -L "$tmp/root/lib/$lib" "$out/lib/$lib"
    elif [ -f "$tmp/root/usr/lib/$lib" ]; then
        cp -L "$tmp/root/usr/lib/$lib" "$out/lib/$lib"
    else
        echo "Missing Q2 runtime library: $lib" >&2
        exit 1
    fi
done
test -f "$out/usr/include/alsa/asoundlib.h"
# The rootfs's libraries and ALSA's config as they are, for make check-q2 under qemu-mipsel
rm -rf "$out/rootfs"
mv "$tmp/root" "$out/rootfs"
echo "Q2 sysroot ready in $out"
