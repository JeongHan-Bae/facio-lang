#include "mid_call_binding_planner.hpp"
#include "mid_runtime_facts.hpp"

#include <algorithm>
#include <new>
#include <limits>
#include <ranges>
#include <stack>
#include <utility>

namespace facio::compiler::implementations {
namespace {
namespace h = domain::typed_ir;
namespace m = domain::mid_ir;

bool disjoint_paths(const m::Program& program,
                    const h::Place& source, const h::Place& write) {
    if (source.root != write.root) return true;
    const auto shared = std::min(source.steps.size(), write.steps.size());
    for (std::size_t index = 0; index < shared; ++index) {
        const auto& left = source.steps[index];
        const auto& right = write.steps[index];
        if (const auto* field = std::get_if<h::FieldStep>(&left)) {
            if (const auto* other = std::get_if<h::FieldStep>(&right);
                other && field->name != other->name) return true;
        } else if (const auto* element = std::get_if<h::IndexStep>(&left)) {
            const auto* other = std::get_if<h::IndexStep>(&right);
            if (!other || element->index >= program.typed.values.size() ||
                other->index >= program.typed.values.size()) continue;
            const auto& first = program.typed.values[element->index];
            const auto& second = program.typed.values[other->index];
            if (first.constant_state == h::ConstState::known &&
                second.constant_state == h::ConstState::known &&
                first.known_value != second.known_value) return true;
        }
    }
    return false;
}

bool instruction_writes_source(const m::Program& program,
                               const RuntimeFacts& facts,
                               std::size_t pc, const h::Place& source) {
    if (!facts.instructions[pc].writes.contains(source.root)) return false;
    const auto& instruction = program.code[pc];
    // A call's root-level summary is examined through its callee paths below.
    if (instruction.op == m::Op::call) return false;
    if (instruction.op != m::Op::execute_assignment) return true;
    if (instruction.operand >= program.typed.statements.size()) return true;
    const auto& statement = program.typed.statements[instruction.operand];
    const auto overlaps = [&](h::PlaceId target) {
        return target >= program.typed.places.size() ||
            !disjoint_paths(program, source, program.typed.places[target]);
    };
    if (const auto* assignment = std::get_if<h::Assign>(&statement.node))
        return overlaps(assignment->target);
    if (const auto* parallel = std::get_if<h::ParallelAssign>(&statement.node))
        return std::ranges::any_of(parallel->targets, overlaps);
    if (const auto* unpack = std::get_if<h::Unpack>(&statement.node))
        return std::ranges::any_of(unpack->bindings,
            [&](const h::UnpackBinding& binding) { return overlaps(binding.target); });
    return true;
}

bool callee_writes_source(const m::Program& program,
                          const RuntimeFacts& facts,
                          h::ProcedureId procedure,
                          const h::Place& source) {
    if (procedure >= program.procedure_entry.size()) return true;
    std::vector<h::ProcedureId> storage;
    storage.reserve(program.typed.procedures.size());
    std::stack<h::ProcedureId, std::vector<h::ProcedureId>> pending{std::move(storage)};
    std::vector<bool> visited(program.typed.procedures.size());
    pending.push(procedure);
    while (!pending.empty()) {
        const auto owner = pending.top();
        pending.pop();
        if (owner >= visited.size() || owner >= program.procedure_entry.size()) return true;
        if (visited[owner]) continue;
        visited[owner] = true;
        const auto begin = program.procedure_entry[owner];
        const auto end = owner + 1 < program.procedure_entry.size()
            ? program.procedure_entry[owner + 1] : program.code.size();
        if (end > program.code.size() || begin > end) return true;
        for (std::size_t pc = begin; pc < end; ++pc) {
            if (instruction_writes_source(program, facts, pc, source)) return true;
            const auto next = facts.instructions[pc].callee;
            if (next && *next + 1 < facts.owners.size() &&
                facts.owners[*next + 1].may_write.contains(source.root))
                pending.push(*next);
        }
    }
    return false;
}

bool stable_until_last_read(const m::Program& program,
                            const RuntimeFacts& facts,
                            h::ProcedureId procedure,
                            h::SymbolId formal,
                            const h::Place& source) {
    if (procedure >= program.procedure_entry.size() ||
        facts.instructions.size() != program.code.size()) return false;
    const auto begin = program.procedure_entry[procedure];
    const auto end = procedure + 1 < program.procedure_entry.size()
        ? program.procedure_entry[procedure + 1] : program.code.size();
    if (begin >= end || end > program.code.size() ||
        end - begin > std::numeric_limits<std::size_t>::max() / 2)
        return false;
    using State = std::pair<std::uint32_t, bool>;
    std::vector<State> storage;
    storage.reserve(2 * (end - begin));
    std::stack<State, std::vector<State>> pending{std::move(storage)};
    std::vector<std::uint8_t> visited(2 * (end - begin));
    pending.emplace(begin, false);
    while (!pending.empty()) {
        const auto [pc, dirty] = pending.top();
        pending.pop();
        if (pc < begin || pc >= end) return false;
        const auto state = 2 * (pc - begin) + static_cast<std::size_t>(dirty);
        if (visited[state]) continue;
        visited[state] = 1;
        const auto& instruction = program.code[pc];
        const auto reads_formal = facts.instructions[pc].reads.contains(formal);
        if (dirty && reads_formal) return false;
        bool invalidates = instruction_writes_source(program, facts, pc, source);
        if (instruction.op == m::Op::call) {
            const auto callee = facts.instructions[pc].callee;
            if (!callee || *callee + 1 >= facts.owners.size()) return false;
            if (facts.owners[*callee + 1].may_write.contains(source.root))
                invalidates |= callee_writes_source(program, facts, *callee, source);
            if (invalidates && reads_formal) return false;
        }
        const auto next_dirty = dirty || invalidates;
        if (instruction.op == m::Op::return_void ||
            instruction.op == m::Op::halt || instruction.op == m::Op::trap)
            continue;
        if (instruction.op == m::Op::jump ||
            instruction.op == m::Op::branch_false)
            pending.emplace(instruction.target, next_dirty);
        if (instruction.op != m::Op::jump)
            pending.emplace(pc + 1, next_dirty);
    }
    return true;
}

jh::meta::expected<bool, CompileError> normalize_calls(m::Program& program) {
    const auto facts = MidRuntimeFacts::analyze_verified_structure(program);
    if (!facts) return jh::meta::unexpected{facts.error()};
    if (program.procedure_entry.size() != program.typed.procedures.size())
        return jh::meta::unexpected{CompileError::invalid_semantic_ast};
    std::vector<bool> visited(program.typed.statements.size());
    for (const auto& instruction : program.code) {
        if (instruction.op != m::Op::call) continue;
        if (instruction.operand >= visited.size())
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        if (visited[instruction.operand]) continue;
        visited[instruction.operand] = true;
        auto* call = std::get_if<h::Call>(
            &program.typed.statements[instruction.operand].node);
        if (!call || call->procedure >= program.typed.procedures.size() ||
            call->procedure + 1 >= facts->owners.size())
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        const auto& parameters = program.typed.procedures[call->procedure].parameters;
        if (call->arguments.size() != parameters.size() || !call->bindings.empty())
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        if (call->original_argument_indices.empty()) {
            call->original_argument_indices.reserve(parameters.size());
            for (std::size_t i = 0; i < parameters.size(); ++i)
                call->original_argument_indices.push_back(static_cast<std::uint32_t>(i));
        }
        if (call->original_argument_indices.size() != parameters.size())
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        call->bindings.reserve(parameters.size());
        for (std::size_t i = 0; i < parameters.size(); ++i) {
            const auto argument = call->arguments[i];
            const auto parameter = parameters[i];
            if (argument >= program.typed.values.size() ||
                parameter >= program.typed.symbols.size())
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
            const auto& expression = program.typed.values[argument];
            const auto* source = std::get_if<h::Read>(&expression.node);
            const auto* projected = std::get_if<h::ProjectedRead>(&expression.node);
            const auto root = source ? source->symbol
                : projected ? projected->root
                : static_cast<h::SymbolId>(program.typed.symbols.size());
            const auto eligible_root = root < program.typed.symbols.size() &&
                (program.typed.symbols[root].kind == h::SymbolKind::local ||
                 program.typed.symbols[root].kind == h::SymbolKind::global ||
                 program.typed.symbols[root].kind == h::SymbolKind::output ||
                 program.typed.symbols[root].kind == h::SymbolKind::input ||
                 (program.typed.symbols[root].kind == h::SymbolKind::parameter &&
                  program.typed.symbols[root].effective_readonly));
            h::Place candidate{root,
                projected ? projected->steps : std::vector<h::PlaceStep>{},
                expression.type, expression.may_trap, expression.source};
            const auto stability = eligible_root &&
                program.typed.symbols[parameter].effective_readonly &&
                !program.typed.symbols[root].generated_preparation
                ? MidCallBindingPlanner::prove_source_stable(
                      program, *facts, call->procedure, parameter, candidate)
                : MidCallBindingPlanner::Result{true};
            if (!stability) return jh::meta::unexpected{stability.error()};
            if (eligible_root &&
                program.typed.symbols[parameter].effective_readonly &&
                !program.typed.symbols[root].generated_preparation &&
                *stability) {
                const auto place = static_cast<h::PlaceId>(program.typed.places.size());
                program.typed.places.push_back(std::move(candidate));
                call->bindings.emplace_back(h::BorrowArgument{place, expression.source});
            } else call->bindings.emplace_back(h::SnapshotArgument{argument});
        }
        call->arguments.clear();
    }
    return true;
}
} // namespace

MidCallBindingPlanner::Result MidCallBindingPlanner::normalize(
    domain::mid_ir::Program& program) noexcept {
    try {
        return normalize_calls(program);
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

MidCallBindingPlanner::Result MidCallBindingPlanner::prove_source_stable(
    const domain::mid_ir::Program& program, const RuntimeFacts& facts,
    domain::typed_ir::ProcedureId procedure,
    domain::typed_ir::SymbolId formal,
    const domain::typed_ir::Place& source) noexcept {
    try {
        return stable_until_last_read(program, facts, procedure, formal, source);
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

} // namespace facio::compiler::implementations
