#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "../../fixtures/compile_subleq.hpp"
#include <subleq/runtime/machine.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace tests {
namespace tt = jh::test::tiny_test;

enum class Schedule { whole, single, random, macro_cuts };

struct Stop {
    subleq::runtime::Status status;
    std::optional<subleq::runtime::MachineError> error;
    subleq::Address pc;
    std::uint64_t cycles;
    std::vector<subleq::Cell> memory;
    std::uint64_t input_version;
    std::optional<subleq::runtime::FrameSnapshot> frame;
    bool operator==(const Stop&) const = default;
};

struct Trace {
    std::vector<Stop> stops;
    bool completed = false;
};

Stop stop(const subleq::runtime::Machine& machine, subleq::runtime::Status status,
          std::optional<subleq::runtime::MachineError> error = std::nullopt) {
    const auto frame = machine.published_frame();
    return {status, error, machine.pc(), machine.cycles(), machine.memory().copy(),
            machine.latched_input_version(),
            frame ? std::optional<subleq::runtime::FrameSnapshot>{*frame} : std::nullopt};
}

std::optional<subleq::ProgramImage> image_with_index(std::string_view source, subleq::Cell index) {
    auto image = subleq::tests::fixtures::compile_subleq(source);
    if (!image) return std::nullopt;
    for (const auto& item : image->exports)
        if (item.name == "i" && item.access == "write" && item.length == 1) {
            image->image[item.address] = index;
            return std::move(*image);
        }
    return std::nullopt;
}

std::uint32_t next_budget(Schedule schedule, std::size_t call, std::uint32_t& seed) {
    if (schedule == Schedule::whole) return 500'000;
    if (schedule == Schedule::single) return 1;
    if (schedule == Schedule::random) {
        seed = seed * 1664525u + 1013904223u;
        return 1 + seed % 43;
    }
    constexpr std::uint32_t cuts[]{5, 1, 13, 2, 3, 17, 1, 29, 7, 1, 37};
    return cuts[call % (sizeof(cuts) / sizeof(cuts[0]))];
}

Trace run(const subleq::ProgramImage& image, Schedule schedule) {
    subleq::runtime::Machine machine;
    if (!machine.load(image)) return {};
    Trace trace;
    std::uint32_t seed = 0x5eed1234u;
    for (std::size_t call = 0; call < 2'000'000; ++call) {
        const auto result = machine.run(next_budget(schedule, call, seed));
        if (!result) {
            trace.stops.push_back(stop(machine, machine.status(), result.error()));
            trace.completed = true;
            break;
        }
        if (result->status == subleq::runtime::Status::budget_exhausted) continue;
        trace.stops.push_back(stop(machine, result->status));
        if (result->status == subleq::runtime::Status::halted) {
            trace.completed = true;
            break;
        }
    }
    return trace;
}

void budget_invariance_at_language_events() {
    auto image = image_with_index(
        "input int i; output int answer; int data[3] = [1,2,3]; "
        "answer = data[i] * 7; present(); yield(); "
        "answer = answer / 3; present(); halt();", 2);
    tt::expect(bool(image), "L8 event program compiles to one real Program Image");
    if (!image) return;
    const auto whole = run(*image, Schedule::whole);
    tt::expect(whole.completed && whole.stops.size() == 4 &&
               whole.stops[0].status == subleq::runtime::Status::frame_ready &&
               whole.stops[1].status == subleq::runtime::Status::yielded &&
               whole.stops[2].status == subleq::runtime::Status::frame_ready &&
               whole.stops[3].status == subleq::runtime::Status::halted,
               "L8 baseline emits present, yield, present, halt");
    if (!whole.completed) return;
    for (auto schedule : {Schedule::single, Schedule::random, Schedule::macro_cuts}) {
        const auto sliced = run(*image, schedule);
        tt::expect(sliced.completed && sliced.stops == whole.stops,
                   "L8 instruction budget changes no language event or machine stop state");
    }
}

void budget_invariance_at_language_trap() {
    auto image = image_with_index(
        "input int i; output int data[3]; data[i] = 7; present();", 3);
    tt::expect(bool(image), "L8 trap program compiles to one real Program Image");
    if (!image) return;
    const auto whole = run(*image, Schedule::whole);
    tt::expect(whole.completed && whole.stops.size() == 1 &&
               whole.stops[0].error == subleq::runtime::MachineError::program_trap,
               "L8 baseline commits the bounds language trap");
    if (!whole.completed) return;
    for (auto schedule : {Schedule::single, Schedule::random, Schedule::macro_cuts}) {
        const auto sliced = run(*image, schedule);
        tt::expect(sliced.completed && sliced.stops == whole.stops,
                   "L8 trap reason, source cells and PC are budget independent");
    }
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"L8 event budget invariance"> :
    jh::test::tiny_test::test_definition<"L8 event budget invariance", &tests::budget_invariance_at_language_events> {};
template<> struct jh::test::tiny_test::test<"L8 trap budget invariance"> :
    jh::test::tiny_test::test_definition<"L8 trap budget invariance", &tests::budget_invariance_at_language_trap> {};
template<> struct jh::test::tiny_test::session<"L8 real SUBLEQ budget"> :
    jh::test::tiny_test::session_definition<"L8 real SUBLEQ budget",
        jh::test::tiny_test::test<"L8 event budget invariance">,
        jh::test::tiny_test::test<"L8 trap budget invariance">> {};
namespace tests { [[maybe_unused]] const tt::session<"L8 real SUBLEQ budget"> registered{}; }
