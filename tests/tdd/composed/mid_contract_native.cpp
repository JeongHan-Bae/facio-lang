#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "implementations/lowering/mid_executor.hpp"
#include "backends/subleq/pipeline.hpp"
#include <subleq/runtime/machine.hpp>

#include <cstdint>
#include <algorithm>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace backend = facio::compiler::backends::subleq_target;

struct Case {
    std::string_view file;
    char submit_at;
    std::vector<std::int32_t> frames;
    int yields;
};
struct Trace {
    std::vector<std::int32_t> frames;
    std::vector<subleq::Cell> memory;
    subleq::Address pc = 0;
    std::uint64_t cycles = 0;
    int yields = 0;
    int waits = 0;
    bool submitted_second = false;
    bool halted = false;
};

struct MidTrace {
    std::vector<std::int32_t> frames;
    std::vector<facio::compiler::implementations::MidValue> storage;
    std::uint32_t pc = 0;
    int yields = 0;
    int waits = 0;
    bool submitted_second = false;
    bool halted = false;
};

[[nodiscard]] bool same_value(
    const facio::compiler::implementations::MidValue& left,
    const facio::compiler::implementations::MidValue& right) {
    if (left.type != right.type || left.scalar != right.scalar ||
        left.fields.size() != right.fields.size() ||
        left.elements.size() != right.elements.size()) return false;
    for (std::size_t index = 0; index < left.fields.size(); ++index)
        if (left.fields[index].first != right.fields[index].first ||
            !same_value(left.fields[index].second, right.fields[index].second))
            return false;
    for (std::size_t index = 0; index < left.elements.size(); ++index)
        if (!same_value(left.elements[index], right.elements[index])) return false;
    return true;
}

[[nodiscard]] bool same_storage(const MidTrace& left, const MidTrace& right) {
    return left.storage.size() == right.storage.size() &&
        std::ranges::equal(left.storage, right.storage, same_value);
}

[[nodiscard]] std::optional<MidTrace> run_mid(
    facio::compiler::domain::mid_ir::Program program,
    const Case& test_case, std::uint64_t budget) {
    namespace impl = facio::compiler::implementations;
    const auto input = std::ranges::find_if(program.typed.symbols,
        [](const auto& symbol) { return symbol.name == "sample"; });
    if (input == program.typed.symbols.end()) return std::nullopt;
    const auto input_id = static_cast<facio::compiler::domain::typed_ir::SymbolId>(
        input - program.typed.symbols.begin());
    const auto input_type = input->type;
    auto machine = impl::MidExecutor::load(std::move(program));
    if (!machine) return std::nullopt;
    const auto submit = [&](std::int32_t scalar) {
        return bool(machine->submit_input(input_id,
            impl::MidValue{input_type, scalar}));
    };
    if (!submit(3)) return std::nullopt;
    MidTrace trace;
    for (std::size_t turn = 0; turn < 10'000'000; ++turn) {
        const auto event = machine->run(budget);
        if (!event) return std::nullopt;
        if (*event == impl::MidExecutionState::budget_exhausted) continue;
        if (*event == impl::MidExecutionState::halted) {
            trace.halted = true;
            break;
        }
        char kind = '?';
        if (*event == impl::MidExecutionState::presented) {
            const auto& frame = machine->last_snapshot().outputs;
            if (frame.size() != 1) return std::nullopt;
            trace.frames.push_back(frame[0].second.scalar);
            kind = 'P';
        } else if (*event == impl::MidExecutionState::yielded) {
            ++trace.yields;
            kind = 'Y';
        } else if (*event == impl::MidExecutionState::waiting_input) {
            ++trace.waits;
            kind = 'W';
        } else return std::nullopt;
        if (!trace.submitted_second && test_case.submit_at == kind) {
            if (!submit(9)) return std::nullopt;
            trace.submitted_second = true;
        }
    }
    trace.pc = machine->pc();
    trace.storage = machine->storage();
    return trace;
}

[[nodiscard]] std::optional<Trace> run(const subleq::ProgramImage& image,
                                       const Case& test_case,
                                       std::uint64_t budget) {
    subleq::runtime::Machine machine;
    if (!machine.load(image)) return std::nullopt;
    const auto submit = [&](std::int32_t scalar) {
        const auto result = machine.submit_inputs({{"sample", {scalar}}});
        return result && *result;
    };
    if (!submit(3)) return std::nullopt;
    Trace trace;
    for (std::size_t turn = 0; turn < 10'000'000; ++turn) {
        const auto zero = machine.run(0);
        if (!zero || zero->instructions != 0)
            return std::nullopt;
        const auto event = machine.run(budget);
        if (!event) return std::nullopt;
        if (event->status == subleq::runtime::Status::budget_exhausted) continue;
        if (event->status == subleq::runtime::Status::halted) {
            trace.halted = true;
            break;
        }
        char kind = '?';
        if (event->status == subleq::runtime::Status::frame_ready) {
            const auto frame = machine.published_frame();
            if (!frame || frame->size() != 1 || (*frame)[0].values.size() != 1)
                return std::nullopt;
            trace.frames.push_back((*frame)[0].values[0]);
            kind = 'P';
        } else if (event->status == subleq::runtime::Status::yielded) {
            ++trace.yields;
            kind = 'Y';
        } else if (event->status == subleq::runtime::Status::waiting_input) {
            ++trace.waits;
            kind = 'W';
        } else return std::nullopt;
        if (!trace.submitted_second && test_case.submit_at == kind) {
            if (!submit(9)) return std::nullopt;
            trace.submitted_second = true;
        }
    }
    trace.pc = machine.pc();
    trace.cycles = machine.cycles();
    trace.memory = machine.memory().copy();
    return trace;
}

void replay(const Case& test_case) {
    std::ifstream input(std::string{FACIO_CONTRACT_FIXTURES_PATH} + "/" +
                        std::string{test_case.file} + ".facio");
    tt::expect(bool(input), "Native contract source opens");
    if (!input) return;
    const std::string source{std::istreambuf_iterator<char>{input}, {}};
    auto middle = facio::compiler::compile(source);
    tt::expect(bool(middle), "Native contract source compiles");
    if (!middle) return;
    auto image = backend::Pipeline{}.generate(*middle);
    tt::expect(bool(image), "public Mid IR reaches the SUBLEQ backend");
    if (!image) return;
    const auto mid_reference = run_mid(*middle, test_case, 1'000'000);
    tt::expect(mid_reference && mid_reference->halted &&
               mid_reference->frames == test_case.frames &&
               mid_reference->yields == test_case.yields &&
               mid_reference->waits == int(test_case.submit_at == 'W'),
               std::string{test_case.file} + " large-budget Mid IR trace");
    if (!mid_reference) return;
    for (const std::uint64_t budget : {1ULL, 7ULL}) {
        const auto mid_sliced = run_mid(*middle, test_case, budget);
        tt::expect(mid_sliced && mid_sliced->halted &&
                   mid_sliced->frames == mid_reference->frames &&
                   mid_sliced->yields == mid_reference->yields &&
                   mid_sliced->waits == mid_reference->waits &&
                   mid_sliced->pc == mid_reference->pc &&
                   same_storage(*mid_sliced, *mid_reference),
                   std::string{test_case.file} + " Mid IR budget=" +
                       std::to_string(budget));
    }
    const auto reference = run(*image, test_case, 1'000'000);
    tt::expect(reference && reference->halted &&
               reference->frames == mid_reference->frames &&
               reference->yields == mid_reference->yields &&
               reference->waits == int(test_case.submit_at == 'W') &&
               reference->submitted_second == (test_case.submit_at != '-'),
               std::string{test_case.file} + " large-budget Native trace");
    if (!reference) return;
    for (const std::uint64_t budget : {1ULL, 7ULL}) {
        const auto sliced = run(*image, test_case, budget);
        tt::expect(sliced && sliced->halted &&
                   sliced->frames == reference->frames &&
                   sliced->yields == reference->yields &&
                   sliced->waits == reference->waits &&
                   sliced->pc == reference->pc &&
                   sliced->cycles == reference->cycles &&
                   sliced->memory == reference->memory,
                   std::string{test_case.file} + " budget=" +
                       std::to_string(budget));
    }
}

void relay() { replay({"relay", '-', {3, 9}, 0}); }
void twice() { replay({"twice", 'P', {3, 3, 9}, 0}); }
void resume() { replay({"resume", 'Y', {33, 39}, 1}); }
void wait_ready() { replay({"wait", 'Y', {39}, 1}); }
void wait_returned() { replay({"wait", 'W', {39}, 1}); }
void private_local() { replay({"private", 'P', {0, 39}, 0}); }
void pairs() { replay({"pairs", 'Y', {34, 56}, 2}); }
void inferred() { replay({"inferred", 'Y', {34, 56}, 2}); }
} // namespace tests

template<> struct jh::test::tiny_test::test<"native relay"> :
    jh::test::tiny_test::test_definition<"native relay", &tests::relay> {};
template<> struct jh::test::tiny_test::test<"native twice"> :
    jh::test::tiny_test::test_definition<"native twice", &tests::twice> {};
template<> struct jh::test::tiny_test::test<"native resume"> :
    jh::test::tiny_test::test_definition<"native resume", &tests::resume> {};
template<> struct jh::test::tiny_test::test<"native immediate wait"> :
    jh::test::tiny_test::test_definition<"native immediate wait", &tests::wait_ready> {};
template<> struct jh::test::tiny_test::test<"native returned wait"> :
    jh::test::tiny_test::test_definition<"native returned wait", &tests::wait_returned> {};
template<> struct jh::test::tiny_test::test<"native private local"> :
    jh::test::tiny_test::test_definition<"native private local", &tests::private_local> {};
template<> struct jh::test::tiny_test::test<"native pairs"> :
    jh::test::tiny_test::test_definition<"native pairs", &tests::pairs> {};
template<> struct jh::test::tiny_test::test<"native inferred"> :
    jh::test::tiny_test::test_definition<"native inferred", &tests::inferred> {};
template<> struct jh::test::tiny_test::session<"Native Mid IR contract replay"> :
    jh::test::tiny_test::session_definition<"Native Mid IR contract replay",
        jh::test::tiny_test::test<"native relay">,
        jh::test::tiny_test::test<"native twice">,
        jh::test::tiny_test::test<"native resume">,
        jh::test::tiny_test::test<"native immediate wait">,
        jh::test::tiny_test::test<"native returned wait">,
        jh::test::tiny_test::test<"native private local">,
        jh::test::tiny_test::test<"native pairs">,
        jh::test::tiny_test::test<"native inferred"> > {};
namespace tests { [[maybe_unused]] const tt::session<"Native Mid IR contract replay"> registered{}; }
