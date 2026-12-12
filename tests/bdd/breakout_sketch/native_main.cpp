#include <jh/test/cucumber/cucumber.hpp>

#include <subleq/runtime/machine.hpp>
#include "json_program.hpp"

#include <fstream>
#include <iostream>
#include <stdexcept>

namespace breakout_sketch_bdd {
namespace cucumber = jh::test::cucumber;
using subleq::runtime::Status;

struct Suite {
    subleq::ProgramImage image;
    Suite() {
        std::ifstream input(SUBLEQ_BREAKOUT_SKETCH_IMAGE);
        if (!input) throw std::runtime_error("cannot open Breakout sketch image");
        image = subleq::runtime::adapters::read_program(input);
    }
};

class Steps {
    Suite& suite_;
    subleq::runtime::Machine machine_;
    Status last_ = Status::unloaded;
    bool error_ = false;
    std::size_t publications_ = 0;

    void next(cucumber::StepContext& context) {
        for (std::size_t turn = 0; turn < 1'000'000; ++turn) {
            const auto event = machine_.run(100'000);
            if (!event) { error_ = true; context.expect(false, "runner execution failed"); return; }
            if (event->status == Status::budget_exhausted) continue;
            last_ = event->status;
            if (last_ == Status::frame_ready) ++publications_;
            return;
        }
        context.expect(false, "runner exceeded the bounded call count");
    }
    void position(subleq::Cell x, subleq::Cell y, subleq::Cell id,
                  cucumber::StepContext& context) const {
        const auto frame = machine_.published_frame();
        context.expect(last_ == Status::frame_ready && frame && frame->size() == 1 &&
                       frame->front().name == "frame" && frame->front().values.size() == 60 &&
                       frame->front().values[2] == x && frame->front().values[3] == y &&
                       frame->front().values[8] == id,
                       "published frame matches the expected position and id");
    }

public:
    explicit Steps(Suite& suite) : suite_(suite) {}
    void load(cucumber::StepContext& context) {
        context.expect(bool(machine_.load(suite_.image)), "Native runner loads the image");
    }
    void first(cucumber::StepContext& context) { next(context); }
    void first_frame(cucumber::StepContext& context) const { position(81920, 92160, 0, context); }
    void second(cucumber::StepContext& context) { next(context); }
    void second_frame(cucumber::StepContext& context) const { position(82112, 91904, 1, context); }
    void through_wait(cucumber::StepContext& context) {
        next(context);
        context.expect(last_ == Status::waiting_input, "sketch reaches wait_input");
        context.expect(bool(machine_.submit_inputs({{"direction", {0}}})),
                       "host submits a complete direction version");
        next(context);
    }
    void halted(cucumber::StepContext& context) const {
        context.expect(!error_ && last_ == Status::halted && publications_ == 2,
                       "sketch halts after two published frames");
    }
};

using Definition = cucumber::StepDefinition<Steps,
    cucumber::Given<"the suite loads the compiler-generated Breakout sketch JSON image", &Steps::load>,
    cucumber::When<"the Native runner executes until the first present", &Steps::first>,
    cucumber::Then<"the frame has position 81920, 92160 and frame id 0", &Steps::first_frame>,
    cucumber::When<"the Native runner executes until the second present", &Steps::second>,
    cucumber::Then<"the frame has position 82112, 91904 and frame id 1", &Steps::second_frame>,
    cucumber::When<"the Native runner resumes through wait_input", &Steps::through_wait>,
    cucumber::Then<"it halts without another publication", &Steps::halted>>;
} // namespace breakout_sketch_bdd

int main() {
    try {
        breakout_sketch_bdd::Suite suite;
        const auto report = jh::test::cucumber::run_file<breakout_sketch_bdd::Definition>(
            SUBLEQ_BREAKOUT_SKETCH_FEATURE, suite);
        if (!report) return 1;
        std::cout << jh::test::cucumber::format_report(*report);
        return report->passed() ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "Breakout sketch BDD setup error: " << error.what() << '\n';
        return 1;
    }
}
