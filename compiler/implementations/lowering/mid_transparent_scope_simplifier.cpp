#include "mid_transparent_scope_simplifier.hpp"

#include "mid_control_flow.hpp"
#include "mid_verifier.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <new>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

namespace facio::compiler::implementations {
namespace {
namespace m = domain::mid_ir;
namespace sc = domain::scope;
constexpr std::uint32_t absent = std::numeric_limits<std::uint32_t>::max();

template<class T>
[[nodiscard]] bool map_id(T& id, const std::vector<std::uint32_t>& map) {
    if (id >= map.size() || map[id] == absent) return false;
    id = map[id];
    return true;
}

[[nodiscard]] MidTransparentScopeSimplifier::Result compress_scopes(m::Program& program) {
    auto valid = MidVerifier::verify_export(program);
    if (!valid) return jh::meta::unexpected{valid.error()};
    if (program.code.size() >= absent || program.typed.scopes.size() >= absent)
        return jh::meta::unexpected{CompileError::program_too_large};

    std::vector<std::uint8_t> transparent(program.typed.scopes.size());
    for (sc::ScopeId id = 0; id < program.typed.scopes.size(); ++id) {
        const auto& scope = program.typed.scopes[id];
        transparent[id] = scope.kind == sc::ScopeKind::block &&
            scope.parent.has_value() && !scope.generated &&
            scope.bindings.empty() && scope.initializations.empty() &&
            scope.generated_bindings.empty();
    }
    if (std::ranges::none_of(transparent, [](std::uint8_t value) {
            return value != 0;
        })) return true;

    std::vector<std::uint8_t> skip(program.code.size());
    for (std::uint32_t pc = 0; pc < program.code.size(); ++pc) {
        const auto scope = program.code_scopes[pc];
        if (scope && transparent[*scope] &&
            program.code[pc].op == m::Op::enter_block &&
            program.typed.scopes[*scope].block == program.code[pc].operand)
            skip[pc] = 1;
    }
    std::vector<std::uint32_t> pc_map(program.code.size(), absent);
    std::vector<m::Instruction> code;
    std::vector<std::optional<sc::ScopeId>> code_scopes;
    code.reserve(program.code.size());
    code_scopes.reserve(program.code.size());
    for (std::uint32_t pc = 0; pc < program.code.size(); ++pc) {
        if (skip[pc]) continue;
        pc_map[pc] = static_cast<std::uint32_t>(code.size());
        code.push_back(program.code[pc]);
        code_scopes.push_back(program.code_scopes[pc]);
    }
    for (std::size_t pc = pc_map.size(); pc-- > 0;)
        if (skip[pc]) {
            if (pc + 1 >= pc_map.size() || pc_map[pc + 1] == absent)
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
            pc_map[pc] = pc_map[pc + 1];
        }
    if (!map_id(program.entry, pc_map))
        return jh::meta::unexpected{CompileError::invalid_semantic_ast};
    for (auto& entry : program.procedure_entry)
        if (!map_id(entry, pc_map))
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
    for (auto& instruction : code)
        if ((instruction.op == m::Op::jump ||
             instruction.op == m::Op::branch_false) &&
            !map_id(instruction.target, pc_map))
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};

    std::vector<std::uint32_t> scope_map(program.typed.scopes.size(), absent);
    std::vector<sc::Scope> scopes;
    scopes.reserve(program.typed.scopes.size());
    for (sc::ScopeId id = 0; id < program.typed.scopes.size(); ++id) {
        if (transparent[id]) {
            const auto parent = program.typed.scopes[id].parent;
            if (!parent || *parent >= id || scope_map[*parent] == absent)
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
            scope_map[id] = scope_map[*parent];
            continue;
        }
        scope_map[id] = static_cast<std::uint32_t>(scopes.size());
        scopes.push_back(std::move(program.typed.scopes[id]));
    }
    for (auto& scope : scopes) {
        if (scope.parent && !map_id(*scope.parent, scope_map))
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        scope.children.clear();
        for (auto& binding : scope.generated_bindings)
            if (!map_id(binding.caller_scope, scope_map) ||
                !map_id(binding.preparation_scope, scope_map))
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
    }
    for (sc::ScopeId id = 0; id < scopes.size(); ++id)
        if (scopes[id].parent) scopes[*scopes[id].parent].children.push_back(id);
    for (auto& scope : code_scopes)
        if (scope && !map_id(*scope, scope_map))
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
    for (auto& scope : program.typed.block_scopes) {
        if (!scope) continue;
        if (*scope >= transparent.size())
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        if (transparent[*scope]) scope.reset();
        else if (!map_id(*scope, scope_map))
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
    }
    const auto remap_scopes = [&](auto& ids) {
        return std::ranges::all_of(ids, [&](auto& id) {
            return !id || map_id(*id, scope_map);
        });
    };
    if (!remap_scopes(program.typed.statement_scopes) ||
        !remap_scopes(program.typed.statement_header_scopes) ||
        !remap_scopes(program.typed.statement_iteration_scopes))
        return jh::meta::unexpected{CompileError::invalid_semantic_ast};

    program.code = std::move(code);
    program.code_scopes = std::move(code_scopes);
    program.typed.scopes = std::move(scopes);
    auto blocks = MidControlFlow::derive(program);
    if (!blocks) return jh::meta::unexpected{blocks.error()};
    program.blocks = std::move(*blocks);
    valid = MidVerifier::verify_export(program);
    if (!valid) return jh::meta::unexpected{valid.error()};
    return true;
}
} // namespace

MidTransparentScopeSimplifier::Result
MidTransparentScopeSimplifier::simplify(m::Program& program) noexcept {
    try {
        return compress_scopes(program);
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

} // namespace facio::compiler::implementations
