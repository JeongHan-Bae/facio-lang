#include "bison_parser.hpp"
#include "parse_context.hpp"

#include <mutex>
#include <new>
#include <utility>

namespace {

std::mutex parser_mutex;

} // namespace

namespace facio::compiler::adapters {

ports::ParseResult BisonParser::parse(const domain::TokenSequence& tokens) noexcept {
    if (tokens.empty() || tokens.back().kind != domain::TokenKind::end) {
        return jh::meta::unexpected{CompileError::syntax};
    }
    std::uint32_t prior_end = 0;
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        const auto& token = tokens[i];
        if (token.source.begin < prior_end || token.source.end < token.source.begin ||
            token.lexeme.size() != token.source.end - token.source.begin ||
            (i + 1 == tokens.size() && token.source.begin != token.source.end)) {
            return jh::meta::unexpected{CompileError::syntax};
        }
        if (i + 1 < tokens.size() &&
            (token.kind == domain::TokenKind::end || token.kind == domain::TokenKind::invalid))
            return jh::meta::unexpected{CompileError::syntax};
        prior_end = token.source.end;
    }
    try {
        std::lock_guard lock(parser_mutex);
        ParseContext context{tokens};
        if (parse_tokens(context) != 0) return jh::meta::unexpected{CompileError::syntax};
        return std::move(context.program);
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

} // namespace facio::compiler::adapters
