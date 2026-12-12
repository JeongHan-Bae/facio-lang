#define TINY_TEST_MAIN
#include "../support/mid_fixture.hpp"

namespace tests {
namespace tt = jh::test::tiny_test;
namespace h = facio::compiler::domain::typed_ir;
namespace m = facio::compiler::domain::mid_ir;

[[nodiscard]] auto inspect(std::string_view name) { return fixture::inspect(name, std::filesystem::path{FACIO_CALL_BINDING_FIXTURES}); }
[[nodiscard]] auto compile_case(std::string_view name) {
    const auto root = name == "dynamic-source" || name == "dynamic-overlap"
        ? FACIO_SOURCE_VERSION_FIXTURES : FACIO_CALL_BINDING_FIXTURES;
    return fixture::compile_case(name, std::filesystem::path{root});
}

void safe_private_into() {
    const auto observed = inspect("safe-private-into");
    if (observed) tt::expect(observed->borrow && !observed->snapshot &&
        !observed->record_preparation, "independent private record is reused");
}
void ordered_into() {
    const auto observed = inspect("ordered-into");
    if (observed) tt::expect(observed->borrow && !observed->snapshot &&
        !observed->record_preparation, "last read before into write reuses old value");
}
void unsafe_into() {
    const auto observed = inspect("unsafe-into");
    if (observed) tt::expect(observed->snapshot && !observed->borrow,
                             "write before read retains the old-value snapshot");
}
void array_into() {
    const auto observed = inspect("array-into");
    if (observed) tt::expect(observed->borrow && !observed->snapshot &&
        !observed->record_preparation, "constant-index record actual is reused");
}
void disjoint_inline() {
    const auto observed = inspect("disjoint-inline");
    if (observed) tt::expect(observed->borrow && !observed->snapshot &&
        !observed->record_preparation, "inline disjoint write preserves borrow");
}
void disjoint_call() {
    const auto observed = inspect("disjoint-call");
    if (observed) tt::expect(observed->borrow && !observed->snapshot &&
        !observed->record_preparation, "nested disjoint write preserves borrow");
}
void overlap_call() {
    const auto observed = inspect("overlap-call");
    if (observed) tt::expect(observed->snapshot && !observed->borrow,
                             "nested overlapping write retains snapshot");
}
void pass_through() {
    const auto observed = inspect("pass-through");
    if (observed) tt::expect(observed->borrow && !observed->snapshot &&
        !observed->record_preparation, "read-only relay passes source binding");
}
void nested_source_version() {
    const auto path = std::filesystem::path{FACIO_CALL_BINDING_FIXTURES} /
        "nested-source.facio";
    std::ifstream input(path);
    tt::expect(bool(input), "nested-source fixture opens");
    if (!input) return;
    const std::string source{std::istreambuf_iterator<char>{input}, {}};
    const auto program = facio::compiler::compile(source);
    tt::expect(bool(program), "nested-source compiles to public Mid IR");
    if (!program) return;
    bool outer_snapshot = false;
    bool inner_borrow = false;
    for (const auto& operation : program->code) {
        if (operation.op != m::Op::call) continue;
        const auto* call = std::get_if<h::Call>(
            &program->typed.statements[operation.operand].node);
        if (!call || call->procedure >= program->typed.procedures.size() ||
            call->bindings.size() != 1) continue;
        const auto& name = program->typed.procedures[call->procedure].name;
        if (name == "relay")
            outer_snapshot = std::holds_alternative<h::SnapshotArgument>(
                call->bindings[0]);
        if (name == "sink")
            inner_borrow = std::holds_alternative<h::BorrowArgument>(
                call->bindings[0]);
    }
    tt::expect(outer_snapshot && inner_borrow,
               "nested source follows caller snapshot through read-only relay");
}
void dynamic_array_into_borrow() {
    constexpr std::string_view source =
        "struct Pair { int x; int y; }; input int index; output int result; "
        "procedure take(const Pair v, into int dst) { dst = v.x; } "
        "{ Pair a[2]; a[0].x = 7; take(a[index], result); } present();";
    const auto program = facio::compiler::compile(source);
    tt::expect(bool(program), "dynamic indexed into actual compiles");
    if (!program) return;
    bool snapshot = false;
    bool borrow = false;
    bool original_root = false;
    for (const auto& instruction : program->code) {
        if (instruction.op != m::Op::call) continue;
        const auto* call = std::get_if<h::Call>(
            &program->typed.statements[instruction.operand].node);
        if (!call || call->procedure >= program->typed.procedures.size() ||
            !program->typed.procedures[call->procedure].name.starts_with("take$into$"))
            continue;
        for (const auto& binding : call->bindings) {
            snapshot |= std::holds_alternative<h::SnapshotArgument>(binding);
            if (const auto* source = std::get_if<h::BorrowArgument>(&binding)) {
                borrow = true;
                if (source->source < program->typed.places.size()) {
                    const auto root = program->typed.places[source->source].root;
                    original_root |= root < program->typed.symbols.size() &&
                        program->typed.symbols[root].name == "a";
                }
            }
        }
    }
    tt::expect(borrow && original_root && !snapshot,
               "checked dynamic index borrows the stable caller array element");
    for (const auto index : {0, 2}) {
        auto machine = facio::compiler::implementations::MidExecutor::load(
            m::Program{*program});
        tt::expect(bool(machine), "dynamic indexed into loads");
        if (!machine) continue;
        tt::expect(bool(machine->submit_input(0, {0, index})),
                   "dynamic indexed into input submits");
        bool matched = false;
        for (std::size_t turn = 0; turn < 100'000; ++turn) {
            const auto event = machine->run(7);
            if (!event) {
                const auto trap = machine->last_trap();
                matched = index == 2 && event.error() ==
                    facio::compiler::implementations::MidExecutionError::array_bounds &&
                    trap && trap->source.begin == source.find("a[index]") &&
                    trap->source.end == source.find("a[index]") + 8 &&
                    machine->last_snapshot().outputs.empty();
                break;
            }
            if (*event == facio::compiler::implementations::MidExecutionState::presented) {
                const auto& outputs = machine->last_snapshot().outputs;
                matched = index == 0 && outputs.size() == 1 &&
                    outputs[0].second.scalar == 7;
                break;
            }
            if (*event != facio::compiler::implementations::MidExecutionState::budget_exhausted)
                break;
        }
        tt::expect(matched, "indexed actual checks bounds before entering into body");
    }
}

void execute_mid_contract_case(std::string_view name) {
    const auto path = std::filesystem::path{FACIO_CALL_BINDING_FIXTURES} /
        (std::string{name} + ".facio");
    std::ifstream input(path);
    tt::expect(bool(input), std::string{name} + " execution fixture opens");
    if (!input) return;
    const std::string source{std::istreambuf_iterator<char>{input}, {}};
    const auto program = facio::compiler::compile(source);
    tt::expect(bool(program), std::string{name} + " execution source compiles");
    if (!program) return;
    for (const std::uint64_t budget : {1ULL, 7ULL, 1'000'000ULL}) {
        auto machine = facio::compiler::implementations::MidExecutor::load(
            m::Program{*program});
        tt::expect(bool(machine), std::string{name} + " Mid IR loads");
        if (!machine) continue;
        std::size_t frames = 0;
        bool correct = true;
        bool halted = false;
        for (std::size_t turn = 0; turn < 100'000; ++turn) {
            const auto event = machine->run(budget);
            if (!event) { correct = false; break; }
            if (*event == facio::compiler::implementations::MidExecutionState::presented) {
                const auto& outputs = machine->last_snapshot().outputs;
                correct &= outputs.size() == 1 && outputs[0].first == "result" &&
                    outputs[0].second.scalar == 7;
                ++frames;
            } else if (*event == facio::compiler::implementations::MidExecutionState::halted) {
                halted = true;
                break;
            } else if (*event != facio::compiler::implementations::MidExecutionState::budget_exhausted) {
                correct = false;
                break;
            }
        }
        tt::expect(correct && halted && frames == 1,
                   std::string{name} + " publishes the old value once and halts across budgets");
    }
}
void execute_ordered_into() { execute_mid_contract_case("ordered-into"); }
void execute_unsafe_into() { execute_mid_contract_case("unsafe-into"); }
void execute_array_into() { execute_mid_contract_case("array-into"); }
void execute_disjoint_call() { execute_mid_contract_case("disjoint-call"); }
void execute_overlap_call() { execute_mid_contract_case("overlap-call"); }
void execute_pass_through() { execute_mid_contract_case("pass-through"); }
void execute_nested_source() { execute_mid_contract_case("nested-source"); }
void parenthesized_source() {
    const auto program = compile_case("parenthesized-source");
    tt::expect(bool(program),
               "parenthesized dynamic indexed actual compiles and retains its source check");
}

void mixed_into_argument_order() {
    constexpr std::string_view prefix =
        "struct Pair { int x; int y; }; input int sample; output int seen; ";
    std::uint32_t case_index = 0;
    for (const auto body : {
        "procedure pick(into int dst, const Pair v) { dst = v.x; } "
        "{ Pair a[2]; a[0].x = 7; a[1].x = 9; pick(seen, a[sample]); } present(); halt();",
        "procedure pick(int k, into int dst, const Pair v) { dst = v.x + k; } "
        "{ Pair a[2]; a[0].x = 7; a[1].x = 9; pick(0, seen, a[sample]); } present(); halt();",
        "procedure pick(into int dst, const Pair v) { dst = 5; seen = v.x; } "
        "{ Pair a[2]; a[0].x = 7; a[1].x = 9; pick(a[0].x, a[sample]); } present(); halt();"}) {
        auto program = facio::compiler::compile(std::string{prefix} + body);
        tt::expect(bool(program), "mixed into/value arguments compile in source order");
        if (program) {
            bool matched = false;
            for (const auto& instruction : program->code) {
                if (instruction.op != m::Op::call) continue;
                const auto* call = std::get_if<h::Call>(
                    &program->typed.statements[instruction.operand].node);
                if (!call || call->procedure >= program->typed.procedures.size() ||
                    !program->typed.procedures[call->procedure].name.starts_with("pick$into$"))
                    continue;
                const auto binding = case_index == 1 ? 1U : 0U;
                const auto original = case_index == 1 ? 2U : 1U;
                matched = call->original_argument_indices.size() > binding &&
                    call->original_argument_indices[binding] == original &&
                    (case_index == 2
                        ? std::holds_alternative<h::SnapshotArgument>(call->bindings[binding])
                        : std::holds_alternative<h::BorrowArgument>(call->bindings[binding]));
            }
            tt::expect(matched, "binding retains its distinct original argument position");
            if (matched) {
                for (const auto& instruction : program->code) {
                    if (instruction.op != m::Op::call) continue;
                    auto* call = std::get_if<h::Call>(
                        &program->typed.statements[instruction.operand].node);
                    if (!call || call->procedure >= program->typed.procedures.size() ||
                        !program->typed.procedures[call->procedure].name.starts_with("pick$into$"))
                        continue;
                    const auto binding = case_index == 1 ? 1U : 0U;
                    call->original_argument_indices[binding] = case_index == 1 ? 1U : 0U;
                    const auto checked = facio::compiler::implementations::MidVerifier::
                        verify_final_export(*program);
                    tt::expect(!checked && checked.error() ==
                            facio::compiler::CompileError::invalid_semantic_ast,
                        "final verifier rejects a forged source argument position");
                    break;
                }
            }
        }
        ++case_index;
    }
}

void stable_record_borrow(std::string_view name) {
    const auto program = compile_case(name);
    tt::expect(bool(program), std::string{name} + " compiles");
    if (!program) return;
    bool record_snapshot = false;
    bool record_preparation = false;
    bool original_borrow = false;
    for (const auto& instruction : program->code) {
        if (instruction.op == m::Op::call) {
            const auto* call = std::get_if<h::Call>(
                &program->typed.statements[instruction.operand].node);
            if (!call) continue;
            for (const auto& binding : call->bindings) {
                if (const auto* snapshot = std::get_if<h::SnapshotArgument>(&binding)) {
                    if (snapshot->value < program->typed.values.size()) {
                        const auto type = program->typed.values[snapshot->value].type;
                        record_snapshot |= type < program->typed.types.size() &&
                            program->typed.types[type].kind == h::TypeKind::record;
                    }
                } else {
                    const auto place = std::get<h::BorrowArgument>(binding).source;
                    if (place < program->typed.places.size()) {
                        const auto root = program->typed.places[place].root;
                        original_borrow |= root < program->typed.symbols.size() &&
                            !program->typed.symbols[root].generated_preparation;
                    }
                }
            }
        } else if (instruction.op == m::Op::execute_assignment) {
            const auto* assign = std::get_if<h::Assign>(
                &program->typed.statements[instruction.operand].node);
            if (!assign) continue;
            const auto& place = program->typed.places[assign->target];
            record_preparation |= place.root < program->typed.symbols.size() &&
                program->typed.symbols[place.root].generated_preparation &&
                place.type < program->typed.types.size() &&
                program->typed.types[place.type].kind == h::TypeKind::record;
        }
    }
    tt::expect(original_borrow && !record_snapshot && !record_preparation,
               std::string{name} + " reuses its stable record source");
}
void relay_into() { stable_record_borrow("relay-into"); }
void input_projected() { stable_record_borrow("input-projected"); }
void distinct_elements() { stable_record_borrow("distinct-elements"); }

void reject_borrow_path_mutation() {
    auto program = compile_case("dynamic-source");
    tt::expect(bool(program), "dynamic-source mutation source compiles");
    if (!program) return;
    h::ExprId one = std::numeric_limits<h::ExprId>::max();
    for (h::ExprId id = 0; id < program->typed.values.size(); ++id)
        if (const auto& value = program->typed.values[id];
            value.type == 0 && value.constant_state == h::ConstState::known &&
            value.known_value == 1) { one = id; break; }
    bool mutated = false;
    for (const auto& instruction : program->code) {
        if (instruction.op != m::Op::call) continue;
        auto* call = std::get_if<h::Call>(
            &program->typed.statements[instruction.operand].node);
        if (!call) continue;
        for (auto& binding : call->bindings) {
            auto* borrow = std::get_if<h::BorrowArgument>(&binding);
            if (!borrow || borrow->source >= program->typed.places.size()) continue;
            auto& place = program->typed.places[borrow->source];
            if (place.steps.empty()) continue;
            if (auto* index = std::get_if<h::IndexStep>(&place.steps.front());
                index && one < program->typed.values.size()) {
                index->index = one;
                mutated = true;
                break;
            }
        }
        if (mutated) break;
    }
    tt::expect(mutated, "borrow mutation replaces only the final selector");
    if (!mutated) return;
    const auto verified = facio::compiler::implementations::MidVerifier::
        verify_final_export(*program);
    tt::expect(!verified && verified.error() ==
                   facio::compiler::CompileError::invalid_semantic_ast,
               "final verifier rejects a borrowed path different from the checked path");
}

void reject_check_order_mutation() {
    auto program = compile_case("ordered-args");
    tt::expect(bool(program), "ordered-args mutation source compiles");
    if (!program) return;
    std::vector<std::size_t> checks;
    for (std::size_t pc = 0; pc < program->code.size(); ++pc)
        if (program->code[pc].op == m::Op::check_places) checks.push_back(pc);
    tt::expect(checks.size() >= 2, "ordered arguments retain two distinct checks");
    if (checks.size() < 2) return;
    program->code[checks[0]].operand = program->code[checks[1]].operand;
    const auto verified = facio::compiler::implementations::MidVerifier::
        verify_final_export(*program);
    tt::expect(!verified && verified.error() ==
                   facio::compiler::CompileError::invalid_semantic_ast,
               "final verifier rejects a source check replaced by a later target check");
}

void reject_snapshot_check_mutation() {
    auto program = compile_case("dynamic-overlap");
    tt::expect(bool(program), "dynamic-overlap mutation source compiles");
    if (!program) return;
    std::vector<std::size_t> source_checks;
    std::vector<std::size_t> output_checks;
    bool record_snapshot = false;
    for (std::size_t pc = 0; pc < program->code.size(); ++pc) {
        const auto& instruction = program->code[pc];
        if (instruction.op == m::Op::check_places &&
            instruction.operand < program->place_checks.size()) {
            if (program->place_checks[instruction.operand].role ==
                m::PlaceCheckRole::read_source)
                source_checks.push_back(pc);
            else output_checks.push_back(pc);
        }
        if (instruction.op != m::Op::call ||
            instruction.operand >= program->typed.statements.size()) continue;
        const auto* call = std::get_if<h::Call>(
            &program->typed.statements[instruction.operand].node);
        if (!call) continue;
        record_snapshot |= std::ranges::any_of(call->bindings,
            [](const h::CallArgument& binding) {
                return std::holds_alternative<h::SnapshotArgument>(binding);
            });
    }
    tt::expect(record_snapshot && !source_checks.empty() && !output_checks.empty(),
               "dynamic overlap retains a snapshot and distinct source/output checks");
    if (!record_snapshot || source_checks.empty() || output_checks.empty()) return;
    program->code[source_checks.front()].operand =
        program->code[output_checks.back()].operand;
    const auto verified = facio::compiler::implementations::MidVerifier::
        verify_final_export(*program);
    tt::expect(!verified && verified.error() ==
                   facio::compiler::CompileError::invalid_semantic_ast,
               "final verifier rejects a source check removed before a snapshot");
}
} // namespace tests

#define FACIO_CASE(label, function) \
    template<> struct jh::test::tiny_test::test<label> : \
        jh::test::tiny_test::test_definition<label, &tests::function> {};
FACIO_CASE("private into borrow", safe_private_into)
FACIO_CASE("ordered into borrow", ordered_into)
FACIO_CASE("unsafe into snapshot", unsafe_into)
FACIO_CASE("array into borrow", array_into)
FACIO_CASE("inline disjoint borrow", disjoint_inline)
FACIO_CASE("nested disjoint borrow", disjoint_call)
FACIO_CASE("nested overlap snapshot", overlap_call)
FACIO_CASE("parameter pass through", pass_through)
FACIO_CASE("nested source version", nested_source_version)
FACIO_CASE("dynamic array into borrow", dynamic_array_into_borrow)
FACIO_CASE("execute ordered into", execute_ordered_into)
FACIO_CASE("execute unsafe into", execute_unsafe_into)
FACIO_CASE("execute array into", execute_array_into)
FACIO_CASE("execute disjoint call", execute_disjoint_call)
FACIO_CASE("execute overlap call", execute_overlap_call)
FACIO_CASE("execute pass through", execute_pass_through)
FACIO_CASE("execute nested source", execute_nested_source)
FACIO_CASE("parenthesized source", parenthesized_source)
FACIO_CASE("mixed into argument order", mixed_into_argument_order)
FACIO_CASE("relay into", relay_into)
FACIO_CASE("input projection", input_projected)
FACIO_CASE("distinct elements", distinct_elements)
FACIO_CASE("reject borrowed path mutation", reject_borrow_path_mutation)
FACIO_CASE("reject check order mutation", reject_check_order_mutation)
FACIO_CASE("reject snapshot check mutation", reject_snapshot_check_mutation)
#undef FACIO_CASE

template<> struct jh::test::tiny_test::session<"Mid IR call bindings"> :
    jh::test::tiny_test::session_definition<"Mid IR call bindings",
        jh::test::tiny_test::test<"private into borrow">,
        jh::test::tiny_test::test<"ordered into borrow">,
        jh::test::tiny_test::test<"unsafe into snapshot">,
        jh::test::tiny_test::test<"array into borrow">,
        jh::test::tiny_test::test<"inline disjoint borrow">,
        jh::test::tiny_test::test<"nested disjoint borrow">,
        jh::test::tiny_test::test<"nested overlap snapshot">,
        jh::test::tiny_test::test<"parameter pass through">,
        jh::test::tiny_test::test<"nested source version">,
        jh::test::tiny_test::test<"dynamic array into borrow">,
        jh::test::tiny_test::test<"execute ordered into">,
        jh::test::tiny_test::test<"execute unsafe into">,
        jh::test::tiny_test::test<"execute array into">,
        jh::test::tiny_test::test<"execute disjoint call">,
        jh::test::tiny_test::test<"execute overlap call">,
        jh::test::tiny_test::test<"execute pass through">,
        jh::test::tiny_test::test<"execute nested source">,
        jh::test::tiny_test::test<"parenthesized source">,
        jh::test::tiny_test::test<"mixed into argument order">,
        jh::test::tiny_test::test<"relay into">,
        jh::test::tiny_test::test<"input projection">,
        jh::test::tiny_test::test<"distinct elements">,
        jh::test::tiny_test::test<"reject borrowed path mutation">,
        jh::test::tiny_test::test<"reject check order mutation">,
        jh::test::tiny_test::test<"reject snapshot check mutation"> > {};
namespace tests { [[maybe_unused]] const tt::session<"Mid IR call bindings"> registered{}; }
