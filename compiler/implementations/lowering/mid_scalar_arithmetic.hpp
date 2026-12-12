#pragma once

#include "../../domain/typed_ir/program.hpp"

#include <jh/meta>

#include <cstdint>

namespace facio::compiler::implementations {

enum class ScalarArithmeticError : std::uint8_t {
    division_by_zero, invalid_operation,
};

using ScalarArithmeticResult =
    jh::meta::expected<std::int32_t, ScalarArithmeticError>;

[[nodiscard]] ScalarArithmeticResult evaluate_scalar_binary(
    domain::typed_ir::BinaryOp operation, std::int32_t left,
    std::int32_t right) noexcept;

} // namespace facio::compiler::implementations
