#pragma once

#include "../../domain/mid_ir/program.hpp"
#include <facio/compiler/language.hpp>

namespace facio::compiler::implementations {

class MidLowering {
public:
    using Result = jh::meta::expected<domain::mid_ir::Program, CompileError>;
    [[nodiscard]] static Result lower(domain::typed_ir::Program&& source) noexcept;
};

} // namespace facio::compiler::implementations
