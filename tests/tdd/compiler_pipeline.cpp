#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "../fixtures/compile_subleq.hpp"
#include "adapters/json/writer.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <variant>

namespace tests {
namespace tt = jh::test::tiny_test;

void control_program() {
    const auto result = subleq::tests::fixtures::compile_subleq("present(); halt();");
    tt::expect(bool(result), "control source compiles through public pipeline");
    if (!result) return;
    tt::expect(result->format == subleq::format_version &&
               result->abi == subleq::abi_version &&
               result->entry_point < result->image.size(),
               "versioned Program Image has a reachable entry");
    tt::expect(std::find(result->image.begin(), result->image.end(),
                         static_cast<subleq::Cell>(subleq::ControlTarget::present)) != result->image.end(),
               "PRESENT is emitted by full code generator");
    tt::expect(std::find(result->image.begin(), result->image.end(),
                         static_cast<subleq::Cell>(subleq::ControlTarget::halt)) != result->image.end(),
               "HALT is emitted by full code generator");
}

void source_errors() {
    const auto unknown = subleq::tests::fixtures::compile_subleq("unknown(); halt();");
    tt::expect(!unknown && unknown.error().code == facio::compiler::CompileError::unknown_name,
               "unknown procedure reports a typed semantic error");
    const auto invalid = subleq::tests::fixtures::compile_subleq("int x = ;");
    tt::expect(!invalid && invalid.error().code == facio::compiler::CompileError::syntax,
               "malformed source reports syntax error");
}

void natural_end() {
    const auto result = subleq::tests::fixtures::compile_subleq("yield();");
    tt::expect(bool(result), "natural EOF compiles");
    if (!result) return;
    tt::expect(std::find(result->image.begin(), result->image.end(),
                         static_cast<subleq::Cell>(subleq::ControlTarget::halt)) != result->image.end(),
               "natural EOF emits a HALT event");
}

void public_full_lowering_and_json() {
    const auto result = subleq::tests::fixtures::compile_subleq(
        "output int answer; answer = 40 + 2; present(); halt();");
    tt::expect(result && result->exports.size() == 1 &&
               result->exports[0].name == "answer" &&
               result->diagnostic.has_value() && !result->source_sites.empty(),
               "public compiler emits full lowered Program Image with source metadata");
    if (!result) return;
    facio::compiler::adapters::NlohmannProgramImageWriter writer;
    std::ostringstream output;
    const auto written = writer.write(*result, output);
    const auto serialized = output.str();
    tt::expect(written && serialized.find("\"answer\"") != std::string::npos,
               "JSON adapter preserves compiler generated export");
    tt::expect(written && serialized.find("\"diagnostic\"") != std::string::npos &&
               serialized.find("\"source_sites\"") != std::string::npos,
               "JSON carries diagnostic ABI addresses and source site mapping");
    std::ostringstream failed_output;
    failed_output.setstate(std::ios::badbit);
    const auto failure = writer.write(*result, failed_output);
    tt::expect(!failure && failure.error() ==
               facio::compiler::adapters::ProgramImageWriteError::io_error,
               "JSON writer reports an ostream failure");
}

void dynamic_failure_keeps_source_site() {
    const std::string source =
        "input int denominator; output int answer; answer = 4 / denominator; present();";
    const auto result = subleq::tests::fixtures::compile_subleq(source);
    tt::expect(result && result->diagnostic.has_value(),
               "fallible division emits a diagnostic descriptor");
    if (!result) return;
    const auto begin = source.find("4 / denominator");
    const auto end = begin + std::string("4 / denominator").size();
    const auto site = std::find_if(result->source_sites.begin(), result->source_sites.end(),
                                   [begin, end](const subleq::SourceSite& candidate) {
                                       return candidate.begin == begin && candidate.end == end;
                                   });
    tt::expect(site != result->source_sites.end(),
               "division expression remains addressable by its exact source span");
}

void public_aggregate_and_dynamic_index() {
    const std::string source =
        "input int index; output int data[3]; data[index] = 7; present();";
    const auto array = subleq::tests::fixtures::compile_subleq(source);
    tt::expect(array && array->exports.size() == 2 &&
               array->diagnostic.has_value(),
               "public compiler emits dynamic indexed output with bounds diagnostic");
    if (array) {
        const auto begin = source.find("[index]") + 1;
        const auto site = std::find_if(array->source_sites.begin(), array->source_sites.end(),
                                      [begin](const subleq::SourceSite& candidate) {
                                          return candidate.begin == begin && candidate.end == begin + 5;
                                      });
        tt::expect(site != array->source_sites.end(),
                   "dynamic index retains its own bounds failure source site");
    }
    const auto record = subleq::tests::fixtures::compile_subleq(
        "struct Point { int x; int y; }; output Point p; "
        "p = Point { x: 1, y: 2 }; present();");
    tt::expect(record && record->exports.size() == 1 &&
               record->exports[0].length == 2,
               "public compiler emits record assignment as contiguous host cells");
}

void public_procedure_and_control() {
    const auto procedure = subleq::tests::fixtures::compile_subleq(
        "output int x; procedure f(int n) { int local = n + 1; "
        "present(); x = local; } f(4); f(5); halt();");
    tt::expect(procedure && procedure->exports.size() == 1,
               "public compiler emits by-value procedure call and continuation");
    const auto control = subleq::tests::fixtures::compile_subleq(
        "input int direction; int n = 3; output int x; "
        "while (n) { x += 1; n -= 1; } "
        "wait_input(); yield(); present(); trap();");
    tt::expect(bool(control), "public compiler emits loop and all suspension/trap controls");
    if (control) {
        const auto event_present = static_cast<subleq::Cell>(subleq::ControlTarget::present);
        const auto event_yield = static_cast<subleq::Cell>(subleq::ControlTarget::yield);
        const auto event_wait = static_cast<subleq::Cell>(subleq::ControlTarget::wait_input);
        const auto event_trap = static_cast<subleq::Cell>(subleq::ControlTarget::program_trap);
        const auto& cells = control->image;
        tt::expect(std::find(cells.begin(), cells.end(), event_present) != cells.end() &&
                   std::find(cells.begin(), cells.end(), event_yield) != cells.end() &&
                   std::find(cells.begin(), cells.end(), event_wait) != cells.end() &&
                   std::find(cells.begin(), cells.end(), event_trap) != cells.end(),
                   "public image contains PRESENT/YIELD/WAIT_INPUT/TRAP control targets");
    }
}

void public_value_construction() {
    const auto result = subleq::tests::fixtures::compile_subleq(
        "struct Board { int bricks[3]; }; output Board board; "
        "board = Board { bricks: [1;3] }; present();");
    tt::expect(result && result->exports.size() == 1 && result->exports[0].length == 3,
               "public compiler emits record with repeated array value");
    const auto indexed = subleq::tests::fixtures::compile_subleq(
        "input int index; output int answer; int data[3] = [1,2,3]; "
        "answer = data[index]; present();");
    tt::expect(indexed && indexed->diagnostic.has_value(),
               "public compiler emits checked index from an array value");
}

void public_atomic_assignments() {
    const auto parallel = subleq::tests::fixtures::compile_subleq(
        "struct Pair { int x; int y; }; output Pair result; "
        "result.x = 1; result.y = 2; (result.x,result.y) = (result.y,result.x); present();");
    tt::expect(parallel && parallel->exports.size() == 1 && parallel->exports[0].length == 2,
               "public compiler emits parallel value swap");
    const auto unpack = subleq::tests::fixtures::compile_subleq(
        "struct Pair { int x; int y; }; Pair p; output Pair result; "
        "unpack { x:result.x, y:result.y } = p; present();");
    tt::expect(unpack && unpack->exports.size() == 1 && unpack->exports[0].length == 2,
               "public compiler emits disjoint record unpack");
}

void public_semantic_rejections() {
    using facio::compiler::CompileError;
    constexpr std::string_view two_inputs = "input int left; input int right;";
    const auto duplicate_input = subleq::tests::fixtures::compile_subleq(two_inputs);
    tt::expect(!duplicate_input && duplicate_input.error().code ==
                   CompileError::duplicate_input_root &&
               duplicate_input.error().origin.begin == two_inputs.find("input int right"),
               "a second Input root fails at its declaration before target lowering");
    constexpr std::string_view two_outputs = "output bool first; output int second;";
    const auto duplicate_output = subleq::tests::fixtures::compile_subleq(two_outputs);
    tt::expect(!duplicate_output && duplicate_output.error().code ==
                   CompileError::duplicate_output_root &&
               duplicate_output.error().origin.begin == two_outputs.find("output int second"),
               "a second Output root fails at its declaration before target lowering");
    const auto readonly = subleq::tests::fixtures::compile_subleq("input int x; x = 1;");
    tt::expect(!readonly && readonly.error().code == CompileError::readonly_target,
               "public compiler rejects guest writes to host input");
    const auto overlap = subleq::tests::fixtures::compile_subleq(
        "struct Pair { int x; int y; }; Pair p; int a; "
        "unpack { x:a, y:a } = p;");
    tt::expect(!overlap && overlap.error().code == CompileError::overlapping_target,
               "public compiler rejects proven overlapping assignment targets");
    const auto constant_trap = subleq::tests::fixtures::compile_subleq("const int K = 1 / 0;");
    tt::expect(!constant_trap && constant_trap.error().code == CompileError::constant_trap,
               "public compiler reports a required-constant division trap");
    const auto runtime_trap = subleq::tests::fixtures::compile_subleq("output int x; x = 1 / 0;");
    tt::expect(bool(runtime_trap), "reachable runtime division trap remains machine code");
}

void aggregate_motion_source() {
    std::ifstream input(FACIO_AGGREGATE_MOTION_FIXTURE);
    tt::expect(bool(input), "aggregate motion fixture opens");
    if (!input) return;
    const std::string source(std::istreambuf_iterator<char>{input}, {});
    const auto result = subleq::tests::fixtures::compile_subleq(source);
    tt::expect(result && result->source_sites.size() > 40 && result->image.size() > 1000,
               "aggregate motion source reaches real SUBLEQ image through public compiler");
}

void breakout_shape_source() {
    std::ifstream input(SUBLEQ_BREAKOUT_FIXTURE);
    tt::expect(bool(input), "Breakout shape fixture opens");
    if (!input) return;
    const std::string source(std::istreambuf_iterator<char>{input}, {});
    const auto result = subleq::tests::fixtures::compile_subleq(source);
    tt::expect(result && result->exports.size() == 2 &&
               result->exports[0].name == "direction" &&
               result->exports[1].name == "frame" &&
               result->source_sites.size() > 100,
               "Breakout shape emits input and frame exports with source mapping");
}

void public_boolean_and_arithmetic_operators() {
    const auto arithmetic = subleq::tests::fixtures::compile_subleq(
        "struct Operands { int a; int b; }; input Operands operands; output int x; "
        "x = -operands.a + operands.b - operands.a * operands.b + "
        "operands.a / operands.b + operands.a % operands.b; "
        "if (operands.a < operands.b || operands.a >= operands.b && !false) "
        "{ x += 1; } present();");
    tt::expect(arithmetic && arithmetic->exports.size() == 2,
               "public compiler emits unary, arithmetic, comparisons and short circuit");
}

void public_loop_exits() {
    const auto result = subleq::tests::fixtures::compile_subleq(
        "output int x; while (x < 3) { x += 1; "
        "if (x == 1) { continue; } else if (x == 2) { break; } } present();");
    tt::expect(result && result->exports.size() == 1,
               "public compiler emits break and continue with loop successors");
}

void public_explicit_return() {
    const auto result = subleq::tests::fixtures::compile_subleq(
        "output int answer; procedure set(int n) { answer = n; return; } "
        "set(7); present();");
    tt::expect(result && result->exports.size() == 1,
               "explicit void return emits procedure continuation");
}

void public_boolean_and_grouped_value() {
    const auto result = subleq::tests::fixtures::compile_subleq(
        "bool enabled = true; output int answer; "
        "if (enabled) { answer = (1 + 2) * 3; } present();");
    tt::expect(result && result->exports.size() == 1,
               "boolean local and grouped arithmetic reach target image");
}

void public_host_fixed_array() {
    const auto result = subleq::tests::fixtures::compile_subleq(
        "input int direction[2]; output int pixels[2]; "
        "pixels = [direction[0], direction[1]]; present();");
    tt::expect(result && result->exports.size() == 2 &&
               result->exports[0].length == 2 && result->exports[1].length == 2,
               "input and output fixed arrays preserve flattened cell lengths");
}

void static_aggregate_constant() {
    const auto bare = subleq::tests::fixtures::compile_subleq("halt();");
    const auto array = subleq::tests::fixtures::compile_subleq(
        "const int table[3] = [7, 8, 9]; halt();");
    tt::expect(bool(bare) && bool(array), "aggregate constant compiles through the public pipeline");
    if (!bare || !array) return;
    tt::expect(array->entry_point == bare->entry_point,
               "static constant declaration emits no runtime initializer before entry");
    constexpr std::array<subleq::Cell, 3> expected{7, 8, 9};
    const auto found = std::search(array->image.begin(), array->image.end(),
        expected.begin(), expected.end());
    tt::expect(found != array->image.end(), "aggregate constant occupies consecutive image cells");
}

void consteval_materialized_array() {
    const auto image = subleq::tests::fixtures::compile_subleq(
        "consteval function int[3] make() { "
        "  int table[3]; table[0] = 7; table[1] = 8; table[2] = 9; return table; "
        "} "
        "const int table[3] = make(); "
        "output int answer; answer = table[1]; present();");
    tt::expect(bool(image), "public compiler evaluates a consteval aggregate initializer");
    if (!image) return;
    constexpr std::array<subleq::Cell, 3> expected{7, 8, 9};
    const auto cells = std::search(image->image.begin(), image->image.end(),
        expected.begin(), expected.end());
    tt::expect(cells != image->image.end(), "consteval result is materialized in contiguous image cells");
    const auto literal = subleq::tests::fixtures::compile_subleq(
        "const int table[3] = [7, 8, 9]; "
        "output int answer; answer = table[1]; present();");
    tt::expect(literal && image->memory_cells == literal->memory_cells &&
               image->entry_point == literal->entry_point,
               "consteval function body, local array and calls add no runtime code or data cells");
}

void consteval_public_errors() {
    const auto runtime_input = subleq::tests::fixtures::compile_subleq(
        "input int x; consteval function int identity(int n) { return n; } "
        "const int K = identity(x); halt();");
    tt::expect(!runtime_input && runtime_input.error().code == facio::compiler::CompileError::invalid_constant,
               "consteval call rejects a runtime input argument before execution");
    constexpr std::string_view bounds_source =
        "consteval function int[2] bad() { "
        "  int table[2]; table[2] = 1; return table; "
        "} const int table[2] = bad(); halt();";
    const auto bounds = subleq::tests::fixtures::compile_subleq(bounds_source);
    tt::expect(!bounds && bounds.error().code == facio::compiler::CompileError::consteval_array_bounds,
               "consteval array bounds becomes a compile error");
    tt::expect(!bounds && bounds.error().origin.end > bounds.error().origin.begin,
               "public compile error preserves the array access SourceOrigin");
    constexpr std::string_view division_source =
        "consteval function int bad() { return 1 / 0; } const int K = bad(); halt();";
    const auto division = subleq::tests::fixtures::compile_subleq(division_source);
    tt::expect(!division && division.error().code == facio::compiler::CompileError::consteval_division_by_zero,
               "consteval division by zero becomes a compile error");
    tt::expect(!division && division.error().origin.begin == division_source.find("1 / 0") &&
               division.error().origin.end > division.error().origin.begin,
               "public compile result carries the exact failing expression origin");
    bool error_has_no_value = false;
    if (!division) {
        try { (void)*division; }
        catch (const std::bad_variant_access&) { error_has_no_value = true; }
    }
    tt::expect(error_has_no_value, "error result cannot expose a Program Image");
    const auto valid = subleq::tests::fixtures::compile_subleq("halt();");
    bool value_has_no_error = false;
    if (valid) {
        try { (void)valid.error(); }
        catch (const std::bad_variant_access&) { value_has_no_error = true; }
    }
    tt::expect(value_has_no_error, "successful result cannot expose an error branch");
}

void consteval_scalar_argument() {
    const auto image = subleq::tests::fixtures::compile_subleq(
        "consteval function int square(int n) { return n * n; } "
        "const int RESULT = square(7); output int answer; answer = RESULT; present();");
    tt::expect(image && image->exports.size() == 1,
               "compile-time scalar argument reaches a real Program Image");
}

void consteval_dependency_and_aggregate_arguments() {
    const auto chained = subleq::tests::fixtures::compile_subleq(
        "consteval function int square(int n) { return n * n; } "
        "const int A = square(7); const int B = square(A); "
        "const int C = square(square(3)); output int answer; answer = B + C; present();");
    tt::expect(bool(chained),
               "source-order constants and nested consteval arguments are evaluated in Mid IR");
    const auto aggregate = subleq::tests::fixtures::compile_subleq(
        "const int values[3] = [1, 2, 3]; "
        "consteval function int sum(int items[3]) { "
        "  return items[0] + items[1] + items[2]; "
        "} const int TOTAL = sum(values); output int answer; answer = TOTAL; present();");
    tt::expect(bool(aggregate), "fixed aggregate constant passes by value into Consteval");
}

void consteval_deterministic_image() {
    constexpr std::string_view source =
        "consteval function int[3] make() { "
        "  int table[3]; table[0] = 7; table[1] = 8; table[2] = 9; return table; "
        "} const int values[3] = make(); "
        "output int answer; answer = values[1]; present();";
    const auto first = subleq::tests::fixtures::compile_subleq(source);
    const auto second = subleq::tests::fixtures::compile_subleq(source);
    tt::expect(first && second, "CE-011 compiles identical source twice through the public pipeline");
    if (!first || !second) return;
    facio::compiler::adapters::NlohmannProgramImageWriter writer;
    std::ostringstream first_output;
    std::ostringstream second_output;
    const auto a = writer.write(*first, first_output);
    const auto b = writer.write(*second, second_output);
    tt::expect(a && b && first_output.str() == second_output.str(),
               "CE-011 produces byte-identical Program Images for identical consteval inputs");
}

void public_type_cycles() {
    const auto self = subleq::tests::fixtures::compile_subleq("struct A { A child; };");
    tt::expect(!self && self.error().code == facio::compiler::CompileError::recursive_type,
               "direct by-value self field is a recursive-type error");
    const std::string four_source =
        "struct A { B child; }; struct B { C child; }; "
        "struct C { D child; }; struct D { A child; };";
    const auto four = subleq::tests::fixtures::compile_subleq(four_source);
    tt::expect(!four && four.error().code == facio::compiler::CompileError::recursive_type,
               "four forward struct fields close a type cycle");
    if (!four) {
        const auto error = four.error();
        const auto& path = error.cycles;
        tt::expect(path.size() == 1 && path[0].steps.size() == 4,
                   "four-node cycle has four real source edges");
        if (path.size() == 1 && path[0].steps.size() == 4) {
            const auto& steps = path[0].steps;
            tt::expect(steps[0].from == "A" && steps[0].to == "B" &&
                       steps[1].from == "B" && steps[1].to == "C" &&
                       steps[2].from == "C" && steps[2].to == "D" &&
                       steps[3].from == "D" && steps[3].to == "A",
                       "witness follows A to B to C to D to A");
            tt::expect(error.origin.begin == steps[3].source.begin &&
                       error.origin.end == steps[3].source.end &&
                       four_source.substr(error.origin.begin, 1) == "A",
                       "primary origin is the field type that closes the witness");
            constexpr std::array<std::string_view, 4> types{"B", "C", "D", "A"};
            for (std::size_t index = 0; index < steps.size(); ++index)
                tt::expect(four_source.substr(steps[index].source.begin,
                    steps[index].source.end - steps[index].source.begin) == types[index],
                    "each type dependency retains its actual field type span");
        }
    }
    const auto array = subleq::tests::fixtures::compile_subleq(
        "struct A { B child[2]; }; struct B { A child; };");
    tt::expect(!array && array.error().code == facio::compiler::CompileError::recursive_type,
               "fixed-array field contributes a by-value type edge");
}

void public_type_diamond() {
    const auto result = subleq::tests::fixtures::compile_subleq(
        "struct A { B left; C right; }; struct B { D child; }; "
        "struct C { D child; }; struct D { int value; };");
    tt::expect(result.has_value(), "forward nominal type diamond has no cycle");
}

void public_call_cycles() {
    const std::string source =
        "procedure A() { B(); } procedure B() { C(); } "
        "procedure C() { D(); } procedure D() { A(); }";
    const auto result = subleq::tests::fixtures::compile_subleq(source);
    tt::expect(!result && result.error().code == facio::compiler::CompileError::recursive_call,
               "unused four-procedure source cycle is rejected");
    if (!result) {
        const auto error = result.error();
        tt::expect(error.cycles.size() == 1 && error.cycles[0].steps.size() == 4,
                   "four-call source cycle carries four real sites");
        if (error.cycles.size() == 1 && error.cycles[0].steps.size() == 4) {
            const auto& steps = error.cycles[0].steps;
            tt::expect(steps[0].from == "A" && steps[1].from == "B" &&
                       steps[2].from == "C" && steps[3].from == "D" &&
                       steps[3].to == "A" &&
                       error.origin.begin == steps[3].source.begin &&
                       source.substr(error.origin.begin, 4) == "A();",
                       "primary call origin closes A to B to C to D to A");
            constexpr std::array<std::string_view, 4> calls{"B();", "C();", "D();", "A();"};
            for (std::size_t index = 0; index < steps.size(); ++index)
                tt::expect(source.substr(steps[index].source.begin,
                    steps[index].source.end - steps[index].source.begin) == calls[index],
                    "each call dependency retains its actual call-site span");
        }
    }
    const auto hidden = subleq::tests::fixtures::compile_subleq(
        "procedure A() { if (false) { A(); } }");
    tt::expect(!hidden && hidden.error().code ==
               facio::compiler::CompileError::recursive_call &&
               hidden.error().cycles.size() == 1,
               "constant-false branch does not erase source recursion");
    const auto functions = subleq::tests::fixtures::compile_subleq(
        "consteval function int A() { return B(); } "
        "consteval function int B() { return A(); }");
    tt::expect(!functions && functions.error().code ==
               facio::compiler::CompileError::recursive_call &&
               functions.error().cycles.size() == 1,
               "unused compile-time functions share the call-cycle rule");
}

void public_call_graph_boundaries() {
    const auto disconnected = subleq::tests::fixtures::compile_subleq(
        "procedure A() { B(); } procedure B() { A(); } "
        "procedure C() { D(); } procedure D() { C(); }");
    tt::expect(!disconnected && disconnected.error().code ==
               facio::compiler::CompileError::recursive_call &&
               disconnected.error().cycles.size() == 2,
               "two unused cyclic groups have separate witnesses");
    const auto nested = subleq::tests::fixtures::compile_subleq(
        "consteval function int A(int x) { return x; } "
        "consteval function int B() { return A(C()); } "
        "consteval function int C() { return B(); }");
    tt::expect(!nested && nested.error().code ==
               facio::compiler::CompileError::recursive_call &&
               nested.error().cycles.size() == 1 &&
               nested.error().cycles[0].steps.size() == 2,
               "nested argument call is retained as a dependency edge");
    const auto diamond = subleq::tests::fixtures::compile_subleq(
        "procedure Leaf() { } procedure B() { Leaf(); Leaf(); } "
        "procedure C() { Leaf(); } "
        "procedure A() { bool once = true; if (true) { B(); } else { C(); } "
        "while (once) { Leaf(); once = false; } }");
    tt::expect(diamond.has_value(),
               "diamond, repeated leaf calls and loop body without back-call are legal");
}

void public_acyclic_optimization_boundary() {
    const std::string source =
        "procedure A() { if (false) { B(); } } "
        "procedure B() { A(); }";
    const auto optimized = subleq::tests::fixtures::compile_subleq(source);
    const auto unoptimized = subleq::tests::fixtures::compile_subleq(source, {false});
    tt::expect(!optimized && !unoptimized &&
               optimized.error().code == facio::compiler::CompileError::recursive_call &&
               unoptimized.error().code == facio::compiler::CompileError::recursive_call,
               "constant-false call cycle fails with Mid IR optimization on and off");
    if (!optimized || !unoptimized) {
        tt::expect(!optimized && !unoptimized &&
                   optimized.error().cycles.size() == unoptimized.error().cycles.size() &&
                   optimized.error().origin.begin == unoptimized.error().origin.begin,
                   "optimization choice cannot erase or move the source cycle witness");
    }
}

void public_cycle_component_boundaries() {
    const auto types = subleq::tests::fixtures::compile_subleq(
        "struct A { A self; }; struct B { B self; };");
    tt::expect(!types && types.error().code ==
               facio::compiler::CompileError::recursive_type &&
               types.error().cycles.size() == 2,
               "two unused recursive type groups each retain a witness");
    const auto overlapping = subleq::tests::fixtures::compile_subleq(
        "procedure A() { B(); C(); } procedure B() { A(); } "
        "procedure C() { A(); }");
    tt::expect(!overlapping && overlapping.error().code ==
               facio::compiler::CompileError::recursive_call &&
               overlapping.error().cycles.size() == 1,
               "overlapping loops in one SCC produce one real closed witness");
    const auto context = subleq::tests::fixtures::compile_subleq(
        "procedure Entry() { A(); } procedure A() { B(); } "
        "procedure B() { A(); Leaf(); } procedure Leaf() { }");
    tt::expect(!context && context.error().code ==
               facio::compiler::CompileError::recursive_call &&
               context.error().cycles.size() == 1,
               "caller and leaf outside the cyclic group do not hide recursion");
    if (!context) {
        const auto error = context.error();
        if (error.cycles.size() != 1) return;
        const auto& path = error.cycles[0].steps;
        tt::expect(!path.empty() &&
                   std::ranges::all_of(path, [](const auto& edge) {
                       return edge.from != "Entry" && edge.to != "Entry" &&
                              edge.from != "Leaf" && edge.to != "Leaf";
                   }),
                   "reported closed path excludes noncyclic caller and leaf");
    }
}

void public_nominal_matrix_types() {
    constexpr std::string_view types =
        "struct Matrix2 { int a; int b; int c; int d; }; "
        "struct FibPower { int next; int current; int previous; }; ";
    const auto assignment = subleq::tests::fixtures::compile_subleq(
        std::string(types) + "Matrix2 matrix; FibPower power; matrix = power;");
    tt::expect(!assignment && assignment.error().code ==
               facio::compiler::CompileError::type_mismatch,
               "Matrix2 cannot receive FibPower by direct assignment");
    const auto argument = subleq::tests::fixtures::compile_subleq(
        std::string(types) +
        "Matrix2 matrix; procedure consume(FibPower power) { } consume(matrix);");
    tt::expect(!argument && argument.error().code ==
               facio::compiler::CompileError::type_mismatch,
               "Matrix2 cannot bind to a FibPower by-value parameter");
    const auto literal = subleq::tests::fixtures::compile_subleq(
        std::string(types) +
        "FibPower power = FibPower { next: 2, current: 0, previous: 2 };");
    tt::expect(literal.has_value(),
               "public FibPower literal remains constructible under option A");
}

void public_long_declaration_chains() {
    constexpr int length = 128;
    std::string types;
    std::string closed_types;
    std::string calls;
    std::string closed_calls;
    for (int index = 0; index < length; ++index) {
        const auto type_head = "struct T" + std::to_string(index) + " { ";
        types += type_head;
        closed_types += type_head;
        const auto next_type = index + 1 < length
            ? "T" + std::to_string(index + 1) + " child; }; "
            : "int value; }; ";
        types += next_type;
        closed_types += index + 1 < length
            ? next_type : "T0 child; }; ";
        const auto call_head = "procedure P" + std::to_string(index) + "() { ";
        calls += call_head;
        closed_calls += call_head;
        if (index + 1 < length)
            calls += "P" + std::to_string(index + 1) + "(); ";
        closed_calls += index + 1 < length
            ? "P" + std::to_string(index + 1) + "(); " : "P0(); ";
        calls += "} ";
        closed_calls += "} ";
    }
    tt::expect(subleq::tests::fixtures::compile_subleq(types).has_value(),
               "long legal forward type chain reaches later stages");
    tt::expect(subleq::tests::fixtures::compile_subleq(calls).has_value(),
               "long legal helper call chain reaches later stages");
    const auto type_cycle = subleq::tests::fixtures::compile_subleq(closed_types);
    tt::expect(!type_cycle && type_cycle.error().code ==
               facio::compiler::CompileError::recursive_type &&
               type_cycle.error().cycles.size() == 1 &&
               type_cycle.error().cycles[0].steps.size() == length,
               "closing a long type chain is rejected with every field edge");
    const auto call_cycle = subleq::tests::fixtures::compile_subleq(closed_calls);
    tt::expect(!call_cycle && call_cycle.error().code ==
               facio::compiler::CompileError::recursive_call &&
               call_cycle.error().cycles.size() == 1 &&
               call_cycle.error().cycles[0].steps.size() == length,
               "closing a long call chain is rejected without host recursion");
    calls += "procedure End() { P0(); }";
    const auto caller = subleq::tests::fixtures::compile_subleq("procedure Entry() { End(); } " + calls);
    tt::expect(caller.has_value(),
               "caller reaching a long acyclic helper chain remains legal");
}
} // namespace tests

template<>
struct jh::test::tiny_test::test<"public control program">
    : jh::test::tiny_test::test_definition<"public control program", &tests::control_program> {};
template<>
struct jh::test::tiny_test::test<"public source errors">
    : jh::test::tiny_test::test_definition<"public source errors", &tests::source_errors> {};
template<>
struct jh::test::tiny_test::test<"public natural end">
    : jh::test::tiny_test::test_definition<"public natural end", &tests::natural_end> {};
template<>
struct jh::test::tiny_test::test<"public full lowering and JSON">
    : jh::test::tiny_test::test_definition<"public full lowering and JSON", &tests::public_full_lowering_and_json> {};
template<>
struct jh::test::tiny_test::test<"public dynamic failure source">
    : jh::test::tiny_test::test_definition<"public dynamic failure source", &tests::dynamic_failure_keeps_source_site> {};
template<>
struct jh::test::tiny_test::test<"public aggregate and dynamic index">
    : jh::test::tiny_test::test_definition<"public aggregate and dynamic index", &tests::public_aggregate_and_dynamic_index> {};
template<>
struct jh::test::tiny_test::test<"public procedure and control">
    : jh::test::tiny_test::test_definition<"public procedure and control", &tests::public_procedure_and_control> {};
template<>
struct jh::test::tiny_test::test<"public value construction">
    : jh::test::tiny_test::test_definition<"public value construction", &tests::public_value_construction> {};
template<>
struct jh::test::tiny_test::test<"public atomic assignments">
    : jh::test::tiny_test::test_definition<"public atomic assignments", &tests::public_atomic_assignments> {};
template<>
struct jh::test::tiny_test::test<"public semantic rejections">
    : jh::test::tiny_test::test_definition<"public semantic rejections", &tests::public_semantic_rejections> {};
template<>
struct jh::test::tiny_test::test<"aggregate motion public compilation">
    : jh::test::tiny_test::test_definition<"aggregate motion public compilation", &tests::aggregate_motion_source> {};
template<>
struct jh::test::tiny_test::test<"Breakout shape public compilation">
    : jh::test::tiny_test::test_definition<"Breakout shape public compilation", &tests::breakout_shape_source> {};
template<>
struct jh::test::tiny_test::test<"public boolean and arithmetic">
    : jh::test::tiny_test::test_definition<"public boolean and arithmetic", &tests::public_boolean_and_arithmetic_operators> {};
template<>
struct jh::test::tiny_test::test<"public loop exits">
    : jh::test::tiny_test::test_definition<"public loop exits", &tests::public_loop_exits> {};
template<>
struct jh::test::tiny_test::test<"public explicit return">
    : jh::test::tiny_test::test_definition<"public explicit return", &tests::public_explicit_return> {};
template<>
struct jh::test::tiny_test::test<"public boolean grouped value">
    : jh::test::tiny_test::test_definition<"public boolean grouped value", &tests::public_boolean_and_grouped_value> {};
template<>
struct jh::test::tiny_test::test<"public host fixed array">
    : jh::test::tiny_test::test_definition<"public host fixed array", &tests::public_host_fixed_array> {};
template<>
struct jh::test::tiny_test::test<"static aggregate constant">
    : jh::test::tiny_test::test_definition<"static aggregate constant", &tests::static_aggregate_constant> {};
template<>
struct jh::test::tiny_test::test<"consteval materialized array">
    : jh::test::tiny_test::test_definition<"consteval materialized array", &tests::consteval_materialized_array> {};
template<>
struct jh::test::tiny_test::test<"consteval public errors">
    : jh::test::tiny_test::test_definition<"consteval public errors", &tests::consteval_public_errors> {};
template<>
struct jh::test::tiny_test::test<"consteval scalar argument">
    : jh::test::tiny_test::test_definition<"consteval scalar argument", &tests::consteval_scalar_argument> {};
template<>
struct jh::test::tiny_test::test<"consteval argument forms">
    : jh::test::tiny_test::test_definition<"consteval argument forms", &tests::consteval_dependency_and_aggregate_arguments> {};
template<>
struct jh::test::tiny_test::test<"consteval deterministic image">
    : jh::test::tiny_test::test_definition<"consteval deterministic image", &tests::consteval_deterministic_image> {};
template<>
struct jh::test::tiny_test::test<"public type cycles">
    : jh::test::tiny_test::test_definition<"public type cycles", &tests::public_type_cycles> {};
template<>
struct jh::test::tiny_test::test<"public type diamond">
    : jh::test::tiny_test::test_definition<"public type diamond", &tests::public_type_diamond> {};
template<>
struct jh::test::tiny_test::test<"public call cycles">
    : jh::test::tiny_test::test_definition<"public call cycles", &tests::public_call_cycles> {};
template<>
struct jh::test::tiny_test::test<"public call graph boundaries">
    : jh::test::tiny_test::test_definition<"public call graph boundaries", &tests::public_call_graph_boundaries> {};
template<>
struct jh::test::tiny_test::test<"public optimization cycle boundary">
    : jh::test::tiny_test::test_definition<"public optimization cycle boundary", &tests::public_acyclic_optimization_boundary> {};
template<>
struct jh::test::tiny_test::test<"public cyclic components">
    : jh::test::tiny_test::test_definition<"public cyclic components", &tests::public_cycle_component_boundaries> {};
template<>
struct jh::test::tiny_test::test<"public nominal matrix types">
    : jh::test::tiny_test::test_definition<"public nominal matrix types", &tests::public_nominal_matrix_types> {};
template<>
struct jh::test::tiny_test::test<"public long declaration chains">
    : jh::test::tiny_test::test_definition<"public long declaration chains", &tests::public_long_declaration_chains> {};
template<>
struct jh::test::tiny_test::session<"compiler pipeline">
    : jh::test::tiny_test::session_definition<
          "compiler pipeline",
          jh::test::tiny_test::test<"public control program">,
          jh::test::tiny_test::test<"public source errors">,
          jh::test::tiny_test::test<"public natural end">,
          jh::test::tiny_test::test<"public full lowering and JSON">,
          jh::test::tiny_test::test<"public dynamic failure source">,
          jh::test::tiny_test::test<"public aggregate and dynamic index">,
          jh::test::tiny_test::test<"public procedure and control">,
          jh::test::tiny_test::test<"public value construction">,
          jh::test::tiny_test::test<"public atomic assignments">,
          jh::test::tiny_test::test<"public semantic rejections">,
          jh::test::tiny_test::test<"aggregate motion public compilation">,
          jh::test::tiny_test::test<"Breakout shape public compilation">,
          jh::test::tiny_test::test<"public boolean and arithmetic">,
          jh::test::tiny_test::test<"public loop exits">,
          jh::test::tiny_test::test<"public explicit return">,
          jh::test::tiny_test::test<"public boolean grouped value">,
          jh::test::tiny_test::test<"public host fixed array">,
          jh::test::tiny_test::test<"static aggregate constant">,
          jh::test::tiny_test::test<"consteval materialized array">,
          jh::test::tiny_test::test<"consteval public errors">,
          jh::test::tiny_test::test<"consteval scalar argument">,
          jh::test::tiny_test::test<"consteval argument forms">,
          jh::test::tiny_test::test<"consteval deterministic image">,
          jh::test::tiny_test::test<"public type cycles">,
          jh::test::tiny_test::test<"public type diamond">,
          jh::test::tiny_test::test<"public call cycles">,
          jh::test::tiny_test::test<"public call graph boundaries">,
          jh::test::tiny_test::test<"public optimization cycle boundary">,
          jh::test::tiny_test::test<"public cyclic components">,
          jh::test::tiny_test::test<"public nominal matrix types">,
          jh::test::tiny_test::test<"public long declaration chains">> {};

namespace tests {
[[maybe_unused]] const tt::session<"compiler pipeline"> registered_compiler_pipeline{};
}
