#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include "adapters/flex_bison/flex_scanner.hpp"
#include "adapters/flex_bison/bison_parser.hpp"
#include "implementations/semantic_ast/builder.hpp"
#include "implementations/ir_generation/generator.hpp"
#include "implementations/lowering/mid_lowering.hpp"
#include "implementations/lowering/into_expander.hpp"
#include "implementations/lowering/mid_executor.hpp"
#include "implementations/lowering/mid_call_binding_planner.hpp"
#include "implementations/lowering/mid_verifier.hpp"

#include <string_view>
#include <optional>
#include <ranges>
#include <tuple>
#include <utility>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace impl = facio::compiler::implementations;

std::optional<facio::compiler::domain::mid_ir::Program> expanded_program(std::string_view source) {
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    tt::expect(bool(tokens), "into source scans");
    if (!tokens) return std::nullopt;
    auto raw = facio::compiler::adapters::BisonParser::parse(*tokens);
    tt::expect(bool(raw), "into source parses");
    if (!raw) return std::nullopt;
    auto semantic = impl::SemanticAstBuilder::build(std::move(*raw));
    tt::expect(bool(semantic), "into source binds");
    if (!semantic) return std::nullopt;
    auto high = impl::HighIrGenerator::generate(*semantic);
    tt::expect(bool(high), "into source reaches High IR");
    if (!high) return std::nullopt;
    auto middle = impl::MidLowering::lower(std::move(*high));
    tt::expect(bool(middle), "into source reaches Mid IR");
    if (!middle) return std::nullopt;
    auto expanded = impl::IntoExpander::expand(std::move(*middle));
    tt::expect(bool(expanded), "into source expands");
    if (!expanded) return std::nullopt;
    auto verified = impl::MidVerifier::verify(*expanded);
    tt::expect(bool(verified), "expanded Mid IR verifies");
    if (!verified) return std::nullopt;
    return std::move(*expanded);
}

std::optional<impl::MidExecutor> loaded(std::string_view source) {
    auto program = expanded_program(source);
    if (!program) return std::nullopt;
    auto machine = impl::MidExecutor::load(std::move(*program));
    tt::expect(bool(machine), "expanded Mid IR loads");
    if (!machine) return std::nullopt;
    return std::move(*machine);
}

void output_copy_preserves_value_and_publication() {
    constexpr std::string_view source =
        "output int result; "
        "procedure copy(int value, into int destination) { destination = value; } "
        "copy(7, result); present();";
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    if (!tokens) { tt::expect(false, "source scans"); return; }
    auto raw = facio::compiler::adapters::BisonParser::parse(*tokens);
    if (!raw) { tt::expect(false, "source parses"); return; }
    auto semantic = impl::SemanticAstBuilder::build(std::move(*raw));
    if (!semantic) { tt::expect(false, "source binds"); return; }
    auto high = impl::HighIrGenerator::generate(*semantic);
    if (!high) { tt::expect(false, "bound source reaches High IR"); return; }
    auto middle = impl::MidLowering::lower(std::move(*high));
    if (!middle) { tt::expect(false, "High IR reaches private Mid IR"); return; }
    auto expanded = impl::IntoExpander::expand(std::move(*middle));
    tt::expect(bool(expanded), "output call normalizes to executable Mid IR");
    if (!expanded) return;
    auto verified = impl::MidVerifier::verify(*expanded);
    tt::expect(bool(verified), "normalized output call passes Mid IR verification");
    if (!verified) return;
    auto bindings = impl::MidCallBindingPlanner::normalize(*expanded);
    tt::expect(bool(bindings), "stage-constructed Mid IR receives final call bindings");
    if (!bindings) return;
    auto machine = impl::MidExecutor::load(std::move(*expanded));
    tt::expect(bool(machine), "MidExecutor loads the output call");
    if (!machine) return;
    const auto state = machine->run(10'000);
    bool observed = false;
    for (const auto& [name, value] : machine->last_snapshot().outputs)
        if (name == "result" && value.scalar == 7) observed = true;
    tt::expect(state && *state == impl::MidExecutionState::presented && observed,
               "procedure writes its bound destination before one publication");
}

void actual_order_preserves_first_fault() {
    constexpr std::string_view output_first =
        "struct Inputs { int i; int d; }; input Inputs inputs; int slots[2]; "
        "procedure store(into int dest, int value) { dest = value; } "
        "store(slots[inputs.i], 1 / inputs.d);";
    constexpr std::string_view value_first =
        "struct Inputs { int i; int d; }; input Inputs inputs; int slots[2]; "
        "procedure store(int value, into int dest) { dest = value; } "
        "store(1 / inputs.d, slots[inputs.i]);";
    for (const auto [source, error, marker] : {
        std::tuple{output_first, impl::MidExecutionError::array_bounds, std::string_view{"slots[inputs.i]"}},
        std::tuple{value_first, impl::MidExecutionError::division_by_zero, std::string_view{"1 / inputs.d"}}}) {
        auto program = expanded_program(source);
        if (!program) continue;
        const auto input = std::ranges::find_if(program->typed.symbols,
            [](const auto& symbol) { return symbol.name == "inputs"; });
        if (input == program->typed.symbols.end()) {
            tt::expect(false, "record input root is bound");
            continue;
        }
        const auto input_id = static_cast<facio::compiler::domain::typed_ir::SymbolId>(
            input - program->typed.symbols.begin());
        const auto input_type = input->type;
        auto machine = impl::MidExecutor::load(std::move(*program));
        tt::expect(bool(machine), "fault-order program loads");
        if (!machine) continue;
        tt::expect(bool(machine->submit_input(input_id,
            impl::MidValue{input_type, 0,
                {{"i", impl::MidValue{0, 2}}, {"d", impl::MidValue{0, 0}}}})),
            "runtime arguments submitted");
        const auto state = machine->run(10'000);
        tt::expect(!state && state.error() == error && machine->last_trap() &&
                   machine->last_trap()->source.begin == source.rfind(marker),
                   "the earliest argument fault and source site win");
    }
}

void later_value_fault_precedes_output_overlap() {
    constexpr std::string_view source =
        "struct Inputs { int i; int j; int d; }; input Inputs inputs; int slots[2]; "
        "procedure pair(into int first, into int second, int value) { "
        "first = value; second = value; } "
        "pair(slots[inputs.i], slots[inputs.j], 1 / inputs.d);";
    for (const auto [divisor, error, marker] : {
        std::tuple{0, impl::MidExecutionError::division_by_zero, std::string_view{"1 / inputs.d"}},
        std::tuple{1, impl::MidExecutionError::target_overlap, std::string_view{"pair(slots"}}}) {
        auto program = expanded_program(source);
        if (!program) continue;
        const auto input_type = program->typed.symbols[0].type;
        auto machine = impl::MidExecutor::load(std::move(*program));
        tt::expect(bool(machine), "overlap program loads");
        if (!machine) continue;
        tt::expect(bool(machine->submit_input(0,
            impl::MidValue{input_type, 0,
                {{"i", impl::MidValue{0, 0}}, {"j", impl::MidValue{0, 0}},
                 {"d", impl::MidValue{0, divisor}}}})), "overlap inputs submit");
        const auto state = machine->run(10'000);
        tt::expect(!state && state.error() == error && machine->last_trap() &&
                   machine->last_trap()->source.begin == source.rfind(marker),
                   "later input faults before whole-output overlap check");
    }
}

void outer_index_fault_precedes_inner_index_expression() {
    constexpr std::string_view source =
        "struct Row { int cells[2]; }; struct Inputs { int i; int j; int d; }; "
        "input Inputs inputs; "
        "Row rows[2]; procedure put(into int dst) { dst = 9; } "
        "put(rows[inputs.i].cells[inputs.j / inputs.d]);";
    auto program = expanded_program(source);
    if (!program) return;
    const auto input_type = program->typed.symbols[0].type;
    auto machine = impl::MidExecutor::load(std::move(*program));
    tt::expect(bool(machine), "nested selector program loads");
    if (!machine) return;
    tt::expect(bool(machine->submit_input(0,
        impl::MidValue{input_type, 0,
            {{"i", impl::MidValue{0, 2}}, {"j", impl::MidValue{0, 0}},
             {"d", impl::MidValue{0, 0}}}})), "nested selector inputs submit");
    const auto state = machine->run(10'000);
    tt::expect(!state && state.error() == impl::MidExecutionError::array_bounds &&
               machine->last_trap() && machine->last_trap()->source.begin == source.rfind("rows[inputs.i]"),
               "outer index bounds failure occurs before inner divisor evaluation");
}

void bound_destination_survives_publication_and_budget_resume() {
    constexpr std::string_view source =
        "int i = 0; output int slots[2]; "
        "procedure store(into int dst) { i = 1; present(); dst = 7; } "
        "store(slots[i]); present();";
    auto large = loaded(source);
    auto small = loaded(source);
    if (!large || !small) return;
    const auto drive = [](impl::MidExecutor& machine, std::uint64_t budget) {
        std::size_t publications = 0;
        bool halted = false;
        for (std::size_t iteration = 0; iteration < 1000; ++iteration) {
            const auto state = machine.run(budget);
            if (!state) return std::pair{false, publications};
            if (*state == impl::MidExecutionState::presented) ++publications;
            if (*state == impl::MidExecutionState::halted) {
                halted = true;
                break;
            }
        }
        return std::pair{halted, publications};
    };
    const auto [large_halted, large_frames] = drive(*large, 10'000);
    const auto [small_halted, small_frames] = drive(*small, 1);
    tt::expect(large_halted && small_halted && large_frames == 2 && small_frames == 2,
               "publication and single-instruction resume preserve the same two frames");
    const auto& a = large->storage();
    const auto& b = small->storage();
    tt::expect(a.size() == b.size() && a.size() >= 2 &&
               a[1].elements.size() == 2 && b[1].elements.size() == 2 &&
               a[1].elements[0].scalar == 7 && a[1].elements[1].scalar == 0 &&
               b[1].elements[0].scalar == 7 && b[1].elements[1].scalar == 0 &&
               large->pc() == small->pc(),
               "the caller's original index selects the sole destination under either budget");
}

void normalized_mid_ir_has_no_output_parameter_modes() {
    auto program = expanded_program(
        "output int result; procedure put(into int dst) { dst = 4; } put(result);");
    if (!program) return;
    const auto procedures_clean = std::ranges::all_of(program->typed.procedures, [](const auto& procedure) {
        return std::ranges::none_of(procedure.parameter_modes, [](const auto mode) {
            return mode == facio::compiler::domain::typed_ir::ParameterMode::into;
        });
    });
    const auto calls_clean = std::ranges::none_of(program->typed.statements, [](const auto& statement) {
        const auto* call = std::get_if<facio::compiler::domain::typed_ir::Call>(&statement.node);
        return call && !call->output_actuals.empty();
    });
    tt::expect(procedures_clean && calls_clean,
               "target-neutral Mid IR contains no source-only output parameter metadata");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"output copy Mid IR expansion"> :
    jh::test::tiny_test::test_definition<"output copy Mid IR expansion",
        &tests::output_copy_preserves_value_and_publication> {};
template<> struct jh::test::tiny_test::test<"output actual fault order"> :
    jh::test::tiny_test::test_definition<"output actual fault order",
        &tests::actual_order_preserves_first_fault> {};
template<> struct jh::test::tiny_test::test<"late value before output overlap"> :
    jh::test::tiny_test::test_definition<"late value before output overlap",
        &tests::later_value_fault_precedes_output_overlap> {};
template<> struct jh::test::tiny_test::test<"nested output selector order"> :
    jh::test::tiny_test::test_definition<"nested output selector order",
        &tests::outer_index_fault_precedes_inner_index_expression> {};
template<> struct jh::test::tiny_test::test<"bound output survives resume"> :
    jh::test::tiny_test::test_definition<"bound output survives resume",
        &tests::bound_destination_survives_publication_and_budget_resume> {};
template<> struct jh::test::tiny_test::test<"output modes are normalized"> :
    jh::test::tiny_test::test_definition<"output modes are normalized",
        &tests::normalized_mid_ir_has_no_output_parameter_modes> {};
template<> struct jh::test::tiny_test::session<"into expansion composed"> :
    jh::test::tiny_test::session_definition<"into expansion composed",
        jh::test::tiny_test::test<"output copy Mid IR expansion">,
        jh::test::tiny_test::test<"output actual fault order">,
        jh::test::tiny_test::test<"late value before output overlap">,
        jh::test::tiny_test::test<"nested output selector order">,
        jh::test::tiny_test::test<"bound output survives resume">,
        jh::test::tiny_test::test<"output modes are normalized">> {};
namespace tests { [[maybe_unused]] const tt::session<"into expansion composed"> registered{}; }
