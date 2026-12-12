#include "mid_control_flow.hpp"

#include <algorithm>
#include <limits>
#include <new>
#include <ranges>
#include <utility>

namespace facio::compiler::implementations {
namespace {
namespace m = domain::mid_ir;
namespace sc = domain::scope;

template<class T>
jh::meta::expected<T, CompileError> invalid() {
    return jh::meta::unexpected{CompileError::invalid_semantic_ast};
}

[[nodiscard]] bool splits_after(m::Op op) noexcept {
    switch (op) {
    case m::Op::branch_false:
    case m::Op::jump:
    case m::Op::call:
    case m::Op::return_void:
    case m::Op::return_value:
    case m::Op::missing_return:
    case m::Op::halt:
    case m::Op::trap:
    case m::Op::present:
    case m::Op::yield:
    case m::Op::wait_input:
        return true;
    default: return false;
    }
}

[[nodiscard]] std::uint32_t owner_of(const m::Program& program,
                                      std::uint32_t pc) {
    const auto next = std::ranges::upper_bound(program.procedure_entry, pc);
    return static_cast<std::uint32_t>(next - program.procedure_entry.begin());
}

[[nodiscard]] std::vector<sc::ScopeId> ancestry(
    const m::Program& program, std::optional<sc::ScopeId> id) {
    std::vector<sc::ScopeId> path;
    while (id) {
        path.push_back(*id);
        id = program.typed.scopes[*id].parent;
    }
    return path;
}

[[nodiscard]] m::ControlEdge make_edge(const m::Program& program,
                                       m::BlockId target,
                                       std::optional<sc::ScopeId> from,
                                       std::optional<sc::ScopeId> to) {
    auto old_path = ancestry(program, from);
    auto new_path = ancestry(program, to);
    while (!old_path.empty() && !new_path.empty() &&
           old_path.back() == new_path.back()) {
        old_path.pop_back();
        new_path.pop_back();
    }
    std::ranges::reverse(new_path);
    return {target, std::move(old_path), std::move(new_path)};
}
} // namespace

MidControlFlow::Result MidControlFlow::derive(const m::Program& program) noexcept {
    try {
        const auto count = program.code.size();
        if (count == 0 || count > std::numeric_limits<std::uint32_t>::max() ||
            program.code_scopes.size() != count ||
            program.procedure_entry.size() != program.typed.procedures.size() ||
            (!program.procedure_entry.empty() &&
             (program.procedure_entry.front() == 0 ||
              program.procedure_entry.back() >= count)) ||
            !std::ranges::is_sorted(program.procedure_entry))
            return invalid<std::vector<m::BasicBlock>>();
        for (std::size_t i = 1; i < program.procedure_entry.size(); ++i)
            if (program.procedure_entry[i - 1] == program.procedure_entry[i])
                return invalid<std::vector<m::BasicBlock>>();

        std::vector<bool> leader(count);
        leader[0] = true;
        for (const auto entry : program.procedure_entry) leader[entry] = true;
        for (std::uint32_t pc = 0; pc < count; ++pc) {
            if (program.code_scopes[pc] &&
                *program.code_scopes[pc] >= program.typed.scopes.size())
                return invalid<std::vector<m::BasicBlock>>();
            if (pc > 0 && program.code_scopes[pc] != program.code_scopes[pc - 1])
                leader[pc] = true;
            const auto& instruction = program.code[pc];
            if ((instruction.op == m::Op::branch_false || instruction.op == m::Op::jump)) {
                if (instruction.target >= count ||
                    owner_of(program, pc) != owner_of(program, instruction.target))
                    return invalid<std::vector<m::BasicBlock>>();
                leader[instruction.target] = true;
            }
            if (splits_after(instruction.op) && pc + 1 < count)
                leader[pc + 1] = true;
        }

        std::vector<m::BasicBlock> blocks;
        std::vector<m::BlockId> block_at(count);
        for (std::uint32_t pc = 0; pc < count;) {
            const auto begin = pc;
            const auto id = static_cast<m::BlockId>(blocks.size());
            do { block_at[pc++] = id; } while (pc < count && !leader[pc]);
            const auto encoded_owner = owner_of(program, begin);
            const auto owner_kind = encoded_owner == 0
                ? sc::OwnerKind::entry : sc::OwnerKind::procedure;
            const auto owner = encoded_owner == 0 ? 0 : encoded_owner - 1;
            blocks.push_back({begin, pc, program.code_scopes[begin],
                              owner_kind, owner, {}, std::nullopt, std::nullopt});
        }

        for (auto& block : blocks) {
            const auto last_pc = block.end - 1;
            const auto& tail = program.code[last_pc];
            const auto add_edge = [&](std::uint32_t target) -> bool {
                if (target >= count ||
                    owner_of(program, last_pc) != owner_of(program, target))
                    return false;
                const auto target_id = block_at[target];
                if (!std::ranges::any_of(block.successors,
                        [&](const m::ControlEdge& edge) { return edge.target == target_id; })) {
                    auto edge = make_edge(program, target_id,
                        block.scope, blocks[target_id].scope);
                    const auto destination_scope = blocks[target_id].scope;
                    if (destination_scope &&
                        std::ranges::find(edge.entered, *destination_scope) !=
                            edge.entered.end()) {
                        const auto& destination = program.typed.scopes[*destination_scope];
                        if (destination.block &&
                            (program.code[target].op != m::Op::enter_block ||
                             program.code[target].operand != *destination.block))
                            return false;
                    }
                    block.successors.push_back(std::move(edge));
                }
                return true;
            };
            switch (tail.op) {
            case m::Op::branch_false:
                if (!add_edge(tail.target) || !add_edge(block.end))
                    return invalid<std::vector<m::BasicBlock>>();
                break;
            case m::Op::jump:
                if (!add_edge(tail.target))
                    return invalid<std::vector<m::BasicBlock>>();
                break;
            case m::Op::call: {
                if (tail.operand >= program.typed.statements.size())
                    return invalid<std::vector<m::BasicBlock>>();
                const auto* call = std::get_if<domain::typed_ir::Call>(
                    &program.typed.statements[tail.operand].node);
                if (!call || call->procedure >= program.procedure_entry.size() ||
                    !add_edge(block.end))
                    return invalid<std::vector<m::BasicBlock>>();
                block.call_target = block_at[program.procedure_entry[call->procedure]];
                block.resume_pc = block.end;
                break;
            }
            case m::Op::present:
            case m::Op::yield:
            case m::Op::wait_input:
                if (!add_edge(block.end))
                    return invalid<std::vector<m::BasicBlock>>();
                block.resume_pc = block.end;
                break;
            case m::Op::return_void:
            case m::Op::return_value:
            case m::Op::missing_return:
            case m::Op::halt:
            case m::Op::trap:
                break;
            default:
                if (block.end < count &&
                    owner_of(program, last_pc) == owner_of(program, block.end) &&
                    !add_edge(block.end))
                    return invalid<std::vector<m::BasicBlock>>();
                break;
            }
        }
        return blocks;
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

} // namespace facio::compiler::implementations
