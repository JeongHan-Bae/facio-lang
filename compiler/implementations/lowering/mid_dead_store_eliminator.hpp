#pragma once

#include "../../domain/mid_ir/program.hpp"
#include <facio/compiler/language.hpp>

#include <jh/meta>

namespace facio::compiler::implementations {

class MidDeadStoreEliminator {
public:
    using Result = jh::meta::expected<bool, CompileError>;
    // Returns whether any executable store was removed.
    [[nodiscard]] static Result eliminate(domain::mid_ir::Program& program) noexcept;
};

} // namespace facio::compiler::implementations
