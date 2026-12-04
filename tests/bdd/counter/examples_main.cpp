#include <jh/test/cucumber/cucumber.hpp>

#include <subleq/runtime/machine.hpp>
#include "json_program.hpp"

#include <fstream>
#include <iostream>
#include <optional>
#include <stdexcept>

namespace counter_examples_bdd {
namespace cucumber = jh::test::cucumber;
using subleq::runtime::Status;

subleq::ProgramImage read_image(const char* path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("cannot open compiler-generated counter image");
    return subleq::runtime::adapters::read_program(input);
}

struct Suite {
    subleq::ProgramImage minimal = read_image(SUBLEQ_COUNTER_MINIMAL_IMAGE);
    subleq::ProgramImage host = read_image(SUBLEQ_COUNTER_HOST_IMAGE);
    subleq::ProgramImage trap = read_image(SUBLEQ_COUNTER_TRAP_IMAGE);
};

class Steps {
    Suite& suite_;
    subleq::runtime::Machine machine_;
    bool published_ = false;
    bool halted_ = false;
    std::optional<subleq::runtime::MachineError> error_;

    void load(const subleq::ProgramImage& image, cucumber::StepContext& context) {
        published_ = false;
        halted_ = false;
        error_.reset();
        context.expect(bool(machine_.load(image)), "Native runner loads the facioc JSON image");
    }

    void drive(cucumber::StepContext& context) {
        for (std::size_t call = 0; call < 1'000'000; ++call) {
            const auto result = machine_.run(100'000);
            if (!result) { error_ = result.error(); return; }
            if (result->status == Status::budget_exhausted) continue;
            if (result->status == Status::frame_ready) {
                published_ = true;
                continue;
            }
            halted_ = result->status == Status::halted;
            return;
        }
        context.expect(false, "runner exceeded the bounded call count");
    }

public:
    explicit Steps(Suite& suite) : suite_(suite) {}

    void minimal(cucumber::StepContext& context) { load(suite_.minimal, context); }
    void run_minimal(cucumber::StepContext& context) { drive(context); }
    void minimal_result(cucumber::StepContext& context) const {
        const auto frame = machine_.published_frame();
        context.expect(published_ && halted_ && !error_ && frame && frame->empty(),
                       "minimal image publishes an empty frame and halts");
    }

    void host(cucumber::StepContext& context) { load(suite_.host, context); }
    void run_host(cucumber::StepContext& context) {
        context.expect(bool(machine_.submit_inputs({{"direction", {1}}})),
                       "complete direction input is accepted");
        drive(context);
    }
    void host_result(cucumber::StepContext& context) const {
        const auto frame = machine_.published_frame();
        context.expect(published_ && halted_ && !error_ && frame &&
                       frame->size() == 1 && frame->front().name == "answer" &&
                       frame->front().values.size() == 1 && frame->front().values[0] == 42,
                       "host input 1 produces answer 42 and halt");
    }

    void trap(cucumber::StepContext& context) { load(suite_.trap, context); }
    void run_trap(cucumber::StepContext& context) { drive(context); }
    void trap_result(cucumber::StepContext& context) const {
        const auto trap = machine_.language_trap();
        context.expect(!published_ && !halted_ &&
                       error_ == subleq::runtime::MachineError::program_trap &&
                       !machine_.published_frame() && trap &&
                       trap->reason == subleq::LanguageTrapReason::division_by_zero &&
                       trap->source.begin == 28 && trap->source.end == 33,
                       "division-by-zero trap retains the feature source span");
    }
};

using Definition = cucumber::StepDefinition<
    Steps,
    cucumber::Given<"the suite loads the compiler-generated minimal JSON image", &Steps::minimal>,
    cucumber::When<"the Native runner executes the minimal image", &Steps::run_minimal>,
    cucumber::Then<"it publishes an empty frame and subsequently halts", &Steps::minimal_result>,
    cucumber::Given<"the suite loads the compiler-generated host binding JSON image", &Steps::host>,
    cucumber::When<"direction 1 is submitted and the Native runner executes", &Steps::run_host>,
    cucumber::Then<"answer 42 is published and the program halts", &Steps::host_result>,
    cucumber::Given<"the suite loads the compiler-generated trap diagnostic JSON image", &Steps::trap>,
    cucumber::When<"the Native runner executes the trap image", &Steps::run_trap>,
    cucumber::Then<"division by zero traps at source span 28 through 33 without publication", &Steps::trap_result>
>;
} // namespace counter_examples_bdd

int main() {
    try {
        counter_examples_bdd::Suite suite;
        const auto report = jh::test::cucumber::run_file<counter_examples_bdd::Definition>(
            SUBLEQ_COUNTER_FEATURE, suite);
        if (!report) return 1;
        std::cout << jh::test::cucumber::format_report(*report);
        return report->passed() ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "Counter examples BDD setup error: " << error.what() << '\n';
        return 1;
    }
}
