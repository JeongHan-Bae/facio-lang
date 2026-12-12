#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "backends/subleq/pipeline.hpp"
#include "backends/subleq/debug/source_call_decoder.hpp"
#include "implementations/lowering/mid_executor.hpp"
#include <subleq/runtime/machine.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <span>
#include <vector>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace backend = facio::compiler::backends::subleq_target;

[[nodiscard]] std::optional<subleq::runtime::Status> next_event(
    subleq::runtime::Machine& machine, std::uint32_t budget) {
    for (std::size_t turn = 0; turn < 1'000'000; ++turn) {
        const auto event = machine.run(budget);
        if (!event) return std::nullopt;
        if (event->status != subleq::runtime::Status::budget_exhausted)
            return event->status;
    }
    return std::nullopt;
}

[[nodiscard]] std::vector<subleq::Cell> request_words(std::int32_t version) {
    std::vector<subleq::Cell> words(20);
    for (std::size_t cell = 0; cell < words.size(); ++cell)
        words[cell] = version * 100 + static_cast<std::int32_t>(cell);
    return words;
}

[[nodiscard]] bool frame_equals(subleq::runtime::Machine& machine,
                                const std::vector<subleq::Cell>& expected) {
    const auto frame = machine.published_frame();
    return frame && frame->size() == 1 && (*frame)[0].name == "data" &&
           (*frame)[0].values == expected;
}

void input_version_latching() {
    for (int mode = 0; mode < 4; ++mode) {
        const auto filename = std::string{"input_version/probe"} +
            (mode == 3 ? "2" : std::to_string(mode)) + ".facio";
        const auto path = std::filesystem::path{FACIO_FIXTURE_ROOT} /
            filename;
        std::ifstream input(path);
        tt::expect(bool(input), "input-version source opens");
        if (!input) continue;
        const std::string source{std::istreambuf_iterator<char>{input}, {}};
        const auto middle = facio::compiler::compile(source);
        tt::expect(bool(middle), "input-version source compiles");
        if (!middle) continue;
        const auto image = backend::Pipeline{}.generate(*middle);
        tt::expect(bool(image), "input-version image assembles");
        if (!image) continue;
        for (const std::uint32_t budget : {1U, 7U, 1'000'000U}) {
            for (const int final_version : {3, 7}) {
                subleq::runtime::Machine machine;
                bool correct = bool(machine.load(*image));
                if (!correct) {
                    tt::expect(false, "input-version Native image loads");
                    continue;
                }
                const auto submit = [&](int version) {
                    return bool(machine.submit_inputs(
                        {{"request", request_words(version)}}));
                };
                if (mode != 0) {
                    correct &= submit(1);
                    const auto first = next_event(machine, 1'000'000);
                    correct &= first && *first == (mode == 1
                        ? subleq::runtime::Status::frame_ready
                        : subleq::runtime::Status::yielded);
                    if (mode == 1) correct &= frame_equals(machine, request_words(1));
                    if (mode == 3) {
                        const auto wait1 = next_event(machine, 1'000'000);
                        const auto wait2 = machine.run(1'000'000);
                        correct &= wait1 == subleq::runtime::Status::waiting_input;
                        correct &= !wait2 && wait2.error() ==
                            subleq::runtime::MachineError::input_required;
                    }
                }
                correct &= submit(3);
                const auto cut = machine.run(1);
                correct &= cut && cut->status ==
                    subleq::runtime::Status::budget_exhausted && cut->instructions == 1;
                correct &= submit(final_version);
                const auto zero = machine.run(0);
                correct &= zero && zero->status ==
                    subleq::runtime::Status::budget_exhausted && zero->instructions == 0;
                const auto after_cut = next_event(machine, budget);
                correct &= after_cut == subleq::runtime::Status::yielded;
                const auto first_frame = next_event(machine, budget);
                correct &= first_frame == subleq::runtime::Status::frame_ready &&
                    frame_equals(machine, request_words(3));
                correct &= next_event(machine, budget) == subleq::runtime::Status::frame_ready &&
                    frame_equals(machine, request_words(final_version));
                correct &= next_event(machine, budget) == subleq::runtime::Status::halted;
                tt::expect(correct, "Native preserves pinned and latest input versions across " +
                    std::to_string(mode) + "/" + std::to_string(budget) + "/" +
                    std::to_string(final_version));
            }
        }
    }
}

} // namespace tests

#define FACIO_CASE(label, function) \
    template<> struct jh::test::tiny_test::test<label> : \
        jh::test::tiny_test::test_definition<label, &tests::function> {};
FACIO_CASE("Input version latching", input_version_latching)
#undef FACIO_CASE

template<> struct jh::test::tiny_test::session<"Native input version schedules"> :
    jh::test::tiny_test::session_definition<"Native input version schedules",
        jh::test::tiny_test::test<"Input version latching"> > {};
namespace tests { [[maybe_unused]] const tt::session<"Native input version schedules"> registered{}; }
