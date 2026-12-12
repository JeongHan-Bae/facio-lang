#pragma once

#include "../../domain/semantic_ast/program.hpp"
#include <facio/compiler/language.hpp>

namespace facio::compiler::implementations {

class LoopRules {
public:
    [[nodiscard]] static CompileOutcome<bool> check(
        const domain::semantic_ast::Program& program) noexcept;
};

} // namespace facio::compiler::implementations
