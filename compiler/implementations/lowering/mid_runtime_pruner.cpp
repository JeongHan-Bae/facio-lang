#include "mid_runtime_pruner.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <new>
#include <utility>
#include <variant>
#include <vector>

namespace facio::compiler::implementations {
namespace {
namespace h = domain::typed_ir;
namespace m = domain::mid_ir;
constexpr std::uint32_t absent = std::numeric_limits<std::uint32_t>::max();

template<class T>
std::vector<std::uint32_t> compact(std::vector<T>& items,
                                   const std::vector<std::uint8_t>& live) {
    std::vector<std::uint32_t> mapping(items.size(), absent);
    std::vector<T> retained;
    retained.reserve(items.size());
    for (std::uint32_t old = 0; old < items.size(); ++old)
        if (live[old] == 2) {
            mapping[old] = static_cast<std::uint32_t>(retained.size());
            retained.push_back(std::move(items[old]));
        }
    items = std::move(retained);
    return mapping;
}

template<class T>
void compact_aligned(std::vector<T>& items,
                     const std::vector<std::uint8_t>& live) {
    std::vector<T> retained;
    retained.reserve(items.size());
    for (std::size_t old = 0; old < items.size(); ++old)
        if (live[old] == 2)
            retained.push_back(std::move(items[old]));
    items = std::move(retained);
}

template<class T>
bool map_id(T& id, const std::vector<std::uint32_t>& mapping) {
    if (id >= mapping.size() || mapping[id] == absent) return false;
    id = mapping[id];
    return true;
}

class Pruner {
public:
    explicit Pruner(m::Program& program)
        : program_(program),
          values_(program.typed.values.size()),
          places_(program.typed.places.size()),
          statements_(program.typed.statements.size()),
          blocks_(program.typed.blocks.size()),
          symbols_(program.typed.symbols.size()) {}

    [[nodiscard]] MidRuntimePruner::Result run() {
        if (program_.value_flows.size() != values_.size() ||
            program_.constants.size() != symbols_.size() ||
            !program_.consteval_code.empty() ||
            !program_.consteval_entry.empty() ||
            !program_.typed.consteval_functions.empty())
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        for (const auto& declaration : program_.typed.globals)
            if (!mark_declaration(declaration, 0))
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        for (const auto statement : program_.typed.entry)
            if (!mark_statement(statement, 0))
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        for (const auto& procedure : program_.typed.procedures) {
            for (const auto parameter : procedure.parameters)
                if (!mark_symbol(parameter))
                    return jh::meta::unexpected{CompileError::invalid_semantic_ast};
            if (!mark_block(procedure.body, 0))
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        }
        for (const auto& instruction : program_.code) {
            bool valid = true;
            switch (instruction.op) {
            case m::Op::enter_block:
                valid = mark_block(instruction.operand, 0);
                break;
            case m::Op::execute_assignment:
            case m::Op::call:
                valid = mark_statement(instruction.operand, 0);
                break;
            case m::Op::branch_false:
                valid = mark_value(instruction.operand, 0);
                break;
            case m::Op::check_places:
                valid = instruction.operand < program_.place_checks.size();
                if (valid)
                    for (const auto place : program_.place_checks[
                             instruction.operand].places)
                        valid &= mark_place(place, 0);
                break;
            default:
                break;
            }
            if (!valid)
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        }
        for (const auto& check : program_.place_checks)
            for (const auto place : check.places)
                if (!mark_place(place, 0))
                    return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        return compact_and_remap();
    }

private:
    m::Program& program_;
    std::vector<std::uint8_t> values_;
    std::vector<std::uint8_t> places_;
    std::vector<std::uint8_t> statements_;
    std::vector<std::uint8_t> blocks_;
    std::vector<std::uint8_t> symbols_;

    [[nodiscard]] bool mark_symbol(h::SymbolId id) {
        if (id >= symbols_.size()) return false;
        symbols_[id] = 2;
        return true;
    }

    [[nodiscard]] bool mark_value(h::ExprId id, std::uint32_t depth) {
        if (id >= values_.size() || depth > 512 || values_[id] == 1)
            return false;
        if (values_[id] == 2) return true;
        values_[id] = 1;
        const auto& node = program_.typed.values[id].node;
        const auto child = [&](h::ExprId next) {
            return mark_value(next, depth + 1);
        };
        bool valid = true;
        if (const auto* read = std::get_if<h::Read>(&node)) {
            valid = mark_symbol(read->symbol);
        } else if (const auto* group = std::get_if<h::Group>(&node)) {
            valid = child(group->inner);
        } else if (const auto* unary = std::get_if<h::Unary>(&node)) {
            valid = child(unary->operand);
        } else if (const auto* binary = std::get_if<h::Binary>(&node)) {
            valid = child(binary->left) && child(binary->right);
        } else if (const auto* field = std::get_if<h::ExtractField>(&node)) {
            valid = child(field->base);
        } else if (const auto* index = std::get_if<h::CheckedIndex>(&node)) {
            valid = child(index->base) && child(index->index);
        } else if (const auto* record = std::get_if<h::ConstructRecord>(&node)) {
            for (const auto& member : record->fields)
                valid &= child(member.value);
        } else if (const auto* list = std::get_if<h::ConstructArrayList>(&node)) {
            for (const auto element : list->elements)
                valid &= child(element);
        } else if (const auto* repeat = std::get_if<h::ConstructArrayRepeat>(&node)) {
            valid = child(repeat->value) && child(repeat->count);
        } else if (std::holds_alternative<h::ConstevalCall>(node) ||
                   std::holds_alternative<h::ZeroValue>(node)) {
            valid = false;
        }
        if (valid) values_[id] = 2;
        return valid;
    }

    [[nodiscard]] bool mark_place(h::PlaceId id, std::uint32_t depth) {
        if (id >= places_.size() || depth > 512 || places_[id] == 1)
            return false;
        if (places_[id] == 2) return true;
        places_[id] = 1;
        const auto& place = program_.typed.places[id];
        bool valid = mark_symbol(place.root);
        for (const auto& step : place.steps)
            if (const auto* index = std::get_if<h::IndexStep>(&step))
                valid &= mark_value(index->index, depth + 1);
        if (valid) places_[id] = 2;
        return valid;
    }

    [[nodiscard]] bool mark_declaration(const h::Declaration& declaration,
                                        std::uint32_t depth) {
        bool valid = mark_symbol(declaration.symbol);
        if (declaration.extent)
            valid &= mark_value(*declaration.extent, depth + 1);
        if (declaration.initializer)
            valid &= mark_value(*declaration.initializer, depth + 1);
        return valid;
    }

    [[nodiscard]] bool mark_statement(h::StmtId id,
                                      std::uint32_t depth) {
        if (id >= statements_.size() || depth > 512 ||
            statements_[id] == 1) return false;
        if (statements_[id] == 2) return true;
        statements_[id] = 1;
        const auto& statement = program_.typed.statements[id];
        bool valid = true;
        for (const auto target : statement.evaluation.locate_targets_first)
            valid &= mark_place(target, depth + 1);
        for (const auto value : statement.evaluation.evaluate_values_second)
            valid &= mark_value(value, depth + 1);
        const auto& node = statement.node;
        if (const auto* assign = std::get_if<h::Assign>(&node)) {
            valid &= mark_place(assign->target, depth + 1);
            valid &= mark_value(assign->value, depth + 1);
        } else if (const auto* parallel = std::get_if<h::ParallelAssign>(&node)) {
            for (const auto target : parallel->targets)
                valid &= mark_place(target, depth + 1);
            for (const auto value : parallel->values)
                valid &= mark_value(value, depth + 1);
        } else if (const auto* unpack = std::get_if<h::Unpack>(&node)) {
            for (const auto& binding : unpack->bindings)
                valid &= mark_place(binding.target, depth + 1);
            valid &= mark_value(unpack->value, depth + 1);
        } else if (const auto* call = std::get_if<h::Call>(&node)) {
            valid &= call->procedure < program_.typed.procedures.size();
            for (const auto argument : call->arguments)
                valid &= mark_value(argument, depth + 1);
            for (const auto& actual : call->output_actuals)
                if (actual) valid &= mark_place(*actual, depth + 1);
        } else if (const auto* branch = std::get_if<h::If>(&node)) {
            valid &= mark_value(branch->condition, depth + 1);
            valid &= mark_block(branch->then_block, depth + 1);
            if (branch->else_branch)
                valid &= mark_statement(*branch->else_branch, depth + 1);
        } else if (const auto* loop = std::get_if<h::While>(&node)) {
            valid &= mark_value(loop->condition, depth + 1);
            valid &= mark_block(loop->body, depth + 1);
        } else if (const auto* returned = std::get_if<h::Return>(&node)) {
            if (returned->value)
                valid &= mark_value(*returned->value, depth + 1);
        } else if (const auto* block = std::get_if<h::BlockStatement>(&node)) {
            valid &= mark_block(block->block, depth + 1);
        }
        if (valid) statements_[id] = 2;
        return valid;
    }

    [[nodiscard]] bool mark_block(h::BlockId id, std::uint32_t depth) {
        if (id >= blocks_.size() || depth > 512 || blocks_[id] == 1)
            return false;
        if (blocks_[id] == 2) return true;
        blocks_[id] = 1;
        bool valid = true;
        for (const auto& declaration :
             program_.typed.blocks[id].declarations)
            valid &= mark_declaration(declaration, depth + 1);
        for (const auto statement :
             program_.typed.blocks[id].statements)
            valid &= mark_statement(statement, depth + 1);
        if (valid) blocks_[id] = 2;
        return valid;
    }

    [[nodiscard]] MidRuntimePruner::Result compact_and_remap();
};

MidRuntimePruner::Result Pruner::compact_and_remap() {
    compact_aligned(program_.value_flows, values_);
    compact_aligned(program_.constants, symbols_);
    const auto value_map = compact(program_.typed.values, values_);
    const auto place_map = compact(program_.typed.places, places_);
    const auto statement_map = compact(program_.typed.statements, statements_);
    const auto block_map = compact(program_.typed.blocks, blocks_);
    const auto symbol_map = compact(program_.typed.symbols, symbols_);
    bool valid = true;
    for (auto& value : program_.typed.values) {
        auto& node = value.node;
        if (auto* read = std::get_if<h::Read>(&node)) {
            valid &= map_id(read->symbol, symbol_map);
        } else if (auto* group = std::get_if<h::Group>(&node)) {
            valid &= map_id(group->inner, value_map);
        } else if (auto* unary = std::get_if<h::Unary>(&node)) {
            valid &= map_id(unary->operand, value_map);
        } else if (auto* binary = std::get_if<h::Binary>(&node)) {
            valid &= map_id(binary->left, value_map);
            valid &= map_id(binary->right, value_map);
        } else if (auto* field = std::get_if<h::ExtractField>(&node)) {
            valid &= map_id(field->base, value_map);
        } else if (auto* index = std::get_if<h::CheckedIndex>(&node)) {
            valid &= map_id(index->base, value_map);
            valid &= map_id(index->index, value_map);
        } else if (auto* record = std::get_if<h::ConstructRecord>(&node)) {
            for (auto& member : record->fields)
                valid &= map_id(member.value, value_map);
        } else if (auto* list = std::get_if<h::ConstructArrayList>(&node)) {
            for (auto& element : list->elements)
                valid &= map_id(element, value_map);
        } else if (auto* repeat = std::get_if<h::ConstructArrayRepeat>(&node)) {
            valid &= map_id(repeat->value, value_map);
            valid &= map_id(repeat->count, value_map);
        } else if (std::holds_alternative<h::ConstevalCall>(node) ||
                   std::holds_alternative<h::ZeroValue>(node)) {
            valid = false;
        }
    }
    for (auto& place : program_.typed.places) {
        valid &= map_id(place.root, symbol_map);
        for (auto& step : place.steps)
            if (auto* index = std::get_if<h::IndexStep>(&step))
                valid &= map_id(index->index, value_map);
    }
    for (auto& statement : program_.typed.statements) {
        for (auto& target :
             statement.evaluation.locate_targets_first)
            valid &= map_id(target, place_map);
        for (auto& expression :
             statement.evaluation.evaluate_values_second)
            valid &= map_id(expression, value_map);
        auto& node = statement.node;
        if (auto* assign = std::get_if<h::Assign>(&node)) {
            valid &= map_id(assign->target, place_map);
            valid &= map_id(assign->value, value_map);
        } else if (auto* parallel = std::get_if<h::ParallelAssign>(&node)) {
            for (auto& target : parallel->targets)
                valid &= map_id(target, place_map);
            for (auto& expression : parallel->values)
                valid &= map_id(expression, value_map);
        } else if (auto* unpack = std::get_if<h::Unpack>(&node)) {
            for (auto& binding : unpack->bindings)
                valid &= map_id(binding.target, place_map);
            valid &= map_id(unpack->value, value_map);
        } else if (auto* call = std::get_if<h::Call>(&node)) {
            for (auto& argument : call->arguments)
                valid &= map_id(argument, value_map);
            for (auto& actual : call->output_actuals)
                if (actual) valid &= map_id(*actual, place_map);
        } else if (auto* branch = std::get_if<h::If>(&node)) {
            valid &= map_id(branch->condition, value_map);
            valid &= map_id(branch->then_block, block_map);
            if (branch->else_branch)
                valid &= map_id(*branch->else_branch, statement_map);
        } else if (auto* loop = std::get_if<h::While>(&node)) {
            valid &= map_id(loop->condition, value_map);
            valid &= map_id(loop->body, block_map);
        } else if (auto* returned = std::get_if<h::Return>(&node)) {
            if (returned->value)
                valid &= map_id(*returned->value, value_map);
        } else if (auto* block = std::get_if<h::BlockStatement>(&node)) {
            valid &= map_id(block->block, block_map);
        }
    }
    for (auto& block : program_.typed.blocks) {
        for (auto& declaration : block.declarations) {
            valid &= map_id(declaration.symbol, symbol_map);
            if (declaration.extent)
                valid &= map_id(*declaration.extent, value_map);
            if (declaration.initializer)
                valid &= map_id(*declaration.initializer, value_map);
        }
        for (auto& statement : block.statements)
            valid &= map_id(statement, statement_map);
    }
    for (auto& declaration : program_.typed.globals) {
        valid &= map_id(declaration.symbol, symbol_map);
        if (declaration.extent)
            valid &= map_id(*declaration.extent, value_map);
        if (declaration.initializer)
            valid &= map_id(*declaration.initializer, value_map);
    }
    for (auto& statement : program_.typed.entry)
        valid &= map_id(statement, statement_map);
    for (auto& procedure : program_.typed.procedures) {
        valid &= map_id(procedure.body, block_map);
        for (auto& parameter : procedure.parameters)
            valid &= map_id(parameter, symbol_map);
    }
    for (auto& instruction : program_.code) {
        switch (instruction.op) {
        case m::Op::enter_block:
            valid &= map_id(instruction.operand, block_map);
            break;
        case m::Op::execute_assignment:
        case m::Op::call:
            valid &= map_id(instruction.operand, statement_map);
            break;
        case m::Op::branch_false:
            valid &= map_id(instruction.operand, value_map);
            break;
        default:
            break;
        }
    }
    for (auto& check : program_.place_checks)
        for (auto& place : check.places)
            valid &= map_id(place, place_map);
    if (!valid)
        return jh::meta::unexpected{CompileError::invalid_semantic_ast};

    auto& types = program_.typed.types;
    if (types.size() < 2 || types.size() >= absent)
        return jh::meta::unexpected{CompileError::invalid_semantic_ast};
    std::vector<std::uint8_t> type_live(types.size());
    const auto mark_type = [&](auto&& self, h::TypeId id,
                               std::uint32_t depth) -> bool {
        if (id >= types.size() || depth > 512 || type_live[id] == 1)
            return false;
        if (type_live[id] == 2) return true;
        type_live[id] = 1;
        const auto& type = types[id];
        bool valid_type = true;
        if (type.kind == h::TypeKind::array)
            valid_type &= self(self, type.element, depth + 1);
        for (const auto& field : type.fields)
            valid_type &= self(self, field.type, depth + 1);
        if (valid_type) type_live[id] = 2;
        return valid_type;
    };
    if (!mark_type(mark_type, 0, 0) ||
        !mark_type(mark_type, 1, 0))
        return jh::meta::unexpected{CompileError::invalid_semantic_ast};
    for (const auto& symbol : program_.typed.symbols)
        valid &= mark_type(mark_type, symbol.type, 0);
    for (const auto& value : program_.typed.values)
        valid &= mark_type(mark_type, value.type, 0);
    for (const auto& place : program_.typed.places)
        valid &= mark_type(mark_type, place.type, 0);
    if (!valid)
        return jh::meta::unexpected{CompileError::invalid_semantic_ast};
    const auto type_map = compact(types, type_live);
    for (auto& type : types) {
        if (type.kind == h::TypeKind::array)
            valid &= map_id(type.element, type_map);
        for (auto& field : type.fields)
            valid &= map_id(field.type, type_map);
    }
    for (auto& symbol : program_.typed.symbols)
        valid &= map_id(symbol.type, type_map);
    for (auto& value : program_.typed.values)
        valid &= map_id(value.type, type_map);
    for (auto& place : program_.typed.places)
        valid &= map_id(place.type, type_map);
    program_.typed.global_order.clear();
    const auto map_constant = [&](auto&& self, m::ConstantValue& value,
                                  std::uint32_t depth) -> bool {
        if (depth > 512 || !map_id(value.type, type_map))
            return false;
        bool mapped = true;
        for (auto& field : value.fields)
            mapped &= self(self, field.second, depth + 1);
        for (auto& element : value.elements)
            mapped &= self(self, element, depth + 1);
        return mapped;
    };
    for (auto& constant : program_.constants)
        if (constant)
            valid &= map_constant(map_constant, *constant, 0);
    if (!valid)
        return jh::meta::unexpected{CompileError::invalid_semantic_ast};
    return true;
}
} // namespace

MidRuntimePruner::Result MidRuntimePruner::prune(m::Program& program) noexcept {
    try {
        return Pruner{program}.run();
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

} // namespace facio::compiler::implementations
