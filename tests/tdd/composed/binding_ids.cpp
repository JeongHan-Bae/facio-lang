#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include "adapters/flex_bison/flex_scanner.hpp"
#include "adapters/flex_bison/bison_parser.hpp"
#include "implementations/semantic_ast/builder.hpp"
#include "implementations/ir_generation/generator.hpp"
#include "implementations/ir_generation/semantic_compactor.hpp"

#include <utility>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace a = facio::compiler::domain::ast;
namespace impl = facio::compiler::implementations;

void declaration_identity_does_not_depend_on_source_span() {
    auto tokens = facio::compiler::adapters::FlexScanner::scan(
        "procedure first(int x) { int y; y = x; } "
        "procedure second(int x) { int y; y = x; }");
    if (!tokens) { tt::expect(false, "binding source scans"); return; }
    auto syntax = facio::compiler::adapters::BisonParser::parse(*tokens);
    if (!syntax) { tt::expect(false, "binding source parses"); return; }
    auto semantic = impl::SemanticAstBuilder::build(std::move(*syntax));
    if (!semantic) { tt::expect(false, "binding source analyzes"); return; }
    tt::expect(semantic->procedures.size() == 2 &&
               semantic->procedures[0].parameter_symbols.size() == 1 &&
               semantic->procedures[1].parameter_symbols.size() == 1,
               "Semantic AST records each parameter SymbolId directly");
    if (semantic->procedures.size() != 2 ||
        semantic->procedures[0].parameter_symbols.size() != 1 ||
        semantic->procedures[1].parameter_symbols.size() != 1) return;
    const auto first_body = semantic->syntax.procedures[0].body;
    const auto second_body = semantic->syntax.procedures[1].body;
    tt::expect(semantic->block_symbols[first_body].size() == 1 &&
               semantic->block_symbols[second_body].size() == 1,
               "Semantic AST records each local declaration SymbolId directly");
    if (semantic->block_symbols[first_body].size() != 1 ||
        semantic->block_symbols[second_body].size() != 1) return;
    const auto first_parameter = semantic->procedures[0].parameter_symbols[0];
    const auto second_parameter = semantic->procedures[1].parameter_symbols[0];
    const auto first_local = semantic->block_symbols[first_body][0];
    const auto second_local = semantic->block_symbols[second_body][0];
    semantic->syntax.procedures[1].parameters[0].source =
        semantic->syntax.procedures[0].parameters[0].source;
    semantic->symbols[second_parameter].source = semantic->symbols[first_parameter].source;
    std::get<a::VariableDecl>(semantic->syntax.blocks[second_body].declarations[0]).source =
        std::get<a::VariableDecl>(semantic->syntax.blocks[first_body].declarations[0]).source;
    semantic->symbols[second_local].source = semantic->symbols[first_local].source;
    auto high = impl::HighIrGenerator::generate(*semantic);
    tt::expect(high && high->procedures.size() == 2 &&
               high->procedures[0].parameters[0] == first_parameter &&
               high->procedures[1].parameters[0] == second_parameter &&
               high->blocks[first_body.value].declarations[0].symbol == first_local &&
               high->blocks[second_body.value].declarations[0].symbol == second_local,
               "High IR uses structural bindings even when cloned source spans collide");
    auto compacted = impl::SemanticAstCompactor::compact(*semantic);
    tt::expect(bool(compacted), "structural bindings survive Semantic AST compaction");
    if (!compacted) return;
    auto compact_high = impl::HighIrGenerator::generate(*compacted);
    tt::expect(compact_high &&
               compact_high->procedures[0].parameters[0] == first_parameter &&
               compact_high->procedures[1].parameters[0] == second_parameter &&
               compact_high->blocks[compact_high->procedures[0].body].declarations[0].symbol == first_local &&
               compact_high->blocks[compact_high->procedures[1].body].declarations[0].symbol == second_local,
               "compaction preserves distinct parameter and local bindings from identical spans");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"structural declaration bindings"> :
    jh::test::tiny_test::test_definition<"structural declaration bindings",
        &tests::declaration_identity_does_not_depend_on_source_span> {};
template<> struct jh::test::tiny_test::session<"declaration binding IDs"> :
    jh::test::tiny_test::session_definition<"declaration binding IDs",
        jh::test::tiny_test::test<"structural declaration bindings">> {};
namespace tests { [[maybe_unused]] const tt::session<"declaration binding IDs"> registered{}; }
