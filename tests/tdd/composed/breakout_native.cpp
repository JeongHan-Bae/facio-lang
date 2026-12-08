#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <subleq/runtime/machine.hpp>
#include <facio/compiler/compiler.hpp>
#include "../../fixtures/compile_subleq.hpp"
#include "json_program.hpp"
#include "breakout_physics.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace tests {
namespace tt = jh::test::tiny_test;
using subleq::Cell;
using subleq::runtime::Machine;
using subleq::runtime::Status;

std::optional<subleq::ProgramImage> load_image() {
    std::ifstream input(SUBLEQ_BREAKOUT_IMAGE);
    if (!input) return std::nullopt;
    try { return subleq::runtime::adapters::read_program(input); }
    catch (...) { return std::nullopt; }
}

std::optional<std::vector<Cell>> next_frame(Machine& machine) {
    for (std::size_t call = 0; call < 10'000; ++call) {
        const auto step = machine.run(100'000);
        if (!step) return std::nullopt;
        if (step->status == Status::budget_exhausted) continue;
        if (step->status != Status::frame_ready) return std::nullopt;
        const auto frame = machine.published_frame();
        if (!frame || frame->size() != 1 || frame->front().name != "frame")
            return std::nullopt;
        return frame->front().values;
    }
    return std::nullopt;
}

struct ScenarioImage {
    subleq::ProgramImage image;
    std::uint32_t frame_base;
};

std::optional<ScenarioImage> after_initial_frame(const subleq::ProgramImage& compiled) {
    Machine initialized;
    if (!initialized.load(compiled) ||
        !initialized.submit_inputs({{"direction", {0}}}) || !next_frame(initialized))
        return std::nullopt;
    const auto frame_export = std::ranges::find_if(compiled.exports,
        [](const subleq::ExportDescriptor& item) { return item.name == "frame"; });
    if (frame_export == compiled.exports.end() || frame_export->length != 74)
        return std::nullopt;
    auto image = compiled;
    image.image = initialized.memory().copy();
    image.entry_point = initialized.pc();
    return ScenarioImage{std::move(image), frame_export->address};
}

std::optional<std::vector<Cell>> run_one_tick(const ScenarioImage& scenario, Cell direction) {
    Machine machine;
    if (!machine.load(scenario.image) ||
        !machine.submit_inputs({{"direction", {direction}}}))
        return std::nullopt;
    return next_frame(machine);
}

bool halts_after_final_frame(Machine& machine) {
    for (std::size_t call = 0; call < 100; ++call) {
        const auto result = machine.run(100'000);
        if (!result) return false;
        if (result->status == Status::budget_exhausted) continue;
        return result->status == Status::halted;
    }
    return false;
}

enum class BudgetPolicy { large, one, seven, seeded };

struct MachineStop {
    Status status;
    subleq::Address pc;
    std::uint64_t cycles;
    std::uint64_t pending_version;
    std::uint64_t latched_version;
    std::vector<Cell> memory;
    subleq::runtime::FrameSnapshot frame;
    bool operator==(const MachineStop&) const = default;
};

std::uint32_t next_budget(BudgetPolicy policy, std::uint32_t& seed) {
    if (policy == BudgetPolicy::large) return 100'000;
    if (policy == BudgetPolicy::one) return 1;
    if (policy == BudgetPolicy::seven) return 7;
    seed = seed * 1664525u + 1013904223u;
    return 1 + seed % 31;
}

std::optional<std::vector<MachineStop>> play_input_sequence(Machine& machine,
                                                            BudgetPolicy policy) {
    constexpr std::array<Cell, 3> inputs{1, 0, -1};
    if (!machine.submit_inputs({{"direction", {0}}})) return std::nullopt;
    std::vector<MachineStop> stops;
    std::uint32_t seed = 0xB12345u;
    for (std::size_t frame_number = 0; frame_number < 4; ++frame_number) {
        if (frame_number > 0 &&
            !machine.submit_inputs({{"direction", {inputs[frame_number - 1]}}}))
            return std::nullopt;
        bool published = false;
        for (std::size_t call = 0; call < 2'000'000; ++call) {
            const auto result = machine.run(next_budget(policy, seed));
            if (!result) return std::nullopt;
            if (result->status == Status::budget_exhausted) continue;
            if (result->status != Status::frame_ready) return std::nullopt;
            const auto frame = machine.published_frame();
            if (!frame || frame->size() != 1 || frame->front().values.size() != 74)
                return std::nullopt;
            stops.push_back({result->status, machine.pc(), machine.cycles(),
                             machine.pending_input_version(), machine.latched_input_version(),
                             machine.memory().copy(), *frame});
            published = true;
            break;
        }
        if (!published) return std::nullopt;
    }
    return stops;
}

void initial_frame() {
    const auto image = load_image();
    tt::expect(image.has_value(), "Breakout source compiles to a loadable image");
    if (!image) return;
    Machine machine;
    tt::expect(machine.load(*image).has_value(), "Breakout image loads");
    if (!machine.submit_inputs({{"direction", {0}}})) return;
    const auto values = next_frame(machine);
    tt::expect(values && values->size() == 74, "one complete Frame has 74 Int32 cells");
    if (!values || values->size() != 74) return;
    tt::expect((*values)[0] == 256 && (*values)[1] == 640 * 256 &&
               (*values)[2] == 480 * 256 && (*values)[3] == 5 && (*values)[4] == 10,
               "Frame carries the coordinate scale and board dimensions");
    tt::expect((*values)[11] == 320 * 256 && (*values)[12] == 360 * 256 &&
               (*values)[13] == 3 * 256 && (*values)[14] == -4 * 256 &&
               (*values)[15] == 6 * 256,
               "initial ball has the documented position, velocity and radius");
    tt::expect((*values)[16] == 272 * 256 && (*values)[17] == 450 * 256 &&
               (*values)[18] == 96 * 256 && (*values)[19] == 12 * 256,
               "initial paddle has the documented geometry");
    tt::expect((*values)[20] == 0 && (*values)[21] == 0 &&
               (*values)[22] == 0 && (*values)[23] == 50 &&
               std::ranges::all_of(values->begin() + 24, values->end(),
                                   [](Cell alive) { return alive == 1; }),
               "initial frame starts playing with fifty live bricks");
}

bool local_game_matches_oracle(const subleq::ProgramImage& compiled,
                               breakout_reference::GameState oracle,
                               int ticks, Cell direction, std::string_view label) {
    auto scenario = after_initial_frame(compiled);
    if (!scenario) return false;
    const auto base = scenario->frame_base;
    if (base + 79 >= scenario->image.image.size() || scenario->image.image[base + 79] != 0)
        return false;
    const auto start = oracle.frame();
    for (std::size_t field = 11; field < start.size(); ++field)
        scenario->image.image[base + field] = start[field];
    bool empty_row = false;
    for (std::size_t row = 0; row < 5; ++row) {
        const auto first = oracle.bricks.begin() + static_cast<std::ptrdiff_t>(row * 10);
        const auto count = std::ranges::count(first, first + 10, Cell{1});
        scenario->image.image[base + 74 + row] = static_cast<Cell>(count);
        empty_row |= count == 0;
    }
    scenario->image.image[base + 79] = empty_row ? 1 : 0;
    Machine machine;
    if (!machine.load(scenario->image)) return false;
    for (int tick = 1; tick <= ticks; ++tick) {
        oracle.tick(direction);
        if (!machine.submit_inputs({{"direction", {direction}}})) return false;
        const auto actual = next_frame(machine);
        const auto expected = oracle.frame();
        if (!actual || !std::ranges::equal(*actual, expected)) {
            if (actual && actual->size() == expected.size())
                for (std::size_t field = 0; field < expected.size(); ++field)
                    if ((*actual)[field] != expected[field]) {
                        std::cerr << label << " tick=" << tick << " field=" << field <<
                            " actual=" << (*actual)[field] << " oracle=" << expected[field] << '\n';
                        break;
                    }
            return false;
        }
    }
    return true;
}

void wall_and_paddle_oracle_boundaries() {
    const auto compiled = load_image();
    tt::expect(compiled.has_value(), "compiled game exists for wall/paddle oracle");
    if (!compiled) return;
    for (const bool left : {true, false}) {
        breakout_reference::GameState wall;
        wall.x = (left ? 6 : 634) * 256 + (left ? 100 : -100);
        wall.y = 300 * 256;
        wall.vx = (left ? -4 : 4) * 256;
        wall.vy = 0;
        tt::expect(local_game_matches_oracle(*compiled, wall, 1, 0,
                   left ? "left wall" : "right wall"),
                   "integer path oracle agrees with each side-wall rebound");
    }
    breakout_reference::GameState top;
    top.x = 200 * 256;
    top.y = 6 * 256 + 100;
    top.vx = 0;
    top.vy = -4 * 256;
    tt::expect(local_game_matches_oracle(*compiled, top, 1, 0, "top wall"),
               "integer path oracle agrees with top-wall rebound");
    for (const auto x : {282 * 256, 320 * 256, 358 * 256}) {
        breakout_reference::GameState paddle;
        paddle.x = x;
        paddle.y = 443 * 256;
        paddle.vx = 0;
        paddle.vy = 4 * 256;
        tt::expect(local_game_matches_oracle(*compiled, paddle, 1, 0, "paddle"),
                   "integer path oracle agrees with left, center and right paddle rebounds");
    }
}

void corner_and_brick_order_oracle_boundaries() {
    const auto compiled = load_image();
    tt::expect(compiled.has_value(), "compiled game exists for corner/order oracle");
    if (!compiled) return;
    breakout_reference::GameState corner;
    corner.x = 19431;
    corner.y = 33684;
    corner.vx = 4 * 256;
    corner.vy = -3 * 256;
    corner.bricks.fill(0);
    corner.bricks[41] = 1;
    corner.score = 490;
    tt::expect(local_game_matches_oracle(*compiled, corner, 1, 0, "circle corner"),
               "squared-distance oracle catches a path through a brick corner");

    breakout_reference::GameState adjacent;
    adjacent.x = 21184;
    adjacent.y = 41024;
    adjacent.vx = -1024;
    adjacent.vy = -768;
    tt::expect(local_game_matches_oracle(*compiled, adjacent, 1, 0, "adjacent bricks"),
               "earliest integer penetration selects brick 41 before brick 40");

    breakout_reference::GameState tied;
    tied.x = 78 * 256;
    tied.y = 130 * 256;
    tied.vx = 0;
    tied.vy = 4 * 256;
    tied.bricks.fill(0);
    tied.bricks[40] = 1;
    tied.bricks[41] = 1;
    tied.score = 480;
    auto tied_expected = tied;
    tied_expected.tick(0);
    tt::expect(tied_expected.bricks[40] == 0 && tied_expected.bricks[41] == 1,
               "equal-distance brick candidates select the lower brick number");
    tt::expect(local_game_matches_oracle(*compiled, tied, 1, 0, "tied bricks"),
               "compiled sweep agrees with the lower-numbered brick tie rule");

    breakout_reference::GameState continuous;
    continuous.x = 19200;
    continuous.y = 41729;
    continuous.vx = 768;
    continuous.vy = -1024;
    tt::expect(local_game_matches_oracle(*compiled, continuous, 2, 0, "continuous bricks"),
               "independent oracle selects successive bricks across two ticks");
}

void win_and_loss_oracle_boundaries() {
    const auto compiled = load_image();
    tt::expect(compiled.has_value(), "compiled game exists for terminal oracle");
    if (!compiled) return;
    breakout_reference::GameState winning;
    winning.x = 21184;
    winning.y = 41024;
    winning.vx = -1024;
    winning.vy = -768;
    winning.bricks.fill(0);
    winning.bricks[41] = 1;
    winning.score = 490;
    tt::expect(local_game_matches_oracle(*compiled, winning, 1, 0, "final brick"),
               "independent oracle agrees with the last-brick WIN frame");
    breakout_reference::GameState losing;
    losing.x = 10 * 256;
    losing.y = 487 * 256;
    losing.vx = 0;
    losing.vy = 4 * 256;
    tt::expect(local_game_matches_oracle(*compiled, losing, 1, 0, "ball below board"),
               "independent oracle agrees with fully-lost-ball LOSE frame");
}

void first_paddle_tick() {
    const auto image = load_image();
    tt::expect(image.has_value(), "Breakout tick image exists");
    if (!image) return;
    Machine machine;
    if (!machine.load(*image) || !machine.submit_inputs({{"direction", {0}}})) {
        tt::expect(false, "Breakout tick setup succeeds");
        return;
    }
    const auto initial = next_frame(machine);
    tt::expect(initial.has_value(), "initial Breakout frame publishes");
    if (!initial || !machine.submit_inputs({{"direction", {1}}})) return;
    const auto moved = next_frame(machine);
    tt::expect(moved && moved->size() == 74, "next Breakout frame publishes");
    if (!moved || moved->size() != 74) return;
    tt::expect((*moved)[11] == 323 * 256 && (*moved)[12] == 356 * 256 &&
               (*moved)[16] == 277 * 256 && (*moved)[20] == 1,
               "first tick advances ball and moves paddle right from one input version");
    tt::expect((*moved)[21] == 0 && (*moved)[22] == 0 && (*moved)[23] == 50,
               "first tick preserves playing status and brick count");
}

void first_brick_from_default_trajectory() {
    const auto image = load_image();
    tt::expect(image.has_value(), "compiled Breakout image exists for brick trajectory");
    if (!image) return;
    Machine machine;
    if (!machine.load(*image) || !machine.submit_inputs({{"direction", {0}}}) ||
        !next_frame(machine)) {
        tt::expect(false, "initial Breakout frame starts brick trajectory");
        return;
    }
    for (int tick = 1; tick <= 51; ++tick) {
        if (!machine.submit_inputs({{"direction", {0}}})) {
            tt::expect(false, "complete direction input accepted each tick");
            return;
        }
        const auto frame = next_frame(machine);
        tt::expect(frame && frame->size() == 74, "each trajectory tick publishes one complete frame");
        if (!frame || frame->size() != 74) return;
        const auto live = std::count(frame->begin() + 24, frame->end(), Cell{1});
        tt::expect(std::ranges::all_of(frame->begin() + 24, frame->end(),
                                      [](Cell alive) { return alive == 0 || alive == 1; }) &&
                   (*frame)[23] == live && (*frame)[22] == 10 * (50 - live),
                   "brick liveness, remaining count and score agree after every tick");
        if (tick == 50)
            tt::expect((*frame)[22] == 0 && (*frame)[12] == 160 * 256,
                       "ball reaches the last safe vertical position before the first brick");
        if (tick == 51)
            tt::expect((*frame)[22] == 10 && (*frame)[23] == 49 &&
                       (*frame)[24 + 47] == 0 && (*frame)[14] > 0,
                       "first upward sweep removes bottom-row brick 47 and reverses vertical speed");
    }
}

void row_remaining_matches_bricks() {
    std::ifstream source_file(SUBLEQ_BREAKOUT_SOURCE);
    tt::expect(source_file.good(), "Breakout source opens for row counter invariant");
    if (!source_file) return;
    std::string source(std::istreambuf_iterator<char>{source_file}, {});
    const std::string declaration = "int row_remaining[ROWS];";
    const auto at = source.find(declaration);
    tt::expect(at != std::string::npos, "production source declares internal row counters");
    if (at == std::string::npos) return;
    source.erase(at, declaration.size());
    for (auto position = source.find("row_remaining"); position != std::string::npos;
         position = source.find("row_remaining", position + sizeof("frame.row_remaining") - 1))
        source.replace(position, sizeof("row_remaining") - 1, "frame.row_remaining");
    const std::string field = "int bricks[BRICK_COUNT];";
    const auto field_at = source.find(field);
    tt::expect(field_at != std::string::npos, "Frame template contains the brick array field");
    if (field_at == std::string::npos) return;
    source.insert(field_at + field.size(), " int row_remaining[ROWS];");
    auto image = subleq::tests::fixtures::compile_subleq(source);
    tt::expect(image && image->exports.size() == 2,
               "test-visible row counters compile from the production game source");
    if (!image) return;
    Machine machine;
    if (!machine.load(*image)) { tt::expect(false, "row counter image loads"); return; }
    bool consistent = true;
    for (int tick = 0; tick <= 51 && consistent; ++tick) {
        if (!machine.submit_inputs({{"direction", {0}}})) { consistent = false; break; }
        bool published = false;
        for (int call = 0; call < 10'000; ++call) {
            auto step = machine.run(100'000);
            if (!step) break;
            if (step->status == Status::budget_exhausted) continue;
            published = step->status == Status::frame_ready;
            break;
        }
        if (!published) { consistent = false; break; }
        const auto snapshot = machine.published_frame();
        if (!snapshot) { consistent = false; break; }
        const auto frame = std::ranges::find_if(*snapshot,
            [](const auto& item) { return item.name == "frame"; });
        if (frame == snapshot->end() || frame->values.size() != 79) {
            consistent = false;
            break;
        }
        Cell total = 0;
        for (std::size_t row = 0; row < 5; ++row) {
            const auto first = frame->values.begin() + 24 + row * 10;
            const auto live = static_cast<Cell>(std::count(first, first + 10, Cell{1}));
            consistent &= frame->values[74 + row] == live;
            total += frame->values[74 + row];
        }
        consistent &= total == frame->values[23];
    }
    tt::expect(consistent,
               "every row counter equals its live bricks through the first collision and score update");
}

void adjacent_brick_scan_order_counterexample() {
    const auto compiled = load_image();
    tt::expect(compiled.has_value(), "compiled Breakout image exists for math counterexample");
    if (!compiled) return;
    auto scenario = after_initial_frame(*compiled);
    tt::expect(scenario.has_value(), "initial Breakout state is available for collision unit setup");
    if (!scenario) return;
    const auto base = scenario->frame_base;
    scenario->image.image[base + 11] = 82 * 256 + 192; // 82.75 px
    scenario->image.image[base + 12] = 160 * 256 + 64; // 160.25 px
    scenario->image.image[base + 13] = -4 * 256;
    scenario->image.image[base + 14] = -3 * 256;

    Machine collision;
    if (!collision.load(scenario->image) ||
        !collision.submit_inputs({{"direction", {0}}})) {
        tt::expect(false, "derived real machine snapshot loads as a unit-test state");
        return;
    }
    const auto frame = next_frame(collision);
    tt::expect(frame && frame->size() == 74, "counterexample tick publishes a full frame");
    if (!frame || frame->size() != 74) return;
    tt::expect((*frame)[24 + 40] == 1 && (*frame)[24 + 41] == 0 &&
               (*frame)[22] == 10 && (*frame)[23] == 49,
               "circle sweep hits brick 41 first and leaves nearby brick 40 intact");
}

void final_brick_wins_before_loss() {
    const auto compiled = load_image();
    tt::expect(compiled.has_value(), "compiled Breakout image exists for final-brick state");
    if (!compiled) return;
    auto scenario = after_initial_frame(*compiled);
    tt::expect(scenario.has_value(), "final-brick unit setup starts after initial publication");
    if (!scenario) return;
    const auto base = scenario->frame_base;
    for (std::size_t index = 0; index < 50; ++index)
        scenario->image.image[base + 24 + index] = index == 41 ? 1 : 0;
    scenario->image.image[base + 22] = 490;
    scenario->image.image[base + 23] = 1;
    scenario->image.image[base + 11] = 82 * 256 + 192;
    scenario->image.image[base + 12] = 160 * 256 + 64;
    scenario->image.image[base + 13] = -4 * 256;
    scenario->image.image[base + 14] = -3 * 256;
    Machine machine;
    if (!machine.load(scenario->image) ||
        !machine.submit_inputs({{"direction", {0}}})) {
        tt::expect(false, "final-brick state loads");
        return;
    }
    const auto frame = next_frame(machine);
    tt::expect(frame && frame->size() == 74, "final win frame publishes");
    if (!frame || frame->size() != 74) return;
    tt::expect((*frame)[21] == 1 && (*frame)[22] == 500 && (*frame)[23] == 0 &&
               (*frame)[24 + 41] == 0,
               "last brick sets WIN and publishes score before termination");
    tt::expect(halts_after_final_frame(machine), "final WIN frame is followed by halt");
}

void ball_below_board_loses() {
    const auto compiled = load_image();
    tt::expect(compiled.has_value(), "compiled Breakout image exists for loss state");
    if (!compiled) return;
    auto scenario = after_initial_frame(*compiled);
    tt::expect(scenario.has_value(), "loss unit setup starts after initial publication");
    if (!scenario) return;
    const auto base = scenario->frame_base;
    scenario->image.image[base + 11] = 10 * 256;
    scenario->image.image[base + 12] = 487 * 256;
    scenario->image.image[base + 13] = 0;
    scenario->image.image[base + 14] = 4 * 256;
    Machine machine;
    if (!machine.load(scenario->image) ||
        !machine.submit_inputs({{"direction", {0}}})) {
        tt::expect(false, "loss state loads");
        return;
    }
    const auto frame = next_frame(machine);
    tt::expect(frame && frame->size() == 74, "final loss frame publishes");
    if (!frame || frame->size() != 74) return;
    tt::expect((*frame)[21] == 2 && (*frame)[22] == 0 && (*frame)[23] == 50,
               "ball fully below the board sets LOSE without changing bricks");
    tt::expect(halts_after_final_frame(machine), "final LOSE frame is followed by halt");
}

void brick_sweep_matches_independent_unit_oracle() {
    const auto compiled = load_image();
    tt::expect(compiled.has_value(), "compiled Breakout image exists for physics oracle");
    if (!compiled) return;
    const auto initial = after_initial_frame(*compiled);
    tt::expect(initial.has_value(), "oracle cases start after initial frame");
    if (!initial) return;

    std::array<Cell, 50> all_live{};
    all_live.fill(1);
    std::array<Cell, 50> corner_only{};
    corner_only[41] = 1;
    std::array<breakout_reference::State, 3> cases{{
        {82 * 256 + 192, 160 * 256 + 64, -4 * 256, -3 * 256, all_live},
        {470 * 256, 160 * 256, 3 * 256, -4 * 256, all_live},
        {19431, 33684, 4 * 256, -3 * 256, corner_only},
    }};
    for (auto& oracle : cases) {
        auto scenario = *initial;
        const auto base = scenario.frame_base;
        scenario.image.image[base + 11] = oracle.x;
        scenario.image.image[base + 12] = oracle.y;
        scenario.image.image[base + 13] = oracle.vx;
        scenario.image.image[base + 14] = oracle.vy;
        for (std::size_t index = 0; index < oracle.bricks.size(); ++index)
            scenario.image.image[base + 24 + index] = oracle.bricks[index];
        const auto live = std::ranges::count(oracle.bricks, Cell{1});
        scenario.image.image[base + 22] = static_cast<Cell>(10 * (50 - live));
        scenario.image.image[base + 23] = static_cast<Cell>(live);
        breakout_reference::advance_bricks_one_tick(oracle);

        Machine machine;
        if (!machine.load(scenario.image) ||
            !machine.submit_inputs({{"direction", {0}}})) {
            tt::expect(false, "oracle case machine setup succeeds");
            continue;
        }
        const auto frame = next_frame(machine);
        tt::expect(frame && frame->size() == 74, "oracle case publishes a complete frame");
        if (!frame || frame->size() != 74) continue;
        const auto expected_live = std::ranges::count(oracle.bricks, Cell{1});
        tt::expect((*frame)[11] == oracle.x && (*frame)[12] == oracle.y &&
                   (*frame)[13] == oracle.vx && (*frame)[14] == oracle.vy,
                   "compiled circle sweep agrees with independent unit-by-unit geometry");
        tt::expect(std::equal(oracle.bricks.begin(), oracle.bricks.end(), frame->begin() + 24) &&
                   (*frame)[22] == 10 * (50 - expected_live) && (*frame)[23] == expected_live,
                   "compiled brick removal and score agree with independent oracle");
    }
}

void wall_rebounds() {
    const auto compiled = load_image();
    if (!compiled) { tt::expect(false, "wall test image exists"); return; }
    const auto initial = after_initial_frame(*compiled);
    if (!initial) { tt::expect(false, "wall test starts after initial frame"); return; }
    for (const bool left : {true, false}) {
        auto scenario = *initial;
        const auto base = scenario.frame_base;
        const Cell wall = left ? 6 * 256 : (640 - 6) * 256;
        scenario.image.image[base + 11] = wall + (left ? 100 : -100);
        scenario.image.image[base + 12] = 300 * 256;
        scenario.image.image[base + 13] = left ? -4 * 256 : 4 * 256;
        scenario.image.image[base + 14] = 0;
        const auto frame = run_one_tick(scenario, 0);
        tt::expect(frame && frame->size() == 74, "wall case publishes a frame");
        if (!frame || frame->size() != 74) continue;
        tt::expect((*frame)[11] == wall + (left ? 768 : -768) &&
                   (*frame)[13] == (left ? 4 * 256 : -4 * 256),
                   "wall clamps at ball radius and reverses horizontal velocity");
    }
    auto ceiling = *initial;
    const auto base = ceiling.frame_base;
    ceiling.image.image[base + 11] = 200 * 256;
    ceiling.image.image[base + 12] = 6 * 256 + 100;
    ceiling.image.image[base + 13] = 0;
    ceiling.image.image[base + 14] = -4 * 256;
    const auto frame = run_one_tick(ceiling, 0);
    tt::expect(frame && frame->size() == 74, "top wall case publishes a frame");
    if (frame && frame->size() == 74)
        tt::expect((*frame)[12] == 6 * 256 + 768 && (*frame)[14] == 4 * 256,
                   "top wall clamps at radius and reverses vertical velocity");
}

void paddle_center_and_edges() {
    const auto compiled = load_image();
    if (!compiled) { tt::expect(false, "paddle test image exists"); return; }
    const auto initial = after_initial_frame(*compiled);
    if (!initial) { tt::expect(false, "paddle test starts after initial frame"); return; }
    struct Contact { Cell x, expected_vx, expected_vy; };
    constexpr std::array<Contact, 3> contacts{{
        {320 * 256, 1 * 256, -5 * 256},
        {282 * 256, -4 * 256, -3 * 256},
        {358 * 256, 4 * 256, -3 * 256},
    }};
    for (const auto& contact : contacts) {
        auto scenario = *initial;
        const auto base = scenario.frame_base;
        scenario.image.image[base + 11] = contact.x;
        scenario.image.image[base + 12] = 443 * 256;
        scenario.image.image[base + 13] = 0;
        scenario.image.image[base + 14] = 4 * 256;
        const auto frame = run_one_tick(scenario, 0);
        tt::expect(frame && frame->size() == 74, "paddle contact publishes a frame");
        if (!frame || frame->size() != 74) continue;
        tt::expect((*frame)[13] == contact.expected_vx &&
                   (*frame)[14] == contact.expected_vy &&
                   (*frame)[12] < 444 * 256,
                   "center and edge zones select upward rebound speed");
    }
}

void paddle_stays_inside_board() {
    const auto compiled = load_image();
    if (!compiled) { tt::expect(false, "paddle limit image exists"); return; }
    const auto initial = after_initial_frame(*compiled);
    if (!initial) { tt::expect(false, "paddle limit starts after initial frame"); return; }
    for (const bool left : {true, false}) {
        auto scenario = *initial;
        const auto base = scenario.frame_base;
        const Cell boundary = left ? 0 : (640 - 96) * 256;
        scenario.image.image[base + 16] = boundary;
        const auto frame = run_one_tick(scenario, left ? -1 : 1);
        tt::expect(frame && frame->size() == 74, "paddle limit publishes a frame");
        if (frame && frame->size() == 74)
            tt::expect((*frame)[16] == boundary,
                       "input cannot move paddle beyond left or right board boundary");
    }
}

void substeps_preserve_nondivisible_displacement() {
    const auto compiled = load_image();
    if (!compiled) { tt::expect(false, "substep image exists"); return; }
    const auto initial = after_initial_frame(*compiled);
    if (!initial) { tt::expect(false, "substep case starts after initial frame"); return; }
    auto scenario = *initial;
    const auto base = scenario.frame_base;
    scenario.image.image[base + 11] = 320 * 256;
    scenario.image.image[base + 12] = 360 * 256;
    scenario.image.image[base + 13] = 5;
    scenario.image.image[base + 14] = -5;
    const auto frame = run_one_tick(scenario, 0);
    tt::expect(frame && frame->size() == 74, "nondivisible velocity publishes a frame");
    if (frame && frame->size() == 74)
        tt::expect((*frame)[11] == 320 * 256 + 5 &&
                   (*frame)[12] == 360 * 256 - 5,
                   "four integer substeps sum to the original signed displacement");
}

void instruction_budget_and_reset_preserve_game_frames() {
    const auto image = load_image();
    tt::expect(image.has_value(), "compiled Breakout image exists for budget comparison");
    if (!image) return;
    Machine whole;
    Machine fresh;
    if (!whole.load(*image) || !fresh.load(*image)) {
        tt::expect(false, "both real Breakout machines load the same image");
        return;
    }
    const auto initial_memory = fresh.memory();
    const auto baseline = play_input_sequence(whole, BudgetPolicy::large);
    tt::expect(baseline && baseline->size() == 4,
               "large budget publishes initial frame and three input ticks");
    if (!baseline || baseline->size() != 4) return;
    for (auto policy : {BudgetPolicy::one, BudgetPolicy::seven, BudgetPolicy::seeded}) {
        Machine sliced;
        if (!sliced.load(*image)) {
            tt::expect(false, "sliced Breakout image loads");
            continue;
        }
        const auto observed = play_input_sequence(sliced, policy);
        tt::expect(observed && *observed == *baseline,
                   "instruction slicing preserves complete game memory and published frames");
    }
    tt::expect(whole.reset().has_value() && whole.memory() == initial_memory &&
               whole.pending_input_version() == 0 &&
               whole.latched_input_version() == 0 &&
               !whole.published_frame(),
               "reset restores initial code, data, versions and publication state");
    const auto replayed = play_input_sequence(whole, BudgetPolicy::large);
    tt::expect(replayed && *replayed == *baseline,
               "replaying the same input sequence after reset is identical");
}
void consecutive_bricks_match_independent_oracle() {
    const auto compiled = load_image();
    tt::expect(compiled.has_value(), "compiled image exists for two consecutive brick hits");
    if (!compiled) return;
    auto scenario = after_initial_frame(*compiled);
    tt::expect(scenario.has_value(), "initial frame supplies legal two-hit test state");
    if (!scenario) return;
    const auto base = scenario->frame_base;
    breakout_reference::State oracle{19200, 41729, 768, -1024, {}};
    oracle.bricks.fill(1);
    scenario->image.image[base + 11] = oracle.x;
    scenario->image.image[base + 12] = oracle.y;
    scenario->image.image[base + 13] = oracle.vx;
    scenario->image.image[base + 14] = oracle.vy;
    Machine machine;
    if (!machine.load(scenario->image)) {
        tt::expect(false, "two-hit state loads");
        return;
    }
    for (int tick = 1; tick <= 2; ++tick) {
        breakout_reference::advance_bricks_one_tick(oracle);
        if (!machine.submit_inputs({{"direction", {0}}})) {
            tt::expect(false, "two-hit input submits");
            return;
        }
        const auto actual = next_frame(machine);
        tt::expect(actual && actual->size() == 74, "two-hit tick publishes complete frame");
        if (!actual || actual->size() != 74) return;
        const auto dead = std::ranges::count(oracle.bricks, Cell{0});
        bool same_bricks = true;
        for (std::size_t index = 0; index < 50; ++index)
            same_bricks &= (*actual)[24 + index] == oracle.bricks[index];
        tt::expect((*actual)[11] == oracle.x && (*actual)[12] == oracle.y &&
                   (*actual)[13] == oracle.vx && (*actual)[14] == oracle.vy &&
                   (*actual)[22] == 10 * dead && (*actual)[23] == 50 - dead &&
                   same_bricks && dead == tick,
                   "each successive brick hit matches independent integer geometry");
    }
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"breakout initial frame"> :
    jh::test::tiny_test::test_definition<"breakout initial frame", &tests::initial_frame> {};
template<> struct jh::test::tiny_test::test<"breakout wall paddle oracle"> :
    jh::test::tiny_test::test_definition<"breakout wall paddle oracle",
        &tests::wall_and_paddle_oracle_boundaries> {};
template<> struct jh::test::tiny_test::test<"breakout corner order oracle"> :
    jh::test::tiny_test::test_definition<"breakout corner order oracle",
        &tests::corner_and_brick_order_oracle_boundaries> {};
template<> struct jh::test::tiny_test::test<"breakout terminal oracle"> :
    jh::test::tiny_test::test_definition<"breakout terminal oracle",
        &tests::win_and_loss_oracle_boundaries> {};
template<> struct jh::test::tiny_test::test<"breakout first paddle tick"> :
    jh::test::tiny_test::test_definition<"breakout first paddle tick", &tests::first_paddle_tick> {};
template<> struct jh::test::tiny_test::test<"breakout first natural brick"> :
    jh::test::tiny_test::test_definition<"breakout first natural brick", &tests::first_brick_from_default_trajectory> {};
template<> struct jh::test::tiny_test::test<"breakout row counters"> :
    jh::test::tiny_test::test_definition<"breakout row counters", &tests::row_remaining_matches_bricks> {};
template<> struct jh::test::tiny_test::test<"breakout adjacent brick order"> :
    jh::test::tiny_test::test_definition<"breakout adjacent brick order", &tests::adjacent_brick_scan_order_counterexample> {};
template<> struct jh::test::tiny_test::test<"breakout final brick win"> :
    jh::test::tiny_test::test_definition<"breakout final brick win", &tests::final_brick_wins_before_loss> {};
template<> struct jh::test::tiny_test::test<"breakout ball lost"> :
    jh::test::tiny_test::test_definition<"breakout ball lost", &tests::ball_below_board_loses> {};
template<> struct jh::test::tiny_test::test<"breakout independent brick oracle"> :
    jh::test::tiny_test::test_definition<"breakout independent brick oracle", &tests::brick_sweep_matches_independent_unit_oracle> {};
template<> struct jh::test::tiny_test::test<"breakout consecutive brick oracle"> :
    jh::test::tiny_test::test_definition<"breakout consecutive brick oracle", &tests::consecutive_bricks_match_independent_oracle> {};
template<> struct jh::test::tiny_test::test<"breakout wall rebounds"> :
    jh::test::tiny_test::test_definition<"breakout wall rebounds", &tests::wall_rebounds> {};
template<> struct jh::test::tiny_test::test<"breakout paddle rebounds"> :
    jh::test::tiny_test::test_definition<"breakout paddle rebounds", &tests::paddle_center_and_edges> {};
template<> struct jh::test::tiny_test::test<"breakout paddle limits"> :
    jh::test::tiny_test::test_definition<"breakout paddle limits", &tests::paddle_stays_inside_board> {};
template<> struct jh::test::tiny_test::test<"breakout substep remainders"> :
    jh::test::tiny_test::test_definition<"breakout substep remainders", &tests::substeps_preserve_nondivisible_displacement> {};
template<> struct jh::test::tiny_test::test<"breakout budget reset replay"> :
    jh::test::tiny_test::test_definition<"breakout budget reset replay", &tests::instruction_budget_and_reset_preserve_game_frames> {};
template<> struct jh::test::tiny_test::session<"breakout native skeleton"> :
    jh::test::tiny_test::session_definition<"breakout native skeleton",
        jh::test::tiny_test::test<"breakout initial frame">,
        jh::test::tiny_test::test<"breakout wall paddle oracle">,
        jh::test::tiny_test::test<"breakout corner order oracle">,
        jh::test::tiny_test::test<"breakout terminal oracle">,
        jh::test::tiny_test::test<"breakout first paddle tick">,
        jh::test::tiny_test::test<"breakout first natural brick">,
        jh::test::tiny_test::test<"breakout row counters">,
        jh::test::tiny_test::test<"breakout adjacent brick order">,
        jh::test::tiny_test::test<"breakout final brick win">,
        jh::test::tiny_test::test<"breakout ball lost">,
        jh::test::tiny_test::test<"breakout independent brick oracle">,
        jh::test::tiny_test::test<"breakout consecutive brick oracle">,
        jh::test::tiny_test::test<"breakout wall rebounds">,
        jh::test::tiny_test::test<"breakout paddle rebounds">,
        jh::test::tiny_test::test<"breakout paddle limits">,
        jh::test::tiny_test::test<"breakout substep remainders">,
        jh::test::tiny_test::test<"breakout budget reset replay">> {};
namespace tests { [[maybe_unused]] const tt::session<"breakout native skeleton"> registered{}; }
