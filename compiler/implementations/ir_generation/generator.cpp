#include "generator.hpp"

#include <algorithm>
#include <limits>
#include <new>
#include <utility>

namespace facio::compiler::implementations {
namespace {

namespace a = domain::ast;
namespace s = domain::semantic_ast;
namespace h = domain::typed_ir;
template<class T> using Result = jh::meta::expected<T, CompileError>;
template<class T> Result<T> fail(CompileError error) { return jh::meta::unexpected{error}; }

h::TypeKind type_kind(s::TypeKind kind) noexcept {
    switch (kind) {
    case s::TypeKind::int32: return h::TypeKind::int32;
    case s::TypeKind::boolean: return h::TypeKind::boolean;
    case s::TypeKind::record: return h::TypeKind::record;
    case s::TypeKind::array: return h::TypeKind::array;
    }
    return h::TypeKind::int32;
}

h::SymbolKind symbol_kind(s::SymbolKind kind) noexcept {
    switch (kind) {
    case s::SymbolKind::constant: return h::SymbolKind::constant;
    case s::SymbolKind::global: return h::SymbolKind::global;
    case s::SymbolKind::input: return h::SymbolKind::input;
    case s::SymbolKind::output: return h::SymbolKind::output;
    case s::SymbolKind::local: return h::SymbolKind::local;
    case s::SymbolKind::parameter: return h::SymbolKind::parameter;
    }
    return h::SymbolKind::local;
}

h::ConstState constant_state(s::ConstState state) noexcept {
    switch (state) {
    case s::ConstState::unknown: return h::ConstState::unknown;
    case s::ConstState::known: return h::ConstState::known;
    case s::ConstState::would_trap: return h::ConstState::would_trap;
    }
    return h::ConstState::unknown;
}

h::UnaryOp unary_op(a::UnaryOp op) noexcept {
    return op == a::UnaryOp::negate ? h::UnaryOp::negate : h::UnaryOp::logical_not;
}

h::BinaryOp binary_op(a::BinaryOp op) noexcept {
    switch (op) {
    case a::BinaryOp::add: return h::BinaryOp::add;
    case a::BinaryOp::subtract: return h::BinaryOp::subtract;
    case a::BinaryOp::multiply: return h::BinaryOp::multiply;
    case a::BinaryOp::divide: return h::BinaryOp::divide;
    case a::BinaryOp::modulo: return h::BinaryOp::modulo;
    case a::BinaryOp::less: return h::BinaryOp::less;
    case a::BinaryOp::less_equal: return h::BinaryOp::less_equal;
    case a::BinaryOp::greater: return h::BinaryOp::greater;
    case a::BinaryOp::greater_equal: return h::BinaryOp::greater_equal;
    case a::BinaryOp::equal: return h::BinaryOp::equal;
    case a::BinaryOp::not_equal: return h::BinaryOp::not_equal;
    case a::BinaryOp::logical_and: return h::BinaryOp::logical_and;
    case a::BinaryOp::logical_or: return h::BinaryOp::logical_or;
    }
    return h::BinaryOp::add;
}

h::AssignOp assign_op(a::AssignOp op) noexcept {
    switch (op) {
    case a::AssignOp::replace: return h::AssignOp::replace;
    case a::AssignOp::add: return h::AssignOp::add;
    case a::AssignOp::subtract: return h::AssignOp::subtract;
    }
    return h::AssignOp::replace;
}

h::IntrinsicKind intrinsic_kind(a::IntrinsicKind kind) noexcept {
    switch (kind) {
    case a::IntrinsicKind::present: return h::IntrinsicKind::present;
    case a::IntrinsicKind::yield: return h::IntrinsicKind::yield;
    case a::IntrinsicKind::halt: return h::IntrinsicKind::halt;
    case a::IntrinsicKind::wait_input: return h::IntrinsicKind::wait_input;
    case a::IntrinsicKind::trap: return h::IntrinsicKind::trap;
    }
    return h::IntrinsicKind::trap;
}

std::vector<h::ExprId> values(const std::vector<a::ExprId>& input) {
    std::vector<h::ExprId> output;
    output.reserve(input.size());
    for (auto id : input) output.push_back(id.value);
    return output;
}

std::vector<h::PlaceId> places(const std::vector<a::PlaceId>& input) {
    std::vector<h::PlaceId> output;
    output.reserve(input.size());
    for (auto id : input) output.push_back(id.value);
    return output;
}

Result<h::ValueNode> value_node(const a::Expression& raw, const s::Expression& typed) {
    if (const auto* node = std::get_if<a::IntLiteral>(&raw.node)) return h::ValueNode{h::Integer{node->digits}};
    if (const auto* node = std::get_if<a::BoolLiteral>(&raw.node)) return h::ValueNode{h::Boolean{node->value}};
    if (std::holds_alternative<a::Name>(raw.node)) {
        if (!typed.binding) return fail<h::ValueNode>(CompileError::invalid_semantic_ast);
        return h::ValueNode{h::Read{*typed.binding}};
    }
    if (const auto* node = std::get_if<a::Grouped>(&raw.node)) return h::ValueNode{h::Group{node->inner.value}};
    if (const auto* node = std::get_if<a::Unary>(&raw.node))
        return h::ValueNode{h::Unary{unary_op(node->op), node->operand.value}};
    if (const auto* node = std::get_if<a::Binary>(&raw.node))
        return h::ValueNode{h::Binary{binary_op(node->op), node->left.value, node->right.value}};
    if (const auto* node = std::get_if<a::FieldAccess>(&raw.node))
        return h::ValueNode{h::ExtractField{node->base.value, node->field}};
    if (const auto* node = std::get_if<a::IndexAccess>(&raw.node))
        return h::ValueNode{h::CheckedIndex{node->base.value, node->index.value}};
    if (const auto* node = std::get_if<a::RecordLiteral>(&raw.node)) {
        h::ConstructRecord output{node->type_name, {}};
        for (const auto& field : node->fields) output.fields.push_back({field.name, field.value.value, field.source});
        return h::ValueNode{std::move(output)};
    }
    if (const auto* node = std::get_if<a::ArrayList>(&raw.node))
        return h::ValueNode{h::ConstructArrayList{values(node->elements)}};
    if (const auto* node = std::get_if<a::ArrayRepeat>(&raw.node))
        return h::ValueNode{h::ConstructArrayRepeat{node->value.value, node->count.value, true}};
    if (const auto* node = std::get_if<a::CallExpr>(&raw.node))
        return h::ValueNode{h::ConstevalCall{node->name, values(node->arguments)}};
    return fail<h::ValueNode>(CompileError::invalid_semantic_ast);
}

Result<h::StatementNode> statement_node(const a::Statement& raw, const s::Program& source) {
    if (const auto* node = std::get_if<a::Assignment>(&raw.node))
        return h::StatementNode{h::Assign{node->target.value, assign_op(node->op), node->value.value}};
    if (const auto* node = std::get_if<a::ParallelAssignment>(&raw.node))
        return h::StatementNode{h::ParallelAssign{places(node->targets), values(node->values)}};
    if (const auto* node = std::get_if<a::Unpack>(&raw.node)) {
        h::Unpack output{{}, node->value.value};
        for (const auto& binding : node->bindings)
            output.bindings.push_back({binding.field, binding.target.value, binding.source});
        return h::StatementNode{std::move(output)};
    }
    if (const auto* node = std::get_if<a::Call>(&raw.node)) {
        const auto found = std::ranges::find_if(source.procedures,
            [&](const s::Procedure& proc) { return proc.name == node->name; });
        if (found == source.procedures.end()) return fail<h::StatementNode>(CompileError::invalid_semantic_ast);
        return h::StatementNode{h::Call{static_cast<h::ProcedureId>(found - source.procedures.begin()),
                                      values(node->arguments)}};
    }
    if (const auto* node = std::get_if<a::IntrinsicCall>(&raw.node))
        return h::StatementNode{h::Intrinsic{intrinsic_kind(node->kind)}};
    if (const auto* node = std::get_if<a::If>(&raw.node))
        return h::StatementNode{h::If{node->condition.value, node->then_block.value,
            node->else_branch ? std::optional<h::StmtId>{node->else_branch->value} : std::nullopt}};
    if (const auto* node = std::get_if<a::While>(&raw.node))
        return h::StatementNode{h::While{node->condition.value, node->body.value}};
    if (const auto* node = std::get_if<a::Return>(&raw.node))
        return h::StatementNode{h::Return{node->value
            ? std::optional<h::ExprId>{node->value->value} : std::nullopt}};
    if (std::holds_alternative<a::Break>(raw.node)) return h::StatementNode{h::Break{}};
    if (std::holds_alternative<a::Continue>(raw.node)) return h::StatementNode{h::Continue{}};
    if (const auto* node = std::get_if<a::BlockStatement>(&raw.node))
        return h::StatementNode{h::BlockStatement{node->block.value}};
    return fail<h::StatementNode>(CompileError::invalid_semantic_ast);
}

std::optional<h::SymbolId> symbol_for(const s::Program& source, const std::string& name,
                                      domain::SourceSpan span) {
    for (h::SymbolId i = 0; i < source.symbols.size(); ++i)
        if (source.symbols[i].name == name && source.symbols[i].source.begin == span.begin &&
            source.symbols[i].source.end == span.end) return i;
    return std::nullopt;
}

Result<h::Declaration> declaration(const a::VariableDecl& raw, const s::Program& source) {
    auto symbol = symbol_for(source, raw.name, raw.source);
    if (!symbol) return fail<h::Declaration>(CompileError::invalid_semantic_ast);
    return h::Declaration{*symbol,
        raw.extent ? std::optional<h::ExprId>{raw.extent->value} : std::nullopt,
        raw.initializer ? std::optional<h::ExprId>{raw.initializer->value} : std::nullopt,
        raw.source};
}

Result<h::Declaration> declaration(const a::ConstantDecl& raw, const s::Program& source) {
    auto symbol = symbol_for(source, raw.name, raw.source);
    if (!symbol) return fail<h::Declaration>(CompileError::invalid_semantic_ast);
    return h::Declaration{*symbol, std::nullopt, raw.value.value, raw.source};
}

Result<bool> flatten_constant(const s::Program& source, const s::ConstantValue& value,
                              std::vector<std::int32_t>& cells) {
    if (value.type >= source.types.size()) return fail<bool>(CompileError::invalid_semantic_ast);
    const auto& type = source.types[value.type];
    if (type.kind == s::TypeKind::int32 || type.kind == s::TypeKind::boolean) {
        if (cells.size() >= std::numeric_limits<std::uint32_t>::max() ||
            (type.kind == s::TypeKind::boolean && value.scalar != 0 && value.scalar != 1))
            return fail<bool>(CompileError::program_too_large);
        cells.push_back(value.scalar);
    } else if (type.kind == s::TypeKind::array) {
        const bool repeated = value.repeat_count != 0;
        if ((repeated && (value.repeat_count != type.length || value.elements.size() != 1)) ||
            (!repeated && value.elements.size() != type.length))
            return fail<bool>(CompileError::invalid_semantic_ast);
        for (std::uint32_t i = 0; i < type.length; ++i) {
            const auto& item = value.elements[repeated ? 0 : i];
            if (item.type != type.element) return fail<bool>(CompileError::invalid_semantic_ast);
            auto status = flatten_constant(source, item, cells);
            if (!status) return status;
        }
    } else {
        if (value.fields.size() != type.fields.size()) return fail<bool>(CompileError::invalid_semantic_ast);
        for (const auto& field : type.fields) {
            const auto found = std::ranges::find_if(value.fields,
                [&](const auto& item) { return item.first == field.name; });
            if (found == value.fields.end() || found->second.type != field.type)
                return fail<bool>(CompileError::invalid_semantic_ast);
            auto status = flatten_constant(source, found->second, cells);
            if (!status) return status;
        }
    }
    return true;
}

} // namespace

HighIrGenerator::Result HighIrGenerator::generate(const s::Program& source) noexcept {
    try {
        if (source.expressions.size() != source.syntax.expressions.size() ||
            source.places.size() != source.syntax.places.size() ||
            source.statements.size() != source.syntax.statements.size())
            return fail<h::Program>(CompileError::invalid_semantic_ast);
        h::Program output;
        output.types.reserve(source.types.size());
        for (const auto& type : source.types) {
            h::Type target{type_kind(type.kind), type.name, type.element, type.length, {}, type.source};
            for (const auto& field : type.fields) target.fields.push_back({field.name, field.type, field.source});
            output.types.push_back(std::move(target));
        }
        output.symbols.reserve(source.symbols.size());
        std::vector<bool> global_constants(source.symbols.size(), false);
        for (const auto& item : source.syntax.globals) {
            if (const auto* constant = std::get_if<a::ConstantDecl>(&item)) {
                auto id = symbol_for(source, constant->name, constant->source);
                if (!id) return fail<h::Program>(CompileError::invalid_semantic_ast);
                global_constants[*id] = true;
            }
        }
        for (std::size_t i = 0; i < source.symbols.size(); ++i) {
            const auto& symbol = source.symbols[i];
            h::Symbol target{symbol.name, symbol.type, symbol_kind(symbol.kind),
                symbol.constant.state == s::ConstState::known, symbol.constant.value, symbol.source};
            target.compile_time_only = symbol.compile_time_only;
            if (global_constants[i] && symbol.evaluated) {
                std::vector<std::int32_t> cells;
                auto status = flatten_constant(source, *symbol.evaluated, cells);
                if (!status) return fail<h::Program>(status.error());
                target.static_cells = std::move(cells);
            }
            output.symbols.push_back(std::move(target));
        }
        output.values.reserve(source.expressions.size());
        for (std::size_t i = 0; i < source.expressions.size(); ++i) {
            if (!source.expressions[i]) return fail<h::Program>(CompileError::invalid_semantic_ast);
            auto node = value_node(source.syntax.expressions[i], *source.expressions[i]);
            if (!node) return fail<h::Program>(node.error());
            const auto& fact = *source.expressions[i];
            output.values.push_back({std::move(*node), fact.type, constant_state(fact.constant.state),
                fact.constant.value, fact.constant.trap_origin,
                fact.compile_time_evaluable, fact.may_trap, fact.source});
        }
        output.places.reserve(source.places.size());
        for (std::size_t i = 0; i < source.places.size(); ++i) {
            if (!source.places[i]) return fail<h::Program>(CompileError::invalid_semantic_ast);
            const auto& raw = source.syntax.places[i];
            const auto& fact = *source.places[i];
            h::Place place{fact.root, {}, fact.type, fact.may_trap, fact.source};
            for (const auto& step : raw.steps) {
                if (const auto* field = std::get_if<a::FieldStep>(&step))
                    place.steps.emplace_back(std::in_place_type<h::FieldStep>, field->name, field->source);
                else {
                    const auto& index = std::get<a::IndexStep>(step);
                    place.steps.emplace_back(std::in_place_type<h::IndexStep>, index.index.value, index.source);
                }
            }
            output.places.push_back(std::move(place));
        }
        output.statements.reserve(source.statements.size());
        for (std::size_t i = 0; i < source.statements.size(); ++i) {
            if (!source.statements[i]) return fail<h::Program>(CompileError::invalid_semantic_ast);
            auto node = statement_node(source.syntax.statements[i], source);
            if (!node) return fail<h::Program>(node.error());
            const auto& fact = *source.statements[i];
            const bool assignment = std::holds_alternative<h::Assign>(*node) ||
                std::holds_alternative<h::ParallelAssign>(*node) || std::holds_alternative<h::Unpack>(*node);
            h::EvaluationPlan evaluation;
            if (assignment) {
                evaluation.phases = {
                    h::AssignmentPhase::locate_targets,
                    h::AssignmentPhase::check_target_disjointness,
                    h::AssignmentPhase::capture_old_value,
                    h::AssignmentPhase::evaluate_right_values,
                    h::AssignmentPhase::prepare_assigned_values,
                    h::AssignmentPhase::commit_targets,
                };
                evaluation.freeze_target_paths = true;
            }
            if (const auto* assign = std::get_if<h::Assign>(&*node)) {
                evaluation.locate_targets_first.push_back(assign->target);
                evaluation.evaluate_values_second.push_back(assign->value);
                evaluation.read_old_target_once = assign->op != h::AssignOp::replace;
            } else if (const auto* parallel = std::get_if<h::ParallelAssign>(&*node)) {
                evaluation.locate_targets_first = parallel->targets;
                evaluation.evaluate_values_second = parallel->values;
            } else if (const auto* unpack = std::get_if<h::Unpack>(&*node)) {
                for (const auto& binding : unpack->bindings)
                    evaluation.locate_targets_first.push_back(binding.target);
                evaluation.evaluate_values_second.push_back(unpack->value);
            }
            output.statements.push_back({std::move(*node),
                assignment ? h::CommitPolicy::validate_then_commit : h::CommitPolicy::none,
                std::move(evaluation), fact.needs_dynamic_overlap_check,
                fact.may_trap, fact.may_suspend, fact.source});
        }
        output.globals.reserve(source.syntax.globals.size());
        for (const auto& item : source.syntax.globals) {
            if (const auto* record = std::get_if<a::StructDef>(&item)) {
                const auto found = std::ranges::find_if(output.types,
                    [&](const h::Type& type) { return type.kind == h::TypeKind::record && type.name == record->name; });
                if (found == output.types.end()) return fail<h::Program>(CompileError::invalid_semantic_ast);
                output.global_order.push_back({h::GlobalKind::record,
                    static_cast<std::uint32_t>(found - output.types.begin()), record->source});
            } else if (!std::holds_alternative<a::ConstevalFunction>(item)) {
                auto decl = std::holds_alternative<a::VariableDecl>(item)
                    ? declaration(std::get<a::VariableDecl>(item), source)
                    : declaration(std::get<a::ConstantDecl>(item), source);
                if (!decl) return fail<h::Program>(decl.error());
                output.global_order.push_back({h::GlobalKind::declaration,
                    static_cast<std::uint32_t>(output.globals.size()), decl->source});
                output.globals.emplace_back(*decl);
            }
        }
        output.blocks.reserve(source.syntax.blocks.size());
        for (const auto& block : source.syntax.blocks) {
            h::Block target{{}, {}, block.source};
            for (const auto& local : block.declarations) {
                auto decl = std::holds_alternative<a::VariableDecl>(local)
                    ? declaration(std::get<a::VariableDecl>(local), source)
                    : declaration(std::get<a::ConstantDecl>(local), source);
                if (!decl) return fail<h::Program>(decl.error());
                target.declarations.emplace_back(*decl);
            }
            for (auto stmt : block.statements) target.statements.push_back(stmt.value);
            output.blocks.push_back(std::move(target));
        }
        output.procedures.reserve(source.syntax.procedures.size());
        for (const auto& proc : source.syntax.procedures) {
            h::Procedure target{proc.name, {}, proc.body.value, proc.source};
            for (const auto& param : proc.parameters) {
                auto symbol = symbol_for(source, param.name, param.source);
                if (!symbol) return fail<h::Program>(CompileError::invalid_semantic_ast);
                target.parameters.push_back(*symbol);
            }
            output.procedures.push_back(std::move(target));
        }
        output.consteval_functions.reserve(source.consteval_functions.size());
        for (const auto& function : source.consteval_functions) {
            const auto found = std::ranges::find_if(source.syntax.globals,
                [&](const a::GlobalItem& item) {
                    const auto* raw = std::get_if<a::ConstevalFunction>(&item);
                    return raw && raw->name == function.name;
                });
            if (found == source.syntax.globals.end())
                return fail<h::Program>(CompileError::invalid_semantic_ast);
            const auto& raw = std::get<a::ConstevalFunction>(*found);
            h::ConstevalFunction target{function.name, function.result, {}, function.body.value,
                                        function.source};
            for (const auto& param : raw.parameters) {
                auto symbol = symbol_for(source, param.name, param.source);
                if (!symbol) return fail<h::Program>(CompileError::invalid_semantic_ast);
                target.parameters.push_back(*symbol);
            }
            output.consteval_functions.push_back(std::move(target));
        }
        for (auto stmt : source.syntax.entry) output.entry.push_back(stmt.value);
        return output;
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

} // namespace facio::compiler::implementations
