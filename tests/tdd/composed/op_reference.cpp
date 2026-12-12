#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>
#include "reference/source_evaluator.hpp"
#include "adapters/flex_bison/flex_scanner.hpp"
#include "adapters/flex_bison/bison_parser.hpp"
#include "implementations/semantic_ast/builder.hpp"
#include "implementations/ir_generation/generator.hpp"
#include "implementations/lowering/mid_lowering.hpp"
#include "backends/subleq/lowering/op_lowering.hpp"
#include "backends/subleq/lowering/op_executor.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace ref = subleq::tests::reference;
namespace impl = facio::compiler::implementations;
namespace backend = facio::compiler::backends::subleq_target;
struct Pair { ref::SourceEvaluator source; backend::OpExecutor operations; };

std::optional<Pair> load(std::string_view text) {
    const std::string source(text);
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    if (!tokens) return std::nullopt;
    auto raw = facio::compiler::adapters::BisonParser{}.parse(*tokens);
    if (!raw) return std::nullopt;
    auto typed = impl::SemanticAstBuilder{}.build(std::move(*raw));
    if (!typed) return std::nullopt;
    auto independent = ref::SourceEvaluator::load(facio::compiler::domain::semantic_ast::Program{*typed});
    if (!independent) return std::nullopt;
    auto high = impl::HighIrGenerator{}.generate(*typed);
    if (!high) return std::nullopt;
    auto middle = impl::MidLowering{}.lower(std::move(*high));
    if (!middle) return std::nullopt;
    auto op = backend::OpLowering{}.lower(*middle);
    if (!op) return std::nullopt;
    auto machine = backend::OpExecutor::load(std::move(*op));
    if (!machine) return std::nullopt;
    return Pair{std::move(*independent), std::move(*machine)};
}

void projection_fault() {
    auto pair = load("struct Pair { int x; int y; }; output int result; int divisor; "
        "result = Pair { x: 3, y: 1 / divisor }.x;");
    tt::expect(bool(pair), "projection loads into both independent paths");
    if (!pair) return;
    auto source = pair->source.run(10000);
    auto op = pair->operations.run(10000);
    tt::expect(!source && source.error() == ref::Error::divide_by_zero &&
               !op && op.error() == backend::OpExecutionError::division_by_zero &&
               pair->source.storage()[0].scalar == 0 && pair->operations.storage()[0].scalar == 0,
               "projection both preserve unselected field trap and unchanged target");
}

void short_circuit_fault() {
    auto pair = load("struct Pair { int x; int y; }; input int divisor; bool result; "
        "result = Pair { x: 0, y: 1 / divisor }.x && (1 / 0); present();");
    tt::expect(bool(pair), "short-circuit loads");
    if (!pair) return;
    auto red_source = pair->source.run(10000);
    auto red_op = pair->operations.run(10000);
    tt::expect(!red_source && red_source.error() == ref::Error::divide_by_zero &&
               !red_op && red_op.error() == backend::OpExecutionError::division_by_zero,
               "short-circuit left-side risk remains");
    auto safe = load("struct Pair { int x; int y; }; input int divisor; bool result; "
        "result = Pair { x: 0, y: 1 / divisor }.x && (1 / 0); present();");
    if (!safe) { tt::expect(false, "short-circuit safe source loads"); return; }
    tt::expect(bool(safe->source.submit_inputs({{0, ref::Value{0, 1}}})) &&
               bool(safe->operations.submit_inputs({{0, backend::OpValue{{0}, 1}}})),
               "same safe divisor submitted");
    auto green_source = safe->source.run(10000);
    auto green_op = safe->operations.run(10000);
    tt::expect(green_source && *green_source == ref::State::presented &&
               green_op && *green_op == backend::OpExecutionState::presented &&
               safe->source.storage()[1].scalar == 0 && safe->operations.storage()[1].scalar == 0,
               "short-circuit false left skips right trap in both paths");
}

void overlap_precedes_rhs_fault() {
    auto overlap = load("struct Inputs { int i; int j; int divisor; }; "
        "input Inputs inputs; output int data[2]; "
        "(data[inputs.i], data[inputs.j]) = (1, 1 / inputs.divisor);");
    tt::expect(bool(overlap), "overlap loads");
    if (overlap) {
        auto source = overlap->source.run(10000);
        auto op = overlap->operations.run(10000);
        tt::expect(!source && source.error() == ref::Error::overlap &&
                   !op && op.error() == backend::OpExecutionError::target_overlap &&
                   overlap->operations.storage()[1].elements[0].scalar == 0,
                   "overlap overlap wins over right division");
    }
}

void failed_assignment_is_atomic() {
    auto atomic = load("struct Result { int x; int y; }; output Result result; int divisor; "
        "result.x = 1; (result.x,result.y) = (2, 1 / divisor);");
    tt::expect(bool(atomic), "assignment atomicity loads");
    if (!atomic) return;
    auto source = atomic->source.run(10000);
    auto op = atomic->operations.run(10000);
    tt::expect(!source && source.error() == ref::Error::divide_by_zero &&
               !op && op.error() == backend::OpExecutionError::division_by_zero &&
               atomic->source.storage()[0].fields[0].second.scalar == 1 &&
               atomic->operations.storage()[0].fields[0].second.scalar == 1 &&
               atomic->source.storage()[0].fields[1].second.scalar == 0 &&
               atomic->operations.storage()[0].fields[1].second.scalar == 0,
               "assignment atomicity previous statement stays; current assignment has no partial commit");
}

void value_snapshots() {
    auto pair = load("output int a[3]; a = [1,2,3]; a = [a[0] + 1; 3]; present();");
    tt::expect(bool(pair), "snapshot loads");
    if (!pair) return;
    auto source = pair->source.run(10000);
    auto op = pair->operations.run(10000);
    tt::expect(source && *source == ref::State::presented &&
               op && *op == backend::OpExecutionState::presented,
               "snapshot both publish");
    const auto& x = pair->source.last_snapshot().outputs[0].second.elements;
    const auto& y = pair->operations.last_snapshot().outputs[0].second.elements;
    tt::expect(x.size() == 3 && y.size() == 3 &&
               x[0].scalar == 2 && x[1].scalar == 2 && x[2].scalar == 2 &&
               y[0].scalar == 2 && y[1].scalar == 2 && y[2].scalar == 2,
               "snapshot repeat uses one old element value on both paths");
}

void procedure_instance_lifetime() {
    auto procedure = load("output int x; procedure f() { int local = 0; local += 1; "
        "present(); local += 1; x = local; } f(); f(); halt();");
    tt::expect(bool(procedure), "procedure lifecycle loads");
    if (procedure) {
        auto s1 = procedure->source.run(10000);
        auto o1 = procedure->operations.run(10000);
        auto s2 = procedure->source.run(10000);
        auto o2 = procedure->operations.run(10000);
        tt::expect(s1 && *s1 == ref::State::presented && o1 && *o1 == backend::OpExecutionState::presented &&
                   s2 && *s2 == ref::State::presented && o2 && *o2 == backend::OpExecutionState::presented &&
                   procedure->source.last_snapshot().outputs[0].second.scalar == 2 &&
                   procedure->operations.last_snapshot().outputs[0].second.scalar == 2,
                   "procedure lifecycle local is preserved across resume and reset on reentry");
    }
}

void dynamic_index_bounds() {
    auto bounds = load("input int i; output int data[2]; data[i] = 1;");
    tt::expect(bool(bounds), "dynamic index loads");
    if (!bounds) return;
    tt::expect(bool(bounds->source.submit_inputs({{0, ref::Value{0, 2}}})) &&
               bool(bounds->operations.submit_inputs({{0, backend::OpValue{{0}, 2}}})),
               "same invalid index submitted");
    auto source = bounds->source.run(10000);
    auto op = bounds->operations.run(10000);
    tt::expect(!source && source.error() == ref::Error::bounds &&
               !op && op.error() == backend::OpExecutionError::array_bounds,
               "dynamic index both trap on array-specific bounds");
}

void host_event_versions() {
    auto pair = load("input int direction; output int x; "
        "x = direction; yield(); x = direction; present(); "
        "wait_input(); x = direction; present();");
    tt::expect(bool(pair), "host event program lowers to OpIR");
    if (!pair) return;
    tt::expect(bool(pair->source.submit_inputs({{0, ref::Value{0, 1}}})) &&
               bool(pair->operations.submit_inputs({{0, backend::OpValue{{0}, 1}}})),
               "first complete input version submitted");
    auto s1 = pair->source.run(10000);
    auto o1 = pair->operations.run(10000);
    tt::expect(s1 && *s1 == ref::State::yielded && o1 && *o1 == backend::OpExecutionState::yielded,
               "yield preserves the current input snapshot");
    tt::expect(bool(pair->source.submit_inputs({{0, ref::Value{0, 2}}})) &&
               bool(pair->operations.submit_inputs({{0, backend::OpValue{{0}, 2}}})),
               "second complete input version submitted");
    auto s2 = pair->source.run(10000);
    auto o2 = pair->operations.run(10000);
    tt::expect(s2 && *s2 == ref::State::presented && o2 && *o2 == backend::OpExecutionState::presented &&
               pair->source.last_snapshot().outputs[0].second.scalar == 1 &&
               pair->operations.last_snapshot().outputs[0].second.scalar == 1,
               "first frame after yield still uses old input");
    auto s3 = pair->source.run(10000);
    auto o3 = pair->operations.run(10000);
    tt::expect(s3 && *s3 == ref::State::waiting_input &&
               o3 && *o3 == backend::OpExecutionState::waiting_input,
               "wait_input requires a version newer than the one latched after present");
    tt::expect(bool(pair->source.submit_inputs({{0, ref::Value{0, 3}}})) &&
               bool(pair->operations.submit_inputs({{0, backend::OpValue{{0}, 3}}})),
               "third version submitted during wait");
    auto s4 = pair->source.run(10000);
    auto o4 = pair->operations.run(10000);
    tt::expect(s4 && *s4 == ref::State::presented && o4 && *o4 == backend::OpExecutionState::presented &&
               pair->source.last_snapshot().outputs[0].second.scalar == 3 &&
               pair->operations.last_snapshot().outputs[0].second.scalar == 3,
               "wait resumes with newest version on both independent paths");
}
}

template<> struct jh::test::tiny_test::test<"OpIR projection fault comparison">
    : jh::test::tiny_test::test_definition<"OpIR projection fault comparison", &tests::projection_fault> {};
template<> struct jh::test::tiny_test::test<"OpIR short-circuit comparison">
    : jh::test::tiny_test::test_definition<"OpIR short-circuit comparison", &tests::short_circuit_fault> {};
template<> struct jh::test::tiny_test::test<"OpIR overlap precedes RHS fault">
    : jh::test::tiny_test::test_definition<"OpIR overlap precedes RHS fault", &tests::overlap_precedes_rhs_fault> {};
template<> struct jh::test::tiny_test::test<"OpIR failed assignment is atomic">
    : jh::test::tiny_test::test_definition<"OpIR failed assignment is atomic", &tests::failed_assignment_is_atomic> {};
template<> struct jh::test::tiny_test::test<"OpIR value snapshot comparison">
    : jh::test::tiny_test::test_definition<"OpIR value snapshot comparison", &tests::value_snapshots> {};
template<> struct jh::test::tiny_test::test<"OpIR procedure instance lifetime">
    : jh::test::tiny_test::test_definition<"OpIR procedure instance lifetime", &tests::procedure_instance_lifetime> {};
template<> struct jh::test::tiny_test::test<"OpIR dynamic index bounds">
    : jh::test::tiny_test::test_definition<"OpIR dynamic index bounds", &tests::dynamic_index_bounds> {};
template<> struct jh::test::tiny_test::test<"OpIR host event versions">
    : jh::test::tiny_test::test_definition<"OpIR host event versions", &tests::host_event_versions> {};
template<> struct jh::test::tiny_test::session<"OpIR source comparison"> :
    jh::test::tiny_test::session_definition<"OpIR source comparison",
        jh::test::tiny_test::test<"OpIR projection fault comparison">,
        jh::test::tiny_test::test<"OpIR short-circuit comparison">,
        jh::test::tiny_test::test<"OpIR overlap precedes RHS fault">,
        jh::test::tiny_test::test<"OpIR failed assignment is atomic">,
        jh::test::tiny_test::test<"OpIR value snapshot comparison">,
        jh::test::tiny_test::test<"OpIR procedure instance lifetime">,
        jh::test::tiny_test::test<"OpIR dynamic index bounds">,
        jh::test::tiny_test::test<"OpIR host event versions">> {};
namespace tests { [[maybe_unused]] const tt::session<"OpIR source comparison"> registered{}; }
