#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>
#include <facio/compiler/compiler.hpp>
#include "../../fixtures/compile_subleq.hpp"
#include <subleq/runtime/machine.hpp>

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace tests {
namespace tt = jh::test::tiny_test;

void compiled_array_runs_and_resets() {
    const auto image = subleq::tests::fixtures::compile_subleq(
        "consteval function int[3] make() { "
        "  int table[3]; table[0] = 7; table[1] = 8; table[2] = 9; return table; "
        "} const int table[3] = make(); "
        "output int answer; answer = table[1]; present();");
    tt::expect(image && image->exports.size() == 1,
               "native test uses a real compiler generated consteval image");
    if (!image) return;
    subleq::runtime::Machine machine;
    auto loaded = machine.load(*image);
    tt::expect(bool(loaded), "Native SUBLEQ accepts the consteval image");
    if (!loaded) return;
    auto frame = machine.run(1'000'000);
    tt::expect(frame && frame->status == subleq::runtime::Status::frame_ready &&
               machine.memory()[image->exports[0].address] == 8,
               "Native SUBLEQ reads the materialized array and publishes its element");
    auto reset = machine.reset();
    tt::expect(reset && machine.memory() == image->image,
               "reset restores static consteval data without running its generator");
}

void loop_generator_is_static() {
    const auto generated = subleq::tests::fixtures::compile_subleq(
        "consteval function int[4] fill() { "
        "  int table[4]; int i = 0; "
        "  while (i < 4) { table[i] = i * i; i += 1; } "
        "  return table; "
        "} const int table[4] = fill(); "
        "output int answer; answer = table[3]; present();");
    const auto literal = subleq::tests::fixtures::compile_subleq(
        "const int table[4] = [0, 1, 4, 9]; "
        "output int answer; answer = table[3]; present();");
    tt::expect(generated && literal && generated->memory_cells == literal->memory_cells,
               "compile-time loop adds no SUBLEQ code or runtime data cells");
    if (!generated) return;
    subleq::runtime::Machine machine;
    tt::expect(bool(machine.load(*generated)), "loop generated image loads in Native Runtime");
    auto frame = machine.run(1'000'000);
    tt::expect(frame && frame->status == subleq::runtime::Status::frame_ready &&
               machine.memory()[generated->exports[0].address] == 9,
               "Native SUBLEQ reads the compile-time generated loop result");
    auto reset = machine.reset();
    tt::expect(reset && machine.memory() == generated->image,
               "reset restores loop generated constants without recomputation");
}

void folded_wrap_is_static() {
    const auto generated = subleq::tests::fixtures::compile_subleq(
        "consteval function int wrapped() { return 2147483647 + 1; } "
        "const int result = wrapped(); output int answer; "
        "answer = result; present();");
    tt::expect(bool(generated), "public compiler accepts a folded Int32 wrap in consteval code");
    if (!generated) return;
    subleq::runtime::Machine machine;
    if (!machine.load(*generated)) {
        tt::expect(false, "folded-wrap image loads in Native Runtime");
        return;
    }
    const auto frame = machine.run(1'000'000);
    tt::expect(frame && frame->status == subleq::runtime::Status::frame_ready &&
               machine.memory()[generated->exports[0].address] ==
                   std::numeric_limits<std::int32_t>::min(),
               "optimized Mid IR materializes wrapped Cell without runtime computation");
}

void ordinary_procedure_stays_runtime() {
    const auto called = subleq::tests::fixtures::compile_subleq(
        "output int answer; procedure fill(int n) { answer = n; } "
        "fill(7); present();");
    const auto direct = subleq::tests::fixtures::compile_subleq(
        "output int answer; answer = 7; present();");
    tt::expect(called && direct && called->image.size() > direct->image.size(),
               "ordinary procedure with a known argument retains runtime call code");
    if (!called) return;
    subleq::runtime::Machine machine;
    if (!machine.load(*called)) {
        tt::expect(false, "runtime procedure image loads");
        return;
    }
    const auto frame = machine.run(1'000'000);
    tt::expect(frame && frame->status == subleq::runtime::Status::frame_ready &&
               machine.memory()[called->exports[0].address] == 7,
               "known argument still flows through the runtime procedure");
}

}

template<> struct jh::test::tiny_test::test<"consteval Native image"> :
    jh::test::tiny_test::test_definition<"consteval Native image", &tests::compiled_array_runs_and_resets> {};
template<> struct jh::test::tiny_test::test<"consteval loop image"> :
    jh::test::tiny_test::test_definition<"consteval loop image", &tests::loop_generator_is_static> {};
template<> struct jh::test::tiny_test::test<"consteval folded wrap image"> :
    jh::test::tiny_test::test_definition<"consteval folded wrap image", &tests::folded_wrap_is_static> {};
template<> struct jh::test::tiny_test::test<"ordinary procedure remains runtime"> :
    jh::test::tiny_test::test_definition<"ordinary procedure remains runtime", &tests::ordinary_procedure_stays_runtime> {};
template<> struct jh::test::tiny_test::session<"consteval machine composed"> :
    jh::test::tiny_test::session_definition<"consteval machine composed",
        jh::test::tiny_test::test<"consteval Native image">,
        jh::test::tiny_test::test<"consteval loop image">,
        jh::test::tiny_test::test<"consteval folded wrap image">,
        jh::test::tiny_test::test<"ordinary procedure remains runtime">> {};
namespace tests { [[maybe_unused]] const tt::session<"consteval machine composed"> registered{}; }
