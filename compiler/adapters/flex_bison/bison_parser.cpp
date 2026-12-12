#include "bison_parser.hpp"
#include "parse_context.hpp"

#include <algorithm>
#include <mutex>
#include <new>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace {

std::mutex parser_mutex;

using facio::compiler::domain::TokenKind;
using facio::compiler::domain::TokenSequence;
namespace a = facio::compiler::domain::ast;

std::optional<facio::compiler::domain::SourceSpan>
invalid_primitive_braces(const a::Program& program) {
    const auto check = [&](auto&& self, const a::TypeRef& type,
                           const std::optional<a::ExprId>& extent,
                           const std::optional<a::ExprId>& initializer,
                           std::uint32_t depth)
        -> std::optional<facio::compiler::domain::SourceSpan> {
        if (!initializer || depth > 512 ||
            initializer->value >= program.expressions.size()) return std::nullopt;
        const auto& expression = program.expressions[*initializer];
        const auto* braces = std::get_if<a::BraceInitializer>(&expression.node);
        if (braces && !extent && type.template_arguments.empty() &&
            (type.name == "int" || type.name == "bool")) {
            if (!braces->fields.empty() || braces->elements.size() != 1 ||
                braces->elements.front().value >= program.expressions.size())
                return expression.source;
            const auto& child = program.expressions[braces->elements.front()].node;
            if (std::holds_alternative<a::ZeroInitializer>(child) ||
                std::holds_alternative<a::BraceInitializer>(child))
                return expression.source;
            return std::nullopt;
        }
        if (extent && braces) return expression.source;
        if (extent) {
            const auto* list = std::get_if<a::ArrayList>(&expression.node);
            const auto* repeat = std::get_if<a::ArrayRepeat>(&expression.node);
            if (list)
                for (const auto element : list->elements)
                    if (auto invalid = self(self, type, std::nullopt, element, depth + 1))
                        return invalid;
            if (repeat)
                if (auto invalid = self(self, type, std::nullopt,
                                        repeat->value, depth + 1))
                    return invalid;
            return std::nullopt;
        }
        if (const auto* list = std::get_if<a::ArrayList>(&expression.node)) {
            for (const auto element : list->elements)
                if (auto invalid = self(self, type, std::nullopt, element, depth + 1))
                    return invalid;
            return std::nullopt;
        }
        const a::StructDef* record = nullptr;
        for (const auto& item : program.globals)
            if (const auto* definition = std::get_if<a::StructDef>(&item);
                definition && definition->name == type.name) {
                record = definition;
                break;
            }
        if (!record) return std::nullopt;
        const auto* fields = braces ? &braces->fields : nullptr;
        if (const auto* literal = std::get_if<a::RecordLiteral>(&expression.node))
            fields = &literal->fields;
        if (!fields) return std::nullopt;
        for (const auto& field : *fields) {
            const auto found = std::ranges::find_if(record->fields,
                [&](const a::FieldDecl& member) { return member.name == field.name; });
            if (found != record->fields.end())
                if (auto invalid = self(self, found->type, found->extent,
                                        field.value, depth + 1))
                    return invalid;
        }
        return std::nullopt;
    };
    for (const auto& item : program.globals) {
        if (const auto* variable = std::get_if<a::VariableDecl>(&item)) {
            if (auto invalid = check(check, variable->type, variable->extent,
                                     variable->initializer, 0))
                return invalid;
        } else if (const auto* constant = std::get_if<a::ConstantDecl>(&item)) {
            if (auto invalid = check(check, constant->type, constant->extent,
                                     constant->value, 0))
                return invalid;
        }
    }
    for (const auto& block : program.blocks)
        for (const auto& local : block.declarations) {
            if (const auto* variable = std::get_if<a::VariableDecl>(&local)) {
                if (auto invalid = check(check, variable->type, variable->extent,
                                         variable->initializer, 0))
                    return invalid;
            } else {
                const auto& constant = std::get<a::ConstantDecl>(local);
                if (auto invalid = check(check, constant.type, constant.extent,
                                         constant.value, 0))
                    return invalid;
            }
        }
    return std::nullopt;
}

struct TemplateHeader {
    std::size_t close;
    std::unordered_set<std::string_view> formals;
};

std::optional<TemplateHeader> template_header(const TokenSequence& tokens, std::size_t start) {
    if (start + 1 >= tokens.size() || tokens[start].kind != TokenKind::template_kw ||
        tokens[start + 1].kind != TokenKind::less) return std::nullopt;
    TemplateHeader header{0, {}};
    std::size_t angles = 1;
    std::size_t parentheses = 0;
    std::size_t brackets = 0;
    std::size_t braces = 0;
    for (std::size_t i = start + 2; i < tokens.size(); ++i) {
        const auto kind = tokens[i].kind;
        if (kind == TokenKind::left_paren) ++parentheses;
        else if (kind == TokenKind::right_paren) {
            if (parentheses == 0) return std::nullopt;
            --parentheses;
        } else if (kind == TokenKind::left_bracket) ++brackets;
        else if (kind == TokenKind::right_bracket) {
            if (brackets == 0) return std::nullopt;
            --brackets;
        } else if (kind == TokenKind::left_brace) ++braces;
        else if (kind == TokenKind::right_brace) {
            if (braces == 0) return std::nullopt;
            --braces;
        } else if (parentheses == 0 && brackets == 0 && braces == 0) {
            if (angles == 1 && kind == TokenKind::identifier && i + 1 < tokens.size()) {
                const auto after = tokens[i + 1].kind;
                if (after == TokenKind::comma || after == TokenKind::greater ||
                    after == TokenKind::left_bracket)
                    header.formals.insert(tokens[i].lexeme);
            }
            if (kind == TokenKind::less) ++angles;
            if (kind == TokenKind::greater && --angles == 0) {
                header.close = i;
                return header;
            }
            if (kind == TokenKind::semicolon || kind == TokenKind::end) return std::nullopt;
        }
    }
    return std::nullopt;
}

std::optional<std::size_t> template_declaration(const TokenSequence& tokens, std::size_t after_header) {
    std::size_t parentheses = 0;
    std::size_t brackets = 0;
    std::size_t braces = 0;
    for (std::size_t i = after_header; i < tokens.size(); ++i) {
        const auto kind = tokens[i].kind;
        if (parentheses == 0 && brackets == 0 && braces == 0) {
            if (kind == TokenKind::struct_kw || kind == TokenKind::procedure_kw ||
                kind == TokenKind::consteval_kw) return i;
            if (kind == TokenKind::semicolon || kind == TokenKind::template_kw ||
                kind == TokenKind::end) return std::nullopt;
        }
        if (kind == TokenKind::left_paren) ++parentheses;
        else if (kind == TokenKind::right_paren && parentheses > 0) --parentheses;
        else if (kind == TokenKind::left_bracket) ++brackets;
        else if (kind == TokenKind::right_bracket && brackets > 0) --brackets;
        else if (kind == TokenKind::left_brace) ++braces;
        else if (kind == TokenKind::right_brace && braces > 0) --braces;
    }
    return std::nullopt;
}

std::optional<std::size_t> template_body(const TokenSequence& tokens, std::size_t declaration) {
    std::size_t parentheses = 0;
    std::size_t brackets = 0;
    std::size_t angles = 0;
    for (std::size_t i = declaration; i < tokens.size(); ++i) {
        const auto kind = tokens[i].kind;
        if (parentheses == 0 && brackets == 0 && angles == 0 && kind == TokenKind::left_brace)
            return i;
        if (parentheses == 0 && brackets == 0 && angles == 0 && kind == TokenKind::semicolon)
            return std::nullopt;
        if (kind == TokenKind::left_paren) ++parentheses;
        else if (kind == TokenKind::right_paren && parentheses > 0) --parentheses;
        else if (kind == TokenKind::left_bracket) ++brackets;
        else if (kind == TokenKind::right_bracket && brackets > 0) --brackets;
        else if (parentheses == 0 && brackets == 0 && kind == TokenKind::less) ++angles;
        else if (parentheses == 0 && brackets == 0 && kind == TokenKind::greater && angles > 0)
            --angles;
    }
    return std::nullopt;
}

std::unordered_set<std::string_view> template_names(const TokenSequence& tokens) {
    std::unordered_set<std::string_view> names;
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        const auto header = template_header(tokens, i);
        if (!header) continue;
        const auto declaration = template_declaration(tokens, header->close + 1);
        if (!declaration) continue;
        if (tokens[*declaration].kind == TokenKind::struct_kw ||
            tokens[*declaration].kind == TokenKind::procedure_kw) {
            if (*declaration + 1 < tokens.size() &&
                tokens[*declaration + 1].kind == TokenKind::identifier)
                names.insert(tokens[*declaration + 1].lexeme);
            continue;
        }
        const auto body = template_body(tokens, *declaration);
        if (!body) continue;
        std::size_t angles = 0;
        std::size_t brackets = 0;
        for (std::size_t j = *declaration + 1; j + 1 < *body; ++j) {
            const auto kind = tokens[j].kind;
            if (angles == 0 && brackets == 0 && kind == TokenKind::identifier &&
                tokens[j + 1].kind == TokenKind::left_paren) {
                names.insert(tokens[j].lexeme);
                break;
            }
            if (kind == TokenKind::left_bracket) ++brackets;
            else if (kind == TokenKind::right_bracket && brackets > 0) --brackets;
            else if (brackets == 0 && kind == TokenKind::less) ++angles;
            else if (brackets == 0 && kind == TokenKind::greater && angles > 0) --angles;
        }
    }
    return names;
}

std::unordered_map<std::size_t, std::unordered_set<std::string_view>>
procedure_parameters(const TokenSequence& tokens) {
    std::unordered_map<std::size_t, std::unordered_set<std::string_view>> at_body;
    for (std::size_t i = 0; i + 2 < tokens.size(); ++i) {
        if (tokens[i].kind != TokenKind::procedure_kw && tokens[i].kind != TokenKind::function_kw)
            continue;
        std::size_t open = i + 1;
        std::size_t angles = 0;
        std::size_t brackets = 0;
        std::size_t grouped = 0;
        for (; open < tokens.size(); ++open) {
            const auto kind = tokens[open].kind;
            if (kind == TokenKind::left_paren) {
                if (angles == 0 && brackets == 0 && grouped == 0 && open > 0 &&
                    tokens[open - 1].kind == TokenKind::identifier) break;
                ++grouped;
            } else if (kind == TokenKind::right_paren && grouped > 0) --grouped;
            else if (kind == TokenKind::left_bracket) ++brackets;
            else if (kind == TokenKind::right_bracket && brackets > 0) --brackets;
            else if (grouped == 0 && brackets == 0 && kind == TokenKind::less) ++angles;
            else if (grouped == 0 && brackets == 0 && kind == TokenKind::greater && angles > 0)
                --angles;
            else if (angles == 0 && brackets == 0 && grouped == 0 &&
                     (kind == TokenKind::left_brace || kind == TokenKind::semicolon)) break;
        }
        if (open >= tokens.size() || tokens[open].kind != TokenKind::left_paren) continue;
        std::size_t depth = 1;
        std::size_t close = open + 1;
        for (; close < tokens.size() && depth != 0; ++close) {
            if (tokens[close].kind == TokenKind::left_paren) ++depth;
            if (tokens[close].kind == TokenKind::right_paren) --depth;
        }
        if (depth != 0 || close >= tokens.size() || tokens[close].kind != TokenKind::left_brace)
            continue;
        auto& names = at_body[close];
        std::size_t parentheses = 1;
        std::size_t parameter_angles = 0;
        std::size_t parameter_brackets = 0;
        for (std::size_t j = open + 1; j + 1 < close; ++j) {
            if (tokens[j].kind == TokenKind::left_paren) ++parentheses;
            if (tokens[j].kind == TokenKind::right_paren) --parentheses;
            if (parentheses == 1 && tokens[j].kind == TokenKind::left_bracket) ++parameter_brackets;
            if (parentheses == 1 && tokens[j].kind == TokenKind::right_bracket && parameter_brackets > 0)
                --parameter_brackets;
            if (parentheses == 1 && parameter_brackets == 0 && tokens[j].kind == TokenKind::less)
                ++parameter_angles;
            if (parentheses == 1 && parameter_brackets == 0 && tokens[j].kind == TokenKind::greater &&
                parameter_angles > 0) --parameter_angles;
            if (parentheses != 1 || parameter_brackets != 0 || parameter_angles != 0 ||
                tokens[j].kind != TokenKind::identifier) continue;
            const auto following = tokens[j + 1].kind;
            if (following == TokenKind::comma || following == TokenKind::right_paren ||
                following == TokenKind::left_bracket)
                names.insert(tokens[j].lexeme);
        }
    }
    return at_body;
}

std::vector<bool> template_header_tokens(const TokenSequence& tokens) {
    std::vector<bool> inside(tokens.size());
    for (std::size_t i = 0; i < tokens.size(); ++i)
        if (const auto header = template_header(tokens, i))
            for (std::size_t j = i + 1; j <= header->close; ++j) inside[j] = true;
    return inside;
}

struct TemplateFormalScope {
    std::size_t begin;
    std::size_t end;
    std::unordered_set<std::string_view> names;
};

std::vector<TemplateFormalScope> template_formal_scopes(const TokenSequence& tokens) {
    std::vector<TemplateFormalScope> scopes;
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        auto header = template_header(tokens, i);
        if (!header) continue;
        const auto declaration = template_declaration(tokens, header->close + 1);
        if (!declaration) continue;
        const auto body = template_body(tokens, *declaration);
        if (!body) continue;
        std::size_t braces = 1;
        std::size_t end = *body + 1;
        while (end < tokens.size() && braces != 0) {
            if (tokens[end].kind == TokenKind::left_brace) ++braces;
            if (tokens[end].kind == TokenKind::right_brace) --braces;
            ++end;
        }
        scopes.push_back({header->close + 1, end, std::move(header->formals)});
    }
    return scopes;
}

std::optional<std::size_t> template_use_close(const TokenSequence& tokens,
                                              std::size_t open) {
    std::size_t angles = 1;
    std::size_t parentheses = 0;
    for (std::size_t i = open + 1; i < tokens.size(); ++i) {
        const auto kind = tokens[i].kind;
        if (kind == TokenKind::left_paren) ++parentheses;
        else if (kind == TokenKind::right_paren) {
            if (parentheses == 0) return std::nullopt;
            --parentheses;
        } else if (parentheses == 0) {
            if (kind == TokenKind::less || kind == TokenKind::template_less ||
                kind == TokenKind::type_template_less) ++angles;
            if (kind == TokenKind::greater && --angles == 0) return i;
            if (kind == TokenKind::semicolon || kind == TokenKind::end)
                return std::nullopt;
        }
    }
    return std::nullopt;
}

TokenSequence classify_template_uses(const TokenSequence& source) {
    // The marker is parser-private: IDENT '<' may start either a template-id
    // or a comparison. Declared template names lose that role when shadowed.
    auto tokens = source;
    const auto names = template_names(tokens);
    const auto parameters = procedure_parameters(tokens);
    const auto in_header = template_header_tokens(tokens);
    const auto template_scopes = template_formal_scopes(tokens);
    std::vector<std::unordered_set<std::string_view>> scopes(1);
    std::size_t parentheses = 0;
    for (std::size_t i = 1; i < tokens.size(); ++i) {
        if (tokens[i].kind == TokenKind::left_brace) {
            const auto found = parameters.find(i);
            scopes.push_back(found == parameters.end()
                ? std::unordered_set<std::string_view>{} : found->second);
            continue;
        }
        if (tokens[i].kind == TokenKind::right_brace) {
            if (scopes.size() > 1) scopes.pop_back();
            continue;
        }
        if (tokens[i].kind == TokenKind::left_paren) ++parentheses;
        if (tokens[i].kind == TokenKind::right_paren && parentheses > 0) --parentheses;
        if (parentheses == 0 && !in_header[i] && i + 2 < tokens.size()) {
            const auto kind = tokens[i].kind;
            const auto after_name = tokens[i + 2].kind;
            if ((kind == TokenKind::int_kw || kind == TokenKind::bool_kw ||
                 kind == TokenKind::identifier) &&
                tokens[i + 1].kind == TokenKind::identifier &&
                (after_name == TokenKind::semicolon || after_name == TokenKind::assign ||
                 after_name == TokenKind::left_bracket))
                scopes.back().insert(tokens[i + 1].lexeme);
        }
        if (tokens[i].kind != TokenKind::less || tokens[i - 1].kind != TokenKind::identifier ||
            !names.contains(tokens[i - 1].lexeme)) continue;
        bool shadowed = false;
        for (const auto& scope : scopes)
            if (scope.contains(tokens[i - 1].lexeme)) shadowed = true;
        for (const auto& scope : template_scopes)
            if (scope.begin <= i && i < scope.end && scope.names.contains(tokens[i - 1].lexeme))
                shadowed = true;
        if (shadowed) continue;
        const auto close = template_use_close(tokens, i);
        tokens[i].kind = close && *close + 1 < tokens.size() &&
            tokens[*close + 1].kind == TokenKind::identifier
            ? TokenKind::type_template_less : TokenKind::template_less;
    }
    return tokens;
}

} // namespace

namespace facio::compiler::adapters {

ports::ParseResult BisonParser::parse(const domain::TokenSequence& tokens) noexcept {
    if (tokens.empty() || tokens.back().kind != domain::TokenKind::end) {
        return CompileFailure{CompileError::syntax, {}, {}};
    }
    std::uint32_t prior_end = 0;
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        const auto& token = tokens[i];
        if (token.source.begin < prior_end || token.source.end < token.source.begin ||
            token.lexeme.size() != token.source.end - token.source.begin ||
            (i + 1 == tokens.size() && token.source.begin != token.source.end)) {
            return CompileFailure{CompileError::syntax, token.source, {}};
        }
        if (i + 1 < tokens.size() &&
            (token.kind == domain::TokenKind::end || token.kind == domain::TokenKind::invalid ||
             token.kind == domain::TokenKind::template_less ||
             token.kind == domain::TokenKind::type_template_less))
            return CompileFailure{CompileError::syntax, token.source, {}};
        prior_end = token.source.end;
    }
    try {
        std::lock_guard lock(parser_mutex);
        auto classified = classify_template_uses(tokens);
        ParseContext context{classified};
        if (parse_tokens(context) != 0) {
            const auto origin = context.error_source.end > context.error_source.begin
                ? context.error_source
                : tokens[std::min(context.cursor, tokens.size() - 1)].source;
            return CompileFailure{CompileError::syntax, origin, {}};
        }
        if (const auto invalid = invalid_primitive_braces(context.program))
            return CompileFailure{CompileError::syntax, *invalid, {}};
        return std::move(context.program);
    } catch (const std::bad_alloc&) {
        return CompileFailure{CompileError::out_of_memory, {}, {}};
    } catch (...) {
        return CompileFailure{CompileError::internal_error, {}, {}};
    }
}

} // namespace facio::compiler::adapters
