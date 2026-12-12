#pragma once

#include <cstdint>
#include <string_view>
#include <vector>
#include <jh/pod>
#include <facio/compiler/language.hpp>

namespace facio::compiler::domain {

using SourceSpan = SourceOrigin;

static_assert(jh::pod::pod_like<SourceSpan>);
static_assert(SourceSpan{}.begin == 0 && SourceSpan{}.end == 0);

enum class TokenKind : std::uint8_t {
    int_kw, bool_kw, const_kw, consteval_kw, function_kw,
    input_kw, output_kw, struct_kw, procedure_kw,
    if_kw, else_kw, while_kw, for_kw, return_kw, break_kw, continue_kw, unpack_kw,
    true_kw, false_kw, present_kw, yield_kw, halt_kw, wait_input_kw, trap_kw,
    into_kw, template_kw, requires_kw,
    template_less,
    type_template_less,
    identifier, decimal,
    // Punctuation tokens are produced by the scanner and consumed by grammar actions.
    // Some per-TU analyzers do not see generated grammar actions.
    left_paren [[maybe_unused]],
    right_paren [[maybe_unused]],
    left_brace [[maybe_unused]],
    right_brace [[maybe_unused]],
    left_bracket [[maybe_unused]],
    right_bracket [[maybe_unused]],
    comma [[maybe_unused]],
    semicolon,
    colon [[maybe_unused]],
    dot [[maybe_unused]],
    assign,
    plus_assign,
    minus_assign,
    plus,
    minus,
    star [[maybe_unused]],
    slash [[maybe_unused]],
    percent [[maybe_unused]],
    logical_not,
    less,
    less_equal,
    greater,
    greater_equal,
    equal,
    not_equal,
    logical_and,
    logical_or,
    invalid,
    end,
};

struct Token {
    TokenKind kind;
    SourceSpan source;
    std::string_view lexeme;
};

using TokenSequence = std::vector<Token>;

} // namespace facio::compiler::domain
