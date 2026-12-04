#pragma once

#include <subleq/runtime/ports.hpp>
#include <subleq/runtime/cpu_storage_resource.hpp>

#include <emscripten/emscripten.h>

#include <cstdint>
#include <cstdlib>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace {
// Static WASM data storage outlives every exported call. A local stack array
// would expire whenever vm_load_full returns while Machine keeps its pointer.
std::uint32_t cpu_storage[subleq::max_memory_cells]{};
subleq::runtime::CpuStorageResource cpu_resource{cpu_storage, subleq::max_memory_cells};
subleq::runtime::Machine machine{&cpu_resource};
subleq::runtime::ports::RuntimeComposition<subleq::runtime::Machine,
    subleq::runtime::Machine, subleq::runtime::Machine> composition{machine, machine, machine};
std::vector<subleq::ExportDescriptor> bridge_exports;
int last_error = 0;
}

extern "C" {

[[nodiscard]] EMSCRIPTEN_KEEPALIVE void* vm_alloc(std::uint32_t bytes) noexcept {
    last_error = 0;
    if (bytes > subleq::max_import_buffer_bytes) {
        last_error = static_cast<int>(subleq::runtime::MachineError::out_of_memory) + 1;
        return nullptr;
    }
    void* pointer = std::malloc(bytes);
    if (bytes != 0 && pointer == nullptr)
        last_error = static_cast<int>(subleq::runtime::MachineError::out_of_memory) + 1;
    return pointer;
}

EMSCRIPTEN_KEEPALIVE void vm_free(void* pointer) noexcept {
    std::free(pointer);
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE int vm_load_full(const std::int32_t* image, std::uint32_t length,
                                      std::uint32_t memory_cells, std::uint32_t entry_point,
                                      const std::uint32_t* export_words, std::uint32_t export_count,
                                      const std::uint32_t* source_words, std::uint32_t source_count,
                                      std::uint32_t has_diagnostic, std::uint32_t reason_address,
                                      std::uint32_t site_address) noexcept {
    last_error = 0;
    bridge_exports.clear();
    if (export_count > subleq::max_export_bindings ||
        source_count > subleq::max_source_sites) {
        last_error = static_cast<int>(subleq::runtime::MachineError::resource_limit_exceeded) + 1;
        return -1;
    }
    if ((length != 0 && image == nullptr) || length > memory_cells ||
        memory_cells > subleq::max_memory_cells ||
        export_count > memory_cells ||
        (export_count != 0 && export_words == nullptr) ||
        (source_count != 0 && source_words == nullptr) || has_diagnostic > 1) {
        last_error = static_cast<int>(subleq::runtime::MachineError::invalid_image) + 1;
        return -1;
    }
    try {
        subleq::ProgramImage program;
        program.memory_cells = memory_cells;
        program.entry_point = entry_point;
        if (length != 0) program.image.assign(image, image + length);
        for (std::uint32_t i = 0; i < export_count; ++i) {
            const auto address = export_words[3 * i];
            const auto count = export_words[3 * i + 1];
            const auto access = export_words[3 * i + 2];
            if (access > 1) {
                last_error = static_cast<int>(subleq::runtime::MachineError::invalid_export) + 1;
                return -1;
            }
            program.exports.push_back({std::to_string(i), address, count, "i32",
                                       access == 0 ? "read" : "write"});
        }
        for (std::uint32_t i = 0; i < source_count; ++i)
            program.source_sites.push_back({source_words[2 * i], source_words[2 * i + 1]});
        if (has_diagnostic)
            program.diagnostic = subleq::DiagnosticDescriptor{reason_address, site_address};
        const auto result = composition.loader.load(program);
        if (!result) {
            bridge_exports.clear();
            last_error = static_cast<int>(result.error()) + 1;
            return -1;
        }
        if (composition.executor.memory_data() != cpu_storage) {
            bridge_exports.clear();
            last_error = static_cast<int>(subleq::runtime::MachineError::internal_error) + 1;
            return -1;
        }
        bridge_exports = std::move(program.exports);
        return 0;
    } catch (const std::bad_alloc&) {
        last_error = static_cast<int>(subleq::runtime::MachineError::out_of_memory) + 1;
    } catch (...) {
        last_error = static_cast<int>(subleq::runtime::MachineError::internal_error) + 1;
    }
    return -1;
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE int vm_load(const std::int32_t* image, std::uint32_t length,
                                 std::uint32_t memory_cells, std::uint32_t entry_point) noexcept {
    return vm_load_full(image, length, memory_cells, entry_point, nullptr, 0,
                        nullptr, 0, 0, 0, 0);
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE int vm_submit_inputs(const std::int32_t* cells,
                                          std::uint32_t length) noexcept {
    last_error = 0;
    if (length != 0 && cells == nullptr) {
        last_error = static_cast<int>(subleq::runtime::MachineError::invalid_input) + 1;
        return -1;
    }
    try {
        std::uint64_t required = 0;
        for (const auto& item : bridge_exports)
            if (item.access == "write") required += item.length;
        if (required != length) {
            last_error = static_cast<int>(subleq::runtime::MachineError::invalid_input) + 1;
            return -1;
        }
        subleq::runtime::FrameSnapshot inputs;
        std::uint32_t offset = 0;
        for (const auto& item : bridge_exports) {
            if (item.access != "write") continue;
            subleq::runtime::ExportValue value;
            value.name = item.name;
            value.values.assign(cells + offset, cells + offset + item.length);
            inputs.push_back(std::move(value));
            offset += item.length;
        }
        const auto result = composition.host.submit_inputs(inputs);
        if (!result) {
            last_error = static_cast<int>(result.error()) + 1;
            return -1;
        }
        return 0;
    } catch (const std::bad_alloc&) {
        last_error = static_cast<int>(subleq::runtime::MachineError::out_of_memory) + 1;
    } catch (...) {
        last_error = static_cast<int>(subleq::runtime::MachineError::internal_error) + 1;
    }
    return -1;
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE int vm_run(std::uint32_t budget) noexcept {
    last_error = 0;
    const auto result = composition.executor.run(budget);
    if (!result) {
        last_error = static_cast<int>(result.error()) + 1;
        return -1;
    }
    return static_cast<int>(result->status);
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE int vm_reset() noexcept {
    last_error = 0;
    const auto* before = composition.executor.memory_data();
    const auto allocations = cpu_resource.allocations();
    const auto result = composition.loader.reset();
    if (!result) {
        last_error = static_cast<int>(result.error()) + 1;
        return -1;
    }
    if (before != cpu_storage || composition.executor.memory_data() != before ||
        cpu_resource.allocations() != allocations) {
        last_error = static_cast<int>(subleq::runtime::MachineError::internal_error) + 1;
        return -1;
    }
    return 0;
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE std::uint32_t vm_cpu_storage_address() noexcept {
    return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(cpu_storage));
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE std::uint32_t vm_max_memory_cells() noexcept {
    return subleq::max_memory_cells;
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE std::uint32_t vm_max_export_bindings() noexcept {
    return subleq::max_export_bindings;
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE std::uint32_t vm_max_source_sites() noexcept {
    return subleq::max_source_sites;
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE std::uint32_t vm_max_instruction_budget() noexcept {
    return subleq::max_instruction_budget;
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE std::uint32_t vm_max_import_buffer_bytes() noexcept {
    return subleq::max_import_buffer_bytes;
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE std::uint32_t vm_cpu_memory_address() noexcept {
    return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(composition.executor.memory_data()));
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE std::uint32_t vm_cpu_allocations() noexcept {
    return static_cast<std::uint32_t>(cpu_resource.allocations());
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE std::uint32_t vm_cpu_deallocations() noexcept {
    return static_cast<std::uint32_t>(cpu_resource.deallocations());
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE int vm_status() noexcept {
    return static_cast<int>(composition.executor.status());
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE int vm_last_error() noexcept {
    return last_error;
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE int vm_pc() noexcept {
    return composition.executor.pc();
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE std::uint32_t vm_cycles_low() noexcept {
    return static_cast<std::uint32_t>(composition.executor.cycles());
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE std::uint32_t vm_cycles_high() noexcept {
    return static_cast<std::uint32_t>(composition.executor.cycles() >> 32);
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE std::uint32_t vm_latched_version_low() noexcept {
    return static_cast<std::uint32_t>(composition.host.latched_input_version());
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE std::uint32_t vm_latched_version_high() noexcept {
    return static_cast<std::uint32_t>(composition.host.latched_input_version() >> 32);
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE std::uint32_t vm_pending_version_low() noexcept {
    return static_cast<std::uint32_t>(composition.host.pending_input_version());
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE std::uint32_t vm_pending_version_high() noexcept {
    return static_cast<std::uint32_t>(composition.host.pending_input_version() >> 32);
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE std::uint32_t vm_memory_cells() noexcept {
    return static_cast<std::uint32_t>(composition.executor.memory().size());
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE std::int32_t vm_memory_at(std::uint32_t address) noexcept {
    return address < composition.executor.memory().size() ? composition.executor.memory()[address] : 0;
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE std::uint32_t vm_frame_count() noexcept {
    const auto frame = composition.host.published_frame();
    return frame ? static_cast<std::uint32_t>(frame->size()) : 0;
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE std::uint32_t vm_frame_length(std::uint32_t output_index) noexcept {
    const auto frame = composition.host.published_frame();
    return frame && output_index < frame->size()
        ? static_cast<std::uint32_t>((*frame)[output_index].values.size()) : 0;
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE std::int32_t vm_frame_at(std::uint32_t output_index,
                                              std::uint32_t cell_index) noexcept {
    const auto frame = composition.host.published_frame();
    return frame && output_index < frame->size() &&
           cell_index < (*frame)[output_index].values.size()
        ? (*frame)[output_index].values[cell_index] : 0;
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE int vm_has_trap() noexcept {
    return composition.host.language_trap().has_value() ? 1 : 0;
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE int vm_trap_reason() noexcept {
    const auto trap = composition.host.language_trap();
    return trap ? static_cast<int>(trap->reason) : 0;
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE std::uint32_t vm_trap_site() noexcept {
    const auto trap = composition.host.language_trap();
    return trap ? trap->source_site_id : 0;
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE std::uint32_t vm_trap_begin() noexcept {
    const auto trap = composition.host.language_trap();
    return trap ? trap->source.begin : 0;
}

[[nodiscard]] EMSCRIPTEN_KEEPALIVE std::uint32_t vm_trap_end() noexcept {
    const auto trap = composition.host.language_trap();
    return trap ? trap->source.end : 0;
}

} // extern "C"
