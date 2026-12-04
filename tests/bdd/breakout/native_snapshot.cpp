#include <subleq/runtime/machine.hpp>
#include "json_program.hpp"
#include "breakout_physics.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <ranges>
#include <stdexcept>
#include <string_view>

namespace {
using subleq::runtime::Machine;
using subleq::runtime::Status;

nlohmann::json snapshot(const Machine& machine, std::string_view point) {
    nlohmann::json frame = nullptr;
    if (const auto published = machine.published_frame()) {
        frame = nlohmann::json::array();
        for (const auto& item : *published)
            frame.push_back({{"name", item.name}, {"values", item.values}});
    }
    nlohmann::json trap = nullptr;
    if (const auto detail = machine.language_trap())
        trap = {{"reason", static_cast<int>(detail->reason)},
                {"site", detail->source_site_id},
                {"begin", detail->source.begin}, {"end", detail->source.end}};
    return {{"point", point}, {"status", static_cast<int>(machine.status())},
            {"pc", machine.pc()},
            {"cycles_low", static_cast<std::uint32_t>(machine.cycles())},
            {"cycles_high", static_cast<std::uint32_t>(machine.cycles() >> 32)},
            {"pending_low", static_cast<std::uint32_t>(machine.pending_input_version())},
            {"pending_high", static_cast<std::uint32_t>(machine.pending_input_version() >> 32)},
            {"latched_low", static_cast<std::uint32_t>(machine.latched_input_version())},
            {"latched_high", static_cast<std::uint32_t>(machine.latched_input_version() >> 32)},
            {"memory", machine.memory().copy()}, {"frame", frame}, {"trap", trap}};
}

void submit(Machine& machine, subleq::Cell direction) {
    if (!machine.submit_inputs({{"direction", {direction}}}))
        throw std::runtime_error("Breakout snapshot input rejected");
}

void publish(Machine& machine) {
    for (std::size_t call = 0; call < 100'000; ++call) {
        const auto result = machine.run(100'000);
        if (!result) throw std::runtime_error("Breakout snapshot machine faulted");
        if (result->status == Status::budget_exhausted) continue;
        if (result->status == Status::frame_ready) return;
        throw std::runtime_error("Breakout snapshot expected present");
    }
    throw std::runtime_error("Breakout snapshot event limit exceeded");
}

nlohmann::json benchmark_tick(const subleq::ProgramImage& compiled,
                              std::string_view scenario, bool has_row_counters,
                              bool full_continuous_trace) {
    Machine initial;
    if (!initial.load(compiled)) throw std::runtime_error("benchmark image rejected");
    submit(initial, 0);
    publish(initial);
    if (scenario == "near_brick" || scenario == "first_brick_hit") {
        const int prior_ticks = scenario == "near_brick" ? 49 : 50;
        for (int tick = 0; tick < prior_ticks; ++tick) {
            submit(initial, 0);
            publish(initial);
        }
    }
    const auto frame = std::ranges::find_if(compiled.exports,
        [](const subleq::ExportDescriptor& item) { return item.name == "frame"; });
    if (frame == compiled.exports.end() || frame->length != 74)
        throw std::runtime_error("benchmark requires the contracted Frame export");
    auto scenario_image = compiled;
    scenario_image.image = initial.memory().copy();
    scenario_image.entry_point = initial.pc();
    const auto base = frame->address;
    const auto set_live_bricks = [&](const auto& alive) {
        subleq::Cell remaining = 0;
        for (std::size_t i = 0; i < 50; ++i) {
            const subleq::Cell live = alive(i) ? 1 : 0;
            scenario_image.image[base + 24 + i] = live;
            remaining += live;
        }
        scenario_image.image[base + 23] = remaining;
        scenario_image.image[base + 22] = (50 - remaining) * 10;
        if (!has_row_counters) return;
        if (base + 79 >= scenario_image.image.size() ||
            scenario_image.image[base + 79] != 0 ||
            !std::all_of(scenario_image.image.begin() + base + 74,
                         scenario_image.image.begin() + base + 79,
                         [](subleq::Cell count) { return count == 10; }))
            throw std::runtime_error("row counter layout does not match production image");
        bool empty_row = false;
        for (std::size_t row = 0; row < 5; ++row) {
            subleq::Cell count = 0;
            for (std::size_t column = 0; column < 10; ++column)
                count += scenario_image.image[base + 24 + row * 10 + column];
            scenario_image.image[base + 74 + row] = count;
            empty_row |= count == 0;
        }
        scenario_image.image[base + 79] = empty_row ? 1 : 0;
    };
    if (scenario == "empty" || scenario == "half_cleared_near_brick") {
        const std::size_t first_live = scenario == "empty" ? 0 : 20;
        set_live_bricks([&](std::size_t i) { return i < first_live; });
        if (scenario == "half_cleared_near_brick") {
            scenario_image.image[base + 11] = 320 * 256;
            scenario_image.image[base + 12] = 145 * 256;
        }
    } else if (scenario == "continuous_collision") {
        // Oracle-selected legal start: exactly one brick disappears in each of two ticks.
        scenario_image.image[base + 11] = 19200;
        scenario_image.image[base + 12] = 41729;
        scenario_image.image[base + 13] = 768;
        scenario_image.image[base + 14] = -1024;
    } else if (scenario == "final_win" || scenario == "tied_bricks" ||
               scenario == "circle_corner") {
        set_live_bricks([&](std::size_t i) {
            return i == 41 || (scenario == "tied_bricks" && i == 40);
        });
        if (scenario == "final_win") {
            scenario_image.image[base + 11] = 21184;
            scenario_image.image[base + 12] = 41024;
            scenario_image.image[base + 13] = -1024;
            scenario_image.image[base + 14] = -768;
        } else if (scenario == "tied_bricks") {
            scenario_image.image[base + 11] = 78 * 256;
            scenario_image.image[base + 12] = 130 * 256;
            scenario_image.image[base + 13] = 0;
            scenario_image.image[base + 14] = 4 * 256;
        } else {
            scenario_image.image[base + 11] = 19431;
            scenario_image.image[base + 12] = 33684;
            scenario_image.image[base + 13] = 4 * 256;
            scenario_image.image[base + 14] = -3 * 256;
        }
    } else if (scenario == "final_loss") {
        scenario_image.image[base + 11] = 10 * 256;
        scenario_image.image[base + 12] = 487 * 256;
        scenario_image.image[base + 13] = 0;
        scenario_image.image[base + 14] = 4 * 256;
    } else if (scenario == "cleared_right_columns_vertical") {
        set_live_bricks([](std::size_t i) { return i % 10 < 8; });
        scenario_image.image[base + 11] = 530 * 256;
        scenario_image.image[base + 12] = 100 * 256;
        scenario_image.image[base + 13] = 0;
        scenario_image.image[base + 14] = -5 * 256;
    } else if (scenario != "normal" && scenario != "near_brick" &&
               scenario != "first_brick_hit") {
        throw std::runtime_error("unknown benchmark scenario");
    }
    const auto start_x = scenario_image.image[base + 11];
    const auto start_y = scenario_image.image[base + 12];
    const auto start_score = scenario_image.image[base + 22];
    const auto start_remaining = scenario_image.image[base + 23];
    breakout_reference::GameState oracle;
    oracle.x = scenario_image.image[base + 11];
    oracle.y = scenario_image.image[base + 12];
    oracle.vx = scenario_image.image[base + 13];
    oracle.vy = scenario_image.image[base + 14];
    oracle.paddle_x = scenario_image.image[base + 16];
    oracle.frame_id = scenario_image.image[base + 20];
    oracle.status = scenario_image.image[base + 21];
    oracle.score = scenario_image.image[base + 22];
    for (std::size_t i = 0; i < oracle.bricks.size(); ++i)
        oracle.bricks[i] = scenario_image.image[base + 24 + i];
    Machine machine;
    if (!machine.load(scenario_image)) throw std::runtime_error("benchmark state rejected");
    submit(machine, 0);
    publish(machine);
    oracle.tick(0);
    const auto agrees_with_oracle = [&] {
        const auto published = machine.published_frame();
        return published && published->size() == 1 &&
            std::ranges::equal(published->front().values, oracle.frame());
    };
    if (!agrees_with_oracle()) throw std::runtime_error("independent physics diverged");
    if (scenario == "continuous_collision") {
        nlohmann::json trace = nlohmann::json::array();
        if (full_continuous_trace) trace.push_back(snapshot(machine, "collision_one"));
        submit(machine, 0);
        publish(machine);
        oracle.tick(0);
        if (!agrees_with_oracle()) throw std::runtime_error("second independent physics tick diverged");
        if (full_continuous_trace) {
            trace.push_back(snapshot(machine, "collision_two"));
            return trace;
        }
    }
    const auto published = machine.published_frame();
    if (!published || published->size() != 1 || published->front().values.size() != 74)
        throw std::runtime_error("benchmark requires one complete Frame");
    return {{"scenario", scenario}, {"status", static_cast<int>(machine.status())},
            {"cycles", machine.cycles()}, {"ticks", scenario == "continuous_collision" ? 2 : 1},
            {"start_x", start_x}, {"start_y", start_y},
            {"start_score", start_score}, {"start_remaining", start_remaining},
            {"frame", published->front().values}};
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 2 && argc != 3 && argc != 4) return 2;
    try {
        std::ifstream input(argv[1]);
        if (!input) throw std::runtime_error("cannot open Breakout Program Image");
        const auto image = subleq::runtime::adapters::read_program(input);
        if (argc >= 3) {
            if (std::string_view(argv[2]) == "trap_trace") {
                if (argc != 3) return 2;
                Machine machine;
                if (!machine.load(image)) throw std::runtime_error("trap variant image rejected");
                submit(machine, 0);
                publish(machine);
                nlohmann::json trace = nlohmann::json::array();
                trace.push_back(snapshot(machine, "initial_frame"));
                submit(machine, 99);
                bool trapped = false;
                for (std::size_t call = 0; call < 100'000; ++call) {
                    const auto result = machine.run(100'000);
                    if (!result) {
                        if (result.error() != subleq::runtime::MachineError::program_trap ||
                            !machine.language_trap())
                            throw std::runtime_error("trap variant faulted without language diagnostic");
                        trapped = true;
                        trace.push_back(snapshot(machine, "language_trap"));
                        break;
                    }
                    if (result->status != Status::budget_exhausted)
                        throw std::runtime_error("trap variant did not trap");
                }
                if (!trapped) throw std::runtime_error("trap variant exceeded event limit");
                if (!machine.reset()) throw std::runtime_error("trap variant reset failed");
                trace.push_back(snapshot(machine, "reset"));
                std::cout << trace.dump() << '\n';
                return 0;
            }
            const bool row_counters = argc == 4 && std::string_view(argv[3]) == "row-counters";
            if (argc == 4 && !row_counters) return 2;
            const bool full_trace = std::string_view(argv[2]) == "continuous_collision_full";
            const auto scenario = full_trace ? std::string_view{"continuous_collision"}
                                             : std::string_view{argv[2]};
            std::cout << benchmark_tick(image, scenario, row_counters, full_trace).dump() << '\n';
            return 0;
        }
        Machine machine;
        if (!machine.load(image)) throw std::runtime_error("Breakout image rejected");
        submit(machine, 0);
        publish(machine);
        nlohmann::json trace = nlohmann::json::array();
        trace.push_back(snapshot(machine, "initial_frame"));
        submit(machine, 1);
        const auto cut = machine.run(7);
        if (!cut || cut->status != Status::budget_exhausted || cut->instructions != 7)
            throw std::runtime_error("seven-instruction cut differs");
        trace.push_back(snapshot(machine, "budget7"));
        publish(machine);
        trace.push_back(snapshot(machine, "first_tick"));
        for (int tick = 2; tick <= 51; ++tick) {
            submit(machine, 0);
            publish(machine);
        }
        const auto final_frame = machine.published_frame();
        if (!final_frame || final_frame->size() != 1 ||
            final_frame->front().values.size() != 74 ||
            final_frame->front().values[22] != 10 ||
            final_frame->front().values[24 + 47] != 0)
            throw std::runtime_error("first brick event differs");
        trace.push_back(snapshot(machine, "first_brick"));
        bool lost = false;
        for (int tick = 52; tick <= 300; ++tick) {
            submit(machine, 0);
            publish(machine);
            const auto current = machine.published_frame();
            if (!current || current->size() != 1 || current->front().values.size() != 74)
                throw std::runtime_error("incomplete frame on default loss path");
            if (current->front().values[21] == 2) {
                lost = true;
                trace.push_back(snapshot(machine, "lose_frame"));
                break;
            }
        }
        if (!lost) throw std::runtime_error("default Breakout did not lose");
        const auto halted = machine.run(100'000);
        if (!halted || halted->status != Status::halted)
            throw std::runtime_error("terminal frame did not halt");
        trace.push_back(snapshot(machine, "lose_halt"));
        if (!machine.reset()) throw std::runtime_error("Breakout reset failed");
        trace.push_back(snapshot(machine, "reset"));
        std::cout << trace.dump() << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Native Breakout snapshot error: " << error.what() << '\n';
        return 1;
    }
}
