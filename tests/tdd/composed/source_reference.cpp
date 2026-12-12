#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>
#include "reference/source_evaluator.hpp"
#include "adapters/flex_bison/flex_scanner.hpp"
#include "adapters/flex_bison/bison_parser.hpp"
#include "implementations/semantic_ast/builder.hpp"
#include "implementations/ir_generation/generator.hpp"
#include "implementations/lowering/mid_lowering.hpp"
#include "implementations/lowering/mid_executor.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace r = subleq::tests::reference;
using facio::compiler::implementations::MidExecutor;
using facio::compiler::implementations::MidExecutionError;
using facio::compiler::implementations::MidExecutionState;

struct Both { r::SourceEvaluator source; MidExecutor middle; };

std::optional<Both> load(std::string_view text) {
    const std::string source(text);
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    if (!tokens) return std::nullopt;
    auto parsed = facio::compiler::adapters::BisonParser{}.parse(*tokens);
    if (!parsed) return std::nullopt;
    auto typed = facio::compiler::implementations::SemanticAstBuilder{}.build(std::move(*parsed));
    if (!typed) return std::nullopt;
    auto independent = r::SourceEvaluator::load(facio::compiler::domain::semantic_ast::Program{*typed});
    if (!independent) return std::nullopt;
    auto high = facio::compiler::implementations::HighIrGenerator{}.generate(*typed);
    if (!high) return std::nullopt;
    auto mid = facio::compiler::implementations::MidLowering{}.lower(std::move(*high));
    if (!mid) return std::nullopt;
    auto machine = MidExecutor::load(std::move(*mid));
    if (!machine) return std::nullopt;
    return Both{std::move(*independent), std::move(*machine)};
}

void arithmetic_oracle() {
    auto both = load("output int x; x = -7 / 3; present();");
    tt::expect(bool(both), "arithmetic program loads in both independent paths");
    if (!both) return;
    auto source = both->source.run(1000);
    auto middle = both->middle.run(1000);
    tt::expect(source && *source == r::State::presented &&
               middle && *middle == MidExecutionState::presented,
               "both publish first frame");
    tt::expect(both->source.last_snapshot().outputs.size() == 1 &&
               both->middle.last_snapshot().outputs.size() == 1 &&
               both->source.last_snapshot().outputs[0].second.scalar == -2 &&
               both->middle.last_snapshot().outputs[0].second.scalar == -2,
               "hand oracle -7/3 == -2 matches both implementations");
}

void int32_boundary_oracle() {
    auto both = load("struct Boundary { int a; int b; int c; int d; int e; }; "
        "output Boundary result; "
        "result.a = 2147483647 + 1; result.b = -(-2147483648); "
        "result.c = -2147483648 / -1; result.d = -2147483648 % -1; "
        "result.e = -7 % 3; present();");
    tt::expect(bool(both), "Int32 boundary program loads independently");
    if (!both) return;
    auto source = both->source.run(1000);
    auto middle = both->middle.run(1000);
    tt::expect(source && *source == r::State::presented &&
               middle && *middle == MidExecutionState::presented,
               "both publish Int32 boundary frame");
    constexpr std::int32_t expected[]{-2147483647 - 1, -2147483647 - 1,
                                      -2147483647 - 1, 0, -1};
    const auto& left = both->source.last_snapshot().outputs;
    const auto& right = both->middle.last_snapshot().outputs;
    tt::expect(left.size() == 1 && right.size() == 1 &&
               left[0].second.fields.size() == 5 && right[0].second.fields.size() == 5,
               "one complete boundary root contains five fields");
    if (left.size() != 1 || right.size() != 1 ||
        left[0].second.fields.size() != 5 || right[0].second.fields.size() != 5) return;
    for (std::size_t i = 0; i < 5; ++i)
        tt::expect(left[0].second.fields[i].second.scalar == expected[i] &&
                   right[0].second.fields[i].second.scalar == expected[i],
                   "both implementations match hand-computed Int32 result");
}

void projection_fault_oracle() {
    auto projection = load("struct Pair { int x; int y; }; output int result; int divisor; "
        "result = Pair { x: 3, y: 1 / divisor }.x;");
    tt::expect(bool(projection), "projection program loads independently");
    if (projection) {
        auto source = projection->source.run(1000);
        auto middle = projection->middle.run(1000);
        tt::expect(!source && source.error() == r::Error::divide_by_zero &&
                   !middle && middle.error() == MidExecutionError::division_by_zero &&
                   projection->source.storage()[0].scalar == 0 &&
                   projection->middle.storage()[0].scalar == 0,
                   "projection hand oracle is first divide-by-zero, no target write");
    }
}

void overlap_before_rhs_oracle() {
    auto overlap = load("struct Inputs { int i; int j; int divisor; }; "
        "input Inputs inputs; output int data[2]; "
        "(data[inputs.i], data[inputs.j]) = (1, 1 / inputs.divisor);");
    tt::expect(bool(overlap), "overlap program loads independently");
    if (!overlap) return;
    auto source = overlap->source.run(1000);
    auto middle = overlap->middle.run(1000);
    tt::expect(!source && source.error() == r::Error::overlap &&
               !middle && middle.error() == MidExecutionError::target_overlap &&
               overlap->source.storage()[1].elements[0].scalar == 0 &&
               overlap->middle.storage()[1].elements[0].scalar == 0,
               "overlap hand oracle is overlap before right-side division");
}

void short_circuit_oracle() {
    auto both = load("struct Pair { int x; int y; }; input int divisor; bool result; "
        "result = Pair { x: 0, y: 1 / divisor }.x && (1 / 0); present();");
    tt::expect(bool(both), "short-circuit program loads independently");
    if (!both) return;
    auto red_source = both->source.run(1000);
    auto red_middle = both->middle.run(1000);
    tt::expect(!red_source && red_source.error() == r::Error::divide_by_zero &&
               !red_middle && red_middle.error() == MidExecutionError::division_by_zero,
               "short-circuit left construction trap survives in both paths");
    auto safe = load("struct Pair { int x; int y; }; input int divisor; bool result; "
        "result = Pair { x: 0, y: 1 / divisor }.x && (1 / 0); present();");
    if (!safe) { tt::expect(false, "short-circuit safe source loads"); return; }
    tt::expect(bool(safe->source.submit_inputs({{0, r::Value{0, 1}}})) &&
               bool(safe->middle.submit_input(0, facio::compiler::implementations::MidValue{0, 1})),
               "same safe divisor submitted");
    auto green_source = safe->source.run(1000);
    auto green_middle = safe->middle.run(1000);
    tt::expect(green_source && *green_source == r::State::presented &&
               green_middle && *green_middle == MidExecutionState::presented &&
               safe->source.storage()[1].scalar == 0 && safe->middle.storage()[1].scalar == 0,
               "short-circuit normal false skips right trap in both paths");
}

void assignment_atomicity_oracle() {
    auto atomic = load("struct Result { int x; int y; }; output Result result; int divisor; "
        "result.x = 1; (result.x,result.y) = (2, 1 / divisor);");
    tt::expect(bool(atomic), "assignment atomicity program loads independently");
    if (atomic) {
        auto source = atomic->source.run(1000);
        auto middle = atomic->middle.run(1000);
        tt::expect(!source && source.error() == r::Error::divide_by_zero &&
                   !middle && middle.error() == MidExecutionError::division_by_zero &&
                   atomic->source.storage()[0].fields[0].second.scalar == 1 &&
                   atomic->middle.storage()[0].fields[0].second.scalar == 1 &&
                   atomic->source.storage()[0].fields[1].second.scalar == 0 &&
                   atomic->middle.storage()[0].fields[1].second.scalar == 0,
                   "assignment atomicity hand oracle keeps earlier x=1, rejects partial current write");
    }
}

void repeat_snapshot_oracle() {
    auto repeated = load("output int a[3]; a = [1,2,3]; a = [a[0] + 1; 3]; present();");
    tt::expect(bool(repeated), "snapshot program loads independently");
    if (!repeated) return;
    auto source = repeated->source.run(1000);
    auto middle = repeated->middle.run(1000);
    tt::expect(source && *source == r::State::presented &&
               middle && *middle == MidExecutionState::presented,
               "snapshot both publish");
    const auto& left = repeated->source.last_snapshot().outputs[0].second.elements;
    const auto& right = repeated->middle.last_snapshot().outputs[0].second.elements;
    tt::expect(left.size() == 3 && right.size() == 3 &&
               left[0].scalar == 2 && left[1].scalar == 2 && left[2].scalar == 2 &&
               right[0].scalar == 2 && right[1].scalar == 2 && right[2].scalar == 2,
               "snapshot hand oracle is [2,2,2] on both paths");
}

void unpack_snapshot_oracle() {
    auto swap = load("struct Pair { int x; int y; }; output Pair p; "
        "p = Pair { x: 1, y: 2 }; unpack { x:p.y, y:p.x } = p; present();");
    if (!swap) { tt::expect(false, "snapshot unpack source loads independently"); return; }
    auto swapped_source = swap->source.run(1000);
    auto swapped_middle = swap->middle.run(1000);
    const auto& source_fields = swap->source.last_snapshot().outputs[0].second.fields;
    const auto& middle_fields = swap->middle.last_snapshot().outputs[0].second.fields;
    tt::expect(swapped_source && *swapped_source == r::State::presented &&
               swapped_middle && *swapped_middle == MidExecutionState::presented &&
               source_fields.size() == 2 && middle_fields.size() == 2 &&
               source_fields[0].second.scalar == 2 && source_fields[1].second.scalar == 1 &&
               middle_fields[0].second.scalar == 2 && middle_fields[1].second.scalar == 1,
               "snapshot hand oracle swaps fields through one old-value snapshot");
}

void procedure_lifetime_oracle() {
    auto lifecycle = load("output int x; procedure f() { int local = 0; local += 1; "
        "present(); local += 1; x = local; } f(); f(); halt();");
    tt::expect(bool(lifecycle), "procedure lifecycle program loads independently");
    if (lifecycle) {
        auto first_source = lifecycle->source.run(1000);
        auto first_mid = lifecycle->middle.run(1000);
        auto second_source = lifecycle->source.run(1000);
        auto second_mid = lifecycle->middle.run(1000);
        tt::expect(first_source && *first_source == r::State::presented &&
                   first_mid && *first_mid == MidExecutionState::presented &&
                   second_source && *second_source == r::State::presented &&
                   second_mid && *second_mid == MidExecutionState::presented &&
                   lifecycle->source.last_snapshot().outputs[0].second.scalar == 2 &&
                   lifecycle->middle.last_snapshot().outputs[0].second.scalar == 2,
                   "procedure lifecycle hand oracle keeps local after resume, resets on next call");
    }
}

void dynamic_bounds_oracle() {
    auto bounds = load("input int i; output int data[2]; data[i] = 1;");
    tt::expect(bool(bounds), "dynamic index program loads independently");
    if (!bounds) return;
    tt::expect(bool(bounds->source.submit_inputs({{0, r::Value{0, 2}}})) &&
               bool(bounds->middle.submit_input(0, facio::compiler::implementations::MidValue{0, 2})),
               "same out-of-range input submitted to both paths");
    auto source = bounds->source.run(1000);
    auto middle = bounds->middle.run(1000);
    tt::expect(!source && source.error() == r::Error::bounds &&
               !middle && middle.error() == MidExecutionError::array_bounds,
               "dynamic index hand oracle is array-specific bounds trap");
}

void distinct_field_paths_oracle() {
    auto paths = load("struct Pair { int x; int y; }; input int i; output Pair data[1]; "
        "(data[i].x, data[i].y) = (1,2); present();");
    if (!paths) { tt::expect(false, "dynamic index record path source loads independently"); return; }
    auto source_path = paths->source.run(1000);
    auto middle_path = paths->middle.run(1000);
    const auto& source_array = paths->source.last_snapshot().outputs[0].second.elements;
    const auto& middle_array = paths->middle.last_snapshot().outputs[0].second.elements;
    tt::expect(source_path && *source_path == r::State::presented &&
               middle_path && *middle_path == MidExecutionState::presented &&
               source_array.size() == 1 && middle_array.size() == 1 &&
               source_array[0].fields[0].second.scalar == 1 &&
               source_array[0].fields[1].second.scalar == 2 &&
               middle_array[0].fields[0].second.scalar == 1 &&
               middle_array[0].fields[1].second.scalar == 2,
               "dynamic index hand oracle permits distinct fields in the same array element");
}

void input_version_oracle() {
    auto versions = load("input int direction; output int x; "
        "x = direction; yield(); x = direction; present(); x = direction; present();");
    tt::expect(bool(versions), "input protocol program loads independently");
    if (versions) {
        tt::expect(bool(versions->source.submit_inputs({{0, r::Value{0, 1}}})) &&
                   bool(versions->middle.submit_input(0, facio::compiler::implementations::MidValue{0, 1})),
                   "first complete input version submitted");
        auto s1 = versions->source.run(1000);
        auto m1 = versions->middle.run(1000);
        tt::expect(s1 && *s1 == r::State::yielded && m1 && *m1 == MidExecutionState::yielded,
                   "both yield without relatching");
        tt::expect(bool(versions->source.submit_inputs({{0, r::Value{0, 2}}})) &&
                   bool(versions->middle.submit_input(0, facio::compiler::implementations::MidValue{0, 2})),
                   "second complete input version submitted");
        auto s2 = versions->source.run(1000);
        auto m2 = versions->middle.run(1000);
        tt::expect(s2 && *s2 == r::State::presented && m2 && *m2 == MidExecutionState::presented &&
                   versions->source.last_snapshot().outputs[0].second.scalar == 1 &&
                   versions->middle.last_snapshot().outputs[0].second.scalar == 1,
                   "first frame still uses pre-yield input");
        auto s3 = versions->source.run(1000);
        auto m3 = versions->middle.run(1000);
        tt::expect(s3 && *s3 == r::State::presented && m3 && *m3 == MidExecutionState::presented &&
                   versions->source.last_snapshot().outputs[0].second.scalar == 2 &&
                   versions->middle.last_snapshot().outputs[0].second.scalar == 2,
                   "second frame uses latest version after present boundary");
    }
}

void loop_local_reentry_oracle() {
    auto loop = load("output int sum; int i; while (i < 3) { int local = 0; "
        "local += 1; sum += local; i += 1; } present();");
    tt::expect(bool(loop), "loop-local program loads independently");
    if (!loop) return;
    auto source = loop->source.run(1000);
    auto middle = loop->middle.run(1000);
    tt::expect(source && *source == r::State::presented &&
               middle && *middle == MidExecutionState::presented &&
               loop->source.last_snapshot().outputs[0].second.scalar == 3 &&
               loop->middle.last_snapshot().outputs[0].second.scalar == 3,
               "loop body local is reset on each dynamic re-entry");
}
}

template<> struct jh::test::tiny_test::test<"source arithmetic oracle">
    : jh::test::tiny_test::test_definition<"source arithmetic oracle", &tests::arithmetic_oracle> {};
template<> struct jh::test::tiny_test::test<"source Int32 boundaries">
    : jh::test::tiny_test::test_definition<"source Int32 boundaries", &tests::int32_boundary_oracle> {};
template<> struct jh::test::tiny_test::test<"source projection fault oracle">
    : jh::test::tiny_test::test_definition<"source projection fault oracle", &tests::projection_fault_oracle> {};
template<> struct jh::test::tiny_test::test<"source overlap before RHS oracle">
    : jh::test::tiny_test::test_definition<"source overlap before RHS oracle", &tests::overlap_before_rhs_oracle> {};
template<> struct jh::test::tiny_test::test<"source short-circuit oracle">
    : jh::test::tiny_test::test_definition<"source short-circuit oracle", &tests::short_circuit_oracle> {};
template<> struct jh::test::tiny_test::test<"source assignment atomicity oracle">
    : jh::test::tiny_test::test_definition<"source assignment atomicity oracle", &tests::assignment_atomicity_oracle> {};
template<> struct jh::test::tiny_test::test<"source repeat snapshot oracle">
    : jh::test::tiny_test::test_definition<"source repeat snapshot oracle", &tests::repeat_snapshot_oracle> {};
template<> struct jh::test::tiny_test::test<"source unpack snapshot oracle">
    : jh::test::tiny_test::test_definition<"source unpack snapshot oracle", &tests::unpack_snapshot_oracle> {};
template<> struct jh::test::tiny_test::test<"source procedure lifetime oracle">
    : jh::test::tiny_test::test_definition<"source procedure lifetime oracle", &tests::procedure_lifetime_oracle> {};
template<> struct jh::test::tiny_test::test<"source dynamic bounds oracle">
    : jh::test::tiny_test::test_definition<"source dynamic bounds oracle", &tests::dynamic_bounds_oracle> {};
template<> struct jh::test::tiny_test::test<"source distinct field paths oracle">
    : jh::test::tiny_test::test_definition<"source distinct field paths oracle", &tests::distinct_field_paths_oracle> {};
template<> struct jh::test::tiny_test::test<"source input version oracle">
    : jh::test::tiny_test::test_definition<"source input version oracle", &tests::input_version_oracle> {};
template<> struct jh::test::tiny_test::test<"source loop local reentry oracle">
    : jh::test::tiny_test::test_definition<"source loop local reentry oracle", &tests::loop_local_reentry_oracle> {};
template<> struct jh::test::tiny_test::session<"source reference composed"> :
    jh::test::tiny_test::session_definition<"source reference composed",
        jh::test::tiny_test::test<"source arithmetic oracle">,
        jh::test::tiny_test::test<"source Int32 boundaries">,
        jh::test::tiny_test::test<"source projection fault oracle">,
        jh::test::tiny_test::test<"source overlap before RHS oracle">,
        jh::test::tiny_test::test<"source short-circuit oracle">,
        jh::test::tiny_test::test<"source assignment atomicity oracle">,
        jh::test::tiny_test::test<"source repeat snapshot oracle">,
        jh::test::tiny_test::test<"source unpack snapshot oracle">,
        jh::test::tiny_test::test<"source procedure lifetime oracle">,
        jh::test::tiny_test::test<"source dynamic bounds oracle">,
        jh::test::tiny_test::test<"source distinct field paths oracle">,
        jh::test::tiny_test::test<"source input version oracle">,
        jh::test::tiny_test::test<"source loop local reentry oracle">> {};
namespace tests { [[maybe_unused]] const tt::session<"source reference composed"> registered{}; }
