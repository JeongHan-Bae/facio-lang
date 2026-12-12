#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "backends/gnu89/lowering/frame_layout.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace target = facio::compiler::backends::gnu89_target;
namespace h = facio::compiler::domain::typed_ir;

void weighted_call_graph_layout() {
    auto compiled = facio::compiler::compile(
        "output int p[12]; "
        "procedure C() { int c[16]; } "
        "procedure A() { int a[8]; C(); } "
        "procedure B() { int b[20]; } "
        "{ int e[4]; A(); B(); }"
    );
    tt::expect(bool(compiled), "static-layout source compiles");
    if (!compiled) return;
    auto layout = target::StaticFrameLayout::plan(*compiled, 40);
    tt::expect(bool(layout), "40-cell object budget accepts the weighted call graph");
    if (!layout) return;
    const auto& procedures = compiled->typed.procedures;
    const auto owner = [&](std::string_view name) {
        const auto found = std::ranges::find_if(procedures,
            [&](const h::Procedure& procedure) { return procedure.name == name; });
        return static_cast<std::size_t>(found - procedures.begin() + 1);
    };
    const auto a = owner("A");
    const auto b = owner("B");
    const auto c = owner("C");
    tt::expect(a < layout->owners.size() && b < layout->owners.size() &&
               c < layout->owners.size(),
               "all source procedures retain owner identities");
    if (a >= layout->owners.size() || b >= layout->owners.size() ||
        c >= layout->owners.size()) return;
    tt::expect(layout->persistent_cells == 12 &&
               layout->owners[0].cells == 4 &&
               layout->owners[a].cells == 8 &&
               layout->owners[b].cells == 20 &&
               layout->owners[c].cells == 16,
               "persistent storage and each lexical frame have exact widths");
    tt::expect(layout->owners[a].base == 4 &&
               layout->owners[b].base == 4 &&
               layout->owners[c].base == 12 &&
               layout->work_cells == 28 &&
               layout->total_object_cells == 40,
               "weighted longest-path bases share unrelated frames without overlap");
    tt::expect(layout->owners[c].base >=
                   layout->owners[a].base + layout->owners[a].cells &&
               layout->owners[a].base >= layout->owners[0].cells &&
               layout->owners[b].base >= layout->owners[0].cells,
               "every active caller and callee occupy disjoint intervals");
    tt::expect(layout->work_start == 12 &&
               layout->scratch_start == 40 &&
               layout->return_cells == 3 &&
               layout->pending_input_cells == 0 &&
               layout->published_output_cells == 12 &&
               layout->published_staging_cells == 12 &&
               layout->transfer_cells == 4 &&
               layout->control_cells == 18 &&
               layout->owners[a].return_slot &&
               layout->owners[b].return_slot &&
               layout->owners[c].return_slot &&
               layout->total_state_cells > layout->total_object_cells,
               "state report includes expression, place, return, frame and control regions");
    const auto limited = target::StaticFrameLayout::plan(*compiled, 39);
    tt::expect(!limited && limited.error() == facio::compiler::CompileError::program_too_large,
               "one cell below the exact object requirement is rejected");
    const auto state_limited = target::StaticFrameLayout::plan(
        *compiled, 40, layout->total_state_cells - 1);
    tt::expect(!state_limited && state_limited.error() ==
                   facio::compiler::CompileError::program_too_large,
               "complete state limit includes target-owned buffers and controls");
}

void lexical_siblings_share_slots() {
    auto compiled = facio::compiler::compile(
        "input bool choose; output int result; "
        "procedure branch() { int kept; "
        "if (choose) { int left[6]; kept = left[0]; } "
        "else { int right[9]; kept = right[0]; } "
        "result = kept; } branch(); present();"
    );
    tt::expect(bool(compiled), "branch-frame source compiles");
    if (!compiled) return;
    auto layout = target::StaticFrameLayout::plan(*compiled, 100);
    tt::expect(bool(layout), "branch-frame program has a layout");
    if (!layout) return;
    const auto find_slot = [&](std::string_view name) {
        return std::ranges::find_if(layout->slots,
            [&](const target::ObjectSlot& slot) {
                return compiled->typed.symbols[slot.symbol].name == name;
            });
    };
    const auto left = find_slot("left");
    const auto right = find_slot("right");
    tt::expect(left != layout->slots.end() && right != layout->slots.end() &&
               left->offset == right->offset &&
               left->cells == 6 && right->cells == 9,
               "mutually exclusive branch objects reuse the same frame offset");
    tt::expect(layout->owners.size() >= 2 && layout->owners[1].cells == 10,
               "parent local survives both branches while child peak is the larger sibling");
}

void generated_calls_keep_distinct_owners() {
    auto compiled = facio::compiler::compile(
        "output int result; "
        "procedure assign(int value, into int destination) { destination = value; } "
        "assign(1, result); assign(2, result); present();"
    );
    tt::expect(bool(compiled), "two-call into source compiles");
    if (!compiled) return;
    auto layout = target::StaticFrameLayout::plan(*compiled, 100);
    tt::expect(bool(layout), "generated into trampolines and clones receive frames");
    if (!layout) return;
    std::size_t generated_reachable = 0;
    for (std::size_t id = 0; id < compiled->typed.procedures.size(); ++id)
        if (compiled->typed.procedures[id].name.find("$into$") !=
                std::string::npos && layout->owners[id + 1].reachable)
            ++generated_reachable;
    tt::expect(generated_reachable == 4,
               "both call sites retain their own reachable trampoline and clone owners");
    tt::expect(std::ranges::all_of(layout->owners,
        [](const target::OwnerFrame& owner) {
            return !owner.reachable || owner.base + owner.cells <= 100;
        }), "generated owner frames remain within the configured object budget");
}

void zero_object_workspace_is_valid() {
    auto compiled = facio::compiler::compile("halt();");
    tt::expect(bool(compiled), "terminal empty-state source compiles");
    if (!compiled) return;
    auto layout = target::StaticFrameLayout::plan(*compiled, 0);
    tt::expect(layout && layout->persistent_cells == 0 &&
               layout->work_cells == 0 && layout->total_object_cells == 0 &&
               layout->total_state_cells == 22,
               "no named objects requires no object cells even though primitive types exist");
    const auto too_small = target::StaticFrameLayout::plan(*compiled, 0, 21);
    tt::expect(!too_small && too_small.error() ==
                   facio::compiler::CompileError::program_too_large,
               "zero-object programs still account for fixed host control fields");
}

void borrowed_record_formal_has_no_object_slot() {
    auto compiled = facio::compiler::compile(
        "struct Pair { int x; int y; }; output int seen; "
        "procedure observe(const Pair value) { seen = value.x; } "
        "{ Pair pair; pair.x = 3; observe(pair); present(); }");
    tt::expect(bool(compiled), "private-record borrow source compiles");
    if (!compiled) return;
    const auto formal = std::ranges::find_if(compiled->typed.symbols,
        [](const h::Symbol& symbol) { return symbol.name == "value"; });
    tt::expect(formal != compiled->typed.symbols.end(), "record formal survives in typed IR");
    if (formal == compiled->typed.symbols.end()) return;
    const auto symbol = static_cast<h::SymbolId>(formal - compiled->typed.symbols.begin());
    auto layout = target::StaticFrameLayout::plan(*compiled, 100);
    tt::expect(bool(layout), "borrowed record has a GNU89 layout");
    if (!layout) return;
    tt::expect(symbol < layout->formal_binding_slots.size() &&
               layout->formal_binding_slots[symbol] &&
               std::ranges::none_of(layout->slots,
                   [&](const target::ObjectSlot& slot) {
                       return slot.symbol == symbol;
                   }),
               "all-borrow formal uses one binding address and no whole-record object slot");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"weighted call graph layout"> :
    jh::test::tiny_test::test_definition<"weighted call graph layout",
        &tests::weighted_call_graph_layout> {};
template<> struct jh::test::tiny_test::test<"lexical sibling slots"> :
    jh::test::tiny_test::test_definition<"lexical sibling slots",
        &tests::lexical_siblings_share_slots> {};
template<> struct jh::test::tiny_test::test<"generated call owners"> :
    jh::test::tiny_test::test_definition<"generated call owners",
        &tests::generated_calls_keep_distinct_owners> {};
template<> struct jh::test::tiny_test::test<"zero object workspace"> :
    jh::test::tiny_test::test_definition<"zero object workspace",
        &tests::zero_object_workspace_is_valid> {};
template<> struct jh::test::tiny_test::test<"borrowed formal storage"> :
    jh::test::tiny_test::test_definition<"borrowed formal storage",
        &tests::borrowed_record_formal_has_no_object_slot> {};
template<> struct jh::test::tiny_test::session<"GNU89 frame layout"> :
    jh::test::tiny_test::session_definition<"GNU89 frame layout",
        jh::test::tiny_test::test<"weighted call graph layout">,
        jh::test::tiny_test::test<"lexical sibling slots">,
        jh::test::tiny_test::test<"generated call owners">,
        jh::test::tiny_test::test<"zero object workspace">,
        jh::test::tiny_test::test<"borrowed formal storage"> > {};
namespace tests { [[maybe_unused]] const tt::session<"GNU89 frame layout"> registered{}; }
