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
using FieldInitializers = std::vector<domain::ast::FieldInitializer>;
using UnpackBindings = std::vector<domain::ast::UnpackBinding>;
using ElseBranch = std::optional<domain::ast::StmtId>;
using TopItem = std::variant<domain::ast::GlobalItem, domain::ast::Procedure, domain::ast::StmtId>;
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
        int phase = 0;
        for (auto& item : items) {
            if (auto* global = std::get_if<domain::ast::GlobalItem>(&item)) {
                if (phase != 0) return false;
                program.globals.push_back(std::move(*global));
            } else if (auto* procedure = std::get_if<domain::ast::Procedure>(&item)) {
                if (phase == 2) return false;
                phase = 1;
                program.procedures.push_back(std::move(*procedure));
            } else {
                phase = 2;
                program.entry.push_back(std::get<domain::ast::StmtId>(item));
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
                if (seen_statement) return std::nullopt;
                block.declarations.push_back(std::move(*declaration));
            } else {
                seen_statement = true;
                block.statements.push_back(std::get<domain::ast::StmtId>(item));
            }
        }
        return add_block(std::move(block));
    }
};

[[nodiscard]] int parse_tokens(ParseContext& context);

} // namespace facio::compiler::adapters
