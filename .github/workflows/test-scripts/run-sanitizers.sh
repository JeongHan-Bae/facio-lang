#!/usr/bin/env bash
set -euo pipefail

g++-15 --version
sanitizer_fetch_args=()
if [[ -d /workspace/.deps/jh_toolkit-src &&
      -d /workspace/.deps/nlohmann_json-src &&
      -d /workspace/.deps/cucumber_gherkin-src &&
      -d /tmp/facio-deps/cpm ]]; then
  export CPM_SOURCE_CACHE=/tmp/facio-deps/cpm
  sanitizer_fetch_args+=(
    -DFETCHCONTENT_FULLY_DISCONNECTED=ON
    -DFETCHCONTENT_SOURCE_DIR_JH_TOOLKIT=/workspace/.deps/jh_toolkit-src
    -DFETCHCONTENT_SOURCE_DIR_NLOHMANN_JSON=/workspace/.deps/nlohmann_json-src
    -DFETCHCONTENT_SOURCE_DIR_CUCUMBER_GHERKIN=/workspace/.deps/cucumber_gherkin-src
  )
fi
cmake -S /workspace -B /tmp/build-sanitizers -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_COMPILER=g++-15 \
  -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer" \
  -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined" \
  -DFETCHCONTENT_BASE_DIR=/tmp/facio-deps \
  "${sanitizer_fetch_args[@]}"
cmake --build /tmp/build-sanitizers \
  --target subleq-compiler-tests subleq-runtime-tests --parallel 4
ctest --test-dir /tmp/build-sanitizers --output-on-failure --parallel 4 \
  -R '^(compiler-pipeline|runtime-machine)$'
