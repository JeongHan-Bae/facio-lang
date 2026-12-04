#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>
#include "backends/subleq/assembler/symbolic_assembler.hpp"

#ifdef SUBLEQ_TEST_NATIVE_RUNTIME
#include <subleq/runtime/machine.hpp>
#endif

namespace tests {
namespace tt = jh::test::tiny_test;
namespace t = facio::compiler::backends::subleq_target::symbolic;
using facio::compiler::CompileError;

t::WordReference data(std::uint32_t index) {
    return {t::ReferenceKind::data, 0, index, 0};
}
t::WordReference code(std::uint32_t index) {
    return {t::ReferenceKind::code, 0, index, 0};
}
t::WordReference cell(std::uint32_t index, std::uint8_t component) {
    return {t::ReferenceKind::instruction_cell, 0, index, component};
}
t::WordReference event(subleq::ControlTarget target) {
    return {t::ReferenceKind::literal, static_cast<subleq::Cell>(target), 0, 0};
}

t::SymbolicProgram fixture() {
    t::SymbolicProgram program;
    program.instructions = {
        {data(1), data(2), code(1)},
        {data(0), data(0), event(subleq::ControlTarget::present)},
        {data(0), data(0), event(subleq::ControlTarget::halt)},
    };
    program.data = {0, -5, 0};
    program.exports = {{"answer", 2, 1, "read"}};
    return program;
}

void addresses_and_exports() {
    auto assembled = facio::compiler::backends::subleq_target::SymbolicAssembler{}.assemble(fixture());
    tt::expect(bool(assembled), "complete symbolic program assembles");
    if (!assembled) return;
    tt::expect(assembled->memory_cells == 12 && assembled->image.size() == 12 &&
               assembled->entry_point == 0 && assembled->image[0] == 10 &&
               assembled->image[1] == 11 && assembled->image[2] == 3 &&
               assembled->image[5] == -4 && assembled->image[8] == -1,
               "final code and data addresses are resolved after code length is known");
    tt::expect(assembled->exports.size() == 1 && assembled->exports[0].address == 11 &&
               assembled->exports[0].length == 1 && assembled->exports[0].type == "i32",
               "export refers to final data address");
}

void instruction_cell_reference() {
    auto program = fixture();
    program.instructions[0].b = cell(2, 1);
    auto assembled = facio::compiler::backends::subleq_target::SymbolicAssembler{}.assemble(program);
    tt::expect(bool(assembled) && assembled->image[1] == 7,
               "code cell reference resolves to an operand word for self modification");
}

void data_relocation() {
    auto program = fixture();
    program.data_relocations.push_back({0, data(2)});
    auto assembled = facio::compiler::backends::subleq_target::SymbolicAssembler{}.assemble(program);
    tt::expect(bool(assembled) && assembled->image[9] == 11,
               "data cell receives final absolute address after code expansion");
}

void invalid_references() {
    auto program = fixture();
    program.instructions[0].a = data(30);
    auto result = facio::compiler::backends::subleq_target::SymbolicAssembler{}.assemble(program);
    tt::expect(!result && result.error() == CompileError::invalid_semantic_ast,
               "unknown data reference rejected");
    program = fixture();
    program.instructions[0].c = code(9);
    result = facio::compiler::backends::subleq_target::SymbolicAssembler{}.assemble(program);
    tt::expect(!result && result.error() == CompileError::invalid_semantic_ast,
               "unknown code reference rejected");
    program = fixture();
    program.instructions[0].c = cell(1, 0);
    result = facio::compiler::backends::subleq_target::SymbolicAssembler{}.assemble(program);
    tt::expect(!result && result.error() == CompileError::invalid_semantic_ast,
               "static branch into instruction operand rejected");
    program = fixture();
    program.exports[0].length = 2;
    result = facio::compiler::backends::subleq_target::SymbolicAssembler{}.assemble(program);
    tt::expect(!result && result.error() == CompileError::invalid_semantic_ast,
               "export cannot extend past allocated data");
    program = fixture();
    program.data_relocations.push_back({3, data(0)});
    result = facio::compiler::backends::subleq_target::SymbolicAssembler{}.assemble(program);
    tt::expect(!result && result.error() == CompileError::invalid_semantic_ast,
               "relocation target must be allocated data");
}

void diagnostic_metadata_validation() {
    auto program = fixture();
    program.diagnostic_data_cells = subleq::DiagnosticDescriptor{0, 2};
    auto result = facio::compiler::backends::subleq_target::SymbolicAssembler::assemble(program);
    tt::expect(!result && result.error() == CompileError::invalid_semantic_ast,
               "diagnostic slots require a source site table");
    program.source_sites = {{9, 2}};
    result = facio::compiler::backends::subleq_target::SymbolicAssembler::assemble(program);
    tt::expect(!result && result.error() == CompileError::invalid_semantic_ast,
               "reversed source span is rejected");
    program.source_sites = {{2, 9}};
    result = facio::compiler::backends::subleq_target::SymbolicAssembler::assemble(program);
    tt::expect(result && result->diagnostic &&
               result->diagnostic->reason_address == 9 &&
               result->diagnostic->site_address == 11 &&
               result->source_sites[0] == subleq::SourceSite{2, 9},
               "valid diagnostic slots relocate and retain source span");
}

void bounded_metadata() {
    auto program = fixture();
    program.exports.assign(subleq::max_export_bindings + 1,
                           t::SymbolicExport{"answer", 2, 1, "read"});
    auto result = facio::compiler::backends::subleq_target::SymbolicAssembler::assemble(program);
    tt::expect(!result && result.error() == CompileError::program_too_large,
               "compiler rejects excessive export descriptors before producing an image");

    program = fixture();
    program.source_sites.assign(subleq::max_source_sites + 1, subleq::SourceSite{0, 0});
    result = facio::compiler::backends::subleq_target::SymbolicAssembler::assemble(program);
    tt::expect(!result && result.error() == CompileError::program_too_large,
               "compiler rejects an excessive source-site table");

    program = fixture();
    const auto half_plus_one = subleq::max_memory_cells / 2 + 1;
    program.data.resize(half_plus_one);
    program.exports = {{"a", 0, half_plus_one, "read"},
                       {"b", 0, half_plus_one, "read"}};
    result = facio::compiler::backends::subleq_target::SymbolicAssembler::assemble(program);
    tt::expect(!result && result.error() == CompileError::program_too_large,
               "two individually valid overlapping exports cannot exceed total frame resource budget");
}

#ifdef SUBLEQ_TEST_NATIVE_RUNTIME
void native_execution() {
    auto assembled = facio::compiler::backends::subleq_target::SymbolicAssembler{}.assemble(fixture());
    tt::expect(bool(assembled), "native fixture assembles");
    if (!assembled) return;
    subleq::runtime::Machine machine;
    auto loaded = machine.load(*assembled);
    tt::expect(bool(loaded), "native machine accepts generated image");
    if (!loaded) return;
    auto first = machine.run(1);
    tt::expect(first && first->status == subleq::runtime::Status::budget_exhausted &&
               machine.memory()[11] == 5 && machine.pc() == 3,
               "first real SUBLEQ instruction updates exported value");
    auto second = machine.run(1);
    tt::expect(second && second->status == subleq::runtime::Status::frame_ready &&
               machine.memory()[11] == 5 && machine.pc() == 6,
               "present event preserves result across instruction budget boundary");
    auto third = machine.run(1);
    tt::expect(third && third->status == subleq::runtime::Status::halted,
               "resume from present reaches normal halt");
}
#endif
}

template<> struct jh::test::tiny_test::test<"symbolic addresses">
    : jh::test::tiny_test::test_definition<"symbolic addresses", &tests::addresses_and_exports> {};
template<> struct jh::test::tiny_test::test<"symbolic instruction cell">
    : jh::test::tiny_test::test_definition<"symbolic instruction cell", &tests::instruction_cell_reference> {};
template<> struct jh::test::tiny_test::test<"symbolic data relocation">
    : jh::test::tiny_test::test_definition<"symbolic data relocation", &tests::data_relocation> {};
template<> struct jh::test::tiny_test::test<"symbolic invalid references">
    : jh::test::tiny_test::test_definition<"symbolic invalid references", &tests::invalid_references> {};
template<> struct jh::test::tiny_test::test<"symbolic diagnostic metadata">
    : jh::test::tiny_test::test_definition<"symbolic diagnostic metadata", &tests::diagnostic_metadata_validation> {};
template<> struct jh::test::tiny_test::test<"symbolic metadata limits">
    : jh::test::tiny_test::test_definition<"symbolic metadata limits", &tests::bounded_metadata> {};
#ifdef SUBLEQ_TEST_NATIVE_RUNTIME
template<> struct jh::test::tiny_test::test<"symbolic native execution">
    : jh::test::tiny_test::test_definition<"symbolic native execution", &tests::native_execution> {};
#endif

#ifdef SUBLEQ_TEST_NATIVE_RUNTIME
template<> struct jh::test::tiny_test::session<"symbolic assembler"> :
    jh::test::tiny_test::session_definition<"symbolic assembler",
        jh::test::tiny_test::test<"symbolic addresses">,
        jh::test::tiny_test::test<"symbolic instruction cell">,
        jh::test::tiny_test::test<"symbolic data relocation">,
        jh::test::tiny_test::test<"symbolic invalid references">,
        jh::test::tiny_test::test<"symbolic diagnostic metadata">,
        jh::test::tiny_test::test<"symbolic metadata limits">,
        jh::test::tiny_test::test<"symbolic native execution">> {};
#else
template<> struct jh::test::tiny_test::session<"symbolic assembler"> :
    jh::test::tiny_test::session_definition<"symbolic assembler",
        jh::test::tiny_test::test<"symbolic addresses">,
        jh::test::tiny_test::test<"symbolic instruction cell">,
        jh::test::tiny_test::test<"symbolic data relocation">,
        jh::test::tiny_test::test<"symbolic invalid references">,
        jh::test::tiny_test::test<"symbolic diagnostic metadata">,
        jh::test::tiny_test::test<"symbolic metadata limits">> {};
#endif
namespace tests { [[maybe_unused]] const tt::session<"symbolic assembler"> registered{}; }
