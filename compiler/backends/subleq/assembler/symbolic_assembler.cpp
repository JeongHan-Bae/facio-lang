#include "symbolic_assembler.hpp"

#include <limits>
#include <new>
#include <utility>

namespace facio::compiler::backends::subleq_target {
namespace {
namespace t = backends::subleq_target::symbolic;

bool resolve(const t::WordReference& ref, std::uint32_t code_count,
             std::uint32_t data_count, bool operand_address, Cell& result) noexcept {
    switch (ref.kind) {
    case t::ReferenceKind::literal:
        if (operand_address || ref.literal > static_cast<Cell>(ControlTarget::halt) ||
            ref.literal < static_cast<Cell>(ControlTarget::program_trap)) return false;
        result = ref.literal;
        return true;
    case t::ReferenceKind::code:
        if (operand_address || ref.index >= code_count) return false;
        result = static_cast<Cell>(ref.index * 3);
        return true;
    case t::ReferenceKind::instruction_cell:
        if (ref.index >= code_count || ref.component > 2) return false;
        result = static_cast<Cell>(ref.index * 3 + ref.component);
        return true;
    case t::ReferenceKind::data:
        if (ref.index >= data_count) return false;
        result = static_cast<Cell>(code_count * 3 + ref.index);
        return true;
    }
    return false;
}
} // namespace

jh::meta::expected<ProgramImage, CompileError>
SymbolicAssembler::assemble(const t::SymbolicProgram& source) noexcept {
    if (source.instructions.empty()) return jh::meta::unexpected{CompileError::empty_assembly};
    const auto code_count = source.instructions.size();
    const auto data_count = source.data.size();
    if (code_count > max_memory_cells / 3 ||
        data_count > max_memory_cells - code_count * 3 ||
        source.exports.size() > max_export_bindings ||
        source.source_sites.size() > max_source_sites)
        return jh::meta::unexpected{CompileError::program_too_large};
    if (source.entry_instruction >= code_count)
        return jh::meta::unexpected{CompileError::invalid_semantic_ast};
    if (source.diagnostic_data_cells && source.source_sites.empty())
        return jh::meta::unexpected{CompileError::invalid_semantic_ast};
    for (const auto& site : source.source_sites)
        if (site.end < site.begin)
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
    try {
        ProgramImage image;
        image.memory_cells = static_cast<std::uint32_t>(code_count * 3 + data_count);
        image.entry_point = source.entry_instruction * 3;
        image.image.reserve(image.memory_cells);
        const auto n_code = static_cast<std::uint32_t>(code_count);
        const auto n_data = static_cast<std::uint32_t>(data_count);
        for (const auto& instruction : source.instructions) {
            Cell a = 0, b = 0, c = 0;
            if (!resolve(instruction.a, n_code, n_data, true, a) ||
                !resolve(instruction.b, n_code, n_data, true, b) ||
                !resolve(instruction.c, n_code, n_data, false, c))
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
            if (instruction.c.kind == t::ReferenceKind::data ||
                instruction.c.kind == t::ReferenceKind::instruction_cell)
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
            image.image.insert(image.image.end(), {a, b, c});
        }
        image.image.insert(image.image.end(), source.data.begin(), source.data.end());
        image.source_sites = source.source_sites;
        if (source.diagnostic_data_cells) {
            const auto reason = source.diagnostic_data_cells->reason_address;
            const auto site = source.diagnostic_data_cells->site_address;
            if (reason >= n_data || site >= n_data || reason == site)
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
            image.diagnostic = DiagnosticDescriptor{n_code * 3 + reason, n_code * 3 + site};
        }
        if (!source.source_sites.empty() || !source.source_procedures.empty() ||
            !source.source_calls.empty()) {
            subleq::SourceCallMetadata metadata;
            for (const auto& procedure : source.source_procedures) {
                if (procedure.entry_instruction >= n_code ||
                    procedure.return_data_cell >= n_data ||
                    (!metadata.procedures.empty() &&
                     procedure.entry_instruction <=
                         source.source_procedures[metadata.procedures.size() - 1]
                             .entry_instruction))
                    return jh::meta::unexpected{CompileError::invalid_semantic_ast};
                metadata.procedures.push_back({procedure.entry_instruction * 3,
                    n_code * 3 + procedure.return_data_cell,
                    procedure.source_id, procedure.source_name});
            }
            for (const auto& call : source.source_calls) {
                if (call.continuation_instruction >= n_code ||
                    call.caller_owner > metadata.procedures.size() ||
                    call.callee_owner == 0 ||
                    call.callee_owner > metadata.procedures.size() ||
                    call.source_site_id >= source.source_sites.size())
                    return jh::meta::unexpected{CompileError::invalid_semantic_ast};
                metadata.calls.push_back({call.continuation_instruction * 3,
                    call.caller_owner, call.callee_owner, call.source_site_id});
            }
            image.source_calls = std::move(metadata);
        }
        for (const auto& relocation : source.data_relocations) {
            Cell address = 0;
            if (relocation.cell >= n_data || relocation.address.kind == t::ReferenceKind::literal ||
                !resolve(relocation.address, n_code, n_data, false, address))
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
            image.image[code_count * 3 + relocation.cell] = address;
        }
        std::uint32_t total_export_cells = 0;
        for (const auto& item : source.exports) {
            if (item.length == 0 || item.first_data_cell >= n_data ||
                item.length > n_data - item.first_data_cell ||
                (item.access != "read" && item.access != "write"))
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
            if (item.length > max_memory_cells - total_export_cells)
                return jh::meta::unexpected{CompileError::program_too_large};
            total_export_cells += item.length;
            image.exports.push_back(ExportDescriptor{item.name,
                static_cast<std::uint32_t>(code_count * 3 + item.first_data_cell),
                item.length, "i32", item.access});
        }
        return image;
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

} // namespace facio::compiler::backends::subleq_target
