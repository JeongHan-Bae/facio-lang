#include "builder.hpp"
#include "../graph/acyclicity.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cstdint>
#include <limits>
#include <new>
#include <queue>
#include <ranges>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace facio::compiler::implementations {
namespace {

namespace a = domain::ast;
namespace s = domain::semantic_ast;
template<class T> using Result = jh::meta::expected<T, CompileError>;

template<class T>
Result<T> fail(CompileError error) { return jh::meta::unexpected{error}; }

constexpr s::Constant unknown() noexcept { return {}; }
constexpr s::Constant known(std::int32_t value) noexcept { return {s::ConstState::known, value}; }
constexpr s::Constant would_trap(domain::SourceSpan origin = {}) noexcept {
    return {s::ConstState::would_trap, 0, origin};
}
constexpr bool is_known(s::Constant fact) noexcept { return fact.state == s::ConstState::known; }
constexpr std::int32_t wrap(std::uint32_t bits) noexcept { return std::bit_cast<std::int32_t>(bits); }

bool has_dependency_cycle(const std::vector<std::vector<std::uint32_t>>& adjacency) {
    std::vector<graph::Edge> edges;
    for (std::uint32_t from = 0; from < adjacency.size(); ++from)
        for (const auto to : adjacency[from]) edges.push_back({from, to, {}});
    return !graph::cycles(static_cast<std::uint32_t>(adjacency.size()), edges).empty();
}

s::Constant evaluate(a::BinaryOp op, s::Constant left, s::Constant right,
                     domain::SourceSpan origin) noexcept {
    if (left.state == s::ConstState::would_trap) return left;
    if (op == a::BinaryOp::logical_and && is_known(left) && left.value == 0) return known(0);
    if (op == a::BinaryOp::logical_or && is_known(left) && left.value != 0) return known(1);
    if ((op == a::BinaryOp::logical_and || op == a::BinaryOp::logical_or) &&
        !is_known(left) && right.state == s::ConstState::would_trap) return unknown();
    if (right.state == s::ConstState::would_trap) return right;
    if (!is_known(left) || !is_known(right)) return unknown();
    const auto x = left.value;
    const auto y = right.value;
    const auto ux = static_cast<std::uint32_t>(x);
    const auto uy = static_cast<std::uint32_t>(y);
    switch (op) {
    case a::BinaryOp::add: return known(wrap(ux + uy));
    case a::BinaryOp::subtract: return known(wrap(ux - uy));
    case a::BinaryOp::multiply: return known(wrap(ux * uy));
    case a::BinaryOp::divide:
        if (y == 0) return would_trap(origin);
        if (x == std::numeric_limits<std::int32_t>::min() && y == -1) return known(x);
        return known(x / y);
    case a::BinaryOp::modulo:
        if (y == 0) return would_trap(origin);
        if (x == std::numeric_limits<std::int32_t>::min() && y == -1) return known(0);
        return known(x % y);
    case a::BinaryOp::less: return known(x < y);
    case a::BinaryOp::less_equal: return known(x <= y);
    case a::BinaryOp::greater: return known(x > y);
    case a::BinaryOp::greater_equal: return known(x >= y);
    case a::BinaryOp::equal: return known(x == y);
    case a::BinaryOp::not_equal: return known(x != y);
    case a::BinaryOp::logical_and:
    case a::BinaryOp::logical_or:
        return known(y != 0);
    }
    return unknown();
}

enum class Overlap { no, yes, dynamic };

class Analyzer {
public:
    explicit Analyzer(a::Program source) {
        program_.syntax = std::move(source);
        program_.expressions.resize(program_.syntax.expressions.size());
        program_.places.resize(program_.syntax.places.size());
        program_.statements.resize(program_.syntax.statements.size());
        program_.types.push_back({s::TypeKind::int32, "int"});
        program_.types.push_back({s::TypeKind::boolean, "bool"});
        type_names_.emplace("int", 0);
        type_names_.emplace("bool", 1);
        record_defined_ = {1, 1};
        record_global_index_ = {0, 0};
        scopes_.emplace_back();
    }

    Result<s::Program> run() {
        for (std::size_t index = 0; index < program_.syntax.globals.size(); ++index) {
            const auto* record = std::get_if<a::StructDef>(&program_.syntax.globals[index]);
            if (!record) continue;
            if (type_names_.contains(record->name)) return fail<s::Program>(CompileError::duplicate_name);
            const auto id = static_cast<s::TypeId>(program_.types.size());
            type_names_.emplace(record->name, id);
            program_.types.push_back({s::TypeKind::record, record->name, 0, 0, {}, record->source});
            record_defined_.push_back(0);
            record_global_index_.push_back(index);
        }
        for (std::size_t global_index = 0; global_index < program_.syntax.globals.size(); ++global_index) {
            const auto& item = program_.syntax.globals[global_index];
            if (const auto* def = std::get_if<a::StructDef>(&item)) {
                auto status = define_record(*def);
                if (!status) return fail<s::Program>(status.error());
            } else if (const auto* constant = std::get_if<a::ConstantDecl>(&item)) {
                auto status = declare_constant(*constant);
                if (!status) return fail<s::Program>(status.error());
            } else if (const auto* function = std::get_if<a::ConstevalFunction>(&item)) {
                auto status = declare_function(*function, global_index);
                if (!status) return fail<s::Program>(status.error());
            } else {
                auto status = declare_variable(std::get<a::VariableDecl>(item), true);
                if (!status) return fail<s::Program>(status.error());
            }
        }
        auto ordered = order_types();
        if (!ordered) return fail<s::Program>(ordered.error());
        for (const auto& proc : program_.syntax.procedures) {
            if (procedures_.contains(proc.name) || functions_.contains(proc.name) ||
                scopes_.front().contains(proc.name))
                return fail<s::Program>(CompileError::duplicate_name);
            s::Procedure definition{proc.name, {}, proc.body, proc.source};
            for (const auto& param : proc.parameters) {
                auto type = resolve_type(param.type);
                if (!type) return fail<s::Program>(type.error());
                if (program_.types[*type].kind == s::TypeKind::array)
                    return fail<s::Program>(CompileError::type_mismatch);
                definition.parameters.push_back(*type);
            }
            const auto id = static_cast<s::ProcedureId>(program_.procedures.size());
            procedures_.emplace(proc.name, id);
            program_.procedures.push_back(std::move(definition));
        }
        call_edges_.resize(program_.procedures.size());
        for (std::size_t i = 0; i < program_.syntax.procedures.size(); ++i) {
            current_procedure_ = static_cast<s::ProcedureId>(i);
            scopes_.emplace_back();
            const auto& proc = program_.syntax.procedures[i];
            for (std::size_t j = 0; j < proc.parameters.size(); ++j) {
                auto added = add_symbol(proc.parameters[j].name, program_.procedures[i].parameters[j],
                                        s::SymbolKind::parameter, unknown(), proc.parameters[j].source);
                if (!added) return fail<s::Program>(added.error());
            }
            auto body = analyze_block(proc.body, false);
            if (!body) return fail<s::Program>(body.error());
            scopes_.pop_back();
        }
        current_procedure_.reset();
        function_edges_.resize(program_.consteval_functions.size());
        for (std::size_t i = 0; i < program_.consteval_functions.size(); ++i) {
            current_consteval_ = static_cast<std::uint32_t>(i);
            scopes_.emplace_back();
            const auto& signature = program_.consteval_functions[i];
            const auto& raw = std::get<a::ConstevalFunction>(program_.syntax.globals[function_globals_[i]]);
            for (std::size_t j = 0; j < raw.parameters.size(); ++j) {
                auto added = add_symbol(raw.parameters[j].name, signature.parameters[j],
                                        s::SymbolKind::parameter, unknown(), raw.parameters[j].source);
                if (!added) return fail<s::Program>(added.error());
            }
            auto body = analyze_block(signature.body, false);
            if (!body) return fail<s::Program>(body.error());
            scopes_.pop_back();
        }
        current_consteval_.reset();
        for (const auto id : program_.syntax.entry) {
            auto statement = analyze_statement(id);
            if (!statement) return fail<s::Program>(statement.error());
        }
        if (has_dependency_cycle(call_edges_) || has_dependency_cycle(function_edges_))
            return fail<s::Program>(CompileError::recursive_call);
        return std::move(program_);
    }

private:
    s::Program program_;
    std::unordered_map<std::string, s::TypeId> type_names_;
    std::vector<std::uint8_t> record_defined_;
    std::vector<std::size_t> record_global_index_;
    std::unordered_map<std::string, s::ProcedureId> procedures_;
    std::unordered_map<std::string, std::uint32_t> functions_;
    std::vector<std::size_t> function_globals_;
    std::vector<std::uint32_t> function_symbol_limits_;
    std::vector<std::vector<std::uint32_t>> function_edges_;
    std::vector<std::unordered_map<std::string, s::SymbolId>> scopes_;
    std::vector<std::vector<s::ProcedureId>> call_edges_;
    std::optional<s::ProcedureId> current_procedure_;
    std::optional<std::uint32_t> current_consteval_;
    std::uint32_t loop_depth_ = 0;

    Result<bool> order_types() {
        const auto count = static_cast<s::TypeId>(program_.types.size());
        std::vector<std::vector<s::TypeId>> dependents(count);
        std::vector<std::uint32_t> remaining(count);
        std::vector<graph::Edge> edges;
        for (s::TypeId id = 0; id < count; ++id) {
            const auto& type = program_.types[id];
            const auto add = [&](s::TypeId dependency, domain::SourceSpan source) -> bool {
                if (dependency >= count) return false;
                dependents[dependency].push_back(id);
                ++remaining[id];
                edges.push_back({id, dependency, source});
                return true;
            };
            if (type.kind == s::TypeKind::array) {
                if (type.length == 0 || !add(type.element, type.source))
                    return fail<bool>(CompileError::invalid_semantic_ast);
            } else if (type.kind == s::TypeKind::record) {
                for (const auto& field : type.fields)
                    if (!add(field.type, field.source))
                        return fail<bool>(CompileError::invalid_semantic_ast);
            }
        }
        if (!graph::cycles(count, edges).empty())
            return fail<bool>(CompileError::recursive_type);
        std::queue<s::TypeId> ready;
        for (s::TypeId id = 0; id < count; ++id)
            if (remaining[id] == 0) ready.push(id);
        std::vector<s::TypeId> order;
        order.reserve(count);
        while (!ready.empty()) {
            const auto id = ready.front();
            ready.pop();
            order.push_back(id);
            for (const auto dependent : dependents[id])
                if (--remaining[dependent] == 0) ready.push(dependent);
        }
        if (order.size() != count) return fail<bool>(CompileError::recursive_type);
        std::vector<s::TypeId> remap(count);
        for (s::TypeId next = 0; next < count; ++next) remap[order[next]] = next;
        std::vector<s::Type> ordered;
        ordered.reserve(count);
        std::vector<std::uint8_t> defined(count);
        std::vector<std::size_t> source_indices(count);
        for (s::TypeId next = 0; next < count; ++next) {
            const auto old = order[next];
            ordered.push_back(std::move(program_.types[old]));
            if (old < record_defined_.size()) {
                defined[next] = record_defined_[old];
                source_indices[next] = record_global_index_[old];
            } else {
                defined[next] = 1;
            }
        }
        for (auto& type : ordered) {
            if (type.kind == s::TypeKind::array) type.element = remap[type.element];
            for (auto& field : type.fields) field.type = remap[field.type];
        }
        program_.types = std::move(ordered);
        record_defined_ = std::move(defined);
        record_global_index_ = std::move(source_indices);
        for (auto& [name, id] : type_names_) id = remap[id];
        for (auto& symbol : program_.symbols) symbol.type = remap[symbol.type];
        for (auto& expression : program_.expressions)
            if (expression) expression->type = remap[expression->type];
        for (auto& place : program_.places)
            if (place) place->type = remap[place->type];
        for (auto& function : program_.consteval_functions) {
            function.result = remap[function.result];
            for (auto& param : function.parameters) param = remap[param];
        }
        const auto remap_value = [&](s::ConstantValue& root) {
            std::vector<s::ConstantValue*> pending{&root};
            while (!pending.empty()) {
                auto* value = pending.back();
                pending.pop_back();
                value->type = remap[value->type];
                for (auto& field : value->fields) pending.push_back(&field.second);
                for (auto& element : value->elements) pending.push_back(&element);
            }
        };
        for (auto& symbol : program_.symbols)
            if (symbol.evaluated) remap_value(*symbol.evaluated);
        for (auto& expression : program_.expressions)
            if (expression && expression->evaluated) remap_value(*expression->evaluated);
        return true;
    }

    [[nodiscard]] Result<s::TypeId> resolve_type(const a::TypeRef& ref,
                                                  bool field_reference = false) const {
        if (const auto found = type_names_.find(ref.name); found != type_names_.end()) {
            const auto id = found->second;
            if (id < record_defined_.size() &&
                ((!field_reference && !record_defined_[id]) ||
                 (current_consteval_ && record_global_index_[id] > function_globals_[*current_consteval_])))
                return fail<s::TypeId>(CompileError::unknown_type);
            return id;
        }
        return fail<s::TypeId>(CompileError::unknown_type);
    }

    Result<bool> declare_function(const a::ConstevalFunction& raw, std::size_t global_index) {
        if (functions_.contains(raw.name) || procedures_.contains(raw.name) ||
            scopes_.front().contains(raw.name))
            return fail<bool>(CompileError::duplicate_name);
        auto result = declared_type(raw.result_type, raw.result_extent);
        if (!result) return fail<bool>(result.error());
        s::ConstevalFunction function{raw.name, *result, {}, raw.body, raw.source};
        for (const auto& param : raw.parameters) {
            auto type = declared_type(param.type, param.extent);
            if (!type) return fail<bool>(type.error());
            function.parameters.push_back(*type);
        }
        const auto id = static_cast<std::uint32_t>(program_.consteval_functions.size());
        functions_.emplace(raw.name, id);
        function_globals_.push_back(global_index);
        function_symbol_limits_.push_back(static_cast<std::uint32_t>(program_.symbols.size()));
        program_.consteval_functions.push_back(std::move(function));
        return true;
    }

    s::TypeId array_type(s::TypeId element, std::uint32_t length) {
        for (s::TypeId i = 0; i < program_.types.size(); ++i) {
            const auto& type = program_.types[i];
            if (type.kind == s::TypeKind::array && type.element == element && type.length == length) return i;
        }
        const auto id = static_cast<s::TypeId>(program_.types.size());
        program_.types.push_back({s::TypeKind::array, {}, element, length, {}});
        return id;
    }

    Result<std::uint32_t> require_length(a::ExprId id) {
        auto expression = analyze_expr(id);
        if (!expression) return fail<std::uint32_t>(expression.error());
        if (expression->type != 0 || expression->constant.state != s::ConstState::known ||
            expression->constant.value <= 0)
            return fail<std::uint32_t>(expression->constant.state == s::ConstState::would_trap
                ? CompileError::constant_trap : CompileError::invalid_array_length);
        return static_cast<std::uint32_t>(expression->constant.value);
    }

    Result<s::TypeId> declared_type(const a::TypeRef& ref, std::optional<a::ExprId> extent,
                                    bool field_reference = false) {
        auto type = resolve_type(ref, field_reference);
        if (!type) return type;
        if (!extent) return *type;
        auto length = require_length(*extent);
        if (!length) return fail<s::TypeId>(length.error());
        return array_type(*type, *length);
    }

    Result<s::SymbolId> add_symbol(const std::string& name, s::TypeId type, s::SymbolKind kind,
                                   s::Constant constant, domain::SourceSpan source,
                                   std::optional<s::ConstantValue> evaluated = std::nullopt) {
        if (scopes_.back().contains(name) || procedures_.contains(name) || functions_.contains(name))
            return fail<s::SymbolId>(CompileError::duplicate_name);
        if (scopes_.size() > 1) {
            if (auto global = scopes_.front().find(name); global != scopes_.front().end()) {
                const auto storage = program_.symbols[global->second].kind;
                if (storage == s::SymbolKind::input || storage == s::SymbolKind::output)
                    return fail<s::SymbolId>(CompileError::duplicate_name);
            }
        }
        const auto id = static_cast<s::SymbolId>(program_.symbols.size());
        program_.symbols.emplace_back(name, type, kind, constant, source, std::move(evaluated),
            current_consteval_.has_value());
        scopes_.back().emplace(name, id);
        return id;
    }

    [[nodiscard]] Result<s::SymbolId> lookup(const std::string& name) const {
        for (const auto& scope : scopes_ | std::views::reverse)
            if (auto found = scope.find(name); found != scope.end()) {
                if (current_consteval_ && &scope == &scopes_.front() &&
                    found->second >= function_symbol_limits_[*current_consteval_])
                    return fail<s::SymbolId>(CompileError::unknown_name);
                return found->second;
            }
        return fail<s::SymbolId>(CompileError::unknown_name);
    }

    [[nodiscard]] Result<bool> define_record(const a::StructDef& def) {
        const auto found = type_names_.find(def.name);
        if (found == type_names_.end() || record_defined_[found->second] ||
            scopes_.front().contains(def.name) || functions_.contains(def.name))
            return fail<bool>(CompileError::duplicate_name);
        s::Type type{s::TypeKind::record, def.name};
        type.source = def.source;
        std::unordered_set<std::string> names;
        for (const auto& field : def.fields) {
            if (!names.insert(field.name).second) return fail<bool>(CompileError::duplicate_name);
            auto field_type = declared_type(field.type, field.extent, true);
            if (!field_type) return fail<bool>(field_type.error());
            type.fields.push_back({field.name, *field_type, field.source});
        }
        program_.types[found->second] = std::move(type);
        record_defined_[found->second] = 1;
        return true;
    }

    Result<bool> declare_constant(const a::ConstantDecl& decl) {
        auto type = declared_type(decl.type, decl.extent);
        if (!type) return fail<bool>(type.error());
        auto value = analyze_expr(decl.value);
        if (!value) return fail<bool>(value.error());
        if (value->type != *type) return fail<bool>(CompileError::type_mismatch);
        const bool pending_call = scopes_.size() == 1 &&
            std::holds_alternative<a::CallExpr>(program_.syntax.expressions[decl.value].node);
        if ((!value->compile_time_evaluable || !value->evaluated) && !pending_call)
            return fail<bool>(value->constant.state == s::ConstState::would_trap
                ? CompileError::constant_trap : CompileError::invalid_constant);
        auto symbol = add_symbol(decl.name, *type, s::SymbolKind::constant, value->constant,
                                 decl.source, value->evaluated);
        if (!symbol) return fail<bool>(symbol.error());
        return true;
    }

    Result<bool> declare_variable(const a::VariableDecl& decl, bool global) {
        auto type = declared_type(decl.type, decl.extent);
        if (!type) return fail<bool>(type.error());
        if (global && (decl.storage == a::Storage::input || decl.storage == a::Storage::output) &&
            !host_type(*type)) return fail<bool>(CompileError::type_mismatch);
        if (decl.initializer) {
            auto initial = analyze_expr(*decl.initializer);
            if (!initial) return fail<bool>(initial.error());
            if (initial->type != *type) return fail<bool>(CompileError::type_mismatch);
            if (global && !initial->compile_time_evaluable)
                return fail<bool>(initial->constant.state == s::ConstState::would_trap
                    ? CompileError::constant_trap : CompileError::invalid_constant);
        }
        const auto kind = !global ? s::SymbolKind::local :
            decl.storage == a::Storage::input ? s::SymbolKind::input :
            decl.storage == a::Storage::output ? s::SymbolKind::output : s::SymbolKind::global;
        auto symbol = add_symbol(decl.name, *type, kind, unknown(), decl.source);
        if (!symbol) return fail<bool>(symbol.error());
        return true;
    }

    [[nodiscard]] bool host_type(s::TypeId id) const {
        std::vector<std::uint8_t> seen(program_.types.size());
        std::vector<s::TypeId> pending{id};
        while (!pending.empty()) {
            const auto current = pending.back();
            pending.pop_back();
            if (current >= program_.types.size()) return false;
            if (seen[current]) continue;
            seen[current] = 1;
            const auto& type = program_.types[current];
            if (type.kind == s::TypeKind::boolean) return false;
            if (type.kind == s::TypeKind::array) pending.push_back(type.element);
            if (type.kind == s::TypeKind::record) {
                if (current < record_defined_.size() && !record_defined_[current]) return false;
                for (const auto& field : type.fields) pending.push_back(field.type);
            }
        }
        return true;
    }

    Result<s::Expression> save_expr(a::ExprId id, s::Expression value) {
        if (!value.evaluated && is_known(value.constant))
            value.evaluated = s::ConstantValue{value.type, value.constant.value};
        program_.expressions[id] = value;
        return value;
    }

    Result<s::Expression> analyze_expr(a::ExprId id) {
        if (id.value >= program_.syntax.expressions.size()) return fail<s::Expression>(CompileError::invalid_semantic_ast);
        if (program_.expressions[id]) return *program_.expressions[id];
        const auto& raw = program_.syntax.expressions[id];
        auto value = s::Expression{0, unknown(), std::nullopt, false, false, raw.source};
        if (const auto* integer_literal = std::get_if<a::IntLiteral>(&raw.node)) {
            std::uint64_t number = 0;
            const auto [end, error] = std::from_chars(integer_literal->digits.data(),
                integer_literal->digits.data() + integer_literal->digits.size(), number);
            if (error != std::errc{} || end != integer_literal->digits.data() + integer_literal->digits.size() ||
                number > static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max()))
                return fail<s::Expression>(CompileError::invalid_literal);
            value.constant = known(static_cast<std::int32_t>(number));
            value.compile_time_evaluable = true;
        } else if (const auto* boolean_literal = std::get_if<a::BoolLiteral>(&raw.node)) {
            value.type = 1;
            value.constant = known(boolean_literal->value);
            value.compile_time_evaluable = true;
        } else if (const auto* name = std::get_if<a::Name>(&raw.node)) {
            auto symbol = lookup(name->value);
            if (!symbol) return fail<s::Expression>(symbol.error());
            const auto kind = program_.symbols[*symbol].kind;
            if (current_consteval_ && kind != s::SymbolKind::constant &&
                kind != s::SymbolKind::local && kind != s::SymbolKind::parameter)
                return fail<s::Expression>(CompileError::consteval_effect);
            value.type = program_.symbols[*symbol].type;
            value.binding = *symbol;
            value.constant = program_.symbols[*symbol].constant;
            value.evaluated = program_.symbols[*symbol].evaluated;
            value.compile_time_evaluable = value.evaluated.has_value();
        } else if (const auto* group = std::get_if<a::Grouped>(&raw.node)) {
            auto child = analyze_expr(group->inner);
            if (!child) return child;
            value.type = child->type;
            value.constant = child->constant;
            value.compile_time_evaluable = child->compile_time_evaluable;
            value.may_trap = child->may_trap;
            value.evaluated = child->evaluated;
        } else if (const auto* unary = std::get_if<a::Unary>(&raw.node)) {
            // INT32_MIN is the sole decimal magnitude that needs its unary sign to be valid.
            if (unary->operand.value >= program_.syntax.expressions.size())
                return fail<s::Expression>(CompileError::invalid_semantic_ast);
            const auto& child_raw = program_.syntax.expressions[unary->operand];
            if (unary->op == a::UnaryOp::negate) {
                if (const auto* magnitude = std::get_if<a::IntLiteral>(&child_raw.node);
                    magnitude && magnitude->digits == "2147483648") {
                    program_.expressions[unary->operand] = s::Expression{0, unknown(), std::nullopt,
                        false, false, child_raw.source};
                    value.constant = known(std::numeric_limits<std::int32_t>::min());
                    value.compile_time_evaluable = true;
                    return save_expr(id, value);
                }
            }
            auto child = analyze_expr(unary->operand);
            if (!child) return child;
            if (unary->op == a::UnaryOp::negate && child->type != 0)
                return fail<s::Expression>(CompileError::type_mismatch);
            if (unary->op == a::UnaryOp::logical_not && child->type != 0 && child->type != 1)
                return fail<s::Expression>(CompileError::type_mismatch);
            value.type = unary->op == a::UnaryOp::logical_not ? 1 : 0;
            value.may_trap = child->may_trap;
            value.constant = child->constant;
            if (is_known(value.constant)) value.constant = known(unary->op == a::UnaryOp::negate
                ? wrap(0u - static_cast<std::uint32_t>(value.constant.value))
                : value.constant.value == 0);
            value.compile_time_evaluable = is_known(value.constant);
        } else if (const auto* binary = std::get_if<a::Binary>(&raw.node)) {
            auto left = analyze_expr(binary->left);
            if (!left) return left;
            auto right = analyze_expr(binary->right);
            if (!right) return right;
            const bool logical = binary->op == a::BinaryOp::logical_and || binary->op == a::BinaryOp::logical_or;
            const bool equality = binary->op == a::BinaryOp::equal || binary->op == a::BinaryOp::not_equal;
            const bool compare = binary->op >= a::BinaryOp::less && binary->op <= a::BinaryOp::greater_equal;
            if (logical) {
                if ((left->type != 0 && left->type != 1) || (right->type != 0 && right->type != 1))
                    return fail<s::Expression>(CompileError::type_mismatch);
            } else if (equality) {
                if (left->type != right->type || (left->type != 0 && left->type != 1))
                    return fail<s::Expression>(CompileError::type_mismatch);
            } else if (left->type != 0 || right->type != 0) {
                return fail<s::Expression>(CompileError::type_mismatch);
            }
            value.type = logical || equality || compare ? 1 : 0;
            value.constant = evaluate(binary->op, left->constant, right->constant, raw.source);
            value.compile_time_evaluable = is_known(value.constant);
            const bool skip_right = logical && is_known(left->constant) &&
                ((binary->op == a::BinaryOp::logical_and && left->constant.value == 0) ||
                 (binary->op == a::BinaryOp::logical_or && left->constant.value != 0));
            value.may_trap = left->may_trap || (!skip_right && right->may_trap) ||
                value.constant.state == s::ConstState::would_trap ||
                binary->op == a::BinaryOp::divide || binary->op == a::BinaryOp::modulo;
        } else if (const auto* field_access = std::get_if<a::FieldAccess>(&raw.node)) {
            auto base = analyze_expr(field_access->base);
            if (!base) return base;
            if (program_.types[base->type].kind != s::TypeKind::record)
                return fail<s::Expression>(CompileError::invalid_field);
            const auto& fields = program_.types[base->type].fields;
            const auto field = std::ranges::find_if(fields, [&](const s::Field& f) {
                return f.name == field_access->field;
            });
            if (field == fields.end()) return fail<s::Expression>(CompileError::invalid_field);
            value.type = field->type;
            value.may_trap = base->may_trap;
            if (base->constant.state == s::ConstState::would_trap) value.constant = base->constant;
            if (base->evaluated && base->constant.state != s::ConstState::would_trap) {
                const auto& entries = base->evaluated->fields;
                const auto selected = std::ranges::find_if(entries,
                    [&](const auto& entry) { return entry.first == field_access->field; });
                if (selected != entries.end()) {
                    value.evaluated = selected->second;
                    value.compile_time_evaluable = true;
                    if (value.type == 0 || value.type == 1)
                        value.constant = known(selected->second.scalar);
                }
            }
        } else if (const auto* index_access = std::get_if<a::IndexAccess>(&raw.node)) {
            auto base = analyze_expr(index_access->base);
            if (!base) return base;
            auto index = analyze_expr(index_access->index);
            if (!index) return index;
            if (program_.types[base->type].kind != s::TypeKind::array || index->type != 0)
                return fail<s::Expression>(CompileError::type_mismatch);
            value.type = program_.types[base->type].element;
            value.may_trap = true;
            if (base->constant.state == s::ConstState::would_trap) value.constant = base->constant;
            else if (index->constant.state == s::ConstState::would_trap) value.constant = index->constant;
            if (base->evaluated && is_known(index->constant)) {
                const auto offset = index->constant.value;
                const auto length = program_.types[base->type].length;
                if (offset < 0 || static_cast<std::uint32_t>(offset) >= length) {
                    value.constant = would_trap(raw.source);
                } else {
                    const auto& aggregate = *base->evaluated;
                    if (aggregate.repeat_count != 0 && !aggregate.elements.empty())
                        value.evaluated = aggregate.elements[0];
                    else if (static_cast<std::size_t>(offset) < aggregate.elements.size())
                        value.evaluated = aggregate.elements[static_cast<std::size_t>(offset)];
                    if (value.evaluated) {
                        value.compile_time_evaluable = true;
                        if (value.type == 0 || value.type == 1)
                            value.constant = known(value.evaluated->scalar);
                    }
                }
            }
        } else if (const auto* record = std::get_if<a::RecordLiteral>(&raw.node)) {
            const auto found = type_names_.find(record->type_name);
            if (found == type_names_.end() ||
                (found->second < record_defined_.size() && !record_defined_[found->second]))
                return fail<s::Expression>(CompileError::unknown_type);
            value.type = found->second;
            if (program_.types[value.type].kind != s::TypeKind::record)
                return fail<s::Expression>(CompileError::type_mismatch);
            const auto fields = program_.types[value.type].fields;
            if (record->fields.size() != fields.size()) return fail<s::Expression>(CompileError::invalid_field);
            std::unordered_set<std::string> seen;
            bool all_evaluable = true;
            s::Constant trap{s::ConstState::unknown, 0, {}};
            s::ConstantValue evaluated{value.type};
            for (const auto& initializer : record->fields) {
                if (!seen.insert(initializer.name).second) return fail<s::Expression>(CompileError::invalid_field);
                const auto field = std::ranges::find_if(fields, [&](const s::Field& f) {
                    return f.name == initializer.name;
                });
                if (field == fields.end()) return fail<s::Expression>(CompileError::invalid_field);
                auto child = analyze_expr(initializer.value);
                if (!child) return child;
                if (child->type != field->type) return fail<s::Expression>(CompileError::type_mismatch);
                value.may_trap |= child->may_trap;
                all_evaluable &= child->compile_time_evaluable;
                if (trap.state != s::ConstState::would_trap &&
                    child->constant.state == s::ConstState::would_trap) trap = child->constant;
                if (child->evaluated) evaluated.fields.emplace_back(initializer.name, *child->evaluated);
            }
            value.compile_time_evaluable = all_evaluable;
            if (trap.state == s::ConstState::would_trap) value.constant = trap;
            if (all_evaluable && trap.state != s::ConstState::would_trap) value.evaluated = std::move(evaluated);
        } else if (const auto* list = std::get_if<a::ArrayList>(&raw.node)) {
            if (list->elements.empty()) return fail<s::Expression>(CompileError::invalid_semantic_ast);
            auto first = analyze_expr(list->elements[0]);
            if (!first) return first;
            bool all_evaluable = first->compile_time_evaluable;
            s::Constant trap = first->constant.state == s::ConstState::would_trap
                ? first->constant : s::Constant{s::ConstState::unknown, 0, {}};
            std::vector<s::ConstantValue> elements;
            if (first->evaluated) elements.push_back(*first->evaluated);
            value.may_trap = first->may_trap;
            for (std::size_t i = 1; i < list->elements.size(); ++i) {
                auto child = analyze_expr(list->elements[i]);
                if (!child) return child;
                if (child->type != first->type) return fail<s::Expression>(CompileError::type_mismatch);
                all_evaluable &= child->compile_time_evaluable;
                if (trap.state != s::ConstState::would_trap &&
                    child->constant.state == s::ConstState::would_trap) trap = child->constant;
                if (child->evaluated) elements.push_back(*child->evaluated);
                value.may_trap |= child->may_trap;
            }
            value.type = array_type(first->type, static_cast<std::uint32_t>(list->elements.size()));
            value.compile_time_evaluable = all_evaluable;
            if (trap.state == s::ConstState::would_trap) value.constant = trap;
            if (all_evaluable && trap.state != s::ConstState::would_trap)
                value.evaluated = s::ConstantValue{value.type, 0, {}, std::move(elements), 0};
        } else if (const auto* call = std::get_if<a::CallExpr>(&raw.node)) {
            const auto found = functions_.find(call->name);
            if (found == functions_.end())
                return fail<s::Expression>(procedures_.contains(call->name)
                    ? CompileError::type_mismatch : CompileError::unknown_name);
            const auto& function = program_.consteval_functions[found->second];
            if (call->arguments.size() != function.parameters.size())
                return fail<s::Expression>(CompileError::arity_mismatch);
            for (std::size_t i = 0; i < call->arguments.size(); ++i) {
                auto argument = analyze_expr(call->arguments[i]);
                if (!argument) return argument;
                if (argument->type != function.parameters[i])
                    return fail<s::Expression>(CompileError::type_mismatch);
                value.may_trap |= argument->may_trap;
            }
            value.type = function.result;
            if (current_consteval_) function_edges_[*current_consteval_].push_back(found->second);
        } else if (const auto* repeat = std::get_if<a::ArrayRepeat>(&raw.node)) {
            auto child = analyze_expr(repeat->value);
            if (!child) return child;
            auto length = require_length(repeat->count);
            if (!length) return fail<s::Expression>(length.error());
            value.type = array_type(child->type, *length);
            value.compile_time_evaluable = child->compile_time_evaluable;
            value.may_trap = child->may_trap;
            if (child->constant.state == s::ConstState::would_trap) value.constant = child->constant;
            if (child->evaluated && value.compile_time_evaluable)
                value.evaluated = s::ConstantValue{value.type, 0, {}, {*child->evaluated}, *length};
        }
        return save_expr(id, value);
    }

    Result<s::Place> analyze_place(a::PlaceId id) {
        if (id.value >= program_.syntax.places.size()) return fail<s::Place>(CompileError::invalid_semantic_ast);
        if (program_.places[id]) return *program_.places[id];
        const auto& raw = program_.syntax.places[id];
        auto root = lookup(raw.root);
        if (!root) return fail<s::Place>(root.error());
        auto type = program_.symbols[*root].type;
        bool may_trap = false;
        for (const auto& step : raw.steps) {
            if (const auto* field = std::get_if<a::FieldStep>(&step)) {
                if (program_.types[type].kind != s::TypeKind::record)
                    return fail<s::Place>(CompileError::invalid_field);
                const auto& fields = program_.types[type].fields;
                const auto found = std::ranges::find_if(fields, [&](const s::Field& f) {
                    return f.name == field->name;
                });
                if (found == fields.end()) return fail<s::Place>(CompileError::invalid_field);
                type = found->type;
            } else {
                const auto index_id = std::get<a::IndexStep>(step).index;
                auto index = analyze_expr(index_id);
                if (!index) return fail<s::Place>(index.error());
                if (program_.types[type].kind != s::TypeKind::array || index->type != 0)
                    return fail<s::Place>(CompileError::type_mismatch);
                type = program_.types[type].element;
                may_trap = true;
            }
        }
        const auto kind = program_.symbols[*root].kind;
        if (current_consteval_ && kind != s::SymbolKind::local && kind != s::SymbolKind::parameter)
            return fail<s::Place>(CompileError::consteval_effect);
        const bool writable = kind != s::SymbolKind::constant && kind != s::SymbolKind::input;
        auto place = s::Place{type, *root, writable, may_trap, raw.source};
        program_.places[id] = place;
        return place;
    }

    [[nodiscard]] Overlap overlap(a::PlaceId left_id, a::PlaceId right_id) const {
        const auto& left = program_.syntax.places[left_id];
        const auto& right = program_.syntax.places[right_id];
        if (program_.places[left_id]->root != program_.places[right_id]->root) return Overlap::no;
        bool dynamic = false;
        const auto count = std::min(left.steps.size(), right.steps.size());
        for (std::size_t i = 0; i < count; ++i) {
            const auto* lf = std::get_if<a::FieldStep>(&left.steps[i]);
            const auto* rf = std::get_if<a::FieldStep>(&right.steps[i]);
            if (lf && rf) {
                if (lf->name != rf->name) return Overlap::no;
            } else if (!lf && !rf) {
                const auto li = std::get<a::IndexStep>(left.steps[i]).index;
                const auto ri = std::get<a::IndexStep>(right.steps[i]).index;
                const auto lc = program_.expressions[li]->constant;
                const auto rc = program_.expressions[ri]->constant;
                if (is_known(lc) && is_known(rc)) {
                    if (lc.value != rc.value) return Overlap::no;
                } else {
                    dynamic = true;
                }
            } else {
                return Overlap::no;
            }
        }
        return dynamic ? Overlap::dynamic : Overlap::yes;
    }

    Result<bool> analyze_block(a::BlockId id, bool nested) {
        if (id.value >= program_.syntax.blocks.size()) return fail<bool>(CompileError::invalid_semantic_ast);
        if (nested) scopes_.emplace_back();
        const auto& block = program_.syntax.blocks[id];
        for (const auto& decl : block.declarations) {
            Result<bool> status = std::holds_alternative<a::VariableDecl>(decl)
                ? declare_variable(std::get<a::VariableDecl>(decl), false)
                : declare_constant(std::get<a::ConstantDecl>(decl));
            if (!status) return fail<bool>(status.error());
        }
        for (const auto stmt : block.statements) {
            auto status = analyze_statement(stmt);
            if (!status) return fail<bool>(status.error());
        }
        if (nested) scopes_.pop_back();
        return true;
    }

    Result<s::Statement> save_statement(a::StmtId id, s::Statement value) {
        program_.statements[id] = value;
        return value;
    }

    Result<s::Statement> analyze_statement(a::StmtId id) {
        if (id.value >= program_.syntax.statements.size())
            return fail<s::Statement>(CompileError::invalid_semantic_ast);
        if (program_.statements[id]) return *program_.statements[id];
        const auto& raw = program_.syntax.statements[id];
        auto value = s::Statement{false, false, false, raw.source};
        if (const auto* assignment = std::get_if<a::Assignment>(&raw.node)) {
            auto place = analyze_place(assignment->target);
            if (!place) return fail<s::Statement>(place.error());
            if (!place->writable) return fail<s::Statement>(CompileError::readonly_target);
            auto rhs = analyze_expr(assignment->value);
            if (!rhs) return fail<s::Statement>(rhs.error());
            if (rhs->type != place->type ||
                (assignment->op != a::AssignOp::replace && place->type != 0))
                return fail<s::Statement>(CompileError::type_mismatch);
            value.may_trap = place->may_trap || rhs->may_trap;
        } else if (const auto* parallel = std::get_if<a::ParallelAssignment>(&raw.node)) {
            if (parallel->targets.size() != parallel->values.size())
                return fail<s::Statement>(CompileError::arity_mismatch);
            for (auto target : parallel->targets) {
                auto place = analyze_place(target);
                if (!place) return fail<s::Statement>(place.error());
                if (!place->writable) return fail<s::Statement>(CompileError::readonly_target);
                value.may_trap |= place->may_trap;
            }
            for (std::size_t i = 0; i < parallel->targets.size(); ++i)
                for (std::size_t j = i + 1; j < parallel->targets.size(); ++j) {
                    const auto relation = overlap(parallel->targets[i], parallel->targets[j]);
                    if (relation == Overlap::yes) return fail<s::Statement>(CompileError::overlapping_target);
                    if (relation == Overlap::dynamic) value.needs_dynamic_overlap_check = true;
                }
            for (std::size_t i = 0; i < parallel->values.size(); ++i) {
                auto rhs = analyze_expr(parallel->values[i]);
                if (!rhs) return fail<s::Statement>(rhs.error());
                if (rhs->type != program_.places[parallel->targets[i]]->type)
                    return fail<s::Statement>(CompileError::type_mismatch);
                value.may_trap |= rhs->may_trap;
            }
        } else if (const auto* unpack = std::get_if<a::Unpack>(&raw.node)) {
            auto source = analyze_expr(unpack->value);
            if (!source) return fail<s::Statement>(source.error());
            if (program_.types[source->type].kind != s::TypeKind::record)
                return fail<s::Statement>(CompileError::type_mismatch);
            std::unordered_set<std::string> selected;
            const auto fields = program_.types[source->type].fields;
            for (const auto& binding : unpack->bindings) {
                if (!selected.insert(binding.field).second) return fail<s::Statement>(CompileError::invalid_field);
                const auto field = std::ranges::find_if(fields, [&](const s::Field& f) {
                    return f.name == binding.field;
                });
                if (field == fields.end()) return fail<s::Statement>(CompileError::invalid_field);
                auto place = analyze_place(binding.target);
                if (!place) return fail<s::Statement>(place.error());
                if (!place->writable) return fail<s::Statement>(CompileError::readonly_target);
                if (place->type != field->type) return fail<s::Statement>(CompileError::type_mismatch);
                value.may_trap |= place->may_trap;
            }
            for (std::size_t i = 0; i < unpack->bindings.size(); ++i)
                for (std::size_t j = i + 1; j < unpack->bindings.size(); ++j) {
                    const auto relation = overlap(unpack->bindings[i].target, unpack->bindings[j].target);
                    if (relation == Overlap::yes) return fail<s::Statement>(CompileError::overlapping_target);
                    if (relation == Overlap::dynamic) value.needs_dynamic_overlap_check = true;
                }
            value.may_trap |= source->may_trap;
        } else if (const auto* call = std::get_if<a::Call>(&raw.node)) {
            if (current_consteval_) return fail<s::Statement>(CompileError::consteval_effect);
            const auto found = procedures_.find(call->name);
            if (found == procedures_.end()) return fail<s::Statement>(CompileError::unknown_name);
            const auto& proc = program_.procedures[found->second];
            if (call->arguments.size() != proc.parameters.size()) return fail<s::Statement>(CompileError::arity_mismatch);
            for (std::size_t i = 0; i < call->arguments.size(); ++i) {
                auto argument = analyze_expr(call->arguments[i]);
                if (!argument) return fail<s::Statement>(argument.error());
                if (argument->type != proc.parameters[i]) return fail<s::Statement>(CompileError::type_mismatch);
                value.may_trap |= argument->may_trap;
            }
            if (current_procedure_) call_edges_[*current_procedure_].push_back(found->second);
            value.may_trap = true; // Callee effects are retained conservatively until IR analysis.
            value.may_suspend = true;
        } else if (const auto* intrinsic = std::get_if<a::IntrinsicCall>(&raw.node)) {
            if (current_consteval_) return fail<s::Statement>(CompileError::consteval_effect);
            value.may_trap = intrinsic->kind == a::IntrinsicKind::trap;
            value.may_suspend = intrinsic->kind == a::IntrinsicKind::present ||
                intrinsic->kind == a::IntrinsicKind::yield || intrinsic->kind == a::IntrinsicKind::wait_input;
            if (intrinsic->kind == a::IntrinsicKind::present) ++program_.frame_effects;
            if (intrinsic->kind == a::IntrinsicKind::yield) ++program_.yield_effects;
        } else if (const auto* branch = std::get_if<a::If>(&raw.node)) {
            auto condition = analyze_expr(branch->condition);
            if (!condition) return fail<s::Statement>(condition.error());
            if (condition->type != 0 && condition->type != 1) return fail<s::Statement>(CompileError::type_mismatch);
            value.may_trap = condition->may_trap;
            auto body = analyze_block(branch->then_block, true);
            if (!body) return fail<s::Statement>(body.error());
            if (branch->else_branch) {
                auto other = analyze_statement(*branch->else_branch);
                if (!other) return other;
            }
        } else if (const auto* loop = std::get_if<a::While>(&raw.node)) {
            auto condition = analyze_expr(loop->condition);
            if (!condition) return fail<s::Statement>(condition.error());
            if (condition->type != 0 && condition->type != 1) return fail<s::Statement>(CompileError::type_mismatch);
            value.may_trap = condition->may_trap;
            ++loop_depth_;
            auto body = analyze_block(loop->body, true);
            --loop_depth_;
            if (!body) return fail<s::Statement>(body.error());
        } else if (const auto* ret = std::get_if<a::Return>(&raw.node)) {
            if (current_consteval_) {
                if (!ret->value) return fail<s::Statement>(CompileError::type_mismatch);
                auto returned = analyze_expr(*ret->value);
                if (!returned) return fail<s::Statement>(returned.error());
                if (returned->type != program_.consteval_functions[*current_consteval_].result)
                    return fail<s::Statement>(CompileError::type_mismatch);
                value.may_trap = returned->may_trap;
            } else {
                if (!current_procedure_) return fail<s::Statement>(CompileError::invalid_control);
                if (ret->value) return fail<s::Statement>(CompileError::type_mismatch);
            }
        } else if (std::holds_alternative<a::Break>(raw.node) ||
                   std::holds_alternative<a::Continue>(raw.node)) {
            if (loop_depth_ == 0) return fail<s::Statement>(CompileError::invalid_control);
        } else if (const auto* block = std::get_if<a::BlockStatement>(&raw.node)) {
            auto body = analyze_block(block->block, true);
            if (!body) return fail<s::Statement>(body.error());
        }
        return save_statement(id, value);
    }

};

} // namespace

SemanticAstBuilder::Result SemanticAstBuilder::build(a::Program&& syntax) noexcept {
    try {
        return Analyzer{std::move(syntax)}.run();
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

} // namespace facio::compiler::implementations
