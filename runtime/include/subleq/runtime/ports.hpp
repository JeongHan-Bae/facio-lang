#pragma once

#include <subleq/runtime/machine.hpp>

#include <concepts>
#include <cstdint>
#include <memory>
#include <optional>

namespace subleq::runtime::ports {

template <class T>
concept ProgramLoader = requires(T& loader, const ProgramImage& image) {
    { loader.load(image) } noexcept -> std::same_as<jh::meta::expected<bool, MachineError>>;
    { loader.reset() } noexcept -> std::same_as<jh::meta::expected<bool, MachineError>>;
};

template <class T>
concept Executor = requires(T& executor, std::uint32_t budget) {
    { executor.run(budget) } noexcept -> std::same_as<jh::meta::expected<RunResult, MachineError>>;
    { executor.status() } noexcept -> std::same_as<Status>;
    { executor.pc() } noexcept -> std::same_as<Address>;
    { executor.cycles() } noexcept -> std::same_as<std::uint64_t>;
    { executor.memory() } noexcept -> std::same_as<MemoryView>;
    { executor.memory_data() } noexcept -> std::same_as<const std::uint32_t*>;
};

template <class T>
concept HostExchange = requires(T& host, const FrameSnapshot& input) {
    { host.submit_inputs(input) } noexcept -> std::same_as<jh::meta::expected<bool, MachineError>>;
    { host.published_frame() } noexcept -> std::same_as<std::shared_ptr<const FrameSnapshot>>;
    { host.language_trap() } noexcept -> std::same_as<std::optional<LanguageTrap>>;
    { host.latched_input_version() } noexcept -> std::same_as<std::uint64_t>;
    { host.pending_input_version() } noexcept -> std::same_as<std::uint64_t>;
};

template <ProgramLoader Loader, Executor Execution, HostExchange Host>
struct RuntimeComposition {
    Loader& loader;
    Execution& executor;
    Host& host;
};

} // namespace subleq::runtime::ports
