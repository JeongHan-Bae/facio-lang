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

struct Trace {
    std::vector<std::int32_t> frames;
    std::vector<subleq::Cell> memory;
    subleq::Address pc = 0;
    std::uint64_t cycles = 0;
    bool halted = false;
};

[[nodiscard]] std::optional<Trace> run(const subleq::ProgramImage& image,
                                       std::uint32_t budget) {
    subleq::runtime::Machine machine;
    if (!machine.load(image)) return std::nullopt;
    Trace trace;
    for (std::size_t turn = 0; turn < 1'000'000; ++turn) {
        const auto event = machine.run(budget);
        if (!event) return std::nullopt;
        if (event->status == subleq::runtime::Status::budget_exhausted)
            continue;
        if (event->status == subleq::runtime::Status::frame_ready) {
            const auto frame = machine.published_frame();
            if (!frame || frame->size() != 1 || (*frame)[0].name != "result" ||
                (*frame)[0].values.size() != 1) return std::nullopt;
            trace.frames.push_back((*frame)[0].values[0]);
        } else if (event->status == subleq::runtime::Status::halted) {
            trace.halted = true;
            break;
        } else return std::nullopt;
    }
    trace.memory = machine.memory().copy();
    trace.pc = machine.pc();
    trace.cycles = machine.cycles();
    return trace;
}

void replay(std::string_view name) {
    const auto path = std::filesystem::path{FACIO_CALL_BINDING_FIXTURES} /
        (std::string{name} + ".facio");
    std::ifstream input(path);
    tt::expect(bool(input), std::string{name} + " Native fixture opens");
    if (!input) return;
    const std::string source{std::istreambuf_iterator<char>{input}, {}};
    auto middle = facio::compiler::compile(source);
    tt::expect(bool(middle), std::string{name} + " reaches public Mid IR");
    if (!middle) return;
    auto image = backend::Pipeline{}.generate(*middle);
    tt::expect(bool(image), std::string{name} + " lowers to SUBLEQ");
    if (!image) return;
    const auto reference = run(*image, 1'000'000);
    tt::expect(reference && reference->halted &&
                   reference->frames == std::vector<std::int32_t>{7},
               std::string{name} + " Native publishes the old value once");
    if (!reference) return;
    for (const std::uint32_t budget : {1U, 7U}) {
        const auto sliced = run(*image, budget);
        tt::expect(sliced && sliced->halted &&
                       sliced->frames == reference->frames &&
                       sliced->memory == reference->memory &&
                       sliced->pc == reference->pc &&
                       sliced->cycles == reference->cycles,
                   std::string{name} + " Native state survives budget cuts");
    }
}

void ordered_into() { replay("ordered-into"); }
void unsafe_into() { replay("unsafe-into"); }
void array_into() { replay("array-into"); }
void disjoint_call() { replay("disjoint-call"); }
void overlap_call() { replay("overlap-call"); }
void pass_through() { replay("pass-through"); }
void nested_source() { replay("nested-source"); }

} // namespace tests

#define FACIO_CASE(label, function) \
    template<> struct jh::test::tiny_test::test<label> : \
        jh::test::tiny_test::test_definition<label, &tests::function> {};
FACIO_CASE("Native ordered into", ordered_into)
FACIO_CASE("Native unsafe into", unsafe_into)
FACIO_CASE("Native array into", array_into)
FACIO_CASE("Native disjoint call", disjoint_call)
FACIO_CASE("Native overlap call", overlap_call)
FACIO_CASE("Native pass through", pass_through)
FACIO_CASE("Native nested source", nested_source)
#undef FACIO_CASE

template<> struct jh::test::tiny_test::session<"Native call bindings"> :
    jh::test::tiny_test::session_definition<"Native call bindings",
        jh::test::tiny_test::test<"Native ordered into">,
        jh::test::tiny_test::test<"Native unsafe into">,
        jh::test::tiny_test::test<"Native array into">,
        jh::test::tiny_test::test<"Native disjoint call">,
        jh::test::tiny_test::test<"Native overlap call">,
        jh::test::tiny_test::test<"Native pass through">,
        jh::test::tiny_test::test<"Native nested source"> > {};
namespace tests { [[maybe_unused]] const tt::session<"Native call bindings"> registered{}; }
