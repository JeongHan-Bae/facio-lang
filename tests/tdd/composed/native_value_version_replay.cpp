#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "backends/subleq/pipeline.hpp"
#include <subleq/runtime/machine.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace backend = facio::compiler::backends::subleq_target;

struct Expected {
    std::string events;
    std::vector<std::int32_t> frames;
    std::optional<subleq::LanguageTrapReason> error;
    std::string_view fault_text;
};

struct Trace {
    std::string events;
    std::vector<std::int32_t> frames;
    std::optional<subleq::runtime::LanguageTrap> trap;
    std::vector<subleq::Cell> memory;
    subleq::Address pc = 0;
    std::uint64_t cycles = 0;
};

[[nodiscard]] std::string source_of(std::string_view name) {
    const auto path = std::filesystem::path{FACIO_SOURCE_VERSION_FIXTURES} /
        (std::string{name} + ".facio");
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>{input}, {}};
}

[[nodiscard]] std::optional<Trace> run(const subleq::ProgramImage& image,
                                       std::int32_t sample, std::uint32_t budget) {
    subleq::runtime::Machine machine;
    const auto loaded = machine.load(image);
    if (!loaded || !*loaded) return std::nullopt;
    const auto submitted = machine.submit_inputs({{"sample", {sample}}});
    if (!submitted || !*submitted) return std::nullopt;
    Trace trace;
    for (std::size_t turn = 0; turn < 1'000'000; ++turn) {
        const auto event = machine.run(budget);
        if (!event) {
            if (event.error() != subleq::runtime::MachineError::program_trap ||
                !machine.language_trap()) return std::nullopt;
            trace.trap = machine.language_trap();
            const auto again = machine.run(budget);
            if (again || again.error() != subleq::runtime::MachineError::not_resumable ||
                machine.language_trap() != trace.trap) return std::nullopt;
            break;
        }
        if (event->status == subleq::runtime::Status::budget_exhausted)
            continue;
        if (event->status == subleq::runtime::Status::yielded)
            trace.events.push_back('Y');
        else if (event->status == subleq::runtime::Status::frame_ready) {
            const auto frame = machine.published_frame();
            if (!frame || frame->size() != 1 || (*frame)[0].values.size() != 1)
                return std::nullopt;
            trace.events.push_back('P');
            trace.frames.push_back((*frame)[0].values[0]);
        } else if (event->status == subleq::runtime::Status::halted) {
            trace.events.push_back('H');
            break;
        } else return std::nullopt;
    }
    trace.memory = machine.memory().copy();
    trace.pc = machine.pc();
    trace.cycles = machine.cycles();
    return trace;
}

[[nodiscard]] Expected expect_for(std::string_view name, std::int32_t sample) {
    if (name == "bounds-zero")
        return sample == -1
            ? Expected{"", {}, subleq::LanguageTrapReason::division_by_zero,
                       "a[sample + 1] / 0"}
            : Expected{"", {}, subleq::LanguageTrapReason::array_bounds,
                       "a[sample + 1]"};
    if (name == "divisor-reentry")
        return {"P", {8}, subleq::LanguageTrapReason::division_by_zero, "8 / d"};
    if (name == "divisor-into" || name == "divisor-dead") {
        if (sample == 0)
            return {"", {}, subleq::LanguageTrapReason::division_by_zero, "8 / d"};
        return {"PH", {name == "divisor-dead" ? 99 : 8 / sample}, {}, {}};
    }
    if (name == "relay-proof") return {"PH", {79}, {}, {}};
    if (sample != 0 && sample != 1)
        return {"", {}, subleq::LanguageTrapReason::array_bounds, "a[cursor]"};
    const auto value = name == "dynamic-target"
        ? (sample == 0 ? 59 : 75)
        : (sample == 0 ? 7 : 9);
    return {"YPH", {value}, {}, {}};
}

void replay(std::string_view name) {
    const auto source = source_of(name);
    tt::expect(!source.empty(), std::string{name} + " source opens");
    if (source.empty()) return;
    const auto middle = facio::compiler::compile(source);
    tt::expect(bool(middle), std::string{name} + " compiles");
    if (!middle) return;
    const auto image = backend::Pipeline{}.generate(*middle);
    tt::expect(bool(image), std::string{name} + " lowers to SUBLEQ");
    if (!image) return;
    constexpr std::array samples{
        std::numeric_limits<std::int32_t>::min(), -1, 0, 1, 2, 4,
        std::numeric_limits<std::int32_t>::max()};
    for (const auto sample : samples) {
        const auto expected = expect_for(name, sample);
        const auto reference = run(*image, sample, 1'000'000);
        bool matched = reference && reference->events == expected.events &&
            reference->frames == expected.frames &&
            bool(reference->trap) == bool(expected.error);
        if (matched && expected.error) {
            const auto begin = source.find(expected.fault_text);
            matched = begin != std::string::npos &&
                reference->trap->reason == *expected.error &&
                reference->trap->source.begin == begin &&
                reference->trap->source.end == begin + expected.fault_text.size();
        }
        tt::expect(matched, std::string{name} + " Native event and source fault match");
        if (name == "bounds-zero" && (sample == -1 || sample == 0) &&
            reference && reference->trap)
            std::cout << "Native sample=" << sample << " events=" <<
                reference->events << " trap=" <<
                static_cast<int>(reference->trap->reason) << " span=[" <<
                reference->trap->source.begin << ',' <<
                reference->trap->source.end << ")\n";
        if (!reference || !matched) continue;
        for (const auto budget : {1U, 7U}) {
            const auto sliced = run(*image, sample, budget);
            tt::expect(sliced && sliced->events == reference->events &&
                       sliced->frames == reference->frames &&
                       sliced->trap == reference->trap &&
                       sliced->memory == reference->memory &&
                       sliced->pc == reference->pc &&
                       sliced->cycles == reference->cycles,
                       std::string{name} + " Native budget resumes identically");
        }
    }
}

void dynamic_source() { replay("dynamic-source"); }
void dynamic_target() { replay("dynamic-target"); }
void dynamic_overlap() { replay("dynamic-overlap"); }
void relay_proof() { replay("relay-proof"); }
void divisor_into() { replay("divisor-into"); }
void divisor_dead() { replay("divisor-dead"); }
void divisor_reentry() { replay("divisor-reentry"); }
void bounds_zero() { replay("bounds-zero"); }
} // namespace tests

#define FACIO_VALUE_VERSION_NATIVE_CASE(label, function) \
    template<> struct jh::test::tiny_test::test<label> : \
        jh::test::tiny_test::test_definition<label, &tests::function> {};
FACIO_VALUE_VERSION_NATIVE_CASE("Native dynamic source", dynamic_source)
FACIO_VALUE_VERSION_NATIVE_CASE("Native dynamic target", dynamic_target)
FACIO_VALUE_VERSION_NATIVE_CASE("Native dynamic overlap", dynamic_overlap)
FACIO_VALUE_VERSION_NATIVE_CASE("Native relay proof", relay_proof)
FACIO_VALUE_VERSION_NATIVE_CASE("Native divisor into", divisor_into)
FACIO_VALUE_VERSION_NATIVE_CASE("Native divisor dead", divisor_dead)
FACIO_VALUE_VERSION_NATIVE_CASE("Native divisor reentry", divisor_reentry)
FACIO_VALUE_VERSION_NATIVE_CASE("Native bounds before zero", bounds_zero)
#undef FACIO_VALUE_VERSION_NATIVE_CASE

template<> struct jh::test::tiny_test::session<"Native value version replay"> :
    jh::test::tiny_test::session_definition<"Native value version replay",
        jh::test::tiny_test::test<"Native dynamic source">,
        jh::test::tiny_test::test<"Native dynamic target">,
        jh::test::tiny_test::test<"Native dynamic overlap">,
        jh::test::tiny_test::test<"Native relay proof">,
        jh::test::tiny_test::test<"Native divisor into">,
        jh::test::tiny_test::test<"Native divisor dead">,
        jh::test::tiny_test::test<"Native divisor reentry">,
        jh::test::tiny_test::test<"Native bounds before zero"> > {};
namespace tests {
[[maybe_unused]] const tt::session<"Native value version replay"> registered{};
}
