#pragma once

#include "../../domain/typed_ir/program.hpp"
#include "../../domain/semantic_ast/program.hpp"
#include <facio/compiler/language.hpp>

namespace facio::compiler::implementations {

class HighIrGenerator {
public:
    using Result = jh::meta::expected<domain::typed_ir::Program, CompileError>;
    [[nodiscard]] static Result generate(const domain::semantic_ast::Program& source) noexcept;
};

} // namespace facio::compiler::implementations
