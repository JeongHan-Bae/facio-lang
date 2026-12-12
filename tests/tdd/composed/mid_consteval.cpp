#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>
#include "adapters/flex_bison/flex_scanner.hpp"
#include "adapters/flex_bison/bison_parser.hpp"
#include "implementations/semantic_ast/builder.hpp"
#include "implementations/ir_generation/generator.hpp"
#include "implementations/lowering/mid_lowering.hpp"
#include "implementations/lowering/mid_verifier.hpp"
#include "implementations/lowering/mid_executor.hpp"
#include "implementations/lowering/mid_consteval_pass.hpp"
#include "backends/subleq/lowering/op_lowering.hpp"

#include <limits>
#include <optional>
#include <ranges>
#include <string_view>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace impl = facio::compiler::implementations;
namespace backend = facio::compiler::backends::subleq_target;
namespace m = facio::compiler::domain::mid_ir;

std::optional<m::Program> middle(std::string_view source) {
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    if (!tokens) return std::nullopt;
    auto parsed = facio::compiler::adapters::BisonParser{}.parse(*tokens);
    if (!parsed) return std::nullopt;
    auto semantic = impl::SemanticAstBuilder::build(std::move(*parsed));
    if (!semantic) return std::nullopt;
    auto high = impl::HighIrGenerator::generate(*semantic);
    if (!high) return std::nullopt;
    auto mid = impl::MidLowering::lower(std::move(*high));
    if (!mid || !impl::MidVerifier::verify(*mid)) return std::nullopt;
    return std::move(*mid);
}

void array_loop_return() {
    auto program = middle(
        "consteval function int[4] fill(int n) { "
        "  int table[4]; int i = 0; "
        "  while (i < n) { table[i] = i * i; i += 1; } "
        "  return table; } ");
    tt::expect(program && program->consteval_entry.size() == 1,
               "source reaches verified common Mid IR");
    if (!program) return;
    auto result = impl::MidExecutor::evaluate_consteval(*program, 0, {{0, 4}});
    tt::expect(result && result->elements.size() == 4 &&
               result->elements[0].scalar == 0 && result->elements[1].scalar == 1 &&
               result->elements[2].scalar == 4 && result->elements[3].scalar == 9,
               "common Mid executor runs loop, indexed writes and aggregate return");
}

void language_error() {
    auto program = middle("consteval function int bad() { return 1 / 0; }");
    tt::expect(bool(program), "trapping function reaches verified Mid IR");
    if (!program) return;
    auto result = impl::MidExecutor::evaluate_consteval(*program, 0, {});
    tt::expect(!result && result.error().reason == impl::MidExecutionError::division_by_zero &&
               result.error().origin.end > result.error().origin.begin,
               "Mid execution reports compile-time division by zero with SourceOrigin");
}

void calls_and_determinism() {
    constexpr std::string_view source =
        "consteval function int square(int n) { return n * n; } "
        "consteval function int plus_one(int n) { return square(n) + 1; }";
    auto program = middle(source);
    tt::expect(program && program->consteval_entry.size() == 2,
               "nonrecursive compile-time call graph reaches Mid IR");
    if (!program) return;
    auto first = impl::MidExecutor::evaluate_consteval(*program, 1, {{0, 7}});
    auto second = impl::MidExecutor::evaluate_consteval(*program, 1, {{0, 7}});
    tt::expect(first && second && first->scalar == 50 && second->scalar == first->scalar,
               "nonrecursive calls use shared Mid value semantics and repeat deterministically");
    auto depth = impl::MidExecutor::evaluate_consteval(*program, 1, {{0, 7}},
        impl::MidConstevalLimits{1000, 1000, 1000, 1});
    tt::expect(!depth && depth.error().reason == impl::MidExecutionError::call_depth_exhausted &&
               depth.error().origin.begin == source.find("square(n)") &&
               depth.error().origin.end > depth.error().origin.begin,
               "nested call reports depth exhaustion at the exact call expression");
}

void record_and_branch() {
    auto program = middle(
        "struct Pair { int x; int y; }; "
        "consteval function Pair make(int n) { "
        "  Pair p = Pair { x: n, y: n + 1 }; "
        "  if (n > 3) { p.y = 0; } "
        "  return p; }");
    tt::expect(bool(program), "record and branch source reaches Mid IR");
    if (!program) return;
    auto result = impl::MidExecutor::evaluate_consteval(*program, 0, {{0, 4}});
    tt::expect(result && result->fields.size() == 2 &&
               result->fields[0].second.scalar == 4 && result->fields[1].second.scalar == 0,
               "Mid executor reuses runtime record, field assignment and branch semantics");
}

void finite_resources_and_bounds() {
    auto bounds = middle(
        "consteval function int bad() { int table[2]; table[2] = 1; return 0; }");
    tt::expect(bool(bounds), "array bounds fixture reaches Mid IR");
    if (bounds) {
        auto result = impl::MidExecutor::evaluate_consteval(*bounds, 0, {});
        tt::expect(!result && result.error().reason == impl::MidExecutionError::array_bounds &&
                   result.error().origin.end > result.error().origin.begin,
                   "compile-time indexed write reports bounds error with SourceOrigin");
    }
    auto loop = middle("consteval function int forever() { int n; while (true) { n += 1; } return n; }");
    tt::expect(bool(loop), "unbounded loop fixture reaches Mid IR");
    if (loop) {
        auto result = impl::MidExecutor::evaluate_consteval(*loop, 0, {},
            impl::MidConstevalLimits{10, 1000, 1000, 4});
        tt::expect(!result && result.error().reason == impl::MidExecutionError::fuel_exhausted,
                   "infinite compile-time loop stops at finite instruction fuel");
    }
    constexpr std::string_view large_source =
        "consteval function int large() { int data[100]; return 0; }";
    auto large = middle(large_source);
    tt::expect(bool(large), "large aggregate fixture reaches Mid IR");
    if (large) {
        auto result = impl::MidExecutor::evaluate_consteval(*large, 0, {},
            impl::MidConstevalLimits{100, 8, 1000, 4});
        tt::expect(!result && result.error().reason == impl::MidExecutionError::memory_exhausted,
                   "compile-time local aggregate observes temporary Cell limit");
        tt::expect(!result && result.error().origin.begin == large_source.find("int data"),
                   "temporary Cell limit identifies the offending local declaration");
        auto aggregate = impl::MidExecutor::evaluate_consteval(*large, 0, {},
            impl::MidConstevalLimits{100, 1000, 5, 4});
        tt::expect(!aggregate &&
                   aggregate.error().reason == impl::MidExecutionError::aggregate_limit_exhausted &&
                   aggregate.error().origin.begin == large_source.find("int data") &&
                   aggregate.error().origin.end > aggregate.error().origin.begin,
                   "aggregate size has a distinct limit and the local declaration origin");
    }
    auto direct = middle("consteval function int[16] direct() { return [7; 16]; }");
    tt::expect(bool(direct), "direct aggregate result reaches verified Mid IR");
    if (direct) {
        auto too_large = impl::MidExecutor::evaluate_consteval(*direct, 0, {},
            impl::MidConstevalLimits{100, 100, 8, 4});
        tt::expect(!too_large &&
                   too_large.error().reason == impl::MidExecutionError::aggregate_limit_exhausted &&
                   too_large.error().origin.begin == direct->typed.consteval_functions[0].source.begin &&
                   too_large.error().origin.end > too_large.error().origin.begin,
                   "unnamed aggregate has a separate size limit and function SourceOrigin");
        auto result = impl::MidExecutor::evaluate_consteval(*direct, 0, {},
            impl::MidConstevalLimits{100, 8, 1000, 4});
        tt::expect(!result && result.error().reason == impl::MidExecutionError::memory_exhausted &&
                   result.error().origin.end > result.error().origin.begin,
                   "unnamed aggregate result consumes compile-time temporary Cells");
        bool aggregate_origin = false;
        if (!result) {
            for (const auto& value : direct->typed.values)
                if (std::holds_alternative<facio::compiler::domain::typed_ir::ConstructArrayRepeat>(
                        value.node) &&
                    result.error().origin.begin == value.source.begin &&
                    result.error().origin.end == value.source.end)
                    aggregate_origin = true;
        }
        tt::expect(aggregate_origin,
                   "temporary capacity error identifies the aggregate expression itself");
        auto still_short = impl::MidExecutor::evaluate_consteval(*direct, 0, {},
            impl::MidConstevalLimits{100, 17, 1000, 4});
        tt::expect(!still_short &&
                   still_short.error().reason == impl::MidExecutionError::memory_exhausted,
                   "array construction retains its scalar while evaluating the repeat count");
        auto sufficient = impl::MidExecutor::evaluate_consteval(*direct, 0, {},
            impl::MidConstevalLimits{100, 18, 1000, 4});
        tt::expect(sufficient && sufficient->elements.size() == 16 &&
                   sufficient->elements[15].scalar == 7,
                   "named storage plus active aggregate and scalar fit the exact Cell budget");
    }
    auto indexed = middle(
        "const int table[16] = [7; 16]; "
        "consteval function int first() { return table[0]; }");
    tt::expect(bool(indexed), "aggregate lookup reaches verified Mid IR");
    if (indexed) {
        auto short_budget = impl::MidExecutor::evaluate_consteval(*indexed, 0, {},
            impl::MidConstevalLimits{100, 33, 1000, 4});
        tt::expect(!short_budget &&
                   short_budget.error().reason == impl::MidExecutionError::memory_exhausted,
                   "indexed access retains aggregate base while evaluating the index");
        auto enough = impl::MidExecutor::evaluate_consteval(*indexed, 0, {},
            impl::MidConstevalLimits{100, 34, 1000, 4});
        tt::expect(enough && enough->scalar == 7,
                   "aggregate base and index fit at the next Cell boundary");
    }
    auto parallel = middle(
        "consteval function int pair() { "
        "  int left[16]; int right[16]; "
        "  (left, right) = ([7; 16], [8; 16]); "
        "  return right[0]; }");
    tt::expect(bool(parallel), "parallel aggregate assignment reaches verified Mid IR");
    if (parallel) {
        auto short_budget = impl::MidExecutor::evaluate_consteval(*parallel, 0, {},
            impl::MidConstevalLimits{100, 65, 1000, 4});
        tt::expect(!short_budget &&
                   short_budget.error().reason == impl::MidExecutionError::memory_exhausted,
                   "earlier parallel RHS remains charged while the next aggregate is evaluated");
        auto enough = impl::MidExecutor::evaluate_consteval(*parallel, 0, {},
            impl::MidConstevalLimits{100, 66, 1000, 4});
        tt::expect(enough && enough->scalar == 8,
                   "parallel aggregate assignment succeeds at the next Cell boundary");
    }
    auto nested = middle(
        "consteval function int first(int data[16]) { return data[0]; } "
        "consteval function int caller() { return first([7; 16]); }");
    tt::expect(bool(nested), "aggregate call argument reaches verified Mid IR");
    if (nested) {
        auto short_budget = impl::MidExecutor::evaluate_consteval(*nested, 1, {},
            impl::MidConstevalLimits{100, 50, 1000, 4});
        tt::expect(!short_budget &&
                   short_budget.error().reason == impl::MidExecutionError::memory_exhausted,
                   "caller-held aggregate argument remains charged during callee execution");
        auto enough = impl::MidExecutor::evaluate_consteval(*nested, 1, {},
            impl::MidConstevalLimits{100, 51, 1000, 4});
        tt::expect(enough && enough->scalar == 7,
                   "nested aggregate call succeeds at the next Cell boundary");
    }
    auto missing = middle("consteval function int missing() { }");
    tt::expect(bool(missing), "fallthrough fixture reaches Mid IR");
    if (missing) {
        auto result = impl::MidExecutor::evaluate_consteval(*missing, 0, {});
        tt::expect(!result && result.error().reason == impl::MidExecutionError::missing_return,
                   "compile-time function must return a typed value");
    }
    auto unrelated = middle(
        "int runtime_data[1000]; consteval function int one() { return 1; }");
    tt::expect(bool(unrelated), "large runtime-only storage reaches Mid IR");
    if (unrelated) {
        auto result = impl::MidExecutor::evaluate_consteval(*unrelated, 0, {},
            impl::MidConstevalLimits{100, 10, 1000, 4});
        tt::expect(result && result->scalar == 1,
                   "compile-time temporary limit excludes unrelated mutable runtime storage");
    }
}

void materialization_and_op_boundary() {
    auto program = middle(
        "consteval function int[3] make() { "
        "  int scratch[3]; scratch[0] = 7; scratch[1] = 8; return scratch; "
        "} const int result_table[3] = make(); "
        "output int answer; answer = result_table[1]; present();");
    tt::expect(bool(program), "source reaches verified Mid IR for materialization");
    if (!program) return;
    auto plan = impl::MidConstantAnalysis::analyze(*program);
    tt::expect(plan && plan->requests.size() == 1,
               "analysis identifies one mandatory compile-time call");
    if (!plan) return;
    auto executed = impl::MidConstevalPass::execute(*program, *plan);
    tt::expect(std::holds_alternative<bool>(executed) &&
               program->constants[plan->requests[0].symbol] &&
               program->constants[plan->requests[0].symbol]->elements.size() == 3,
               "aggregate result becomes a Mid IR Constant Value");
    if (!std::holds_alternative<bool>(executed)) return;
    auto simplified = impl::MidConstevalSimplifier::simplify(*program, *plan);
    tt::expect(simplified && program->consteval_code.empty() &&
               program->consteval_entry.empty() && program->typed.consteval_functions.empty(),
               "simplification removes executed function code before OpIR Lowering");
    if (!simplified) return;
    const bool residual_call = std::ranges::any_of(program->typed.values,
        [](const auto& value) {
            return std::holds_alternative<
                facio::compiler::domain::typed_ir::ConstevalCall>(value.node);
        });
    const bool residual_local = std::ranges::any_of(program->typed.symbols,
        [](const auto& symbol) {
            return symbol.name == "scratch" || symbol.compile_time_only;
        });
    tt::expect(!residual_call && !residual_local,
               "public Mid IR removes compiler-only calls and local symbols");
    auto operations = backend::OpLowering::lower(*program);
    tt::expect(bool(operations), "simplified Mid IR lowers to OpIR");
    if (!operations) return;
    bool leaked = false;
    for (const auto& symbol : operations->symbols) leaked |= symbol.name == "scratch";
    tt::expect(!leaked, "compile-time local objects do not enter OpIR symbols");
}

void runtime_reachable_consteval_calls_materialize() {
    auto program = middle(
        "consteval function int one() { return 1; } "
        "consteval function int add(int value) { return value + 6; } "
        "output int answer; answer = add(one()); present();");
    tt::expect(bool(program), "nested runtime-site compile-time calls reach Mid IR");
    if (!program) return;
    auto plan = impl::MidConstantAnalysis::analyze(*program);
    tt::expect(plan && plan->requests.empty(),
               "a direct runtime-site call is separate from global constant requests");
    if (!plan) return;
    auto executed = impl::MidConstevalPass::execute(*program, *plan);
    tt::expect(std::holds_alternative<bool>(executed),
               "the ordinary MidExecutor evaluates both nested calls");
    if (!std::holds_alternative<bool>(executed)) return;
    auto simplified = impl::MidConstevalSimplifier::simplify(*program, *plan);
    tt::expect(bool(simplified), "compile-time bodies are removed after materialization");
    if (!simplified) return;
    auto operations = backend::OpLowering::lower(*program);
    tt::expect(bool(operations),
               "the target backend receives concrete runtime reads only");
    bool materialized_seven = false;
    for (std::size_t symbol = 0; symbol < program->typed.symbols.size(); ++symbol)
        if (program->typed.symbols[symbol].name.starts_with("$consteval$") &&
            symbol < program->constants.size() && program->constants[symbol] &&
            program->constants[symbol]->scalar == 7)
            materialized_seven = true;
    tt::expect(materialized_seven,
               "the outer compile-time call materializes the value seven");

    auto skipped = middle(
        "consteval function int seven() { "
        "if (true) { return 7; } return 1 / 0; } "
        "output int answer; answer = seven(); present();");
    if (!skipped) {
        tt::expect(false, "a function with an unreachable trap reaches Mid IR");
    } else {
        auto skipped_plan = impl::MidConstantAnalysis::analyze(*skipped);
        if (!skipped_plan) {
            tt::expect(false, "the reachable call is classified");
        } else {
            auto outcome = impl::MidConstevalPass::execute(
                *skipped, *skipped_plan);
            tt::expect(std::holds_alternative<bool>(outcome),
                       "an unexecuted function branch does not trap during materialization");
        }
    }

    constexpr std::string_view runtime_source =
        "consteval function int identity(int value) { return value; } "
        "input int live; output int answer; "
        "answer = identity(live); present();";
    auto runtime = middle(runtime_source);
    if (!runtime) {
        tt::expect(false, "runtime-dependent compile-time call reaches Mid IR");
    } else {
        auto runtime_plan = impl::MidConstantAnalysis::analyze(*runtime);
        if (!runtime_plan) {
            tt::expect(false, "runtime-dependent call can be classified");
        } else {
            auto failed = impl::MidConstevalPass::execute(*runtime, *runtime_plan);
            const auto* error = std::get_if<impl::MidCompileFailure>(&failed);
            tt::expect(error && error->code ==
                           facio::compiler::CompileError::invalid_constant &&
                       error->origin.begin == runtime_source.find("identity(live)"),
                       "a runtime argument cannot become a compile-time value");
        }
    }
}

void safe_constant_optimization() {
    auto program = middle("consteval function int make() { return 2 * 3 + 4 - 1; }");
    tt::expect(bool(program), "constant-folding fixture reaches verified Mid IR");
    if (!program) return;
    auto result = impl::MidConstantOptimizer::optimize(*program);
    tt::expect(result && impl::MidVerifier::verify(*program),
               "optimization preserves verified compile-time code");
    if (!result) return;
    bool folded_nine = false;
    for (const auto& value : program->typed.values)
        if (const auto* literal = std::get_if<facio::compiler::domain::typed_ir::Integer>(&value.node);
            literal && literal->digits == "9") folded_nine = true;
    auto evaluated = impl::MidExecutor::evaluate_consteval(*program, 0, {});
    tt::expect(folded_nine && evaluated && evaluated->scalar == 9,
               "safe scalar arithmetic folds in Mid IR without changing its result");

    auto negative = middle("consteval function int negative() { return 2 - 5; }");
    if (negative && impl::MidConstantOptimizer::optimize(*negative)) {
        auto value = impl::MidExecutor::evaluate_consteval(*negative, 0, {});
        tt::expect(value && value->scalar == -3,
                   "folded negative scalar retains signed Int32 semantics");
    } else tt::expect(false, "negative constant reaches optimized Mid IR");

    auto wrapped = middle(
        "consteval function int wrapped() { return 2147483647 + 1; }");
    if (wrapped && impl::MidConstantOptimizer::optimize(*wrapped)) {
        auto value = impl::MidExecutor::evaluate_consteval(*wrapped, 0, {});
        tt::expect(value && value->scalar == std::numeric_limits<std::int32_t>::min(),
                   "folded overflow keeps modulo 2^32 signed Cell semantics");
    } else tt::expect(false, "wrapped constant reaches optimized Mid IR");

    auto trap = middle("consteval function int bad() { return 1 / 0; }");
    if (trap && impl::MidConstantOptimizer::optimize(*trap)) {
        auto value = impl::MidExecutor::evaluate_consteval(*trap, 0, {});
        tt::expect(!value && value.error().reason == impl::MidExecutionError::division_by_zero,
                   "optimization does not erase a predictable language trap");
    } else tt::expect(false, "trapping constant reaches optimized Mid IR");

    auto runtime = middle("output int answer; answer = 2 * 3; present();");
    if (runtime && impl::MidConstantOptimizer::optimize(*runtime)) {
        bool runtime_multiply = false;
        for (const auto& value : runtime->typed.values)
            if (const auto* binary = std::get_if<facio::compiler::domain::typed_ir::Binary>(&value.node);
                binary && binary->op == facio::compiler::domain::typed_ir::BinaryOp::multiply)
                runtime_multiply = true;
        tt::expect(runtime_multiply,
                   "compile-time optimization does not silently change runtime arithmetic path");
    } else tt::expect(false, "runtime fixture reaches Mid IR optimization");
}
}

template<> struct jh::test::tiny_test::test<"mid consteval array loop"> :
    jh::test::tiny_test::test_definition<"mid consteval array loop", &tests::array_loop_return> {};
template<> struct jh::test::tiny_test::test<"mid consteval language error"> :
    jh::test::tiny_test::test_definition<"mid consteval language error", &tests::language_error> {};
template<> struct jh::test::tiny_test::test<"mid consteval calls"> :
    jh::test::tiny_test::test_definition<"mid consteval calls", &tests::calls_and_determinism> {};
template<> struct jh::test::tiny_test::test<"mid consteval record"> :
    jh::test::tiny_test::test_definition<"mid consteval record", &tests::record_and_branch> {};
template<> struct jh::test::tiny_test::test<"mid consteval finite resources"> :
    jh::test::tiny_test::test_definition<"mid consteval finite resources", &tests::finite_resources_and_bounds> {};
template<> struct jh::test::tiny_test::test<"mid consteval Op boundary"> :
    jh::test::tiny_test::test_definition<"mid consteval Op boundary", &tests::materialization_and_op_boundary> {};
template<> struct jh::test::tiny_test::test<"runtime-site consteval calls"> :
    jh::test::tiny_test::test_definition<"runtime-site consteval calls",
        &tests::runtime_reachable_consteval_calls_materialize> {};
template<> struct jh::test::tiny_test::test<"mid constant optimization"> :
    jh::test::tiny_test::test_definition<"mid constant optimization", &tests::safe_constant_optimization> {};
template<> struct jh::test::tiny_test::session<"Mid consteval composed"> :
    jh::test::tiny_test::session_definition<"Mid consteval composed",
        jh::test::tiny_test::test<"mid consteval array loop">,
        jh::test::tiny_test::test<"mid consteval language error">,
        jh::test::tiny_test::test<"mid consteval calls">,
        jh::test::tiny_test::test<"mid consteval record">,
        jh::test::tiny_test::test<"mid consteval finite resources">,
        jh::test::tiny_test::test<"mid consteval Op boundary">,
        jh::test::tiny_test::test<"runtime-site consteval calls">,
        jh::test::tiny_test::test<"mid constant optimization">> {};
namespace tests { [[maybe_unused]] const tt::session<"Mid consteval composed"> registered{}; }
