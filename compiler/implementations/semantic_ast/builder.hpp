#pragma once

#include "../../domain/semantic_ast/program.hpp"
#include <facio/compiler/language.hpp>

namespace facio::compiler::implementations {

class SemanticAstBuilder {
public:
    using Result = jh::meta::expected<domain::semantic_ast::Program, CompileError>;
    [[nodiscard]] static Result build(domain::ast::Program&& syntax) noexcept;
};

} // namespace facio::compiler::implementations
