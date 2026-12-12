#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "implementations/lowering/mid_verifier.hpp"
#include "implementations/lowering/mid_executor.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace h = facio::compiler::domain::typed_ir;
namespace m = facio::compiler::domain::mid_ir;

void private_pair_actuals_keep_original_provenance() {
    std::ifstream input(std::string{FACIO_CONTRACT_FIXTURES_PATH} +
                        "/pairs.facio");
    tt::expect(bool(input), "private-record source fixture opens");
    if (!input) return;
    const std::string source{std::istreambuf_iterator<char>{input}, {}};
    auto program = facio::compiler::compile(source);
    tt::expect(bool(program), "private-record source reaches public Mid IR");
    if (!program) return;
    std::set<std::string> borrowed_roots;
    std::size_t borrowed_sources = 0;
    for (const auto& instruction : program->code) {
        if (instruction.op != m::Op::call) continue;
        const auto* call = std::get_if<h::Call>(
            &program->typed.statements[instruction.operand].node);
        if (!call) continue;
        for (const auto& binding : call->bindings) {
            const auto* borrow = std::get_if<h::BorrowArgument>(&binding);
            if (!borrow || borrow->source >= program->typed.places.size()) continue;
            const auto root = program->typed.places[borrow->source].root;
            if (root >= program->typed.symbols.size()) continue;
            const auto& name = program->typed.symbols[root].name;
            if (name == "a" || name == "b") {
                ++borrowed_sources;
                borrowed_roots.insert(name);
            }
        }
    }
    tt::expect(borrowed_sources == 2 &&
               borrowed_roots == std::set<std::string>{"a", "b"},
               "both private records borrow their own original caller roots");
    const auto copied_pair_to_temp = std::ranges::any_of(program->code,
        [&](const m::Instruction& instruction) {
            if (instruction.op != m::Op::execute_assignment) return false;
            const auto* assignment = std::get_if<h::Assign>(
                &program->typed.statements[instruction.operand].node);
            if (!assignment) return false;
            const auto target = program->typed.places[assignment->target].root;
            if (program->typed.symbols[target].name.rfind("$into$", 0) != 0)
                return false;
            const auto kind = program->typed.types[
                program->typed.symbols[target].type].kind;
            return kind == h::TypeKind::record;
        });
    tt::expect(!copied_pair_to_temp,
               "the generated preparation does not copy a borrowed whole record");
}

void exported_calls_have_one_executable_binding_sequence() {
    std::ifstream input(std::string{FACIO_CONTRACT_FIXTURES_PATH} +
                        "/pairs.facio");
    tt::expect(bool(input), "binding source fixture opens");
    if (!input) return;
    const std::string source{std::istreambuf_iterator<char>{input}, {}};
    auto program = facio::compiler::compile(source);
    tt::expect(bool(program), "binding source compiles");
    if (!program) return;
    std::size_t calls = 0;
    for (const auto& instruction : program->code) {
        if (instruction.op != m::Op::call) continue;
        const auto* call = std::get_if<h::Call>(
            &program->typed.statements[instruction.operand].node);
        tt::expect(call != nullptr, "call instruction has a call statement");
        if (!call) continue;
        ++calls;
        tt::expect(call->procedure < program->typed.procedures.size() &&
                   call->bindings.size() ==
                       program->typed.procedures[call->procedure].parameters.size(),
                   "one ordered binding exists for every ordinary formal");
        tt::expect(call->arguments.empty(),
                   "final public call has no second executable argument list");
    }
    tt::expect(calls >= 2, "the witness retains multiple call sites");
    tt::expect(std::ranges::all_of(program->typed.statements,
        [](const h::Statement& statement) {
            const auto* call = std::get_if<h::Call>(&statement.node);
            return !call || call->arguments.empty();
        }), "no retained public call statement carries executable source arguments");
}

void verifier_rejects_borrow_across_bound_output_write() {
    auto program = facio::compiler::compile(
        "output int result; "
        "procedure put(const int value, into int dst) { "
        "dst = 9; result = value; } "
        "{ int x = 3; put(x, x); present(); }");
    tt::expect(bool(program), "overlapping value and output source compiles");
    if (!program) return;
    const auto local = std::ranges::find_if(program->typed.symbols,
        [](const h::Symbol& symbol) { return symbol.name == "x"; });
    tt::expect(local != program->typed.symbols.end(), "caller-local source survives");
    if (local == program->typed.symbols.end()) return;
    const auto root = static_cast<h::SymbolId>(local - program->typed.symbols.begin());
    const auto source = local->source;
    const auto place = static_cast<h::PlaceId>(program->typed.places.size());
    program->typed.places.push_back({root, {}, local->type, false, source});
    bool changed = false;
    for (const auto& instruction : program->code) {
        if (instruction.op != m::Op::call) continue;
        auto* call = std::get_if<h::Call>(
            &program->typed.statements[instruction.operand].node);
        if (!call || call->bindings.size() != 1 ||
            !std::holds_alternative<h::SnapshotArgument>(call->bindings[0]))
            continue;
        call->bindings[0] = h::BorrowArgument{place, source};
        changed = true;
        break;
    }
    tt::expect(changed, "the mutation replaces one required snapshot with a borrow");
    if (!changed) return;
    tt::expect(bool(facio::compiler::implementations::MidVerifier::verify_export(*program)),
               "the mutated source remains structurally readable");
    const auto verified =
        facio::compiler::implementations::MidVerifier::verify_final_export(*program);
    tt::expect(!verified && verified.error() ==
               facio::compiler::CompileError::invalid_semantic_ast,
               "final verifier rejects a borrow invalidated by an into write");
}

void stable_global_and_frozen_index_use_borrow_bindings() {
    const auto global = facio::compiler::compile(
        "int stable = 5; output int seen; "
        "procedure observe(const int value) { yield(); seen = value; } "
        "observe(stable); present();");
    tt::expect(bool(global), "stable global call compiles");
    if (global) {
        bool borrowed = false;
        for (const auto& instruction : global->code) {
            if (instruction.op != m::Op::call) continue;
            const auto* call = std::get_if<h::Call>(
                &global->typed.statements[instruction.operand].node);
            if (!call) continue;
            for (const auto& binding : call->bindings) {
                const auto* source = std::get_if<h::BorrowArgument>(&binding);
                if (!source) continue;
                const auto root = global->typed.places[source->source].root;
                borrowed |= global->typed.symbols[root].name == "stable";
            }
        }
        tt::expect(borrowed,
                   "a global with no callee writes is borrowed across yield");
    }

    auto indexed = facio::compiler::compile(
        "int i; output int seen; "
        "procedure observe(const int value) { i = 1; seen = value; } "
        "{ int slots[2]; slots[0] = 7; slots[1] = 9; "
        "i = 0; observe(slots[i]); present(); }");
    tt::expect(bool(indexed), "dynamic element call compiles");
    if (!indexed) return;
    bool frozen = false;
    for (const auto& instruction : indexed->code) {
        if (instruction.op != m::Op::call) continue;
        const auto* call = std::get_if<h::Call>(
            &indexed->typed.statements[instruction.operand].node);
        if (!call) continue;
        for (const auto& binding : call->bindings) {
            const auto* source = std::get_if<h::BorrowArgument>(&binding);
            if (!source) continue;
            const auto& place = indexed->typed.places[source->source];
            frozen |= indexed->typed.symbols[place.root].name == "slots" &&
                      place.steps.size() == 1 &&
                      std::holds_alternative<h::IndexStep>(place.steps.front());
        }
    }
    tt::expect(frozen, "the dynamic element path is frozen as a borrow at the call");
    auto machine = facio::compiler::implementations::MidExecutor::load(
        std::move(*indexed));
    tt::expect(bool(machine), "frozen element program loads");
    if (!machine) return;
    auto event = machine->run(100'000);
    tt::expect(event && *event ==
                   facio::compiler::implementations::MidExecutionState::presented &&
               machine->last_snapshot().outputs.size() == 1 &&
               machine->last_snapshot().outputs[0].second.scalar == 7,
               "changing the selector in the callee leaves the captured element intact");
}

void borrowed_unused_actual_keeps_first_fault() {
    constexpr std::string_view source =
        "struct Request { int i; int d; }; input Request request; "
        "output int seen; "
        "procedure ignore(const int value, const int other) { seen = 1; } "
        "{ int slots[2]; ignore(slots[request.i], 1 / request.d); "
        "present(); }";
    auto program = facio::compiler::compile(source);
    tt::expect(bool(program), "fault-order borrow source compiles");
    if (!program) return;
    const auto input = std::ranges::find_if(program->typed.symbols,
        [](const h::Symbol& symbol) {
            return symbol.kind == h::SymbolKind::input;
        });
    tt::expect(input != program->typed.symbols.end(), "request input exists");
    if (input == program->typed.symbols.end()) return;
    const auto id = static_cast<h::SymbolId>(input - program->typed.symbols.begin());
    const auto request_type = input->type;
    for (const auto [index, divisor, reason] : {
             std::tuple{2, 0, facio::compiler::implementations::MidExecutionError::array_bounds},
             std::tuple{0, 0, facio::compiler::implementations::MidExecutionError::division_by_zero}}) {
        auto machine = facio::compiler::implementations::MidExecutor::load(
            facio::compiler::domain::mid_ir::Program{*program});
        tt::expect(bool(machine), "fault-order Mid IR loads");
        if (!machine) continue;
        facio::compiler::domain::mid_ir::ConstantValue request{request_type};
        request.fields.emplace_back("i",
            facio::compiler::domain::mid_ir::ConstantValue{0, index});
        request.fields.emplace_back("d",
            facio::compiler::domain::mid_ir::ConstantValue{0, divisor});
        auto accepted = machine->submit_input(id, std::move(request));
        tt::expect(bool(accepted), "complete request input is accepted");
        if (!accepted) continue;
        const auto event = machine->run(100'000);
        tt::expect(!event && event.error() == reason &&
                   machine->last_snapshot().outputs.empty() &&
                   machine->last_trap() &&
                   machine->last_trap()->source.end >
                       machine->last_trap()->source.begin,
                   "an unused borrowed actual retains the first source fault");
    }
}

void input_binding_respects_latch_boundaries() {
    struct Case {
        std::string_view body;
        bool borrow;
    };
    for (const auto& witness : {
             Case{"yield(); seen = value;", true},
             Case{"present(); seen = value;", false},
             Case{"seen = value; present();", true},
             Case{"wait_input(); seen = value;", false},
             Case{"int n = 0; while (n < 2) { seen = value; present(); n += 1; }", false}}) {
        const std::string source =
            "input int sample; output int seen; "
            "procedure observe(const int value) { " + std::string{witness.body} +
            " } observe(sample); present();";
        auto program = facio::compiler::compile(source);
        tt::expect(bool(program), "input boundary witness compiles");
        if (!program) continue;
        bool observed = false;
        for (const auto& instruction : program->code) {
            if (instruction.op != m::Op::call) continue;
            const auto* call = std::get_if<h::Call>(
                &program->typed.statements[instruction.operand].node);
            if (!call || call->bindings.size() != 1) continue;
            observed = true;
            tt::expect(std::holds_alternative<h::BorrowArgument>(call->bindings[0]) ==
                           witness.borrow,
                       "input binding follows its last read and latch boundary");
        }
        tt::expect(observed, "input boundary witness has a retained call");
    }
}

void final_verifier_rejects_input_borrow_past_latch() {
    auto program = facio::compiler::compile(
        "input int sample; output int seen; "
        "procedure observe(const int value) { present(); seen = value; } "
        "observe(sample); present();");
    tt::expect(bool(program), "input latch mutation source compiles");
    if (!program) return;
    const auto input = std::ranges::find_if(program->typed.symbols,
        [](const h::Symbol& symbol) { return symbol.name == "sample"; });
    tt::expect(input != program->typed.symbols.end(), "input root survives");
    if (input == program->typed.symbols.end()) return;
    const auto root = static_cast<h::SymbolId>(input - program->typed.symbols.begin());
    const auto place = static_cast<h::PlaceId>(program->typed.places.size());
    program->typed.places.push_back({root, {}, input->type, false, input->source});
    bool changed = false;
    for (const auto& instruction : program->code) {
        if (instruction.op != m::Op::call) continue;
        auto* call = std::get_if<h::Call>(
            &program->typed.statements[instruction.operand].node);
        if (!call || call->bindings.size() != 1 ||
            !std::holds_alternative<h::SnapshotArgument>(call->bindings[0]))
            continue;
        call->bindings[0] = h::BorrowArgument{place, input->source};
        changed = true;
        break;
    }
    tt::expect(changed, "input snapshot is replaced by an unsafe borrow");
    if (!changed) return;
    const auto checked =
        facio::compiler::implementations::MidVerifier::verify_final_export(*program);
    tt::expect(!checked &&
                   checked.error() == facio::compiler::CompileError::invalid_semantic_ast,
               "final export independently rejects an input version changed before the read");
}

void mixed_call_borrows_only_the_independent_source() {
    auto program = facio::compiler::compile(
        "input int sample; output int result; "
        "procedure combine(const int a, const int b, into int dst) { "
        "dst = 9; result = a + b; } "
        "{ int left = 2; int right = sample; "
        "combine(left, right, left); result = left; present(); }");
    tt::expect(bool(program), "mixed borrow and snapshot source compiles");
    if (!program) return;
    bool found = false;
    for (const auto& instruction : program->code) {
        if (instruction.op != m::Op::call) continue;
        const auto* call = std::get_if<h::Call>(
            &program->typed.statements[instruction.operand].node);
        if (!call || call->bindings.size() != 2) continue;
        const auto* borrow = std::get_if<h::BorrowArgument>(&call->bindings[1]);
        if (!borrow || borrow->source >= program->typed.places.size()) continue;
        const auto root = program->typed.places[borrow->source].root;
        if (root >= program->typed.symbols.size() ||
            program->typed.symbols[root].name != "right") continue;
        found = true;
        tt::expect(std::holds_alternative<h::SnapshotArgument>(call->bindings[0]),
                   "a value read after its into destination is written keeps a snapshot");
    }
    tt::expect(found, "the independent argument borrows its original caller object");
}

void global_binding_uses_last_read_on_every_loop_path() {
    struct Case { std::string_view body; bool borrow; };
    for (const auto& witness : {
             Case{"seen = value; stable = 6;", true},
             Case{"stable = 6; seen = value;", false},
             Case{"int n = 0; while (n < 2) { seen = value; "
                  "stable = 6; n += 1; }", false}}) {
        const std::string source =
            "int stable = 5; output int seen; "
            "procedure observe(const int value) { " +
            std::string{witness.body} + " } "
            "observe(stable); present();";
        auto program = facio::compiler::compile(source);
        tt::expect(bool(program), "global read/write ordering witness compiles");
        if (!program) continue;
        bool observed = false;
        for (const auto& instruction : program->code) {
            if (instruction.op != m::Op::call) continue;
            const auto* call = std::get_if<h::Call>(
                &program->typed.statements[instruction.operand].node);
            if (!call || call->bindings.size() != 1) continue;
            observed = true;
            tt::expect(std::holds_alternative<h::BorrowArgument>(call->bindings[0]) ==
                           witness.borrow,
                       "global source remains stable through the last reachable formal read");
        }
        tt::expect(observed, "global read/write witness retains a call");
    }
}

void independent_fields_of_one_private_record_remain_borrowable() {
    auto program = facio::compiler::compile(
        "struct Pair { int x; int y; }; output int seen; "
        "procedure change(const int value, into int dst) { "
        "dst = 9; seen = value; } "
        "{ Pair pair; pair.x = 3; pair.y = 4; "
        "change(pair.x, pair.y); present(); }");
    tt::expect(bool(program), "independent-field source compiles");
    if (!program) return;
    bool found = false;
    for (const auto& instruction : program->code) {
        if (instruction.op != m::Op::call) continue;
        const auto* call = std::get_if<h::Call>(
            &program->typed.statements[instruction.operand].node);
        if (!call || call->bindings.size() != 1) continue;
        const auto* borrow = std::get_if<h::BorrowArgument>(&call->bindings[0]);
        if (!borrow || borrow->source >= program->typed.places.size()) continue;
        const auto& source = program->typed.places[borrow->source];
        found |= program->typed.symbols[source.root].name == "pair" &&
                 source.steps.size() == 1 &&
                 std::holds_alternative<h::FieldStep>(source.steps.front()) &&
                 std::get<h::FieldStep>(source.steps.front()).name == "x";
    }
    tt::expect(found, "a write to pair.y does not force a snapshot of pair.x");
    auto machine = facio::compiler::implementations::MidExecutor::load(
        std::move(*program));
    tt::expect(bool(machine), "independent-field Mid IR loads");
    if (!machine) return;
    const auto event = machine->run(100'000);
    tt::expect(event &&
                   *event == facio::compiler::implementations::MidExecutionState::presented &&
                   machine->last_snapshot().outputs.size() == 1 &&
                   machine->last_snapshot().outputs[0].second.scalar == 3,
               "writing pair.y preserves the borrowed value of pair.x");
}

void known_distinct_elements_remain_borrowable() {
    auto program = facio::compiler::compile(
        "int slots[2]; output int seen; "
        "procedure change(const int value) { slots[1] = 9; seen = value; } "
        "slots[0] = 3; change(slots[0]); present();");
    tt::expect(bool(program), "distinct constant-index source compiles");
    if (!program) return;
    bool borrowed = false;
    for (const auto& instruction : program->code) {
        if (instruction.op != m::Op::call) continue;
        const auto* call = std::get_if<h::Call>(
            &program->typed.statements[instruction.operand].node);
        if (!call || call->bindings.size() != 1) continue;
        const auto* binding = std::get_if<h::BorrowArgument>(&call->bindings[0]);
        if (!binding || binding->source >= program->typed.places.size()) continue;
        const auto& source = program->typed.places[binding->source];
        borrowed |= program->typed.symbols[source.root].name == "slots" &&
                    source.steps.size() == 1 &&
                    std::holds_alternative<h::IndexStep>(source.steps.front());
    }
    tt::expect(borrowed, "a write to slots[1] preserves a borrow of slots[0]");

    auto uncertain = facio::compiler::compile(
        "input int selector; int slots[2]; output int seen; "
        "procedure change(const int value) { slots[1] = 9; seen = value; } "
        "slots[0] = 3; slots[1] = 4; "
        "change(slots[selector]); present();");
    tt::expect(bool(uncertain), "uncertain-index source compiles");
    if (!uncertain) return;
    bool kept_snapshot = false;
    for (const auto& instruction : uncertain->code) {
        if (instruction.op != m::Op::call) continue;
        const auto* call = std::get_if<h::Call>(
            &uncertain->typed.statements[instruction.operand].node);
        kept_snapshot |= call && call->bindings.size() == 1 &&
            std::holds_alternative<h::SnapshotArgument>(call->bindings[0]);
    }
    tt::expect(kept_snapshot,
               "a dynamic selector that may name the written element keeps a snapshot");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"private record binding provenance"> :
    jh::test::tiny_test::test_definition<"private record binding provenance",
        &tests::private_pair_actuals_keep_original_provenance> {};
template<> struct jh::test::tiny_test::test<"authoritative final call bindings"> :
    jh::test::tiny_test::test_definition<"authoritative final call bindings",
        &tests::exported_calls_have_one_executable_binding_sequence> {};
template<> struct jh::test::tiny_test::test<"reject invalidated borrow"> :
    jh::test::tiny_test::test_definition<"reject invalidated borrow",
        &tests::verifier_rejects_borrow_across_bound_output_write> {};
template<> struct jh::test::tiny_test::test<"stable and frozen sources"> :
    jh::test::tiny_test::test_definition<"stable and frozen sources",
        &tests::stable_global_and_frozen_index_use_borrow_bindings> {};
template<> struct jh::test::tiny_test::test<"borrow fault order"> :
    jh::test::tiny_test::test_definition<"borrow fault order",
        &tests::borrowed_unused_actual_keeps_first_fault> {};
template<> struct jh::test::tiny_test::test<"input latch borrow boundaries"> :
    jh::test::tiny_test::test_definition<"input latch borrow boundaries",
        &tests::input_binding_respects_latch_boundaries> {};
template<> struct jh::test::tiny_test::test<"reject stale input borrow"> :
    jh::test::tiny_test::test_definition<"reject stale input borrow",
        &tests::final_verifier_rejects_input_borrow_past_latch> {};
template<> struct jh::test::tiny_test::test<"mixed snapshot and borrow"> :
    jh::test::tiny_test::test_definition<"mixed snapshot and borrow",
        &tests::mixed_call_borrows_only_the_independent_source> {};
template<> struct jh::test::tiny_test::test<"global last-read stability"> :
    jh::test::tiny_test::test_definition<"global last-read stability",
        &tests::global_binding_uses_last_read_on_every_loop_path> {};
template<> struct jh::test::tiny_test::test<"independent record fields"> :
    jh::test::tiny_test::test_definition<"independent record fields",
        &tests::independent_fields_of_one_private_record_remain_borrowable> {};
template<> struct jh::test::tiny_test::test<"distinct array elements"> :
    jh::test::tiny_test::test_definition<"distinct array elements",
        &tests::known_distinct_elements_remain_borrowable> {};
template<> struct jh::test::tiny_test::session<"Mid borrow contract"> :
    jh::test::tiny_test::session_definition<"Mid borrow contract",
        jh::test::tiny_test::test<"private record binding provenance">,
        jh::test::tiny_test::test<"authoritative final call bindings">,
        jh::test::tiny_test::test<"reject invalidated borrow">,
        jh::test::tiny_test::test<"stable and frozen sources">,
        jh::test::tiny_test::test<"borrow fault order">,
        jh::test::tiny_test::test<"input latch borrow boundaries">,
        jh::test::tiny_test::test<"reject stale input borrow">,
        jh::test::tiny_test::test<"mixed snapshot and borrow">,
        jh::test::tiny_test::test<"global last-read stability">,
        jh::test::tiny_test::test<"independent record fields">,
        jh::test::tiny_test::test<"distinct array elements"> > {};
namespace tests { [[maybe_unused]] const tt::session<"Mid borrow contract"> registered{}; }
