#include "prerequisite_evaluator.hpp"

#include "../ir_generation/generator.hpp"
#include "../lowering/mid_consteval_pass.hpp"
#include "../lowering/mid_lowering.hpp"

#include <algorithm>
#include <limits>
#include <new>
#include <ranges>
#include <utility>

namespace facio::compiler::implementations {
namespace {
bool remap_value(MidValue& value, const std::vector<domain::typed_ir::TypeId>& types,
                 std::uint32_t depth = 0) {
    if (value.type >= types.size() || depth > 512 ||
        types[value.type] == std::numeric_limits<domain::typed_ir::TypeId>::max())
        return false;
    value.type = types[value.type];
    for (auto& field : value.fields)
        if (!remap_value(field.second, types, depth + 1)) return false;
    for (auto& element : value.elements)
        if (!remap_value(element, types, depth + 1)) return false;
    return true;
}
} // namespace

PrerequisiteEvaluator::Result PrerequisiteEvaluator::evaluate(
    const domain::semantic_ast::Program& source,
    domain::ast::ExprId expression,
    const std::vector<PrerequisiteBinding>& bindings,
    MidConstevalLimits limits) noexcept {
    const auto origin = expression.value < source.syntax.expressions.size()
        ? source.syntax.expressions[expression].source : domain::SourceSpan{};
    try {
        if (expression.value >= source.expressions.size() ||
            !source.expressions[expression] ||
            !source.expressions[expression]->source_eligible)
            return CompileFailure{CompileError::invalid_constant, origin, {}};
        auto values = HighIrGenerator::generate_prerequisite_values(source, expression);
        if (!values) return CompileFailure{values.error(), origin, {}};
        auto middle = MidLowering::lower(std::move(values->program));
        if (!middle) return CompileFailure{middle.error(), origin, {}};
        for (const auto& binding : bindings) {
            const auto mapped = std::ranges::find_if(values->symbols,
                [&](const auto& entry) { return entry.first == binding.symbol; });
            if (mapped == values->symbols.end()) continue;
            const auto type = middle->typed.symbols[mapped->second].type;
            auto bound = binding.value;
            if (!remap_value(bound, values->type_remap) || bound.type != type ||
                (type == 1 && bound.scalar != 0 && bound.scalar != 1))
                return CompileFailure{CompileError::type_mismatch, origin, {}};
            middle->constants[mapped->second] = std::move(bound);
        }
        auto evaluated = MidExecutor::evaluate_consteval_expression(
            *middle, values->root, limits);
        if (!evaluated) {
            const auto error = evaluated.error();
            return CompileFailure{mid_compile_error(error.reason), error.origin, {}};
        }
        auto output = *evaluated;
        if (!remap_value(output, values->type_origin))
            return CompileFailure{CompileError::invalid_semantic_ast, origin, {}};
        return output;
    } catch (const std::bad_alloc&) {
        return CompileFailure{CompileError::out_of_memory, origin, {}};
    } catch (...) {
        return CompileFailure{CompileError::internal_error, origin, {}};
    }
}

} // namespace facio::compiler::implementations
