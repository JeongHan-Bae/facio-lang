#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>
#include "adapters/flex_bison/flex_scanner.hpp"
#include "adapters/flex_bison/bison_parser.hpp"
#include "implementations/semantic_ast/builder.hpp"
#include "implementations/ir_generation/generator.hpp"
#include "implementations/lowering/mid_lowering.hpp"
#include "backends/subleq/lowering/op_lowering.hpp"
#include "backends/subleq/lowering/machine_layout.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace impl = facio::compiler::implementations;
namespace backend = facio::compiler::backends::subleq_target;
namespace o = facio::compiler::backends::subleq_target::op_ir;

std::optional<o::Program> lower(std::string_view text) {
    const std::string source(text);
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    if (!tokens) return std::nullopt;
    auto raw = facio::compiler::adapters::BisonParser{}.parse(*tokens);
    if (!raw) return std::nullopt;
    auto typed = impl::SemanticAstBuilder{}.build(std::move(*raw));
    if (!typed) return std::nullopt;
    auto high = impl::HighIrGenerator{}.generate(*typed);
    if (!high) return std::nullopt;
    auto middle = impl::MidLowering{}.lower(std::move(*high));
    if (!middle) return std::nullopt;
    auto op = backend::OpLowering{}.lower(*middle);
    if (!op) return std::nullopt;
    return std::move(*op);
}

void composite_layout() {
    auto program = lower("struct Pair { int x; int y[3]; }; input int direction; "
                         "output Pair frame; frame = Pair { x: direction, y: [1,2,3] }; present();");
    tt::expect(bool(program), "record and array source reaches OpIR");
    if (!program) return;
    auto result = backend::MachineLayoutBuilder{}.build(*program);
    tt::expect(bool(result), "verified OpIR receives a bounded machine data layout");
    if (!result) return;
    bool found_pair = false, found_array = false;
    for (const auto& type : result->types) {
        if (type.cells == 4 && type.field_offsets.size() == 2 &&
            type.field_offsets[0] == 0 && type.field_offsets[1] == 1) found_pair = true;
        if (type.cells == 3 && type.element_stride == 1) found_array = true;
    }
    tt::expect(found_pair && found_array, "record offsets and array stride use checked cell sizes");
    tt::expect(result->exports.size() == 2 && result->exports[0].access == "write" &&
               result->exports[1].access == "read" && result->exports[1].length == 4 &&
               result->exports[1].first_data_cell == result->symbols[1],
               "host binding uses object layout without absolute code addresses");
    tt::expect(result->zero < result->trap_reason && result->trap_reason < result->trap_site &&
               result->trap_site < result->total_cells,
               "zero and language diagnostic cells are reserved in the guest image");
}

void capacity_includes_temps() {
    auto program = lower("output int data[999999]; halt();");
    tt::expect(bool(program), "near-capacity source reaches OpIR");
    if (!program) return;
    auto result = backend::MachineLayoutBuilder{}.build(*program);
    tt::expect(!result && result.error() == facio::compiler::CompileError::program_too_large,
               "layout checks values, places and ABI cells as well as source objects");
}

void invalid_type_graph() {
    auto program = lower("output int value; value = 1;");
    tt::expect(bool(program), "baseline source reaches OpIR");
    if (!program) return;
    program->types[0].kind = o::TypeKind::array;
    auto result = backend::MachineLayoutBuilder{}.build(*program);
    tt::expect(!result && result.error() == facio::compiler::CompileError::invalid_semantic_ast,
               "layout rejects an invalid primitive type graph before indexing it");
}
}

template<> struct jh::test::tiny_test::test<"layout composite">
    : jh::test::tiny_test::test_definition<"layout composite", &tests::composite_layout> {};
template<> struct jh::test::tiny_test::test<"layout capacity">
    : jh::test::tiny_test::test_definition<"layout capacity", &tests::capacity_includes_temps> {};
template<> struct jh::test::tiny_test::test<"layout type graph">
    : jh::test::tiny_test::test_definition<"layout type graph", &tests::invalid_type_graph> {};
template<> struct jh::test::tiny_test::session<"machine layout"> :
    jh::test::tiny_test::session_definition<"machine layout",
        jh::test::tiny_test::test<"layout composite">,
        jh::test::tiny_test::test<"layout capacity">,
        jh::test::tiny_test::test<"layout type graph">> {};
namespace tests { [[maybe_unused]] const tt::session<"machine layout"> registered{}; }
