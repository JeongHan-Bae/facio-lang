#include "mid_scalar_arithmetic.hpp"

#include <bit>
#include <limits>

namespace facio::compiler::implementations {

ScalarArithmeticResult evaluate_scalar_binary(
    domain::typed_ir::BinaryOp operation, std::int32_t left,
    std::int32_t right) noexcept {
    namespace h = domain::typed_ir;
    const auto wrap = [](std::uint32_t bits) {
        return std::bit_cast<std::int32_t>(bits);
    };
    switch (operation) {
    case h::BinaryOp::add:
        return wrap(static_cast<std::uint32_t>(left) +
                    static_cast<std::uint32_t>(right));
    case h::BinaryOp::subtract:
        return wrap(static_cast<std::uint32_t>(left) -
                    static_cast<std::uint32_t>(right));
    case h::BinaryOp::multiply:
        return wrap(static_cast<std::uint32_t>(left) *
                    static_cast<std::uint32_t>(right));
    case h::BinaryOp::divide:
        if (right == 0)
            return jh::meta::unexpected{ScalarArithmeticError::division_by_zero};
        return left == std::numeric_limits<std::int32_t>::min() && right == -1
            ? left : left / right;
    case h::BinaryOp::modulo:
        if (right == 0)
            return jh::meta::unexpected{ScalarArithmeticError::division_by_zero};
        return left == std::numeric_limits<std::int32_t>::min() && right == -1
            ? 0 : left % right;
    case h::BinaryOp::less: return left < right;
    case h::BinaryOp::less_equal: return left <= right;
    case h::BinaryOp::greater: return left > right;
    case h::BinaryOp::greater_equal: return left >= right;
    case h::BinaryOp::equal: return left == right;
    case h::BinaryOp::not_equal: return left != right;
    case h::BinaryOp::logical_and: return left != 0 && right != 0;
    case h::BinaryOp::logical_or: return left != 0 || right != 0;
    }
    return jh::meta::unexpected{ScalarArithmeticError::invalid_operation};
}

} // namespace facio::compiler::implementations
