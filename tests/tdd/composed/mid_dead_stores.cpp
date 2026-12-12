#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "implementations/lowering/mid_dead_store_eliminator.hpp"
#include "implementations/lowering/mid_executor.hpp"
#include "implementations/lowering/mid_verifier.hpp"

#include <algorithm>
#include <string_view>
#include <utility>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace h = facio::compiler::domain::typed_ir;
namespace m = facio::compiler::domain::mid_ir;
namespace impl = facio::compiler::implementations;

[[nodiscard]] std::size_t assignments_to(
    const m::Program& program, std::string_view name) {
    const auto found = std::ranges::find_if(program.typed.symbols,
        [&](const h::Symbol& symbol) { return symbol.name == name; });
    if (found == program.typed.symbols.end()) return 0;
    const auto id = static_cast<h::SymbolId>(
        found - program.typed.symbols.begin());
    return std::ranges::count_if(program.code,
        [&](const m::Instruction& instruction) {
            if (instruction.op != m::Op::execute_assignment) return false;
            const auto& statement = program.typed.statements[instruction.operand];
            const auto* assignment = std::get_if<h::Assign>(&statement.node);
            return assignment && program.typed.places[assignment->target].root == id;
        });
}

void dead_local_store_disappears() {
    constexpr std::string_view source =
        "output int result; procedure compute() { int unused; "
        "unused = 4; result = 7; } compute(); present();";
    auto program = facio::compiler::compile(source);
    tt::expect(bool(program), "dead-store witness compiles");
    if (!program) return;
    tt::expect(assignments_to(*program, "unused") == 0,
               "the exported Mid IR has no unused local assignment");
    auto machine = impl::MidExecutor::load(std::move(*program));
    tt::expect(bool(machine), "dead-store Mid IR loads");
    if (!machine) return;
    auto event = machine->run(10'000);
    tt::expect(event && *event == impl::MidExecutionState::presented &&
               machine->last_snapshot().outputs.size() == 1 &&
               machine->last_snapshot().outputs[0].second.scalar == 7,
               "the removed local store does not change publication");
}

void possible_fault_is_not_a_dead_store() {
    constexpr std::string_view source =
        "input int divisor; output int result; "
        "procedure compute() { int unused; "
        "unused = 1 / divisor; result = 7; } compute(); present();";
    auto program = facio::compiler::compile(source);
    tt::expect(bool(program), "faulting unused assignment compiles");
    if (!program) return;
    tt::expect(assignments_to(*program, "unused") == 1,
               "a possible division fault keeps the assignment");
    auto machine = impl::MidExecutor::load(std::move(*program));
    tt::expect(bool(machine), "fault-preserving Mid IR loads");
    if (!machine) return;
    auto event = machine->run(10'000);
    tt::expect(!event && event.error() ==
                   impl::MidExecutionError::division_by_zero &&
               machine->last_snapshot().outputs.empty(),
               "the unused result still faults before publication");
}

void overwritten_store_keeps_last_definition() {
    constexpr std::string_view source =
        "output int result; procedure compute() { int value; "
        "value = 1; value = 2; result = value; } compute(); present();";
    auto program = facio::compiler::compile(source);
    tt::expect(bool(program), "overwritten local source compiles");
    if (!program) return;
    tt::expect(assignments_to(*program, "value") == 1,
               "only the earlier overwritten assignment disappears");
    auto machine = impl::MidExecutor::load(std::move(*program));
    tt::expect(bool(machine), "overwritten-store Mid IR loads");
    if (!machine) return;
    auto event = machine->run(10'000);
    tt::expect(event && *event == impl::MidExecutionState::presented &&
               machine->last_snapshot().outputs.size() == 1 &&
               machine->last_snapshot().outputs[0].second.scalar == 2,
               "the surviving definition determines the published value");
}

void redundant_default_zero_is_omitted() {
    constexpr std::string_view source =
        "output int result; procedure compute() { int value; "
        "value = 5; result = value; } compute(); present();";
    auto program = facio::compiler::compile(source);
    tt::expect(bool(program), "full-overwrite source compiles");
    if (!program) return;
    const auto has_omitted_zero = [](const m::Program& program) {
        return std::ranges::any_of(program.typed.scopes,
            [](const auto& scope) {
                return std::ranges::any_of(scope.initializations,
                    [](const auto& plan) { return plan.omit_default_zero; });
            });
    };
    tt::expect(has_omitted_zero(*program),
               "the exported Mid IR omits proven redundant entry zero");
    auto machine = impl::MidExecutor::load(std::move(*program));
    tt::expect(bool(machine), "zero-write Mid IR loads");
    if (!machine) return;
    auto event = machine->run(10'000);
    tt::expect(event && *event == impl::MidExecutionState::presented &&
               machine->last_snapshot().outputs.size() == 1 &&
               machine->last_snapshot().outputs[0].second.scalar == 5,
               "omitted entry zero does not change the published value");
}

void required_default_zero_is_kept() {
    auto program = facio::compiler::compile(
        "output int result; procedure compute() { "
        "int value; int derived = value + 5; "
        "result = derived; } compute(); present();");
    tt::expect(bool(program), "read-before-write source compiles");
    if (!program) return;
    const auto found = std::ranges::find_if(program->typed.symbols,
        [](const h::Symbol& symbol) { return symbol.name == "value"; });
    if (found == program->typed.symbols.end()) return;
    const auto id = static_cast<h::SymbolId>(
        found - program->typed.symbols.begin());
    tt::expect(std::ranges::none_of(program->typed.scopes,
        [&](const auto& scope) {
            return std::ranges::any_of(scope.initializations,
                [&](const auto& plan) {
                    return plan.symbol == id && plan.omit_default_zero;
                });
        }), "a declaration initializer reading the value retains its zero");
    for (auto& scope : program->typed.scopes)
        for (auto& plan : scope.initializations)
            if (plan.symbol == id) plan.omit_default_zero = true;
    auto verified = impl::MidVerifier::verify_export(*program);
    tt::expect(!verified && verified.error() ==
                   facio::compiler::CompileError::invalid_semantic_ast,
               "export verification rejects an unsupported zero omission");
}

void conditional_overwrite_keeps_default_zero() {
    auto program = facio::compiler::compile(
        "input bool choose; output int result; "
        "procedure compute() { int value; "
        "if (choose) { value = 5; } result = value; } "
        "compute(); present();");
    tt::expect(bool(program), "conditional overwrite source compiles");
    if (!program) return;
    const auto found = std::ranges::find_if(program->typed.symbols,
        [](const h::Symbol& symbol) { return symbol.name == "value"; });
    if (found == program->typed.symbols.end()) return;
    const auto id = static_cast<h::SymbolId>(
        found - program->typed.symbols.begin());
    tt::expect(std::ranges::none_of(program->typed.scopes,
        [&](const auto& scope) {
            return std::ranges::any_of(scope.initializations,
                [&](const auto& plan) {
                    return plan.symbol == id && plan.omit_default_zero;
                });
        }), "a branch that bypasses the overwrite still needs zero");
    auto machine = impl::MidExecutor::load(std::move(*program));
    tt::expect(bool(machine), "conditional overwrite Mid IR loads");
    if (!machine) return;
    auto event = machine->run(10'000);
    tt::expect(event && *event == impl::MidExecutionState::presented &&
               machine->last_snapshot().outputs.size() == 1 &&
               machine->last_snapshot().outputs[0].second.scalar == 0,
               "the false branch reads the defined zero value");
}

void first_loop_entry_preserves_zero_value() {
    auto program = facio::compiler::compile(
        "input int i; output int r; "
        "procedure p() { int v; while (i < 0) { v = i; } r = v; } "
        "p(); present();");
    tt::expect(bool(program), "zero-iteration loop source compiles");
    if (!program) return;
    const auto input = std::ranges::find_if(program->typed.symbols,
        [](const h::Symbol& symbol) {
            return symbol.kind == h::SymbolKind::input;
        });
    if (input == program->typed.symbols.end()) return;
    const auto input_id = static_cast<h::SymbolId>(
        input - program->typed.symbols.begin());
    const auto type = input->type;
    auto eliminated = impl::MidDeadStoreEliminator::eliminate(*program);
    tt::expect(bool(eliminated), "isolated pass handles a loop first-entry edge");
    if (!eliminated) return;
    auto machine = impl::MidExecutor::load(std::move(*program));
    tt::expect(bool(machine), "zero-iteration loop Mid IR loads");
    if (!machine) return;
    auto submitted = machine->submit_input(input_id,
        facio::compiler::domain::mid_ir::ConstantValue{type, 1});
    tt::expect(bool(submitted), "the nonentering loop input is accepted");
    if (!submitted) return;
    auto event = machine->run(10'000);
    tt::expect(event && *event == impl::MidExecutionState::presented &&
               machine->last_snapshot().outputs.size() == 1 &&
               machine->last_snapshot().outputs[0].second.scalar == 0,
               "the first loop entry cannot replace a default zero with i");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"dead local store"> :
    jh::test::tiny_test::test_definition<"dead local store",
        &tests::dead_local_store_disappears> {};
template<> struct jh::test::tiny_test::test<"faulting store"> :
    jh::test::tiny_test::test_definition<"faulting store",
        &tests::possible_fault_is_not_a_dead_store> {};
template<> struct jh::test::tiny_test::test<"overwritten store"> :
    jh::test::tiny_test::test_definition<"overwritten store",
        &tests::overwritten_store_keeps_last_definition> {};
template<> struct jh::test::tiny_test::test<"redundant entry zero"> :
    jh::test::tiny_test::test_definition<"redundant entry zero",
        &tests::redundant_default_zero_is_omitted> {};
template<> struct jh::test::tiny_test::test<"required entry zero"> :
    jh::test::tiny_test::test_definition<"required entry zero",
        &tests::required_default_zero_is_kept> {};
template<> struct jh::test::tiny_test::test<"conditional entry zero"> :
    jh::test::tiny_test::test_definition<"conditional entry zero",
        &tests::conditional_overwrite_keeps_default_zero> {};
template<> struct jh::test::tiny_test::test<"first loop entry zero"> :
    jh::test::tiny_test::test_definition<"first loop entry zero",
        &tests::first_loop_entry_preserves_zero_value> {};
template<> struct jh::test::tiny_test::session<"Mid dead stores"> :
    jh::test::tiny_test::session_definition<"Mid dead stores",
        jh::test::tiny_test::test<"dead local store">,
        jh::test::tiny_test::test<"faulting store">,
        jh::test::tiny_test::test<"overwritten store">,
        jh::test::tiny_test::test<"redundant entry zero">,
        jh::test::tiny_test::test<"required entry zero">,
        jh::test::tiny_test::test<"conditional entry zero">,
        jh::test::tiny_test::test<"first loop entry zero"> > {};
namespace tests { [[maybe_unused]] const tt::session<"Mid dead stores"> registered{}; }
