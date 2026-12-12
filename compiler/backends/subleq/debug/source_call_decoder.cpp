#include "source_call_decoder.hpp"

#include <algorithm>
#include <bit>
#include <new>
#include <ranges>
#include <utility>

namespace facio::compiler::backends::subleq_target {
namespace {
template<class T>
jh::meta::expected<T, SourceCallDecodeError> fail(SourceCallDecodeError error) {
    return jh::meta::unexpected{error};
}
} // namespace

SourceCallDecoder::Result SourceCallDecoder::decode(
    const subleq::ProgramImage& image,
    std::span<const std::uint32_t> memory,
    subleq::Address fault_pc) noexcept {
    try {
        if (!image.source_calls)
            return fail<std::vector<SourceCallFrame>>(
                SourceCallDecodeError::missing_metadata);
        if (fault_pc < 0 || static_cast<std::size_t>(fault_pc) >= memory.size() ||
            fault_pc % 3 != 0)
            return fail<std::vector<SourceCallFrame>>(
                SourceCallDecodeError::invalid_memory);
        const auto& debug = *image.source_calls;
        for (std::size_t id = 0; id < debug.procedures.size(); ++id) {
            const auto& procedure = debug.procedures[id];
            if (procedure.entry_point % 3 != 0 ||
                procedure.entry_point >= memory.size() ||
                procedure.return_address_cell >= memory.size() ||
                (id && debug.procedures[id - 1].entry_point >=
                    procedure.entry_point))
                return fail<std::vector<SourceCallFrame>>(
                    SourceCallDecodeError::invalid_metadata);
        }
        for (const auto& call : debug.calls)
            if (call.continuation_point % 3 != 0 ||
                call.continuation_point >= memory.size() ||
                call.caller_owner > debug.procedures.size() ||
                call.callee_owner == 0 ||
                call.callee_owner > debug.procedures.size() ||
                call.source_site_id >= image.source_sites.size())
                return fail<std::vector<SourceCallFrame>>(
                    SourceCallDecodeError::invalid_metadata);
        const auto next = std::ranges::upper_bound(debug.procedures,
            static_cast<std::uint32_t>(fault_pc), {},
            &subleq::SourceProcedureDescriptor::entry_point);
        auto owner = static_cast<std::uint32_t>(
            next - debug.procedures.begin());
        std::vector<bool> visited(debug.procedures.size() + 1);
        std::vector<SourceCallFrame> reversed;
        while (owner) {
            if (owner > debug.procedures.size() || visited[owner])
                return fail<std::vector<SourceCallFrame>>(
                    SourceCallDecodeError::cyclic_path);
            visited[owner] = true;
            const auto& procedure = debug.procedures[owner - 1];
            const auto continuation = std::bit_cast<subleq::Cell>(
                memory[procedure.return_address_cell]);
            if (continuation < 0)
                return fail<std::vector<SourceCallFrame>>(
                    SourceCallDecodeError::unknown_continuation);
            const subleq::SourceCallDescriptor* chosen = nullptr;
            for (const auto& call : debug.calls)
                if (call.callee_owner == owner &&
                    call.continuation_point ==
                        static_cast<std::uint32_t>(continuation)) {
                    if (chosen)
                        return fail<std::vector<SourceCallFrame>>(
                            SourceCallDecodeError::invalid_metadata);
                    chosen = &call;
                }
            if (!chosen)
                return fail<std::vector<SourceCallFrame>>(
                    SourceCallDecodeError::unknown_continuation);
            if (procedure.source_id)
                reversed.push_back({procedure.source_id,
                    procedure.source_name,
                    image.source_sites[chosen->source_site_id]});
            owner = chosen->caller_owner;
        }
        reversed.push_back({std::nullopt, "", {0, 0}});
        std::ranges::reverse(reversed);
        return reversed;
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{SourceCallDecodeError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{SourceCallDecodeError::internal_error};
    }
}

} // namespace facio::compiler::backends::subleq_target
