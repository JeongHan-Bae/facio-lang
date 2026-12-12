#pragma once

#include "../../domain/mid_ir/program.hpp"
#include <facio/compiler/language.hpp>

namespace facio::compiler::implementations {

class MidControlFlow {
public:
    using Result = jh::meta::expected<std::vector<domain::mid_ir::BasicBlock>, CompileError>;
    [[nodiscard]] static Result derive(const domain::mid_ir::Program& program) noexcept;
};

} // namespace facio::compiler::implementations
