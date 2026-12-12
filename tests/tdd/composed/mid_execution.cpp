#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>
#include "adapters/flex_bison/flex_scanner.hpp"
#include "adapters/flex_bison/bison_parser.hpp"
#include "implementations/semantic_ast/builder.hpp"
#include "implementations/ir_generation/generator.hpp"
#include "implementations/lowering/mid_lowering.hpp"
#include "implementations/lowering/mid_executor.hpp"

#include <string>
#include <string_view>

namespace tests {
namespace tt = jh::test::tiny_test;
using facio::compiler::implementations::MidExecutor;
using facio::compiler::implementations::MidExecutionError;
using facio::compiler::implementations::MidExecutionState;
using facio::compiler::implementations::MidValue;

MidExecutor::LoadResult load(std::string_view text) {
    const std::string source(text);
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    if (!tokens) return jh::meta::unexpected{MidExecutionError::invalid_ir};
    auto parsed = facio::compiler::adapters::BisonParser{}.parse(*tokens);
    if (!parsed) return jh::meta::unexpected{MidExecutionError::invalid_ir};
    auto typed = facio::compiler::implementations::SemanticAstBuilder{}.build(std::move(*parsed));
    if (!typed) return jh::meta::unexpected{MidExecutionError::invalid_ir};
    auto high = facio::compiler::implementations::HighIrGenerator{}.generate(*typed);
    if (!high) return jh::meta::unexpected{MidExecutionError::invalid_ir};
    auto mid = facio::compiler::implementations::MidLowering{}.lower(std::move(*high));
    if (!mid) return jh::meta::unexpected{MidExecutionError::invalid_ir};
    return MidExecutor::load(std::move(*mid));
}

const MidValue* output(const MidExecutor& machine, std::string_view name) {
    for (const auto& [key, value] : machine.last_snapshot().outputs)
        if (key == name) return &value;
    return nullptr;
}

const MidValue* field(const MidValue& value, std::string_view name) {
    for (const auto& [key, child] : value.fields)
        if (key == name) return &child;
    return nullptr;
}

void basic_suspend_and_resume() {
    auto machine = load("output int x; x = 1; present(); x = 2; present();");
    tt::expect(bool(machine), "source reaches executable middle IR");
    if (!machine) return;
    auto first = machine->run(100);
    const auto* one = output(*machine, "x");
    tt::expect(first && *first == MidExecutionState::presented && one && one->scalar == 1,
               "first complete output snapshot is 1");
    const auto historical = machine->last_snapshot();
    auto second = machine->run(100);
    const auto* two = output(*machine, "x");
    tt::expect(second && *second == MidExecutionState::presented && two && two->scalar == 2,
               "resume reaches next present without replaying first assignment");
    tt::expect(historical.outputs.size() == 1 && historical.outputs[0].second.scalar == 1,
               "previously delivered frame remains independent of later output writes");
    auto end = machine->run(100);
    tt::expect(end && *end == MidExecutionState::halted, "natural EOF halts");
    auto reset = machine->reset();
    tt::expect(reset && machine->pc() == 0 && machine->last_snapshot().outputs.empty() &&
               machine->storage()[0].scalar == 0 && historical.outputs.size() == 1 &&
               historical.outputs[0].second.scalar == 1,
               "reset clears guest state while Host-owned historical frame remains unchanged");
}

void projection_trap() {
    auto machine = load("struct Pair { int x; int y; }; output int result; int divisor; "
        "result = Pair { x: 3, y: 1 / divisor }.x;");
    tt::expect(bool(machine), "projection source lowers");
    if (!machine) return;
    auto result = machine->run(100);
    tt::expect(!result && result.error() == MidExecutionError::division_by_zero,
               "unselected record field still traps");
    tt::expect(machine->storage()[0].scalar == 0, "target remains unchanged after construction trap");
}

void left_trap_and_short_circuit() {
    auto machine = load("struct Pair { int x; int y; }; input int divisor; output bool result; "
        "result = Pair { x: 0, y: 1 / divisor }.x && (1 / 0); present();");
    tt::expect(bool(machine), "boolean Output root is a supported boundary value");
    if (machine) {
        const auto failed = machine->run(100);
        tt::expect(!failed && failed.error() == MidExecutionError::division_by_zero &&
                   machine->storage()[1].scalar == 0,
                   "boolean Output remains false when its expression traps");
    }
    machine = load("struct Pair { int x; int y; }; input int divisor; output int result; "
        "result = Pair { x: 0, y: 1 / divisor }.x && (1 / 0);");
    tt::expect(!machine, "int/bool assignment remains strict");
    machine = load("struct Pair { int x; int y; }; input int divisor; bool result; "
        "result = Pair { x: 0, y: 1 / divisor }.x && (1 / 0); present();");
    tt::expect(bool(machine), "short-circuit valid source lowers");
    if (!machine) return;
    auto red = machine->run(100);
    tt::expect(!red && red.error() == MidExecutionError::division_by_zero,
               "left construction trap survives short circuit");
    auto safe = load("struct Pair { int x; int y; }; input int divisor; bool result; "
        "result = Pair { x: 0, y: 1 / divisor }.x && (1 / 0); present();");
    if (!safe) { tt::expect(false, "safe short-circuit source loads"); return; }
    auto input = safe->submit_input(0, MidValue{0, 1});
    tt::expect(bool(input), "host provides nonzero divisor");
    auto green = safe->run(100);
    tt::expect(green && *green == MidExecutionState::presented && safe->storage()[1].scalar == 0,
               "left normal false skips right divide-by-zero");
    auto or_case = load("bool result; result = true || (1 / 0); present();");
    if (!or_case) { tt::expect(false, "OR source lowers"); return; }
    auto or_state = or_case->run(100);
    tt::expect(or_state && *or_state == MidExecutionState::presented &&
               or_case->storage()[0].scalar == 1,
               "true OR skips right divide-by-zero in explicit value flow");
}

void overlap_before_rhs() {
    auto machine = load("struct Inputs { int i; int j; int divisor; }; "
        "input Inputs inputs; output int data[2]; "
        "(data[inputs.i], data[inputs.j]) = (1, 1 / inputs.divisor);");
    tt::expect(bool(machine), "overlap source lowers");
    if (!machine) return;
    auto result = machine->run(100);
    tt::expect(!result && result.error() == MidExecutionError::target_overlap,
               "overlap error precedes right-side divide-by-zero");
    tt::expect(machine->last_trap() && machine->last_trap()->conflicting_target_a &&
               machine->last_trap()->conflicting_target_b &&
               machine->last_trap()->conflicting_target_a->begin !=
                   machine->last_trap()->conflicting_target_b->begin,
               "overlap trap retains assignment and both conflicting source targets");
    tt::expect(machine->storage()[1].elements[0].scalar == 0,
               "overlap leaves output array unchanged");
    auto third_bounds = load("struct Inputs { int i; int j; int k; }; "
        "input Inputs inputs; output int data[2]; "
        "(data[inputs.i], data[inputs.j], data[inputs.k]) = (1, 2, 3);");
    if (!third_bounds) { tt::expect(false, "three-target source lowers"); return; }
    tt::expect(bool(third_bounds->submit_input(0,
        MidValue{third_bounds->storage()[0].type, 0,
            {{"i", MidValue{0, 0}}, {"j", MidValue{0, 0}},
             {"k", MidValue{0, 2}}}})), "third index set out of bounds");
    auto priority = third_bounds->run(100);
    tt::expect(!priority && priority.error() == MidExecutionError::array_bounds,
               "all target locations finish before disjointness check");
}

void failed_assignment_commit() {
    auto machine = load("struct Result { int x; int y; }; output Result result; int divisor; "
        "result.x = 1; (result.x,result.y) = (2, 1 / divisor);");
    tt::expect(bool(machine), "assignment atomicity source lowers");
    if (!machine) return;
    auto result = machine->run(100);
    tt::expect(!result && result.error() == MidExecutionError::division_by_zero,
               "later right value traps");
    tt::expect(machine->storage()[0].fields[0].second.scalar == 1 &&
               machine->storage()[0].fields[1].second.scalar == 0,
               "current assignment rolls back while earlier statement stays committed");
}

void repeated_value_snapshot() {
    auto machine = load("output int a[3]; a = [1,2,3]; a = [a[0] + 1; 3]; present();");
    tt::expect(bool(machine), "snapshot array source lowers");
    if (!machine) return;
    auto state = machine->run(100);
    const auto* array = output(*machine, "a");
    tt::expect(state && *state == MidExecutionState::presented && array &&
               array->elements.size() == 3 && array->elements[0].scalar == 2 &&
               array->elements[1].scalar == 2 && array->elements[2].scalar == 2,
               "repeat value reads old a[0] once before whole-value commit");
}

void unpack_value_snapshot() {
    auto swapped = load("struct Pair { int x; int y; }; output Pair p; "
        "p = Pair { x: 1, y: 2 }; unpack { x:p.y, y:p.x } = p; present();");
    tt::expect(bool(swapped), "snapshot unpack source lowers");
    if (!swapped) return;
    auto state = swapped->run(100);
    const auto* pair = output(*swapped, "p");
    const auto* x = pair ? field(*pair, "x") : nullptr;
    const auto* y = pair ? field(*pair, "y") : nullptr;
    tt::expect(state && *state == MidExecutionState::presented && x && y &&
               x->scalar == 2 && y->scalar == 1, "unpack swap uses source snapshot");
}

void parallel_array_snapshot() {
    auto arrays = load("struct Arrays { int a[2]; int b[2]; }; output Arrays result; "
        "result.a = [1,2]; result.b = [3,4]; "
        "(result.a,result.b) = (result.b,result.a); present();");
    if (!arrays) { tt::expect(false, "array swap source lowers"); return; }
    auto state = arrays->run(100);
    const auto* values = output(*arrays, "result");
    const auto* a = values ? field(*values, "a") : nullptr;
    const auto* b = values ? field(*values, "b") : nullptr;
    tt::expect(state && *state == MidExecutionState::presented && a && b &&
               a->elements.size() == 2 && b->elements.size() == 2 &&
               a->elements[0].scalar == 3 && b->elements[0].scalar == 1,
               "whole-array parallel swap uses both old snapshots");
}

void procedure_lifecycle() {
    auto machine = load("output int x; procedure f() { int local = 0; local += 1; "
        "present(); local += 1; x = local; } f(); f(); halt();");
    tt::expect(bool(machine), "procedure lifecycle source lowers");
    if (!machine) return;
    auto first = machine->run(100);
    tt::expect(first && *first == MidExecutionState::presented, "first call suspends");
    auto second = machine->run(100);
    const auto* x = output(*machine, "x");
    tt::expect(second && *second == MidExecutionState::presented && x && x->scalar == 2,
               "resumption keeps local; next call starts a new local lifetime");
    auto final = machine->run(100);
    tt::expect(final && *final == MidExecutionState::halted && machine->storage()[0].scalar == 2,
               "second call reinitializes local before final halt");
}

void callee_halt_terminates_program() {
    auto callee_halt = load("output int x; procedure f() { halt(); } f(); x = 1;");
    if (!callee_halt) { tt::expect(false, "callee halt source loads"); return; }
    auto stopped = callee_halt->run(100);
    tt::expect(stopped && *stopped == MidExecutionState::halted && callee_halt->storage()[0].scalar == 0,
               "callee halt terminates program rather than returning");
}

void dynamic_array_bounds() {
    auto bounds = load("input int i; output int data[2]; data[i] = 1;");
    tt::expect(bool(bounds), "dynamic index bounds source lowers");
    if (!bounds) return;
    auto input = bounds->submit_input(0, MidValue{0, 2});
    tt::expect(bool(input), "out-of-range input accepted by host boundary");
    auto red = bounds->run(100);
    tt::expect(!red && red.error() == MidExecutionError::array_bounds,
               "array's own bound checked before address use");
}

void distinct_fields_do_not_overlap() {
    auto paths = load("struct Pair { int x; int y; }; input int i; output Pair data[1]; "
        "(data[i].x, data[i].y) = (1,2); present();");
    if (!paths) { tt::expect(false, "dynamic index path source lowers"); return; }
    auto green = paths->run(100);
    const auto* data = output(*paths, "data");
    const auto* x = data && !data->elements.empty() ? field(data->elements[0], "x") : nullptr;
    const auto* y = data && !data->elements.empty() ? field(data->elements[0], "y") : nullptr;
    tt::expect(green && *green == MidExecutionState::presented && x && y &&
               x->scalar == 1 && y->scalar == 2,
               "same array element's different fields do not overlap");
}

void yield_preserves_input_version() {
    auto machine = load("input int direction; output int x; "
        "x = direction; yield(); x = direction; present(); x = direction; present();");
    tt::expect(bool(machine), "versioned input source lowers");
    if (!machine) return;
    tt::expect(bool(machine->submit_input(0, MidValue{0, 1})), "first input version submitted");
    auto first = machine->run(100);
    tt::expect(first && *first == MidExecutionState::yielded, "yield suspends without relatching");
    tt::expect(bool(machine->submit_input(0, MidValue{0, 2})), "second input version submitted");
    auto second = machine->run(100);
    const auto* before = output(*machine, "x");
    tt::expect(second && *second == MidExecutionState::presented && before && before->scalar == 1,
               "new pending input does not leak into active tick after yield");
    auto third = machine->run(100);
    const auto* after = output(*machine, "x");
    tt::expect(third && *third == MidExecutionState::presented && after && after->scalar == 2,
               "new version is latched after present boundary");

}

void wait_input_for_new_version() {
    auto waiting = load("input int direction; output int x; wait_input(); x = direction; present();");
    if (!waiting) { tt::expect(false, "wait_input source lowers"); return; }
    auto blocked = waiting->run(100);
    tt::expect(blocked && *blocked == MidExecutionState::waiting_input,
               "wait_input blocks until a newer version exists");
    tt::expect(bool(waiting->submit_input(0, MidValue{0, 3})), "new input version submitted");
    auto resumed = waiting->run(100);
    const auto* resumed_x = output(*waiting, "x");
    tt::expect(resumed && *resumed == MidExecutionState::presented && resumed_x && resumed_x->scalar == 3,
               "wait_input resumes with one latched complete version");

}

void whole_input_root_latches() {
    auto grouped = load("struct Operands { int a; int b; }; input Operands operands; "
        "output int sum; sum = operands.a + operands.b; present();");
    if (!grouped) { tt::expect(false, "two-input source lowers"); return; }
    auto batch = grouped->submit_input(0, MidValue{grouped->storage()[0].type, 0,
        {{"a", MidValue{0, 2}}, {"b", MidValue{0, 3}}}});
    tt::expect(bool(batch), "host submits one complete input root version");
    auto frame = grouped->run(100);
    const auto* sum = output(*grouped, "sum");
    tt::expect(frame && *frame == MidExecutionState::presented && sum && sum->scalar == 5,
               "whole input batch latches at start of tick");
}

void latest_pending_input_version() {
    auto latest = load("input int direction; output int x; yield(); wait_input(); x = direction; present();");
    if (!latest) { tt::expect(false, "latest pending version source lowers"); return; }
    auto yielded = latest->run(100);
    tt::expect(yielded && *yielded == MidExecutionState::yielded, "initial yield keeps input version");
    tt::expect(bool(latest->submit_input(0, MidValue{0, 10})) &&
               bool(latest->submit_input(0, MidValue{0, 11})) &&
               bool(latest->submit_input(0, MidValue{0, 12})),
               "three complete versions submitted before wait executes");
    auto newest = latest->run(100);
    const auto* newest_x = output(*latest, "x");
    tt::expect(newest && *newest == MidExecutionState::presented && newest_x && newest_x->scalar == 12,
               "wait_input consumes latest pending complete snapshot without requiring later submission");
}

void program_boundary_publishes_complete_root() {
    auto machine = load(
        "struct Request { bool enabled; int values[2]; }; "
        "struct Frame { bool ready; int total; }; "
        "input Request request; output Frame frame; "
        "frame.ready = request.enabled; present(); "
        "frame.total = request.values[0] + request.values[1]; present();");
    tt::expect(bool(machine), "single mixed-type boundary roots reach Mid IR");
    if (!machine) return;
    auto request = machine->storage()[0];
    request.fields[0].second.scalar = 1;
    request.fields[1].second.elements[0].scalar = 2;
    request.fields[1].second.elements[1].scalar = 3;
    tt::expect(bool(machine->submit_input(0, request)),
               "host submits one complete typed Input value");
    const auto first = machine->run(100);
    const auto* initial = output(*machine, "frame");
    tt::expect(first && *first == MidExecutionState::presented && initial &&
               initial->fields.size() == 2 && initial->fields[0].second.scalar == 1 &&
               initial->fields[1].second.scalar == 0,
               "first publication includes the updated flag and unchanged zero total");

    request.fields[0].second.scalar = 0;
    request.fields[1].second.elements[0].scalar = 7;
    request.fields[1].second.elements[1].scalar = 11;
    tt::expect(bool(machine->submit_input(0, request)),
               "next complete Input value replaces the pending version");
    const auto second = machine->run(100);
    const auto* current = output(*machine, "frame");
    tt::expect(second && *second == MidExecutionState::presented && current &&
               current->fields.size() == 2 && current->fields[0].second.scalar == 1 &&
               current->fields[1].second.scalar == 18,
               "second publication retains the old output flag and updates the total");
}

void middle_budget_slices() {
    auto machine = load("output int x; x = 1; x += 1; present(); x += 1; present();");
    tt::expect(bool(machine), "budget source lowers");
    if (!machine) return;
    std::vector<std::int32_t> frames;
    bool halted = false;
    for (int i = 0; i < 30; ++i) {
        auto state = machine->run(1);
        tt::expect(bool(state), "single middle instruction executes without error");
        if (!state) return;
        if (*state == MidExecutionState::presented) {
            const auto* x = output(*machine, "x");
            if (x) frames.push_back(x->scalar);
        }
        if (*state == MidExecutionState::halted) { halted = true; break; }
    }
    tt::expect(halted && frames == std::vector<std::int32_t>{2, 3},
               "middle-instruction budget cuts preserve frame sequence and final halt");
}

void nested_control_priority() {
    auto machine = load("output int x; int i; "
        "while (i < 4) { i += 1; "
        "  if (i == 1) { continue; } "
        "  else if (i == 3) { break; } "
        "  else { x += i; } "
        "} present();");
    tt::expect(bool(machine), "nested control source lowers");
    if (!machine) return;
    auto state = machine->run(100);
    const auto* x = output(*machine, "x");
    tt::expect(state && *state == MidExecutionState::presented && x && x->scalar == 2,
               "continue rechecks condition; else-if break skips later update");
}

void zero_budget_preserves_pending_input() {
    auto ready = load("input int value; output int x; x = value; present();");
    tt::expect(bool(ready), "zero-budget input source lowers");
    if (ready) {
        tt::expect(bool(ready->submit_input(0, MidValue{0, 3})), "pending input submitted");
        const auto initial_pc = ready->pc();
        auto idle = ready->run(0);
        tt::expect(idle && *idle == MidExecutionState::budget_exhausted &&
                   ready->pc() == initial_pc && ready->storage()[0].scalar == 0,
                   "run(0) leaves a nonzero pending input unlatched");
        auto active = ready->run(100);
        const auto* x = output(*ready, "x");
        tt::expect(active && *active == MidExecutionState::presented && x && x->scalar == 3,
                   "first positive budget latches pending input exactly once");
    }
}

void trap_remains_terminal_across_budgets() {
    auto machine = load("input int divisor; output int x; x = 1 / divisor; present();");
    tt::expect(bool(machine), "terminal-state source lowers");
    if (!machine) return;
    tt::expect(bool(machine->submit_input(0, MidValue{0, 0})), "zero divisor version submitted");
    const auto before = machine->pc();
    auto zero = machine->run(0);
    tt::expect(zero && *zero == MidExecutionState::budget_exhausted && machine->pc() == before &&
               machine->storage()[0].scalar == 0 && !machine->last_trap(),
               "run(0) neither latches input nor executes or traps");
    auto first = machine->run(100);
    tt::expect(!first && first.error() == MidExecutionError::division_by_zero &&
               machine->last_trap() && machine->last_trap()->reason == MidExecutionError::division_by_zero,
               "first language trap becomes persistent terminal state");
    if (!machine->last_trap()) return;
    const auto origin = machine->last_trap()->source;
    const auto stopped_pc = machine->pc();
    tt::expect(origin.end > origin.begin, "trap stores exact failing expression source span");
    tt::expect(bool(machine->submit_input(0, MidValue{0, 2})), "new version may remain pending after trap");
    auto repeated_zero = machine->run(0);
    auto repeated_one = machine->run(1);
    auto repeated_many = machine->run(100);
    tt::expect(!repeated_zero && !repeated_one && !repeated_many &&
               repeated_zero.error() == MidExecutionError::division_by_zero &&
               repeated_one.error() == MidExecutionError::division_by_zero &&
               repeated_many.error() == MidExecutionError::division_by_zero &&
               machine->pc() == stopped_pc && machine->last_trap()->source.begin == origin.begin &&
               machine->storage()[0].scalar == 0 && machine->storage()[1].scalar == 0,
               "terminal queries do not recompute, write or consume pending input");
}
}

template<> struct jh::test::tiny_test::test<"mid basic suspend">
    : jh::test::tiny_test::test_definition<"mid basic suspend", &tests::basic_suspend_and_resume> {};
template<> struct jh::test::tiny_test::test<"runtime projection fault">
    : jh::test::tiny_test::test_definition<"runtime projection fault", &tests::projection_trap> {};
template<> struct jh::test::tiny_test::test<"runtime short-circuit order">
    : jh::test::tiny_test::test_definition<"runtime short-circuit order", &tests::left_trap_and_short_circuit> {};
template<> struct jh::test::tiny_test::test<"target overlap before RHS">
    : jh::test::tiny_test::test_definition<"target overlap before RHS", &tests::overlap_before_rhs> {};
template<> struct jh::test::tiny_test::test<"failed assignment commit">
    : jh::test::tiny_test::test_definition<"failed assignment commit", &tests::failed_assignment_commit> {};
template<> struct jh::test::tiny_test::test<"repeated value snapshot">
    : jh::test::tiny_test::test_definition<"repeated value snapshot", &tests::repeated_value_snapshot> {};
template<> struct jh::test::tiny_test::test<"unpack value snapshot">
    : jh::test::tiny_test::test_definition<"unpack value snapshot", &tests::unpack_value_snapshot> {};
template<> struct jh::test::tiny_test::test<"parallel array snapshot">
    : jh::test::tiny_test::test_definition<"parallel array snapshot", &tests::parallel_array_snapshot> {};
template<> struct jh::test::tiny_test::test<"procedure instance lifetime">
    : jh::test::tiny_test::test_definition<"procedure instance lifetime", &tests::procedure_lifecycle> {};
template<> struct jh::test::tiny_test::test<"callee halt terminates program">
    : jh::test::tiny_test::test_definition<"callee halt terminates program", &tests::callee_halt_terminates_program> {};
template<> struct jh::test::tiny_test::test<"dynamic array bounds">
    : jh::test::tiny_test::test_definition<"dynamic array bounds", &tests::dynamic_array_bounds> {};
template<> struct jh::test::tiny_test::test<"distinct fields do not overlap">
    : jh::test::tiny_test::test_definition<"distinct fields do not overlap", &tests::distinct_fields_do_not_overlap> {};
template<> struct jh::test::tiny_test::test<"yield preserves input version">
    : jh::test::tiny_test::test_definition<"yield preserves input version", &tests::yield_preserves_input_version> {};
template<> struct jh::test::tiny_test::test<"wait for new input version">
    : jh::test::tiny_test::test_definition<"wait for new input version", &tests::wait_input_for_new_version> {};
template<> struct jh::test::tiny_test::test<"whole input root latches">
    : jh::test::tiny_test::test_definition<"whole input root latches", &tests::whole_input_root_latches> {};
template<> struct jh::test::tiny_test::test<"latest pending input version">
    : jh::test::tiny_test::test_definition<"latest pending input version", &tests::latest_pending_input_version> {};
template<> struct jh::test::tiny_test::test<"mid single-root boundary">
    : jh::test::tiny_test::test_definition<"mid single-root boundary",
        &tests::program_boundary_publishes_complete_root> {};
template<> struct jh::test::tiny_test::test<"mid budget slices">
    : jh::test::tiny_test::test_definition<"mid budget slices", &tests::middle_budget_slices> {};
template<> struct jh::test::tiny_test::test<"mid nested control">
    : jh::test::tiny_test::test_definition<"mid nested control", &tests::nested_control_priority> {};
template<> struct jh::test::tiny_test::test<"zero budget preserves pending input">
    : jh::test::tiny_test::test_definition<"zero budget preserves pending input", &tests::zero_budget_preserves_pending_input> {};
template<> struct jh::test::tiny_test::test<"trap remains terminal across budgets">
    : jh::test::tiny_test::test_definition<"trap remains terminal across budgets", &tests::trap_remains_terminal_across_budgets> {};
template<> struct jh::test::tiny_test::session<"mid execution composed"> :
    jh::test::tiny_test::session_definition<"mid execution composed",
        jh::test::tiny_test::test<"mid basic suspend">,
        jh::test::tiny_test::test<"runtime projection fault">,
        jh::test::tiny_test::test<"runtime short-circuit order">,
        jh::test::tiny_test::test<"target overlap before RHS">,
        jh::test::tiny_test::test<"failed assignment commit">,
        jh::test::tiny_test::test<"repeated value snapshot">,
        jh::test::tiny_test::test<"unpack value snapshot">,
        jh::test::tiny_test::test<"parallel array snapshot">,
        jh::test::tiny_test::test<"procedure instance lifetime">,
        jh::test::tiny_test::test<"callee halt terminates program">,
        jh::test::tiny_test::test<"dynamic array bounds">,
        jh::test::tiny_test::test<"distinct fields do not overlap">,
        jh::test::tiny_test::test<"yield preserves input version">,
        jh::test::tiny_test::test<"wait for new input version">,
        jh::test::tiny_test::test<"whole input root latches">,
        jh::test::tiny_test::test<"latest pending input version">,
        jh::test::tiny_test::test<"mid single-root boundary">,
        jh::test::tiny_test::test<"mid budget slices">,
        jh::test::tiny_test::test<"mid nested control">,
        jh::test::tiny_test::test<"zero budget preserves pending input">,
        jh::test::tiny_test::test<"trap remains terminal across budgets">> {};
namespace tests { [[maybe_unused]] const tt::session<"mid execution composed"> registered{}; }
