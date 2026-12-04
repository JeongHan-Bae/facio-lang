#pragma once

#include "../op_ir/program.hpp"
#include <facio/compiler/compiler.hpp>

namespace facio::compiler::backends::subleq_target {

class OpVerifier {
public:
    using Error = CompileError;
    using Result = jh::meta::expected<bool, CompileError>;
    [[nodiscard]] static Result verify(const backends::subleq_target::op_ir::Program& program) noexcept;
};

} // namespace facio::compiler::backends::subleq_target
