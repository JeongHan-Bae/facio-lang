#pragma once

#include "../../domain/ast/program.hpp"
#include <facio/compiler/language.hpp>
#include <jh/meta>

#include <cstdint>
#include <string>
#include <variant>
#include <vector>

namespace facio::compiler::implementations {

struct TemplateBinding {
    std::string name;
    std::variant<std::int32_t, bool, std::string> value;
};

class AstSpecializer {
public:
    template<class T> using Result = jh::meta::expected<T, CompileError>;

    [[nodiscard]] static Result<domain::ast::StructDef> record(
        domain::ast::Program& arena, domain::ast::StructDef definition,
        const std::vector<TemplateBinding>& bindings,
        std::string concrete_name) noexcept;
    [[nodiscard]] static Result<domain::ast::Procedure> procedure(
        domain::ast::Program& arena, domain::ast::Procedure definition,
        const std::vector<TemplateBinding>& bindings,
        std::string concrete_name) noexcept;
    [[nodiscard]] static Result<domain::ast::ConstevalFunction> function(
        domain::ast::Program& arena, domain::ast::ConstevalFunction definition,
        const std::vector<TemplateBinding>& bindings,
        std::string concrete_name) noexcept;
    [[nodiscard]] static Result<domain::ast::ExprId> expression(
        domain::ast::Program& arena, domain::ast::ExprId source,
        const std::vector<TemplateBinding>& bindings) noexcept;
    [[nodiscard]] static Result<domain::ast::TypeRef> type_ref(
        domain::ast::Program& arena, domain::ast::TypeRef source,
        const std::vector<TemplateBinding>& bindings) noexcept;
};

} // namespace facio::compiler::implementations
