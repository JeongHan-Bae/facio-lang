#pragma once

#include <subleq/runtime/ports.hpp>
#include "json_program.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace subleq::runtime::adapters {

template <ports::ProgramLoader Loader, ports::Executor Execution, ports::HostExchange Host>
[[nodiscard]] int run_cli(int argc, char** argv,
                          ports::RuntimeComposition<Loader, Execution, Host> composition) {
    const bool trace = argc == 3 && std::string_view(argv[1]) == "--trace";
    if ((argc != 2 && !trace) ||
        (argc == 2 && std::string_view(argv[1]) == "--trace")) {
        std::cerr << "usage: subleq-vm [--trace] <program.subleq.json>\n";
        return 2;
    }
    const char* path = argv[trace ? 2 : 1];
    try {
        std::ifstream input(path);
        if (!input) throw std::runtime_error("cannot open program image: " + std::string(path));
        const auto loaded = composition.loader.load(subleq::runtime::adapters::read_program(input));
        if (!loaded) {
            std::cerr << "load error: " << subleq::runtime::machine_error_name(loaded.error()) << '\n';
            return 1;
        }
        // A matrix image can require more than 10 million guest instructions;
        // the CLI remains bounded to 100 million instructions per invocation.
        for (int slices = 0; slices < 1000; ++slices) {
            const auto result = composition.executor.run(
                std::min<std::uint32_t>(100'000, subleq::max_instruction_budget));
            if (!result) {
                std::cerr << "run error: " << subleq::runtime::machine_error_name(result.error()) << '\n';
                if (result.error() == subleq::runtime::MachineError::program_trap) {
                    if (const auto diagnostic = composition.host.language_trap())
                        std::cerr << "language trap reason=" << static_cast<subleq::Cell>(diagnostic->reason)
                                  << " site=" << diagnostic->source_site_id
                                  << " span=" << diagnostic->source.begin << ':'
                                  << diagnostic->source.end << '\n';
                }
                return 1;
            }
            if (trace || result->status != subleq::runtime::Status::budget_exhausted) {
                std::cout << subleq::runtime::status_name(result->status);
                if (trace)
                    std::cout << " pc=" << composition.executor.pc()
                              << " cycles=" << composition.executor.cycles();
                std::cout << '\n';
            }
            if (result->status == subleq::runtime::Status::frame_ready) {
                if (const auto frame = composition.host.published_frame()) {
                    for (const auto& output : *frame) {
                        std::cout << "OUTPUT " << output.name << "=[";
                        for (std::size_t index = 0; index < output.values.size(); ++index) {
                            if (index != 0) std::cout << ',';
                            std::cout << output.values[index];
                        }
                        std::cout << "]\n";
                    }
                }
            }
            if (result->status == subleq::runtime::Status::halted) return 0;
            if (result->status == subleq::runtime::Status::budget_exhausted) continue;
            if (result->status == subleq::runtime::Status::frame_ready ||
                result->status == subleq::runtime::Status::yielded ||
                result->status == subleq::runtime::Status::output_ready ||
                result->status == subleq::runtime::Status::breakpoint) continue;
            return 1;
        }
        std::cerr << "too many execution slices\n";
        return 1;
    } catch (const std::exception& ex) {
        std::cerr << "program image error: " << ex.what() << '\n';
        return 1;
    }
}

} // namespace subleq::runtime::adapters
