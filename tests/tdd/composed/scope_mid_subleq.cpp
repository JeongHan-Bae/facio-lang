#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "backends/subleq/pipeline.hpp"
#include "backends/subleq/debug/source_call_decoder.hpp"
#include "adapters/json/writer.hpp"
#include "runtime/adapters/native/json_program.hpp"
#include "implementations/lowering/mid_executor.hpp"
#include <subleq/runtime/machine.hpp>

#include <cstdint>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <sstream>
#include <string_view>
#include <utility>
#include <vector>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace backend = facio::compiler::backends::subleq_target;
namespace impl = facio::compiler::implementations;

struct Trace {
    std::vector<std::int32_t> frames;
    std::uint32_t yields = 0;
    bool halted = false;
};

void compare_source(std::string_view source,
                    const std::vector<std::int32_t>& expected,
                    std::uint32_t expected_yields,
                    std::string_view label) {
    auto middle = facio::compiler::compile(source);
    tt::expect(bool(middle), label);
    if (!middle) return;
    auto image = backend::Pipeline{}.generate(*middle);
    tt::expect(bool(image), "verified public Mid IR reaches the SUBLEQ image");
    if (!image) return;
    auto model = impl::MidExecutor::load(
        facio::compiler::domain::mid_ir::Program{*middle});
    subleq::runtime::Machine machine;
    auto loaded = machine.load(*image);
    tt::expect(bool(model) && bool(loaded), "MidExecutor and Native VM load");
    if (!model || !loaded) return;
    Trace mid_trace, guest_trace;
    for (int turn = 0; turn < 200 && !mid_trace.halted; ++turn) {
        auto result = model->run(100'000);
        if (!result) {
            tt::expect(false, "MidExecutor completes the bounded witness");
            return;
        }
        if (*result == impl::MidExecutionState::presented) {
            const auto& frame = model->last_snapshot().outputs;
            if (frame.size() != 1 || frame[0].second.type >= middle->typed.types.size()) {
                tt::expect(false, "MidExecutor publishes one typed output root");
                return;
            }
            mid_trace.frames.push_back(frame[0].second.scalar);
        } else if (*result == impl::MidExecutionState::yielded) {
            ++mid_trace.yields;
        } else if (*result == impl::MidExecutionState::halted) {
            mid_trace.halted = true;
        }
    }
    for (int turn = 0; turn < 200 && !guest_trace.halted; ++turn) {
        auto result = machine.run(500'000);
        if (!result) {
            tt::expect(false, "Native SUBLEQ completes the bounded witness");
            return;
        }
        if (result->status == subleq::runtime::Status::frame_ready) {
            const auto frame = machine.published_frame();
            if (!frame || frame->size() != 1 || (*frame)[0].values.size() != 1) {
                tt::expect(false, "Native SUBLEQ publishes one output Cell");
                return;
            }
            guest_trace.frames.push_back((*frame)[0].values[0]);
        } else if (result->status == subleq::runtime::Status::yielded) {
            ++guest_trace.yields;
        } else if (result->status == subleq::runtime::Status::halted) {
            guest_trace.halted = true;
        }
    }
    tt::expect(mid_trace.frames == expected &&
               guest_trace.frames == expected &&
               mid_trace.yields == expected_yields &&
               guest_trace.yields == expected_yields &&
               mid_trace.halted && guest_trace.halted,
               label);
}

void loop_boundaries() {
    compare_source(
        "output int result; for (int i = 0; i < 0; i += 1) { result += 2; } "
        "result = 5; present(); halt();",
        {5}, 0, "zero-round for agrees across Mid and SUBLEQ");
    compare_source(
        "output int result; for (int i = 0; i < 1; i += 1) { result += 2; } "
        "present(); halt();",
        {2}, 0, "one-round for agrees across Mid and SUBLEQ");
    compare_source(
        "output int result; for (int i = 0; i < 3; i += 1) { "
        "int stamp; stamp += 1; result += stamp; present(); } halt();",
        {1, 2, 3}, 0, "three fresh body instances publish matching frames");
}

void nested_control_and_suspension() {
    compare_source(
        "output int result; int n; while (n < 2) { result += n; n += 1; } "
        "if (int tag = 3; tag > 2) { result += tag; } "
        "present(); halt();",
        {4}, 0, "while re-entry and headed if agree across Mid and SUBLEQ");
    compare_source(
        "output int result; { int x = 3; result = x; } "
        "{ int x = 4; result += x; } present(); halt();",
        {7}, 0, "same-named sibling blocks keep separate values in both runtimes");
    compare_source(
        "output int result; for (int i = 0; i < 3; i += 1) { "
        "if (i == 1) { continue; } "
        "for (int j = 0; j < 3; j += 1) { "
        "if (j == 1) { break; } result += i + j; } } "
        "present(); halt();",
        {2}, 0, "nested continue and break agree across Mid and SUBLEQ");
    compare_source(
        "output int result; "
        "procedure set(into int destination) { yield(); destination = 9; } "
        "{ int slots[2]; int index = 0; set(slots[index]); index = 1; "
        "result = slots[0] * 10 + slots[1]; } present(); halt();",
        {90}, 1, "borrowed local output survives a call suspension in both runtimes");
    compare_source(
        "output int result; "
        "procedure choose(int limit, into int destination) { "
        "for (int i = 0; i < limit; i += 1) { "
        "if (i == 1) { destination = 7; return; } } "
        "destination = 9; } "
        "choose(3, result); present(); halt();",
        {7}, 0, "early return through a loop restores its caller and bound output");
}

void fault_after_publication_matches() {
    constexpr std::string_view source =
        "input int divisor; output int result; "
        "for (int i = 0; i < 2; i += 1 / divisor) { "
        "result += 1; present(); }";
    auto middle = facio::compiler::compile(source);
    tt::expect(bool(middle), "step-fault source compiles");
    if (!middle) return;
    auto image = backend::Pipeline{}.generate(*middle);
    auto model = impl::MidExecutor::load(
        facio::compiler::domain::mid_ir::Program{*middle});
    subleq::runtime::Machine machine;
    tt::expect(bool(image) && bool(model), "both step-fault artifacts exist");
    if (!image || !model) return;
    auto loaded = machine.load(*image);
    tt::expect(bool(loaded), "Native step-fault image loads");
    if (!loaded) return;
    auto first_mid = model->run(100'000);
    auto first_guest = machine.run(500'000);
    tt::expect(first_mid && *first_mid == impl::MidExecutionState::presented &&
               first_guest && first_guest->status == subleq::runtime::Status::frame_ready &&
               model->last_snapshot().outputs[0].second.scalar == 1 &&
               machine.published_frame() &&
               (*machine.published_frame())[0].values[0] == 1,
               "both runtimes publish the committed frame before the step fault");
    bool mid_division = false;
    bool guest_division = false;
    for (int turn = 0; turn < 100 && !mid_division; ++turn) {
        auto result = model->run(100'000);
        if (!result)
            mid_division = result.error() == impl::MidExecutionError::division_by_zero;
    }
    for (int turn = 0; turn < 100 && !guest_division; ++turn) {
        auto result = machine.run(500'000);
        if (!result) {
            const auto trap = machine.language_trap();
            guest_division = result.error() == subleq::runtime::MachineError::program_trap &&
                trap && trap->reason == subleq::LanguageTrapReason::division_by_zero;
            break;
        }
    }
    const auto mid_origin = model->last_trap()
        ? model->last_trap()->source : facio::compiler::domain::SourceSpan{};
    const auto guest_origin = machine.language_trap()
        ? machine.language_trap()->source : subleq::SourceSite{};
    tt::expect(mid_division && guest_division &&
               mid_origin.begin == guest_origin.begin &&
               mid_origin.end == guest_origin.end &&
               model->last_snapshot().outputs[0].second.scalar == 1 &&
               (*machine.published_frame())[0].values[0] == 1,
               "both retain the frame and identify the same source division fault");
}

void actual_source_call_path_is_decoded() {
    std::ifstream input(FACIO_TEST_SOURCE_CALL_TRACE);
    tt::expect(bool(input), "tracked source-call fault fixture opens");
    if (!input) return;
    const std::string source{std::istreambuf_iterator<char>{input}, {}};
    auto middle = facio::compiler::compile(source);
    tt::expect(bool(middle), "two-route source fault compiles");
    if (!middle) return;
    auto image = backend::Pipeline{}.generate(*middle);
    tt::expect(image && image->source_calls &&
               image->source_calls->procedures.size() >= 3 &&
               image->source_calls->calls.size() >= 4,
               "SUBLEQ image retains source call-site and return-slot metadata");
    if (!image || !image->source_calls) return;
    const auto run_route = [&](subleq::Cell route, std::uint32_t budget) {
        subleq::runtime::Machine machine;
        auto loaded = machine.load(*image);
        tt::expect(bool(loaded), "source-call image loads in Native VM");
        if (!loaded) return backend::SourceCallDecoder::Result{
            jh::meta::unexpected{backend::SourceCallDecodeError::invalid_memory}};
        auto submitted = machine.submit_inputs({{"route", {route}}});
        tt::expect(bool(submitted), "route input is submitted");
        if (!submitted) return backend::SourceCallDecoder::Result{
            jh::meta::unexpected{backend::SourceCallDecodeError::invalid_memory}};
        bool trapped = false;
        for (std::size_t turn = 0; turn < 1'000'000 && !trapped; ++turn) {
            auto state = machine.run(budget);
            if (!state) {
                trapped = state.error() == subleq::runtime::MachineError::program_trap;
                break;
            }
        }
        tt::expect(trapped && !machine.published_frame() && machine.language_trap() &&
                   machine.language_trap()->reason ==
                       subleq::LanguageTrapReason::array_bounds,
                   "each route reaches the same language bounds fault");
        return backend::SourceCallDecoder::decode(*image,
            std::span{machine.memory_data(), machine.memory().size()}, machine.pc());
    };
    for (const std::uint32_t budget : {1U, 7U, 1'000'000U}) {
        auto via_a = run_route(1, budget);
        auto via_b = run_route(0, budget);
        tt::expect(via_a && via_b && via_a->size() == 3 && via_b->size() == 3,
                   "both actual call paths decode to entry, caller and C");
        if (!via_a || !via_b || via_a->size() != 3 || via_b->size() != 3) continue;
        tt::expect(!(*via_a)[0].source_procedure &&
                   (*via_a)[1].source_name == "A" &&
                   (*via_a)[2].source_name == "C" &&
                   (*via_b)[1].source_name == "B" &&
                   (*via_b)[2].source_name == "C" &&
                   (*via_a)[2].call_origin.begin ==
                       source.find("C();", source.find("procedure A")) &&
                   (*via_b)[2].call_origin.begin ==
                       source.find("C();", source.find("procedure B")),
                   "the fault path is stable across Native instruction budgets");
    }
}

void generated_clone_path_and_json_roundtrip() {
    constexpr std::string_view source =
        "output int result; "
        "procedure fail(into int destination) { destination = 1; trap(); } "
        "fail(result);";
    auto middle = facio::compiler::compile(source);
    tt::expect(bool(middle), "generated-clone fault source compiles");
    if (!middle) return;
    auto image = backend::Pipeline{}.generate(*middle);
    tt::expect(image && image->source_calls,
               "generated clone image includes source-call metadata");
    if (!image || !image->source_calls) return;
    std::ostringstream encoded;
    auto written = facio::compiler::adapters::NlohmannProgramImageWriter::write(
        *image, encoded);
    tt::expect(bool(written), "source-call image writes as JSON");
    if (!written) return;
    subleq::ProgramImage restored;
    try {
        std::istringstream input{encoded.str()};
        restored = subleq::runtime::adapters::read_program(input);
    } catch (...) {
        tt::expect(false, "Native image adapter reads source-call JSON");
        return;
    }
    tt::expect(restored.source_calls &&
               restored.source_calls->procedures.size() ==
                   image->source_calls->procedures.size() &&
               restored.source_calls->calls.size() ==
                   image->source_calls->calls.size(),
               "ordered source-call metadata survives JSON roundtrip");
    subleq::runtime::Machine machine;
    auto loaded = machine.load(restored);
    tt::expect(bool(loaded), "roundtripped image loads into Native VM");
    if (!loaded) return;
    bool trapped = false;
    for (int turn = 0; turn < 100 && !trapped; ++turn) {
        auto result = machine.run(500'000);
        if (!result) {
            trapped = result.error() == subleq::runtime::MachineError::program_trap;
            break;
        }
    }
    tt::expect(trapped && machine.language_trap() &&
               machine.language_trap()->reason ==
                   subleq::LanguageTrapReason::explicit_trap,
               "roundtripped clone image retains the explicit fault");
    if (!trapped) return;
    auto trace = backend::SourceCallDecoder::decode(restored,
        std::span{machine.memory_data(), machine.memory().size()}, machine.pc());
    tt::expect(trace && trace->size() == 2 &&
               !(*trace)[0].source_procedure &&
               (*trace)[1].source_name == "fail" &&
               (*trace)[1].call_origin.begin == source.find("fail(result)"),
               "generated trampoline is absent from the decoded source call path");
}

void returned_source_call_is_absent_from_fault_path() {
    auto middle = facio::compiler::compile(
        "int index = 2; "
        "procedure A() { int value; value = 1; } "
        "procedure C() { int slots[1]; slots[index] = 1; } "
        "procedure B() { C(); } A(); B();"
    );
    tt::expect(bool(middle), "returned-call fault source compiles");
    if (!middle) return;
    auto image = backend::Pipeline{}.generate(*middle);
    tt::expect(bool(image), "returned-call image assembles");
    if (!image) return;
    subleq::runtime::Machine machine;
    if (!machine.load(*image)) {
        tt::expect(false, "returned-call image loads");
        return;
    }
    bool trapped = false;
    for (int turn = 0; turn < 100 && !trapped; ++turn) {
        auto state = machine.run(500'000);
        if (!state) {
            trapped = state.error() == subleq::runtime::MachineError::program_trap;
            break;
        }
    }
    tt::expect(trapped, "B-to-C call faults after A has returned");
    if (!trapped) return;
    auto trace = backend::SourceCallDecoder::decode(*image,
        std::span{machine.memory_data(), machine.memory().size()}, machine.pc());
    tt::expect(trace && trace->size() == 3 &&
               (*trace)[1].source_name == "B" &&
               (*trace)[2].source_name == "C",
               "A's stale return Cell does not appear in the active fault path");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"scope loop differential"> :
    jh::test::tiny_test::test_definition<"scope loop differential",
        &tests::loop_boundaries> {};
template<> struct jh::test::tiny_test::test<"scope control differential"> :
    jh::test::tiny_test::test_definition<"scope control differential",
        &tests::nested_control_and_suspension> {};
template<> struct jh::test::tiny_test::test<"scope fault differential"> :
    jh::test::tiny_test::test_definition<"scope fault differential",
        &tests::fault_after_publication_matches> {};
template<> struct jh::test::tiny_test::test<"SUBLEQ source call path"> :
    jh::test::tiny_test::test_definition<"SUBLEQ source call path",
        &tests::actual_source_call_path_is_decoded> {};
template<> struct jh::test::tiny_test::test<"SUBLEQ clone JSON path"> :
    jh::test::tiny_test::test_definition<"SUBLEQ clone JSON path",
        &tests::generated_clone_path_and_json_roundtrip> {};
template<> struct jh::test::tiny_test::test<"SUBLEQ returned-call path"> :
    jh::test::tiny_test::test_definition<"SUBLEQ returned-call path",
        &tests::returned_source_call_is_absent_from_fault_path> {};
template<> struct jh::test::tiny_test::session<"Mid to Native SUBLEQ scope"> :
    jh::test::tiny_test::session_definition<"Mid to Native SUBLEQ scope",
        jh::test::tiny_test::test<"scope loop differential">,
        jh::test::tiny_test::test<"scope control differential">,
        jh::test::tiny_test::test<"scope fault differential">,
        jh::test::tiny_test::test<"SUBLEQ source call path">,
        jh::test::tiny_test::test<"SUBLEQ clone JSON path">,
        jh::test::tiny_test::test<"SUBLEQ returned-call path"> > {};
namespace tests {
[[maybe_unused]] const tt::session<"Mid to Native SUBLEQ scope"> registered{};
}
