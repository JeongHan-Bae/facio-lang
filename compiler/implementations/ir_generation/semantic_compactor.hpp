#pragma once

#include "../../domain/semantic_ast/program.hpp"
#include <facio/compiler/language.hpp>
#include <jh/meta>

namespace facio::compiler::implementations {

class SemanticAstCompactor {
public:
    using Result = jh::meta::expected<domain::semantic_ast::Program, CompileError>;
    [[nodiscard]] static Result compact(const domain::semantic_ast::Program& source) noexcept;
};

} // namespace facio::compiler::implementations
