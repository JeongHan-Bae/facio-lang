#include "../support/native_scenario.hpp"

#include <iostream>

namespace trap_diagnostic_bdd {
namespace cucumber = jh::test::cucumber;
struct Suite { subleq::ProgramImage image = native_image_bdd::read_image(SUBLEQ_TRAP_DIAGNOSTIC_IMAGE); };

class Steps {
    Suite& suite_;
    native_image_bdd::NativeScenario runner_;
public:
    explicit Steps(Suite& suite) : suite_(suite) {}
    void load(cucumber::StepContext& context) { runner_.load(suite_.image, context); }
    void run(cucumber::StepContext& context) { runner_.drive(context); }
    void result(cucumber::StepContext& context) const {
        const auto trap = runner_.machine.language_trap();
        context.expect(!runner_.published && !runner_.halted &&
                       runner_.error == subleq::runtime::MachineError::program_trap &&
                       !runner_.machine.published_frame() && trap &&
                       trap->reason == subleq::LanguageTrapReason::division_by_zero &&
                       trap->source.begin == 28 && trap->source.end == 33,
                       "division-by-zero trap retains the feature source span");
    }
};
using Definition = cucumber::StepDefinition<Steps,
    cucumber::Given<"the suite loads the compiler-generated trap diagnostic JSON image", &Steps::load>,
    cucumber::When<"the Native runner executes the trap image", &Steps::run>,
    cucumber::Then<"division by zero traps at source span 28 through 33 without publication", &Steps::result>>;
} // namespace trap_diagnostic_bdd

int main() {
    try {
        trap_diagnostic_bdd::Suite suite;
        const auto report = jh::test::cucumber::run_file<trap_diagnostic_bdd::Definition>(
            SUBLEQ_TRAP_DIAGNOSTIC_FEATURE, suite);
        if (!report) return 1;
        std::cout << jh::test::cucumber::format_report(*report);
        return report->passed() ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "Trap diagnostic BDD setup error: " << error.what() << '\n';
        return 1;
    }
}
