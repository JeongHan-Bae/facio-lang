#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "implementations/lowering/mid_reachability.hpp"
#include "implementations/lowering/mid_runtime_code_pruner.hpp"
#include "implementations/lowering/mid_runtime_pruner.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace m = facio::compiler::domain::mid_ir;
namespace impl = facio::compiler::implementations;

void unused_procedure_body_is_pruned() {
    auto program = facio::compiler::compile(
        "output int result; "
        "procedure unused() { result = 99; present(); } "
        "result = 7; present();");
    tt::expect(bool(program), "unused-procedure witness compiles");
    if (!program) return;
    auto report = impl::MidReachability::analyze(*program);
    tt::expect(bool(report), "final runtime Mid IR admits CFG reachability");
    if (!report) return;
    tt::expect(program->typed.procedures.empty() &&
               std::ranges::all_of(report->instructions,
                   [](std::uint8_t live) { return live != 0; }),
               "an uncalled procedure has no exported executable body");
    tt::expect(program->typed.blocks.empty() &&
               std::ranges::none_of(program->typed.values,
                   [](const auto& value) {
                       const auto* scalar = std::get_if<
                           facio::compiler::domain::typed_ir::MaterializedScalar>(
                               &value.node);
                       return scalar && scalar->value == 99;
                   }),
               "the dead body and its computed values are absent from the typed graph");
}

void publication_continuation_is_reachable() {
    auto program = facio::compiler::compile(
        "output int result; result = 1; present(); "
        "result = 2; present();");
    tt::expect(bool(program), "publication-continuation witness compiles");
    if (!program) return;
    auto report = impl::MidReachability::analyze(*program);
    tt::expect(bool(report), "publication CFG is analyzable");
    if (!report) return;
    std::size_t publications = 0;
    for (std::size_t pc = 0; pc < program->code.size(); ++pc)
        if (program->code[pc].op == m::Op::present &&
            report->instructions[pc]) ++publications;
    tt::expect(publications == 2,
               "both publication points remain reachable across suspension");
}

void double_into_export_is_pruned() {
    auto program = facio::compiler::compile(
        "output int result; "
        "procedure put(int value, into int destination) { "
        "destination = value; } "
        "put(3, result); put(5, result); present(); halt();");
    tt::expect(bool(program), "two into calls compile without a backend");
    if (!program) return;
    auto report = impl::MidReachability::analyze(*program);
    tt::expect(report &&
               std::ranges::all_of(report->instructions,
                   [](std::uint8_t live) { return live != 0; }) &&
               std::ranges::all_of(report->procedures,
                   [](std::uint8_t live) { return live != 0; }),
               "the default public Mid IR has no dead into originals");
}

void breakout_export_is_pruned() {
    std::ifstream input(FACIO_BREAKOUT_SOURCE_PATH);
    tt::expect(bool(input), "the tracked Breakout source is readable");
    if (!input) return;
    const std::string source{std::istreambuf_iterator<char>{input}, {}};
    auto program = facio::compiler::compile(source);
    tt::expect(bool(program), program ? "the Breakout source compiles"
        : std::string{"Breakout compile failed: "} +
            facio::compiler::compile_error_name(program.error().code));
    if (!program) return;
    auto report = impl::MidReachability::analyze(*program);
    tt::expect(bool(report), "Breakout's final Mid IR has a valid CFG");
    if (!report) return;
    tt::expect(std::ranges::all_of(report->instructions,
                   [](std::uint8_t live) { return live != 0; }) &&
               std::ranges::all_of(report->procedures,
                   [](std::uint8_t live) { return live != 0; }),
               "all 40 reviewed dead regions are absent from exported Mid IR");
}

void repeated_pruning_preserves_the_export_graph() {
    auto program = facio::compiler::compile(
        "output int result; "
        "procedure put(int value, into int destination) { destination = value; } "
        "put(3, result); put(5, result); present(); halt();");
    tt::expect(bool(program), "the repeated-pruning witness compiles");
    if (!program) return;
    const auto original = *program;
    auto code = impl::MidRuntimeCodePruner::prune(*program);
    tt::expect(bool(code), "code pruning accepts a second pass");
    if (!code) return;
    auto graph = impl::MidRuntimePruner::prune_export(*program);
    tt::expect(code && graph, "both public pruning stages accept a second pass");
    if (!code || !graph) return;
    const auto same_instruction = [](const m::Instruction& left,
                                     const m::Instruction& right) {
        return left.op == right.op && left.operand == right.operand &&
            left.target == right.target &&
            left.origin.begin == right.origin.begin &&
            left.origin.end == right.origin.end;
    };
    tt::expect(std::ranges::equal(original.code, program->code, same_instruction) &&
               original.procedure_entry == program->procedure_entry &&
               original.blocks == program->blocks &&
               original.typed.procedures.size() == program->typed.procedures.size() &&
               original.typed.scopes.size() == program->typed.scopes.size() &&
               original.typed.symbols.size() == program->typed.symbols.size() &&
               original.typed.values.size() == program->typed.values.size() &&
               original.typed.places.size() == program->typed.places.size() &&
               original.typed.statements.size() == program->typed.statements.size() &&
               original.typed.blocks.size() == program->typed.blocks.size() &&
               original.value_flows.size() == program->value_flows.size(),
               "a second pass leaves executable code and typed graph sizes unchanged");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"pruned unused procedure"> :
    jh::test::tiny_test::test_definition<"pruned unused procedure",
        &tests::unused_procedure_body_is_pruned> {};
template<> struct jh::test::tiny_test::test<"publication continuation reachability"> :
    jh::test::tiny_test::test_definition<"publication continuation reachability",
        &tests::publication_continuation_is_reachable> {};
template<> struct jh::test::tiny_test::test<"pruned double into"> :
    jh::test::tiny_test::test_definition<"pruned double into",
        &tests::double_into_export_is_pruned> {};
template<> struct jh::test::tiny_test::test<"pruned Breakout"> :
    jh::test::tiny_test::test_definition<"pruned Breakout",
        &tests::breakout_export_is_pruned> {};
template<> struct jh::test::tiny_test::test<"idempotent runtime pruning"> :
    jh::test::tiny_test::test_definition<"idempotent runtime pruning",
        &tests::repeated_pruning_preserves_the_export_graph> {};
template<> struct jh::test::tiny_test::session<"Mid reachability"> :
    jh::test::tiny_test::session_definition<"Mid reachability",
        jh::test::tiny_test::test<"pruned unused procedure">,
        jh::test::tiny_test::test<"publication continuation reachability">,
        jh::test::tiny_test::test<"pruned double into">,
        jh::test::tiny_test::test<"pruned Breakout">,
        jh::test::tiny_test::test<"idempotent runtime pruning"> > {};
namespace tests { [[maybe_unused]] const tt::session<"Mid reachability"> registered{}; }
