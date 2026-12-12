#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "implementations/lowering/mid_executor.hpp"
#include "implementations/lowering/mid_projection_simplifier.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace h = facio::compiler::domain::typed_ir;
namespace m = facio::compiler::domain::mid_ir;
namespace impl = facio::compiler::implementations;

void table_projection(std::uint32_t length) {
    const auto source = "const int table[" + std::to_string(length) +
        "] = [7; " + std::to_string(length) +
        "]; input int index; output int result; "
        "result = table[index]; present();";
    auto program = facio::compiler::compile(source);
    tt::expect(bool(program), "constant aggregate source compiles to final Mid IR");
    if (!program) return;
    const auto found = std::ranges::find_if(program->typed.symbols,
        [](const h::Symbol& item) { return item.name == "table"; });
    tt::expect(found != program->typed.symbols.end(),
               "materialized table remains a single constant root");
    if (found == program->typed.symbols.end()) return;
    const auto table = static_cast<h::SymbolId>(
        found - program->typed.symbols.begin());
    const auto table_type = found->type;
    tt::expect(table < program->constants.size() &&
               program->constants[table] &&
               program->constants[table]->elements.size() == length,
               "the constant has all elements and no runtime table generator");
    const auto whole_reads = std::ranges::count_if(program->typed.values,
        [&](const h::Value& value) {
            const auto* read = std::get_if<h::Read>(&value.node);
            return read && read->symbol == table;
        });
    const auto projected = std::ranges::count_if(program->typed.values,
        [&](const h::Value& value) {
            const auto* read = std::get_if<h::ProjectedRead>(&value.node);
            return read && read->root == table &&
                read->steps.size() == 1 &&
                std::holds_alternative<h::IndexStep>(read->steps[0]) &&
                program->typed.types[value.type].kind == h::TypeKind::int32;
        });
    const auto aggregate_temporaries = std::ranges::count_if(
        program->typed.values,
        [&](const h::Value& value) { return value.type == table_type; });
    tt::expect(whole_reads == 0 && aggregate_temporaries == 0 &&
               projected == 1,
               "final Mid IR has one checked scalar read and zero table-sized temporaries");
    const auto input = std::ranges::find_if(program->typed.symbols,
        [](const h::Symbol& item) { return item.kind == h::SymbolKind::input; });
    tt::expect(input != program->typed.symbols.end(), "index input remains bound");
    if (input == program->typed.symbols.end()) return;
    const auto input_id = static_cast<h::SymbolId>(
        input - program->typed.symbols.begin());
    const auto input_type = input->type;
    auto machine = impl::MidExecutor::load(std::move(*program));
    tt::expect(bool(machine), "optimized Mid IR loads without a target backend");
    if (!machine) return;
    auto submitted = machine->submit_input(input_id,
        m::ConstantValue{input_type, 3});
    tt::expect(bool(submitted), "dynamic index input is accepted");
    if (!submitted) return;
    auto event = machine->run(10'000);
    tt::expect(event && *event == impl::MidExecutionState::presented &&
               machine->last_snapshot().outputs.size() == 1 &&
               machine->last_snapshot().outputs[0].second.scalar == 7,
               "direct projected read publishes the expected scalar");
    auto reset = machine->reset();
    tt::expect(bool(reset), "optimized program resets for bounds regression");
    if (!reset) return;
    submitted = machine->submit_input(input_id,
        m::ConstantValue{input_type, static_cast<std::int32_t>(length)});
    tt::expect(bool(submitted), "out-of-range index input is accepted by the host");
    if (!submitted) return;
    event = machine->run(10'000);
    tt::expect(!event && event.error() == impl::MidExecutionError::array_bounds &&
               machine->last_snapshot().outputs.empty(),
               "direct projection retains the bounds fault before publication");
    tt::expect(machine->last_trap() &&
               machine->last_trap()->source.end >
                   machine->last_trap()->source.begin,
               "bounds fault keeps a nonempty source interval");
}

void table_sizes() {
    table_projection(8);
    table_projection(1536);
    table_projection(4096);
}

void nested_record_and_array_projection() {
    auto program = facio::compiler::compile(
        "struct Vec2 { int x; int y; }; "
        "struct Ball { Vec2 position; int radius; }; "
        "struct Frame { Ball ball; int bricks[50]; int game_status; }; "
        "input Frame frame; output int result; int index = 3; "
        "result = frame.ball.position.x + frame.bricks[index] + "
        "frame.game_status; present();"
    );
    tt::expect(bool(program), "nested projection source compiles to Mid IR");
    if (!program) return;
    const auto aggregate_values = std::ranges::count_if(program->typed.values,
        [&](const h::Value& value) {
            const auto& type = program->typed.types[value.type];
            return type.kind == h::TypeKind::record ||
                   type.kind == h::TypeKind::array;
        });
    const auto scalar_paths = std::ranges::count_if(program->typed.values,
        [](const h::Value& value) {
            return std::holds_alternative<h::ProjectedRead>(value.node);
        });
    tt::expect(aggregate_values == 0 && scalar_paths == 3,
               "Frame, Ball, Vec2 and bricks intermediates are absent from final Mid IR");
}

void consteval_table_folds_fixed_indices() {
    auto program = facio::compiler::compile(
        "consteval function int[1536] make_table() { "
        "int cells[1536]; int i = 0; "
        "while (i < 1536) { cells[i] = i; i += 1; } return cells; } "
        "const int table[1536] = make_table(); output int result; "
        "result = table[0] + table[1535]; present();"
    );
    tt::expect(bool(program), "Consteval aggregate source compiles");
    if (!program) return;
    const auto found = std::ranges::find_if(program->typed.symbols,
        [](const h::Symbol& item) { return item.name == "table"; });
    tt::expect(found != program->typed.symbols.end(),
               "Consteval result retains one constant root");
    if (found == program->typed.symbols.end()) return;
    const auto table = static_cast<h::SymbolId>(
        found - program->typed.symbols.begin());
    tt::expect(table < program->constants.size() &&
               program->constants[table] &&
               program->constants[table]->elements.size() == 1536 &&
               program->consteval_code.empty() &&
               program->typed.consteval_functions.empty(),
               "complete table is materialized with no runtime generator");
    const auto folded = std::ranges::count_if(program->typed.values,
        [](const h::Value& value) {
            return std::holds_alternative<h::MaterializedScalar>(value.node);
        });
    const auto table_reads = std::ranges::count_if(program->typed.values,
        [&](const h::Value& value) {
            if (const auto* read = std::get_if<h::Read>(&value.node))
                return read->symbol == table;
            if (const auto* read = std::get_if<h::ProjectedRead>(&value.node))
                return read->root == table;
            return false;
        });
    tt::expect(folded >= 1 && table_reads == 0,
               "fixed table indices and their parent may collapse to one scalar without table reads");
    auto machine = impl::MidExecutor::load(std::move(*program));
    tt::expect(bool(machine), "folded Consteval program loads in MidExecutor");
    if (!machine) return;
    auto event = machine->run(10'000);
    tt::expect(event && *event == impl::MidExecutionState::presented &&
               machine->last_snapshot().outputs.size() == 1 &&
               machine->last_snapshot().outputs[0].second.scalar == 1535,
               "fixed projections evaluate to the expected scalar result");
}

void mutable_index_keeps_dynamic_lookup() {
    auto program = facio::compiler::compile(
        "const int table[8] = [7; 8]; int position = 0; "
        "output int result; result = table[position]; "
        "position = 1; result = table[position]; present();"
    );
    tt::expect(bool(program), "mutable index source compiles");
    if (!program) return;
    const auto dynamic = std::ranges::count_if(program->typed.values,
        [](const h::Value& value) {
            return std::holds_alternative<h::ProjectedRead>(value.node);
        });
    tt::expect(dynamic == 2,
               "an initializer does not turn a later mutable index into a fixed literal");
}

void nested_fault_order() {
    constexpr std::string_view source =
        "struct Row { int cells[2]; }; input int request[2]; "
        "output int result; Row rows[2]; "
        "result = rows[request[0]].cells[1 / request[1]]; present();";
    const auto run_case = [&](std::int32_t outer,
                              std::int32_t divisor) ->
        std::optional<impl::MidTrapInfo> {
        auto program = facio::compiler::compile(source);
        tt::expect(bool(program), "nested fault-order source compiles");
        if (!program) return std::nullopt;
        const auto input = std::ranges::find_if(program->typed.symbols,
            [](const h::Symbol& item) { return item.name == "request"; });
        if (input == program->typed.symbols.end()) return std::nullopt;
        const auto input_id = static_cast<h::SymbolId>(
            input - program->typed.symbols.begin());
        m::ConstantValue request{input->type};
        request.elements.emplace_back(m::ConstantValue{0, outer});
        request.elements.emplace_back(m::ConstantValue{0, divisor});
        auto machine = impl::MidExecutor::load(std::move(*program));
        tt::expect(bool(machine), "nested fault-order Mid IR loads");
        if (!machine) return std::nullopt;
        auto submitted = machine->submit_input(input_id, std::move(request));
        tt::expect(bool(submitted), "complete request value is accepted");
        if (!submitted) return std::nullopt;
        auto event = machine->run(10'000);
        tt::expect(!event && machine->last_trap().has_value(),
                   "nested projection faults before publication");
        return machine->last_trap();
    };
    const auto bounds_fault = run_case(2, 0);
    const auto division_fault = run_case(0, 0);
    tt::expect(bounds_fault && division_fault &&
               bounds_fault->reason == impl::MidExecutionError::array_bounds &&
               division_fault->reason == impl::MidExecutionError::division_by_zero &&
               bounds_fault->source.end > bounds_fault->source.begin &&
               division_fault->source.end > division_fault->source.begin,
               "outer bounds fault precedes inner division and keeps both origins");
}

void by_value_call_retains_snapshot() {
    constexpr std::string_view source =
        "struct Pair { int x; int y; }; "
        "Pair state = {x: 1, y: 2}; output int result; "
        "procedure observe(Pair value) { "
        "state.x = 9; result = value.x; present(); } "
        "observe(state);";
    {
        auto program = facio::compiler::compile(source);
        tt::expect(bool(program), "by-value aggregate call compiles");
        if (!program) return;
        const auto state = std::ranges::find_if(program->typed.symbols,
            [](const h::Symbol& item) { return item.name == "state"; });
        tt::expect(state != program->typed.symbols.end(),
                   "mutable source root survives into the call");
        if (state == program->typed.symbols.end()) return;
        const auto state_id = static_cast<h::SymbolId>(
            state - program->typed.symbols.begin());
        tt::expect(std::ranges::any_of(program->typed.values,
            [&](const h::Value& value) {
                const auto* read = std::get_if<h::Read>(&value.node);
                return read && read->symbol == state_id;
            }), "whole-value argument snapshot remains in exported Mid IR");
        auto machine = impl::MidExecutor::load(std::move(*program));
        tt::expect(bool(machine), "snapshot Mid IR loads without a backend");
        if (!machine) return;
        auto event = machine->run(10'000);
        tt::expect(event && *event == impl::MidExecutionState::presented &&
                   machine->last_snapshot().outputs.size() == 1 &&
                   machine->last_snapshot().outputs[0].second.scalar == 1,
                   "callee mutation does not alter the by-value argument snapshot");
    }
}

void parallel_projection_retains_rhs_snapshots() {
    constexpr std::string_view source =
        "struct Pair { int x; int y; }; "
        "Pair pair = {x: 3, y: 7}; output int result; "
        "(pair.x, pair.y) = (pair.y, pair.x); "
        "result = pair.x * 10 + pair.y; present();";
    {
        auto program = facio::compiler::compile(source);
        tt::expect(bool(program), "parallel projected assignment compiles");
        if (!program) return;
        auto machine = impl::MidExecutor::load(std::move(*program));
        tt::expect(bool(machine), "parallel snapshot Mid IR loads");
        if (!machine) return;
        auto event = machine->run(10'000);
        tt::expect(event && *event == impl::MidExecutionState::presented &&
                   machine->last_snapshot().outputs.size() == 1 &&
                   machine->last_snapshot().outputs[0].second.scalar == 73,
                   "both right-hand projections use their pre-commit values");
    }
}

void aggregate_initializer_fault_precedes_projection() {
    constexpr std::string_view source =
        "struct Pair { int x; int y; }; input int divisor; "
        "output int result; procedure compute() { "
        "Pair pair = {x: 10, y: 100 / divisor}; "
        "result = pair.x; } compute(); present();";
    {
        auto program = facio::compiler::compile(source);
        tt::expect(bool(program), "potentially faulting record initializer compiles");
        if (!program) return;
        auto machine = impl::MidExecutor::load(std::move(*program));
        tt::expect(bool(machine), "faulting record Mid IR loads");
        if (!machine) return;
        auto event = machine->run(10'000);
        tt::expect(!event && event.error() ==
                       impl::MidExecutionError::division_by_zero &&
                   machine->last_snapshot().outputs.empty(),
                   "reading x cannot skip construction of faulting y");
    }
}

void into_write_keeps_prior_scalar_snapshot() {
    constexpr std::string_view source =
        "struct Pair { int x; int y; }; "
        "Pair pair = {x: 3, y: 7}; output int result; "
        "procedure probe(int before, into int destination) { "
        "destination = 9; result = before; present(); } "
        "probe(pair.x, pair.x);";
    {
        auto program = facio::compiler::compile(source);
        tt::expect(bool(program), "value and into argument alias source compiles");
        if (!program) return;
        auto machine = impl::MidExecutor::load(std::move(*program));
        tt::expect(bool(machine), "into snapshot Mid IR loads");
        if (!machine) return;
        auto event = machine->run(10'000);
        tt::expect(event && *event == impl::MidExecutionState::presented &&
                   machine->last_snapshot().outputs.size() == 1 &&
                   machine->last_snapshot().outputs[0].second.scalar == 3,
                   "normal argument retains its value before the into write");
    }
}

void projection_compaction_is_idempotent() {
    auto program = facio::compiler::compile(
        "struct Vec { int x; int y; }; "
        "input Vec source; output int result; "
        "result = source.x + source.y; present();");
    tt::expect(bool(program), "idempotence witness compiles");
    if (!program) return;
    const auto count = program->typed.values.size();
    const auto projected = std::ranges::count_if(program->typed.values,
        [](const h::Value& value) {
            return std::holds_alternative<h::ProjectedRead>(value.node);
        });
    auto repeated = impl::MidProjectionSimplifier::simplify(*program);
    tt::expect(repeated && program->typed.values.size() == count &&
               program->value_flows.size() == count &&
               std::ranges::count_if(program->typed.values,
                   [](const h::Value& value) {
                       return std::holds_alternative<h::ProjectedRead>(value.node);
                   }) == projected,
               "a second pass preserves IDs, value-flow alignment and projections");
}

void projected_element_uses_its_original_index() {
    auto program = facio::compiler::compile(
        "const int table[4] = [11, 22, 33, 44]; "
        "input int index; output int result; "
        "result = table[index]; present();");
    tt::expect(bool(program), "distinct-element table compiles");
    if (!program) return;
    const auto input = std::ranges::find_if(program->typed.symbols,
        [](const h::Symbol& item) { return item.name == "index"; });
    if (input == program->typed.symbols.end()) return;
    const auto input_id = static_cast<h::SymbolId>(
        input - program->typed.symbols.begin());
    const auto type = input->type;
    auto machine = impl::MidExecutor::load(std::move(*program));
    tt::expect(bool(machine), "distinct-element Mid IR loads");
    if (!machine) return;
    for (std::int32_t index = 0; index < 4; ++index) {
        auto reset = machine->reset();
        auto submitted = machine->submit_input(input_id,
            m::ConstantValue{type, index});
        auto event = machine->run(10'000);
        tt::expect(reset && submitted && event &&
                   *event == impl::MidExecutionState::presented &&
                   machine->last_snapshot().outputs.size() == 1 &&
                   machine->last_snapshot().outputs[0].second.scalar ==
                       11 * (index + 1),
                   "remapped index ID selects its original distinct element");
    }
}

void subaggregate_capture_survives_root_mutation() {
    constexpr std::string_view source =
        "struct Vec { int x; int y; }; "
        "struct Pair { Vec value; int other; }; output int result; "
        "procedure compute() { "
        "Pair pair = {value: {x: 3, y: 7}, other: 0}; "
        "Vec saved = pair.value; pair.value.x = 9; "
        "result = saved.x; } compute(); present();";
    {
        auto program = facio::compiler::compile(source);
        tt::expect(bool(program), "subaggregate snapshot source compiles");
        if (!program) return;
        auto machine = impl::MidExecutor::load(std::move(*program));
        tt::expect(bool(machine), "subaggregate snapshot Mid IR loads");
        if (!machine) return;
        auto event = machine->run(10'000);
        tt::expect(event && *event == impl::MidExecutionState::presented &&
                   machine->last_snapshot().outputs.size() == 1 &&
                   machine->last_snapshot().outputs[0].second.scalar == 3,
                   "captured subaggregate retains the old field after root mutation");
    }
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"table projection sizes"> :
    jh::test::tiny_test::test_definition<"table projection sizes",
        &tests::table_sizes> {};
template<> struct jh::test::tiny_test::test<"nested projection pruning"> :
    jh::test::tiny_test::test_definition<"nested projection pruning",
        &tests::nested_record_and_array_projection> {};
template<> struct jh::test::tiny_test::test<"Consteval table projection"> :
    jh::test::tiny_test::test_definition<"Consteval table projection",
        &tests::consteval_table_folds_fixed_indices> {};
template<> struct jh::test::tiny_test::test<"mutable projection index"> :
    jh::test::tiny_test::test_definition<"mutable projection index",
        &tests::mutable_index_keeps_dynamic_lookup> {};
template<> struct jh::test::tiny_test::test<"nested projection fault order"> :
    jh::test::tiny_test::test_definition<"nested projection fault order",
        &tests::nested_fault_order> {};
template<> struct jh::test::tiny_test::test<"by-value projection snapshot"> :
    jh::test::tiny_test::test_definition<"by-value projection snapshot",
        &tests::by_value_call_retains_snapshot> {};
template<> struct jh::test::tiny_test::test<"parallel projection snapshot"> :
    jh::test::tiny_test::test_definition<"parallel projection snapshot",
        &tests::parallel_projection_retains_rhs_snapshots> {};
template<> struct jh::test::tiny_test::test<"aggregate construction fault"> :
    jh::test::tiny_test::test_definition<"aggregate construction fault",
        &tests::aggregate_initializer_fault_precedes_projection> {};
template<> struct jh::test::tiny_test::test<"into projection snapshot"> :
    jh::test::tiny_test::test_definition<"into projection snapshot",
        &tests::into_write_keeps_prior_scalar_snapshot> {};
template<> struct jh::test::tiny_test::test<"projection compaction idempotence"> :
    jh::test::tiny_test::test_definition<"projection compaction idempotence",
        &tests::projection_compaction_is_idempotent> {};
template<> struct jh::test::tiny_test::test<"distinct projected elements"> :
    jh::test::tiny_test::test_definition<"distinct projected elements",
        &tests::projected_element_uses_its_original_index> {};
template<> struct jh::test::tiny_test::test<"subaggregate snapshot"> :
    jh::test::tiny_test::test_definition<"subaggregate snapshot",
        &tests::subaggregate_capture_survives_root_mutation> {};
template<> struct jh::test::tiny_test::session<"Mid projection"> :
    jh::test::tiny_test::session_definition<"Mid projection",
        jh::test::tiny_test::test<"table projection sizes">,
        jh::test::tiny_test::test<"nested projection pruning">,
        jh::test::tiny_test::test<"Consteval table projection">,
        jh::test::tiny_test::test<"mutable projection index">,
        jh::test::tiny_test::test<"nested projection fault order">,
        jh::test::tiny_test::test<"by-value projection snapshot">,
        jh::test::tiny_test::test<"parallel projection snapshot">,
        jh::test::tiny_test::test<"aggregate construction fault">,
        jh::test::tiny_test::test<"into projection snapshot">,
        jh::test::tiny_test::test<"projection compaction idempotence">,
        jh::test::tiny_test::test<"distinct projected elements">,
        jh::test::tiny_test::test<"subaggregate snapshot"> > {};
namespace tests { [[maybe_unused]] const tt::session<"Mid projection"> registered{}; }
