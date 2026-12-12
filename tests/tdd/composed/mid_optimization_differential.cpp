#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "implementations/lowering/mid_executor.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace h = facio::compiler::domain::typed_ir;
namespace m = facio::compiler::domain::mid_ir;
namespace impl = facio::compiler::implementations;

struct Trace {
    std::vector<std::int32_t> frames;
    std::optional<impl::MidExecutionError> fault;
    std::optional<facio::compiler::domain::SourceSpan> fault_source;
    bool halted = false;
    bool valid = false;
};

[[nodiscard]] Trace execute(std::string_view source,
                            std::uint64_t budget,
                            std::optional<std::int32_t> input = std::nullopt) {
    Trace trace;
    auto program = facio::compiler::compile(source);
    if (!program) return trace;
    std::optional<h::SymbolId> input_id;
    h::TypeId input_type = 0;
    if (input) {
        const auto found = std::ranges::find_if(program->typed.symbols,
            [](const h::Symbol& symbol) {
                return symbol.kind == h::SymbolKind::input;
            });
        if (found == program->typed.symbols.end()) return trace;
        input_id = static_cast<h::SymbolId>(
            found - program->typed.symbols.begin());
        input_type = found->type;
    }
    auto machine = impl::MidExecutor::load(std::move(*program));
    if (!machine) return trace;
    if (input) {
        auto submitted = machine->submit_input(*input_id,
            m::ConstantValue{input_type, *input});
        if (!submitted) return trace;
    }
    for (std::size_t dispatch = 0; dispatch < 10'000; ++dispatch) {
        auto event = machine->run(budget);
        if (!event) {
            trace.fault = event.error();
            if (machine->last_trap())
                trace.fault_source = machine->last_trap()->source;
            trace.valid = true;
            return trace;
        }
        if (*event == impl::MidExecutionState::presented) {
            if (machine->last_snapshot().outputs.size() != 1)
                return trace;
            trace.frames.push_back(
                machine->last_snapshot().outputs[0].second.scalar);
        } else if (*event == impl::MidExecutionState::halted) {
            trace.halted = true;
            trace.valid = true;
            return trace;
        } else if (*event != impl::MidExecutionState::budget_exhausted) {
            return trace;
        }
    }
    return trace;
}

void compare(std::string_view source,
             const std::vector<std::int32_t>& expected,
             std::optional<std::int32_t> input = std::nullopt) {
    const auto full_trace = execute(source, 100'000, input);
    for (const auto budget : {std::uint64_t{1}, std::uint64_t{100'000}}) {
        const auto sliced_trace = execute(source, budget, input);
        tt::expect(full_trace.valid && sliced_trace.valid &&
                   full_trace.halted && sliced_trace.halted &&
                   full_trace.frames == expected &&
                   sliced_trace.frames == full_trace.frames &&
                   !full_trace.fault && !sliced_trace.fault,
                   "the final Mid IR publishes the same values under both budgets");
    }
}

void store_and_zero_differential() {
    compare("output int result; "
            "procedure compute() { int dead; int value; "
            "dead = 4; value = 5; result = value; } "
            "compute(); present(); compute(); present();",
            {5, 5});
}

void projection_differential() {
    compare("const int table[4] = [11, 22, 33, 44]; "
            "input int index; output int result; "
            "result = table[index]; present();",
            {33}, 2);
}

void into_snapshot_differential() {
    compare("struct Pair { int x; int y; }; "
            "Pair pair = {x: 3, y: 7}; output int result; "
            "procedure probe(int before, into int destination) { "
            "destination = 9; result = before; present(); } "
            "probe(pair.x, pair.x);",
            {3});
}

void fault_differential() {
    constexpr std::string_view source =
        "const int table[4] = [11, 22, 33, 44]; "
        "input int index; output int result; "
        "result = table[index]; present();";
    const auto sliced_trace = execute(source, 1, 4);
    const auto full_trace = execute(source, 100'000, 4);
    tt::expect(sliced_trace.valid && full_trace.valid &&
               sliced_trace.fault == impl::MidExecutionError::array_bounds &&
               full_trace.fault == sliced_trace.fault &&
               sliced_trace.frames.empty() && full_trace.frames.empty() &&
               sliced_trace.fault_source && full_trace.fault_source &&
               sliced_trace.fault_source->begin ==
                   full_trace.fault_source->begin &&
               sliced_trace.fault_source->end ==
                   full_trace.fault_source->end,
               "both budgets keep the first fault and source span");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"store and zero differential"> :
    jh::test::tiny_test::test_definition<"store and zero differential",
        &tests::store_and_zero_differential> {};
template<> struct jh::test::tiny_test::test<"projection differential"> :
    jh::test::tiny_test::test_definition<"projection differential",
        &tests::projection_differential> {};
template<> struct jh::test::tiny_test::test<"into snapshot differential"> :
    jh::test::tiny_test::test_definition<"into snapshot differential",
        &tests::into_snapshot_differential> {};
template<> struct jh::test::tiny_test::test<"fault differential"> :
    jh::test::tiny_test::test_definition<"fault differential",
        &tests::fault_differential> {};
template<> struct jh::test::tiny_test::session<"Mid optimization differential"> :
    jh::test::tiny_test::session_definition<"Mid optimization differential",
        jh::test::tiny_test::test<"store and zero differential">,
        jh::test::tiny_test::test<"projection differential">,
        jh::test::tiny_test::test<"into snapshot differential">,
        jh::test::tiny_test::test<"fault differential"> > {};
namespace tests { [[maybe_unused]] const tt::session<"Mid optimization differential"> registered{}; }
