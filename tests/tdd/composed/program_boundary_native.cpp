#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <subleq/runtime/machine.hpp>
#include "json_program.hpp"

#include <algorithm>
#include <fstream>
#include <optional>
#include <vector>

namespace tests {
namespace tt = jh::test::tiny_test;

std::optional<subleq::runtime::Status> next_event(subleq::runtime::Machine& machine) {
    for (std::size_t slice = 0; slice < 10'000; ++slice) {
        const auto result = machine.run(100'000);
        if (!result) return std::nullopt;
        if (result->status != subleq::runtime::Status::budget_exhausted)
            return result->status;
    }
    return std::nullopt;
}

void complete_program_boundary_on_native() {
    std::ifstream source(PROGRAM_BOUNDARY_IMAGE);
    tt::expect(bool(source), "compiler-generated boundary image opens");
    if (!source) return;
    const auto image = subleq::runtime::adapters::read_program(source);
    const auto request = std::ranges::find_if(image.exports,
        [](const auto& item) { return item.name == "request"; });
    const auto frame = std::ranges::find_if(image.exports,
        [](const auto& item) { return item.name == "frame"; });
    tt::expect(image.exports.size() == 2 &&
               request != image.exports.end() && request->length == 3 &&
               frame != image.exports.end() && frame->length == 2,
               "one complete Input and Output root have deterministic recursive layouts");
    subleq::runtime::Machine machine;
    const auto loaded = machine.load(image);
    tt::expect(bool(loaded), "single-root image loads");
    if (!loaded) return;
    tt::expect(!machine.submit_inputs({{"request", {1, 2}}}) &&
               machine.pending_input_version() == 0,
               "incomplete host transport does not replace the pending Input value");
    tt::expect(bool(machine.submit_inputs({{"request", {1, 2, 3}}})),
               "host supplies the complete first Input value");
    const auto first = next_event(machine);
    const auto first_frame = machine.published_frame();
    tt::expect(first == subleq::runtime::Status::frame_ready && first_frame &&
               *first_frame == subleq::runtime::FrameSnapshot{{"frame", {1, 0}}},
               "first publication contains the complete Output root");

    tt::expect(bool(machine.submit_inputs({{"request", {0, 7, 11}}})),
               "host supplies one new complete Input value");
    const auto second = next_event(machine);
    const auto second_frame = machine.published_frame();
    tt::expect(second == subleq::runtime::Status::frame_ready && second_frame &&
               *second_frame == subleq::runtime::FrameSnapshot{{"frame", {1, 18}}},
               "next publication preserves the unchanged flag and updates the total");
    tt::expect(next_event(machine) == subleq::runtime::Status::halted,
               "entry fallthrough halts after the two complete publications");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"Native single-root boundary"> :
    jh::test::tiny_test::test_definition<"Native single-root boundary",
        &tests::complete_program_boundary_on_native> {};
template<> struct jh::test::tiny_test::session<"Native program boundary"> :
    jh::test::tiny_test::session_definition<"Native program boundary",
        jh::test::tiny_test::test<"Native single-root boundary">> {};
namespace tests { [[maybe_unused]] const tt::session<"Native program boundary"> registered{}; }
