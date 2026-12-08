#include "into_expander.hpp"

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
          max_expansions_(max_expansions) {}

    Result<m::Program> run() {
        if (original_entries_.size() != original_procedure_count_)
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
        return std::move(program_);
    }

private:
    m::Program program_;
    std::vector<std::uint32_t> original_entries_;
    std::uint32_t original_code_end_;
    std::size_t original_procedure_count_;
    std::uint32_t max_expansions_;
    std::deque<std::uint32_t> pending_;
    std::uint32_t generated_symbols_ = 0;
    std::uint32_t expanded_calls_ = 0;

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
                                std::vector<m::Instruction>& code) {
        if (source >= program_.typed.values.size() || !room(program_.typed.symbols.size()) ||
            !room(program_.typed.values.size()) || !room(program_.typed.places.size()) ||
            !room(program_.typed.statements.size()))
            return fail<h::ExprId>(CompileError::program_too_large, origin);
        const auto type = program_.typed.values[source].type;
        const auto symbol = static_cast<h::SymbolId>(program_.typed.symbols.size());
        program_.typed.symbols.push_back({"$into$" + std::to_string(generated_symbols_++),
            type, h::SymbolKind::local, false, 0, origin});
        const auto place = static_cast<h::PlaceId>(program_.typed.places.size());
        program_.typed.places.push_back({symbol, {}, type, false, origin});
        const auto read = static_cast<h::ExprId>(program_.typed.values.size());
        program_.typed.values.push_back({h::Read{symbol}, type, h::ConstState::unknown,
            0, {}, false, false, origin});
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
        code.push_back({m::Op::execute_assignment, statement, 0, origin});
        return read;
    }

    Result<bool> emit_check(h::PlaceId place, domain::SourceSpan origin,
                            std::vector<m::Instruction>& code) {
        if (!room(program_.place_checks.size()))
            return fail<bool>(CompileError::program_too_large, origin);
        const auto id = static_cast<std::uint32_t>(program_.place_checks.size());
        program_.place_checks.push_back({{place}, {origin}});
        code.push_back({m::Op::check_places, id, 0, origin});
        return true;
    }

    Result<h::PlaceId> bind_place(h::PlaceId source, std::vector<m::Instruction>& code) {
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
            auto frozen = make_temp(index.index, index.source, code);
            if (!frozen) return fail<h::PlaceId>(frozen.error());
            bound.steps.emplace_back(h::IndexStep{*frozen, index.source});
            bound.type = type.element;
            bound.may_trap = true;
            if (!room(program_.typed.places.size()))
                return fail<h::PlaceId>(CompileError::program_too_large, index.source);
            const auto prefix = static_cast<h::PlaceId>(program_.typed.places.size());
            program_.typed.places.push_back(bound);
            auto checked = emit_check(prefix, index.source, code);
            if (!checked) return fail<h::PlaceId>(checked.error());
        }
        if (!room(program_.typed.places.size()))
            return fail<h::PlaceId>(CompileError::program_too_large, original.source);
        const auto final_place = static_cast<h::PlaceId>(program_.typed.places.size());
        program_.typed.places.push_back(std::move(bound));
        auto checked = emit_check(final_place, original.source, code);
        if (!checked) return fail<h::PlaceId>(checked.error());
        return final_place;
    }

    Result<bool> expand_call(std::uint32_t pc) {
        if (!is_output_call(pc)) return true;
        const auto source_instruction = program_.code[pc];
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
        std::vector<h::SymbolId> value_parameters;
        std::vector<h::PlaceId> output_places;
        std::vector<domain::SourceSpan> output_origins;
        std::unordered_map<h::SymbolId, h::PlaceId> outputs;
        for (std::size_t i = 0; i < call.arguments.size(); ++i) {
            if (source_procedure.parameter_modes[i] == h::ParameterMode::value) {
                if (call.output_actuals[i] || call.arguments[i] >= program_.typed.values.size())
                    return fail<bool>(CompileError::invalid_semantic_ast, source_instruction.origin);
                auto frozen = make_temp(call.arguments[i],
                    program_.typed.values[call.arguments[i]].source, preparation);
                if (!frozen) return fail<bool>(frozen.error());
                snapshots.push_back(*frozen);
                value_parameters.push_back(source_procedure.parameters[i]);
                continue;
            }
            if (!call.output_actuals[i])
                return fail<bool>(CompileError::invalid_semantic_ast, source_instruction.origin);
            const auto actual = *call.output_actuals[i];
            auto bound = bind_place(actual, preparation);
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
        program_.typed.procedures.push_back({"$into$trampoline", {}, empty_body,
                                              source_instruction.origin});
        program_.procedure_entry.push_back(static_cast<std::uint32_t>(program_.code.size()));
        for (const auto& instruction : preparation) program_.code.push_back(instruction);
        const auto nested_call = static_cast<h::StmtId>(program_.typed.statements.size());
        h::Statement call_to_specialized = source_statement;
        call_to_specialized.node = h::Call{specialized, std::move(snapshots), {}};
        call_to_specialized.commit = h::CommitPolicy::none;
        call_to_specialized.evaluation = {};
        program_.typed.statements.push_back(std::move(call_to_specialized));
        program_.code.push_back({m::Op::call, nested_call, 0, source_instruction.origin});
        program_.code.push_back({m::Op::return_void, 0, 0, source_instruction.origin});
        h::Procedure clone = source_procedure;
        clone.name += "$into$" + std::to_string(expanded_calls_);
        clone.parameters = std::move(value_parameters);
        clone.parameter_modes.assign(clone.parameters.size(), h::ParameterMode::value);
        program_.typed.procedures.push_back(std::move(clone));
        const auto clone_entry = static_cast<std::uint32_t>(program_.code.size());
        program_.procedure_entry.push_back(clone_entry);
        const auto begin = original_entries_[call.procedure];
        const auto end = call.procedure + 1 < original_entries_.size()
            ? original_entries_[call.procedure + 1] : original_code_end_;
        if (begin >= end || end > original_code_end_)
            return fail<bool>(CompileError::invalid_semantic_ast, source_instruction.origin);
        for (std::uint32_t original_pc = begin; original_pc < end; ++original_pc) {
            auto instruction = program_.code[original_pc];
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
                        instruction.operand = new_statement;
                    }
                }
            }
            const auto next_pc = static_cast<std::uint32_t>(program_.code.size());
            program_.code.push_back(instruction);
            if (is_output_call(next_pc)) pending_.push_back(next_pc);
        }
        h::Statement redirect = source_statement;
        redirect.node = h::Call{trampoline, {}, {}};
        redirect.commit = h::CommitPolicy::none;
        redirect.evaluation = {};
        const auto redirected = static_cast<h::StmtId>(program_.typed.statements.size());
        program_.typed.statements.push_back(std::move(redirect));
        program_.code[pc].operand = redirected;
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
