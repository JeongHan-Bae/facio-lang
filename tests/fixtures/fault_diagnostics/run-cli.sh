#!/usr/bin/env bash
# Test and verification fixture: compile real FacIO fault sources and compare
# source-derived fault intervals under both GNU89 optimization levels.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
HERE="$(cd "$(dirname "$0")" && pwd)"
COMPILER="${1:?pass the facioc executable}"
WORK="$(mktemp -d)"
trap 'rm -rf -- "$WORK"' EXIT
for name in source_call_trace fault_after_resume; do
    source="$ROOT/tests/fixtures/$name.facio"
    "$COMPILER" --target gnu89 "$source" -o "$WORK/generated.c"
    for level in 0 3; do
        "${CC:-gcc}" -std=gnu89 -pedantic-errors -Wall -Wextra -Werror \
            -O"$level" -DUNIT="\"$WORK/generated.c\"" \
            "$HERE/fault.c" -o "$WORK/fault"
        "$WORK/fault" > "$WORK/trace.log"
        python3 "$HERE/trace.py" "$source" "$WORK/trace.log" gnu89
    done
done
