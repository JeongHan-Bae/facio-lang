#include <jh/test/cucumber/cucumber.hpp>

#include <subleq/runtime/machine.hpp>
#include "json_program.hpp"

#include <fstream>
#include <iostream>
#include <stdexcept>

namespace aggregate_motion_bdd {
namespace cucumber = jh::test::cucumber;

struct Suite {
    subleq::ProgramImage image;
    Suite() {
        std::ifstream input(FACIO_AGGREGATE_MOTION_IMAGE);
        if (!input) throw std::runtime_error("cannot open aggregate motion image");
        image = subleq::runtime::adapters::read_program(input);
    }
};

class Steps {
    Suite& suite_;
    subleq::runtime::Machine machine_;
    subleq::runtime::Status last_ = subleq::runtime::Status::unloaded;
    bool error_ = false;
    bool published_ = false;

public:
    explicit Steps(Suite& suite) : suite_(suite) {}
    void load(cucumber::StepContext& context) {
        context.expect(bool(machine_.load(suite_.image)), "Native runner loads the image");
    }
    void run(cucumber::StepContext& context) {
        for (std::size_t turn = 0; turn < 1'000'000; ++turn) {
            const auto event = machine_.run(100'000);
            if (!event) { error_ = true; return; }
            last_ = event->status;
            if (last_ == subleq::runtime::Status::budget_exhausted) continue;
            if (last_ == subleq::runtime::Status::frame_ready) published_ = true;
            return;
        }
        context.expect(false, "runner exceeded the bounded call count");
    }
    void halted(cucumber::StepContext& context) const {
        context.expect(!error_ && !published_ &&
                       last_ == subleq::runtime::Status::halted &&
                       !machine_.published_frame(),
                       "aggregate motion reaches file end without host event");
    }
};

using Definition = cucumber::StepDefinition<Steps,
    cucumber::Given<"the suite loads the compiler-generated aggregate motion JSON image", &Steps::load>,
    cucumber::When<"the Native runner executes aggregate motion", &Steps::run>,
    cucumber::Then<"it reaches file-end halt without publication or trap", &Steps::halted>>;
} // namespace aggregate_motion_bdd

int main() {
    try {
        aggregate_motion_bdd::Suite suite;
        const auto report = jh::test::cucumber::run_file<aggregate_motion_bdd::Definition>(
            FACIO_AGGREGATE_MOTION_FEATURE, suite);
        if (!report) return 1;
        std::cout << jh::test::cucumber::format_report(*report);
        return report->passed() ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "Aggregate motion BDD setup error: " << error.what() << '\n';
        return 1;
    }
}
