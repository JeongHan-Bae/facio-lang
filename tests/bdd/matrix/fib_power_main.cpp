#include <jh/test/cucumber/cucumber.hpp>

#include <subleq/runtime/machine.hpp>
#include "json_program.hpp"
#include "oracle_process.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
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

namespace fib_power_bdd {
namespace cucumber = jh::test::cucumber;
using subleq::Cell;

std::optional<Cell> table_cell(const cucumber::DataTableRow& row, std::string_view key) {
    const auto text = row.at(key);
    if (!text) return std::nullopt;
    const auto parsed = cucumber::asInt(*text);
    if (!parsed || *parsed < std::numeric_limits<Cell>::min() ||
        *parsed > std::numeric_limits<Cell>::max()) return std::nullopt;
    return static_cast<Cell>(*parsed);
}

using FourWords = std::array<Cell, 4>;

struct PowerWords {
    FourWords next{};
    FourWords current{};
    FourWords previous{};
};

std::optional<PowerWords> table_power(const cucumber::DataTableRow& row,
                                      Cell exponent) {
    const auto found_exponent = table_cell(row, "exponent");
    if (!found_exponent || *found_exponent != exponent) return std::nullopt;
    PowerWords power;
    for (std::size_t word = 0; word < 4; ++word) {
        const auto suffix = std::to_string(word);
        const auto next = table_cell(row, "next" + suffix);
        const auto current = table_cell(row, "current" + suffix);
        const auto previous = table_cell(row, "previous" + suffix);
        if (!(next && current && previous)) return std::nullopt;
        power.next[word] = *next;
        power.current[word] = *current;
        power.previous[word] = *previous;
    }
    return power;
}

FourWords add_words(const FourWords& left, const FourWords& right) {
    FourWords sum{};
    std::uint64_t carry = 0;
    for (std::size_t word = 0; word < 4; ++word) {
        const std::uint64_t total =
            std::bit_cast<std::uint32_t>(left[word]) +
            std::uint64_t{std::bit_cast<std::uint32_t>(right[word])} + carry;
        sum[word] = std::bit_cast<Cell>(static_cast<std::uint32_t>(total));
        carry = total >> 32;
    }
    return sum;
}

std::vector<Cell> matrix_words(const PowerWords& power) {
    std::vector<Cell> result;
    result.reserve(16);
    for (const auto& field : {power.next, power.current,
                              power.current, power.previous})
        result.insert(result.end(), field.begin(), field.end());
    return result;
}

std::vector<Cell> pair_words(const PowerWords& power) {
    std::vector<Cell> result;
    result.reserve(8);
    result.insert(result.end(), power.current.begin(), power.current.end());
    result.insert(result.end(), power.previous.begin(), power.previous.end());
    return result;
}

subleq::runtime::FrameSnapshot fib_inputs(Cell n, Cell mode, Cell left,
                                          Cell right, Cell custom,
                                          FourWords initial0 = {},
                                          FourWords initial1 = {}) {
    std::vector<Cell> request{n, mode, left, right, custom};
    request.insert(request.end(), initial0.begin(), initial0.end());
    request.insert(request.end(), initial1.begin(), initial1.end());
    return {{"request", std::move(request)}};
}

subleq::runtime::FrameSnapshot matrix_inputs(const std::vector<Cell>& a,
                                             const std::vector<Cell>& b) {
    std::vector<Cell> request = a;
    request.insert(request.end(), b.begin(), b.end());
    request.push_back(0);
    return {{"request", std::move(request)}};
}

std::optional<std::vector<Cell>> drive_frame(subleq::runtime::Machine& machine,
                                              std::string_view name,
                                              std::size_t root_length,
                                              std::size_t offset,
                                              std::size_t length) {
    std::optional<std::vector<Cell>> output;
    std::size_t publications = 0;
    for (std::size_t slice = 0; slice < 100'000; ++slice) {
        const auto step = machine.run(500'000);
        if (!step) return std::nullopt;
        if (step->status == subleq::runtime::Status::budget_exhausted) continue;
        if (step->status == subleq::runtime::Status::frame_ready) {
            ++publications;
            const auto frame = machine.published_frame();
            if (!frame) return std::nullopt;
            const auto found = std::ranges::find_if(*frame,
                [&](const auto& field) { return field.name == name; });
            if (found == frame->end() || found->values.size() != root_length ||
                offset + length > root_length)
                return std::nullopt;
            output.emplace(found->values.begin() + static_cast<std::ptrdiff_t>(offset),
                           found->values.begin() + static_cast<std::ptrdiff_t>(offset + length));
            continue;
        }
        return step->status == subleq::runtime::Status::halted && publications == 1
            ? output : std::nullopt;
    }
    return std::nullopt;
}

struct BudgetTrace {
    std::vector<subleq::runtime::Status> events;
    std::optional<subleq::runtime::FrameSnapshot> frame;
    std::vector<Cell> memory;
    subleq::Address pc = 0;
    std::uint64_t cycles = 0;
    bool partial_frame = false;
};

std::optional<BudgetTrace> run_budget(const subleq::ProgramImage& image,
                                      std::uint32_t budget,
                                      const subleq::runtime::FrameSnapshot& request) {
    subleq::runtime::Machine machine;
    if (!machine.load(image) || !machine.submit_inputs(request))
        return std::nullopt;
    BudgetTrace trace;
    for (std::size_t call = 0; call < 50'000'000; ++call) {
        const auto step = machine.run(budget);
        if (!step) return std::nullopt;
        if (step->status == subleq::runtime::Status::budget_exhausted) {
            if (trace.events.empty() && machine.published_frame()) trace.partial_frame = true;
            continue;
        }
        trace.events.push_back(step->status);
        if (step->status == subleq::runtime::Status::frame_ready) {
            const auto frame = machine.published_frame();
            if (!frame) return std::nullopt;
            trace.frame = *frame;
            continue;
        }
        if (step->status != subleq::runtime::Status::halted) return std::nullopt;
        trace.memory = machine.memory().copy();
        trace.pc = machine.pc();
        trace.cycles = machine.cycles();
        return trace;
    }
    return std::nullopt;
}

struct Suite {
    subleq::ProgramImage image;
    subleq::runtime::Machine machine;
    subleq::ProgramImage matrix_image;
    subleq::runtime::Machine matrix_machine;
    std::optional<std::array<Cell, 4>> words;
    std::optional<subleq::runtime::MachineError> error;
    std::size_t publications = 0;
    bool halted = false;
    std::size_t special_checked = 0;
    bool special_matched = true;
    bool boundary_matched = false;
    bool oracle_passed = false;
    std::optional<BudgetTrace> whole_budget;
    std::optional<BudgetTrace> single_budget;

    Suite() {
        std::ifstream input(FIB_POWER_PROGRAM_IMAGE);
        if (!input) throw std::runtime_error("cannot open facioc FibPower JSON image");
        image = subleq::runtime::adapters::read_program(input);
        if (!machine.load(image)) throw std::runtime_error("cannot load facioc FibPower JSON image");
        std::ifstream matrix_input(MATRIX2_PROGRAM_IMAGE);
        if (!matrix_input) throw std::runtime_error("cannot open facioc Matrix2 JSON image");
        matrix_image = subleq::runtime::adapters::read_program(matrix_input);
        if (!matrix_machine.load(matrix_image))
            throw std::runtime_error("cannot load facioc Matrix2 JSON image");
    }
};

class Steps {
    Suite& suite_;

public:
    explicit Steps(Suite& suite) : suite_(suite) {}

    void compiled(cucumber::StepContext& context) const {
        context.expect(!suite_.image.image.empty(), "facioc emitted the FibPower JSON image");
    }

    void reset(cucumber::StepContext& context) {
        suite_.words.reset();
        suite_.error.reset();
        suite_.publications = 0;
        suite_.halted = false;
        context.expect(bool(suite_.machine.reset()), "VM resets the immutable compiler image");
    }

    void run(std::int64_t n, std::int64_t custom,
             std::int64_t f0, std::int64_t f1,
             cucumber::StepContext& context) {
        const auto inputs = fib_inputs(static_cast<Cell>(n), 0, 0, 0,
            static_cast<Cell>(custom), {static_cast<Cell>(f0), 0, 0, 0},
            {static_cast<Cell>(f1), 0, 0, 0});
        if (!suite_.machine.submit_inputs(inputs)) {
            context.expect(false, "FibPower host input version is accepted");
            return;
        }
        for (std::size_t slice = 0; slice < 100'000; ++slice) {
            const auto step = suite_.machine.run(500'000);
            if (!step) {
                suite_.error = step.error();
                return;
            }
            if (step->status == subleq::runtime::Status::budget_exhausted) continue;
            if (step->status == subleq::runtime::Status::frame_ready) {
                ++suite_.publications;
                const auto frame = suite_.machine.published_frame();
                if (frame) {
                    const auto found = std::ranges::find_if(*frame,
                        [](const auto& field) { return field.name == "response"; });
                    if (found == frame->end() || found->values.size() != 12) continue;
                    std::array<Cell, 4> result{};
                    for (std::size_t i = 0; i < 4; ++i)
                        result[i] = found->values[i];
                    suite_.words = result;
                }
                continue;
            }
            suite_.halted = step->status == subleq::runtime::Status::halted;
            return;
        }
        context.expect(false, "FibPower execution exceeded the bounded slice count");
    }

    void output(std::int64_t w0, std::int64_t w1,
                std::int64_t w2, std::int64_t w3,
                cucumber::StepContext& context) const {
        context.expect(suite_.words &&
                       *suite_.words == std::array<Cell, 4>{
                           static_cast<Cell>(w0), static_cast<Cell>(w1),
                           static_cast<Cell>(w2), static_cast<Cell>(w3)},
                       "FibPower publishes the four feature-specified signed words");
    }

    void halted(cucumber::StepContext& context) const {
        context.expect(suite_.halted && !suite_.error && suite_.publications == 1,
                       "FibPower publishes once then halts");
    }

    void trapped(cucumber::StepContext& context) const {
        const auto trap = suite_.machine.language_trap();
        context.expect(suite_.error == subleq::runtime::MachineError::program_trap &&
                       trap && trap->reason == subleq::LanguageTrapReason::explicit_trap &&
                       suite_.publications == 0 && !suite_.machine.published_frame(),
                       "negative exponent traps before any publication");
    }

    void special_cases(const cucumber::DataTable& table, cucumber::StepContext& context) {
        suite_.special_checked = 0;
        suite_.special_matched = true;
        for (const auto& row : table.rows()) {
            const auto id = row.at("id");
            const auto mode = table_cell(row, "mode");
            const auto m = table_cell(row, "m");
            const auto n = table_cell(row, "n");
            const auto an = table_cell(row, "an");
            const auto ac = table_cell(row, "ac");
            const auto ap = table_cell(row, "ap");
            const auto bn = table_cell(row, "bn");
            const auto bc = table_cell(row, "bc");
            const auto bp = table_cell(row, "bp");
            const auto cn = table_cell(row, "cn");
            const auto cc = table_cell(row, "cc");
            const auto cp = table_cell(row, "cp");
            if (!(id && mode && m && n && an && ac && ap && bn && bc && bp &&
                  cn && cc && cp)) {
                context.expect(false, "specialized feature row is valid");
                continue;
            }
            if (!suite_.machine.reset() ||
                !suite_.machine.submit_inputs(fib_inputs(0, *mode, *m, *n, 0))) {
                context.expect(false, "specialized input resets and submits");
                continue;
            }
            const auto special = drive_frame(suite_.machine, "response", 12, 4, 8);
            const std::vector<Cell> a{
                *an, 0, 0, 0, *ac, 0, 0, 0,
                *ac, 0, 0, 0, *ap, 0, 0, 0};
            const std::vector<Cell> b{
                *bn, 0, 0, 0, *bc, 0, 0, 0,
                *bc, 0, 0, 0, *bp, 0, 0, 0};
            if (!suite_.matrix_machine.reset() ||
                !suite_.matrix_machine.submit_inputs(matrix_inputs(a, b))) {
                context.expect(false, "general matrix input resets and submits");
                continue;
            }
            const auto general = drive_frame(suite_.matrix_machine, "response", 16, 0, 16);
            const std::vector<Cell> expected{
                *cc, 0, 0, 0, *cp, 0, 0, 0};
            bool passed = special && general && *special == expected &&
                          static_cast<std::int64_t>(*cc) + *cp == *cn;
            if (passed) {
                for (std::size_t word = 0; word < 4; ++word) {
                    passed &= (*general)[word] == (word == 0 ? *cn : 0);
                    passed &= (*general)[4 + word] == (*special)[word];
                    passed &= (*general)[8 + word] == (*special)[word];
                    passed &= (*general)[12 + word] == (*special)[4 + word];
                }
            }
            suite_.special_matched &= passed;
            context.expect(passed, "two-field and general products match " + std::string(*id));
            ++suite_.special_checked;
        }
    }

    void special_results(cucumber::StepContext& context) const {
        context.expect(suite_.special_checked == 6 && suite_.special_matched,
                       "all six legal two-field FibPower products match general Matrix2 and feature values");
    }

    void boundary_product(const cucumber::DataTable& table,
                          cucumber::StepContext& context) {
        suite_.boundary_matched = false;
        const auto& rows = table.rows();
        if (rows.size() != 3) {
            context.expect(false, "boundary feature specifies exactly three powers");
            return;
        }
        const auto left = table_power(rows[0], 93);
        const auto right = table_power(rows[1], 94);
        const auto target = table_power(rows[2], 187);
        if (!(left && right && target)) {
            context.expect(false, "boundary feature supplies complete four-word powers");
            return;
        }
        const bool valid_next = add_words(left->current, left->previous) == left->next &&
                                add_words(right->current, right->previous) == right->next &&
                                add_words(target->current, target->previous) == target->next;
        context.expect(valid_next, "each feature next field derives from its two stored fields");
        if (!valid_next) return;
        if (!suite_.machine.reset() ||
            !suite_.machine.submit_inputs(fib_inputs(0, 1, 93, 94, 0))) {
            context.expect(false, "specialized boundary input resets and submits");
            return;
        }
        const auto specialized = drive_frame(suite_.machine, "response", 12, 4, 8);
        if (!suite_.matrix_machine.reset() ||
            !suite_.matrix_machine.submit_inputs(matrix_inputs(
                matrix_words(*left), matrix_words(*right)))) {
            context.expect(false, "general boundary input resets and submits");
            return;
        }
        const auto general = drive_frame(suite_.matrix_machine, "response", 16, 0, 16);
        suite_.boundary_matched = specialized && general &&
                                  *specialized == pair_words(*target) &&
                                  *general == matrix_words(*target);
        context.expect(suite_.boundary_matched,
                       "Q^93 times Q^94 equals Q^187 in all sixteen general Cells");
    }

    void boundary_result(cucumber::StepContext& context) const {
        context.expect(suite_.boundary_matched,
                       "two-field result reconstructs the complete cross-word matrix product");
    }

    void python_oracle(cucumber::StepContext& context) {
        const auto checked = matrix_bdd::check_python_oracle(
            suite_.machine, FIB_POWER_ORACLE_SCRIPT, FIB_POWER_ORACLE_ROWS, 13, 12, 15);
        suite_.oracle_passed = checked.passed;
        context.expect(suite_.oracle_passed, checked.message);
    }

    void oracle_result(cucumber::StepContext& context) const {
        context.expect(suite_.oracle_passed,
                       "Fibonacci and complete two-field powers agree modulo 2^128");
    }

    void budgets(std::int64_t mode, std::int64_t n,
                 std::int64_t left, std::int64_t right,
                 cucumber::StepContext& context) {
        if (mode < 0 || mode > 2 || n < 0 || left < 0 || right < 0 ||
            n > std::numeric_limits<Cell>::max() ||
            left > std::numeric_limits<Cell>::max() ||
            right > std::numeric_limits<Cell>::max()) {
            context.expect(false, "budget request is within the defined input range");
            return;
        }
        const auto request = fib_inputs(static_cast<Cell>(n), static_cast<Cell>(mode),
                                        static_cast<Cell>(left), static_cast<Cell>(right), 0);
        suite_.whole_budget = run_budget(suite_.image, 500'000, request);
        suite_.single_budget = run_budget(suite_.image, 1, request);
        context.expect(suite_.whole_budget && suite_.single_budget,
                       "both bounded Native runs reach halt");
    }

    void same_budget_result(cucumber::StepContext& context) const {
        const auto& whole = suite_.whole_budget;
        const auto& single = suite_.single_budget;
        const std::vector expected_events{
            subleq::runtime::Status::frame_ready,
            subleq::runtime::Status::halted
        };
        const subleq::runtime::FrameSnapshot expected_frame{{
            "response", {2, 0, 0, 0, 2, 0, 0, 0, 1, 0, 0, 0}
        }};
        context.expect(whole && single && whole->events == expected_events &&
                       single->events == expected_events &&
                       whole->frame == expected_frame &&
                       single->frame == expected_frame &&
                       whole->frame == single->frame && whole->memory == single->memory &&
                       whole->pc == single->pc && whole->cycles == single->cycles,
                       "the request publishes Q cubed once and preserves the complete machine result");
    }

    void no_partial(cucumber::StepContext& context) const {
        context.expect(suite_.whole_budget && suite_.single_budget &&
                       !suite_.whole_budget->partial_frame &&
                       !suite_.single_budget->partial_frame,
                       "budget return before present leaves the published frame empty");
    }
};

using Definition = cucumber::StepDefinition<
    Steps,
    cucumber::Given<"the suite loads the compiler-generated FibPower JSON image", &Steps::compiled>,
    cucumber::Given<"the VM is reset before this input", &Steps::reset>,
    cucumber::When<"n <int> and custom mode <int> with initial values <int> and <int> run", &Steps::run>,
    cucumber::Then<"the four words are <int>, <int>, <int>, <int>", &Steps::output>,
    cucumber::Then<"the VM halts after exactly one publication", &Steps::halted>,
    cucumber::Then<"the source's explicit trap occurs before any publication", &Steps::trapped>,
    cucumber::When<"these legal powers run through the specialized and general paths", &Steps::special_cases>,
    cucumber::Then<"every specialized pair equals the feature and general matrix product", &Steps::special_results>,
    cucumber::When<"Python supplies 15 independent iterative BigInt expectations for the loaded Native image", &Steps::python_oracle>,
    cucumber::Then<"both the complete FibPower pair and Fibonacci output agree modulo 2^128", &Steps::oracle_result>,
    cucumber::When<"mode <int> n <int> left <int> right <int> runs with large and single-instruction budgets", &Steps::budgets>,
    cucumber::Then<"both runs have identical output, memory, PC, cycles, and event order", &Steps::same_budget_result>,
    cucumber::Then<"no budget return publishes a partial frame", &Steps::no_partial>,
    cucumber::When<"these complete Q powers run through specialized and general Matrix2", &Steps::boundary_product>,
    cucumber::Then<"the specialized pair reconstructs the complete general matrix product", &Steps::boundary_result>
>;
} // namespace fib_power_bdd

int main() {
    try {
        fib_power_bdd::Suite suite;
        const auto report = jh::test::cucumber::run_file<fib_power_bdd::Definition>(
            FIB_POWER_FEATURE, suite);
        if (!report) return 1;
        std::cout << jh::test::cucumber::format_report(*report);
        return report->passed() ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "FibPower BDD setup error: " << error.what() << '\n';
        return 1;
    }
}
