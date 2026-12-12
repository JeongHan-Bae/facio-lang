#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "implementations/lowering/mid_executor.hpp"
#include "implementations/lowering/mid_verifier.hpp"

#include <algorithm>
#include <optional>
#include <string_view>
#include <utility>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace m = facio::compiler::domain::mid_ir;
namespace h = facio::compiler::domain::typed_ir;
using facio::compiler::implementations::MidExecutionError;
using facio::compiler::implementations::MidExecutionState;
using facio::compiler::implementations::MidExecutor;
using facio::compiler::implementations::MidValue;

std::optional<m::Program> checked_instead_of_assigned(std::string_view source) {
    auto compiled = facio::compiler::compile(source);
    if (!compiled) return std::nullopt;
    auto program = std::move(*compiled);
    const auto instruction = std::ranges::find_if(program.code, [](const m::Instruction& item) {
        return item.op == m::Op::execute_assignment;
    });
    if (instruction == program.code.end()) return std::nullopt;
    const auto& statement = program.typed.statements[instruction->operand];
    m::PlaceCheck check{};
    check.places = statement.evaluation.locate_targets_first;
    for (const auto place : check.places)
        check.origins.push_back(program.typed.places[place].source);
    program.place_checks.push_back(std::move(check));
    instruction->op = m::Op::check_places;
    instruction->operand = static_cast<std::uint32_t>(program.place_checks.size() - 1);
    return program;
}

std::optional<h::SymbolId> symbol(const m::Program& program, std::string_view name) {
    for (std::size_t id = 0; id < program.typed.symbols.size(); ++id)
        if (program.typed.symbols[id].name == name) return static_cast<h::SymbolId>(id);
    return std::nullopt;
}

void singleton_checks_bounds_without_commit() {
    auto invalid = checked_instead_of_assigned(
        "input int index; output int slots[2]; slots[index] = 7; present();");
    tt::expect(invalid.has_value(), "real source supplies a writable indexed place");
    if (!invalid) return;
    const auto index = symbol(*invalid, "index");
    tt::expect(index.has_value(), "input symbol retains its binding");
    if (!index) return;
    const auto place = invalid->place_checks.front().places.front();
    const auto index_span = std::get<h::IndexStep>(invalid->typed.places[place].steps.front()).source;
    auto machine = MidExecutor::load(std::move(*invalid));
    tt::expect(bool(machine), "singleton check is valid public Mid IR");
    if (!machine) return;
    auto submitted = machine->submit_input(*index, MidValue{0, 2});
    tt::expect(bool(submitted), "out-of-range input is accepted before execution");
    auto failed = machine->run(100);
    tt::expect(!failed && failed.error() == MidExecutionError::array_bounds &&
               machine->last_snapshot().outputs.empty(),
               "bounds failure occurs before publication without an assignment");
    tt::expect(machine->last_trap() &&
               machine->last_trap()->source.begin == index_span.begin &&
               machine->last_trap()->source.end == index_span.end,
               "bounds failure retains the original indexed caller span");

    auto valid = checked_instead_of_assigned(
        "input int index; output int slots[2]; slots[index] = 7; present();");
    if (!valid) { tt::expect(false, "valid check source compiles"); return; }
    const auto slots = symbol(*valid, "slots");
    auto resumed = MidExecutor::load(std::move(*valid));
    if (!resumed || !slots) { tt::expect(false, "valid check loads"); return; }
    submitted = resumed->submit_input(*index, MidValue{0, 0});
    auto published = resumed->run(100);
    tt::expect(submitted && published && *published == MidExecutionState::presented &&
               resumed->storage()[*slots].elements[0].scalar == 0,
               "successful check reaches publication without writing the destination");
}

void group_checks_overlap_without_commit() {
    constexpr auto source =
        "struct Indices { int i; int j; }; input Indices indices; output int slots[2]; "
        "(slots[indices.i], slots[indices.j]) = (1, 2); present();";
    auto invalid = checked_instead_of_assigned(source);
    tt::expect(invalid && invalid->place_checks.front().places.size() == 2,
               "one check retains both ordered output places");
    if (!invalid) return;
    const auto input = symbol(*invalid, "indices");
    if (!input) { tt::expect(false, "input root is bound"); return; }
    const auto input_type = invalid->typed.symbols[*input].type;
    auto machine = MidExecutor::load(std::move(*invalid));
    if (!machine) { tt::expect(false, "group check loads"); return; }
    auto submitted = machine->submit_input(*input, MidValue{input_type, 0,
        {{"i", MidValue{0, 0}}, {"j", MidValue{0, 0}}}});
    auto failed = machine->run(100);
    tt::expect(submitted && !failed && failed.error() == MidExecutionError::target_overlap &&
               machine->last_snapshot().outputs.empty(),
               "overlap traps before publication without assigning either target");

    auto valid = checked_instead_of_assigned(source);
    if (!valid) { tt::expect(false, "disjoint source compiles"); return; }
    const auto slots = symbol(*valid, "slots");
    auto disjoint = MidExecutor::load(std::move(*valid));
    if (!disjoint || !slots) { tt::expect(false, "disjoint check loads"); return; }
    submitted = disjoint->submit_input(*input, MidValue{input_type, 0,
        {{"i", MidValue{0, 0}}, {"j", MidValue{0, 1}}}});
    auto published = disjoint->run(100);
    tt::expect(submitted && published && *published == MidExecutionState::presented &&
               disjoint->storage()[*slots].elements[0].scalar == 0 &&
               disjoint->storage()[*slots].elements[1].scalar == 0,
               "disjoint check preserves both old target values");
}

void malformed_check_is_rejected() {
    auto program = checked_instead_of_assigned(
        "input int index; output int slots[2]; slots[index] = 7; present();");
    if (!program) { tt::expect(false, "malformed-check source compiles"); return; }
    program->place_checks.front().places.clear();
    program->place_checks.front().origins.clear();
    const auto verified = facio::compiler::implementations::MidVerifier::verify(*program);
    tt::expect(!verified, "public verifier rejects an empty check operand list");

    auto bad_index = checked_instead_of_assigned(
        "input int index; output int slots[2]; slots[index] = 7; present();");
    if (!bad_index) { tt::expect(false, "bad-index source compiles"); return; }
    const auto place = bad_index->place_checks.front().places.front();
    std::get<h::IndexStep>(bad_index->typed.places[place].steps.front()).index =
        static_cast<h::ExprId>(bad_index->typed.values.size());
    tt::expect(!facio::compiler::implementations::MidVerifier::verify(*bad_index),
               "public verifier rejects an unavailable index expression");

    auto missing_operand = checked_instead_of_assigned(
        "output int slot; slot = 7; present();");
    if (!missing_operand) { tt::expect(false, "check-operand source compiles"); return; }
    const auto check_instruction = std::ranges::find_if(missing_operand->code,
        [](const m::Instruction& item) { return item.op == m::Op::check_places; });
    check_instruction->operand = static_cast<std::uint32_t>(missing_operand->place_checks.size());
    tt::expect(!facio::compiler::implementations::MidVerifier::verify_export(*missing_operand),
               "export rejects a check whose operand names no place group");

    auto missing_origin = checked_instead_of_assigned(
        "output int slot; slot = 7; present();");
    if (!missing_origin) { tt::expect(false, "check-origin source compiles"); return; }
    missing_origin->place_checks.front().origins.clear();
    tt::expect(!facio::compiler::implementations::MidVerifier::verify_export(*missing_origin),
               "export requires one caller origin per checked place");

    auto bad_field = checked_instead_of_assigned(
        "struct Pair { int value; }; output Pair pair; pair.value = 7; present();");
    if (!bad_field) { tt::expect(false, "field-projection source compiles"); return; }
    const auto field_place = bad_field->place_checks.front().places.front();
    std::get<h::FieldStep>(bad_field->typed.places[field_place].steps.front()).name = "missing";
    tt::expect(!facio::compiler::implementations::MidVerifier::verify_export(*bad_field),
               "export rejects a field projection absent from its concrete record");

    auto wrong_selector = checked_instead_of_assigned(
        "input int index; output int slots[2]; slots[index] = 7; present();");
    if (!wrong_selector) { tt::expect(false, "selector-type source compiles"); return; }
    const auto indexed_place = wrong_selector->place_checks.front().places.front();
    const auto selector = std::get<h::IndexStep>(wrong_selector->typed.places[indexed_place].steps.front()).index;
    wrong_selector->typed.values[selector].type = 1;
    tt::expect(!facio::compiler::implementations::MidVerifier::verify_export(*wrong_selector),
               "export requires an integer selector for an array projection");
}

void local_selector_must_be_initialized() {
    auto missing = checked_instead_of_assigned(
        "input int index; output int slots[2]; slots[index] = 7; present();");
    if (!missing) { tt::expect(false, "selector source compiles"); return; }
    const auto input = symbol(*missing, "index");
    if (!input) { tt::expect(false, "selector symbol is bound"); return; }
    missing->typed.symbols[*input].kind = h::SymbolKind::local;
    tt::expect(!facio::compiler::implementations::MidVerifier::verify(*missing),
               "a local selector without a dominating capture is rejected");

    auto captured = checked_instead_of_assigned(
        "input int index; output int slots[2]; "
        "procedure verify() { int saved = index; slots[saved] = 7; present(); } "
        "verify();");
    tt::expect(captured && facio::compiler::implementations::MidVerifier::verify(*captured),
               "an initialized local selector is available at its procedure check");

    auto defaulted = checked_instead_of_assigned(
        "output int slots[2]; "
        "procedure verify() { int saved; slots[saved] = 7; present(); } "
        "verify();");
    tt::expect(defaulted && facio::compiler::implementations::MidVerifier::verify(*defaulted),
               "a default-zero local selector is available after its block declaration");
}

void exported_mid_rejects_private_output_metadata() {
    auto compiled = facio::compiler::compile(
        "output int result; procedure copy(int value, into int dst) { dst = value; } "
        "copy(7, result); present();");
    tt::expect(bool(compiled), "valid output call reaches the public Mid IR boundary");
    if (!compiled) return;
    tt::expect(bool(facio::compiler::implementations::MidVerifier::verify_export(*compiled)),
               "normalized public Mid IR passes export verification");
    auto residual_formal = *compiled;
    auto live_formal = std::ranges::find_if(residual_formal.typed.procedures,
        [](const h::Procedure& procedure) { return !procedure.parameter_modes.empty(); });
    tt::expect(live_formal != residual_formal.typed.procedures.end(),
               "the generated call retains its value formal");
    if (live_formal != residual_formal.typed.procedures.end()) {
        live_formal->parameter_modes.front() = h::ParameterMode::into;
        tt::expect(!facio::compiler::implementations::MidVerifier::verify_export(residual_formal),
                   "a source-only output formal cannot pass the target-neutral port");
    }
    auto residual_call = *compiled;
    const auto call = std::ranges::find_if(residual_call.typed.statements,
        [](const h::Statement& statement) { return std::holds_alternative<h::Call>(statement.node); });
    if (call == residual_call.typed.statements.end()) {
        tt::expect(false, "normalized program retains a canonical call");
        return;
    }
    std::get<h::Call>(call->node).output_actuals.push_back(h::PlaceId{0});
    tt::expect(!facio::compiler::implementations::MidVerifier::verify_export(residual_call),
               "a source-only bound output actual cannot pass the target-neutral port");
    auto residual_zero = *compiled;
    residual_zero.typed.values.front().node = h::ZeroValue{};
    tt::expect(!facio::compiler::implementations::MidVerifier::verify_export(residual_zero),
               "a front-end-only zero initializer cannot pass the target-neutral port");
    auto residual_consteval = *compiled;
    residual_consteval.typed.values.front().node =
        h::ConstevalCall{"private", {}};
    tt::expect(!facio::compiler::implementations::MidVerifier::verify_export(
                   residual_consteval),
               "a compiler-only call cannot pass the target-neutral port");
    auto residual_symbol = *compiled;
    residual_symbol.typed.symbols.front().compile_time_only = true;
    tt::expect(!facio::compiler::implementations::MidVerifier::verify_export(
                   residual_symbol),
               "a compiler-only symbol cannot pass the target-neutral port");

    auto unresolved_type = *compiled;
    unresolved_type.typed.types.front().kind = static_cast<h::TypeKind>(255);
    tt::expect(!facio::compiler::implementations::MidVerifier::verify_export(
                   unresolved_type),
               "an unknown or dependent type kind cannot pass the target-neutral port");

    auto wrong_entry_exit = *compiled;
    wrong_entry_exit.typed.entry_exit = h::ExitKind::return_void;
    tt::expect(!facio::compiler::implementations::MidVerifier::verify_export(
                   wrong_entry_exit),
               "the public entry exit marker must remain halt");

    auto wrong_procedure_exit = *compiled;
    wrong_procedure_exit.typed.procedure_exit = h::ExitKind::halt;
    tt::expect(!facio::compiler::implementations::MidVerifier::verify_export(
                   wrong_procedure_exit),
               "the public procedure exit marker must remain return-void");

    auto noncanonical_exit = *compiled;
    const auto exit = std::ranges::find_if(noncanonical_exit.code,
        [](const m::Instruction& item) { return item.op == m::Op::return_void; });
    if (exit == noncanonical_exit.code.end()) {
        tt::expect(false, "normalized program retains a canonical runtime return");
        return;
    }
    exit->op = m::Op::return_value;
    tt::expect(!facio::compiler::implementations::MidVerifier::verify_export(noncanonical_exit),
               "a compiler-only value return cannot pass the target-neutral port");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"check places bounds"> :
    jh::test::tiny_test::test_definition<"check places bounds", &tests::singleton_checks_bounds_without_commit> {};
template<> struct jh::test::tiny_test::test<"check places overlap"> :
    jh::test::tiny_test::test_definition<"check places overlap", &tests::group_checks_overlap_without_commit> {};
template<> struct jh::test::tiny_test::test<"check places malformed"> :
    jh::test::tiny_test::test_definition<"check places malformed", &tests::malformed_check_is_rejected> {};
template<> struct jh::test::tiny_test::test<"check places selector availability"> :
    jh::test::tiny_test::test_definition<"check places selector availability",
        &tests::local_selector_must_be_initialized> {};
template<> struct jh::test::tiny_test::test<"check places public export"> :
    jh::test::tiny_test::test_definition<"check places public export",
        &tests::exported_mid_rejects_private_output_metadata> {};
template<> struct jh::test::tiny_test::session<"check places unit"> :
    jh::test::tiny_test::session_definition<"check places unit",
        jh::test::tiny_test::test<"check places bounds">,
        jh::test::tiny_test::test<"check places overlap">,
        jh::test::tiny_test::test<"check places malformed">,
        jh::test::tiny_test::test<"check places selector availability">,
        jh::test::tiny_test::test<"check places public export">> {};
namespace tests { [[maybe_unused]] const tt::session<"check places unit"> registered{}; }
