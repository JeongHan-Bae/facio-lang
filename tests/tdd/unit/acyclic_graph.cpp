#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include "implementations/graph/acyclicity.hpp"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace g = facio::compiler::implementations::graph;

void witness_paths() {
    const std::vector<g::Edge> edges{
        {0, 1, {1, 2}}, {1, 2, {3, 4}}, {2, 3, {5, 6}}, {3, 0, {7, 8}},
        {4, 4, {9, 10}}, {5, 6, {11, 12}}, {5, 7, {13, 14}},
        {6, 8, {15, 16}}, {7, 8, {17, 18}},
    };
    const auto found = g::cycles(9, edges);
    tt::expect(found.size() == 2, "four-node cycle and separate self-loop detected");
    if (found.size() != 2) return;
    const auto four = std::ranges::find_if(found,
        [](const g::Witness& witness) { return witness.steps.size() == 4; });
    const auto self = std::ranges::find_if(found,
        [](const g::Witness& witness) { return witness.steps.size() == 1; });
    tt::expect(four != found.end() &&
               four->steps[0].from == 0 && four->steps[0].to == 1 &&
               four->steps[3].from == 3 && four->steps[3].to == 0 &&
               four->steps[3].source.begin == 7,
               "four-node witness contains actual ordered source edges");
    tt::expect(self != found.end() &&
               self->steps[0].from == 4 && self->steps[0].to == 4,
               "self-loop has one-edge witness; diamond remains legal");
}

void long_chain() {
    constexpr std::uint32_t length = 20'000;
    std::vector<g::Edge> edges;
    edges.reserve(length);
    for (std::uint32_t vertex = 0; vertex + 1 < length; ++vertex)
        edges.push_back({vertex, vertex + 1, {vertex, vertex + 1}});
    tt::expect(g::cycles(length, edges).empty(), "long acyclic chain uses no host recursion");
    edges.push_back({length - 1, 0, {length, length + 1}});
    const auto found = g::cycles(length, edges);
    tt::expect(found.size() == 1 && found[0].steps.size() == length &&
               found[0].steps.back().to == found[0].steps.front().from,
               "one closing edge yields a long actual witness");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"Graph witnesses"> :
    jh::test::tiny_test::test_definition<"Graph witnesses", &tests::witness_paths> {};
template<> struct jh::test::tiny_test::test<"Graph long chain"> :
    jh::test::tiny_test::test_definition<"Graph long chain", &tests::long_chain> {};
template<> struct jh::test::tiny_test::session<"acyclic graph"> :
    jh::test::tiny_test::session_definition<"acyclic graph",
        jh::test::tiny_test::test<"Graph witnesses">,
        jh::test::tiny_test::test<"Graph long chain">> {};
namespace tests { [[maybe_unused]] const tt::session<"acyclic graph"> registered{}; }
