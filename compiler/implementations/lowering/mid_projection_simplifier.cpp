#include "mid_projection_simplifier.hpp"

#include "mid_verifier.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <new>
#include <optional>
#include <ranges>
#include <stack>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace facio::compiler::implementations {
namespace {
namespace h = domain::typed_ir;
namespace m = domain::mid_ir;
constexpr std::uint32_t absent = std::numeric_limits<std::uint32_t>::max();

template<class T>
jh::meta::expected<T, CompileError> invalid() {
    return jh::meta::unexpected{CompileError::invalid_semantic_ast};
}

struct Candidate {
    h::ProjectedRead read;
    h::TypeId result_type;
    std::optional<std::int32_t> constant;
};

class Planner {
public:
    explicit Planner(m::Program& program) : program_(program) {}

    MidProjectionSimplifier::Result run() {
        if (!MidVerifier::verify_export(program_)) return invalid<bool>();
        auto widths = type_widths();
        if (!widths) return jh::meta::unexpected{widths.error()};
        widths_ = std::move(*widths);
        std::vector<std::optional<Candidate>> candidates;
        candidates.reserve(program_.typed.values.size());
        for (h::ExprId id = 0; id < program_.typed.values.size(); ++id) {
            auto found = trace(id);
            if (!found) return jh::meta::unexpected{found.error()};
            candidates.push_back(std::move(*found));
        }
        for (h::ExprId id = 0; id < candidates.size(); ++id) {
            if (!candidates[id]) continue;
            auto& value = program_.typed.values[id];
            if (candidates[id]->constant) {
                value.node = h::MaterializedScalar{*candidates[id]->constant};
                value.constant_state = h::ConstState::known;
                value.known_value = *candidates[id]->constant;
                value.may_trap = false;
                program_.value_flows[id].clear();
            } else {
                value.node = std::move(candidates[id]->read);
            }
        }
        for (std::size_t round = 0; round <= program_.typed.values.size(); ++round) {
            bool changed = false;
            for (h::ExprId id = 0; id < program_.typed.values.size(); ++id) {
                auto& value = program_.typed.values[id];
                const auto* read = std::get_if<h::ProjectedRead>(&value.node);
                if (!read) continue;
                Candidate candidate{*read, value.type, std::nullopt};
                const auto constant = fold_scalar(candidate);
                if (!constant) continue;
                value.node = h::MaterializedScalar{*constant};
                value.constant_state = h::ConstState::known;
                value.known_value = *constant;
                value.may_trap = false;
                program_.value_flows[id].clear();
                changed = true;
            }
            if (!changed) break;
            if (round == program_.typed.values.size())
                return jh::meta::unexpected{CompileError::program_too_large};
        }
        auto pruned = compact_values();
        if (!pruned) return pruned;
        return MidVerifier::verify_export(program_);
    }

private:
    m::Program& program_;
    std::vector<std::uint64_t> widths_;

    [[nodiscard]] jh::meta::expected<std::vector<std::uint64_t>, CompileError>
    type_widths() const {
        std::vector<std::uint64_t> widths(program_.typed.types.size(), 1);
        for (std::size_t id = 0; id < widths.size(); ++id) {
            const auto& type = program_.typed.types[id];
            if (type.kind == h::TypeKind::array) {
                if (type.element >= id || type.length == 0 ||
                    widths[type.element] >
                        std::numeric_limits<std::uint64_t>::max() / type.length)
                    return invalid<std::vector<std::uint64_t>>();
                widths[id] = widths[type.element] * type.length;
            } else if (type.kind == h::TypeKind::record) {
                widths[id] = 0;
                for (const auto& field : type.fields) {
                    if (field.type >= id ||
                        widths[id] > std::numeric_limits<std::uint64_t>::max() -
                            widths[field.type])
                        return invalid<std::vector<std::uint64_t>>();
                    widths[id] += widths[field.type];
                }
            }
        }
        return widths;
    }

    [[nodiscard]] jh::meta::expected<std::optional<Candidate>, CompileError>
    trace(h::ExprId id) const {
        std::vector<h::PlaceStep> reversed;
        h::ExprId cursor = id;
        for (std::size_t depth = 0; depth <= program_.typed.values.size(); ++depth) {
            if (cursor >= program_.typed.values.size())
                return invalid<std::optional<Candidate>>();
            const auto& value = program_.typed.values[cursor];
            if (const auto* field = std::get_if<h::ExtractField>(&value.node)) {
                reversed.emplace_back(h::FieldStep{field->name, value.source});
                cursor = field->base;
            } else if (const auto* index =
                           std::get_if<h::CheckedIndex>(&value.node)) {
                if (index->index >= program_.typed.values.size())
                    return invalid<std::optional<Candidate>>();
                reversed.emplace_back(h::IndexStep{
                    index->index, value.source});
                cursor = index->base;
            } else if (const auto* group = std::get_if<h::Group>(&value.node)) {
                cursor = group->inner;
            } else if (const auto* read = std::get_if<h::Read>(&value.node)) {
                if (reversed.empty()) return std::optional<Candidate>{};
                if (read->symbol >= program_.typed.symbols.size())
                    return invalid<std::optional<Candidate>>();
                std::ranges::reverse(reversed);
                Candidate candidate{{read->symbol, std::move(reversed)},
                                    program_.typed.values[id].type, std::nullopt};
                if (!validate_path(candidate)) return invalid<std::optional<Candidate>>();
                candidate.constant = fold_scalar(candidate);
                return std::optional<Candidate>{std::move(candidate)};
            } else return std::optional<Candidate>{};
        }
        return invalid<std::optional<Candidate>>();
    }

    [[nodiscard]] bool validate_path(const Candidate& candidate) const {
        h::TypeId type = program_.typed.symbols[candidate.read.root].type;
        for (const auto& step : candidate.read.steps) {
            if (type >= program_.typed.types.size()) return false;
            const auto& parent = program_.typed.types[type];
            if (const auto* field = std::get_if<h::FieldStep>(&step)) {
                if (parent.kind != h::TypeKind::record) return false;
                const auto found = std::ranges::find_if(parent.fields,
                    [&](const h::Field& item) { return item.name == field->name; });
                if (found == parent.fields.end()) return false;
                type = found->type;
            } else {
                const auto& index = std::get<h::IndexStep>(step);
                if (parent.kind != h::TypeKind::array ||
                    index.index >= program_.typed.values.size() ||
                    program_.typed.values[index.index].type >= program_.typed.types.size() ||
                    program_.typed.types[program_.typed.values[index.index].type].kind !=
                        h::TypeKind::int32)
                    return false;
                type = parent.element;
            }
        }
        return type == candidate.result_type;
    }

    [[nodiscard]] std::optional<std::int32_t>
    fold_scalar(const Candidate& candidate) const {
        if (candidate.result_type >= program_.typed.types.size() ||
            (program_.typed.types[candidate.result_type].kind != h::TypeKind::int32 &&
             program_.typed.types[candidate.result_type].kind != h::TypeKind::boolean))
            return std::nullopt;
        const auto& symbol = program_.typed.symbols[candidate.read.root];
        if (symbol.kind != h::SymbolKind::constant) return std::nullopt;
        std::uint64_t flat_offset = 0;
        h::TypeId type = symbol.type;
        const m::ConstantValue* nested = nullptr;
        if (candidate.read.root < program_.constants.size() &&
            program_.constants[candidate.read.root])
            nested = &*program_.constants[candidate.read.root];
        for (const auto& step : candidate.read.steps) {
            const auto& parent = program_.typed.types[type];
            if (const auto* field = std::get_if<h::FieldStep>(&step)) {
                const auto found = std::ranges::find_if(parent.fields,
                    [&](const h::Field& item) { return item.name == field->name; });
                if (found == parent.fields.end()) return std::nullopt;
                for (auto item = parent.fields.begin(); item != found; ++item)
                    flat_offset += widths_[item->type];
                if (nested) {
                    const auto child = std::ranges::find_if(nested->fields,
                        [&](const auto& item) { return item.first == field->name; });
                    if (child == nested->fields.end()) return std::nullopt;
                    nested = &child->second;
                }
                type = found->type;
            } else {
                const auto& index = std::get<h::IndexStep>(step);
                const auto& value = program_.typed.values[index.index];
                if (!source_constant_index(index.index) ||
                    value.constant_state != h::ConstState::known ||
                    value.may_trap || value.known_value < 0 ||
                    static_cast<std::uint32_t>(value.known_value) >= parent.length)
                    return std::nullopt;
                const auto element = static_cast<std::uint32_t>(value.known_value);
                flat_offset += static_cast<std::uint64_t>(element) *
                    widths_[parent.element];
                if (nested) {
                    if (element >= nested->elements.size()) return std::nullopt;
                    nested = &nested->elements[element];
                }
                type = parent.element;
            }
        }
        if (nested) return nested->scalar;
        if (symbol.static_cells && flat_offset < symbol.static_cells->size())
            return (*symbol.static_cells)[flat_offset];
        if (symbol.local_constant_cells &&
            flat_offset < symbol.local_constant_cells->size())
            return (*symbol.local_constant_cells)[flat_offset];
        return std::nullopt;
    }

    [[nodiscard]] bool source_constant_index(h::ExprId root) const {
        std::stack<h::ExprId, std::vector<h::ExprId>> pending;
        std::vector<std::uint8_t> seen(program_.typed.values.size());
        pending.push(root);
        while (!pending.empty()) {
            const auto id = pending.top();
            pending.pop();
            if (id >= seen.size()) return false;
            if (seen[id]) continue;
            seen[id] = 1;
            const auto& node = program_.typed.values[id].node;
            if (std::holds_alternative<h::Integer>(node) ||
                std::holds_alternative<h::Boolean>(node) ||
                std::holds_alternative<h::MaterializedScalar>(node)) continue;
            if (const auto* read = std::get_if<h::Read>(&node)) {
                if (read->symbol >= program_.typed.symbols.size() ||
                    program_.typed.symbols[read->symbol].kind !=
                        h::SymbolKind::constant) return false;
            } else if (const auto* group = std::get_if<h::Group>(&node))
                pending.push(group->inner);
            else if (const auto* unary = std::get_if<h::Unary>(&node))
                pending.push(unary->operand);
            else if (const auto* binary = std::get_if<h::Binary>(&node)) {
                pending.push(binary->right);
                pending.push(binary->left);
            } else return false;
        }
        return true;
    }

    template<class T>
    [[nodiscard]] static bool map_id(T& id,
                                     const std::vector<std::uint32_t>& mapping) {
        if (id >= mapping.size() || mapping[id] == absent) return false;
        id = mapping[id];
        return true;
    }

    [[nodiscard]] MidProjectionSimplifier::Result compact_values() {
        const auto count = program_.typed.values.size();
        if (program_.value_flows.size() != count) return invalid<bool>();
        std::stack<h::ExprId, std::vector<h::ExprId>> pending;
        const auto push_place = [&](h::PlaceId id) -> bool {
            if (id >= program_.typed.places.size()) return false;
            for (const auto& step : program_.typed.places[id].steps)
                if (const auto* index = std::get_if<h::IndexStep>(&step))
                    pending.push(index->index);
            return true;
        };
        for (const auto& declaration : program_.typed.globals) {
            if (declaration.extent) pending.push(*declaration.extent);
            if (declaration.initializer) pending.push(*declaration.initializer);
        }
        for (const auto& block : program_.typed.blocks)
            for (const auto& declaration : block.declarations) {
                if (declaration.extent) pending.push(*declaration.extent);
                if (declaration.initializer) pending.push(*declaration.initializer);
            }
        for (const auto& scope : program_.typed.scopes)
            for (const auto& plan : scope.initializations) {
                if (plan.extent) pending.push(*plan.extent);
                if (plan.initializer) pending.push(*plan.initializer);
            }
        for (const auto& place : program_.typed.places)
            for (const auto& step : place.steps)
                if (const auto* index = std::get_if<h::IndexStep>(&step))
                    pending.push(index->index);
        for (const auto& statement : program_.typed.statements) {
            for (const auto id : statement.evaluation.evaluate_values_second)
                pending.push(id);
            for (const auto id : statement.evaluation.locate_targets_first)
                if (!push_place(id)) return invalid<bool>();
            const auto& node = statement.node;
            if (const auto* assign = std::get_if<h::Assign>(&node)) {
                if (!push_place(assign->target)) return invalid<bool>();
                pending.push(assign->value);
            } else if (const auto* parallel = std::get_if<h::ParallelAssign>(&node)) {
                for (const auto id : parallel->targets)
                    if (!push_place(id)) return invalid<bool>();
                for (const auto id : parallel->values) pending.push(id);
            } else if (const auto* unpack = std::get_if<h::Unpack>(&node)) {
                for (const auto& binding : unpack->bindings)
                    if (!push_place(binding.target)) return invalid<bool>();
                pending.push(unpack->value);
            } else if (const auto* call = std::get_if<h::Call>(&node)) {
                for (const auto id : call->arguments) pending.push(id);
                for (const auto& binding : call->bindings) {
                    if (const auto* snapshot = std::get_if<h::SnapshotArgument>(&binding))
                        pending.push(snapshot->value);
                    else if (!push_place(std::get<h::BorrowArgument>(binding).source))
                        return invalid<bool>();
                }
                for (const auto& actual : call->output_actuals)
                    if (actual && !push_place(*actual)) return invalid<bool>();
            } else if (const auto* branch = std::get_if<h::If>(&node))
                pending.push(branch->condition);
            else if (const auto* loop = std::get_if<h::While>(&node))
                pending.push(loop->condition);
            else if (const auto* loop = std::get_if<h::For>(&node))
                pending.push(loop->condition);
            else if (const auto* returned = std::get_if<h::Return>(&node)) {
                if (returned->value) pending.push(*returned->value);
            }
        }
        for (const auto& instruction : program_.code)
            if (instruction.op == m::Op::branch_false ||
                instruction.op == m::Op::return_value)
                pending.push(instruction.operand);
        std::vector<std::uint8_t> live(count);
        while (!pending.empty()) {
            const auto id = pending.top();
            pending.pop();
            if (id >= count) return invalid<bool>();
            if (live[id]) continue;
            live[id] = 1;
            const auto& node = program_.typed.values[id].node;
            if (const auto* projected = std::get_if<h::ProjectedRead>(&node)) {
                for (const auto& step : projected->steps)
                    if (const auto* index = std::get_if<h::IndexStep>(&step))
                        pending.push(index->index);
            } else if (const auto* group = std::get_if<h::Group>(&node))
                pending.push(group->inner);
            else if (const auto* unary = std::get_if<h::Unary>(&node))
                pending.push(unary->operand);
            else if (const auto* binary = std::get_if<h::Binary>(&node)) {
                pending.push(binary->right);
                pending.push(binary->left);
            } else if (const auto* field = std::get_if<h::ExtractField>(&node))
                pending.push(field->base);
            else if (const auto* index = std::get_if<h::CheckedIndex>(&node)) {
                pending.push(index->index);
                pending.push(index->base);
            } else if (const auto* record = std::get_if<h::ConstructRecord>(&node)) {
                for (const auto& member : record->fields) pending.push(member.value);
            } else if (const auto* list = std::get_if<h::ConstructArrayList>(&node)) {
                for (const auto id_element : list->elements) pending.push(id_element);
            } else if (const auto* repeat =
                           std::get_if<h::ConstructArrayRepeat>(&node)) {
                pending.push(repeat->count);
                pending.push(repeat->value);
            } else if (const auto* call = std::get_if<h::ConstevalCall>(&node)) {
                for (const auto id_argument : call->arguments) pending.push(id_argument);
            }
        }
        std::vector<std::uint32_t> mapping(count, absent);
        std::vector<h::Value> retained;
        std::vector<std::vector<m::ValueInstruction>> flows;
        retained.reserve(count);
        flows.reserve(count);
        for (std::uint32_t id = 0; id < count; ++id)
            if (live[id]) {
                mapping[id] = static_cast<std::uint32_t>(retained.size());
                retained.push_back(std::move(program_.typed.values[id]));
                flows.push_back(std::move(program_.value_flows[id]));
            }
        program_.typed.values = std::move(retained);
        program_.value_flows = std::move(flows);
        bool valid = true;
        for (auto& value : program_.typed.values) {
            auto& node = value.node;
            if (auto* group = std::get_if<h::Group>(&node))
                valid &= map_id(group->inner, mapping);
            else if (auto* unary = std::get_if<h::Unary>(&node))
                valid &= map_id(unary->operand, mapping);
            else if (auto* binary = std::get_if<h::Binary>(&node)) {
                valid &= map_id(binary->left, mapping);
                valid &= map_id(binary->right, mapping);
            } else if (auto* field = std::get_if<h::ExtractField>(&node))
                valid &= map_id(field->base, mapping);
            else if (auto* index = std::get_if<h::CheckedIndex>(&node)) {
                valid &= map_id(index->base, mapping);
                valid &= map_id(index->index, mapping);
            } else if (auto* projected = std::get_if<h::ProjectedRead>(&node)) {
                for (auto& step : projected->steps)
                    if (auto* index = std::get_if<h::IndexStep>(&step))
                        valid &= map_id(index->index, mapping);
            } else if (auto* record = std::get_if<h::ConstructRecord>(&node)) {
                for (auto& member : record->fields)
                    valid &= map_id(member.value, mapping);
            } else if (auto* list = std::get_if<h::ConstructArrayList>(&node)) {
                for (auto& element : list->elements)
                    valid &= map_id(element, mapping);
            } else if (auto* repeat =
                           std::get_if<h::ConstructArrayRepeat>(&node)) {
                valid &= map_id(repeat->count, mapping);
                valid &= map_id(repeat->value, mapping);
            }
        }
        for (auto& place : program_.typed.places)
            for (auto& step : place.steps)
                if (auto* index = std::get_if<h::IndexStep>(&step))
                    valid &= map_id(index->index, mapping);
        for (auto& statement : program_.typed.statements) {
            for (auto& id : statement.evaluation.evaluate_values_second)
                valid &= map_id(id, mapping);
            auto& node = statement.node;
            if (auto* assign = std::get_if<h::Assign>(&node))
                valid &= map_id(assign->value, mapping);
            else if (auto* parallel = std::get_if<h::ParallelAssign>(&node))
                for (auto& id : parallel->values) valid &= map_id(id, mapping);
            else if (auto* unpack = std::get_if<h::Unpack>(&node))
                valid &= map_id(unpack->value, mapping);
            else if (auto* call = std::get_if<h::Call>(&node)) {
                for (auto& id : call->arguments) valid &= map_id(id, mapping);
                for (auto& binding : call->bindings)
                    if (auto* snapshot = std::get_if<h::SnapshotArgument>(&binding))
                        valid &= map_id(snapshot->value, mapping);
            }
            else if (auto* branch = std::get_if<h::If>(&node))
                valid &= map_id(branch->condition, mapping);
            else if (auto* loop = std::get_if<h::While>(&node))
                valid &= map_id(loop->condition, mapping);
            else if (auto* loop = std::get_if<h::For>(&node))
                valid &= map_id(loop->condition, mapping);
            else if (auto* returned = std::get_if<h::Return>(&node)) {
                if (returned->value) valid &= map_id(*returned->value, mapping);
            }
        }
        for (auto& block : program_.typed.blocks)
            for (auto& declaration : block.declarations) {
                if (declaration.extent) valid &= map_id(*declaration.extent, mapping);
                if (declaration.initializer)
                    valid &= map_id(*declaration.initializer, mapping);
            }
        for (auto& declaration : program_.typed.globals) {
            if (declaration.extent) valid &= map_id(*declaration.extent, mapping);
            if (declaration.initializer)
                valid &= map_id(*declaration.initializer, mapping);
        }
        for (auto& scope : program_.typed.scopes)
            for (auto& plan : scope.initializations) {
                if (plan.extent) valid &= map_id(*plan.extent, mapping);
                if (plan.initializer) valid &= map_id(*plan.initializer, mapping);
            }
        for (auto& instruction : program_.code)
            if (instruction.op == m::Op::branch_false ||
                instruction.op == m::Op::return_value)
                valid &= map_id(instruction.operand, mapping);
        return valid ? MidProjectionSimplifier::Result{true} : invalid<bool>();
    }
};
} // namespace

MidProjectionSimplifier::Result MidProjectionSimplifier::simplify(
    m::Program& program) noexcept {
    try {
        return Planner{program}.run();
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

} // namespace facio::compiler::implementations
