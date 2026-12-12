#include "into_expander.hpp"
#include "mid_control_flow.hpp"

#include <algorithm>
#include <deque>
#include <limits>
#include <new>
#include <optional>
#include <ranges>
#include <unordered_map>
#include <utility>

namespace facio::compiler::implementations {
namespace {
namespace h = domain::typed_ir;
namespace m = domain::mid_ir;
namespace sc = domain::scope;

template<class T> using Result = CompileOutcome<T>;

template<class T>
Result<T> fail(CompileError code, domain::SourceSpan origin = {}) {
    return CompileFailure{code, origin, {}};
}
template<class T>
Result<T> fail(CompileFailure error) { return error; }

class Builder {
public:
    explicit Builder(m::Program&& source, std::uint32_t max_expansions)
        : program_(std::move(source)), original_entries_(program_.procedure_entry),
          original_code_end_(static_cast<std::uint32_t>(program_.code.size())),
          original_procedure_count_(program_.typed.procedures.size()),
          original_scope_count_(program_.typed.scopes.size()),
          max_expansions_(max_expansions) {}

    Result<m::Program> run() {
        if (original_entries_.size() != original_procedure_count_)
            return fail<m::Program>(CompileError::invalid_semantic_ast);
        if (program_.code_scopes.size() != program_.code.size())
            return fail<m::Program>(CompileError::invalid_semantic_ast);
        if (program_.typed.scopes.empty() && program_.typed.statement_scopes.empty()) {
            program_.typed.statement_scopes.resize(program_.typed.statements.size());
            program_.typed.statement_header_scopes.resize(program_.typed.statements.size());
            program_.typed.statement_iteration_scopes.resize(program_.typed.statements.size());
            program_.typed.block_scopes.resize(program_.typed.blocks.size());
        }
        if (program_.typed.statement_scopes.size() != program_.typed.statements.size() ||
            program_.typed.statement_header_scopes.size() != program_.typed.statements.size() ||
            program_.typed.statement_iteration_scopes.size() != program_.typed.statements.size() ||
            program_.typed.block_scopes.size() != program_.typed.blocks.size())
            return fail<m::Program>(CompileError::invalid_semantic_ast);
        for (std::uint32_t pc = 0; pc < original_code_end_; ++pc)
            if (!original_output_region(pc) && is_output_call(pc)) pending_.push_back(pc);
        while (!pending_.empty()) {
            const auto pc = pending_.front();
            pending_.pop_front();
            if (++expanded_calls_ > max_expansions_)
                return fail<m::Program>(CompileError::program_too_large, program_.code[pc].origin);
            auto expanded = expand_call(pc);
            if (!expanded) return expanded.error();
        }
        for (auto& procedure : program_.typed.procedures)
            for (auto& mode : procedure.parameter_modes)
                mode = h::ParameterMode::value;
        for (auto& statement : program_.typed.statements)
            if (auto* call = std::get_if<h::Call>(&statement.node))
                call->output_actuals.clear();
        auto blocks = MidControlFlow::derive(program_);
        if (!blocks) return fail<m::Program>(blocks.error());
        program_.blocks = std::move(*blocks);
        return std::move(program_);
    }

private:
    m::Program program_;
    std::vector<std::uint32_t> original_entries_;
    std::uint32_t original_code_end_;
    std::size_t original_procedure_count_;
    std::size_t original_scope_count_;
    std::uint32_t max_expansions_;
    std::deque<std::uint32_t> pending_;
    std::uint32_t generated_symbols_ = 0;
    std::uint32_t expanded_calls_ = 0;

    void append_statement_scope(std::optional<sc::ScopeId> scope) {
        program_.typed.statement_scopes.push_back(scope);
        program_.typed.statement_header_scopes.push_back(std::nullopt);
        program_.typed.statement_iteration_scopes.push_back(std::nullopt);
    }

    Result<std::vector<std::optional<sc::ScopeId>>> clone_scopes(
        h::ProcedureId source, h::ProcedureId owner) {
        std::vector<std::optional<sc::ScopeId>> mapping(original_scope_count_);
        for (sc::ScopeId old = 0; old < original_scope_count_; ++old) {
            const auto& scope = program_.typed.scopes[old];
            if (scope.owner_kind != sc::OwnerKind::procedure || scope.owner != source)
                continue;
            if (!room(program_.typed.scopes.size()))
                return fail<std::vector<std::optional<sc::ScopeId>>>(
                    CompileError::program_too_large);
            mapping[old] = static_cast<sc::ScopeId>(program_.typed.scopes.size());
            auto clone = scope;
            clone.owner = owner;
            clone.generated = true;
            program_.typed.scopes.push_back(std::move(clone));
        }
        for (sc::ScopeId old = 0; old < original_scope_count_; ++old) {
            if (!mapping[old]) continue;
            auto& clone = program_.typed.scopes[*mapping[old]];
            if (clone.parent) {
                if (*clone.parent >= mapping.size() || !mapping[*clone.parent])
                    return fail<std::vector<std::optional<sc::ScopeId>>>(
                        CompileError::invalid_semantic_ast);
                clone.parent = mapping[*clone.parent];
            }
            for (auto& child : clone.children) {
                if (child >= mapping.size() || !mapping[child])
                    return fail<std::vector<std::optional<sc::ScopeId>>>(
                        CompileError::invalid_semantic_ast);
                child = *mapping[child];
            }
        }
        return mapping;
    }

    [[nodiscard]] bool room(std::size_t count) const noexcept {
        return count < std::numeric_limits<std::uint32_t>::max();
    }
    [[nodiscard]] bool output_procedure(std::size_t id) const {
        if (id >= program_.typed.procedures.size()) return false;
        return std::ranges::any_of(program_.typed.procedures[id].parameter_modes,
            [](h::ParameterMode mode) { return mode == h::ParameterMode::into; });
    }
    [[nodiscard]] bool original_output_region(std::uint32_t pc) const {
        const auto after = std::ranges::upper_bound(original_entries_, pc);
        if (after == original_entries_.begin()) return false;
        return output_procedure(static_cast<std::size_t>(after - original_entries_.begin() - 1));
    }
    [[nodiscard]] bool is_output_call(std::uint32_t pc) const {
        if (pc >= program_.code.size() || program_.code[pc].op != m::Op::call ||
            program_.code[pc].operand >= program_.typed.statements.size()) return false;
        const auto* call = std::get_if<h::Call>(&program_.typed.statements[program_.code[pc].operand].node);
        return call && std::ranges::any_of(call->output_actuals,
            [](const std::optional<h::PlaceId>& actual) { return actual.has_value(); });
    }

    Result<h::ExprId> make_temp(h::ExprId source, domain::SourceSpan origin,
                                std::vector<m::Instruction>& code,
                                std::uint32_t argument_index) {
        if (source >= program_.typed.values.size() || !room(program_.typed.symbols.size()) ||
            !room(program_.typed.values.size()) || !room(program_.typed.places.size()) ||
            !room(program_.typed.statements.size()))
            return fail<h::ExprId>(CompileError::program_too_large, origin);
        const auto type = program_.typed.values[source].type;
        const auto symbol = static_cast<h::SymbolId>(program_.typed.symbols.size());
        h::Symbol temporary{"$into$" + std::to_string(generated_symbols_++),
            type, h::SymbolKind::local, false, 0, origin};
        temporary.generated_preparation = true;
        program_.typed.symbols.push_back(std::move(temporary));
        program_.constants.emplace_back();
        const auto place = static_cast<h::PlaceId>(program_.typed.places.size());
        program_.typed.places.push_back({symbol, {}, type, false, origin});
        const auto read = static_cast<h::ExprId>(program_.typed.values.size());
        program_.typed.values.push_back({h::Read{symbol}, type, h::ConstState::unknown,
            0, {}, false, false, origin});
        program_.value_flows.emplace_back();
        h::EvaluationPlan plan;
        plan.phases = {
            h::AssignmentPhase::locate_targets,
            h::AssignmentPhase::check_target_disjointness,
            h::AssignmentPhase::capture_old_value,
            h::AssignmentPhase::evaluate_right_values,
            h::AssignmentPhase::prepare_assigned_values,
            h::AssignmentPhase::commit_targets,
        };
        plan.locate_targets_first.push_back(place);
        plan.evaluate_values_second.push_back(source);
        plan.freeze_target_paths = true;
        const auto statement = static_cast<h::StmtId>(program_.typed.statements.size());
        program_.typed.statements.push_back({h::Assign{place, h::AssignOp::replace, source},
            h::CommitPolicy::validate_then_commit, std::move(plan), false,
            program_.typed.values[source].may_trap, false, origin});
        program_.typed.statements.back().preparation_argument_index = argument_index;
        append_statement_scope(std::nullopt);
        code.push_back({m::Op::execute_assignment, statement, 0, origin});
        return read;
    }

    Result<bool> emit_check(h::PlaceId place, domain::SourceSpan origin,
                            std::vector<m::Instruction>& code,
                            m::PlaceCheckRole role,
                            std::uint32_t argument_index) {
        if (!room(program_.place_checks.size()))
            return fail<bool>(CompileError::program_too_large, origin);
        const auto id = static_cast<std::uint32_t>(program_.place_checks.size());
        program_.place_checks.push_back({{place}, {origin}, role, argument_index});
        code.push_back({m::Op::check_places, id, 0, origin});
        return true;
    }

    Result<h::PlaceId> bind_place(h::PlaceId source,
                                 std::vector<m::Instruction>& code,
                                 std::uint32_t argument_index,
                                 bool check_final = true,
                                 m::PlaceCheckRole role = m::PlaceCheckRole::output_target) {
        if (source >= program_.typed.places.size())
            return fail<h::PlaceId>(CompileError::invalid_semantic_ast);
        const auto original = program_.typed.places[source];
        if (original.root >= program_.typed.symbols.size())
            return fail<h::PlaceId>(CompileError::invalid_semantic_ast, original.source);
        h::Place bound{original.root, {}, program_.typed.symbols[original.root].type,
                       false, original.source};
        for (const auto& step : original.steps) {
            const auto current = bound.type;
            if (current >= program_.typed.types.size())
                return fail<h::PlaceId>(CompileError::invalid_semantic_ast, original.source);
            const auto& type = program_.typed.types[current];
            if (const auto* field = std::get_if<h::FieldStep>(&step)) {
                if (type.kind != h::TypeKind::record)
                    return fail<h::PlaceId>(CompileError::invalid_semantic_ast, field->source);
                const auto found = std::ranges::find_if(type.fields, [&](const h::Field& item) {
                    return item.name == field->name;
                });
                if (found == type.fields.end())
                    return fail<h::PlaceId>(CompileError::invalid_semantic_ast, field->source);
                bound.steps.push_back(*field);
                bound.type = found->type;
                continue;
            }
            const auto& index = std::get<h::IndexStep>(step);
            if (type.kind != h::TypeKind::array || index.index >= program_.typed.values.size() ||
                program_.typed.values[index.index].type != 0)
                return fail<h::PlaceId>(CompileError::invalid_semantic_ast, index.source);
            h::ExprId selector = index.index;
            const auto& index_value = program_.typed.values[index.index];
            if (index_value.constant_state != h::ConstState::known ||
                index_value.may_trap) {
                auto frozen = make_temp(index.index, index.source, code,
                                        argument_index);
                if (!frozen) return fail<h::PlaceId>(frozen.error());
                selector = *frozen;
            }
            bound.steps.emplace_back(h::IndexStep{selector, index.source});
            bound.type = type.element;
            bound.may_trap = true;
            if (!room(program_.typed.places.size()))
                return fail<h::PlaceId>(CompileError::program_too_large, index.source);
            const auto prefix = static_cast<h::PlaceId>(program_.typed.places.size());
            program_.typed.places.push_back(bound);
            auto checked = emit_check(prefix, index.source, code, role,
                                      argument_index);
            if (!checked) return fail<h::PlaceId>(checked.error());
        }
        if (!room(program_.typed.places.size()))
            return fail<h::PlaceId>(CompileError::program_too_large, original.source);
        const auto final_place = static_cast<h::PlaceId>(program_.typed.places.size());
        program_.typed.places.push_back(std::move(bound));
        if (check_final) {
            auto checked = emit_check(final_place, original.source, code, role,
                                      argument_index);
            if (!checked) return fail<h::PlaceId>(checked.error());
        }
        return final_place;
    }

    Result<h::ExprId> freeze_projected_source(
        h::SymbolId root, std::vector<h::PlaceStep> path, h::TypeId type,
        domain::SourceSpan origin, std::vector<m::Instruction>& code,
        std::uint32_t argument_index) {
        if (root >= program_.typed.symbols.size())
            return fail<h::ExprId>(CompileError::invalid_semantic_ast, origin);
        if (!room(program_.typed.places.size()) ||
            !room(program_.typed.values.size()))
            return fail<h::ExprId>(CompileError::program_too_large, origin);
        const auto source = static_cast<h::PlaceId>(program_.typed.places.size());
        program_.typed.places.push_back({root, std::move(path), type, true, origin});
        auto bound = bind_place(source, code, argument_index, false,
                                m::PlaceCheckRole::read_source);
        if (!bound) return fail<h::ExprId>(bound.error());
        const auto frozen = program_.typed.places[*bound];
        if (frozen.type != type || !room(program_.typed.values.size()))
            return fail<h::ExprId>(CompileError::invalid_semantic_ast, origin);
        const auto value = static_cast<h::ExprId>(program_.typed.values.size());
        program_.typed.values.push_back({
            h::ProjectedRead{frozen.root, frozen.steps}, type,
            h::ConstState::unknown, 0, {}, false, true, origin});
        program_.value_flows.emplace_back();
        return value;
    }

    Result<bool> expand_call(std::uint32_t pc) {
        if (!is_output_call(pc)) return true;
        const auto source_instruction = program_.code[pc];
        const auto source_scope = program_.code_scopes[pc];
        const auto source_statement = program_.typed.statements[source_instruction.operand];
        const auto call = std::get<h::Call>(source_statement.node);
        if (call.procedure >= original_procedure_count_ ||
            call.arguments.size() != call.output_actuals.size())
            return fail<bool>(CompileError::invalid_semantic_ast, source_instruction.origin);
        const auto source_procedure = program_.typed.procedures[call.procedure];
        if (source_procedure.parameters.size() != call.arguments.size() ||
            source_procedure.parameter_modes.size() != call.arguments.size())
            return fail<bool>(CompileError::invalid_semantic_ast, source_instruction.origin);
        std::vector<m::Instruction> preparation;
        std::vector<h::ExprId> snapshots;
        std::vector<std::uint32_t> original_argument_indices;
        std::vector<h::SymbolId> value_parameters;
        std::vector<h::PlaceId> output_places;
        std::vector<domain::SourceSpan> output_origins;
        std::unordered_map<h::SymbolId, h::PlaceId> outputs;
        const auto first_generated_symbol = program_.typed.symbols.size();
        const auto first_generated_statement = program_.typed.statements.size();
        for (std::size_t i = 0; i < call.arguments.size(); ++i) {
            if (source_procedure.parameter_modes[i] == h::ParameterMode::value) {
                if (call.output_actuals[i] || call.arguments[i] >= program_.typed.values.size())
                    return fail<bool>(CompileError::invalid_semantic_ast, source_instruction.origin);
                const auto& actual_value = program_.typed.values[call.arguments[i]];
                const auto formal = source_procedure.parameters[i];
                std::optional<h::SymbolId> root;
                std::vector<h::PlaceStep> path;
                auto cursor = call.arguments[i];
                for (std::size_t depth = 0; depth < program_.typed.values.size(); ++depth) {
                    if (cursor >= program_.typed.values.size()) break;
                    const auto& current = program_.typed.values[cursor];
                    if (const auto* read = std::get_if<h::Read>(&current.node)) {
                        root = read->symbol;
                        std::ranges::reverse(path);
                        break;
                    }
                    if (const auto* projected = std::get_if<h::ProjectedRead>(&current.node)) {
                        root = projected->root;
                        std::ranges::reverse(path);
                        path.insert(path.begin(), projected->steps.begin(), projected->steps.end());
                        break;
                    }
                    if (const auto* field = std::get_if<h::ExtractField>(&current.node)) {
                        path.emplace_back(h::FieldStep{field->name, current.source});
                        cursor = field->base;
                        continue;
                    }
                    if (const auto* element = std::get_if<h::CheckedIndex>(&current.node)) {
                        path.emplace_back(h::IndexStep{element->index, current.source});
                        cursor = element->base;
                        continue;
                    }
                    if (const auto* group = std::get_if<h::Group>(&current.node)) {
                        cursor = group->inner;
                        continue;
                    }
                    break;
                }
                const auto safe_path = root && !actual_value.may_trap &&
                    std::ranges::all_of(path, [&](const h::PlaceStep& step) {
                        if (std::holds_alternative<h::FieldStep>(step)) return true;
                        const auto index = std::get<h::IndexStep>(step).index;
                        return index < program_.typed.values.size() &&
                            program_.typed.values[index].constant_state == h::ConstState::known &&
                            !program_.typed.values[index].may_trap;
                    });
                if (safe_path && formal < program_.typed.symbols.size() &&
                    program_.typed.symbols[formal].effective_readonly &&
                    *root < program_.typed.symbols.size() &&
                    !program_.typed.symbols[*root].generated_preparation &&
                    (program_.typed.symbols[*root].kind == h::SymbolKind::local ||
                     program_.typed.symbols[*root].kind == h::SymbolKind::global ||
                     program_.typed.symbols[*root].kind == h::SymbolKind::output ||
                     program_.typed.symbols[*root].kind == h::SymbolKind::input ||
                     (program_.typed.symbols[*root].kind == h::SymbolKind::parameter &&
                      program_.typed.symbols[*root].effective_readonly))) {
                    snapshots.push_back(call.arguments[i]);
                    original_argument_indices.push_back(static_cast<std::uint32_t>(i));
                    value_parameters.push_back(formal);
                    continue;
                }
                if (root && !path.empty() &&
                    formal < program_.typed.symbols.size() &&
                    program_.typed.symbols[formal].effective_readonly &&
                    *root < program_.typed.symbols.size() &&
                    !program_.typed.symbols[*root].generated_preparation &&
                    (program_.typed.symbols[*root].kind == h::SymbolKind::local ||
                     program_.typed.symbols[*root].kind == h::SymbolKind::global ||
                     program_.typed.symbols[*root].kind == h::SymbolKind::output ||
                     program_.typed.symbols[*root].kind == h::SymbolKind::input ||
                     (program_.typed.symbols[*root].kind == h::SymbolKind::parameter &&
                      program_.typed.symbols[*root].effective_readonly))) {
                    auto frozen = freeze_projected_source(*root, std::move(path),
                        actual_value.type, actual_value.source, preparation,
                        static_cast<std::uint32_t>(i));
                    if (!frozen) return fail<bool>(frozen.error());
                    snapshots.push_back(*frozen);
                    original_argument_indices.push_back(static_cast<std::uint32_t>(i));
                    value_parameters.push_back(formal);
                    continue;
                }
                auto frozen = make_temp(call.arguments[i],
                    program_.typed.values[call.arguments[i]].source, preparation,
                    static_cast<std::uint32_t>(i));
                if (!frozen) return fail<bool>(frozen.error());
                snapshots.push_back(*frozen);
                original_argument_indices.push_back(static_cast<std::uint32_t>(i));
                value_parameters.push_back(formal);
                continue;
            }
            if (!call.output_actuals[i])
                return fail<bool>(CompileError::invalid_semantic_ast, source_instruction.origin);
            const auto actual = *call.output_actuals[i];
            auto bound = bind_place(actual, preparation,
                                    static_cast<std::uint32_t>(i));
            if (!bound) return fail<bool>(bound.error());
            outputs.emplace(source_procedure.parameters[i], *bound);
            output_places.push_back(*bound);
            output_origins.push_back(program_.typed.places[actual].source);
        }
        if (output_places.empty() || !room(program_.place_checks.size()) ||
            !room(program_.typed.procedures.size() + 1) || !room(program_.typed.statements.size() + 1) ||
            !room(program_.typed.blocks.size()))
            return fail<bool>(CompileError::program_too_large, source_instruction.origin);
        const auto group = static_cast<std::uint32_t>(program_.place_checks.size());
        program_.place_checks.push_back({output_places, output_origins});
        preparation.push_back({m::Op::check_places, group, 0, source_instruction.origin});
        const auto trampoline = static_cast<h::ProcedureId>(program_.typed.procedures.size());
        const auto specialized = static_cast<h::ProcedureId>(trampoline + 1);
        const auto empty_body = static_cast<h::BlockId>(program_.typed.blocks.size());
        program_.typed.blocks.push_back({{}, {}, source_instruction.origin});
        std::optional<sc::ScopeId> trampoline_scope;
        if (!program_.typed.scopes.empty()) {
            if (!room(program_.typed.scopes.size()))
                return fail<bool>(CompileError::program_too_large, source_instruction.origin);
            trampoline_scope = static_cast<sc::ScopeId>(program_.typed.scopes.size());
            program_.typed.scopes.push_back({sc::ScopeKind::procedure,
                sc::OwnerKind::procedure, trampoline, std::nullopt, {}, empty_body,
                std::nullopt, {}, {}, source_instruction.origin, true});
            for (std::size_t id = first_generated_symbol;
                 id < program_.typed.symbols.size(); ++id)
                program_.typed.scopes[*trampoline_scope].bindings.push_back(
                    static_cast<h::SymbolId>(id));
        }
        program_.typed.block_scopes.push_back(trampoline_scope);
        for (std::size_t id = first_generated_statement;
             id < program_.typed.statements.size(); ++id)
            program_.typed.statement_scopes[id] = trampoline_scope;
        program_.typed.procedures.push_back({"$into$trampoline", {}, empty_body,
                                              source_instruction.origin});
        program_.procedure_entry.push_back(static_cast<std::uint32_t>(program_.code.size()));
        for (const auto& instruction : preparation) {
            program_.code.push_back(instruction);
            program_.code_scopes.push_back(trampoline_scope);
        }
        const auto nested_call = static_cast<h::StmtId>(program_.typed.statements.size());
        h::Statement call_to_specialized = source_statement;
        call_to_specialized.node = h::Call{specialized, std::move(snapshots), {},
            {}, std::move(original_argument_indices)};
        call_to_specialized.commit = h::CommitPolicy::none;
        call_to_specialized.evaluation = {};
        program_.typed.statements.push_back(std::move(call_to_specialized));
        append_statement_scope(trampoline_scope);
        program_.code.push_back({m::Op::call, nested_call, 0, source_instruction.origin});
        program_.code_scopes.push_back(trampoline_scope);
        program_.code.push_back({m::Op::return_void, 0, 0, source_instruction.origin});
        program_.code_scopes.push_back(trampoline_scope);
        h::Procedure clone = source_procedure;
        clone.name += "$into$" + std::to_string(expanded_calls_);
        clone.parameters = std::move(value_parameters);
        clone.parameter_modes.assign(clone.parameters.size(), h::ParameterMode::value);
        program_.typed.procedures.push_back(std::move(clone));
        auto cloned_scopes = clone_scopes(call.procedure, specialized);
        if (!cloned_scopes) return fail<bool>(cloned_scopes.error());
        const auto clone_entry = static_cast<std::uint32_t>(program_.code.size());
        program_.procedure_entry.push_back(clone_entry);
        const auto begin = original_entries_[call.procedure];
        const auto end = call.procedure + 1 < original_entries_.size()
            ? original_entries_[call.procedure + 1] : original_code_end_;
        if (begin >= end || end > original_code_end_)
            return fail<bool>(CompileError::invalid_semantic_ast, source_instruction.origin);
        for (std::uint32_t original_pc = begin; original_pc < end; ++original_pc) {
            auto instruction = program_.code[original_pc];
            std::optional<sc::ScopeId> mapped_scope;
            if (const auto original_scope = program_.code_scopes[original_pc]) {
                if (*original_scope >= cloned_scopes->size() ||
                    !(*cloned_scopes)[*original_scope])
                    return fail<bool>(CompileError::invalid_semantic_ast,
                                      instruction.origin);
                mapped_scope = *(*cloned_scopes)[*original_scope];
            }
            if (instruction.op == m::Op::jump || instruction.op == m::Op::branch_false) {
                if (instruction.target < begin || instruction.target >= end)
                    return fail<bool>(CompileError::invalid_semantic_ast, instruction.origin);
                instruction.target = clone_entry + (instruction.target - begin);
            }
            if (instruction.op == m::Op::execute_assignment) {
                if (instruction.operand >= program_.typed.statements.size())
                    return fail<bool>(CompileError::invalid_semantic_ast, instruction.origin);
                auto assignment = program_.typed.statements[instruction.operand];
                if (auto* write = std::get_if<h::Assign>(&assignment.node)) {
                    if (write->target >= program_.typed.places.size())
                        return fail<bool>(CompileError::invalid_semantic_ast, instruction.origin);
                    const auto root = program_.typed.places[write->target].root;
                    if (const auto bound = outputs.find(root); bound != outputs.end()) {
                        write->target = bound->second;
                        assignment.evaluation.locate_targets_first = {bound->second};
                        const auto new_statement = static_cast<h::StmtId>(program_.typed.statements.size());
                        program_.typed.statements.push_back(std::move(assignment));
                        append_statement_scope(mapped_scope);
                        instruction.operand = new_statement;
                    }
                }
            }
            const auto next_pc = static_cast<std::uint32_t>(program_.code.size());
            program_.code.push_back(instruction);
            program_.code_scopes.push_back(mapped_scope);
            if (is_output_call(next_pc)) pending_.push_back(next_pc);
        }
        h::Statement redirect = source_statement;
        redirect.node = h::Call{trampoline, {}, {}};
        redirect.commit = h::CommitPolicy::none;
        redirect.evaluation = {};
        const auto redirected = static_cast<h::StmtId>(program_.typed.statements.size());
        program_.typed.statements.push_back(std::move(redirect));
        append_statement_scope(source_scope);
        program_.code[pc].operand = redirected;
        if (source_scope && trampoline_scope) {
            const auto original_root = program_.typed.block_scopes[source_procedure.body];
            if (!original_root || *original_root >= cloned_scopes->size() ||
                !(*cloned_scopes)[*original_root])
                return fail<bool>(CompileError::invalid_semantic_ast,
                                  source_instruction.origin);
            auto& bindings = program_.typed.scopes[*(*cloned_scopes)[*original_root]]
                                 .generated_bindings;
            for (const auto& [formal, place] : outputs)
                bindings.push_back({formal, place, *source_scope,
                    *trampoline_scope, redirected, nested_call,
                    source_instruction.origin});
            std::ranges::sort(bindings, {}, &sc::GeneratedBinding::formal);
        }
        return true;
    }
};
} // namespace

IntoExpander::Result IntoExpander::expand(domain::mid_ir::Program&& source,
                                          std::uint32_t max_expansions) noexcept {
    try {
        return Builder{std::move(source), max_expansions}.run();
    } catch (const std::bad_alloc&) {
        return CompileFailure{CompileError::out_of_memory, {}, {}};
    } catch (...) {
        return CompileFailure{CompileError::internal_error, {}, {}};
    }
}

} // namespace facio::compiler::implementations
