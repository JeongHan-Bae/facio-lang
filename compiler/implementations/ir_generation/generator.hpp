#pragma once

#include "../../domain/typed_ir/program.hpp"
#include "../../domain/semantic_ast/program.hpp"
#include <facio/compiler/language.hpp>

#include <utility>
#include <vector>

namespace facio::compiler::implementations {

struct PrerequisiteValues {
    domain::typed_ir::Program program;
    domain::typed_ir::ExprId root;
    std::vector<std::pair<domain::semantic_ast::SymbolId, domain::typed_ir::SymbolId>> symbols;
    std::vector<domain::typed_ir::TypeId> type_remap;
    std::vector<domain::semantic_ast::TypeId> type_origin;
};

class HighIrGenerator {
public:
    using Result = jh::meta::expected<domain::typed_ir::Program, CompileError>;
    [[nodiscard]] static Result generate(const domain::semantic_ast::Program& source) noexcept;
    [[nodiscard]] static jh::meta::expected<PrerequisiteValues, CompileError>
        generate_prerequisite_values(const domain::semantic_ast::Program& source,
                                     domain::ast::ExprId root) noexcept;
};

} // namespace facio::compiler::implementations
