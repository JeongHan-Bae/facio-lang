#include "generator.hpp"

#include <algorithm>
#include <functional>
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

h::ParameterMode parameter_mode(a::ParameterMode mode) noexcept {
    switch (mode) {
    case a::ParameterMode::value: return h::ParameterMode::value;
    case a::ParameterMode::into: return h::ParameterMode::into;
    }
    return h::ParameterMode::value;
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

Result<h::ValueNode> value_node(const a::Expression& raw, const s::Expression& typed,
                                const s::Program& source) {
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
        if (typed.type >= source.types.size())
            return fail<h::ValueNode>(CompileError::invalid_semantic_ast);
        h::ConstructRecord output{source.types[typed.type].name, {}};
        for (const auto& field : node->fields) output.fields.push_back({field.name, field.value.value, field.source});
        return h::ValueNode{std::move(output)};
    }
    if (const auto* node = std::get_if<a::ArrayList>(&raw.node))
        return h::ValueNode{h::ConstructArrayList{values(node->elements)}};
    if (const auto* node = std::get_if<a::ArrayRepeat>(&raw.node))
        return h::ValueNode{h::ConstructArrayRepeat{node->value.value, node->count.value, true}};
    if (std::holds_alternative<a::ZeroInitializer>(raw.node)) {
        return h::ValueNode{h::ZeroValue{}};
    }
    if (const auto* node = std::get_if<a::BraceInitializer>(&raw.node)) {
        if ((typed.type == 0 || typed.type == 1) &&
            node->fields.empty() && node->elements.size() == 1)
            return h::ValueNode{h::Group{node->elements.front().value}};
        if (typed.type < source.types.size() &&
            source.types[typed.type].kind == s::TypeKind::record &&
            node->elements.empty()) {
            h::ConstructRecord record{source.types[typed.type].name, {}};
            for (const auto& field : node->fields)
                record.fields.push_back({field.name, field.value.value, field.source});
            return h::ValueNode{std::move(record)};
        }
        if (typed.type < source.types.size() &&
            source.types[typed.type].kind == s::TypeKind::array &&
            node->fields.empty())
            return h::ValueNode{h::ConstructArrayList{values(node->elements)}};
        return fail<h::ValueNode>(CompileError::invalid_semantic_ast);
    }
    if (const auto* node = std::get_if<a::CallExpr>(&raw.node))
        return h::ValueNode{h::ConstevalCall{node->name, values(node->arguments)}};
    return fail<h::ValueNode>(CompileError::invalid_semantic_ast);
}

Result<h::StatementNode> statement_node(const a::Statement& raw, const s::Statement& fact,
                                        const s::Program& source) {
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
        h::Call call{static_cast<h::ProcedureId>(found - source.procedures.begin()),
                     values(node->arguments), {}};
        for (const auto& output : fact.output_actuals)
            call.output_actuals.push_back(output ? std::optional<h::PlaceId>{output->value} : std::nullopt);
        return h::StatementNode{std::move(call)};
    }
    if (const auto* node = std::get_if<a::IntrinsicCall>(&raw.node))
        return h::StatementNode{h::Intrinsic{intrinsic_kind(node->kind)}};
    if (const auto* node = std::get_if<a::If>(&raw.node))
        return h::StatementNode{h::If{node->condition.value, node->then_block.value,
            node->else_branch ? std::optional<h::StmtId>{node->else_branch->value} : std::nullopt}};
    if (const auto* node = std::get_if<a::While>(&raw.node))
        return h::StatementNode{h::While{node->condition.value, node->body.value}};
    if (const auto* node = std::get_if<a::For>(&raw.node))
        return h::StatementNode{h::For{0, node->condition.value, node->step.value,
                                     node->body.value}};
    if (const auto* node = std::get_if<a::Return>(&raw.node))
        return h::StatementNode{h::Return{node->value
            ? std::optional<h::ExprId>{node->value->value} : std::nullopt}};
    if (std::holds_alternative<a::Break>(raw.node)) return h::StatementNode{h::Break{}};
    if (std::holds_alternative<a::Continue>(raw.node)) return h::StatementNode{h::Continue{}};
    if (const auto* node = std::get_if<a::BlockStatement>(&raw.node))
        return h::StatementNode{h::BlockStatement{node->block.value}};
    return fail<h::StatementNode>(CompileError::invalid_semantic_ast);
}

Result<h::Place> convert_place(const a::Place& raw, const s::Place& fact) {
    h::Place place{fact.root, {}, fact.type, fact.may_trap, fact.source};
    for (const auto& step : raw.steps) {
        if (const auto* field = std::get_if<a::FieldStep>(&step))
            place.steps.emplace_back(std::in_place_type<h::FieldStep>,
                                     field->name, field->source);
        else {
            const auto& index = std::get<a::IndexStep>(step);
            place.steps.emplace_back(std::in_place_type<h::IndexStep>,
                                     index.index.value, index.source);
        }
    }
    return place;
}

Result<h::Statement> convert_statement(const a::Statement& raw,
                                       const s::Statement& fact,
                                       const s::Program& source) {
    auto node = statement_node(raw, fact, source);
    if (!node) return fail<h::Statement>(node.error());
    const bool assignment = std::holds_alternative<h::Assign>(*node) ||
        std::holds_alternative<h::ParallelAssign>(*node) ||
        std::holds_alternative<h::Unpack>(*node);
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
    return h::Statement{std::move(*node),
        assignment ? h::CommitPolicy::validate_then_commit : h::CommitPolicy::none,
        std::move(evaluation), fact.needs_dynamic_overlap_check,
        fact.may_trap, fact.may_suspend, fact.source};
}

std::optional<h::SymbolId> symbol_for(const s::Program& source, const std::string& name,
                                      domain::SourceSpan span) {
    for (h::SymbolId i = 0; i < source.symbols.size(); ++i)
        if (source.symbols[i].name == name && source.symbols[i].source.begin == span.begin &&
            source.symbols[i].source.end == span.end) return i;
    return std::nullopt;
}

Result<h::Declaration> declaration(const a::VariableDecl& raw, const s::Program& source,
                                    std::optional<s::SymbolId> binding = std::nullopt) {
    auto symbol = binding ? binding : symbol_for(source, raw.name, raw.source);
    if (!symbol) return fail<h::Declaration>(CompileError::invalid_semantic_ast);
    return h::Declaration{*symbol,
        raw.extent ? std::optional<h::ExprId>{raw.extent->value} : std::nullopt,
        raw.initializer ? std::optional<h::ExprId>{raw.initializer->value} : std::nullopt,
        raw.source};
}

Result<h::Declaration> declaration(const a::ConstantDecl& raw, const s::Program& source,
                                    std::optional<s::SymbolId> binding = std::nullopt) {
    auto symbol = binding ? binding : symbol_for(source, raw.name, raw.source);
    if (!symbol) return fail<h::Declaration>(CompileError::invalid_semantic_ast);
    return h::Declaration{*symbol,
        raw.extent ? std::optional<h::ExprId>{raw.extent->value} : std::nullopt,
        raw.value.value, raw.source};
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

Result<h::ExprId> append_zero_value(h::Program& output,
                                    const s::Program& source,
                                    s::TypeId type,
                                    domain::SourceSpan origin,
                                    std::uint32_t depth = 0) {
    if (type >= source.types.size() || depth > 512)
        return fail<h::ExprId>(CompileError::invalid_semantic_ast);
    const auto append = [&](h::ValueNode node, bool scalar)
        -> Result<h::ExprId> {
        if (output.values.size() >=
            std::numeric_limits<h::ExprId>::max())
            return fail<h::ExprId>(CompileError::program_too_large);
        const auto id = static_cast<h::ExprId>(output.values.size());
        output.values.push_back({std::move(node), type,
            scalar ? h::ConstState::known : h::ConstState::unknown,
            0, {}, true, false, origin});
        return id;
    };
    const auto& declared = source.types[type];
    if (declared.kind == s::TypeKind::int32)
        return append(h::ValueNode{h::Integer{"0"}}, true);
    if (declared.kind == s::TypeKind::boolean)
        return append(h::ValueNode{h::Boolean{false}}, true);
    if (declared.kind == s::TypeKind::record) {
        h::ConstructRecord record{declared.name, {}};
        record.fields.reserve(declared.fields.size());
        for (const auto& field : declared.fields) {
            auto child = append_zero_value(output, source, field.type,
                                           origin, depth + 1);
            if (!child) return child;
            record.fields.push_back({field.name, *child, field.source});
        }
        return append(h::ValueNode{std::move(record)}, false);
    }
    if (declared.kind != s::TypeKind::array ||
        declared.length == 0)
        return fail<h::ExprId>(CompileError::invalid_semantic_ast);
    auto child = append_zero_value(output, source, declared.element,
                                   origin, depth + 1);
    if (!child) return child;
    if (output.values.size() >=
        std::numeric_limits<h::ExprId>::max())
        return fail<h::ExprId>(CompileError::program_too_large);
    const auto count = static_cast<h::ExprId>(output.values.size());
    output.values.push_back({h::Integer{
        std::to_string(declared.length)}, 0, h::ConstState::known,
        static_cast<std::int32_t>(declared.length),
        {}, true, false, origin});
    return append(h::ValueNode{h::ConstructArrayRepeat{
        *child, count, true}}, false);
}

} // namespace

HighIrGenerator::Result HighIrGenerator::generate(const s::Program& source) noexcept {
    try {
        if (source.expressions.size() != source.syntax.expressions.size() ||
            source.places.size() != source.syntax.places.size() ||
            source.statements.size() != source.syntax.statements.size() ||
            source.procedures.size() != source.syntax.procedures.size())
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
        for (std::size_t global_index = 0; global_index < source.syntax.globals.size(); ++global_index) {
            const auto& item = source.syntax.globals[global_index];
            if (const auto* constant = std::get_if<a::ConstantDecl>(&item)) {
                auto id = global_index < source.global_symbols.size() &&
                    source.global_symbols[global_index]
                    ? source.global_symbols[global_index]
                    : symbol_for(source, constant->name, constant->source);
                if (!id) return fail<h::Program>(CompileError::invalid_semantic_ast);
                global_constants[*id] = true;
            }
        }
        for (std::size_t i = 0; i < source.symbols.size(); ++i) {
            const auto& symbol = source.symbols[i];
            h::Symbol target{symbol.name, symbol.type, symbol_kind(symbol.kind),
                symbol.constant.state == s::ConstState::known, symbol.constant.value, symbol.source};
            target.compile_time_only = symbol.compile_time_only;
            target.declared_readonly = symbol.declared_readonly;
            target.effective_readonly = symbol.effective_readonly;
            if ((global_constants[i] || symbol.materialized_binding) &&
                symbol.evaluated) {
                std::vector<std::int32_t> cells;
                auto status = flatten_constant(source, *symbol.evaluated, cells);
                if (!status) return fail<h::Program>(status.error());
                target.static_cells = std::move(cells);
            } else if (target.kind == h::SymbolKind::constant &&
                       !target.compile_time_only && symbol.evaluated) {
                std::vector<std::int32_t> cells;
                auto status = flatten_constant(source, *symbol.evaluated, cells);
                if (!status) return fail<h::Program>(status.error());
                target.local_constant_cells = std::move(cells);
            }
            output.symbols.push_back(std::move(target));
        }
        output.values.reserve(source.expressions.size());
        for (std::size_t i = 0; i < source.expressions.size(); ++i) {
            if (!source.expressions[i]) return fail<h::Program>(CompileError::invalid_semantic_ast);
            auto node = value_node(source.syntax.expressions[i], *source.expressions[i], source);
            if (!node) return fail<h::Program>(node.error());
            const auto& fact = *source.expressions[i];
            output.values.push_back({std::move(*node), fact.type, constant_state(fact.constant.state),
                fact.constant.value, fact.constant.trap_origin,
                fact.compile_time_evaluable, fact.may_trap, fact.source});
        }
        for (std::size_t i = 0; i < source.expressions.size(); ++i) {
            if (!std::holds_alternative<h::ZeroValue>(
                    output.values[i].node))
                continue;
            auto concrete = append_zero_value(output, source,
                output.values[i].type, output.values[i].source);
            if (!concrete) return fail<h::Program>(concrete.error());
            output.values[i].node = h::Group{*concrete};
        }
        output.places.reserve(source.places.size());
        for (std::size_t i = 0; i < source.places.size(); ++i) {
            if (!source.places[i]) return fail<h::Program>(CompileError::invalid_semantic_ast);
            auto place = convert_place(source.syntax.places[i], *source.places[i]);
            if (!place) return fail<h::Program>(place.error());
            output.places.push_back(std::move(*place));
        }
        output.statements.reserve(source.statements.size());
        for (std::size_t i = 0; i < source.statements.size(); ++i) {
            if (!source.statements[i]) return fail<h::Program>(CompileError::invalid_semantic_ast);
            auto statement = convert_statement(source.syntax.statements[i],
                                               *source.statements[i], source);
            if (!statement) return fail<h::Program>(statement.error());
            output.statements.push_back(std::move(*statement));
        }
        output.globals.reserve(source.syntax.globals.size());
        for (std::size_t global_index = 0; global_index < source.syntax.globals.size(); ++global_index) {
            const auto& item = source.syntax.globals[global_index];
            if (const auto* record = std::get_if<a::StructDef>(&item)) {
                const auto found = std::ranges::find_if(output.types,
                    [&](const h::Type& type) { return type.kind == h::TypeKind::record && type.name == record->name; });
                if (found == output.types.end()) return fail<h::Program>(CompileError::invalid_semantic_ast);
                output.global_order.push_back({h::GlobalKind::record,
                    static_cast<std::uint32_t>(found - output.types.begin()), record->source});
            } else if (!std::holds_alternative<a::ConstevalFunction>(item)) {
                auto decl = std::holds_alternative<a::VariableDecl>(item)
                    ? declaration(std::get<a::VariableDecl>(item), source,
                        global_index < source.global_symbols.size()
                            ? source.global_symbols[global_index] : std::nullopt)
                    : declaration(std::get<a::ConstantDecl>(item), source,
                        global_index < source.global_symbols.size()
                            ? source.global_symbols[global_index] : std::nullopt);
                if (!decl) return fail<h::Program>(decl.error());
                output.global_order.push_back({h::GlobalKind::declaration,
                    static_cast<std::uint32_t>(output.globals.size()), decl->source});
                output.globals.emplace_back(*decl);
            }
        }
        output.blocks.reserve(source.syntax.blocks.size());
        for (std::size_t block_index = 0; block_index < source.syntax.blocks.size(); ++block_index) {
            const auto& block = source.syntax.blocks[block_index];
            h::Block target{{}, {}, block.source};
            for (std::size_t declaration_index = 0;
                 declaration_index < block.declarations.size(); ++declaration_index) {
                const auto& local = block.declarations[declaration_index];
                const auto binding = block_index < source.block_symbols.size() &&
                    declaration_index < source.block_symbols[block_index].size()
                    ? std::optional<s::SymbolId>{
                        source.block_symbols[block_index][declaration_index]}
                    : std::nullopt;
                auto decl = std::holds_alternative<a::VariableDecl>(local)
                    ? declaration(std::get<a::VariableDecl>(local), source, binding)
                    : declaration(std::get<a::ConstantDecl>(local), source, binding);
                if (!decl) return fail<h::Program>(decl.error());
                target.declarations.emplace_back(*decl);
            }
            for (auto stmt : block.statements) target.statements.push_back(stmt.value);
            output.blocks.push_back(std::move(target));
        }
        output.scopes = source.scopes;
        output.block_scopes = source.block_scopes;
        output.statement_scopes = source.statement_scopes;
        output.statement_header_scopes = source.statement_header_scopes;
        output.statement_iteration_scopes = source.statement_iteration_scopes;
        for (std::size_t statement_index = 0; statement_index < source.syntax.statements.size();
             ++statement_index) {
            const auto& syntax_node = source.syntax.statements[statement_index].node;
            const a::VariableDecl* header = nullptr;
            if (const auto* branch = std::get_if<a::If>(&syntax_node)) {
                if (branch->header) header = &*branch->header;
            } else if (const auto* loop = std::get_if<a::For>(&syntax_node)) {
                header = &loop->header;
            }
            if (!header) continue;
            if (statement_index >= source.statement_header_symbols.size() ||
                !source.statement_header_symbols[statement_index])
                return fail<h::Program>(CompileError::invalid_semantic_ast);
            auto head_declaration = declaration(*header, source,
                source.statement_header_symbols[statement_index]);
            if (!head_declaration) return fail<h::Program>(head_declaration.error());
            if (output.blocks.size() >= std::numeric_limits<h::BlockId>::max())
                return fail<h::Program>(CompileError::program_too_large);
            const auto header_block = static_cast<h::BlockId>(output.blocks.size());
            output.blocks.push_back(h::Block{{std::move(*head_declaration)}, {}, header->source});
            if (statement_index >= output.statement_header_scopes.size() ||
                !output.statement_header_scopes[statement_index] ||
                *output.statement_header_scopes[statement_index] >= output.scopes.size())
                return fail<h::Program>(CompileError::invalid_semantic_ast);
            const auto scope_id = *output.statement_header_scopes[statement_index];
            output.scopes[scope_id].block = header_block;
            output.block_scopes.push_back(scope_id);
            auto& node = output.statements[statement_index].node;
            if (auto* branch = std::get_if<h::If>(&node))
                branch->header_block = header_block;
            else if (auto* loop = std::get_if<h::For>(&node))
                loop->header_block = header_block;
            else return fail<h::Program>(CompileError::invalid_semantic_ast);
        }
        output.procedures.reserve(source.syntax.procedures.size());
        for (std::size_t procedure_index = 0; procedure_index < source.syntax.procedures.size(); ++procedure_index) {
            const auto& proc = source.syntax.procedures[procedure_index];
            h::Procedure target{proc.name, {}, proc.body.value, proc.source};
            target.source_procedure = static_cast<h::ProcedureId>(procedure_index);
            target.source_name = proc.name;
            for (const auto mode : source.procedures[procedure_index].parameter_modes)
                target.parameter_modes.push_back(parameter_mode(mode));
            for (std::size_t parameter_index = 0; parameter_index < proc.parameters.size(); ++parameter_index) {
                const auto& param = proc.parameters[parameter_index];
                auto symbol = parameter_index < source.procedures[procedure_index].parameter_symbols.size()
                    ? std::optional<s::SymbolId>{
                        source.procedures[procedure_index].parameter_symbols[parameter_index]}
                    : symbol_for(source, param.name, param.source);
                if (!symbol) return fail<h::Program>(CompileError::invalid_semantic_ast);
                target.parameters.push_back(*symbol);
            }
            target.source_formals = target.parameters;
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
            for (std::size_t parameter_index = 0; parameter_index < raw.parameters.size(); ++parameter_index) {
                const auto& param = raw.parameters[parameter_index];
                auto symbol = parameter_index < function.parameter_symbols.size()
                    ? std::optional<s::SymbolId>{function.parameter_symbols[parameter_index]}
                    : symbol_for(source, param.name, param.source);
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

jh::meta::expected<PrerequisiteValues, CompileError>
HighIrGenerator::generate_prerequisite_values(const s::Program& source,
                                              a::ExprId root) noexcept {
    try {
        if (source.types.size() < 2 || root.value >= source.expressions.size() ||
            source.expressions.size() != source.syntax.expressions.size())
            return fail<PrerequisiteValues>(CompileError::invalid_semantic_ast);
        PrerequisiteValues result{};
        std::vector<std::optional<h::Value>> pending(source.expressions.size());
        std::vector<bool> visited(source.expressions.size());
        std::vector<s::SymbolId> used_symbols;
        std::vector<std::string> called_functions;
        const auto walk = [&](auto&& self, a::ExprId id, std::uint32_t depth)
            -> jh::meta::expected<bool, CompileError> {
            if (id.value >= source.expressions.size() || depth > 512 ||
                !source.expressions[id])
                return fail<bool>(CompileError::invalid_semantic_ast);
            if (visited[id.value]) return true;
            const auto& fact = *source.expressions[id];
            if (fact.type >= source.types.size())
                return fail<bool>(CompileError::invalid_semantic_ast);
            auto converted = value_node(source.syntax.expressions[id], fact, source);
            if (!converted) return fail<bool>(converted.error());
            pending[id.value] = h::Value{std::move(*converted), fact.type,
                constant_state(fact.constant.state), fact.constant.value,
                fact.constant.trap_origin, fact.compile_time_evaluable,
                fact.may_trap, fact.source};
            visited[id.value] = true;
            const auto& node = pending[id.value]->node;
            const auto child = [&](h::ExprId next) {
                return self(self, a::ExprId{next}, depth + 1);
            };
            if (const auto* read = std::get_if<h::Read>(&node)) {
                used_symbols.push_back(read->symbol);
            } else if (const auto* group = std::get_if<h::Group>(&node)) {
                return child(group->inner);
            } else if (const auto* unary = std::get_if<h::Unary>(&node)) {
                return child(unary->operand);
            } else if (const auto* binary = std::get_if<h::Binary>(&node)) {
                auto left = child(binary->left);
                if (!left) return left;
                return child(binary->right);
            } else if (const auto* projection = std::get_if<h::ExtractField>(&node)) {
                return child(projection->base);
            } else if (const auto* index = std::get_if<h::CheckedIndex>(&node)) {
                auto base = child(index->base);
                if (!base) return base;
                return child(index->index);
            } else if (const auto* record = std::get_if<h::ConstructRecord>(&node)) {
                for (const auto& initializer : record->fields) {
                    auto member = child(initializer.value);
                    if (!member) return member;
                }
            } else if (const auto* list = std::get_if<h::ConstructArrayList>(&node)) {
                for (const auto element : list->elements) {
                    auto member = child(element);
                    if (!member) return member;
                }
            } else if (const auto* repeat = std::get_if<h::ConstructArrayRepeat>(&node)) {
                auto value = child(repeat->value);
                if (!value) return value;
                return child(repeat->count);
            } else if (const auto* call = std::get_if<h::ConstevalCall>(&node)) {
                if (std::ranges::find(called_functions, call->name) == called_functions.end())
                    called_functions.push_back(call->name);
                for (const auto argument : call->arguments) {
                    auto evaluated = child(argument);
                    if (!evaluated) return evaluated;
                }
            }
            return true;
        };
        auto reachable = walk(walk, root, 0);
        if (!reachable) return fail<PrerequisiteValues>(reachable.error());
        struct ReachableFunction {
            const s::ConstevalFunction* fact;
            const a::ConstevalFunction* syntax;
        };
        std::vector<ReachableFunction> functions;
        std::vector<std::optional<h::Place>> pending_places(source.places.size());
        std::vector<std::optional<h::Statement>> pending_statements(source.statements.size());
        std::vector<std::optional<h::Block>> pending_blocks(source.syntax.blocks.size());
        const auto visit_place = [&](a::PlaceId id)
            -> jh::meta::expected<bool, CompileError> {
            if (id.value >= source.places.size() || !source.places[id] ||
                id.value >= source.syntax.places.size())
                return fail<bool>(CompileError::invalid_semantic_ast);
            if (pending_places[id.value]) return true;
            auto converted = convert_place(source.syntax.places[id], *source.places[id]);
            if (!converted) return fail<bool>(converted.error());
            used_symbols.push_back(converted->root);
            for (const auto& step : converted->steps)
                if (const auto* index = std::get_if<h::IndexStep>(&step)) {
                    auto value = walk(walk, a::ExprId{index->index}, 0);
                    if (!value) return value;
                }
            pending_places[id.value] = std::move(*converted);
            return true;
        };
        std::function<jh::meta::expected<bool, CompileError>(a::BlockId)> visit_block;
        std::function<jh::meta::expected<bool, CompileError>(a::StmtId)> visit_statement;
        visit_statement = [&](a::StmtId id)
            -> jh::meta::expected<bool, CompileError> {
            if (id.value >= source.syntax.statements.size() ||
                id.value >= source.statements.size() || !source.statements[id.value])
                return fail<bool>(CompileError::invalid_semantic_ast);
            if (pending_statements[id.value]) return true;
            auto converted = convert_statement(source.syntax.statements[id],
                                               *source.statements[id.value], source);
            if (!converted) return fail<bool>(converted.error());
            pending_statements[id.value] = std::move(*converted);
            const auto& node = pending_statements[id.value]->node;
            const auto value = [&](h::ExprId child) {
                return walk(walk, a::ExprId{child}, 0);
            };
            if (const auto* assign = std::get_if<h::Assign>(&node)) {
                auto target = visit_place(a::PlaceId{assign->target});
                if (!target) return target;
                return value(assign->value);
            }
            if (const auto* parallel = std::get_if<h::ParallelAssign>(&node)) {
                for (const auto target_id : parallel->targets) {
                    auto target = visit_place(a::PlaceId{target_id});
                    if (!target) return target;
                }
                for (const auto value_id : parallel->values) {
                    auto child = value(value_id);
                    if (!child) return child;
                }
            } else if (const auto* unpack = std::get_if<h::Unpack>(&node)) {
                for (const auto& binding : unpack->bindings) {
                    auto target = visit_place(a::PlaceId{binding.target});
                    if (!target) return target;
                }
                return value(unpack->value);
            } else if (const auto* branch = std::get_if<h::If>(&node)) {
                auto condition = value(branch->condition);
                if (!condition) return condition;
                auto then_block = visit_block(a::BlockId{branch->then_block});
                if (!then_block) return then_block;
                if (branch->else_branch)
                    return visit_statement(a::StmtId{*branch->else_branch});
            } else if (const auto* loop = std::get_if<h::While>(&node)) {
                auto condition = value(loop->condition);
                if (!condition) return condition;
                return visit_block(a::BlockId{loop->body});
            } else if (const auto* returned = std::get_if<h::Return>(&node)) {
                if (!returned->value)
                    return fail<bool>(CompileError::invalid_semantic_ast);
                return value(*returned->value);
            } else if (const auto* nested = std::get_if<h::BlockStatement>(&node)) {
                return visit_block(a::BlockId{nested->block});
            } else if (std::holds_alternative<h::Call>(node) ||
                       std::holds_alternative<h::Intrinsic>(node)) {
                return fail<bool>(CompileError::consteval_effect);
            }
            return true;
        };
        visit_block = [&](a::BlockId id)
            -> jh::meta::expected<bool, CompileError> {
            if (id.value >= source.syntax.blocks.size())
                return fail<bool>(CompileError::invalid_semantic_ast);
            if (pending_blocks[id.value]) return true;
            const auto& raw = source.syntax.blocks[id];
            h::Block converted{{}, {}, raw.source};
            pending_blocks[id.value] = converted;
            for (std::size_t index = 0; index < raw.declarations.size(); ++index) {
                const auto& local = raw.declarations[index];
                const auto binding = id.value < source.block_symbols.size() &&
                    index < source.block_symbols[id.value].size()
                    ? std::optional<s::SymbolId>{
                        source.block_symbols[id.value][index]} : std::nullopt;
                auto declaration_result = std::holds_alternative<a::VariableDecl>(local)
                    ? declaration(std::get<a::VariableDecl>(local), source, binding)
                    : declaration(std::get<a::ConstantDecl>(local), source, binding);
                if (!declaration_result)
                    return fail<bool>(declaration_result.error());
                used_symbols.push_back(declaration_result->symbol);
                if (declaration_result->extent) {
                    auto extent = walk(walk, a::ExprId{*declaration_result->extent}, 0);
                    if (!extent) return extent;
                }
                if (declaration_result->initializer) {
                    auto initializer = walk(walk,
                        a::ExprId{*declaration_result->initializer}, 0);
                    if (!initializer) return initializer;
                }
                pending_blocks[id.value]->declarations.emplace_back(*declaration_result);
            }
            for (const auto statement_id : raw.statements) {
                auto statement_result = visit_statement(statement_id);
                if (!statement_result) return statement_result;
                pending_blocks[id.value]->statements.push_back(statement_id.value);
            }
            return true;
        };
        // Visiting a body may append newly discovered callees to this worklist.
        for (std::size_t index = 0; index < called_functions.size(); ++index) {
            const auto name = called_functions[index];
            const auto found_fact = std::ranges::find_if(source.consteval_functions,
                [&](const s::ConstevalFunction& function) { return function.name == name; });
            const auto found_syntax = std::ranges::find_if(source.syntax.globals,
                [&](const a::GlobalItem& item) {
                    const auto* function = std::get_if<a::ConstevalFunction>(&item);
                    return function && function->name == name;
                });
            if (found_fact == source.consteval_functions.end() ||
                found_syntax == source.syntax.globals.end())
                return fail<PrerequisiteValues>(CompileError::invalid_semantic_ast);
            const auto& raw = std::get<a::ConstevalFunction>(*found_syntax);
            if (raw.body.value >= source.syntax.blocks.size())
                return fail<PrerequisiteValues>(CompileError::invalid_semantic_ast);
            auto body = visit_block(raw.body);
            if (!body) return fail<PrerequisiteValues>(body.error());
            for (const auto symbol : found_fact->parameter_symbols)
                used_symbols.push_back(symbol);
            functions.push_back({&*found_fact, &raw});
        }
        result.type_remap.assign(source.types.size(),
            std::numeric_limits<h::TypeId>::max());
        std::vector<std::uint8_t> type_state(source.types.size());
        const auto collect_type = [&](auto&& self, s::TypeId id,
                                      std::uint32_t depth)
            -> jh::meta::expected<bool, CompileError> {
            if (id >= source.types.size() || depth > 512 || type_state[id] == 1)
                return fail<bool>(CompileError::invalid_semantic_ast);
            if (type_state[id] == 2) return true;
            type_state[id] = 1;
            const auto& type = source.types[id];
            if (type.kind == s::TypeKind::array) {
                auto element = self(self, type.element, depth + 1);
                if (!element) return element;
            } else if (type.kind == s::TypeKind::record) {
                for (const auto& field : type.fields) {
                    auto member = self(self, field.type, depth + 1);
                    if (!member) return member;
                }
            }
            if (result.program.types.size() >= std::numeric_limits<h::TypeId>::max())
                return fail<bool>(CompileError::program_too_large);
            const auto mapped = static_cast<h::TypeId>(result.program.types.size());
            h::Type converted{type_kind(type.kind), type.name,
                type.element, type.length, {}, type.source};
            for (const auto& field : type.fields)
                converted.fields.push_back({field.name, field.type, field.source});
            result.program.types.push_back(std::move(converted));
            result.type_remap[id] = mapped;
            result.type_origin.push_back(id);
            type_state[id] = 2;
            return true;
        };
        for (s::TypeId builtin = 0; builtin < 2; ++builtin) {
            auto collected = collect_type(collect_type, builtin, 0);
            if (!collected) return fail<PrerequisiteValues>(collected.error());
        }
        for (const auto& value : pending)
            if (value) {
                auto collected = collect_type(collect_type, value->type, 0);
                if (!collected) return fail<PrerequisiteValues>(collected.error());
            }
        for (const auto symbol : used_symbols) {
            if (symbol >= source.symbols.size())
                return fail<PrerequisiteValues>(CompileError::invalid_semantic_ast);
            auto collected = collect_type(collect_type, source.symbols[symbol].type, 0);
            if (!collected) return fail<PrerequisiteValues>(collected.error());
        }
        for (const auto& function : functions) {
            auto collected = collect_type(collect_type, function.fact->result, 0);
            if (!collected) return fail<PrerequisiteValues>(collected.error());
        }
        for (const auto& place : pending_places)
            if (place) {
                auto collected = collect_type(collect_type, place->type, 0);
                if (!collected) return fail<PrerequisiteValues>(collected.error());
            }
        for (auto& type : result.program.types) {
            if (type.kind == h::TypeKind::array)
                type.element = result.type_remap[type.element];
            for (auto& field : type.fields)
                field.type = result.type_remap[field.type];
        }
        std::vector<h::ExprId> value_remap(source.expressions.size(),
            std::numeric_limits<h::ExprId>::max());
        for (std::size_t i = 0; i < visited.size(); ++i)
            if (visited[i]) {
                value_remap[i] = static_cast<h::ExprId>(result.program.values.size());
                pending[i]->type = result.type_remap[pending[i]->type];
                result.program.values.push_back(std::move(*pending[i]));
            }
        result.root = value_remap[root.value];
        const auto mapped_value = [&](h::ExprId old) -> h::ExprId {
            return old < value_remap.size() ? value_remap[old]
                                            : std::numeric_limits<h::ExprId>::max();
        };
        bool valid_values = true;
        const auto map_value = [&](h::ExprId& id) {
            id = mapped_value(id);
            valid_values &= id != std::numeric_limits<h::ExprId>::max();
        };
        for (auto& value : result.program.values) {
            if (auto* group = std::get_if<h::Group>(&value.node)) {
                map_value(group->inner);
            } else if (auto* unary = std::get_if<h::Unary>(&value.node)) {
                map_value(unary->operand);
            } else if (auto* binary = std::get_if<h::Binary>(&value.node)) {
                map_value(binary->left);
                map_value(binary->right);
            } else if (auto* projection = std::get_if<h::ExtractField>(&value.node)) {
                map_value(projection->base);
            } else if (auto* index = std::get_if<h::CheckedIndex>(&value.node)) {
                map_value(index->base);
                map_value(index->index);
            } else if (auto* record = std::get_if<h::ConstructRecord>(&value.node)) {
                for (auto& member : record->fields) map_value(member.value);
            } else if (auto* list = std::get_if<h::ConstructArrayList>(&value.node)) {
                for (auto& element : list->elements) map_value(element);
            } else if (auto* repeat = std::get_if<h::ConstructArrayRepeat>(&value.node)) {
                map_value(repeat->value);
                map_value(repeat->count);
            } else if (auto* call = std::get_if<h::ConstevalCall>(&value.node)) {
                for (auto& argument : call->arguments) map_value(argument);
            }
        }
        if (!valid_values) return fail<PrerequisiteValues>(CompileError::invalid_semantic_ast);
        std::ranges::sort(used_symbols);
        used_symbols.erase(std::unique(used_symbols.begin(), used_symbols.end()),
                           used_symbols.end());
        std::vector<h::SymbolId> remap(source.symbols.size(),
            std::numeric_limits<h::SymbolId>::max());
        for (const auto old : used_symbols) {
            if (old >= source.symbols.size() ||
                source.symbols[old].type >= result.type_remap.size() ||
                result.type_remap[source.symbols[old].type] ==
                    std::numeric_limits<h::TypeId>::max())
                return fail<PrerequisiteValues>(CompileError::invalid_semantic_ast);
            const auto& symbol = source.symbols[old];
            if (symbol.kind != s::SymbolKind::constant &&
                symbol.kind != s::SymbolKind::parameter &&
                symbol.kind != s::SymbolKind::local && !symbol.compile_time_only)
                return fail<PrerequisiteValues>(CompileError::invalid_constant);
            const auto next = static_cast<h::SymbolId>(result.program.symbols.size());
            h::Symbol converted{symbol.name, result.type_remap[symbol.type], symbol_kind(symbol.kind),
                symbol.constant.state == s::ConstState::known,
                symbol.constant.value, symbol.source};
            converted.compile_time_only = symbol.compile_time_only;
            converted.declared_readonly = symbol.declared_readonly;
            converted.effective_readonly = symbol.effective_readonly;
            if (symbol.evaluated) {
                std::vector<std::int32_t> cells;
                auto flattened = flatten_constant(source, *symbol.evaluated, cells);
                if (!flattened) return fail<PrerequisiteValues>(flattened.error());
                converted.static_cells = std::move(cells);
            }
            result.program.symbols.push_back(std::move(converted));
            if (symbol.kind == s::SymbolKind::constant)
                result.program.globals.push_back({next, std::nullopt, std::nullopt, symbol.source});
            result.symbols.emplace_back(old, next);
            remap[old] = next;
        }
        for (auto& value : result.program.values)
            if (auto* read = std::get_if<h::Read>(&value.node)) {
                if (read->symbol >= remap.size() ||
                    remap[read->symbol] == std::numeric_limits<h::SymbolId>::max())
                    return fail<PrerequisiteValues>(CompileError::invalid_semantic_ast);
                read->symbol = remap[read->symbol];
            }
        constexpr auto missing = std::numeric_limits<std::uint32_t>::max();
        std::vector<h::PlaceId> place_remap(pending_places.size(), missing);
        std::vector<h::StmtId> statement_remap(pending_statements.size(), missing);
        std::vector<h::BlockId> block_remap(pending_blocks.size(), missing);
        for (std::size_t old = 0; old < pending_places.size(); ++old)
            if (pending_places[old]) {
                place_remap[old] =
                    static_cast<h::PlaceId>(result.program.places.size());
                result.program.places.push_back(std::move(*pending_places[old]));
            }
        for (std::size_t old = 0; old < pending_statements.size(); ++old)
            if (pending_statements[old]) {
                statement_remap[old] =
                    static_cast<h::StmtId>(result.program.statements.size());
                result.program.statements.push_back(
                    std::move(*pending_statements[old]));
            }
        for (std::size_t old = 0; old < pending_blocks.size(); ++old)
            if (pending_blocks[old]) {
                block_remap[old] =
                    static_cast<h::BlockId>(result.program.blocks.size());
                result.program.blocks.push_back(std::move(*pending_blocks[old]));
            }
        bool valid_references = true;
        const auto map_index = [&](auto& id, const auto& indices) {
            if (id >= indices.size() || indices[id] == missing) {
                valid_references = false;
                return;
            }
            id = indices[id];
        };
        for (auto& place : result.program.places) {
            map_index(place.root, remap);
            map_index(place.type, result.type_remap);
            for (auto& step : place.steps)
                if (auto* index = std::get_if<h::IndexStep>(&step))
                    map_index(index->index, value_remap);
        }
        for (auto& statement : result.program.statements) {
            for (auto& target : statement.evaluation.locate_targets_first)
                map_index(target, place_remap);
            for (auto& expression : statement.evaluation.evaluate_values_second)
                map_index(expression, value_remap);
            auto& node = statement.node;
            if (auto* assign = std::get_if<h::Assign>(&node)) {
                map_index(assign->target, place_remap);
                map_index(assign->value, value_remap);
            } else if (auto* parallel = std::get_if<h::ParallelAssign>(&node)) {
                for (auto& target : parallel->targets)
                    map_index(target, place_remap);
                for (auto& expression : parallel->values)
                    map_index(expression, value_remap);
            } else if (auto* unpack = std::get_if<h::Unpack>(&node)) {
                for (auto& binding : unpack->bindings)
                    map_index(binding.target, place_remap);
                map_index(unpack->value, value_remap);
            } else if (auto* branch = std::get_if<h::If>(&node)) {
                map_index(branch->condition, value_remap);
                map_index(branch->then_block, block_remap);
                if (branch->else_branch)
                    map_index(*branch->else_branch, statement_remap);
            } else if (auto* loop = std::get_if<h::While>(&node)) {
                map_index(loop->condition, value_remap);
                map_index(loop->body, block_remap);
            } else if (auto* returned = std::get_if<h::Return>(&node)) {
                if (returned->value)
                    map_index(*returned->value, value_remap);
            } else if (auto* nested = std::get_if<h::BlockStatement>(&node)) {
                map_index(nested->block, block_remap);
            }
        }
        for (auto& block : result.program.blocks) {
            for (auto& local : block.declarations) {
                map_index(local.symbol, remap);
                if (local.extent) map_index(*local.extent, value_remap);
                if (local.initializer)
                    map_index(*local.initializer, value_remap);
            }
            for (auto& statement : block.statements)
                map_index(statement, statement_remap);
        }
        for (const auto& function : functions) {
            h::ConstevalFunction converted{function.fact->name,
                function.fact->result, {}, function.syntax->body.value,
                function.fact->source};
            map_index(converted.result, result.type_remap);
            map_index(converted.body, block_remap);
            for (const auto symbol : function.fact->parameter_symbols) {
                auto mapped = symbol;
                map_index(mapped, remap);
                converted.parameters.push_back(mapped);
            }
            result.program.consteval_functions.push_back(std::move(converted));
        }
        if (!valid_references)
            return fail<PrerequisiteValues>(CompileError::invalid_semantic_ast);
        return result;
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

} // namespace facio::compiler::implementations
