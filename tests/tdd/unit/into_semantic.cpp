#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "adapters/flex_bison/flex_scanner.hpp"
#include "adapters/flex_bison/bison_parser.hpp"
#include "implementations/semantic_ast/builder.hpp"
#include "implementations/ir_generation/generator.hpp"

#include <string_view>
#include <utility>

namespace tests {
namespace tt = jh::test::tiny_test;

void expect_output_use_error(std::string_view source, std::string_view forbidden,
                             std::string_view label) {
    const auto result = facio::compiler::compile(source);
    const auto at = source.find(forbidden);
    tt::expect(!result && at != std::string_view::npos &&
               result.error().code == facio::compiler::CompileError::invalid_output_use &&
               result.error().origin.begin == at &&
               result.error().origin.end > result.error().origin.begin,
               label);
}

void output_remains_write_only_after_commit() {
    expect_output_use_error(
        "output int result; procedure bad(into int dest) { int x; dest = 7; x = dest; }",
        "dest; }", "reading a written output still fails at its use");
}

void only_direct_whole_replace_is_permitted() {
    expect_output_use_error(
        "struct Pair { int x; }; output Pair result; "
        "procedure bad(into Pair dest) { dest.x = 1; }",
        "dest.x", "field write through an output formal is rejected");
    expect_output_use_error(
        "output int result; procedure bad(into int dest) { dest += 1; }",
        "dest +=", "compound output assignment is rejected");
    expect_output_use_error(
        "int other; output int result; procedure bad(into int dest) { "
        "(dest, other) = (1, 2); }",
        "dest, other", "parallel output target is rejected");
}

void output_cannot_be_forwarded() {
    expect_output_use_error(
        "output int result; procedure next(int x) { } "
        "procedure bad(into int dest) { next(dest); }",
        "dest);", "output formal cannot be forwarded as an input");
}

void output_actual_requires_writable_matching_place() {
    constexpr std::string_view readonly_source =
        "input int sample; output int result; "
        "procedure put(int value, into int dest) { dest = value; } "
        "put(1, sample);";
    const auto readonly = facio::compiler::compile(readonly_source);
    tt::expect(!readonly && readonly.error().code == facio::compiler::CompileError::readonly_target &&
               readonly.error().origin.begin == readonly_source.find("sample);") &&
               readonly.error().origin.end > readonly.error().origin.begin,
               "an into actual must be writable at the call site");

    constexpr std::string_view type_source =
        "bool result; procedure put(into int dest) { dest = 1; } put(result);";
    const auto wrong_type = facio::compiler::compile(type_source);
    tt::expect(!wrong_type && wrong_type.error().code == facio::compiler::CompileError::type_mismatch &&
               wrong_type.error().origin.begin == type_source.find("result);") &&
               wrong_type.error().origin.end > wrong_type.error().origin.begin,
               "an into actual must have the exact concrete type");

    constexpr std::string_view temporary_source =
        "output int result; procedure put(into int dest) { dest = 1; } put(1 + 2);";
    const auto temporary = facio::compiler::compile(temporary_source);
    tt::expect(!temporary &&
               temporary.error().code == facio::compiler::CompileError::invalid_output_actual &&
               temporary.error().origin.begin == temporary_source.find("1 + 2") &&
               temporary.error().origin.end > temporary.error().origin.begin,
               "a computed temporary is not an output place");
}

void host_input_name_remains_read_only_and_unshadowed() {
    constexpr std::string_view by_value =
        "input int x; output int result; "
        "procedure put(int value, into int dst) { dst = value; } "
        "put(x, result); present();";
    tt::expect(bool(facio::compiler::compile(by_value)),
               "a host input may be read as an ordinary by-value argument");

    constexpr std::string_view output_actual =
        "input int x; procedure put(int value, into int dst) { dst = value; } "
        "put(3, x);";
    const auto readonly = facio::compiler::compile(output_actual);
    tt::expect(!readonly && readonly.error().code == facio::compiler::CompileError::readonly_target &&
               readonly.error().origin.begin == output_actual.rfind("x);"),
               "the same host input cannot bind an into destination");

    constexpr std::string_view shadowed =
        "input int x; output int result; "
        "procedure put(int x, into int dst) { dst = x; } "
        "put(3, result);";
    const auto duplicate = facio::compiler::compile(shadowed);
    tt::expect(!duplicate && duplicate.error().code == facio::compiler::CompileError::duplicate_name,
               "a procedure parameter cannot shadow a host-visible input");
}

void output_actuals_cannot_provably_overlap() {
    constexpr std::string_view source =
        "output int result; "
        "procedure pair(into int first, into int second) { first = 1; second = 2; } "
        "pair(result, result);";
    const auto overlap = facio::compiler::compile(source);
    tt::expect(!overlap && overlap.error().code == facio::compiler::CompileError::overlapping_target &&
               overlap.error().origin.begin == source.rfind("result);") &&
               overlap.error().origin.end > overlap.error().origin.begin,
               "static output overlap points at the second actual");

    constexpr std::string_view field_source =
        "struct Pair { int x; int y; }; Pair box; "
        "procedure pair(into Pair whole, into int part) { "
        "whole = Pair { x: 1, y: 2 }; part = 3; } "
        "pair(box, box.x);";
    const auto field_overlap = facio::compiler::compile(field_source);
    tt::expect(!field_overlap &&
               field_overlap.error().code == facio::compiler::CompileError::overlapping_target &&
               field_overlap.error().origin.begin == field_source.rfind("box.x"),
               "whole-record output overlaps its field");

    constexpr std::string_view dynamic_source =
        "struct Indices { int i; int j; }; input Indices indices; int slots[2]; "
        "procedure pair(into int first, into int second) { first = 1; second = 2; } "
        "pair(slots[indices.i], slots[indices.j]);";
    const auto dynamic = facio::compiler::compile(dynamic_source);
    tt::expect(bool(dynamic), "dynamic output indices compile for the runtime overlap check");
}

void output_write_count_checks_unused_definitions() {
    constexpr std::string_view missing =
        "input int condition; output int result; "
        "procedure missing(into int dest) { if (condition) { dest = 1; } }";
    const auto missing_result = facio::compiler::compile(missing);
    tt::expect(!missing_result &&
               missing_result.error().code == facio::compiler::CompileError::output_missing_write &&
               missing_result.error().origin.begin == missing.rfind('}'),
               "an unused procedure must write its output on both normal branches");

    constexpr std::string_view twice =
        "output int result; procedure twice(into int dest) { dest = 1; dest = 2; }";
    const auto twice_result = facio::compiler::compile(twice);
    tt::expect(!twice_result &&
               twice_result.error().code == facio::compiler::CompileError::output_repeated_write &&
               twice_result.error().origin.begin == twice.rfind("dest = 2"),
               "the second reachable whole write names its source");

    constexpr std::string_view never_written =
        "procedure never(into int dest) { trap(); }";
    const auto trapped = facio::compiler::compile(never_written);
    tt::expect(!trapped &&
               trapped.error().code == facio::compiler::CompileError::output_missing_write,
               "trap-only procedures still require a reachable output assignment site");

    constexpr std::string_view unreachable_assignment =
        "procedure never(int x, into int dest) { trap(); dest = x; }";
    const auto unreachable = facio::compiler::compile(unreachable_assignment);
    tt::expect(!unreachable &&
               unreachable.error().code == facio::compiler::CompileError::output_missing_write &&
               unreachable.error().origin.begin == unreachable_assignment.find("into int dest"),
               "an output without a reachable write points to its formal declaration");

    constexpr std::string_view trapped_rhs =
        "procedure never(into int dest) { dest = 1 / 0; dest = 2; }";
    const auto trapped_assignment = facio::compiler::compile(trapped_rhs);
    tt::expect(!trapped_assignment &&
               trapped_assignment.error().code == facio::compiler::CompileError::output_missing_write,
               "a trapping RHS cannot count as a completed output write");

    constexpr std::string_view trapped_callee =
        "procedure stop() { trap(); } "
        "procedure never(into int dest) { stop(); dest = 1; }";
    const auto dead_after_call = facio::compiler::compile(trapped_callee);
    tt::expect(!dead_after_call &&
               dead_after_call.error().code == facio::compiler::CompileError::output_missing_write,
               "a call that cannot return does not make its successor reachable");
}

void output_write_count_handles_control_edges() {
    constexpr std::string_view early =
        "input int condition; procedure branch(into int dest) { "
        "if (condition) { dest = 1; return; } dest = 2; }";
    const auto early_result = facio::compiler::compile(early);
    tt::expect(bool(early_result),
               "both the early return and fallthrough write exactly once");

    constexpr std::string_view loop =
        "procedure once(into int dest) { while (true) { dest = 1; break; } }";
    const auto loop_result = facio::compiler::compile(loop);
    tt::expect(bool(loop_result),
               "constant-true loop with a break has one normal output write");

    constexpr std::string_view repeat =
        "input int condition; procedure repeat(into int dest) { "
        "while (condition) { dest = 1; } dest = 2; }";
    const auto repeated = facio::compiler::compile(repeat);
    tt::expect(!repeated &&
               repeated.error().code == facio::compiler::CompileError::output_repeated_write,
               "loop backedges expose repeated writes before optimization");

    constexpr std::string_view suspended =
        "procedure once(into int dest) { dest = 1; present(); yield(); }";
    const auto resumed = facio::compiler::compile(suspended);
    tt::expect(bool(resumed),
               "publication and yielding retain the one-write continuation");

    constexpr std::string_view return_without_write =
        "input int condition; procedure missing(into int dest) { "
        "if (condition) { return; } dest = 1; }";
    const auto missing_return = facio::compiler::compile(return_without_write);
    tt::expect(!missing_return &&
               missing_return.error().code == facio::compiler::CompileError::output_missing_write &&
               missing_return.error().origin.begin == return_without_write.find("return;"),
               "missing output write points at the early return");

    constexpr std::string_view nested_return =
        "procedure once(into int dest) { "
        "while (true) { while (true) { dest = 1; return; } } }";
    const auto nested = facio::compiler::compile(nested_return);
    tt::expect(bool(nested),
               "nested-loop early return exits with one completed output write");
}

void bound_output_actuals_survive_semantic_analysis() {
    constexpr std::string_view source =
        "input int index; output int slots[2]; "
        "procedure store(int value, into int destination) { destination = value; } "
        "store(7, slots[index]);";
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    tt::expect(bool(tokens), "output binding source scans");
    if (!tokens) return;
    auto parsed = facio::compiler::adapters::BisonParser::parse(*tokens);
    tt::expect(bool(parsed), "output binding source parses");
    if (!parsed) return;
    auto semantic = facio::compiler::implementations::SemanticAstBuilder::build(std::move(*parsed));
    tt::expect(bool(semantic), "valid into remains a semantic program for normalization");
    if (!semantic) return;
    tt::expect(semantic->procedures.size() == 1 &&
               semantic->procedures[0].parameter_modes.size() == 2 &&
               semantic->procedures[0].parameter_modes[0] ==
                   facio::compiler::domain::ast::ParameterMode::value &&
               semantic->procedures[0].parameter_modes[1] ==
                   facio::compiler::domain::ast::ParameterMode::into,
               "callee retains ordered value and output parameter modes");
    const auto call_id = semantic->syntax.entry.front();
    const auto& call_fact = *semantic->statements[call_id];
    tt::expect(call_fact.output_actuals.size() == 2 && !call_fact.output_actuals[0] &&
               call_fact.output_actuals[1] &&
               semantic->syntax.places[*call_fact.output_actuals[1]].steps.size() == 1,
               "call keeps a checked place for the output actual without changing argument order");
    const auto high = facio::compiler::implementations::HighIrGenerator::generate(*semantic);
    tt::expect(bool(high), "bound output actual reaches private High IR");
    if (!high) return;
    const auto* high_call = std::get_if<facio::compiler::domain::typed_ir::Call>(
        &high->statements[call_id.value].node);
    tt::expect(high_call && high_call->output_actuals.size() == 2 &&
               !high_call->output_actuals[0] && high_call->output_actuals[1] &&
               high->procedures[0].parameter_modes.size() == 2,
               "private High IR keeps ordered modes and the bound output place");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"output remains write only"> :
    jh::test::tiny_test::test_definition<"output remains write only",
        &tests::output_remains_write_only_after_commit> {};
template<> struct jh::test::tiny_test::test<"output whole write only"> :
    jh::test::tiny_test::test_definition<"output whole write only",
        &tests::only_direct_whole_replace_is_permitted> {};
template<> struct jh::test::tiny_test::test<"output forwarding rejected"> :
    jh::test::tiny_test::test_definition<"output forwarding rejected",
        &tests::output_cannot_be_forwarded> {};
template<> struct jh::test::tiny_test::test<"output actual writable"> :
    jh::test::tiny_test::test_definition<"output actual writable",
        &tests::output_actual_requires_writable_matching_place> {};
template<> struct jh::test::tiny_test::test<"host input output binding"> :
    jh::test::tiny_test::test_definition<"host input output binding",
        &tests::host_input_name_remains_read_only_and_unshadowed> {};
template<> struct jh::test::tiny_test::test<"output actual disjoint"> :
    jh::test::tiny_test::test_definition<"output actual disjoint",
        &tests::output_actuals_cannot_provably_overlap> {};
template<> struct jh::test::tiny_test::test<"output write counts"> :
    jh::test::tiny_test::test_definition<"output write counts",
        &tests::output_write_count_checks_unused_definitions> {};
template<> struct jh::test::tiny_test::test<"output control edges"> :
    jh::test::tiny_test::test_definition<"output control edges",
        &tests::output_write_count_handles_control_edges> {};
template<> struct jh::test::tiny_test::test<"bound output actuals"> :
    jh::test::tiny_test::test_definition<"bound output actuals",
        &tests::bound_output_actuals_survive_semantic_analysis> {};
template<> struct jh::test::tiny_test::session<"into semantic unit"> :
    jh::test::tiny_test::session_definition<"into semantic unit",
        jh::test::tiny_test::test<"output remains write only">,
        jh::test::tiny_test::test<"output whole write only">,
        jh::test::tiny_test::test<"output forwarding rejected">,
        jh::test::tiny_test::test<"output actual writable">,
        jh::test::tiny_test::test<"host input output binding">,
        jh::test::tiny_test::test<"output actual disjoint">,
        jh::test::tiny_test::test<"output write counts">,
        jh::test::tiny_test::test<"output control edges">,
        jh::test::tiny_test::test<"bound output actuals">> {};
namespace tests { [[maybe_unused]] const tt::session<"into semantic unit"> registered{}; }
