#include "../support/native_scenario.hpp"

#include <iostream>

namespace host_binding_bdd {
namespace cucumber = jh::test::cucumber;
struct Suite { subleq::ProgramImage image = native_image_bdd::read_image(SUBLEQ_HOST_BINDING_IMAGE); };

class Steps {
    Suite& suite_;
    native_image_bdd::NativeScenario runner_;
public:
    explicit Steps(Suite& suite) : suite_(suite) {}
    void load(cucumber::StepContext& context) { runner_.load(suite_.image, context); }
    void run(cucumber::StepContext& context) {
        context.expect(bool(runner_.machine.submit_inputs({{"direction", {1}}})),
                       "complete direction input is accepted");
        runner_.drive(context);
    }
    void result(cucumber::StepContext& context) const {
        const auto frame = runner_.machine.published_frame();
        context.expect(runner_.published && runner_.halted && !runner_.error && frame &&
                       frame->size() == 1 && frame->front().name == "answer" &&
                       frame->front().values.size() == 1 && frame->front().values[0] == 42,
                       "host input 1 produces answer 42 and halt");
    }
};
using Definition = cucumber::StepDefinition<Steps,
    cucumber::Given<"the suite loads the compiler-generated host binding JSON image", &Steps::load>,
    cucumber::When<"direction 1 is submitted and the Native runner executes", &Steps::run>,
    cucumber::Then<"answer 42 is published and the program halts", &Steps::result>>;
} // namespace host_binding_bdd

int main() {
    try {
        host_binding_bdd::Suite suite;
        const auto report = jh::test::cucumber::run_file<host_binding_bdd::Definition>(
            SUBLEQ_HOST_BINDING_FEATURE, suite);
        if (!report) return 1;
        std::cout << jh::test::cucumber::format_report(*report);
        return report->passed() ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "Host binding BDD setup error: " << error.what() << '\n';
        return 1;
    }
}
