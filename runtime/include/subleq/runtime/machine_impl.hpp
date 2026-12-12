#pragma once

// Included by machine.hpp after the Machine declarations.

#include <algorithm>
#include <bit>
#include <limits>
#include <new>

namespace subleq::runtime {

namespace {

bool fetchable(Address address, std::size_t size) {
    return address >= 0 && size >= 3 &&
           static_cast<std::size_t>(address) <= size - 3;
}

bool in_memory(Address address, std::size_t size) {
    return address >= 0 && static_cast<std::size_t>(address) < size;
}

Cell wrapped_subtract(Cell lhs, Cell rhs) {
    return std::bit_cast<Cell>(std::bit_cast<std::uint32_t>(lhs) -
                               std::bit_cast<std::uint32_t>(rhs));
}

} // namespace

Machine::Machine(std::pmr::memory_resource* cpu_resource)
    : cpu_resource_(cpu_resource) {}

const char* status_name(Status status) noexcept {
    switch (status) {
    case Status::unloaded: return "UNLOADED";
    case Status::ready: return "READY";
    case Status::budget_exhausted: return "BUDGET_EXHAUSTED";
    case Status::yielded: return "YIELDED";
    case Status::frame_ready: return "FRAME_READY";
    case Status::waiting_input: return "WAITING_INPUT";
    case Status::output_ready: return "OUTPUT_READY";
    case Status::breakpoint: return "BREAKPOINT";
    case Status::halted: return "HALTED";
    case Status::faulted: return "FAULTED";
    }
    return "UNKNOWN";
}

const char* machine_error_name(MachineError error) noexcept {
    switch (error) {
    case MachineError::unsupported_version: return "unsupported format or ABI version";
    case MachineError::invalid_image: return "invalid memory or image length";
    case MachineError::invalid_entry_point: return "entry point cannot fetch an instruction";
    case MachineError::invalid_export: return "invalid export descriptor";
    case MachineError::invalid_input: return "invalid or incomplete input snapshot";
    case MachineError::invalid_diagnostic: return "invalid language diagnostic ABI state";
    case MachineError::input_version_exhausted: return "input version exhausted";
    case MachineError::no_program: return "no program loaded";
    case MachineError::not_resumable: return "machine is not resumable";
    case MachineError::input_required: return "input event required";
    case MachineError::invalid_program_counter: return "invalid program counter";
    case MachineError::invalid_operand: return "invalid operand address";
    case MachineError::invalid_branch: return "invalid branch target";
    case MachineError::program_trap: return "program trap";
    case MachineError::out_of_memory: return "out of memory";
    case MachineError::internal_error: return "internal machine error";
    case MachineError::invalid_budget: return "instruction budget exceeds call limit";
    case MachineError::resource_limit_exceeded: return "program metadata exceeds resource limit";
    }
    return "unknown machine error";
}

jh::meta::expected<bool, MachineError> Machine::load(const ProgramImage& program) noexcept {
    if (program.format != format_version || program.abi != abi_version) {
        status_ = Status::faulted;
        return jh::meta::unexpected{MachineError::unsupported_version};
    } else if (program.memory_cells < 3 || program.memory_cells > max_memory_cells ||
               program.image.size() > program.memory_cells) {
        status_ = Status::faulted;
        return jh::meta::unexpected{MachineError::invalid_image};
    } else if (program.entry_point > program.memory_cells - 3) {
        status_ = Status::faulted;
        return jh::meta::unexpected{MachineError::invalid_entry_point};
    } else if (program.exports.size() > max_export_bindings ||
               program.source_sites.size() > max_source_sites) {
        status_ = Status::faulted;
        return jh::meta::unexpected{MachineError::resource_limit_exceeded};
    } else {
        if (program.diagnostic &&
            (program.diagnostic->reason_address >= program.memory_cells ||
             program.diagnostic->site_address >= program.memory_cells ||
             program.diagnostic->reason_address == program.diagnostic->site_address ||
             program.source_sites.empty())) {
            status_ = Status::faulted;
            return jh::meta::unexpected{MachineError::invalid_diagnostic};
        }
        for (const auto& site : program.source_sites)
            if (site.end < site.begin) {
                status_ = Status::faulted;
                return jh::meta::unexpected{MachineError::invalid_diagnostic};
            }
        std::uint32_t total_export_cells = 0;
        for (const auto& item : program.exports) {
            if (item.length == 0 || item.address >= program.memory_cells ||
                item.length > program.memory_cells - item.address ||
                (item.access != "read" && item.access != "write") || item.type != "i32") {
                status_ = Status::faulted;
                return jh::meta::unexpected{MachineError::invalid_export};
            }
            if (item.length > max_memory_cells - total_export_cells) {
                status_ = Status::faulted;
                return jh::meta::unexpected{MachineError::resource_limit_exceeded};
            }
            total_export_cells += item.length;
        }
    }
    try {
        ProgramImage copy = program;
        // A fixed resource has one lease. Release an old image before acquiring
        // the new logical length; Reset never takes this path.
        memory_ = jh::runtime_arr<std::uint32_t, CpuAllocator>{};
        jh::runtime_arr<std::uint32_t, CpuAllocator> next(
            program.memory_cells, CpuAllocator{cpu_resource_});
        for (std::size_t index = 0; index < program.image.size(); ++index)
            next[index] = std::bit_cast<std::uint32_t>(program.image[index]);
        initial_ = std::move(copy);
        memory_ = std::move(next);
    } catch (const std::bad_alloc&) {
        status_ = Status::faulted;
        return jh::meta::unexpected{MachineError::out_of_memory};
    } catch (...) {
        status_ = Status::faulted;
        return jh::meta::unexpected{MachineError::internal_error};
    }
    pc_ = static_cast<Address>(program.entry_point);
    cycles_ = 0;
    status_ = Status::ready;
    pending_inputs_.clear();
    pending_input_version_ = 0;
    latched_input_version_ = 0;
    started_ = false;
    published_frame_.reset();
    language_trap_.reset();
    return true;
}

jh::meta::expected<bool, MachineError> Machine::reset() noexcept {
    if (initial_.memory_cells == 0 || memory_.size() != initial_.memory_cells) {
        return jh::meta::unexpected{MachineError::no_program};
    }
    std::fill(memory_.begin(), memory_.end(), std::uint32_t{0});
    for (std::size_t index = 0; index < initial_.image.size(); ++index)
        memory_[index] = std::bit_cast<std::uint32_t>(initial_.image[index]);
    pc_ = static_cast<Address>(initial_.entry_point);
    cycles_ = 0;
    status_ = Status::ready;
    pending_inputs_.clear();
    pending_input_version_ = 0;
    latched_input_version_ = 0;
    started_ = false;
    published_frame_.reset();
    language_trap_.reset();
    return true;
}

jh::meta::expected<bool, MachineError> Machine::submit_inputs(const FrameSnapshot& inputs) noexcept {
    if (status_ == Status::unloaded) return jh::meta::unexpected{MachineError::no_program};
    if (status_ == Status::halted || status_ == Status::faulted)
        return jh::meta::unexpected{MachineError::not_resumable};
    if (pending_input_version_ == std::numeric_limits<std::uint64_t>::max())
        return jh::meta::unexpected{MachineError::input_version_exhausted};
    std::size_t required = 0;
    for (const auto& item : initial_.exports)
        if (item.access == "write") ++required;
    if (inputs.size() != required) return jh::meta::unexpected{MachineError::invalid_input};
    for (const auto& item : initial_.exports) {
        if (item.access != "write") continue;
        std::size_t matching = 0;
        for (const auto& input : inputs)
            if (input.name == item.name) {
                if (input.values.size() != item.length)
                    return jh::meta::unexpected{MachineError::invalid_input};
                ++matching;
            }
        if (matching != 1) return jh::meta::unexpected{MachineError::invalid_input};
    }
    try {
        FrameSnapshot copy = inputs;
        pending_inputs_ = std::move(copy);
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{MachineError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{MachineError::internal_error};
    }
    ++pending_input_version_;
    return true;
}

void Machine::latch_pending_inputs() noexcept {
    if (pending_input_version_ == latched_input_version_) return;
    for (const auto& item : initial_.exports) {
        if (item.access != "write") continue;
        for (const auto& input : pending_inputs_)
            if (input.name == item.name) {
                for (std::size_t index = 0; index < input.values.size(); ++index)
                    memory_[item.address + index] =
                        std::bit_cast<std::uint32_t>(input.values[index]);
                break;
            }
    }
    latched_input_version_ = pending_input_version_;
}

jh::meta::expected<bool, MachineError> Machine::publish_frame() noexcept {
    try {
        FrameSnapshot frame;
        for (const auto& item : initial_.exports) {
            if (item.access != "read") continue;
            auto& output = frame.emplace_back();
            output.name = item.name;
            output.values.reserve(item.length);
            for (std::size_t index = 0; index < item.length; ++index)
                output.values.push_back(std::bit_cast<Cell>(memory_[item.address + index]));
        }
        published_frame_ = std::make_shared<const FrameSnapshot>(std::move(frame));
        return true;
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{MachineError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{MachineError::internal_error};
    }
}

jh::meta::expected<RunResult, MachineError> Machine::run(std::uint32_t instruction_budget) noexcept {
    if (status_ == Status::unloaded || status_ == Status::halted || status_ == Status::faulted) {
        return jh::meta::unexpected{MachineError::not_resumable};
    }
    if (instruction_budget > max_instruction_budget)
        return jh::meta::unexpected{MachineError::invalid_budget};
    if (instruction_budget == 0) return RunResult{status_, 0};
    if (status_ == Status::waiting_input && pending_input_version_ == latched_input_version_) {
        return jh::meta::unexpected{MachineError::input_required};
    }
    if (!started_ || status_ == Status::frame_ready || status_ == Status::waiting_input)
        latch_pending_inputs();
    started_ = true;
    status_ = Status::ready;
    for (std::uint32_t executed = 0; executed < instruction_budget; ++executed) {
        if (!fetchable(pc_, memory_.size())) {
            status_ = Status::faulted;
            return jh::meta::unexpected{MachineError::invalid_program_counter};
        }
        const auto a = std::bit_cast<Cell>(memory_[static_cast<std::size_t>(pc_)]);
        const auto b = std::bit_cast<Cell>(memory_[static_cast<std::size_t>(pc_) + 1]);
        const auto c = std::bit_cast<Cell>(memory_[static_cast<std::size_t>(pc_) + 2]);
        if (!in_memory(a, memory_.size()) || !in_memory(b, memory_.size())) {
            status_ = Status::faulted;
            return jh::meta::unexpected{MachineError::invalid_operand};
        }
        const Cell value = wrapped_subtract(std::bit_cast<Cell>(memory_[b]),
                                            std::bit_cast<Cell>(memory_[a]));
        const bool branch = value <= 0;
        if (branch && (c < static_cast<Address>(ControlTarget::program_trap) ||
                       (c >= 0 && !fetchable(c, memory_.size())))) {
            status_ = Status::faulted;
            return jh::meta::unexpected{MachineError::invalid_branch};
        }
        memory_[b] = std::bit_cast<std::uint32_t>(value);
        ++cycles_;
        if (!branch) {
            pc_ += 3;
            continue;
        }
        if (c >= 0) {
            pc_ = c;
            continue;
        }
        if (c == static_cast<Address>(ControlTarget::halt)) {
            status_ = Status::halted;
        } else if (c == static_cast<Address>(ControlTarget::program_trap)) {
            status_ = Status::faulted;
            if (initial_.diagnostic) {
                const auto raw_reason = std::bit_cast<Cell>(
                    memory_[initial_.diagnostic->reason_address]);
                const auto raw_site = std::bit_cast<Cell>(
                    memory_[initial_.diagnostic->site_address]);
                if (raw_reason < static_cast<Cell>(LanguageTrapReason::explicit_trap) ||
                    raw_reason > static_cast<Cell>(LanguageTrapReason::division_by_zero) ||
                    raw_site < 0 || static_cast<std::size_t>(raw_site) >= initial_.source_sites.size())
                    return jh::meta::unexpected{MachineError::invalid_diagnostic};
                language_trap_ = LanguageTrap{static_cast<LanguageTrapReason>(raw_reason),
                                              static_cast<std::uint32_t>(raw_site),
                                              initial_.source_sites[static_cast<std::size_t>(raw_site)]};
            }
            return jh::meta::unexpected{MachineError::program_trap};
        } else {
            pc_ += 3;
            switch (static_cast<ControlTarget>(c)) {
            case ControlTarget::yield: status_ = Status::yielded; break;
            case ControlTarget::wait_input:
                if (pending_input_version_ != latched_input_version_) {
                    latch_pending_inputs();
                    status_ = Status::ready;
                    continue;
                }
                status_ = Status::waiting_input;
                break;
            case ControlTarget::present: {
                const auto published = publish_frame();
                if (!published) {
                    status_ = Status::faulted;
                    return jh::meta::unexpected{published.error()};
                }
                status_ = Status::frame_ready;
                break;
            }
            case ControlTarget::breakpoint: status_ = Status::breakpoint; break;
            case ControlTarget::output_event: status_ = Status::output_ready; break;
            default: break;
            }
        }
        return RunResult{status_, executed + 1};
    }
    status_ = Status::budget_exhausted;
    return RunResult{status_, instruction_budget};
}

} // namespace subleq::runtime
