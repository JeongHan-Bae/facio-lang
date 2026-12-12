#include "mid_verifier.hpp"
#include "mid_runtime_facts.hpp"
#include "mid_call_binding_planner.hpp"
#include "mid_control_flow.hpp"
#include "mid_zero_write_eliminator.hpp"
#include "mid_scope_access.hpp"
#include "mid_scalar_facts.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <new>
#include <optional>
#include <ranges>
#include <variant>

namespace facio::compiler::implementations {
namespace {
namespace m = domain::mid_ir;
namespace h = domain::typed_ir;
namespace sc = domain::scope;

bool scope_metadata_valid(const m::Program& program) {
    const auto& typed = program.typed;
    if (program.code_scopes.size() != program.code.size() ||
        program.consteval_code_scopes.size() != program.consteval_code.size())
        return false;
    if (typed.scopes.empty()) {
        const auto empty_ids = [](const auto& ids) {
            return std::ranges::all_of(ids,
                [](const auto& id) { return !id.has_value(); });
        };
        return empty_ids(program.code_scopes) &&
            empty_ids(program.consteval_code_scopes) &&
            empty_ids(typed.block_scopes) &&
            empty_ids(typed.statement_scopes) &&
            empty_ids(typed.statement_header_scopes) &&
            empty_ids(typed.statement_iteration_scopes);
    }
    if (typed.block_scopes.size() != typed.blocks.size() ||
        typed.statement_scopes.size() != typed.statements.size() ||
        typed.statement_header_scopes.size() != typed.statements.size() ||
        typed.statement_iteration_scopes.size() != typed.statements.size() ||
        typed.scopes.front().kind != sc::ScopeKind::entry ||
        typed.scopes.front().parent)
        return false;
    for (sc::ScopeId id = 0; id < typed.scopes.size(); ++id) {
        const auto& scope = typed.scopes[id];
        if (scope.source.end < scope.source.begin ||
            (scope.parent && *scope.parent >= id) ||
            (scope.owner_kind == sc::OwnerKind::entry && scope.owner != 0) ||
            (scope.owner_kind == sc::OwnerKind::procedure &&
             scope.owner >= typed.procedures.size()) ||
            (scope.owner_kind == sc::OwnerKind::consteval_function &&
             scope.owner >= typed.consteval_functions.size()))
            return false;
        if (scope.parent) {
            const auto& parent = typed.scopes[*scope.parent];
            if (parent.owner_kind != scope.owner_kind || parent.owner != scope.owner ||
                std::ranges::count(parent.children, id) != 1)
                return false;
        }
        for (const auto child : scope.children)
            if (child <= id || child >= typed.scopes.size() ||
                typed.scopes[child].parent != id)
                return false;
        if (scope.kind == sc::ScopeKind::for_iteration &&
            (!scope.parent ||
             typed.scopes[*scope.parent].kind != sc::ScopeKind::for_header))
            return false;
        if (scope.kind == sc::ScopeKind::for_body &&
            (!scope.parent ||
             typed.scopes[*scope.parent].kind != sc::ScopeKind::for_iteration))
            return false;
        if (scope.block && *scope.block >= typed.blocks.size()) return false;
        if (scope.statement && *scope.statement >= typed.statements.size()) return false;
        for (const auto binding : scope.bindings)
            if (binding >= typed.symbols.size()) return false;
        for (const auto& initialization : scope.initializations) {
            if (initialization.symbol >= typed.symbols.size() ||
                std::ranges::find(scope.bindings, initialization.symbol) ==
                    scope.bindings.end() ||
                (initialization.extent &&
                 *initialization.extent >= typed.values.size()) ||
                (initialization.initializer &&
                 *initialization.initializer >= typed.values.size()) ||
                (initialization.omit_default_zero &&
                 (initialization.initializer ||
                  typed.symbols[initialization.symbol].kind !=
                      h::SymbolKind::local)) ||
                initialization.source.end < initialization.source.begin)
                return false;
        }
    }
    for (std::size_t id = 0; id < typed.block_scopes.size(); ++id)
        if (typed.block_scopes[id]) {
            const auto scope = *typed.block_scopes[id];
            if (scope >= typed.scopes.size() || typed.scopes[scope].block != id)
                return false;
        }
    const auto valid_scope_id = [&](const std::optional<sc::ScopeId>& id) {
        return !id || *id < typed.scopes.size();
    };
    if (!std::ranges::all_of(typed.statement_scopes, valid_scope_id) ||
        !std::ranges::all_of(typed.statement_header_scopes, valid_scope_id) ||
        !std::ranges::all_of(typed.statement_iteration_scopes, valid_scope_id))
        return false;
    for (const auto& procedure : typed.procedures)
        if (procedure.source_procedure && procedure.source_name.empty())
            return false;
    for (const auto& symbol : typed.symbols)
        if (symbol.declared_readonly && !symbol.effective_readonly) return false;
    const auto code_scope_valid = [&](const std::vector<m::Instruction>& code,
                                      const std::vector<std::optional<sc::ScopeId>>& ids,
                                      const std::vector<std::uint32_t>& entries,
                                      sc::OwnerKind owner_kind) {
        for (std::size_t pc = 0; pc < code.size(); ++pc) {
            if (!ids[pc] || *ids[pc] >= typed.scopes.size()) return false;
            const auto& scope = typed.scopes[*ids[pc]];
            if (code[pc].op == m::Op::enter_block) {
                const auto block = code[pc].operand;
                if (block >= typed.blocks.size() || scope.block != block ||
                    scope.initializations.size() != typed.blocks[block].declarations.size())
                    return false;
                for (std::size_t index = 0; index < scope.initializations.size(); ++index) {
                    const auto& planned = scope.initializations[index];
                    const auto& declaration = typed.blocks[block].declarations[index];
                    if (planned.symbol != declaration.symbol ||
                        planned.extent != declaration.extent ||
                        planned.initializer != declaration.initializer ||
                        planned.source.begin != declaration.source.begin ||
                        planned.source.end != declaration.source.end)
                        return false;
                }
            }
            if (owner_kind == sc::OwnerKind::entry) {
                const auto next = std::ranges::upper_bound(entries,
                    static_cast<std::uint32_t>(pc));
                if (next == entries.begin()) {
                    if (scope.owner_kind != sc::OwnerKind::entry) return false;
                } else {
                    const auto owner = static_cast<std::uint32_t>(
                        next - entries.begin() - 1);
                    if (scope.owner_kind != sc::OwnerKind::procedure ||
                        scope.owner != owner) return false;
                }
            } else {
                const auto next = std::ranges::upper_bound(entries,
                    static_cast<std::uint32_t>(pc));
                if (next == entries.begin() ||
                    scope.owner_kind != sc::OwnerKind::consteval_function ||
                    scope.owner != static_cast<std::uint32_t>(
                        next - entries.begin() - 1)) return false;
            }
        }
        return true;
    };
    for (sc::ScopeId id = 0; id < typed.scopes.size(); ++id) {
        const auto& owner_scope = typed.scopes[id];
        if (owner_scope.generated_bindings.empty()) continue;
        if (!owner_scope.generated || owner_scope.parent ||
            owner_scope.kind != sc::ScopeKind::procedure ||
            owner_scope.owner_kind != sc::OwnerKind::procedure)
            return false;
        std::vector<h::SymbolId> seen_formals;
        for (const auto& binding : owner_scope.generated_bindings) {
            if (binding.formal >= typed.symbols.size() ||
                binding.place >= typed.places.size() ||
                binding.caller_scope >= typed.scopes.size() ||
                binding.preparation_scope >= typed.scopes.size() ||
                binding.source_call >= typed.statements.size() ||
                binding.nested_call >= typed.statements.size() ||
                binding.source.end < binding.source.begin ||
                typed.places[binding.place].type !=
                    typed.symbols[binding.formal].type ||
                std::ranges::find(owner_scope.bindings, binding.formal) ==
                    owner_scope.bindings.end() ||
                std::ranges::find(seen_formals, binding.formal) !=
                    seen_formals.end())
                return false;
            seen_formals.push_back(binding.formal);
            const auto& preparation = typed.scopes[binding.preparation_scope];
            if (!preparation.generated || preparation.parent ||
                preparation.kind != sc::ScopeKind::procedure ||
                preparation.owner_kind != sc::OwnerKind::procedure)
                return false;
            const auto* source_call = std::get_if<h::Call>(
                &typed.statements[binding.source_call].node);
            const auto* nested_call = std::get_if<h::Call>(
                &typed.statements[binding.nested_call].node);
            if (owner_scope.owner >= typed.procedures.size() ||
                !typed.procedures[owner_scope.owner].source_procedure)
                return false;
            const auto& source_formals =
                typed.procedures[owner_scope.owner].source_formals;
            if (std::ranges::find(source_formals, binding.formal) ==
                source_formals.end())
                return false;
            if (!source_call || !nested_call ||
                source_call->procedure != preparation.owner ||
                nested_call->procedure != owner_scope.owner)
                return false;
            const auto count_call = [&](h::StmtId statement, sc::ScopeId scope) {
                std::size_t found = 0;
                for (std::size_t pc = 0; pc < program.code.size(); ++pc)
                    if (program.code[pc].op == m::Op::call &&
                        program.code[pc].operand == statement &&
                        program.code_scopes[pc] == scope &&
                        program.code[pc].origin.begin == binding.source.begin &&
                        program.code[pc].origin.end == binding.source.end)
                        ++found;
                return found;
            };
            if (count_call(binding.source_call, binding.caller_scope) != 1 ||
                count_call(binding.nested_call, binding.preparation_scope) != 1)
                return false;
            const auto count_incoming = [&](h::ProcedureId callee) {
                return std::ranges::count_if(program.code,
                    [&](const m::Instruction& instruction) {
                        if (instruction.op != m::Op::call ||
                            instruction.operand >= typed.statements.size()) return false;
                        const auto* call = std::get_if<h::Call>(
                            &typed.statements[instruction.operand].node);
                        return call && call->procedure == callee;
                    });
            };
            if (count_incoming(preparation.owner) != 1 ||
                count_incoming(owner_scope.owner) != 1)
                return false;
            const auto root = typed.places[binding.place].root;
            if (root >= typed.symbols.size()) return false;
            const auto kind = typed.symbols[root].kind;
            if (kind == h::SymbolKind::local || kind == h::SymbolKind::parameter) {
                bool visible = false;
                std::optional<sc::ScopeId> ancestor = binding.caller_scope;
                while (ancestor) {
                    const auto& source_scope = typed.scopes[*ancestor];
                    visible |= std::ranges::find(source_scope.bindings, root) !=
                        source_scope.bindings.end();
                    ancestor = source_scope.parent;
                }
                if (!visible) return false;
            }
            for (const auto& step : typed.places[binding.place].steps) {
                const auto* index = std::get_if<h::IndexStep>(&step);
                if (!index) continue;
                if (index->index >= typed.values.size()) return false;
                const auto& selector = typed.values[index->index];
                if (selector.constant_state == h::ConstState::known &&
                    !selector.may_trap &&
                    (std::holds_alternative<h::Integer>(selector.node) ||
                     (std::holds_alternative<h::MaterializedScalar>(selector.node) &&
                      std::get<h::MaterializedScalar>(selector.node).value ==
                          selector.known_value)))
                    continue;
                const auto* frozen = std::get_if<h::Read>(
                    &typed.values[index->index].node);
                if (!frozen ||
                    std::ranges::find(preparation.bindings, frozen->symbol) ==
                        preparation.bindings.end())
                    return false;
            }
        }
    }
    return code_scope_valid(program.code, program.code_scopes,
               program.procedure_entry, sc::OwnerKind::entry) &&
        code_scope_valid(program.consteval_code, program.consteval_code_scopes,
               program.consteval_entry, sc::OwnerKind::consteval_function);
}

bool consteval_value_valid(const m::Program& program, h::ExprId id,
                           std::uint32_t depth = 0) {
    if (id >= program.typed.values.size() || depth > 512) return false;
    const auto& node = program.typed.values[id].node;
    const auto child = [&](h::ExprId next) {
        return consteval_value_valid(program, next, depth + 1);
    };
    if (std::holds_alternative<h::Integer>(node) ||
        std::holds_alternative<h::Boolean>(node) ||
        std::holds_alternative<h::ZeroValue>(node)) return true;
    if (const auto* read = std::get_if<h::Read>(&node))
        return read->symbol < program.typed.symbols.size() &&
            (program.typed.symbols[read->symbol].kind == h::SymbolKind::constant ||
             program.typed.symbols[read->symbol].compile_time_only);
    if (const auto* group = std::get_if<h::Group>(&node)) return child(group->inner);
    if (const auto* unary = std::get_if<h::Unary>(&node)) return child(unary->operand);
    if (const auto* binary = std::get_if<h::Binary>(&node))
        return child(binary->left) && child(binary->right);
    if (const auto* field = std::get_if<h::ExtractField>(&node)) return child(field->base);
    if (const auto* index = std::get_if<h::CheckedIndex>(&node))
        return child(index->base) && child(index->index);
    if (const auto* record = std::get_if<h::ConstructRecord>(&node))
        return std::ranges::all_of(record->fields,
            [&](const auto& member) { return child(member.value); });
    if (const auto* list = std::get_if<h::ConstructArrayList>(&node))
        return std::ranges::all_of(list->elements, child);
    if (const auto* repeat = std::get_if<h::ConstructArrayRepeat>(&node))
        return child(repeat->value) && child(repeat->count);
    if (const auto* call = std::get_if<h::ConstevalCall>(&node)) {
        if (!std::ranges::any_of(program.typed.consteval_functions,
                [&](const h::ConstevalFunction& function) { return function.name == call->name; }))
            return false;
        return std::ranges::all_of(call->arguments, child);
    }
    return false;
}

bool consteval_place_valid(const m::Program& program, h::PlaceId id) {
    if (id >= program.typed.places.size()) return false;
    const auto& place = program.typed.places[id];
    if (place.root >= program.typed.symbols.size() ||
        !program.typed.symbols[place.root].compile_time_only) return false;
    return std::ranges::all_of(place.steps, [&](const auto& step) {
        const auto* index = std::get_if<h::IndexStep>(&step);
        return !index || consteval_value_valid(program, index->index);
    });
}

[[nodiscard]] bool assignment_plan_valid(const m::Program& program,
                                         h::StmtId id) {
    if (id >= program.typed.statements.size()) return false;
    const auto& statement = program.typed.statements[id];
    const auto& plan = statement.evaluation;
    constexpr std::array phases{
        h::AssignmentPhase::locate_targets,
        h::AssignmentPhase::check_target_disjointness,
        h::AssignmentPhase::capture_old_value,
        h::AssignmentPhase::evaluate_right_values,
        h::AssignmentPhase::prepare_assigned_values,
        h::AssignmentPhase::commit_targets,
    };
    if (statement.commit != h::CommitPolicy::validate_then_commit ||
        !plan.freeze_target_paths ||
        !std::ranges::equal(plan.phases, phases)) return false;
    if (const auto* assign = std::get_if<h::Assign>(&statement.node))
        return plan.locate_targets_first.size() == 1 &&
            plan.locate_targets_first[0] == assign->target &&
            plan.evaluate_values_second.size() == 1 &&
            plan.evaluate_values_second[0] == assign->value &&
            plan.read_old_target_once == (assign->op != h::AssignOp::replace);
    if (const auto* parallel =
            std::get_if<h::ParallelAssign>(&statement.node))
        return !plan.read_old_target_once &&
            parallel->targets.size() == parallel->values.size() &&
            std::ranges::equal(plan.locate_targets_first,
                               parallel->targets) &&
            std::ranges::equal(plan.evaluate_values_second,
                               parallel->values);
    if (const auto* unpack = std::get_if<h::Unpack>(&statement.node)) {
        if (plan.read_old_target_once ||
            plan.locate_targets_first.size() != unpack->bindings.size() ||
            plan.evaluate_values_second.size() != 1 ||
            plan.evaluate_values_second[0] != unpack->value)
            return false;
        for (std::size_t index = 0; index < unpack->bindings.size(); ++index)
            if (plan.locate_targets_first[index] !=
                unpack->bindings[index].target) return false;
        return true;
    }
    return false;
}

bool consteval_assignment_valid(const m::Program& program, h::StmtId id) {
    if (id >= program.typed.statements.size()) return false;
    const auto& statement = program.typed.statements[id];
    if (!assignment_plan_valid(program, id)) return false;
    return std::ranges::all_of(statement.evaluation.locate_targets_first,
               [&](const auto target) { return consteval_place_valid(program, target); }) &&
           std::ranges::all_of(statement.evaluation.evaluate_values_second,
               [&](const auto value) { return consteval_value_valid(program, value); });
}

bool place_check_valid(const m::Program& program, const m::PlaceCheck& check) {
    if (check.places.empty() || check.places.size() != check.origins.size()) return false;
    if (check.role == m::PlaceCheckRole::read_source && check.places.size() != 1)
        return false;
    for (std::size_t i = 0; i < check.places.size(); ++i) {
        if (check.origins[i].end < check.origins[i].begin ||
            check.places[i] >= program.typed.places.size()) return false;
        const auto& place = program.typed.places[check.places[i]];
        if (place.root >= program.typed.symbols.size()) return false;
        const auto& root = program.typed.symbols[place.root];
        if (root.compile_time_only || root.type >= program.typed.types.size())
            return false;
        if (check.role == m::PlaceCheckRole::output_target &&
            (root.kind == h::SymbolKind::constant ||
             root.kind == h::SymbolKind::input || root.effective_readonly))
            return false;
        auto type = root.type;
        for (const auto& step : place.steps) {
            if (const auto* index = std::get_if<h::IndexStep>(&step)) {
                if (program.typed.types[type].kind != h::TypeKind::array ||
                    index->index >= program.typed.values.size() ||
                    program.typed.values[index->index].type != 0 ||
                    index->source.end < index->source.begin) return false;
                type = program.typed.types[type].element;
            } else {
                const auto& field = std::get<h::FieldStep>(step);
                if (program.typed.types[type].kind != h::TypeKind::record ||
                    field.source.end < field.source.begin) return false;
                const auto& fields = program.typed.types[type].fields;
                const auto found = std::ranges::find_if(fields,
                    [&](const h::Field& member) { return member.name == field.name; });
                if (found == fields.end()) return false;
                type = found->type;
            }
            if (type >= program.typed.types.size()) return false;
        }
        if (type != place.type || place.source.end < place.source.begin) return false;
    }
    return true;
}

bool collect_local_reads(const m::Program& program, h::ExprId id,
                         std::vector<h::SymbolId>& locals, std::uint32_t depth = 0) {
    if (id >= program.typed.values.size() || depth > 512) return false;
    const auto& node = program.typed.values[id].node;
    const auto child = [&](h::ExprId next) {
        return collect_local_reads(program, next, locals, depth + 1);
    };
    if (std::holds_alternative<h::Integer>(node) ||
        std::holds_alternative<h::Boolean>(node) ||
        std::holds_alternative<h::ZeroValue>(node) ||
        std::holds_alternative<h::MaterializedScalar>(node))
        return true;
    if (const auto* read = std::get_if<h::Read>(&node)) {
        if (read->symbol >= program.typed.symbols.size() ||
            program.typed.symbols[read->symbol].compile_time_only) return false;
        if (program.typed.symbols[read->symbol].kind == h::SymbolKind::local &&
            std::ranges::find(locals, read->symbol) == locals.end())
            locals.push_back(read->symbol);
        return true;
    }
    if (const auto* projected = std::get_if<h::ProjectedRead>(&node)) {
        if (projected->root >= program.typed.symbols.size() ||
            program.typed.symbols[projected->root].compile_time_only)
            return false;
        if (program.typed.symbols[projected->root].kind == h::SymbolKind::local &&
            std::ranges::find(locals, projected->root) == locals.end())
            locals.push_back(projected->root);
        for (const auto& step : projected->steps)
            if (const auto* index = std::get_if<h::IndexStep>(&step))
                if (!child(index->index)) return false;
        return true;
    }
    if (const auto* group = std::get_if<h::Group>(&node)) return child(group->inner);
    if (const auto* unary = std::get_if<h::Unary>(&node)) return child(unary->operand);
    if (const auto* binary = std::get_if<h::Binary>(&node))
        return child(binary->left) && child(binary->right);
    if (const auto* field = std::get_if<h::ExtractField>(&node)) return child(field->base);
    if (const auto* index = std::get_if<h::CheckedIndex>(&node))
        return child(index->base) && child(index->index);
    return false;
}

[[nodiscard]] bool normalized_value_valid(const m::Program& program,
                                           const h::Value& value) {
    if (const auto* literal =
            std::get_if<h::MaterializedScalar>(&value.node)) {
        if (value.type >= program.typed.types.size()) return false;
        const auto kind = program.typed.types[value.type].kind;
        return (kind == h::TypeKind::int32 ||
                (kind == h::TypeKind::boolean &&
                 (literal->value == 0 || literal->value == 1))) &&
            !value.may_trap;
    }
    const auto* projected = std::get_if<h::ProjectedRead>(&value.node);
    if (!projected) return true;
    if (projected->root >= program.typed.symbols.size() ||
        projected->steps.empty() ||
        program.typed.symbols[projected->root].compile_time_only)
        return false;
    auto type = program.typed.symbols[projected->root].type;
    for (const auto& step : projected->steps) {
        if (type >= program.typed.types.size()) return false;
        const auto& parent = program.typed.types[type];
        if (const auto* field = std::get_if<h::FieldStep>(&step)) {
            if (parent.kind != h::TypeKind::record ||
                field->source.end < field->source.begin)
                return false;
            const auto found = std::ranges::find_if(parent.fields,
                [&](const h::Field& member) {
                    return member.name == field->name;
                });
            if (found == parent.fields.end()) return false;
            type = found->type;
        } else {
            const auto& index = std::get<h::IndexStep>(step);
            if (parent.kind != h::TypeKind::array ||
                index.index >= program.typed.values.size() ||
                program.typed.values[index.index].type >= program.typed.types.size() ||
                program.typed.types[program.typed.values[index.index].type].kind !=
                    h::TypeKind::int32 ||
                index.source.end < index.source.begin)
                return false;
            type = parent.element;
        }
    }
    return type == value.type;
}

bool whole_local_assignment(const m::Program& program, h::StmtId id, h::SymbolId symbol) {
    if (id >= program.typed.statements.size()) return false;
    const auto& node = program.typed.statements[id].node;
    const auto whole = [&](h::PlaceId place) {
        return place < program.typed.places.size() &&
            program.typed.places[place].root == symbol &&
            program.typed.places[place].steps.empty();
    };
    if (const auto* assign = std::get_if<h::Assign>(&node)) return whole(assign->target);
    if (const auto* parallel = std::get_if<h::ParallelAssign>(&node))
        return std::ranges::any_of(parallel->targets, whole);
    if (const auto* unpack = std::get_if<h::Unpack>(&node))
        return std::ranges::any_of(unpack->bindings,
            [&](const h::UnpackBinding& binding) { return whole(binding.target); });
    return false;
}

bool local_available_on_all_paths(const m::Program& program, std::uint32_t check_pc,
                                  h::SymbolId symbol) {
    const auto& code = program.code;
    std::vector<std::array<bool, 2>> seen(code.size());
    std::deque<std::pair<std::uint32_t, bool>> pending;
    const auto enqueue = [&](std::uint32_t pc, bool initialized) {
        if (pc >= code.size() || seen[pc][initialized]) return;
        seen[pc][initialized] = true;
        pending.emplace_back(pc, initialized);
    };
    enqueue(program.entry, false);
    for (const auto entry : program.procedure_entry) enqueue(entry, false);
    while (!pending.empty()) {
        const auto [pc, was_initialized] = pending.front();
        pending.pop_front();
        if (pc == check_pc && !was_initialized) return false;
        const auto& instruction = code[pc];
        bool initialized = was_initialized;
        if (instruction.op == m::Op::enter_block &&
            instruction.operand < program.typed.blocks.size()) {
            for (const auto& declaration : program.typed.blocks[instruction.operand].declarations)
                if (declaration.symbol == symbol) initialized = true;
        } else if (instruction.op == m::Op::execute_assignment &&
                   whole_local_assignment(program, instruction.operand, symbol)) {
            initialized = true;
        }
        switch (instruction.op) {
        case m::Op::branch_false:
            enqueue(instruction.target, initialized);
            enqueue(pc + 1, initialized);
            break;
        case m::Op::jump:
            enqueue(instruction.target, initialized);
            break;
        case m::Op::return_void:
        case m::Op::return_value:
        case m::Op::missing_return:
        case m::Op::halt:
        case m::Op::trap:
            break;
        default:
            enqueue(pc + 1, initialized);
            break;
        }
    }
    return true;
}

bool selector_availability_valid(const m::Program& program) {
    for (std::uint32_t pc = 0; pc < program.code.size(); ++pc) {
        const auto& instruction = program.code[pc];
        if (instruction.op != m::Op::check_places) continue;
        std::vector<h::SymbolId> locals;
        for (const auto place_id : program.place_checks[instruction.operand].places) {
            const auto& place = program.typed.places[place_id];
            for (const auto& step : place.steps)
                if (const auto* index = std::get_if<h::IndexStep>(&step))
                    if (!collect_local_reads(program, index->index, locals)) return false;
        }
        for (const auto symbol : locals)
            if (!local_available_on_all_paths(program, pc, symbol)) return false;
    }
    return true;
}

bool runtime_code_valid(const m::Program& program) {
    if (program.code.empty() || program.entry >= program.code.size()) return false;
    for (const auto& instruction : program.code) {
        if (instruction.origin.end < instruction.origin.begin) return false;
        switch (instruction.op) {
        case m::Op::enter_block:
            if (instruction.operand >= program.typed.blocks.size()) return false;
            break;
        case m::Op::execute_assignment:
            if (!assignment_plan_valid(program, instruction.operand)) return false;
            for (const auto place : program.typed.statements[instruction.operand]
                                        .evaluation.locate_targets_first) {
                if (place >= program.typed.places.size()) return false;
                const auto root = program.typed.places[place].root;
                if (root >= program.typed.symbols.size() ||
                    program.typed.symbols[root].effective_readonly)
                    return false;
            }
            break;
        case m::Op::call:
            if (instruction.operand >= program.typed.statements.size()) return false;
            break;
        case m::Op::check_places:
            if (instruction.operand >= program.place_checks.size()) return false;
            break;
        case m::Op::branch_false:
            if (instruction.operand >= program.typed.values.size() ||
                instruction.target >= program.code.size()) return false;
            break;
        case m::Op::jump:
            if (instruction.target >= program.code.size()) return false;
            break;
        case m::Op::return_value:
        case m::Op::missing_return:
            return false;
        case m::Op::return_void:
        case m::Op::halt:
        case m::Op::trap:
        case m::Op::present:
        case m::Op::yield:
        case m::Op::wait_input:
            break;
        default: return false;
        }
    }
    return true;
}

bool runtime_call_graph_valid(const m::Program& program) {
    const auto count = program.typed.procedures.size() + 1;
    if (program.procedure_entry.size() + 1 != count) return false;
    std::vector<std::vector<std::size_t>> calls(count);
    std::vector<std::size_t> indegree(count);
    for (std::size_t pc = 0; pc < program.code.size(); ++pc) {
        const auto& instruction = program.code[pc];
        if (instruction.op != m::Op::call) continue;
        if (instruction.operand >= program.typed.statements.size()) return false;
        const auto* call = std::get_if<h::Call>(
            &program.typed.statements[instruction.operand].node);
        if (!call || call->procedure >= program.typed.procedures.size())
            return false;
        const auto next = std::ranges::upper_bound(program.procedure_entry,
            static_cast<std::uint32_t>(pc));
        const auto caller = static_cast<std::size_t>(
            next - program.procedure_entry.begin());
        const auto callee = static_cast<std::size_t>(call->procedure) + 1;
        if (caller >= count) return false;
        calls[caller].push_back(callee);
        ++indegree[callee];
    }
    std::deque<std::size_t> ready;
    for (std::size_t owner = 0; owner < count; ++owner)
        if (indegree[owner] == 0) ready.push_back(owner);
    std::size_t visited = 0;
    while (!ready.empty()) {
        const auto owner = ready.front();
        ready.pop_front();
        ++visited;
        for (const auto callee : calls[owner])
            if (--indegree[callee] == 0) ready.push_back(callee);
    }
    return visited == count;
}

bool call_binding_metadata_valid(const m::Program& program) {
    for (const auto& instruction : program.code) {
        if (instruction.op != m::Op::call) continue;
        if (instruction.operand >= program.typed.statements.size()) return false;
        const auto* call = std::get_if<h::Call>(
            &program.typed.statements[instruction.operand].node);
        if (!call || call->procedure >= program.typed.procedures.size()) return false;
        const auto& parameters = program.typed.procedures[call->procedure].parameters;
        if ((!call->arguments.empty() &&
             (call->arguments.size() != parameters.size() || !call->bindings.empty())) ||
            (call->arguments.empty() && call->bindings.size() != parameters.size()))
            return false;
        if (!call->bindings.empty() &&
            call->original_argument_indices.size() != call->bindings.size())
            return false;
        for (std::size_t index = 1; index < call->original_argument_indices.size(); ++index)
            if (call->original_argument_indices[index] <=
                call->original_argument_indices[index - 1]) return false;
        for (std::size_t index = 0; index < call->bindings.size(); ++index) {
            const auto parameter = parameters[index];
            if (parameter >= program.typed.symbols.size()) return false;
            const auto type = program.typed.symbols[parameter].type;
            if (const auto* snapshot =
                    std::get_if<h::SnapshotArgument>(&call->bindings[index])) {
                if (snapshot->value >= program.typed.values.size() ||
                    program.typed.values[snapshot->value].type != type)
                    return false;
            } else {
                const auto& borrow = std::get<h::BorrowArgument>(call->bindings[index]);
                if (borrow.source >= program.typed.places.size() ||
                    !program.typed.symbols[parameter].effective_readonly ||
                    program.typed.places[borrow.source].type != type ||
                    borrow.capture.end < borrow.capture.begin)
                    return false;
            }
        }
    }
    return true;
}

bool borrow_path_valid(const m::Program& program, const h::Place& source) {
    if (source.root >= program.typed.symbols.size()) return false;
    auto type = program.typed.symbols[source.root].type;
    for (const auto& step : source.steps) {
        if (type >= program.typed.types.size()) return false;
        const auto& parent = program.typed.types[type];
        if (const auto* field = std::get_if<h::FieldStep>(&step)) {
            if (parent.kind != h::TypeKind::record) return false;
            const auto member = std::ranges::find_if(parent.fields,
                [&](const h::Field& item) { return item.name == field->name; });
            if (member == parent.fields.end()) return false;
            type = member->type;
        } else {
            const auto& index = std::get<h::IndexStep>(step);
            if (parent.kind != h::TypeKind::array ||
                index.index >= program.typed.values.size()) return false;
            const auto index_type = program.typed.values[index.index].type;
            if (index_type >= program.typed.types.size() ||
                program.typed.types[index_type].kind != h::TypeKind::int32)
                return false;
            type = parent.element;
        }
    }
    return type == source.type;
}

[[nodiscard]] bool same_span(domain::SourceSpan left,
                             domain::SourceSpan right) noexcept {
    return left.begin == right.begin && left.end == right.end;
}

[[nodiscard]] bool same_path_prefix(const h::Place& checked,
                                    const h::Place& borrowed,
                                    std::size_t last_step) {
    if (checked.root != borrowed.root ||
        checked.steps.size() != last_step + 1 ||
        borrowed.steps.size() <= last_step) return false;
    for (std::size_t index = 0; index <= last_step; ++index) {
        const auto& left = checked.steps[index];
        const auto& right = borrowed.steps[index];
        if (left.index() != right.index()) return false;
        if (const auto* field = std::get_if<h::FieldStep>(&left)) {
            if (field->name != std::get<h::FieldStep>(right).name) return false;
        } else if (std::get<h::IndexStep>(left).index !=
                   std::get<h::IndexStep>(right).index) return false;
    }
    return true;
}

[[nodiscard]] bool frozen_selector_valid(const m::Program& program,
                                         const RuntimeFacts& facts,
                                         std::size_t owner_begin,
                                         std::size_t checked_pc,
                                         std::size_t call_pc,
                                         h::ExprId selector,
                                         domain::SourceSpan source,
                                         std::uint32_t argument_index) {
    if (selector >= program.typed.values.size()) return false;
    if (std::holds_alternative<h::MaterializedScalar>(
            program.typed.values[selector].node))
        return program.typed.values[selector].constant_state == h::ConstState::known &&
               program.typed.values[selector].known_value ==
                   std::get<h::MaterializedScalar>(program.typed.values[selector].node).value &&
               !program.typed.values[selector].may_trap;
    if (const auto* integer = std::get_if<h::Integer>(
            &program.typed.values[selector].node)) {
        std::int32_t parsed = 0;
        const auto [end, error] = std::from_chars(integer->digits.data(),
            integer->digits.data() + integer->digits.size(), parsed);
        return error == std::errc{} &&
               end == integer->digits.data() + integer->digits.size() &&
               program.typed.values[selector].constant_state == h::ConstState::known &&
               program.typed.values[selector].known_value == parsed &&
               !program.typed.values[selector].may_trap;
    }
    const auto* read = std::get_if<h::Read>(
        &program.typed.values[selector].node);
    if (!read || read->symbol >= program.typed.symbols.size() ||
        !program.typed.symbols[read->symbol].generated_preparation)
        return false;
    std::optional<std::size_t> definition;
    for (std::size_t pc = owner_begin; pc < checked_pc; ++pc)
        if (facts.instructions[pc].writes.contains(read->symbol))
            definition = pc;
    if (!definition || program.code[*definition].op != m::Op::execute_assignment ||
        program.code[*definition].operand >= program.typed.statements.size())
        return false;
    const auto* assigned = std::get_if<h::Assign>(
        &program.typed.statements[program.code[*definition].operand].node);
    if (!assigned ||
        program.typed.statements[program.code[*definition].operand].
            preparation_argument_index != argument_index ||
        assigned->target >= program.typed.places.size() ||
        assigned->value >= program.typed.values.size() ||
        program.typed.places[assigned->target].root != read->symbol ||
        !program.typed.places[assigned->target].steps.empty()) return false;
    const auto& assigned_source = program.typed.values[assigned->value].source;
    if (assigned_source.begin < source.begin ||
        assigned_source.end > source.end ||
        !same_span(program.code[*definition].origin, source)) return false;
    for (std::size_t pc = checked_pc + 1; pc < call_pc; ++pc)
        if (facts.instructions[pc].writes.contains(read->symbol)) return false;
    return true;
}

[[nodiscard]] bool preparation_order_valid(const m::Program& program,
                                           std::size_t owner_begin,
                                           std::size_t call_pc) {
    std::optional<std::uint32_t> previous;
    bool completed = false;
    for (std::size_t pc = owner_begin; pc < call_pc; ++pc) {
        const auto& instruction = program.code[pc];
        std::optional<std::uint32_t> current;
        if (instruction.op == m::Op::execute_assignment &&
            instruction.operand < program.typed.statements.size())
            current = program.typed.statements[instruction.operand].
                preparation_argument_index;
        else if (instruction.op == m::Op::check_places &&
                 instruction.operand < program.place_checks.size()) {
            current = program.place_checks[instruction.operand].argument_index;
            if (!current) completed = true;
        }
        if (!current) continue;
        if (completed || (previous && *current < *previous)) return false;
        previous = current;
    }
    return true;
}

[[nodiscard]] bool checked_source_path_valid(const m::Program& program,
                                             const RuntimeFacts& facts,
                                             std::size_t call_pc,
                                             const h::Place& source,
                                             std::uint32_t argument_index) {
    if (call_pc >= program.code.size() ||
        facts.instructions.size() != program.code.size()) return false;
    const auto upper = std::ranges::upper_bound(program.procedure_entry,
                                                static_cast<std::uint32_t>(call_pc));
    const std::size_t owner_begin = upper == program.procedure_entry.begin()
        ? 0 : *std::prev(upper);
    if (!preparation_order_valid(program, owner_begin, call_pc)) return false;
    for (std::size_t step_id = 0; step_id < source.steps.size(); ++step_id) {
        const auto* index = std::get_if<h::IndexStep>(&source.steps[step_id]);
        if (!index) continue;
        bool check_at_origin = false;
        bool matched = false;
        for (std::size_t pc = owner_begin; pc < call_pc; ++pc) {
            const auto& instruction = program.code[pc];
            if (instruction.op != m::Op::check_places ||
                !same_span(instruction.origin, index->source)) continue;
            check_at_origin = true;
            if (instruction.operand >= program.place_checks.size()) return false;
            const auto& check = program.place_checks[instruction.operand];
            if (check.role != m::PlaceCheckRole::read_source ||
                check.argument_index != argument_index ||
                check.places.size() != 1 || check.origins.size() != 1 ||
                !same_span(check.origins[0], index->source) ||
                check.places[0] >= program.typed.places.size() ||
                !same_path_prefix(program.typed.places[check.places[0]],
                                  source, step_id)) continue;
            for (std::size_t before = owner_begin; before < call_pc; ++before)
                if (program.code[before].op == m::Op::branch_false ||
                    program.code[before].op == m::Op::jump) return false;
            if (!frozen_selector_valid(program, facts, owner_begin,
                                       pc, call_pc, index->index,
                                       index->source, argument_index)) return false;
            for (std::size_t after = pc + 1; after < call_pc; ++after)
                if (facts.instructions[after].writes.contains(source.root))
                    return false;
            matched = true;
            break;
        }
        if (check_at_origin && !matched) return false;
        if (!check_at_origin && index->index < program.typed.values.size()) {
            const auto* read = std::get_if<h::Read>(
                &program.typed.values[index->index].node);
            if (read && read->symbol < program.typed.symbols.size() &&
                program.typed.symbols[read->symbol].generated_preparation)
                return false;
        }
    }
    return true;
}

bool consteval_code_valid(const m::Program& program) {
    if (program.consteval_entry.size() != program.typed.consteval_functions.size()) return false;
    if (program.consteval_entry.empty()) return program.consteval_code.empty();
    if (program.consteval_entry.front() != 0) return false;
    for (std::size_t i = 0; i < program.consteval_entry.size(); ++i) {
        const auto begin = program.consteval_entry[i];
        const auto end = i + 1 < program.consteval_entry.size()
            ? program.consteval_entry[i + 1]
            : static_cast<std::uint32_t>(program.consteval_code.size());
        if (begin >= end || end > program.consteval_code.size() ||
            program.consteval_code[end - 1].op != m::Op::missing_return)
            return false;
        const auto result_type = program.typed.consteval_functions[i].result;
        for (const auto parameter : program.typed.consteval_functions[i].parameters)
            if (parameter >= program.typed.symbols.size() ||
                !program.typed.symbols[parameter].compile_time_only) return false;
        for (std::uint32_t pc = begin; pc < end; ++pc) {
            const auto& instruction = program.consteval_code[pc];
            if (instruction.origin.end < instruction.origin.begin) return false;
            switch (instruction.op) {
            case m::Op::enter_block:
                if (instruction.operand >= program.typed.blocks.size()) return false;
                for (const auto& declaration : program.typed.blocks[instruction.operand].declarations)
                    if (declaration.symbol >= program.typed.symbols.size() ||
                        !program.typed.symbols[declaration.symbol].compile_time_only ||
                        (declaration.initializer &&
                         !consteval_value_valid(program, *declaration.initializer))) return false;
                break;
            case m::Op::execute_assignment:
                if (!consteval_assignment_valid(program, instruction.operand)) return false;
                break;
            case m::Op::branch_false:
                if (!consteval_value_valid(program, instruction.operand) ||
                    instruction.target < begin || instruction.target >= end) return false;
                break;
            case m::Op::jump:
                if (instruction.target < begin || instruction.target >= end) return false;
                break;
            case m::Op::return_value:
                if (!consteval_value_valid(program, instruction.operand) ||
                    program.typed.values[instruction.operand].type != result_type) return false;
                break;
            case m::Op::missing_return:
                if (pc != end - 1) return false;
                break;
            default: return false;
            }
        }
    }
    return true;
}

[[nodiscard]] std::optional<std::int32_t> concrete_scalar_value(
    const h::Value& value) noexcept {
    if (const auto* scalar = std::get_if<h::MaterializedScalar>(&value.node))
        return scalar->value;
    const auto* literal = std::get_if<h::Integer>(&value.node);
    if (!literal) return std::nullopt;
    std::uint64_t parsed = 0;
    const auto [end, error] = std::from_chars(literal->digits.data(),
        literal->digits.data() + literal->digits.size(), parsed);
    if (error != std::errc{} ||
        end != literal->digits.data() + literal->digits.size() ||
        parsed > static_cast<std::uint64_t>(
            std::numeric_limits<std::int32_t>::max()))
        return std::nullopt;
    return static_cast<std::int32_t>(parsed);
}
} // namespace

MidVerifier::Result MidVerifier::verify(const m::Program& program) noexcept {
    try {
        if (!scope_metadata_valid(program) ||
            !std::ranges::all_of(program.place_checks,
                [&](const m::PlaceCheck& check) { return place_check_valid(program, check); }) ||
            !runtime_code_valid(program) || !consteval_code_valid(program) ||
            !selector_availability_valid(program))
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        return true;
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

MidVerifier::Result MidVerifier::verify_export(const m::Program& program) noexcept {
    auto valid = verify(program);
    if (!valid) return valid;
    auto derived_blocks = MidControlFlow::derive(program);
    if (!derived_blocks) return jh::meta::unexpected{derived_blocks.error()};
    if (program.blocks != *derived_blocks)
        return jh::meta::unexpected{CompileError::invalid_semantic_ast};
    try {
        if (!runtime_call_graph_valid(program) ||
            !call_binding_metadata_valid(program) ||
            !mid_scope_access_valid(program))
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
    if (program.typed.entry_exit != h::ExitKind::halt ||
        program.typed.procedure_exit != h::ExitKind::return_void ||
        !std::ranges::all_of(program.typed.types, [](const h::Type& type) {
            switch (type.kind) {
            case h::TypeKind::int32:
            case h::TypeKind::boolean:
            case h::TypeKind::record:
            case h::TypeKind::array:
                return true;
            }
            return false;
        }) ||
        !program.consteval_code.empty() ||
        !program.consteval_entry.empty() ||
        !program.typed.consteval_functions.empty() ||
        std::ranges::any_of(program.typed.values, [](const h::Value& value) {
            return std::holds_alternative<h::ZeroValue>(value.node) ||
                std::holds_alternative<h::ConstevalCall>(value.node);
        }) ||
        !std::ranges::all_of(program.typed.values,
            [&](const h::Value& value) {
                return normalized_value_valid(program, value);
            }) ||
        std::ranges::any_of(program.typed.symbols, [](const h::Symbol& symbol) {
            return symbol.compile_time_only;
        }) ||
        std::ranges::any_of(program.typed.procedures, [](const h::Procedure& procedure) {
            return (!procedure.parameter_modes.empty() &&
                    procedure.parameter_modes.size() != procedure.parameters.size()) ||
                std::ranges::any_of(procedure.parameter_modes, [](const h::ParameterMode mode) {
                    return mode == h::ParameterMode::into;
                });
        }) ||
        std::ranges::any_of(program.typed.statements, [](const h::Statement& statement) {
            const auto* call = std::get_if<h::Call>(&statement.node);
            return call && std::ranges::any_of(call->output_actuals,
                [](const std::optional<h::PlaceId>& actual) { return actual.has_value(); });
        }))
        return jh::meta::unexpected{CompileError::invalid_semantic_ast};
    return MidZeroWriteEliminator::verify_omissions(program);
}

MidVerifier::Result MidVerifier::verify_final_export(const m::Program& program) noexcept {
    auto verified = verify_export(program);
    if (!verified) return verified;
    if (std::ranges::any_of(program.typed.symbols,
            [](const h::Symbol& symbol) {
                return symbol.local_constant_cells.has_value();
            }))
        return jh::meta::unexpected{CompileError::invalid_semantic_ast};
    for (const auto& value : program.typed.values) {
        const auto* repeat = std::get_if<h::ConstructArrayRepeat>(&value.node);
        if (!repeat) continue;
        if (value.type >= program.typed.types.size() ||
            program.typed.types[value.type].kind != h::TypeKind::array ||
            repeat->count >= program.typed.values.size())
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        const auto& count = program.typed.values[repeat->count];
        const auto concrete = concrete_scalar_value(count);
        if (count.constant_state != h::ConstState::known ||
            count.may_trap || !concrete || *concrete <= 0 ||
            count.known_value != *concrete ||
            static_cast<std::uint32_t>(*concrete) !=
                program.typed.types[value.type].length)
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
    }
    for (const auto& value : program.typed.values) {
        const auto* binary = std::get_if<h::Binary>(&value.node);
        if (!binary || (binary->op != h::BinaryOp::divide &&
                        binary->op != h::BinaryOp::modulo)) continue;
        if (binary->left >= program.typed.values.size() ||
            binary->right >= program.typed.values.size())
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        const auto& divisor = program.typed.values[binary->right];
        const auto literal_value = concrete_scalar_value(divisor);
        bool effectful_known = false;
        if (divisor.constant_state == h::ConstState::known && divisor.may_trap) {
            const auto proven = MidScalarFacts::matches_effectful_known(
                program, binary->right);
            if (!proven) return jh::meta::unexpected{proven.error()};
            effectful_known = *proven;
        }
        if (divisor.constant_state == h::ConstState::known &&
            (!literal_value || divisor.known_value != *literal_value) &&
            !effectful_known)
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        const bool known_nonzero = (literal_value && *literal_value != 0) ||
            (effectful_known && divisor.known_value != 0);
        const bool expected_trap = program.typed.values[binary->left].may_trap ||
            divisor.may_trap || !known_nonzero;
        if (value.may_trap != expected_trap)
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
    }
    if (std::ranges::any_of(program.typed.statements,
            [](const h::Statement& statement) {
                const auto* call = std::get_if<h::Call>(&statement.node);
                return call && !call->arguments.empty();
            }))
        return jh::meta::unexpected{CompileError::invalid_semantic_ast};
    const auto facts = MidRuntimeFacts::analyze_verified_structure(program);
    if (!facts) return jh::meta::unexpected{facts.error()};
    for (std::size_t pc = 0; pc < program.code.size(); ++pc) {
        const auto& instruction = program.code[pc];
        if (instruction.op != m::Op::call) continue;
        if (instruction.operand >= program.typed.statements.size())
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        const auto* call = std::get_if<h::Call>(
            &program.typed.statements[instruction.operand].node);
        if (!call || !call->arguments.empty() ||
            call->procedure >= program.typed.procedures.size() ||
            call->bindings.size() !=
                program.typed.procedures[call->procedure].parameters.size())
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        const auto& parameters = program.typed.procedures[call->procedure].parameters;
        for (std::size_t index = 0; index < call->bindings.size(); ++index) {
            if (const auto* snapshot = std::get_if<h::SnapshotArgument>(
                    &call->bindings[index])) {
                if (snapshot->value >= program.typed.values.size())
                    return jh::meta::unexpected{CompileError::invalid_semantic_ast};
                const auto& value = program.typed.values[snapshot->value];
                if (const auto* projected = std::get_if<h::ProjectedRead>(&value.node)) {
                    const h::Place source{projected->root, projected->steps,
                        value.type, value.may_trap, value.source};
                    if (!checked_source_path_valid(program, *facts, pc, source,
                                                   call->original_argument_indices[index]))
                        return jh::meta::unexpected{CompileError::invalid_semantic_ast};
                }
                continue;
            }
            const auto* borrow = std::get_if<h::BorrowArgument>(&call->bindings[index]);
            if (!borrow) continue;
            if (borrow->source >= program.typed.places.size() ||
                parameters[index] >= program.typed.symbols.size())
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
            const auto& source = program.typed.places[borrow->source];
            const auto stability = MidCallBindingPlanner::prove_source_stable(
                program, *facts, call->procedure, parameters[index], source);
            if (!stability) return jh::meta::unexpected{stability.error()};
            if (!borrow_path_valid(program, source) ||
                !checked_source_path_valid(program, *facts, pc, source,
                                           call->original_argument_indices[index]) ||
                source.source.begin != borrow->capture.begin ||
                source.source.end != borrow->capture.end ||
                (program.typed.symbols[source.root].kind != h::SymbolKind::local &&
                 program.typed.symbols[source.root].kind != h::SymbolKind::global &&
                 program.typed.symbols[source.root].kind != h::SymbolKind::output &&
                 program.typed.symbols[source.root].kind != h::SymbolKind::input &&
                 (program.typed.symbols[source.root].kind != h::SymbolKind::parameter ||
                  !program.typed.symbols[source.root].effective_readonly)) ||
                program.typed.symbols[source.root].generated_preparation ||
                !program.typed.symbols[parameters[index]].effective_readonly ||
                !*stability)
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        }
    }
    return true;
}

} // namespace facio::compiler::implementations
