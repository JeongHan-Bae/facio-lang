#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include "implementations/ir_generation/pruner.hpp"

#include <optional>
#include <utility>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace h = facio::compiler::domain::typed_ir;

h::Program source() {
    h::Program program;
    program.types = {{h::TypeKind::int32, "int", 0, 0, {}, {}},
                     {h::TypeKind::boolean, "bool", 0, 0, {}, {}}};
    program.symbols = {{"N", 0, h::SymbolKind::constant, false, 0, {},
                        std::nullopt, true},
                       {"result", 0, h::SymbolKind::global, false, 0, {}}};
    program.values = {
        {h::Read{0}, 0, h::ConstState::unknown, 0, {}, true, false, {}},
        {h::Integer{"2"}, 0, h::ConstState::known, 2, {}, true, false, {}},
        {h::Read{1}, 0, h::ConstState::unknown, 0, {}, false, false, {}},
        {h::Binary{h::BinaryOp::add, 1, 2}, 0,
         h::ConstState::unknown, 0, {}, false, false, {}}
    };
    program.globals.push_back({1, std::nullopt, 3, {}});
    return program;
}

void dead_template_values_and_symbols_are_removed() {
    auto pruned = facio::compiler::implementations::HighIrPruner::prune(source());
    tt::expect(pruned && pruned->values.size() == 3 &&
               pruned->symbols.size() == 1 &&
               pruned->symbols.front().name == "result",
               "only the unreferenced template predicate and formal are removed");
    if (!pruned) return;
    const auto* binary = std::get_if<h::Binary>(&pruned->values[2].node);
    const auto* read = std::get_if<h::Read>(&pruned->values[1].node);
    tt::expect(binary && binary->left == 0 && binary->right == 1 &&
               read && read->symbol == 0 &&
               pruned->globals.front().symbol == 0 &&
               pruned->globals.front().initializer == 2,
               "all live expression and symbol references are remapped coherently");
}

void reachable_invalid_reference_is_rejected() {
    auto invalid = source();
    std::get<h::Binary>(invalid.values[3].node).right = 99;
    const auto rejected = facio::compiler::implementations::HighIrPruner::prune(
        std::move(invalid));
    tt::expect(!rejected && rejected.error() ==
               facio::compiler::CompileError::invalid_semantic_ast,
               "a reachable malformed value cannot be pruned away as dead metadata");
}

void unreachable_dependent_types_are_removed() {
    auto program = source();
    program.types.push_back({h::TypeKind::array, {}, 0, 1, {}, {}});
    program.types.push_back({h::TypeKind::array, {}, 0, 2, {}, {}});
    program.types.push_back({h::TypeKind::record, "Pair", 0, 0,
        {{"values", 3, {}}}, {}});
    program.symbols[1].type = 4;
    program.values[2].type = 4;
    program.values[3].type = 4;
    auto pruned = facio::compiler::implementations::HighIrPruner::prune(
        std::move(program));
    tt::expect(pruned && pruned->types.size() == 4 &&
               pruned->types[2].kind == h::TypeKind::array &&
               pruned->types[2].length == 2 &&
               pruned->types[3].fields.front().type == 2 &&
               pruned->symbols.front().type == 3 &&
               pruned->values[1].type == 3,
               "definition-only types disappear and every surviving type ID is remapped");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"high IR live remapping"> :
    jh::test::tiny_test::test_definition<"high IR live remapping",
        &tests::dead_template_values_and_symbols_are_removed> {};
template<> struct jh::test::tiny_test::test<"high IR invalid reference"> :
    jh::test::tiny_test::test_definition<"high IR invalid reference",
        &tests::reachable_invalid_reference_is_rejected> {};
template<> struct jh::test::tiny_test::test<"high IR type pruning"> :
    jh::test::tiny_test::test_definition<"high IR type pruning",
        &tests::unreachable_dependent_types_are_removed> {};
template<> struct jh::test::tiny_test::session<"high IR pruning"> :
    jh::test::tiny_test::session_definition<"high IR pruning",
        jh::test::tiny_test::test<"high IR live remapping">,
        jh::test::tiny_test::test<"high IR invalid reference">,
        jh::test::tiny_test::test<"high IR type pruning">> {};
namespace tests { [[maybe_unused]] const tt::session<"high IR pruning"> registered{}; }
