#pragma once

#include "../../domain/mid_ir/program.hpp"

namespace facio::compiler::implementations {

[[nodiscard]] bool mid_scope_access_valid(
    const domain::mid_ir::Program& program);

} // namespace facio::compiler::implementations
