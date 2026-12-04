#!/usr/bin/env bash
set -euo pipefail

g++-15 --version
cmake -S /workspace -B /tmp/build-sanitizers -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_COMPILER=g++-15 \
  -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer" \
  -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined" \
  -DFETCHCONTENT_BASE_DIR=/tmp/facio-deps
cmake --build /tmp/build-sanitizers \
  --target subleq-compiler-tests subleq-runtime-tests --parallel 4
ctest --test-dir /tmp/build-sanitizers --output-on-failure --parallel 4 \
  -R '^(compiler-pipeline|runtime-machine)$'
