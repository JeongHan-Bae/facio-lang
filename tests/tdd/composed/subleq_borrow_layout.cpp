#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "backends/subleq/lowering/op_lowering.hpp"
#include "backends/subleq/lowering/machine_layout.hpp"

#include <algorithm>
#include <ranges>
#include <string>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace target = facio::compiler::backends::subleq_target;

void all_borrow_record_formal_uses_address_only() {
    auto middle = facio::compiler::compile(
        "struct Pair { int x; int y; }; output int seen; "
        "procedure observe(const Pair value) { seen = value.x; } "
        "{ Pair pair; pair.x = 3; observe(pair); present(); }");
    tt::expect(bool(middle), "private-record source compiles to public Mid IR");
    if (!middle) return;
    auto op = target::OpLowering::lower(*middle);
    tt::expect(bool(op), "borrow binding lowers to SUBLEQ Op IR");
    if (!op) return;
    auto layout = target::MachineLayoutBuilder::build(*op);
    tt::expect(bool(layout), "borrow binding receives a machine layout");
    if (!layout) return;
    const auto found = std::ranges::find_if(op->symbols,
        [](const auto& symbol) { return symbol.name == "value"; });
    tt::expect(found != op->symbols.end(), "read-only formal survives in Op IR");
    if (found == op->symbols.end()) return;
    const auto id = static_cast<std::size_t>(found - op->symbols.begin());
    if (id + 1 == layout->symbols.size() && layout->values.empty()) {
        tt::expect(false, "layout has a following region to measure formal width");
        return;
    }
    const auto next = id + 1 < layout->symbols.size()
        ? layout->symbols[id + 1] : layout->values.front();
    tt::expect(id < layout->formal_binding_addresses.size() &&
               layout->formal_binding_addresses[id] &&
               layout->symbols[id] == next,
               "all-borrow formal has an address Cell and zero whole-record storage");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"record formal storage"> :
    jh::test::tiny_test::test_definition<"record formal storage",
        &tests::all_borrow_record_formal_uses_address_only> {};
template<> struct jh::test::tiny_test::session<"SUBLEQ borrow layout"> :
    jh::test::tiny_test::session_definition<"SUBLEQ borrow layout",
        jh::test::tiny_test::test<"record formal storage"> > {};
namespace tests { [[maybe_unused]] const tt::session<"SUBLEQ borrow layout"> registered{}; }
