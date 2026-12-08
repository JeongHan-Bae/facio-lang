#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include "adapters/flex_bison/flex_scanner.hpp"
#include "adapters/flex_bison/bison_parser.hpp"

#include <string_view>
#include <variant>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace a = facio::compiler::domain::ast;

auto parse(std::string_view source) {
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    if (!tokens) return facio::compiler::ports::ParseResult{
        facio::compiler::CompileFailure{tokens.error(), {}, {}}};
    return facio::compiler::adapters::BisonParser::parse(*tokens);
}

void empty_braces_have_a_distinct_ast_node() {
    const auto parsed = parse(
        "struct Pair { int x; int y; }; "
        "int number = {}; bool flag = {}; Pair pair = {}; int values[2] = {}; "
        "Pair explicit_pair = {x: 1, y: {}}; int explicit_values[2] = [1, 2];");
    tt::expect(parsed && parsed->globals.size() == 7,
               "all primitive and aggregate brace forms parse");
    if (!parsed || parsed->globals.size() != 7) return;
    for (std::size_t index = 1; index <= 4; ++index) {
        const auto* variable = std::get_if<a::VariableDecl>(&parsed->globals[index]);
        tt::expect(variable && variable->initializer &&
                   std::holds_alternative<a::ZeroInitializer>(
                       parsed->expressions[*variable->initializer].node),
                   "empty braces remain a ZeroInitializer regardless of declared type");
    }
    const auto* named = std::get_if<a::VariableDecl>(&parsed->globals[5]);
    const auto* positional = std::get_if<a::VariableDecl>(&parsed->globals[6]);
    tt::expect(named && named->initializer &&
               std::get_if<a::BraceInitializer>(&parsed->expressions[*named->initializer].node) &&
               positional && positional->initializer &&
               std::get_if<a::ArrayList>(&parsed->expressions[*positional->initializer].node),
               "named record braces coexist with the preserved square-bracket array list");
}

void primitive_cardinality_is_a_parser_error() {
    const auto too_many = parse("int value = {1, 2};");
    tt::expect(!too_many &&
               too_many.error().code == facio::compiler::CompileError::syntax,
               "a primitive cannot have two braced elements");
    const auto nested = parse("int value = {{1}};");
    tt::expect(!nested && nested.error().code == facio::compiler::CompileError::syntax,
               "nested primitive braces are syntactically invalid");
    const auto nested_field = parse(
        "struct Pair { int x; int y; }; Pair value = {x: {{1}}, y: 0};");
    tt::expect(!nested_field &&
               nested_field.error().code == facio::compiler::CompileError::syntax,
               "nested primitive braces are rejected inside a named struct field");
    const auto nested_array = parse("int values[2] = [1, {{2}}];");
    tt::expect(!nested_array &&
               nested_array.error().code == facio::compiler::CompileError::syntax,
               "nested primitive braces are rejected inside a fixed-array element");
    const auto wrong_array_delimiter = parse("int values[2] = {1, 2};");
    tt::expect(!wrong_array_delimiter &&
               wrong_array_delimiter.error().code == facio::compiler::CompileError::syntax,
               "a nonempty array preserves square-bracket initializer grammar");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"zero initializer AST"> :
    jh::test::tiny_test::test_definition<"zero initializer AST",
        &tests::empty_braces_have_a_distinct_ast_node> {};
template<> struct jh::test::tiny_test::test<"primitive brace cardinality"> :
    jh::test::tiny_test::test_definition<"primitive brace cardinality",
        &tests::primitive_cardinality_is_a_parser_error> {};
template<> struct jh::test::tiny_test::session<"initialization syntax"> :
    jh::test::tiny_test::session_definition<"initialization syntax",
        jh::test::tiny_test::test<"zero initializer AST">,
        jh::test::tiny_test::test<"primitive brace cardinality">> {};
namespace tests { [[maybe_unused]] const tt::session<"initialization syntax"> registered{}; }
