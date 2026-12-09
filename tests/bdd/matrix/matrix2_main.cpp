#include <jh/test/cucumber/cucumber.hpp>

#include <subleq/runtime/machine.hpp>
#include "json_program.hpp"
#include "oracle_process.hpp"

#include <array>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace matrix2_bdd {
namespace cucumber = jh::test::cucumber;
using subleq::Cell;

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
    std::size_t checked = 0;
    bool matched = true;
    bool oracle_passed = false;

    Suite() {
        std::ifstream input(MATRIX2_PROGRAM_IMAGE);
        if (!input) throw std::runtime_error("cannot open facioc Matrix2 JSON image");
        image = subleq::runtime::adapters::read_program(input);
        if (!machine.load(image)) throw std::runtime_error("cannot load facioc Matrix2 JSON image");
    }
};

class Steps {
    Suite& suite_;

public:
    explicit Steps(Suite& suite) : suite_(suite) {}

    void compiled(cucumber::StepContext& context) const {
        context.expect(!suite_.image.image.empty(), "facioc emitted a nonempty Matrix2 image");
    }

    void cases(const cucumber::DataTable& table, cucumber::StepContext& context) {
        static constexpr std::array names{"00", "01", "10", "11"};
        suite_.checked = 0;
        suite_.matched = true;
        for (const auto& row : table.rows()) {
            const auto id = row.at("id");
            const auto alias = cell(row, "alias");
            std::vector<Cell> a(16), b(16), expected(16);
            bool valid = id && alias;
            for (std::size_t entry = 0; entry < 4; ++entry) {
                const auto av = cell(row, "a" + std::string(names[entry]));
                const auto bv = cell(row, "b" + std::string(names[entry]));
                const auto cv = cell(row, "c" + std::string(names[entry]));
                valid &= av && bv && cv;
                if (av && bv && cv) {
                    a[entry * 4] = *av;
                    b[entry * 4] = *bv;
                    expected[entry * 4] = *cv;
                }
            }
            if (!valid) { context.expect(false, "matrix feature row is invalid"); continue; }
            std::vector<Cell> request = a;
            request.insert(request.end(), b.begin(), b.end());
            request.push_back(*alias);
            const subleq::runtime::FrameSnapshot inputs{{"request", std::move(request)}};
            if (!suite_.machine.reset() || !suite_.machine.submit_inputs(inputs)) {
                context.expect(false, "Matrix2 reset or host input failed");
                continue;
            }
            std::size_t publications = 0;
            std::optional<std::vector<Cell>> actual;
            bool halted = false;
            for (std::size_t slice = 0; slice < 100'000; ++slice) {
                const auto step = suite_.machine.run(500'000);
                if (!step) break;
                if (step->status == subleq::runtime::Status::budget_exhausted) continue;
                if (step->status == subleq::runtime::Status::frame_ready) {
                    ++publications;
                    const auto frame = suite_.machine.published_frame();
                    if (frame && frame->size() == 1 && frame->front().name == "response")
                        actual = frame->front().values;
                    continue;
                }
                halted = step->status == subleq::runtime::Status::halted;
                break;
            }
            const bool passed = publications == 1 && actual == expected && halted;
            suite_.matched &= passed;
            context.expect(passed, "Matrix2 result and halt match feature case " + std::string(*id));
            ++suite_.checked;
        }
    }

    void results(cucumber::StepContext& context) const {
        context.expect(suite_.checked == 8 && suite_.matched,
                       "all eight general Matrix2 examples publish a complete result");
    }

    void python_oracle(cucumber::StepContext& context) {
        const auto checked = matrix_bdd::check_python_oracle(
            suite_.machine, MATRIX2_ORACLE_SCRIPT, MATRIX2_ORACLE_ROWS, 33, 16, 12);
        suite_.oracle_passed = checked.passed;
        context.expect(suite_.oracle_passed, checked.message);
    }

    void oracle_result(cucumber::StepContext& context) const {
        context.expect(suite_.oracle_passed,
                       "all sixteen signed words equal the independent product");
    }
};

using Definition = cucumber::StepDefinition<
    Steps,
    cucumber::Given<"the suite loads the compiler-generated Matrix2 JSON image", &Steps::compiled>,
    cucumber::When<"each matrix case runs after reset", &Steps::cases>,
    cucumber::Then<"each case publishes exactly one complete 16-word matrix and halts", &Steps::results>,
    cucumber::When<"Python supplies 12 independent BigInt matrices for the loaded Native image", &Steps::python_oracle>,
    cucumber::Then<"all sixteen output words equal the independent matrix product", &Steps::oracle_result>
>;
} // namespace matrix2_bdd

int main() {
    try {
        matrix2_bdd::Suite suite;
        const auto report = jh::test::cucumber::run_file<matrix2_bdd::Definition>(
            MATRIX2_FEATURE, suite);
        if (!report) return 1;
        std::cout << jh::test::cucumber::format_report(*report);
        return report->passed() ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "Matrix2 BDD setup error: " << error.what() << '\n';
        return 1;
    }
}
