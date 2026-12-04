#pragma once

#include "../../../domain/mid_ir/program.hpp"
#include "../op_ir/program.hpp"
#include <facio/compiler/compiler.hpp>

namespace facio::compiler::backends::subleq_target {

class OpLowering {
public:
    using Output = backends::subleq_target::op_ir::Program;
    using Error = CompileError;
    using Result = jh::meta::expected<Output, CompileError>;
    [[nodiscard]] static Result lower(const domain::mid_ir::Program& source) noexcept;
};

} // namespace facio::compiler::backends::subleq_target
