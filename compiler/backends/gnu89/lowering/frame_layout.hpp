#pragma once

#include "../../../domain/mid_ir/program.hpp"
#include <facio/compiler/language.hpp>

#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

namespace facio::compiler::backends::gnu89_target {

struct ObjectSlot {
    domain::scope::ScopeId scope;
    domain::typed_ir::SymbolId symbol;
    std::uint64_t offset;
    std::uint64_t cells;
};

struct OwnerFrame {
    bool reachable = false;
    std::uint64_t cells = 0;
    std::uint64_t base = 0;
    std::optional<std::uint64_t> return_slot;
};

struct FrameLayout {
    std::uint64_t persistent_cells = 0;
    std::uint64_t work_cells = 0;
    std::uint64_t total_object_cells = 0;
    std::uint64_t scratch_cells = 0;
    std::uint64_t place_cells = 0;
    std::uint64_t formal_binding_cells = 0;
    std::uint64_t return_cells = 0;
    std::uint64_t pending_input_cells = 0;
    std::uint64_t published_output_cells = 0;
    std::uint64_t published_staging_cells = 0;
    std::uint64_t transfer_cells = 0;
    std::uint64_t control_cells = 0;
    std::uint64_t total_state_cells = 0;
    std::uint64_t work_start = 0;
    std::uint64_t scratch_start = 0;
    std::uint64_t place_start = 0;
    std::uint64_t formal_binding_start = 0;
    std::uint64_t return_start = 0;
    std::uint64_t pending_input_start = 0;
    std::uint64_t pending_input_alternate_start = 0;
    std::uint64_t published_output_start = 0;
    std::uint64_t published_staging_start = 0;
    std::uint64_t transfer_start = 0;
    std::uint64_t control_start = 0;
    std::vector<std::uint64_t> type_cells;
    std::vector<ObjectSlot> global_slots;
    std::vector<std::uint64_t> scope_peaks;
    std::vector<std::uint64_t> scope_offsets;
    std::vector<ObjectSlot> slots;
    std::vector<std::optional<std::uint64_t>> formal_binding_slots;
    // Index zero is the entry owner; procedure p is at index p + 1.
    std::vector<OwnerFrame> owners;
};

class StaticFrameLayout {
public:
    using Result = jh::meta::expected<FrameLayout, CompileError>;
    [[nodiscard]] static Result plan(const domain::mid_ir::Program& program,
                                     std::uint64_t max_object_cells,
                                     std::uint64_t max_state_cells =
                                         std::numeric_limits<std::uint32_t>::max()) noexcept;
};

} // namespace facio::compiler::backends::gnu89_target
