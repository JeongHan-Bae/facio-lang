#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include "adapters/flex_bison/flex_scanner.hpp"
#include "adapters/flex_bison/bison_parser.hpp"
#include <facio/compiler/compiler.hpp>

#include <string_view>
#include <iterator>
#include <variant>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace a = facio::compiler::domain::ast;

void runtime_output_mode_and_actual_span() {
    constexpr std::string_view source =
        "output int slots[2]; input int i; "
        "procedure copy(int value, into int destination) { destination = value; return; } "
        "copy(7, slots[i]);";
    auto scanned = facio::compiler::adapters::FlexScanner::scan(source);
    tt::expect(scanned.has_value(), "scanner accepts reserved into spelling");
    if (!scanned) return;
    auto parsed = facio::compiler::adapters::BisonParser::parse(*scanned);
    tt::expect(parsed && parsed->procedures.size() == 1 && parsed->entry.size() == 1,
               "runtime procedure and call parse from real source");
    if (!parsed || parsed->procedures.empty() || parsed->entry.empty()) return;
    const auto& procedure = parsed->procedures.front();
    tt::expect(procedure.parameters.size() == 2 &&
               procedure.parameters[0].mode == a::ParameterMode::value &&
               procedure.parameters[1].mode == a::ParameterMode::into,
               "raw AST retains ordered value and write-only parameter modes");
    const auto& body = parsed->blocks[procedure.body];
    tt::expect(!body.statements.empty() &&
               std::holds_alternative<a::Return>(parsed->statements[body.statements.back()].node) &&
               !std::get<a::Return>(parsed->statements[body.statements.back()].node).value,
               "bare procedure return remains a distinct AST node");
    const auto* call = std::get_if<a::Call>(&parsed->statements[parsed->entry.front()].node);
    tt::expect(call && call->arguments.size() == 2 &&
               std::holds_alternative<a::IndexAccess>(parsed->expressions[call->arguments[1]].node) &&
               parsed->expressions[call->arguments[1]].source.end >
                   parsed->expressions[call->arguments[1]].source.begin,
               "actual place candidate keeps its indexed expression and source span");
}

void reserved_words_are_not_user_names() {
    constexpr std::string_view invalid[] = {
        "struct into { int x; };",
        "int into;",
        "procedure p(int into) {}",
        "struct S { int present; };",
        "int present;",
        "procedure trap() {}",
        "int template;",
        "int requires;",
        "procedure p() { int trap; }",
        "consteval function int f(int present) { return 1; }",
        "struct S { int into; };",
        "const int halt = 1;",
        "input int wait_input;",
    };
    constexpr std::string_view names[] = {
        "into", "into", "into", "present", "present", "trap", "template", "requires",
        "trap", "present", "into", "halt", "wait_input",
    };
    for (std::size_t i = 0; i < std::size(invalid); ++i) {
        const auto result = facio::compiler::compile(invalid[i]);
        tt::expect(!result && result.error().code == facio::compiler::CompileError::syntax &&
                   result.error().origin.begin == invalid[i].find(names[i]) &&
                   result.error().origin.end > result.error().origin.begin,
                   "reserved declaration name is rejected at its token");
    }

    const auto accepted = facio::compiler::compile("int into_value; into_value = 1;");
    tt::expect(bool(accepted), "complete-spelling lookup keeps into_value ordinary");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"into syntax and spans"> :
    jh::test::tiny_test::test_definition<"into syntax and spans",
        &tests::runtime_output_mode_and_actual_span> {};
template<> struct jh::test::tiny_test::test<"reserved declaration names"> :
    jh::test::tiny_test::test_definition<"reserved declaration names",
        &tests::reserved_words_are_not_user_names> {};
template<> struct jh::test::tiny_test::session<"into syntax unit"> :
    jh::test::tiny_test::session_definition<"into syntax unit",
        jh::test::tiny_test::test<"into syntax and spans">,
        jh::test::tiny_test::test<"reserved declaration names">> {};
namespace tests { [[maybe_unused]] const tt::session<"into syntax unit"> registered{}; }
