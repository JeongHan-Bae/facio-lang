#include "mid_consteval_pass.hpp"

#include <algorithm>
#include <limits>
#include <new>
#include <ranges>
#include <string>

namespace facio::compiler::implementations {
namespace {
namespace m = domain::mid_ir;
namespace h = domain::typed_ir;

CompileError compile_error(MidExecutionError reason) noexcept {
    switch (reason) {
    case MidExecutionError::division_by_zero: return CompileError::consteval_division_by_zero;
    case MidExecutionError::array_bounds: return CompileError::consteval_array_bounds;
    case MidExecutionError::fuel_exhausted: return CompileError::consteval_fuel_exhausted;
    case MidExecutionError::memory_exhausted: return CompileError::consteval_memory_exhausted;
    case MidExecutionError::aggregate_limit_exhausted: return CompileError::consteval_aggregate_limit_exhausted;
    case MidExecutionError::call_depth_exhausted: return CompileError::consteval_call_depth_exhausted;
    case MidExecutionError::missing_return: return CompileError::consteval_missing_return;
    case MidExecutionError::invalid_effect: return CompileError::consteval_effect;
    case MidExecutionError::recursive_call: return CompileError::recursive_call;
    case MidExecutionError::out_of_memory: return CompileError::out_of_memory;
    case MidExecutionError::invalid_ir:
    case MidExecutionError::target_overlap:
    case MidExecutionError::explicit_trap:
    case MidExecutionError::internal_error: return CompileError::internal_error;
    }
    return CompileError::internal_error;
}

enum class ConstClass : std::uint8_t { known, evaluable, required_consteval, runtime };
ConstClass combine(ConstClass left, ConstClass right) noexcept {
    return static_cast<ConstClass>(std::max(static_cast<int>(left), static_cast<int>(right)));
}

class Eligibility {
public:
    explicit Eligibility(const m::Program& program) : program_(program),
        available_(program.typed.symbols.size(), false) {
        for (std::size_t i = 0; i < available_.size(); ++i) {
            const auto& symbol = program.typed.symbols[i];
            available_[i] = symbol.kind == h::SymbolKind::constant &&
                (symbol.static_cells.has_value() || symbol.known ||
                 (i < program.constants.size() && program.constants[i].has_value()));
        }
    }
    void available(h::SymbolId symbol) { available_[symbol] = true; }

    [[nodiscard]] jh::meta::expected<ConstClass, CompileError>
    classify(h::ExprId id, std::uint32_t depth = 0) const {
        if (id >= program_.typed.values.size() || depth > 512)
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        const auto& value = program_.typed.values[id];
        const auto& node = value.node;
        if (std::holds_alternative<h::Integer>(node) || std::holds_alternative<h::Boolean>(node))
            return ConstClass::known;
        if (const auto* read = std::get_if<h::Read>(&node)) {
            if (read->symbol >= available_.size())
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
            return available_[read->symbol] ? ConstClass::known : ConstClass::runtime;
        }
        if (const auto* group = std::get_if<h::Group>(&node)) return classify(group->inner, depth + 1);
        if (const auto* unary = std::get_if<h::Unary>(&node)) {
            auto inner = classify(unary->operand, depth + 1);
            if (!inner) return inner;
            return combine(ConstClass::evaluable, *inner);
        }
        if (const auto* binary = std::get_if<h::Binary>(&node)) {
            auto left = classify(binary->left, depth + 1);
            if (!left) return left;
            auto right = classify(binary->right, depth + 1);
            if (!right) return right;
            return combine(ConstClass::evaluable, combine(*left, *right));
        }
        if (const auto* field = std::get_if<h::ExtractField>(&node)) {
            auto base = classify(field->base, depth + 1);
            if (!base) return base;
            return combine(ConstClass::evaluable, *base);
        }
        if (const auto* index = std::get_if<h::CheckedIndex>(&node)) {
            auto base = classify(index->base, depth + 1);
            if (!base) return base;
            auto position = classify(index->index, depth + 1);
            if (!position) return position;
            return combine(ConstClass::evaluable, combine(*base, *position));
        }
        if (const auto* record = std::get_if<h::ConstructRecord>(&node)) {
            auto result = ConstClass::evaluable;
            for (const auto& field : record->fields) {
                auto child = classify(field.value, depth + 1);
                if (!child) return child;
                result = combine(result, *child);
            }
            return result;
        }
        if (const auto* list = std::get_if<h::ConstructArrayList>(&node)) {
            auto result = ConstClass::evaluable;
            for (auto id_element : list->elements) {
                auto child = classify(id_element, depth + 1);
                if (!child) return child;
                result = combine(result, *child);
            }
            return result;
        }
        if (const auto* repeat = std::get_if<h::ConstructArrayRepeat>(&node)) {
            auto element = classify(repeat->value, depth + 1);
            if (!element) return element;
            auto count = classify(repeat->count, depth + 1);
            if (!count) return count;
            return combine(ConstClass::evaluable, combine(*element, *count));
        }
        if (const auto* call = std::get_if<h::ConstevalCall>(&node)) {
            const auto found = std::ranges::find_if(program_.typed.consteval_functions,
                [&](const h::ConstevalFunction& function) { return function.name == call->name; });
            if (found == program_.typed.consteval_functions.end())
                return jh::meta::unexpected{CompileError::unknown_name};
            if (found->result != value.type || found->parameters.size() != call->arguments.size())
                return jh::meta::unexpected{CompileError::type_mismatch};
            auto result = ConstClass::required_consteval;
            for (std::size_t i = 0; i < call->arguments.size(); ++i) {
                const auto param = found->parameters[i];
                const auto arg = call->arguments[i];
                if (param >= program_.typed.symbols.size() || arg >= program_.typed.values.size() ||
                    program_.typed.values[arg].type != program_.typed.symbols[param].type)
                    return jh::meta::unexpected{CompileError::type_mismatch};
                auto child = classify(arg, depth + 1);
                if (!child) return child;
                result = combine(result, *child);
            }
            return result;
        }
        return jh::meta::unexpected{CompileError::invalid_semantic_ast};
    }
private:
    const m::Program& program_;
    std::vector<bool> available_;
};
} // namespace

MidConstantOptimizer::Result MidConstantOptimizer::optimize(m::Program& program) noexcept {
    try {
        if (program.value_flows.size() != program.typed.values.size())
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        const auto original_count = program.typed.values.size();
        for (std::size_t id = 0; id < original_count; ++id) {
            const auto original = program.typed.values[id];
            if (original.constant_state != h::ConstState::known || original.may_trap ||
                original.type >= program.typed.types.size()) continue;
            bool in_consteval_function = false;
            for (const auto& function : program.typed.consteval_functions)
                if (original.source.begin >= function.source.begin &&
                    original.source.end <= function.source.end)
                    in_consteval_function = true;
            if (!in_consteval_function) continue;
            const auto* binary = std::get_if<h::Binary>(&original.node);
            if (!std::holds_alternative<h::Group>(original.node) &&
                !std::holds_alternative<h::Unary>(original.node) &&
                (!binary || binary->op == h::BinaryOp::logical_and ||
                 binary->op == h::BinaryOp::logical_or)) continue;
            const auto kind = program.typed.types[original.type].kind;
            if (kind == h::TypeKind::boolean) {
                program.typed.values[id].node = h::Boolean{original.known_value != 0};
            } else if (kind == h::TypeKind::int32 && original.known_value >= 0) {
                program.typed.values[id].node = h::Integer{std::to_string(original.known_value)};
            } else if (kind == h::TypeKind::int32) {
                if (program.typed.values.size() >= std::numeric_limits<h::ExprId>::max())
                    return jh::meta::unexpected{CompileError::program_too_large};
                const auto magnitude = -static_cast<std::int64_t>(original.known_value);
                const auto child_id = static_cast<h::ExprId>(program.typed.values.size());
                const bool fits_positive_int = magnitude <= std::numeric_limits<std::int32_t>::max();
                program.typed.values.push_back({h::Integer{std::to_string(magnitude)}, original.type,
                    fits_positive_int ? h::ConstState::known : h::ConstState::unknown,
                    fits_positive_int ? static_cast<std::int32_t>(magnitude) : 0,
                    {}, fits_positive_int, false, original.source});
                program.value_flows.emplace_back();
                program.typed.values[id].node = h::Unary{h::UnaryOp::negate, child_id};
            } else continue;
            program.value_flows[id].clear();
        }
        return true;
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

MidConstantAnalysis::Result MidConstantAnalysis::analyze(const m::Program& program) noexcept {
    try {
        MidConstevalPlan plan;
        Eligibility eligibility{program};
        for (const auto& declaration : program.typed.globals) {
            if (!declaration.initializer) continue;
            if (declaration.symbol >= program.typed.symbols.size() ||
                *declaration.initializer >= program.typed.values.size())
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
            if (program.typed.symbols[declaration.symbol].kind != h::SymbolKind::constant) continue;
            auto category = eligibility.classify(*declaration.initializer);
            if (!category) return jh::meta::unexpected{category.error()};
            if (*category == ConstClass::runtime)
                return jh::meta::unexpected{CompileError::invalid_constant};
            if (*category != ConstClass::required_consteval) continue;
            if (program.typed.values[*declaration.initializer].type !=
                program.typed.symbols[declaration.symbol].type)
                return jh::meta::unexpected{CompileError::type_mismatch};
            plan.requests.push_back({declaration.symbol, *declaration.initializer});
            eligibility.available(declaration.symbol);
        }
        return plan;
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

MidPassOutcome MidConstevalPass::execute(m::Program& program, const MidConstevalPlan& plan) noexcept {
    try {
        if (program.constants.size() != program.typed.symbols.size())
            return MidCompileFailure{CompileError::invalid_semantic_ast, {}};
        for (const auto& request : plan.requests) {
            if (request.symbol >= program.constants.size() ||
                request.expression >= program.typed.values.size())
                return MidCompileFailure{CompileError::invalid_semantic_ast, {}};
            auto result = MidExecutor::evaluate_consteval_expression(program, request.expression);
            if (!result) {
                const auto error = result.error();
                return MidCompileFailure{compile_error(error.reason), error.origin};
            }
            if (result->type != program.typed.symbols[request.symbol].type)
                return MidCompileFailure{CompileError::type_mismatch,
                    program.typed.values[request.expression].source};
            program.constants[request.symbol] = *result;
        }
        return true;
    } catch (const std::bad_alloc&) {
        return MidCompileFailure{CompileError::out_of_memory, {}};
    } catch (...) {
        return MidCompileFailure{CompileError::internal_error, {}};
    }
}

MidConstevalSimplifier::Result MidConstevalSimplifier::simplify(
    m::Program& program, const MidConstevalPlan& plan) noexcept {
    for (const auto& request : plan.requests) {
        if (request.symbol >= program.constants.size() || !program.constants[request.symbol])
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        const auto found = std::ranges::find_if(program.typed.globals,
            [&](const h::Declaration& declaration) { return declaration.symbol == request.symbol; });
        if (found == program.typed.globals.end() || !found->initializer)
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        found->initializer.reset();
    }
    program.consteval_code.clear();
    program.consteval_entry.clear();
    program.typed.consteval_functions.clear();
    return true;
}

} // namespace facio::compiler::implementations
