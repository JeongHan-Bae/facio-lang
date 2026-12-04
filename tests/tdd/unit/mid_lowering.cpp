#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>
#include "implementations/lowering/mid_lowering.hpp"
#include "implementations/lowering/mid_verifier.hpp"
#include "fixtures/lowering_programs.hpp"
#include <limits>
#include <optional>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace h = facio::compiler::domain::typed_ir;
namespace m = facio::compiler::domain::mid_ir;

h::Program base() {
    h::Program p;
    p.types.push_back({h::TypeKind::int32, "int", 0, 0, {}, {}});
    p.types.push_back({h::TypeKind::boolean, "bool", 0, 0, {}, {}});
    return p;
}

void implicit_exit_and_suspend() {
    auto p = base();
    p.statements.push_back({h::Intrinsic{h::IntrinsicKind::present}, h::CommitPolicy::none,
                            {}, false, false, true, {1, 2}});
    p.entry.push_back(0);
    auto result = facio::compiler::implementations::MidLowering{}.lower(std::move(p));
    tt::expect(result && result->code.size() == 2, "present plus natural EOF lowers to two instructions");
    if (!result || result->code.size() != 2) return;
    tt::expect(result->code[0].op == m::Op::present && result->code[1].op == m::Op::halt,
               "suspend resumes at implicit halt rather than terminating immediately");
    tt::expect(result->code[0].origin.begin == 1, "source origin survives lowering");
}

void branch_and_loop_priority() {
    auto p = base();
    p.values.push_back({h::Boolean{true}, 1, h::ConstState::known, 1, {}, true, false, {1, 2}});
    p.statements.push_back({h::Break{}, h::CommitPolicy::none, {}, false, false, false, {3, 4}});
    p.blocks.push_back({{}, {0}, {2, 5}});
    p.statements.push_back({h::While{0, 0}, h::CommitPolicy::none, {}, false, false, false, {1, 5}});
    p.entry.push_back(1);
    auto result = facio::compiler::implementations::MidLowering{}.lower(std::move(p));
    tt::expect(result && result->code.size() == 5, "while with break has condition, body and exit");
    if (!result || result->code.size() != 5) return;
    tt::expect(result->code[0].op == m::Op::branch_false && result->code[0].target == 4,
               "false condition branches to exit");
    tt::expect(result->code[2].op == m::Op::jump && result->code[2].target == 4 &&
               result->code[3].op == m::Op::jump && result->code[3].target == 0,
               "break goes to exit; loop backedge returns to condition");
}

void checked_layout_boundaries() {
    auto huge = base();
    huge.types.push_back({h::TypeKind::array, {}, 0,
        std::numeric_limits<std::uint32_t>::max(), {}, {}});
    auto too_large = facio::compiler::implementations::MidLowering{}.lower(std::move(huge));
    tt::expect(!too_large && too_large.error() == facio::compiler::CompileError::program_too_large,
               "target size uses checked arithmetic instead of source Int32 wrap");
    auto cycle = base();
    cycle.types.push_back({h::TypeKind::array, {}, 2, 1, {}, {}});
    auto invalid = facio::compiler::implementations::MidLowering{}.lower(std::move(cycle));
    tt::expect(!invalid && invalid.error() == facio::compiler::CompileError::invalid_semantic_ast,
               "non-finite by-value type graph rejected before execution");
    auto bad_reference = base();
    bad_reference.values.push_back({h::Group{9}, 0, h::ConstState::unknown, 0,
        {}, false, false, {1, 2}});
    auto invalid_node = facio::compiler::implementations::MidLowering{}.lower(std::move(bad_reference));
    tt::expect(!invalid_node && invalid_node.error() == facio::compiler::CompileError::invalid_semantic_ast,
               "out-of-range value reference rejected before execution");
}

void explicit_short_circuit_flow() {
    auto p = base();
    p.values.push_back({h::Boolean{false}, 1, h::ConstState::known, 0, {}, true, false, {1,2}});
    p.values.push_back({h::Integer{"1"}, 0, h::ConstState::known, 1, {}, true, false, {3,4}});
    p.values.push_back({h::Binary{h::BinaryOp::logical_and, 0, 1}, 1,
        h::ConstState::known, 0, {}, true, false, {1,4}});
    auto lowered = facio::compiler::implementations::MidLowering{}.lower(std::move(p));
    tt::expect(lowered && lowered->value_flows.size() == 3 &&
               lowered->value_flows[2].size() == 6,
               "logical expression has explicit middle value-control flow");
    if (lowered && lowered->value_flows.size() == 3 && lowered->value_flows[2].size() == 6)
        tt::expect(lowered->value_flows[2][1].op == m::ValueOp::branch_false &&
                   lowered->value_flows[2][1].target == 5,
                   "false left operand skips the right evaluation instruction");
}

void assignment_and_event_order() {
    auto lowered = facio::compiler::implementations::MidLowering{}.lower(
        subleq::tests::fixtures::high_sum());
    tt::expect(bool(lowered) && lowered->code.size() == 3,
               "hand-built High assignment and present lower to three Mid instructions");
    if (!lowered || lowered->code.size() != 3) return;
    tt::expect(lowered->code[0].op == m::Op::execute_assignment &&
               lowered->code[1].op == m::Op::present &&
               lowered->code[2].op == m::Op::halt &&
               lowered->code[0].origin.begin == 1,
               "assignment, event and implicit halt preserve order and source origin");
}

void verified_consteval_region() {
    auto program = base();
    program.values.push_back({h::Integer{"7"}, 0, h::ConstState::known, 7,
        {}, true, false, {1, 2}});
    program.statements.push_back({h::Return{0}, h::CommitPolicy::none,
        {}, false, false, false, {3, 4}});
    program.blocks.push_back({{}, {0}, {2, 5}});
    program.consteval_functions.push_back({"make", 0, {}, 0, {1, 5}});
    auto lowered = facio::compiler::implementations::MidLowering::lower(std::move(program));
    tt::expect(lowered && facio::compiler::implementations::MidVerifier::verify(*lowered),
               "verified Mid IR has separate runtime and compile-time regions");
    if (!lowered) return;
    auto host_event = *lowered;
    host_event.consteval_code[1].op = m::Op::present;
    tt::expect(!facio::compiler::implementations::MidVerifier::verify(host_event),
               "compile-time Mid IR rejects a host event");
    auto escaped_jump = *lowered;
    escaped_jump.consteval_code[1].op = m::Op::jump;
    escaped_jump.consteval_code[1].target = static_cast<std::uint32_t>(escaped_jump.consteval_code.size());
    tt::expect(!facio::compiler::implementations::MidVerifier::verify(escaped_jump),
               "compile-time branch cannot escape its function region");
    auto runtime_value_return = *lowered;
    runtime_value_return.code[0].op = m::Op::return_value;
    tt::expect(!facio::compiler::implementations::MidVerifier::verify(runtime_value_return),
               "value return cannot enter runtime Mid code");

    auto runtime_read = *lowered;
    runtime_read.typed.symbols.push_back({"host_input", 0, h::SymbolKind::input,
        false, 0, {1, 2}, std::nullopt, false});
    runtime_read.typed.values[0].node = h::Read{0};
    runtime_read.typed.values[0].constant_state = h::ConstState::unknown;
    tt::expect(!facio::compiler::implementations::MidVerifier::verify(runtime_read),
               "verified compile-time return cannot read a runtime input symbol");

    auto nested_runtime_read = runtime_read;
    nested_runtime_read.typed.values.push_back({h::Read{0}, 0, h::ConstState::unknown,
        0, {}, false, false, {1, 2}});
    nested_runtime_read.value_flows.emplace_back();
    nested_runtime_read.typed.values[0].node = h::Group{1};
    tt::expect(!facio::compiler::implementations::MidVerifier::verify(nested_runtime_read),
               "nested compile-time expression cannot hide a runtime input read");

    auto runtime_write = *lowered;
    runtime_write.typed.symbols.push_back({"runtime_global", 0, h::SymbolKind::global,
        false, 0, {1, 2}, std::nullopt, false});
    runtime_write.typed.places.push_back({0, {}, 0, false, {3, 4}});
    runtime_write.typed.statements.push_back({h::Assign{0, h::AssignOp::replace, 0},
        h::CommitPolicy::validate_then_commit, {{}, {0}, {0}, true, false},
        false, false, false, {3, 4}});
    runtime_write.consteval_code[0].op = m::Op::execute_assignment;
    runtime_write.consteval_code[0].operand = 1;
    tt::expect(!facio::compiler::implementations::MidVerifier::verify(runtime_write),
               "verified compile-time assignment cannot target a runtime global");

    auto runtime_block = *lowered;
    runtime_block.typed.symbols.push_back({"runtime_local", 0, h::SymbolKind::local,
        false, 0, {1, 2}, std::nullopt, false});
    runtime_block.typed.blocks[0].declarations.push_back({0, std::nullopt, std::nullopt, {3, 4}});
    runtime_block.consteval_code[0].op = m::Op::enter_block;
    runtime_block.consteval_code[0].operand = 0;
    tt::expect(!facio::compiler::implementations::MidVerifier::verify(runtime_block),
               "compile-time block cannot initialize a runtime-only declaration");
}
}

template<> struct jh::test::tiny_test::test<"mid implicit exit"> :
    jh::test::tiny_test::test_definition<"mid implicit exit", &tests::implicit_exit_and_suspend> {};
template<> struct jh::test::tiny_test::test<"mid branch priority"> :
    jh::test::tiny_test::test_definition<"mid branch priority", &tests::branch_and_loop_priority> {};
template<> struct jh::test::tiny_test::test<"mid checked layout"> :
    jh::test::tiny_test::test_definition<"mid checked layout", &tests::checked_layout_boundaries> {};
template<> struct jh::test::tiny_test::test<"mid short circuit flow"> :
    jh::test::tiny_test::test_definition<"mid short circuit flow", &tests::explicit_short_circuit_flow> {};
template<> struct jh::test::tiny_test::test<"mid assignment order"> :
    jh::test::tiny_test::test_definition<"mid assignment order", &tests::assignment_and_event_order> {};
template<> struct jh::test::tiny_test::test<"mid consteval verification"> :
    jh::test::tiny_test::test_definition<"mid consteval verification", &tests::verified_consteval_region> {};
template<> struct jh::test::tiny_test::session<"mid lowering unit"> :
    jh::test::tiny_test::session_definition<"mid lowering unit",
        jh::test::tiny_test::test<"mid implicit exit">,
        jh::test::tiny_test::test<"mid branch priority">,
        jh::test::tiny_test::test<"mid checked layout">,
        jh::test::tiny_test::test<"mid short circuit flow">,
        jh::test::tiny_test::test<"mid assignment order">,
        jh::test::tiny_test::test<"mid consteval verification">> {};
namespace tests { [[maybe_unused]] const tt::session<"mid lowering unit"> registered{}; }
