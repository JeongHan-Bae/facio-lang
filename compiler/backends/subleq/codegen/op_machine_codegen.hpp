#pragma once

#include "../op_ir/program.hpp"
#include "../symbolic/program.hpp"
#include <facio/compiler/compiler.hpp>

namespace facio::compiler::backends::subleq_target {

class OpMachineCodegen {
public:
    using Output = backends::subleq_target::symbolic::SymbolicProgram;
    using Error = CompileError;
    [[nodiscard]] static jh::meta::expected<Output, CompileError>
    generate(const backends::subleq_target::op_ir::Program& program) noexcept;
};

} // namespace facio::compiler::backends::subleq_target
