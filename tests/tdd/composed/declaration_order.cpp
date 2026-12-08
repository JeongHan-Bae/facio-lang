#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "implementations/lowering/mid_executor.hpp"

#include <string_view>
#include <string>
#include <ranges>
#include <utility>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace impl = facio::compiler::implementations;

void forward_top_level_names_compile_and_execute() {
    constexpr std::string_view source =
        "procedure first() { second(); result = Later { value: 10 }; } "
        "output Later result; procedure second() { } "
        "struct Later { int value; }; first(); present();";
    auto compiled = facio::compiler::compile(source);
    tt::expect(bool(compiled), "a procedure resolves a later global, struct and procedure");
    if (!compiled) return;
    auto machine = impl::MidExecutor::load(std::move(*compiled));
    tt::expect(bool(machine), "forward-declaration Mid IR loads");
    if (!machine) return;
    const auto state = machine->run(10'000);
    bool observed = false;
    for (const auto& [name, value] : machine->last_snapshot().outputs)
        if (name == "result" && value.fields.size() == 1 &&
            value.fields[0].second.scalar == 10) observed = true;
    tt::expect(state && *state == impl::MidExecutionState::presented && observed,
               "the forward-bound program publishes the expected record");
}

void forward_constant_initializer_uses_its_dependency() {
    constexpr std::string_view source =
        "const int A = B + 1; output int result; const int B = 2; "
        "result = A; present();";
    auto compiled = facio::compiler::compile(source);
    tt::expect(bool(compiled), "a top-level constant may depend on a later constant");
    if (!compiled) return;
    auto machine = impl::MidExecutor::load(std::move(*compiled));
    if (!machine) { tt::expect(false, "forward-constant Mid IR loads"); return; }
    const auto state = machine->run(10'000);
    bool observed = false;
    for (const auto& [name, value] : machine->last_snapshot().outputs)
        if (name == "result" && value.scalar == 3) observed = true;
    tt::expect(state && *state == impl::MidExecutionState::presented && observed,
               "the later constant is materialized before its earlier dependent");
}

void local_initializers_keep_declaration_order() {
    constexpr std::string_view source =
        "output int result; procedure calculate() { "
        "int a = 10; int b = a + 5; a = 20; result = b; } "
        "calculate(); present();";
    auto compiled = facio::compiler::compile(source);
    if (!compiled) { tt::expect(false, "declaration-first local initialization compiles"); return; }
    const auto procedure = std::ranges::find_if(compiled->typed.procedures, [](const auto& item) {
        return item.name == "calculate";
    });
    tt::expect(procedure != compiled->typed.procedures.end() &&
               compiled->typed.blocks[procedure->body].declarations.size() == 2 &&
               compiled->typed.symbols[compiled->typed.blocks[procedure->body].declarations[0].symbol].name == "a" &&
               compiled->typed.symbols[compiled->typed.blocks[procedure->body].declarations[1].symbol].name == "b",
               "High IR retains declaration order independently of the executable statements");
    auto machine = impl::MidExecutor::load(std::move(*compiled));
    if (!machine) { tt::expect(false, "local-initializer Mid IR loads"); return; }
    const auto state = machine->run(10'000);
    bool observed = false;
    for (const auto& [name, value] : machine->last_snapshot().outputs)
        if (name == "result" && value.scalar == 15) observed = true;
    tt::expect(state && *state == impl::MidExecutionState::presented && observed,
               "local initializers run in declaration order before statements");
}

void local_default_initialization_and_lexical_visibility() {
    constexpr std::string_view source =
        "struct Pair { int value; bool flag; }; output int result; "
        "procedure calculate() { Pair pair; int cells[2]; int a; "
        "int b = a + 5; result = b + pair.value + cells[0]; } "
        "calculate(); present();";
    auto compiled = facio::compiler::compile(source);
    tt::expect(bool(compiled), "uninitialized ordinary locals are default-initialized recursively");
    if (!compiled) return;
    auto machine = impl::MidExecutor::load(std::move(*compiled));
    if (!machine) { tt::expect(false, "default-initialization Mid IR loads"); return; }
    const auto state = machine->run(10'000);
    bool observed = false;
    for (const auto& [name, value] : machine->last_snapshot().outputs)
        if (name == "result" && value.scalar == 5) observed = true;
    tt::expect(state && *state == impl::MidExecutionState::presented && observed,
               "earlier zero-initialized locals may be read by later initializers");

    constexpr std::string_view early =
        "procedure bad() { int b = a + 5; int a; } bad();";
    const auto unseen = facio::compiler::compile(early);
    tt::expect(!unseen && unseen.error().code == facio::compiler::CompileError::unknown_name &&
               unseen.error().origin.begin == early.find("a + 5"),
               "a later local is invisible to an earlier initializer");
}

void forward_bound_types_and_functions_supply_initializers() {
    constexpr std::string_view source =
        "struct Buffer { int cells[COUNT]; }; "
        "int value = NEXT + 1; output int result; "
        "const int NEXT = calculate(); const int COUNT = 2; "
        "consteval function int calculate() { return 2; } "
        "result = value; present();";
    auto compiled = facio::compiler::compile(source);
    tt::expect(bool(compiled), "earlier layouts and initializers resolve later constants and functions");
    if (!compiled) return;
    auto machine = impl::MidExecutor::load(std::move(*compiled));
    if (!machine) { tt::expect(false, "forward dependency Mid IR loads"); return; }
    const auto state = machine->run(10'000);
    bool observed = false;
    for (const auto& [name, value] : machine->last_snapshot().outputs)
        if (name == "result" && value.scalar == 3) observed = true;
    tt::expect(state && *state == impl::MidExecutionState::presented && observed,
               "later compile-time values are materialized before an earlier global initializer runs");
}

void global_initializer_can_call_later_consteval_function() {
    constexpr std::string_view source =
        "int value = calculate(); output int result; "
        "consteval function int calculate() { return 7; } "
        "result = value; present();";
    auto compiled = facio::compiler::compile(source);
    tt::expect(bool(compiled), "a global initializer can call a later compile-time function");
    if (!compiled) return;
    auto machine = impl::MidExecutor::load(std::move(*compiled));
    tt::expect(bool(machine), "the materialized global initializer loads");
    if (!machine) return;
    const auto state = machine->run(10'000);
    bool observed = false;
    for (const auto& [name, value] : machine->last_snapshot().outputs)
        if (name == "result" && value.scalar == 7) observed = true;
    tt::expect(state && *state == impl::MidExecutionState::presented && observed,
               "the later function initializes the global before entry execution");
}

void forward_constant_chain_materializes_later_function_value() {
    constexpr std::string_view source =
        "const int A = B + 1; const int B = calculate(); output int result; "
        "consteval function int calculate() { return 2; } "
        "result = A; present();";
    auto compiled = facio::compiler::compile(source);
    tt::expect(bool(compiled), "a forward constant may depend on a later compile-time result");
    if (!compiled) return;
    auto machine = impl::MidExecutor::load(std::move(*compiled));
    if (!machine) { tt::expect(false, "forward constant chain loads"); return; }
    const auto state = machine->run(10'000);
    bool observed = false;
    for (const auto& [name, value] : machine->last_snapshot().outputs)
        if (name == "result" && value.scalar == 3) observed = true;
    tt::expect(state && *state == impl::MidExecutionState::presented && observed,
               "dependent constants materialize in dependency order before entry execution");
}

void nested_local_shadowing_keeps_distinct_values() {
    constexpr std::string_view source =
        "output int result; procedure calculate() { int value = 10; "
        "{ int value = 3; result = value; } result += value; } "
        "calculate(); present();";
    auto compiled = facio::compiler::compile(source);
    tt::expect(bool(compiled), "a nested Block may shadow an earlier ordinary local");
    if (!compiled) return;
    auto machine = impl::MidExecutor::load(std::move(*compiled));
    if (!machine) { tt::expect(false, "shadowed-local Mid IR loads"); return; }
    const auto state = machine->run(10'000);
    bool observed = false;
    for (const auto& [name, value] : machine->last_snapshot().outputs)
        if (name == "result" && value.scalar == 13) observed = true;
    tt::expect(state && *state == impl::MidExecutionState::presented && observed,
               "the inner and outer locals retain separate initialized values");
}

void forward_cycles_and_duplicate_locals_still_fail() {
    const auto calls = facio::compiler::compile(
        "procedure A() { B(); } int value; procedure B() { A(); }");
    tt::expect(!calls && calls.error().code == facio::compiler::CompileError::recursive_call,
               "forward calls retain the callable cycle diagnostic");

    const auto types = facio::compiler::compile(
        "procedure use() { } struct A { B value; }; struct B { A value; };");
    tt::expect(!types && types.error().code == facio::compiler::CompileError::recursive_type,
               "forward record declarations retain by-value cycle rejection");

    const auto duplicate = facio::compiler::compile(
        "procedure p() { int x; int x; } p();");
    tt::expect(!duplicate && duplicate.error().code == facio::compiler::CompileError::duplicate_name,
               "two locals in one declaration region still conflict");

    constexpr std::string_view cyclic_constants =
        "const int A = B; const int B = A; output int result; result = A;";
    const auto constants = facio::compiler::compile(cyclic_constants);
    tt::expect(!constants &&
               constants.error().code == facio::compiler::CompileError::cyclic_compile_time_dependency &&
               constants.error().origin.begin == cyclic_constants.find("B = A") + 4 &&
               constants.error().cycles.size() == 1 &&
               constants.error().cycles[0].steps.size() == 2 &&
               constants.error().cycles[0].steps[0].from == "A" &&
               constants.error().cycles[0].steps[0].to == "B" &&
               constants.error().cycles[0].steps[1].from == "B" &&
               constants.error().cycles[0].steps[1].to == "A",
               "a forward constant cycle reports its real closed dependency edges");

    const auto self = facio::compiler::compile("const int A = A; output int result;");
    tt::expect(!self && self.error().code == facio::compiler::CompileError::cyclic_compile_time_dependency &&
               self.error().cycles.size() == 1 &&
               self.error().cycles[0].steps.size() == 1 &&
               self.error().cycles[0].steps[0].from == "A" &&
               self.error().cycles[0].steps[0].to == "A",
               "a direct constant self-dependency has a one-edge witness");

    const auto long_cycle = facio::compiler::compile(
        "const int A = B; const int B = C; const int C = A; output int result;");
    tt::expect(!long_cycle &&
               long_cycle.error().code == facio::compiler::CompileError::cyclic_compile_time_dependency &&
               long_cycle.error().cycles.size() == 1 &&
               long_cycle.error().cycles[0].steps.size() == 3,
               "a longer forward constant cycle preserves every dependency edge");

    const auto diamond = facio::compiler::compile(
        "const int C = 1; const int A = C + 1; const int B = C + 2; "
        "const int D = A + B; output int result; result = D;");
    tt::expect(bool(diamond), "a shared constant dependency diamond remains acyclic");

    constexpr std::string_view mixed =
        "const int C = value(); "
        "template<int N> requires (C > 0) struct Gate { int x; }; "
        "consteval function int value() { Gate<1> item; return 1; } "
        "Gate<1> root;";
    facio::compiler::CompileOptions cycle_limits;
    cycle_limits.max_template_instances = 16;
    cycle_limits.max_consteval_temporary_cells = 4'096;
    cycle_limits.max_consteval_aggregate_cells = 4'096;
    const auto mixed_cycle = facio::compiler::compile(mixed, cycle_limits);
    tt::expect(!mixed_cycle &&
               mixed_cycle.error().code == facio::compiler::CompileError::cyclic_compile_time_dependency &&
               mixed_cycle.error().cycles.size() == 1 &&
               mixed_cycle.error().cycles[0].steps.size() == 3 &&
               mixed_cycle.error().cycles[0].steps[0].from == "C" &&
               mixed_cycle.error().cycles[0].steps[0].to == "value" &&
               mixed_cycle.error().cycles[0].steps[0].source.begin == mixed.find("value()") &&
               mixed_cycle.error().cycles[0].steps[1].from == "value" &&
               mixed_cycle.error().cycles[0].steps[1].to == "Gate" &&
               mixed_cycle.error().cycles[0].steps[1].source.begin == mixed.find("Gate<1> item") &&
               mixed_cycle.error().cycles[0].steps[2].from == "Gate" &&
               mixed_cycle.error().cycles[0].steps[2].to == "C" &&
               mixed_cycle.error().cycles[0].steps[2].source.begin == mixed.find("C > 0"),
               "a mixed constant, Consteval and template cycle reports every source edge");

    constexpr std::string_view changing_key =
        "template<int N> struct Chain { Chain<N + 1> next; }; Chain<0> root;";
    const auto recursive_layout = facio::compiler::compile(changing_key, cycle_limits);
    tt::expect(!recursive_layout &&
               recursive_layout.error().code ==
                   facio::compiler::CompileError::cyclic_compile_time_dependency &&
               recursive_layout.error().cycles.size() == 1 &&
               recursive_layout.error().cycles[0].steps.size() == 1 &&
               recursive_layout.error().cycles[0].steps[0].from.starts_with("Chain<template#") &&
               recursive_layout.error().cycles[0].steps[0].to ==
                   recursive_layout.error().cycles[0].steps[0].from &&
               recursive_layout.error().cycles[0].steps[0].source.begin ==
                   changing_key.find("Chain<N + 1>"),
               "changing-key record recursion reports its declaration edge");

    std::string deep_prerequisite;
    for (int index = 0; index < FACIO_MAX_PREREQUISITE_DEPTH; ++index)
        deep_prerequisite += "const int C" + std::to_string(index) +
            " = C" + std::to_string(index + 1) + "; ";
    deep_prerequisite += "const int C" +
        std::to_string(FACIO_MAX_PREREQUISITE_DEPTH) +
        " = 1; output int result; result = C0;";
    const auto depth = facio::compiler::compile(deep_prerequisite, cycle_limits);
    tt::expect(!depth && depth.error().code == facio::compiler::CompileError::program_too_large,
               "the prerequisite LIFO stack rejects excessive depth before unbounded recursion");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"forward top-level declarations"> :
    jh::test::tiny_test::test_definition<"forward top-level declarations",
        &tests::forward_top_level_names_compile_and_execute> {};
template<> struct jh::test::tiny_test::test<"forward constant initialization"> :
    jh::test::tiny_test::test_definition<"forward constant initialization",
        &tests::forward_constant_initializer_uses_its_dependency> {};
template<> struct jh::test::tiny_test::test<"ordered local initialization"> :
    jh::test::tiny_test::test_definition<"ordered local initialization",
        &tests::local_initializers_keep_declaration_order> {};
template<> struct jh::test::tiny_test::test<"local default initialization"> :
    jh::test::tiny_test::test_definition<"local default initialization",
        &tests::local_default_initialization_and_lexical_visibility> {};
template<> struct jh::test::tiny_test::test<"forward declaration prerequisites"> :
    jh::test::tiny_test::test_definition<"forward declaration prerequisites",
        &tests::forward_bound_types_and_functions_supply_initializers> {};
template<> struct jh::test::tiny_test::test<"nested local shadowing"> :
    jh::test::tiny_test::test_definition<"nested local shadowing",
        &tests::nested_local_shadowing_keeps_distinct_values> {};
template<> struct jh::test::tiny_test::test<"forward consteval global initializer"> :
    jh::test::tiny_test::test_definition<"forward consteval global initializer",
        &tests::global_initializer_can_call_later_consteval_function> {};
template<> struct jh::test::tiny_test::test<"forward consteval constant chain"> :
    jh::test::tiny_test::test_definition<"forward consteval constant chain",
        &tests::forward_constant_chain_materializes_later_function_value> {};
template<> struct jh::test::tiny_test::test<"forward cycles and local duplicates"> :
    jh::test::tiny_test::test_definition<"forward cycles and local duplicates",
        &tests::forward_cycles_and_duplicate_locals_still_fail> {};
template<> struct jh::test::tiny_test::session<"declaration composition"> :
    jh::test::tiny_test::session_definition<"declaration composition",
        jh::test::tiny_test::test<"forward top-level declarations">,
        jh::test::tiny_test::test<"forward constant initialization">,
        jh::test::tiny_test::test<"ordered local initialization">,
        jh::test::tiny_test::test<"local default initialization">,
        jh::test::tiny_test::test<"forward declaration prerequisites">,
        jh::test::tiny_test::test<"nested local shadowing">,
        jh::test::tiny_test::test<"forward consteval global initializer">,
        jh::test::tiny_test::test<"forward consteval constant chain">,
        jh::test::tiny_test::test<"forward cycles and local duplicates">> {};
namespace tests { [[maybe_unused]] const tt::session<"declaration composition"> registered{}; }
