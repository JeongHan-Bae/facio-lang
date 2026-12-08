#pragma once

#include "../../domain/semantic_ast/program.hpp"
#include "../template_resolution/dependent_graph.hpp"
#include "../lowering/mid_executor.hpp"
#include <facio/compiler/language.hpp>

namespace facio::compiler::implementations {

class SemanticAstBuilder {
public:
    using Result = CompileOutcome<domain::semantic_ast::Program>;
    [[nodiscard]] static Result build(domain::ast::Program&& syntax,
                                      std::uint32_t max_template_instances = 4'096,
                                      const DependentGraph* dependencies = nullptr,
                                      MidConstevalLimits limits = {}) noexcept;
};

} // namespace facio::compiler::implementations
