#!/bin/sh
# The C compiler cargo uses for FreeBSD targets (ps5/build_recomp_ps5.py): zig cc from the Pit Stop kit, Zen 2.
for a in "$@"; do shift; case "$a" in --target=*) ;; *) set -- "$@" "$a";; esac; done
exec "$PS5_KIT/zig/zig" cc -target x86_64-freebsd -mcpu=znver2 "$@"
