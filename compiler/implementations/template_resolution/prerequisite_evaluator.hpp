#pragma once

#include "../../domain/mid_ir/program.hpp"
#include "../../domain/semantic_ast/program.hpp"
#include "../lowering/mid_executor.hpp"
#include <facio/compiler/language.hpp>

#include <vector>

namespace facio::compiler::implementations {

struct PrerequisiteBinding {
    domain::semantic_ast::SymbolId symbol;
    domain::mid_ir::ConstantValue value;
};

class PrerequisiteEvaluator {
public:
    using Result = CompileOutcome<domain::mid_ir::ConstantValue>;
    [[nodiscard]] static Result evaluate(
        const domain::semantic_ast::Program& source,
        domain::ast::ExprId expression,
        const std::vector<PrerequisiteBinding>& bindings = {},
        MidConstevalLimits limits = {}) noexcept;
};

} // namespace facio::compiler::implementations
