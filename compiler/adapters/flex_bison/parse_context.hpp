#pragma once

#include "../../domain/ast/program.hpp"

#include <cstddef>
#include <optional>
#include <utility>

namespace facio::compiler::adapters {

using ExprIds = std::vector<domain::ast::ExprId>;
using PlaceIds = std::vector<domain::ast::PlaceId>;
using Fields = std::vector<domain::ast::FieldDecl>;
using Parameters = std::vector<domain::ast::Parameter>;
using TemplateArguments [[maybe_unused]] = std::vector<domain::ast::TemplateArgument>;
using FieldInitializers = std::vector<domain::ast::FieldInitializer>;
using UnpackBindings = std::vector<domain::ast::UnpackBinding>;
using ElseBranch = std::optional<domain::ast::StmtId>;
using TopItem = std::variant<domain::ast::GlobalItem, domain::ast::Procedure,
                             domain::ast::StmtId, domain::ast::TemplateDecl>;
using TopItems = std::vector<TopItem>;
using BlockItem = std::variant<domain::ast::LocalDecl, domain::ast::StmtId>;
using BlockItems = std::vector<BlockItem>;

struct DeclTail {
    std::optional<domain::ast::ExprId> extent;
    std::optional<domain::ast::ExprId> initializer;
};

struct ParseContext {
    const domain::TokenSequence& tokens;
    std::size_t cursor = 0;
    domain::SourceSpan error_source{};
    domain::ast::Program program;

    [[nodiscard]] domain::ast::ExprId add_expr(domain::ast::ExprNode node, domain::SourceSpan source) {
        const auto id = static_cast<domain::ast::ExprId>(program.expressions.size());
        program.expressions.push_back({std::move(node), source});
        return id;
    }

    [[nodiscard]] domain::ast::ExprId add_binary(domain::ast::BinaryOp op, domain::ast::ExprId left,
                                   domain::ast::ExprId right, domain::SourceSpan source) {
        return add_expr(domain::ast::Binary{op, left, right}, source);
    }

    [[nodiscard]] domain::ast::ExprId add_unary(domain::ast::UnaryOp op, domain::ast::ExprId operand,
                                  domain::SourceSpan source) {
        return add_expr(domain::ast::Unary{op, operand}, source);
    }

    [[nodiscard]] domain::ast::PlaceId add_place(domain::ast::Place place) {
        const auto id = static_cast<domain::ast::PlaceId>(program.places.size());
        program.places.push_back(std::move(place));
        return id;
    }

    [[nodiscard]] domain::ast::StmtId add_stmt(domain::ast::StmtNode node, domain::SourceSpan source) {
        const auto id = static_cast<domain::ast::StmtId>(program.statements.size());
        program.statements.push_back({std::move(node), source});
        return id;
    }

    [[nodiscard]] domain::ast::BlockId add_block(domain::ast::Block block) {
        const auto id = static_cast<domain::ast::BlockId>(program.blocks.size());
        program.blocks.push_back(std::move(block));
        return id;
    }

    [[nodiscard]] bool finish_top(TopItems items) {
        bool entry_started = false;
        for (auto& item : items) {
            if (auto* global = std::get_if<domain::ast::GlobalItem>(&item)) {
                const auto source = std::visit([](const auto& value) { return value.source; }, *global);
                if (entry_started) { error_source = source; return false; }
                program.top_level_items.push_back({domain::ast::TopLevelKind::global,
                    static_cast<std::uint32_t>(program.globals.size()), source});
                program.globals.push_back(std::move(*global));
            } else if (auto* procedure = std::get_if<domain::ast::Procedure>(&item)) {
                if (entry_started) { error_source = procedure->source; return false; }
                program.top_level_items.push_back({domain::ast::TopLevelKind::procedure,
                    static_cast<std::uint32_t>(program.procedures.size()), procedure->source});
                program.procedures.push_back(std::move(*procedure));
            } else if (auto* templated = std::get_if<domain::ast::TemplateDecl>(&item)) {
                if (entry_started) { error_source = templated->source; return false; }
                program.top_level_items.push_back({domain::ast::TopLevelKind::template_decl,
                    static_cast<std::uint32_t>(program.templates.size()), templated->source});
                program.templates.push_back(std::move(*templated));
            } else {
                entry_started = true;
                const auto statement = std::get<domain::ast::StmtId>(item);
                program.top_level_items.push_back({domain::ast::TopLevelKind::statement,
                    static_cast<std::uint32_t>(program.entry.size()),
                    program.statements[statement].source});
                program.entry.push_back(statement);
            }
        }
        return true;
    }

    [[nodiscard]] std::optional<domain::ast::BlockId>
    finish_block(BlockItems items, domain::SourceSpan source) {
        domain::ast::Block block{{}, {}, source};
        bool seen_statement = false;
        for (auto& item : items) {
            if (auto* declaration = std::get_if<domain::ast::LocalDecl>(&item)) {
                if (seen_statement) {
                    error_source = std::visit([](const auto& value) { return value.source; }, *declaration);
                    return std::nullopt;
                }
                block.declarations.push_back(std::move(*declaration));
            } else {
                seen_statement = true;
                const auto statement = std::get<domain::ast::StmtId>(item);
                block.statements.push_back(statement);
            }
        }
        return add_block(std::move(block));
    }
};

[[nodiscard]] int parse_tokens(ParseContext& context);

} // namespace facio::compiler::adapters
