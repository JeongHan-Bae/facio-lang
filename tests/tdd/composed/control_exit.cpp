#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "implementations/lowering/mid_executor.hpp"
#include "implementations/lowering/mid_control_flow.hpp"
#include "implementations/lowering/mid_verifier.hpp"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace impl = facio::compiler::implementations;
namespace h = facio::compiler::domain::typed_ir;
namespace m = facio::compiler::domain::mid_ir;

void terminal_publication_is_separate() {
    auto compiled = facio::compiler::compile(
        "output int value; value = 7; present(); value = 8; halt();"
    );
    tt::expect(bool(compiled), "terminal publication source compiles");
    if (!compiled) return;
    auto machine = impl::MidExecutor::load(std::move(*compiled));
    tt::expect(bool(machine), "terminal publication Mid IR loads");
    if (!machine) return;
    auto first = machine->run(1'000);
    tt::expect(first && *first == impl::MidExecutionState::presented &&
               machine->last_snapshot().outputs.size() == 1 &&
               machine->last_snapshot().outputs[0].second.scalar == 7,
               "present publishes the complete value before later writes");
    auto second = machine->run(1'000);
    tt::expect(second && *second == impl::MidExecutionState::halted &&
               machine->storage()[0].scalar == 8 &&
               machine->last_snapshot().outputs[0].second.scalar == 7 &&
               machine->active_call_depth() == 0,
               "halt leaves the last frame intact and ends active execution");
    const auto stopped_pc = machine->pc();
    auto repeat = machine->run(1'000);
    tt::expect(repeat && *repeat == impl::MidExecutionState::halted &&
               machine->pc() == stopped_pc && machine->storage()[0].scalar == 8,
               "halt is sticky and has no successor");
    auto reset = machine->reset();
    tt::expect(bool(reset) && machine->active_call_depth() == 0 &&
               machine->last_snapshot().outputs.empty() && machine->storage()[0].scalar == 0,
               "reset starts a fresh execution in the same machine");
}

void halt_inside_procedure_skips_callers() {
    auto compiled = facio::compiler::compile(
        "output int value; procedure stop() { value = 1; halt(); } "
        "procedure outer() { stop(); value = 2; } outer(); value = 3;"
    );
    tt::expect(bool(compiled), "nested halt source compiles");
    if (!compiled) return;
    auto machine = impl::MidExecutor::load(std::move(*compiled));
    tt::expect(bool(machine), "nested halt Mid IR loads");
    if (!machine) return;
    auto state = machine->run(1'000);
    tt::expect(state && *state == impl::MidExecutionState::halted &&
               machine->storage()[0].scalar == 1 && machine->active_call_depth() == 0 &&
               machine->last_snapshot().outputs.empty(),
               "halt discards callers' continuations without publishing");
}

void trap_freezes_actual_call_path() {
    std::ifstream source_file(FACIO_TEST_SOURCE_CALL_TRACE);
    tt::expect(bool(source_file), "tracked source-call fault fixture opens");
    if (!source_file) return;
    const std::string source{std::istreambuf_iterator<char>{source_file}, {}};
    auto compiled = facio::compiler::compile(source);
    tt::expect(bool(compiled), "two-route fault source compiles");
    if (!compiled) return;
    const auto& symbols = compiled->typed.symbols;
    const auto input = std::ranges::find_if(symbols, [](const h::Symbol& item) {
        return item.kind == h::SymbolKind::input;
    });
    const auto& procedures = compiled->typed.procedures;
    const auto procedure_id = [&](std::string_view name) {
        const auto found = std::ranges::find_if(procedures,
            [&](const h::Procedure& item) { return item.name == name; });
        return static_cast<h::ProcedureId>(found - procedures.begin());
    };
    tt::expect(input != symbols.end() &&
               procedure_id("A") < procedures.size() &&
               procedure_id("B") < procedures.size() &&
               procedure_id("C") < procedures.size(),
               "route input and source procedure identities remain present");
    if (input == symbols.end() || procedure_id("C") >= procedures.size()) return;
    const auto input_id = static_cast<h::SymbolId>(input - symbols.begin());
    const auto a_id = procedure_id("A");
    const auto b_id = procedure_id("B");
    const auto c_id = procedure_id("C");
    const m::Program budget_source = *compiled;
    auto a_machine = impl::MidExecutor::load(m::Program{*compiled});
    auto b_machine = impl::MidExecutor::load(std::move(*compiled));
    tt::expect(bool(a_machine) && bool(b_machine), "both call paths load the same Mid IR");
    if (!a_machine || !b_machine) return;
    auto submitted = a_machine->submit_input(input_id, m::ConstantValue{0, 1});
    tt::expect(bool(submitted), "route A input submitted");
    auto a_result = a_machine->run(1'000);
    auto b_result = b_machine->run(1'000);
    tt::expect(!a_result && !b_result &&
               a_result.error() == impl::MidExecutionError::array_bounds &&
               b_result.error() == impl::MidExecutionError::array_bounds,
               "both routes reach the same source fault");
    if (!a_machine->last_trap() || !b_machine->last_trap()) return;
    const auto& a_trace = a_machine->last_trap()->call_chain;
    const auto& b_trace = b_machine->last_trap()->call_chain;
    tt::expect(a_trace.size() == 3 && b_trace.size() == 3 &&
               !a_trace[0].procedure && !b_trace[0].procedure &&
               a_trace[1].procedure == a_id && b_trace[1].procedure == b_id &&
               a_trace[2].procedure == c_id && b_trace[2].procedure == c_id &&
               a_trace[2].call_origin.begin == source.find("C();", source.find("procedure A")) &&
               b_trace[2].call_origin.begin == source.find("C();", source.find("procedure B")),
               "fault call chain distinguishes A-to-C from B-to-C call sites");
    const auto frozen_pc = a_machine->pc();
    auto repeated = a_machine->run(1);
    tt::expect(!repeated && repeated.error() == impl::MidExecutionError::array_bounds &&
               a_machine->pc() == frozen_pc &&
               a_machine->last_trap()->call_chain.size() == 3,
               "fault state and source call chain remain frozen until reset");
    for (const std::uint64_t budget : {1ULL, 7ULL, 1'000'000ULL}) {
        for (const auto route : {0, 1}) {
            auto machine = impl::MidExecutor::load(m::Program{budget_source});
            tt::expect(bool(machine), "budgeted fault route loads the same Mid IR");
            if (!machine) continue;
            if (route == 1)
                tt::expect(bool(machine->submit_input(input_id,
                    m::ConstantValue{0, route})), "budgeted route input submits");
            std::optional<impl::MidExecutionError> fault;
            for (std::size_t turn = 0; turn < 1'000'000; ++turn) {
                auto event = machine->run(budget);
                if (!event) { fault = event.error(); break; }
                if (*event != impl::MidExecutionState::budget_exhausted) break;
            }
            const auto* trap = machine->last_trap()
                ? &*machine->last_trap() : nullptr;
            tt::expect(fault == impl::MidExecutionError::array_bounds &&
                       trap && trap->call_chain.size() == 3 &&
                       trap->call_chain[1].procedure == (route ? a_id : b_id) &&
                       trap->call_chain[2].procedure == c_id &&
                       machine->last_snapshot().outputs.empty() &&
                       machine->pc() == (route ? a_machine->pc() : b_machine->pc()),
                       "fault, call chain and PC survive Mid IR budget cuts");
        }
    }
}

void returned_calls_and_into_clones_are_not_fault_frames() {
    auto returned = facio::compiler::compile(
        "int index = 2; "
        "procedure A() { int value; value = 1; } "
        "procedure C() { int slots[1]; slots[index] = 1; } "
        "procedure B() { C(); } A(); B();"
    );
    tt::expect(bool(returned), "returned-call fault source compiles");
    if (returned) {
        const auto& procedures = returned->typed.procedures;
        const auto c = std::ranges::find_if(procedures,
            [](const h::Procedure& procedure) { return procedure.name == "C"; });
        const auto b = std::ranges::find_if(procedures,
            [](const h::Procedure& procedure) { return procedure.name == "B"; });
        const auto b_id = static_cast<h::ProcedureId>(b - procedures.begin());
        const auto c_id = static_cast<h::ProcedureId>(c - procedures.begin());
        auto machine = impl::MidExecutor::load(std::move(*returned));
        tt::expect(bool(machine), "returned-call fault Mid IR loads");
        if (machine) {
            auto result = machine->run(1'000);
            const auto* fault = machine->last_trap()
                ? &machine->last_trap()->call_chain : nullptr;
            tt::expect(!result && result.error() == impl::MidExecutionError::array_bounds &&
                       fault && fault->size() == 3 &&
                       (*fault)[1].procedure == b_id && (*fault)[2].procedure == c_id,
                       "returned A is absent from the active B-to-C fault chain");
        }
    }
    auto expanded = facio::compiler::compile(
        "output int result; "
        "procedure fail(into int destination) { destination = 1; trap(); } "
        "fail(result);"
    );
    tt::expect(bool(expanded), "into-clone trap source compiles");
    if (!expanded) return;
    tt::expect(expanded->code_scopes.size() == expanded->code.size(),
               "every expanded instruction keeps a source scope identity");
    bool owned = true;
    for (std::size_t procedure = 0;
         procedure < expanded->procedure_entry.size(); ++procedure) {
        const auto begin = expanded->procedure_entry[procedure];
        const auto end = procedure + 1 < expanded->procedure_entry.size()
            ? expanded->procedure_entry[procedure + 1]
            : static_cast<std::uint32_t>(expanded->code.size());
        for (auto pc = begin; pc < end; ++pc) {
            if (!expanded->code_scopes[pc]) { owned = false; continue; }
            const auto scope_id = *expanded->code_scopes[pc];
            owned &= scope_id < expanded->typed.scopes.size() &&
                expanded->typed.scopes[scope_id].owner_kind ==
                    facio::compiler::domain::scope::OwnerKind::procedure &&
                expanded->typed.scopes[scope_id].owner == procedure;
        }
    }
    tt::expect(owned, "expanded code scopes belong to their actual procedure owner");
    const auto bound_scope = std::ranges::find_if(expanded->typed.scopes,
        [](const auto& scope) { return !scope.generated_bindings.empty(); });
    tt::expect(bound_scope != expanded->typed.scopes.end() &&
               bool(impl::MidVerifier::verify_export(*expanded)),
               "generated output binding records pass export verification");
    if (bound_scope != expanded->typed.scopes.end()) {
        auto incorrect_binding = *expanded;
        const auto scope_id = static_cast<std::size_t>(
            bound_scope - expanded->typed.scopes.begin());
        auto& binding = incorrect_binding.typed.scopes[scope_id]
                            .generated_bindings.front();
        binding.source_call = binding.nested_call;
        tt::expect(!impl::MidVerifier::verify_export(incorrect_binding),
                   "a clone binding cannot borrow a different call site's provenance");
    }
    const auto& procedures = expanded->typed.procedures;
    const auto original = std::ranges::find_if(procedures,
        [](const h::Procedure& procedure) {
            return procedure.source_name == "fail" &&
                procedure.source_procedure.has_value();
        });
    tt::expect(original != procedures.end(),
               "live clone retains the source procedure identity");
    if (original == procedures.end()) return;
    const auto original_id = *original->source_procedure;
    auto machine = impl::MidExecutor::load(std::move(*expanded));
    tt::expect(bool(machine), "into-clone trap Mid IR loads");
    if (!machine) return;
    auto result = machine->run(1'000);
    const auto* fault = machine->last_trap()
        ? &machine->last_trap()->call_chain : nullptr;
    tt::expect(!result && result.error() == impl::MidExecutionError::explicit_trap &&
               fault && fault->size() == 2 &&
               !(*fault)[0].procedure && (*fault)[1].procedure == original_id,
               "generated trampoline is omitted and clone maps to its source procedure");
}

void control_scope_metadata_is_verified() {
    const auto compiled = facio::compiler::compile(
        "output int value; for (int i = 0; i < 2; i += 1) { value += i; }"
    );
    tt::expect(bool(compiled), "scope metadata sample compiles");
    if (!compiled) return;
    tt::expect(bool(impl::MidVerifier::verify_export(*compiled)),
               "unmodified public Mid IR scope graph verifies");
    tt::expect(!compiled->blocks.empty() &&
               compiled->blocks.front().begin == 0 &&
               compiled->blocks.back().end == compiled->code.size() &&
               std::ranges::all_of(compiled->blocks, [&](const m::BasicBlock& block) {
                   if (block.begin >= block.end || !block.scope) return false;
                   const auto& scope = compiled->typed.scopes[*block.scope];
                   return scope.owner_kind == block.owner_kind &&
                       scope.owner == block.owner;
               }),
               "public basic blocks cover code and retain explicit owner identities");
    const auto loop_back = std::ranges::find_if(compiled->blocks,
        [&](const m::BasicBlock& block) {
            const auto& tail = compiled->code[block.end - 1];
            return tail.op == m::Op::jump && tail.target < block.begin;
        });
    tt::expect(loop_back != compiled->blocks.end() &&
               !loop_back->successors.empty() &&
               compiled->blocks[loop_back->successors[0].target].begin < loop_back->begin,
               "loop back edge names the condition block");
    auto bad_edge = *compiled;
    if (loop_back != compiled->blocks.end()) {
        const auto block_id = static_cast<std::size_t>(loop_back - compiled->blocks.begin());
        bad_edge.blocks[block_id].successors.clear();
        tt::expect(!impl::MidVerifier::verify_export(bad_edge),
                   "missing loop successor is rejected before backend export");
    }
    const auto body_entry = std::ranges::find_if(compiled->code,
        [&](const m::Instruction& instruction) {
            if (instruction.op != m::Op::enter_block) return false;
            const auto pc = static_cast<std::size_t>(&instruction - compiled->code.data());
            if (!compiled->code_scopes[pc]) return false;
            return compiled->typed.scopes[*compiled->code_scopes[pc]].kind ==
                facio::compiler::domain::scope::ScopeKind::for_body;
        });
    const auto condition = std::ranges::find_if(compiled->code,
        [](const m::Instruction& instruction) {
            return instruction.op == m::Op::branch_false;
        });
    tt::expect(body_entry != compiled->code.end() &&
               condition != compiled->code.end(),
               "sample has an initialized loop body and a condition");
    if (body_entry != compiled->code.end() && condition != compiled->code.end()) {
        auto bad_entry = *compiled;
        const auto body_pc = static_cast<std::uint32_t>(body_entry - compiled->code.begin());
        const auto condition_pc = static_cast<std::size_t>(condition - compiled->code.begin());
        bad_entry.code[condition_pc].target = body_pc + 1;
        tt::expect(!impl::MidControlFlow::derive(bad_entry),
                   "branch cannot enter a body after its initialization instruction");
    }
    auto bad_code_scope = *compiled;
    bad_code_scope.code_scopes[0] = static_cast<facio::compiler::domain::scope::ScopeId>(
        bad_code_scope.typed.scopes.size());
    tt::expect(!impl::MidVerifier::verify_export(bad_code_scope),
               "invalid instruction scope is rejected");
    auto bad_parent = *compiled;
    const auto child = std::ranges::find_if(bad_parent.typed.scopes,
        [](const auto& scope) { return scope.parent.has_value(); });
    tt::expect(child != bad_parent.typed.scopes.end(), "sample has a nested scope");
    if (child != bad_parent.typed.scopes.end()) {
        child->parent = static_cast<facio::compiler::domain::scope::ScopeId>(
            child - bad_parent.typed.scopes.begin());
        tt::expect(!impl::MidVerifier::verify_export(bad_parent),
                   "self-parenting scope is rejected");
    }
    auto bad_initialization = *compiled;
    const auto initialized = std::ranges::find_if(bad_initialization.typed.scopes,
        [](const auto& scope) { return !scope.initializations.empty(); });
    tt::expect(initialized != bad_initialization.typed.scopes.end(),
               "sample has an ordered initialization plan");
    if (initialized != bad_initialization.typed.scopes.end()) {
        initialized->initializations[0].symbol = static_cast<h::SymbolId>(
            bad_initialization.typed.symbols.size());
        tt::expect(!impl::MidVerifier::verify_export(bad_initialization),
                   "initialization referencing a missing symbol is rejected");
    }
    auto mismatched_plan = *compiled;
    const auto planned = std::ranges::find_if(mismatched_plan.typed.scopes,
        [](const auto& scope) { return !scope.initializations.empty(); });
    if (planned != mismatched_plan.typed.scopes.end()) {
        planned->initializations[0].initializer = std::nullopt;
        tt::expect(!impl::MidVerifier::verify_export(mismatched_plan),
                   "a valid-looking plan that omits a source initializer is rejected");
    }
    const auto suspended = facio::compiler::compile(
        "procedure tick() { yield(); } tick(); present(); halt();");
    tt::expect(bool(suspended), "suspension and call CFG sample compiles");
    if (suspended) {
        const auto call_block = std::ranges::find_if(suspended->blocks,
            [&](const m::BasicBlock& block) {
                return suspended->code[block.end - 1].op == m::Op::call;
            });
        const auto yield_block = std::ranges::find_if(suspended->blocks,
            [&](const m::BasicBlock& block) {
                return suspended->code[block.end - 1].op == m::Op::yield;
            });
        tt::expect(call_block != suspended->blocks.end() &&
                   call_block->resume_pc == call_block->end &&
                   call_block->call_target.has_value() &&
                   yield_block != suspended->blocks.end() &&
                   yield_block->resume_pc == yield_block->end,
                   "call and suspension blocks retain exact continuation PCs");
        if (yield_block != suspended->blocks.end()) {
            auto bad_resume = *suspended;
            bad_resume.blocks[yield_block - suspended->blocks.begin()].resume_pc =
                yield_block->begin;
            tt::expect(!impl::MidVerifier::verify_export(bad_resume),
                       "replaying suspension from its entry is rejected");
        }
    }
}

void borrowed_caller_place_survives_suspension() {
    auto compiled = facio::compiler::compile(
        "output int result; "
        "procedure set(into int destination) { yield(); destination = 9; } "
        "{ int slots[2]; int index = 0; "
        "set(slots[index]); index = 1; "
        "result = slots[0] * 10 + slots[1]; } present();"
    );
    tt::expect(bool(compiled), "local borrowed output place compiles");
    if (!compiled) return;
    auto machine = impl::MidExecutor::load(std::move(*compiled));
    tt::expect(bool(machine), "borrowed output place loads");
    if (!machine) return;
    bool yielded = false;
    bool presented = false;
    bool halted = false;
    for (int turn = 0; turn < 200 && !halted; ++turn) {
        const auto state = machine->run(1);
        if (!state) {
            tt::expect(false, "borrowed output place must not fault while resuming");
            return;
        }
        yielded |= *state == impl::MidExecutionState::yielded;
        presented |= *state == impl::MidExecutionState::presented;
        halted = *state == impl::MidExecutionState::halted;
    }
    tt::expect(yielded && presented && halted &&
               machine->last_snapshot().outputs.size() == 1 &&
               machine->last_snapshot().outputs[0].second.scalar == 90,
               "frozen caller index and local frame survive yield and single-step resume");
}

void exported_calls_and_readonly_facts_are_rechecked() {
    auto compiled = facio::compiler::compile(
        "output int result; procedure A() { B(); } "
        "procedure B() { result = 1; } A(); present();"
    );
    tt::expect(bool(compiled), "acyclic procedure source compiles");
    if (!compiled) return;
    auto readonly = *compiled;
    const auto result = std::ranges::find_if(readonly.typed.symbols,
        [](const h::Symbol& symbol) { return symbol.name == "result"; });
    tt::expect(result != readonly.typed.symbols.end(), "output symbol survives");
    if (result != readonly.typed.symbols.end()) {
        result->effective_readonly = true;
        tt::expect(!impl::MidVerifier::verify_export(readonly),
                   "post-binding writes cannot target a read-only root");
    }
    auto cyclic = *compiled;
    const auto a = std::ranges::find_if(cyclic.typed.procedures,
        [](const h::Procedure& procedure) { return procedure.name == "A"; });
    if (a == cyclic.typed.procedures.end()) return;
    const auto a_id = static_cast<h::ProcedureId>(
        a - cyclic.typed.procedures.begin());
    bool replaced = false;
    for (std::size_t pc = 0; pc < cyclic.code.size(); ++pc) {
        if (cyclic.code[pc].op != m::Op::call || !cyclic.code_scopes[pc])
            continue;
        const auto& scope = cyclic.typed.scopes[*cyclic.code_scopes[pc]];
        if (scope.owner_kind != facio::compiler::domain::scope::OwnerKind::procedure ||
            scope.owner != a_id) continue;
        auto* call = std::get_if<h::Call>(
            &cyclic.typed.statements[cyclic.code[pc].operand].node);
        if (!call) continue;
        call->procedure = a_id;
        replaced = true;
        break;
    }
    tt::expect(replaced, "sample has a procedure call that can be rewired");
    if (!replaced) return;
    auto graph = impl::MidControlFlow::derive(cyclic);
    tt::expect(bool(graph), "rewired call still has a locally well-formed CFG");
    if (!graph) return;
    cyclic.blocks = std::move(*graph);
    tt::expect(!impl::MidVerifier::verify_export(cyclic),
               "export rejects a cycle added after source call-graph checking");
}

void exported_symbol_reads_stay_in_their_lifetime() {
    auto compiled = facio::compiler::compile(
        "output int result; "
        "{ int left; left = 1; } "
        "{ int right; right = 2; result = right; } present();"
    );
    tt::expect(bool(compiled), "sibling-local source compiles");
    if (!compiled) return;
    auto forged = *compiled;
    const auto symbol_id = [&](std::string_view name) {
        const auto found = std::ranges::find_if(forged.typed.symbols,
            [&](const h::Symbol& symbol) { return symbol.name == name; });
        return static_cast<h::SymbolId>(found - forged.typed.symbols.begin());
    };
    const auto left = symbol_id("left");
    const auto result = symbol_id("result");
    tt::expect(left < forged.typed.symbols.size() &&
               result < forged.typed.symbols.size(),
               "sibling-local sample preserves both binding identities");
    if (left >= forged.typed.symbols.size() ||
        result >= forged.typed.symbols.size()) return;
    bool replaced = false;
    for (auto& statement : forged.typed.statements) {
        const auto* assign = std::get_if<h::Assign>(&statement.node);
        if (!assign || forged.typed.places[assign->target].root != result)
            continue;
        auto* read = std::get_if<h::Read>(&forged.typed.values[assign->value].node);
        if (!read) continue;
        read->symbol = left;
        replaced = true;
        break;
    }
    tt::expect(replaced, "sample has a direct output read to corrupt");
    if (replaced)
        tt::expect(!impl::MidVerifier::verify_export(forged),
                   "export rejects a read from an expired sibling block");
    auto ordered = facio::compiler::compile(
        "output int result; procedure p() { int a; int b = a; result = b; } "
        "p(); present();"
    );
    tt::expect(bool(ordered), "declaration-order source compiles");
    if (!ordered) return;
    auto future_read = *ordered;
    const auto b = std::ranges::find_if(future_read.typed.symbols,
        [](const h::Symbol& symbol) { return symbol.name == "b"; });
    if (b == future_read.typed.symbols.end()) return;
    const auto b_id = static_cast<h::SymbolId>(
        b - future_read.typed.symbols.begin());
    bool changed = false;
    for (const auto& block : future_read.typed.blocks)
        for (const auto& declaration : block.declarations)
            if (declaration.symbol == b_id && declaration.initializer) {
                future_read.typed.values[*declaration.initializer].node = h::Read{b_id};
                changed = true;
            }
    tt::expect(changed, "sample keeps a declaration initializer to corrupt");
    if (changed)
        tt::expect(!impl::MidVerifier::verify_export(future_read),
                   "an initializer cannot read its own not-yet-initialized binding");
}

} // namespace tests

template<> struct jh::test::tiny_test::test<"terminal publication"> :
    jh::test::tiny_test::test_definition<"terminal publication",
        &tests::terminal_publication_is_separate> {};
template<> struct jh::test::tiny_test::test<"nested halt"> :
    jh::test::tiny_test::test_definition<"nested halt",
        &tests::halt_inside_procedure_skips_callers> {};
template<> struct jh::test::tiny_test::test<"fault call path"> :
    jh::test::tiny_test::test_definition<"fault call path",
        &tests::trap_freezes_actual_call_path> {};
template<> struct jh::test::tiny_test::test<"fault clone path"> :
    jh::test::tiny_test::test_definition<"fault clone path",
        &tests::returned_calls_and_into_clones_are_not_fault_frames> {};
template<> struct jh::test::tiny_test::test<"control scope verifier"> :
    jh::test::tiny_test::test_definition<"control scope verifier",
        &tests::control_scope_metadata_is_verified> {};
template<> struct jh::test::tiny_test::test<"borrowed caller suspension"> :
    jh::test::tiny_test::test_definition<"borrowed caller suspension",
        &tests::borrowed_caller_place_survives_suspension> {};
template<> struct jh::test::tiny_test::test<"export call graph and access"> :
    jh::test::tiny_test::test_definition<"export call graph and access",
        &tests::exported_calls_and_readonly_facts_are_rechecked> {};
template<> struct jh::test::tiny_test::test<"export symbol lifetime"> :
    jh::test::tiny_test::test_definition<"export symbol lifetime",
        &tests::exported_symbol_reads_stay_in_their_lifetime> {};
template<> struct jh::test::tiny_test::session<"control exit composed"> :
    jh::test::tiny_test::session_definition<"control exit composed",
        jh::test::tiny_test::test<"terminal publication">,
        jh::test::tiny_test::test<"nested halt">,
        jh::test::tiny_test::test<"fault call path">,
        jh::test::tiny_test::test<"fault clone path">,
        jh::test::tiny_test::test<"control scope verifier">,
        jh::test::tiny_test::test<"borrowed caller suspension">,
        jh::test::tiny_test::test<"export call graph and access">,
        jh::test::tiny_test::test<"export symbol lifetime"> > {};
namespace tests { [[maybe_unused]] const tt::session<"control exit composed"> registered{}; }
