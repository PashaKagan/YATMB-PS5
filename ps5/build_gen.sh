#!/bin/bash
# Compile the lifted game C for the PS5 (as Pit Stop's player builder: zig cc x86_64-freebsd, -O1).
eval "$(python3 "$(dirname "$0")/paths.py" --sh)"
K=$PS5_KIT
GEN=${1:-$PS5_GAME/gen}; OUT=${2:-$PS5_WORK/gen-obj}; RT=${3:-$PS5_WORK/rt-src}
mkdir -p "$OUT"
find "$GEN" -name '*.c' | sort | xargs -P ${JOBS:-2} -I{} bash -c '
  src={}; rel=${src#'"$GEN"'/}; obj='"$OUT"'/${rel//\//_}.o
  [ -f "$obj" ] && [ "$obj" -nt "$src" ] && exit 0
  '"$K"'/zig/zig cc -target x86_64-freebsd -mcpu=znver2 -std=gnu11 -fPIC -fno-strict-aliasing -ffunction-sections -fdata-sections \
    -w -fvisibility=hidden -O1 -g0 -fomit-frame-pointer -I'"$RT"' -I'"$GEN"' -c "$src" -o "$obj.tmp" && mv "$obj.tmp" "$obj" || echo "FAIL $src"'
echo done
