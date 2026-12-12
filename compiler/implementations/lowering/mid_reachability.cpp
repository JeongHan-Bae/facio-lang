#include "mid_reachability.hpp"

#include "mid_verifier.hpp"

#include <cstdint>
#include <new>
#include <stack>
#include <utility>
#include <vector>

namespace facio::compiler::implementations {
namespace {
namespace m = domain::mid_ir;
namespace sc = domain::scope;

[[nodiscard]] MidReachability::Result walk(const m::Program& program) {
    auto valid = MidVerifier::verify_export(program);
    if (!valid) return jh::meta::unexpected{valid.error()};
    MidReachabilityReport report;
    report.blocks.resize(program.blocks.size());
    report.instructions.resize(program.code.size());
    report.procedures.resize(program.typed.procedures.size());
    std::vector<m::BlockId> block_at(program.code.size());
    for (m::BlockId id = 0; id < program.blocks.size(); ++id)
        for (std::uint32_t pc = program.blocks[id].begin;
             pc < program.blocks[id].end; ++pc)
            block_at[pc] = id;
    std::vector<m::BlockId> storage;
    storage.reserve(program.blocks.size());
    std::stack<m::BlockId, std::vector<m::BlockId>> pending(
        std::move(storage));
    pending.push(block_at[program.entry]);
    while (!pending.empty()) {
        const auto id = pending.top();
        pending.pop();
        if (id >= program.blocks.size() || report.blocks[id]) continue;
        report.blocks[id] = 1;
        const auto& block = program.blocks[id];
        if (block.owner_kind == sc::OwnerKind::procedure)
            report.procedures[block.owner] = 1;
        for (std::uint32_t pc = block.begin; pc < block.end; ++pc)
            report.instructions[pc] = 1;
        for (const auto& edge : block.successors)
            pending.push(edge.target);
        if (block.call_target) pending.push(*block.call_target);
    }
    return report;
}
} // namespace

MidReachability::Result MidReachability::analyze(
    const m::Program& program) noexcept {
    try {
        return walk(program);
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

} // namespace facio::compiler::implementations
