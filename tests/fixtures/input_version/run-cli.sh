#!/usr/bin/env bash
# Test and verification fixture: exercise input-version latching through GNU89
# artifacts emitted by the official FacIO CLI.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
COMPILER="${1:-facioc}"
D="$(mktemp -d)"
trap 'rm -rf -- "$D"' EXIT
for num in 0 1 2; do
 "$COMPILER" --target gnu89 "$HERE/probe$num.facio" -o "$D/probe$num.c"
done
for level in 0 3; do
 echo "-O$level"
 for kind in 0 1 2 3; do
   num="$kind"
   if [ "$kind" -eq 3 ]; then num=2; fi
   unit="$D/probe$num.c"
   "${CC:-gcc}" -std=gnu89 -pedantic-errors -Wall -Wextra -Werror -O"$level" -DUNIT="\"$unit\"" -DMODE="$kind" "$unit" "$HERE/check.c" -o "$D/check"
   "$D/check"
 done
done
