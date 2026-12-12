#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include "adapters/flex_bison/flex_scanner.hpp"
#include "adapters/flex_bison/bison_parser.hpp"
#include "implementations/semantic_ast/builder.hpp"
#include "implementations/lowering/mid_executor.hpp"
#include <facio/compiler/compiler.hpp>

#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace s = facio::compiler::domain::semantic_ast;

auto analyze(std::string_view source) {
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    if (!tokens) return facio::compiler::implementations::SemanticAstBuilder::Result{
        facio::compiler::CompileFailure{tokens.error(), {}, {}}};
    auto parsed = facio::compiler::adapters::BisonParser::parse(*tokens);
    if (!parsed) return facio::compiler::implementations::SemanticAstBuilder::Result{parsed.error()};
    return facio::compiler::implementations::SemanticAstBuilder::build(std::move(*parsed));
}

void expect_source(std::string_view source, const s::Program& analyzed,
                   std::string_view expression, bool eligible) {
    const auto begin = source.find(expression);
    bool found = false;
    for (std::size_t i = 0; i < analyzed.syntax.expressions.size(); ++i) {
        const auto span = analyzed.syntax.expressions[i].source;
        if (span.begin != begin || span.end != begin + expression.size()) continue;
        found = true;
        tt::expect(analyzed.expressions[i] &&
                   analyzed.expressions[i]->source_eligible == eligible,
                   "source eligibility follows declarations rather than folded values");
    }
    tt::expect(found, "named expression has a raw AST source span");
}

void literal_const_and_runtime_sources() {
    constexpr std::string_view source =
        "const int SCALE = 256; int mutable = 256; input int live; "
        "int result; bool flag; "
        "result = SCALE + 1; result = mutable + SCALE; result = live * 0; "
        "flag = false && (live > 0); flag = true || (live > 0);";
    const auto result = analyze(source);
    tt::expect(bool(result), "ordinary typed source provides eligibility facts");
    if (!result) return;
    expect_source(source, *result, "SCALE + 1", true);
    expect_source(source, *result, "mutable + SCALE", false);
    expect_source(source, *result, "live * 0", false);
    expect_source(source, *result, "false && (live > 0)", false);
    expect_source(source, *result, "true || (live > 0)", false);
}

void pure_aggregates_and_consteval_calls() {
    constexpr std::string_view source =
        "struct Pair { int raw; }; "
        "const int SCALE = 256; const int cells[2] = [1, 2]; int mutable; "
        "consteval function int identity(int value) { return value; } "
        "int result; result = Pair { raw: SCALE }.raw; result = cells[0]; "
        "result = identity(SCALE); result = identity(mutable);";
    const auto result = analyze(source);
    tt::expect(bool(result), "aggregate and compile-time call source analyzes");
    if (!result) return;
    expect_source(source, *result, "Pair { raw: SCALE }.raw", true);
    expect_source(source, *result, "cells[0]", true);
    expect_source(source, *result, "identity(SCALE)", true);
    expect_source(source, *result, "identity(mutable)", false);
}

void concrete_template_uses_check_declared_sources() {
    constexpr std::string_view mutable_source =
        "template<int N> struct Fixed { int raw; }; "
        "int x = 256; Fixed<x> value;";
    const auto mutable_use = facio::compiler::compile(mutable_source);
    tt::expect(!mutable_use && mutable_use.error().code == facio::compiler::CompileError::invalid_constant &&
               mutable_use.error().origin.begin == mutable_source.find("<x>") + 1,
               "mutable value cannot become a template argument even with a constant initializer");

    constexpr std::string_view zero_fold =
        "template<int N> struct Fixed { int raw; }; "
        "input int x; Fixed<1 + x * 0> value;";
    const auto runtime_use = facio::compiler::compile(zero_fold);
    tt::expect(!runtime_use && runtime_use.error().code == facio::compiler::CompileError::invalid_constant &&
               runtime_use.error().origin.begin == zero_fold.find("1 + x * 0"),
               "runtime input times zero cannot be laundered into a template value");

    constexpr std::string_view const_source =
        "template<int N> struct Fixed { int raw; }; "
        "const int SCALE = 256; Fixed<SCALE> value;";
    const auto const_use = facio::compiler::compile(const_source);
    tt::expect(bool(const_use), "eligible const value instantiates Fixed<SCALE>");

    constexpr std::string_view wrong_type =
        "template<bool Enabled> struct Flag { int raw; }; Flag<3> value;";
    const auto mismatch = facio::compiler::compile(wrong_type);
    tt::expect(!mismatch && mismatch.error().code == facio::compiler::CompileError::type_mismatch,
               "concrete argument type must match a value formal type");

    constexpr std::string_view conflicting_formals =
        "template<int N> struct Choice { int raw; }; "
        "template<bool Enabled> struct Choice { int raw; }; "
        "Choice<true> value;";
    const auto conflict = facio::compiler::compile(conflicting_formals);
    tt::expect(!conflict && conflict.error().code ==
                   facio::compiler::CompileError::template_signature_mismatch &&
               conflict.error().related_origins.size() == 2,
               "same-name templates cannot overload their value formal types");

    constexpr std::string_view scalar_array_conflict =
        "template<int x> struct A { int raw; }; "
        "template<int x[30]> struct A { int raw; };";
    const auto scalar_array = facio::compiler::compile(scalar_array_conflict);
    tt::expect(!scalar_array &&
               scalar_array.error().code ==
                   facio::compiler::CompileError::template_signature_mismatch &&
               scalar_array.error().related_origins.size() == 2 &&
               scalar_array.error().origin.begin ==
                   scalar_array_conflict.find("template<int x[30]>"),
               "scalar and fixed-array formals cannot define the same template name");

    constexpr std::string_view constrained_conflict =
        "template<int x> requires (x > 0) struct A { int raw; }; "
        "template<int x[30]> requires (x[0] > 0) struct A { int raw; };";
    const auto constrained = facio::compiler::compile(constrained_conflict);
    tt::expect(!constrained &&
               constrained.error().code ==
                   facio::compiler::CompileError::template_signature_mismatch,
               "requires clauses cannot authorize a same-name formal type overload");

    const auto reversed = facio::compiler::compile(
        "template<int x[30]> requires (x[0] > 0) struct A { int raw; }; "
        "template<int x> struct A { int raw; };");
    tt::expect(!reversed &&
               reversed.error().code ==
                   facio::compiler::CompileError::template_signature_mismatch,
               "reversing declaration order cannot authorize an array/scalar overload");

    constexpr std::string_view array_formal =
        "template<int Values[2]> struct Holder { int raw; }; "
        "const int values[2] = [1, 2]; Holder<values> holder;";
    const auto aggregate = facio::compiler::compile(array_formal);
    tt::expect(bool(aggregate), "a finite array value formal accepts a const array value");

    constexpr std::string_view skipped_name =
        "template<bool Enabled> struct Flag { int raw; }; "
        "Flag<false && missing> flag;";
    const auto unknown = facio::compiler::compile(skipped_name);
    tt::expect(!unknown && unknown.error().code == facio::compiler::CompileError::unknown_name,
               "short circuit does not skip static name binding of a template argument");

    constexpr std::string_view skipped_type =
        "template<bool Enabled> struct Flag { int raw; }; "
        "Flag<false && (true + 1)> flag;";
    const auto bad_type = facio::compiler::compile(skipped_type);
    tt::expect(!bad_type && bad_type.error().code == facio::compiler::CompileError::type_mismatch,
               "short circuit does not skip static type checking of a template argument");
}

void callable_and_constructor_uses_check_sources() {
    constexpr std::string_view procedure_source =
        "template<int N> procedure use() { } "
        "procedure outer() { int x = 1; use<x>(); } outer();";
    const auto procedure = facio::compiler::compile(procedure_source);
    tt::expect(!procedure && procedure.error().code == facio::compiler::CompileError::invalid_constant &&
               procedure.error().origin.begin == procedure_source.find("<x>") + 1,
               "runtime local cannot serve as an explicit procedure template argument");

    constexpr std::string_view constructor_source =
        "template<int N> struct Fixed { int raw; }; "
        "int x = 1; int result; result = Fixed<x> { raw: 1 }.raw;";
    const auto constructor = facio::compiler::compile(constructor_source);
    tt::expect(!constructor &&
               constructor.error().code == facio::compiler::CompileError::invalid_constant &&
               constructor.error().origin.begin == constructor_source.find("<x>") + 1,
               "a specialized record constructor checks the value source before materialization");

    constexpr std::string_view function_source =
        "template<int N> consteval function int value() { return N; } "
        "int x = 1; const int result = value<x>();";
    const auto function = facio::compiler::compile(function_source);
    tt::expect(!function && function.error().code == facio::compiler::CompileError::invalid_constant &&
               function.error().origin.begin == function_source.find("<x>") + 1,
               "compile-time function template arguments reject mutable sources");
}

void concrete_record_identity_is_canonical() {
    constexpr std::string_view source =
        "template<int N> struct Fixed { int raw; }; "
        "Fixed<2> first; Fixed<1 + 1> second; "
        "first = second; second = Fixed<2> { raw: 7 };";
    const auto result = facio::compiler::compile(source);
    tt::expect(bool(result), "equal typed arguments share one concrete record identity");
    if (!result) return;
    std::optional<facio::compiler::domain::typed_ir::TypeId> first;
    std::optional<facio::compiler::domain::typed_ir::TypeId> second;
    for (const auto& symbol : result->typed.symbols) {
        if (symbol.name == "first") first = symbol.type;
        if (symbol.name == "second") second = symbol.type;
    }
    tt::expect(first && second && *first == *second,
               "distinct source spellings resolve to the same nominal TypeId");

    constexpr std::string_view distinct_source =
        "template<int N> struct Fixed { int raw; }; "
        "Fixed<2> first; Fixed<3> second; first = second;";
    const auto distinct = facio::compiler::compile(distinct_source);
    tt::expect(!distinct && distinct.error().code == facio::compiler::CompileError::type_mismatch &&
               distinct.error().origin.begin == distinct_source.find("first = second"),
               "different typed arguments retain different nominal identities");
}

void unused_constraints_are_statically_bound() {
    const auto valid = facio::compiler::compile(
        "template<int N> requires (N > 0) struct Positive { int raw; }; "
        "template<int N> requires (N <= 0) struct Positive { bool flag; };");
    tt::expect(bool(valid), "unused same-head constrained candidates have well-typed bool predicates");

    constexpr std::string_view non_bool =
        "template<int N> requires (N + 1) struct Bad { int raw; };";
    const auto wrong_type = facio::compiler::compile(non_bool);
    tt::expect(!wrong_type && wrong_type.error().code == facio::compiler::CompileError::type_mismatch &&
               wrong_type.error().origin.begin == non_bool.find("(N + 1)"),
               "an unused requires predicate must have type bool at its source");

    constexpr std::string_view skipped_name =
        "template<int N> requires (false && missing) struct Bad { int raw; };";
    const auto unknown = facio::compiler::compile(skipped_name);
    tt::expect(!unknown && unknown.error().code == facio::compiler::CompileError::unknown_name &&
               unknown.error().origin.begin == skipped_name.find("missing"),
               "an unused skipped requires branch still binds names");

    constexpr std::string_view skipped_type =
        "template<int N> requires (false && (N + true)) struct Bad { int raw; };";
    const auto mismatch = facio::compiler::compile(skipped_type);
    tt::expect(!mismatch && mismatch.error().code == facio::compiler::CompileError::type_mismatch,
               "an unused skipped requires branch still checks types");

    constexpr std::string_view procedure_type =
        "template<bool B> requires (B + 1) procedure select() { }";
    const auto procedure = facio::compiler::compile(procedure_type);
    tt::expect(!procedure && procedure.error().code == facio::compiler::CompileError::type_mismatch,
               "an unused procedure candidate checks its predicate before instance expansion");

    constexpr std::string_view function_name =
        "template<int N> requires (false && missing) "
        "consteval function int select() { return N; }";
    const auto function = facio::compiler::compile(function_name);
    tt::expect(!function && function.error().code == facio::compiler::CompileError::unknown_name &&
               function.error().origin.begin == function_name.find("missing"),
               "an unused compile-time function candidate binds skipped predicate names");

    constexpr std::string_view used_wrong_type =
        "template<int N> requires (N + 1) struct Bad { int raw; }; Bad<2> value;";
    const auto used = facio::compiler::compile(used_wrong_type);
    tt::expect(!used && used.error().code == facio::compiler::CompileError::type_mismatch &&
               used.error().origin.begin == used_wrong_type.find("(N + 1)"),
               "a used candidate checks its predicate type before instance selection");

    constexpr std::string_view other_bad_candidate =
        "template<int N> requires (N > 0) struct Choice { int raw; }; "
        "template<int M> requires (false && missing) struct Choice { int raw; }; "
        "Choice<2> value;";
    const auto family = facio::compiler::compile(other_bad_candidate);
    tt::expect(!family && family.error().code == facio::compiler::CompileError::unknown_name &&
               family.error().origin.begin == other_bad_candidate.find("missing"),
               "every same-head candidate binds skipped names before selecting an instance");

    constexpr std::string_view used_procedure =
        "template<int N> requires (N + 1) procedure select() { } select<2>();";
    const auto procedure_call = facio::compiler::compile(used_procedure);
    tt::expect(!procedure_call &&
               procedure_call.error().code == facio::compiler::CompileError::type_mismatch,
               "a used procedure family checks predicate type before instance expansion");

    constexpr std::string_view used_function =
        "template<int N> requires (false && missing) "
        "consteval function int select() { return N; } "
        "const int value = select<2>();";
    const auto function_call = facio::compiler::compile(used_function);
    tt::expect(!function_call &&
               function_call.error().code == facio::compiler::CompileError::unknown_name &&
               function_call.error().origin.begin == used_function.find("missing"),
               "a used compile-time function family binds skipped predicate names");

    constexpr std::string_view runtime_predicate =
        "input int live; template<int N> requires (true || live > 0) "
        "struct Bad { int raw; };";
    const auto runtime = facio::compiler::compile(runtime_predicate);
    tt::expect(!runtime && runtime.error().code == facio::compiler::CompileError::invalid_constant &&
               runtime.error().origin.begin == runtime_predicate.find("(true || live > 0)"),
               "short-circuit truth cannot admit a runtime input into a template predicate");
}

void duplicate_bound_predicates_are_redefinitions() {
    constexpr std::string_view renamed =
        "template<int N> requires (N > 0) struct Choice { int x; }; "
        "template<int M> requires ((M > 0)) struct Choice { bool y; };";
    const auto duplicate = facio::compiler::compile(renamed);
    tt::expect(!duplicate && duplicate.error().code ==
                   facio::compiler::CompileError::template_signature_mismatch &&
               duplicate.error().origin.begin == renamed.find("template<int M>"),
               "formal renaming and redundant grouping do not create a new candidate");

    constexpr std::string_view implicit_true =
        "template<int N> struct Choice { int x; }; "
        "template<int M> requires (true) struct Choice { bool y; };";
    const auto same_true = facio::compiler::compile(implicit_true);
    tt::expect(!same_true && same_true.error().code ==
                   facio::compiler::CompileError::template_signature_mismatch,
               "an omitted requires predicate equals literal true in one family");

    const auto distinct = facio::compiler::compile(
        "template<int N> requires (N > 0) struct Choice { int x; }; "
        "template<int M> requires (M >= 0) struct Choice { bool y; };");
    tt::expect(bool(distinct), "distinct structural predicates coexist without implication ranking");

    constexpr std::string_view ordinary_overload =
        "template<int N> procedure choose(int value) { } "
        "template<int M> procedure choose(bool value) { }";
    const auto overload = facio::compiler::compile(ordinary_overload);
    tt::expect(!overload && overload.error().code ==
                   facio::compiler::CompileError::template_signature_mismatch,
               "the value-template feature does not introduce ordinary callable overloads");
}

void global_names_and_template_signatures_are_unique() {
    const auto count = facio::compiler::compile(
        "template<int N> struct Value { int x; }; "
        "template<int N, int M> struct Value { int x; };");
    tt::expect(!count && count.error().code ==
                   facio::compiler::CompileError::template_signature_mismatch &&
               count.error().related_origins.size() == 2,
               "an unused family rejects a different template parameter count");

    const auto order = facio::compiler::compile(
        "template<int N, bool Enabled> struct Value { int x; }; "
        "template<bool Enabled, int N> struct Value { int x; };");
    tt::expect(!order && order.error().code ==
                   facio::compiler::CompileError::template_signature_mismatch,
               "an unused family rejects reordered template parameter types");

    const auto kinds = facio::compiler::compile(
        "template<int N> procedure calculate(int x) { } "
        "template<int N> consteval function int calculate(int x) { return x; }");
    tt::expect(!kinds && kinds.error().code ==
                   facio::compiler::CompileError::template_signature_mismatch,
               "runtime and compile-time template callables cannot share a name");

    const auto mixed = facio::compiler::compile(
        "template<int N> struct Value { int x; }; "
        "struct Value { int x; };");
    tt::expect(!mixed && mixed.error().code ==
                   facio::compiler::CompileError::template_signature_mismatch,
               "template and ordinary declarations cannot share a name");

    const auto mixed_reverse = facio::compiler::compile(
        "struct Value { int x; }; "
        "template<int N> struct Value { int x; };");
    tt::expect(!mixed_reverse && mixed_reverse.error().code ==
                   facio::compiler::CompileError::template_signature_mismatch,
               "declaration order does not change template versus ordinary conflict");

    const auto ordinary = facio::compiler::compile(
        "procedure calculate(int x) { } "
        "procedure calculate(bool x) { }");
    tt::expect(!ordinary && ordinary.error().code ==
                   facio::compiler::CompileError::duplicate_name,
               "ordinary runtime procedures cannot overload by parameter type");

    const auto category = facio::compiler::compile(
        "procedure calculate(int x) { } "
        "consteval function int calculate(int x) { return x; }");
    tt::expect(!category && category.error().code ==
                   facio::compiler::CompileError::duplicate_name,
               "runtime and compile-time ordinary callables cannot share a name");
}

void unused_template_definitions_report_independent_errors() {
    constexpr std::string_view unknown_value =
        "template<int N> procedure bad(into int dst) { dst = missing; } "
        "halt();";
    const auto missing = facio::compiler::compile(unknown_value);
    tt::expect(!missing && missing.error().code ==
                   facio::compiler::CompileError::unknown_name &&
               missing.error().origin.begin == unknown_value.find("missing"),
               "an unused procedure candidate cannot hide an independent unknown name");

    const auto duplicate_parameter = facio::compiler::compile(
        "template<int N> procedure bad(int x, int x) { } halt();");
    tt::expect(!duplicate_parameter && duplicate_parameter.error().code ==
                   facio::compiler::CompileError::duplicate_name,
               "an unused candidate cannot repeat an ordinary parameter name");

    const auto unknown_field_type = facio::compiler::compile(
        "template<int N> struct Bad { Missing value; }; halt();");
    tt::expect(!unknown_field_type && unknown_field_type.error().code ==
                   facio::compiler::CompileError::unknown_type,
               "an unused record candidate cannot hide an independent unknown field type");

    const auto duplicate_field = facio::compiler::compile(
        "template<int N> struct Bad { int x; int x; }; halt();");
    tt::expect(!duplicate_field && duplicate_field.error().code ==
                   facio::compiler::CompileError::duplicate_name,
               "an unused record candidate cannot repeat a field name");

    const auto output_read = facio::compiler::compile(
        "template<int N> procedure bad(into int dst) { int copy = dst; dst = 1; } halt();");
    tt::expect(!output_read && output_read.error().code ==
                   facio::compiler::CompileError::invalid_output_use,
               "an unused procedure candidate cannot read an output formal");

    const auto missing_write = facio::compiler::compile(
        "template<int N> procedure bad(into int dst) { } halt();");
    tt::expect(!missing_write && missing_write.error().code ==
                   facio::compiler::CompileError::output_missing_write,
               "an unused procedure candidate must write its output on normal exit");

    const auto repeated_write = facio::compiler::compile(
        "template<int N> procedure bad(into int dst) { dst = 1; dst = 2; } halt();");
    tt::expect(!repeated_write && repeated_write.error().code ==
                   facio::compiler::CompileError::output_repeated_write,
               "an unused procedure candidate cannot write an output twice");

    const auto value_return = facio::compiler::compile(
        "template<int N> procedure bad() { return 1; } halt();");
    tt::expect(!value_return && value_return.error().code ==
                   facio::compiler::CompileError::type_mismatch,
               "an unused runtime template candidate cannot return a value");

    const auto parallel_output = facio::compiler::compile(
        "template<int N> procedure bad(into int dst) { "
        "int other; (dst, other) = (1, 2); } halt();");
    tt::expect(!parallel_output && parallel_output.error().code ==
                   facio::compiler::CompileError::invalid_output_use,
               "an unused output formal cannot be a parallel assignment target");

    const auto effectful_function = facio::compiler::compile(
        "template<int N> consteval function int bad() { present(); return 1; } halt();");
    tt::expect(!effectful_function && effectful_function.error().code ==
                   facio::compiler::CompileError::consteval_effect,
               "an unused compile-time function candidate cannot contain a runtime event");

    const auto invalid_break = facio::compiler::compile(
        "template<int N> procedure bad() { break; } halt();");
    tt::expect(!invalid_break && invalid_break.error().code ==
                   facio::compiler::CompileError::invalid_control,
               "an unused procedure candidate cannot break outside a loop");
}

void nested_candidate_failure_belongs_to_inner_use() {
    constexpr std::string_view source =
        "template<int N> requires (N > 0) struct Inner { int value; }; "
        "template<int N> requires (true) struct Outer { Inner<N - 1> child; }; "
        "Outer<1> object;";
    const auto failed = facio::compiler::compile(source);
    tt::expect(!failed && failed.error().code ==
                   facio::compiler::CompileError::template_no_match &&
               failed.error().origin.begin == source.find("Inner<N - 1>"),
               "an accepted outer candidate reports the inner template's missing instance");
    const auto valid = facio::compiler::compile(
        "template<int N> requires (N > 0) struct Inner { int value; }; "
        "template<int N> requires (true) struct Outer { Inner<N - 1> child; }; "
        "Outer<2> object;");
    tt::expect(bool(valid),
               "a satisfying inner candidate materializes within the accepted outer layout");
}

void later_template_declaration_is_visible_to_earlier_type_use() {
    constexpr std::string_view source =
        "Fixed<2> value; template<int N> struct Fixed { int raw; }; "
        "value = Fixed<2> { raw: 7 };";
    const auto compiled = facio::compiler::compile(source);
    tt::expect(bool(compiled),
               "a top-level template declaration is visible to an earlier concrete type use");
}

void consteval_function_candidates_are_selected() {
    constexpr std::string_view selected_source =
        "template<int N> requires (N > 0) "
        "consteval function int choose(int x) { return x + N; } "
        "template<int M> requires (M < 0) "
        "consteval function int choose(int x) { return x - M; } "
        "const int first = choose<3>(4); const int second = choose<-2>(4); "
        "const int again = choose<3>(8); "
        "output int result; result = first + second; present();";
    facio::compiler::CompileOptions limits;
    limits.max_template_instances = 2;
    const auto selected = facio::compiler::compile(selected_source, limits);
    tt::expect(bool(selected),
               "constrained compile-time function candidates compile through public Mid IR");
    if (selected) {
        std::optional<std::int32_t> first;
        std::optional<std::int32_t> second;
        std::optional<std::int32_t> again;
        for (std::size_t index = 0; index < selected->typed.symbols.size(); ++index) {
            if (index >= selected->constants.size() ||
                !selected->constants[index]) continue;
            if (selected->typed.symbols[index].name == "first")
                first = selected->constants[index]->scalar;
            if (selected->typed.symbols[index].name == "second")
                second = selected->constants[index]->scalar;
            if (selected->typed.symbols[index].name == "again")
                again = selected->constants[index]->scalar;
        }
        tt::expect(first == 7 && second == 6 && again == 11,
                   "selected compile-time bodies materialize their distinct values");
        tt::expect(selected->typed.consteval_functions.empty(),
                   "public Mid IR contains no compile-time function bodies");
    }
    limits.max_template_instances = 1;
    const auto limited = facio::compiler::compile(selected_source, limits);
    tt::expect(!limited && limited.error().code ==
                   facio::compiler::CompileError::program_too_large &&
               limited.error().origin.begin == selected_source.find("choose<-2>"),
               "two distinct typed instances exceed a one-instance bound at the second use");

    constexpr std::string_view no_match_source =
        "template<int N> requires (N > 0) "
        "consteval function int choose() { return N; } "
        "const int result = choose<0>();";
    const auto no_match = facio::compiler::compile(no_match_source);
    tt::expect(!no_match && no_match.error().code ==
                   facio::compiler::CompileError::template_no_match &&
               no_match.error().origin.begin == no_match_source.find("choose<0>"),
               "a false compile-time function candidate reports no match at its use");

    constexpr std::string_view ambiguous_source =
        "template<int N> requires (N >= 0) "
        "consteval function int choose() { return N; } "
        "template<int N> requires (N <= 0) "
        "consteval function int choose() { return N + 1; } "
        "const int result = choose<0>();";
    const auto ambiguous = facio::compiler::compile(ambiguous_source);
    tt::expect(!ambiguous && ambiguous.error().code ==
                   facio::compiler::CompileError::template_ambiguity &&
               ambiguous.error().origin.begin == ambiguous_source.find("choose<0>") &&
               ambiguous.error().related_origins.size() == 2,
               "overlapping compile-time function candidates report both declarations");

    constexpr std::string_view inner_source =
        "template<int N> requires (N > 0) "
        "consteval function int inner() { return N; } "
        "template<int N> requires (true) "
        "consteval function int outer() { return inner<N - 1>(); } "
        "const int result = outer<1>();";
    const auto inner = facio::compiler::compile(inner_source);
    tt::expect(!inner && inner.error().code ==
                   facio::compiler::CompileError::template_no_match &&
               inner.error().origin.begin == inner_source.find("inner<N - 1>"),
               "a selected outer compile-time function reports its inner missing instance");

    const auto reversed = facio::compiler::compile(
        "template<int N> requires (N < 0) "
        "consteval function int choose() { return -N; } "
        "template<int N> requires (N > 0) "
        "consteval function int choose() { return N; } "
        "const int answer = choose<3>();");
    tt::expect(bool(reversed),
               "candidate declaration order cannot change a unique function selection");

    constexpr std::string_view predicate_fault_source =
        "template<int N> requires (N > 0) "
        "consteval function int choose() { return N; } "
        "template<int N> requires (1 / 0 > 0) "
        "consteval function int choose() { return 0; } "
        "const int answer = choose<3>();";
    const auto predicate_fault = facio::compiler::compile(predicate_fault_source);
    tt::expect(!predicate_fault && predicate_fault.error().code ==
                   facio::compiler::CompileError::consteval_division_by_zero &&
               predicate_fault.error().origin.begin ==
                   predicate_fault_source.find("1 / 0"),
               "a matching candidate cannot hide another candidate's predicate failure");

    const auto dependent_result = facio::compiler::compile(
        "template<int N> struct Fixed { int raw; }; "
        "template<int N> consteval function Fixed<N> make() { "
        "return Fixed<N> { raw: N }; } "
        "const Fixed<3> value = make<3>(); "
        "output int result; result = value.raw; present();");
    tt::expect(bool(dependent_result),
               "a selected function template resolves its dependent return layout");
}

void template_instance_limits_are_source_located() {
    constexpr std::string_view record_source =
        "template<int N> struct Fixed { int value; }; "
        "Fixed<1> first; Fixed<2> second;";
    facio::compiler::CompileOptions limits;
    limits.max_template_instances = 1;
    const auto record = facio::compiler::compile(record_source, limits);
    tt::expect(!record && record.error().code ==
                   facio::compiler::CompileError::program_too_large &&
               record.error().origin.begin == record_source.find("Fixed<2>"),
               "a second concrete record exceeds the configurable instance bound at its use");
}

void consteval_control_flow_can_supply_template_prerequisites() {
    constexpr std::string_view source =
        "consteval function bool positive(int x) { "
        "int count = 0; "
        "while (count < x) { count += 1; } "
        "if (count > 0) { return true; } "
        "return false; } "
        "template<int N> requires (positive(N)) "
        "struct Choice { int value; }; "
        "Choice<3> selected;";
    const auto selected = facio::compiler::compile(source);
    tt::expect(bool(selected),
               "a complete compile-time control-flow body can select a record candidate");

    constexpr std::string_view no_match_source =
        "consteval function bool positive(int x) { "
        "int count = 0; "
        "while (count < x) { count += 1; } "
        "if (count > 0) { return true; } "
        "return false; } "
        "template<int N> requires (positive(N)) "
        "struct Choice { int value; }; "
        "Choice<0> selected;";
    const auto no_match = facio::compiler::compile(no_match_source);
    tt::expect(!no_match && no_match.error().code ==
                   facio::compiler::CompileError::template_no_match &&
               no_match.error().origin.begin == no_match_source.find("Choice<0>"),
               "the alternate return path makes the candidate ineligible at its use");

    constexpr std::string_view actual_source =
        "consteval function int sum(int limit) { "
        "int current = 0; int total = 0; "
        "while (current < limit) { "
        "current += 1; total += current; } "
        "return total; } "
        "template<int N> struct Fixed { int value; }; "
        "Fixed<sum(3)> selected;";
    const auto actual = facio::compiler::compile(actual_source);
    tt::expect(bool(actual),
               "a complete compile-time loop can produce a concrete template argument");

    constexpr std::string_view dependent_source =
        "template<int N> consteval function int next() { return N + 1; } "
        "template<int N> struct Fixed { int value; }; "
        "template<int N> struct Outer { Fixed<next<N>()> inner; }; "
        "Outer<2> selected;";
    const auto dependent = facio::compiler::compile(dependent_source);
    tt::expect(bool(dependent),
               "a concrete compile-time function instance supplies a dependent record field type");

    constexpr std::string_view predicate_source =
        "template<int M> consteval function bool accepts() { return M > 0; } "
        "template<int N> requires (accepts<N>()) "
        "struct Choice { int value; }; "
        "Choice<2> selected;";
    const auto predicate_instance = facio::compiler::compile(predicate_source);
    tt::expect(bool(predicate_instance),
               "a compile-time function template may remain dependent until candidate selection");

    constexpr std::string_view predicate_false_source =
        "template<int M> consteval function bool accepts() { return M > 0; } "
        "template<int N> requires (accepts<N>()) "
        "struct Choice { int value; }; "
        "Choice<0> selected;";
    const auto predicate_false = facio::compiler::compile(predicate_false_source);
    tt::expect(!predicate_false && predicate_false.error().code ==
                   facio::compiler::CompileError::template_no_match &&
               predicate_false.error().origin.begin ==
                   predicate_false_source.find("Choice<0>"),
               "a dependent function predicate is evaluated for the concrete outer value");

    const auto procedure = facio::compiler::compile(
        "template<int M> consteval function bool accepts() { return M > 0; } "
        "template<int N> requires (accepts<N>()) "
        "procedure fill(into int dst) { dst = N; } "
        "output int result; fill<2>(result); present();");
    tt::expect(bool(procedure),
               "a runtime procedure candidate resolves a dependent compile-time predicate");

    const auto function = facio::compiler::compile(
        "template<int M> consteval function bool accepts() { return M > 0; } "
        "template<int N> requires (accepts<N>()) "
        "consteval function int value() { return N; } "
        "const int answer = value<2>(); "
        "output int result; result = answer; present();");
    tt::expect(bool(function),
               "a compile-time function candidate resolves a dependent predicate");

    constexpr std::string_view nested_source =
        "template<int M> consteval function bool accepts() { return M > 0; } "
        "template<int N> requires (accepts<N>()) "
        "struct Inner { int value; }; "
        "template<int N> requires (true) "
        "struct Outer { Inner<N - 1> inner; }; "
        "Outer<1> selected;";
    const auto nested = facio::compiler::compile(nested_source);
    tt::expect(!nested && nested.error().code ==
                   facio::compiler::CompileError::template_no_match &&
               nested.error().origin.begin == nested_source.find("Inner<N - 1>"),
               "an outer true predicate cannot hide the inner dependent no-match");

    constexpr std::string_view bad_ordinary_argument =
        "template<int M> consteval function bool accepts(bool flag) { "
        "return flag; } "
        "template<int N> requires (accepts<N>(1)) "
        "struct Choice { int value; };";
    const auto invalid_argument = facio::compiler::compile(
        bad_ordinary_argument);
    tt::expect(!invalid_argument && invalid_argument.error().code ==
                   facio::compiler::CompileError::type_mismatch &&
               invalid_argument.error().origin.begin ==
                   bad_ordinary_argument.find("1))"),
               "an unused dependent predicate still checks an independent argument type");
}

void aggregate_template_values_reach_predicates_and_bodies() {
    constexpr std::string_view record_prefix =
        "struct Pair { int low; int high; }; "
        "const Pair ACTUAL = Pair { low: 2, high: 5 }; ";
    const auto predicate = facio::compiler::compile(
        std::string{record_prefix} +
        "template<Pair P> consteval function bool ascending() { "
        "return P.low < P.high; } "
        "template<Pair P> requires (ascending<P>()) "
        "struct Choice { int value; }; Choice<ACTUAL> selected;");
    tt::expect(bool(predicate),
               "an aggregate outer value supplies a dependent function predicate");

    const auto layout = facio::compiler::compile(
        std::string{record_prefix} +
        "template<Pair P> struct Buffer { int values[P.high]; }; "
        "Buffer<ACTUAL> selected;");
    tt::expect(bool(layout),
               "an aggregate value formal determines a concrete field extent");
    if (layout) {
        const auto record = std::ranges::find_if(layout->typed.types,
            [](const auto& type) {
                return type.name.starts_with("Buffer$T$");
            });
        tt::expect(record != layout->typed.types.end() &&
                   record->fields.size() == 1 &&
                   layout->typed.types[record->fields.front().type].length == 5,
                   "the concrete Buffer field contains five Cells");
    }

    auto procedure = facio::compiler::compile(
        std::string{record_prefix} +
        "template<Pair P> procedure sum(into int dst) { "
        "dst = P.low + P.high; } "
        "output int result; sum<ACTUAL>(result); present();");
    tt::expect(bool(procedure),
               "an aggregate procedure formal is available in its concrete body");
    if (procedure) {
        auto machine = facio::compiler::implementations::MidExecutor::load(
            std::move(*procedure));
        tt::expect(bool(machine), "aggregate procedure Mid IR loads");
        if (machine) {
            const auto state = machine->run(10'000);
            const auto& outputs = machine->last_snapshot().outputs;
            tt::expect(state && *state ==
                           facio::compiler::implementations::MidExecutionState::presented &&
                       outputs.size() == 1 && outputs.front().second.scalar == 7,
                       "the aggregate procedure body publishes the sum 7");
        }
    }

    auto function = facio::compiler::compile(
        std::string{record_prefix} +
        "template<Pair P> consteval function int sum() { "
        "return P.low + P.high; } "
        "const int answer = sum<ACTUAL>(); output int result; "
        "result = answer; present();");
    tt::expect(bool(function),
               "an aggregate compile-time function formal is available in its concrete body");
    if (function) {
        auto machine = facio::compiler::implementations::MidExecutor::load(
            std::move(*function));
        tt::expect(bool(machine), "aggregate function Mid IR loads");
        if (machine) {
            const auto state = machine->run(10'000);
            const auto& outputs = machine->last_snapshot().outputs;
            tt::expect(state && *state ==
                           facio::compiler::implementations::MidExecutionState::presented &&
                       outputs.size() == 1 && outputs.front().second.scalar == 7,
                       "the aggregate compile-time result is materialized as 7");
        }
    }

    const auto array = facio::compiler::compile(
        "const int VALUES[2] = [2, 5]; "
        "template<int Items[2]> struct Buffer { int values[Items[1]]; }; "
        "Buffer<VALUES> selected;");
    tt::expect(bool(array),
               "a fixed-array value formal supplies a concrete field extent");
    if (array) {
        const auto record = std::ranges::find_if(array->typed.types,
            [](const auto& type) {
                return type.name.starts_with("Buffer$T$");
            });
        tt::expect(record != array->typed.types.end() &&
                   record->fields.size() == 1 &&
                   array->typed.types[record->fields.front().type].length == 5,
                   "the array formal's second element determines five Cells");
    }
}

void aggregate_template_keys_include_type_and_ordered_cells() {
    constexpr std::string_view same_source =
        "struct Pair { int low; int high; }; "
        "const Pair FIRST = Pair { low: 2, high: 5 }; "
        "const Pair COPY = Pair { low: 2, high: 5 }; "
        "template<Pair P> struct Holder { int raw; }; "
        "Holder<FIRST> one; Holder<COPY> two;";
    facio::compiler::CompileOptions limits;
    limits.max_template_instances = 1;
    const auto same = facio::compiler::compile(same_source, limits);
    tt::expect(bool(same),
               "equal record contents reuse one nominal template instance");
    if (same) {
        std::optional<facio::compiler::domain::typed_ir::TypeId> one;
        std::optional<facio::compiler::domain::typed_ir::TypeId> two;
        for (const auto& symbol : same->typed.symbols) {
            if (symbol.name == "one") one = symbol.type;
            if (symbol.name == "two") two = symbol.type;
        }
        tt::expect(one && two && *one == *two,
                   "record argument spelling does not change instance identity");
    }

    constexpr std::string_view different_source =
        "const int FIRST[2] = [2, 5]; "
        "const int REVERSED[2] = [5, 2]; "
        "template<int Items[2]> struct Holder { int raw; }; "
        "Holder<FIRST> one; Holder<REVERSED> two;";
    const auto different = facio::compiler::compile(different_source, limits);
    tt::expect(!different && different.error().code ==
                   facio::compiler::CompileError::program_too_large &&
               different.error().origin.begin ==
                   different_source.find("Holder<REVERSED>"),
               "ordered array cells create distinct instances under a one-instance bound");

    const auto function = facio::compiler::compile(
        "struct Pair { int low; int high; }; "
        "const Pair FIRST = Pair { low: 2, high: 5 }; "
        "const Pair COPY = Pair { low: 2, high: 5 }; "
        "template<Pair P> consteval function int sum() { "
        "return P.low + P.high; } "
        "const int a = sum<FIRST>(); const int b = sum<COPY>();",
        limits);
    tt::expect(bool(function),
               "equal aggregate compile-time function arguments reuse one body");

    constexpr std::string_view mixed_source =
        "struct Pair { int low; int high; }; "
        "const Pair ACTUAL = Pair { low: 2, high: 5 }; "
        "template<Pair P> struct Holder { int raw; }; "
        "template<Pair P> consteval function int value() { return P.low; } "
        "Holder<ACTUAL> object; const int result = value<ACTUAL>();";
    const auto mixed = facio::compiler::compile(mixed_source, limits);
    tt::expect(!mixed && mixed.error().code ==
                   facio::compiler::CompileError::program_too_large &&
               mixed.error().origin.begin ==
                   mixed_source.find("value<ACTUAL>()"),
               "record and function instances consume the same configured bound");

    constexpr std::string_view reverse_source =
        "struct Pair { int low; int high; }; "
        "const Pair ACTUAL = Pair { low: 2, high: 5 }; "
        "template<Pair P> struct Holder { int raw; }; "
        "template<Pair P> consteval function int value() { return P.low; } "
        "const int result = value<ACTUAL>(); Holder<ACTUAL> object;";
    const auto reverse = facio::compiler::compile(reverse_source, limits);
    tt::expect(!reverse && reverse.error().code ==
                   facio::compiler::CompileError::program_too_large &&
               reverse.error().origin.begin ==
                   reverse_source.find("Holder<ACTUAL>"),
               "the shared limit also applies when a record follows a function instance");
}

void earlier_template_values_determine_later_formal_shapes() {
    constexpr std::string_view source =
        "const int VALUES[2] = [3, 5]; "
        "template<int N, int Items[N]> "
        "requires (Items[0] < Items[N - 1]) "
        "struct Holder { int count; }; "
        "Holder<2, VALUES> selected;";
    const auto accepted = facio::compiler::compile(source);
    tt::expect(bool(accepted),
               "a prior value formal determines a later array formal length");
    if (accepted) {
        const bool leaked_placeholder = std::ranges::any_of(
            accepted->typed.types, [](const auto& type) {
                return type.kind ==
                           facio::compiler::domain::typed_ir::TypeKind::array &&
                       type.length == 1 && type.element == 0;
            });
        tt::expect(!leaked_placeholder,
                   "the public Mid IR omits the definition-only provisional array type");
    }

    constexpr std::string_view mismatch_source =
        "const int VALUES[3] = [3, 5, 7]; "
        "template<int N, int Items[N]> "
        "struct Holder { int count; }; "
        "Holder<2, VALUES> selected;";
    const auto mismatch = facio::compiler::compile(mismatch_source);
    tt::expect(!mismatch && mismatch.error().code ==
                   facio::compiler::CompileError::type_mismatch &&
               mismatch.error().origin.begin ==
                   mismatch_source.find("Holder<2, VALUES>"),
               "concrete array length is checked after the prior formal is bound");

    constexpr std::string_view dependent_type_source =
        "template<int N> struct Fixed { int raw; }; "
        "const Fixed<2> ACTUAL = Fixed<2> { raw: 7 }; "
        "template<int N, Fixed<N> Value> "
        "struct Holder { int copy; }; "
        "Holder<2, ACTUAL> selected;";
    const auto dependent_type = facio::compiler::compile(
        dependent_type_source);
    tt::expect(bool(dependent_type),
               "a prior value formal determines a later record formal type");
    facio::compiler::CompileOptions two_instances;
    two_instances.max_template_instances = 2;
    const auto bounded_type = facio::compiler::compile(
        dependent_type_source, two_instances);
    tt::expect(bool(bounded_type),
               "definition-time type checking does not allocate a phantom record instance");
    if (bounded_type) {
        std::size_t fixed_types = 0;
        for (const auto& type : bounded_type->typed.types)
            if (type.name.starts_with("Fixed$T$")) ++fixed_types;
        tt::expect(fixed_types == 1,
                   "the public Mid IR contains only the requested Fixed<2> type");
    }

    const auto constrained_type = facio::compiler::compile(
        "template<int N> requires (N > 0) "
        "struct Fixed { int raw; }; "
        "const Fixed<2> ACTUAL = Fixed<2> { raw: 7 }; "
        "template<int N, Fixed<N> Value> "
        "struct Holder { int copy; }; "
        "Holder<2, ACTUAL> selected;");
    tt::expect(bool(constrained_type),
               "an inner constrained type is selected only after the outer formal is concrete");

    constexpr std::string_view wrong_record_type =
        "template<int N> struct Fixed { int raw; }; "
        "const Fixed<3> ACTUAL = Fixed<3> { raw: 7 }; "
        "template<int N, Fixed<N> Value> "
        "struct Holder { int copy; }; "
        "Holder<2, ACTUAL> selected;";
    const auto wrong_record = facio::compiler::compile(
        wrong_record_type);
    tt::expect(!wrong_record && wrong_record.error().code ==
                   facio::compiler::CompileError::type_mismatch &&
               wrong_record.error().origin.begin ==
                   wrong_record_type.find("Holder<2, ACTUAL>"),
               "a dependent nominal type checks the concrete earlier value");

    const auto computed_extent = facio::compiler::compile(
        "const int VALUES[3] = [1, 2, 3]; "
        "template<int N, int Items[N + 1]> "
        "struct Holder { int count; }; "
        "Holder<2, VALUES> selected;");
    tt::expect(bool(computed_extent),
               "a later formal extent uses the Mid evaluator on the prior value expression");
}

void candidate_specific_fields_wait_for_concrete_layout() {
    const auto selected = facio::compiler::compile(
        "template<int N> requires (N > 0) "
        "struct Fixed { int positive; }; "
        "template<int N> requires (N < 0) "
        "struct Fixed { bool negative; }; "
        "const Fixed<2> ACTUAL = Fixed<2> { positive: 7 }; "
        "template<int N, Fixed<N> Value> "
        "requires (Value.positive > 0) "
        "struct Holder { int raw; }; "
        "Holder<2, ACTUAL> selected;");
    tt::expect(bool(selected),
               "a selected inner layout supplies its candidate-specific field");

    constexpr std::string_view wrong_field_source =
        "template<int N> requires (N > 0) "
        "struct Fixed { int positive; }; "
        "template<int N> requires (N < 0) "
        "struct Fixed { bool negative; }; "
        "const Fixed<-2> ACTUAL = Fixed<-2> { negative: true }; "
        "template<int N, Fixed<N> Value> "
        "requires (Value.positive > 0) "
        "struct Holder { int raw; }; "
        "Holder<-2, ACTUAL> selected;";
    const auto wrong_field = facio::compiler::compile(wrong_field_source);
    tt::expect(!wrong_field && wrong_field.error().code ==
                   facio::compiler::CompileError::invalid_field &&
               wrong_field.error().origin.begin ==
                   wrong_field_source.find("Value.positive"),
               "field lookup rejects the selected inner layout that lacks the field");

    const auto runtime_name = facio::compiler::compile(
        "input int live; "
        "template<int N> struct Fixed { int raw; }; "
        "template<int N, Fixed<N> Value> "
        "requires (Value.raw > 0 && live > 0) "
        "struct Holder { int raw; };");
    tt::expect(!runtime_name && runtime_name.error().code ==
                   facio::compiler::CompileError::invalid_constant,
               "dependent field lookup cannot launder an independent runtime input");

    const auto independent_error = facio::compiler::compile(
        "template<int N> struct Fixed { int positive; }; "
        "template<int N, Fixed<N> Value> "
        "requires (Value.positive > 0 && (true + 1) > 0) "
        "struct Holder { int raw; };");
    tt::expect(!independent_error && independent_error.error().code ==
                   facio::compiler::CompileError::type_mismatch,
               "an unused candidate still rejects an independent expression type error");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"template source categories"> :
    jh::test::tiny_test::test_definition<"template source categories",
        &tests::literal_const_and_runtime_sources> {};
template<> struct jh::test::tiny_test::test<"template source aggregates"> :
    jh::test::tiny_test::test_definition<"template source aggregates",
        &tests::pure_aggregates_and_consteval_calls> {};
template<> struct jh::test::tiny_test::test<"template concrete source"> :
    jh::test::tiny_test::test_definition<"template concrete source",
        &tests::concrete_template_uses_check_declared_sources> {};
template<> struct jh::test::tiny_test::test<"template callable source"> :
    jh::test::tiny_test::test_definition<"template callable source",
        &tests::callable_and_constructor_uses_check_sources> {};
template<> struct jh::test::tiny_test::test<"template record identity"> :
    jh::test::tiny_test::test_definition<"template record identity",
        &tests::concrete_record_identity_is_canonical> {};
template<> struct jh::test::tiny_test::test<"template unused constraints"> :
    jh::test::tiny_test::test_definition<"template unused constraints",
        &tests::unused_constraints_are_statically_bound> {};
template<> struct jh::test::tiny_test::test<"template bound predicate duplicates"> :
    jh::test::tiny_test::test_definition<"template bound predicate duplicates",
        &tests::duplicate_bound_predicates_are_redefinitions> {};
template<> struct jh::test::tiny_test::test<"global template family uniqueness"> :
    jh::test::tiny_test::test_definition<"global template family uniqueness",
        &tests::global_names_and_template_signatures_are_unique> {};
template<> struct jh::test::tiny_test::test<"unused template definitions"> :
    jh::test::tiny_test::test_definition<"unused template definitions",
        &tests::unused_template_definitions_report_independent_errors> {};
template<> struct jh::test::tiny_test::test<"nested candidate failure origin"> :
    jh::test::tiny_test::test_definition<"nested candidate failure origin",
        &tests::nested_candidate_failure_belongs_to_inner_use> {};
template<> struct jh::test::tiny_test::test<"forward template declaration"> :
    jh::test::tiny_test::test_definition<"forward template declaration",
        &tests::later_template_declaration_is_visible_to_earlier_type_use> {};
template<> struct jh::test::tiny_test::test<"consteval function candidates"> :
    jh::test::tiny_test::test_definition<"consteval function candidates",
        &tests::consteval_function_candidates_are_selected> {};
template<> struct jh::test::tiny_test::test<"template instance limits"> :
    jh::test::tiny_test::test_definition<"template instance limits",
        &tests::template_instance_limits_are_source_located> {};
template<> struct jh::test::tiny_test::test<"consteval template prerequisites"> :
    jh::test::tiny_test::test_definition<"consteval template prerequisites",
        &tests::consteval_control_flow_can_supply_template_prerequisites> {};
template<> struct jh::test::tiny_test::test<"aggregate template values"> :
    jh::test::tiny_test::test_definition<"aggregate template values",
        &tests::aggregate_template_values_reach_predicates_and_bodies> {};
template<> struct jh::test::tiny_test::test<"aggregate template identities"> :
    jh::test::tiny_test::test_definition<"aggregate template identities",
        &tests::aggregate_template_keys_include_type_and_ordered_cells> {};
template<> struct jh::test::tiny_test::test<"dependent formal shapes"> :
    jh::test::tiny_test::test_definition<"dependent formal shapes",
        &tests::earlier_template_values_determine_later_formal_shapes> {};
template<> struct jh::test::tiny_test::test<"dependent candidate fields"> :
    jh::test::tiny_test::test_definition<"dependent candidate fields",
        &tests::candidate_specific_fields_wait_for_concrete_layout> {};
template<> struct jh::test::tiny_test::session<"template source unit"> :
    jh::test::tiny_test::session_definition<"template source unit",
        jh::test::tiny_test::test<"template source categories">,
        jh::test::tiny_test::test<"template source aggregates">,
        jh::test::tiny_test::test<"template concrete source">,
        jh::test::tiny_test::test<"template callable source">,
        jh::test::tiny_test::test<"template record identity">,
        jh::test::tiny_test::test<"template unused constraints">,
        jh::test::tiny_test::test<"template bound predicate duplicates">,
        jh::test::tiny_test::test<"global template family uniqueness">,
        jh::test::tiny_test::test<"unused template definitions">,
        jh::test::tiny_test::test<"nested candidate failure origin">,
        jh::test::tiny_test::test<"forward template declaration">,
        jh::test::tiny_test::test<"consteval function candidates">,
        jh::test::tiny_test::test<"template instance limits">,
        jh::test::tiny_test::test<"consteval template prerequisites">,
        jh::test::tiny_test::test<"aggregate template values">,
        jh::test::tiny_test::test<"aggregate template identities">,
        jh::test::tiny_test::test<"dependent formal shapes">,
        jh::test::tiny_test::test<"dependent candidate fields">> {};
namespace tests { [[maybe_unused]] const tt::session<"template source unit"> registered{}; }
