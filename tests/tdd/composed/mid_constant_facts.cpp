#define TINY_TEST_MAIN
#include "../support/mid_fixture.hpp"

namespace tests {
namespace tt = jh::test::tiny_test;
namespace h = facio::compiler::domain::typed_ir;
namespace m = facio::compiler::domain::mid_ir;

[[nodiscard]] auto inspect(std::string_view name) { return fixture::inspect(name, std::filesystem::path{FACIO_MID_CONSTANT_FIXTURES}); }
[[nodiscard]] auto compile_case(std::string_view name) { return fixture::compile_case(name, std::filesystem::path{FACIO_MID_CONSTANT_FIXTURES}); }

void table_int() {
    const auto observed = inspect("table-int");
    if (observed) tt::expect(observed->folded_six && !observed->divrem &&
        !observed->projection, "literal table index folds to one scalar");
}
void table_div() {
    const auto observed = inspect("table-div");
    if (observed) tt::expect(observed->folded_six && !observed->divrem &&
        !observed->projection, "constant division index folds before projection");
}
void table_mod() {
    const auto observed = inspect("table-mod");
    if (observed) tt::expect(observed->folded_six && !observed->divrem &&
        !observed->projection, "constant remainder index folds before projection");
}
void reject_forged_nonzero_divisor() {
    auto program = facio::compiler::compile(
        "input int sample; output int result; result = sample / 4; present();");
    tt::expect(bool(program), "nonzero divisor witness compiles");
    if (!program) return;
    bool mutated = false;
    for (auto& value : program->typed.values) {
        const auto* binary = std::get_if<h::Binary>(&value.node);
        if (!binary || binary->op != h::BinaryOp::divide) continue;
        auto& right = program->typed.values[binary->right].node;
        if (auto* scalar = std::get_if<h::MaterializedScalar>(&right))
            scalar->value = 0;
        else if (auto* literal = std::get_if<h::Integer>(&right))
            literal->digits = "0";
        else continue;
        mutated = true;
        break;
    }
    tt::expect(mutated, "the final IR contains a proven nonzero divisor");
    if (!mutated) return;
    const auto checked = facio::compiler::implementations::MidVerifier::
        verify_final_export(*program);
    tt::expect(!checked && checked.error() ==
                   facio::compiler::CompileError::invalid_semantic_ast,
               "final verifier rejects a forged safe divisor before backend export");

    auto dynamic = facio::compiler::compile(
        "input int divisor; output int result; result = 4 / divisor; present();");
    tt::expect(bool(dynamic), "dynamic divisor witness compiles");
    if (!dynamic) return;
    bool forged = false;
    for (auto& value : dynamic->typed.values) {
        const auto* binary = std::get_if<h::Binary>(&value.node);
        if (!binary || binary->op != h::BinaryOp::divide) continue;
        auto& right = dynamic->typed.values[binary->right];
        right.constant_state = h::ConstState::known;
        right.known_value = 4;
        forged = true;
        break;
    }
    tt::expect(forged, "dynamic divisor is available for a forged fact");
    if (!forged) return;
    const auto rejected = facio::compiler::implementations::MidVerifier::
        verify_final_export(*dynamic);
    tt::expect(!rejected && rejected.error() ==
                   facio::compiler::CompileError::invalid_semantic_ast,
               "final verifier rejects a forged nonzero fact on a runtime read");
}

void local_reaching_version() {
    constexpr std::string_view stable_source =
        "input int sample; output int result; "
        "{ int divisor = 4; result = sample / divisor; } present();";
    constexpr std::string_view changing_source =
        "input int sample; output int result; "
        "{ int divisor = 4; if (sample) { divisor = 0; } "
        "result = sample / divisor; } present();";
    for (const auto [source, expected_guard] :
         {std::pair{stable_source, false}, std::pair{changing_source, true}}) {
        const auto program = facio::compiler::compile(source);
        tt::expect(bool(program), "local reaching-version source compiles");
        if (!program) continue;
        bool saw_division = false;
        bool actual_guard = false;
        for (const auto& value : program->typed.values) {
            const auto* binary = std::get_if<h::Binary>(&value.node);
            if (!binary || binary->op != h::BinaryOp::divide) continue;
            saw_division = true;
            actual_guard = value.may_trap;
        }
        tt::expect(saw_division && actual_guard == expected_guard,
                   expected_guard ? "branch write invalidates the constant version" :
                                    "unchanged scope initializer proves nonzero divisor");
    }
}

void repeat_count(std::string_view name) {
    const auto program = compile_case(name);
    tt::expect(bool(program), std::string{name} + " compiles to public Mid IR");
    if (!program) return;
    bool known_two = false;
    for (const auto& value : program->typed.values) {
        const auto* repeat = std::get_if<h::ConstructArrayRepeat>(&value.node);
        if (!repeat || repeat->count >= program->typed.values.size() ||
            value.type >= program->typed.types.size()) continue;
        const auto& count = program->typed.values[repeat->count];
        known_two |= count.constant_state == h::ConstState::known &&
            count.known_value == 2 &&
            program->typed.types[value.type].length == 2;
    }
    tt::expect(known_two, std::string{name} + " retains a proven count of two");
    for (std::size_t id = 0; id < program->typed.symbols.size(); ++id) {
        const auto& symbol = program->typed.symbols[id];
        tt::expect(!symbol.local_constant_cells,
                   "private local constant data is absent from final public Mid IR");
        if (symbol.name != "N") continue;
        if (name != "repeat-global")
            tt::expect(!symbol.static_cells &&
                       (id >= program->constants.size() || !program->constants[id]),
                       "local const needs no permanent static object");
    }
}

void reject_repeat_mismatch() {
    auto program = compile_case("repeat-local");
    tt::expect(bool(program), "repeat mismatch mutation source compiles");
    if (!program) return;
    bool mutated = false;
    for (const auto& value : program->typed.values) {
        const auto* repeat = std::get_if<h::ConstructArrayRepeat>(&value.node);
        if (!repeat || repeat->count >= program->typed.values.size()) continue;
        auto& count = program->typed.values[repeat->count];
        count.node = h::MaterializedScalar{1};
        count.constant_state = h::ConstState::known;
        count.known_value = 1;
        count.may_trap = false;
        mutated = true;
        break;
    }
    tt::expect(mutated, "repeat count is mutated to a concrete wrong length");
    if (!mutated) return;
    const auto verified = facio::compiler::implementations::MidVerifier::
        verify_final_export(*program);
    tt::expect(!verified && verified.error() ==
                   facio::compiler::CompileError::invalid_semantic_ast,
               "final verifier rejects a repeat count different from array length");
}

void reject_unknown_repeat() {
    auto program = compile_case("repeat-local");
    tt::expect(bool(program), "unknown repeat mutation source compiles");
    if (!program) return;
    bool mutated = false;
    for (const auto& value : program->typed.values) {
        const auto* repeat = std::get_if<h::ConstructArrayRepeat>(&value.node);
        if (!repeat || repeat->count >= program->typed.values.size()) continue;
        auto& count = program->typed.values[repeat->count];
        count.constant_state = h::ConstState::unknown;
        mutated = true;
        break;
    }
    tt::expect(mutated, "repeat count fact is removed");
    if (!mutated) return;
    const auto verified = facio::compiler::implementations::MidVerifier::
        verify_final_export(*program);
    tt::expect(!verified && verified.error() ==
                   facio::compiler::CompileError::invalid_semantic_ast,
               "final verifier rejects an unproven repeat count");
}

void repeat_literal() { repeat_count("repeat-literal"); }
void repeat_global() { repeat_count("repeat-global"); }
void repeat_local_expr() { repeat_count("repeat-local-expr"); }
void repeat_local() { repeat_count("repeat-local"); }
void repeat_aggregate() { repeat_count("repeat-aggregate"); }
void repeat_literal_list() { repeat_count("repeat-literal-list"); }
void repeat_literal_record() { repeat_count("repeat-literal-record"); }

void divisor_fact(std::string_view name, std::int32_t expected) {
    const auto program = compile_case(name);
    tt::expect(bool(program), std::string{name} + " compiles");
    if (!program) return;
    bool proved = false;
    for (const auto& value : program->typed.values) {
        const auto* binary = std::get_if<h::Binary>(&value.node);
        if (!binary || binary->op != h::BinaryOp::divide ||
            binary->right >= program->typed.values.size()) continue;
        const auto& right = program->typed.values[binary->right];
        proved |= right.constant_state == h::ConstState::known &&
            right.known_value == expected && !value.may_trap;
    }
    tt::expect(proved, std::string{name} + " exports a nontrapping known divisor");
}
void explicit_local() { divisor_fact("explicit-local", 4); }
void inferred_div() { divisor_fact("inferred-div", 4); }
void min_denominator() {
    divisor_fact("min-denominator", std::numeric_limits<std::int32_t>::min());
}
void min_expression() {
    divisor_fact("min-expression", std::numeric_limits<std::int32_t>::min());
}

void effectful_known_divisor() {
    for (const auto [expression, expected] : {
        std::pair{"8 / [2, 1 / sample][0]", 4},
        std::pair{"9 % [2, 1 / sample][0]", 1}}) {
        const auto source = std::string{"input int sample; output int result; result = "} +
            expression + "; present(); halt();";
        const auto program = facio::compiler::compile(source);
        tt::expect(bool(program),
                   "known projected operand with a possible inner fault compiles");
        if (!program) continue;
        for (const auto sample : {0, 1, 5, -1}) {
            auto machine = facio::compiler::implementations::MidExecutor::load(
                m::Program{*program});
            tt::expect(bool(machine), "effectful known operand loads in MidExecutor");
            if (!machine) continue;
            tt::expect(bool(machine->submit_input(0, {0, sample})),
                       "effectful known operand accepts input");
            bool matched = false;
            for (std::size_t turn = 0; turn < 100'000; ++turn) {
                const auto event = machine->run(7);
                if (!event) {
                    matched = sample == 0 && event.error() ==
                        facio::compiler::implementations::MidExecutionError::division_by_zero &&
                        machine->last_snapshot().outputs.empty();
                    break;
                }
                if (*event == facio::compiler::implementations::MidExecutionState::presented) {
                    const auto& outputs = machine->last_snapshot().outputs;
                    matched = sample != 0 && outputs.size() == 1 &&
                        outputs[0].second.scalar == expected;
                    break;
                }
                if (*event != facio::compiler::implementations::MidExecutionState::budget_exhausted)
                    break;
            }
            tt::expect(matched, "inner fault precedes the known completed result");
        }
        auto forged = m::Program{*program};
        bool mutated = false;
        for (const auto& value : forged.typed.values) {
            const auto* binary = std::get_if<h::Binary>(&value.node);
            if (!binary || (binary->op != h::BinaryOp::divide &&
                            binary->op != h::BinaryOp::modulo) ||
                binary->right >= forged.typed.values.size()) continue;
            auto& operand = forged.typed.values[binary->right];
            if (!operand.may_trap || operand.constant_state != h::ConstState::known)
                continue;
            operand.known_value = 3;
            mutated = true;
            break;
        }
        tt::expect(mutated, "effectful projected constant is present in final Mid IR");
        if (mutated) {
            const auto checked = facio::compiler::implementations::MidVerifier::
                verify_final_export(forged);
            tt::expect(!checked && checked.error() ==
                    facio::compiler::CompileError::invalid_semantic_ast,
                "final verifier rejects a forged effectful constant value");
        }
        auto forged_literal = m::Program{*program};
        bool changed_literal = false;
        for (auto& value : forged_literal.typed.values) {
            auto* literal = std::get_if<h::Integer>(&value.node);
            if (!literal || literal->digits != "2") continue;
            literal->digits = "3";
            changed_literal = true;
            break;
        }
        tt::expect(changed_literal, "projected literal is present in final Mid IR");
        if (changed_literal) {
            const auto checked = facio::compiler::implementations::MidVerifier::
                verify_final_export(forged_literal);
            tt::expect(!checked && checked.error() ==
                    facio::compiler::CompileError::invalid_semantic_ast,
                "final verifier rejects a changed literal under a cached known fact");
        }
        auto forged_child = m::Program{*program};
        bool changed_child = false;
        for (auto& value : forged_child.typed.values) {
            const auto* binary = std::get_if<h::Binary>(&value.node);
            if (!binary || binary->op != h::BinaryOp::divide ||
                value.constant_state == h::ConstState::known) continue;
            value.constant_state = h::ConstState::known;
            value.known_value = 1;
            changed_child = true;
            break;
        }
        tt::expect(changed_child, "dynamic inner division is present");
        if (changed_child) {
            const auto checked = facio::compiler::implementations::MidVerifier::
                verify_final_export(forged_child);
            tt::expect(!checked && checked.error() ==
                    facio::compiler::CompileError::invalid_semantic_ast,
                "final verifier rejects a forged child fact inside the operand");
        }
    }
}

void dead_write_constant_convergence() {
    for (const auto name : {"dead-write-effectful-divisor",
                            "dead-write-effectful-expression",
                            "dead-write-effectful-list"}) {
        const auto program = compile_case(name);
        tt::expect(bool(program), std::string{name} +
            " compiles after dead-write and scalar-fact convergence");
        if (!program) continue;
        for (const auto sample : {0, 1, 5, -1}) {
            for (const std::uint64_t budget : {1ULL, 7ULL, 1'000'000ULL}) {
                auto machine = facio::compiler::implementations::MidExecutor::load(
                    m::Program{*program});
                tt::expect(bool(machine), "converged Mid IR loads");
                if (!machine) continue;
                tt::expect(bool(machine->submit_input(0, {0, sample})),
                           "converged Mid IR accepts input");
                bool matched = false;
                for (std::size_t turn = 0; turn < 100'000; ++turn) {
                    const auto event = machine->run(budget);
                    if (!event) {
                        matched = sample == 0 && event.error() ==
                            facio::compiler::implementations::MidExecutionError::division_by_zero &&
                            machine->last_snapshot().outputs.empty();
                        break;
                    }
                    if (*event == facio::compiler::implementations::MidExecutionState::presented) {
                        const auto& outputs = machine->last_snapshot().outputs;
                        matched = sample != 0 && outputs.size() == 1 &&
                            outputs[0].second.scalar == 4;
                        break;
                    }
                    if (*event != facio::compiler::implementations::MidExecutionState::budget_exhausted)
                        break;
                }
                tt::expect(matched, std::string{name} +
                    " keeps inner fault or publishes four at every budget");
            }
        }
    }
}

void nested_table_projection_after_dead_write() {
    struct Case { std::string_view name; std::int32_t divisor; };
    constexpr Case cases[] = {
        {"nested-table-zero-offset-stable", 2},
        {"nested-table-zero-offset-dead-write", 2},
        {"nested-table-stable", 4},
        {"nested-table-dead-write", 4},
        {"nested-table-three-level-stable", 2},
        {"nested-table-three-level-dead-write", 2},
    };
    for (const auto& test_case : cases) {
        const auto program = compile_case(test_case.name);
        tt::expect(bool(program), std::string{test_case.name} + " compiles to public Mid IR");
        if (!program) continue;
        bool saw_outer_division = false;
        for (const auto& value : program->typed.values) {
            const auto* binary = std::get_if<h::Binary>(&value.node);
            if (!binary || binary->op != h::BinaryOp::divide) continue;
            saw_outer_division = true;
            if (binary->right >= program->typed.values.size()) {
                tt::expect(false, std::string{test_case.name} + " retains a valid divisor reference");
                continue;
            }
            const auto& divisor = program->typed.values[binary->right];
            tt::expect(divisor.constant_state == h::ConstState::known &&
                           divisor.known_value == test_case.divisor && !divisor.may_trap &&
                           !value.may_trap,
                       std::string{test_case.name} +
                           " folds both table projections and proves the outer divide safe");
        }
        tt::expect(saw_outer_division, std::string{test_case.name} + " retains the outer division");
    }
}

} // namespace tests

#define FACIO_CASE(label, function) \
    template<> struct jh::test::tiny_test::test<label> : \
        jh::test::tiny_test::test_definition<label, &tests::function> {};
FACIO_CASE("table literal index", table_int)
FACIO_CASE("table division index", table_div)
FACIO_CASE("table remainder index", table_mod)
FACIO_CASE("reject forged nonzero divisor", reject_forged_nonzero_divisor)
FACIO_CASE("local reaching version", local_reaching_version)
FACIO_CASE("repeat literal", repeat_literal)
FACIO_CASE("repeat global", repeat_global)
FACIO_CASE("repeat local expression", repeat_local_expr)
FACIO_CASE("repeat local constant", repeat_local)
FACIO_CASE("repeat local aggregate", repeat_aggregate)
FACIO_CASE("repeat literal list", repeat_literal_list)
FACIO_CASE("repeat literal record", repeat_literal_record)
FACIO_CASE("reject repeat mismatch", reject_repeat_mismatch)
FACIO_CASE("reject unknown repeat", reject_unknown_repeat)
FACIO_CASE("explicit local divisor", explicit_local)
FACIO_CASE("inferred divisor", inferred_div)
FACIO_CASE("minimum literal divisor", min_denominator)
FACIO_CASE("minimum expression divisor", min_expression)
FACIO_CASE("effectful known divisor", effectful_known_divisor)
FACIO_CASE("dead write constant convergence", dead_write_constant_convergence)
FACIO_CASE("nested table after dead write", nested_table_projection_after_dead_write)
#undef FACIO_CASE

template<> struct jh::test::tiny_test::session<"Mid IR constant facts"> :
    jh::test::tiny_test::session_definition<"Mid IR constant facts",
        jh::test::tiny_test::test<"table literal index">,
        jh::test::tiny_test::test<"table division index">,
        jh::test::tiny_test::test<"table remainder index">,
        jh::test::tiny_test::test<"reject forged nonzero divisor">,
        jh::test::tiny_test::test<"local reaching version">,
        jh::test::tiny_test::test<"repeat literal">,
        jh::test::tiny_test::test<"repeat global">,
        jh::test::tiny_test::test<"repeat local expression">,
        jh::test::tiny_test::test<"repeat local constant">,
        jh::test::tiny_test::test<"repeat local aggregate">,
        jh::test::tiny_test::test<"repeat literal list">,
        jh::test::tiny_test::test<"repeat literal record">,
        jh::test::tiny_test::test<"reject repeat mismatch">,
        jh::test::tiny_test::test<"reject unknown repeat">,
        jh::test::tiny_test::test<"explicit local divisor">,
        jh::test::tiny_test::test<"inferred divisor">,
        jh::test::tiny_test::test<"minimum literal divisor">,
        jh::test::tiny_test::test<"minimum expression divisor">,
        jh::test::tiny_test::test<"effectful known divisor">,
        jh::test::tiny_test::test<"dead write constant convergence">,
        jh::test::tiny_test::test<"nested table after dead write"> > {};
namespace tests { [[maybe_unused]] const tt::session<"Mid IR constant facts"> registered{}; }
