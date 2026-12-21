#!/bin/bash
# Build m32helper and libm32launch.so for the 32-bit MPCs (ARMv7 hard-float, glibc 2.39), in WSL.
# Uses Ubuntu's arm-linux-gnueabihf-gcc and the host's ALSA headers, and links against the MPC's
# own libasound, copied from /usr/lib/libasound.so.2 on the MPC.
#   usage: build.sh <folder holding the MPC's libasound.so.2>
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
LIBDIR=$(cd "${1:?usage: build.sh LIBDIR, the folder holding libasound.so.2 copied from the MPC}" && pwd)
OUT=$HERE/out
INC=$(mktemp -d)
trap 'rm -rf "$INC"' EXIT
cp -r /usr/include/alsa "$INC/alsa"
mkdir -p "$OUT"
CFLAGS="-O2 -Wall -Wextra -march=armv7-a -mfpu=neon-vfpv4 -mfloat-abi=hard -isystem $INC"

arm-linux-gnueabihf-gcc $CFLAGS -o "$OUT/m32helper" "$HERE/m32helper.c" \
    "$LIBDIR/libasound.so.2" -Wl,-rpath-link,"$LIBDIR" -Wl,--allow-shlib-undefined
arm-linux-gnueabihf-gcc $CFLAGS -shared -fPIC -o "$OUT/libm32launch.so" "$HERE/m32launch.c"
arm-linux-gnueabihf-strip "$OUT/m32helper" "$OUT/libm32launch.so"

for f in "$OUT/m32helper" "$OUT/libm32launch.so"; do
    file "$f"
    arm-linux-gnueabihf-readelf -d "$f" | grep NEEDED
    arm-linux-gnueabihf-objdump -T "$f" | grep -oE 'GLIBC_[0-9.]+' | sort -Vu | tail -1
done
