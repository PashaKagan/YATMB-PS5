#!/bin/sh
set -e
cd /home/claude/build
PS5_RT=/home/claude/build/rt-src PS5_GEN=/home/claude/game/gen:/home/claude/game/ps5gen PS5_OBJ=/home/claude/build/rt2 python3 /home/claude/yatmb/ps5/build_runtime.py | tail -1
cat rt2/errors.txt 2>/dev/null | head -20
PS5_GEN_OBJ=/home/claude/build/gen-obj-loki python3 /home/claude/yatmb/ps5/link_game.py > link.log 2>&1 || { tail -c 2000 link.log; exit 1; }
tail -1 link.log
/home/claude/yatmb/ps5/ship.sh | tail -1
