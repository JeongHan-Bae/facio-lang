#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>
#include "fixtures/lowering_programs.hpp"
#include "backends/subleq/lowering/op_lowering.hpp"
#include "backends/subleq/lowering/op_verifier.hpp"

namespace tests {
namespace tt = jh::test::tiny_test;
namespace o = facio::compiler::backends::subleq_target::op_ir;
namespace backend = facio::compiler::backends::subleq_target;

void direct_mid_assignment() {
    auto mid = subleq::tests::fixtures::mid_sum();
    auto lowered = backend::OpLowering::lower(mid);
    tt::expect(bool(lowered), "hand-built Mid IR lowers independently of High-to-Mid stage");
    if (!lowered) return;
    tt::expect(bool(backend::OpVerifier{}.verify(*lowered)), "result satisfies OpIR verifier");
    std::size_t locate = lowered->operations.size(), check = locate, rhs = locate,
                prepare = locate, commit = locate, publish = locate;
    for (std::size_t i = 0; i < lowered->operations.size(); ++i) {
        const auto& node = lowered->operations[i].node;
        if (std::holds_alternative<o::LocateRoot>(node)) locate = i;
        if (std::holds_alternative<o::CheckDisjoint>(node)) check = i;
        if (std::holds_alternative<o::Binary>(node)) rhs = i;
        if (std::holds_alternative<o::PrepareValue>(node)) prepare = i;
        if (std::holds_alternative<o::Commit>(node)) commit = i;
        if (std::holds_alternative<o::Present>(node)) publish = i;
    }
    tt::expect(locate < check && check < rhs && rhs < prepare &&
               prepare < commit && commit < publish,
               "Mid assignment expands into ordered location, check, value, prepare and commit ops");
}

void invalid_mid_reference() {
    auto mid = subleq::tests::fixtures::mid_sum();
    mid.code[0].operand = 999;
    auto lowered = backend::OpLowering::lower(mid);
    tt::expect(!lowered && lowered.error() == facio::compiler::CompileError::invalid_semantic_ast,
               "invalid Mid statement reference is an explicit lowering error");
}

void direct_mid_short_circuit() {
    auto mid = subleq::tests::fixtures::mid_sum();
    auto& values = mid.typed.values;
    values.push_back({facio::compiler::domain::typed_ir::Boolean{false}, 1,
        facio::compiler::domain::typed_ir::ConstState::known, 0, {}, true, false, {1, 2}});
    values.push_back({facio::compiler::domain::typed_ir::Integer{"1"}, 0,
        facio::compiler::domain::typed_ir::ConstState::known, 1, {}, true, false, {6, 7}});
    values.push_back({facio::compiler::domain::typed_ir::Binary{
        facio::compiler::domain::typed_ir::BinaryOp::logical_and, 3, 4}, 1,
        facio::compiler::domain::typed_ir::ConstState::known, 0, {}, true, false, {1, 7}});
    mid.code = {{facio::compiler::domain::mid_ir::Op::branch_false, 5, 0, {1, 7}},
                {facio::compiler::domain::mid_ir::Op::present, 0, 0, {8, 17}},
                {facio::compiler::domain::mid_ir::Op::halt, 0, 0, {17, 17}}};
    mid.code_scopes.resize(mid.code.size());
    mid.code[0].target = 2;
    auto blocks = facio::compiler::implementations::MidControlFlow::derive(mid);
    tt::expect(bool(blocks), "short-circuit fixture has a valid control graph");
    if (!blocks) return;
    mid.blocks = std::move(*blocks);
    auto lowered = backend::OpLowering::lower(mid);
    tt::expect(bool(lowered) && bool(backend::OpVerifier{}.verify(*lowered)),
               "hand-built Mid condition with logical-and lowers to valid OpIR");
    if (!lowered) return;
    std::size_t branches = 0;
    bool normalized = false;
    for (const auto& operation : lowered->operations) {
        branches += std::holds_alternative<o::BranchFalse>(operation.node);
        normalized |= std::holds_alternative<o::NormalizeBool>(operation.node);
    }
    tt::expect(branches >= 2 && normalized,
               "logical-and has its own short-circuit branch before the enclosing if branch");
}
}

template<> struct jh::test::tiny_test::test<"direct Mid assignment"> :
    jh::test::tiny_test::test_definition<"direct Mid assignment", &tests::direct_mid_assignment> {};
template<> struct jh::test::tiny_test::test<"invalid Mid reference"> :
    jh::test::tiny_test::test_definition<"invalid Mid reference", &tests::invalid_mid_reference> {};
template<> struct jh::test::tiny_test::test<"direct Mid short circuit"> :
    jh::test::tiny_test::test_definition<"direct Mid short circuit", &tests::direct_mid_short_circuit> {};
template<> struct jh::test::tiny_test::session<"Mid to Op unit"> :
    jh::test::tiny_test::session_definition<"Mid to Op unit",
        jh::test::tiny_test::test<"direct Mid assignment">,
        jh::test::tiny_test::test<"invalid Mid reference">,
        jh::test::tiny_test::test<"direct Mid short circuit">> {};
namespace tests { [[maybe_unused]] const tt::session<"Mid to Op unit"> registered{}; }
