#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include "adapters/flex_bison/flex_scanner.hpp"
#include "adapters/flex_bison/bison_parser.hpp"
#include "implementations/template_resolution/dependent_graph.hpp"

#include <algorithm>
#include <string_view>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace impl = facio::compiler::implementations;

void candidate_sets_and_projections_keep_source_sites() {
    constexpr std::string_view source =
        "template<int N> requires (N > 0) struct Choice { int positive; }; "
        "template<int M> requires (M <= 0) struct Choice { bool negative; }; "
        "struct Outer { Choice<2> member; }; Choice<2> value; output int result; "
        "result = value.positive;";
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    if (!tokens) { tt::expect(false, "dependent graph source scans"); return; }
    auto syntax = facio::compiler::adapters::BisonParser::parse(*tokens);
    if (!syntax) { tt::expect(false, "dependent graph source parses"); return; }
    auto graph = impl::DependentGraphCollector::collect(*syntax);
    tt::expect(bool(graph), "private dependency metadata collects without evaluation");
    if (!graph) return;
    const auto choice_uses = std::ranges::count_if(graph->uses, [](const auto& use) {
        return use.kind == impl::DependentGraph::UseKind::type && use.name == "Choice";
    });
    tt::expect(graph->candidates.size() == 2 && choice_uses == 2 &&
               graph->candidates[0].predicate && graph->candidates[1].predicate &&
               graph->projections.size() == 1 &&
               graph->projections[0].field == "positive" &&
               graph->projections[0].source.begin == source.find("value.positive"),
               "candidate IDs, unresolved type uses and field projection keep their source origins");
    for (const auto& use : graph->uses)
        if (use.name == "Choice")
            tt::expect(use.candidates.size() == 2 && use.arguments.size() == 1,
                       "each type use retains the complete same-name candidate set");
}

void nested_value_arguments_record_obligation_edges() {
    constexpr std::string_view source =
        "template<int N> consteval function int identity() { return N; } "
        "template<int N> struct Fixed { int raw; }; "
        "Fixed<identity<2>()> value;";
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    if (!tokens) { tt::expect(false, "nested template source scans"); return; }
    auto syntax = facio::compiler::adapters::BisonParser::parse(*tokens);
    if (!syntax) { tt::expect(false, "nested template source parses"); return; }
    auto graph = impl::DependentGraphCollector::collect(*syntax);
    if (!graph) { tt::expect(false, "nested dependency graph collects"); return; }
    const auto nested = std::ranges::find_if(graph->edges, [&](const auto& edge) {
        return edge.from_kind == impl::DependentGraph::NodeKind::use &&
               edge.to_kind == impl::DependentGraph::NodeKind::use &&
               graph->uses[edge.from].name == "Fixed" &&
               graph->uses[edge.to].name == "identity";
    });
    tt::expect(nested != graph->edges.end() &&
               nested->source.begin == source.find("identity<2>()"),
               "a nested compile-time call is a source-located prerequisite of the outer type use");
}

void candidate_owned_types_and_modes_are_dependencies() {
    constexpr std::string_view source =
        "template<int N> struct Fixed { int raw; }; "
        "template<int M> procedure copy(Fixed<M> value, into Fixed<M> dst) { dst = value; } "
        "Fixed<2> result; copy<2>(result, result);";
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    if (!tokens) { tt::expect(false, "callable dependency source scans"); return; }
    auto syntax = facio::compiler::adapters::BisonParser::parse(*tokens);
    if (!syntax) { tt::expect(false, "callable dependency source parses"); return; }
    auto graph = impl::DependentGraphCollector::collect(*syntax);
    if (!graph) { tt::expect(false, "callable dependency graph collects"); return; }
    const auto procedure = std::ranges::find_if(graph->candidates, [](const auto& candidate) {
        return candidate.kind == impl::DependentGraph::Kind::procedure && candidate.name == "copy";
    });
    tt::expect(procedure != graph->candidates.end() &&
               procedure->signature_types.size() == 2 &&
               procedure->parameter_modes.size() == 2 &&
               procedure->parameter_modes[1] == facio::compiler::domain::ast::ParameterMode::into,
               "candidate metadata retains ordinary parameter types and output modes");
    const auto owned = std::ranges::count_if(graph->edges, [&](const auto& edge) {
        return edge.from_kind == impl::DependentGraph::NodeKind::candidate &&
               edge.to_kind == impl::DependentGraph::NodeKind::use &&
               graph->candidates[edge.from].name == "copy" &&
               graph->uses[edge.to].name == "Fixed";
    });
    tt::expect(owned == 2,
               "each dependent signature type has a source-located candidate prerequisite");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"dependent candidates and fields"> :
    jh::test::tiny_test::test_definition<"dependent candidates and fields",
        &tests::candidate_sets_and_projections_keep_source_sites> {};
template<> struct jh::test::tiny_test::test<"dependent nested argument edges"> :
    jh::test::tiny_test::test_definition<"dependent nested argument edges",
        &tests::nested_value_arguments_record_obligation_edges> {};
template<> struct jh::test::tiny_test::test<"dependent callable signature"> :
    jh::test::tiny_test::test_definition<"dependent callable signature",
        &tests::candidate_owned_types_and_modes_are_dependencies> {};
template<> struct jh::test::tiny_test::session<"private dependent graph"> :
    jh::test::tiny_test::session_definition<"private dependent graph",
        jh::test::tiny_test::test<"dependent candidates and fields">,
        jh::test::tiny_test::test<"dependent nested argument edges">,
        jh::test::tiny_test::test<"dependent callable signature">> {};
namespace tests { [[maybe_unused]] const tt::session<"private dependent graph"> registered{}; }
