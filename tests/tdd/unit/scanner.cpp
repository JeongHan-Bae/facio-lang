#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>
#include "adapters/flex_bison/flex_scanner.hpp"

namespace tests {
namespace tt = jh::test::tiny_test;
using facio::compiler::adapters::FlexScanner;
using facio::compiler::domain::TokenKind;

void longest_match_and_keywords() {
    constexpr std::string_view source = "present presentValue += + -= - <= < >= > == = != ! && ||";
    const auto tokens = FlexScanner::scan(source);
    tt::expect(bool(tokens), "scanner accepts operators");
    if (!tokens) return;
    const auto& t = *tokens;
    tt::expect(t.size() == 17, "sixteen tokens and EOF");
    if (t.size() != 17) return;
    constexpr TokenKind expected[] = {TokenKind::present_kw, TokenKind::identifier,
        TokenKind::plus_assign, TokenKind::plus, TokenKind::minus_assign, TokenKind::minus,
        TokenKind::less_equal, TokenKind::less, TokenKind::greater_equal, TokenKind::greater,
        TokenKind::equal, TokenKind::assign, TokenKind::not_equal, TokenKind::logical_not,
        TokenKind::logical_and, TokenKind::logical_or};
    for (std::size_t i = 0; i < 16; ++i) tt::expect(t[i].kind == expected[i], "longest token match");
    tt::expect(t[1].lexeme == "presentValue", "keyword prefix stays identifier");
}

void source_spans_and_comments() {
    constexpr std::string_view source = "// first\nstruct Frame { int x; }; // end\nfoo_2 0 2147483648 01 @";
    const auto tokens = FlexScanner::scan(source);
    tt::expect(bool(tokens), "scanner returns token sequence");
    if (!tokens) return;
    const auto& t = *tokens;
    tt::expect(t.size() >= 15, "source yields expected token count");
    if (t.size() < 15) return;
    tt::expect(t[0].kind == TokenKind::struct_kw && t[0].source.begin == source.find("struct"),
               "comment skipped and source offset retained");
    tt::expect(t[0].source.end == t[0].source.begin + 6, "span uses half-open range");
    tt::expect(t[8].kind == TokenKind::identifier && t[8].lexeme == "foo_2", "identifier preserved");
    tt::expect(t[9].kind == TokenKind::decimal && t[9].lexeme == "0", "zero literal preserved");
    tt::expect(t[10].kind == TokenKind::decimal && t[10].lexeme == "2147483648", "large digits preserved for semantic validation");
    tt::expect(t[11].kind == TokenKind::decimal && t[12].kind == TokenKind::decimal,
               "leading zero separates decimal tokens");
    tt::expect(t[13].kind == TokenKind::invalid && t[13].lexeme == "@", "invalid character visible");
    tt::expect(t.back().kind == TokenKind::end && t.back().source.end == source.size(), "EOF span");
}

void repeat_scan() {
    const auto a = FlexScanner::scan("halt();");
    const auto b = FlexScanner::scan("yield();");
    tt::expect(a && b && (*a)[0].kind == TokenKind::halt_kw && (*b)[0].kind == TokenKind::yield_kw,
               "scanner state resets between calls");
}

void consteval_keywords_and_prefixes() {
    const auto tokens = FlexScanner::scan("consteval function constevalValue functionName");
    tt::expect(tokens && tokens->size() == 5, "consteval source has four tokens and EOF");
    if (!tokens || tokens->size() != 5) return;
    tt::expect((*tokens)[0].kind == TokenKind::consteval_kw &&
               (*tokens)[1].kind == TokenKind::function_kw,
               "consteval and function are dedicated keywords");
    tt::expect((*tokens)[2].kind == TokenKind::identifier &&
               (*tokens)[3].kind == TokenKind::identifier,
               "keyword prefixes remain ordinary identifiers");
}
}

template<> struct jh::test::tiny_test::test<"scanner longest match"> :
    jh::test::tiny_test::test_definition<"scanner longest match", &tests::longest_match_and_keywords> {};
template<> struct jh::test::tiny_test::test<"scanner spans"> :
    jh::test::tiny_test::test_definition<"scanner spans", &tests::source_spans_and_comments> {};
template<> struct jh::test::tiny_test::test<"scanner repeat"> :
    jh::test::tiny_test::test_definition<"scanner repeat", &tests::repeat_scan> {};
template<> struct jh::test::tiny_test::test<"scanner consteval keywords"> :
    jh::test::tiny_test::test_definition<"scanner consteval keywords", &tests::consteval_keywords_and_prefixes> {};
template<> struct jh::test::tiny_test::session<"scanner unit"> :
    jh::test::tiny_test::session_definition<"scanner unit",
        jh::test::tiny_test::test<"scanner longest match">,
        jh::test::tiny_test::test<"scanner spans">,
        jh::test::tiny_test::test<"scanner repeat">,
        jh::test::tiny_test::test<"scanner consteval keywords">> {};
namespace tests { [[maybe_unused]] const tt::session<"scanner unit"> registered{}; }
