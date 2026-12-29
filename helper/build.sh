#!/bin/bash
# Build m32helper and libm32launch.so for both MPC generations, in WSL or Ubuntu:
#   Gen 1 (32-bit ARMv7 hard-float): out/m32helper, out/libm32launch.so
#   Gen 2 (64-bit ARMv8):            out/m32helper64, out/libm32launch64.so
# Uses Ubuntu's arm-linux-gnueabihf-gcc and aarch64-linux-gnu-gcc with the host's ALSA headers, and
# links against each MPC's own libasound, copied from /usr/lib/libasound.so.2 on that MPC.
#   usage: build.sh GEN1_LIBDIR GEN2_LIBDIR
# Each argument is a folder holding that generation's libasound.so.2; pass - to skip one.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=$HERE/out
INC=$(mktemp -d)
trap 'rm -rf "$INC"' EXIT
cp -r /usr/include/alsa "$INC/alsa"
mkdir -p "$OUT"

# build PREFIX LIBDIR SUFFIX CFLAGS...
build() {
    local cc=$1 libdir=$2 suffix=$3
    shift 3
    local cflags="-O2 -Wall -Wextra $* -isystem $INC"
    libdir=$(cd "$libdir" && pwd)
    $cc-gcc $cflags -o "$OUT/m32helper$suffix" "$HERE/m32helper.c" \
        "$libdir/libasound.so.2" -Wl,-rpath-link,"$libdir" -Wl,--allow-shlib-undefined
    $cc-gcc $cflags -shared -fPIC -o "$OUT/libm32launch$suffix.so" "$HERE/m32launch.c"
    $cc-strip "$OUT/m32helper$suffix" "$OUT/libm32launch$suffix.so"
    for f in "$OUT/m32helper$suffix" "$OUT/libm32launch$suffix.so"; do
        file "$f"
        $cc-readelf -d "$f" | grep NEEDED
        local glibc=$($cc-objdump -T "$f" | grep -oE 'GLIBC_[0-9.]+' | sort -Vu | tail -1)
        echo "$glibc"
        if [ "$(printf '%s\n' "$glibc" GLIBC_2.36 | sort -V | tail -1)" != GLIBC_2.36 ]; then
            echo "$f needs $glibc, and Open MPC's catalog takes 2.36 at most" >&2
            exit 1
        fi
    done
}

GEN1=${1:?usage: build.sh GEN1_LIBDIR GEN2_LIBDIR (- skips one)}
GEN2=${2:?usage: build.sh GEN1_LIBDIR GEN2_LIBDIR (- skips one)}
[ "$GEN1" = - ] || build arm-linux-gnueabihf "$GEN1" "" -march=armv7-a -mfpu=neon-vfpv4 -mfloat-abi=hard
[ "$GEN2" = - ] || build aarch64-linux-gnu "$GEN2" 64 -march=armv8-a
