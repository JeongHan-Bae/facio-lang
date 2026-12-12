#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "backends/subleq/lowering/op_lowering.hpp"
#include "backends/subleq/lowering/op_executor.hpp"

#include <algorithm>
#include <ranges>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace target = facio::compiler::backends::subleq_target;

void borrowed_record_executes_without_formal_copy() {
    auto middle = facio::compiler::compile(
        "struct Pair { int x; int y; }; output int seen; "
        "procedure observe(const Pair value) { seen = value.x; } "
        "{ Pair pair; pair.x = 3; observe(pair); present(); }");
    tt::expect(bool(middle), "borrow source compiles to public Mid IR");
    if (!middle) return;
    auto operations = target::OpLowering::lower(*middle);
    tt::expect(bool(operations), "borrow binding reaches Op IR");
    if (!operations) return;
    const auto formal = std::ranges::find_if(operations->symbols,
        [](const auto& symbol) { return symbol.name == "value"; });
    tt::expect(formal != operations->symbols.end(), "formal identity survives lowering");
    if (formal == operations->symbols.end()) return;
    const auto id = static_cast<std::size_t>(formal - operations->symbols.begin());
    auto machine = target::OpExecutor::load(std::move(*operations));
    tt::expect(bool(machine), "OpExecutor loads the bound program");
    if (!machine) return;
    bool published = false;
    for (std::size_t step = 0; step < 1000; ++step) {
        auto event = machine->run(1);
        if (!event) break;
        if (*event == target::OpExecutionState::presented) {
            published = true;
            break;
        }
    }
    tt::expect(published && machine->last_snapshot().outputs.size() == 1 &&
               machine->last_snapshot().outputs[0].second.scalar == 3,
               "OpExecutor reads the original caller record through the binding");
    tt::expect(id < machine->storage().size() &&
               machine->storage()[id].fields.size() == 2 &&
               machine->storage()[id].fields[0].second.scalar == 0,
               "the read-only formal's own value storage remains untouched");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"borrowed record execution"> :
    jh::test::tiny_test::test_definition<"borrowed record execution",
        &tests::borrowed_record_executes_without_formal_copy> {};
template<> struct jh::test::tiny_test::session<"Op borrow composed"> :
    jh::test::tiny_test::session_definition<"Op borrow composed",
        jh::test::tiny_test::test<"borrowed record execution"> > {};
namespace tests { [[maybe_unused]] const tt::session<"Op borrow composed"> registered{}; }
