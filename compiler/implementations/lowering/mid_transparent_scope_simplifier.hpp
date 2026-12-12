#pragma once

#include "../../domain/mid_ir/program.hpp"
#include <facio/compiler/language.hpp>

namespace facio::compiler::implementations {

class MidTransparentScopeSimplifier {
public:
    using Result = jh::meta::expected<bool, CompileError>;
    [[nodiscard]] static Result simplify(domain::mid_ir::Program& program) noexcept;
};

} // namespace facio::compiler::implementations
