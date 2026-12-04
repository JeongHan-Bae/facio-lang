#include <jh/test/cucumber/cucumber.hpp>

#include <subleq/runtime/machine.hpp>
#include "json_program.hpp"
#include "oracle_process.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace matrix_bdd {
namespace cucumber = jh::test::cucumber;
using subleq::Cell;
using Words = std::array<Cell, 4>;

std::optional<Cell> cell(const cucumber::DataTableRow& row, std::string_view name) {
    const auto value = row.at(name);
    if (!value) return std::nullopt;
    const auto parsed = cucumber::asInt(*value);
    if (!parsed || *parsed < std::numeric_limits<Cell>::min() ||
        *parsed > std::numeric_limits<Cell>::max()) return std::nullopt;
    return static_cast<Cell>(*parsed);
}

struct Suite {
    subleq::ProgramImage image;
    subleq::runtime::Machine machine;
    bool outputs_match = true;
    bool halts_after_present = true;
    std::size_t checked = 0;
    bool oracle_passed = false;

    Suite() {
        std::ifstream input(U128_PROGRAM_IMAGE);
        if (!input) throw std::runtime_error("cannot open facioc U128 JSON image");
        image = subleq::runtime::adapters::read_program(input);
        if (!machine.load(image)) throw std::runtime_error("cannot load facioc U128 JSON image");
    }
};

class Steps {
    Suite& suite_;

public:
    explicit Steps(Suite& suite) : suite_(suite) {}

    void compiled(cucumber::StepContext& context) const {
        context.expect(!suite_.image.image.empty(), "facioc produced a nonempty Program Image");
    }

    void vectors(const cucumber::DataTable& table, cucumber::StepContext& context) {
        suite_.checked = 0;
        for (const auto& row : table.rows()) {
            const auto id = row.at("id");
            const auto op = cell(row, "op");
            Words a{}, b{}, expected{};
            bool valid = id.has_value() && op.has_value();
            for (std::size_t i = 0; i < 4; ++i) {
                const auto suffix = std::to_string(i);
                const auto av = cell(row, "a" + suffix);
                const auto bv = cell(row, "b" + suffix);
                const auto wv = cell(row, "w" + suffix);
                valid &= av && bv && wv;
                if (av && bv && wv) { a[i] = *av; b[i] = *bv; expected[i] = *wv; }
            }
            if (!valid) { context.expect(false, "feature vector has invalid fields"); continue; }
            subleq::runtime::FrameSnapshot inputs{{"op", {*op}}};
            for (std::size_t i = 0; i < 4; ++i) {
                inputs.push_back({"a" + std::to_string(i), {a[i]}});
                inputs.push_back({"b" + std::to_string(i), {b[i]}});
            }
            if (!suite_.machine.reset() || !suite_.machine.submit_inputs(inputs)) {
                context.expect(false, "reset or input submission failed for " + std::string(*id));
                continue;
            }
            std::optional<Words> actual;
            std::size_t publications = 0;
            bool halted = false;
            for (std::size_t slice = 0; slice < 100'000; ++slice) {
                const auto step = suite_.machine.run(500'000);
                if (!step) break;
                if (step->status == subleq::runtime::Status::budget_exhausted) continue;
                if (step->status == subleq::runtime::Status::frame_ready) {
                    ++publications;
                    const auto frame = suite_.machine.published_frame();
                    if (!frame) break;
                    Words words{};
                    bool complete = true;
                    for (std::size_t i = 0; i < 4; ++i) {
                        const auto name = "out" + std::to_string(i);
                        const auto found = std::ranges::find_if(*frame,
                            [&](const auto& field) { return field.name == name; });
                        if (found == frame->end() || found->values.size() != 1) {
                            complete = false;
                            break;
                        }
                        words[i] = found->values[0];
                    }
                    if (complete) actual = words;
                    continue;
                }
                halted = step->status == subleq::runtime::Status::halted;
                break;
            }
            const bool matched = publications == 1 && actual == expected;
            suite_.outputs_match &= matched;
            suite_.halts_after_present &= halted;
            context.expect(matched, "published words match feature vector " + std::string(*id));
            context.expect(halted, "VM halts after vector " + std::string(*id));
            ++suite_.checked;
        }
    }

    void outputs(cucumber::StepContext& context) const {
        context.expect(suite_.checked == 8 && suite_.outputs_match,
                       "all eight feature vectors publish exactly one expected result");
    }

    void halted(cucumber::StepContext& context) const {
        context.expect(suite_.checked == 8 && suite_.halts_after_present,
                       "all eight feature vectors halt after publication");
    }

    void python_oracle(cucumber::StepContext& context) {
        const auto process = run_python_oracle(
            U128_ORACLE_SCRIPT, U128_PROGRAM_IMAGE, U128_NATIVE_VM);
        suite_.oracle_passed = process.passed();
        context.expect(suite_.oracle_passed, process.message());
    }

    void oracle_result(cucumber::StepContext& context) const {
        context.expect(suite_.oracle_passed,
                       "all U128 outputs equal independent modulo 2^128 results");
    }
};

using Definition = cucumber::StepDefinition<
    Steps,
    cucumber::Given<"the suite loads the compiler-generated U128 JSON image", &Steps::compiled>,
    cucumber::When<"each feature vector is submitted after a VM reset", &Steps::vectors>,
    cucumber::Then<"every vector publishes its four expected words exactly once", &Steps::outputs>,
    cucumber::Then<"every vector reaches halt after that publication", &Steps::halted>,
    cucumber::When<"the Python BigInt oracle runs 39 boundary and seeded vectors on Native SUBLEQ", &Steps::python_oracle>,
    cucumber::Then<"every arithmetic result equals the independent modulo 2^128 result", &Steps::oracle_result>
>;
} // namespace matrix_bdd

int main() {
    try {
        matrix_bdd::Suite suite;
        const auto result = jh::test::cucumber::run_file<matrix_bdd::Definition>(U128_FEATURE, suite);
        if (!result) return 1;
        std::cout << jh::test::cucumber::format_report(*result);
        return result->passed() ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "U128 BDD setup error: " << error.what() << '\n';
        return 1;
    }
}
