#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "implementations/lowering/mid_executor.hpp"

#include <ranges>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace impl = facio::compiler::implementations;

void scalar_braces_execute_through_mid_ir() {
    auto compiled = facio::compiler::compile(
        "const int Twelve = {12}; output int result; "
        "procedure calculate() { "
        "int first; int second = {}; int third = {Twelve}; bool enabled = {true}; "
        "if (enabled) { result = first + second + third; } "
        "} calculate(); present();");
    tt::expect(bool(compiled), "default and explicit scalar braces compile to Mid IR");
    if (!compiled) return;
    auto machine = impl::MidExecutor::load(std::move(*compiled));
    tt::expect(bool(machine), "scalar initialization program loads in MidExecutor");
    if (!machine) return;
    const auto state = machine->run(10'000);
    tt::expect(state && *state == impl::MidExecutionState::presented &&
               machine->last_snapshot().outputs.size() == 1 &&
               machine->last_snapshot().outputs[0].second.scalar == 12,
               "zero, braced constant and boolean initializers produce the expected frame");
}

void scalar_braces_enforce_types() {
    const auto integer = facio::compiler::compile("int value = {true};");
    tt::expect(!integer && integer.error().code == facio::compiler::CompileError::type_mismatch,
               "an int brace initializer cannot contain bool");
    const auto boolean = facio::compiler::compile("bool value = {1};");
    tt::expect(!boolean && boolean.error().code == facio::compiler::CompileError::type_mismatch,
               "a bool brace initializer cannot contain int");
}

void nested_zero_and_complete_aggregates_execute() {
    auto compiled = facio::compiler::compile(
        "struct Vec2 { int x; int y; }; "
        "struct Ball { Vec2 position; int history[2]; bool active; }; "
        "Ball ball = {position: {x: 12, y: {}}, history: [3, 4], active: {true}}; "
        "Ball zero = {}; output int result; "
        "result = ball.position.x + ball.position.y + ball.history[0] + "
        "ball.history[1] + zero.position.x + zero.history[1]; present();");
    tt::expect(bool(compiled),
               "named aggregate braces and nested Zero Initializers compile");
    if (!compiled) return;
    tt::expect(std::ranges::none_of(compiled->typed.values,
                   [](const auto& value) {
                       return std::holds_alternative<
                           facio::compiler::domain::typed_ir::ZeroValue>(
                           value.node);
                   }),
               "complete zero values are materialized before public Mid IR export");
    auto machine = impl::MidExecutor::load(std::move(*compiled));
    if (!machine) { tt::expect(false, "nested initialization program loads"); return; }
    const auto state = machine->run(10'000);
    tt::expect(state && *state == impl::MidExecutionState::presented &&
               machine->last_snapshot().outputs.size() == 1 &&
               machine->last_snapshot().outputs[0].second.scalar == 19,
               "nested explicit and recursive zero values reach the published result");
}

void aggregate_braces_require_complete_members() {
    const auto missing = facio::compiler::compile(
        "struct Pair { int x; int y; }; Pair value = {x: 1};");
    tt::expect(!missing && missing.error().code == facio::compiler::CompileError::invalid_field,
               "a nonempty record brace initializer cannot omit a field");
    const auto duplicate = facio::compiler::compile(
        "struct Pair { int x; int y; }; Pair value = {x: 1, x: 2};");
    tt::expect(!duplicate && duplicate.error().code == facio::compiler::CompileError::invalid_field,
               "a nonempty record brace initializer cannot duplicate a field");
    const auto unknown = facio::compiler::compile(
        "struct Pair { int x; int y; }; Pair value = {x: 1, z: 2};");
    tt::expect(!unknown && unknown.error().code == facio::compiler::CompileError::invalid_field,
               "a nonempty record brace initializer cannot invent a field");
    const auto short_array = facio::compiler::compile("int values[2] = [1];");
    tt::expect(!short_array &&
               short_array.error().code == facio::compiler::CompileError::type_mismatch,
               "a nonempty array brace initializer must fill every element");
}

void array_of_records_and_const_zero_execute() {
    auto compiled = facio::compiler::compile(
        "struct Vec2 { int x; int y; }; "
        "Vec2 points[2] = [{x: 1, y: 2}, {x: 3, y: 4}]; "
        "const int zeros[2] = {}; output int result; "
        "result = points[1].y + zeros[0] + zeros[1]; present();");
    tt::expect(bool(compiled),
               "an array of nested records and a const zero array compile");
    if (!compiled) return;
    auto machine = impl::MidExecutor::load(std::move(*compiled));
    if (!machine) { tt::expect(false, "record-array image loads"); return; }
    const auto state = machine->run(10'000);
    tt::expect(state && *state == impl::MidExecutionState::presented &&
               machine->last_snapshot().outputs.size() == 1 &&
               machine->last_snapshot().outputs[0].second.scalar == 4,
               "nested record elements and const zero array retain complete values");
}

void repetition_uses_the_preserved_semicolon_operator() {
    auto compiled = facio::compiler::compile(
        "struct Vec2 { int x; int y; }; "
        "Vec2 points[3] = [{x: 12, y: 20}; 3]; "
        "Vec2 blanks[3] = [{}; 3]; output int result; "
        "result = points[2].y + blanks[1].x; present();");
    tt::expect(bool(compiled),
               "struct and Zero Initializer repetition retain square-bracket syntax");
    if (!compiled) return;
    auto machine = impl::MidExecutor::load(std::move(*compiled));
    if (!machine) { tt::expect(false, "repeated struct image loads"); return; }
    const auto state = machine->run(10'000);
    tt::expect(state && *state == impl::MidExecutionState::presented &&
               machine->last_snapshot().outputs.size() == 1 &&
               machine->last_snapshot().outputs[0].second.scalar == 20,
               "repeated struct values and recursive zero reach the expected frame");
    const auto count = facio::compiler::compile("int values[4] = [10; 3];");
    tt::expect(!count && count.error().code == facio::compiler::CompileError::type_mismatch,
               "repetition count must match the declared array length");
    auto scalar = facio::compiler::compile(
        "int values[4] = [10; 4]; output int result; "
        "result = values[3]; present();");
    tt::expect(bool(scalar), "scalar semicolon repetition accepts its exact array length");
    if (!scalar) return;
    auto scalar_machine = impl::MidExecutor::load(std::move(*scalar));
    if (!scalar_machine) { tt::expect(false, "scalar repetition image loads"); return; }
    const auto scalar_state = scalar_machine->run(10'000);
    tt::expect(scalar_state && *scalar_state == impl::MidExecutionState::presented &&
               scalar_machine->last_snapshot().outputs.size() == 1 &&
               scalar_machine->last_snapshot().outputs[0].second.scalar == 10,
               "the repeated scalar value reaches the last fixed-array element");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"scalar brace execution"> :
    jh::test::tiny_test::test_definition<"scalar brace execution",
        &tests::scalar_braces_execute_through_mid_ir> {};
template<> struct jh::test::tiny_test::test<"scalar brace types"> :
    jh::test::tiny_test::test_definition<"scalar brace types",
        &tests::scalar_braces_enforce_types> {};
template<> struct jh::test::tiny_test::test<"nested brace execution"> :
    jh::test::tiny_test::test_definition<"nested brace execution",
        &tests::nested_zero_and_complete_aggregates_execute> {};
template<> struct jh::test::tiny_test::test<"aggregate brace completeness"> :
    jh::test::tiny_test::test_definition<"aggregate brace completeness",
        &tests::aggregate_braces_require_complete_members> {};
template<> struct jh::test::tiny_test::test<"record array initialization"> :
    jh::test::tiny_test::test_definition<"record array initialization",
        &tests::array_of_records_and_const_zero_execute> {};
template<> struct jh::test::tiny_test::test<"array repeat initialization"> :
    jh::test::tiny_test::test_definition<"array repeat initialization",
        &tests::repetition_uses_the_preserved_semicolon_operator> {};
template<> struct jh::test::tiny_test::session<"initialization composition"> :
    jh::test::tiny_test::session_definition<"initialization composition",
        jh::test::tiny_test::test<"scalar brace execution">,
        jh::test::tiny_test::test<"scalar brace types">,
        jh::test::tiny_test::test<"nested brace execution">,
        jh::test::tiny_test::test<"aggregate brace completeness">,
        jh::test::tiny_test::test<"record array initialization">,
        jh::test::tiny_test::test<"array repeat initialization">> {};
namespace tests { [[maybe_unused]] const tt::session<"initialization composition"> registered{}; }
