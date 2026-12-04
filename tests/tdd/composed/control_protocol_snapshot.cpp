#include <subleq/runtime/machine.hpp>
#include "json_program.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <fstream>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string_view>

namespace {
using subleq::runtime::Machine;
using subleq::runtime::MachineError;
using subleq::runtime::Status;

nlohmann::json snapshot(const Machine& machine, std::string_view point,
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
    return {{"point", point}, {"status", static_cast<int>(machine.status())},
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

void submit(Machine& machine, subleq::Cell value) {
    if (!machine.submit_inputs({{"direction", {value}}}))
        throw std::runtime_error("Native control input rejected");
}

void event(Machine& machine, Status expected) {
    for (std::size_t call = 0; call < 100'000; ++call) {
        const auto result = machine.run(100'000);
        if (!result) throw std::runtime_error("Native control execution failed");
        if (result->status == Status::budget_exhausted) continue;
        if (result->status != expected) throw std::runtime_error("Native control event differs");
        return;
    }
    throw std::runtime_error("Native control event budget exceeded");
}

void one_instruction(Machine& machine) {
    const auto result = machine.run(1);
    if (!result || result->status != Status::budget_exhausted || result->instructions != 1)
        throw std::runtime_error("Native control one-instruction cut differs");
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    try {
        std::ifstream input(argv[1]);
        if (!input) throw std::runtime_error("cannot open control Program Image");
        const auto image = subleq::runtime::adapters::read_program(input);
        Machine machine;
        if (!machine.load(image)) throw std::runtime_error("Native control image rejected");
        submit(machine, 1);
        nlohmann::json trace = nlohmann::json::array();
        trace.push_back(snapshot(machine, "entry"));
        event(machine, Status::frame_ready);
        trace.push_back(snapshot(machine, "first_present"));
        submit(machine, 2);
        trace.push_back(snapshot(machine, "after_first_submit"));
        event(machine, Status::yielded);
        trace.push_back(snapshot(machine, "yield"));
        submit(machine, 3);
        trace.push_back(snapshot(machine, "after_yield_submit"));
        one_instruction(machine);
        trace.push_back(snapshot(machine, "yield_resume_one"));
        event(machine, Status::frame_ready);
        trace.push_back(snapshot(machine, "second_present"));
        event(machine, Status::waiting_input);
        trace.push_back(snapshot(machine, "wait_input"));
        submit(machine, 4);
        trace.push_back(snapshot(machine, "after_wait_submit"));
        one_instruction(machine);
        trace.push_back(snapshot(machine, "wait_resume_one"));
        event(machine, Status::frame_ready);
        trace.push_back(snapshot(machine, "third_present"));
        event(machine, Status::halted);
        trace.push_back(snapshot(machine, "halt"));
        std::cout << trace.dump() << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Native control snapshot error: " << error.what() << '\n';
        return 1;
    }
}
