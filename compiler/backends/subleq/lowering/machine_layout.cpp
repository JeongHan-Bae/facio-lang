#include "machine_layout.hpp"

#include "op_verifier.hpp"

#include <new>
#include <utility>

namespace facio::compiler::backends::subleq_target {
namespace {
namespace o = backends::subleq_target::op_ir;

jh::meta::expected<MachineLayout, CompileError> build_layout(const o::Program& program) {
    MachineLayout layout;
    layout.types.reserve(program.types.size());
    for (const auto& type : program.types) {
        TypeLayout item;
        switch (type.kind) {
        case o::TypeKind::int32:
        case o::TypeKind::boolean:
            item.cells = 1;
            break;
        case o::TypeKind::array: {
            if (type.element.value >= layout.types.size() || type.length == 0)
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
            item.element_stride = layout.types[type.element.value].cells;
            const auto size = static_cast<std::uint64_t>(item.element_stride) * type.length;
            if (size > max_memory_cells) return jh::meta::unexpected{CompileError::program_too_large};
            item.cells = static_cast<std::uint32_t>(size);
            break;
        }
        case o::TypeKind::record: {
            std::uint64_t size = 0;
            for (const auto& field : type.fields) {
                if (field.type.value >= layout.types.size())
                    return jh::meta::unexpected{CompileError::invalid_semantic_ast};
                item.field_offsets.push_back(static_cast<std::uint32_t>(size));
                size += layout.types[field.type.value].cells;
                if (size > max_memory_cells) return jh::meta::unexpected{CompileError::program_too_large};
            }
            item.cells = static_cast<std::uint32_t>(size);
            break;
        }
        }
        layout.types.push_back(std::move(item));
    }
    std::uint64_t next = 0;
    const auto allocate = [&](std::uint32_t count, std::uint32_t& out) -> bool {
        if (count > max_memory_cells - next) return false;
        out = static_cast<std::uint32_t>(next);
        next += count;
        return true;
    };
    for (const auto& symbol : program.symbols) {
        std::uint32_t offset = 0;
        if (!allocate(layout.types[symbol.type.value].cells, offset))
            return jh::meta::unexpected{CompileError::program_too_large};
        layout.symbols.push_back(offset);
        if (symbol.kind == o::SymbolKind::input || symbol.kind == o::SymbolKind::output) {
            layout.exports.push_back({symbol.name, offset,
                layout.types[symbol.type.value].cells,
                symbol.kind == o::SymbolKind::input ? "write" : "read"});
        }
    }
    for (auto type : program.value_types) {
        std::uint32_t offset = 0;
        if (!allocate(layout.types[type.value].cells, offset))
            return jh::meta::unexpected{CompileError::program_too_large};
        layout.values.push_back(offset);
    }
    for (auto type : program.place_types) {
        (void)type;
        std::uint32_t offset = 0;
        if (!allocate(1, offset)) return jh::meta::unexpected{CompileError::program_too_large};
        layout.places.push_back(offset);
    }
    for (auto entry : program.procedure_entry) {
        (void)entry;
        std::uint32_t offset = 0;
        if (!allocate(1, offset)) return jh::meta::unexpected{CompileError::program_too_large};
        layout.procedure_returns.push_back(offset);
    }
    if (!allocate(1, layout.zero) || !allocate(1, layout.scratch) ||
        !allocate(1, layout.trap_reason) ||
        !allocate(1, layout.trap_site))
        return jh::meta::unexpected{CompileError::program_too_large};
    layout.total_cells = static_cast<std::uint32_t>(next);
    return layout;
}
} // namespace

jh::meta::expected<MachineLayout, CompileError>
MachineLayoutBuilder::build(const o::Program& program) noexcept {
    const auto valid = facio::compiler::backends::subleq_target::OpVerifier::verify(program);
    if (!valid) return jh::meta::unexpected{valid.error()};
    try { return build_layout(program); }
    catch (const std::bad_alloc&) { return jh::meta::unexpected{CompileError::out_of_memory}; }
    catch (...) { return jh::meta::unexpected{CompileError::internal_error}; }
}

} // namespace facio::compiler::backends::subleq_target
