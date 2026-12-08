#pragma once

#include "dependent_graph.hpp"
#include "prerequisite_evaluator.hpp"

namespace facio::compiler::implementations {

class CandidateResolver {
public:
    using Result = CompileOutcome<std::uint32_t>;

    [[nodiscard]] static Result select(const domain::semantic_ast::Program& source,
                                       const DependentGraph& dependencies,
                                       std::uint32_t use,
                                       const std::vector<MidValue>& arguments,
                                       MidConstevalLimits limits = {},
                                       const std::vector<std::vector<domain::semantic_ast::TypeId>>*
                                           concrete_signatures = nullptr) noexcept;
};

} // namespace facio::compiler::implementations
