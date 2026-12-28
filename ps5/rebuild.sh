#!/bin/sh
# Rebuild the PC-made PS5 title after a runtime change: rebase the runtime, compile what changed, link, sign.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
eval "$(python3 "$HERE/paths.py" --sh)"
python3 "$HERE/rebase_runtime.py" "$HERE/../runtime" "$PS5_WORK/rt-src"
PS5_RT=$PS5_WORK/rt-src PS5_GEN=$PS5_GAME/gen:$PS5_GAME/ps5gen PS5_OBJ=$PS5_WORK/rt2 python3 "$HERE/build_runtime.py" | tail -1
cat "$PS5_WORK/rt2/errors.txt" 2>/dev/null | head -20
python3 "$HERE/link_game.py" > "$PS5_WORK/link.log" 2>&1 || { tail -c 2000 "$PS5_WORK/link.log"; exit 1; }
tail -1 "$PS5_WORK/link.log"
