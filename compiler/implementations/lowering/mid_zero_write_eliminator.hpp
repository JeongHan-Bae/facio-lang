#pragma once

#include "../../domain/mid_ir/program.hpp"
#include <facio/compiler/language.hpp>

#include <jh/meta>

namespace facio::compiler::implementations {

class MidZeroWriteEliminator {
public:
    using Result = jh::meta::expected<bool, CompileError>;
    [[nodiscard]] static Result eliminate(domain::mid_ir::Program& program) noexcept;
    [[nodiscard]] static Result verify_omissions(
        const domain::mid_ir::Program& program) noexcept;
};

} // namespace facio::compiler::implementations
