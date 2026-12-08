#include <jh/test/cucumber/cucumber.hpp>

#include <subleq/runtime/machine.hpp>
#include "json_program.hpp"

#include <fstream>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <vector>

namespace template_function_bdd {
namespace cucumber = jh::test::cucumber;
using subleq::runtime::Status;

struct Suite {
    subleq::ProgramImage function_image;
    subleq::ProgramImage aggregate_image;

    Suite() {
        std::ifstream function_input(TEMPLATE_FUNCTION_IMAGE);
        if (!function_input)
            throw std::runtime_error("cannot open compiled function template image");
        function_image = subleq::runtime::adapters::read_program(function_input);
        std::ifstream aggregate_input(AGGREGATE_TEMPLATE_IMAGE);
        if (!aggregate_input)
            throw std::runtime_error("cannot open compiled aggregate template image");
        aggregate_image = subleq::runtime::adapters::read_program(aggregate_input);
    }
};

class Steps {
public:
    explicit Steps(Suite& suite) : suite_(suite) {}

    void load(cucumber::StepContext& context) {
        publications_ = 0;
        context.expect(bool(machine_.load(suite_.function_image)),
                       "Native VM loads the image emitted by facioc");
    }

    void load_aggregate(cucumber::StepContext& context) {
        publications_ = 0;
        context.expect(bool(machine_.load(suite_.aggregate_image)),
                       "Native VM loads the compiled aggregate template image");
    }

    void next(cucumber::StepContext& context) {
        for (std::size_t slice = 0; slice < 100'000; ++slice) {
            const auto result = machine_.run(100'000);
            if (!result) {
                context.expect(false, "Native VM returned an execution error");
                return;
            }
            if (result->status == Status::budget_exhausted) continue;
            last_ = result->status;
            if (last_ == Status::frame_ready) ++publications_;
            return;
        }
        context.expect(false, "Native VM exhausted the bounded schedule");
    }

    void selected(cucumber::StepContext& context) const {
        const auto frame = machine_.published_frame();
        context.expect(last_ == Status::frame_ready && frame &&
                       frame->size() == 1 &&
                       (*frame)[0].name == "result" &&
                       (*frame)[0].values == std::vector<subleq::Cell>{7, 6},
                       "two constrained function bodies materialize separate static values");
    }

    void aggregate_values(cucumber::StepContext& context) const {
        const auto frame = machine_.published_frame();
        if (!frame) {
            context.expect(false, "aggregate template frame is published");
            return;
        }
        context.expect(last_ == Status::frame_ready && frame &&
                       frame->size() == 1 &&
                       frame->front().name == "result" &&
                       frame->front().values == std::vector<subleq::Cell>{7, 7, 7},
                       "aggregate and dependent template formals publish concrete values");
    }

    void halted(cucumber::StepContext& context) const {
        context.expect(last_ == Status::halted && publications_ == 1 &&
                       !machine_.language_trap(),
                       "the image halts after a single publication");
    }

private:
    Suite& suite_;
    subleq::runtime::Machine machine_;
    Status last_ = Status::unloaded;
    std::size_t publications_ = 0;
};

using Definition = cucumber::StepDefinition<Steps,
    cucumber::Given<"the suite loads the compiler-generated function template image", &Steps::load>,
    cucumber::Given<"the suite loads the compiler-generated aggregate template image", &Steps::load_aggregate>,
    cucumber::When<"the Native runner reaches its first publication", &Steps::next>,
    cucumber::Then<"the frame contains the selected values 7 and 6", &Steps::selected>,
    cucumber::Then<"the frame contains aggregate sums 7 and 7", &Steps::aggregate_values>,
    cucumber::When<"the Native runner resumes", &Steps::next>,
    cucumber::Then<"it halts after exactly one publication", &Steps::halted>
>;
} // namespace template_function_bdd

int main() {
    try {
        template_function_bdd::Suite suite;
        const auto report = jh::test::cucumber::run_file<template_function_bdd::Definition>(
            TEMPLATE_FUNCTION_FEATURE, suite);
        if (!report) return 1;
        std::cout << jh::test::cucumber::format_report(*report);
        return report->passed() ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "function template BDD setup error: " << error.what() << '\n';
        return 1;
    }
}
