#include "mid_consteval_pass.hpp"
#include "mid_runtime_pruner.hpp"

#include <algorithm>
#include <limits>
#include <new>
#include <optional>
#include <ranges>
#include <string>
#include <utility>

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
        if (std::holds_alternative<h::Integer>(node) ||
            std::holds_alternative<h::Boolean>(node) ||
            std::holds_alternative<h::ZeroValue>(node))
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

class RuntimeCallCollector {
public:
    explicit RuntimeCallCollector(const m::Program& program)
        : program_(program), visited_(program.typed.values.size()) {}

    [[nodiscard]] std::optional<std::vector<h::ExprId>> collect() {
        for (const auto& instruction : program_.code) {
            switch (instruction.op) {
            case m::Op::enter_block:
                if (!block(instruction.operand)) return std::nullopt;
                break;
            case m::Op::execute_assignment:
            case m::Op::call:
                if (!statement(instruction.operand)) return std::nullopt;
                break;
            case m::Op::check_places:
                if (instruction.operand >= program_.place_checks.size())
                    return std::nullopt;
                for (const auto place_id :
                     program_.place_checks[instruction.operand].places)
                    if (!place(place_id)) return std::nullopt;
                break;
            case m::Op::branch_false:
                if (!value(instruction.operand, 0)) return std::nullopt;
                break;
            default:
                break;
            }
        }
        return std::move(calls_);
    }

private:
    const m::Program& program_;
    std::vector<bool> visited_;
    std::vector<h::ExprId> calls_;

    [[nodiscard]] bool value(h::ExprId id, std::uint32_t depth) {
        if (id >= program_.typed.values.size() || depth > 512) return false;
        if (visited_[id]) return true;
        visited_[id] = true;
        const auto& node = program_.typed.values[id].node;
        const auto child = [&](h::ExprId next) {
            return value(next, depth + 1);
        };
        if (const auto* group = std::get_if<h::Group>(&node))
            return child(group->inner);
        if (const auto* unary = std::get_if<h::Unary>(&node))
            return child(unary->operand);
        if (const auto* binary = std::get_if<h::Binary>(&node))
            return child(binary->left) && child(binary->right);
        if (const auto* field = std::get_if<h::ExtractField>(&node))
            return child(field->base);
        if (const auto* index = std::get_if<h::CheckedIndex>(&node))
            return child(index->base) && child(index->index);
        if (const auto* record = std::get_if<h::ConstructRecord>(&node))
            return std::ranges::all_of(record->fields,
                [&](const h::FieldValue& member) {
                    return child(member.value);
                });
        if (const auto* list = std::get_if<h::ConstructArrayList>(&node))
            return std::ranges::all_of(list->elements, child);
        if (const auto* repeat = std::get_if<h::ConstructArrayRepeat>(&node))
            return child(repeat->value) && child(repeat->count);
        if (const auto* call = std::get_if<h::ConstevalCall>(&node)) {
            if (!std::ranges::all_of(call->arguments, child)) return false;
            calls_.push_back(id);
        }
        return true;
    }

    [[nodiscard]] bool place(h::PlaceId id) {
        if (id >= program_.typed.places.size()) return false;
        for (const auto& step : program_.typed.places[id].steps)
            if (const auto* index = std::get_if<h::IndexStep>(&step))
                if (!value(index->index, 0)) return false;
        return true;
    }

    [[nodiscard]] bool statement(h::StmtId id) {
        if (id >= program_.typed.statements.size()) return false;
        const auto& statement = program_.typed.statements[id];
        for (const auto target :
             statement.evaluation.locate_targets_first)
            if (!place(target)) return false;
        for (const auto expression :
             statement.evaluation.evaluate_values_second)
            if (!value(expression, 0)) return false;
        if (const auto* call = std::get_if<h::Call>(&statement.node)) {
            for (const auto argument : call->arguments)
                if (!value(argument, 0)) return false;
            for (const auto& actual : call->output_actuals)
                if (actual && !place(*actual)) return false;
        }
        return true;
    }

    [[nodiscard]] bool block(h::BlockId id) {
        if (id >= program_.typed.blocks.size()) return false;
        return std::ranges::all_of(program_.typed.blocks[id].declarations,
            [&](const h::Declaration& declaration) {
                return (!declaration.extent || value(*declaration.extent, 0)) &&
                    (!declaration.initializer || value(*declaration.initializer, 0));
            });
    }
};
} // namespace

CompileError mid_compile_error(MidExecutionError reason) noexcept {
    return compile_error(reason);
}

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
        std::vector<bool> resolved(program.typed.globals.size(), false);
        std::size_t remaining = program.typed.globals.size();
        while (remaining > 0) {
            bool advanced = false;
            for (std::size_t i = 0; i < program.typed.globals.size(); ++i) {
                if (resolved[i]) continue;
                const auto& declaration = program.typed.globals[i];
                if (declaration.symbol >= program.typed.symbols.size() ||
                    (declaration.initializer &&
                     *declaration.initializer >= program.typed.values.size()))
                    return jh::meta::unexpected{CompileError::invalid_semantic_ast};
                if (declaration.initializer) {
                    auto category = eligibility.classify(*declaration.initializer);
                    if (!category) return jh::meta::unexpected{category.error()};
                    if (*category == ConstClass::runtime) continue;
                    if (program.typed.values[*declaration.initializer].type !=
                        program.typed.symbols[declaration.symbol].type)
                        return jh::meta::unexpected{CompileError::type_mismatch};
                    const auto& symbol = program.typed.symbols[declaration.symbol];
                    const bool pending_global = !symbol.static_cells &&
                        (declaration.symbol >= program.constants.size() ||
                         !program.constants[declaration.symbol]);
                    if (*category == ConstClass::required_consteval || pending_global)
                        plan.requests.push_back({declaration.symbol, *declaration.initializer});
                }
                if (program.typed.symbols[declaration.symbol].kind == h::SymbolKind::constant)
                    eligibility.available(declaration.symbol);
                resolved[i] = true;
                --remaining;
                advanced = true;
            }
            if (!advanced) return jh::meta::unexpected{CompileError::invalid_constant};
        }
        return plan;
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

MidPassOutcome MidConstevalPass::execute(m::Program& program, const MidConstevalPlan& plan,
                                         MidConstevalLimits limits) noexcept {
    try {
        if (program.constants.size() != program.typed.symbols.size())
            return MidCompileFailure{CompileError::invalid_semantic_ast, {}};
        for (const auto& request : plan.requests) {
            if (request.symbol >= program.constants.size() ||
                request.expression >= program.typed.values.size())
                return MidCompileFailure{CompileError::invalid_semantic_ast, {}};
            auto result = MidExecutor::evaluate_consteval_expression(
                program, request.expression, limits);
            if (!result) {
                const auto error = result.error();
                return MidCompileFailure{mid_compile_error(error.reason), error.origin};
            }
            if (result->type != program.typed.symbols[request.symbol].type)
                return MidCompileFailure{CompileError::type_mismatch,
                    program.typed.values[request.expression].source};
            program.constants[request.symbol] = *result;
        }
        auto runtime_calls = RuntimeCallCollector{program}.collect();
        if (!runtime_calls)
            return MidCompileFailure{CompileError::invalid_semantic_ast, {}};
        for (const auto expression : *runtime_calls) {
            const auto origin = program.typed.values[expression].source;
            auto category = Eligibility{program}.classify(expression);
            if (!category)
                return MidCompileFailure{category.error(), origin};
            if (*category == ConstClass::runtime)
                return MidCompileFailure{CompileError::invalid_constant, origin};
            auto result = MidExecutor::evaluate_consteval_expression(
                program, expression, limits);
            if (!result) {
                const auto error = result.error();
                return MidCompileFailure{mid_compile_error(error.reason),
                                         error.origin};
            }
            if (result->type != program.typed.values[expression].type)
                return MidCompileFailure{CompileError::type_mismatch, origin};
            if (program.typed.symbols.size() >=
                std::numeric_limits<h::SymbolId>::max())
                return MidCompileFailure{CompileError::program_too_large,
                                         origin};
            const auto symbol =
                static_cast<h::SymbolId>(program.typed.symbols.size());
            program.typed.symbols.push_back({
                "$consteval$" + std::to_string(expression),
                result->type, h::SymbolKind::constant, false, 0, origin});
            program.constants.emplace_back(*result);
            auto& value = program.typed.values[expression];
            value.node = h::Read{symbol};
            value.may_trap = false;
            value.compile_time_evaluable = true;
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
    for (auto& declaration : program.typed.globals)
        if (declaration.initializer &&
            declaration.symbol < program.constants.size() &&
            program.constants[declaration.symbol])
            declaration.initializer.reset();
    program.consteval_code.clear();
    program.consteval_code_scopes.clear();
    program.consteval_entry.clear();
    program.typed.consteval_functions.clear();
    return MidRuntimePruner::prune(program);
}

} // namespace facio::compiler::implementations
