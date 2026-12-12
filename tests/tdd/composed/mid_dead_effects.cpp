#define TINY_TEST_MAIN
#include "../support/mid_fixture.hpp"

namespace tests {
namespace tt = jh::test::tiny_test;
namespace h = facio::compiler::domain::typed_ir;
namespace m = facio::compiler::domain::mid_ir;

[[nodiscard]] auto inspect(std::string_view name) { return fixture::inspect(name, std::filesystem::path{FACIO_DEAD_EFFECT_FIXTURES}); }
[[nodiscard]] auto compile_case(std::string_view name) { return fixture::compile_case(name, std::filesystem::path{FACIO_DEAD_EFFECT_FIXTURES}); }

void dead_add() {
    const auto observed = inspect("dead-add");
    if (observed) tt::expect(!observed->store_x && !observed->divrem,
                             "dead addition and store disappear");
}
void dead_div() {
    const auto observed = inspect("dead-div");
    if (observed) tt::expect(!observed->store_x && !observed->divrem,
                             "known nonzero dead division and store disappear");
}
void dead_dynamic() {
    const auto observed = inspect("dead-dynamic");
    if (observed) tt::expect(observed->divrem,
                             "dynamic division retains the possible fault");
}
void dead_index() {
    const auto observed = inspect("dead-index");
    if (observed) tt::expect(observed->projection,
                             "dynamic index retains the possible bounds fault");
}
void ordered_first_fault_origin() {
    constexpr std::string_view source =
        "input int sample; output int result; int a[1]; "
        "result = a[sample + 1] / 0; present();";
    const auto program = facio::compiler::compile(source);
    tt::expect(bool(program), "ordered-fault source compiles");
    if (!program) return;
    const auto array_begin = source.find("a[sample + 1]");
    const auto divide_begin = array_begin;
    const auto divide_end = source.find("/ 0", array_begin) + 3;
    for (const auto [sample, expected_error, begin, end] : {
        std::tuple{0, facio::compiler::implementations::MidExecutionError::array_bounds,
                   array_begin, array_begin + std::string_view{"a[sample + 1]"}.size()},
        std::tuple{-1, facio::compiler::implementations::MidExecutionError::division_by_zero,
                   divide_begin, divide_end},
    }) {
        for (const std::uint64_t budget : {1ULL, 7ULL, 1'000'000ULL}) {
            auto machine = facio::compiler::implementations::MidExecutor::load(
                m::Program{*program});
            tt::expect(bool(machine), "ordered-fault MidExecutor loads");
            if (!machine) continue;
            tt::expect(bool(machine->submit_input(0, {0, sample})),
                       "ordered-fault input submits");
            bool matched = false;
            for (std::size_t turn = 0; turn < 100'000; ++turn) {
                const auto event = machine->run(budget);
                if (!event) {
                    const auto trap = machine->last_trap();
                    matched = event.error() == expected_error && trap &&
                        trap->source.begin == begin && trap->source.end == end;
                    break;
                }
                if (*event != facio::compiler::implementations::MidExecutionState::budget_exhausted)
                    break;
            }
            tt::expect(matched, "first operand fault and outer divide fault retain source order");
        }
    }
}

void dead_aggregate(std::string_view name) {
    const auto program = compile_case(name);
    tt::expect(bool(program), std::string{name} + " compiles");
    if (!program) return;
    bool retained = false;
    for (const auto& value : program->typed.values) {
        retained |= std::holds_alternative<h::ConstructRecord>(value.node) ||
            std::holds_alternative<h::ConstructArrayList>(value.node) ||
            std::holds_alternative<h::ConstructArrayRepeat>(value.node);
        if (const auto* binary = std::get_if<h::Binary>(&value.node))
            retained |= binary->op == h::BinaryOp::divide;
    }
    tt::expect(!retained, std::string{name} + " removes the trap-free dead aggregate");
}
void dead_record() { dead_aggregate("dead-record"); }
void dead_list() { dead_aggregate("dead-list"); }
void dead_repeat() { dead_aggregate("dead-repeat"); }

} // namespace tests

#define FACIO_CASE(label, function) \
    template<> struct jh::test::tiny_test::test<label> : \
        jh::test::tiny_test::test_definition<label, &tests::function> {};
FACIO_CASE("dead addition", dead_add)
FACIO_CASE("dead known division", dead_div)
FACIO_CASE("live dynamic division fault", dead_dynamic)
FACIO_CASE("live dynamic index fault", dead_index)
FACIO_CASE("ordered first fault origin", ordered_first_fault_origin)
FACIO_CASE("dead record", dead_record)
FACIO_CASE("dead list", dead_list)
FACIO_CASE("dead repeat", dead_repeat)
#undef FACIO_CASE

template<> struct jh::test::tiny_test::session<"Mid IR dead effects"> :
    jh::test::tiny_test::session_definition<"Mid IR dead effects",
        jh::test::tiny_test::test<"dead addition">,
        jh::test::tiny_test::test<"dead known division">,
        jh::test::tiny_test::test<"live dynamic division fault">,
        jh::test::tiny_test::test<"live dynamic index fault">,
        jh::test::tiny_test::test<"ordered first fault origin">,
        jh::test::tiny_test::test<"dead record">,
        jh::test::tiny_test::test<"dead list">,
        jh::test::tiny_test::test<"dead repeat"> > {};
namespace tests { [[maybe_unused]] const tt::session<"Mid IR dead effects"> registered{}; }
