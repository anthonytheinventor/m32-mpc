#!/bin/sh
# Test the helper on a PC (Linux or WSL with gcc and libasound2-dev). No MPC or keyboard needed.
set -e
cd "$(dirname "$0")"
out="$(mktemp)"
gcc -O1 -Wall -Wextra -Wno-unused-function -fsanitize=address,undefined -o "$out" test_helper.c -lasound
code=0; "$out" "$@" 2>/dev/null || code=$?
rm -f "$out"
exit $code
