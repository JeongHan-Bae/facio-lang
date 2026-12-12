#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "backends/gnu89/pipeline.hpp"
#include "backends/subleq/lowering/op_lowering.hpp"
#include "backends/subleq/lowering/op_verifier.hpp"
#include "backends/subleq/codegen/op_machine_codegen.hpp"
#include "backends/subleq/pipeline.hpp"
#include "backends/subleq/symbolic/program.hpp"
#if defined(FACIO_NATIVE_RUNTIME_TEST)
#include <subleq/runtime/machine.hpp>
#endif

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <variant>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace subleq_target = facio::compiler::backends::subleq_target;
namespace gnu89_target = facio::compiler::backends::gnu89_target;

void divisor_case(std::string_view name, bool must_trap) {
    const auto directory = name == "dead-record-dynamic"
        ? FACIO_DEAD_EFFECT_FIXTURES : FACIO_MID_CONSTANT_FIXTURES;
    const auto path = std::filesystem::path{directory} /
        (std::string{name} + ".facio");
    std::ifstream input(path, std::ios::binary);
    tt::expect(bool(input), std::string{name} + " fixture opens");
    if (!input) return;
    const std::string source{std::istreambuf_iterator<char>{input}, {}};
    const auto middle = facio::compiler::compile(source);
    tt::expect(bool(middle), std::string{name} + " compiles to Mid IR");
    if (!middle) return;
    const auto op = subleq_target::OpLowering::lower(*middle);
    tt::expect(bool(op), std::string{name} + " lowers to SUBLEQ Op IR");
    if (!op) return;
    const auto machine = subleq_target::OpMachineCodegen::generate(*op);
    tt::expect(bool(machine), std::string{name} + " generates symbolic SUBLEQ");
    if (!machine) return;
    const auto trap_edges = std::ranges::count_if(machine->instructions,
        [](const auto& instruction) {
            return instruction.c.kind == subleq_target::symbolic::ReferenceKind::literal &&
                instruction.c.literal == static_cast<subleq::Cell>(
                    subleq::ControlTarget::program_trap);
        });
    tt::expect(must_trap ? trap_edges > 0 : trap_edges == 0,
               std::string{name} + " has the required SUBLEQ zero-fault edge");
    const auto c = gnu89_target::Pipeline{}.generate(*middle);
    tt::expect(bool(c), std::string{name} + " generates GNU89");
    if (!c) return;
    const bool c_zero_guard = c->source.find("goto L_div_ready_") != std::string::npos;
    tt::expect(c_zero_guard == must_trap,
               std::string{name} + " has the required GNU89 zero-fault branch");
}

void nonzero() { divisor_case("constant-divisor", false); }
void remainder() { divisor_case("constant-remainder", false); }
void local_const() { divisor_case("explicit-local", false); }
void minimum() { divisor_case("min-denominator", false); }
void dynamic_divisor() { divisor_case("dynamic-divisor", true); }
void dynamic_aggregate() { divisor_case("dead-record-dynamic", true); }

void effectful_known_operand(std::string_view name,
                             subleq_target::op_ir::BinaryOp outer_op) {
    const auto path = std::filesystem::path{FACIO_MID_CONSTANT_FIXTURES} /
        (std::string{name} + ".facio");
    std::ifstream input(path, std::ios::binary);
    tt::expect(bool(input), std::string{name} + " fixture opens");
    if (!input) return;
    const std::string source{std::istreambuf_iterator<char>{input}, {}};
    const auto middle = facio::compiler::compile(source);
    tt::expect(bool(middle), std::string{name} + " compiles to Mid IR");
    if (!middle) return;
    const auto op = subleq_target::OpLowering::lower(*middle);
    tt::expect(bool(op), std::string{name} + " lowers to SUBLEQ Op IR");
    if (!op) return;
    bool inner_dynamic = false;
    bool outer_proven = false;
    for (const auto& operation : op->operations) {
        const auto* binary = std::get_if<subleq_target::op_ir::Binary>(&operation.node);
        if (!binary) continue;
        if (binary->op == subleq_target::op_ir::BinaryOp::divide &&
            operation.site < op->source_sites.size() &&
            op->source_sites[operation.site].begin == source.find("1 / sample"))
            inner_dynamic |= !binary->divisor_nonzero;
        if (binary->op == outer_op && operation.site < op->source_sites.size() &&
            op->source_sites[operation.site].begin == source.find(name == "effectful-known-divisor"
                ? "8 / [2" : "9 % [2"))
            outer_proven |= binary->divisor_nonzero;
    }
    tt::expect(inner_dynamic && outer_proven,
               "inner dynamic division retains its check and outer known operand omits it");
    tt::expect(bool(subleq_target::OpVerifier::verify(*op)),
               "strict Op verifier accepts the proven outer operand");
    constexpr std::string_view baseline =
        "input int sample; output int result; "
        "result = [2, 1 / sample][0]; present(); halt();";
    const auto baseline_mid = facio::compiler::compile(baseline);
    tt::expect(bool(baseline_mid), "inner-only fault baseline compiles");
    if (!baseline_mid) return;
    const auto baseline_op = subleq_target::OpLowering::lower(*baseline_mid);
    tt::expect(bool(baseline_op), "inner-only baseline lowers");
    if (!baseline_op) return;
    const auto baseline_machine = subleq_target::OpMachineCodegen::generate(*baseline_op);
    const auto outer_machine = subleq_target::OpMachineCodegen::generate(*op);
    tt::expect(bool(baseline_machine) && bool(outer_machine),
               "both symbolic programs generate");
    if (!baseline_machine || !outer_machine) return;
    const auto trap_edges = [](const auto& machine) {
        return std::ranges::count_if(machine.instructions,
            [](const auto& instruction) {
                return instruction.c.kind == subleq_target::symbolic::ReferenceKind::literal &&
                    instruction.c.literal == static_cast<subleq::Cell>(
                        subleq::ControlTarget::program_trap);
            });
    };
    tt::expect(trap_edges(*outer_machine) == trap_edges(*baseline_machine),
               "outer proven nonzero operation adds no symbolic trap edge");
}
void effectful_known_division() {
    effectful_known_operand("effectful-known-divisor",
        subleq_target::op_ir::BinaryOp::divide);
}
void effectful_known_remainder() {
    effectful_known_operand("effectful-known-remainder",
        subleq_target::op_ir::BinaryOp::modulo);
}

#if defined(FACIO_NATIVE_RUNTIME_TEST)
void native_effectful_known(std::string_view name, std::int32_t expected) {
    const auto path = std::filesystem::path{FACIO_MID_CONSTANT_FIXTURES} /
        (std::string{name} + ".facio");
    std::ifstream input(path, std::ios::binary);
    tt::expect(bool(input), std::string{name} + " Native fixture opens");
    if (!input) return;
    const std::string source{std::istreambuf_iterator<char>{input}, {}};
    const auto middle = facio::compiler::compile(source);
    tt::expect(bool(middle), std::string{name} + " compiles for Native SUBLEQ");
    if (!middle) return;
    const auto image = subleq_target::Pipeline{}.generate(*middle);
    tt::expect(bool(image), std::string{name} + " generates a Native image");
    if (!image) return;
    for (const auto sample : {0, 1, 5, -1}) {
        for (const std::uint32_t budget : {1U, 7U, 1'000'000U}) {
            subleq::runtime::Machine machine;
            auto loaded = machine.load(*image);
            tt::expect(bool(loaded), "Native image loads");
            if (!loaded) continue;
            auto submitted = machine.submit_inputs({{"sample", {sample}}});
            tt::expect(bool(submitted), "Native sample submits");
            if (!submitted) continue;
            bool frame = false;
            bool matched = false;
            for (std::size_t turn = 0; turn < 1'000'000; ++turn) {
                const auto event = machine.run(budget);
                if (!event) {
                    const auto trap = machine.language_trap();
                    const auto inner = source.find("1 / sample");
                    const bool source_ok = inner == std::string::npos ||
                        (trap && trap->source.begin == inner &&
                         trap->source.end == inner + std::string_view{"1 / sample"}.size());
                    matched = sample == 0 && !frame &&
                        event.error() == subleq::runtime::MachineError::program_trap &&
                        trap && trap->reason == subleq::LanguageTrapReason::division_by_zero &&
                        source_ok;
                    break;
                }
                if (event->status == subleq::runtime::Status::budget_exhausted)
                    continue;
                if (event->status == subleq::runtime::Status::frame_ready) {
                    const auto published = machine.published_frame();
                    frame = sample != 0 && published && published->size() == 1 &&
                        (*published)[0].values.size() == 1 &&
                        (*published)[0].values[0] == expected;
                    continue;
                }
                if (event->status == subleq::runtime::Status::halted)
                    matched = sample != 0 && frame;
                break;
            }
            tt::expect(matched, std::string{name} +
                " preserves fault and completed result across Native budgets");
        }
    }
}
void native_effectful_divisor() {
    native_effectful_known("effectful-known-divisor", 4);
}
void native_effectful_remainder() {
    native_effectful_known("effectful-known-remainder", 1);
}
void native_dead_write_divisor() {
    for (const auto name : {"dead-write-effectful-divisor",
                            "dead-write-effectful-expression",
                            "dead-write-effectful-list"})
        native_effectful_known(name, 4);
}
#endif

void reject_false_nonzero_proof() {
    const auto path = std::filesystem::path{FACIO_MID_CONSTANT_FIXTURES} /
        "dynamic-divisor.facio";
    std::ifstream input(path, std::ios::binary);
    tt::expect(bool(input), "dynamic divisor fixture opens");
    if (!input) return;
    const std::string source{std::istreambuf_iterator<char>{input}, {}};
    const auto middle = facio::compiler::compile(source);
    tt::expect(bool(middle), "dynamic divisor compiles");
    if (!middle) return;
    auto op = subleq_target::OpLowering::lower(*middle);
    tt::expect(bool(op), "dynamic divisor lowers");
    if (!op) return;
    bool changed = false;
    for (auto& operation : op->operations) {
        auto* binary = std::get_if<subleq_target::op_ir::Binary>(&operation.node);
        if (!binary || binary->op != subleq_target::op_ir::BinaryOp::divide)
            continue;
        binary->divisor_nonzero = true;
        operation.effect.may_trap = false;
        changed = true;
        break;
    }
    tt::expect(changed, "dynamic divisor binary is found");
    if (!changed) return;
    tt::expect(!subleq_target::OpVerifier::verify(*op),
               "Op IR verifier rejects an invented nonzero proof");
}

void nested_table_proofs_after_dead_write() {
    for (const auto name : {"nested-table-zero-offset-stable",
                            "nested-table-zero-offset-dead-write",
                            "nested-table-stable", "nested-table-dead-write",
                            "nested-table-three-level-stable",
                            "nested-table-three-level-dead-write"}) {
        const auto path = std::filesystem::path{FACIO_MID_CONSTANT_FIXTURES} /
            (std::string{name} + ".facio");
        std::ifstream input(path, std::ios::binary);
        tt::expect(bool(input), std::string{name} + " fixture opens");
        if (!input) continue;
        const std::string source{std::istreambuf_iterator<char>{input}, {}};
        const auto middle = facio::compiler::compile(source);
        tt::expect(bool(middle), std::string{name} + " compiles");
        if (!middle) continue;
        const auto op = subleq_target::OpLowering::lower(*middle);
        tt::expect(bool(op), std::string{name} + " lowers to SUBLEQ Op IR");
        if (op) {
            bool proven = false;
            for (const auto& operation : op->operations) {
                const auto* binary = std::get_if<subleq_target::op_ir::Binary>(&operation.node);
                if (binary && binary->op == subleq_target::op_ir::BinaryOp::divide)
                    proven |= binary->divisor_nonzero;
            }
            tt::expect(proven, std::string{name} + " proves the nested table divisor nonzero");
            const auto machine = subleq_target::OpMachineCodegen::generate(*op);
            tt::expect(bool(machine), std::string{name} + " generates symbolic SUBLEQ");
            if (machine) {
                const auto traps = std::ranges::count_if(machine->instructions,
                    [](const auto& instruction) {
                        return instruction.c.kind == subleq_target::symbolic::ReferenceKind::literal &&
                            instruction.c.literal == static_cast<subleq::Cell>(
                                subleq::ControlTarget::program_trap);
                    });
                tt::expect(traps == 0, std::string{name} + " emits no redundant SUBLEQ trap edge");
            }
        }
        const auto c = gnu89_target::Pipeline{}.generate(*middle);
        tt::expect(bool(c), std::string{name} + " generates GNU89");
        if (c) tt::expect(c->source.find("goto L_div_ready_") == std::string::npos,
                          std::string{name} + " emits no GNU89 divisor zero check");
    }
}
} // namespace tests

#define FACIO_CASE(label, function) \
    template<> struct jh::test::tiny_test::test<label> : \
        jh::test::tiny_test::test_definition<label, &tests::function> {};
FACIO_CASE("known nonzero divisor", nonzero)
FACIO_CASE("known nonzero remainder", remainder)
FACIO_CASE("local constant divisor", local_const)
FACIO_CASE("minimum integer divisor", minimum)
FACIO_CASE("dynamic divisor retains fault", dynamic_divisor)
FACIO_CASE("dynamic aggregate retains fault", dynamic_aggregate)
FACIO_CASE("effectful known division", effectful_known_division)
FACIO_CASE("effectful known remainder", effectful_known_remainder)
FACIO_CASE("nested table divisor proofs", nested_table_proofs_after_dead_write)
#if defined(FACIO_NATIVE_RUNTIME_TEST)
FACIO_CASE("Native effectful known divisor", native_effectful_divisor)
FACIO_CASE("Native effectful known remainder", native_effectful_remainder)
FACIO_CASE("Native dead write constant", native_dead_write_divisor)
#endif
FACIO_CASE("reject invented nonzero proof", reject_false_nonzero_proof)
#undef FACIO_CASE

template<> struct jh::test::tiny_test::session<"SUBLEQ divisor proofs"> :
    jh::test::tiny_test::session_definition<"SUBLEQ divisor proofs",
        jh::test::tiny_test::test<"known nonzero divisor">,
        jh::test::tiny_test::test<"known nonzero remainder">,
        jh::test::tiny_test::test<"local constant divisor">,
        jh::test::tiny_test::test<"minimum integer divisor">,
        jh::test::tiny_test::test<"dynamic divisor retains fault">,
        jh::test::tiny_test::test<"dynamic aggregate retains fault">,
        jh::test::tiny_test::test<"effectful known division">,
        jh::test::tiny_test::test<"effectful known remainder">,
        jh::test::tiny_test::test<"nested table divisor proofs">,
#if defined(FACIO_NATIVE_RUNTIME_TEST)
        jh::test::tiny_test::test<"Native effectful known divisor">,
        jh::test::tiny_test::test<"Native effectful known remainder">,
        jh::test::tiny_test::test<"Native dead write constant">,
#endif
        jh::test::tiny_test::test<"reject invented nonzero proof"> > {};
namespace tests { [[maybe_unused]] const tt::session<"SUBLEQ divisor proofs"> registered{}; }
