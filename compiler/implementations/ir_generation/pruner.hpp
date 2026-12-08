#pragma once

#include "../../domain/typed_ir/program.hpp"
#include <facio/compiler/language.hpp>

namespace facio::compiler::implementations {

class HighIrPruner {
public:
    using Result = jh::meta::expected<domain::typed_ir::Program, CompileError>;
    [[nodiscard]] static Result prune(domain::typed_ir::Program&& program) noexcept;
};

} // namespace facio::compiler::implementations
