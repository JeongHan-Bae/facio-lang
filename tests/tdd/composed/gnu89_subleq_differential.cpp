#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "backends/gnu89/pipeline.hpp"
#include "backends/subleq/pipeline.hpp"
#include <subleq/runtime/machine.hpp>

extern "C" {
#define FACIO_DECLARATIONS_ONLY
#include "gnu89-host-contract.c"
}

#include <cstdint>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace gnu = facio::compiler::backends::gnu89_target;
namespace sub = facio::compiler::backends::subleq_target;

[[nodiscard]] std::string source_text() {
    std::ifstream input(FACIO_TEST_GNU89_SOURCE);
    return {std::istreambuf_iterator<char>{input}, {}};
}

struct CEvent {
    facio_status status;
    std::uint64_t used;
};

[[nodiscard]] std::optional<CEvent> next_c(facio_state& state,
                                           facio_word budget) {
    std::uint64_t used = 0;
    for (int turn = 0; turn < 1000; ++turn) {
        const auto step = facio_run(&state, budget);
        if (step.used > budget) return std::nullopt;
        used += step.used;
        if (step.status != FA_BUDGET) return CEvent{step.status, used};
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<subleq::runtime::RunResult>
next_guest(subleq::runtime::Machine& machine) {
    for (int turn = 0; turn < 1000; ++turn) {
        auto result = machine.run(500'000);
        if (!result) return std::nullopt;
        if (result->status != subleq::runtime::Status::budget_exhausted)
            return *result;
    }
    return std::nullopt;
}

void compare_guest_events() {
    const auto source = source_text();
    tt::expect(!source.empty(), "tracked GNU89 host source is readable");
    if (source.empty()) return;
    auto middle = facio::compiler::compile(source);
    tt::expect(bool(middle), "the shared source compiles to public Mid IR");
    if (!middle) return;
    auto image = sub::Pipeline{}.generate(*middle);
    tt::expect(bool(image), "the same Mid IR reaches SUBLEQ");
    if (!image) return;
    subleq::runtime::Machine guest;
    auto loaded = guest.load(*image);
    tt::expect(bool(loaded), "Native SUBLEQ loads the shared source");
    if (!loaded) return;
    facio_state c_state;
    facio_init(&c_state);
    const auto submit = [&](std::int32_t value) {
        const facio_word word = static_cast<facio_word>(value);
        const auto c = facio_submit(&c_state, &word, 1U);
        const auto vm = guest.submit_inputs({{"sample", {value}}});
        tt::expect(c == FA_OK && bool(vm), "both targets accept the same input version");
    };
    const auto event = [&](facio_status c_status,
                           subleq::runtime::Status vm_status) {
        const auto c = next_c(c_state, 1000U);
        const auto vm = next_guest(guest);
        tt::expect(c && vm && c->status == c_status && vm->status == vm_status,
                   "both targets emit the same logical event");
        return c && vm && c->status == c_status && vm->status == vm_status;
    };
    const auto frame = [&](facio_word expected) {
        facio_word c_word = 0;
        const auto vm = guest.published_frame();
        tt::expect(facio_read_frame(&c_state, &c_word, 1U) == FA_OK &&
                   c_word == expected && vm && vm->size() == 1 &&
                   (*vm)[0].values.size() == 1 &&
                   (*vm)[0].values[0] == static_cast<subleq::Cell>(expected),
                   "GNU89 and SUBLEQ publish the same complete frame");
    };

    submit(3);
    if (!event(FA_YIELD, subleq::runtime::Status::yielded)) return;
    submit(5);
    if (!event(FA_PRESENT, subleq::runtime::Status::frame_ready)) return;
    frame(6U);
    submit(7);
    if (!event(FA_WAIT_INPUT, subleq::runtime::Status::waiting_input)) return;
    submit(4);
    if (!event(FA_PRESENT, subleq::runtime::Status::frame_ready)) return;
    frame(11U);
    if (!event(FA_HALT, subleq::runtime::Status::halted)) return;

    facio_reset(&c_state);
    auto reset = guest.reset();
    tt::expect(bool(reset), "both targets reset for the trap route");
    if (!reset) return;
    submit(0);
    const auto c_trap = next_c(c_state, 1000U);
    auto vm_trap = guest.run(500'000);
    for (int turn = 0; turn < 100 && vm_trap &&
         vm_trap->status == subleq::runtime::Status::budget_exhausted; ++turn)
        vm_trap = guest.run(500'000);
    const auto fault = facio_last_fault(&c_state);
    const auto guest_fault = guest.language_trap();
    tt::expect(c_trap && c_trap->status == FA_TRAP &&
               fault.reason == FA_FAULT_EXPLICIT &&
               !vm_trap && vm_trap.error() ==
                   subleq::runtime::MachineError::program_trap &&
               guest_fault && guest_fault->reason ==
                   subleq::LanguageTrapReason::explicit_trap &&
               fault.begin == guest_fault->source.begin &&
               fault.end == guest_fault->source.end,
               "both targets trap at the same source interval");
}

void compare_gnu89_slices() {
    const auto source = source_text();
    auto middle = facio::compiler::compile(source);
    tt::expect(bool(middle), "slice comparison source compiles");
    if (!middle) return;
    auto artifact = gnu::Pipeline{}.generate(*middle);
    tt::expect(bool(artifact), "GNU89 layout is available for live-state comparison");
    if (!artifact) return;
    const auto& layout = artifact->layout;
    tt::expect(layout.total_state_cells ==
                   sizeof(facio_state::cells) / sizeof(facio_word),
               "linked GNU89 C and target layout have the same state width");
    if (layout.total_state_cells !=
        sizeof(facio_state::cells) / sizeof(facio_word)) return;
    facio_state sliced;
    facio_state large;
    facio_init(&sliced);
    facio_init(&large);
    std::uint64_t sliced_steps = 0;
    std::uint64_t large_steps = 0;
    const auto submit = [&](facio_word value) {
        tt::expect(facio_submit(&sliced, &value, 1U) == FA_OK &&
                   facio_submit(&large, &value, 1U) == FA_OK,
                   "both GNU89 slices receive the same version at one event boundary");
    };
    const auto compare = [&](facio_status expected) {
        const auto a = next_c(sliced, 1U);
        const auto b = next_c(large, 1000U);
        tt::expect(a && b && a->status == expected && b->status == expected,
                   "both budgets reach the same language event");
        if (!a || !b || a->status != expected || b->status != expected)
            return false;
        sliced_steps += a->used;
        large_steps += b->used;
        bool same = sliced_steps == large_steps;
        const auto region = [&](std::uint64_t offset, std::uint64_t count) {
            for (std::uint64_t index = 0; index < count; ++index)
                if (sliced.cells[offset + index] != large.cells[offset + index])
                    return false;
            return true;
        };
        same &= region(0, layout.persistent_cells);
        same &= region(layout.pending_input_start, layout.pending_input_cells);
        same &= region(layout.pending_input_alternate_start,
                       layout.pending_input_cells);
        same &= region(layout.published_output_start, layout.published_output_cells);
        same &= region(layout.published_staging_start, layout.published_staging_cells);
        same &= region(layout.control_start, layout.control_cells);
        tt::expect(same, "same artifact preserves live objects, versions, PC and cumulative steps");
        return same;
    };
    submit(3U);
    if (!compare(FA_YIELD)) return;
    submit(5U);
    if (!compare(FA_PRESENT)) return;
    submit(7U);
    if (!compare(FA_WAIT_INPUT)) return;
    submit(4U);
    if (!compare(FA_PRESENT)) return;
    compare(FA_HALT);
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"GNU89 and SUBLEQ events"> :
    jh::test::tiny_test::test_definition<"GNU89 and SUBLEQ events",
        &tests::compare_guest_events> {};
template<> struct jh::test::tiny_test::test<"GNU89 budget slices"> :
    jh::test::tiny_test::test_definition<"GNU89 budget slices",
        &tests::compare_gnu89_slices> {};
template<> struct jh::test::tiny_test::session<"GNU89 differential"> :
    jh::test::tiny_test::session_definition<"GNU89 differential",
        jh::test::tiny_test::test<"GNU89 and SUBLEQ events">,
        jh::test::tiny_test::test<"GNU89 budget slices"> > {};
namespace tests { [[maybe_unused]] const tt::session<"GNU89 differential"> registered{}; }
