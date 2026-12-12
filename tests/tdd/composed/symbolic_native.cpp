#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>
#include "backends/subleq/assembler/symbolic_assembler.hpp"
#include <subleq/runtime/machine.hpp>

#include <cstdint>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace symbolic = facio::compiler::backends::subleq_target::symbolic;

void assembler_image_executes_on_native_machine() {
    symbolic::SymbolicProgram program;
    const auto data = [](std::uint32_t index) {
        return symbolic::WordReference{symbolic::ReferenceKind::data, 0, index, 0};
    };
    const auto code = [](std::uint32_t index) {
        return symbolic::WordReference{symbolic::ReferenceKind::code, 0, index, 0};
    };
    const auto event = [](subleq::ControlTarget target) {
        return symbolic::WordReference{symbolic::ReferenceKind::literal,
                                       static_cast<subleq::Cell>(target), 0, 0};
    };
    program.instructions = {
        {data(1), data(2), code(1)},
        {data(0), data(0), event(subleq::ControlTarget::present)},
        {data(0), data(0), event(subleq::ControlTarget::halt)},
    };
    program.data = {0, -5, 0};
    program.exports = {{"answer", 2, 1, "read"}};

    const auto assembled = facio::compiler::backends::subleq_target::SymbolicAssembler::assemble(program);
    tt::expect(bool(assembled), "symbolic program assembles");
    if (!assembled) return;
    subleq::runtime::Machine machine;
    const auto loaded = machine.load(*assembled);
    tt::expect(bool(loaded), "Native Machine accepts assembled image");
    if (!loaded) return;
    const auto first = machine.run(1);
    tt::expect(first && first->status == subleq::runtime::Status::budget_exhausted &&
               machine.memory()[11] == 5 && machine.pc() == 3,
               "first instruction updates exported value");
    const auto second = machine.run(1);
    tt::expect(second && second->status == subleq::runtime::Status::frame_ready &&
               machine.memory()[11] == 5 && machine.pc() == 6,
               "present retains value across budget boundary");
    const auto third = machine.run(1);
    tt::expect(third && third->status == subleq::runtime::Status::halted,
               "resume from present reaches HALT");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"symbolic assembler Native execution">
    : jh::test::tiny_test::test_definition<"symbolic assembler Native execution",
        &tests::assembler_image_executes_on_native_machine> {};
template<> struct jh::test::tiny_test::session<"symbolic Native composition"> :
    jh::test::tiny_test::session_definition<"symbolic Native composition",
        jh::test::tiny_test::test<"symbolic assembler Native execution">> {};
namespace tests { [[maybe_unused]] const tt::session<"symbolic Native composition"> registered{}; }
