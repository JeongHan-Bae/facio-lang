#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include "adapters/flex_bison/flex_scanner.hpp"
#include "adapters/flex_bison/bison_parser.hpp"
#include "implementations/template_resolution/dependent_graph.hpp"
#include "implementations/semantic_ast/builder.hpp"
#include "implementations/ir_generation/semantic_compactor.hpp"
#include "implementations/ir_generation/generator.hpp"

#include <algorithm>
#include <optional>
#include <string_view>
#include <utility>
#include <variant>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace a = facio::compiler::domain::ast;
namespace impl = facio::compiler::implementations;

void only_reachable_semantic_facts_enter_high_ir() {
    constexpr std::string_view source =
        "template<int N> requires (N > 0) struct Choice { int x; }; "
        "Choice<3> value; value = Choice<3> { x: 7 };";
    auto scanned = facio::compiler::adapters::FlexScanner::scan(source);
    if (!scanned) { tt::expect(false, "semantic compaction source scans"); return; }
    auto parsed = facio::compiler::adapters::BisonParser::parse(*scanned);
    if (!parsed) { tt::expect(false, "semantic compaction source parses"); return; }
    auto graph = impl::DependentGraphCollector::collect(*parsed);
    if (!graph) { tt::expect(false, "semantic dependency graph collects"); return; }
    auto semantic = impl::SemanticAstBuilder::build(std::move(*parsed), 4096, &*graph);
    if (!semantic) { tt::expect(false, "semantic compaction source binds"); return; }
    const auto original_values = semantic->syntax.expressions.size();
    semantic->syntax.expressions.push_back({a::Name{"unused"}, {}});
    semantic->expressions.emplace_back(std::nullopt);
    auto compacted = impl::SemanticAstCompactor::compact(*semantic);
    tt::expect(compacted && compacted->syntax.templates.empty() &&
               compacted->expressions.size() == compacted->syntax.expressions.size() &&
               compacted->expressions.size() < original_values &&
               std::ranges::all_of(compacted->expressions,
                   [](const auto& fact) { return fact.has_value(); }),
               "template predicates and unrelated unbound AST facts do not reach High IR");
    if (!compacted) return;
    auto high = impl::HighIrGenerator::generate(*compacted);
    tt::expect(bool(high), "remapped concrete semantic facts generate ordinary High IR");
}

void reachable_missing_fact_is_an_error() {
    auto scanned = facio::compiler::adapters::FlexScanner::scan("int value = 3;");
    if (!scanned) { tt::expect(false, "missing-fact source scans"); return; }
    auto parsed = facio::compiler::adapters::BisonParser::parse(*scanned);
    if (!parsed) { tt::expect(false, "missing-fact source parses"); return; }
    auto semantic = impl::SemanticAstBuilder::build(std::move(*parsed));
    if (!semantic) { tt::expect(false, "missing-fact source binds"); return; }
    const auto initializer = std::get<a::VariableDecl>(semantic->syntax.globals.front()).initializer;
    if (!initializer) { tt::expect(false, "initializer is retained"); return; }
    semantic->expressions[*initializer].reset();
    const auto rejected = impl::SemanticAstCompactor::compact(*semantic);
    tt::expect(!rejected && rejected.error() ==
               facio::compiler::CompileError::invalid_semantic_ast,
               "a reachable missing fact cannot be erased with a template definition");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"semantic AST live facts"> :
    jh::test::tiny_test::test_definition<"semantic AST live facts",
        &tests::only_reachable_semantic_facts_enter_high_ir> {};
template<> struct jh::test::tiny_test::test<"semantic AST missing fact"> :
    jh::test::tiny_test::test_definition<"semantic AST missing fact",
        &tests::reachable_missing_fact_is_an_error> {};
template<> struct jh::test::tiny_test::session<"semantic AST compaction"> :
    jh::test::tiny_test::session_definition<"semantic AST compaction",
        jh::test::tiny_test::test<"semantic AST live facts">,
        jh::test::tiny_test::test<"semantic AST missing fact">> {};
namespace tests { [[maybe_unused]] const tt::session<"semantic AST compaction"> registered{}; }
