#pragma once

#include "../../domain/mid_ir/program.hpp"
#include <facio/compiler/language.hpp>

namespace facio::compiler::implementations {

class MidVerifier {
public:
    using Result = jh::meta::expected<bool, CompileError>;
    [[nodiscard]] static Result verify(const domain::mid_ir::Program& program) noexcept;
    [[nodiscard]] static Result verify_export(const domain::mid_ir::Program& program) noexcept;
    [[nodiscard]] static Result verify_final_export(const domain::mid_ir::Program& program) noexcept;
};

} // namespace facio::compiler::implementations
