#include <jh/test/cucumber/cucumber.hpp>

#include <subleq/runtime/machine.hpp>
#include "json_program.hpp"

#include <cstdint>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace grammar_bdd {
namespace cucumber = jh::test::cucumber;
using subleq::runtime::Status;

subleq::ProgramImage read_image(const char* path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("cannot open grammar example JSON image");
    return subleq::runtime::adapters::read_program(input);
}

struct Suite {
    subleq::ProgramImage math = read_image(SUBLEQ_MATH_REVIEW_IMAGE);
    subleq::ProgramImage sketch = read_image(SUBLEQ_BREAKOUT_SKETCH_IMAGE);
};

class Steps {
    Suite& suite_;
    subleq::runtime::Machine machine_;
    Status last_ = Status::unloaded;
    bool error_ = false;
    std::size_t publications_ = 0;

    void load(const subleq::ProgramImage& image, cucumber::StepContext& context) {
        last_ = Status::unloaded;
        error_ = false;
        publications_ = 0;
        context.expect(bool(machine_.load(image)), "Native runner loads the facioc JSON image");
    }

    void next(cucumber::StepContext& context) {
        for (std::size_t calls = 0; calls < 1'000'000; ++calls) {
            const auto step = machine_.run(100'000);
            if (!step) { error_ = true; context.expect(false, "runner returned execution error"); return; }
            if (step->status == Status::budget_exhausted) continue;
            last_ = step->status;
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
                       "published Frame matches the feature positions and id");
    }

public:
    explicit Steps(Suite& suite) : suite_(suite) {}
    void math(cucumber::StepContext& context) { load(suite_.math, context); }
    void run_math(cucumber::StepContext& context) { next(context); }
    void math_done(cucumber::StepContext& context) const {
        context.expect(!error_ && last_ == Status::halted && publications_ == 0 &&
                       !machine_.published_frame(),
                       "math review reaches file end without host event");
    }
    void sketch(cucumber::StepContext& context) { load(suite_.sketch, context); }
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
                       "sketch halts after exactly two published frames");
    }
};

using Definition = cucumber::StepDefinition<
    Steps,
    cucumber::Given<"the suite loads the compiler-generated math review JSON image", &Steps::math>,
    cucumber::When<"the Native runner executes math review", &Steps::run_math>,
    cucumber::Then<"it reaches file-end halt without publication or trap", &Steps::math_done>,
    cucumber::Given<"the suite loads the compiler-generated Breakout sketch JSON image", &Steps::sketch>,
    cucumber::When<"the Native runner executes until the first present", &Steps::first>,
    cucumber::Then<"the frame has position 81920, 92160 and frame id 0", &Steps::first_frame>,
    cucumber::When<"the Native runner executes until the second present", &Steps::second>,
    cucumber::Then<"the frame has position 82112, 91904 and frame id 1", &Steps::second_frame>,
    cucumber::When<"the Native runner resumes through wait_input", &Steps::through_wait>,
    cucumber::Then<"it halts without another publication", &Steps::halted>
>;
} // namespace grammar_bdd

int main() {
    try {
        grammar_bdd::Suite suite;
        const auto report = jh::test::cucumber::run_file<grammar_bdd::Definition>(
            SUBLEQ_GRAMMAR_FEATURE, suite);
        if (!report) return 1;
        std::cout << jh::test::cucumber::format_report(*report);
        return report->passed() ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "Grammar BDD setup error: " << error.what() << '\n';
        return 1;
    }
}
