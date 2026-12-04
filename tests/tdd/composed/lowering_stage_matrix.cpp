#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>
#include "fixtures/lowering_programs.hpp"
#include "implementations/lowering/mid_lowering.hpp"
#include "backends/subleq/lowering/op_lowering.hpp"
#include "backends/subleq/lowering/op_verifier.hpp"
#include "backends/subleq/codegen/op_machine_codegen.hpp"
#include "backends/subleq/assembler/symbolic_assembler.hpp"

#ifdef SUBLEQ_STAGE_TO_NATIVE
#include <subleq/runtime/machine.hpp>
#endif

namespace tests {
namespace tt = jh::test::tiny_test;
namespace impl = facio::compiler::implementations;
namespace backend = facio::compiler::backends::subleq_target;
namespace o = facio::compiler::backends::subleq_target::op_ir;

#ifdef SUBLEQ_STAGE_FROM_HIGH
void high_to_op() {
    auto mid = impl::MidLowering{}.lower(subleq::tests::fixtures::high_sum());
    tt::expect(bool(mid), "direct High IR lowers to Mid IR");
    if (!mid) return;
    auto op = backend::OpLowering::lower(*mid);
    tt::expect(bool(op) && bool(backend::OpVerifier{}.verify(*op)),
               "High-to-Mid and Mid-to-Op composition produces verified OpIR");
    if (!op) return;
    tt::expect(!op->operations.empty() &&
               std::holds_alternative<o::Present>(op->operations[op->operations.size() - 2].node) &&
               std::holds_alternative<o::Halt>(op->operations.back().node),
               "High source order reaches OpIR publication followed by natural halt");
    const auto& published = op->operations[op->operations.size() - 2];
    tt::expect(published.effect.publishes && published.effect.may_suspend &&
               op->source_sites[published.site.value].begin == 18,
               "composed stages preserve publication effect and High source origin");
}
#endif

#ifdef SUBLEQ_STAGE_TO_NATIVE
void to_native() {
#ifdef SUBLEQ_STAGE_FROM_HIGH
    auto lowered = impl::MidLowering{}.lower(subleq::tests::fixtures::high_sum());
    tt::expect(bool(lowered), "High IR enters first Lowering stage");
    if (!lowered) return;
    auto mid = std::move(*lowered);
#else
    auto mid = subleq::tests::fixtures::mid_sum();
#endif
    auto op = backend::OpLowering::lower(mid);
    tt::expect(bool(op), "Mid IR enters Op lowering");
    if (!op) return;
    auto symbolic = backend::OpMachineCodegen::generate(*op);
    tt::expect(bool(symbolic), "OpIR reaches symbolic SUBLEQ");
    if (!symbolic) return;
    auto image = backend::SymbolicAssembler::assemble(*symbolic);
    tt::expect(bool(image) && image->exports.size() == 1,
               "symbolic assembly resolves Program Image and output binding");
    if (!image) return;
    subleq::runtime::Machine machine;
    tt::expect(bool(machine.load(*image)), "Native Runtime accepts composed image");
    if (machine.status() != subleq::runtime::Status::ready) return;
    auto frame = machine.run(100000);
    tt::expect(frame && frame->status == subleq::runtime::Status::frame_ready &&
               machine.memory()[image->exports[0].address] == 42,
               "composed stages execute to expected published value on real SUBLEQ");
    subleq::runtime::Machine sliced;
    if (!sliced.load(*image)) { tt::expect(false, "sliced composed image loads"); return; }
    subleq::runtime::Status sliced_status = subleq::runtime::Status::ready;
    for (int i = 0; i < 10000 && sliced_status == subleq::runtime::Status::ready; ++i) {
        auto step = sliced.run(1);
        if (!step) { tt::expect(false, "composed image single-step executes"); return; }
        if (step->status != subleq::runtime::Status::budget_exhausted)
            sliced_status = step->status;
    }
    tt::expect(sliced_status == subleq::runtime::Status::frame_ready &&
               sliced.memory() == machine.memory() && sliced.pc() == machine.pc(),
               "Mid-or-High to machine composition survives every instruction budget cut");
    auto halted = machine.run(100000);
    tt::expect(halted && halted->status == subleq::runtime::Status::halted,
               "composed stage continuation reaches normal halt");
}
#ifdef SUBLEQ_STAGE_FROM_HIGH
void high_error_propagation() {
    auto high = subleq::tests::fixtures::high_sum();
    high.values[2].node = facio::compiler::domain::typed_ir::Group{999};
    auto lowered = impl::MidLowering{}.lower(std::move(high));
    tt::expect(!lowered && lowered.error() == facio::compiler::CompileError::invalid_semantic_ast,
               "invalid High reference stops full composition before machine emission");
}
#endif
#endif
}

#ifdef SUBLEQ_STAGE_FROM_HIGH
template<> struct jh::test::tiny_test::test<"High to Op"> :
    jh::test::tiny_test::test_definition<"High to Op", &tests::high_to_op> {};
#endif
#ifdef SUBLEQ_STAGE_TO_NATIVE
template<> struct jh::test::tiny_test::test<"to Native SUBLEQ"> :
    jh::test::tiny_test::test_definition<"to Native SUBLEQ", &tests::to_native> {};
#ifdef SUBLEQ_STAGE_FROM_HIGH
template<> struct jh::test::tiny_test::test<"High error propagation"> :
    jh::test::tiny_test::test_definition<"High error propagation", &tests::high_error_propagation> {};
#endif
#endif
#if defined(SUBLEQ_STAGE_FROM_HIGH) && defined(SUBLEQ_STAGE_TO_NATIVE)
template<> struct jh::test::tiny_test::session<"High to SUBLEQ composed"> :
    jh::test::tiny_test::session_definition<"High to SUBLEQ composed",
        jh::test::tiny_test::test<"High to Op">,
        jh::test::tiny_test::test<"to Native SUBLEQ">,
        jh::test::tiny_test::test<"High error propagation">> {};
namespace tests { [[maybe_unused]] const tt::session<"High to SUBLEQ composed"> registered{}; }
#elif defined(SUBLEQ_STAGE_FROM_HIGH)
template<> struct jh::test::tiny_test::session<"High to Op composed"> :
    jh::test::tiny_test::session_definition<"High to Op composed",
        jh::test::tiny_test::test<"High to Op">> {};
namespace tests { [[maybe_unused]] const tt::session<"High to Op composed"> registered{}; }
#else
template<> struct jh::test::tiny_test::session<"Mid to SUBLEQ composed"> :
    jh::test::tiny_test::session_definition<"Mid to SUBLEQ composed",
        jh::test::tiny_test::test<"to Native SUBLEQ">> {};
namespace tests { [[maybe_unused]] const tt::session<"Mid to SUBLEQ composed"> registered{}; }
#endif
