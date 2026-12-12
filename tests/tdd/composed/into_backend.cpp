#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "backends/subleq/pipeline.hpp"
#include <subleq/runtime/machine.hpp>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace backend = facio::compiler::backends::subleq_target;

std::optional<subleq::ProgramImage> image_of(std::string_view source) {
    auto language = facio::compiler::compile(source);
    tt::expect(bool(language), "real FacIO source compiles to public Mid IR");
    if (!language) return std::nullopt;
    auto image = backend::Pipeline{}.generate(*language);
    tt::expect(bool(image), "public Mid IR lowers to a SUBLEQ Program Image");
    if (!image) return std::nullopt;
    return std::move(*image);
}

bool set_input(subleq::ProgramImage& image, std::string_view name, subleq::Cell value,
               std::size_t offset = 0) {
    const auto found = std::ranges::find_if(image.exports, [&](const auto& binding) {
        return binding.name == name;
    });
    if (found == image.exports.end() || offset >= found->length ||
        found->address + offset >= image.image.size())
        return false;
    image.image[found->address + offset] = value;
    return true;
}

std::optional<subleq::Cell> exported(const subleq::ProgramImage& image,
                                     const subleq::runtime::Machine& machine,
                                     std::string_view name, std::size_t offset = 0) {
    const auto found = std::ranges::find_if(image.exports, [&](const auto& binding) {
        return binding.name == name;
    });
    if (found == image.exports.end() || offset >= found->length ||
        found->address + offset >= machine.memory().size()) return std::nullopt;
    return machine.memory()[found->address + offset];
}

void first_argument_fault_reaches_real_machine() {
    for (const auto [source, reason, marker] : {
        std::tuple{
            std::string_view{"struct Inputs { int i; int d; }; input Inputs inputs; "
                "output int marker; int slots[2]; "
                "procedure store(into int dest, int value) { marker = 1; present(); dest = value; } "
                "store(slots[inputs.i], 1 / inputs.d);"},
            subleq::LanguageTrapReason::array_bounds, std::string_view{"slots[inputs.i]"}},
        std::tuple{
            std::string_view{"struct Inputs { int i; int d; }; input Inputs inputs; "
                "output int marker; int slots[2]; "
                "procedure store(int value, into int dest) { marker = 1; present(); dest = value; } "
                "store(1 / inputs.d, slots[inputs.i]);"},
            subleq::LanguageTrapReason::division_by_zero, std::string_view{"1 / inputs.d"}}}) {
        auto image = image_of(source);
        if (!image) continue;
        tt::expect(set_input(*image, "inputs", 2) && set_input(*image, "inputs", 0, 1),
                   "runtime input addresses are available");
        subleq::runtime::Machine machine;
        tt::expect(bool(machine.load(*image)), "fault-order image loads in Native VM");
        const auto result = machine.run(subleq::max_instruction_budget);
        const auto trap = machine.language_trap();
        tt::expect(!result && result.error() == subleq::runtime::MachineError::program_trap &&
                   trap && trap->reason == reason && trap->source.begin == source.rfind(marker) &&
                   exported(*image, machine, "marker") == 0 && !machine.published_frame(),
                   "Native VM traps at the earliest call actual before entering the procedure");
    }
}

void later_fault_precedes_overlap_on_real_machine() {
    constexpr std::string_view source =
        "struct Inputs { int i; int j; int d; }; input Inputs inputs; "
        "output int marker; int slots[2]; "
        "procedure pair(into int first, into int second, int value) { "
        "marker = 1; present(); first = value; second = value; } "
        "pair(slots[inputs.i], slots[inputs.j], 1 / inputs.d);";
    for (const auto [divisor, reason] : {
        std::pair{0, subleq::LanguageTrapReason::division_by_zero},
        std::pair{1, subleq::LanguageTrapReason::target_overlap}}) {
        auto image = image_of(source);
        if (!image) continue;
        tt::expect(set_input(*image, "inputs", 0) &&
                   set_input(*image, "inputs", 0, 1) &&
                   set_input(*image, "inputs", divisor, 2),
                   "overlap inputs reach the image");
        subleq::runtime::Machine machine;
        tt::expect(bool(machine.load(*image)), "overlap image loads");
        const auto result = machine.run(subleq::max_instruction_budget);
        const auto trap = machine.language_trap();
        tt::expect(!result && result.error() == subleq::runtime::MachineError::program_trap &&
                   trap && trap->reason == reason &&
                   exported(*image, machine, "marker") == 0 && !machine.published_frame(),
                   "Native VM checks overlap only after all later value arguments succeed");
    }
}

void nested_projection_checks_outer_index_first() {
    constexpr std::string_view source =
        "struct Row { int cells[2]; }; "
        "struct Inputs { int i; int j; int d; }; input Inputs inputs; "
        "output int marker; Row rows[2]; "
        "procedure put(into int dst) { marker = 1; present(); dst = 9; } "
        "put(rows[inputs.i].cells[inputs.j / inputs.d]);";
    auto image = image_of(source);
    if (!image) return;
    tt::expect(set_input(*image, "inputs", 2) &&
               set_input(*image, "inputs", 0, 1) &&
               set_input(*image, "inputs", 0, 2), "nested index inputs reach the image");
    subleq::runtime::Machine machine;
    tt::expect(bool(machine.load(*image)), "nested index image loads");
    const auto result = machine.run(subleq::max_instruction_budget);
    const auto trap = machine.language_trap();
    tt::expect(!result && result.error() == subleq::runtime::MachineError::program_trap &&
               trap && trap->reason == subleq::LanguageTrapReason::array_bounds &&
               trap->source.begin == source.rfind("rows[inputs.i]") &&
               exported(*image, machine, "marker") == 0 && !machine.published_frame(),
               "Native VM reports outer bounds before evaluating the inner divisor");
}

void frozen_target_survives_native_budget_resume() {
    constexpr std::string_view source =
        "int i = 0; output int slots[2]; "
        "procedure store(into int dst) { i = 1; present(); dst = 7; } "
        "store(slots[i]); present();";
    auto image = image_of(source);
    if (!image) return;
    subleq::runtime::Machine large;
    subleq::runtime::Machine small;
    tt::expect(bool(large.load(*image)) && bool(small.load(*image)),
               "same image loads for both Native budgets");
    const auto drive = [](subleq::runtime::Machine& machine, std::uint32_t budget) {
        std::vector<subleq::runtime::FrameSnapshot> frames;
        bool halted = false;
        for (std::size_t i = 0; i < 100'000; ++i) {
            const auto outcome = machine.run(budget);
            if (!outcome) return std::pair{false, frames};
            if (outcome->status == subleq::runtime::Status::frame_ready) {
                if (!machine.published_frame()) return std::pair{false, frames};
                frames.push_back(*machine.published_frame());
            }
            if (outcome->status == subleq::runtime::Status::halted) {
                halted = true;
                break;
            }
            if (outcome->status != subleq::runtime::Status::frame_ready &&
                outcome->status != subleq::runtime::Status::budget_exhausted)
                return std::pair{false, frames};
        }
        return std::pair{halted, frames};
    };
    const auto [large_halted, large_frames] = drive(large, subleq::max_instruction_budget);
    const auto [small_halted, small_frames] = drive(small, 1);
    tt::expect(large_halted && small_halted && large_frames.size() == 2 &&
               small_frames == large_frames,
               "single-instruction resumes publish exactly the same two complete frames");
    tt::expect(exported(*image, large, "slots", 0) == 7 &&
               exported(*image, large, "slots", 1) == 0 &&
               large.memory() == small.memory() && large.pc() == small.pc() &&
               large.cycles() == small.cycles(),
               "frozen caller selector writes only slot zero and matches full Native machine state");
}

void backend_rejects_injected_output_formal() {
    auto compiled = facio::compiler::compile(
        "output int result; procedure put(int value, into int dst) { dst = value; } put(4, result);");
    if (!compiled) { tt::expect(false, "valid output call compiles"); return; }
    auto live_formal = std::ranges::find_if(compiled->typed.procedures,
        [](const auto& procedure) { return !procedure.parameter_modes.empty(); });
    if (live_formal == compiled->typed.procedures.end()) {
        tt::expect(false, "the generated call retains its value formal");
        return;
    }
    live_formal->parameter_modes.front() =
        facio::compiler::domain::typed_ir::ParameterMode::into;
    auto rejected = backend::Pipeline{}.generate(*compiled);
    tt::expect(!rejected && rejected.error() == facio::compiler::CompileError::invalid_semantic_ast,
               "SUBLEQ target rejects a source-only output formal at its Mid IR input");
}

void nested_early_return_resumes_caller_once() {
    constexpr std::string_view source =
        "struct Results { int result; int after; }; output Results outputs; "
        "procedure once(into int dst) { "
        "while (true) { while (true) { dst = 5; return; } } } "
        "once(outputs.result); outputs.after = 9; present();";
    auto image = image_of(source);
    if (!image) return;
    subleq::runtime::Machine machine;
    tt::expect(bool(machine.load(*image)), "nested-return image loads");
    const auto published = machine.run(subleq::max_instruction_budget);
    tt::expect(published && published->status == subleq::runtime::Status::frame_ready &&
               exported(*image, machine, "outputs", 0) == 5 &&
               exported(*image, machine, "outputs", 1) == 9,
               "nested-loop return writes its output then continues the caller");
    const auto halted = machine.run(subleq::max_instruction_budget);
    tt::expect(halted && halted->status == subleq::runtime::Status::halted &&
               exported(*image, machine, "outputs", 0) == 5 &&
               exported(*image, machine, "outputs", 1) == 9,
               "the early return and caller continuation each execute once");
}

void by_value_input_can_alias_an_output() {
    auto image = image_of(
        "output int result; "
        "procedure increment(int value, into int dst) { dst = value + 1; } "
        "result = 3; increment(result, result); present();");
    if (!image) return;
    subleq::runtime::Machine machine;
    tt::expect(bool(machine.load(*image)), "alias image loads");
    const auto published = machine.run(subleq::max_instruction_budget);
    tt::expect(published && published->status == subleq::runtime::Status::frame_ready &&
               exported(*image, machine, "result") == 4,
               "the value argument snapshots the old result before the output writes it");
}

void earlier_output_write_survives_trap_or_halt() {
    for (const auto [control, expect_trap] : {
        std::pair{std::string_view{"trap();"}, true},
        std::pair{std::string_view{"halt();"}, false}}) {
        const auto source = std::string{"input int stop; "
            "struct Results { int first; int second; }; output Results outputs; "
            "procedure update(into int a, into int b) { a = 4; if (stop) { "} +
            std::string{control} + " } b = 5; } "
            "update(outputs.first, outputs.second); present();";
        auto image = image_of(source);
        if (!image) continue;
        tt::expect(set_input(*image, "stop", 1), "stop input reaches the image");
        subleq::runtime::Machine machine;
        tt::expect(bool(machine.load(*image)), "partial-write image loads");
        const auto outcome = machine.run(subleq::max_instruction_budget);
        const auto stopped = expect_trap
            ? (!outcome && outcome.error() == subleq::runtime::MachineError::program_trap &&
               machine.language_trap() &&
               machine.language_trap()->reason == subleq::LanguageTrapReason::explicit_trap)
            : (outcome && outcome->status == subleq::runtime::Status::halted);
        tt::expect(stopped && exported(*image, machine, "outputs", 0) == 4 &&
                   exported(*image, machine, "outputs", 1) == 0 &&
                   !machine.published_frame(),
                   "a later trap or halt keeps the earlier output write without a frame");
    }
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"Native into argument fault order"> :
    jh::test::tiny_test::test_definition<"Native into argument fault order",
        &tests::first_argument_fault_reaches_real_machine> {};
template<> struct jh::test::tiny_test::test<"Native into overlap order"> :
    jh::test::tiny_test::test_definition<"Native into overlap order",
        &tests::later_fault_precedes_overlap_on_real_machine> {};
template<> struct jh::test::tiny_test::test<"Native into nested selector"> :
    jh::test::tiny_test::test_definition<"Native into nested selector",
        &tests::nested_projection_checks_outer_index_first> {};
template<> struct jh::test::tiny_test::test<"Native into frozen resume"> :
    jh::test::tiny_test::test_definition<"Native into frozen resume",
        &tests::frozen_target_survives_native_budget_resume> {};
template<> struct jh::test::tiny_test::test<"Native into target port rejects residual"> :
    jh::test::tiny_test::test_definition<"Native into target port rejects residual",
        &tests::backend_rejects_injected_output_formal> {};
template<> struct jh::test::tiny_test::test<"Native into nested early return"> :
    jh::test::tiny_test::test_definition<"Native into nested early return",
        &tests::nested_early_return_resumes_caller_once> {};
template<> struct jh::test::tiny_test::test<"Native into input output alias"> :
    jh::test::tiny_test::test_definition<"Native into input output alias",
        &tests::by_value_input_can_alias_an_output> {};
template<> struct jh::test::tiny_test::test<"Native into partial writes"> :
    jh::test::tiny_test::test_definition<"Native into partial writes",
        &tests::earlier_output_write_survives_trap_or_halt> {};
template<> struct jh::test::tiny_test::session<"Native into composition"> :
    jh::test::tiny_test::session_definition<"Native into composition",
        jh::test::tiny_test::test<"Native into argument fault order">,
        jh::test::tiny_test::test<"Native into overlap order">,
        jh::test::tiny_test::test<"Native into nested selector">,
        jh::test::tiny_test::test<"Native into frozen resume">,
        jh::test::tiny_test::test<"Native into target port rejects residual">,
        jh::test::tiny_test::test<"Native into nested early return">,
        jh::test::tiny_test::test<"Native into input output alias">,
        jh::test::tiny_test::test<"Native into partial writes">> {};
namespace tests { [[maybe_unused]] const tt::session<"Native into composition"> registered{}; }
