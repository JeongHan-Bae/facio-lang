#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "../../fixtures/compile_subleq.hpp"
#include <subleq/runtime/machine.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace tests {
namespace tt = jh::test::tiny_test;

std::optional<subleq::Cell> next_output(subleq::runtime::Machine& machine) {
    for (int call = 0; call < 10'000; ++call) {
        const auto step = machine.run(100'000);
        if (!step) return std::nullopt;
        if (step->status == subleq::runtime::Status::budget_exhausted) continue;
        if (step->status != subleq::runtime::Status::frame_ready) return std::nullopt;
        const auto frame = machine.published_frame();
        if (!frame || frame->size() != 1 || frame->front().values.size() != 1)
            return std::nullopt;
        return frame->front().values[0];
    }
    return std::nullopt;
}

void nested_calls_preserve_live_values_and_reinitialize_locals() {
    constexpr std::string_view source = R"(
        output int result;
        procedure leaf(int p) {
            int local = p + 10;
            present();
            result += local;
        }
        procedure middle(int n) {
            int live = n * 2 + 1;
            leaf(n);
            result += live;
            leaf(n + 1);
            result += live;
        }
        middle(3);
        present();
        middle(4);
        present();
        halt();
    )";
    const auto image = subleq::tests::fixtures::compile_subleq(source);
    tt::expect(image.has_value(), "nested by-value procedure source compiles");
    if (!image) return;
    subleq::runtime::Machine machine;
    tt::expect(machine.load(*image).has_value(), "nested procedure SUBLEQ image loads");
    if (machine.status() != subleq::runtime::Status::ready) return;
    constexpr std::array<subleq::Cell, 6> expected{0, 20, 41, 41, 64, 88};
    std::vector<subleq::Cell> observed;
    for (std::size_t index = 0; index < expected.size(); ++index) {
        const auto value = next_output(machine);
        if (!value) break;
        observed.push_back(*value);
    }
    tt::expect(observed == std::vector<subleq::Cell>(expected.begin(), expected.end()),
               "two call sites retain caller live local across suspension and reinitialize callee local");
    const auto done = machine.run(100'000);
    tt::expect(done && done->status == subleq::runtime::Status::halted &&
               machine.memory()[image->exports[0].address] == 88,
               "nested procedure continuations return to entry and halt");
    tt::expect(machine.reset().has_value(), "nested image resets for deterministic replay");
    std::vector<subleq::Cell> replay;
    for (std::size_t index = 0; index < expected.size(); ++index) {
        const auto value = next_output(machine);
        if (!value) break;
        replay.push_back(*value);
    }
    tt::expect(replay == observed,
               "replaying nested calls after Reset reinitializes all local state");
}

void direct_runtime_recursion_is_rejected() {
    const auto result = subleq::tests::fixtures::compile_subleq(
        "procedure f() { f(); } f();");
    tt::expect(!result && result.error().code == facio::compiler::CompileError::recursive_call,
               "public compiler rejects direct runtime procedure recursion");
}

void indirect_runtime_recursion_is_rejected() {
    const auto result = subleq::tests::fixtures::compile_subleq(
        "procedure f() { g(); } procedure g() { f(); } f();");
    tt::expect(!result && result.error().code == facio::compiler::CompileError::recursive_call,
               "public compiler rejects the indirect f-to-g-to-f call cycle");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"nested procedure live values"> :
    jh::test::tiny_test::test_definition<"nested procedure live values",
        &tests::nested_calls_preserve_live_values_and_reinitialize_locals> {};
template<> struct jh::test::tiny_test::test<"direct runtime recursion"> :
    jh::test::tiny_test::test_definition<"direct runtime recursion",
        &tests::direct_runtime_recursion_is_rejected> {};
template<> struct jh::test::tiny_test::test<"indirect runtime recursion"> :
    jh::test::tiny_test::test_definition<"indirect runtime recursion",
        &tests::indirect_runtime_recursion_is_rejected> {};
template<> struct jh::test::tiny_test::session<"procedure boundaries"> :
    jh::test::tiny_test::session_definition<"procedure boundaries",
        jh::test::tiny_test::test<"nested procedure live values">,
        jh::test::tiny_test::test<"direct runtime recursion">,
        jh::test::tiny_test::test<"indirect runtime recursion">> {};
namespace tests { [[maybe_unused]] const tt::session<"procedure boundaries"> registered{}; }
