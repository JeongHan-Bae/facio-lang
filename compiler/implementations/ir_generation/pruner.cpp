#include "pruner.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <new>
#include <utility>

namespace facio::compiler::implementations {
namespace {
namespace h = domain::typed_ir;

void value_children(const h::ValueNode& node, std::vector<h::ExprId>& pending) {
    if (const auto* group = std::get_if<h::Group>(&node)) {
        pending.push_back(group->inner);
    } else if (const auto* unary = std::get_if<h::Unary>(&node)) {
        pending.push_back(unary->operand);
    } else if (const auto* binary = std::get_if<h::Binary>(&node)) {
        pending.push_back(binary->left);
        pending.push_back(binary->right);
    } else if (const auto* field = std::get_if<h::ExtractField>(&node)) {
        pending.push_back(field->base);
    } else if (const auto* index = std::get_if<h::CheckedIndex>(&node)) {
        pending.push_back(index->base);
        pending.push_back(index->index);
    } else if (const auto* record = std::get_if<h::ConstructRecord>(&node)) {
        for (const auto& member : record->fields) pending.push_back(member.value);
    } else if (const auto* array = std::get_if<h::ConstructArrayList>(&node)) {
        for (const auto element : array->elements) pending.push_back(element);
    } else if (const auto* repeat = std::get_if<h::ConstructArrayRepeat>(&node)) {
        pending.push_back(repeat->value);
        pending.push_back(repeat->count);
    } else if (const auto* call = std::get_if<h::ConstevalCall>(&node)) {
        for (const auto argument : call->arguments) pending.push_back(argument);
    }
}

void statement_values(const h::Statement& statement, std::vector<h::ExprId>& pending) {
    for (const auto value : statement.evaluation.evaluate_values_second)
        pending.push_back(value);
    if (const auto* assign = std::get_if<h::Assign>(&statement.node)) {
        pending.push_back(assign->value);
    } else if (const auto* parallel = std::get_if<h::ParallelAssign>(&statement.node)) {
        for (const auto value : parallel->values) pending.push_back(value);
    } else if (const auto* unpack = std::get_if<h::Unpack>(&statement.node)) {
        pending.push_back(unpack->value);
    } else if (const auto* call = std::get_if<h::Call>(&statement.node)) {
        for (const auto argument : call->arguments) pending.push_back(argument);
    } else if (const auto* branch = std::get_if<h::If>(&statement.node)) {
        pending.push_back(branch->condition);
    } else if (const auto* loop = std::get_if<h::While>(&statement.node)) {
        pending.push_back(loop->condition);
    } else if (const auto* loop = std::get_if<h::For>(&statement.node)) {
        pending.push_back(loop->condition);
    } else if (const auto* returned = std::get_if<h::Return>(&statement.node)) {
        if (returned->value) pending.push_back(*returned->value);
    }
}

template<class T>
void map_value(T& id, const std::vector<h::ExprId>& remap, bool& valid) {
    if (id >= remap.size() || remap[id] == std::numeric_limits<h::ExprId>::max()) {
        valid = false;
        return;
    }
    id = remap[id];
}
} // namespace

HighIrPruner::Result HighIrPruner::prune(h::Program&& program) noexcept {
    try {
        if (program.values.size() > std::numeric_limits<h::ExprId>::max() ||
            program.symbols.size() > std::numeric_limits<h::SymbolId>::max())
            return jh::meta::unexpected{CompileError::program_too_large};
        std::vector<h::ExprId> pending;
        for (const auto& declaration : program.globals) {
            if (declaration.extent) pending.push_back(*declaration.extent);
            if (declaration.initializer) pending.push_back(*declaration.initializer);
        }
        for (const auto& block : program.blocks)
            for (const auto& declaration : block.declarations) {
                if (declaration.extent) pending.push_back(*declaration.extent);
                if (declaration.initializer) pending.push_back(*declaration.initializer);
            }
        for (const auto& place : program.places)
            for (const auto& step : place.steps)
                if (const auto* index = std::get_if<h::IndexStep>(&step))
                    pending.push_back(index->index);
        for (const auto& statement : program.statements)
            statement_values(statement, pending);
        std::vector<bool> live(program.values.size());
        while (!pending.empty()) {
            const auto id = pending.back();
            pending.pop_back();
            if (id >= program.values.size())
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
            if (live[id]) continue;
            live[id] = true;
            value_children(program.values[id].node, pending);
        }
        const auto absent_value = std::numeric_limits<h::ExprId>::max();
        std::vector<h::ExprId> value_remap(program.values.size(), absent_value);
        std::vector<h::Value> compact_values;
        compact_values.reserve(program.values.size());
        for (h::ExprId id = 0; id < program.values.size(); ++id)
            if (live[id]) {
                value_remap[id] = static_cast<h::ExprId>(compact_values.size());
                compact_values.push_back(std::move(program.values[id]));
            }
        program.values = std::move(compact_values);
        bool valid = true;
        for (auto& value : program.values) {
            auto& node = value.node;
            if (auto* group = std::get_if<h::Group>(&node)) {
                map_value(group->inner, value_remap, valid);
            } else if (auto* unary = std::get_if<h::Unary>(&node)) {
                map_value(unary->operand, value_remap, valid);
            } else if (auto* binary = std::get_if<h::Binary>(&node)) {
                map_value(binary->left, value_remap, valid);
                map_value(binary->right, value_remap, valid);
            } else if (auto* field = std::get_if<h::ExtractField>(&node)) {
                map_value(field->base, value_remap, valid);
            } else if (auto* index = std::get_if<h::CheckedIndex>(&node)) {
                map_value(index->base, value_remap, valid);
                map_value(index->index, value_remap, valid);
            } else if (auto* record = std::get_if<h::ConstructRecord>(&node)) {
                for (auto& member : record->fields)
                    map_value(member.value, value_remap, valid);
            } else if (auto* array = std::get_if<h::ConstructArrayList>(&node)) {
                for (auto& element : array->elements)
                    map_value(element, value_remap, valid);
            } else if (auto* repeat = std::get_if<h::ConstructArrayRepeat>(&node)) {
                map_value(repeat->value, value_remap, valid);
                map_value(repeat->count, value_remap, valid);
            } else if (auto* call = std::get_if<h::ConstevalCall>(&node)) {
                for (auto& argument : call->arguments)
                    map_value(argument, value_remap, valid);
            }
        }
        for (auto& declaration : program.globals) {
            if (declaration.extent) map_value(*declaration.extent, value_remap, valid);
            if (declaration.initializer)
                map_value(*declaration.initializer, value_remap, valid);
        }
        for (auto& block : program.blocks)
            for (auto& declaration : block.declarations) {
                if (declaration.extent) map_value(*declaration.extent, value_remap, valid);
                if (declaration.initializer)
                    map_value(*declaration.initializer, value_remap, valid);
            }
        for (auto& scope : program.scopes)
            for (auto& initialization : scope.initializations) {
                if (initialization.extent)
                    map_value(*initialization.extent, value_remap, valid);
                if (initialization.initializer)
                    map_value(*initialization.initializer, value_remap, valid);
            }
        for (auto& place : program.places)
            for (auto& step : place.steps)
                if (auto* index = std::get_if<h::IndexStep>(&step))
                    map_value(index->index, value_remap, valid);
        for (auto& statement : program.statements) {
            for (auto& value : statement.evaluation.evaluate_values_second)
                map_value(value, value_remap, valid);
            auto& node = statement.node;
            if (auto* assign = std::get_if<h::Assign>(&node)) {
                map_value(assign->value, value_remap, valid);
            } else if (auto* parallel = std::get_if<h::ParallelAssign>(&node)) {
                for (auto& value : parallel->values) map_value(value, value_remap, valid);
            } else if (auto* unpack = std::get_if<h::Unpack>(&node)) {
                map_value(unpack->value, value_remap, valid);
            } else if (auto* call = std::get_if<h::Call>(&node)) {
                for (auto& argument : call->arguments)
                    map_value(argument, value_remap, valid);
            } else if (auto* branch = std::get_if<h::If>(&node)) {
                map_value(branch->condition, value_remap, valid);
            } else if (auto* loop = std::get_if<h::While>(&node)) {
                map_value(loop->condition, value_remap, valid);
            } else if (auto* loop = std::get_if<h::For>(&node)) {
                map_value(loop->condition, value_remap, valid);
            } else if (auto* returned = std::get_if<h::Return>(&node)) {
                if (returned->value) map_value(*returned->value, value_remap, valid);
            }
        }
        if (!valid) return jh::meta::unexpected{CompileError::invalid_semantic_ast};

        std::vector<bool> symbol_live(program.symbols.size());
        const auto mark_symbol = [&](h::SymbolId id) {
            if (id >= symbol_live.size()) valid = false;
            else symbol_live[id] = true;
        };
        for (const auto& declaration : program.globals) mark_symbol(declaration.symbol);
        for (const auto& block : program.blocks)
            for (const auto& declaration : block.declarations)
                mark_symbol(declaration.symbol);
        for (const auto& procedure : program.procedures)
            for (const auto parameter : procedure.parameters) mark_symbol(parameter);
        for (const auto& function : program.consteval_functions)
            for (const auto parameter : function.parameters) mark_symbol(parameter);
        for (const auto& place : program.places) mark_symbol(place.root);
        for (const auto& value : program.values)
            if (const auto* read = std::get_if<h::Read>(&value.node))
                mark_symbol(read->symbol);
        if (!valid) return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        const auto absent_symbol = std::numeric_limits<h::SymbolId>::max();
        std::vector<h::SymbolId> symbol_remap(program.symbols.size(), absent_symbol);
        std::vector<h::Symbol> compact_symbols;
        compact_symbols.reserve(program.symbols.size());
        for (h::SymbolId id = 0; id < program.symbols.size(); ++id)
            if (symbol_live[id]) {
                symbol_remap[id] = static_cast<h::SymbolId>(compact_symbols.size());
                compact_symbols.push_back(std::move(program.symbols[id]));
            }
        program.symbols = std::move(compact_symbols);
        const auto map_symbol = [&](h::SymbolId& id) {
            if (id >= symbol_remap.size() || symbol_remap[id] == absent_symbol)
                valid = false;
            else id = symbol_remap[id];
        };
        for (auto& declaration : program.globals) map_symbol(declaration.symbol);
        for (auto& block : program.blocks)
            for (auto& declaration : block.declarations)
                map_symbol(declaration.symbol);
        for (auto& scope : program.scopes) {
            for (auto& binding : scope.bindings) map_symbol(binding);
            for (auto& initialization : scope.initializations)
                map_symbol(initialization.symbol);
        }
        for (auto& procedure : program.procedures) {
            for (auto& parameter : procedure.parameters) map_symbol(parameter);
            procedure.source_formals = procedure.parameters;
        }
        for (auto& function : program.consteval_functions)
            for (auto& parameter : function.parameters) map_symbol(parameter);
        for (auto& place : program.places) map_symbol(place.root);
        for (auto& value : program.values)
            if (auto* read = std::get_if<h::Read>(&value.node))
                map_symbol(read->symbol);
        if (!valid) return jh::meta::unexpected{CompileError::invalid_semantic_ast};

        if (program.types.size() < 2 ||
            program.types.size() > std::numeric_limits<h::TypeId>::max())
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        std::vector<std::uint8_t> type_state(program.types.size());
        const auto mark_type = [&](auto&& self, h::TypeId id,
                                   std::uint32_t depth) -> bool {
            if (id >= program.types.size() || depth > 512 ||
                type_state[id] == 1) return false;
            if (type_state[id] == 2) return true;
            type_state[id] = 1;
            const auto& type = program.types[id];
            if (type.kind == h::TypeKind::array &&
                !self(self, type.element, depth + 1)) return false;
            if (type.kind == h::TypeKind::record)
                for (const auto& field : type.fields)
                    if (!self(self, field.type, depth + 1))
                        return false;
            type_state[id] = 2;
            return true;
        };
        if (!mark_type(mark_type, 0, 0) ||
            !mark_type(mark_type, 1, 0))
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        for (const auto& symbol : program.symbols)
            if (!mark_type(mark_type, symbol.type, 0))
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        for (const auto& value : program.values)
            if (!mark_type(mark_type, value.type, 0))
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        for (const auto& place : program.places)
            if (!mark_type(mark_type, place.type, 0))
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        for (const auto& function : program.consteval_functions)
            if (!mark_type(mark_type, function.result, 0))
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        const auto absent_type = std::numeric_limits<h::TypeId>::max();
        std::vector<h::TypeId> type_remap(program.types.size(), absent_type);
        std::vector<h::Type> compact_types;
        compact_types.reserve(program.types.size());
        for (h::TypeId id = 0; id < program.types.size(); ++id)
            if (type_state[id] == 2) {
                type_remap[id] = static_cast<h::TypeId>(
                    compact_types.size());
                compact_types.push_back(std::move(program.types[id]));
            }
        program.types = std::move(compact_types);
        const auto map_type = [&](h::TypeId& id) {
            if (id >= type_remap.size() ||
                type_remap[id] == absent_type)
                valid = false;
            else id = type_remap[id];
        };
        for (auto& type : program.types) {
            if (type.kind == h::TypeKind::array)
                map_type(type.element);
            for (auto& field : type.fields)
                map_type(field.type);
        }
        for (auto& symbol : program.symbols) map_type(symbol.type);
        for (auto& value : program.values) map_type(value.type);
        for (auto& place : program.places) map_type(place.type);
        for (auto& function : program.consteval_functions)
            map_type(function.result);
        if (!valid)
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        return std::move(program);
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

} // namespace facio::compiler::implementations
