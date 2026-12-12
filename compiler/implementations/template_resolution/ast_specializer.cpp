#include "ast_specializer.hpp"

#include <limits>
#include <new>
#include <optional>
#include <unordered_map>
#include <utility>

namespace facio::compiler::implementations {
namespace {
namespace a = domain::ast;
template<class T> using Result = AstSpecializer::Result<T>;
template<class T> Result<T> fail(CompileError error) { return jh::meta::unexpected{error}; }

class Cloner {
public:
    Cloner(a::Program& arena, const std::vector<TemplateBinding>& bindings)
        : arena_(arena), expression_limit_(arena.expressions.size()),
          place_limit_(arena.places.size()), statement_limit_(arena.statements.size()),
          block_limit_(arena.blocks.size()) {
        for (const auto& binding : bindings)
            bindings_.emplace(binding.name, binding.value);
    }

    Result<a::StructDef> record(a::StructDef definition, std::string name) {
        definition.name = std::move(name);
        for (auto& field : definition.fields) {
            auto type = clone_type(field.type);
            if (!type) return fail<a::StructDef>(type.error());
            if (field.extent) {
                auto extent = clone_expression(*field.extent);
                if (!extent) return fail<a::StructDef>(extent.error());
                field.extent = *extent;
            }
        }
        return definition;
    }

    Result<a::Procedure> procedure(a::Procedure definition, std::string name) {
        definition.name = std::move(name);
        for (auto& parameter : definition.parameters) {
            auto type = clone_parameter(parameter);
            if (!type) return fail<a::Procedure>(type.error());
        }
        ScopeFrame scope{shadowed_};
        for (const auto& parameter : definition.parameters) scope.add(parameter.name);
        auto body = clone_block(definition.body, 0);
        if (!body) return fail<a::Procedure>(body.error());
        definition.body = *body;
        return definition;
    }

    Result<a::ConstevalFunction> function(a::ConstevalFunction definition,
                                          std::string name) {
        definition.name = std::move(name);
        auto result = clone_type(definition.result_type);
        if (!result) return fail<a::ConstevalFunction>(result.error());
        if (definition.result_extent) {
            auto extent = clone_expression(*definition.result_extent);
            if (!extent) return fail<a::ConstevalFunction>(extent.error());
            definition.result_extent = *extent;
        }
        for (auto& parameter : definition.parameters) {
            auto type = clone_parameter(parameter);
            if (!type) return fail<a::ConstevalFunction>(type.error());
        }
        ScopeFrame scope{shadowed_};
        for (const auto& parameter : definition.parameters) scope.add(parameter.name);
        auto body = clone_block(definition.body, 0);
        if (!body) return fail<a::ConstevalFunction>(body.error());
        definition.body = *body;
        return definition;
    }

    Result<a::ExprId> expression(a::ExprId source) {
        return clone_expression(source);
    }

    Result<a::TypeRef> type_ref(a::TypeRef source) {
        auto checked = clone_type(source);
        if (!checked) return fail<a::TypeRef>(checked.error());
        return source;
    }

private:
    class ScopeFrame {
    public:
        explicit ScopeFrame(std::unordered_map<std::string, std::uint32_t>& shadowed)
            : shadowed_(shadowed) {}
        ScopeFrame(const ScopeFrame&) = delete;
        ScopeFrame& operator=(const ScopeFrame&) = delete;
        ~ScopeFrame() {
            for (const auto& name : added_) {
                auto found = shadowed_.find(name);
                if (found != shadowed_.end() && --found->second == 0)
                    shadowed_.erase(found);
            }
        }
        void add(const std::string& name) {
            ++shadowed_[name];
            added_.push_back(name);
        }
    private:
        std::unordered_map<std::string, std::uint32_t>& shadowed_;
        std::vector<std::string> added_;
    };

    a::Program& arena_;
    std::size_t expression_limit_;
    std::size_t place_limit_;
    std::size_t statement_limit_;
    std::size_t block_limit_;
    std::unordered_map<std::string, std::variant<std::int32_t, bool, std::string>> bindings_;
    std::unordered_map<std::string, std::uint32_t> shadowed_;

    Result<a::ExprId> append_expression(a::Expression expression) {
        if (arena_.expressions.size() >= std::numeric_limits<std::uint32_t>::max())
            return fail<a::ExprId>(CompileError::program_too_large);
        const auto id = a::ExprId{static_cast<std::uint32_t>(arena_.expressions.size())};
        arena_.expressions.push_back(std::move(expression));
        return id;
    }

    Result<a::ExprId> bound_expression(const TemplateBinding& binding,
                                     domain::SourceSpan origin) {
        if (const auto* alias = std::get_if<std::string>(&binding.value))
            return append_expression({a::Name{*alias}, origin});
        if (const auto* boolean = std::get_if<bool>(&binding.value))
            return append_expression({a::BoolLiteral{*boolean}, origin});
        const auto scalar = std::get<std::int32_t>(binding.value);
        if (scalar >= 0)
            return append_expression({a::IntLiteral{std::to_string(scalar)}, origin});
        const auto magnitude = static_cast<std::uint64_t>(
            0 - static_cast<std::int64_t>(scalar));
        auto digits = append_expression({a::IntLiteral{std::to_string(magnitude)}, origin});
        if (!digits) return digits;
        return append_expression({a::Unary{a::UnaryOp::negate, *digits}, origin});
    }

    Result<bool> clone_type(a::TypeRef& type) {
        for (auto& argument : type.template_arguments) {
            auto value = clone_expression(argument.value);
            if (!value) return fail<bool>(value.error());
            argument.value = *value;
        }
        return true;
    }

    Result<bool> clone_parameter(a::Parameter& parameter) {
        auto type = clone_type(parameter.type);
        if (!type) return type;
        if (parameter.extent) {
            auto extent = clone_expression(*parameter.extent);
            if (!extent) return fail<bool>(extent.error());
            parameter.extent = *extent;
        }
        return true;
    }

    Result<a::ExprId> clone_expression(a::ExprId old, std::uint32_t depth = 0) {
        if (old.value >= expression_limit_ || depth > 512)
            return fail<a::ExprId>(CompileError::invalid_semantic_ast);
        auto expression = arena_.expressions[old];
        if (const auto* name = std::get_if<a::Name>(&expression.node);
            name && !shadowed_.contains(name->value)) {
            const auto binding = bindings_.find(name->value);
            if (binding != bindings_.end())
                return bound_expression({binding->first, binding->second}, expression.source);
        }
        const auto child = [&](a::ExprId& id) -> Result<bool> {
            auto cloned = clone_expression(id, depth + 1);
            if (!cloned) return fail<bool>(cloned.error());
            id = *cloned;
            return true;
        };
        if (auto* group = std::get_if<a::Grouped>(&expression.node)) {
            auto done = child(group->inner);
            if (!done) return fail<a::ExprId>(done.error());
        } else if (auto* unary = std::get_if<a::Unary>(&expression.node)) {
            auto done = child(unary->operand);
            if (!done) return fail<a::ExprId>(done.error());
        } else if (auto* binary = std::get_if<a::Binary>(&expression.node)) {
            auto left = child(binary->left);
            if (!left) return fail<a::ExprId>(left.error());
            auto right = child(binary->right);
            if (!right) return fail<a::ExprId>(right.error());
        } else if (auto* call = std::get_if<a::CallExpr>(&expression.node)) {
            for (auto& argument : call->template_arguments) {
                auto done = child(argument.value);
                if (!done) return fail<a::ExprId>(done.error());
            }
            for (auto& argument : call->arguments) {
                auto done = child(argument);
                if (!done) return fail<a::ExprId>(done.error());
            }
        } else if (auto* projection = std::get_if<a::FieldAccess>(&expression.node)) {
            auto done = child(projection->base);
            if (!done) return fail<a::ExprId>(done.error());
        } else if (auto* index = std::get_if<a::IndexAccess>(&expression.node)) {
            auto base = child(index->base);
            if (!base) return fail<a::ExprId>(base.error());
            auto at = child(index->index);
            if (!at) return fail<a::ExprId>(at.error());
        } else if (auto* record = std::get_if<a::RecordLiteral>(&expression.node)) {
            for (auto& argument : record->template_arguments) {
                auto done = child(argument.value);
                if (!done) return fail<a::ExprId>(done.error());
            }
            for (auto& initializer : record->fields) {
                auto done = child(initializer.value);
                if (!done) return fail<a::ExprId>(done.error());
            }
        } else if (auto* list = std::get_if<a::ArrayList>(&expression.node)) {
            for (auto& element : list->elements) {
                auto done = child(element);
                if (!done) return fail<a::ExprId>(done.error());
            }
        } else if (auto* repeat = std::get_if<a::ArrayRepeat>(&expression.node)) {
            auto value = child(repeat->value);
            if (!value) return fail<a::ExprId>(value.error());
            auto count = child(repeat->count);
            if (!count) return fail<a::ExprId>(count.error());
        } else if (auto* braces = std::get_if<a::BraceInitializer>(&expression.node)) {
            for (auto& element : braces->elements) {
                auto done = child(element);
                if (!done) return fail<a::ExprId>(done.error());
            }
            for (auto& initializer : braces->fields) {
                auto done = child(initializer.value);
                if (!done) return fail<a::ExprId>(done.error());
            }
        }
        return append_expression(std::move(expression));
    }

    Result<a::PlaceId> clone_place(a::PlaceId old, std::uint32_t depth) {
        if (old.value >= place_limit_ || depth > 512 ||
            arena_.places.size() >= std::numeric_limits<std::uint32_t>::max())
            return fail<a::PlaceId>(CompileError::invalid_semantic_ast);
        auto place = arena_.places[old];
        for (auto& step : place.steps)
            if (auto* index = std::get_if<a::IndexStep>(&step)) {
                auto value = clone_expression(index->index, depth + 1);
                if (!value) return fail<a::PlaceId>(value.error());
                index->index = *value;
            }
        const auto id = a::PlaceId{static_cast<std::uint32_t>(arena_.places.size())};
        arena_.places.push_back(std::move(place));
        return id;
    }

    Result<bool> clone_variable(a::VariableDecl& variable, std::uint32_t depth) {
        auto type = clone_type(variable.type);
        if (!type) return fail<bool>(type.error());
        if (variable.extent) {
            auto extent = clone_expression(*variable.extent, depth + 1);
            if (!extent) return fail<bool>(extent.error());
            variable.extent = *extent;
        }
        if (variable.initializer) {
            auto value = clone_expression(*variable.initializer, depth + 1);
            if (!value) return fail<bool>(value.error());
            variable.initializer = *value;
        }
        return true;
    }

    Result<a::StmtId> clone_statement(a::StmtId old, std::uint32_t depth) {
        if (old.value >= statement_limit_ || depth > 512 ||
            arena_.statements.size() >= std::numeric_limits<std::uint32_t>::max())
            return fail<a::StmtId>(CompileError::invalid_semantic_ast);
        auto statement = arena_.statements[old];
        if (auto* assign = std::get_if<a::Assignment>(&statement.node)) {
            auto target = clone_place(assign->target, depth + 1);
            if (!target) return fail<a::StmtId>(target.error());
            auto value = clone_expression(assign->value, depth + 1);
            if (!value) return fail<a::StmtId>(value.error());
            assign->target = *target;
            assign->value = *value;
        } else if (auto* parallel = std::get_if<a::ParallelAssignment>(&statement.node)) {
            for (auto& target : parallel->targets) {
                auto cloned = clone_place(target, depth + 1);
                if (!cloned) return fail<a::StmtId>(cloned.error());
                target = *cloned;
            }
            for (auto& value : parallel->values) {
                auto cloned = clone_expression(value, depth + 1);
                if (!cloned) return fail<a::StmtId>(cloned.error());
                value = *cloned;
            }
        } else if (auto* unpack = std::get_if<a::Unpack>(&statement.node)) {
            auto value = clone_expression(unpack->value, depth + 1);
            if (!value) return fail<a::StmtId>(value.error());
            unpack->value = *value;
            for (auto& binding : unpack->bindings) {
                auto target = clone_place(binding.target, depth + 1);
                if (!target) return fail<a::StmtId>(target.error());
                binding.target = *target;
            }
        } else if (auto* call = std::get_if<a::Call>(&statement.node)) {
            for (auto& argument : call->template_arguments) {
                auto value = clone_expression(argument.value, depth + 1);
                if (!value) return fail<a::StmtId>(value.error());
                argument.value = *value;
            }
            for (auto& argument : call->arguments) {
                auto value = clone_expression(argument, depth + 1);
                if (!value) return fail<a::StmtId>(value.error());
                argument = *value;
            }
        } else if (auto* branch = std::get_if<a::If>(&statement.node)) {
            std::optional<ScopeFrame> header_scope;
            if (branch->header) {
                header_scope.emplace(shadowed_);
                auto header = clone_variable(*branch->header, depth + 1);
                if (!header) return fail<a::StmtId>(header.error());
                header_scope->add(branch->header->name);
            }
            auto condition = clone_expression(branch->condition, depth + 1);
            if (!condition) return fail<a::StmtId>(condition.error());
            auto then_block = clone_block(branch->then_block, depth + 1);
            if (!then_block) return fail<a::StmtId>(then_block.error());
            branch->condition = *condition;
            branch->then_block = *then_block;
            if (branch->else_branch) {
                auto alternative = clone_statement(*branch->else_branch, depth + 1);
                if (!alternative) return alternative;
                branch->else_branch = *alternative;
            }
        } else if (auto* loop = std::get_if<a::While>(&statement.node)) {
            auto condition = clone_expression(loop->condition, depth + 1);
            if (!condition) return fail<a::StmtId>(condition.error());
            auto body = clone_block(loop->body, depth + 1);
            if (!body) return fail<a::StmtId>(body.error());
            loop->condition = *condition;
            loop->body = *body;
        } else if (auto* loop = std::get_if<a::For>(&statement.node)) {
            ScopeFrame header_scope{shadowed_};
            auto header = clone_variable(loop->header, depth + 1);
            if (!header) return fail<a::StmtId>(header.error());
            header_scope.add(loop->header.name);
            auto condition = clone_expression(loop->condition, depth + 1);
            if (!condition) return fail<a::StmtId>(condition.error());
            auto body = clone_block(loop->body, depth + 1);
            if (!body) return fail<a::StmtId>(body.error());
            auto step = clone_statement(loop->step, depth + 1);
            if (!step) return fail<a::StmtId>(step.error());
            loop->condition = *condition;
            loop->body = *body;
            loop->step = *step;
        } else if (auto* returned = std::get_if<a::Return>(&statement.node)) {
            if (returned->value) {
                auto value = clone_expression(*returned->value, depth + 1);
                if (!value) return fail<a::StmtId>(value.error());
                returned->value = *value;
            }
        } else if (auto* block = std::get_if<a::BlockStatement>(&statement.node)) {
            auto body = clone_block(block->block, depth + 1);
            if (!body) return fail<a::StmtId>(body.error());
            block->block = *body;
        }
        const auto id = a::StmtId{static_cast<std::uint32_t>(arena_.statements.size())};
        arena_.statements.push_back(std::move(statement));
        return id;
    }

    Result<a::BlockId> clone_block(a::BlockId old, std::uint32_t depth) {
        if (old.value >= block_limit_ || depth > 512 ||
            arena_.blocks.size() >= std::numeric_limits<std::uint32_t>::max())
            return fail<a::BlockId>(CompileError::invalid_semantic_ast);
        auto block = arena_.blocks[old];
        ScopeFrame scope{shadowed_};
        for (auto& declaration : block.declarations) {
            if (auto* variable = std::get_if<a::VariableDecl>(&declaration)) {
                auto cloned = clone_variable(*variable, depth);
                if (!cloned) return fail<a::BlockId>(cloned.error());
                scope.add(variable->name);
            } else {
                auto& constant = std::get<a::ConstantDecl>(declaration);
                auto type = clone_type(constant.type);
                if (!type) return fail<a::BlockId>(type.error());
                if (constant.extent) {
                    auto extent = clone_expression(*constant.extent, depth + 1);
                    if (!extent) return fail<a::BlockId>(extent.error());
                    constant.extent = *extent;
                }
                auto value = clone_expression(constant.value, depth + 1);
                if (!value) return fail<a::BlockId>(value.error());
                constant.value = *value;
                scope.add(constant.name);
            }
        }
        for (auto& statement : block.statements) {
            auto cloned = clone_statement(statement, depth + 1);
            if (!cloned) return fail<a::BlockId>(cloned.error());
            statement = *cloned;
        }
        const auto id = a::BlockId{static_cast<std::uint32_t>(arena_.blocks.size())};
        arena_.blocks.push_back(std::move(block));
        return id;
    }
};

template<class T, class Action>
Result<T> specialize(a::Program& arena, T definition,
                     const std::vector<TemplateBinding>& bindings,
                     std::string name, Action action) noexcept {
    try {
        Cloner cloner{arena, bindings};
        return (cloner.*action)(std::move(definition), std::move(name));
    } catch (const std::bad_alloc&) {
        return fail<T>(CompileError::out_of_memory);
    } catch (...) {
        return fail<T>(CompileError::internal_error);
    }
}
} // namespace

AstSpecializer::Result<a::StructDef> AstSpecializer::record(
    a::Program& arena, a::StructDef definition,
    const std::vector<TemplateBinding>& bindings,
    std::string name) noexcept {
    return specialize(arena, std::move(definition), bindings, std::move(name),
                      &Cloner::record);
}

AstSpecializer::Result<a::Procedure> AstSpecializer::procedure(
    a::Program& arena, a::Procedure definition,
    const std::vector<TemplateBinding>& bindings,
    std::string name) noexcept {
    return specialize(arena, std::move(definition), bindings, std::move(name),
                      &Cloner::procedure);
}

AstSpecializer::Result<a::ConstevalFunction> AstSpecializer::function(
    a::Program& arena, a::ConstevalFunction definition,
    const std::vector<TemplateBinding>& bindings,
    std::string name) noexcept {
    return specialize(arena, std::move(definition), bindings, std::move(name),
                      &Cloner::function);
}

AstSpecializer::Result<a::ExprId> AstSpecializer::expression(
    a::Program& arena, a::ExprId source,
    const std::vector<TemplateBinding>& bindings) noexcept {
    try {
        return Cloner{arena, bindings}.expression(source);
    } catch (const std::bad_alloc&) {
        return fail<a::ExprId>(CompileError::out_of_memory);
    } catch (...) {
        return fail<a::ExprId>(CompileError::internal_error);
    }
}

AstSpecializer::Result<a::TypeRef> AstSpecializer::type_ref(
    a::Program& arena, a::TypeRef source,
    const std::vector<TemplateBinding>& bindings) noexcept {
    try {
        return Cloner{arena, bindings}.type_ref(std::move(source));
    } catch (const std::bad_alloc&) {
        return fail<a::TypeRef>(CompileError::out_of_memory);
    } catch (...) {
        return fail<a::TypeRef>(CompileError::internal_error);
    }
}

} // namespace facio::compiler::implementations
