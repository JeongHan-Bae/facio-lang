#!/usr/bin/env bash
set -euo pipefail

project_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
"$project_root/build-native/compiler/facioc" --target subleq \
  "$project_root/tests/fixtures/host_io/host_binding.facio" \
  -o "$project_root/showcase/public/host-binding.subleq.json"
"$project_root/build-native/compiler/facioc" --target subleq \
  "$project_root/tests/fixtures/fault_diagnostics/trap_diagnostic.facio" \
  -o "$project_root/showcase/public/trap-diagnostic.subleq.json"
"$project_root/build-native/compiler/facioc" --target subleq \
  "$project_root/tests/fixtures/source_call_trace.facio" \
  -o "$project_root/showcase/public/source-call-trace.subleq.json"
"$project_root/build-native/compiler/facioc" --target subleq \
  "$project_root/tests/fixtures/host_io/input_versions.facio" \
  -o "$project_root/showcase/public/input-versions.subleq.json"
"$project_root/build-native/compiler/facioc" --target subleq \
  "$project_root/examples/breakout/breakout.facio" \
  -o "$project_root/showcase/public/breakout.subleq.json"
"$project_root/build-native/compiler/facioc" --target subleq \
  "$project_root/tests/fixtures/consteval/consteval_sqrt_table.facio" \
  -o "$project_root/showcase/public/consteval-sqrt-table.subleq.json"
"$project_root/build-native/compiler/facioc" --target subleq \
  "$project_root/tests/fixtures/aggregates/aggregate_copy.facio" \
  -o "$project_root/showcase/public/aggregate-copy.subleq.json"
cmake --build "$project_root/build-native" \
  --target facio_u128_image facio_matrix2_image facio_fib_power_image
cp "$project_root/build-native/matrix-u128.subleq.json" \
  "$project_root/showcase/public/u128.subleq.json"
cp "$project_root/build-native/matrix2.subleq.json" \
  "$project_root/showcase/public/matrix2.subleq.json"
cp "$project_root/build-native/fib-power.subleq.json" \
  "$project_root/showcase/public/fib-power.subleq.json"
cmp "$project_root/build-native/matrix2.subleq.json" \
  "$project_root/showcase/public/matrix2.subleq.json"
cmp "$project_root/build-native/fib-power.subleq.json" \
  "$project_root/showcase/public/fib-power.subleq.json"
