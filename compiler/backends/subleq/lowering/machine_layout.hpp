#pragma once

#include "../op_ir/program.hpp"
#include "../symbolic/program.hpp"
#include <facio/compiler/compiler.hpp>

#include <cstdint>
#include <optional>
#include <vector>

namespace facio::compiler::backends::subleq_target {

struct TypeLayout {
    std::uint32_t cells = 0;
    std::uint32_t element_stride = 0;
    std::vector<std::uint32_t> field_offsets;
};

// All offsets refer to the data section. The assembler adds the final code
// length after macro expansion, so these offsets never become stale when code
// size changes.
struct MachineLayout {
    std::vector<TypeLayout> types;
    std::vector<std::uint32_t> symbols;
    std::vector<std::optional<std::uint32_t>> formal_binding_addresses;
    std::vector<std::uint32_t> values;
    std::vector<std::uint32_t> places;
    std::vector<std::uint32_t> procedure_returns;
    std::uint32_t zero = 0;
    std::uint32_t scratch = 0;
    std::uint32_t trap_reason = 0;
    std::uint32_t trap_site = 0;
    std::uint32_t total_cells = 0;
    std::vector<backends::subleq_target::symbolic::SymbolicExport> exports;
};

class MachineLayoutBuilder {
public:
    [[nodiscard]] static jh::meta::expected<MachineLayout, CompileError>
    build(const backends::subleq_target::op_ir::Program& program) noexcept;
};

} // namespace facio::compiler::backends::subleq_target
