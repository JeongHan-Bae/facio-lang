#include "../support/native_scenario.hpp"

#include <iostream>

namespace hello_world_bdd {
namespace cucumber = jh::test::cucumber;
struct Suite { subleq::ProgramImage image = native_image_bdd::read_image(SUBLEQ_HELLO_WORLD_IMAGE); };

class Steps {
    Suite& suite_;
    native_image_bdd::NativeScenario runner_;
public:
    explicit Steps(Suite& suite) : suite_(suite) {}
    void load(cucumber::StepContext& context) { runner_.load(suite_.image, context); }
    void run(cucumber::StepContext& context) { runner_.drive(context); }
    void result(cucumber::StepContext& context) const {
        const auto frame = runner_.machine.published_frame();
        context.expect(runner_.published && runner_.halted && !runner_.error &&
                       frame && frame->size() == 1 && frame->front().name == "reply" &&
                       frame->front().values.size() == 1 && frame->front().values[0] == 42,
                       "Hello World publishes reply 42 and halts");
    }
};
using Definition = cucumber::StepDefinition<Steps,
    cucumber::Given<"the suite loads the compiler-generated Hello World JSON image", &Steps::load>,
    cucumber::When<"the Native runner executes the Hello World image", &Steps::run>,
    cucumber::Then<"reply 42 is published and the program halts", &Steps::result>>;
} // namespace hello_world_bdd

int main() {
    try {
        hello_world_bdd::Suite suite;
        const auto report = jh::test::cucumber::run_file<hello_world_bdd::Definition>(
            SUBLEQ_HELLO_WORLD_FEATURE, suite);
        if (!report) return 1;
        std::cout << jh::test::cucumber::format_report(*report);
        return report->passed() ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "Hello World BDD setup error: " << error.what() << '\n';
        return 1;
    }
}
