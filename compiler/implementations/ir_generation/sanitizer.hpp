#pragma once

#include "../../domain/ast/program.hpp"
#include "../../domain/typed_ir/program.hpp"
#include <facio/compiler/language.hpp>

#include <variant>

namespace facio::compiler::implementations {

class SourceTypeAcyclicity {
public:
    using Result = std::variant<bool, CompileFailure>;
    [[nodiscard]] static Result check(const domain::ast::Program& program) noexcept;
};

class SourceCallAcyclicity {
public:
    using Result = std::variant<bool, CompileFailure>;
    [[nodiscard]] static Result check(const domain::ast::Program& program) noexcept;
};

class HighIrSanitizer {
public:
    using TypeResult = std::variant<bool, CompileFailure>;
    [[nodiscard]] static TypeResult
    validate_types(const domain::typed_ir::Program& program) noexcept;
    using CallResult = std::variant<bool, CompileFailure>;
    [[nodiscard]] static CallResult
    validate_calls(const domain::typed_ir::Program& program) noexcept;
};

} // namespace facio::compiler::implementations
