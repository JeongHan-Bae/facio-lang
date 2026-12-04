#!/usr/bin/env bash
set -euo pipefail

project_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
variant="${1:-release}"
case "$variant" in
  release)
    build_type=Release
    optimized=ON
    build_dir="$project_root/build-wasm-release-7.0.1"
    asset_dir="$project_root/showcase/public/wasm"
    ;;
  debug)
    build_type=Debug
    optimized=OFF
    build_dir="$project_root/build-wasm-debug-7.0.1"
    ;;
  *)
    echo "usage: build-wasm.sh [release|debug]" >&2
    exit 2
    ;;
esac
emsdk_dir="$project_root/.deps/emsdk"
if [[ ! -f "$emsdk_dir/emsdk_env.sh" ]]; then
  echo "Emscripten SDK is missing from .deps/emsdk" >&2
  exit 1
fi
export EMSDK_QUIET=1
source "$emsdk_dir/emsdk_env.sh"
emcc_version="$(emcc -v 2>&1)"
if [[ "$emcc_version" != *"7.0.1"* ]]; then
  echo "Expected Emscripten 7.0.1 from .deps/emsdk" >&2
  exit 1
fi
export EM_CACHE="$project_root/.deps/emscripten-cache"
mkdir -p "$EM_CACHE"

limit_args=("-DFETCHCONTENT_BASE_DIR=$project_root/.deps/wasm")
for limit in SUBLEQ_MAX_MEMORY_CELLS SUBLEQ_MAX_EXPORT_BINDINGS \
             SUBLEQ_MAX_SOURCE_SITES SUBLEQ_MAX_INSTRUCTION_BUDGET \
             SUBLEQ_MAX_IMPORT_BUFFER_BYTES; do
  if [[ -n "${!limit:-}" ]]; then
    limit_args+=("-D$limit=${!limit}")
  fi
done
emcmake cmake -S "$project_root" -B "$build_dir" -G Ninja \
  -DCMAKE_BUILD_TYPE="$build_type" \
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
  -DSUBLEQ_WASM_RUNNER_RELEASE="$optimized" \
  -DSUBLEQ_WASM_NODE_TEST=ON \
  -DSUBLEQ_BUILD_COMPILER=OFF \
  -DSUBLEQ_BUILD_RUNTIME=ON \
  -DBUILD_TESTING=OFF \
  "${limit_args[@]}"
cmake --build "$build_dir" --target subleq-wasm subleq-wasm-node
if [[ "$variant" == release ]]; then
  mkdir -p "$asset_dir"
  cp "$build_dir/runtime/subleq-vm.js" "$asset_dir/subleq-vm.js"
  cp "$build_dir/runtime/subleq-vm.wasm" "$asset_dir/subleq-vm.wasm"
  mkdir -p "$project_root/showcase/src/runtime/generated"
  cp "$build_dir/runtime/subleq-vm.js" "$project_root/showcase/src/runtime/generated/subleq-vm.js"
fi
