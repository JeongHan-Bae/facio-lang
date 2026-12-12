#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "backends/gnu89/pipeline.hpp"
#include "implementations/lowering/mid_executor.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace g = facio::compiler::backends::gnu89_target;
namespace h = facio::compiler::domain::typed_ir;
namespace m = facio::compiler::domain::mid_ir;
namespace impl = facio::compiler::implementations;

enum class PathKind { indexed, scalar, fixed };

void check(std::string_view source, std::string_view label,
           PathKind kind) {
    auto program = facio::compiler::compile(source);
    tt::expect(bool(program), label);
    if (!program) return;
    auto artifact = g::Pipeline{}.generate(*program);
    tt::expect(bool(artifact), "GNU89 consumes the resolved constant path");
    std::optional<h::SymbolId> input_id;
    h::TypeId input_type = 0;
    if (kind != PathKind::fixed) {
        const auto found = std::ranges::find_if(program->typed.symbols,
            [](const h::Symbol& item) {
                return item.kind == h::SymbolKind::input;
            });
        if (found == program->typed.symbols.end()) return;
        input_id = static_cast<h::SymbolId>(
            found - program->typed.symbols.begin());
        input_type = found->type;
    }
    auto machine = impl::MidExecutor::load(std::move(*program));
    tt::expect(bool(machine), "resolved constant Mid IR loads independently");
    if (!machine) return;
    std::optional<facio::compiler::domain::SourceSpan> first_bounds;
    for (const std::int32_t index : {-1, 0, 1, 2}) {
        if (kind == PathKind::fixed && index != 0) continue;
        auto reset = machine->reset();
        tt::expect(bool(reset), "constant-path MidExecutor resets");
        if (!reset) return;
        if (input_id) {
            auto submitted = machine->submit_input(*input_id,
                m::ConstantValue{input_type, index});
            tt::expect(bool(submitted), "constant-path input is accepted");
            if (!submitted) return;
        }
        auto event = machine->run(10'000);
        const bool out_of_bounds = kind == PathKind::indexed &&
            (index < 0 || index >= 2);
        if (out_of_bounds) {
            tt::expect(!event && event.error() ==
                           impl::MidExecutionError::array_bounds &&
                       machine->last_snapshot().outputs.empty() &&
                       machine->last_trap().has_value(),
                       "an out-of-range constant path faults before publication");
            if (machine->last_trap()) {
                if (first_bounds)
                    tt::expect(first_bounds->begin ==
                                   machine->last_trap()->source.begin &&
                               first_bounds->end ==
                                   machine->last_trap()->source.end,
                               "both bounds faults keep the same source path");
                else first_bounds = machine->last_trap()->source;
            }
        } else {
            const auto expected = kind == PathKind::indexed
                ? (index == 0 ? 11 : 22) : 22;
            tt::expect(event && *event == impl::MidExecutionState::presented &&
                       machine->last_snapshot().outputs.size() == 1 &&
                       machine->last_snapshot().outputs[0].second.scalar ==
                           expected,
                       "a valid constant path publishes the expected element");
        }
    }
}

void named_global_array() {
    check("input int i; output int r; "
          "const int t[2] = [11, 22]; r = t[i]; present();",
          "named global constant array compiles to Mid IR", PathKind::indexed);
}

void anonymous_consteval_array() {
    check("input int i; output int r; "
          "consteval function int[2] make() { return [11, 22]; } "
          "r = make()[i]; present();",
          "anonymous Consteval array compiles to Mid IR", PathKind::indexed);
}

void anonymous_fixed_element() {
    check("output int r; "
          "consteval function int[2] make() { return [11, 22]; } "
          "r = make()[1]; present();",
          "fixed Consteval element compiles to Mid IR", PathKind::fixed);
}

void local_constant_array() {
    check("input int i; output int r; "
          "procedure p() { const int t[2] = [11, 22]; r = t[i]; } "
          "p(); present();",
          "local constant array compiles to Mid IR", PathKind::indexed);
}

void local_constant_scalar() {
    check("input int i; output int r; "
          "procedure p() { const int t = 22; r = t; } "
          "p(); present();",
          "local constant scalar compiles to Mid IR", PathKind::scalar);
}

void nested_constant_index_folds() {
    constexpr std::string_view source =
        "output int r; const int t[2] = [11, 22]; "
        "const int u[1] = [1]; r = t[u[0]]; present();";
    auto program = facio::compiler::compile(source);
    tt::expect(bool(program), "nested constant path compiles");
    if (!program) return;
    const auto table = std::ranges::find_if(program->typed.symbols,
        [](const h::Symbol& symbol) { return symbol.name == "t"; });
    if (table == program->typed.symbols.end()) return;
    const auto table_id = static_cast<h::SymbolId>(
        table - program->typed.symbols.begin());
    const auto unresolved = std::ranges::count_if(program->typed.values,
        [&](const h::Value& value) {
            const auto* projected =
                std::get_if<h::ProjectedRead>(&value.node);
            return projected && projected->root == table_id;
        });
    const auto folded = std::ranges::count_if(program->typed.values,
        [](const h::Value& value) {
            const auto* scalar =
                std::get_if<h::MaterializedScalar>(&value.node);
            return scalar && scalar->value == 22;
        });
    tt::expect(unresolved == 0 && folded >= 1,
               "a proved inner constant index folds the outer lookup");
    check(source, "nested constant path remains executable", PathKind::fixed);
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"named constant array path"> :
    jh::test::tiny_test::test_definition<"named constant array path",
        &tests::named_global_array> {};
template<> struct jh::test::tiny_test::test<"anonymous constant array path"> :
    jh::test::tiny_test::test_definition<"anonymous constant array path",
        &tests::anonymous_consteval_array> {};
template<> struct jh::test::tiny_test::test<"anonymous fixed element"> :
    jh::test::tiny_test::test_definition<"anonymous fixed element",
        &tests::anonymous_fixed_element> {};
template<> struct jh::test::tiny_test::test<"local constant array path"> :
    jh::test::tiny_test::test_definition<"local constant array path",
        &tests::local_constant_array> {};
template<> struct jh::test::tiny_test::test<"local constant scalar path"> :
    jh::test::tiny_test::test_definition<"local constant scalar path",
        &tests::local_constant_scalar> {};
template<> struct jh::test::tiny_test::test<"nested constant index"> :
    jh::test::tiny_test::test_definition<"nested constant index",
        &tests::nested_constant_index_folds> {};
template<> struct jh::test::tiny_test::session<"Mid constant paths"> :
    jh::test::tiny_test::session_definition<"Mid constant paths",
        jh::test::tiny_test::test<"named constant array path">,
        jh::test::tiny_test::test<"anonymous constant array path">,
        jh::test::tiny_test::test<"anonymous fixed element">,
        jh::test::tiny_test::test<"local constant array path">,
        jh::test::tiny_test::test<"local constant scalar path">,
        jh::test::tiny_test::test<"nested constant index"> > {};
namespace tests { [[maybe_unused]] const tt::session<"Mid constant paths"> registered{}; }
