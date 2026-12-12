#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>
#include "adapters/flex_bison/flex_scanner.hpp"
#include "adapters/flex_bison/scanner_codes.hpp"

#include <array>
#include <climits>
#include <string>

namespace tests {
namespace tt = jh::test::tiny_test;
using facio::compiler::adapters::FlexScanner;
using facio::compiler::domain::TokenKind;

void all_keywords_and_prefixes() {
    constexpr std::array words{
        std::pair{"int", TokenKind::int_kw}, std::pair{"bool", TokenKind::bool_kw},
        std::pair{"const", TokenKind::const_kw}, std::pair{"input", TokenKind::input_kw},
        std::pair{"output", TokenKind::output_kw}, std::pair{"struct", TokenKind::struct_kw},
        std::pair{"procedure", TokenKind::procedure_kw}, std::pair{"if", TokenKind::if_kw},
        std::pair{"else", TokenKind::else_kw}, std::pair{"while", TokenKind::while_kw},
        std::pair{"for", TokenKind::for_kw},
        std::pair{"return", TokenKind::return_kw}, std::pair{"break", TokenKind::break_kw},
        std::pair{"continue", TokenKind::continue_kw}, std::pair{"unpack", TokenKind::unpack_kw},
        std::pair{"true", TokenKind::true_kw}, std::pair{"false", TokenKind::false_kw},
        std::pair{"present", TokenKind::present_kw}, std::pair{"yield", TokenKind::yield_kw},
        std::pair{"halt", TokenKind::halt_kw}, std::pair{"wait_input", TokenKind::wait_input_kw},
        std::pair{"trap", TokenKind::trap_kw},
    };
    std::string source;
    for (const auto& [word, kind] : words) {
        source += word;
        source += ' ';
        source += word;
        source += "_next ";
    }
    const auto result = FlexScanner::scan(source);
    tt::expect(bool(result), "keyword corpus scans");
    if (!result) return;
    tt::expect(result->size() == words.size() * 2 + 1, "all keywords and prefixed identifiers retained");
    if (result->size() != words.size() * 2 + 1) return;
    for (std::size_t i = 0; i < words.size(); ++i) {
        tt::expect((*result)[i * 2].kind == words[i].second, "exact keyword kind");
        tt::expect((*result)[i * 2 + 1].kind == TokenKind::identifier, "keyword prefix is identifier");
    }
}

void bytes_comments_and_spans() {
    const std::string source = "\r\n// ignored\r\n  x+=01;\t// trailing\n\xff";
    const auto result = FlexScanner::scan(source);
    tt::expect(bool(result), "byte corpus scans to tokens");
    if (!result) return;
    constexpr TokenKind expected[]{TokenKind::identifier, TokenKind::plus_assign,
        TokenKind::decimal, TokenKind::decimal, TokenKind::semicolon, TokenKind::invalid, TokenKind::end};
    tt::expect(result->size() == std::size(expected), "comments and whitespace disappear");
    if (result->size() != std::size(expected)) return;
    for (std::size_t i = 0; i < std::size(expected); ++i)
        tt::expect((*result)[i].kind == expected[i], "byte corpus token kind");
    for (std::size_t i = 0; i + 1 < result->size(); ++i) {
        const auto& token = (*result)[i];
        tt::expect(token.source.end >= token.source.begin && token.source.end <= source.size(),
                   "token span is in source");
        tt::expect(token.lexeme == std::string_view(source).substr(token.source.begin,
                   token.source.end - token.source.begin), "lexeme equals half-open source slice");
    }
    tt::expect((*result)[2].lexeme == "0" && (*result)[3].lexeme == "1", "01 is two decimal tokens");
    tt::expect((*result)[5].source.begin == source.size() - 1, "invalid byte offset retained");
}

void size_gate_and_recovery() {
    using facio::compiler::adapters::scanner_source_size_supported;
    tt::expect(scanner_source_size_supported(0) && scanner_source_size_supported(INT_MAX),
               "inclusive Flex input bound");
    tt::expect(!scanner_source_size_supported(static_cast<std::size_t>(INT_MAX) + 1),
               "oversize source rejected before Flex allocation");
    const auto empty = FlexScanner::scan("");
    const auto bad = FlexScanner::scan("@ & |");
    const auto good = FlexScanner::scan("halt();");
    tt::expect(empty && empty->size() == 1 && empty->front().kind == TokenKind::end,
               "empty input has EOF token");
    tt::expect(bad && bad->size() == 4 && (*bad)[0].kind == TokenKind::invalid &&
               (*bad)[1].kind == TokenKind::invalid && (*bad)[2].kind == TokenKind::invalid,
               "illegal ASCII characters preserved as invalid tokens");
    tt::expect(good && good->size() == 5 && good->front().source.begin == 0 &&
               good->front().kind == TokenKind::halt_kw, "scan recovers after invalid source");
}
}

template<> struct jh::test::tiny_test::test<"all scanner keywords"> :
    jh::test::tiny_test::test_definition<"all scanner keywords", &tests::all_keywords_and_prefixes> {};
template<> struct jh::test::tiny_test::test<"scanner byte boundaries"> :
    jh::test::tiny_test::test_definition<"scanner byte boundaries", &tests::bytes_comments_and_spans> {};
template<> struct jh::test::tiny_test::test<"scanner size and recovery"> :
    jh::test::tiny_test::test_definition<"scanner size and recovery", &tests::size_gate_and_recovery> {};
template<> struct jh::test::tiny_test::session<"scanner robustness"> :
    jh::test::tiny_test::session_definition<"scanner robustness",
        jh::test::tiny_test::test<"all scanner keywords">,
        jh::test::tiny_test::test<"scanner byte boundaries">,
        jh::test::tiny_test::test<"scanner size and recovery">> {};
namespace tests { [[maybe_unused]] const tt::session<"scanner robustness"> registered{}; }
