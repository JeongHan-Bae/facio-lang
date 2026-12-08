#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include "adapters/flex_bison/flex_scanner.hpp"
#include "adapters/flex_bison/bison_parser.hpp"

#include <string_view>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace ast = facio::compiler::domain::ast;

auto parse(std::string_view source) {
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    if (!tokens) return facio::compiler::ports::ParseResult{
        facio::compiler::CompileFailure{tokens.error(), {}, {}}};
    return facio::compiler::adapters::BisonParser::parse(*tokens);
}

void top_level_declaration_kinds_keep_source_order() {
    constexpr std::string_view source =
        "procedure first() { second(); result = 10; } "
        "struct Result { int value; }; int result; "
        "procedure second() { } first();";
    const auto program = parse(source);
    tt::expect(bool(program), "top-level procedure, struct and global declarations may be mixed");
    if (!program) return;
    tt::expect(program->procedures.size() == 2 && program->globals.size() == 2 &&
               program->entry.size() == 1 && program->top_level_items.size() == 5 &&
               program->top_level_items[0].kind == ast::TopLevelKind::procedure &&
               program->top_level_items[1].kind == ast::TopLevelKind::global &&
               program->top_level_items[2].kind == ast::TopLevelKind::global &&
               program->top_level_items[3].kind == ast::TopLevelKind::procedure &&
               program->top_level_items[4].kind == ast::TopLevelKind::statement &&
               program->top_level_items[1].source.begin == source.find("struct Result"),
               "raw AST keeps declaration kinds and original top-level order");
}

void declaration_regions_end_at_the_first_statement() {
    constexpr std::string_view top_source = "int a; a = 1; int b;";
    const auto top = parse(top_source);
    tt::expect(!top && top.error().code == facio::compiler::CompileError::syntax &&
               top.error().origin.begin == top_source.find("int b;"),
               "a global declaration after entry execution is a syntax error");

    constexpr std::string_view local_source = "procedure p() { int a; a = 1; int b; }";
    const auto local = parse(local_source);
    tt::expect(!local && local.error().code == facio::compiler::CompileError::syntax &&
               local.error().origin.begin == local_source.find("int b;"),
               "a local declaration after a statement is a syntax error");

    const auto nested = parse("procedure p() { { int a; a = 1; int b; } }");
    tt::expect(!nested && nested.error().code == facio::compiler::CompileError::syntax,
               "nested Blocks independently enforce declaration-first grammar");

    const auto valid = parse("procedure p() { int a = 10; int b = a + 5; a = 20; }");
    tt::expect(valid && valid->blocks[valid->procedures[0].body].declarations.size() == 2 &&
               valid->blocks[valid->procedures[0].body].statements.size() == 1,
               "multiple initialized locals precede the executable region");

    const auto reserved = parse("procedure p() { int into; }");
    tt::expect(!reserved && reserved.error().code == facio::compiler::CompileError::syntax,
               "a reserved keyword remains unavailable as a local name");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"top-level declaration order"> :
    jh::test::tiny_test::test_definition<"top-level declaration order",
        &tests::top_level_declaration_kinds_keep_source_order> {};
template<> struct jh::test::tiny_test::test<"declaration region grammar"> :
    jh::test::tiny_test::test_definition<"declaration region grammar",
        &tests::declaration_regions_end_at_the_first_statement> {};
template<> struct jh::test::tiny_test::session<"declaration grammar"> :
    jh::test::tiny_test::session_definition<"declaration grammar",
        jh::test::tiny_test::test<"top-level declaration order">,
        jh::test::tiny_test::test<"declaration region grammar">> {};
namespace tests { [[maybe_unused]] const tt::session<"declaration grammar"> registered{}; }
