#!/usr/bin/env bash
set -euo pipefail

project_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
public_dir="$project_root/showcase/public"
shipping_dir="$(mktemp -d "$project_root/showcase/.shipping.XXXXXX")"
trap 'rm -rf -- "$shipping_dir"' EXIT

mkdir -p "$shipping_dir/wasm"
cp "$public_dir/favicon.svg" "$shipping_dir/favicon.svg"
cp "$public_dir/breakout.subleq.json" "$shipping_dir/breakout.subleq.json"
cp "$public_dir/wasm/subleq-vm.js" "$shipping_dir/wasm/subleq-vm.js"
cp "$public_dir/wasm/subleq-vm.wasm" "$shipping_dir/wasm/subleq-vm.wasm"

export SHOWCASE_PUBLIC_DIR="$shipping_dir"
npm --prefix "$project_root/showcase" run build:site

dist_dir="$project_root/showcase/dist"
while IFS= read -r -d '' path; do
  relative="${path#"$dist_dir/"}"
  case "$relative" in
    index.html|favicon.svg|breakout.subleq.json|\
    wasm/subleq-vm.js|wasm/subleq-vm.wasm|assets/*.js|assets/*.css) ;;
    *) echo "Unexpected shipping file: $relative" >&2; exit 1 ;;
  esac
done < <(find "$dist_dir" -type f -print0)
