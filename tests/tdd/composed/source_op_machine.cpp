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
#include <facio/compiler/compiler.hpp>
#include "../../fixtures/compile_subleq.hpp"
#include <subleq/runtime/machine.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace ref = subleq::tests::reference;
namespace impl = facio::compiler::implementations;
namespace backend = facio::compiler::backends::subleq_target;
namespace sem = facio::compiler::domain::semantic_ast;

struct ThreePaths {
    ref::SourceEvaluator source;
    backend::OpExecutor operation;
    subleq::runtime::Machine machine;
    subleq::ProgramImage image;
};

std::optional<ThreePaths> load(std::string_view text,
                               const std::vector<std::pair<std::string, subleq::Cell>>& inputs = {}) {
    const std::string source(text);
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    if (!tokens) return std::nullopt;
    auto ast = facio::compiler::adapters::BisonParser{}.parse(*tokens);
    if (!ast) return std::nullopt;
    auto typed = impl::SemanticAstBuilder::build(std::move(*ast));
    if (!typed) return std::nullopt;
    auto reference = ref::SourceEvaluator::load(sem::Program{*typed});
    if (!reference) return std::nullopt;
    auto high = impl::HighIrGenerator::generate(*typed);
    if (!high) return std::nullopt;
    auto middle = impl::MidLowering::lower(std::move(*high));
    if (!middle) return std::nullopt;
    auto op = backend::OpLowering::lower(*middle);
    if (!op) return std::nullopt;
    auto operation = backend::OpExecutor::load(std::move(*op));
    if (!operation) return std::nullopt;
    auto image = subleq::tests::fixtures::compile_subleq(source);
    if (!image || !image->diagnostic) return std::nullopt;

    std::vector<std::pair<sem::SymbolId, ref::Value>> source_inputs;
    std::vector<std::pair<facio::compiler::backends::subleq_target::op_ir::SymbolId, backend::OpValue>> op_inputs;
    for (const auto& [name, value] : inputs) {
        bool found = false;
        for (std::size_t i = 0; i < typed->symbols.size(); ++i) {
            if (typed->symbols[i].name != name) continue;
            const auto type = typed->symbols[i].type;
            source_inputs.emplace_back(static_cast<sem::SymbolId>(i), ref::Value{type, value});
            op_inputs.emplace_back(static_cast<std::uint32_t>(i),
                                   backend::OpValue{{static_cast<std::uint32_t>(type)}, value});
            found = true;
            break;
        }
        for (const auto& item : image->exports)
            if (item.name == name && item.access == "write" && item.length == 1) {
                image->image[item.address] = value;
                break;
            }
        if (!found) return std::nullopt;
    }
    if (!inputs.empty() && (!reference->submit_inputs(source_inputs) ||
                            !operation->submit_inputs(op_inputs))) return std::nullopt;
    subleq::runtime::Machine machine;
    if (!machine.load(*image)) return std::nullopt;
    return ThreePaths{std::move(*reference), std::move(*operation),
                      std::move(machine), std::move(*image)};
}

std::optional<std::uint32_t> output_address(const ThreePaths& paths, std::string_view name) {
    for (const auto& item : paths.image.exports)
        if (item.name == name && item.access == "read") return item.address;
    return std::nullopt;
}

void expect_trap(ThreePaths& paths, ref::Error source_error,
                 backend::OpExecutionError op_error, subleq::LanguageTrapReason machine_reason,
                 std::string_view label) {
    const auto source = paths.source.run(10000);
    const auto op = paths.operation.run(100000);
    const auto machine = paths.machine.run(1'000'000);
    tt::expect(!source && source.error() == source_error &&
               !op && op.error() == op_error &&
               !machine && machine.error() == subleq::runtime::MachineError::program_trap,
               label);
    if (source || op || machine || !paths.source.last_trap() ||
        !paths.operation.last_trap() || !paths.image.diagnostic) return;
    const auto reason = paths.machine.memory()[paths.image.diagnostic->reason_address];
    const auto raw_site = paths.machine.memory()[paths.image.diagnostic->site_address];
    tt::expect(reason == static_cast<subleq::Cell>(machine_reason) &&
               raw_site >= 0 && static_cast<std::size_t>(raw_site) < paths.image.source_sites.size(),
               "machine trap records language reason and valid site ID");
    if (raw_site < 0 || static_cast<std::size_t>(raw_site) >= paths.image.source_sites.size()) return;
    const auto machine_site = paths.image.source_sites[static_cast<std::size_t>(raw_site)];
    const auto source_site = paths.source.last_trap()->source;
    const auto op_site = paths.operation.last_trap()->span;
    tt::expect(machine_site.begin == source_site.begin && machine_site.end == source_site.end &&
               machine_site.begin == op_site.begin && machine_site.end == op_site.end,
               "three paths identify the same first failing source span");
}

void aggregate_projection_trap() {
    auto paths = load("struct Pair { int x; int y; }; output int result; int divisor; "
                      "result = Pair { x: 3, y: 1 / divisor }.x;");
    tt::expect(bool(paths), "aggregate projection loads three paths");
    if (!paths) return;
    expect_trap(*paths, ref::Error::divide_by_zero, backend::OpExecutionError::division_by_zero,
                subleq::LanguageTrapReason::division_by_zero, "aggregate projection unselected field trap matches");
    const auto out = output_address(*paths, "result");
    tt::expect(out && paths->machine.memory()[*out] == 0,
               "aggregate projection target remains uncommitted");
}

void short_circuit_fault_order() {
    constexpr auto source = "struct Pair { int x; int y; }; input int divisor; bool result; "
                            "result = Pair { x: 0, y: 1 / divisor }.x && (1 / 0); present();";
    auto failing = load(source);
    tt::expect(bool(failing), "short-circuit failing paths load");
    if (failing) expect_trap(*failing, ref::Error::divide_by_zero,
                             backend::OpExecutionError::division_by_zero,
                             subleq::LanguageTrapReason::division_by_zero,
                             "short-circuit left construction fails first");
    auto safe = load(source, {{"divisor", 1}});
    tt::expect(bool(safe), "short-circuit safe paths load");
    if (!safe) return;
    const auto s = safe->source.run(10000);
    const auto o = safe->operation.run(100000);
    const auto m = safe->machine.run(1'000'000);
    tt::expect(s && *s == ref::State::presented &&
               o && *o == backend::OpExecutionState::presented &&
               m && m->status == subleq::runtime::Status::frame_ready &&
               safe->source.storage()[1].scalar == 0 && safe->operation.storage()[1].scalar == 0,
               "short-circuit false left skips right trap in all three paths");
}

void overlap_before_rhs_fault() {
    auto paths = load("struct Inputs { int i; int j; int divisor; }; "
                      "input Inputs inputs; output int data[2]; "
                      "(data[inputs.i], data[inputs.j]) = (1, 1 / inputs.divisor);");
    tt::expect(bool(paths), "overlap loads three paths");
    if (!paths) return;
    expect_trap(*paths, ref::Error::overlap, backend::OpExecutionError::target_overlap,
                subleq::LanguageTrapReason::target_overlap,
                "overlap target overlap precedes right division");
}

void failed_assignment_atomicity() {
    auto paths = load("struct Result { int x; int y; }; "
                      "output Result result; int divisor; "
                      "result.x = 1; (result.x,result.y) = (2, 1 / divisor);");
    tt::expect(bool(paths), "assignment atomicity loads three paths");
    if (!paths) return;
    expect_trap(*paths, ref::Error::divide_by_zero, backend::OpExecutionError::division_by_zero,
                subleq::LanguageTrapReason::division_by_zero,
                "assignment atomicity current assignment traps before commit");
    const auto result = output_address(*paths, "result");
    tt::expect(result && paths->machine.memory()[*result] == 1 &&
               paths->machine.memory()[*result + 1] == 0 &&
               paths->source.storage()[0].fields[0].second.scalar == 1 &&
               paths->operation.storage()[0].fields[0].second.scalar == 1,
               "assignment atomicity previous assignment remains and current assignment writes nothing");
}

void assignment_value_snapshot() {
    auto paths = load("output int a[3]; a = [1,2,3]; a = [a[0] + 1; 3]; present();");
    tt::expect(bool(paths), "snapshot loads three paths");
    if (!paths) return;
    const auto s = paths->source.run(10000);
    const auto o = paths->operation.run(100000);
    const auto m = paths->machine.run(1'000'000);
    const auto a = output_address(*paths, "a");
    tt::expect(s && *s == ref::State::presented &&
               o && *o == backend::OpExecutionState::presented &&
               m && m->status == subleq::runtime::Status::frame_ready && a,
               "snapshot three paths publish a frame");
    if (!a || !s || !o || !m) return;
    const auto& source_values = paths->source.last_snapshot().outputs[0].second.elements;
    const auto& op_values = paths->operation.last_snapshot().outputs[0].second.elements;
    for (std::size_t i = 0; i < 3; ++i)
        tt::expect(source_values[i].scalar == 2 && op_values[i].scalar == 2 &&
                   paths->machine.memory()[*a + i] == 2,
                   "snapshot repeated value uses one prior element snapshot");
}

void procedure_instance_lifecycle() {
    auto paths = load("output int x; procedure f() { int local = 0; local += 1; "
                      "present(); local += 1; x = local; } f(); f(); halt();");
    tt::expect(bool(paths), "procedure lifecycle loads three paths");
    if (!paths) return;
    const auto x = output_address(*paths, "x");
    for (const auto expected : {0, 2}) {
        const auto s = paths->source.run(10000);
        const auto o = paths->operation.run(100000);
        const auto m = paths->machine.run(1'000'000);
        tt::expect(s && *s == ref::State::presented &&
                   o && *o == backend::OpExecutionState::presented &&
                   m && m->status == subleq::runtime::Status::frame_ready && x &&
                   paths->machine.memory()[*x] == expected,
                   "procedure lifecycle procedure resume and local reentry agree at frame boundary");
    }
    const auto s = paths->source.run(10000);
    const auto o = paths->operation.run(100000);
    const auto m = paths->machine.run(1'000'000);
    tt::expect(s && *s == ref::State::halted && o && *o == backend::OpExecutionState::halted &&
               m && m->status == subleq::runtime::Status::halted,
               "procedure lifecycle all three paths reach terminal halt");
}

void dynamic_index_bounds() {
    auto paths = load("input int i; output int data[2]; data[i] = 1;", {{"i", 2}});
    tt::expect(bool(paths), "dynamic index loads three paths with same input value");
    if (!paths) return;
    expect_trap(*paths, ref::Error::bounds, backend::OpExecutionError::array_bounds,
                subleq::LanguageTrapReason::array_bounds,
                "dynamic index dynamic bounds is a language trap, not a machine address fault");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"three-path aggregate projection fault"> :
    jh::test::tiny_test::test_definition<"three-path aggregate projection fault", &tests::aggregate_projection_trap> {};
template<> struct jh::test::tiny_test::test<"three-path short-circuit fault order"> :
    jh::test::tiny_test::test_definition<"three-path short-circuit fault order", &tests::short_circuit_fault_order> {};
template<> struct jh::test::tiny_test::test<"three-path overlap before RHS fault"> :
    jh::test::tiny_test::test_definition<"three-path overlap before RHS fault", &tests::overlap_before_rhs_fault> {};
template<> struct jh::test::tiny_test::test<"three-path failed assignment atomicity"> :
    jh::test::tiny_test::test_definition<"three-path failed assignment atomicity", &tests::failed_assignment_atomicity> {};
template<> struct jh::test::tiny_test::test<"three-path assignment snapshot"> :
    jh::test::tiny_test::test_definition<"three-path assignment snapshot", &tests::assignment_value_snapshot> {};
template<> struct jh::test::tiny_test::test<"three-path procedure instance lifetime"> :
    jh::test::tiny_test::test_definition<"three-path procedure instance lifetime", &tests::procedure_instance_lifecycle> {};
template<> struct jh::test::tiny_test::test<"three-path dynamic index bounds"> :
    jh::test::tiny_test::test_definition<"three-path dynamic index bounds", &tests::dynamic_index_bounds> {};
template<> struct jh::test::tiny_test::session<"source OpIR Native SUBLEQ"> :
    jh::test::tiny_test::session_definition<"source OpIR Native SUBLEQ",
        jh::test::tiny_test::test<"three-path aggregate projection fault">,
        jh::test::tiny_test::test<"three-path short-circuit fault order">,
        jh::test::tiny_test::test<"three-path overlap before RHS fault">,
        jh::test::tiny_test::test<"three-path failed assignment atomicity">,
        jh::test::tiny_test::test<"three-path assignment snapshot">,
        jh::test::tiny_test::test<"three-path procedure instance lifetime">,
        jh::test::tiny_test::test<"three-path dynamic index bounds">> {};
namespace tests { [[maybe_unused]] const tt::session<"source OpIR Native SUBLEQ"> registered{}; }
