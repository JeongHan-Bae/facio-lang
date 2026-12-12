#pragma once

#include "../../domain/tokens/token.hpp"
#include <climits>
#include <cstddef>
#include <array>
#include <string_view>
#include <utility>

namespace facio::compiler::adapters {

constexpr bool scanner_source_size_supported(std::size_t size) noexcept {
    return size <= static_cast<std::size_t>(INT_MAX);
}

// Flex reserves zero for EOF. The generated lexer calls this through FACIO_TOKEN;
// source-only analysis does not see that generated call.
constexpr int scanner_code(domain::TokenKind kind) noexcept {
    return static_cast<int>(kind) + 1;
}

constexpr auto keyword_tokens = std::to_array<std::pair<std::string_view, domain::TokenKind>>({
    {"int", domain::TokenKind::int_kw},
    {"bool", domain::TokenKind::bool_kw},
    {"const", domain::TokenKind::const_kw},
    {"consteval", domain::TokenKind::consteval_kw},
    {"function", domain::TokenKind::function_kw},
    {"input", domain::TokenKind::input_kw},
    {"output", domain::TokenKind::output_kw},
    {"struct", domain::TokenKind::struct_kw},
    {"procedure", domain::TokenKind::procedure_kw},
    {"if", domain::TokenKind::if_kw},
    {"else", domain::TokenKind::else_kw},
    {"while", domain::TokenKind::while_kw},
    {"for", domain::TokenKind::for_kw},
    {"return", domain::TokenKind::return_kw},
    {"break", domain::TokenKind::break_kw},
    {"continue", domain::TokenKind::continue_kw},
    {"unpack", domain::TokenKind::unpack_kw},
    {"true", domain::TokenKind::true_kw},
    {"false", domain::TokenKind::false_kw},
    {"present", domain::TokenKind::present_kw},
    {"yield", domain::TokenKind::yield_kw},
    {"halt", domain::TokenKind::halt_kw},
    {"wait_input", domain::TokenKind::wait_input_kw},
    {"trap", domain::TokenKind::trap_kw},
    {"into", domain::TokenKind::into_kw},
    {"template", domain::TokenKind::template_kw},
    {"requires", domain::TokenKind::requires_kw},
});

constexpr int scanner_identifier_code(std::string_view spelling) noexcept {
    for (const auto& [word, kind] : keyword_tokens)
        if (spelling == word) return scanner_code(kind);
    return scanner_code(domain::TokenKind::identifier);
}

constexpr domain::TokenKind token_kind(int code) noexcept {
    return code > 0 && code <= scanner_code(domain::TokenKind::invalid)
        ? static_cast<domain::TokenKind>(code - 1)
        : domain::TokenKind::invalid;
}

} // namespace facio::compiler::adapters
