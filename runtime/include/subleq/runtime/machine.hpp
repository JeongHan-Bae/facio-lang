#pragma once

#include <subleq/machine.hpp>
#include <subleq/runtime/memory_view.hpp>
#include <jh/meta>
#include <jh/runtime_arr>

#include <cstdint>
#include <memory>
#include <memory_resource>
#include <optional>
#include <string>
#include <vector>

namespace subleq::runtime {

enum class Status {
    unloaded,
    ready,
    budget_exhausted,
    yielded,
    frame_ready,
    waiting_input,
    output_ready,
    breakpoint,
    halted,
    faulted,
};

struct RunResult {
    Status status;
    std::uint32_t instructions;
};

struct ExportValue {
    std::string name;
    std::vector<Cell> values;
    bool operator==(const ExportValue&) const = default;
};

using FrameSnapshot = std::vector<ExportValue>;

struct LanguageTrap {
    LanguageTrapReason reason;
    std::uint32_t source_site_id;
    SourceSite source;
    bool operator==(const LanguageTrap&) const = default;
};

enum class MachineError {
    unsupported_version,
    invalid_image,
    invalid_entry_point,
    invalid_export,
    invalid_input,
    invalid_diagnostic,
    input_version_exhausted,
    no_program,
    not_resumable,
    input_required,
    invalid_program_counter,
    invalid_operand,
    invalid_branch,
    program_trap,
    out_of_memory,
    internal_error,
    invalid_budget,
    resource_limit_exceeded,
};

[[nodiscard]] const char* machine_error_name(MachineError error) noexcept;

[[nodiscard]] const char* status_name(Status status) noexcept;

class Machine {
public:
    explicit Machine(std::pmr::memory_resource* cpu_resource =
                     std::pmr::get_default_resource());
    [[nodiscard]] jh::meta::expected<bool, MachineError> load(const ProgramImage& program) noexcept;
    [[nodiscard]] jh::meta::expected<RunResult, MachineError> run(std::uint32_t instruction_budget) noexcept;
    [[nodiscard]] jh::meta::expected<bool, MachineError> reset() noexcept;
    [[nodiscard]] jh::meta::expected<bool, MachineError> submit_inputs(const FrameSnapshot& inputs) noexcept;

    [[nodiscard]] MemoryView memory() const noexcept {
        return {memory_.data(), memory_.size()};
    }
    [[nodiscard]] const std::uint32_t* memory_data() const noexcept { return memory_.data(); }
    [[nodiscard]] Address pc() const noexcept { return pc_; }
    [[nodiscard]] std::uint64_t cycles() const noexcept { return cycles_; }
    [[nodiscard]] Status status() const noexcept { return status_; }
    [[nodiscard]] std::uint64_t latched_input_version() const noexcept { return latched_input_version_; }
    [[nodiscard]] std::uint64_t pending_input_version() const noexcept { return pending_input_version_; }
    [[nodiscard]] std::shared_ptr<const FrameSnapshot> published_frame() const noexcept {
        return published_frame_;
    }
    [[nodiscard]] std::optional<LanguageTrap> language_trap() const noexcept { return language_trap_; }

private:
    using CpuAllocator = std::pmr::polymorphic_allocator<std::uint32_t>;
    std::pmr::memory_resource* cpu_resource_;
    ProgramImage initial_;
    jh::runtime_arr<std::uint32_t, CpuAllocator> memory_;
    Address pc_ = 0;
    std::uint64_t cycles_ = 0;
    Status status_ = Status::unloaded;
    FrameSnapshot pending_inputs_;
    std::uint64_t pending_input_version_ = 0;
    std::uint64_t latched_input_version_ = 0;
    bool started_ = false;
    std::shared_ptr<const FrameSnapshot> published_frame_;
    std::optional<LanguageTrap> language_trap_;

    void latch_pending_inputs() noexcept;
    [[nodiscard]] jh::meta::expected<bool, MachineError> publish_frame() noexcept;
};

} // namespace subleq::runtime

#include <subleq/runtime/machine_impl.hpp>
