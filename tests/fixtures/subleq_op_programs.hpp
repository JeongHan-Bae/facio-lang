#pragma once

#include "lowering_programs.hpp"
#include "backends/subleq/op_ir/program.hpp"

namespace subleq::tests::fixtures {
namespace o = facio::compiler::backends::subleq_target::op_ir;

inline o::Program op_sum() {
    o::Program p;
    p.types = {{o::TypeKind::int32, {0}, 0, {}},
               {o::TypeKind::boolean, {0}, 0, {}}};
    p.symbols = {{"answer", {0}, o::SymbolKind::output}};
    p.source_sites = {{1, 27}};
    p.value_types = {{0}, {0}, {0}, {0}};
    p.place_types = {{0}};
    p.value_count = 4;
    p.place_count = 1;
    p.operations = {
        {o::LocateRoot{{0}, 0}, {}, {0}},
        {o::CheckDisjoint{{{0}}}, o::Effect{.may_trap = true}, {0}},
        {o::Scalar{{0}, {0}, 40}, {}, {0}},
        {o::Scalar{{1}, {0}, 2}, {}, {0}},
        {o::Binary{{2}, o::BinaryOp::add, {0}, {1}, false}, {}, {0}},
        {o::PrepareValue{{3}, {2}}, {}, {0}},
        {o::Commit{{0}, {3}}, o::Effect{.writes_state = true}, {0}},
        {o::Present{}, o::Effect{.may_suspend = true, .publishes = true}, {0}},
        {o::Halt{}, o::Effect{.terminates = true}, {0}},
    };
    return p;
}
} // namespace subleq::tests::fixtures
