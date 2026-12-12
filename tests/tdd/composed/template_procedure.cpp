#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "implementations/lowering/mid_executor.hpp"

#include <algorithm>
#include <optional>
#include <string_view>
#include <utility>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace impl = facio::compiler::implementations;
namespace h = facio::compiler::domain::typed_ir;

void two_concrete_procedure_instances_execute_independently() {
    auto compiled = facio::compiler::compile(
        "struct Results { int first; int second; }; output Results result; "
        "template<int N> procedure multiply(int x, into int dst) { dst = x * N; } "
        "multiply<2>(7, result.first); multiply<3>(7, result.second); present();");
    tt::expect(bool(compiled), "two concrete instances of one procedure family compile");
    if (!compiled) return;
    auto machine = impl::MidExecutor::load(std::move(*compiled));
    if (!machine) { tt::expect(false, "two instance program loads"); return; }
    const auto state = machine->run(10'000);
    tt::expect(state && *state == impl::MidExecutionState::presented &&
               machine->last_snapshot().outputs.size() == 1 &&
               machine->last_snapshot().outputs[0].second.fields.size() == 2 &&
               machine->last_snapshot().outputs[0].second.fields[0].second.scalar == 14 &&
               machine->last_snapshot().outputs[0].second.fields[1].second.scalar == 21,
               "each specialization keeps its own bound formal and output destination");
}

void dependent_record_signature_and_output_execute() {
    auto compiled = facio::compiler::compile(
        "template<int Base> requires (Base > 0) struct Fixed { int raw; }; "
        "template<int Base> requires (Base > 0) "
        "procedure add(Fixed<Base> a, Fixed<Base> b, into Fixed<Base> c) { "
        "c = Fixed<Base> { raw: a.raw + b.raw }; } "
        "Fixed<256> left = Fixed<256> { raw: 3 }; "
        "Fixed<256> right = Fixed<256> { raw: 7 }; "
        "Fixed<256> target; output int result; "
        "add<256>(left, right, target); result = target.raw; present();");
    tt::expect(bool(compiled), "a template procedure resolves dependent record signature and output");
    if (!compiled) return;
    auto machine = impl::MidExecutor::load(std::move(*compiled));
    if (!machine) { tt::expect(false, "dependent output program loads"); return; }
    const auto state = machine->run(10'000);
    tt::expect(state && *state == impl::MidExecutionState::presented &&
               machine->last_snapshot().outputs.size() == 1 &&
               machine->last_snapshot().outputs[0].second.scalar == 10,
               "the selected procedure writes its concrete record output");
}

void instance_keys_reuse_equal_values_and_enforce_limits() {
    constexpr std::string_view reused_source =
        "struct Results { int first; int second; }; output Results result; "
        "template<int N> procedure multiply(int x, into int dst) { dst = x * N; } "
        "multiply<1 + 1>(7, result.first); multiply<2>(7, result.second); present();";
    const auto reused = facio::compiler::compile(reused_source);
    const auto concrete_count = reused
        ? std::ranges::count_if(reused->typed.procedures,
            [](const auto& procedure) {
                return procedure.source_name == "$template$multiply$0";
            }) : 0;
    const bool duplicate_specialization = reused && std::ranges::any_of(
        reused->typed.procedures, [](const auto& procedure) {
            return procedure.source_name == "$template$multiply$1";
        });
    std::optional<h::ProcedureId> common_source;
    bool same_source = true;
    if (reused)
        for (const auto& procedure : reused->typed.procedures) {
            if (procedure.source_name != "$template$multiply$0") continue;
            if (!procedure.source_procedure) same_source = false;
            else if (!common_source) common_source = *procedure.source_procedure;
            else same_source &= *common_source == *procedure.source_procedure;
        }
    tt::expect(reused && concrete_count == 2 && same_source &&
               !duplicate_specialization,
               "equal typed values share one source specialization across two live into clones");

    facio::compiler::CompileOptions limits{};
    limits.max_template_instances = 1;
    constexpr std::string_view two_instances =
        "struct Results { int first; int second; }; output Results result; "
        "template<int N> procedure multiply(int x, into int dst) { dst = x * N; } "
        "multiply<2>(7, result.first); multiply<3>(7, result.second);";
    const auto exceeded = facio::compiler::compile(two_instances, limits);
    tt::expect(!exceeded && exceeded.error().code ==
                   facio::compiler::CompileError::program_too_large &&
               exceeded.error().origin.begin == two_instances.find("multiply<3>"),
               "the next distinct procedure key reports a source-located instance limit");
}

void selected_instances_follow_output_control_flow() {
    constexpr std::string_view source =
        "struct Results { int early; int loop; }; output Results result; "
        "template<int N> requires (N > 0) "
        "procedure choose(bool quick, into int dst) { "
        "if (quick) { dst = N; return; } "
        "while (true) { dst = N + 1; break; } "
        "} "
        "choose<4>(true, result.early); choose<4>(false, result.loop); present();";
    auto compiled = facio::compiler::compile(source);
    tt::expect(bool(compiled), "selected output template accepts early return and loop break paths");
    if (!compiled) return;
    auto machine = impl::MidExecutor::load(std::move(*compiled));
    tt::expect(bool(machine), "selected control-flow instance loads into MidExecutor");
    if (!machine) return;
    const auto state = machine->run(10'000);
    tt::expect(state && *state == impl::MidExecutionState::presented &&
               machine->last_snapshot().outputs.size() == 1 &&
               machine->last_snapshot().outputs[0].second.fields.size() == 2 &&
               machine->last_snapshot().outputs[0].second.fields[0].second.scalar == 4 &&
               machine->last_snapshot().outputs[0].second.fields[1].second.scalar == 5,
               "both paths commit one write to their own bound caller places");
}

void unused_template_definitions_keep_output_proofs() {
    constexpr std::string_view missing =
        "template<int N> requires (N < 0) procedure bad(into int dst) { "
        "if (true) { return; } dst = N; }";
    const auto missing_result = facio::compiler::compile(missing);
    tt::expect(!missing_result &&
               missing_result.error().code == facio::compiler::CompileError::output_missing_write &&
               missing_result.error().origin.begin == missing.find("into int dst"),
               "unused constrained candidate rejects a normal return without an output write");

    constexpr std::string_view repeated =
        "template<int N> requires (N > 0) procedure bad(into int dst) { "
        "while (true) { dst = N; if (N > 0) { continue; } break; } }";
    const auto repeated_result = facio::compiler::compile(repeated);
    tt::expect(!repeated_result &&
               repeated_result.error().code == facio::compiler::CompileError::output_repeated_write,
               "unused constrained candidate rejects a loop backedge with repeated output writes");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"two procedure specializations"> :
    jh::test::tiny_test::test_definition<"two procedure specializations",
        &tests::two_concrete_procedure_instances_execute_independently> {};
template<> struct jh::test::tiny_test::test<"dependent record procedure"> :
    jh::test::tiny_test::test_definition<"dependent record procedure",
        &tests::dependent_record_signature_and_output_execute> {};
template<> struct jh::test::tiny_test::test<"procedure instance keys"> :
    jh::test::tiny_test::test_definition<"procedure instance keys",
        &tests::instance_keys_reuse_equal_values_and_enforce_limits> {};
template<> struct jh::test::tiny_test::test<"selected output control flow"> :
    jh::test::tiny_test::test_definition<"selected output control flow",
        &tests::selected_instances_follow_output_control_flow> {};
template<> struct jh::test::tiny_test::test<"unused template output proofs"> :
    jh::test::tiny_test::test_definition<"unused template output proofs",
        &tests::unused_template_definitions_keep_output_proofs> {};
template<> struct jh::test::tiny_test::session<"template procedure execution"> :
    jh::test::tiny_test::session_definition<"template procedure execution",
        jh::test::tiny_test::test<"two procedure specializations">,
        jh::test::tiny_test::test<"dependent record procedure">,
        jh::test::tiny_test::test<"procedure instance keys">,
        jh::test::tiny_test::test<"selected output control flow">,
        jh::test::tiny_test::test<"unused template output proofs">> {};
namespace tests { [[maybe_unused]] const tt::session<"template procedure execution"> registered{}; }
