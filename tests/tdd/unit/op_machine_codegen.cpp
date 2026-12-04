#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>
#include "fixtures/subleq_op_programs.hpp"
#include "backends/subleq/codegen/op_machine_codegen.hpp"
#include "backends/subleq/assembler/symbolic_assembler.hpp"
#include "backends/subleq/lowering/machine_layout.hpp"

#include <algorithm>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace backend = facio::compiler::backends::subleq_target;
namespace o = facio::compiler::backends::subleq_target::op_ir;

void direct_op_target() {
    auto op = subleq::tests::fixtures::op_sum();
    auto symbolic = backend::OpMachineCodegen::generate(op);
    tt::expect(bool(symbolic) && symbolic->instructions.size() > op.operations.size(),
               "hand-built OpIR expands into multiple real SUBLEQ triples");
    if (!symbolic) return;
    auto image = backend::SymbolicAssembler::assemble(*symbolic);
    tt::expect(bool(image) && image->exports.size() == 1 &&
               image->exports[0].access == "read" &&
               image->entry_point < image->image.size(),
               "machine addresses and output export resolve after expansion");
    if (!image) return;
    tt::expect(image->diagnostic.has_value() &&
               image->diagnostic->reason_address < image->memory_cells &&
               image->diagnostic->site_address < image->memory_cells &&
               image->source_sites.size() == op.source_sites.size(),
               "assembler preserves diagnostic addresses and source sites");
    const bool present = std::find(image->image.begin(), image->image.end(),
                                   static_cast<subleq::Cell>(subleq::ControlTarget::present)) != image->image.end();
    const bool halt = std::find(image->image.begin(), image->image.end(),
                                static_cast<subleq::Cell>(subleq::ControlTarget::halt)) != image->image.end();
    tt::expect(present && halt, "event operations use versioned negative-branch control ABI");
}

void operation_errors() {
    auto op = subleq::tests::fixtures::op_sum();
    auto* binary = std::get_if<o::Binary>(&op.operations[4].node);
    tt::expect(binary != nullptr, "fixture contains binary operator");
    if (!binary) return;
    binary->op = o::BinaryOp::multiply;
    auto result = backend::OpMachineCodegen::generate(op);
    tt::expect(result && result->instructions.size() > op.operations.size(),
               "multiplication expands into real SUBLEQ instructions");
    op = subleq::tests::fixtures::op_sum();
    op.operations[4].site = o::SourceSiteId{99};
    result = backend::OpMachineCodegen::generate(op);
    tt::expect(!result && result.error() == facio::compiler::CompileError::invalid_semantic_ast,
               "bad source reference is rejected before code emission");
}

void direct_dynamic_index_target() {
    o::Program op;
    op.types = {{o::TypeKind::int32, {0}, 0, {}},
                {o::TypeKind::boolean, {0}, 0, {}},
                {o::TypeKind::array, {0}, 3, {}}};
    op.symbols = {{"data", {2}, o::SymbolKind::output},
                  {"index", {0}, o::SymbolKind::input}};
    op.source_sites = {{10, 15}};
    op.value_types = {{0}, {0}, {0}};
    op.place_types = {{2}, {0}, {0}};
    op.value_count = 3;
    op.place_count = 3;
    op.operations = {
        {o::LocateRoot{{0}, 0}, {}, {0}},
        {o::LocateRoot{{1}, 1}, {}, {0}},
        {o::Read{{0}, {1}}, o::Effect{.reads_state = true}, {0}},
        {o::LocateIndex{{2}, {0}, {0}}, o::Effect{.may_trap = true}, {0}},
        {o::CheckDisjoint{{{2}}}, o::Effect{.may_trap = true}, {0}},
        {o::Scalar{{1}, {0}, 7}, {}, {0}},
        {o::PrepareValue{{2}, {1}}, {}, {0}},
        {o::Commit{{2}, {2}}, o::Effect{.writes_state = true}, {0}},
        {o::Present{}, o::Effect{.may_suspend = true, .publishes = true}, {0}},
        {o::Halt{}, o::Effect{.terminates = true}, {0}},
    };
    const auto symbolic = backend::OpMachineCodegen::generate(op);
    tt::expect(bool(symbolic), "hand-built dynamic OpIR emits checked target program");
    if (!symbolic) return;
    const bool patches_operand = std::any_of(symbolic->instructions.begin(), symbolic->instructions.end(),
        [](const facio::compiler::backends::subleq_target::symbolic::Triple& triple) {
            return triple.a.kind == facio::compiler::backends::subleq_target::symbolic::ReferenceKind::instruction_cell ||
                   triple.b.kind == facio::compiler::backends::subleq_target::symbolic::ReferenceKind::instruction_cell;
        });
    tt::expect(patches_operand && symbolic->diagnostic_data_cells.has_value(),
               "dynamic access patches operand cells only after check and reserves trap state");
}

void direct_control_targets() {
    auto op = subleq::tests::fixtures::op_sum();
    op.operations.insert(op.operations.end() - 1,
                         {o::Operation{o::Yield{}, o::Effect{.may_suspend = true}, {0}},
                          o::Operation{o::WaitInput{}, o::Effect{.may_suspend = true, .may_latch_input = true}, {0}},
                          o::Operation{o::Trap{}, o::Effect{.may_trap = true, .terminates = true}, {0}}});
    const auto symbolic = backend::OpMachineCodegen::generate(op);
    tt::expect(bool(symbolic), "hand-built host events emit symbolic SUBLEQ");
    if (!symbolic) return;
    const auto has_target = [&](subleq::ControlTarget target) {
        return std::any_of(symbolic->instructions.begin(), symbolic->instructions.end(),
            [target](const facio::compiler::backends::subleq_target::symbolic::Triple& triple) {
                return triple.c.kind == facio::compiler::backends::subleq_target::symbolic::ReferenceKind::literal &&
                       triple.c.literal == static_cast<subleq::Cell>(target);
            });
    };
    tt::expect(has_target(subleq::ControlTarget::present) &&
               has_target(subleq::ControlTarget::yield) &&
               has_target(subleq::ControlTarget::wait_input) &&
               has_target(subleq::ControlTarget::program_trap) &&
               has_target(subleq::ControlTarget::halt),
               "all five language controls map to versioned negative-branch targets");
}

void direct_layout_contract() {
    auto op = subleq::tests::fixtures::op_sum();
    op.types.push_back({o::TypeKind::array, {0}, 3, {}});
    op.types.push_back({o::TypeKind::record, {0}, 0,
                        {{"count", {0}}, {"items", {2}}}});
    const auto layout = backend::MachineLayoutBuilder::build(op);
    tt::expect(layout && layout->types[2].cells == 3 &&
               layout->types[2].element_stride == 1 &&
               layout->types[3].cells == 4 &&
               layout->types[3].field_offsets == std::vector<std::uint32_t>{0, 1},
               "direct OpIR layout computes aggregate size, stride and field offsets");
    if (!layout) return;
    tt::expect(layout->symbols[0] == 0 && layout->exports[0].first_data_cell == 0 &&
               layout->zero != layout->scratch &&
               layout->trap_reason != layout->trap_site &&
               layout->trap_site < layout->total_cells,
               "layout separates object, scratch and language diagnostic cells");
}
}

template<> struct jh::test::tiny_test::test<"direct Op target"> :
    jh::test::tiny_test::test_definition<"direct Op target", &tests::direct_op_target> {};
template<> struct jh::test::tiny_test::test<"Op target errors"> :
    jh::test::tiny_test::test_definition<"Op target errors", &tests::operation_errors> {};
template<> struct jh::test::tiny_test::test<"direct dynamic target"> :
    jh::test::tiny_test::test_definition<"direct dynamic target", &tests::direct_dynamic_index_target> {};
template<> struct jh::test::tiny_test::test<"direct control targets"> :
    jh::test::tiny_test::test_definition<"direct control targets", &tests::direct_control_targets> {};
template<> struct jh::test::tiny_test::test<"direct layout contract"> :
    jh::test::tiny_test::test_definition<"direct layout contract", &tests::direct_layout_contract> {};
template<> struct jh::test::tiny_test::session<"Op to SUBLEQ unit"> :
    jh::test::tiny_test::session_definition<"Op to SUBLEQ unit",
        jh::test::tiny_test::test<"direct Op target">,
        jh::test::tiny_test::test<"Op target errors">,
        jh::test::tiny_test::test<"direct dynamic target">,
        jh::test::tiny_test::test<"direct control targets">,
        jh::test::tiny_test::test<"direct layout contract">> {};
namespace tests { [[maybe_unused]] const tt::session<"Op to SUBLEQ unit"> registered{}; }
