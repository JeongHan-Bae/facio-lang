#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>
#include "backends/subleq/op_ir/program.hpp"
#include "backends/subleq/codegen/op_machine_codegen.hpp"
#include "backends/subleq/assembler/symbolic_assembler.hpp"
#include "backends/subleq/lowering/machine_layout.hpp"
#include <subleq/runtime/machine.hpp>

#include <array>
#include <bit>
#include <cstdint>
#include <iostream>
#include <limits>
#include <optional>
#include <random>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace o = facio::compiler::backends::subleq_target::op_ir;
namespace backend = facio::compiler::backends::subleq_target;
enum class OperandMode { two_runtime, runtime_left, runtime_right, two_constants };

o::Program pair_program(o::BinaryOp operation, OperandMode mode,
                        std::int32_t left, std::int32_t right) {
    o::Program program;
    program.types = {{o::TypeKind::int32, {0}, 0, {}},
                     {o::TypeKind::boolean, {0}, 0, {}}};
    program.symbols = {{"left", {0}, o::SymbolKind::input},
                       {"right", {0}, o::SymbolKind::input}};
    program.source_sites = {{0, 1}};
    program.place_types = {{0}, {0}};
    program.value_types = {{0}, {0}, {operation >= o::BinaryOp::less ? 1u : 0u}};
    program.place_count = 2;
    program.value_count = 3;
    const bool may_trap = operation == o::BinaryOp::divide || operation == o::BinaryOp::modulo;
    const bool left_runtime = mode == OperandMode::two_runtime || mode == OperandMode::runtime_left;
    const bool right_runtime = mode == OperandMode::two_runtime || mode == OperandMode::runtime_right;
    if (left_runtime) {
        program.operations.push_back({o::LocateRoot{{0}, 0}, {}, {0}});
        program.operations.push_back({o::Read{{0}, {0}}, o::Effect{.reads_state = true}, {0}});
    } else program.operations.push_back({o::Scalar{{0}, {0}, left}, {}, {0}});
    if (right_runtime) {
        program.operations.push_back({o::LocateRoot{{1}, 1}, {}, {0}});
        program.operations.push_back({o::Read{{1}, {1}}, o::Effect{.reads_state = true}, {0}});
    } else program.operations.push_back({o::Scalar{{1}, {0}, right}, {}, {0}});
    program.operations.push_back({o::Binary{{2}, operation, {0}, {1}, false},
        o::Effect{.may_trap = may_trap}, {0}});
    program.operations.push_back({o::Halt{}, o::Effect{.terminates = true}, {0}});
    return program;
}

std::optional<std::int32_t> execute(o::BinaryOp operation, OperandMode mode,
                                    std::int32_t left, std::int32_t right) {
    auto op = pair_program(operation, mode, left, right);
    auto layout = backend::MachineLayoutBuilder::build(op);
    if (!layout) return std::nullopt;
    auto symbolic = backend::OpMachineCodegen::generate(op);
    if (!symbolic) return std::nullopt;
    auto image = backend::SymbolicAssembler::assemble(*symbolic);
    if (!image || image->exports.size() != 2) return std::nullopt;
    image->image[image->exports[0].address] = left;
    image->image[image->exports[1].address] = right;
    subleq::runtime::Machine machine;
    if (!machine.load(*image)) return std::nullopt;
    const auto result = machine.run(100000);
    if (!result || result->status != subleq::runtime::Status::halted) return std::nullopt;
    const auto address = symbolic->instructions.size() * 3 + layout->values[2];
    return machine.memory()[address];
}

bool compare_cases(o::BinaryOp operation) {
    constexpr auto min = std::numeric_limits<std::int32_t>::min();
    constexpr auto max = std::numeric_limits<std::int32_t>::max();
    constexpr std::array<std::int32_t, 13> edges =
        {min, min + 1, -65536, -2, -1, 0, 1, 2, 3, 65536, max - 1, max, 17};
    const auto check = [&](std::int32_t left, std::int32_t right) {
        const bool expected = [&] {
            switch (operation) {
            case o::BinaryOp::less: return left < right;
            case o::BinaryOp::less_equal: return left <= right;
            case o::BinaryOp::greater: return left > right;
            case o::BinaryOp::greater_equal: return left >= right;
            case o::BinaryOp::equal: return left == right;
            case o::BinaryOp::not_equal: return left != right;
            default: return false;
            }
        }();
        const auto actual = execute(operation, OperandMode::two_runtime, left, right);
        if (actual && *actual == expected) return true;
        std::cerr << "compare failure op=" << static_cast<int>(operation)
                  << " left=" << left << " right=" << right
                  << " actual=" << (actual ? std::to_string(*actual) : "error") << '\n';
        return false;
    };
    for (auto left : edges)
        for (auto right : edges)
            if (!check(left, right)) return false;
    std::mt19937 generator(0x5A17E1u + static_cast<std::uint32_t>(operation));
    for (int i = 0; i < 100; ++i) {
        const auto left = std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(generator()));
        const auto right = std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(generator()));
        if (!check(left, right)) return false;
    }
    return true;
}

void comparison_extremes() {
    tt::expect(compare_cases(o::BinaryOp::less), "signed less matches Int32 oracle");
    tt::expect(compare_cases(o::BinaryOp::less_equal), "signed less-equal matches Int32 oracle");
    tt::expect(compare_cases(o::BinaryOp::greater), "signed greater matches Int32 oracle");
    tt::expect(compare_cases(o::BinaryOp::greater_equal), "signed greater-equal matches Int32 oracle");
    tt::expect(compare_cases(o::BinaryOp::equal), "equality matches Int32 oracle");
    tt::expect(compare_cases(o::BinaryOp::not_equal), "inequality matches Int32 oracle");
}

std::int32_t arithmetic_oracle(o::BinaryOp operation, std::int32_t left, std::int32_t right) {
    const auto a = std::bit_cast<std::uint32_t>(left);
    const auto b = std::bit_cast<std::uint32_t>(right);
    switch (operation) {
    case o::BinaryOp::add: return std::bit_cast<std::int32_t>(a + b);
    case o::BinaryOp::subtract: return std::bit_cast<std::int32_t>(a - b);
    case o::BinaryOp::multiply: return std::bit_cast<std::int32_t>(a * b);
    case o::BinaryOp::divide:
        if (left == std::numeric_limits<std::int32_t>::min() && right == -1) return left;
        return left / right;
    case o::BinaryOp::modulo:
        if (left == std::numeric_limits<std::int32_t>::min() && right == -1) return 0;
        return left % right;
    default: return 0;
    }
}

bool arithmetic_cases(o::BinaryOp operation, OperandMode mode) {
    constexpr auto min = std::numeric_limits<std::int32_t>::min();
    constexpr auto max = std::numeric_limits<std::int32_t>::max();
    constexpr std::array<std::int32_t, 15> edges =
        {min, min + 1, -65537, -65536, -7, -2, -1, 0, 1, 2, 3, 7, 65536, max - 1, max};
    const auto check = [&](std::int32_t left, std::int32_t right) {
        if ((operation == o::BinaryOp::divide || operation == o::BinaryOp::modulo) && right == 0)
            return true;
        const auto expected = arithmetic_oracle(operation, left, right);
        const auto actual = execute(operation, mode, left, right);
        if (actual && *actual == expected) return true;
        std::cerr << "arithmetic failure op=" << static_cast<int>(operation)
                  << " mode=" << static_cast<int>(mode) << " left=" << left
                  << " right=" << right << " expected=" << expected
                  << " actual=" << (actual ? std::to_string(*actual) : "error") << '\n';
        return false;
    };
    for (auto left : edges)
        for (auto right : edges)
            if (!check(left, right)) return false;
    std::mt19937 generator(0xA71F13u + static_cast<std::uint32_t>(operation));
    for (int i = 0; i < 100; ++i)
        if (!check(std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(generator())),
                   std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(generator())))) return false;
    return true;
}

void two_runtime_arithmetic() {
    for (auto operation : {o::BinaryOp::add, o::BinaryOp::subtract, o::BinaryOp::multiply,
                           o::BinaryOp::divide, o::BinaryOp::modulo})
        tt::expect(arithmetic_cases(operation, OperandMode::two_runtime),
                   "two runtime operands match Int32 arithmetic oracle");
}
void mixed_arithmetic() {
    for (auto mode : {OperandMode::runtime_left, OperandMode::runtime_right})
        for (auto operation : {o::BinaryOp::add, o::BinaryOp::subtract, o::BinaryOp::multiply,
                               o::BinaryOp::divide, o::BinaryOp::modulo})
            tt::expect(arithmetic_cases(operation, mode),
                       "runtime/constant orientation matches Int32 arithmetic oracle");
}
void two_constant_arithmetic() {
    for (auto operation : {o::BinaryOp::add, o::BinaryOp::subtract, o::BinaryOp::multiply,
                           o::BinaryOp::divide, o::BinaryOp::modulo})
        tt::expect(arithmetic_cases(operation, OperandMode::two_constants),
                   "two constants match Int32 arithmetic oracle");
}

void divide_zero_diagnostic() {
    auto program = pair_program(o::BinaryOp::divide, OperandMode::two_runtime, 7, 0);
    program.source_sites.push_back({17, 20});
    program.operations[4].site = o::SourceSiteId{1};
    auto layout = backend::MachineLayoutBuilder::build(program);
    auto symbolic = backend::OpMachineCodegen::generate(program);
    tt::expect(bool(layout) && bool(symbolic), "divide-by-zero program lowers with a call-site source ID");
    if (!layout || !symbolic) return;
    auto image = backend::SymbolicAssembler::assemble(*symbolic);
    tt::expect(bool(image), "divide-by-zero target assembles");
    if (!image) return;
    image->image[image->exports[0].address] = 7;
    image->image[image->exports[1].address] = 0;
    const auto data_start = symbolic->instructions.size() * 3;
    subleq::runtime::Machine whole;
    if (!whole.load(*image)) { tt::expect(false, "whole trap image loads"); return; }
    auto failure = whole.run(100000);
    tt::expect(!failure && failure.error() == subleq::runtime::MachineError::program_trap &&
               whole.memory()[data_start + layout->trap_reason] ==
                   static_cast<subleq::Cell>(subleq::LanguageTrapReason::division_by_zero) &&
               whole.memory()[data_start + layout->trap_site] == 1,
               "language trap event exposes complete reason and actual operation site");
    subleq::runtime::Machine sliced;
    if (!sliced.load(*image)) { tt::expect(false, "sliced trap image loads"); return; }
    std::optional<subleq::runtime::MachineError> first_error;
    for (int i = 0; i < 10000; ++i) {
        auto step = sliced.run(1);
        if (!step) { first_error = step.error(); break; }
        if (step->status != subleq::runtime::Status::budget_exhausted) break;
    }
    tt::expect(first_error == subleq::runtime::MachineError::program_trap &&
               sliced.memory() == whole.memory() && sliced.pc() == whole.pc(),
               "single-instruction cuts do not report trap before diagnostic state is committed");
    auto repeated = sliced.run(1);
    tt::expect(!repeated && repeated.error() == subleq::runtime::MachineError::not_resumable,
               "machine trap is terminal after the first language event");
}
void arithmetic_budget_slices() {
    for (auto operation : {o::BinaryOp::multiply, o::BinaryOp::divide, o::BinaryOp::modulo}) {
        auto program = pair_program(operation, OperandMode::two_runtime,
                                    std::numeric_limits<std::int32_t>::min(), -7);
        auto symbolic = backend::OpMachineCodegen::generate(program);
        if (!symbolic) { tt::expect(false, "budget fixture lowers"); continue; }
        auto image = backend::SymbolicAssembler::assemble(*symbolic);
        if (!image) { tt::expect(false, "budget fixture assembles"); continue; }
        image->image[image->exports[0].address] = std::numeric_limits<std::int32_t>::min();
        image->image[image->exports[1].address] = -7;
        subleq::runtime::Machine whole;
        if (!whole.load(*image)) { tt::expect(false, "whole budget fixture loads"); continue; }
        const auto reference = whole.run(100000);
        if (!reference || reference->status != subleq::runtime::Status::halted) {
            tt::expect(false, "whole budget fixture terminates"); continue;
        }
        for (bool random_budget : {false, true}) {
            subleq::runtime::Machine sliced;
            if (!sliced.load(*image)) { tt::expect(false, "sliced budget fixture loads"); continue; }
            std::mt19937 generator(0x71F83Au + static_cast<std::uint32_t>(operation));
            subleq::runtime::Status state = subleq::runtime::Status::ready;
            bool failed = false;
            for (int step = 0; step < 100000 && state != subleq::runtime::Status::halted; ++step) {
                const auto budget = random_budget ? 1u + generator() % 37u : 1u;
                auto result = sliced.run(budget);
                if (!result) { failed = true; break; }
                state = result->status;
            }
            tt::expect(!failed && state == subleq::runtime::Status::halted &&
                       sliced.memory() == whole.memory() && sliced.pc() == whole.pc() &&
                       sliced.cycles() == whole.cycles(),
                       "same machine image agrees after one-instruction and seeded budget cuts");
        }
    }
}
}

template<> struct jh::test::tiny_test::test<"machine signed comparison"> :
    jh::test::tiny_test::test_definition<"machine signed comparison", &tests::comparison_extremes> {};
template<> struct jh::test::tiny_test::test<"two runtime arithmetic"> :
    jh::test::tiny_test::test_definition<"two runtime arithmetic", &tests::two_runtime_arithmetic> {};
template<> struct jh::test::tiny_test::test<"mixed arithmetic"> :
    jh::test::tiny_test::test_definition<"mixed arithmetic", &tests::mixed_arithmetic> {};
template<> struct jh::test::tiny_test::test<"two constant arithmetic"> :
    jh::test::tiny_test::test_definition<"two constant arithmetic", &tests::two_constant_arithmetic> {};
template<> struct jh::test::tiny_test::test<"divide zero diagnostic"> :
    jh::test::tiny_test::test_definition<"divide zero diagnostic", &tests::divide_zero_diagnostic> {};
template<> struct jh::test::tiny_test::test<"arithmetic budget slices"> :
    jh::test::tiny_test::test_definition<"arithmetic budget slices", &tests::arithmetic_budget_slices> {};
template<> struct jh::test::tiny_test::session<"machine arithmetic"> :
    jh::test::tiny_test::session_definition<"machine arithmetic",
        jh::test::tiny_test::test<"machine signed comparison">,
        jh::test::tiny_test::test<"two runtime arithmetic">,
        jh::test::tiny_test::test<"mixed arithmetic">,
        jh::test::tiny_test::test<"two constant arithmetic">,
        jh::test::tiny_test::test<"divide zero diagnostic">,
        jh::test::tiny_test::test<"arithmetic budget slices">> {};
namespace tests { [[maybe_unused]] const tt::session<"machine arithmetic"> registered{}; }
