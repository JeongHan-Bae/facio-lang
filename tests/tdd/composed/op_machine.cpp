#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>
#include "adapters/flex_bison/flex_scanner.hpp"
#include "adapters/flex_bison/bison_parser.hpp"
#include "implementations/semantic_ast/builder.hpp"
#include "implementations/ir_generation/generator.hpp"
#include "implementations/lowering/mid_lowering.hpp"
#include "backends/subleq/lowering/op_lowering.hpp"
#include "backends/subleq/codegen/op_machine_codegen.hpp"
#include "backends/subleq/assembler/symbolic_assembler.hpp"
#include "backends/subleq/lowering/machine_layout.hpp"

#ifdef SUBLEQ_TEST_NATIVE_RUNTIME
#include <subleq/runtime/machine.hpp>
#endif

#include <algorithm>
#include <optional>
#include <array>
#include <bit>
#include <limits>
#include <string>
#include <string_view>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace impl = facio::compiler::implementations;
namespace backend = facio::compiler::backends::subleq_target;

std::optional<facio::compiler::backends::subleq_target::op_ir::Program> lower(std::string_view text) {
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
    auto op = backend::OpLowering::lower(*middle);
    if (!op) return std::nullopt;
    return std::move(*op);
}

void scalar_image() {
    auto op = lower("output int answer; answer = 40 + 2; present(); halt();");
    tt::expect(bool(op), "scalar source reaches OpIR");
    if (!op) return;
    auto symbolic = backend::OpMachineCodegen::generate(*op);
    tt::expect(bool(symbolic), "scalar OpIR produces real SUBLEQ triples");
    if (!symbolic) return;
    auto image = backend::SymbolicAssembler::assemble(*symbolic);
    tt::expect(bool(image) && image->format == subleq::format_version &&
               image->abi == subleq::abi_version && image->exports.size() == 1,
               "symbolic code and data assemble into a versioned image");
#ifdef SUBLEQ_TEST_NATIVE_RUNTIME
    if (!image) return;
    subleq::runtime::Machine machine;
    auto loaded = machine.load(*image);
    tt::expect(bool(loaded), "Native Runtime loads compiler generated image");
    if (!loaded) return;
    auto frame = machine.run(100000);
    tt::expect(frame && frame->status == subleq::runtime::Status::frame_ready &&
               machine.memory()[image->exports[0].address] == 42,
               "Native SUBLEQ executes scalar addition and publishes 42");
    subleq::runtime::Machine sliced;
    if (!sliced.load(*image)) { tt::expect(false, "sliced image loads"); return; }
    subleq::runtime::Status sliced_status = subleq::runtime::Status::ready;
    for (int i = 0; i < 10000 && sliced_status == subleq::runtime::Status::ready; ++i) {
        auto step = sliced.run(1);
        if (!step) { tt::expect(false, "single instruction slice executes"); return; }
        sliced_status = step->status == subleq::runtime::Status::budget_exhausted
            ? subleq::runtime::Status::ready : step->status;
    }
    tt::expect(sliced_status == subleq::runtime::Status::frame_ready &&
               sliced.memory() == machine.memory() && sliced.pc() == machine.pc() &&
               sliced.cycles() == machine.cycles(),
               "one-instruction slices match one large run at the same frame boundary");
    auto done = machine.run(100000);
    tt::expect(done && done->status == subleq::runtime::Status::halted,
               "Native SUBLEQ resumes from present and halts");
#endif
}

void aggregate_image() {
    auto op = lower("output int pixels[3]; pixels = [1,2,3]; present(); halt();");
    tt::expect(bool(op), "aggregate source reaches OpIR");
    if (!op) return;
    auto symbolic = backend::OpMachineCodegen::generate(*op);
    tt::expect(bool(symbolic), "aggregate construction and commit lower to triples");
    if (!symbolic) return;
    auto image = backend::SymbolicAssembler::assemble(*symbolic);
    tt::expect(bool(image) && image->exports.size() == 1 && image->exports[0].length == 3,
               "aggregate output has contiguous export cells");
#ifdef SUBLEQ_TEST_NATIVE_RUNTIME
    if (!image) return;
    subleq::runtime::Machine machine;
    if (!machine.load(*image)) { tt::expect(false, "aggregate image loads"); return; }
    auto frame = machine.run(100000);
    const auto at = image->exports[0].address;
    tt::expect(frame && frame->status == subleq::runtime::Status::frame_ready &&
               machine.memory()[at] == 1 && machine.memory()[at + 1] == 2 &&
               machine.memory()[at + 2] == 3,
               "Native SUBLEQ copies three prepared array cells before publication");
#endif
}

void source_multiply_divide_modulo() {
    for (const auto& [expression, expected] :
         {std::pair{"3 * 7", 21}, std::pair{"-7 / 3", -2},
          std::pair{"-7 % 3", -1}, std::pair{"-2147483648 / -1", -2147483647 - 1},
          std::pair{"-2147483648 % -1", 0}}) {
        const std::string source = std::string("output int value; value = ") + expression +
                                   "; present(); halt();";
        auto op = lower(source);
        tt::expect(bool(op), "source arithmetic reaches OpIR");
        if (!op) continue;
        auto symbolic = backend::OpMachineCodegen::generate(*op);
        tt::expect(bool(symbolic), "source arithmetic lowers to real SUBLEQ");
        if (!symbolic) continue;
        auto image = backend::SymbolicAssembler::assemble(*symbolic);
        tt::expect(bool(image), "source arithmetic assembles");
#ifdef SUBLEQ_TEST_NATIVE_RUNTIME
        if (!image) continue;
        subleq::runtime::Machine machine;
        if (!machine.load(*image)) { tt::expect(false, "arithmetic image loads"); continue; }
        auto frame = machine.run(100000);
        tt::expect(frame && frame->status == subleq::runtime::Status::frame_ready &&
                   machine.memory()[image->exports[0].address] == expected,
                   "source arithmetic yields expected Int32 result on Native SUBLEQ");
#endif
    }
}

void integer_condition_boundaries() {
    for (const auto& [condition, expected] :
         {std::pair{"0", 2}, std::pair{"-2147483648", 1}, std::pair{"-1", 1}, std::pair{"1", 1}}) {
        const std::string source = std::string("output int answer; if (") + condition +
            ") { answer = 1; } else { answer = 2; } present(); halt();";
        auto op = lower(source);
        tt::expect(bool(op), "integer-condition source reaches OpIR");
        if (!op) continue;
        auto symbolic = backend::OpMachineCodegen::generate(*op);
        tt::expect(bool(symbolic), "integer-condition branches lower to SUBLEQ");
        if (!symbolic) continue;
        auto image = backend::SymbolicAssembler::assemble(*symbolic);
        tt::expect(bool(image), "condition program assembles");
#ifdef SUBLEQ_TEST_NATIVE_RUNTIME
        if (!image) continue;
        subleq::runtime::Machine machine;
        if (!machine.load(*image)) { tt::expect(false, "condition image loads"); continue; }
        auto frame = machine.run(100000);
        tt::expect(frame && frame->status == subleq::runtime::Status::frame_ready &&
                   machine.memory()[image->exports[0].address] == expected,
                   "zero is false and all tested nonzero values are true, including INT32_MIN");
#endif
    }
}

void logical_condition_boundaries() {
    for (const auto& [condition, expected] :
         {std::pair{"0 || 7", 1}, std::pair{"-2147483648 && 7", 1},
          std::pair{"7 && 0", 2}, std::pair{"!0", 1}, std::pair{"!-2147483648", 2}}) {
        const std::string source = std::string("output int answer; if (") + condition +
            ") { answer = 1; } else { answer = 2; } present(); halt();";
        auto op = lower(source);
        tt::expect(bool(op), "logical condition reaches OpIR");
        if (!op) continue;
        auto symbolic = backend::OpMachineCodegen::generate(*op);
        tt::expect(bool(symbolic), "logical condition lowers to branch and normalization macros");
        if (!symbolic) continue;
        auto image = backend::SymbolicAssembler::assemble(*symbolic);
        tt::expect(bool(image), "logical condition image assembles");
#ifdef SUBLEQ_TEST_NATIVE_RUNTIME
        if (!image) continue;
        subleq::runtime::Machine machine;
        if (!machine.load(*image)) { tt::expect(false, "logical image loads"); continue; }
        auto frame = machine.run(100000);
        tt::expect(frame && frame->status == subleq::runtime::Status::frame_ready &&
                   machine.memory()[image->exports[0].address] == expected,
                   "logical expression and negation produce correct truth value on Native SUBLEQ");
#endif
    }
}

void constant_error_phase_boundary() {
    const std::string required_constant = "const int K = 1 / 0;";
    auto tokens = facio::compiler::adapters::FlexScanner::scan(required_constant);
    tt::expect(bool(tokens), "required-constant trap scans");
    if (!tokens) return;
    auto parsed = facio::compiler::adapters::BisonParser{}.parse(*tokens);
    tt::expect(bool(parsed), "required-constant trap parses");
    if (!parsed) return;
    auto rejected = impl::SemanticAstBuilder::build(std::move(*parsed));
    tt::expect(!rejected && rejected.error().code == facio::compiler::CompileError::constant_trap,
               "required constant division by zero is a compile-time diagnostic");

    const std::string runtime_source = "output int value; value = 1 / 0; present();";
    auto op = lower(runtime_source);
    tt::expect(bool(op), "reachable runtime division by zero remains compilable");
    if (!op) return;
    auto layout = backend::MachineLayoutBuilder::build(*op);
    auto symbolic = backend::OpMachineCodegen::generate(*op);
    tt::expect(bool(layout) && bool(symbolic), "reachable runtime trap lowers into SUBLEQ");
    if (!layout || !symbolic) return;
    auto image = backend::SymbolicAssembler::assemble(*symbolic);
    tt::expect(bool(image), "reachable runtime trap assembles");
#ifdef SUBLEQ_TEST_NATIVE_RUNTIME
    if (!image) return;
    subleq::runtime::Machine machine;
    if (!machine.load(*image)) { tt::expect(false, "runtime trap image loads"); return; }
    auto result = machine.run(100000);
    const auto data_start = symbolic->instructions.size() * 3;
    tt::expect(!result && result.error() == subleq::runtime::MachineError::program_trap &&
               machine.memory()[data_start + layout->trap_reason] ==
                   static_cast<subleq::Cell>(subleq::LanguageTrapReason::division_by_zero),
               "reachable division traps at machine execution with language reason");
#endif
}
void runtime_unary_boundaries() {
    for (bool logical_not : {false, true}) {
        const std::string source = logical_not
            ? "input int value; output int result; if (!value) { result = 1; } "
              "else { result = 0; } present();"
            : "input int value; output int result; result = -value; present();";
        auto op = lower(source);
        tt::expect(bool(op), "runtime unary source reaches OpIR");
        if (!op) continue;
        auto symbolic = backend::OpMachineCodegen::generate(*op);
        tt::expect(bool(symbolic), "runtime unary lowers into SUBLEQ");
        if (!symbolic) continue;
        auto image = backend::SymbolicAssembler::assemble(*symbolic);
        tt::expect(bool(image) && image->exports.size() == 2,
                   "runtime unary image exports input and output cells");
#ifdef SUBLEQ_TEST_NATIVE_RUNTIME
        if (!image || image->exports.size() != 2) continue;
        constexpr std::array<std::int32_t, 5> inputs =
            {std::numeric_limits<std::int32_t>::min(), -1, 0, 1,
             std::numeric_limits<std::int32_t>::max()};
        for (auto input : inputs) {
            auto initialized = *image;
            initialized.image[initialized.exports[0].address] = input;
            subleq::runtime::Machine machine;
            if (!machine.load(initialized)) { tt::expect(false, "runtime unary image loads"); continue; }
            auto frame = machine.run(100000);
            const auto expected = logical_not ? (input == 0 ? 1 : 0)
                : std::bit_cast<std::int32_t>(std::uint32_t{0} - std::bit_cast<std::uint32_t>(input));
            tt::expect(frame && frame->status == subleq::runtime::Status::frame_ready &&
                       machine.memory()[initialized.exports[1].address] == expected,
                       "runtime unary operation matches Int32 boundary oracle");
        }
#endif
    }
}
void dynamic_index_machine() {
    const std::array<std::string, 2> sources = {
        "input int index; output int data[3]; data[index] = 7; present();",
        "input int index; output int answer; int data[3] = [1,2,3]; "
        "answer = data[index]; present();",
    };
    for (std::size_t variant = 0; variant < sources.size(); ++variant) {
        auto op = lower(sources[variant]);
        tt::expect(bool(op), "dynamic index source reaches OpIR");
        if (!op) continue;
        std::optional<facio::compiler::backends::subleq_target::op_ir::SourceSiteId> index_site;
        for (const auto& operation : op->operations)
            if (std::holds_alternative<facio::compiler::backends::subleq_target::op_ir::LocateIndex>(operation.node) ||
                std::holds_alternative<facio::compiler::backends::subleq_target::op_ir::CheckedIndexValue>(operation.node))
                index_site = operation.site;
        auto layout = backend::MachineLayoutBuilder::build(*op);
        auto symbolic = backend::OpMachineCodegen::generate(*op);
        tt::expect(bool(layout) && bool(symbolic), "checked dynamic access emits SUBLEQ");
        if (!layout || !symbolic) continue;
        auto image = backend::SymbolicAssembler::assemble(*symbolic);
        tt::expect(bool(image) && image->exports.size() == 2,
                   "dynamic access image has input and output bindings");
#ifdef SUBLEQ_TEST_NATIVE_RUNTIME
        if (!image || image->exports.size() != 2) continue;
        for (auto index : {-1, 0, 2, 3, std::numeric_limits<std::int32_t>::min(),
                           std::numeric_limits<std::int32_t>::max()}) {
            auto initialized = *image;
            initialized.image[initialized.exports[0].address] = index;
            subleq::runtime::Machine machine;
            if (!machine.load(initialized)) { tt::expect(false, "indexed image loads"); continue; }
            auto result = machine.run(100000);
            const bool valid = index >= 0 && index < 3;
            if (valid) {
                const auto out = initialized.exports[1].address;
                const bool output_ok = variant == 0
                    ? machine.memory()[out + static_cast<std::size_t>(index)] == 7
                    : machine.memory()[out] == (index == 0 ? 1 : 3);
                tt::expect(result && result->status == subleq::runtime::Status::frame_ready && output_ok,
                           "valid dynamic index reads or writes only its array element");
                if (index == 2 && result) {
                    subleq::runtime::Machine sliced;
                    if (!sliced.load(initialized)) { tt::expect(false, "sliced indexed image loads"); continue; }
                    subleq::runtime::Status state = subleq::runtime::Status::ready;
                    bool failed = false;
                    for (int step = 0; step < 100000 && state != subleq::runtime::Status::frame_ready; ++step) {
                        auto slice = sliced.run(1);
                        if (!slice) { failed = true; break; }
                        state = slice->status;
                    }
                    tt::expect(!failed && state == subleq::runtime::Status::frame_ready &&
                               sliced.memory() == machine.memory() && sliced.pc() == machine.pc(),
                               "budget cuts inside self-modifying access resume the same checked address");
                }
            } else {
                const auto data_start = symbolic->instructions.size() * 3;
                tt::expect(index_site && !result &&
                           result.error() == subleq::runtime::MachineError::program_trap &&
                           machine.memory()[data_start + layout->trap_reason] ==
                               static_cast<subleq::Cell>(subleq::LanguageTrapReason::array_bounds) &&
                           machine.memory()[data_start + layout->trap_site] ==
                               static_cast<subleq::Cell>(index_site->value),
                           "out-of-bounds access is a sourced language trap, not an invalid machine address");
            }
        }
#endif
    }
}

void dynamic_record_stride_boundary() {
    auto op = lower("struct Pair { int left; int right; }; "
                    "struct Result { Pair items[3]; int sentinel; }; "
                    "input int index; output Result result; "
                    "result.sentinel = 123; "
                    "result.items[index] = Pair { left: 7, right: 9 }; present();");
    tt::expect(bool(op), "record-stride indexed assignment reaches OpIR");
    if (!op) return;
    auto layout = backend::MachineLayoutBuilder::build(*op);
    auto symbolic = backend::OpMachineCodegen::generate(*op);
    tt::expect(bool(layout) && bool(symbolic),
               "record stride and indexed object lower to checked machine addresses");
    if (!layout || !symbolic) return;
    auto image = backend::SymbolicAssembler::assemble(*symbolic);
    tt::expect(bool(image) && image->exports.size() == 2 &&
               image->exports[1].length == 7,
               "three two-cell records and adjacent sentinel have bounded nonoverlapping exports");
#ifdef SUBLEQ_TEST_NATIVE_RUNTIME
    if (!image || image->exports.size() != 2) return;
    for (const auto index : {0, 2, -1, 3, std::numeric_limits<std::int32_t>::min(),
                            std::numeric_limits<std::int32_t>::max()}) {
        auto initialized = *image;
        initialized.image[initialized.exports[0].address] = index;
        subleq::runtime::Machine machine;
        if (!machine.load(initialized)) {
            tt::expect(false, "indexed record image loads");
            continue;
        }
        const auto result = machine.run(100000);
        const auto begin = initialized.exports[1].address;
        const auto guard = begin + 6;
        bool correct = machine.memory()[guard] == 123;
        for (std::size_t cell = 0; cell < 6; ++cell) {
            const auto expected = index >= 0 && index < 3 &&
                                  cell / 2 == static_cast<std::size_t>(index)
                ? (cell % 2 == 0 ? 7 : 9) : 0;
            correct &= machine.memory()[begin + cell] == expected;
        }
        if (index >= 0 && index < 3) {
            tt::expect(result && result->status == subleq::runtime::Status::frame_ready && correct,
                       "checked index times record stride writes only the selected object");
        } else {
            const auto trap = machine.language_trap();
            tt::expect(!result && result.error() == subleq::runtime::MachineError::program_trap &&
                       trap && trap->reason == subleq::LanguageTrapReason::array_bounds && correct,
                       "out-of-range index traps before multiplied offset can alias another object");
        }
    }
#endif
}

void multiplication_operand_shapes() {
    namespace o = facio::compiler::backends::subleq_target::op_ir;
    struct Case { std::string_view expression; subleq::Cell result; };
    constexpr std::array<Case, 6> cases{{
        {"x * 4", -4}, {"4 * x", -4}, {"x * -4", 4},
        {"x * K", 4}, {"2 * 3", 6}, {"x * x", 1},
    }};
    for (const auto& item : cases) {
        const std::string source = "const int K = -4; input int x; output int result; result = " +
                                   std::string(item.expression) + "; present();";
        auto op = lower(source);
        tt::expect(bool(op), "multiplication operand shape reaches OpIR");
        if (!op) continue;
        const auto multiply_count = std::ranges::count_if(op->operations,
            [](const o::Operation& operation) {
                const auto* binary = std::get_if<o::Binary>(&operation.node);
                return binary && binary->op == o::BinaryOp::multiply;
            });
        tt::expect(multiply_count == 1,
                   "each current operand shape retains one explicit OpIR multiplication");
        auto symbolic = backend::OpMachineCodegen::generate(*op);
        if (!symbolic) {
            tt::expect(false, "multiplication shape emits SUBLEQ");
            continue;
        }
        auto image = backend::SymbolicAssembler::assemble(*symbolic);
        tt::expect(bool(image) && image->exports.size() == 2,
                   "multiplication shape has input and output exports");
#ifdef SUBLEQ_TEST_NATIVE_RUNTIME
        if (!image || image->exports.size() != 2) continue;
        image->image[image->exports[0].address] = std::numeric_limits<subleq::Cell>::max();
        subleq::runtime::Machine machine;
        if (!machine.load(*image)) {
            tt::expect(false, "multiplication shape image loads");
            continue;
        }
        const auto result = machine.run(100000);
        tt::expect(result && result->status == subleq::runtime::Status::frame_ready &&
                   machine.memory()[image->exports[1].address] == item.result,
                   "real SUBLEQ multiplication matches Int32 wrap for each operand shape");
#endif
    }
}
void dynamic_parallel_error_order() {
    const std::string source =
        "struct Indices { int i; int j; int k; }; input Indices indices; "
        "output int data[3]; "
        "(data[indices.i], data[indices.j], data[indices.k]) = (1,2,3); present();";
    auto op = lower(source);
    tt::expect(bool(op), "parallel dynamic assignment reaches OpIR");
    if (!op) return;
    std::optional<facio::compiler::backends::subleq_target::op_ir::SourceSiteId> last_index_site;
    std::optional<facio::compiler::backends::subleq_target::op_ir::SourceSiteId> overlap_site;
    for (const auto& operation : op->operations) {
        if (std::holds_alternative<facio::compiler::backends::subleq_target::op_ir::LocateIndex>(operation.node))
            last_index_site = operation.site;
        if (std::holds_alternative<facio::compiler::backends::subleq_target::op_ir::CheckDisjoint>(operation.node))
            overlap_site = operation.site;
    }
    auto layout = backend::MachineLayoutBuilder::build(*op);
    auto symbolic = backend::OpMachineCodegen::generate(*op);
    tt::expect(bool(layout) && bool(symbolic), "parallel checked places lower to SUBLEQ");
    if (!layout || !symbolic) return;
    auto image = backend::SymbolicAssembler::assemble(*symbolic);
    tt::expect(bool(image) && image->exports.size() == 2 && image->exports[0].length == 3,
               "parallel image binds one three-field input and one output array");
#ifdef SUBLEQ_TEST_NATIVE_RUNTIME
    if (!image || image->exports.size() != 2) return;
    for (const auto& [i, j, k, reason] :
         {std::array<std::int32_t, 4>{0, 1, 2, 0},
          std::array<std::int32_t, 4>{0, 0, 2, 3},
          std::array<std::int32_t, 4>{0, 0, 3, 2}}) {
        auto initialized = *image;
        initialized.image[initialized.exports[0].address] = i;
        initialized.image[initialized.exports[0].address + 1] = j;
        initialized.image[initialized.exports[0].address + 2] = k;
        subleq::runtime::Machine machine;
        if (!machine.load(initialized)) { tt::expect(false, "parallel image loads"); continue; }
        auto result = machine.run(100000);
        const auto output = initialized.exports[1].address;
        if (reason == 0) {
            tt::expect(result && result->status == subleq::runtime::Status::frame_ready &&
                       machine.memory()[output] == 1 && machine.memory()[output + 1] == 2 &&
                       machine.memory()[output + 2] == 3,
                       "distinct frozen targets commit the full parallel assignment");
        } else {
            const auto data_start = symbolic->instructions.size() * 3;
            const auto expected_site = reason == 2 ? last_index_site : overlap_site;
            tt::expect(expected_site && !result &&
                       result.error() == subleq::runtime::MachineError::program_trap &&
                       machine.memory()[data_start + layout->trap_reason] == reason &&
                       machine.memory()[data_start + layout->trap_site] ==
                           static_cast<subleq::Cell>(expected_site->value) &&
                       machine.memory()[output] == 0 && machine.memory()[output + 1] == 0 &&
                       machine.memory()[output + 2] == 0,
                       "later target bounds beat overlap; failed assignment has no partial commit");
        }
    }
#endif
}
void frozen_nested_dynamic_place() {
    const std::array<std::pair<const char*, std::int32_t>, 2> sources = {{
        {"struct Pair { int x; int y; }; input int index; output Pair items[2]; "
         "items[index].x = 7; present();", 7},
        {"int index; output int items[2]; (index, items[index]) = (1, 7); present();", 7},
    }};
    for (const auto& [source, expected] : sources) {
        auto op = lower(source);
        tt::expect(bool(op), "nested or frozen dynamic place reaches OpIR");
        if (!op) continue;
        auto symbolic = backend::OpMachineCodegen::generate(*op);
        tt::expect(bool(symbolic), "nested or frozen place lowers to SUBLEQ");
        if (!symbolic) continue;
        auto image = backend::SymbolicAssembler::assemble(*symbolic);
        tt::expect(bool(image), "nested or frozen place assembles");
#ifdef SUBLEQ_TEST_NATIVE_RUNTIME
        if (!image) continue;
        subleq::runtime::Machine machine;
        if (!machine.load(*image)) { tt::expect(false, "nested or frozen image loads"); continue; }
        auto frame = machine.run(100000);
        const auto& export_item = image->exports.back();
        tt::expect(frame && frame->status == subleq::runtime::Status::frame_ready &&
                   machine.memory()[export_item.address] == expected &&
                   machine.memory()[export_item.address + (export_item.length == 4 ? 2 : 1)] == 0,
                   "field offset and frozen index write the original element only");
#endif
    }
}
void procedure_lifecycle_machine() {
    auto op = lower("output int x; procedure f(int n) { int local = n + 1; "
                    "present(); x = local; } f(4); f(5); halt();");
    tt::expect(bool(op), "procedure source with by-value parameter reaches OpIR");
    if (!op) return;
    auto symbolic = backend::OpMachineCodegen::generate(*op);
    tt::expect(bool(symbolic), "procedure call and return lower to real SUBLEQ");
    if (!symbolic) return;
    auto image = backend::SymbolicAssembler::assemble(*symbolic);
    tt::expect(bool(image) && image->exports.size() == 1,
               "procedure image publishes its output");
#ifdef SUBLEQ_TEST_NATIVE_RUNTIME
    if (!image) return;
    subleq::runtime::Machine machine;
    if (!machine.load(*image)) { tt::expect(false, "procedure image loads"); return; }
    const auto output = image->exports[0].address;
    auto first = machine.run(100000);
    tt::expect(first && first->status == subleq::runtime::Status::frame_ready &&
               machine.memory()[output] == 0,
               "first call suspends before its output assignment");
    auto second = machine.run(100000);
    tt::expect(second && second->status == subleq::runtime::Status::frame_ready &&
               machine.memory()[output] == 5,
               "resume preserves first local and second call reinitializes its parameter/local");
    auto terminal = machine.run(100000);
    tt::expect(terminal && terminal->status == subleq::runtime::Status::halted &&
               machine.memory()[output] == 6,
               "second return resumes caller and reaches halt");
#endif
}
void nested_procedure_continuation() {
    auto op = lower("output int x; "
                    "procedure inner(int n) { present(); x = n; } "
                    "procedure outer(int n) { inner(n); x += 1; } "
                    "outer(4); present(); halt();");
    tt::expect(bool(op), "nested nonrecursive procedures reach OpIR");
    if (!op) return;
    auto symbolic = backend::OpMachineCodegen::generate(*op);
    tt::expect(bool(symbolic), "nested calls use distinct static return slots");
    if (!symbolic) return;
    auto image = backend::SymbolicAssembler::assemble(*symbolic);
    tt::expect(bool(image), "nested call image assembles");
#ifdef SUBLEQ_TEST_NATIVE_RUNTIME
    if (!image) return;
    subleq::runtime::Machine machine;
    if (!machine.load(*image)) { tt::expect(false, "nested image loads"); return; }
    const auto output = image->exports[0].address;
    auto inner_frame = machine.run(100000);
    tt::expect(inner_frame && inner_frame->status == subleq::runtime::Status::frame_ready &&
               machine.memory()[output] == 0,
               "inner procedure suspends with both return continuations saved");
    auto outer_frame = machine.run(100000);
    tt::expect(outer_frame && outer_frame->status == subleq::runtime::Status::frame_ready &&
               machine.memory()[output] == 5,
               "inner return resumes outer, then outer return resumes entry");
    auto done = machine.run(100000);
    tt::expect(done && done->status == subleq::runtime::Status::halted,
               "nested call chain reaches normal termination");
#endif
}
}

template<> struct jh::test::tiny_test::test<"machine scalar image">
    : jh::test::tiny_test::test_definition<"machine scalar image", &tests::scalar_image> {};
template<> struct jh::test::tiny_test::test<"machine aggregate image">
    : jh::test::tiny_test::test_definition<"machine aggregate image", &tests::aggregate_image> {};
template<> struct jh::test::tiny_test::test<"machine source arithmetic">
    : jh::test::tiny_test::test_definition<"machine source arithmetic", &tests::source_multiply_divide_modulo> {};
template<> struct jh::test::tiny_test::test<"machine integer condition">
    : jh::test::tiny_test::test_definition<"machine integer condition", &tests::integer_condition_boundaries> {};
template<> struct jh::test::tiny_test::test<"machine logical condition">
    : jh::test::tiny_test::test_definition<"machine logical condition", &tests::logical_condition_boundaries> {};
template<> struct jh::test::tiny_test::test<"machine constant error phase">
    : jh::test::tiny_test::test_definition<"machine constant error phase", &tests::constant_error_phase_boundary> {};
template<> struct jh::test::tiny_test::test<"machine runtime unary">
    : jh::test::tiny_test::test_definition<"machine runtime unary", &tests::runtime_unary_boundaries> {};
template<> struct jh::test::tiny_test::test<"machine dynamic index">
    : jh::test::tiny_test::test_definition<"machine dynamic index", &tests::dynamic_index_machine> {};
template<> struct jh::test::tiny_test::test<"machine record stride bounds">
    : jh::test::tiny_test::test_definition<"machine record stride bounds", &tests::dynamic_record_stride_boundary> {};
template<> struct jh::test::tiny_test::test<"machine multiplication shapes">
    : jh::test::tiny_test::test_definition<"machine multiplication shapes", &tests::multiplication_operand_shapes> {};
template<> struct jh::test::tiny_test::test<"machine dynamic parallel">
    : jh::test::tiny_test::test_definition<"machine dynamic parallel", &tests::dynamic_parallel_error_order> {};
template<> struct jh::test::tiny_test::test<"machine frozen nested place">
    : jh::test::tiny_test::test_definition<"machine frozen nested place", &tests::frozen_nested_dynamic_place> {};
template<> struct jh::test::tiny_test::test<"machine procedure lifecycle">
    : jh::test::tiny_test::test_definition<"machine procedure lifecycle", &tests::procedure_lifecycle_machine> {};
template<> struct jh::test::tiny_test::test<"machine nested procedure">
    : jh::test::tiny_test::test_definition<"machine nested procedure", &tests::nested_procedure_continuation> {};
template<> struct jh::test::tiny_test::session<"OpIR machine composition"> :
    jh::test::tiny_test::session_definition<"OpIR machine composition",
        jh::test::tiny_test::test<"machine scalar image">,
        jh::test::tiny_test::test<"machine aggregate image">,
        jh::test::tiny_test::test<"machine source arithmetic">,
        jh::test::tiny_test::test<"machine integer condition">,
        jh::test::tiny_test::test<"machine logical condition">,
        jh::test::tiny_test::test<"machine constant error phase">,
        jh::test::tiny_test::test<"machine runtime unary">,
        jh::test::tiny_test::test<"machine dynamic index">,
        jh::test::tiny_test::test<"machine record stride bounds">,
        jh::test::tiny_test::test<"machine multiplication shapes">,
        jh::test::tiny_test::test<"machine dynamic parallel">,
        jh::test::tiny_test::test<"machine frozen nested place">,
        jh::test::tiny_test::test<"machine procedure lifecycle">,
        jh::test::tiny_test::test<"machine nested procedure">> {};
namespace tests { [[maybe_unused]] const tt::session<"OpIR machine composition"> registered{}; }
