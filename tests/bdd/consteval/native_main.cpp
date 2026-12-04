#include <jh/test/cucumber/cucumber.hpp>

#include <subleq/runtime/machine.hpp>
#include "json_program.hpp"

#include <cstdint>
#include <fstream>
#include <iostream>
#include <optional>
#include <stdexcept>

namespace sqrt_bdd {
namespace cucumber = jh::test::cucumber;

std::int32_t integer_sqrt(std::int64_t target) {
    std::int32_t low = 0;
    std::int32_t high = 1536;
    while (low < high) {
        const auto middle = low + (high - low + 1) / 2;
        if (static_cast<std::int64_t>(middle) * middle <= target) low = middle;
        else high = middle - 1;
    }
    return low;
}

struct Suite {
    subleq::ProgramImage image;
    subleq::runtime::Machine machine;
    bool published = false;

    Suite() {
        std::ifstream input(SUBLEQ_SQRT_TABLE_IMAGE);
        if (!input) throw std::runtime_error("cannot open facioc square-root JSON image");
        image = subleq::runtime::adapters::read_program(input);
        if (image.image.empty() || !machine.load(image))
            throw std::runtime_error("cannot load facioc square-root JSON image");
    }
};

class Steps {
    Suite& suite_;

public:
    explicit Steps(Suite& suite) : suite_(suite) {}

    void compiled(cucumber::StepContext& context) const {
        context.expect(suite_.image.exports.size() == 1 &&
                       suite_.image.exports[0].length == 1536,
                       "facioc materialized a 1536-cell output");
    }

    void execute(cucumber::StepContext& context) {
        const auto result = suite_.machine.run(1'000'000);
        suite_.published = result && result->status == subleq::runtime::Status::frame_ready;
        context.expect(suite_.published, "Native SUBLEQ reaches present");
    }

    void full_table(cucumber::StepContext& context) const {
        const auto frame = suite_.machine.published_frame();
        bool matches = suite_.published && frame && frame->size() == 1 &&
                       frame->front().values.size() == 1536;
        if (matches) {
            for (std::int32_t index = 0; index < 1536; ++index) {
                const auto target = std::int64_t{1536} * 1536 -
                                    std::int64_t{index} * index - 1;
                if (frame->front().values[static_cast<std::size_t>(index)] != integer_sqrt(target)) {
                    matches = false;
                    break;
                }
            }
        }
        context.expect(matches, "all 1536 cells satisfy the independent Int64 oracle");
    }

    void reviewed(const cucumber::DataTable& table, cucumber::StepContext& context) const {
        const auto frame = suite_.machine.published_frame();
        const auto parse = [](const auto& text) -> std::optional<std::int64_t> {
            if (!text) return std::nullopt;
            const auto value = cucumber::asInt(*text);
            return value ? std::optional<std::int64_t>(*value) : std::nullopt;
        };
        for (const auto& row : table.rows()) {
            const auto index = parse(row.at("index"));
            const auto value = parse(row.at("value"));
            context.expect(index && value && *index >= 0 && *index < 1536 && frame &&
                           frame->size() == 1 &&
                           frame->front().values[static_cast<std::size_t>(*index)] == *value,
                           "reviewed feature entry matches published output");
        }
    }

    void reset(cucumber::StepContext& context) {
        const auto result = suite_.machine.reset();
        context.expect(result && suite_.machine.memory() == suite_.image.image,
                       "Reset restores the complete compiler-generated image");
    }
};

using Definition = cucumber::StepDefinition<
    Steps,
    cucumber::Given<"the suite loads the compiler-generated square-root table JSON image", &Steps::compiled>,
    cucumber::When<"the Native runner executes that image", &Steps::execute>,
    cucumber::Then<"one publication contains 1536 cells matching the independent integer square-root rule", &Steps::full_table>,
    cucumber::Then<"these reviewed entries equal the feature values", &Steps::reviewed>,
    cucumber::Then<"reset restores the original JSON image cells", &Steps::reset>
>;
} // namespace sqrt_bdd

int main() {
    try {
        sqrt_bdd::Suite suite;
        const auto report = jh::test::cucumber::run_file<sqrt_bdd::Definition>(
            SUBLEQ_SQRT_TABLE_FEATURE, suite);
        if (!report) return 1;
        std::cout << jh::test::cucumber::format_report(*report);
        return report->passed() ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "Square-root BDD setup error: " << error.what() << '\n';
        return 1;
    }
}
