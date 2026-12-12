#pragma once

#include "../../domain/mid_ir/program.hpp"
#include <facio/compiler/language.hpp>

#include <jh/meta>

namespace facio::compiler::implementations {

struct RuntimeFacts;

class MidCallBindingPlanner {
public:
    using Result = jh::meta::expected<bool, CompileError>;
    [[nodiscard]] static Result normalize(domain::mid_ir::Program& program) noexcept;
    [[nodiscard]] static Result prove_source_stable(
        const domain::mid_ir::Program& program, const RuntimeFacts& facts,
        domain::typed_ir::ProcedureId procedure,
        domain::typed_ir::SymbolId formal,
        const domain::typed_ir::Place& source) noexcept;
};

} // namespace facio::compiler::implementations
