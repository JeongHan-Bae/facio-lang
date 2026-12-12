#include <jh/test/cucumber/cucumber.hpp>

#include <subleq/runtime/machine.hpp>
#include "json_program.hpp"

#include <cstdint>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace input_versions_bdd {
namespace cucumber = jh::test::cucumber;
using subleq::runtime::Status;

struct Suite {
    subleq::ProgramImage image;
    subleq::runtime::Machine machine;
    Status observed = Status::unloaded;
    std::size_t publications = 0;

    Suite() {
        std::ifstream input(SUBLEQ_INPUT_VERSIONS_IMAGE);
        if (!input) throw std::runtime_error("cannot open input-versions JSON image");
        image = subleq::runtime::adapters::read_program(input);
        if (!machine.load(image)) throw std::runtime_error("cannot load input-versions JSON image");
    }
};

class Steps {
    Suite& suite_;

    void submit(subleq::Cell direction, cucumber::StepContext& context) {
        context.expect(bool(suite_.machine.submit_inputs({{"direction", {direction}}})),
                       "host submits a complete direction input version");
    }

    void run_to(Status expected, cucumber::StepContext& context) {
        for (std::size_t call = 0; call < 1'000'000; ++call) {
            const auto step = suite_.machine.run(100'000);
            if (!step) {
                context.expect(false, "runner returned an execution error");
                return;
            }
            if (step->status == Status::budget_exhausted) continue;
            suite_.observed = step->status;
            if (step->status == Status::frame_ready) ++suite_.publications;
            context.expect(step->status == expected, "runner reached the specified language event");
            return;
        }
        context.expect(false, "runner did not reach a language event");
    }

    void answer(subleq::Cell expected, std::uint64_t version,
                cucumber::StepContext& context) const {
        const auto frame = suite_.machine.published_frame();
        context.expect(suite_.observed == Status::frame_ready && frame &&
                       frame->size() == 1 && frame->front().name == "answer" &&
                       frame->front().values.size() == 1 &&
                       frame->front().values[0] == expected &&
                       suite_.machine.latched_input_version() == version,
                       "published answer and latched version match the feature");
    }

public:
    explicit Steps(Suite& suite) : suite_(suite) {}

    void compiled(cucumber::StepContext& context) const {
        context.expect(!suite_.image.image.empty(), "facioc generated a nonempty JSON image");
    }
    void first_input(cucumber::StepContext& context) { submit(1, context); }
    void first_present(cucumber::StepContext& context) { run_to(Status::frame_ready, context); }
    void first_answer(cucumber::StepContext& context) const { answer(1, 1, context); }
    void second_input_yield(cucumber::StepContext& context) {
        submit(2, context); run_to(Status::yielded, context);
    }
    void second_version(cucumber::StepContext& context) const {
        context.expect(suite_.observed == Status::yielded &&
                       suite_.machine.latched_input_version() == 2,
                       "yield latches the second input version");
    }
    void second_present(cucumber::StepContext& context) { run_to(Status::frame_ready, context); }
    void second_answer(cucumber::StepContext& context) const { answer(2, 2, context); }
    void third_input_wait(cucumber::StepContext& context) {
        submit(3, context); run_to(Status::waiting_input, context);
    }
    void third_version(cucumber::StepContext& context) const {
        context.expect(suite_.observed == Status::waiting_input &&
                       suite_.machine.latched_input_version() == 3,
                       "wait_input latches the third input version");
    }
    void fourth_input_present(cucumber::StepContext& context) {
        submit(4, context); run_to(Status::frame_ready, context);
    }
    void fourth_answer(cucumber::StepContext& context) const { answer(4, 4, context); }
    void resume(cucumber::StepContext& context) { run_to(Status::halted, context); }
    void halted(cucumber::StepContext& context) const {
        context.expect(suite_.observed == Status::halted && suite_.publications == 3,
                       "runner halted after exactly three publications");
    }
};

using Definition = cucumber::StepDefinition<
    Steps,
    cucumber::Given<"the suite loads the compiler-generated input-versions JSON image", &Steps::compiled>,
    cucumber::Given<"the host submits direction 1 before execution", &Steps::first_input>,
    cucumber::When<"the runner reaches the first present", &Steps::first_present>,
    cucumber::Then<"answer is 1 and latched input version is 1", &Steps::first_answer>,
    cucumber::When<"the host submits direction 2 and the runner reaches yield", &Steps::second_input_yield>,
    cucumber::Then<"latched input version is 2", &Steps::second_version>,
    cucumber::When<"the runner reaches the second present", &Steps::second_present>,
    cucumber::Then<"answer is 2 and latched input version is 2", &Steps::second_answer>,
    cucumber::When<"the host submits direction 3 and the runner reaches wait_input", &Steps::third_input_wait>,
    cucumber::Then<"latched input version is 3", &Steps::third_version>,
    cucumber::When<"the host submits direction 4 and the runner reaches the third present", &Steps::fourth_input_present>,
    cucumber::Then<"answer is 4 and latched input version is 4", &Steps::fourth_answer>,
    cucumber::When<"the runner resumes after that present", &Steps::resume>,
    cucumber::Then<"it halts without another publication", &Steps::halted>
>;
} // namespace input_versions_bdd

int main() {
    try {
        input_versions_bdd::Suite suite;
        const auto report = jh::test::cucumber::run_file<input_versions_bdd::Definition>(
            SUBLEQ_INPUT_VERSIONS_FEATURE, suite);
        if (!report) return 1;
        std::cout << jh::test::cucumber::format_report(*report);
        return report->passed() ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "Input-versions BDD setup error: " << error.what() << '\n';
        return 1;
    }
}
