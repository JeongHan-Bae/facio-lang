#pragma once

#include "../../domain/mid_ir/program.hpp"
#include "mid_executor.hpp"
#include <facio/compiler/language.hpp>

#include <variant>

namespace facio::compiler::implementations {

[[nodiscard]] CompileError mid_compile_error(MidExecutionError reason) noexcept;

struct MidConstevalRequest {
    domain::typed_ir::SymbolId symbol;
    domain::typed_ir::ExprId expression;
};
struct MidConstevalPlan { std::vector<MidConstevalRequest> requests; };
struct MidCompileFailure { CompileError code; domain::SourceSpan origin; };
using MidPassOutcome = std::variant<bool, MidCompileFailure>;

class MidConstantOptimizer {
public:
    using Result = jh::meta::expected<bool, CompileError>;
    [[nodiscard]] static Result optimize(domain::mid_ir::Program& program) noexcept;
};
class MidConstantAnalysis {
public:
    using Result = jh::meta::expected<MidConstevalPlan, CompileError>;
    [[nodiscard]] static Result analyze(const domain::mid_ir::Program& program) noexcept;
};
class MidConstevalPass {
public:
    [[nodiscard]] static MidPassOutcome execute(domain::mid_ir::Program& program,
                                                 const MidConstevalPlan& plan,
                                                 MidConstevalLimits limits = {}) noexcept;
};
class MidConstevalSimplifier {
public:
    using Result = jh::meta::expected<bool, CompileError>;
    [[nodiscard]] static Result simplify(domain::mid_ir::Program& program,
                                         const MidConstevalPlan& plan) noexcept;
};

} // namespace facio::compiler::implementations
