#pragma once

#include "../../domain/mid_ir/program.hpp"
#include <facio/compiler/language.hpp>

namespace facio::compiler::implementations {

class MidRuntimePruner {
public:
    using Result = jh::meta::expected<bool, CompileError>;
    [[nodiscard]] static Result prune(domain::mid_ir::Program& program) noexcept;
    [[nodiscard]] static Result prune_export(domain::mid_ir::Program& program) noexcept;
};

} // namespace facio::compiler::implementations
