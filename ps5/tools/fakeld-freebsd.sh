#!/bin/sh
# Rust needs no linked FreeBSD binaries here (a staticlib for the PS5 title): a dependency's cdylib output is a stub.
out=""; prev=""
for a in "$@"; do [ "$prev" = "-o" ] && out="$a"; prev="$a"; done
[ -n "$out" ] && : > "$out"
exit 0
