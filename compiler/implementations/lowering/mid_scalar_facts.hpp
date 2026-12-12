#pragma once

#include "../../domain/mid_ir/program.hpp"
#include <facio/compiler/language.hpp>

#include <jh/meta>

namespace facio::compiler::implementations {

class MidScalarFacts {
public:
    using Result = jh::meta::expected<bool, CompileError>;
    // Returns true when values, effects, or flows changed.
    [[nodiscard]] static Result refresh(domain::mid_ir::Program& program) noexcept;
    [[nodiscard]] static Result matches_effectful_known(
        const domain::mid_ir::Program& program,
        domain::typed_ir::ExprId expression) noexcept;
};

} // namespace facio::compiler::implementations
