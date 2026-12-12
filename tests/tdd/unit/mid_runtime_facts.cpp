#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "implementations/lowering/mid_runtime_facts.hpp"

#include <algorithm>
#include <string_view>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace h = facio::compiler::domain::typed_ir;
namespace impl = facio::compiler::implementations;

[[nodiscard]] h::SymbolId symbol(const facio::compiler::domain::mid_ir::Program& program,
                                 std::string_view name) {
    const auto found = std::ranges::find_if(program.typed.symbols,
        [&](const h::Symbol& item) { return item.name == name; });
    return static_cast<h::SymbolId>(found - program.typed.symbols.begin());
}

void branch_definitions_meet() {
    auto program = facio::compiler::compile(
        "input bool choose; output int result; int value; "
        "if (choose) { value = 7; } else { value = 7; } "
        "result = value; present();"
    );
    tt::expect(bool(program), "two-branch definition source compiles");
    if (!program) return;
    auto facts = impl::MidRuntimeFacts::analyze(*program);
    tt::expect(bool(facts), "final runtime CFG admits bounded dataflow analysis");
    if (!facts) return;
    const auto value = symbol(*program, "value");
    const auto result = symbol(*program, "result");
    tt::expect(value < program->typed.symbols.size() &&
               result < program->typed.symbols.size(),
               "bound roots remain identifiable");
    bool found = false;
    for (std::size_t id = 0; id < program->blocks.size(); ++id) {
        const auto& block = program->blocks[id];
        for (std::uint32_t pc = block.begin; pc < block.end; ++pc) {
            if (program->code[pc].op !=
                facio::compiler::domain::mid_ir::Op::execute_assignment)
                continue;
            const auto& statement =
                program->typed.statements[program->code[pc].operand];
            const auto* assignment = std::get_if<h::Assign>(&statement.node);
            if (!assignment ||
                program->typed.places[assignment->target].root != result)
                continue;
            const auto* read = std::get_if<h::Read>(
                &program->typed.values[assignment->value].node);
            if (!read || read->symbol != value) continue;
            found = true;
            tt::expect(facts->blocks[id].must_def_in.contains(value) &&
                       facts->blocks[id].use_before_def.contains(value) &&
                       facts->blocks[id].live_in.contains(value),
                       "both branch writes meet before the later read");
        }
    }
    tt::expect(found, "the post-branch read remains in runtime Mid IR");

    auto one_branch = facio::compiler::compile(
        "input bool choose; output int result; int value; "
        "if (choose) { value = 7; } result = value; present();"
    );
    tt::expect(bool(one_branch), "one-branch default-zero source remains valid");
    if (!one_branch) return;
    auto partial = impl::MidRuntimeFacts::analyze(*one_branch);
    tt::expect(bool(partial), "one-branch CFG admits analysis");
    if (!partial) return;
    const auto partial_value = symbol(*one_branch, "value");
    const auto partial_result = symbol(*one_branch, "result");
    bool preserved_zero = false;
    for (std::size_t id = 0; id < one_branch->blocks.size(); ++id)
        for (std::uint32_t pc = one_branch->blocks[id].begin;
             pc < one_branch->blocks[id].end; ++pc) {
            if (one_branch->code[pc].op !=
                facio::compiler::domain::mid_ir::Op::execute_assignment)
                continue;
            const auto& statement =
                one_branch->typed.statements[one_branch->code[pc].operand];
            const auto* assignment = std::get_if<h::Assign>(&statement.node);
            if (assignment &&
                one_branch->typed.places[assignment->target].root == partial_result)
                preserved_zero = !partial->blocks[id].must_def_in.contains(partial_value);
        }
    tt::expect(preserved_zero,
               "one missing branch does not prove an overwrite of default zero");
}

void calls_summarize_global_effects() {
    auto program = facio::compiler::compile(
        "output int result; "
        "procedure leaf() { result = 3; present(); } "
        "procedure top() { leaf(); } top();"
    );
    tt::expect(bool(program), "acyclic nested-call source compiles");
    if (!program) return;
    auto facts = impl::MidRuntimeFacts::analyze(*program);
    tt::expect(bool(facts), "nested calls admit effect summaries");
    if (!facts) return;
    const auto result = symbol(*program, "result");
    const auto found = std::ranges::find_if(program->typed.procedures,
        [](const h::Procedure& item) { return item.name == "top"; });
    tt::expect(found != program->typed.procedures.end(),
               "top procedure retains an owner identity");
    if (found == program->typed.procedures.end()) return;
    const auto owner = static_cast<std::size_t>(
        found - program->typed.procedures.begin() + 1);
    tt::expect(facts->owners[owner].may_write.contains(result) &&
               facts->owners[owner].may_publish &&
               facts->owners[0].may_write.contains(result) &&
               facts->owners[0].may_publish,
               "callee effects propagate through the final call graph");
}

void value_versions_die_on_source_write() {
    auto program = facio::compiler::compile(
        "int a = 1; int b; output int result; "
        "b = a; a = 2; result = b; present();"
    );
    tt::expect(bool(program), "copy-then-mutate source compiles");
    if (!program) return;
    auto facts = impl::MidRuntimeFacts::analyze(*program);
    tt::expect(bool(facts), "value-version analysis runs");
    if (!facts) return;
    const impl::ValueVersion copy{symbol(*program, "b"), symbol(*program, "a")};
    const auto& last = facts->blocks.back();
    tt::expect(!last.versions_out.contains(copy),
               "a write to the source invalidates its old copied value version");
}

void loop_liveness_reaches_backedge() {
    auto program = facio::compiler::compile(
        "input int limit; output int result; "
        "for (int i = 0; i < limit; i += 1) { result += i; } present();"
    );
    tt::expect(bool(program), "loop liveness source compiles");
    if (!program) return;
    auto facts = impl::MidRuntimeFacts::analyze(*program);
    tt::expect(bool(facts), "loop liveness reaches a fixed point");
    if (!facts) return;
    const auto result = symbol(*program, "result");
    tt::expect(std::ranges::any_of(facts->blocks,
        [&](const impl::BlockFacts& block) {
            return block.live_in.contains(result) &&
                   block.live_out.contains(result);
        }), "output value remains live across a loop backedge and publication");
}

void input_version_changes_only_at_latch_boundaries() {
    auto program = facio::compiler::compile(
        "input int sample; output int result; int saved; "
        "saved = sample; yield(); result = saved; present(); "
        "result = sample; present();"
    );
    tt::expect(bool(program), "input-latch boundary source compiles");
    if (!program) return;
    auto facts = impl::MidRuntimeFacts::analyze(*program);
    tt::expect(bool(facts), "input version facts are available");
    if (!facts) return;
    const impl::ValueVersion copy{symbol(*program, "saved"),
                                  symbol(*program, "sample")};
    bool held_on_yield = false;
    bool killed_on_present = false;
    for (std::size_t id = 0; id < program->blocks.size(); ++id) {
        const auto& block = program->blocks[id];
        const auto op = program->code[block.end - 1].op;
        if (op == facio::compiler::domain::mid_ir::Op::yield)
            held_on_yield = facts->blocks[id].versions_out.contains(copy);
        if (op == facio::compiler::domain::mid_ir::Op::present)
            killed_on_present |= !facts->blocks[id].versions_out.contains(copy);
    }
    tt::expect(held_on_yield && killed_on_present,
               "yield retains an input copy; post-present latching invalidates it");
}

void loop_first_entry_has_no_backedge_version() {
    auto program = facio::compiler::compile(
        "input int i; output int r; int v; "
        "while (i < 0) { v = i; } r = v; present();");
    tt::expect(bool(program), "first-entry version witness compiles");
    if (!program) return;
    auto facts = impl::MidRuntimeFacts::analyze(*program);
    tt::expect(bool(facts), "loop-entry facts are analyzable");
    if (!facts) return;
    const impl::ValueVersion backedge{symbol(*program, "v"),
                                      symbol(*program, "i")};
    const auto result = symbol(*program, "r");
    bool found = false;
    for (std::size_t id = 0; id < program->blocks.size(); ++id)
        for (std::uint32_t pc = program->blocks[id].begin;
             pc < program->blocks[id].end; ++pc) {
            if (program->code[pc].op !=
                facio::compiler::domain::mid_ir::Op::execute_assignment)
                continue;
            const auto& statement = program->typed.statements[
                program->code[pc].operand];
            const auto* assign = std::get_if<h::Assign>(&statement.node);
            if (assign &&
                program->typed.places[assign->target].root == result) {
                found = true;
                tt::expect(!facts->blocks[id].versions_in.contains(backedge),
                           "a loop backedge cannot prove a value on first entry");
            }
        }
    tt::expect(found, "the post-loop read remains in runtime code");
}

void return_liveness_reaches_callee() {
    auto program = facio::compiler::compile(
        "output int r; procedure p() { r = 7; } p(); present();");
    tt::expect(bool(program), "normal-return liveness source compiles");
    if (!program) return;
    auto facts = impl::MidRuntimeFacts::analyze(*program);
    tt::expect(bool(facts), "normal-return facts are analyzable");
    if (!facts) return;
    const auto result = symbol(*program, "r");
    bool found = false;
    for (std::size_t id = 0; id < program->blocks.size(); ++id) {
        const auto& block = program->blocks[id];
        if (block.owner_kind !=
                facio::compiler::domain::scope::OwnerKind::procedure ||
            program->code[block.end - 1].op !=
                facio::compiler::domain::mid_ir::Op::return_void)
            continue;
        found = true;
        tt::expect(facts->blocks[id].live_out.contains(result),
                   "caller publication keeps output live through normal return");
    }
    tt::expect(found, "the callee return has a runtime block");
}

void scope_exit_invalidates_value_version() {
    auto program = facio::compiler::compile(
        "input int i; output int r; "
        "{ int v = i; r = v; } present();");
    tt::expect(bool(program), "scope-exit version witness compiles");
    if (!program) return;
    auto facts = impl::MidRuntimeFacts::analyze(*program);
    tt::expect(bool(facts), "scope-exit facts are analyzable");
    if (!facts) return;
    const impl::ValueVersion stale{symbol(*program, "r"),
                                   symbol(*program, "v")};
    bool found = false;
    for (std::size_t id = 0; id < program->blocks.size(); ++id) {
        const auto& block = program->blocks[id];
        if (program->code[block.begin].op !=
            facio::compiler::domain::mid_ir::Op::present) continue;
        found = true;
        tt::expect(!facts->blocks[id].versions_in.contains(stale),
                   "a value version cannot refer to an exited local instance");
    }
    tt::expect(found, "the post-scope publication has a block");
}

void present_is_a_suspension_boundary() {
    auto program = facio::compiler::compile(
        "output int r; present(); r = 7; present();");
    tt::expect(bool(program), "publication fact witness compiles");
    if (!program) return;
    auto facts = impl::MidRuntimeFacts::analyze(*program);
    tt::expect(bool(facts), "publication facts are analyzable");
    if (!facts) return;
    bool found = false;
    for (std::size_t pc = 0; pc < program->code.size(); ++pc)
        if (program->code[pc].op ==
            facio::compiler::domain::mid_ir::Op::present) {
            found = true;
            tt::expect(facts->instructions[pc].may_publish &&
                       facts->instructions[pc].may_suspend,
                       "present both publishes and suspends the active state");
        }
    tt::expect(found, "the source contains publication instructions");
}

void into_bound_return_keeps_caller_target_live() {
    auto program = facio::compiler::compile(
        "output int r; "
        "procedure put(int value, into int destination) { "
        "destination = value; } "
        "put(7, r); present();");
    tt::expect(bool(program), "into-return liveness source compiles");
    if (!program) return;
    auto facts = impl::MidRuntimeFacts::analyze(*program);
    tt::expect(bool(facts), "generated-call facts are analyzable");
    if (!facts) return;
    const auto result = symbol(*program, "r");
    std::optional<std::uint32_t> writer_owner;
    for (const auto& block : program->blocks)
        for (std::uint32_t pc = block.begin; pc < block.end; ++pc) {
            if (program->code[pc].op !=
                facio::compiler::domain::mid_ir::Op::execute_assignment)
                continue;
            const auto& statement = program->typed.statements[
                program->code[pc].operand];
            const auto* assign = std::get_if<h::Assign>(&statement.node);
            if (assign &&
                program->typed.places[assign->target].root == result)
                writer_owner = block.owner;
        }
    tt::expect(writer_owner.has_value(),
               "an expanded procedure writes the caller's output root");
    if (!writer_owner) return;
    bool found = false;
    for (std::size_t id = 0; id < program->blocks.size(); ++id) {
        const auto& block = program->blocks[id];
        if (block.owner_kind !=
                facio::compiler::domain::scope::OwnerKind::procedure ||
            block.owner != *writer_owner ||
            program->code[block.end - 1].op !=
                facio::compiler::domain::mid_ir::Op::return_void)
            continue;
        found = true;
        tt::expect(facts->blocks[id].live_out.contains(result),
                   "the into-bound target remains live through clone return");
    }
    tt::expect(found, "the generated writer has a normal return block");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"branch definition meet"> :
    jh::test::tiny_test::test_definition<"branch definition meet",
        &tests::branch_definitions_meet> {};
template<> struct jh::test::tiny_test::test<"call effect summary"> :
    jh::test::tiny_test::test_definition<"call effect summary",
        &tests::calls_summarize_global_effects> {};
template<> struct jh::test::tiny_test::test<"value version kill"> :
    jh::test::tiny_test::test_definition<"value version kill",
        &tests::value_versions_die_on_source_write> {};
template<> struct jh::test::tiny_test::test<"loop liveness"> :
    jh::test::tiny_test::test_definition<"loop liveness",
        &tests::loop_liveness_reaches_backedge> {};
template<> struct jh::test::tiny_test::test<"input version boundary"> :
    jh::test::tiny_test::test_definition<"input version boundary",
        &tests::input_version_changes_only_at_latch_boundaries> {};
template<> struct jh::test::tiny_test::test<"first loop entry version"> :
    jh::test::tiny_test::test_definition<"first loop entry version",
        &tests::loop_first_entry_has_no_backedge_version> {};
template<> struct jh::test::tiny_test::test<"normal return liveness"> :
    jh::test::tiny_test::test_definition<"normal return liveness",
        &tests::return_liveness_reaches_callee> {};
template<> struct jh::test::tiny_test::test<"scope exit version"> :
    jh::test::tiny_test::test_definition<"scope exit version",
        &tests::scope_exit_invalidates_value_version> {};
template<> struct jh::test::tiny_test::test<"present suspension fact"> :
    jh::test::tiny_test::test_definition<"present suspension fact",
        &tests::present_is_a_suspension_boundary> {};
template<> struct jh::test::tiny_test::test<"into return liveness"> :
    jh::test::tiny_test::test_definition<"into return liveness",
        &tests::into_bound_return_keeps_caller_target_live> {};
template<> struct jh::test::tiny_test::session<"Mid runtime facts"> :
    jh::test::tiny_test::session_definition<"Mid runtime facts",
        jh::test::tiny_test::test<"branch definition meet">,
        jh::test::tiny_test::test<"call effect summary">,
        jh::test::tiny_test::test<"value version kill">,
        jh::test::tiny_test::test<"loop liveness">,
        jh::test::tiny_test::test<"input version boundary">,
        jh::test::tiny_test::test<"first loop entry version">,
        jh::test::tiny_test::test<"normal return liveness">,
        jh::test::tiny_test::test<"scope exit version">,
        jh::test::tiny_test::test<"present suspension fact">,
        jh::test::tiny_test::test<"into return liveness"> > {};
namespace tests { [[maybe_unused]] const tt::session<"Mid runtime facts"> registered{}; }
