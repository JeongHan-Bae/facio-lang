#include "builder.hpp"
#include "loop_rules.hpp"
#include "scope_graph.hpp"
#include "../graph/acyclicity.hpp"
#include "../template_resolution/candidate_resolver.hpp"
#include "../template_resolution/ast_specializer.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <compare>
#include <cstdint>
#include <limits>
#include <map>
#include <new>
#include <queue>
#include <ranges>
#include <stack>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#ifndef FACIO_MAX_PREREQUISITE_DEPTH
#define FACIO_MAX_PREREQUISITE_DEPTH 128
#endif
static_assert(FACIO_MAX_PREREQUISITE_DEPTH > 0);

namespace facio::compiler::implementations {
namespace {

namespace a = domain::ast;
namespace s = domain::semantic_ast;
namespace m = domain::mid_ir;
template<class T> using Result = CompileOutcome<T>;

template<class T>
Result<T> fail(CompileError error, domain::SourceSpan origin = {}) {
    return CompileFailure{error, origin, {}};
}
template<class T>
Result<T> fail(CompileFailure error) { return std::move(error); }

constexpr s::Constant unknown() noexcept { return {}; }
constexpr s::Constant known(std::int32_t value) noexcept { return {s::ConstState::known, value}; }
constexpr s::Constant would_trap(domain::SourceSpan origin = {}) noexcept {
    return {s::ConstState::would_trap, 0, origin};
}
constexpr bool is_known(s::Constant fact) noexcept { return fact.state == s::ConstState::known; }
constexpr std::int32_t wrap(std::uint32_t bits) noexcept { return std::bit_cast<std::int32_t>(bits); }

s::ConstantValue semantic_value(const m::ConstantValue& source) {
    s::ConstantValue value{source.type, source.scalar};
    for (const auto& field : source.fields)
        value.fields.emplace_back(field.first, semantic_value(field.second));
    for (const auto& element : source.elements)
        value.elements.push_back(semantic_value(element));
    return value;
}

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

struct TemplateValueKey {
    std::string type;
    std::vector<std::int32_t> cells;
    auto operator<=>(const TemplateValueKey&) const = default;
};
struct TemplateInstanceKey {
    std::string family;
    std::vector<TemplateValueKey> arguments;
    std::size_t declaration_index = 0;
    auto operator<=>(const TemplateInstanceKey&) const = default;
};

class Analyzer {
public:
    explicit Analyzer(a::Program source, std::uint32_t max_template_instances,
                      const DependentGraph* dependencies, MidConstevalLimits limits)
        : max_template_instances_(max_template_instances), dependencies_(dependencies),
          prerequisite_limits_(limits) {
        prerequisite_frames_.reserve(max_prerequisite_depth_);
        std::vector<std::size_t> reserved_indices;
        reserved_indices.reserve(max_prerequisite_depth_);
        prerequisite_stack_ = PrerequisiteStack{std::move(reserved_indices)};
        program_.syntax = std::move(source);
        program_.expressions.resize(program_.syntax.expressions.size());
        program_.places.resize(program_.syntax.places.size());
        program_.statements.resize(program_.syntax.statements.size());
        program_.statement_header_symbols.resize(program_.syntax.statements.size());
        program_.global_symbols.resize(program_.syntax.globals.size());
        program_.block_symbols.resize(program_.syntax.blocks.size());
        program_.types.push_back({s::TypeKind::int32, "int"});
        program_.types.push_back({s::TypeKind::boolean, "bool"});
        type_names_.emplace("int", 0);
        type_names_.emplace("bool", 1);
        record_defined_ = {1, 1};
        record_global_index_ = {0, 0};
        template_headers_checked_.resize(program_.syntax.templates.size(), false);
        template_head_keys_.resize(program_.syntax.templates.size());
        template_family_keys_.resize(program_.syntax.templates.size());
        template_predicate_keys_.resize(program_.syntax.templates.size());
        global_symbol_ids_.resize(program_.syntax.globals.size());
        global_constant_by_symbol_.reserve(program_.syntax.globals.size());
        constant_states_.resize(program_.syntax.globals.size());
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
        for (std::size_t index = 0; index < program_.syntax.globals.size(); ++index) {
            const auto& item = program_.syntax.globals[index];
            if (const auto* constant = std::get_if<a::ConstantDecl>(&item)) {
                auto added = add_symbol(constant->name, 0, s::SymbolKind::constant,
                                        unknown(), constant->source);
                if (!added) return fail<s::Program>(added.error());
                global_symbol_ids_[index] = *added;
                program_.global_symbols[index] = *added;
                global_constant_by_symbol_.emplace(*added, index);
            } else if (const auto* variable = std::get_if<a::VariableDecl>(&item)) {
                const auto kind = variable->storage == a::Storage::input ? s::SymbolKind::input :
                    variable->storage == a::Storage::output ? s::SymbolKind::output : s::SymbolKind::global;
                if (kind == s::SymbolKind::input && program_.input_root)
                    return fail<s::Program>(CompileError::duplicate_input_root, variable->source);
                if (kind == s::SymbolKind::output && program_.output_root)
                    return fail<s::Program>(CompileError::duplicate_output_root, variable->source);
                auto added = add_symbol(variable->name, 0, kind, unknown(), variable->source);
                if (!added) return fail<s::Program>(added.error());
                global_symbol_ids_[index] = *added;
                program_.global_symbols[index] = *added;
                if (kind == s::SymbolKind::input) program_.input_root = *added;
                if (kind == s::SymbolKind::output) program_.output_root = *added;
            }
        }
        auto families = validate_template_families();
        if (!families) return fail<s::Program>(families.error());
        for (const auto& item : program_.syntax.globals)
            if (const auto* def = std::get_if<a::StructDef>(&item)) {
                auto status = define_record(*def);
                if (!status) return fail<s::Program>(status.error());
            }
        for (std::size_t index = 0; index < program_.syntax.globals.size(); ++index)
            if (const auto* function = std::get_if<a::ConstevalFunction>(&program_.syntax.globals[index])) {
                auto status = declare_function(*function, index);
                if (!status) return fail<s::Program>(status.error());
            }
        function_edges_.resize(program_.consteval_functions.size());
        function_body_state_.resize(program_.consteval_functions.size());
        for (std::size_t global_index = 0; global_index < program_.syntax.globals.size(); ++global_index) {
            const auto& item = program_.syntax.globals[global_index];
            if (std::holds_alternative<a::StructDef>(item) ||
                std::holds_alternative<a::ConstevalFunction>(item)) continue;
            if (std::holds_alternative<a::ConstantDecl>(item)) {
                auto status = ensure_global_constant(global_index);
                if (!status) return fail<s::Program>(status.error());
            } else {
                const auto& variable = std::get<a::VariableDecl>(item);
                auto status = declare_variable(variable, true, global_index);
                if (!status) return fail<s::Program>(status.error());
            }
        }
        auto ordered = order_types();
        if (!ordered) return fail<s::Program>(ordered.error());
        for (std::uint32_t id = 0; id < program_.consteval_functions.size(); ++id) {
            auto body = ensure_consteval_body(id);
            if (!body) return fail<s::Program>(body.error());
        }
        for (const auto& proc : program_.syntax.procedures) {
            if (procedures_.contains(proc.name) || functions_.contains(proc.name) ||
                scopes_.front().contains(proc.name))
                return fail<s::Program>(CompileError::duplicate_name);
            s::Procedure definition{proc.name, {}, proc.body, proc.source};
            for (const auto& param : proc.parameters) {
                if (param.extent)
                    return fail<s::Program>(CompileError::unsupported_feature, param.source);
                auto type = resolve_type(param.type);
                if (!type) return fail<s::Program>(type.error());
                if (program_.types[*type].kind == s::TypeKind::array)
                    return fail<s::Program>(CompileError::type_mismatch);
                definition.parameters.push_back(*type);
                definition.parameter_modes.push_back(param.mode);
            }
            const auto id = static_cast<s::ProcedureId>(program_.procedures.size());
            procedures_.emplace(proc.name, id);
            program_.procedures.push_back(std::move(definition));
        }
        call_edges_.resize(program_.procedures.size());
        output_parameters_.resize(program_.procedures.size());
        const auto original_procedure_count = program_.syntax.procedures.size();
        for (std::size_t i = 0; i < original_procedure_count; ++i) {
            current_procedure_ = static_cast<s::ProcedureId>(i);
            output_formals_.clear();
            std::vector<std::pair<s::SymbolId, domain::SourceSpan>> outputs;
            scopes_.emplace_back();
            const auto& proc = program_.syntax.procedures[i];
            for (std::size_t j = 0; j < proc.parameters.size(); ++j) {
                auto added = add_symbol(proc.parameters[j].name, program_.procedures[i].parameters[j],
                                        s::SymbolKind::parameter, unknown(), proc.parameters[j].source);
                if (!added) return fail<s::Program>(added.error());
                program_.procedures[i].parameter_symbols.push_back(*added);
                program_.symbols[*added].declared_readonly = proc.parameters[j].declared_const;
                if (proc.parameters[j].mode == a::ParameterMode::into) {
                    output_formals_.insert(*added);
                    outputs.emplace_back(*added, proc.parameters[j].source);
                }
            }
            auto body = analyze_block(proc.body, false);
            if (!body) return fail<s::Program>(body.error());
            output_parameters_[i] = std::move(outputs);
            scopes_.pop_back();
        }
        output_formals_.clear();
        current_procedure_.reset();
        for (const auto id : program_.syntax.entry) {
            auto statement = analyze_statement(id);
            if (!statement) return fail<s::Program>(statement.error());
        }
        if (has_dependency_cycle(call_edges_) || has_dependency_cycle(function_edges_))
            return fail<s::Program>(CompileError::recursive_call);
        auto scopes = ScopeGraph::populate(program_);
        if (!scopes) return fail<s::Program>(scopes.error());
        auto loops = LoopRules::check(program_);
        if (!loops) return fail<s::Program>(loops.error());
        return_summary_.assign(program_.procedures.size(), -1);
        for (std::size_t i = 0; i < program_.syntax.procedures.size(); ++i)
            for (const auto& [symbol, source] : output_parameters_[i]) {
                auto checked = check_output_flow(program_.syntax.procedures[i].body, symbol, source);
                if (!checked) return fail<s::Program>(checked.error());
            }
        for (std::size_t template_index = 0;
             template_index < program_.syntax.templates.size(); ++template_index) {
            auto checked = validate_template_header(template_index);
            if (!checked) return fail<s::Program>(checked.error());
        }
        infer_value_formal_permissions();
        return std::move(program_);
    }

private:
    struct PrerequisiteFrame {
        std::string name;
        domain::SourceSpan incoming;
    };
    using PrerequisiteStack = std::stack<std::size_t,
                                         std::vector<std::size_t>>;

    class ScopeFrame {
    public:
        explicit ScopeFrame(std::vector<std::unordered_map<std::string, s::SymbolId>>& scopes)
            : scopes_(scopes) { scopes_.emplace_back(); }
        ScopeFrame(const ScopeFrame&) = delete;
        ScopeFrame& operator=(const ScopeFrame&) = delete;
        ~ScopeFrame() { scopes_.pop_back(); }
    private:
        std::vector<std::unordered_map<std::string, s::SymbolId>>& scopes_;
    };

    class ActivePrerequisite {
    public:
        ActivePrerequisite(PrerequisiteStack& stack,
                           std::vector<PrerequisiteFrame>& frames,
                           std::string name, domain::SourceSpan source)
            : stack_(stack), frames_(frames) {
            frames_.push_back({std::move(name), source});
            stack_.push(frames_.size() - 1);
        }
        ActivePrerequisite(const ActivePrerequisite&) = delete;
        ActivePrerequisite& operator=(const ActivePrerequisite&) = delete;
        ~ActivePrerequisite() {
            stack_.pop();
            frames_.pop_back();
        }
    private:
        PrerequisiteStack& stack_;
        std::vector<PrerequisiteFrame>& frames_;
    };

    class IsolatedGlobalScope {
    public:
        explicit IsolatedGlobalScope(
            std::vector<std::unordered_map<std::string, s::SymbolId>>& scopes)
            : scopes_(scopes), saved_(std::move(scopes)) {
            scopes_.push_back(saved_.front());
        }
        IsolatedGlobalScope(const IsolatedGlobalScope&) = delete;
        IsolatedGlobalScope& operator=(const IsolatedGlobalScope&) = delete;
        ~IsolatedGlobalScope() { scopes_ = std::move(saved_); }
    private:
        std::vector<std::unordered_map<std::string, s::SymbolId>>& scopes_;
        std::vector<std::unordered_map<std::string, s::SymbolId>> saved_;
    };

    class ActiveConsteval {
    public:
        ActiveConsteval(std::optional<std::uint32_t>& current, std::uint32_t id)
            : current_(current), previous_(current) { current_ = id; }
        ActiveConsteval(const ActiveConsteval&) = delete;
        ActiveConsteval& operator=(const ActiveConsteval&) = delete;
        ~ActiveConsteval() { current_ = previous_; }
    private:
        std::optional<std::uint32_t>& current_;
        std::optional<std::uint32_t> previous_;
    };

    class ActiveProcedure {
    public:
        ActiveProcedure(std::optional<s::ProcedureId>& current,
                        s::ProcedureId id)
            : current_(current), previous_(current) { current_ = id; }
        ActiveProcedure(const ActiveProcedure&) = delete;
        ActiveProcedure& operator=(const ActiveProcedure&) = delete;
        ~ActiveProcedure() { current_ = previous_; }
    private:
        std::optional<s::ProcedureId>& current_;
        std::optional<s::ProcedureId> previous_;
    };

    class IsolatedOutputFormals {
    public:
        explicit IsolatedOutputFormals(std::unordered_set<s::SymbolId>& formals)
            : formals_(formals), saved_(std::move(formals)) {}
        IsolatedOutputFormals(const IsolatedOutputFormals&) = delete;
        IsolatedOutputFormals& operator=(const IsolatedOutputFormals&) = delete;
        ~IsolatedOutputFormals() { formals_ = std::move(saved_); }
    private:
        std::unordered_set<s::SymbolId>& formals_;
        std::unordered_set<s::SymbolId> saved_;
    };

    class ActiveTemplateInstance {
    public:
        ActiveTemplateInstance(std::vector<TemplateInstanceKey>& active,
                               TemplateInstanceKey key)
            : active_(active) { active_.push_back(std::move(key)); }
        ActiveTemplateInstance(const ActiveTemplateInstance&) = delete;
        ActiveTemplateInstance& operator=(const ActiveTemplateInstance&) = delete;
        ~ActiveTemplateInstance() { active_.pop_back(); }
    private:
        std::vector<TemplateInstanceKey>& active_;
    };

    s::Program program_;
    std::uint32_t max_template_instances_;
    const DependentGraph* dependencies_;
    MidConstevalLimits prerequisite_limits_;
    std::vector<bool> template_headers_checked_;
    std::vector<std::string> template_head_keys_;
    std::vector<std::string> template_family_keys_;
    std::vector<std::string> template_predicate_keys_;
    std::vector<std::optional<s::SymbolId>> global_symbol_ids_;
    std::unordered_map<s::SymbolId, std::size_t> global_constant_by_symbol_;
    std::vector<std::uint8_t> constant_states_;
    PrerequisiteStack prerequisite_stack_;
    std::vector<PrerequisiteFrame> prerequisite_frames_;
    static constexpr std::size_t max_prerequisite_depth_ = FACIO_MAX_PREREQUISITE_DEPTH;
    std::unordered_map<std::string, s::TypeId> type_names_;
    std::map<TemplateInstanceKey, s::TypeId> template_instances_;
    std::map<TemplateValueKey, std::string> materialized_bindings_;
    std::vector<TemplateInstanceKey> active_record_instances_;
    std::map<TemplateInstanceKey, s::ProcedureId> procedure_instances_;
    std::vector<TemplateInstanceKey> active_procedure_instances_;
    std::map<TemplateInstanceKey, std::uint32_t> function_instances_;
    std::vector<TemplateInstanceKey> active_function_instances_;
    std::vector<std::uint8_t> record_defined_;
    std::vector<std::size_t> record_global_index_;
    std::unordered_map<std::string, s::ProcedureId> procedures_;
    std::unordered_map<std::string, std::uint32_t> functions_;
    std::vector<std::size_t> function_globals_;
    std::vector<std::vector<std::uint32_t>> function_edges_;
    std::vector<std::uint8_t> function_body_state_;
    std::vector<std::unordered_map<std::string, s::SymbolId>> scopes_;
    std::vector<std::vector<s::ProcedureId>> call_edges_;
    std::vector<std::vector<std::pair<s::SymbolId, domain::SourceSpan>>> output_parameters_;
    std::vector<std::int8_t> return_summary_;

    void infer_value_formal_permissions() {
        std::vector<bool> written(program_.symbols.size());
        const auto mark = [&](a::PlaceId id) {
            if (id.value < program_.places.size() && program_.places[id] &&
                program_.places[id]->root < written.size())
                written[program_.places[id]->root] = true;
        };
        for (std::size_t id = 0; id < program_.syntax.statements.size(); ++id) {
            if (id >= program_.statements.size() || !program_.statements[id]) continue;
            const auto& node = program_.syntax.statements[id].node;
            if (const auto* assignment = std::get_if<a::Assignment>(&node))
                mark(assignment->target);
            else if (const auto* parallel = std::get_if<a::ParallelAssignment>(&node)) {
                for (const auto target : parallel->targets) mark(target);
            } else if (const auto* unpack = std::get_if<a::Unpack>(&node)) {
                for (const auto& binding : unpack->bindings) mark(binding.target);
            }
            for (const auto& actual : program_.statements[id]->output_actuals)
                if (actual) mark(*actual);
        }
        for (const auto& procedure : program_.procedures)
            for (std::size_t index = 0; index < procedure.parameter_symbols.size(); ++index) {
                if (index >= procedure.parameter_modes.size() ||
                    procedure.parameter_modes[index] != a::ParameterMode::value) continue;
                const auto symbol = procedure.parameter_symbols[index];
                if (symbol < written.size())
                    program_.symbols[symbol].effective_readonly = !written[symbol];
            }
        for (const auto& function : program_.consteval_functions)
            for (const auto symbol : function.parameter_symbols)
                if (symbol < written.size())
                    program_.symbols[symbol].effective_readonly = !written[symbol];
    }
    std::optional<s::ProcedureId> current_procedure_;
    std::optional<std::uint32_t> current_consteval_;
    std::unordered_set<s::SymbolId> output_formals_;
    std::uint32_t loop_depth_ = 0;

    [[nodiscard]] CompileFailure prerequisite_cycle(std::string_view name,
        domain::SourceSpan closing_source, bool target_already_pushed) const {
        if (prerequisite_stack_.empty() ||
            prerequisite_stack_.top() + 1 != prerequisite_frames_.size())
            return {CompileError::invalid_semantic_ast, closing_source, {}};
        const auto first = std::ranges::find_if(prerequisite_frames_, [&](const auto& frame) {
            return frame.name == name;
        });
        if (first == prerequisite_frames_.end() ||
            (target_already_pushed && first + 1 == prerequisite_frames_.end()))
            return {CompileError::invalid_semantic_ast, closing_source, {}};
        DependencyCycle cycle;
        for (auto current = first + 1; current != prerequisite_frames_.end(); ++current)
            cycle.steps.push_back({(current - 1)->name, current->name,
                                   current->incoming});
        if (!target_already_pushed)
            cycle.steps.push_back({prerequisite_frames_.back().name,
                                   std::string{name}, closing_source});
        return {CompileError::cyclic_compile_time_dependency,
                closing_source, {std::move(cycle)}};
    }

    static void append_key(std::string& output, std::string_view part) {
        output += std::to_string(part.size());
        output += ':';
        output += part;
    }

    Result<std::string> expression_key(a::ExprId id,
                                       const std::vector<a::Parameter>& formals,
                                       std::uint32_t depth = 0) const {
        if (id.value >= program_.syntax.expressions.size() || depth > 512)
            return fail<std::string>(CompileError::invalid_semantic_ast);
        const auto& node = program_.syntax.expressions[id].node;
        if (const auto* grouped = std::get_if<a::Grouped>(&node))
            return expression_key(grouped->inner, formals, depth + 1);
        std::string key;
        const auto child = [&](a::ExprId next) -> Result<bool> {
            auto part = expression_key(next, formals, depth + 1);
            if (!part) return fail<bool>(part.error());
            append_key(key, *part);
            return true;
        };
        if (const auto* integer = std::get_if<a::IntLiteral>(&node)) {
            key = "integer";
            append_key(key, integer->digits);
        } else if (const auto* boolean = std::get_if<a::BoolLiteral>(&node)) {
            key = boolean->value ? "true" : "false";
        } else if (const auto* name = std::get_if<a::Name>(&node)) {
            key = "name";
            const auto formal = std::ranges::find_if(formals, [&](const a::Parameter& item) {
                return item.name == name->value;
            });
            if (formal != formals.end())
                append_key(key, "$" + std::to_string(formal - formals.begin()));
            else append_key(key, name->value);
        } else if (const auto* unary = std::get_if<a::Unary>(&node)) {
            key = "unary" + std::to_string(static_cast<int>(unary->op));
            auto done = child(unary->operand);
            if (!done) return fail<std::string>(done.error());
        } else if (const auto* binary = std::get_if<a::Binary>(&node)) {
            key = "binary" + std::to_string(static_cast<int>(binary->op));
            auto left = child(binary->left);
            if (!left) return fail<std::string>(left.error());
            auto right = child(binary->right);
            if (!right) return fail<std::string>(right.error());
        } else if (const auto* call = std::get_if<a::CallExpr>(&node)) {
            key = "call";
            append_key(key, call->name);
            for (const auto& argument : call->template_arguments) {
                auto done = child(argument.value);
                if (!done) return fail<std::string>(done.error());
            }
            key += '|';
            for (const auto argument : call->arguments) {
                auto done = child(argument);
                if (!done) return fail<std::string>(done.error());
            }
        } else if (const auto* projection = std::get_if<a::FieldAccess>(&node)) {
            key = "field";
            auto done = child(projection->base);
            if (!done) return fail<std::string>(done.error());
            append_key(key, projection->field);
        } else if (const auto* index = std::get_if<a::IndexAccess>(&node)) {
            key = "index";
            auto base = child(index->base);
            if (!base) return fail<std::string>(base.error());
            auto selected = child(index->index);
            if (!selected) return fail<std::string>(selected.error());
        } else if (const auto* record = std::get_if<a::RecordLiteral>(&node)) {
            key = "record";
            append_key(key, record->type_name);
            for (const auto& argument : record->template_arguments) {
                auto done = child(argument.value);
                if (!done) return fail<std::string>(done.error());
            }
            key += '|';
            for (const auto& initializer : record->fields) {
                append_key(key, initializer.name);
                auto done = child(initializer.value);
                if (!done) return fail<std::string>(done.error());
            }
        } else if (const auto* list = std::get_if<a::ArrayList>(&node)) {
            key = "array";
            for (const auto item : list->elements) {
                auto done = child(item);
                if (!done) return fail<std::string>(done.error());
            }
        } else if (const auto* repeat = std::get_if<a::ArrayRepeat>(&node)) {
            key = "repeat";
            auto value = child(repeat->value);
            if (!value) return fail<std::string>(value.error());
            auto count = child(repeat->count);
            if (!count) return fail<std::string>(count.error());
        } else if (std::holds_alternative<a::ZeroInitializer>(node)) {
            key = "zero";
        } else if (const auto* braces = std::get_if<a::BraceInitializer>(&node)) {
            key = braces->fields.empty() ? "positional-braces" : "named-braces";
            for (const auto element : braces->elements) {
                auto done = child(element);
                if (!done) return fail<std::string>(done.error());
            }
            for (const auto& initializer : braces->fields) {
                append_key(key, initializer.name);
                auto done = child(initializer.value);
                if (!done) return fail<std::string>(done.error());
            }
        }
        return key;
    }

    Result<std::string> type_ref_key(const a::TypeRef& type,
                                     const std::vector<a::Parameter>& formals) const {
        std::string key{"type"};
        append_key(key, type.name);
        for (const auto& argument : type.template_arguments) {
            auto expression = expression_key(argument.value, formals);
            if (!expression) return expression;
            append_key(key, *expression);
        }
        return key;
    }

    Result<std::string> template_head_key(
        const a::TemplateDecl& candidate,
        const std::vector<s::TypeId>& formal_types) const {
        std::string key;
        const auto& formals = candidate.value_formals;
        if (const auto* record = std::get_if<a::StructDef>(&candidate.declaration)) {
            key = "record";
            append_key(key, record->name);
        } else if (const auto* procedure = std::get_if<a::Procedure>(&candidate.declaration)) {
            key = "procedure";
            append_key(key, procedure->name);
        } else {
            key = "function";
            append_key(key, std::get<a::ConstevalFunction>(candidate.declaration).name);
        }
        for (const auto type : formal_types) {
            auto identity = template_type_key(type);
            if (!identity) return identity;
            append_key(key, *identity);
        }
        const auto signature_parameter = [&](const a::Parameter& parameter) -> Result<bool> {
            auto type = type_ref_key(parameter.type, formals);
            if (!type) return fail<bool>(type.error());
            append_key(key, *type);
            key += parameter.mode == a::ParameterMode::into ? 'O' : 'V';
            key += parameter.declared_const ? 'C' : '-';
            if (parameter.extent) {
                auto extent = expression_key(*parameter.extent, formals);
                if (!extent) return fail<bool>(extent.error());
                append_key(key, *extent);
            } else key += '-';
            return true;
        };
        if (const auto* procedure = std::get_if<a::Procedure>(&candidate.declaration)) {
            key += '|';
            for (const auto& parameter : procedure->parameters) {
                auto done = signature_parameter(parameter);
                if (!done) return fail<std::string>(done.error());
            }
        } else if (const auto* function = std::get_if<a::ConstevalFunction>(&candidate.declaration)) {
            key += '|';
            auto result = type_ref_key(function->result_type, formals);
            if (!result) return result;
            append_key(key, *result);
            if (function->result_extent) {
                auto extent = expression_key(*function->result_extent, formals);
                if (!extent) return extent;
                append_key(key, *extent);
            } else key += '-';
            for (const auto& parameter : function->parameters) {
                auto done = signature_parameter(parameter);
                if (!done) return fail<std::string>(done.error());
            }
        }
        return key;
    }

    Result<bool> validate_template_families() const {
        struct NamedDeclaration {
            std::string name;
            domain::SourceSpan source;
        };
        std::vector<NamedDeclaration> ordinary;
        for (const auto& item : program_.syntax.globals)
            std::visit([&](const auto& declaration) {
                ordinary.push_back({declaration.name, declaration.source});
            }, item);
        for (const auto& procedure : program_.syntax.procedures)
            ordinary.push_back({procedure.name, procedure.source});
        std::ranges::sort(ordinary, {},
            [](const NamedDeclaration& item) { return item.source.begin; });
        for (std::size_t current = 0; current < ordinary.size(); ++current)
            for (std::size_t prior = 0; prior < current; ++prior)
                if (ordinary[prior].name == ordinary[current].name) {
                    CompileFailure conflict{CompileError::duplicate_name,
                        ordinary[current].source, {}};
                    conflict.related_origins = {
                        ordinary[prior].source, ordinary[current].source};
                    return conflict;
                }
        struct Family {
            std::string name;
            std::string kind;
            std::string formals;
            std::string predicate;
            std::size_t declaration;
        };
        std::vector<Family> registered;
        for (std::size_t index = 0; index < program_.syntax.templates.size(); ++index) {
            const auto& candidate = program_.syntax.templates[index];
            std::string name;
            std::string kind;
            if (const auto* record = std::get_if<a::StructDef>(&candidate.declaration)) {
                name = record->name;
                kind = "record";
            } else if (const auto* procedure =
                           std::get_if<a::Procedure>(&candidate.declaration)) {
                name = procedure->name;
                kind = "procedure";
            } else {
                name = std::get<a::ConstevalFunction>(candidate.declaration).name;
                kind = "function";
            }
            const auto ordinary_name = std::ranges::find_if(ordinary,
                [&](const NamedDeclaration& item) { return item.name == name; });
            if (ordinary_name != ordinary.end()) {
                CompileFailure conflict{CompileError::template_signature_mismatch,
                    candidate.head_source, {}};
                conflict.related_origins = {
                    ordinary_name->source, candidate.head_source};
                return conflict;
            }
            std::string formals;
            append_key(formals, std::to_string(candidate.value_formals.size()));
            for (const auto& formal : candidate.value_formals) {
                auto type = type_ref_key(formal.type, candidate.value_formals);
                if (!type) return fail<bool>(type.error());
                append_key(formals, *type);
                if (formal.extent) {
                    auto extent = expression_key(*formal.extent, candidate.value_formals);
                    if (!extent) return fail<bool>(extent.error());
                    append_key(formals, *extent);
                } else {
                    append_key(formals, "scalar");
                }
            }
            auto predicate = candidate.constraint
                ? expression_key(*candidate.constraint, candidate.value_formals)
                : Result<std::string>{std::string{"true"}};
            if (!predicate) return fail<bool>(predicate.error());
            for (const auto& previous : registered) {
                if (previous.name != name) continue;
                if (previous.kind == kind && previous.formals == formals &&
                    previous.predicate != *predicate) continue;
                const auto& first = program_.syntax.templates[previous.declaration];
                CompileFailure conflict{CompileError::template_signature_mismatch,
                    candidate.head_source, {}};
                conflict.related_origins = {first.head_source, candidate.head_source};
                return conflict;
            }
            registered.push_back({std::move(name), std::move(kind),
                std::move(formals), std::move(*predicate), index});
        }
        return true;
    }

    Result<bool> validate_template_header(std::size_t index) {
        if (index >= program_.syntax.templates.size())
            return fail<bool>(CompileError::invalid_semantic_ast);
        if (template_headers_checked_[index]) return true;
        const auto& templated = program_.syntax.templates[index];
        ScopeFrame frame{scopes_};
        std::vector<s::TypeId> formal_types;
        std::unordered_set<std::string> dependent_formals;
        for (const auto& formal : templated.value_formals) {
            bool dependent_type = false;
            for (const auto& argument : formal.type.template_arguments) {
                auto fact = analyze_expr(argument.value);
                if (!fact) return fail<bool>(fact.error());
                if (!fact->source_eligible)
                    return fail<bool>(CompileError::invalid_constant,
                                      argument.source);
                dependent_type |= contains_unbound_formal(argument.value);
            }
            auto type = dependent_type
                ? Result<s::TypeId>{s::TypeId{0}}
                : declared_type(formal.type, formal.extent);
            bool dependent_extent = false;
            if (!type && formal.extent &&
                type.error().code == CompileError::invalid_array_length &&
                contains_unbound_formal(*formal.extent)) {
                auto element = resolve_type(formal.type);
                if (!element) return fail<bool>(element.error());
                const auto& extent = program_.expressions[*formal.extent];
                if (!extent || extent->type != 0)
                    return fail<bool>(CompileError::type_mismatch,
                                      program_.syntax.expressions[
                                          *formal.extent].source);
                if (!extent->source_eligible)
                    return fail<bool>(CompileError::invalid_constant,
                                      program_.syntax.expressions[
                                          *formal.extent].source);
                type = array_type(*element, 1);
                dependent_extent = true;
            }
            if (!type) return fail<bool>(type.error());
            formal_types.push_back(*type);
            auto bound = add_symbol(formal.name, *type, s::SymbolKind::constant,
                                    unknown(), formal.source);
            if (!bound) return fail<bool>(bound.error());
            program_.symbols[*bound].compile_time_only = true;
            if (dependent_type || dependent_extent)
                dependent_formals.insert(formal.name);
        }
        if (templated.constraint) {
            if (dependent_formals.empty()) {
                auto predicate = analyze_expr(*templated.constraint);
                if (!predicate) return fail<bool>(predicate.error());
                if (predicate->type != 1)
                    return fail<bool>(CompileError::type_mismatch,
                        program_.syntax.expressions[
                            *templated.constraint].source);
                if (!predicate->source_eligible)
                    return fail<bool>(CompileError::invalid_constant,
                        program_.syntax.expressions[
                            *templated.constraint].source);
            } else {
                auto predicate = inspect_dependent_expression(
                    *templated.constraint, dependent_formals);
                if (!predicate) return fail<bool>(predicate.error());
                if (!predicate->eligible)
                    return fail<bool>(CompileError::invalid_constant,
                        program_.syntax.expressions[
                            *templated.constraint].source);
                if (!predicate->dependent &&
                    program_.expressions[*templated.constraint]->type != 1)
                    return fail<bool>(CompileError::type_mismatch,
                        program_.syntax.expressions[
                            *templated.constraint].source);
            }
        }
        auto head = template_head_key(templated, formal_types);
        if (!head) return fail<bool>(head.error());
        auto predicate = templated.constraint
            ? expression_key(*templated.constraint, templated.value_formals)
            : Result<std::string>{std::string{"true"}};
        if (!predicate) return fail<bool>(predicate.error());
        std::string family;
        if (const auto* record = std::get_if<a::StructDef>(&templated.declaration)) {
            family = "record";
            append_key(family, record->name);
        } else if (const auto* procedure =
                       std::get_if<a::Procedure>(&templated.declaration)) {
            family = "procedure";
            append_key(family, procedure->name);
        } else {
            family = "function";
            append_key(family,
                std::get<a::ConstevalFunction>(templated.declaration).name);
        }
        for (std::size_t previous = 0; previous < index; ++previous) {
            if (!template_headers_checked_[previous] ||
                template_family_keys_[previous] != family) continue;
            if (template_head_keys_[previous] != *head ||
                template_predicate_keys_[previous] == *predicate) {
                CompileFailure conflict{CompileError::template_signature_mismatch,
                    templated.head_source, {}};
                conflict.related_origins = {
                    program_.syntax.templates[previous].head_source, templated.head_source};
                return conflict;
            }
        }
        template_head_keys_[index] = std::move(*head);
        template_family_keys_[index] = family;
        template_predicate_keys_[index] = std::move(*predicate);
        template_headers_checked_[index] = true;
        return true;
    }

    Result<bool> validate_template_callable_family(std::string_view name,
                                                   bool compile_time) {
        for (std::size_t i = 0; i < program_.syntax.templates.size(); ++i) {
            const auto& candidate = program_.syntax.templates[i];
            const auto* procedure = std::get_if<a::Procedure>(&candidate.declaration);
            const auto* function = std::get_if<a::ConstevalFunction>(&candidate.declaration);
            if (compile_time ? (!function || function->name != name)
                             : (!procedure || procedure->name != name)) continue;
            auto checked = validate_template_header(i);
            if (!checked) return checked;
        }
        return true;
    }

    Result<bool> check_value_arguments(const std::vector<a::TemplateArgument>& arguments) {
        for (const auto& actual : arguments) {
            auto fact = analyze_expr(actual.value);
            if (!fact) return fail<bool>(fact.error());
            if (!fact->source_eligible)
                return fail<bool>(CompileError::invalid_constant, actual.source);
        }
        return true;
    }

    [[nodiscard]] bool contains_unbound_formal(a::ExprId id,
                                               std::uint32_t depth = 0) const {
        if (id.value >= program_.syntax.expressions.size() ||
            id.value >= program_.expressions.size() || depth > 512)
            return false;
        const auto& raw = program_.syntax.expressions[id].node;
        const auto child = [&](a::ExprId next) {
            return contains_unbound_formal(next, depth + 1);
        };
        if (std::holds_alternative<a::Name>(raw)) {
            const auto& fact = program_.expressions[id];
            if (!fact || !fact->binding || *fact->binding >= program_.symbols.size())
                return false;
            const auto& symbol = program_.symbols[*fact->binding];
            return symbol.compile_time_only &&
                   symbol.constant.state == s::ConstState::unknown &&
                   !symbol.evaluated;
        }
        if (const auto* group = std::get_if<a::Grouped>(&raw))
            return child(group->inner);
        if (const auto* unary = std::get_if<a::Unary>(&raw))
            return child(unary->operand);
        if (const auto* binary = std::get_if<a::Binary>(&raw))
            return child(binary->left) || child(binary->right);
        if (const auto* call = std::get_if<a::CallExpr>(&raw))
            return std::ranges::any_of(call->arguments, child) ||
                   std::ranges::any_of(call->template_arguments,
                       [&](const a::TemplateArgument& actual) {
                           return child(actual.value);
                       });
        if (const auto* field = std::get_if<a::FieldAccess>(&raw))
            return child(field->base);
        if (const auto* index = std::get_if<a::IndexAccess>(&raw))
            return child(index->base) || child(index->index);
        if (const auto* record = std::get_if<a::RecordLiteral>(&raw))
            return std::ranges::any_of(record->fields,
                       [&](const a::FieldInitializer& member) {
                           return child(member.value);
                       }) ||
                   std::ranges::any_of(record->template_arguments,
                       [&](const a::TemplateArgument& actual) {
                           return child(actual.value);
                       });
        if (const auto* list = std::get_if<a::ArrayList>(&raw))
            return std::ranges::any_of(list->elements, child);
        if (const auto* repeat = std::get_if<a::ArrayRepeat>(&raw))
            return child(repeat->value) || child(repeat->count);
        if (const auto* braces = std::get_if<a::BraceInitializer>(&raw))
            return std::ranges::any_of(braces->elements, child) ||
                   std::ranges::any_of(braces->fields,
                       [&](const a::FieldInitializer& member) {
                           return child(member.value);
                       });
        return false;
    }

    struct DependentExpressionCheck {
        bool dependent;
        bool eligible;
    };

    Result<DependentExpressionCheck> inspect_dependent_expression(
        a::ExprId id,
        const std::unordered_set<std::string>& dependent_formals,
        std::uint32_t depth = 0) {
        if (id.value >= program_.syntax.expressions.size() ||
            depth > 512)
            return fail<DependentExpressionCheck>(
                CompileError::invalid_semantic_ast);
        const auto raw = program_.syntax.expressions[id];
        if (const auto* name = std::get_if<a::Name>(&raw.node);
            name && dependent_formals.contains(name->value))
            return DependentExpressionCheck{true, true};
        std::vector<a::ExprId> children;
        if (const auto* group = std::get_if<a::Grouped>(&raw.node)) {
            children.push_back(group->inner);
        } else if (const auto* unary =
                       std::get_if<a::Unary>(&raw.node)) {
            children.push_back(unary->operand);
        } else if (const auto* binary =
                       std::get_if<a::Binary>(&raw.node)) {
            children.push_back(binary->left);
            children.push_back(binary->right);
        } else if (const auto* call =
                       std::get_if<a::CallExpr>(&raw.node)) {
            for (const auto& actual : call->template_arguments)
                children.push_back(actual.value);
            for (const auto argument : call->arguments)
                children.push_back(argument);
        } else if (const auto* field =
                       std::get_if<a::FieldAccess>(&raw.node)) {
            children.push_back(field->base);
        } else if (const auto* index =
                       std::get_if<a::IndexAccess>(&raw.node)) {
            children.push_back(index->base);
            children.push_back(index->index);
        } else if (const auto* record =
                       std::get_if<a::RecordLiteral>(&raw.node)) {
            for (const auto& actual : record->template_arguments)
                children.push_back(actual.value);
            for (const auto& member : record->fields)
                children.push_back(member.value);
        } else if (const auto* list =
                       std::get_if<a::ArrayList>(&raw.node)) {
            children.insert(children.end(), list->elements.begin(),
                            list->elements.end());
        } else if (const auto* repeat =
                       std::get_if<a::ArrayRepeat>(&raw.node)) {
            children.push_back(repeat->value);
            children.push_back(repeat->count);
        } else if (const auto* braces =
                       std::get_if<a::BraceInitializer>(&raw.node)) {
            children.insert(children.end(), braces->elements.begin(),
                            braces->elements.end());
            for (const auto& member : braces->fields)
                children.push_back(member.value);
        }
        bool dependent = false;
        bool eligible = true;
        for (const auto child_id : children) {
            auto child = inspect_dependent_expression(
                child_id, dependent_formals, depth + 1);
            if (!child)
                return fail<DependentExpressionCheck>(child.error());
            dependent |= child->dependent;
            eligible &= child->eligible;
        }
        if (dependent)
            return DependentExpressionCheck{true, eligible};
        auto fact = analyze_expr(id);
        if (!fact)
            return fail<DependentExpressionCheck>(fact.error());
        return DependentExpressionCheck{
            false, fact->source_eligible};
    }

    Result<std::vector<s::TypeId>> concrete_formal_types(
        const a::TemplateDecl& declaration,
        const std::vector<m::ConstantValue>& arguments,
        domain::SourceSpan use_source) {
        if (declaration.value_formals.size() != arguments.size())
            return fail<std::vector<s::TypeId>>(
                CompileError::arity_mismatch, use_source);
        std::vector<s::TypeId> types;
        std::vector<TemplateBinding> earlier;
        types.reserve(arguments.size());
        earlier.reserve(arguments.size());
        for (std::size_t index = 0; index < arguments.size(); ++index) {
            const auto& formal = declaration.value_formals[index];
            auto concrete_ref = AstSpecializer::type_ref(
                program_.syntax, formal.type, earlier);
            if (!concrete_ref)
                return fail<std::vector<s::TypeId>>(
                    concrete_ref.error(), formal.source);
            program_.expressions.resize(program_.syntax.expressions.size());
            s::TypeId concrete_type = 0;
            {
                IsolatedGlobalScope scope{scopes_};
                auto element = resolve_type(*concrete_ref);
                if (!element)
                    return fail<std::vector<s::TypeId>>(element.error());
                concrete_type = *element;
                if (formal.extent) {
                    auto extent = AstSpecializer::expression(
                        program_.syntax, *formal.extent, earlier);
                    if (!extent)
                        return fail<std::vector<s::TypeId>>(
                            extent.error(), formal.source);
                    program_.expressions.resize(
                        program_.syntax.expressions.size());
                    auto fact = analyze_expr(*extent);
                    if (!fact)
                        return fail<std::vector<s::TypeId>>(fact.error());
                    if (fact->type != 0)
                        return fail<std::vector<s::TypeId>>(
                            CompileError::type_mismatch,
                            program_.syntax.expressions[*extent].source);
                    if (!fact->source_eligible)
                        return fail<std::vector<s::TypeId>>(
                            CompileError::invalid_constant,
                            program_.syntax.expressions[*extent].source);
                    auto length = PrerequisiteEvaluator::evaluate(
                        program_, *extent, {}, prerequisite_limits_);
                    if (!length)
                        return fail<std::vector<s::TypeId>>(length.error());
                    if (length->type != 0 || length->scalar <= 0)
                        return fail<std::vector<s::TypeId>>(
                            CompileError::invalid_array_length, use_source);
                    concrete_type = array_type(*element,
                        static_cast<std::uint32_t>(length->scalar));
                }
            }
            types.push_back(concrete_type);
            if (arguments[index].type != concrete_type)
                return fail<std::vector<s::TypeId>>(
                    CompileError::type_mismatch, use_source);
            auto binding = template_binding(formal.name,
                arguments[index], use_source);
            if (!binding)
                return fail<std::vector<s::TypeId>>(binding.error());
            earlier.push_back(std::move(*binding));
        }
        return types;
    }

    Result<std::uint32_t> select_candidate(
        const DependentGraph& graph, std::uint32_t use_id,
        const std::vector<m::ConstantValue>& arguments) {
        if (use_id >= graph.uses.size())
            return fail<std::uint32_t>(CompileError::invalid_semantic_ast);
        const auto& use = graph.uses[use_id];
        if (arguments.size() != use.arguments.size())
            return fail<std::uint32_t>(CompileError::arity_mismatch, use.source);
        std::vector<std::vector<s::TypeId>> concrete_signatures(
            graph.candidates.size());
        if (use.candidates.empty())
            return fail<std::uint32_t>(CompileError::type_mismatch,
                                       use.source);
        for (const auto candidate_id : use.candidates) {
            if (candidate_id >= graph.candidates.size() ||
                graph.candidates[candidate_id].declaration >=
                    program_.syntax.templates.size())
                return fail<std::uint32_t>(CompileError::invalid_semantic_ast,
                                           use.source);
            auto types = concrete_formal_types(
                program_.syntax.templates[
                    graph.candidates[candidate_id].declaration],
                arguments, use.source);
            if (!types) return fail<std::uint32_t>(types.error());
            concrete_signatures[candidate_id] = std::move(*types);
        }
        DependentGraph concrete;
        concrete.candidates = graph.candidates;
        concrete.uses.push_back(use);
        for (const auto candidate_id : concrete.uses.front().candidates) {
            if (candidate_id >= concrete.candidates.size())
                return fail<std::uint32_t>(CompileError::invalid_semantic_ast);
            auto& candidate = concrete.candidates[candidate_id];
            if (!candidate.predicate) continue;
            const auto declaration_id = candidate.declaration;
            if (declaration_id >= program_.syntax.templates.size())
                return fail<std::uint32_t>(CompileError::invalid_semantic_ast);
            const auto& formals = program_.syntax.templates[declaration_id].value_formals;
            if (formals.size() != arguments.size())
                return fail<std::uint32_t>(CompileError::arity_mismatch,
                                           concrete.uses.front().source);
            std::vector<TemplateBinding> bindings;
            bindings.reserve(arguments.size());
            for (std::size_t index = 0; index < arguments.size(); ++index) {
                auto binding = template_binding(formals[index].name,
                    arguments[index], use.source);
                if (!binding)
                    return fail<std::uint32_t>(binding.error());
                bindings.push_back(std::move(*binding));
            }
            auto expression = AstSpecializer::expression(program_.syntax,
                *candidate.predicate, bindings);
            if (!expression)
                return fail<std::uint32_t>(expression.error(),
                                           candidate.head);
            program_.expressions.resize(program_.syntax.expressions.size());
            IsolatedGlobalScope scope{scopes_};
            auto fact = analyze_expr(*expression);
            if (!fact) return fail<std::uint32_t>(fact.error());
            if (fact->type != 1)
                return fail<std::uint32_t>(CompileError::type_mismatch,
                    program_.syntax.expressions[*expression].source);
            if (!fact->source_eligible)
                return fail<std::uint32_t>(CompileError::invalid_constant,
                    program_.syntax.expressions[*expression].source);
            candidate.predicate = *expression;
        }
        return CandidateResolver::select(program_, concrete, 0,
                                         arguments, prerequisite_limits_,
                                         &concrete_signatures);
    }

    Result<std::string> template_type_key(s::TypeId id, std::uint32_t depth = 0) const {
        if (id >= program_.types.size() || depth > 128)
            return fail<std::string>(CompileError::invalid_semantic_ast);
        const auto& type = program_.types[id];
        if (type.kind == s::TypeKind::int32) return std::string{"int"};
        if (type.kind == s::TypeKind::boolean) return std::string{"bool"};
        if (type.kind == s::TypeKind::record)
            return std::string{"record:"} + std::to_string(type.name.size()) + ':' + type.name;
        auto element = template_type_key(type.element, depth + 1);
        if (!element) return element;
        return std::string{"array:"} + std::to_string(type.length) + ':' + *element;
    }

    Result<bool> append_template_cells(const s::ConstantValue& value,
                                       std::vector<std::int32_t>& cells,
                                       std::uint32_t depth = 0) const {
        if (value.type >= program_.types.size() || depth > 128)
            return fail<bool>(CompileError::invalid_semantic_ast);
        const auto& type = program_.types[value.type];
        if (type.kind == s::TypeKind::int32 || type.kind == s::TypeKind::boolean) {
            if (cells.size() >= 1'000'000)
                return fail<bool>(CompileError::consteval_aggregate_limit_exhausted);
            cells.push_back(value.scalar);
            return true;
        }
        if (type.kind == s::TypeKind::array) {
            if (value.repeat_count != 0 &&
                (value.repeat_count != type.length || value.elements.size() != 1))
                return fail<bool>(CompileError::invalid_semantic_ast);
            if (value.repeat_count == 0 && value.elements.size() != type.length)
                return fail<bool>(CompileError::invalid_semantic_ast);
            for (std::uint32_t i = 0; i < type.length; ++i) {
                const auto& element = value.elements[value.repeat_count ? 0 : i];
                if (element.type != type.element)
                    return fail<bool>(CompileError::invalid_semantic_ast);
                auto appended = append_template_cells(element, cells, depth + 1);
                if (!appended) return appended;
            }
            return true;
        }
        if (value.fields.size() != type.fields.size())
            return fail<bool>(CompileError::invalid_semantic_ast);
        for (const auto& field : type.fields) {
            const auto found = std::ranges::find_if(value.fields, [&](const auto& entry) {
                return entry.first == field.name;
            });
            if (found == value.fields.end() || found->second.type != field.type)
                return fail<bool>(CompileError::invalid_semantic_ast);
            auto appended = append_template_cells(found->second, cells, depth + 1);
            if (!appended) return appended;
        }
        return true;
    }

    Result<TemplateBinding> template_binding(
        const std::string& name, const m::ConstantValue& value,
        domain::SourceSpan origin) {
        if (value.type == 0)
            return TemplateBinding{name, value.scalar};
        if (value.type == 1)
            return TemplateBinding{name, value.scalar != 0};
        auto identity = template_type_key(value.type);
        if (!identity)
            return fail<TemplateBinding>(identity.error().code, origin);
        TemplateValueKey key{std::move(*identity), {}};
        auto flattened = append_template_cells(semantic_value(value),
                                               key.cells);
        if (!flattened)
            return fail<TemplateBinding>(flattened.error().code, origin);
        if (const auto found = materialized_bindings_.find(key);
            found != materialized_bindings_.end())
            return TemplateBinding{name, found->second};
        if (program_.symbols.size() >=
            std::numeric_limits<s::SymbolId>::max())
            return fail<TemplateBinding>(CompileError::program_too_large,
                                         origin);
        const auto alias = "$template$bound$" +
            std::to_string(program_.symbols.size());
        const auto id = static_cast<s::SymbolId>(program_.symbols.size());
        program_.symbols.emplace_back(alias, value.type,
            s::SymbolKind::constant, unknown(), origin,
            semantic_value(value), false);
        program_.symbols.back().materialized_binding = true;
        scopes_.front().emplace(alias, id);
        materialized_bindings_.emplace(std::move(key), alias);
        return TemplateBinding{name, alias};
    }

    Result<s::TypeId> resolve_template_record(a::TypeRef ref) {
        if (prerequisite_stack_.size() >= max_prerequisite_depth_)
            return fail<s::TypeId>(CompileError::program_too_large, ref.source);
        ActivePrerequisite dependency{prerequisite_stack_, prerequisite_frames_,
                                      ref.name, ref.source};
        auto checked = check_value_arguments(ref.template_arguments);
        if (!checked) return fail<s::TypeId>(checked.error());
        TemplateInstanceKey key{ref.name, {}};
        key.arguments.reserve(ref.template_arguments.size());
        std::vector<m::ConstantValue> actual_values;
        actual_values.reserve(ref.template_arguments.size());
        for (const auto& argument : ref.template_arguments) {
            const auto& fact = *program_.expressions[argument.value];
            auto evaluated = PrerequisiteEvaluator::evaluate(program_, argument.value,
                {}, prerequisite_limits_);
            if (!evaluated) return fail<s::TypeId>(evaluated.error());
            auto identity = template_type_key(fact.type);
            if (!identity) return fail<s::TypeId>(identity.error());
            TemplateValueKey value{std::move(*identity), {}};
            auto flattened = append_template_cells(semantic_value(*evaluated), value.cells);
            if (!flattened) return fail<s::TypeId>(flattened.error());
            key.arguments.push_back(std::move(value));
            actual_values.push_back(std::move(*evaluated));
        }
        std::vector<std::size_t> candidate_indices;
        bool found_name = false;
        for (std::size_t i = 0; i < program_.syntax.templates.size(); ++i) {
            const auto& candidate = program_.syntax.templates[i];
            const auto* definition = std::get_if<a::StructDef>(&candidate.declaration);
            if (!definition || definition->name != ref.name) continue;
            found_name = true;
            auto validated = validate_template_header(i);
            if (!validated) return fail<s::TypeId>(validated.error());
            if (candidate.value_formals.size() == ref.template_arguments.size())
                candidate_indices.push_back(i);
        }
        const bool found_arity = !candidate_indices.empty();
        std::optional<std::size_t> private_use;
        if (dependencies_) {
            const auto use = std::ranges::find_if(dependencies_->uses,
                [&](const DependentGraph::Use& item) {
                    return (item.kind == DependentGraph::UseKind::type ||
                            item.kind == DependentGraph::UseKind::constructor) &&
                           item.name == ref.name && item.source.begin == ref.source.begin &&
                           item.source.end == ref.source.end &&
                           item.arguments.size() == ref.template_arguments.size();
                });
            if (use != dependencies_->uses.end()) {
                private_use = static_cast<std::size_t>(use - dependencies_->uses.begin());
                candidate_indices.clear();
                for (const auto id : use->candidates) candidate_indices.push_back(id);
            }
        }
        std::optional<DependentGraph> synthetic_graph;
        if (!private_use && dependencies_ && !candidate_indices.empty()) {
            synthetic_graph.emplace();
            synthetic_graph->candidates = dependencies_->candidates;
            DependentGraph::Use use{DependentGraph::UseKind::type,
                ref.name, {}, {}, ref.source, std::nullopt};
            for (const auto& argument : ref.template_arguments)
                use.arguments.push_back(argument.value);
            for (const auto index : candidate_indices)
                use.candidates.push_back(static_cast<std::uint32_t>(index));
            synthetic_graph->uses.push_back(std::move(use));
            private_use = 0;
        }
        const auto* selection_graph = synthetic_graph ? &*synthetic_graph : dependencies_;
        std::optional<std::uint32_t> resolved_candidate;
        if (private_use && !candidate_indices.empty()) {
            auto selected = select_candidate(*selection_graph,
                static_cast<std::uint32_t>(*private_use), actual_values);
            if (!selected) return fail<s::TypeId>(selected.error());
            if (*selected >= selection_graph->candidates.size())
                return fail<s::TypeId>(CompileError::invalid_semantic_ast, ref.source);
            resolved_candidate = selection_graph->candidates[*selected].declaration;
        }
        const a::TemplateDecl* selected = nullptr;
        const a::StructDef* record = nullptr;
        for (const auto candidate_index : candidate_indices) {
            if (resolved_candidate && candidate_index != *resolved_candidate) continue;
            const auto& candidate = program_.syntax.templates[candidate_index];
            const auto* definition = std::get_if<a::StructDef>(&candidate.declaration);
            if (!definition || definition->name != ref.name ||
                candidate.value_formals.size() != ref.template_arguments.size())
                return fail<s::TypeId>(CompileError::invalid_semantic_ast, ref.source);
            if (!resolved_candidate) {
                bool matches = true;
                for (std::size_t i = 0; i < candidate.value_formals.size(); ++i) {
                    const auto& formal = candidate.value_formals[i];
                    auto expected = declared_type(formal.type, formal.extent);
                    if (!expected) return fail<s::TypeId>(expected.error());
                    if (*expected !=
                        program_.expressions[
                            ref.template_arguments[i].value]->type)
                        matches = false;
                }
                if (!matches) continue;
            }
            auto header = validate_template_header(candidate_index);
            if (!header) return fail<s::TypeId>(header.error());
            if (candidate.constraint && !resolved_candidate)
                return fail<s::TypeId>(CompileError::unsupported_feature, candidate.source);
            if (selected) return fail<s::TypeId>(CompileError::duplicate_name, candidate.head_source);
            selected = &candidate;
            record = definition;
            key.declaration_index = candidate_index;
        }
        if (!selected || !record)
            return fail<s::TypeId>(!found_name ? CompileError::unknown_type :
                                   !found_arity ? CompileError::arity_mismatch : CompileError::type_mismatch,
                                   ref.source);
        if (const auto found = template_instances_.find(key); found != template_instances_.end())
            return found->second;
        if (template_instances_.size() + procedure_instances_.size() +
            function_instances_.size() >=
            max_template_instances_)
            return fail<s::TypeId>(CompileError::program_too_large, ref.source);
        if (std::ranges::any_of(active_record_instances_,
                [&](const TemplateInstanceKey& active) {
                    return active.declaration_index == key.declaration_index;
                })) {
            return prerequisite_cycle(ref.name, ref.source, true);
        }
        ActiveTemplateInstance active{active_record_instances_, key};
        const auto concrete_name = record->name + "$T$" +
            std::to_string(template_instances_.size());
        std::vector<TemplateBinding> bindings;
        bindings.reserve(actual_values.size());
        for (std::size_t index = 0; index < actual_values.size(); ++index) {
            auto binding = template_binding(
                selected->value_formals[index].name,
                actual_values[index], ref.source);
            if (!binding) return fail<s::TypeId>(binding.error());
            bindings.push_back(std::move(*binding));
        }
        auto specialized = AstSpecializer::record(program_.syntax, *record,
            bindings, concrete_name);
        if (!specialized) return fail<s::TypeId>(specialized.error());
        program_.expressions.resize(program_.syntax.expressions.size());
        s::Type concrete{s::TypeKind::record, concrete_name,
            0, 0, {}, record->source};
        for (const auto& field : specialized->fields) {
            auto field_type = declared_type(field.type, field.extent, true);
            if (!field_type) return fail<s::TypeId>(field_type.error());
            concrete.fields.push_back({field.name, *field_type, field.source});
        }
        if (program_.types.size() >= std::numeric_limits<s::TypeId>::max())
            return fail<s::TypeId>(CompileError::program_too_large, ref.source);
        const auto id = static_cast<s::TypeId>(program_.types.size());
        program_.types.push_back(std::move(concrete));
        record_defined_.resize(program_.types.size(), 1);
        record_global_index_.resize(program_.types.size(), 0);
        template_instances_.emplace(std::move(key), id);
        return id;
    }

    Result<s::ProcedureId> instantiate_procedure_template(
        std::uint32_t candidate_id, const std::vector<m::ConstantValue>& arguments,
        domain::SourceSpan call_source) {
        if (!dependencies_ || candidate_id >= dependencies_->candidates.size())
            return fail<s::ProcedureId>(CompileError::invalid_semantic_ast, call_source);
        const auto declaration_id = dependencies_->candidates[candidate_id].declaration;
        if (declaration_id >= program_.syntax.templates.size())
            return fail<s::ProcedureId>(CompileError::invalid_semantic_ast, call_source);
        const auto& templated = program_.syntax.templates[declaration_id];
        const auto* source = std::get_if<a::Procedure>(&templated.declaration);
        if (!source || templated.value_formals.size() != arguments.size())
            return fail<s::ProcedureId>(CompileError::invalid_semantic_ast, call_source);
        TemplateInstanceKey key{source->name, {}, declaration_id};
        std::vector<TemplateBinding> bindings;
        bindings.reserve(arguments.size());
        for (std::size_t index = 0; index < arguments.size(); ++index) {
            const auto& actual = arguments[index];
            auto identity = template_type_key(actual.type);
            if (!identity) return fail<s::ProcedureId>(identity.error());
            TemplateValueKey value{std::move(*identity), {}};
            auto flattened = append_template_cells(semantic_value(actual), value.cells);
            if (!flattened) return fail<s::ProcedureId>(flattened.error());
            key.arguments.push_back(std::move(value));
            auto binding = template_binding(
                templated.value_formals[index].name, actual, call_source);
            if (!binding) return fail<s::ProcedureId>(binding.error());
            bindings.push_back(std::move(*binding));
        }
        if (std::ranges::any_of(active_procedure_instances_,
                [&](const TemplateInstanceKey& active) {
                    return active.declaration_index == declaration_id;
                }))
            return fail<s::ProcedureId>(CompileError::cyclic_compile_time_dependency,
                                        call_source);
        if (const auto found = procedure_instances_.find(key);
            found != procedure_instances_.end()) return found->second;
        if (template_instances_.size() + procedure_instances_.size() +
            function_instances_.size() >= max_template_instances_)
            return fail<s::ProcedureId>(CompileError::program_too_large, call_source);
        ActiveTemplateInstance active{active_procedure_instances_, key};
        const auto name = "$template$" + source->name + "$" +
            std::to_string(procedure_instances_.size());
        auto specialized = AstSpecializer::procedure(program_.syntax, *source,
            bindings, name);
        if (!specialized) return fail<s::ProcedureId>(specialized.error());
        program_.expressions.resize(program_.syntax.expressions.size());
        program_.places.resize(program_.syntax.places.size());
        program_.statements.resize(program_.syntax.statements.size());
        program_.statement_header_symbols.resize(program_.syntax.statements.size());
        program_.block_symbols.resize(program_.syntax.blocks.size());
        s::Procedure definition{specialized->name, {}, specialized->body,
            specialized->source};
        for (const auto& parameter : specialized->parameters) {
            if (parameter.extent)
                return fail<s::ProcedureId>(CompileError::unsupported_feature,
                                            parameter.source);
            auto type = resolve_type(parameter.type);
            if (!type) return fail<s::ProcedureId>(type.error());
            if (program_.types[*type].kind == s::TypeKind::array)
                return fail<s::ProcedureId>(CompileError::type_mismatch,
                                            parameter.source);
            definition.parameters.push_back(*type);
            definition.parameter_modes.push_back(parameter.mode);
        }
        const auto id = static_cast<s::ProcedureId>(program_.procedures.size());
        if (program_.syntax.procedures.size() != id)
            return fail<s::ProcedureId>(CompileError::invalid_semantic_ast, call_source);
        procedures_.emplace(specialized->name, id);
        program_.syntax.procedures.push_back(std::move(*specialized));
        program_.procedures.push_back(std::move(definition));
        call_edges_.emplace_back();
        output_parameters_.emplace_back();
        procedure_instances_.emplace(key, id);
        IsolatedGlobalScope isolated{scopes_};
        ScopeFrame scope{scopes_};
        IsolatedOutputFormals output_scope{output_formals_};
        ActiveProcedure current{current_procedure_, id};
        std::vector<std::pair<s::SymbolId, domain::SourceSpan>> outputs;
        const auto raw = program_.syntax.procedures[id];
        for (std::size_t parameter = 0; parameter < raw.parameters.size(); ++parameter) {
            auto added = add_symbol(raw.parameters[parameter].name,
                program_.procedures[id].parameters[parameter],
                s::SymbolKind::parameter, unknown(),
                raw.parameters[parameter].source);
            if (!added) return fail<s::ProcedureId>(added.error());
            program_.procedures[id].parameter_symbols.push_back(*added);
            program_.symbols[*added].declared_readonly = raw.parameters[parameter].declared_const;
            if (raw.parameters[parameter].mode == a::ParameterMode::into) {
                output_formals_.insert(*added);
                outputs.emplace_back(*added, raw.parameters[parameter].source);
            }
        }
        auto body = analyze_block(raw.body, false);
        if (!body) return fail<s::ProcedureId>(body.error());
        output_parameters_[id] = std::move(outputs);
        return id;
    }

    Result<std::uint32_t> instantiate_function_template(
        std::uint32_t candidate_id, const std::vector<m::ConstantValue>& arguments,
        domain::SourceSpan call_source) {
        if (!dependencies_ || candidate_id >= dependencies_->candidates.size())
            return fail<std::uint32_t>(CompileError::invalid_semantic_ast, call_source);
        const auto declaration_id = dependencies_->candidates[candidate_id].declaration;
        if (declaration_id >= program_.syntax.templates.size())
            return fail<std::uint32_t>(CompileError::invalid_semantic_ast, call_source);
        const auto candidate = program_.syntax.templates[declaration_id];
        const auto* source = std::get_if<a::ConstevalFunction>(&candidate.declaration);
        if (!source || candidate.value_formals.size() != arguments.size())
            return fail<std::uint32_t>(CompileError::invalid_semantic_ast, call_source);
        TemplateInstanceKey key{source->name, {}, declaration_id};
        std::vector<TemplateBinding> bindings;
        bindings.reserve(arguments.size());
        for (std::size_t index = 0; index < arguments.size(); ++index) {
            const auto& actual = arguments[index];
            auto identity = template_type_key(actual.type);
            if (!identity) return fail<std::uint32_t>(identity.error());
            TemplateValueKey value{std::move(*identity), {}};
            auto flattened = append_template_cells(semantic_value(actual), value.cells);
            if (!flattened) return fail<std::uint32_t>(flattened.error());
            key.arguments.push_back(std::move(value));
            auto binding = template_binding(
                candidate.value_formals[index].name, actual, call_source);
            if (!binding) return fail<std::uint32_t>(binding.error());
            bindings.push_back(std::move(*binding));
        }
        if (std::ranges::any_of(active_function_instances_,
                [&](const TemplateInstanceKey& active) {
                    return active.declaration_index == declaration_id;
                }))
            return fail<std::uint32_t>(CompileError::cyclic_compile_time_dependency,
                                       call_source);
        if (const auto found = function_instances_.find(key);
            found != function_instances_.end()) return found->second;
        if (template_instances_.size() + procedure_instances_.size() +
            function_instances_.size() >= max_template_instances_)
            return fail<std::uint32_t>(CompileError::program_too_large, call_source);
        ActiveTemplateInstance active{active_function_instances_, key};
        const auto name = "$template$" + source->name + "$" +
            std::to_string(function_instances_.size());
        auto specialized = AstSpecializer::function(program_.syntax, *source,
            bindings, name);
        if (!specialized) return fail<std::uint32_t>(specialized.error());
        program_.expressions.resize(program_.syntax.expressions.size());
        program_.places.resize(program_.syntax.places.size());
        program_.statements.resize(program_.syntax.statements.size());
        program_.statement_header_symbols.resize(program_.syntax.statements.size());
        program_.block_symbols.resize(program_.syntax.blocks.size());
        const auto global_index = program_.syntax.globals.size();
        program_.syntax.globals.emplace_back(std::move(*specialized));
        const auto& concrete = std::get<a::ConstevalFunction>(
            program_.syntax.globals.back());
        auto declared = declare_function(concrete, global_index);
        if (!declared) return fail<std::uint32_t>(declared.error());
        const auto id = static_cast<std::uint32_t>(program_.consteval_functions.size() - 1);
        function_edges_.emplace_back();
        function_body_state_.push_back(0);
        function_instances_.emplace(std::move(key), id);
        auto body = ensure_consteval_body(id);
        if (!body) return fail<std::uint32_t>(body.error());
        return id;
    }

    static constexpr std::uint8_t zero_writes = 1;
    static constexpr std::uint8_t one_write = 2;
    static constexpr std::uint8_t repeated_writes = 4;
    struct OutputFlow {
        std::uint8_t normal = 0;
        std::uint8_t returned = 0;
        std::uint8_t broken = 0;
        std::uint8_t continued = 0;
        bool saw_write = false;
        std::optional<domain::SourceSpan> repeated;
        std::optional<domain::SourceSpan> missing_return;
    };

    static void join_output_flow(OutputFlow& into, const OutputFlow& branch) {
        into.normal |= branch.normal;
        into.returned |= branch.returned;
        into.broken |= branch.broken;
        into.continued |= branch.continued;
        into.saw_write |= branch.saw_write;
        if (!into.repeated) into.repeated = branch.repeated;
        if (!into.missing_return) into.missing_return = branch.missing_return;
    }

    [[nodiscard]] std::pair<bool, bool> condition_edges(a::ExprId id) const {
        const auto& fact = *program_.expressions[id];
        if (fact.constant.state == s::ConstState::would_trap) return {false, false};
        if (fact.compile_time_evaluable && is_known(fact.constant))
            return {fact.constant.value != 0, fact.constant.value == 0};
        return {true, true};
    }

    [[nodiscard]] bool procedure_can_return(s::ProcedureId id) {
        if (return_summary_[id] >= 0) return return_summary_[id] == 1;
        return_summary_[id] = 2;
        const auto flow = output_block(program_.syntax.procedures[id].body,
                                      std::numeric_limits<s::SymbolId>::max(), zero_writes);
        const bool normal_exit = (flow.normal | flow.returned) != 0;
        return_summary_[id] = normal_exit ? 1 : 0;
        return normal_exit;
    }

    [[nodiscard]] OutputFlow output_block(a::BlockId id, s::SymbolId symbol,
                                          std::uint8_t incoming) {
        OutputFlow path{.normal = incoming};
        for (const auto statement_id : program_.syntax.blocks[id].statements) {
            if (path.normal == 0) break;
            const auto step = output_statement(statement_id, symbol, path.normal);
            path.normal = step.normal;
            path.returned |= step.returned;
            path.broken |= step.broken;
            path.continued |= step.continued;
            path.saw_write |= step.saw_write;
            if (!path.repeated) path.repeated = step.repeated;
            if (!path.missing_return) path.missing_return = step.missing_return;
        }
        return path;
    }

    [[nodiscard]] OutputFlow output_statement(a::StmtId id, s::SymbolId symbol,
                                              std::uint8_t incoming) {
        const auto& statement = program_.syntax.statements[id];
        if (const auto* assignment = std::get_if<a::Assignment>(&statement.node)) {
            const auto& target = *program_.places[assignment->target];
            if (program_.expressions[assignment->value]->constant.state == s::ConstState::would_trap)
                return {};
            if (target.root != symbol) return OutputFlow{.normal = incoming};
            OutputFlow result;
            result.normal = static_cast<std::uint8_t>(
                ((incoming & zero_writes) ? one_write : 0) |
                ((incoming & (one_write | repeated_writes)) ? repeated_writes : 0));
            result.saw_write = true;
            if (incoming & (one_write | repeated_writes))
                result.repeated = program_.syntax.places[assignment->target].source;
            return result;
        }
        if (const auto* call = std::get_if<a::Call>(&statement.node)) {
            const auto found = procedures_.find(call->name);
            if (found == procedures_.end()) return {};
            const auto& formals = program_.syntax.procedures[found->second].parameters;
            for (std::size_t i = 0; i < call->arguments.size(); ++i)
                if (formals[i].mode == a::ParameterMode::value &&
                    program_.expressions[call->arguments[i]]->constant.state == s::ConstState::would_trap)
                    return {};
            return procedure_can_return(found->second) ? OutputFlow{.normal = incoming} : OutputFlow{};
        }
        if (const auto* branch = std::get_if<a::If>(&statement.node)) {
            const auto [take_then, take_else] = condition_edges(branch->condition);
            OutputFlow result;
            if (take_then) join_output_flow(result, output_block(branch->then_block, symbol, incoming));
            if (take_else) {
                const auto alternative = branch->else_branch
                    ? output_statement(*branch->else_branch, symbol, incoming)
                    : OutputFlow{.normal = incoming};
                join_output_flow(result, alternative);
            }
            return result;
        }
        if (const auto* loop = std::get_if<a::While>(&statement.node)) {
            const auto [take_body, take_exit] = condition_edges(loop->condition);
            std::uint8_t at_head = incoming;
            OutputFlow body;
            if (take_body) {
                for (;;) {
                    body = output_block(loop->body, symbol, at_head);
                    const auto next = static_cast<std::uint8_t>(at_head | body.normal | body.continued);
                    if (next == at_head) break;
                    at_head = next;
                }
            }
            OutputFlow result;
            result.normal = static_cast<std::uint8_t>((take_exit ? at_head : 0) | body.broken);
            result.returned = body.returned;
            result.saw_write = body.saw_write;
            result.repeated = body.repeated;
            result.missing_return = body.missing_return;
            return result;
        }
        if (const auto* loop = std::get_if<a::For>(&statement.node)) {
            const auto [take_body, take_exit] = condition_edges(loop->condition);
            std::uint8_t at_head = incoming;
            OutputFlow body;
            OutputFlow step;
            if (take_body) {
                for (;;) {
                    body = output_block(loop->body, symbol, at_head);
                    const auto reaching_step = static_cast<std::uint8_t>(
                        body.normal | body.continued);
                    step = output_statement(loop->step, symbol, reaching_step);
                    const auto next = static_cast<std::uint8_t>(
                        at_head | step.normal);
                    if (next == at_head) break;
                    at_head = next;
                }
            }
            OutputFlow result;
            result.normal = static_cast<std::uint8_t>(
                (take_exit ? at_head : 0) | body.broken | step.broken);
            result.returned = static_cast<std::uint8_t>(body.returned | step.returned);
            result.saw_write = body.saw_write || step.saw_write;
            result.repeated = body.repeated ? body.repeated : step.repeated;
            result.missing_return = body.missing_return ? body.missing_return : step.missing_return;
            return result;
        }
        if (std::holds_alternative<a::Return>(statement.node)) {
            OutputFlow result;
            result.returned = incoming;
            if (incoming & (zero_writes | repeated_writes)) result.missing_return = statement.source;
            return result;
        }
        if (std::holds_alternative<a::Break>(statement.node))
            return OutputFlow{.broken = incoming};
        if (std::holds_alternative<a::Continue>(statement.node))
            return OutputFlow{.continued = incoming};
        if (const auto* nested = std::get_if<a::BlockStatement>(&statement.node))
            return output_block(nested->block, symbol, incoming);
        if (const auto* intrinsic = std::get_if<a::IntrinsicCall>(&statement.node))
            if (intrinsic->kind == a::IntrinsicKind::trap || intrinsic->kind == a::IntrinsicKind::halt)
                return {};
        return OutputFlow{.normal = incoming};
    }

    Result<bool> check_output_flow(a::BlockId body, s::SymbolId symbol,
                                   domain::SourceSpan formal) {
        const auto flow = output_block(body, symbol, zero_writes);
        if (flow.repeated)
            return fail<bool>(CompileError::output_repeated_write, *flow.repeated);
        if (!flow.saw_write)
            return fail<bool>(CompileError::output_missing_write, formal);
        if ((flow.normal | flow.returned) & (zero_writes | repeated_writes)) {
            const auto end = program_.syntax.blocks[body].source.end;
            const auto origin = flow.missing_return.value_or(domain::SourceSpan{end > 0 ? end - 1 : 0, end});
            return fail<bool>(CompileError::output_missing_write,
                              origin.end > origin.begin ? origin : formal);
        }
        return true;
    }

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
        for (auto& [key, id] : template_instances_) id = remap[id];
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
                                                  bool field_reference = false) {
        if (!ref.template_arguments.empty())
            return resolve_template_record(ref);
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

    Result<bool> declare_function(a::ConstevalFunction raw, std::size_t global_index) {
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
        program_.consteval_functions.push_back(std::move(function));
        return true;
    }

    Result<bool> ensure_consteval_body(std::uint32_t id) {
        if (id >= program_.consteval_functions.size() ||
            id >= function_globals_.size() ||
            id >= function_body_state_.size())
            return fail<bool>(CompileError::invalid_semantic_ast);
        if (function_body_state_[id] == 2) return true;
        if (function_body_state_[id] == 1)
            return fail<bool>(CompileError::recursive_call,
                program_.consteval_functions[id].source);
        function_body_state_[id] = 1;
        IsolatedGlobalScope isolated{scopes_};
        ScopeFrame frame{scopes_};
        ActiveConsteval active{current_consteval_, id};
        const auto& signature = program_.consteval_functions[id];
        if (function_globals_[id] >= program_.syntax.globals.size() ||
            !std::holds_alternative<a::ConstevalFunction>(
                program_.syntax.globals[function_globals_[id]]))
            return fail<bool>(CompileError::invalid_semantic_ast);
        const auto& raw = std::get<a::ConstevalFunction>(
            program_.syntax.globals[function_globals_[id]]);
        for (std::size_t parameter = 0; parameter < raw.parameters.size(); ++parameter) {
            auto added = add_symbol(raw.parameters[parameter].name,
                signature.parameters[parameter], s::SymbolKind::parameter,
                unknown(), raw.parameters[parameter].source);
            if (!added) return fail<bool>(added.error());
            program_.consteval_functions[id].parameter_symbols.push_back(*added);
            program_.symbols[*added].declared_readonly = raw.parameters[parameter].declared_const;
        }
        auto body = analyze_block(signature.body, false);
        if (!body) return fail<bool>(body.error());
        function_body_state_[id] = 2;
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

    Result<bool> declare_constant(a::ConstantDecl decl,
                                  std::optional<std::size_t> global_index = std::nullopt) {
        auto type = declared_type(decl.type, decl.extent);
        if (!type) return fail<bool>(type.error());
        auto value = analyze_initializer(decl.value, *type);
        if (!value) return fail<bool>(value.error());
        if (value->type != *type) return fail<bool>(CompileError::type_mismatch);
        const bool deferred_compile_time_value = scopes_.size() == 1 &&
            value->source_eligible && value->constant.state != s::ConstState::would_trap;
        if ((!value->compile_time_evaluable || !value->evaluated) && !deferred_compile_time_value)
            return fail<bool>(value->constant.state == s::ConstState::would_trap
                ? CompileError::constant_trap : CompileError::invalid_constant);
        if (global_index) {
            if (*global_index >= global_symbol_ids_.size() || !global_symbol_ids_[*global_index])
                return fail<bool>(CompileError::invalid_semantic_ast, decl.source);
            auto& symbol = program_.symbols[*global_symbol_ids_[*global_index]];
            symbol.type = *type;
            symbol.constant = value->constant;
            symbol.evaluated = value->evaluated;
        } else {
            auto symbol = add_symbol(decl.name, *type, s::SymbolKind::constant, value->constant,
                                     decl.source, value->evaluated);
            if (!symbol) return fail<bool>(symbol.error());
        }
        return true;
    }

    Result<bool> ensure_global_constant(std::size_t index,
                                        domain::SourceSpan use_source = {}) {
        if (index >= program_.syntax.globals.size() || index >= constant_states_.size())
            return fail<bool>(CompileError::invalid_semantic_ast);
        if (constant_states_[index] == 2) return true;
        const auto* declaration = std::get_if<a::ConstantDecl>(&program_.syntax.globals[index]);
        if (!declaration) return fail<bool>(CompileError::invalid_semantic_ast);
        if (constant_states_[index] == 1) {
            return prerequisite_cycle(declaration->name, use_source, false);
        }
        if (prerequisite_stack_.size() >= max_prerequisite_depth_)
            return fail<bool>(CompileError::program_too_large, use_source);
        constant_states_[index] = 1;
        ActivePrerequisite active{prerequisite_stack_, prerequisite_frames_, declaration->name,
                                  use_source};
        auto resolved = declare_constant(*declaration, index);
        if (!resolved) return resolved;
        constant_states_[index] = 2;
        return true;
    }

    Result<bool> declare_variable(a::VariableDecl decl, bool global,
                                  std::optional<std::size_t> global_index = std::nullopt) {
        auto type = declared_type(decl.type, decl.extent);
        if (!type) return fail<bool>(type.error());
        if (global && (decl.storage == a::Storage::input || decl.storage == a::Storage::output) &&
            !boundary_type(*type)) return fail<bool>(CompileError::type_mismatch);
        if (decl.initializer) {
            auto initial = analyze_initializer(*decl.initializer, *type);
            if (!initial) return fail<bool>(initial.error());
            if (initial->type != *type) return fail<bool>(CompileError::type_mismatch);
            if (global && (initial->constant.state == s::ConstState::would_trap ||
                           (!initial->compile_time_evaluable && !initial->source_eligible)))
                return fail<bool>(initial->constant.state == s::ConstState::would_trap
                    ? CompileError::constant_trap : CompileError::invalid_constant);
        }
        const auto kind = !global ? s::SymbolKind::local :
            decl.storage == a::Storage::input ? s::SymbolKind::input :
            decl.storage == a::Storage::output ? s::SymbolKind::output : s::SymbolKind::global;
        if (global) {
            if (!global_index || *global_index >= global_symbol_ids_.size() ||
                !global_symbol_ids_[*global_index])
                return fail<bool>(CompileError::invalid_semantic_ast, decl.source);
            program_.symbols[*global_symbol_ids_[*global_index]].type = *type;
        } else {
            auto symbol = add_symbol(decl.name, *type, kind, unknown(), decl.source);
            if (!symbol) return fail<bool>(symbol.error());
        }
        return true;
    }

    [[nodiscard]] bool boundary_type(s::TypeId id) const {
        std::vector<std::uint8_t> seen(program_.types.size());
        std::vector<s::TypeId> pending{id};
        while (!pending.empty()) {
            const auto current = pending.back();
            pending.pop_back();
            if (current >= program_.types.size()) return false;
            if (seen[current]) continue;
            seen[current] = 1;
            const auto& type = program_.types[current];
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

    Result<s::ConstantValue> zero_initializer_value(s::TypeId type,
                                                    std::uint32_t depth = 0) const {
        if (type >= program_.types.size() || depth > 512)
            return fail<s::ConstantValue>(CompileError::invalid_semantic_ast);
        const auto& declared = program_.types[type];
        s::ConstantValue zero{type};
        if (declared.kind == s::TypeKind::record) {
            for (const auto& field : declared.fields) {
                auto child = zero_initializer_value(field.type, depth + 1);
                if (!child) return child;
                zero.fields.emplace_back(field.name, std::move(*child));
            }
        } else if (declared.kind == s::TypeKind::array) {
            auto child = zero_initializer_value(declared.element, depth + 1);
            if (!child) return child;
            zero.elements.push_back(std::move(*child));
            zero.repeat_count = declared.length;
        }
        return zero;
    }

    Result<s::Expression> analyze_initializer(a::ExprId id, s::TypeId expected) {
        if (id.value >= program_.syntax.expressions.size() ||
            expected >= program_.types.size())
            return fail<s::Expression>(CompileError::invalid_semantic_ast);
        const auto raw = program_.syntax.expressions[id];
        const bool primitive = expected == 0 || expected == 1;
        if (std::holds_alternative<a::ZeroInitializer>(raw.node)) {
            auto zero = zero_initializer_value(expected);
            if (!zero) return fail<s::Expression>(zero.error());
            s::Expression value{expected, primitive ? known(0) : unknown(), std::nullopt,
                true, false, raw.source};
            value.source_eligible = true;
            value.evaluated = std::move(*zero);
            return save_expr(id, std::move(value));
        }
        if (program_.types[expected].kind == s::TypeKind::array) {
            const auto element_type = program_.types[expected].element;
            const auto length = program_.types[expected].length;
            if (const auto* list = std::get_if<a::ArrayList>(&raw.node)) {
                if (list->elements.size() != length)
                    return fail<s::Expression>(CompileError::type_mismatch, raw.source);
                s::Expression value{expected, unknown(), std::nullopt,
                    true, false, raw.source};
                value.source_eligible = true;
                s::ConstantValue evaluated{expected};
                for (const auto element : list->elements) {
                    auto child = analyze_initializer(element, element_type);
                    if (!child) return child;
                    value.may_trap |= child->may_trap;
                    value.compile_time_evaluable &= child->compile_time_evaluable;
                    value.source_eligible &= child->source_eligible;
                    if (child->constant.state == s::ConstState::would_trap &&
                        value.constant.state != s::ConstState::would_trap)
                        value.constant = child->constant;
                    if (child->evaluated) evaluated.elements.push_back(*child->evaluated);
                }
                if (value.compile_time_evaluable &&
                    value.constant.state != s::ConstState::would_trap)
                    value.evaluated = std::move(evaluated);
                return save_expr(id, std::move(value));
            }
            if (const auto* repeat = std::get_if<a::ArrayRepeat>(&raw.node)) {
                auto count = require_length(repeat->count);
                if (!count) return fail<s::Expression>(count.error());
                if (*count != length)
                    return fail<s::Expression>(CompileError::type_mismatch, raw.source);
                auto child = analyze_initializer(repeat->value, element_type);
                if (!child) return child;
                s::Expression value{expected, child->constant.state == s::ConstState::would_trap
                    ? child->constant : unknown(), std::nullopt,
                    child->compile_time_evaluable, child->may_trap, raw.source};
                value.source_eligible = child->source_eligible &&
                    program_.expressions[repeat->count]->source_eligible;
                if (child->evaluated && value.compile_time_evaluable &&
                    value.constant.state != s::ConstState::would_trap)
                    value.evaluated = s::ConstantValue{expected, 0, {},
                        {*child->evaluated}, length};
                return save_expr(id, std::move(value));
            }
        }
        if (const auto* braces = std::get_if<a::BraceInitializer>(&raw.node)) {
            const auto& declared = program_.types[expected];
            if (primitive) {
                if (!braces->fields.empty() || braces->elements.size() != 1)
                    return fail<s::Expression>(CompileError::syntax, raw.source);
                const auto child_id = braces->elements.front();
                if (child_id.value >= program_.syntax.expressions.size() ||
                    std::holds_alternative<a::ZeroInitializer>(
                        program_.syntax.expressions[child_id].node) ||
                    std::holds_alternative<a::BraceInitializer>(
                        program_.syntax.expressions[child_id].node))
                    return fail<s::Expression>(CompileError::syntax, raw.source);
                const auto child = analyze_expr(child_id);
                if (!child) return child;
                if (child->type != expected)
                    return fail<s::Expression>(CompileError::type_mismatch, raw.source);
                auto value = *child;
                value.source = raw.source;
                return save_expr(id, std::move(value));
            }
            s::Expression value{expected, unknown(), std::nullopt,
                true, false, raw.source};
            value.source_eligible = true;
            s::ConstantValue evaluated{expected};
            if (declared.kind == s::TypeKind::record) {
                if (!braces->elements.empty() ||
                    braces->fields.size() != declared.fields.size())
                    return fail<s::Expression>(CompileError::invalid_field, raw.source);
                std::unordered_set<std::string> seen;
                for (const auto& field : braces->fields) {
                    if (!seen.insert(field.name).second)
                        return fail<s::Expression>(CompileError::invalid_field, field.source);
                    const auto found = std::ranges::find_if(declared.fields,
                        [&](const s::Field& item) { return item.name == field.name; });
                    if (found == declared.fields.end())
                        return fail<s::Expression>(CompileError::invalid_field, field.source);
                    auto child = analyze_initializer(field.value, found->type);
                    if (!child) return child;
                    value.may_trap |= child->may_trap;
                    value.compile_time_evaluable &= child->compile_time_evaluable;
                    value.source_eligible &= child->source_eligible;
                    if (child->constant.state == s::ConstState::would_trap &&
                        value.constant.state != s::ConstState::would_trap)
                        value.constant = child->constant;
                    if (child->evaluated)
                        evaluated.fields.emplace_back(field.name, *child->evaluated);
                }
            } else {
                return fail<s::Expression>(CompileError::syntax, raw.source);
            }
            if (value.compile_time_evaluable &&
                value.constant.state != s::ConstState::would_trap)
                value.evaluated = std::move(evaluated);
            return save_expr(id, std::move(value));
        }
        auto value = analyze_expr(id);
        if (value && value->type != expected)
            return fail<s::Expression>(CompileError::type_mismatch, raw.source);
        return value;
    }

    Result<s::Expression> analyze_expr(a::ExprId id) {
        if (id.value >= program_.syntax.expressions.size()) return fail<s::Expression>(CompileError::invalid_semantic_ast);
        if (program_.expressions[id]) return *program_.expressions[id];
        const auto raw = program_.syntax.expressions[id];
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
            value.source_eligible = true;
        } else if (const auto* boolean_literal = std::get_if<a::BoolLiteral>(&raw.node)) {
            value.type = 1;
            value.constant = known(boolean_literal->value);
            value.compile_time_evaluable = true;
            value.source_eligible = true;
        } else if (const auto* name = std::get_if<a::Name>(&raw.node)) {
            auto symbol = lookup(name->value);
            if (!symbol) return fail<s::Expression>(symbol.error().code, raw.source);
            if (const auto pending = global_constant_by_symbol_.find(*symbol);
                pending != global_constant_by_symbol_.end()) {
                auto resolved = ensure_global_constant(pending->second, raw.source);
                if (!resolved) return fail<s::Expression>(resolved.error());
            }
            if (output_formals_.contains(*symbol))
                return fail<s::Expression>(CompileError::invalid_output_use, raw.source);
            const auto kind = program_.symbols[*symbol].kind;
            if (current_consteval_ && kind != s::SymbolKind::constant &&
                kind != s::SymbolKind::local && kind != s::SymbolKind::parameter)
                return fail<s::Expression>(CompileError::consteval_effect);
            value.type = program_.symbols[*symbol].type;
            value.binding = *symbol;
            value.constant = program_.symbols[*symbol].constant;
            value.evaluated = program_.symbols[*symbol].evaluated;
            value.compile_time_evaluable = value.evaluated.has_value();
            value.source_eligible = kind == s::SymbolKind::constant ||
                (current_consteval_ && program_.symbols[*symbol].compile_time_only &&
                 (kind == s::SymbolKind::local || kind == s::SymbolKind::parameter));
        } else if (const auto* group = std::get_if<a::Grouped>(&raw.node)) {
            auto child = analyze_expr(group->inner);
            if (!child) return child;
            value.type = child->type;
            value.constant = child->constant;
            value.compile_time_evaluable = child->compile_time_evaluable;
            value.may_trap = child->may_trap;
            value.evaluated = child->evaluated;
            value.source_eligible = child->source_eligible;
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
                    program_.expressions[unary->operand]->source_eligible = true;
                    value.constant = known(std::numeric_limits<std::int32_t>::min());
                    value.compile_time_evaluable = true;
                    value.source_eligible = true;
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
            value.source_eligible = child->source_eligible;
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
            value.source_eligible = left->source_eligible && right->source_eligible;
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
                return fail<s::Expression>(CompileError::invalid_field,
                                           raw.source);
            const auto& fields = program_.types[base->type].fields;
            const auto field = std::ranges::find_if(fields, [&](const s::Field& f) {
                return f.name == field_access->field;
            });
            if (field == fields.end())
                return fail<s::Expression>(CompileError::invalid_field,
                                           raw.source);
            value.type = field->type;
            value.may_trap = base->may_trap;
            value.source_eligible = base->source_eligible;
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
            value.source_eligible = base->source_eligible && index->source_eligible;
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
            auto record_type = resolve_type(a::TypeRef{record->type_name, raw.source,
                                                       record->template_arguments});
            if (!record_type) return fail<s::Expression>(record_type.error());
            value.type = *record_type;
            if (program_.types[value.type].kind != s::TypeKind::record)
                return fail<s::Expression>(CompileError::type_mismatch);
            const auto fields = program_.types[value.type].fields;
            if (record->fields.size() != fields.size()) return fail<s::Expression>(CompileError::invalid_field);
            std::unordered_set<std::string> seen;
            bool all_evaluable = true;
            bool all_eligible = true;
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
                all_eligible &= child->source_eligible;
                if (trap.state != s::ConstState::would_trap &&
                    child->constant.state == s::ConstState::would_trap) trap = child->constant;
                if (child->evaluated) evaluated.fields.emplace_back(initializer.name, *child->evaluated);
            }
            value.compile_time_evaluable = all_evaluable;
            value.source_eligible = all_eligible;
            if (trap.state == s::ConstState::would_trap) value.constant = trap;
            if (all_evaluable && trap.state != s::ConstState::would_trap) value.evaluated = std::move(evaluated);
        } else if (const auto* list = std::get_if<a::ArrayList>(&raw.node)) {
            if (list->elements.empty()) return fail<s::Expression>(CompileError::invalid_semantic_ast);
            auto first = analyze_expr(list->elements[0]);
            if (!first) return first;
            bool all_evaluable = first->compile_time_evaluable;
            bool all_eligible = first->source_eligible;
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
                all_eligible &= child->source_eligible;
                if (trap.state != s::ConstState::would_trap &&
                    child->constant.state == s::ConstState::would_trap) trap = child->constant;
                if (child->evaluated) elements.push_back(*child->evaluated);
                value.may_trap |= child->may_trap;
            }
            value.type = array_type(first->type, static_cast<std::uint32_t>(list->elements.size()));
            value.compile_time_evaluable = all_evaluable;
            value.source_eligible = all_eligible;
            if (trap.state == s::ConstState::would_trap) value.constant = trap;
            if (all_evaluable && trap.state != s::ConstState::would_trap)
                value.evaluated = s::ConstantValue{value.type, 0, {}, std::move(elements), 0};
        } else if (const auto* call = std::get_if<a::CallExpr>(&raw.node)) {
            const auto original = *call;
            if (!original.template_arguments.empty()) {
                const auto call_source = raw.source;
                auto sources = check_value_arguments(original.template_arguments);
                if (!sources) return fail<s::Expression>(sources.error());
                auto headers = validate_template_callable_family(original.name, true);
                if (!headers) return fail<s::Expression>(headers.error());
                const bool dependent = std::ranges::any_of(
                    original.template_arguments,
                    [&](const a::TemplateArgument& actual) {
                        return contains_unbound_formal(actual.value);
                    });
                if (dependent) {
                    const auto candidate = std::ranges::find_if(
                        program_.syntax.templates,
                        [&](const a::TemplateDecl& templated) {
                            const auto* function =
                                std::get_if<a::ConstevalFunction>(
                                    &templated.declaration);
                            return function && function->name == original.name;
                        });
                    if (candidate == program_.syntax.templates.end())
                        return fail<s::Expression>(CompileError::unknown_name,
                                                   call_source);
                    const auto& function =
                        std::get<a::ConstevalFunction>(candidate->declaration);
                    if (original.arguments.size() != function.parameters.size())
                        return fail<s::Expression>(CompileError::arity_mismatch,
                                                   call_source);
                    value.source_eligible = true;
                    for (std::size_t argument_index = 0;
                         argument_index < original.arguments.size();
                         ++argument_index) {
                        const auto argument_id =
                            original.arguments[argument_index];
                        auto argument = analyze_expr(argument_id);
                        if (!argument) return argument;
                        value.source_eligible &= argument->source_eligible;
                        value.may_trap |= argument->may_trap;
                        const auto& parameter =
                            function.parameters[argument_index];
                        auto parameter_type = declared_type(parameter.type,
                                                            parameter.extent);
                        if (parameter_type &&
                            argument->type != *parameter_type)
                            return fail<s::Expression>(CompileError::type_mismatch,
                                program_.syntax.expressions[argument_id].source);
                        if (!parameter_type &&
                            parameter_type.error().code !=
                                CompileError::unknown_name &&
                            parameter_type.error().code !=
                                CompileError::invalid_array_length)
                            return fail<s::Expression>(
                                parameter_type.error());
                    }
                    auto result = declared_type(function.result_type,
                                                function.result_extent);
                    if (!result) return fail<s::Expression>(result.error());
                    value.type = *result;
                    value.may_trap = true;
                    return save_expr(id, value);
                }
                if (!dependencies_)
                    return fail<s::Expression>(CompileError::invalid_semantic_ast,
                                               call_source);
                std::vector<m::ConstantValue> arguments;
                arguments.reserve(original.template_arguments.size());
                for (const auto& actual : original.template_arguments) {
                    auto evaluated = PrerequisiteEvaluator::evaluate(
                        program_, actual.value, {}, prerequisite_limits_);
                    if (!evaluated) return fail<s::Expression>(evaluated.error());
                    arguments.push_back(std::move(*evaluated));
                }
                const auto matching_use = std::ranges::find_if(dependencies_->uses,
                    [&](const DependentGraph::Use& use) {
                        return use.kind == DependentGraph::UseKind::function_call &&
                               use.name == original.name &&
                               use.source.begin == call_source.begin &&
                               use.source.end == call_source.end &&
                               use.arguments.size() == arguments.size();
                    });
                std::optional<DependentGraph> synthetic;
                const DependentGraph* selection_graph = dependencies_;
                std::uint32_t use_id = 0;
                if (matching_use == dependencies_->uses.end()) {
                    synthetic.emplace();
                    synthetic->candidates = dependencies_->candidates;
                    DependentGraph::Use use{DependentGraph::UseKind::function_call,
                        original.name, {}, {}, call_source, id};
                    for (const auto& actual : original.template_arguments)
                        use.arguments.push_back(actual.value);
                    for (std::uint32_t candidate_id = 0;
                         candidate_id < synthetic->candidates.size(); ++candidate_id) {
                        const auto& candidate = synthetic->candidates[candidate_id];
                        if (candidate.kind == DependentGraph::Kind::function &&
                            candidate.name == original.name &&
                            candidate.arity == arguments.size())
                            use.candidates.push_back(candidate_id);
                    }
                    synthetic->uses.push_back(std::move(use));
                    selection_graph = &*synthetic;
                } else {
                    use_id = static_cast<std::uint32_t>(
                        matching_use - dependencies_->uses.begin());
                }
                auto selected = select_candidate(*selection_graph,
                    use_id, arguments);
                if (!selected) return fail<s::Expression>(selected.error());
                auto instance = instantiate_function_template(*selected, arguments,
                    call_source);
                if (!instance) return fail<s::Expression>(instance.error());
                auto* rewritten = std::get_if<a::CallExpr>(
                    &program_.syntax.expressions[id].node);
                if (!rewritten)
                    return fail<s::Expression>(CompileError::invalid_semantic_ast,
                                               call_source);
                rewritten->name = program_.consteval_functions[*instance].name;
                rewritten->template_arguments.clear();
                return analyze_expr(id);
            }
            const auto found = functions_.find(original.name);
            if (found == functions_.end())
                return fail<s::Expression>(procedures_.contains(original.name)
                    ? CompileError::type_mismatch : CompileError::unknown_name);
            const auto function_id = found->second;
            const auto result_type = program_.consteval_functions[function_id].result;
            const auto parameter_types =
                program_.consteval_functions[function_id].parameters;
            if (original.arguments.size() != parameter_types.size())
                return fail<s::Expression>(CompileError::arity_mismatch);
            bool all_eligible = true;
            for (std::size_t i = 0; i < original.arguments.size(); ++i) {
                auto argument = analyze_expr(original.arguments[i]);
                if (!argument) return argument;
                if (argument->type != parameter_types[i])
                    return fail<s::Expression>(CompileError::type_mismatch);
                value.may_trap |= argument->may_trap;
                all_eligible &= argument->source_eligible;
            }
            value.type = result_type;
            value.source_eligible = all_eligible;
            if (prerequisite_stack_.size() >= max_prerequisite_depth_)
                return fail<s::Expression>(CompileError::program_too_large,
                                           raw.source);
            ActivePrerequisite dependency{prerequisite_stack_, prerequisite_frames_, original.name,
                                          raw.source};
            auto body = ensure_consteval_body(function_id);
            if (!body) return fail<s::Expression>(body.error());
            if (current_consteval_)
                function_edges_[*current_consteval_].push_back(function_id);
        } else if (const auto* repeat = std::get_if<a::ArrayRepeat>(&raw.node)) {
            auto child = analyze_expr(repeat->value);
            if (!child) return child;
            auto length = require_length(repeat->count);
            if (!length) return fail<s::Expression>(length.error());
            value.type = array_type(child->type, *length);
            value.compile_time_evaluable = child->compile_time_evaluable;
            value.source_eligible = child->source_eligible &&
                program_.expressions[repeat->count]->source_eligible;
            value.may_trap = child->may_trap;
            if (child->constant.state == s::ConstState::would_trap) value.constant = child->constant;
            if (child->evaluated && value.compile_time_evaluable)
                value.evaluated = s::ConstantValue{value.type, 0, {}, {*child->evaluated}, *length};
        } else if (std::holds_alternative<a::ZeroInitializer>(raw.node) ||
                   std::holds_alternative<a::BraceInitializer>(raw.node)) {
            return fail<s::Expression>(CompileError::syntax, raw.source);
        }
        return save_expr(id, value);
    }

    Result<s::Place> analyze_place(a::PlaceId id) {
        if (id.value >= program_.syntax.places.size()) return fail<s::Place>(CompileError::invalid_semantic_ast);
        if (program_.places[id]) return *program_.places[id];
        const auto raw = program_.syntax.places[id];
        auto root = lookup(raw.root);
        if (!root) return fail<s::Place>(root.error());
        if (output_formals_.contains(*root) && !raw.steps.empty())
            return fail<s::Place>(CompileError::invalid_output_use, raw.source);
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
        const bool writable = kind != s::SymbolKind::constant && kind != s::SymbolKind::input &&
                              !program_.symbols[*root].declared_readonly;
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

    [[nodiscard]] CompileFailure readonly_target_failure(
        s::SymbolId root, domain::SourceSpan origin) const {
        CompileFailure failure{CompileError::readonly_target, origin, {}};
        if (root < program_.symbols.size() &&
            program_.symbols[root].declared_readonly)
            failure.related_origins.push_back(program_.symbols[root].source);
        return failure;
    }

    Result<a::PlaceId> output_actual_place(a::ExprId id) {
        if (id.value >= program_.syntax.expressions.size())
            return fail<a::PlaceId>(CompileError::invalid_semantic_ast);
        const auto origin = program_.syntax.expressions[id].source;
        std::vector<a::PlaceStep> reverse_steps;
        std::string root;
        for (;;) {
            if (id.value >= program_.syntax.expressions.size())
                return fail<a::PlaceId>(CompileError::invalid_semantic_ast);
            const auto& expression = program_.syntax.expressions[id];
            if (const auto* name = std::get_if<a::Name>(&expression.node)) {
                root = name->value;
                break;
            }
            if (const auto* group = std::get_if<a::Grouped>(&expression.node)) {
                id = group->inner;
                continue;
            }
            if (const auto* field = std::get_if<a::FieldAccess>(&expression.node)) {
                reverse_steps.emplace_back(a::FieldStep{field->field, expression.source});
                id = field->base;
                continue;
            }
            if (const auto* index = std::get_if<a::IndexAccess>(&expression.node)) {
                reverse_steps.emplace_back(a::IndexStep{index->index, expression.source});
                id = index->base;
                continue;
            }
            return fail<a::PlaceId>(CompileError::invalid_output_actual, origin);
        }
        std::ranges::reverse(reverse_steps);
        const auto place_id = a::PlaceId{static_cast<std::uint32_t>(program_.syntax.places.size())};
        program_.syntax.places.push_back({std::move(root), std::move(reverse_steps), origin});
        program_.places.emplace_back();
        auto place = analyze_place(place_id);
        if (!place) {
            auto error = place.error();
            if (error.origin.end <= error.origin.begin) error.origin = origin;
            return fail<a::PlaceId>(std::move(error));
        }
        if (output_formals_.contains(place->root))
            return fail<a::PlaceId>(CompileError::invalid_output_use, origin);
        if (!place->writable)
            return fail<a::PlaceId>(readonly_target_failure(place->root, origin));
        return place_id;
    }

    Result<bool> analyze_block(a::BlockId id, bool nested) {
        if (id.value >= program_.syntax.blocks.size()) return fail<bool>(CompileError::invalid_semantic_ast);
        if (nested) scopes_.emplace_back();
        const auto block = program_.syntax.blocks[id];
        for (const auto& decl : block.declarations) {
            Result<bool> status = std::holds_alternative<a::VariableDecl>(decl)
                ? declare_variable(std::get<a::VariableDecl>(decl), false)
                : declare_constant(std::get<a::ConstantDecl>(decl));
            if (!status) return fail<bool>(status.error());
            const auto& name = std::visit([](const auto& declaration)
                -> const std::string& { return declaration.name; }, decl);
            const auto found = scopes_.back().find(name);
            if (found == scopes_.back().end())
                return fail<bool>(CompileError::invalid_semantic_ast, block.source);
            program_.block_symbols[id].push_back(found->second);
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

    Result<bool> header_is_must_read(a::ExprId root, s::SymbolId target) const {
        if (root.value >= program_.syntax.expressions.size())
            return fail<bool>(CompileError::invalid_semantic_ast);
        constexpr std::uint8_t unread = 1;
        constexpr std::uint8_t read = 2;
        struct Paths { std::uint8_t yes = 0; std::uint8_t no = 0; };
        struct Flow {
            Paths from_unread;
            Paths from_read;
            bool reaches_target = false;
        };
        const auto combine = [](Paths left, Paths right) -> Paths {
            return {static_cast<std::uint8_t>(left.yes | right.yes),
                    static_cast<std::uint8_t>(left.no | right.no)};
        };
        const auto apply = [&](const Flow& flow, std::uint8_t incoming) -> Paths {
            Paths result{};
            if (incoming & unread) result = combine(result, flow.from_unread);
            if (incoming & read) result = combine(result, flow.from_read);
            return result;
        };
        std::vector<Flow> flows(program_.syntax.expressions.size());
        std::vector<std::uint8_t> state(program_.syntax.expressions.size());
        using Frame = std::pair<a::ExprId, bool>;
        std::stack<Frame, std::vector<Frame>> pending;
        pending.push({root, false});
        while (!pending.empty()) {
            const auto [id, expanded] = pending.top();
            pending.pop();
            if (id.value >= state.size())
                return fail<bool>(CompileError::invalid_semantic_ast);
            if (expanded) {
                const auto& expression = program_.syntax.expressions[id];
                const auto& node = expression.node;
                auto& flow = flows[id.value];
                if (const auto* literal = std::get_if<a::BoolLiteral>(&node)) {
                    flow.from_unread = literal->value ? Paths{unread, 0} : Paths{0, unread};
                    flow.from_read = literal->value ? Paths{read, 0} : Paths{0, read};
                } else if (const auto* literal = std::get_if<a::IntLiteral>(&node)) {
                    const bool zero = std::ranges::all_of(literal->digits,
                        [](char digit) { return digit == '0'; });
                    flow.from_unread = zero ? Paths{0, unread} : Paths{unread, 0};
                    flow.from_read = zero ? Paths{0, read} : Paths{read, 0};
                } else if (std::holds_alternative<a::Name>(node) &&
                           program_.expressions[id]->binding == target) {
                    flow.from_unread = {read, read};
                    flow.from_read = {read, read};
                    flow.reaches_target = true;
                } else if (const auto* grouped = std::get_if<a::Grouped>(&node)) {
                    flow = flows[grouped->inner.value];
                } else if (const auto* unary = std::get_if<a::Unary>(&node);
                           unary && unary->op == a::UnaryOp::logical_not) {
                    const auto child = flows[unary->operand.value];
                    flow.from_unread = {child.from_unread.no, child.from_unread.yes};
                    flow.from_read = {child.from_read.no, child.from_read.yes};
                    flow.reaches_target = child.reaches_target;
                } else if (const auto* binary = std::get_if<a::Binary>(&node);
                           binary && (binary->op == a::BinaryOp::logical_and ||
                                      binary->op == a::BinaryOp::logical_or)) {
                    const auto left = flows[binary->left.value];
                    const auto right = flows[binary->right.value];
                    const auto compose = [&](Paths first) -> Paths {
                        if (binary->op == a::BinaryOp::logical_and) {
                            const auto second = apply(right, first.yes);
                            return {second.yes,
                                static_cast<std::uint8_t>(first.no | second.no)};
                        }
                        const auto second = apply(right, first.no);
                        return {static_cast<std::uint8_t>(first.yes | second.yes), second.no};
                    };
                    flow.from_unread = compose(left.from_unread);
                    flow.from_read = compose(left.from_read);
                    const auto right_input = binary->op == a::BinaryOp::logical_and
                        ? left.from_unread.yes : left.from_unread.no;
                    flow.reaches_target = left.reaches_target ||
                        ((right_input & unread) && right.reaches_target);
                } else {
                    std::vector<a::ExprId> children;
                    const auto append = [&](a::ExprId child) { children.push_back(child); };
                    if (const auto* unary = std::get_if<a::Unary>(&node)) append(unary->operand);
                    else if (const auto* binary = std::get_if<a::Binary>(&node)) {
                        append(binary->left);
                        append(binary->right);
                    } else if (const auto* call = std::get_if<a::CallExpr>(&node)) {
                        for (const auto argument : call->arguments) append(argument);
                    } else if (const auto* field = std::get_if<a::FieldAccess>(&node))
                        append(field->base);
                    else if (const auto* index = std::get_if<a::IndexAccess>(&node)) {
                        append(index->base);
                        append(index->index);
                    } else if (const auto* record = std::get_if<a::RecordLiteral>(&node)) {
                        for (const auto& member : record->fields) append(member.value);
                    } else if (const auto* list = std::get_if<a::ArrayList>(&node)) {
                        for (const auto element : list->elements) append(element);
                    } else if (const auto* repeat = std::get_if<a::ArrayRepeat>(&node)) {
                        append(repeat->value);
                        append(repeat->count);
                    } else if (const auto* braces = std::get_if<a::BraceInitializer>(&node)) {
                        for (const auto element : braces->elements) append(element);
                        for (const auto& member : braces->fields) append(member.value);
                    }
                    const auto strict = [&](std::uint8_t incoming,
                                            bool* reaches_target) -> Paths {
                        auto remaining = incoming;
                        for (const auto child : children) {
                            if (reaches_target && (remaining & unread) &&
                                flows[child.value].reaches_target)
                                *reaches_target = true;
                            const auto evaluated = apply(flows[child.value], remaining);
                            remaining = static_cast<std::uint8_t>(evaluated.yes | evaluated.no);
                        }
                        return {remaining, remaining};
                    };
                    flow.from_unread = strict(unread, &flow.reaches_target);
                    flow.from_read = strict(read, nullptr);
                }
                if (program_.expressions[id]->constant.state == s::ConstState::would_trap) {
                    flow.from_unread = {};
                    flow.from_read = {};
                }
                state[id.value] = 2;
                continue;
            }
            if (state[id.value] == 2) continue;
            if (state[id.value] == 1)
                return fail<bool>(CompileError::invalid_semantic_ast);
            state[id.value] = 1;
            pending.push({id, true});
            const auto& node = program_.syntax.expressions[id].node;
            const auto push = [&](a::ExprId child) { pending.push({child, false}); };
            if (const auto* grouped = std::get_if<a::Grouped>(&node)) push(grouped->inner);
            else if (const auto* unary = std::get_if<a::Unary>(&node)) push(unary->operand);
            else if (const auto* binary = std::get_if<a::Binary>(&node)) {
                push(binary->right);
                push(binary->left);
            } else if (const auto* call = std::get_if<a::CallExpr>(&node)) {
                for (const auto argument : std::views::reverse(call->arguments)) push(argument);
            } else if (const auto* field = std::get_if<a::FieldAccess>(&node)) push(field->base);
            else if (const auto* index = std::get_if<a::IndexAccess>(&node)) {
                push(index->index);
                push(index->base);
            } else if (const auto* record = std::get_if<a::RecordLiteral>(&node)) {
                for (const auto& member : std::views::reverse(record->fields)) push(member.value);
            } else if (const auto* list = std::get_if<a::ArrayList>(&node)) {
                for (const auto element : std::views::reverse(list->elements)) push(element);
            } else if (const auto* repeat = std::get_if<a::ArrayRepeat>(&node)) {
                push(repeat->count);
                push(repeat->value);
            } else if (const auto* braces = std::get_if<a::BraceInitializer>(&node)) {
                for (const auto& member : std::views::reverse(braces->fields)) push(member.value);
                for (const auto element : std::views::reverse(braces->elements)) push(element);
            }
        }
        const auto exits = flows[root.value].from_unread;
        const bool bypass = ((exits.yes | exits.no) & unread) != 0;
        const bool reaches_read = flows[root.value].reaches_target;
        return !bypass && reaches_read;
    }

    Result<s::Statement> analyze_statement(a::StmtId id) {
        if (id.value >= program_.syntax.statements.size())
            return fail<s::Statement>(CompileError::invalid_semantic_ast);
        if (program_.statements[id]) return *program_.statements[id];
        const auto raw = program_.syntax.statements[id];
        auto value = s::Statement{false, false, false, raw.source};
        if (const auto* assignment = std::get_if<a::Assignment>(&raw.node)) {
            auto place = analyze_place(assignment->target);
            if (!place) return fail<s::Statement>(place.error());
            if (output_formals_.contains(place->root) && assignment->op != a::AssignOp::replace)
                return fail<s::Statement>(CompileError::invalid_output_use,
                                          program_.syntax.places[assignment->target].source);
            if (!place->writable) return fail<s::Statement>(readonly_target_failure(
                place->root, program_.syntax.places[assignment->target].source));
            auto rhs = analyze_expr(assignment->value);
            if (!rhs) return fail<s::Statement>(rhs.error());
            if (rhs->type != place->type ||
                (assignment->op != a::AssignOp::replace && place->type != 0))
                return fail<s::Statement>(CompileError::type_mismatch, raw.source);
            value.may_trap = place->may_trap || rhs->may_trap;
        } else if (const auto* parallel = std::get_if<a::ParallelAssignment>(&raw.node)) {
            if (parallel->targets.size() != parallel->values.size())
                return fail<s::Statement>(CompileError::arity_mismatch);
            for (auto target : parallel->targets) {
                auto place = analyze_place(target);
                if (!place) return fail<s::Statement>(place.error());
                if (output_formals_.contains(place->root))
                    return fail<s::Statement>(CompileError::invalid_output_use,
                                              program_.syntax.places[target].source);
                if (!place->writable) return fail<s::Statement>(readonly_target_failure(
                    place->root, program_.syntax.places[target].source));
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
                if (output_formals_.contains(place->root))
                    return fail<s::Statement>(CompileError::invalid_output_use,
                                              program_.syntax.places[binding.target].source);
                if (!place->writable) return fail<s::Statement>(readonly_target_failure(
                    place->root, program_.syntax.places[binding.target].source));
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
            if (!call->template_arguments.empty()) {
                if (current_consteval_)
                    return fail<s::Statement>(CompileError::consteval_effect, raw.source);
                const auto call_source = raw.source;
                auto sources = check_value_arguments(call->template_arguments);
                if (!sources) return fail<s::Statement>(sources.error());
                auto headers = validate_template_callable_family(call->name, false);
                if (!headers) return fail<s::Statement>(headers.error());
                if (!dependencies_)
                    return fail<s::Statement>(CompileError::invalid_semantic_ast, raw.source);
                const auto use = std::ranges::find_if(dependencies_->uses,
                    [&](const DependentGraph::Use& item) {
                        return item.kind == DependentGraph::UseKind::procedure_call &&
                               item.name == call->name &&
                               item.source.begin == raw.source.begin &&
                               item.source.end == raw.source.end;
                    });
                if (use == dependencies_->uses.end())
                    return fail<s::Statement>(CompileError::invalid_semantic_ast, raw.source);
                std::vector<m::ConstantValue> arguments;
                arguments.reserve(call->template_arguments.size());
                for (const auto& actual : call->template_arguments) {
                    auto evaluated = PrerequisiteEvaluator::evaluate(program_,
                        actual.value, {}, prerequisite_limits_);
                    if (!evaluated) return fail<s::Statement>(evaluated.error());
                    arguments.push_back(std::move(*evaluated));
                }
                auto selected = select_candidate(*dependencies_,
                    static_cast<std::uint32_t>(use - dependencies_->uses.begin()),
                    arguments);
                if (!selected) return fail<s::Statement>(selected.error());
                auto instance = instantiate_procedure_template(*selected, arguments,
                    call_source);
                if (!instance) return fail<s::Statement>(instance.error());
                auto* rewritten = std::get_if<a::Call>(
                    &program_.syntax.statements[id].node);
                if (!rewritten)
                    return fail<s::Statement>(CompileError::invalid_semantic_ast,
                                              call_source);
                rewritten->name = program_.procedures[*instance].name;
                rewritten->template_arguments.clear();
                return analyze_statement(id);
            }
            if (current_consteval_) return fail<s::Statement>(CompileError::consteval_effect);
            const auto found = procedures_.find(call->name);
            if (found == procedures_.end()) return fail<s::Statement>(CompileError::unknown_name);
            const auto& proc = program_.procedures[found->second];
            if (call->arguments.size() != proc.parameters.size()) return fail<s::Statement>(CompileError::arity_mismatch);
            const auto& formals = program_.syntax.procedures[found->second].parameters;
            std::vector<a::PlaceId> output_actuals;
            value.output_actuals.resize(call->arguments.size());
            for (std::size_t i = 0; i < call->arguments.size(); ++i) {
                if (formals[i].mode == a::ParameterMode::into) {
                    auto actual = output_actual_place(call->arguments[i]);
                    if (!actual) return fail<s::Statement>(actual.error());
                    if (program_.places[*actual]->type != proc.parameters[i])
                        return fail<s::Statement>(CompileError::type_mismatch,
                            program_.syntax.expressions[call->arguments[i]].source);
                    output_actuals.push_back(*actual);
                    value.output_actuals[i] = *actual;
                    auto source_expression = analyze_expr(call->arguments[i]);
                    if (!source_expression) return fail<s::Statement>(source_expression.error());
                    value.may_trap |= program_.places[*actual]->may_trap;
                    continue;
                }
                auto argument = analyze_expr(call->arguments[i]);
                if (!argument) return fail<s::Statement>(argument.error());
                if (argument->type != proc.parameters[i]) return fail<s::Statement>(CompileError::type_mismatch);
                value.may_trap |= argument->may_trap;
            }
            for (std::size_t i = 0; i < output_actuals.size(); ++i)
                for (std::size_t j = i + 1; j < output_actuals.size(); ++j)
                    if (overlap(output_actuals[i], output_actuals[j]) == Overlap::yes)
                        return fail<s::Statement>(CompileError::overlapping_target,
                            program_.syntax.places[output_actuals[j]].source);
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
            std::optional<ScopeFrame> header_scope;
            if (branch->header) {
                header_scope.emplace(scopes_);
                auto declared = declare_variable(*branch->header, false);
                if (!declared) return fail<s::Statement>(declared.error());
                auto symbol = lookup(branch->header->name);
                if (!symbol) return fail<s::Statement>(symbol.error());
                program_.statement_header_symbols[id] = *symbol;
                if (branch->header->initializer)
                    value.may_trap |= program_.expressions[*branch->header->initializer]->may_trap;
            }
            auto condition = analyze_expr(branch->condition);
            if (!condition) return fail<s::Statement>(condition.error());
            if (condition->type != 0 && condition->type != 1) return fail<s::Statement>(CompileError::type_mismatch);
            if (branch->header) {
                auto must_read = header_is_must_read(branch->condition,
                    *program_.statement_header_symbols[id]);
                if (!must_read) return fail<s::Statement>(must_read.error());
                if (!*must_read)
                    return fail<s::Statement>(CompileFailure{
                        CompileError::header_target_not_must_read,
                        program_.syntax.expressions[branch->condition].source,
                        {}, {branch->header->source}});
            }
            value.may_trap |= condition->may_trap;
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
        } else if (const auto* loop = std::get_if<a::For>(&raw.node)) {
            ScopeFrame header_scope{scopes_};
            auto declared = declare_variable(loop->header, false);
            if (!declared) return fail<s::Statement>(declared.error());
            auto symbol = lookup(loop->header.name);
            if (!symbol) return fail<s::Statement>(symbol.error());
            program_.statement_header_symbols[id] = *symbol;
            if (loop->header.initializer)
                value.may_trap |= program_.expressions[*loop->header.initializer]->may_trap;
            auto condition = analyze_expr(loop->condition);
            if (!condition) return fail<s::Statement>(condition.error());
            if (condition->type != 0 && condition->type != 1)
                return fail<s::Statement>(CompileError::type_mismatch);
            auto must_read = header_is_must_read(loop->condition, *symbol);
            if (!must_read) return fail<s::Statement>(must_read.error());
            if (!*must_read)
                return fail<s::Statement>(CompileFailure{
                    CompileError::header_target_not_must_read,
                    program_.syntax.expressions[loop->condition].source,
                    {}, {loop->header.source}});
            value.may_trap |= condition->may_trap;
            ++loop_depth_;
            auto body = analyze_block(loop->body, true);
            if (!body) { --loop_depth_; return fail<s::Statement>(body.error()); }
            auto step = analyze_statement(loop->step);
            --loop_depth_;
            if (!step) return fail<s::Statement>(step.error());
            const auto* assignment = std::get_if<a::Assignment>(
                &program_.syntax.statements[loop->step].node);
            if (!assignment || !program_.places[assignment->target] ||
                program_.places[assignment->target]->root != *symbol)
                return fail<s::Statement>(CompileError::for_step_not_writing_target,
                    assignment ? program_.syntax.places[assignment->target].source :
                    program_.syntax.statements[loop->step].source);
            value.may_trap |= step->may_trap;
        } else if (const auto* ret = std::get_if<a::Return>(&raw.node)) {
            if (current_consteval_) {
                if (!ret->value) return fail<s::Statement>(CompileError::type_mismatch, raw.source);
                auto returned = analyze_expr(*ret->value);
                if (!returned) return fail<s::Statement>(returned.error());
                if (returned->type != program_.consteval_functions[*current_consteval_].result)
                    return fail<s::Statement>(CompileError::type_mismatch, raw.source);
                value.may_trap = returned->may_trap;
            } else {
                if (!current_procedure_) return fail<s::Statement>(CompileError::invalid_control, raw.source);
                if (ret->value) return fail<s::Statement>(CompileError::type_mismatch, raw.source);
            }
        } else if (std::holds_alternative<a::Break>(raw.node) ||
                   std::holds_alternative<a::Continue>(raw.node)) {
            if (loop_depth_ == 0) return fail<s::Statement>(CompileError::invalid_control, raw.source);
        } else if (const auto* block = std::get_if<a::BlockStatement>(&raw.node)) {
            auto body = analyze_block(block->block, true);
            if (!body) return fail<s::Statement>(body.error());
        }
        return save_statement(id, value);
    }

};

} // namespace

SemanticAstBuilder::Result SemanticAstBuilder::build(a::Program&& syntax,
                                                     std::uint32_t max_template_instances,
                                                     const DependentGraph* dependencies,
                                                     MidConstevalLimits limits) noexcept {
    try {
        return Analyzer{std::move(syntax), max_template_instances, dependencies, limits}.run();
    } catch (const std::bad_alloc&) {
        return CompileFailure{CompileError::out_of_memory, {}, {}};
    } catch (...) {
        return CompileFailure{CompileError::internal_error, {}, {}};
    }
}

} // namespace facio::compiler::implementations
