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

void fault_after_resume() {
    const auto path = std::filesystem::path{FACIO_FIXTURE_ROOT} /
        "fault_after_resume.facio";
    std::ifstream input(path);
    tt::expect(bool(input), "fault-after-resume source opens");
    if (!input) return;
    const std::string source{std::istreambuf_iterator<char>{input}, {}};
    auto middle = facio::compiler::compile(source);
    tt::expect(bool(middle), "fault-after-resume compiles");
    if (!middle) return;
    auto image = backend::Pipeline{}.generate(*middle);
    tt::expect(bool(image), "fault-after-resume lowers to SUBLEQ");
    if (!image) return;

    const auto fault_begin = source.find("slots[index]");
    const auto fault_end = fault_begin + std::string_view{"slots[index]"}.size();
    const auto route_symbol = std::ranges::find_if(middle->typed.symbols,
        [](const auto& symbol) { return symbol.name == "route"; });
    tt::expect(route_symbol != middle->typed.symbols.end(), "route symbol exists");
    if (route_symbol == middle->typed.symbols.end()) return;
    const auto route_id = static_cast<facio::compiler::domain::typed_ir::SymbolId>(
        route_symbol - middle->typed.symbols.begin());
    const auto route_type = route_symbol->type;

    for (const std::uint32_t budget : {1U, 7U, 1'000'000U}) {
        for (const std::int32_t route : {0, 1}) {
            const auto caller = route == 1 ? "A" : "B";
            const auto top_call = source.find(route == 1 ? "A();" : "B();",
                                              source.find("if (route)"));
            const auto inner_start = source.find("C(", source.find(
                route == 1 ? "procedure A" : "procedure B"));
            const auto inner_end = source.find(';', inner_start) + 1;

            auto mid = facio::compiler::implementations::MidExecutor::load(
                facio::compiler::domain::mid_ir::Program{*middle});
            tt::expect(bool(mid), "fault MidExecutor loads");
            if (!mid) continue;
            tt::expect(bool(mid->submit_input(route_id, {route_type, route})),
                       "fault route submits to MidExecutor");
            int mid_yields = 0;
            bool mid_trapped = false;
            for (std::size_t turn = 0; turn < 1'000'000; ++turn) {
                const auto event = mid->run(budget);
                if (!event) {
                    mid_trapped = event.error() ==
                        facio::compiler::implementations::MidExecutionError::array_bounds;
                    break;
                }
                if (*event == facio::compiler::implementations::MidExecutionState::yielded)
                    ++mid_yields;
                else if (*event != facio::compiler::implementations::MidExecutionState::budget_exhausted)
                    break;
            }
            const auto mid_fault = mid->last_trap();
            tt::expect(mid_trapped && mid_yields == 1 && mid_fault &&
                       mid_fault->source.begin == fault_begin &&
                       mid_fault->source.end == fault_end &&
                       mid_fault->call_chain.size() == 3 &&
                       mid_fault->call_chain[1].call_origin.begin == top_call &&
                       mid_fault->call_chain[1].call_origin.end == top_call + 4 &&
                       mid_fault->call_chain[2].call_origin.begin == inner_start &&
                       mid_fault->call_chain[2].call_origin.end == inner_end,
                       std::string{caller} + " Mid fault spans survive resume");

            subleq::runtime::Machine machine;
            tt::expect(bool(machine.load(*image)) &&
                       bool(machine.submit_inputs({{"route", {route}}})),
                       "fault image loads and route submits to Native");
            int native_yields = 0;
            bool native_trapped = false;
            for (std::size_t turn = 0; turn < 1'000'000; ++turn) {
                const auto event = machine.run(budget);
                if (!event) {
                    native_trapped = event.error() ==
                        subleq::runtime::MachineError::program_trap;
                    break;
                }
                if (event->status == subleq::runtime::Status::yielded)
                    ++native_yields;
                else if (event->status != subleq::runtime::Status::budget_exhausted)
                    break;
            }
            const auto language_fault = machine.language_trap();
            auto decoded = backend::SourceCallDecoder::decode(*image,
                std::span{machine.memory_data(), machine.memory().size()}, machine.pc());
            tt::expect(native_trapped && native_yields == 1 && language_fault &&
                       language_fault->reason == subleq::LanguageTrapReason::array_bounds &&
                       language_fault->source.begin == fault_begin &&
                       language_fault->source.end == fault_end && decoded &&
                       decoded->size() == 3 && (*decoded)[1].source_name == caller &&
                       (*decoded)[2].source_name == "C" &&
                       (*decoded)[1].call_origin.begin == top_call &&
                       (*decoded)[1].call_origin.end == top_call + 4 &&
                       (*decoded)[2].call_origin.begin == inner_start &&
                       (*decoded)[2].call_origin.end == inner_end,
                       std::string{caller} + " Native fault spans survive resume");
        }
    }
}
} // namespace tests

#define FACIO_CASE(label, function) \
    template<> struct jh::test::tiny_test::test<label> : \
        jh::test::tiny_test::test_definition<label, &tests::function> {};
FACIO_CASE("Fault after resume", fault_after_resume)
#undef FACIO_CASE

template<> struct jh::test::tiny_test::session<"Native fault call stack"> :
    jh::test::tiny_test::session_definition<"Native fault call stack",
        jh::test::tiny_test::test<"Fault after resume"> > {};
namespace tests { [[maybe_unused]] const tt::session<"Native fault call stack"> registered{}; }
