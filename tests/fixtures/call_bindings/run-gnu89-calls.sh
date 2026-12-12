#!/usr/bin/env bash
# Test and verification fixture: compile final public bindings with the
# official FacIO CLI and replay generated GNU89 at O0 and O3.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
COMPILER="${1:?pass the facioc executable}"
WORK="$(mktemp -d)"
trap 'rm -rf -- "$WORK"' EXIT
for name in ordered-into unsafe-into array-into disjoint-call overlap-call pass-through nested-source; do
    "$COMPILER" --target gnu89 "$HERE/$name.facio" -o "$WORK/generated.c"
    for level in 0 3; do
        "${CC:-gcc}" -std=gnu89 -pedantic-errors -Wall -Wextra -Werror \
            -O"$level" -DUNIT="\"$WORK/generated.c\"" \
            "$WORK/generated.c" "$HERE/gnu89_call_host.c" -o "$WORK/runner"
        "$WORK/runner"
    done
done
