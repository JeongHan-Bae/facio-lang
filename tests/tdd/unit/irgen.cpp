#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>
#include "implementations/ir_generation/generator.hpp"

#include <variant>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace a = facio::compiler::domain::ast;
namespace s = facio::compiler::domain::semantic_ast;
namespace h = facio::compiler::domain::typed_ir;
using facio::compiler::CompileError;
using facio::compiler::implementations::HighIrGenerator;

s::Program valid_fixture() {
    s::Program program;
    program.types.push_back({s::TypeKind::int32, "int"});
    program.types.push_back({s::TypeKind::boolean, "bool"});
    program.symbols.push_back({"x", 0, s::SymbolKind::global, {}, {0, 1}});
    program.syntax.globals.emplace_back(a::VariableDecl{a::Storage::ordinary, {"int", {}},
        "x", {}, {}, {0, 1}});
    program.syntax.expressions.push_back({a::IntLiteral{"3"}, {4, 5}});
    program.expressions.emplace_back(s::Expression{0, {s::ConstState::known, 3}, {}, true, false, {4, 5}});
    program.syntax.places.push_back({"x", {}, {2, 3}});
    program.places.emplace_back(s::Place{0, 0, true, false, {2, 3}});
    program.syntax.statements.push_back({a::Assignment{a::PlaceId{0}, a::AssignOp::replace,
        a::ExprId{0}}, {2, 6}});
    program.statements.emplace_back(s::Statement{false, false, false, {2, 6}});
    program.syntax.entry.push_back(a::StmtId{0});
    return program;
}

void direct_mapping() {
    const auto source = valid_fixture();
    const auto result = HighIrGenerator{}.generate(source);
    tt::expect(bool(result), "valid typed AST maps to high IR");
    if (!result) return;
    tt::expect(result->values.size() == 1 && result->places.size() == 1 &&
               result->statements.size() == 1 && result->entry.size() == 1,
               "one source expression, place and statement map one-to-one");
    if (result->values.empty() || result->statements.empty()) return;
    tt::expect(std::holds_alternative<h::Integer>(result->values[0].node) &&
               result->values[0].constant_state == h::ConstState::known &&
               result->values[0].source.begin == 4, "literal fact and source survive mapping");
    tt::expect(std::holds_alternative<h::Assign>(result->statements[0].node) &&
               result->statements[0].commit == h::CommitPolicy::validate_then_commit &&
               result->statements[0].evaluation.locate_targets_first == std::vector<h::PlaceId>{0} &&
               result->statements[0].evaluation.evaluate_values_second == std::vector<h::ExprId>{0},
               "assignment has atomic commit contract");
    tt::expect(result->entry_exit == h::ExitKind::halt && result->procedure_exit == h::ExitKind::return_void,
               "natural EOF and procedure fallthrough are explicit IR exits");
}

void malformed_semantic_input() {
    auto source = valid_fixture();
    source.expressions.clear();
    const auto result = HighIrGenerator{}.generate(source);
    tt::expect(!result && result.error() == CompileError::invalid_semantic_ast,
               "incomplete typed facts do not silently generate IR");
}
}

template<> struct jh::test::tiny_test::test<"irgen direct mapping"> :
    jh::test::tiny_test::test_definition<"irgen direct mapping", &tests::direct_mapping> {};
template<> struct jh::test::tiny_test::test<"irgen malformed input"> :
    jh::test::tiny_test::test_definition<"irgen malformed input", &tests::malformed_semantic_input> {};
template<> struct jh::test::tiny_test::session<"IRGen unit"> :
    jh::test::tiny_test::session_definition<"IRGen unit",
        jh::test::tiny_test::test<"irgen direct mapping">,
        jh::test::tiny_test::test<"irgen malformed input">> {};
namespace tests { [[maybe_unused]] const tt::session<"IRGen unit"> registered{}; }
