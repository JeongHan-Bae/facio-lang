#include "semantic_compactor.hpp"
#include "../semantic_ast/scope_graph.hpp"

#include <algorithm>
#include <limits>
#include <new>
#include <optional>
#include <utility>

namespace facio::compiler::implementations {
namespace {
namespace a = domain::ast;
namespace s = domain::semantic_ast;
template<class T> using Result = jh::meta::expected<T, CompileError>;
template<class T> Result<T> fail(CompileError error) { return jh::meta::unexpected{error}; }

class Compactor {
public:
    explicit Compactor(const s::Program& source)
        : source_(source), expression_map_(source.syntax.expressions.size()),
          place_map_(source.syntax.places.size()),
          statement_map_(source.syntax.statements.size()),
          block_map_(source.syntax.blocks.size()) {
        output_.types = source.types;
        output_.symbols = source.symbols;
        output_.global_symbols = source.global_symbols;
        output_.input_root = source.input_root;
        output_.output_root = source.output_root;
        output_.procedures = source.procedures;
        output_.consteval_functions = source.consteval_functions;
        output_.frame_effects = source.frame_effects;
        output_.yield_effects = source.yield_effects;
    }

    Result<s::Program> run() {
        if (source_.expressions.size() != source_.syntax.expressions.size() ||
            source_.places.size() != source_.syntax.places.size() ||
            source_.statements.size() != source_.syntax.statements.size() ||
            source_.procedures.size() != source_.syntax.procedures.size())
            return fail<s::Program>(CompileError::invalid_semantic_ast);
        for (const auto& item : source_.syntax.globals) {
            auto copied = item;
            auto mapped = map_global(copied);
            if (!mapped) return fail<s::Program>(mapped.error());
            output_.syntax.globals.push_back(std::move(copied));
        }
        for (std::size_t index = 0; index < source_.syntax.procedures.size(); ++index) {
            auto copied = source_.syntax.procedures[index];
            for (auto& parameter : copied.parameters) {
                auto mapped = map_parameter(parameter);
                if (!mapped) return fail<s::Program>(mapped.error());
            }
            auto body = map_block(copied.body);
            if (!body) return fail<s::Program>(body.error());
            copied.body = *body;
            output_.procedures[index].body = *body;
            output_.syntax.procedures.push_back(std::move(copied));
        }
        for (auto& function : output_.consteval_functions) {
            const auto found = std::ranges::find_if(output_.syntax.globals,
                [&](const a::GlobalItem& item) {
                    const auto* raw = std::get_if<a::ConstevalFunction>(&item);
                    return raw && raw->name == function.name;
                });
            if (found == output_.syntax.globals.end())
                return fail<s::Program>(CompileError::invalid_semantic_ast);
            function.body = std::get<a::ConstevalFunction>(*found).body;
        }
        for (const auto id : source_.syntax.entry) {
            auto mapped = map_statement(id);
            if (!mapped) return fail<s::Program>(mapped.error());
            output_.syntax.entry.push_back(*mapped);
        }
        for (const auto& item : source_.syntax.top_level_items)
            if (item.kind != a::TopLevelKind::template_decl)
                output_.syntax.top_level_items.push_back(item);
        auto scopes = ScopeGraph::populate(output_);
        if (!scopes) return fail<s::Program>(scopes.error());
        return std::move(output_);
    }

private:
    const s::Program& source_;
    s::Program output_;
    std::vector<std::optional<a::ExprId>> expression_map_;
    std::vector<std::optional<a::PlaceId>> place_map_;
    std::vector<std::optional<a::StmtId>> statement_map_;
    std::vector<std::optional<a::BlockId>> block_map_;

    Result<bool> map_type(a::TypeRef& type) {
        for (auto& argument : type.template_arguments) {
            auto mapped = map_expression(argument.value);
            if (!mapped) return fail<bool>(mapped.error());
            argument.value = *mapped;
        }
        return true;
    }

    Result<bool> map_parameter(a::Parameter& parameter) {
        auto type = map_type(parameter.type);
        if (!type) return type;
        if (parameter.extent) {
            auto mapped = map_expression(*parameter.extent);
            if (!mapped) return fail<bool>(mapped.error());
            parameter.extent = *mapped;
        }
        return true;
    }

    Result<bool> map_variable(a::VariableDecl& declaration) {
        auto type = map_type(declaration.type);
        if (!type) return type;
        if (declaration.extent) {
            auto mapped = map_expression(*declaration.extent);
            if (!mapped) return fail<bool>(mapped.error());
            declaration.extent = *mapped;
        }
        if (declaration.initializer) {
            auto mapped = map_expression(*declaration.initializer);
            if (!mapped) return fail<bool>(mapped.error());
            declaration.initializer = *mapped;
        }
        return true;
    }

    Result<bool> map_constant(a::ConstantDecl& declaration) {
        auto type = map_type(declaration.type);
        if (!type) return type;
        if (declaration.extent) {
            auto mapped = map_expression(*declaration.extent);
            if (!mapped) return fail<bool>(mapped.error());
            declaration.extent = *mapped;
        }
        auto value = map_expression(declaration.value);
        if (!value) return fail<bool>(value.error());
        declaration.value = *value;
        return true;
    }

    Result<bool> map_global(a::GlobalItem& item) {
        if (auto* variable = std::get_if<a::VariableDecl>(&item))
            return map_variable(*variable);
        if (auto* constant = std::get_if<a::ConstantDecl>(&item))
            return map_constant(*constant);
        if (auto* record = std::get_if<a::StructDef>(&item)) {
            for (auto& field : record->fields) {
                auto type = map_type(field.type);
                if (!type) return type;
                if (field.extent) {
                    auto mapped = map_expression(*field.extent);
                    if (!mapped) return fail<bool>(mapped.error());
                    field.extent = *mapped;
                }
            }
            return true;
        }
        auto& function = std::get<a::ConstevalFunction>(item);
        auto type = map_type(function.result_type);
        if (!type) return type;
        if (function.result_extent) {
            auto mapped = map_expression(*function.result_extent);
            if (!mapped) return fail<bool>(mapped.error());
            function.result_extent = *mapped;
        }
        for (auto& parameter : function.parameters) {
            auto mapped = map_parameter(parameter);
            if (!mapped) return mapped;
        }
        auto body = map_block(function.body);
        if (!body) return fail<bool>(body.error());
        function.body = *body;
        return true;
    }

    Result<a::ExprId> map_expression(a::ExprId id) {
        if (id.value >= expression_map_.size() ||
            !source_.expressions[id.value] ||
            output_.syntax.expressions.size() >= std::numeric_limits<std::uint32_t>::max())
            return fail<a::ExprId>(CompileError::invalid_semantic_ast);
        if (expression_map_[id.value]) return *expression_map_[id.value];
        const auto next = a::ExprId{static_cast<std::uint32_t>(
            output_.syntax.expressions.size())};
        expression_map_[id.value] = next;
        output_.syntax.expressions.push_back(source_.syntax.expressions[id]);
        output_.expressions.push_back(source_.expressions[id.value]);
        auto copied = source_.syntax.expressions[id];
        if (auto* grouped = std::get_if<a::Grouped>(&copied.node)) {
            auto child = map_expression(grouped->inner);
            if (!child) return child;
            grouped->inner = *child;
        } else if (auto* unary = std::get_if<a::Unary>(&copied.node)) {
            auto child = map_expression(unary->operand);
            if (!child) return child;
            unary->operand = *child;
        } else if (auto* binary = std::get_if<a::Binary>(&copied.node)) {
            auto left = map_expression(binary->left);
            if (!left) return left;
            auto right = map_expression(binary->right);
            if (!right) return right;
            binary->left = *left;
            binary->right = *right;
        } else if (auto* call = std::get_if<a::CallExpr>(&copied.node)) {
            for (auto& argument : call->template_arguments) {
                auto mapped = map_expression(argument.value);
                if (!mapped) return mapped;
                argument.value = *mapped;
            }
            for (auto& argument : call->arguments) {
                auto mapped = map_expression(argument);
                if (!mapped) return mapped;
                argument = *mapped;
            }
        } else if (auto* projection = std::get_if<a::FieldAccess>(&copied.node)) {
            auto base = map_expression(projection->base);
            if (!base) return base;
            projection->base = *base;
        } else if (auto* index = std::get_if<a::IndexAccess>(&copied.node)) {
            auto base = map_expression(index->base);
            if (!base) return base;
            auto at = map_expression(index->index);
            if (!at) return at;
            index->base = *base;
            index->index = *at;
        } else if (auto* record = std::get_if<a::RecordLiteral>(&copied.node)) {
            for (auto& argument : record->template_arguments) {
                auto mapped = map_expression(argument.value);
                if (!mapped) return mapped;
                argument.value = *mapped;
            }
            for (auto& initializer : record->fields) {
                auto mapped = map_expression(initializer.value);
                if (!mapped) return mapped;
                initializer.value = *mapped;
            }
        } else if (auto* array = std::get_if<a::ArrayList>(&copied.node)) {
            for (auto& element : array->elements) {
                auto mapped = map_expression(element);
                if (!mapped) return mapped;
                element = *mapped;
            }
        } else if (auto* repeat = std::get_if<a::ArrayRepeat>(&copied.node)) {
            auto value = map_expression(repeat->value);
            if (!value) return value;
            auto count = map_expression(repeat->count);
            if (!count) return count;
            repeat->value = *value;
            repeat->count = *count;
        } else if (auto* braces = std::get_if<a::BraceInitializer>(&copied.node)) {
            for (auto& element : braces->elements) {
                auto mapped = map_expression(element);
                if (!mapped) return mapped;
                element = *mapped;
            }
            for (auto& initializer : braces->fields) {
                auto mapped = map_expression(initializer.value);
                if (!mapped) return mapped;
                initializer.value = *mapped;
            }
        }
        output_.syntax.expressions[next] = std::move(copied);
        return next;
    }

    Result<a::PlaceId> map_place(a::PlaceId id) {
        if (id.value >= place_map_.size() || !source_.places[id.value] ||
            output_.syntax.places.size() >= std::numeric_limits<std::uint32_t>::max())
            return fail<a::PlaceId>(CompileError::invalid_semantic_ast);
        if (place_map_[id.value]) return *place_map_[id.value];
        const auto next = a::PlaceId{static_cast<std::uint32_t>(output_.syntax.places.size())};
        place_map_[id.value] = next;
        output_.syntax.places.push_back(source_.syntax.places[id]);
        output_.places.push_back(source_.places[id.value]);
        auto copied = source_.syntax.places[id];
        for (auto& step : copied.steps)
            if (auto* index = std::get_if<a::IndexStep>(&step)) {
                auto mapped = map_expression(index->index);
                if (!mapped) return fail<a::PlaceId>(mapped.error());
                index->index = *mapped;
            }
        output_.syntax.places[next] = std::move(copied);
        return next;
    }

    Result<a::StmtId> map_statement(a::StmtId id) {
        if (id.value >= statement_map_.size() || !source_.statements[id.value] ||
            output_.syntax.statements.size() >= std::numeric_limits<std::uint32_t>::max())
            return fail<a::StmtId>(CompileError::invalid_semantic_ast);
        if (statement_map_[id.value]) return *statement_map_[id.value];
        const auto next = a::StmtId{static_cast<std::uint32_t>(output_.syntax.statements.size())};
        statement_map_[id.value] = next;
        output_.syntax.statements.push_back(source_.syntax.statements[id]);
        output_.statements.push_back(source_.statements[id.value]);
        output_.statement_header_symbols.push_back(
            id.value < source_.statement_header_symbols.size()
                ? source_.statement_header_symbols[id.value] : std::nullopt);
        auto copied = source_.syntax.statements[id];
        if (auto* assign = std::get_if<a::Assignment>(&copied.node)) {
            auto place = map_place(assign->target);
            if (!place) return fail<a::StmtId>(place.error());
            auto value = map_expression(assign->value);
            if (!value) return fail<a::StmtId>(value.error());
            assign->target = *place;
            assign->value = *value;
        } else if (auto* parallel = std::get_if<a::ParallelAssignment>(&copied.node)) {
            for (auto& place : parallel->targets) {
                auto mapped = map_place(place);
                if (!mapped) return fail<a::StmtId>(mapped.error());
                place = *mapped;
            }
            for (auto& value : parallel->values) {
                auto mapped = map_expression(value);
                if (!mapped) return fail<a::StmtId>(mapped.error());
                value = *mapped;
            }
        } else if (auto* unpack = std::get_if<a::Unpack>(&copied.node)) {
            auto value = map_expression(unpack->value);
            if (!value) return fail<a::StmtId>(value.error());
            unpack->value = *value;
            for (auto& binding : unpack->bindings) {
                auto place = map_place(binding.target);
                if (!place) return fail<a::StmtId>(place.error());
                binding.target = *place;
            }
        } else if (auto* call = std::get_if<a::Call>(&copied.node)) {
            for (auto& argument : call->arguments) {
                auto mapped = map_expression(argument);
                if (!mapped) return fail<a::StmtId>(mapped.error());
                argument = *mapped;
            }
            for (auto& argument : call->template_arguments) {
                auto mapped = map_expression(argument.value);
                if (!mapped) return fail<a::StmtId>(mapped.error());
                argument.value = *mapped;
            }
        } else if (auto* branch = std::get_if<a::If>(&copied.node)) {
            if (branch->header) {
                auto header = map_variable(*branch->header);
                if (!header) return fail<a::StmtId>(header.error());
            }
            auto condition = map_expression(branch->condition);
            if (!condition) return fail<a::StmtId>(condition.error());
            auto then_block = map_block(branch->then_block);
            if (!then_block) return fail<a::StmtId>(then_block.error());
            branch->condition = *condition;
            branch->then_block = *then_block;
            if (branch->else_branch) {
                auto alternative = map_statement(*branch->else_branch);
                if (!alternative) return alternative;
                branch->else_branch = *alternative;
            }
        } else if (auto* loop = std::get_if<a::While>(&copied.node)) {
            auto condition = map_expression(loop->condition);
            if (!condition) return fail<a::StmtId>(condition.error());
            auto body = map_block(loop->body);
            if (!body) return fail<a::StmtId>(body.error());
            loop->condition = *condition;
            loop->body = *body;
        } else if (auto* loop = std::get_if<a::For>(&copied.node)) {
            auto header = map_variable(loop->header);
            if (!header) return fail<a::StmtId>(header.error());
            auto condition = map_expression(loop->condition);
            if (!condition) return fail<a::StmtId>(condition.error());
            auto body = map_block(loop->body);
            if (!body) return fail<a::StmtId>(body.error());
            auto step = map_statement(loop->step);
            if (!step) return fail<a::StmtId>(step.error());
            loop->condition = *condition;
            loop->body = *body;
            loop->step = *step;
        } else if (auto* returned = std::get_if<a::Return>(&copied.node)) {
            if (returned->value) {
                auto value = map_expression(*returned->value);
                if (!value) return fail<a::StmtId>(value.error());
                returned->value = *value;
            }
        } else if (auto* block = std::get_if<a::BlockStatement>(&copied.node)) {
            auto body = map_block(block->block);
            if (!body) return fail<a::StmtId>(body.error());
            block->block = *body;
        }
        for (auto& output_actual : output_.statements[next.value]->output_actuals)
            if (output_actual) {
                auto mapped = map_place(*output_actual);
                if (!mapped) return fail<a::StmtId>(mapped.error());
                output_actual = *mapped;
            }
        output_.syntax.statements[next] = std::move(copied);
        return next;
    }

    Result<a::BlockId> map_block(a::BlockId id) {
        if (id.value >= block_map_.size() ||
            id.value >= source_.block_symbols.size() ||
            output_.syntax.blocks.size() >= std::numeric_limits<std::uint32_t>::max())
            return fail<a::BlockId>(CompileError::invalid_semantic_ast);
        if (block_map_[id.value]) return *block_map_[id.value];
        const auto next = a::BlockId{static_cast<std::uint32_t>(output_.syntax.blocks.size())};
        block_map_[id.value] = next;
        output_.syntax.blocks.push_back(source_.syntax.blocks[id]);
        output_.block_symbols.push_back(source_.block_symbols[id]);
        auto copied = source_.syntax.blocks[id];
        for (auto& declaration : copied.declarations) {
            Result<bool> mapped = std::holds_alternative<a::VariableDecl>(declaration)
                ? map_variable(std::get<a::VariableDecl>(declaration))
                : map_constant(std::get<a::ConstantDecl>(declaration));
            if (!mapped) return fail<a::BlockId>(mapped.error());
        }
        for (auto& statement : copied.statements) {
            auto mapped = map_statement(statement);
            if (!mapped) return fail<a::BlockId>(mapped.error());
            statement = *mapped;
        }
        output_.syntax.blocks[next] = std::move(copied);
        return next;
    }
};
} // namespace

SemanticAstCompactor::Result SemanticAstCompactor::compact(
    const s::Program& source) noexcept {
    try {
        return Compactor{source}.run();
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

} // namespace facio::compiler::implementations
