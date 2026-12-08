#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>
#include "adapters/flex_bison/flex_scanner.hpp"
#include "adapters/flex_bison/bison_parser.hpp"
#include "implementations/semantic_ast/builder.hpp"
#include "implementations/ir_generation/generator.hpp"
#include "implementations/lowering/mid_lowering.hpp"
#include "backends/subleq/lowering/op_lowering.hpp"
#include "backends/subleq/lowering/op_verifier.hpp"
#include "backends/subleq/lowering/op_executor.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace o = facio::compiler::backends::subleq_target::op_ir;

std::optional<o::Program> lower(std::string_view text) {
    const std::string source(text);
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    if (!tokens) return std::nullopt;
    auto parsed = facio::compiler::adapters::BisonParser{}.parse(*tokens);
    if (!parsed) return std::nullopt;
    auto typed = facio::compiler::implementations::SemanticAstBuilder{}.build(std::move(*parsed));
    if (!typed) return std::nullopt;
    auto high = facio::compiler::implementations::HighIrGenerator{}.generate(*typed);
    if (!high) return std::nullopt;
    auto middle = facio::compiler::implementations::MidLowering{}.lower(std::move(*high));
    if (!middle) return std::nullopt;
    auto operations = facio::compiler::backends::subleq_target::OpLowering{}.lower(*middle);
    if (!operations) return std::nullopt;
    return std::move(*operations);
}

void basic_and_atomic_structure() {
    auto program = lower("struct Pair { int x; int y; }; output Pair result; "
        "result.x = 1; (result.x,result.y) = (result.y,result.x); present();");
    tt::expect(bool(program), "real source reaches independent OpIR");
    if (!program) return;
    auto verified = facio::compiler::backends::subleq_target::OpVerifier{}.verify(*program);
    tt::expect(bool(verified), "real OpIR passes verifier");
    bool check = false, prepare = false, commit = false, publish = false;
    for (const auto& operation : program->operations) {
        check |= std::holds_alternative<o::CheckDisjoint>(operation.node);
        prepare |= std::holds_alternative<o::PrepareValue>(operation.node);
        commit |= std::holds_alternative<o::Commit>(operation.node);
        publish |= std::holds_alternative<o::Present>(operation.node);
    }
    tt::expect(check && prepare && commit && publish,
               "checks, snapshots, commits and publication are separate operations");
}

void control_and_aggregate_structure() {
    auto program = lower("struct Pair { int x; int y; }; output Pair p; int i; "
        "p = Pair { x: 1, y: 2 }; while (i < 2) { "
        "  if (i == 0) { i += 1; continue; } else { break; } "
        "} unpack { x:p.y, y:p.x } = p; present();");
    tt::expect(bool(program), "record, loop and unpack reach OpIR");
    if (!program) return;
    auto verified = facio::compiler::backends::subleq_target::OpVerifier{}.verify(*program);
    tt::expect(bool(verified), "control-flow OpIR passes must-definition verifier");
    bool branch = false, aggregate = false, projection = false;
    for (const auto& operation : program->operations) {
        branch |= std::holds_alternative<o::BranchFalse>(operation.node);
        aggregate |= std::holds_alternative<o::ConstructRecord>(operation.node);
        projection |= std::holds_alternative<o::ExtractField>(operation.node);
    }
    tt::expect(branch && aggregate && projection, "control and aggregate semantics are explicit");
}

void malformed_references() {
    auto program = lower("int x; x = 1;");
    tt::expect(bool(program), "baseline OpIR exists");
    if (!program) return;
    auto broken = *program;
    broken.operations[0].site = o::SourceSiteId{9999};
    auto invalid = facio::compiler::backends::subleq_target::OpVerifier{}.verify(broken);
    tt::expect(!invalid && invalid.error() == facio::compiler::CompileError::invalid_semantic_ast,
               "unknown source site rejected");
    broken = *program;
    broken.value_count += 1;
    invalid = facio::compiler::backends::subleq_target::OpVerifier{}.verify(broken);
    tt::expect(!invalid && invalid.error() == facio::compiler::CompileError::invalid_semantic_ast,
               "inconsistent value register count rejected");
    broken = *program;
    broken.operations[0].effect.publishes = true;
    invalid = facio::compiler::backends::subleq_target::OpVerifier{}.verify(broken);
    tt::expect(!invalid && invalid.error() == facio::compiler::CompileError::invalid_semantic_ast,
               "effect declaration inconsistent with operation is rejected");
    broken = *program;
    broken.symbols[0].type = o::TypeId{9999};
    invalid = facio::compiler::backends::subleq_target::OpVerifier{}.verify(broken);
    tt::expect(!invalid && invalid.error() == facio::compiler::CompileError::invalid_semantic_ast,
               "invalid symbol type rejected before size lookup");
    broken = *program;
    broken.types[0].kind = o::TypeKind::array;
    invalid = facio::compiler::backends::subleq_target::OpVerifier{}.verify(broken);
    tt::expect(!invalid && invalid.error() == facio::compiler::CompileError::invalid_semantic_ast,
               "primitive type identity cannot be changed by malformed IR");
    broken = *program;
    const auto scalar = std::find_if(broken.operations.begin(), broken.operations.end(),
        [](const o::Operation& op) { return std::holds_alternative<o::Scalar>(op.node); });
    tt::expect(scalar != broken.operations.end(), "fixture has a scalar definition");
    if (scalar != broken.operations.end()) {
        broken.operations.erase(scalar);
        invalid = facio::compiler::backends::subleq_target::OpVerifier{}.verify(broken);
        tt::expect(!invalid && invalid.error() == facio::compiler::CompileError::invalid_semantic_ast,
                   "value use without its defining operation is rejected");
    }
    broken = *program;
    broken.operations.back() = {o::Jump{static_cast<std::uint32_t>(broken.operations.size())},
        {}, o::SourceSiteId{0}};
    invalid = facio::compiler::backends::subleq_target::OpVerifier{}.verify(broken);
    tt::expect(!invalid && invalid.error() == facio::compiler::CompileError::invalid_semantic_ast,
               "jump target outside the operation stream is rejected");
    broken = *program;
    broken.operations.back() = {o::Present{}, o::Effect{.may_suspend = true, .publishes = true},
        o::SourceSiteId{0}};
    invalid = facio::compiler::backends::subleq_target::OpVerifier{}.verify(broken);
    tt::expect(!invalid && invalid.error() == facio::compiler::CompileError::invalid_semantic_ast,
               "suspending final instruction cannot resume past the program");
}

void executable_operations() {
    auto program = lower("struct Pair { int x; int y; }; output Pair result; "
        "result.x = 1; (result.x,result.y) = (result.y,result.x); present();");
    tt::expect(bool(program), "executable OpIR source lowers");
    if (!program) return;
    auto machine = facio::compiler::backends::subleq_target::OpExecutor::load(std::move(*program));
    tt::expect(bool(machine), "OpIR verifier accepts executable program");
    if (!machine) return;
    auto state = machine->run(1000);
    tt::expect(state && *state == facio::compiler::backends::subleq_target::OpExecutionState::presented &&
               machine->last_snapshot().outputs.size() == 1 &&
               machine->last_snapshot().outputs[0].second.fields.size() == 2 &&
               machine->last_snapshot().outputs[0].second.fields[0].second.scalar == 0 &&
               machine->last_snapshot().outputs[0].second.fields[1].second.scalar == 1,
               "OpIR executes parallel assignment from old values");
}

void executable_control_and_trap() {
    auto program = lower("struct Pair { int x; int y; }; output Pair p; int i; "
        "p = Pair { x: 1, y: 2 }; while (i < 2) { "
        "  if (i == 0) { i += 1; continue; } else { break; } "
        "} unpack { x:p.y, y:p.x } = p; present();");
    tt::expect(bool(program), "control program lowers");
    if (!program) return;
    auto machine = facio::compiler::backends::subleq_target::OpExecutor::load(std::move(*program));
    tt::expect(bool(machine), "control OpIR loads");
    if (!machine) return;
    auto state = machine->run(1000);
    tt::expect(state && *state == facio::compiler::backends::subleq_target::OpExecutionState::presented &&
               machine->last_snapshot().outputs.size() == 1 &&
               machine->last_snapshot().outputs[0].second.fields.size() == 2 &&
               machine->last_snapshot().outputs[0].second.fields[0].second.scalar == 2 &&
               machine->last_snapshot().outputs[0].second.fields[1].second.scalar == 1,
               "OpIR executes loop, branch and unpack snapshot");
    auto trap = lower("struct Pair { int x; int y; }; output int result; int divisor; "
        "result = Pair { x: 3, y: 1 / divisor }.x;");
    if (!trap) { tt::expect(false, "trapping source lowers"); return; }
    auto trapped = facio::compiler::backends::subleq_target::OpExecutor::load(std::move(*trap));
    if (!trapped) { tt::expect(false, "trapping OpIR loads"); return; }
    auto failure = trapped->run(1000);
    tt::expect(!failure && failure.error() == facio::compiler::backends::subleq_target::OpExecutionError::division_by_zero &&
               trapped->last_trap() && trapped->last_trap()->span.end > trapped->last_trap()->span.begin,
               "OpIR reports first divide-by-zero with source site");
}

void arithmetic_operator_ir() {
    auto program = lower("int x; x = 2 * 3; x = 8 / 2; x = 8 % 3; "
                         "x = -x; if (!x) { x = 1; }");
    tt::expect(bool(program), "five source operator forms reach OpIR");
    if (!program) return;
    bool multiply = false, divide = false, modulo = false;
    bool negate = false, logical_not = false;
    for (const auto& operation : program->operations) {
        if (const auto* binary = std::get_if<o::Binary>(&operation.node)) {
            multiply |= binary->op == o::BinaryOp::multiply;
            divide |= binary->op == o::BinaryOp::divide && operation.effect.may_trap;
            modulo |= binary->op == o::BinaryOp::modulo && operation.effect.may_trap;
        }
        if (const auto* unary = std::get_if<o::Unary>(&operation.node)) {
            negate |= unary->op == o::UnaryOp::negate;
            logical_not |= unary->op == o::UnaryOp::logical_not;
        }
    }
    tt::expect(multiply && divide && modulo && negate && logical_not,
               "OpIR preserves arithmetic and unary semantics with divide/modulo trap effects");
}

void verifier_rejects_weak_trap_effect() {
    auto program = lower("input int divisor; output int result; "
                         "result = 1 / divisor; present();");
    tt::expect(program && facio::compiler::backends::subleq_target::OpVerifier{}.verify(*program),
               "real dividing assignment has a valid effect contract");
    if (!program) return;
    auto broken = *program;
    const auto binary = std::find_if(broken.operations.begin(), broken.operations.end(),
        [](const o::Operation& operation) {
            const auto* value = std::get_if<o::Binary>(&operation.node);
            return value && value->op == o::BinaryOp::divide;
        });
    tt::expect(binary != broken.operations.end(), "dividing operation exists in OpIR");
    if (binary == broken.operations.end()) return;
    binary->effect.may_trap = false;
    const auto invalid = facio::compiler::backends::subleq_target::OpVerifier{}.verify(broken);
    tt::expect(!invalid && invalid.error() == facio::compiler::CompileError::invalid_semantic_ast,
               "verifier rejects a division falsely marked as unable to trap");
}

void verifier_rejects_trap_between_commits() {
    auto program = lower("struct Pair { int left; int right; }; output Pair result; "
                         "(result.left,result.right) = (1,2); present();");
    tt::expect(program && facio::compiler::backends::subleq_target::OpVerifier{}.verify(*program),
               "real parallel assignment commits both prepared values");
    if (!program) return;
    auto broken = *program;
    const auto first = std::find_if(broken.operations.begin(), broken.operations.end(),
        [](const o::Operation& operation) { return std::holds_alternative<o::Commit>(operation.node); });
    tt::expect(first != broken.operations.end() &&
               first + 1 != broken.operations.end() &&
               std::holds_alternative<o::Commit>((first + 1)->node),
               "parallel assignment has adjacent commit operations");
    if (first == broken.operations.end() || first + 1 == broken.operations.end() ||
        !std::holds_alternative<o::Commit>((first + 1)->node)) return;
    broken.operations.insert(first + 1,
        o::Operation{o::Trap{}, o::Effect{.may_trap = true, .terminates = true}, first->site});
    const auto invalid = facio::compiler::backends::subleq_target::OpVerifier{}.verify(broken);
    tt::expect(!invalid && invalid.error() == facio::compiler::CompileError::invalid_semantic_ast,
               "verifier rejects a language trap between two atomic commits");
}

void verifier_rejects_branch_without_dominating_definition() {
    auto program = lower("input int condition; output int result; "
                         "if (condition) { result = 1; } present();");
    tt::expect(program && facio::compiler::backends::subleq_target::OpVerifier{}.verify(*program),
               "baseline conditional assignment has valid control flow");
    if (!program) return;
    auto broken = *program;
    const auto branch = std::find_if(broken.operations.begin(), broken.operations.end(),
        [](const o::Operation& operation) { return std::holds_alternative<o::BranchFalse>(operation.node); });
    const auto prepare = std::find_if(broken.operations.begin(), broken.operations.end(),
        [](const o::Operation& operation) { return std::holds_alternative<o::PrepareValue>(operation.node); });
    tt::expect(branch != broken.operations.end() && prepare != broken.operations.end(),
               "conditional assignment has branch and prepared value");
    if (branch == broken.operations.end() || prepare == broken.operations.end()) return;
    std::get<o::BranchFalse>(branch->node).target =
        static_cast<std::uint32_t>(prepare - broken.operations.begin());
    const auto invalid = facio::compiler::backends::subleq_target::OpVerifier{}.verify(broken);
    tt::expect(!invalid && invalid.error() == facio::compiler::CompileError::invalid_semantic_ast,
               "verifier rejects a control path that reaches a value use without its definition");
}
}

template<> struct jh::test::tiny_test::test<"OpIR atomic structure">
    : jh::test::tiny_test::test_definition<"OpIR atomic structure", &tests::basic_and_atomic_structure> {};
template<> struct jh::test::tiny_test::test<"OpIR control structure">
    : jh::test::tiny_test::test_definition<"OpIR control structure", &tests::control_and_aggregate_structure> {};
template<> struct jh::test::tiny_test::test<"OpIR malformed references">
    : jh::test::tiny_test::test_definition<"OpIR malformed references", &tests::malformed_references> {};
template<> struct jh::test::tiny_test::test<"OpIR executable values">
    : jh::test::tiny_test::test_definition<"OpIR executable values", &tests::executable_operations> {};
template<> struct jh::test::tiny_test::test<"OpIR executable control">
    : jh::test::tiny_test::test_definition<"OpIR executable control", &tests::executable_control_and_trap> {};
template<> struct jh::test::tiny_test::test<"OpIR arithmetic operators">
    : jh::test::tiny_test::test_definition<"OpIR arithmetic operators", &tests::arithmetic_operator_ir> {};
template<> struct jh::test::tiny_test::test<"OpIR weak trap effect">
    : jh::test::tiny_test::test_definition<"OpIR weak trap effect", &tests::verifier_rejects_weak_trap_effect> {};
template<> struct jh::test::tiny_test::test<"OpIR commit trap region">
    : jh::test::tiny_test::test_definition<"OpIR commit trap region", &tests::verifier_rejects_trap_between_commits> {};
template<> struct jh::test::tiny_test::test<"OpIR branch dominance">
    : jh::test::tiny_test::test_definition<"OpIR branch dominance", &tests::verifier_rejects_branch_without_dominating_definition> {};
template<> struct jh::test::tiny_test::session<"OpIR composed"> :
    jh::test::tiny_test::session_definition<"OpIR composed",
        jh::test::tiny_test::test<"OpIR atomic structure">,
        jh::test::tiny_test::test<"OpIR control structure">,
        jh::test::tiny_test::test<"OpIR malformed references">,
        jh::test::tiny_test::test<"OpIR executable values">,
        jh::test::tiny_test::test<"OpIR executable control">,
        jh::test::tiny_test::test<"OpIR arithmetic operators">,
        jh::test::tiny_test::test<"OpIR weak trap effect">,
        jh::test::tiny_test::test<"OpIR commit trap region">,
        jh::test::tiny_test::test<"OpIR branch dominance">> {};
namespace tests { [[maybe_unused]] const tt::session<"OpIR composed"> registered{}; }
