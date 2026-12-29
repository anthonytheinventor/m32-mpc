#!/bin/sh
# Test the helper and its launcher on a PC (Linux or WSL with gcc and libasound2-dev). No MPC or keyboard needed.
set -e
cd "$(dirname "$0")"
out="$(mktemp -d)"
trap 'rm -r "$out"' EXIT

# The launcher starts the program beside it, with MPC's environment but without the add-ins' libraries.
# CC and RUN test a build for an MPC: CC=arm-linux-gnueabihf-gcc RUN="qemu-arm -L /usr/arm-linux-gnueabihf"
cc="${CC:-gcc}"
"$cc" -Wall -Wextra -shared -fPIC -o "$out/launch.so" m32launch.c
printf 'int unused;\n' | "$cc" -shared -fPIC -o "$out/addin.so" -x c -
printf '#include <dlfcn.h>\nint main(int c, char **v) { return c != 2 || !dlopen(v[1], RTLD_NOW); }\n' |
    "$cc" -o "$out/load" -x c -
printf '#!/bin/sh\nenv > "$(dirname "$0")/env.txt"\necho "$@" > "$(dirname "$0")/args.txt"\n' > "$out/m32helper"
cp "$out/m32helper" "$out/m32helper64"
if [ -n "$RUN" ]; then
    $RUN -E M32_TEST=kept -E LD_PRELOAD="$out/addin.so" "$out/load" "$out/launch.so"
else
    M32_TEST=kept LD_PRELOAD="$out/addin.so" "$out/load" "$out/launch.so"
fi
grep -qx -e --detach "$out/args.txt"
grep -qx M32_TEST=kept "$out/env.txt"
if grep LD_PRELOAD "$out/env.txt"; then echo "FAIL: the helper gets LD_PRELOAD"; exit 1; fi
echo "launcher: ok"
[ -z "$CC" ] || exit 0

gcc -O1 -Wall -Wextra -Wno-unused-function -fsanitize=address,undefined -o "$out/test" test_helper.c -lasound
"$out/test" "$@" 2>/dev/null
[ $# -eq 0 ] || exit 0

# The USB access, with a simulated keyboard on Linux's virtual USB port. Needs root for that port.
if [ "$(id -u)" = 0 ] && modprobe vhci_hcd 2>/dev/null && modprobe usbhid 2>/dev/null; then
    gcc -O1 -Wall -Wextra -fsanitize=address,undefined -o "$out/usb" test_usb.c
    python3 -I test_usb.py "$out/usb"
else
    echo "USB test skipped: it needs root and the vhci_hcd and usbhid kernel modules"
fi
