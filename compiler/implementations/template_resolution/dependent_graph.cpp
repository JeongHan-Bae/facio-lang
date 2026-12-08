#include "dependent_graph.hpp"

#include <algorithm>
#include <limits>
#include <new>
#include <ranges>
#include <utility>

namespace facio::compiler::implementations {
namespace {
namespace a = domain::ast;
using Graph = DependentGraph;
template<class T> using Result = CompileOutcome<T>;

template<class T>
Result<T> fail(CompileError code, domain::SourceSpan source = {}) {
    return CompileFailure{code, source, {}};
}
template<class T>
Result<T> fail(CompileFailure error) { return error; }

class Collector {
public:
    explicit Collector(const a::Program& source)
        : source_(source), expression_uses_(source.expressions.size()) {}

    Result<Graph> run() {
        for (std::size_t i = 0; i < source_.templates.size(); ++i) {
            const auto& declaration = source_.templates[i];
            if (i >= std::numeric_limits<std::uint32_t>::max())
                return fail<Graph>(CompileError::program_too_large, declaration.source);
            Graph::Candidate candidate{static_cast<std::uint32_t>(i),
                Graph::Kind::record, {},
                static_cast<std::uint32_t>(declaration.value_formals.size()),
                declaration.constraint, declaration.head_source};
            if (const auto* record = std::get_if<a::StructDef>(&declaration.declaration)) {
                candidate.name = record->name;
            } else if (const auto* procedure = std::get_if<a::Procedure>(&declaration.declaration)) {
                candidate.kind = Graph::Kind::procedure;
                candidate.name = procedure->name;
                for (const auto& parameter : procedure->parameters) {
                    candidate.signature_types.push_back(parameter.type.source);
                    candidate.parameter_modes.push_back(parameter.mode);
                }
            } else {
                const auto& function = std::get<a::ConstevalFunction>(declaration.declaration);
                candidate.kind = Graph::Kind::function;
                candidate.name = function.name;
                candidate.signature_types.push_back(function.result_type.source);
                for (const auto& parameter : function.parameters) {
                    candidate.signature_types.push_back(parameter.type.source);
                    candidate.parameter_modes.push_back(parameter.mode);
                }
            }
            graph_.candidates.push_back(std::move(candidate));
        }

        for (const auto& item : source_.globals) {
            if (const auto* variable = std::get_if<a::VariableDecl>(&item)) {
                add_type(variable->type);
            } else if (const auto* constant = std::get_if<a::ConstantDecl>(&item)) {
                add_type(constant->type);
            } else if (const auto* record = std::get_if<a::StructDef>(&item)) {
                for (const auto& field : record->fields) add_type(field.type);
            } else if (const auto* function = std::get_if<a::ConstevalFunction>(&item)) {
                add_type(function->result_type);
                for (const auto& parameter : function->parameters) add_type(parameter.type);
            }
        }
        for (const auto& procedure : source_.procedures)
            for (const auto& parameter : procedure.parameters) add_type(parameter.type);
        for (std::size_t i = 0; i < source_.templates.size(); ++i) {
            const auto& declaration = source_.templates[i];
            for (const auto& formal : declaration.value_formals)
                add_type(formal.type, static_cast<std::uint32_t>(i));
            if (const auto* record = std::get_if<a::StructDef>(&declaration.declaration)) {
                for (const auto& field : record->fields)
                    add_type(field.type, static_cast<std::uint32_t>(i));
            } else if (const auto* procedure = std::get_if<a::Procedure>(&declaration.declaration)) {
                for (const auto& parameter : procedure->parameters)
                    add_type(parameter.type, static_cast<std::uint32_t>(i));
            } else {
                const auto& function = std::get<a::ConstevalFunction>(declaration.declaration);
                add_type(function.result_type, static_cast<std::uint32_t>(i));
                for (const auto& parameter : function.parameters)
                    add_type(parameter.type, static_cast<std::uint32_t>(i));
            }
        }
        for (const auto& block : source_.blocks)
            for (const auto& declaration : block.declarations)
                std::visit([&](const auto& item) { add_type(item.type); }, declaration);
        for (std::size_t i = 0; i < source_.expressions.size(); ++i) {
            const auto& expression = source_.expressions[i];
            if (const auto* call = std::get_if<a::CallExpr>(&expression.node);
                call && !call->template_arguments.empty())
                expression_uses_[i] = add_use(Graph::UseKind::function_call, call->name,
                    call->template_arguments, expression.source, a::ExprId{static_cast<std::uint32_t>(i)});
            if (const auto* record = std::get_if<a::RecordLiteral>(&expression.node);
                record && !record->template_arguments.empty())
                expression_uses_[i] = add_use(Graph::UseKind::constructor, record->type_name,
                    record->template_arguments, expression.source, a::ExprId{static_cast<std::uint32_t>(i)});
            if (const auto* field = std::get_if<a::FieldAccess>(&expression.node))
                graph_.projections.push_back({field->base, std::nullopt,
                    field->field, expression.source});
        }
        for (const auto& statement : source_.statements)
            if (const auto* call = std::get_if<a::Call>(&statement.node);
                call && !call->template_arguments.empty())
                add_use(Graph::UseKind::procedure_call, call->name,
                    call->template_arguments, statement.source, std::nullopt);
        for (std::size_t i = 0; i < source_.places.size(); ++i)
            for (const auto& step : source_.places[i].steps)
                if (const auto* field = std::get_if<a::FieldStep>(&step))
                    graph_.projections.push_back({std::nullopt,
                        a::PlaceId{static_cast<std::uint32_t>(i)}, field->name, field->source});

        for (std::size_t i = 0; i < graph_.uses.size(); ++i)
            for (const auto argument : graph_.uses[i].arguments) {
                auto walked = nested_uses(argument,
                    Graph::NodeKind::use, static_cast<std::uint32_t>(i));
                if (!walked) return fail<Graph>(walked.error());
            }
        for (std::size_t i = 0; i < graph_.candidates.size(); ++i)
            if (graph_.candidates[i].predicate) {
                auto walked = nested_uses(*graph_.candidates[i].predicate,
                    Graph::NodeKind::candidate, static_cast<std::uint32_t>(i));
                if (!walked) return fail<Graph>(walked.error());
            }
        return std::move(graph_);
    }

private:
    const a::Program& source_;
    Graph graph_;
    std::vector<std::optional<std::uint32_t>> expression_uses_;

    std::uint32_t add_use(Graph::UseKind kind, const std::string& name,
                          const std::vector<a::TemplateArgument>& arguments,
                          domain::SourceSpan source, std::optional<a::ExprId> expression) {
        const auto id = static_cast<std::uint32_t>(graph_.uses.size());
        Graph::Use use{kind, name, {}, {}, source, expression};
        for (const auto& argument : arguments) use.arguments.push_back(argument.value);
        const auto expected_kind = kind == Graph::UseKind::type || kind == Graph::UseKind::constructor
            ? Graph::Kind::record : kind == Graph::UseKind::procedure_call
                ? Graph::Kind::procedure : Graph::Kind::function;
        for (std::size_t i = 0; i < graph_.candidates.size(); ++i)
            if (graph_.candidates[i].kind == expected_kind &&
                graph_.candidates[i].name == name &&
                graph_.candidates[i].arity == arguments.size())
                use.candidates.push_back(static_cast<std::uint32_t>(i));
        graph_.uses.push_back(std::move(use));
        return id;
    }

    void add_type(const a::TypeRef& type, std::optional<std::uint32_t> owner = std::nullopt) {
        if (type.template_arguments.empty()) return;
        const auto use = add_use(Graph::UseKind::type, type.name,
            type.template_arguments, type.source, std::nullopt);
        if (owner)
            graph_.edges.push_back({Graph::NodeKind::candidate, *owner,
                Graph::NodeKind::use, use, type.source});
    }

    Result<bool> nested_uses(a::ExprId id, Graph::NodeKind owner_kind,
                             std::uint32_t owner, std::uint32_t depth = 0) {
        if (id.value >= source_.expressions.size() || depth > 512)
            return fail<bool>(CompileError::invalid_semantic_ast);
        if (expression_uses_[id.value] &&
            (owner_kind != Graph::NodeKind::use || *expression_uses_[id.value] != owner))
            graph_.edges.push_back({owner_kind, owner, Graph::NodeKind::use,
                *expression_uses_[id.value], source_.expressions[id].source});
        const auto& node = source_.expressions[id].node;
        const auto child = [&](a::ExprId next) {
            return nested_uses(next, owner_kind, owner, depth + 1);
        };
        if (const auto* grouped = std::get_if<a::Grouped>(&node)) return child(grouped->inner);
        if (const auto* unary = std::get_if<a::Unary>(&node)) return child(unary->operand);
        if (const auto* binary = std::get_if<a::Binary>(&node)) {
            auto left = child(binary->left);
            if (!left) return left;
            return child(binary->right);
        }
        if (const auto* call = std::get_if<a::CallExpr>(&node)) {
            for (const auto& argument : call->template_arguments) {
                auto result = child(argument.value);
                if (!result) return result;
            }
            for (const auto argument : call->arguments) {
                auto result = child(argument);
                if (!result) return result;
            }
        } else if (const auto* projection = std::get_if<a::FieldAccess>(&node)) {
            return child(projection->base);
        } else if (const auto* index = std::get_if<a::IndexAccess>(&node)) {
            auto base = child(index->base);
            if (!base) return base;
            return child(index->index);
        } else if (const auto* record = std::get_if<a::RecordLiteral>(&node)) {
            for (const auto& argument : record->template_arguments) {
                auto result = child(argument.value);
                if (!result) return result;
            }
            for (const auto& member : record->fields) {
                auto result = child(member.value);
                if (!result) return result;
            }
        } else if (const auto* list = std::get_if<a::ArrayList>(&node)) {
            for (const auto element : list->elements) {
                auto result = child(element);
                if (!result) return result;
            }
        } else if (const auto* repeat = std::get_if<a::ArrayRepeat>(&node)) {
            auto value = child(repeat->value);
            if (!value) return value;
            return child(repeat->count);
        } else if (const auto* braces = std::get_if<a::BraceInitializer>(&node)) {
            for (const auto element : braces->elements) {
                auto result = child(element);
                if (!result) return result;
            }
            for (const auto& initializer : braces->fields) {
                auto result = child(initializer.value);
                if (!result) return result;
            }
        }
        return true;
    }
};
} // namespace

DependentGraphCollector::Result DependentGraphCollector::collect(const a::Program& source) noexcept {
    try {
        return Collector{source}.run();
    } catch (const std::bad_alloc&) {
        return CompileFailure{CompileError::out_of_memory, {}, {}};
    } catch (...) {
        return CompileFailure{CompileError::internal_error, {}, {}};
    }
}

} // namespace facio::compiler::implementations
