#pragma once

#include "../../domain/tokens/token.hpp"
#include <climits>
#include <cstddef>

namespace facio::compiler::adapters {

constexpr bool scanner_source_size_supported(std::size_t size) noexcept {
    return size <= static_cast<std::size_t>(INT_MAX);
}

// Flex reserves zero for EOF. The generated lexer calls this through FACIO_TOKEN;
// source-only analysis does not see that generated call.
constexpr int scanner_code(domain::TokenKind kind) noexcept {
    return static_cast<int>(kind) + 1;
}

constexpr domain::TokenKind token_kind(int code) noexcept {
    return code > 0 && code <= scanner_code(domain::TokenKind::invalid)
        ? static_cast<domain::TokenKind>(code - 1)
        : domain::TokenKind::invalid;
}

} // namespace facio::compiler::adapters
