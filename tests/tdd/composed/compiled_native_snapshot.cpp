#include <subleq/runtime/machine.hpp>
#include "json_program.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <charconv>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {
using subleq::runtime::Machine;
using subleq::runtime::Status;

std::vector<subleq::Cell> memory(const Machine& machine) {
    return machine.memory().copy();
}

nlohmann::json published(const Machine& machine) {
    const auto frame = machine.published_frame();
    if (!frame) throw std::runtime_error("expected one published frame");
    nlohmann::json result = nlohmann::json::array();
    for (const auto& field : *frame)
        result.push_back({{"name", field.name}, {"values", field.values}});
    return result;
}

void run_to_frame(Machine& machine) {
    for (std::size_t slice = 0; slice < 10'000; ++slice) {
        const auto outcome = machine.run(500'000);
        if (!outcome) throw std::runtime_error("Native compiled image execution failed");
        if (outcome->status == Status::frame_ready) return;
        if (outcome->status != Status::budget_exhausted)
            throw std::runtime_error("Native compiled image did not publish a frame");
    }
    throw std::runtime_error("Native compiled image exhausted its test budget");
}

nlohmann::json event_trace(Machine& machine, std::uint32_t budget) {
    nlohmann::json trace = nlohmann::json::array();
    for (std::size_t slice = 0; slice < 1'000'000; ++slice) {
        const auto outcome = machine.run(budget);
        if (!outcome) throw std::runtime_error("Native trace execution failed");
        if (outcome->status == Status::budget_exhausted) continue;
        if (outcome->status != Status::frame_ready &&
            outcome->status != Status::halted)
            throw std::runtime_error("Native trace reached an unexpected event");
        trace.push_back({{"event", static_cast<int>(outcome->status)},
                         {"pc", machine.pc()},
                         {"cycles_low", static_cast<std::uint32_t>(machine.cycles())},
                         {"cycles_high", static_cast<std::uint32_t>(machine.cycles() >> 32)},
                         {"memory", memory(machine)},
                         {"frame", published(machine)}});
        if (outcome->status == Status::halted) return trace;
    }
    throw std::runtime_error("Native trace exceeded its slice limit");
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 2 && argc != 4)
            throw std::runtime_error("expected a Program Image and optional trace budget");
        std::ifstream input(argv[1]);
        if (!input) throw std::runtime_error("cannot open Program Image");
        const auto image = subleq::runtime::adapters::read_program(input);
        Machine machine;
        if (!machine.load(image)) throw std::runtime_error("cannot load Program Image");
        if (argc == 4) {
            if (std::string_view{argv[2]} != "--trace-budget")
                throw std::runtime_error("expected --trace-budget");
            std::uint32_t budget = 0;
            const auto digits = std::string_view{argv[3]};
            const auto [end, error] = std::from_chars(digits.data(),
                digits.data() + digits.size(), budget);
            if (error != std::errc{} || end != digits.data() + digits.size() || budget == 0)
                throw std::runtime_error("invalid trace budget");
            std::cout << event_trace(machine, budget).dump() << '\n';
            return 0;
        }
        const auto loaded = memory(machine);
        run_to_frame(machine);
        const auto first_memory = memory(machine);
        const auto first_frame = published(machine);
        if (!machine.reset()) throw std::runtime_error("cannot reset Program Image");
        const auto reset_memory = memory(machine);
        run_to_frame(machine);
        std::cout << nlohmann::json{
            {"load_memory", loaded},
            {"frame_memory", first_memory},
            {"frame", first_frame},
            {"reset_memory", reset_memory},
            {"replayed_memory", memory(machine)},
            {"replayed_frame", published(machine)}
        }.dump() << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "compiled image snapshot error: " << error.what() << '\n';
        return 1;
    }
}
