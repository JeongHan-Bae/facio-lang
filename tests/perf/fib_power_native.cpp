#include <subleq/runtime/machine.hpp>
#include "json_program.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace fib_power_perf {
using Clock = std::chrono::steady_clock;
using subleq::Cell;

struct Case {
    std::string_view name;
    Cell n;
    Cell mode;
    Cell left;
    Cell right;
    std::uint32_t budget;
};

std::int64_t micros(Clock::time_point begin, Clock::time_point end) {
    return std::chrono::duration_cast<std::chrono::microseconds>(end - begin).count();
}

void run_case(const subleq::ProgramImage& image, const Case& request) {
    subleq::runtime::Machine machine;
    const auto load_begin = Clock::now();
    if (!machine.load(image)) throw std::runtime_error("cannot load FibPower image");
    const auto load_end = Clock::now();

    const subleq::runtime::FrameSnapshot input{{
        "request", {request.n, request.mode, request.left, request.right, 0,
                    0, 0, 0, 0, 0, 0, 0, 0}
    }};
    if (!machine.submit_inputs(input)) throw std::runtime_error("cannot submit FibPower request");

    std::uint64_t budget_returns = 0;
    std::uint32_t publications = 0;
    const auto run_begin = Clock::now();
    for (std::uint64_t call = 0; call < 100'000'000; ++call) {
        const auto step = machine.run(request.budget);
        if (!step) throw std::runtime_error("FibPower Machine execution error");
        if (step->status == subleq::runtime::Status::budget_exhausted) {
            ++budget_returns;
            continue;
        }
        if (step->status == subleq::runtime::Status::frame_ready) {
            ++publications;
            continue;
        }
        if (step->status != subleq::runtime::Status::halted || publications != 1)
            throw std::runtime_error("FibPower request did not publish once and halt");
        const auto run_end = Clock::now();
        std::cout << request.name << ',' << request.budget << ','
                  << image.image.size() << ',' << machine.cycles() << ','
                  << budget_returns << ',' << micros(load_begin, load_end) << ','
                  << micros(run_begin, run_end) << '\n';
        return;
    }
    throw std::runtime_error("FibPower request exceeded the benchmark call bound");
}
} // namespace fib_power_perf

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: facio-fib-power-perf IMAGE\n";
        return 2;
    }
    try {
        const auto parse_begin = fib_power_perf::Clock::now();
        std::ifstream input(argv[1]);
        if (!input) throw std::runtime_error("cannot open FibPower image");
        const auto image = subleq::runtime::adapters::read_program(input);
        const auto parse_end = fib_power_perf::Clock::now();
        std::cout << "parse_us=" << fib_power_perf::micros(parse_begin, parse_end) << '\n';
        std::cout << "case,budget,image_cells,guest_cycles,budget_returns,load_us,run_us\n";
        constexpr std::array cases{
            fib_power_perf::Case{"default-n187", 187, 0, 0, 0, 500'000},
            fib_power_perf::Case{"default-n3", 3, 0, 0, 0, 500'000},
            fib_power_perf::Case{"default-n3-single", 3, 0, 0, 0, 1},
            fib_power_perf::Case{"Q2-times-Q", 0, 1, 2, 1, 500'000},
            fib_power_perf::Case{"Q2-times-Q-single", 0, 1, 2, 1, 1}
        };
        for (const auto& item : cases) fib_power_perf::run_case(image, item);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FibPower benchmark error: " << error.what() << '\n';
        return 1;
    }
}
