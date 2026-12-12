#include "mid_scalar_facts.hpp"

#include "mid_scalar_arithmetic.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <limits>
#include <new>
#include <optional>
#include <ranges>
#include <stack>
#include <variant>

namespace facio::compiler::implementations {
namespace {
namespace h = domain::typed_ir;
namespace m = domain::mid_ir;

struct ScalarFact {
    h::ConstState state = h::ConstState::unknown;
    std::int32_t value = 0;
    bool may_trap = false;
};

[[nodiscard]] ScalarFact from(const h::Value& value) noexcept {
    return {value.constant_state, value.known_value, value.may_trap};
}

[[nodiscard]] bool scalar_type(const m::Program& program, h::TypeId id) {
    return id < program.typed.types.size() &&
        (program.typed.types[id].kind == h::TypeKind::int32 ||
         program.typed.types[id].kind == h::TypeKind::boolean);
}

[[nodiscard]] ScalarFact known(std::int32_t value) noexcept {
    return {h::ConstState::known, value, false};
}

[[nodiscard]] ScalarFact read_constant(const m::Program& program,
                                       const h::Value& value, h::SymbolId symbol,
                                       const std::vector<std::optional<std::int32_t>>& stable_locals) {
    if (symbol >= program.typed.symbols.size() ||
        !scalar_type(program, value.type)) return {};
    if (program.typed.symbols[symbol].kind == h::SymbolKind::local)
        return symbol < stable_locals.size() && stable_locals[symbol]
            ? known(*stable_locals[symbol]) : ScalarFact{};
    if (program.typed.symbols[symbol].kind != h::SymbolKind::constant)
        return {};
    if (symbol < program.constants.size() && program.constants[symbol] &&
        program.constants[symbol]->fields.empty() &&
        program.constants[symbol]->elements.empty())
        return known(program.constants[symbol]->scalar);
    if (const auto& cells = program.typed.symbols[symbol].static_cells;
        cells && cells->size() == 1)
        return known((*cells)[0]);
    if (const auto& cells = program.typed.symbols[symbol].local_constant_cells;
        cells && cells->size() == 1)
        return known((*cells)[0]);
    return {};
}

[[nodiscard]] ScalarFact fact(
    const m::Program& program, h::ExprId id,
    const std::vector<std::optional<std::int32_t>>& stable_locals) {
    const auto& value = program.typed.values[id];
    const auto child = [&](h::ExprId next) {
        return next < program.typed.values.size()
            ? from(program.typed.values[next])
            : ScalarFact{h::ConstState::unknown, 0, true};
    };
    const auto ungrouped = [&](h::ExprId expression) -> const h::Value* {
        for (std::size_t depth = 0; depth <= program.typed.values.size(); ++depth) {
            if (expression >= program.typed.values.size()) return nullptr;
            const auto& candidate = program.typed.values[expression];
            const auto* group = std::get_if<h::Group>(&candidate.node);
            if (!group) return &candidate;
            expression = group->inner;
        }
        return nullptr;
    };
    if (std::holds_alternative<h::Integer>(value.node) ||
        std::holds_alternative<h::Boolean>(value.node))
        return from(value);
    if (const auto* scalar = std::get_if<h::MaterializedScalar>(&value.node))
        return known(scalar->value);
    if (const auto* read = std::get_if<h::Read>(&value.node))
        return read_constant(program, value, read->symbol, stable_locals);
    if (const auto* group = std::get_if<h::Group>(&value.node))
        return child(group->inner);
    if (const auto* unary = std::get_if<h::Unary>(&value.node)) {
        auto operand = child(unary->operand);
        if (unary->op == h::UnaryOp::negate &&
            value.constant_state == h::ConstState::known &&
            value.known_value == std::numeric_limits<std::int32_t>::min() &&
            unary->operand < program.typed.values.size()) {
            const auto* magnitude = std::get_if<h::Integer>(
                &program.typed.values[unary->operand].node);
            if (magnitude && magnitude->digits == "2147483648")
                return known(std::numeric_limits<std::int32_t>::min());
        }
        if (operand.state == h::ConstState::known) {
            if (unary->op == h::UnaryOp::logical_not)
                operand.value = operand.value == 0;
            else {
                const auto negated = evaluate_scalar_binary(
                    h::BinaryOp::subtract, 0, operand.value);
                if (negated) operand.value = *negated;
            }
        }
        return operand;
    }
    if (const auto* binary = std::get_if<h::Binary>(&value.node)) {
        const auto left = child(binary->left);
        const auto right = child(binary->right);
        const bool short_circuit = left.state == h::ConstState::known &&
            ((binary->op == h::BinaryOp::logical_and && left.value == 0) ||
             (binary->op == h::BinaryOp::logical_or && left.value != 0));
        if (short_circuit)
            return {h::ConstState::known,
                    static_cast<std::int32_t>(binary->op == h::BinaryOp::logical_or),
                    left.may_trap};
        const bool zero_risk =
            (binary->op == h::BinaryOp::divide ||
             binary->op == h::BinaryOp::modulo) &&
            (right.state != h::ConstState::known || right.value == 0);
        ScalarFact result{h::ConstState::unknown, 0,
                          left.may_trap || right.may_trap || zero_risk};
        if (left.state == h::ConstState::known &&
            right.state == h::ConstState::known) {
            const auto calculated = evaluate_scalar_binary(
                binary->op, left.value, right.value);
            if (calculated) {
                result.state = h::ConstState::known;
                result.value = *calculated;
            }
        }
        return result;
    }
    if (const auto* field = std::get_if<h::ExtractField>(&value.node)) {
        const auto base = child(field->base);
        if (const auto* aggregate = ungrouped(field->base))
            if (const auto* record = std::get_if<h::ConstructRecord>(
                    &aggregate->node)) {
                const auto member = std::ranges::find_if(record->fields,
                    [&](const h::FieldValue& entry) {
                        return entry.name == field->name;
                    });
                if (member != record->fields.end()) {
                    const auto selected = child(member->value);
                    return {selected.state, selected.value,
                            base.may_trap || selected.may_trap};
                }
            }
        return {h::ConstState::unknown, 0, base.may_trap};
    }
    if (const auto* index = std::get_if<h::CheckedIndex>(&value.node)) {
        const auto base = child(index->base);
        const auto selected = child(index->index);
        bool valid = false;
        if (index->base < program.typed.values.size()) {
            const auto type = program.typed.values[index->base].type;
            valid = type < program.typed.types.size() &&
                program.typed.types[type].kind == h::TypeKind::array &&
                selected.state == h::ConstState::known && selected.value >= 0 &&
                static_cast<std::uint32_t>(selected.value) <
                    program.typed.types[type].length;
        }
        const bool may_trap = base.may_trap || selected.may_trap || !valid;
        if (valid) {
            if (const auto* aggregate = ungrouped(index->base)) {
                if (const auto* list = std::get_if<h::ConstructArrayList>(
                        &aggregate->node)) {
                    const auto position = static_cast<std::size_t>(selected.value);
                    if (position < list->elements.size()) {
                        const auto element = child(list->elements[position]);
                        return {element.state, element.value,
                                may_trap || element.may_trap};
                    }
                } else if (const auto* repeat =
                               std::get_if<h::ConstructArrayRepeat>(&aggregate->node)) {
                    const auto element = child(repeat->value);
                    return {element.state, element.value,
                            may_trap || element.may_trap};
                }
            }
        }
        return {h::ConstState::unknown, 0, may_trap};
    }
    if (const auto* projected = std::get_if<h::ProjectedRead>(&value.node)) {
        if (projected->root >= program.typed.symbols.size())
            return {h::ConstState::unknown, 0, true};
        auto type = program.typed.symbols[projected->root].type;
        bool may_trap = false;
        for (const auto& step : projected->steps) {
            if (type >= program.typed.types.size()) return {h::ConstState::unknown, 0, true};
            const auto& parent = program.typed.types[type];
            if (const auto* field = std::get_if<h::FieldStep>(&step)) {
                const auto found = std::ranges::find_if(parent.fields,
                    [&](const h::Field& member) { return member.name == field->name; });
                if (parent.kind != h::TypeKind::record || found == parent.fields.end())
                    return {h::ConstState::unknown, 0, true};
                type = found->type;
            } else {
                const auto selected = child(std::get<h::IndexStep>(step).index);
                if (parent.kind != h::TypeKind::array)
                    return {h::ConstState::unknown, 0, true};
                may_trap |= selected.may_trap ||
                    selected.state != h::ConstState::known || selected.value < 0 ||
                    static_cast<std::uint32_t>(selected.value) >= parent.length;
                type = parent.element;
            }
        }
        return {h::ConstState::unknown, 0, may_trap};
    }
    if (const auto* record = std::get_if<h::ConstructRecord>(&value.node)) {
        const bool may_trap = std::ranges::any_of(record->fields,
            [&](const h::FieldValue& field) { return child(field.value).may_trap; });
        return {h::ConstState::unknown, 0, may_trap};
    }
    if (const auto* list = std::get_if<h::ConstructArrayList>(&value.node)) {
        const bool may_trap = std::ranges::any_of(list->elements,
            [&](h::ExprId element) { return child(element).may_trap; });
        return {h::ConstState::unknown, 0, may_trap};
    }
    if (const auto* repeat = std::get_if<h::ConstructArrayRepeat>(&value.node)) {
        return {h::ConstState::unknown, 0,
                child(repeat->value).may_trap || child(repeat->count).may_trap};
    }
    return from(value);
}

[[nodiscard]] bool update_value(
    m::Program& program, h::ExprId id,
    const std::vector<std::optional<std::int32_t>>& stable_locals) {
    auto& value = program.typed.values[id];
    const auto next = fact(program, id, stable_locals);
    const bool changed = value.constant_state != next.state ||
        value.known_value != next.value || value.may_trap != next.may_trap;
    value.constant_state = next.state;
    value.known_value = next.value;
    value.may_trap = next.may_trap;
    if (next.state == h::ConstState::known && !next.may_trap &&
        scalar_type(program, value.type) &&
        (std::holds_alternative<h::Read>(value.node) ||
         std::holds_alternative<h::Group>(value.node) ||
         std::holds_alternative<h::Unary>(value.node) ||
         std::holds_alternative<h::Binary>(value.node) ||
         std::holds_alternative<h::ExtractField>(value.node) ||
         std::holds_alternative<h::CheckedIndex>(value.node))) {
        value.node = h::MaterializedScalar{next.value};
        program.value_flows[id].clear();
        return true;
    }
    return changed;
}

[[nodiscard]] bool update_place(m::Program& program, h::Place& place) {
    if (place.root >= program.typed.symbols.size()) return false;
    auto type = program.typed.symbols[place.root].type;
    bool may_trap = false;
    for (const auto& step : place.steps) {
        if (type >= program.typed.types.size()) return false;
        const auto& parent = program.typed.types[type];
        if (const auto* field = std::get_if<h::FieldStep>(&step)) {
            const auto found = std::ranges::find_if(parent.fields,
                [&](const h::Field& member) { return member.name == field->name; });
            if (parent.kind != h::TypeKind::record || found == parent.fields.end())
                return false;
            type = found->type;
        } else {
            const auto index = std::get<h::IndexStep>(step).index;
            if (parent.kind != h::TypeKind::array ||
                index >= program.typed.values.size()) return false;
            const auto& selected = program.typed.values[index];
            may_trap |= selected.may_trap ||
                selected.constant_state != h::ConstState::known ||
                selected.known_value < 0 ||
                static_cast<std::uint32_t>(selected.known_value) >= parent.length;
            type = parent.element;
        }
    }
    const bool changed = place.may_trap != may_trap;
    place.may_trap = may_trap;
    return changed;
}

[[nodiscard]] bool update_statement(m::Program& program, h::Statement& statement) {
    const auto* assign = std::get_if<h::Assign>(&statement.node);
    if (!assign || assign->target >= program.typed.places.size() ||
        assign->value >= program.typed.values.size()) return false;
    const bool may_trap = program.typed.places[assign->target].may_trap ||
        program.typed.values[assign->value].may_trap ||
        statement.needs_dynamic_overlap_check;
    const bool changed = statement.may_trap != may_trap;
    statement.may_trap = may_trap;
    return changed;
}

[[nodiscard]] std::vector<std::optional<std::int32_t>> stable_local_values(
    const m::Program& program) {
    const auto count = program.typed.symbols.size();
    std::vector<std::optional<std::int32_t>> stable(count);
    std::vector<bool> initialized(count);
    std::vector<bool> written(count);
    for (const auto& scope : program.typed.scopes) {
        for (const auto& plan : scope.initializations) {
            if (plan.symbol >= count ||
                program.typed.symbols[plan.symbol].kind != h::SymbolKind::local)
                continue;
            if (initialized[plan.symbol]) {
                written[plan.symbol] = true;
                continue;
            }
            initialized[plan.symbol] = true;
            if (!plan.initializer || *plan.initializer >= program.typed.values.size())
                continue;
            const auto& value = program.typed.values[*plan.initializer];
            if (scalar_type(program, value.type) &&
                value.constant_state == h::ConstState::known && !value.may_trap)
                stable[plan.symbol] = value.known_value;
        }
    }
    const auto mark_place = [&](h::PlaceId place) {
        if (place < program.typed.places.size()) {
            const auto root = program.typed.places[place].root;
            if (root < count) written[root] = true;
        }
    };
    for (const auto& instruction : program.code) {
        if (instruction.op == m::Op::execute_assignment &&
            instruction.operand < program.typed.statements.size()) {
            const auto& statement = program.typed.statements[instruction.operand];
            if (const auto* assignment = std::get_if<h::Assign>(&statement.node))
                mark_place(assignment->target);
            else if (const auto* parallel = std::get_if<h::ParallelAssign>(&statement.node))
                for (const auto target : parallel->targets) mark_place(target);
            else if (const auto* unpack = std::get_if<h::Unpack>(&statement.node))
                for (const auto& binding : unpack->bindings) mark_place(binding.target);
        } else if (instruction.op == m::Op::call &&
                   instruction.operand < program.typed.statements.size()) {
            const auto* call = std::get_if<h::Call>(
                &program.typed.statements[instruction.operand].node);
            if (call)
                for (const auto& actual : call->output_actuals)
                    if (actual) mark_place(*actual);
        }
    }
    for (std::size_t symbol = 0; symbol < count; ++symbol)
        if (written[symbol]) stable[symbol].reset();
    return stable;
}

[[nodiscard]] MidScalarFacts::Result refresh(m::Program& program) {
    if (program.value_flows.size() != program.typed.values.size())
        return jh::meta::unexpected{CompileError::invalid_semantic_ast};
    bool any_changed = false;
    for (std::size_t round = 0; round <= program.typed.values.size(); ++round) {
        const auto stable_locals = stable_local_values(program);
        bool changed = false;
        for (h::ExprId id = 0; id < program.typed.values.size(); ++id)
            changed |= update_value(program, id, stable_locals);
        any_changed |= changed;
        if (!changed) break;
        if (round == program.typed.values.size())
            return jh::meta::unexpected{CompileError::program_too_large};
    }
    for (auto& place : program.typed.places)
        any_changed |= update_place(program, place);
    for (auto& statement : program.typed.statements)
        any_changed |= update_statement(program, statement);
    return any_changed;
}
} // namespace

MidScalarFacts::Result MidScalarFacts::refresh(m::Program& program) noexcept {
    try {
        return facio::compiler::implementations::refresh(program);
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

MidScalarFacts::Result MidScalarFacts::matches_effectful_known(
    const m::Program& program, h::ExprId expression) noexcept {
    try {
        if (expression >= program.typed.values.size()) return false;
        const auto& value = program.typed.values[expression];
        if (value.constant_state != h::ConstState::known || !value.may_trap)
            return false;
        const auto stable_locals = stable_local_values(program);
        std::vector<bool> visited(program.typed.values.size());
        std::stack<h::ExprId, std::vector<h::ExprId>> pending;
        pending.push(expression);
        while (!pending.empty()) {
            const auto id = pending.top();
            pending.pop();
            if (id >= visited.size()) return false;
            if (visited[id]) continue;
            visited[id] = true;
            const auto& node = program.typed.values[id];
            const auto recalculated_node = fact(program, id, stable_locals);
            if (node.constant_state != recalculated_node.state ||
                node.may_trap != recalculated_node.may_trap ||
                (node.constant_state == h::ConstState::known &&
                 node.known_value != recalculated_node.value)) return false;
            if (const auto* integer = std::get_if<h::Integer>(&node.node)) {
                std::int32_t literal = 0;
                const auto [end, error] = std::from_chars(integer->digits.data(),
                    integer->digits.data() + integer->digits.size(), literal);
                if (node.constant_state == h::ConstState::known &&
                    (error != std::errc{} ||
                     end != integer->digits.data() + integer->digits.size() ||
                     node.known_value != literal)) return false;
            } else if (const auto* boolean = std::get_if<h::Boolean>(&node.node)) {
                if (node.constant_state == h::ConstState::known &&
                    node.known_value != static_cast<std::int32_t>(boolean->value))
                    return false;
            } else if (const auto* scalar =
                           std::get_if<h::MaterializedScalar>(&node.node)) {
                if (node.constant_state != h::ConstState::known || node.may_trap ||
                    node.known_value != scalar->value) return false;
            } else if (const auto* group = std::get_if<h::Group>(&node.node)) {
                pending.push(group->inner);
            } else if (const auto* unary = std::get_if<h::Unary>(&node.node)) {
                pending.push(unary->operand);
            } else if (const auto* binary = std::get_if<h::Binary>(&node.node)) {
                pending.push(binary->left);
                pending.push(binary->right);
            } else if (const auto* field = std::get_if<h::ExtractField>(&node.node)) {
                pending.push(field->base);
            } else if (const auto* index = std::get_if<h::CheckedIndex>(&node.node)) {
                pending.push(index->base);
                pending.push(index->index);
            } else if (const auto* record = std::get_if<h::ConstructRecord>(&node.node)) {
                for (const auto& member : record->fields) pending.push(member.value);
            } else if (const auto* list = std::get_if<h::ConstructArrayList>(&node.node)) {
                for (const auto element : list->elements) pending.push(element);
            } else if (const auto* repeat =
                           std::get_if<h::ConstructArrayRepeat>(&node.node)) {
                pending.push(repeat->value);
                pending.push(repeat->count);
            }
        }
        return true;
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

} // namespace facio::compiler::implementations
