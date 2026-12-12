// Test and verification fixture: emit Native VM state for Node WASM comparison.
#include "runtime/adapters/native/json_program.hpp"
#include <subleq/runtime/machine.hpp>

#include <nlohmann/json.hpp>

#include <charconv>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>

int main(int argc, char** argv) {
    if (argc != 4 || std::string_view(argv[3]).size() != 1) return 2;
    std::uint32_t budget = 0;
    const std::string_view raw_budget{argv[2]};
    const auto parsed = std::from_chars(raw_budget.data(),
        raw_budget.data() + raw_budget.size(), budget);
    if (parsed.ec != std::errc{} ||
        parsed.ptr != raw_budget.data() + raw_budget.size() || budget == 0)
        return 2;
    try {
        std::ifstream input(argv[1]);
        if (!input) return 1;
        const auto image = subleq::runtime::adapters::read_program(input);
        subleq::runtime::Machine machine;
        if (!machine.load(image)) return 1;
        const auto submit = [&](subleq::Cell value) {
            const auto result = machine.submit_inputs({{"sample", {value}}});
            return result && *result;
        };
        if (!submit(3)) return 1;
        std::vector<int> events;
        std::vector<subleq::Cell> frames;
        bool submitted_second = false;
        bool halted = false;
        for (std::size_t turn = 0; turn < 10'000'000; ++turn) {
            auto result = machine.run(budget);
            if (!result) return 1;
            if (result->status == subleq::runtime::Status::budget_exhausted)
                continue;
            events.push_back(static_cast<int>(result->status));
            if (result->status == subleq::runtime::Status::halted) {
                halted = true;
                break;
            }
            char kind = '?';
            if (result->status == subleq::runtime::Status::frame_ready) {
                const auto frame = machine.published_frame();
                if (!frame || frame->size() != 1 ||
                    (*frame)[0].values.size() != 1) return 1;
                frames.push_back((*frame)[0].values[0]);
                kind = 'P';
            } else if (result->status == subleq::runtime::Status::yielded)
                kind = 'Y';
            else if (result->status == subleq::runtime::Status::waiting_input)
                kind = 'W';
            else return 1;
            if (!submitted_second && kind == argv[3][0]) {
                if (!submit(9)) return 1;
                submitted_second = true;
            }
        }
        if (!halted) return 1;
        nlohmann::json state;
        state["events"] = events;
        state["frames"] = frames;
        state["pc"] = machine.pc();
        state["cycles"] = machine.cycles();
        state["memory"] = machine.memory().copy();
        state["submitted_second"] = submitted_second;
        std::cout << state.dump() << '\n';
        return std::cout.good() ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
