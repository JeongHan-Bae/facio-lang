#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "implementations/lowering/mid_verifier.hpp"

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <utility>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace h = facio::compiler::domain::typed_ir;
namespace m = facio::compiler::domain::mid_ir;
namespace impl = facio::compiler::implementations;

void changed_right_value_is_rejected() {
    auto program = facio::compiler::compile(
        "output int result; result = 3; result = 7; present();");
    tt::expect(bool(program), "assignment-plan witness compiles");
    if (!program) return;
    const auto three = std::ranges::find_if(program->typed.values,
        [](const h::Value& value) {
            const auto* literal = std::get_if<h::Integer>(&value.node);
            return literal && literal->digits == "3";
        });
    if (three == program->typed.values.end()) return;
    const auto three_id = static_cast<h::ExprId>(
        three - program->typed.values.begin());
    bool changed = false;
    for (const auto& instruction : program->code) {
        if (instruction.op != m::Op::execute_assignment) continue;
        auto& statement = program->typed.statements[instruction.operand];
        const auto* assign = std::get_if<h::Assign>(&statement.node);
        if (!assign || statement.evaluation.evaluate_values_second.size() != 1 ||
            assign->value == three_id ||
            program->typed.values[assign->value].known_value != 7) continue;
        statement.evaluation.evaluate_values_second[0] = three_id;
        changed = true;
        break;
    }
    tt::expect(changed, "one plan right value was changed without its node");
    if (!changed) return;
    auto verified = impl::MidVerifier::verify_export(*program);
    tt::expect(!verified && verified.error() ==
                   facio::compiler::CompileError::invalid_semantic_ast,
               "export validation rejects a plan/node right-value mismatch");
}

void reordered_parallel_targets_are_rejected() {
    auto program = facio::compiler::compile(
        "output int result[2]; "
        "(result[0], result[1]) = (1, 2); present();");
    tt::expect(bool(program), "parallel-plan witness compiles");
    if (!program) return;
    bool changed = false;
    for (const auto& instruction : program->code) {
        if (instruction.op != m::Op::execute_assignment) continue;
        auto& statement = program->typed.statements[instruction.operand];
        if (!std::holds_alternative<h::ParallelAssign>(statement.node) ||
            statement.evaluation.locate_targets_first.size() != 2) continue;
        std::swap(statement.evaluation.locate_targets_first[0],
                  statement.evaluation.locate_targets_first[1]);
        changed = true;
        break;
    }
    tt::expect(changed, "parallel target order was changed only in the plan");
    if (!changed) return;
    tt::expect(!impl::MidVerifier::verify_export(*program),
               "export validation rejects reordered parallel targets");
}

void reordered_unpack_targets_are_rejected() {
    auto program = facio::compiler::compile(
        "struct Pair { int x; int y; }; "
        "output Pair result; Pair source = {x: 1, y: 2}; "
        "unpack {x: result.x, y: result.y} = source; present();");
    tt::expect(bool(program), "unpack-plan witness compiles");
    if (!program) return;
    bool changed = false;
    for (const auto& instruction : program->code) {
        if (instruction.op != m::Op::execute_assignment) continue;
        auto& statement = program->typed.statements[instruction.operand];
        if (!std::holds_alternative<h::Unpack>(statement.node) ||
            statement.evaluation.locate_targets_first.size() != 2) continue;
        std::swap(statement.evaluation.locate_targets_first[0],
                  statement.evaluation.locate_targets_first[1]);
        changed = true;
        break;
    }
    tt::expect(changed, "unpack target order was changed only in the plan");
    if (!changed) return;
    tt::expect(!impl::MidVerifier::verify_export(*program),
               "export validation rejects reordered unpack targets");
}

void compound_old_value_flag_is_checked() {
    auto program = facio::compiler::compile(
        "output int result; result += 1; present();");
    tt::expect(bool(program), "compound-plan witness compiles");
    if (!program) return;
    bool changed = false;
    for (const auto& instruction : program->code) {
        if (instruction.op != m::Op::execute_assignment) continue;
        auto& statement = program->typed.statements[instruction.operand];
        const auto* assign = std::get_if<h::Assign>(&statement.node);
        if (!assign || assign->op == h::AssignOp::replace) continue;
        statement.evaluation.read_old_target_once = false;
        changed = true;
        break;
    }
    tt::expect(changed, "compound read-old flag was changed only in the plan");
    if (!changed) return;
    tt::expect(!impl::MidVerifier::verify_export(*program),
               "export validation requires the old-value snapshot");
}

void generated_into_assignment_plan_is_checked() {
    auto program = facio::compiler::compile(
        "output int result; "
        "procedure put(int value, into int destination) { "
        "destination = value; } "
        "put(7, result); present();");
    tt::expect(bool(program), "generated-into plan witness compiles");
    if (!program) return;
    bool changed = false;
    for (const auto& instruction : program->code) {
        if (instruction.op != m::Op::execute_assignment) continue;
        auto& statement = program->typed.statements[instruction.operand];
        const auto* assign = std::get_if<h::Assign>(&statement.node);
        if (!assign || assign->target >= program->typed.places.size()) continue;
        const auto root = program->typed.places[assign->target].root;
        if (program->typed.symbols[root].kind != h::SymbolKind::output)
            continue;
        statement.evaluation.freeze_target_paths = false;
        changed = true;
        break;
    }
    tt::expect(changed, "a generated destination plan was changed");
    if (!changed) return;
    tt::expect(!impl::MidVerifier::verify_export(*program),
               "export validation checks generated into assignments");
}

void commit_and_phase_order_are_checked() {
    constexpr std::string_view source =
        "output int result; result = 7; present();";
    auto commit_program = facio::compiler::compile(source);
    tt::expect(bool(commit_program), "commit-policy witness compiles");
    if (commit_program) {
        for (const auto& instruction : commit_program->code)
            if (instruction.op == m::Op::execute_assignment) {
                commit_program->typed.statements[instruction.operand].commit =
                    h::CommitPolicy::none;
                break;
            }
        tt::expect(!impl::MidVerifier::verify_export(*commit_program),
                   "export validation rejects a missing assignment commit");
    }
    auto phase_program = facio::compiler::compile(source);
    tt::expect(bool(phase_program), "phase-order witness compiles");
    if (phase_program) {
        for (const auto& instruction : phase_program->code)
            if (instruction.op == m::Op::execute_assignment) {
                auto& phases = phase_program->typed.statements[
                    instruction.operand].evaluation.phases;
                if (phases.size() >= 2) std::swap(phases[0], phases[1]);
                break;
            }
        tt::expect(!impl::MidVerifier::verify_export(*phase_program),
                   "export validation rejects a changed evaluation order");
    }
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"assignment plan right value"> :
    jh::test::tiny_test::test_definition<"assignment plan right value",
        &tests::changed_right_value_is_rejected> {};
template<> struct jh::test::tiny_test::test<"parallel target plan"> :
    jh::test::tiny_test::test_definition<"parallel target plan",
        &tests::reordered_parallel_targets_are_rejected> {};
template<> struct jh::test::tiny_test::test<"unpack target plan"> :
    jh::test::tiny_test::test_definition<"unpack target plan",
        &tests::reordered_unpack_targets_are_rejected> {};
template<> struct jh::test::tiny_test::test<"compound old-value plan"> :
    jh::test::tiny_test::test_definition<"compound old-value plan",
        &tests::compound_old_value_flag_is_checked> {};
template<> struct jh::test::tiny_test::test<"generated into plan"> :
    jh::test::tiny_test::test_definition<"generated into plan",
        &tests::generated_into_assignment_plan_is_checked> {};
template<> struct jh::test::tiny_test::test<"commit and phase plan"> :
    jh::test::tiny_test::test_definition<"commit and phase plan",
        &tests::commit_and_phase_order_are_checked> {};
template<> struct jh::test::tiny_test::session<"Mid assignment plans"> :
    jh::test::tiny_test::session_definition<"Mid assignment plans",
        jh::test::tiny_test::test<"assignment plan right value">,
        jh::test::tiny_test::test<"parallel target plan">,
        jh::test::tiny_test::test<"unpack target plan">,
        jh::test::tiny_test::test<"compound old-value plan">,
        jh::test::tiny_test::test<"generated into plan">,
        jh::test::tiny_test::test<"commit and phase plan"> > {};
namespace tests { [[maybe_unused]] const tt::session<"Mid assignment plans"> registered{}; }
