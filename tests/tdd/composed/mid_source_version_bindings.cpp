#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "implementations/lowering/mid_executor.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace h = facio::compiler::domain::typed_ir;
namespace m = facio::compiler::domain::mid_ir;
namespace impl = facio::compiler::implementations;

[[nodiscard]] std::string read_case(std::string_view name) {
    const auto path = std::filesystem::path{FACIO_SOURCE_VERSION_FIXTURES} /
        (std::string{name} + ".facio");
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>{input}, {}};
}

[[nodiscard]] facio::compiler::CompileResult compile_case(std::string_view name) {
    const auto source = read_case(name);
    if (source.empty()) return facio::compiler::CompileFailure{
        facio::compiler::CompileError::internal_error, {}};
    return facio::compiler::compile(source);
}

[[nodiscard]] bool generated_record_preparation(const m::Program& program) {
    for (const auto& instruction : program.code) {
        if (instruction.op != m::Op::execute_assignment) continue;
        const auto* assignment = std::get_if<h::Assign>(
            &program.typed.statements[instruction.operand].node);
        if (!assignment) continue;
        const auto& place = program.typed.places[assignment->target];
        if (place.root < program.typed.symbols.size() &&
            program.typed.symbols[place.root].generated_preparation &&
            place.type < program.typed.types.size() &&
            program.typed.types[place.type].kind == h::TypeKind::record)
            return true;
    }
    return false;
}

void dynamic_source() {
    const auto source = read_case("dynamic-source");
    const auto program = compile_case("dynamic-source");
    tt::expect(bool(program), "dynamic-source compiles through language core");
    if (!program) return;
    bool found = false;
    bool borrowed_original = false;
    bool frozen_index = false;
    bool checked_before_call = false;
    std::size_t source_checks = 0;
    for (const auto& instruction : program->code) {
        if (instruction.op == m::Op::check_places &&
            instruction.operand < program->place_checks.size()) {
            const auto& check = program->place_checks[instruction.operand];
            for (const auto place_id : check.places) {
                if (place_id >= program->typed.places.size()) continue;
                const auto& place = program->typed.places[place_id];
                source_checks += place.root < program->typed.symbols.size() &&
                    program->typed.symbols[place.root].name == "a" &&
                    !place.steps.empty() &&
                    instruction.origin.begin == source.find("a[cursor]") &&
                    instruction.origin.end ==
                        source.find("a[cursor]") + std::string_view{"a[cursor]"}.size();
            }
        }
        if (instruction.op != m::Op::call) continue;
        const auto* call = std::get_if<h::Call>(
            &program->typed.statements[instruction.operand].node);
        if (!call || call->procedure >= program->typed.procedures.size() ||
            !program->typed.procedures[call->procedure].name.starts_with("pick$into$"))
            continue;
        found = true;
        checked_before_call = source_checks == 1;
        if (call->bindings.size() != 1) continue;
        const auto* borrow = std::get_if<h::BorrowArgument>(&call->bindings[0]);
        if (!borrow || borrow->source >= program->typed.places.size()) continue;
        const auto& place = program->typed.places[borrow->source];
        borrowed_original = place.root < program->typed.symbols.size() &&
            program->typed.symbols[place.root].name == "a";
        for (const auto& step : place.steps) {
            const auto* index = std::get_if<h::IndexStep>(&step);
            if (!index || index->index >= program->typed.values.size()) continue;
            const auto* read = std::get_if<h::Read>(
                &program->typed.values[index->index].node);
            frozen_index |= read && read->symbol < program->typed.symbols.size() &&
                program->typed.symbols[read->symbol].generated_preparation &&
                program->typed.types[program->typed.symbols[read->symbol].type].kind ==
                    h::TypeKind::int32;
        }
    }
    tt::expect(found && checked_before_call && borrowed_original && frozen_index &&
               !generated_record_preparation(*program),
               "dynamic source checks and freezes one selector, then borrows original Pair");
}

void dynamic_target() {
    const auto program = compile_case("dynamic-target");
    tt::expect(bool(program), "dynamic-target compiles through language core");
    if (!program) return;
    bool checked = false;
    bool output_call = false;
    for (const auto& instruction : program->code) {
        if (instruction.op == m::Op::check_places &&
            instruction.operand < program->place_checks.size())
            for (const auto place_id : program->place_checks[instruction.operand].places)
                if (place_id < program->typed.places.size()) {
                    const auto& place = program->typed.places[place_id];
                    checked |= place.root < program->typed.symbols.size() &&
                        program->typed.symbols[place.root].name == "a" &&
                        !place.steps.empty();
                }
        if (instruction.op != m::Op::call) continue;
        const auto* call = std::get_if<h::Call>(
            &program->typed.statements[instruction.operand].node);
        output_call |= call && call->procedure < program->typed.procedures.size() &&
            program->typed.procedures[call->procedure].name.starts_with("put$into$") &&
            call->bindings.empty();
    }
    tt::expect(checked && output_call && !generated_record_preparation(*program),
               "pure output freezes the target without reading its old value");
}

void dynamic_overlap() {
    const auto program = compile_case("dynamic-overlap");
    tt::expect(bool(program), "dynamic-overlap compiles through language core");
    if (!program) return;
    bool snapshot = false;
    for (const auto& instruction : program->code) {
        if (instruction.op != m::Op::call) continue;
        const auto* call = std::get_if<h::Call>(
            &program->typed.statements[instruction.operand].node);
        if (!call || call->procedure >= program->typed.procedures.size() ||
            !program->typed.procedures[call->procedure].name.starts_with("update$into$") ||
            call->bindings.size() != 1) continue;
        snapshot = std::holds_alternative<h::SnapshotArgument>(call->bindings[0]);
    }
    tt::expect(snapshot, "potentially overlapping output preserves the call-time Pair");
}

void relay_proof() {
    const auto program = compile_case("relay-proof");
    tt::expect(bool(program), "relay-proof compiles through language core");
    if (!program) return;
    bool outer_snapshot = false;
    bool inner_borrow = false;
    for (const auto& instruction : program->code) {
        if (instruction.op != m::Op::call) continue;
        const auto* call = std::get_if<h::Call>(
            &program->typed.statements[instruction.operand].node);
        if (!call || call->procedure >= program->typed.procedures.size() ||
            call->bindings.size() != 1) continue;
        const auto& name = program->typed.procedures[call->procedure].name;
        outer_snapshot |= name == "relay" &&
            std::holds_alternative<h::SnapshotArgument>(call->bindings[0]);
        if (name == "sink") {
            const auto* borrow = std::get_if<h::BorrowArgument>(&call->bindings[0]);
            inner_borrow |= borrow && borrow->source < program->typed.places.size() &&
                program->typed.places[borrow->source].root < program->typed.symbols.size() &&
                program->typed.symbols[program->typed.places[borrow->source].root].name == "q";
        }
    }
    tt::expect(outer_snapshot && inner_borrow,
               "relay snapshots g once and sink borrows the captured formal");
}

struct MidTrace {
    std::vector<std::int32_t> frames;
    std::vector<char> events;
    std::optional<impl::MidExecutionError> error;
    facio::compiler::domain::SourceSpan fault{};
    bool halted = false;
};

[[nodiscard]] std::optional<MidTrace> replay_mid(
    const m::Program& program, std::int32_t sample, std::uint64_t budget) {
    const auto found = std::ranges::find_if(program.typed.symbols,
        [](const h::Symbol& symbol) { return symbol.name == "sample"; });
    if (found == program.typed.symbols.end()) return std::nullopt;
    const auto symbol = static_cast<h::SymbolId>(
        found - program.typed.symbols.begin());
    auto machine = impl::MidExecutor::load(m::Program{program});
    if (!machine || !machine->submit_input(symbol, {found->type, sample}))
        return std::nullopt;
    MidTrace trace;
    for (std::size_t turn = 0; turn < 1'000'000; ++turn) {
        const auto event = machine->run(budget);
        if (!event) {
            trace.error = event.error();
            if (const auto trap = machine->last_trap()) trace.fault = trap->source;
            return trace;
        }
        if (*event == impl::MidExecutionState::budget_exhausted) continue;
        if (*event == impl::MidExecutionState::yielded) {
            trace.events.push_back('Y');
        } else if (*event == impl::MidExecutionState::presented) {
            const auto& outputs = machine->last_snapshot().outputs;
            if (outputs.size() != 1) return std::nullopt;
            trace.events.push_back('P');
            trace.frames.push_back(outputs[0].second.scalar);
        } else if (*event == impl::MidExecutionState::halted) {
            trace.events.push_back('H');
            trace.halted = true;
            return trace;
        } else return std::nullopt;
    }
    return std::nullopt;
}

void divisor_versions() {
    for (const std::string_view name : {"divisor-into", "divisor-dead"}) {
        const auto source = read_case(name);
        const auto program = compile_case(name);
        tt::expect(bool(program), std::string{name} + " compiles");
        if (!program) continue;
        const auto begin = source.find("8 / d");
        for (const auto budget : {1ULL, 7ULL, 1'000'000ULL}) {
            const auto zero = replay_mid(*program, 0, budget);
            tt::expect(zero && zero->error == impl::MidExecutionError::division_by_zero &&
                       zero->frames.empty() && zero->fault.begin == begin &&
                       zero->fault.end == begin + 5,
                       std::string{name} + " retains runtime divide fault");
            const auto two = replay_mid(*program, 2, budget);
            const auto expected = name == "divisor-dead" ? 99 : 4;
            tt::expect(two && !two->error && two->halted &&
                       two->frames == std::vector<std::int32_t>{expected} &&
                       two->events == std::vector<char>{'P', 'H'},
                       std::string{name} + " uses the post-into value");
        }
    }
}

void divisor_reentry() {
    const auto source = read_case("divisor-reentry");
    const auto program = compile_case("divisor-reentry");
    tt::expect(bool(program), "divisor-reentry compiles");
    if (!program) return;
    const auto begin = source.find("8 / d");
    for (const auto budget : {1ULL, 7ULL, 1'000'000ULL}) {
        const auto trace = replay_mid(*program, 0, budget);
        tt::expect(trace && trace->frames == std::vector<std::int32_t>{8} &&
                   trace->events == std::vector<char>{'P'} &&
                   trace->error == impl::MidExecutionError::division_by_zero &&
                   trace->fault.begin == begin && trace->fault.end == begin + 5,
                   "each scope entry computes its own divisor version");
    }
}

void bounds_before_zero() {
    const auto source = read_case("bounds-zero");
    const auto program = compile_case("bounds-zero");
    tt::expect(bool(program), "bounds-zero compiles");
    if (!program) return;
    const auto begin = source.find("a[sample + 1]");
    for (const auto budget : {1ULL, 7ULL, 1'000'000ULL}) {
        for (const std::int32_t sample : {
             std::numeric_limits<std::int32_t>::min(), -1, 0,
             std::numeric_limits<std::int32_t>::max()}) {
            const auto trace = replay_mid(*program, sample, budget);
            const bool valid_index = sample == -1;
            tt::expect(trace && trace->frames.empty() && trace->events.empty() &&
                       trace->error == (valid_index
                           ? impl::MidExecutionError::division_by_zero
                           : impl::MidExecutionError::array_bounds) &&
                       trace->fault.begin == begin &&
                       trace->fault.end == begin + (valid_index ? 17 : 13),
                       "bounds fault precedes divide fault at source-derived intervals");
        }
    }
}
} // namespace tests

#define FACIO_SOURCE_VERSION_CASE(label, function) \
    template<> struct jh::test::tiny_test::test<label> : \
        jh::test::tiny_test::test_definition<label, &tests::function> {};
FACIO_SOURCE_VERSION_CASE("dynamic source binding", dynamic_source)
FACIO_SOURCE_VERSION_CASE("dynamic target binding", dynamic_target)
FACIO_SOURCE_VERSION_CASE("dynamic overlap binding", dynamic_overlap)
FACIO_SOURCE_VERSION_CASE("relay source binding", relay_proof)
FACIO_SOURCE_VERSION_CASE("into divisor versions", divisor_versions)
FACIO_SOURCE_VERSION_CASE("scope divisor reentry", divisor_reentry)
FACIO_SOURCE_VERSION_CASE("bounds before zero", bounds_before_zero)
#undef FACIO_SOURCE_VERSION_CASE

template<> struct jh::test::tiny_test::session<"Mid IR source version bindings"> :
    jh::test::tiny_test::session_definition<"Mid IR source version bindings",
        jh::test::tiny_test::test<"dynamic source binding">,
        jh::test::tiny_test::test<"dynamic target binding">,
        jh::test::tiny_test::test<"dynamic overlap binding">,
        jh::test::tiny_test::test<"relay source binding">,
        jh::test::tiny_test::test<"into divisor versions">,
        jh::test::tiny_test::test<"scope divisor reentry">,
        jh::test::tiny_test::test<"bounds before zero"> > {};
namespace tests {
[[maybe_unused]] const tt::session<"Mid IR source version bindings"> registered{};
}
