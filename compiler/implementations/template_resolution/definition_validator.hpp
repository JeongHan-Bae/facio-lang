#pragma once

#include "../../domain/ast/program.hpp"
#include <facio/compiler/language.hpp>

namespace facio::compiler::implementations {

class TemplateDefinitionValidator {
public:
    using Result = CompileOutcome<bool>;
    [[nodiscard]] static Result validate(const domain::ast::Program& source) noexcept;
};

} // namespace facio::compiler::implementations
