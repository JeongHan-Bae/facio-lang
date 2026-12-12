#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "../../fixtures/compile_subleq.hpp"
#include <subleq/runtime/machine.hpp>

#include <array>
#include <cstdint>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace tests {
namespace tt = jh::test::tiny_test;

struct Outcome {
    std::optional<subleq::Cell> result;
    std::optional<subleq::runtime::LanguageTrap> trap;
    bool reached_event = false;
};

Outcome execute_compiled(const subleq::ProgramImage& image,
                         const std::vector<std::pair<std::string, subleq::Cell>>& inputs = {}) {
    subleq::runtime::Machine machine;
    if (!machine.load(image)) return {};
    if (!inputs.empty()) {
        subleq::runtime::FrameSnapshot snapshot;
        if (inputs.size() == 2 && inputs[0].first == "x" && inputs[1].first == "y") {
            snapshot.push_back({"operands", {inputs[0].second, inputs[1].second}});
        } else {
            for (const auto& [name, value] : inputs) snapshot.push_back({name, {value}});
        }
        if (!machine.submit_inputs(snapshot)) return {};
    }
    for (int slice = 0; slice < 100; ++slice) {
        const auto step = machine.run(100'000);
        if (!step) {
            return {std::nullopt, machine.language_trap(),
                    step.error() == subleq::runtime::MachineError::program_trap};
        }
        if (step->status == subleq::runtime::Status::budget_exhausted) continue;
        if (step->status != subleq::runtime::Status::frame_ready) return {};
        const auto frame = machine.published_frame();
        if (!frame) return {};
        for (const auto& item : *frame)
            if (item.name == "result" && item.values.size() == 1)
                return {item.values[0], std::nullopt, true};
        return {};
    }
    return {};
}

Outcome execute(std::string_view source,
                const std::vector<std::pair<std::string, subleq::Cell>>& inputs = {}) {
    const auto image = subleq::tests::fixtures::compile_subleq(source);
    return image ? execute_compiled(*image, inputs) : Outcome{};
}

std::string arithmetic_source(std::string_view expression) {
    return "struct Operands { int x; int y; }; input Operands operands; "
           "output int result; int x; int y; x = operands.x; y = operands.y; result = " +
           std::string(expression) + "; present();";
}

void add_sub_boundaries() {
    constexpr auto min = static_cast<subleq::Cell>(-2147483647 - 1);
    constexpr auto max = static_cast<subleq::Cell>(2147483647);
    tt::expect(execute(arithmetic_source("x + y"), {{"x", max}, {"y", 1}}).result == min,
               "INT32_MAX + 1 wraps to INT32_MIN in real SUBLEQ");
    tt::expect(execute(arithmetic_source("x + y"), {{"x", min}, {"y", min}}).result == 0,
               "INT32_MIN + INT32_MIN wraps to zero");
    tt::expect(execute(arithmetic_source("x - y"), {{"x", min}, {"y", 1}}).result == max,
               "INT32_MIN - 1 wraps to INT32_MAX");
}

void multiplication_boundaries() {
    constexpr auto min = static_cast<subleq::Cell>(-2147483647 - 1);
    tt::expect(execute(arithmetic_source("x * y"), {{"x", min}, {"y", -1}}).result == min,
               "INT32_MIN * -1 wraps to INT32_MIN");
    tt::expect(execute(arithmetic_source("x * y"), {{"x", 46341}, {"y", 46341}}).result == -2147479015,
               "46341 squared wraps at the signed Int32 boundary");
}

void signed_comparisons() {
    const auto compare = [](std::string_view expression, subleq::Cell x, subleq::Cell y) {
        const std::string source = "struct Operands { int x; int y; }; "
            "input Operands operands; output int result; int x; int y; "
            "x = operands.x; y = operands.y; "
            "if (" + std::string(expression) + ") { result = 1; } else { result = 0; } present();";
        return execute(source, {{"x", x}, {"y", y}}).result;
    };
    constexpr auto min = static_cast<subleq::Cell>(-2147483647 - 1);
    constexpr auto max = static_cast<subleq::Cell>(2147483647);
    tt::expect(compare("x > y", max, -1) == 1, "INT32_MAX > -1 is true");
    tt::expect(compare("x < y", min, 1) == 1, "INT32_MIN < 1 is true");
    tt::expect(compare("x == y", min, min) == 1, "INT32_MIN equals itself");
}

void all_signed_relations() {
    constexpr auto min = static_cast<subleq::Cell>(-2147483647 - 1);
    constexpr auto max = static_cast<subleq::Cell>(2147483647);
    constexpr std::array<subleq::Cell, 7> values =
        {min, static_cast<subleq::Cell>(min + 1), -1, 0, 1,
         static_cast<subleq::Cell>(max - 1), max};
    constexpr std::array<std::string_view, 6> operators =
        {"<", "<=", ">", ">=", "==", "!="};
    for (std::size_t relation = 0; relation < operators.size(); ++relation) {
        const std::string source = "struct Operands { int x; int y; }; "
            "input Operands operands; output int result; int x; int y; "
            "x = operands.x; y = operands.y; "
            "if (x " + std::string(operators[relation]) +
            " y) { result = 1; } else { result = 0; } present();";
        const auto image = subleq::tests::fixtures::compile_subleq(source);
        tt::expect(image.has_value(), "comparison relation compiles to SUBLEQ");
        if (!image) continue;
        for (const auto x : values) for (const auto y : values) {
            bool expected = false;
            switch (relation) {
            case 0: expected = x < y; break;
            case 1: expected = x <= y; break;
            case 2: expected = x > y; break;
            case 3: expected = x >= y; break;
            case 4: expected = x == y; break;
            case 5: expected = x != y; break;
            default: break;
            }
            const auto observed = execute_compiled(*image, {{"x", x}, {"y", y}});
            if (observed.result != static_cast<subleq::Cell>(expected))
                std::cerr << "relation=" << operators[relation] << " x=" << x <<
                             " y=" << y << " actual=" <<
                             (observed.result ? std::to_string(*observed.result) : "no frame") << '\n';
            tt::expect(observed.result == static_cast<subleq::Cell>(expected),
                       "signed relation matrix follows Int32 ordering");
        }
    }
}

void division_remainder_boundaries() {
    constexpr auto min = static_cast<subleq::Cell>(-2147483647 - 1);
    tt::expect(execute(arithmetic_source("x / y"), {{"x", -7}, {"y", 3}}).result == -2,
               "-7 / 3 truncates toward zero");
    tt::expect(execute(arithmetic_source("x / y"), {{"x", 7}, {"y", -3}}).result == -2,
               "7 / -3 truncates toward zero");
    tt::expect(execute(arithmetic_source("x / y"), {{"x", min}, {"y", -1}}).result == min,
               "INT32_MIN / -1 wraps");
    tt::expect(execute(arithmetic_source("x % y"), {{"x", -7}, {"y", 3}}).result == -1,
               "remainder follows the negative dividend");
    tt::expect(execute(arithmetic_source("x % y"), {{"x", 7}, {"y", -3}}).result == 1,
               "remainder follows the positive dividend");
    const auto divide_zero = execute(arithmetic_source("x / y"), {{"x", 1}, {"y", 0}});
    tt::expect(divide_zero.reached_event && divide_zero.trap &&
               divide_zero.trap->reason == subleq::LanguageTrapReason::division_by_zero,
               "runtime division by zero publishes a language trap");
}

void division_nonpositive_magnitude_paths() {
    constexpr auto min = static_cast<subleq::Cell>(-2147483647 - 1);
    struct Case { subleq::Cell x, y, quotient, remainder; };
    constexpr std::array<Case, 5> cases = {{
        {min, 1, min, 0}, {min, 2, min / 2, 0}, {min, min, 1, 0},
        {1, min, 0, 1}, {-1, min, 0, -1},
    }};
    const auto division = subleq::tests::fixtures::compile_subleq(arithmetic_source("x / y"));
    const auto remainder = subleq::tests::fixtures::compile_subleq(arithmetic_source("x % y"));
    tt::expect(division.has_value() && remainder.has_value(),
               "extreme division and remainder sources compile");
    if (!division || !remainder) return;
    for (const auto& item : cases) {
        const auto inputs = std::vector<std::pair<std::string, subleq::Cell>>{
            {"x", item.x}, {"y", item.y}};
        const auto quotient = execute_compiled(*division, inputs);
        const auto modulus = execute_compiled(*remainder, inputs);
        if (quotient.result != item.quotient || modulus.result != item.remainder)
            std::cerr << "division x=" << item.x << " y=" << item.y <<
                         " q=" << (quotient.result ? std::to_string(*quotient.result) : "no frame") <<
                         " r=" << (modulus.result ? std::to_string(*modulus.result) : "no frame") << '\n';
        tt::expect(quotient.result == item.quotient, "extreme quotient matches Int32 contract");
        tt::expect(modulus.result == item.remainder, "extreme remainder matches Int32 contract");
    }
}

void constant_multiplication_directions() {
    constexpr auto max = static_cast<subleq::Cell>(2147483647);
    const auto multiply = [](std::string_view expression, subleq::Cell x) {
        const std::string source = "const int K = -4; input int x; output int result; "
            "result = " + std::string(expression) + "; present();";
        return execute(source, {{"x", x}}).result;
    };
    tt::expect(multiply("x * 4", max) == -4,
               "runtime x * 4 keeps the left runtime operand");
    tt::expect(multiply("4 * x", max) == -4,
               "4 * x keeps the right runtime operand");
    tt::expect(multiply("x * -4", max) == 4,
               "runtime multiplication by negative constant wraps");
    tt::expect(multiply("x * K", max) == 4,
               "declared constant K follows the same target arithmetic");
}

void fold_must_preserve_traps() {
    const auto indexed = execute(
        "input int i; output int result; int a[1] = [7]; "
        "result = a[i] * 0; present();", {{"i", 1}});
    tt::expect(indexed.reached_event && indexed.trap &&
               indexed.trap->reason == subleq::LanguageTrapReason::array_bounds,
               "multiplication by zero cannot erase a failing indexed operand");
    const auto zero_divided = execute(arithmetic_source("0 / y"), {{"x", 1}, {"y", 0}});
    tt::expect(zero_divided.reached_event && zero_divided.trap &&
               zero_divided.trap->reason == subleq::LanguageTrapReason::division_by_zero,
               "zero dividend cannot erase the denominator check");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"signed add and subtract"> :
    jh::test::tiny_test::test_definition<"signed add and subtract", &tests::add_sub_boundaries> {};
template<> struct jh::test::tiny_test::test<"signed multiplication"> :
    jh::test::tiny_test::test_definition<"signed multiplication", &tests::multiplication_boundaries> {};
template<> struct jh::test::tiny_test::test<"signed comparison"> :
    jh::test::tiny_test::test_definition<"signed comparison", &tests::signed_comparisons> {};
template<> struct jh::test::tiny_test::test<"six signed relations"> :
    jh::test::tiny_test::test_definition<"six signed relations", &tests::all_signed_relations> {};
template<> struct jh::test::tiny_test::test<"signed division and remainder"> :
    jh::test::tiny_test::test_definition<"signed division and remainder", &tests::division_remainder_boundaries> {};
template<> struct jh::test::tiny_test::test<"division at extreme magnitudes"> :
    jh::test::tiny_test::test_definition<"division at extreme magnitudes", &tests::division_nonpositive_magnitude_paths> {};
template<> struct jh::test::tiny_test::test<"constant multiplication directions"> :
    jh::test::tiny_test::test_definition<"constant multiplication directions", &tests::constant_multiplication_directions> {};
template<> struct jh::test::tiny_test::test<"folding preserves faults"> :
    jh::test::tiny_test::test_definition<"folding preserves faults", &tests::fold_must_preserve_traps> {};
template<> struct jh::test::tiny_test::session<"SUBLEQ machine arithmetic model"> :
    jh::test::tiny_test::session_definition<"SUBLEQ machine arithmetic model",
        jh::test::tiny_test::test<"signed add and subtract">,
        jh::test::tiny_test::test<"signed multiplication">,
        jh::test::tiny_test::test<"signed comparison">,
        jh::test::tiny_test::test<"six signed relations">,
        jh::test::tiny_test::test<"signed division and remainder">,
        jh::test::tiny_test::test<"division at extreme magnitudes">,
        jh::test::tiny_test::test<"constant multiplication directions">,
        jh::test::tiny_test::test<"folding preserves faults">> {};
namespace tests { [[maybe_unused]] const tt::session<"SUBLEQ machine arithmetic model"> registered{}; }
