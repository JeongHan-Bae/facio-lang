#include "mid_runtime_code_pruner.hpp"

#include "mid_control_flow.hpp"
#include "mid_reachability.hpp"
#include "mid_verifier.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <new>
#include <optional>
#include <ranges>
#include <utility>
#include <variant>
#include <vector>

namespace facio::compiler::implementations {
namespace {
namespace h = domain::typed_ir;
namespace m = domain::mid_ir;
namespace sc = domain::scope;
constexpr std::uint32_t absent = std::numeric_limits<std::uint32_t>::max();

template<class T>
[[nodiscard]] bool map_id(T& id, const std::vector<std::uint32_t>& mapping) {
    if (id >= mapping.size() || mapping[id] == absent) return false;
    id = mapping[id];
    return true;
}

template<class T>
void map_optional(std::optional<T>& id,
                  const std::vector<std::uint32_t>& mapping) {
    if (id && !map_id(*id, mapping)) id.reset();
}

[[nodiscard]] MidRuntimeCodePruner::Result compact_runtime(m::Program& program) {
    auto reachability = MidReachability::analyze(program);
    if (!reachability) return jh::meta::unexpected{reachability.error()};
    const auto& live = *reachability;
    if (program.code.size() >= absent || program.typed.procedures.size() >= absent ||
        program.typed.scopes.size() >= absent || program.place_checks.size() >= absent)
        return jh::meta::unexpected{CompileError::program_too_large};

    std::vector<std::uint32_t> pc_map(program.code.size(), absent);
    std::vector<m::Instruction> code;
    std::vector<std::optional<sc::ScopeId>> code_scopes;
    code.reserve(program.code.size());
    code_scopes.reserve(program.code_scopes.size());
    for (std::uint32_t pc = 0; pc < program.code.size(); ++pc) {
        if (!live.instructions[pc]) continue;
        pc_map[pc] = static_cast<std::uint32_t>(code.size());
        code.push_back(program.code[pc]);
        code_scopes.push_back(program.code_scopes[pc]);
    }
    if (!map_id(program.entry, pc_map))
        return jh::meta::unexpected{CompileError::invalid_semantic_ast};
    for (auto& instruction : code)
        if ((instruction.op == m::Op::jump || instruction.op == m::Op::branch_false) &&
            !map_id(instruction.target, pc_map))
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};

    std::vector<std::uint32_t> procedure_map(program.typed.procedures.size(), absent);
    std::vector<h::Procedure> procedures;
    std::vector<std::uint32_t> entries;
    procedures.reserve(program.typed.procedures.size());
    entries.reserve(program.procedure_entry.size());
    for (h::ProcedureId id = 0; id < program.typed.procedures.size(); ++id) {
        if (!live.procedures[id]) continue;
        auto entry = program.procedure_entry[id];
        if (!map_id(entry, pc_map))
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        procedure_map[id] = static_cast<std::uint32_t>(procedures.size());
        procedures.push_back(std::move(program.typed.procedures[id]));
        entries.push_back(entry);
    }
    std::vector<std::uint8_t> mapped_call(program.typed.statements.size());
    for (const auto& instruction : code) {
        if (instruction.op != m::Op::call) continue;
        if (instruction.operand >= program.typed.statements.size())
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        if (mapped_call[instruction.operand]) continue;
        auto* call = std::get_if<h::Call>(
            &program.typed.statements[instruction.operand].node);
        if (!call || !map_id(call->procedure, procedure_map))
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        mapped_call[instruction.operand] = 1;
    }

    std::vector<std::uint32_t> check_map(program.place_checks.size(), absent);
    std::vector<m::PlaceCheck> checks;
    checks.reserve(program.place_checks.size());
    for (auto& instruction : code) {
        if (instruction.op != m::Op::check_places) continue;
        if (instruction.operand >= check_map.size())
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        if (check_map[instruction.operand] == absent) {
            check_map[instruction.operand] = static_cast<std::uint32_t>(checks.size());
            checks.push_back(std::move(program.place_checks[instruction.operand]));
        }
        instruction.operand = check_map[instruction.operand];
    }

    std::vector<std::uint8_t> scope_live(program.typed.scopes.size());
    for (const auto scope : code_scopes) {
        auto current = scope;
        while (current) {
            if (*current >= scope_live.size())
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
            if (scope_live[*current]) break;
            scope_live[*current] = 1;
            current = program.typed.scopes[*current].parent;
        }
    }
    std::vector<std::uint32_t> scope_map(scope_live.size(), absent);
    std::vector<sc::Scope> scopes;
    scopes.reserve(scope_live.size());
    for (sc::ScopeId id = 0; id < scope_live.size(); ++id) {
        if (!scope_live[id]) continue;
        scope_map[id] = static_cast<std::uint32_t>(scopes.size());
        scopes.push_back(std::move(program.typed.scopes[id]));
    }
    for (auto& scope : scopes) {
        if (scope.parent && !map_id(*scope.parent, scope_map))
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        std::erase_if(scope.children, [&](sc::ScopeId child) {
            return child >= scope_map.size() || scope_map[child] == absent;
        });
        for (auto& child : scope.children)
            if (!map_id(child, scope_map))
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        if (scope.owner_kind == sc::OwnerKind::procedure &&
            !map_id(scope.owner, procedure_map))
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        for (auto& binding : scope.generated_bindings)
            if (!map_id(binding.caller_scope, scope_map) ||
                !map_id(binding.preparation_scope, scope_map))
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
    }
    for (auto& id : code_scopes)
        if (id && !map_id(*id, scope_map))
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
    for (auto& id : program.typed.block_scopes) map_optional(id, scope_map);
    for (auto& id : program.typed.statement_scopes) map_optional(id, scope_map);
    for (auto& id : program.typed.statement_header_scopes) map_optional(id, scope_map);
    for (auto& id : program.typed.statement_iteration_scopes) map_optional(id, scope_map);

    program.code = std::move(code);
    program.code_scopes = std::move(code_scopes);
    program.typed.procedures = std::move(procedures);
    program.procedure_entry = std::move(entries);
    program.typed.scopes = std::move(scopes);
    program.place_checks = std::move(checks);
    auto blocks = MidControlFlow::derive(program);
    if (!blocks) return jh::meta::unexpected{blocks.error()};
    program.blocks = std::move(*blocks);
    auto valid = MidVerifier::verify_export(program);
    if (!valid) return jh::meta::unexpected{valid.error()};
    return true;
}
} // namespace

MidRuntimeCodePruner::Result MidRuntimeCodePruner::prune(m::Program& program) noexcept {
    try {
        return compact_runtime(program);
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

} // namespace facio::compiler::implementations
