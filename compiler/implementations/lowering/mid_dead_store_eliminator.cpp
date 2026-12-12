#include "mid_dead_store_eliminator.hpp"

#include "mid_control_flow.hpp"
#include "mid_runtime_facts.hpp"
#include "mid_verifier.hpp"

#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

namespace facio::compiler::implementations {
namespace {
namespace h = domain::typed_ir;
namespace m = domain::mid_ir;
namespace sc = domain::scope;

struct BindingOwner {
    sc::OwnerKind kind;
    std::uint32_t owner;
    bool unique;
    bool generated;
};

[[nodiscard]] std::vector<std::optional<BindingOwner>>
binding_owners(const m::Program& program) {
    std::vector<std::optional<BindingOwner>> owners(
        program.typed.symbols.size());
    for (const auto& scope : program.typed.scopes)
        for (const auto symbol : scope.bindings) {
            if (symbol >= owners.size()) continue;
            if (owners[symbol]) {
                owners[symbol]->unique = false;
                owners[symbol]->generated |= scope.generated;
            } else {
                owners[symbol] = BindingOwner{
                    scope.owner_kind, scope.owner, true, scope.generated};
            }
        }
    return owners;
}

[[nodiscard]] std::optional<h::SymbolId> removable_root(
    const m::Program& program, const m::BasicBlock& block,
    const m::Instruction& instruction, const InstructionFacts& effect,
    const RootSet& live,
    const std::vector<std::optional<BindingOwner>>& owners,
    std::uint32_t pc) {
    if (instruction.op != m::Op::execute_assignment ||
        pc + 1 >= program.code.size() ||
        instruction.operand >= program.typed.statements.size() ||
        effect.may_trap || effect.may_publish || effect.may_suspend)
        return std::nullopt;
    const auto& statement = program.typed.statements[instruction.operand];
    const auto* assignment = std::get_if<h::Assign>(&statement.node);
    if (!assignment || assignment->op != h::AssignOp::replace ||
        statement.needs_dynamic_overlap_check ||
        assignment->target >= program.typed.places.size())
        return std::nullopt;
    const auto& place = program.typed.places[assignment->target];
    const auto root = place.root;
    if (!place.steps.empty() || root >= program.typed.symbols.size() ||
        program.typed.symbols[root].kind != h::SymbolKind::local ||
        root >= owners.size() || !owners[root] ||
        !owners[root]->unique || owners[root]->generated ||
        owners[root]->kind != block.owner_kind ||
        owners[root]->owner != block.owner || live.contains(root))
        return std::nullopt;
    return root;
}

[[nodiscard]] MidDeadStoreEliminator::Result pass(m::Program& program) {
    const auto owners = binding_owners(program);
    bool any_changed = false;
    for (std::size_t round = 0; round <= program.code.size(); ++round) {
        auto analyzed = MidRuntimeFacts::analyze(program);
        if (!analyzed) return jh::meta::unexpected{analyzed.error()};
        bool changed = false;
        for (std::size_t id = 0; id < program.blocks.size(); ++id) {
            const auto& block = program.blocks[id];
            RootSet live = analyzed->blocks[id].live_out;
            for (std::uint32_t pc = block.end; pc > block.begin;) {
                --pc;
                const auto& effect = analyzed->instructions[pc];
                if (removable_root(program, block, program.code[pc],
                                   effect, live, owners, pc)) {
                    program.code[pc].op = m::Op::jump;
                    program.code[pc].operand = 0;
                    program.code[pc].target = pc + 1;
                    changed = true;
                    continue;
                }
                for (const auto root : effect.defines) live.erase(root);
                live.insert(effect.reads.begin(), effect.reads.end());
            }
        }
        if (!changed) {
            auto verified = MidVerifier::verify_export(program);
            if (!verified) return verified;
            return any_changed;
        }
        any_changed = true;
        auto blocks = MidControlFlow::derive(program);
        if (!blocks) return jh::meta::unexpected{blocks.error()};
        program.blocks = std::move(*blocks);
        auto verified = MidVerifier::verify_export(program);
        if (!verified) return verified;
    }
    return jh::meta::unexpected{CompileError::program_too_large};
}
} // namespace

MidDeadStoreEliminator::Result MidDeadStoreEliminator::eliminate(
    m::Program& program) noexcept {
    try {
        return pass(program);
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

} // namespace facio::compiler::implementations
