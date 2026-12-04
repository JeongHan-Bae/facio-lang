#pragma once

#include "../symbolic/program.hpp"
#include <facio/compiler/compiler.hpp>

namespace facio::compiler::backends::subleq_target {

class SymbolicAssembler {
public:
    using Output = ProgramImage;
    using Error = CompileError;
    [[nodiscard]] static jh::meta::expected<Output, CompileError>
    assemble(const backends::subleq_target::symbolic::SymbolicProgram& source) noexcept;
};

} // namespace facio::compiler::backends::subleq_target
