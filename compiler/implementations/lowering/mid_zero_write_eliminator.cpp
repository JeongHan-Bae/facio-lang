#include "mid_zero_write_eliminator.hpp"

#include "mid_runtime_facts.hpp"
#include "mid_verifier.hpp"

#include <cstdint>
#include <new>
#include <stack>
#include <utility>
#include <vector>

namespace facio::compiler::implementations {
namespace {
namespace h = domain::typed_ir;
namespace m = domain::mid_ir;
namespace sc = domain::scope;

[[nodiscard]] bool safe_from(const m::Program& program,
                             const RuntimeFacts& facts,
                             std::uint32_t entry_pc,
                             h::SymbolId root) {
    std::vector<std::uint32_t> storage;
    storage.reserve(program.code.size());
    std::stack<std::uint32_t, std::vector<std::uint32_t>> pending(
        std::move(storage));
    std::vector<bool> visited(program.code.size());
    pending.push(entry_pc);
    const auto enqueue = [&](std::uint32_t pc) {
        if (pc < program.code.size() && !visited[pc]) pending.push(pc);
    };
    while (!pending.empty()) {
        const auto pc = pending.top();
        pending.pop();
        if (visited[pc]) continue;
        visited[pc] = true;
        const auto& effect = facts.instructions[pc];
        // An instruction reads its operands before committing a definition.
        if (effect.reads.contains(root)) return false;
        if (effect.defines.contains(root)) continue;
        const auto& instruction = program.code[pc];
        switch (instruction.op) {
        case m::Op::branch_false:
            enqueue(instruction.target);
            enqueue(pc + 1);
            break;
        case m::Op::jump:
            enqueue(instruction.target);
            break;
        case m::Op::return_void:
        case m::Op::return_value:
        case m::Op::missing_return:
        case m::Op::halt:
        case m::Op::trap:
            break;
        default:
            enqueue(pc + 1);
            break;
        }
    }
    return true;
}

[[nodiscard]] MidZeroWriteEliminator::Result pass(m::Program& program) {
    auto facts = MidRuntimeFacts::analyze(program);
    if (!facts) return jh::meta::unexpected{facts.error()};
    std::vector<std::uint32_t> binding_counts(program.typed.symbols.size());
    for (const auto& scope : program.typed.scopes)
        for (const auto symbol : scope.bindings)
            if (symbol < binding_counts.size()) ++binding_counts[symbol];
    for (sc::ScopeId scope_id = 0; scope_id < program.typed.scopes.size();
         ++scope_id) {
        auto& scope = program.typed.scopes[scope_id];
        if (scope.generated) continue;
        for (auto& plan : scope.initializations) {
            if (plan.initializer || plan.omit_default_zero ||
                plan.symbol >= program.typed.symbols.size() ||
                program.typed.symbols[plan.symbol].kind !=
                    h::SymbolKind::local ||
                binding_counts[plan.symbol] != 1)
                continue;
            bool found_entry = false;
            bool safe = true;
            for (std::uint32_t pc = 0; pc < program.code.size(); ++pc) {
                if (program.code[pc].op != m::Op::enter_block ||
                    !program.code_scopes[pc] ||
                    *program.code_scopes[pc] != scope_id)
                    continue;
                found_entry = true;
                if (!safe_from(program, *facts, pc, plan.symbol)) {
                    safe = false;
                    break;
                }
            }
            if (found_entry && safe) plan.omit_default_zero = true;
        }
    }
    return MidVerifier::verify_export(program);
}

[[nodiscard]] MidZeroWriteEliminator::Result check_omissions(
    const m::Program& program) {
    bool has_omission = false;
    for (const auto& scope : program.typed.scopes)
        for (const auto& plan : scope.initializations)
            has_omission |= plan.omit_default_zero;
    if (!has_omission) return true;
    auto facts = MidRuntimeFacts::analyze_verified_structure(program);
    if (!facts) return jh::meta::unexpected{facts.error()};
    std::vector<std::uint32_t> binding_counts(program.typed.symbols.size());
    for (const auto& scope : program.typed.scopes)
        for (const auto symbol : scope.bindings)
            if (symbol < binding_counts.size()) ++binding_counts[symbol];
    for (sc::ScopeId scope_id = 0; scope_id < program.typed.scopes.size();
         ++scope_id) {
        const auto& scope = program.typed.scopes[scope_id];
        for (const auto& plan : scope.initializations) {
            if (!plan.omit_default_zero) continue;
            if (scope.generated || plan.initializer ||
                plan.symbol >= binding_counts.size() ||
                binding_counts[plan.symbol] != 1 ||
                program.typed.symbols[plan.symbol].kind !=
                    h::SymbolKind::local)
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
            bool found_entry = false;
            for (std::uint32_t pc = 0; pc < program.code.size(); ++pc) {
                if (program.code[pc].op != m::Op::enter_block ||
                    !program.code_scopes[pc] ||
                    *program.code_scopes[pc] != scope_id)
                    continue;
                found_entry = true;
                if (!safe_from(program, *facts, pc, plan.symbol))
                    return jh::meta::unexpected{CompileError::invalid_semantic_ast};
            }
            if (!found_entry)
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        }
    }
    return true;
}
} // namespace

MidZeroWriteEliminator::Result MidZeroWriteEliminator::eliminate(
    m::Program& program) noexcept {
    try {
        return pass(program);
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

MidZeroWriteEliminator::Result MidZeroWriteEliminator::verify_omissions(
    const m::Program& program) noexcept {
    try {
        return check_omissions(program);
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

} // namespace facio::compiler::implementations
