#include <subleq/runtime/machine.hpp>
#include "json_program.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using subleq::runtime::Machine;
using subleq::runtime::MachineError;
using subleq::runtime::Status;

nlohmann::json snapshot(const Machine& machine, std::string_view name,
                        std::optional<MachineError> error = std::nullopt) {
    nlohmann::json frame = nullptr;
    if (const auto published = machine.published_frame()) {
        frame = nlohmann::json::array();
        for (const auto& item : *published)
            frame.push_back({{"name", item.name}, {"values", item.values}});
    }
    nlohmann::json trap = nullptr;
    if (const auto info = machine.language_trap())
        trap = {{"reason", static_cast<int>(info->reason)},
                {"site", info->source_site_id},
                {"begin", info->source.begin}, {"end", info->source.end}};
    return {{"point", name}, {"status", static_cast<int>(machine.status())},
            {"error", error ? nlohmann::json(static_cast<int>(*error)) : nlohmann::json(nullptr)},
            {"pc", machine.pc()},
            {"cycles_low", static_cast<std::uint32_t>(machine.cycles())},
            {"cycles_high", static_cast<std::uint32_t>(machine.cycles() >> 32)},
            {"pending_low", static_cast<std::uint32_t>(machine.pending_input_version())},
            {"pending_high", static_cast<std::uint32_t>(machine.pending_input_version() >> 32)},
            {"latched_low", static_cast<std::uint32_t>(machine.latched_input_version())},
            {"latched_high", static_cast<std::uint32_t>(machine.latched_input_version() >> 32)},
            {"memory", machine.memory().copy()}, {"frame", frame}, {"trap", trap}};
}

std::optional<MachineError> event(Machine& machine) {
    for (std::size_t i = 0; i < 100'000; ++i) {
        const auto result = machine.run(100'000);
        if (!result) return result.error();
        if (result->status != Status::budget_exhausted) return std::nullopt;
    }
    throw std::runtime_error("Fibonacci did not reach an event");
}

nlohmann::json case_trace(const subleq::ProgramImage& image, subleq::Cell input,
                          bool submit_newer) {
    Machine machine;
    if (!machine.load(image) || !machine.submit_inputs({{"n", {input}}}))
        throw std::runtime_error("cannot initialize Native Fibonacci case");
    nlohmann::json trace = nlohmann::json::array();
    trace.push_back(snapshot(machine, "entry"));
    const auto first = machine.run(7);
    if (!first || first->status != Status::budget_exhausted)
        throw std::runtime_error("seven instructions did not stop inside Fibonacci");
    trace.push_back(snapshot(machine, "budget7"));
    if (submit_newer) {
        if (!machine.submit_inputs({{"n", {2}}}))
            throw std::runtime_error("cannot submit pending version");
        trace.push_back(snapshot(machine, "pending"));
    }
    const auto reached = event(machine);
    trace.push_back(snapshot(machine, input < 0 ? "trap" : "present", reached));
    if (input < 0) {
        const auto repeated = machine.run(1);
        trace.push_back(snapshot(machine, "trap_again",
                                 repeated ? std::nullopt : std::optional{repeated.error()}));
        return trace;
    }
    const auto zero = machine.run(0);
    if (!zero || zero->status != Status::frame_ready)
        throw std::runtime_error("run(0) changed Native frame event");
    trace.push_back(snapshot(machine, "present_zero"));
    const auto halted = event(machine);
    if (halted || machine.status() != Status::halted)
        throw std::runtime_error("Native Fibonacci did not halt");
    trace.push_back(snapshot(machine, "halt"));
    const auto repeated = machine.run(1);
    trace.push_back(snapshot(machine, "halt_again",
                             repeated ? std::nullopt : std::optional{repeated.error()}));
    return trace;
}
} // namespace

int main() {
    try {
        std::ifstream input(FIB_BDD_FIB_IMAGE);
        if (!input) throw std::runtime_error("cannot open suite Program Image");
        const auto image = subleq::runtime::adapters::read_program(input);
        nlohmann::json result = nlohmann::json::array();
        result.push_back({{"n", 2}, {"trace", case_trace(image, 2, false)}});
        result.push_back({{"n", 187}, {"trace", case_trace(image, 187, true)}});
        result.push_back({{"n", -1}, {"trace", case_trace(image, -1, false)}});
        std::cout << result.dump() << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Native snapshot error: " << error.what() << '\n';
        return 1;
    }
}
