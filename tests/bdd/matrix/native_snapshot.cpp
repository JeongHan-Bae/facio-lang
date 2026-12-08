#include <subleq/runtime/machine.hpp>
#include "json_program.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace matrix_snapshot {
using Json = nlohmann::json;
using subleq::Cell;
using subleq::runtime::FrameSnapshot;
using subleq::runtime::Machine;
using subleq::runtime::Status;

subleq::ProgramImage read_image(const char* path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("cannot open compiled matrix image");
    return subleq::runtime::adapters::read_program(input);
}

Json execute(const char* image_path, const std::string& name,
             const std::string& asset, const FrameSnapshot& inputs) {
    const auto image = read_image(image_path);
    Machine machine;
    if (!machine.load(image) || !machine.submit_inputs(inputs))
        throw std::runtime_error("cannot load or submit matrix snapshot input");
    Json events = Json::array();
    bool halted = false;
    for (std::size_t slice = 0; slice < 100'000; ++slice) {
        const auto step = machine.run(500'000);
        if (!step) throw std::runtime_error("Native matrix snapshot execution error");
        if (step->status == Status::budget_exhausted) continue;
        events.push_back(static_cast<int>(step->status));
        if (step->status == Status::halted) { halted = true; break; }
        if (step->status != Status::frame_ready)
            throw std::runtime_error("unexpected Native matrix event");
    }
    if (!halted || events.size() != 2 ||
        events[0] != static_cast<int>(Status::frame_ready) ||
        events[1] != static_cast<int>(Status::halted))
        throw std::runtime_error("Native matrix did not publish once then halt");
    const auto frame = machine.published_frame();
    if (!frame) throw std::runtime_error("Native matrix published no frame");
    Json published = Json::array();
    for (const auto& field : *frame)
        published.push_back({{"name", field.name}, {"values", field.values}});
    Json input_json = Json::array();
    for (const auto& field : inputs)
        input_json.push_back({{"name", field.name}, {"values", field.values}});
    const auto cycles = machine.cycles();
    return {
        {"name", name}, {"asset", asset}, {"inputs", input_json},
        {"snapshot", {
            {"events", events}, {"status", static_cast<int>(machine.status())},
            {"pc", machine.pc()},
            {"cycles_low", static_cast<std::uint32_t>(cycles)},
            {"cycles_high", static_cast<std::uint32_t>(cycles >> 32)},
            {"frame", published}, {"memory", machine.memory().copy()}
        }}
    };
}

FrameSnapshot fib_inputs(Cell mode, Cell n, Cell left, Cell right) {
    return {{"request", {n, mode, left, right, 0,
                          0, 0, 0, 0, 0, 0, 0, 0}}};
}
} // namespace matrix_snapshot

int main() {
    try {
        std::vector<subleq::Cell> a(16), b(16);
        a[0] = 1; a[4] = 2; a[8] = 2; a[12] = 3;
        b[0] = 4; b[4] = 5; b[8] = 5; b[12] = 6;
        std::vector<subleq::Cell> matrix_request = a;
        matrix_request.insert(matrix_request.end(), b.begin(), b.end());
        matrix_request.push_back(0);
        const nlohmann::json cases = nlohmann::json::array({
            matrix_snapshot::execute(MATRIX2_PROGRAM_IMAGE, "matrix-asymmetric",
                                     "matrix2.subleq.json",
                                     {{"request", matrix_request}}),
            matrix_snapshot::execute(FIB_POWER_PROGRAM_IMAGE, "fib-multiply",
                                     "fib-power.subleq.json",
                                     matrix_snapshot::fib_inputs(1, 0, 2, 3)),
            matrix_snapshot::execute(FIB_POWER_PROGRAM_IMAGE, "fib-square",
                                     "fib-power.subleq.json",
                                     matrix_snapshot::fib_inputs(2, 0, 5, 0)),
            matrix_snapshot::execute(FIB_POWER_PROGRAM_IMAGE, "fib-power",
                                     "fib-power.subleq.json",
                                     matrix_snapshot::fib_inputs(0, 187, 0, 0))
        });
        std::cout << cases.dump() << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "matrix snapshot error: " << error.what() << '\n';
        return 1;
    }
}
