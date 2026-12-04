#include <jh/test/cucumber/cucumber.hpp>

#include <subleq/runtime/machine.hpp>
#include "json_program.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fib_bdd {
namespace cucumber = jh::test::cucumber;
using subleq::Cell;
using subleq::runtime::Machine;
using subleq::runtime::MachineError;
using subleq::runtime::Status;
using Words = std::array<Cell, 4>;

std::string read_text(const char* path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error(std::string("cannot open ") + path);
    return std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

subleq::ProgramImage read_image(const char* path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error(std::string("cannot open ") + path);
    return subleq::runtime::adapters::read_program(input);
}

std::optional<Cell> checked_cell(std::int64_t value) {
    if (value < std::numeric_limits<Cell>::min() || value > std::numeric_limits<Cell>::max())
        return std::nullopt;
    return static_cast<Cell>(value);
}

std::optional<Cell> table_cell(const cucumber::DataTableRow& row, std::string_view key) {
    const auto text = row.at(key);
    if (!text) return std::nullopt;
    const auto parsed = cucumber::asInt(*text);
    return parsed ? checked_cell(*parsed) : std::nullopt;
}

std::optional<Words> output_words(const Machine& machine) {
    const auto frame = machine.published_frame();
    if (!frame || frame->size() != 4) return std::nullopt;
    Words words{};
    for (std::size_t i = 0; i < words.size(); ++i) {
        const auto name = "out" + std::to_string(i);
        const auto found = std::ranges::find_if(*frame,
            [&](const subleq::runtime::ExportValue& item) { return item.name == name; });
        if (found == frame->end() || found->values.size() != 1) return std::nullopt;
        words[i] = found->values[0];
    }
    return words;
}

std::string format_words(const std::optional<Words>& words) {
    if (!words) return "<no frame>";
    return "[" + std::to_string((*words)[0]) + "," + std::to_string((*words)[1]) +
           "," + std::to_string((*words)[2]) + "," + std::to_string((*words)[3]) + "]";
}

enum class BudgetPolicy { large, single_step, fixed_7, seeded_random };

struct Event {
    Status status = Status::unloaded;
    std::optional<MachineError> error;
};

struct Trace {
    std::vector<Event> events;
    std::optional<Words> words;
    std::optional<subleq::runtime::LanguageTrap> trap;
    std::uint64_t budget_returns = 0;
    bool partial_frame = false;
    bool completed = false;
};

std::uint32_t budget(BudgetPolicy policy, std::uint32_t& seed) {
    switch (policy) {
    case BudgetPolicy::large: return 100'000;
    case BudgetPolicy::single_step: return 1;
    case BudgetPolicy::fixed_7: return 7;
    case BudgetPolicy::seeded_random:
        seed = seed * 1664525u + 1013904223u;
        return 1 + seed % 31;
    }
    return 1;
}

Trace drive(Machine& machine, BudgetPolicy policy, bool stop_at_first_event = false) {
    Trace trace;
    std::uint32_t seed = 0xF1B128u;
    for (std::uint64_t calls = 0; calls < 40'000'000; ++calls) {
        const auto result = machine.run(budget(policy, seed));
        if (!result) {
            trace.events.push_back({machine.status(), result.error()});
            trace.trap = machine.language_trap();
            trace.completed = true;
            return trace;
        }
        if (result->status == Status::budget_exhausted) {
            ++trace.budget_returns;
            if (!trace.words && machine.published_frame()) trace.partial_frame = true;
            continue;
        }
        trace.events.push_back({result->status, std::nullopt});
        if (result->status == Status::frame_ready) trace.words = output_words(machine);
        if (result->status == Status::halted) trace.completed = true;
        if (stop_at_first_event || trace.completed) return trace;
    }
    return trace;
}

struct Suite {
    subleq::ProgramImage fib_image = read_image(FIB_BDD_FIB_IMAGE);
    subleq::ProgramImage add_image = read_image(FIB_BDD_ADD_IMAGE);
    std::string fib_hash = read_text(FIB_BDD_FIB_HASH);
    std::string add_hash = read_text(FIB_BDD_ADD_HASH);
    Machine fib_machine;
    Machine add_machine;
    std::vector<Cell> initial_fib_memory;
    std::size_t validated_examples = 0;
    std::map<Cell, Words> verified_words;

    Suite() {
        if (fib_hash.size() != 65 || add_hash.size() != 65 ||
            !fib_machine.load(fib_image) || !add_machine.load(add_image))
            throw std::runtime_error("BDD compiled artifact is invalid");
        initial_fib_memory = fib_machine.memory().copy();
    }

    bool reset_fib(Cell input) {
        return fib_machine.reset().has_value() &&
               fib_machine.submit_inputs({{"n", {input}}}).has_value();
    }

    bool reset_add(const Words& left, const Words& right) {
        if (!add_machine.reset()) return false;
        subleq::runtime::FrameSnapshot inputs;
        for (std::size_t i = 0; i < 4; ++i)
            inputs.push_back({"a" + std::to_string(i), {left[i]}});
        for (std::size_t i = 0; i < 4; ++i)
            inputs.push_back({"b" + std::to_string(i), {right[i]}});
        return add_machine.submit_inputs(inputs).has_value();
    }
};

class Steps {
    Suite& suite_;
    std::optional<Cell> input_;
    Trace observed_;
    std::array<Trace, 4> policy_traces_;
    std::array<std::optional<Words>, 3> reset_outputs_;
    std::size_t add_checked_ = 0;
    bool add_outputs_match_ = true;
    bool add_commutative_ = true;
    std::uint64_t pending_version_before_ = 0;
    bool reset_code_and_data_ = true;

    bool set_input(std::int64_t raw, cucumber::StepContext& context) {
        input_ = checked_cell(raw);
        context.expect(input_.has_value(), "n must fit signed Int32");
        return input_ && suite_.reset_fib(*input_);
    }

    static std::optional<Words> expected_words(
        std::int64_t a, std::int64_t b, std::int64_t c, std::int64_t d) {
        const auto x = checked_cell(a), y = checked_cell(b);
        const auto z = checked_cell(c), w = checked_cell(d);
        if (!x || !y || !z || !w) return std::nullopt;
        return Words{*x, *y, *z, *w};
    }

public:
    explicit Steps(Suite& suite) : suite_(suite) {}

    void compiled_once(cucumber::StepContext& context) const {
        context.expect(suite_.fib_hash.size() == 65 && suite_.fib_image.memory_cells > 0,
                       "suite-level compiler artifact and SHA-256 must exist");
    }

    void same_artifact(cucumber::StepContext& context) const {
        context.expect(suite_.fib_machine.memory().size() ==
                       suite_.fib_image.memory_cells,
                       "all scenarios share the same compiled Program Image");
    }

    void reset_initial(cucumber::StepContext& context) {
        context.expect(suite_.fib_machine.reset().has_value(), "VM reset must succeed");
        context.expect(suite_.fib_machine.memory() == suite_.initial_fib_memory,
                       "reset restores complete code and data image");
    }

    void complete_input(std::int64_t n, cucumber::StepContext& context) {
        input_ = checked_cell(n);
        context.expect(input_ && suite_.fib_machine.submit_inputs({{"n", {*input_}}}).has_value(),
                       "complete n input version must be accepted");
    }

    void run_large(cucumber::StepContext& context) {
        observed_ = drive(suite_.fib_machine, BudgetPolicy::large, true);
        context.expect(!observed_.events.empty(), "VM must reach a language event");
    }

    void published(std::int64_t w0, std::int64_t w1, std::int64_t w2,
                   std::int64_t w3, cucumber::StepContext& context) {
        const auto expected = expected_words(w0, w1, w2, w3);
        context.expect(expected && observed_.words && *observed_.words == *expected &&
                       observed_.events.size() == 1 &&
                       observed_.events[0].status == Status::frame_ready,
                       "one present must publish the four feature-specified signed words");
        if (expected && observed_.words && *observed_.words == *expected && input_) {
            ++suite_.validated_examples;
            suite_.verified_words[*input_] = *expected;
        }
    }

    void signed_outputs(cucumber::StepContext& context) const {
        context.expect(observed_.words.has_value(), "all four outputs must be signed Int32 Cells");
    }

    void resume_halt(cucumber::StepContext& context) {
        const auto resumed = drive(suite_.fib_machine, BudgetPolicy::large);
        context.expect(resumed.completed && resumed.events.size() == 1 &&
                       resumed.events[0].status == Status::halted,
                       "resuming must halt without another present");
    }

    void terminal_sticky(cucumber::StepContext& context) const {
        const auto previous = suite_.fib_machine.published_frame();
        const auto run = suite_.fib_machine.run(100);
        context.expect(!run && run.error() == MachineError::not_resumable &&
                       suite_.fib_machine.status() == Status::halted &&
                       suite_.fib_machine.published_frame() == previous,
                       "halt stays terminal without a second publication");
    }

    void all_examples(cucumber::StepContext& context) const {
        context.expect(suite_.validated_examples == 192 && suite_.verified_words.size() == 192,
                       "all 192 feature examples must use the one suite artifact");
    }

    void input_for_slices(std::int64_t n, cucumber::StepContext& context) {
        input_ = checked_cell(n);
        context.expect(input_.has_value(), "sliced n must fit Int32");
    }

    void run_native_slices(cucumber::StepContext& context) {
        context.expect(input_.has_value(), "budget scenario needs n");
        if (!input_ || !suite_.reset_fib(*input_)) return;
        policy_traces_[0] = drive(suite_.fib_machine, BudgetPolicy::large);
    }

    void other_slices(cucumber::StepContext& context) {
        if (!input_) return;
        const BudgetPolicy policies[]{BudgetPolicy::single_step, BudgetPolicy::fixed_7,
                                      BudgetPolicy::seeded_random};
        for (std::size_t i = 0; i < 3; ++i) {
            if (!suite_.reset_fib(*input_)) {
                context.expect(false, "budget scenario reset/input failed");
                return;
            }
            policy_traces_[i + 1] = drive(suite_.fib_machine, policies[i]);
        }
    }

    void same_events(cucumber::StepContext& context) const {
        const auto expected = input_ ? suite_.verified_words.find(*input_) : suite_.verified_words.end();
        context.expect(input_ && expected != suite_.verified_words.end() &&
                       policy_traces_[0].words == expected->second &&
                       policy_traces_[0].events.size() == 2 &&
                       policy_traces_[0].events[0].status == Status::frame_ready &&
                       policy_traces_[0].events[1].status == Status::halted,
                       "large-budget trace must match the feature example");
        for (std::size_t i = 1; i < policy_traces_.size(); ++i)
            context.expect(policy_traces_[i].words == policy_traces_[0].words &&
                           policy_traces_[i].events.size() == 2 &&
                           policy_traces_[i].events[0].status == Status::frame_ready &&
                           policy_traces_[i].events[1].status == Status::halted,
                           "sliced trace must preserve present and halt");
    }

    void no_partial_publishes(cucumber::StepContext& context) const {
        for (std::size_t i = 1; i < policy_traces_.size(); ++i)
            context.expect(policy_traces_[i].budget_returns > 0 &&
                           !policy_traces_[i].partial_frame,
                           "budget returns cannot publish intermediate Fibonacci values");
    }

    void negative_input(std::int64_t n, cucumber::StepContext& context) {
        context.expect(set_input(n, context) && *input_ < 0,
                       "negative n must be submitted after a reset");
    }

    void run_to_trap(cucumber::StepContext& context) {
        observed_ = drive(suite_.fib_machine, BudgetPolicy::large);
        context.expect(observed_.completed, "negative run must terminate");
    }

    void explicit_trap(cucumber::StepContext& context) const {
        context.expect(observed_.events.size() == 1 &&
                       observed_.events[0].error == MachineError::program_trap &&
                       observed_.trap &&
                       observed_.trap->reason == subleq::LanguageTrapReason::explicit_trap,
                       "negative n must terminate with explicit language trap");
    }

    void no_present(cucumber::StepContext& context) const {
        context.expect(!observed_.words && !suite_.fib_machine.published_frame(),
                       "negative n must not publish a frame");
    }

    void sticky_trap(cucumber::StepContext& context) const {
        const auto again = suite_.fib_machine.run(100);
        context.expect(!again && again.error() == MachineError::not_resumable &&
                       suite_.fib_machine.language_trap() == observed_.trap,
                       "repeated run preserves the trap reason and site");
    }

    void reset_sequence(cucumber::StepContext& context) {
        const Cell inputs[]{187, 0, 187};
        for (std::size_t i = 0; i < 3; ++i) {
            context.expect(suite_.reset_fib(inputs[i]), "reset sequence input accepted");
            reset_code_and_data_ &= suite_.fib_machine.memory() == suite_.initial_fib_memory;
            const auto trace = drive(suite_.fib_machine, BudgetPolicy::large);
            context.expect(trace.completed && trace.events.size() == 2,
                           "each reset sequence run publishes then halts");
            reset_outputs_[i] = trace.words;
        }
    }

    void repeated_187(cucumber::StepContext& context) const {
        context.expect(reset_outputs_[0] && reset_outputs_[2] &&
                       reset_outputs_[0] == reset_outputs_[2] &&
                       suite_.verified_words.contains(187) &&
                       reset_outputs_[0] == suite_.verified_words.at(187),
                       "both n=187 runs match the fixed feature result");
    }

    void zero_run(cucumber::StepContext& context) const {
        context.expect(reset_outputs_[1] == Words{0, 0, 0, 0},
                       "n=0 publishes four zero words");
    }

    void reset_restores_all(cucumber::StepContext& context) const {
        context.expect(reset_code_and_data_, "reset must restore code and all data cells");
    }

    void begin_long_run(cucumber::StepContext& context) {
        context.expect(set_input(187, context), "long run input accepted");
    }

    void budget_before_present(cucumber::StepContext& context) {
        const auto result = suite_.fib_machine.run(1);
        pending_version_before_ = suite_.fib_machine.latched_input_version();
        context.expect(result && result->status == Status::budget_exhausted &&
                       !suite_.fib_machine.published_frame(),
                       "one instruction cannot publish the long result");
    }

    void submit_new_pending(cucumber::StepContext& context) {
        context.expect(suite_.fib_machine.submit_inputs({{"n", {2}}}).has_value(),
                       "new complete pending input accepted");
    }

    void long_run_unchanged(cucumber::StepContext& context) {
        observed_ = drive(suite_.fib_machine, BudgetPolicy::large, true);
        context.expect(observed_.events.size() == 1 &&
                       observed_.events[0].status == Status::frame_ready &&
                       suite_.verified_words.contains(187) &&
                       observed_.words == suite_.verified_words.at(187),
                       "pending n=2 cannot alter in-progress F187");
    }

    void no_budget_latch(cucumber::StepContext& context) const {
        context.expect(pending_version_before_ == 1 &&
                       suite_.fib_machine.latched_input_version() == 1,
                       "budget return and calculation do not latch pending n=2");
    }

    void pending_48(cucumber::StepContext& context) {
        context.expect(set_input(48, context), "pending n=48 accepted");
    }

    void zero_fuel_calls(cucumber::StepContext& context) {
        const auto entry_pc = suite_.fib_machine.pc();
        const auto entry = suite_.fib_machine.run(0);
        context.expect(entry && entry->instructions == 0 &&
                       suite_.fib_machine.pc() == entry_pc &&
                       suite_.fib_machine.latched_input_version() == 0,
                       "entry run(0) must not execute or latch");
        observed_ = drive(suite_.fib_machine, BudgetPolicy::large, true);
        const auto present_pc = suite_.fib_machine.pc();
        const auto present = suite_.fib_machine.run(0);
        context.expect(present && present->instructions == 0 &&
                       suite_.fib_machine.pc() == present_pc &&
                       suite_.fib_machine.latched_input_version() == 1,
                       "post-present run(0) must not advance or latch");
    }

    void zero_fuel_no_advance(cucumber::StepContext& context) const {
        context.expect(observed_.events.size() == 1 &&
                       observed_.events[0].status == Status::frame_ready,
                       "zero fuel adds no language event");
    }

    void one_result_after_zero(cucumber::StepContext& context) {
        context.expect(suite_.verified_words.contains(48) &&
                       observed_.words == suite_.verified_words.at(48),
                       "positive budget eventually publishes F48 once");
        const auto terminal = drive(suite_.fib_machine, BudgetPolicy::large);
        context.expect(terminal.events.size() == 1 &&
                       terminal.events[0].status == Status::halted,
                       "after one frame the machine halts");
    }

    void companion_once(cucumber::StepContext& context) const {
        context.expect(suite_.add_hash.size() == 65 && suite_.add_image.memory_cells > 0,
                       "companion addition artifact compiled once");
    }

    void shared_procedures(cucumber::StepContext& context) const {
        const auto fib_source = read_text(FIB_BDD_FIB_SOURCE);
        const auto add_source = read_text(FIB_BDD_ADD_SOURCE);
        const auto extract = [](const std::string& source) -> std::string {
            const auto begin = source.find("// BEGIN SHARED ADDITION");
            const auto end = source.find("// END SHARED ADDITION");
            return begin == std::string::npos || end == std::string::npos || end < begin
                ? std::string{} : source.substr(begin, end - begin);
        };
        context.expect(!extract(fib_source).empty() &&
                       extract(fib_source) == extract(add_source),
                       "both sources must contain byte-identical addition procedures");
    }

    void addition_cases(const cucumber::DataTable& table, cucumber::StepContext& context) {
        add_checked_ = 0;
        for (const auto& row : table.rows()) {
            Words left{}, right{}, expected{};
            bool valid = true;
            for (std::size_t i = 0; i < 4; ++i) {
                const auto suffix = std::to_string(i);
                const auto a = table_cell(row, "a" + suffix);
                const auto b = table_cell(row, "b" + suffix);
                const auto w = table_cell(row, "w" + suffix);
                valid &= a && b && w;
                if (a && b && w) { left[i] = *a; right[i] = *b; expected[i] = *w; }
            }
            if (!valid) { context.expect(false, "addition row contains invalid Int32"); continue; }
            if (!suite_.reset_add(left, right)) {
                context.expect(false, "addition reset/input failed");
                continue;
            }
            const auto forward = drive(suite_.add_machine, BudgetPolicy::large);
            add_outputs_match_ &= forward.completed && forward.events.size() == 2 &&
                                  forward.words == expected;
            if (!suite_.reset_add(right, left)) {
                context.expect(false, "swapped addition reset/input failed");
                continue;
            }
            const auto reverse = drive(suite_.add_machine, BudgetPolicy::large);
            add_commutative_ &= reverse.completed && reverse.events.size() == 2 &&
                                reverse.words == expected;
            const auto id = row.at("id");
            context.expect(id.has_value(), "addition row must have an id");
            if (id) {
                std::cout << "ADDITION_CASE " << *id
                          << " left=" << format_words(left)
                          << " right=" << format_words(right)
                          << " expected=" << format_words(expected)
                          << " actual=" << format_words(forward.words)
                          << " swapped=" << format_words(reverse.words) << '\n';
            }
            ++add_checked_;
        }
    }

    void addition_outputs(cucumber::StepContext& context) const {
        context.expect(add_checked_ == 10 && add_outputs_match_,
                       "all ten feature addition vectors must match real SUBLEQ output");
    }

    void addition_commutative(cucumber::StepContext& context) const {
        context.expect(add_checked_ == 10 && add_commutative_,
                       "swapping all ten operand pairs must preserve outputs");
    }
};

using Definition = cucumber::StepDefinition<
    Steps,
    cucumber::Given<"the suite has compiled \"fib128.facio\" exactly once", &Steps::compiled_once>,
    cucumber::Given<"every scenario reuses the same immutable initial Program Image", &Steps::same_artifact>,
    cucumber::Given<"the VM is reset from that initial image", &Steps::reset_initial>,
    cucumber::Given<"one complete input version contains n = <int>", &Steps::complete_input>,
    cucumber::When<"the VM runs with a large instruction budget", &Steps::run_large>,
    cucumber::Then<"exactly one present event publishes out0 = <int>, out1 = <int>, out2 = <int>, out3 = <int>", &Steps::published>,
    cucumber::Then<"each output is a signed int32 value", &Steps::signed_outputs>,
    cucumber::Then<"resuming the VM reaches halt without another present", &Steps::resume_halt>,
    cucumber::Then<"subsequent run calls preserve that terminal state without new events", &Steps::terminal_sticky>,
    cucumber::Then<"all 192 Fibonacci examples used the one immutable artifact", &Steps::all_examples>,
    cucumber::Given<"the input n is <int>", &Steps::input_for_slices>,
    cucumber::When<"that input runs on Native from the same initial image", &Steps::run_native_slices>,
    cucumber::When<"Native uses large, single_step, fixed_7 and seeded_random budgets", &Steps::other_slices>,
    cucumber::Then<"normalized present and halt events are identical", &Steps::same_events>,
    cucumber::Then<"budget-exhaustion returns do not publish partial results", &Steps::no_partial_publishes>,
    cucumber::Given<"a reset VM receives n = <int>", &Steps::negative_input>,
    cucumber::When<"the VM runs", &Steps::run_to_trap>,
    cucumber::Then<"the source's explicit trap terminates execution", &Steps::explicit_trap>,
    cucumber::Then<"no present event occurs", &Steps::no_present>,
    cucumber::Then<"repeated run calls preserve the same trap cause and source site", &Steps::sticky_trap>,
    cucumber::When<"the same VM instance runs inputs 187, 0, 187 with a reset before each input", &Steps::reset_sequence>,
    cucumber::Then<"both 187 runs publish the same four-word result", &Steps::repeated_187>,
    cucumber::Then<"the 0 run publishes four zeros", &Steps::zero_run>,
    cucumber::Then<"reset restores initial code operands as well as data, calls and temporaries", &Steps::reset_restores_all>,
    cucumber::Given<"a reset VM has begun calculating n = 187", &Steps::begin_long_run>,
    cucumber::When<"a budget return occurs before present", &Steps::budget_before_present>,
    cucumber::When<"the host submits a newer pending input version with n = 2", &Steps::submit_new_pending>,
    cucumber::Then<"the ongoing calculation still publishes the expected result for n = 187", &Steps::long_run_unchanged>,
    cucumber::Then<"no input version is latched merely because a budget expired", &Steps::no_budget_latch>,
    cucumber::Given<"a reset VM with pending input n = 48", &Steps::pending_48>,
    cucumber::When<"run with zero budget is called at entry and after present", &Steps::zero_fuel_calls>,
    cucumber::Then<"those calls do not advance execution or latch a new input version", &Steps::zero_fuel_no_advance>,
    cucumber::Then<"exactly one result is eventually published with positive budgets", &Steps::one_result_after_zero>,
    cucumber::Given<"the companion \"add128.facio\" has been compiled once for its own suite", &Steps::companion_once>,
    cucumber::Given<"its shared addition procedures equal those in \"fib128.facio\"", &Steps::shared_procedures>,
    cucumber::When<"each of these addition cases is supplied after reset", &Steps::addition_cases>,
    cucumber::Then<"its four outputs equal expected_i32", &Steps::addition_outputs>,
    cucumber::Then<"swapping the two operands gives the same result", &Steps::addition_commutative>
>;
} // namespace fib_bdd

int main() {
    try {
        fib_bdd::Suite suite;
        const auto result = jh::test::cucumber::run_file<fib_bdd::Definition>(FIB_BDD_FEATURE, suite);
        if (!result) {
            std::cerr << "ambiguous Fibonacci BDD step definition\n";
            return 1;
        }
        std::cout << jh::test::cucumber::format_report(*result);
        if (result->scenarios.size() != 203) {
            std::cerr << "expected 203 expanded Fibonacci scenarios\n";
            return 1;
        }
        return result->passed() ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "Fibonacci BDD setup error: " << error.what() << '\n';
        return 1;
    }
}
