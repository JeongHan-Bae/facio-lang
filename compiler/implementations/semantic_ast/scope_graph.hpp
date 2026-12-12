#pragma once

#include "../../domain/semantic_ast/program.hpp"
#include <facio/compiler/language.hpp>
#include <jh/meta>

namespace facio::compiler::implementations {

class ScopeGraph {
public:
    [[nodiscard]] static jh::meta::expected<bool, CompileError> populate(
        domain::semantic_ast::Program& program) noexcept;
};

} // namespace facio::compiler::implementations
