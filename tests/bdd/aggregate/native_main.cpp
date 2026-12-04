#include <jh/test/cucumber/cucumber.hpp>

#include <subleq/runtime/machine.hpp>
#include "json_program.hpp"

#include <array>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <vector>

namespace aggregate_bdd {
namespace cucumber = jh::test::cucumber;

struct Stop {
    std::vector<subleq::Cell> memory;
    std::vector<subleq::Cell> frame;
    subleq::Address pc;
    std::uint64_t cycles;
    bool partial_copy;
    bool early_frame;
};

std::optional<Stop> execute(const subleq::ProgramImage& image, std::uint32_t budget) {
    const auto data = std::ranges::find_if(image.exports,
        [](const subleq::ExportDescriptor& item) { return item.name == "data"; });
    if (data == image.exports.end() || data->length != 256) return std::nullopt;
    subleq::runtime::Machine machine;
    if (!machine.load(image)) return std::nullopt;
    bool partial_copy = false;
    bool early_frame = false;
    for (std::size_t call = 0; call < 1'000'000; ++call) {
        const auto result = machine.run(budget);
        if (!result) return std::nullopt;
        if (result->status == subleq::runtime::Status::budget_exhausted) {
            early_frame |= machine.published_frame() != nullptr;
            std::size_t written = 0;
            for (std::size_t index = 0; index < data->length; ++index)
                written += machine.memory()[data->address + index] == 7;
            partial_copy |= written > 0 && written < data->length;
            continue;
        }
        if (result->status != subleq::runtime::Status::frame_ready) return std::nullopt;
        const auto frame = machine.published_frame();
        if (!frame || frame->size() != 1 || frame->front().values.size() != 256)
            return std::nullopt;
        return Stop{machine.memory().copy(), frame->front().values,
                    machine.pc(), machine.cycles(), partial_copy, early_frame};
    }
    return std::nullopt;
}

struct Suite {
    subleq::ProgramImage image;
    std::optional<Stop> whole;
    std::array<std::optional<Stop>, 3> sliced;

    Suite() {
        std::ifstream input(SUBLEQ_AGGREGATE_IMAGE);
        if (!input) throw std::runtime_error("cannot open aggregate JSON image");
        image = subleq::runtime::adapters::read_program(input);
        if (image.image.empty()) throw std::runtime_error("empty aggregate JSON image");
    }
};

class Steps {
    Suite& suite_;

public:
    explicit Steps(Suite& suite) : suite_(suite) {}

    void compiled(cucumber::StepContext& context) const {
        context.expect(!suite_.image.image.empty(), "facioc produced an aggregate image");
    }

    void large(cucumber::StepContext&) { suite_.whole = execute(suite_.image, 100'000); }

    void full_frame(cucumber::StepContext& context) const {
        context.expect(suite_.whole &&
                       suite_.whole->frame == std::vector<subleq::Cell>(256, 7),
                       "published aggregate has all 256 expected cells");
    }

    void sliced(cucumber::StepContext&) {
        constexpr std::array budgets{1u, 7u, 31u};
        for (std::size_t i = 0; i < budgets.size(); ++i)
            suite_.sliced[i] = execute(suite_.image, budgets[i]);
    }

    void no_partial(cucumber::StepContext& context) const {
        for (const auto& stop : suite_.sliced)
            context.expect(stop && stop->partial_copy && !stop->early_frame,
                           "budget cut sees internal copy but no partial frame");
    }

    void identical(cucumber::StepContext& context) const {
        for (const auto& stop : suite_.sliced)
            context.expect(suite_.whole && stop &&
                           stop->memory == suite_.whole->memory &&
                           stop->frame == suite_.whole->frame &&
                           stop->pc == suite_.whole->pc &&
                           stop->cycles == suite_.whole->cycles,
                           "resumed run matches full machine stop");
    }
};

using Definition = cucumber::StepDefinition<
    Steps,
    cucumber::Given<"the suite loads the compiler-generated aggregate JSON image", &Steps::compiled>,
    cucumber::When<"the aggregate program runs with a large instruction budget", &Steps::large>,
    cucumber::Then<"it publishes 256 cells all equal to 7", &Steps::full_frame>,
    cucumber::When<"it runs with instruction budgets 1, 7, and 31", &Steps::sliced>,
    cucumber::Then<"budget cuts expose partial internal progress but no partial publication", &Steps::no_partial>,
    cucumber::Then<"all runs reach the same machine state and published frame", &Steps::identical>
>;
} // namespace aggregate_bdd

int main() {
    try {
        aggregate_bdd::Suite suite;
        const auto report = jh::test::cucumber::run_file<aggregate_bdd::Definition>(
            SUBLEQ_AGGREGATE_FEATURE, suite);
        if (!report) return 1;
        std::cout << jh::test::cucumber::format_report(*report);
        return report->passed() ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "Aggregate BDD setup error: " << error.what() << '\n';
        return 1;
    }
}
