#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "implementations/lowering/mid_executor.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace h = facio::compiler::domain::typed_ir;
namespace m = facio::compiler::domain::mid_ir;
namespace impl = facio::compiler::implementations;

struct Result {
    std::vector<std::int32_t> frames;
    bool halted = false;
    std::optional<impl::MidExecutionError> fault;
    std::optional<facio::compiler::domain::SourceSpan> fault_source;
};

[[nodiscard]] std::optional<Result> run(m::Program program,
                                        std::uint64_t budget,
                                        std::optional<std::int32_t> input = std::nullopt) {
    std::optional<h::SymbolId> input_id;
    h::TypeId input_type = 0;
    if (input) {
        const auto found = std::ranges::find_if(program.typed.symbols,
            [](const h::Symbol& symbol) {
                return symbol.kind == h::SymbolKind::input;
            });
        if (found == program.typed.symbols.end()) return std::nullopt;
        input_id = static_cast<h::SymbolId>(found - program.typed.symbols.begin());
        input_type = found->type;
    }
    auto machine = impl::MidExecutor::load(std::move(program));
    if (!machine) return std::nullopt;
    if (input && !machine->submit_input(*input_id,
            m::ConstantValue{input_type, *input})) return std::nullopt;
    Result result;
    for (std::size_t dispatch = 0; dispatch < 10'000; ++dispatch) {
        auto event = machine->run(budget);
        if (!event) {
            result.fault = event.error();
            if (machine->last_trap())
                result.fault_source = machine->last_trap()->source;
            return result;
        }
        if (*event == impl::MidExecutionState::presented) {
            if (machine->last_snapshot().outputs.size() != 1)
                return std::nullopt;
            result.frames.push_back(
                machine->last_snapshot().outputs[0].second.scalar);
        } else if (*event == impl::MidExecutionState::halted) {
            result.halted = true;
            return result;
        } else if (*event != impl::MidExecutionState::budget_exhausted &&
                   *event != impl::MidExecutionState::yielded)
            return std::nullopt;
    }
    return std::nullopt;
}

void wrapper_blocks_compress_without_changing_execution() {
    constexpr std::string_view source =
        "output int result; { { result = 7; } } present();";
    const auto optimized = facio::compiler::compile(source);
    tt::expect(bool(optimized), "wrapper program compiles");
    if (!optimized) return;
    tt::expect(std::ranges::count_if(optimized->code,
                   [](const m::Instruction& instruction) {
                       return instruction.op == m::Op::enter_block;
                   }) == 0,
               "transparent wrappers disappear from exported code");
    for (const auto budget : {std::uint64_t{1}, std::uint64_t{100}}) {
        const auto after = run(*optimized, budget);
        tt::expect(after && after->halted &&
                   after->frames == std::vector<std::int32_t>{7},
                   "compressed wrappers preserve frames under sliced execution");
    }
}

void control_roles_and_resumes_survive_compression() {
    auto program = facio::compiler::compile(
        "output int result; "
        "for (int i = 0; i < 2; i += 1) { { result += 1; yield(); } } "
        "present();");
    tt::expect(bool(program), "nested for and suspension witness compiles");
    if (!program) return;
    const auto& scopes = program->typed.scopes;
    const auto role = [&](facio::compiler::domain::scope::ScopeKind kind) {
        return std::ranges::any_of(scopes, [&](const auto& scope) {
            return scope.kind == kind;
        });
    };
    tt::expect(role(facio::compiler::domain::scope::ScopeKind::for_header) &&
               role(facio::compiler::domain::scope::ScopeKind::for_iteration) &&
               role(facio::compiler::domain::scope::ScopeKind::for_body),
               "for control roles remain after wrapper compression");
    for (const auto budget : {std::uint64_t{1}, std::uint64_t{100}}) {
        const auto after = run(*program, budget);
        tt::expect(after && after->halted &&
                   after->frames == std::vector<std::int32_t>{2},
                   "yield and for-step resume preserve the complete frame");
    }
}

void generated_binding_and_fault_origin_survive_compression() {
    auto into = facio::compiler::compile(
        "output int result; procedure put(into int dst) { dst = 7; } "
        "{ { put(result); } } present();");
    tt::expect(bool(into), "wrapped into call compiles");
    if (!into) return;
    for (const auto budget : {std::uint64_t{1}, std::uint64_t{100}}) {
        const auto after = run(*into, budget);
        tt::expect(after && after->halted &&
                   after->frames == std::vector<std::int32_t>{7},
                   "into writes the same caller place after wrapper compression");
    }

    auto fault = facio::compiler::compile(
        "input int divisor; output int result; "
        "{ { result = 1 / divisor; } } present();");
    tt::expect(bool(fault), "wrapped trap witness compiles");
    if (!fault) return;
    const auto after = run(*fault, 1, 0);
    tt::expect(after &&
               after->fault == impl::MidExecutionError::division_by_zero &&
               after->frames.empty() && after->fault_source &&
               after->fault_source->end > after->fault_source->begin,
               "compressed wrapper retains the first fault and source location");
}

void named_sibling_scopes_keep_independent_bindings() {
    auto program = facio::compiler::compile(
        "output int result; { int x = 1; result = x; } "
        "{ int x = 2; result += x; } present();");
    tt::expect(bool(program), "named sibling scopes compile");
    if (!program) return;
    const auto after = run(*program, 1);
    tt::expect(after && after->halted &&
               after->frames == std::vector<std::int32_t>{3},
               "sibling bindings still initialize independently");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"transparent wrapper compression"> :
    jh::test::tiny_test::test_definition<"transparent wrapper compression",
        &tests::wrapper_blocks_compress_without_changing_execution> {};
template<> struct jh::test::tiny_test::test<"scope control roles and resume"> :
    jh::test::tiny_test::test_definition<"scope control roles and resume",
        &tests::control_roles_and_resumes_survive_compression> {};
template<> struct jh::test::tiny_test::test<"scope binding and fault origin"> :
    jh::test::tiny_test::test_definition<"scope binding and fault origin",
        &tests::generated_binding_and_fault_origin_survive_compression> {};
template<> struct jh::test::tiny_test::test<"named sibling scopes"> :
    jh::test::tiny_test::test_definition<"named sibling scopes",
        &tests::named_sibling_scopes_keep_independent_bindings> {};
template<> struct jh::test::tiny_test::session<"Mid transparent scopes"> :
    jh::test::tiny_test::session_definition<"Mid transparent scopes",
        jh::test::tiny_test::test<"transparent wrapper compression">,
        jh::test::tiny_test::test<"scope control roles and resume">,
        jh::test::tiny_test::test<"scope binding and fault origin">,
        jh::test::tiny_test::test<"named sibling scopes"> > {};
namespace tests { [[maybe_unused]] const tt::session<"Mid transparent scopes"> registered{}; }
