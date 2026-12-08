#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include "adapters/flex_bison/flex_scanner.hpp"
#include "adapters/flex_bison/bison_parser.hpp"
#include "implementations/semantic_ast/builder.hpp"
#include "implementations/ir_generation/generator.hpp"
#include "implementations/template_resolution/prerequisite_evaluator.hpp"
#include "implementations/template_resolution/candidate_resolver.hpp"
#include <facio/compiler/compiler.hpp>

#include <algorithm>
#include <string_view>
#include <utility>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace impl = facio::compiler::implementations;
namespace m = facio::compiler::domain::mid_ir;
namespace s = facio::compiler::domain::semantic_ast;

impl::PrerequisiteEvaluator::Result predicate(std::string_view source, std::int32_t argument,
                                              impl::MidConstevalLimits limits = {}) {
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    if (!tokens) return facio::compiler::CompileFailure{tokens.error(), {}, {}};
    auto syntax = facio::compiler::adapters::BisonParser::parse(*tokens);
    if (!syntax) return syntax.error();
    auto semantic = impl::SemanticAstBuilder::build(std::move(*syntax));
    if (!semantic) return semantic.error();
    if (semantic->syntax.templates.size() != 1 ||
        !semantic->syntax.templates[0].constraint)
        return facio::compiler::CompileFailure{
            facio::compiler::CompileError::invalid_semantic_ast, {}, {}};
    for (std::size_t i = 0; i < semantic->symbols.size(); ++i)
        if (semantic->symbols[i].name == "N" && semantic->symbols[i].compile_time_only)
            return impl::PrerequisiteEvaluator::evaluate(*semantic,
                *semantic->syntax.templates[0].constraint,
                {{static_cast<s::SymbolId>(i), m::ConstantValue{0, argument}}}, limits);
    return facio::compiler::CompileFailure{
        facio::compiler::CompileError::invalid_semantic_ast, {}, {}};
}

void scalar_requires_uses_fac_io_mid_semantics() {
    const auto true_value = predicate(
        "template<int N> requires (N == 0 || 16 / N > 0) "
        "struct Guarded { int value; };", 0);
    tt::expect(true_value && true_value->type == 1 && true_value->scalar == 1,
               "short-circuit true avoids evaluating the divided branch");
    const auto false_value = predicate(
        "template<int N> requires (N < 0) struct Guarded { int value; };", 2);
    tt::expect(false_value && false_value->type == 1 && false_value->scalar == 0,
               "a false predicate remains a bool value rather than an error");
    const auto wrapped = predicate(
        "template<int N> requires ((N + 2147483647) < 0) "
        "struct Guarded { int value; };", 1);
    tt::expect(wrapped && wrapped->scalar == 1,
               "prerequisite arithmetic follows MidExecutor Int32 wraparound");
}

void executed_prerequisite_fault_keeps_its_source() {
    constexpr std::string_view source =
        "template<int N> requires (N != 0 || 16 / N > 0) "
        "struct Guarded { int value; };";
    const auto trapped = predicate(source, 0);
    tt::expect(!trapped &&
               trapped.error().code == facio::compiler::CompileError::consteval_division_by_zero &&
               trapped.error().origin.begin == source.find("16 / N"),
               "an executed predicate division reports the original source expression");
}

void prerequisite_resource_limit_is_a_typed_error() {
    constexpr std::string_view source =
        "template<int N> requires (N > 0) struct Guarded { int value; };";
    impl::MidConstevalLimits limits{};
    limits.aggregate_cells = 0;
    const auto exhausted = predicate(source, 1, limits);
    tt::expect(!exhausted &&
               exhausted.error().code ==
                   facio::compiler::CompileError::consteval_aggregate_limit_exhausted &&
               exhausted.error().origin.end > exhausted.error().origin.begin,
               "the private Mid evaluator reports a configured resource limit with source origin");
}

void aggregate_formals_use_the_same_mid_value_rules() {
    const auto evaluate = [](std::string_view source, std::string_view formal,
                             m::ConstantValue bound) -> impl::PrerequisiteEvaluator::Result {
        auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
        if (!tokens) return facio::compiler::CompileFailure{tokens.error(), {}, {}};
        auto syntax = facio::compiler::adapters::BisonParser::parse(*tokens);
        if (!syntax) return syntax.error();
        auto semantic = impl::SemanticAstBuilder::build(std::move(*syntax));
        if (!semantic) return semantic.error();
        for (std::size_t i = 0; i < semantic->symbols.size(); ++i)
            if (semantic->symbols[i].name == formal &&
                semantic->symbols[i].compile_time_only) {
                bound.type = semantic->symbols[i].type;
                return impl::PrerequisiteEvaluator::evaluate(*semantic,
                    *semantic->syntax.templates[0].constraint,
                    {{static_cast<s::SymbolId>(i), std::move(bound)}});
            }
        return facio::compiler::CompileFailure{
            facio::compiler::CompileError::invalid_semantic_ast, {}, {}};
    };
    m::ConstantValue pair{};
    pair.fields = {{"low", m::ConstantValue{0, 3}},
                   {"high", m::ConstantValue{0, 4}}};
    const auto record = evaluate(
        "struct Pair { int low; int high; }; "
        "template<Pair P> requires (P.low < P.high) struct Choice { int raw; };",
        "P", std::move(pair));
    tt::expect(record && record->type == 1 && record->scalar == 1,
               "record field projection is evaluated by the ordinary MidExecutor value path");

    m::ConstantValue array{};
    array.elements = {m::ConstantValue{0, 1}, m::ConstantValue{0, 2}};
    const auto indexed = evaluate(
        "template<int Values[2]> requires (Values[0] < Values[1]) "
        "struct Choice { int raw; };",
        "Values", std::move(array));
    tt::expect(indexed && indexed->type == 1 && indexed->scalar == 1,
               "fixed-array indexing is evaluated by the ordinary MidExecutor value path");
}

void predicate_calls_use_the_existing_mid_function_executor() {
    const auto value = predicate(
        "consteval function bool positive(int x) { return x > 0; } "
        "template<int N> requires (positive(N)) struct Choice { int raw; };", 4);
    tt::expect(value && value->type == 1 && value->scalar == 1,
               "a prerequisite call executes the existing Mid IR function body");
    const auto with_locals = predicate(
        "consteval function bool positive(int x) { "
        "int adjusted = x + 1; return adjusted > 0; } "
        "template<int N> requires (positive(N)) struct Choice { int raw; };", 4);
    tt::expect(with_locals && with_locals->type == 1 && with_locals->scalar == 1,
               "a prerequisite function executes ordered local initialization");
    const auto with_assignment = predicate(
        "consteval function bool positive(int x) { "
        "int adjusted; adjusted = x + 1; return adjusted > 0; } "
        "template<int N> requires (positive(N)) struct Choice { int raw; };", 4);
    tt::expect(with_assignment && with_assignment->type == 1 &&
               with_assignment->scalar == 1,
               "a prerequisite function executes assignment before its return");
}

void prerequisite_functions_preserve_control_flow() {
    constexpr std::string_view source =
        "consteval function bool positive(int x) { "
        "int count = 0; "
        "while (count < x) { count += 1; } "
        "if (count > 0) { return true; } "
        "return false; } "
        "template<int N> requires (positive(N)) struct Choice { int raw; };";
    const auto matching = predicate(source, 3);
    tt::expect(matching && matching->type == 1 && matching->scalar == 1,
               "a prerequisite function executes a loop and then a selected branch");
    const auto rejected = predicate(source, 0);
    tt::expect(rejected && rejected->type == 1 && rejected->scalar == 0,
               "the same prerequisite function follows its alternate return path");

    const auto nested = predicate(
        "consteval function int sum(int limit) { "
        "int current = 0; int total = 0; "
        "while (current < limit) { current += 1; total += current; } "
        "return total; } "
        "consteval function bool large(int value) { return sum(value) > 5; } "
        "template<int N> requires (large(N)) struct Choice { int raw; };",
        3);
    tt::expect(nested && nested->type == 1 && nested->scalar == 1,
               "reachable compile-time functions include calls inside their control flow");

    const auto loop_control = predicate(
        "consteval function bool reaches_three(int limit) { "
        "int current = 0; "
        "while (current < limit) { "
        "current += 1; "
        "if (current == 1) { continue; } "
        "if (current == 3) { break; } "
        "} "
        "return current == 3; } "
        "template<int N> requires (reaches_three(N)) "
        "struct Choice { int raw; };",
        5);
    tt::expect(loop_control && loop_control->type == 1 &&
               loop_control->scalar == 1,
               "nested branches, continue and break retain ordinary Mid control flow");

    constexpr std::string_view fault_source =
        "consteval function bool fault(int limit) { "
        "int current = 0; "
        "while (current < limit) { current += 1; } "
        "return 1 / (limit - current) > 0; } "
        "template<int N> requires (fault(N)) struct Choice { int raw; };";
    const auto fault = predicate(fault_source, 2);
    tt::expect(!fault && fault.error().code ==
                   facio::compiler::CompileError::consteval_division_by_zero &&
               fault.error().origin.begin == fault_source.find("1 / (limit - current)"),
               "a trapped function body preserves its original expression location");

    impl::MidConstevalLimits bounded{};
    bounded.fuel = 3;
    const auto exhausted = predicate(source, 3, bounded);
    tt::expect(!exhausted && exhausted.error().code ==
                   facio::compiler::CompileError::consteval_fuel_exhausted &&
               exhausted.error().origin.end > exhausted.error().origin.begin,
               "a loop in a prerequisite body observes the ordinary MidExecutor fuel limit");
}

impl::CandidateResolver::Result select_record(std::string_view source,
                                              std::int32_t argument) {
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    if (!tokens) return facio::compiler::CompileFailure{tokens.error(), {}, {}};
    auto syntax = facio::compiler::adapters::BisonParser::parse(*tokens);
    if (!syntax) return syntax.error();
    auto graph = impl::DependentGraphCollector::collect(*syntax);
    if (!graph) return graph.error();
    auto semantic = impl::SemanticAstBuilder::build(std::move(*syntax));
    if (!semantic) return semantic.error();
    impl::DependentGraph::Use use{impl::DependentGraph::UseKind::type,
        "Choice", {facio::compiler::domain::ast::ExprId{0}}, {}, {}, std::nullopt};
    for (std::uint32_t index = 0; index < graph->candidates.size(); ++index)
        use.candidates.push_back(index);
    graph->uses.push_back(std::move(use));
    return impl::CandidateResolver::select(*semantic, *graph, 0,
        {m::ConstantValue{0, argument}});
}

void candidate_selection_obeys_unique_match_and_order() {
    constexpr std::string_view source =
        "template<int N> requires (N > 0) struct Choice { int positive; }; "
        "template<int N> requires (N < 0) struct Choice { int negative; };";
    const auto positive = select_record(source, 3);
    tt::expect(positive && *positive == 0,
               "positive argument selects the positive candidate");
    const auto negative = select_record(source, -3);
    tt::expect(negative && *negative == 1,
               "negative argument selects the negative candidate");
    const auto zero = select_record(source, 0);
    tt::expect(!zero && zero.error().code == facio::compiler::CompileError::template_no_match,
               "zero matching candidates report template_no_match");
    const auto ambiguous = select_record(
        "template<int N> requires (N >= 0) struct Choice { int first; }; "
        "template<int N> requires (N <= 0) struct Choice { int second; };", 0);
    tt::expect(!ambiguous &&
               ambiguous.error().code == facio::compiler::CompileError::template_ambiguity &&
               ambiguous.error().related_origins.size() == 2 &&
               ambiguous.error().related_origins[0].begin <
                   ambiguous.error().related_origins[1].begin,
               "ambiguity reports every satisfied candidate head in source order");
    const auto reordered = select_record(
        "template<int N> requires (N < 0) struct Choice { int negative; }; "
        "template<int N> requires (N > 0) struct Choice { int positive; };", 3);
    tt::expect(reordered && *reordered == 1,
               "candidate order does not change the selected definition");
}

void constrained_record_reaches_public_mid_ir() {
    const auto compiled = facio::compiler::compile(
        "template<int N> requires (N > 0) struct Choice { int positive; }; "
        "template<int N> requires (N < 0) struct Choice { bool negative; }; "
        "Choice<4> value; int result; result = value.positive;");
    tt::expect(compiled && compiled->typed.types.size() >= 3,
               "a real constrained record source reaches concrete public Mid IR");
    if (compiled) {
        const bool has_formal = std::ranges::any_of(compiled->typed.symbols,
            [](const auto& symbol) {
                return symbol.compile_time_only && symbol.name == "N";
            });
        tt::expect(!has_formal,
                   "public Mid IR has no source template formal symbol");
    }
    const auto wrong_field = facio::compiler::compile(
        "template<int N> requires (N > 0) struct Choice { int positive; }; "
        "template<int N> requires (N < 0) struct Choice { bool negative; }; "
        "Choice<4> value; int result; result = value.negative;");
    tt::expect(!wrong_field &&
               wrong_field.error().code == facio::compiler::CompileError::invalid_field,
               "field lookup uses only the selected candidate layout");
    const auto missing = facio::compiler::compile(
        "template<int N> requires (N > 0) struct Choice { int positive; }; "
        "Choice<0> value;");
    tt::expect(!missing &&
               missing.error().code == facio::compiler::CompileError::template_no_match,
               "a real source reports zero matching candidates");
    const auto ambiguous = facio::compiler::compile(
        "template<int N> requires (N >= 0) struct Choice { int first; }; "
        "template<int N> requires (N <= 0) struct Choice { int second; }; "
        "Choice<0> value;");
    tt::expect(!ambiguous &&
               ambiguous.error().code == facio::compiler::CompileError::template_ambiguity &&
               ambiguous.error().related_origins.size() == 2,
               "a real source reports both satisfied candidate definitions");
    const auto procedure_ambiguity = facio::compiler::compile(
        "template<int N> requires (N >= 0) procedure choose(int x, into int dst) { dst = x; } "
        "template<int N> requires (N == 3) procedure choose(int x, into int dst) { dst = 3; } "
        "int out; choose<3>(17, out);");
    tt::expect(!procedure_ambiguity &&
               procedure_ambiguity.error().code ==
                   facio::compiler::CompileError::template_ambiguity &&
               procedure_ambiguity.error().related_origins.size() == 2,
               "procedure templates use the same unique-candidate diagnostic rule");
    facio::compiler::CompileOptions limits{};
    limits.max_consteval_aggregate_cells = 0;
    const auto exhausted = facio::compiler::compile(
        "template<int N> requires (N > 0) struct Choice { int value; }; "
        "Choice<4> selected;", limits);
    tt::expect(!exhausted && exhausted.error().code ==
               facio::compiler::CompileError::consteval_aggregate_limit_exhausted,
               "real template selection obeys the caller's compile-time resource limit");

    facio::compiler::CompileOptions actual_limits{};
    actual_limits.max_consteval_aggregate_cells = 0;
    constexpr std::string_view actual_source =
        "template<int N> struct Fixed { int raw; }; Fixed<1 + 2> value;";
    const auto actual_exhausted = facio::compiler::compile(actual_source, actual_limits);
    tt::expect(!actual_exhausted &&
               actual_exhausted.error().code ==
                   facio::compiler::CompileError::consteval_aggregate_limit_exhausted &&
               actual_exhausted.error().origin.begin == actual_source.find("1 + 2"),
               "a concrete template actual is evaluated by MidExecutor under the caller's aggregate limit");

    const auto called_actual = facio::compiler::compile(
        "template<int N> struct Fixed { int raw; }; "
        "consteval function int identity(int value) { return value; } "
        "Fixed<identity(3)> selected;");
    tt::expect(bool(called_actual),
               "a compile-time function supplies a real concrete template argument");
    const auto forward_call = facio::compiler::compile(
        "template<int N> struct Fixed { int raw; }; "
        "Fixed<plus_one(2)> selected; "
        "consteval function int plus_one(int value) { "
        "int result; result = value + 1; return result; }");
    tt::expect(bool(forward_call),
               "a later compile-time function body with a local assignment supplies an argument");
    const auto nested_call = facio::compiler::compile(
        "template<int N> struct Fixed { int raw; }; "
        "consteval function int increment(int value) { return value + 1; } "
        "consteval function int twice(int value) { "
        "return increment(increment(value)); } "
        "Fixed<twice(1)> selected;");
    tt::expect(bool(nested_call),
               "nested compile-time calls share the ordinary MidExecutor path");
    const auto later_constant = facio::compiler::compile(
        "template<int N> struct Fixed { int raw; }; "
        "Fixed<from_constant()> selected; "
        "consteval function int from_constant() { return Scale + 1; } "
        "const int Scale = 2;");
    tt::expect(bool(later_constant),
               "an on-demand compile-time function can resolve a later global const");
}

void private_value_graph_contains_only_the_requested_expression() {
    constexpr std::string_view source =
        "const int UNUSED = 1 + 2; "
        "template<int N> requires (N > 0) struct Guarded { int value; };";
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    if (!tokens) { tt::expect(false, "private value source scans"); return; }
    auto syntax = facio::compiler::adapters::BisonParser::parse(*tokens);
    if (!syntax) { tt::expect(false, "private value source parses"); return; }
    auto semantic = impl::SemanticAstBuilder::build(std::move(*syntax));
    if (!semantic) { tt::expect(false, "private value source binds"); return; }
    auto values = impl::HighIrGenerator::generate_prerequisite_values(
        *semantic, *semantic->syntax.templates[0].constraint);
    tt::expect(values && values->program.values.size() < semantic->syntax.expressions.size() &&
               values->program.procedures.empty() && values->program.blocks.empty() &&
               values->program.entry.empty() && values->program.symbols.size() == 1,
               "private prerequisite graph contains only reachable values and their bound symbol");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"private Mid predicate values"> :
    jh::test::tiny_test::test_definition<"private Mid predicate values",
        &tests::scalar_requires_uses_fac_io_mid_semantics> {};
template<> struct jh::test::tiny_test::test<"private Mid predicate fault"> :
    jh::test::tiny_test::test_definition<"private Mid predicate fault",
        &tests::executed_prerequisite_fault_keeps_its_source> {};
template<> struct jh::test::tiny_test::test<"private Mid value graph scope"> :
    jh::test::tiny_test::test_definition<"private Mid value graph scope",
        &tests::private_value_graph_contains_only_the_requested_expression> {};
template<> struct jh::test::tiny_test::test<"private Mid resource limit"> :
    jh::test::tiny_test::test_definition<"private Mid resource limit",
        &tests::prerequisite_resource_limit_is_a_typed_error> {};
template<> struct jh::test::tiny_test::test<"private Mid aggregate formals"> :
    jh::test::tiny_test::test_definition<"private Mid aggregate formals",
        &tests::aggregate_formals_use_the_same_mid_value_rules> {};
template<> struct jh::test::tiny_test::test<"private Mid function predicate"> :
    jh::test::tiny_test::test_definition<"private Mid function predicate",
        &tests::predicate_calls_use_the_existing_mid_function_executor> {};
template<> struct jh::test::tiny_test::test<"private Mid function control flow"> :
    jh::test::tiny_test::test_definition<"private Mid function control flow",
        &tests::prerequisite_functions_preserve_control_flow> {};
template<> struct jh::test::tiny_test::test<"dependent candidate selection"> :
    jh::test::tiny_test::test_definition<"dependent candidate selection",
        &tests::candidate_selection_obeys_unique_match_and_order> {};
template<> struct jh::test::tiny_test::test<"constrained record pipeline"> :
    jh::test::tiny_test::test_definition<"constrained record pipeline",
        &tests::constrained_record_reaches_public_mid_ir> {};
template<> struct jh::test::tiny_test::session<"private Mid prerequisite evaluation"> :
    jh::test::tiny_test::session_definition<"private Mid prerequisite evaluation",
        jh::test::tiny_test::test<"private Mid predicate values">,
        jh::test::tiny_test::test<"private Mid predicate fault">,
        jh::test::tiny_test::test<"private Mid value graph scope">,
        jh::test::tiny_test::test<"private Mid resource limit">,
        jh::test::tiny_test::test<"private Mid aggregate formals">,
        jh::test::tiny_test::test<"private Mid function predicate">,
        jh::test::tiny_test::test<"private Mid function control flow">,
        jh::test::tiny_test::test<"dependent candidate selection">,
        jh::test::tiny_test::test<"constrained record pipeline">> {};
namespace tests { [[maybe_unused]] const tt::session<"private Mid prerequisite evaluation"> registered{}; }
