#!/usr/bin/env bash
set -euo pipefail

g++-15 --version
gcc-15 --version
gcc --version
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
  -DCMAKE_C_COMPILER=gcc-15 \
  -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer" \
  -DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer" \
  -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined" \
  -DFETCHCONTENT_BASE_DIR=/tmp/facio-deps \
  "${sanitizer_fetch_args[@]}"
cmake --build /tmp/build-sanitizers \
  --target subleq-compiler-tests subleq-runtime-tests \
           facioc facio-mid-constant-facts-composed facio-mid-dead-effects-composed \
           facio-mid-call-bindings-composed facio-mid-source-version-bindings-composed \
           facio-subleq-divisor-proofs-composed facio-target-source-acceptance-composed \
           facio-native-call-bindings facio-native-input-version-schedules \
           facio-native-fault-call-stack facio-native-value-version-replay \
           facio-gnu89-divisor-guard-composed \
           facio-mid-projection-composed facio-mid-runtime-facts-unit \
           facio-mid-dead-stores-composed facio-mid-reachability-unit \
           facio-mid-transparent-scopes-composed \
           facio-mid-optimization-differential \
           facio-mid-assignment-plan-unit facio-mid-constant-paths-composed \
           facio-mid-borrow-contract-composed facio-op-borrow-composed \
           facio-subleq-borrow-layout-composed facio-gnu89-frame-layout-unit \
           facio-mid-contract-native \
           facio-control-exit-composed facio-scope-mid-subleq \
           facio-gnu89-fault-path-host \
           facio-mid-contract-relay-host \
           facio-mid-contract-twice-host \
           facio-mid-contract-resume-host \
           facio-mid-contract-pairs-host \
           facio-mid-contract-private-host \
           facio-mid-contract-inferred-host \
           facio-mid-contract-wait-host \
           facio-gnu89-anon-const-index-o0-host \
           facio-gnu89-anon-const-index-o3-host \
           facio-gnu89-local-const-index-o0-host \
           facio-gnu89-local-const-index-o3-host \
           facio-gnu89-local-const-scalar-o0-host \
           facio-gnu89-local-const-scalar-o3-host \
           facio-gnu89-input-atomicity-o0-host \
           facio-gnu89-input-atomicity-o3-host \
           facio-gnu89-input-events-o0-host \
           facio-gnu89-input-events-o3-host \
           facio-gnu89-input-wait-o0-host \
           facio-gnu89-input-wait-o3-host --parallel 4
ctest --test-dir /tmp/build-sanitizers --output-on-failure --parallel 4 \
  -R '^(compiler-pipeline|runtime-machine|control-exit-composed|scope-mid-subleq|gnu89-fault-path-host|mid-constant-facts-composed|mid-dead-effects-composed|mid-call-bindings-composed|mid-source-version-bindings-composed|subleq-divisor-proofs-composed|target-source-acceptance-composed|native-call-bindings|native-input-version-schedules|native-fault-call-stack|native-value-version-replay|gnu89-input-version-schedules|gnu89-fault-call-stack|gnu89-call-bindings|gnu89-source-version-replay|gnu89-divisor-guard-composed|mid-projection-composed|mid-runtime-facts-unit|mid-dead-stores-composed|mid-reachability-unit|mid-transparent-scopes-composed|mid-optimization-differential|mid-assignment-plan-unit|mid-constant-paths-composed|mid-borrow-contract-composed|op-borrow-composed|subleq-borrow-layout-composed|gnu89-frame-layout-unit|mid-contract-native|gnu89-mid-contract-.*|gnu89-(anon-const-index|local-const-index|local-const-scalar|input-atomicity|input-events|input-wait)-o[03]-host)$'
