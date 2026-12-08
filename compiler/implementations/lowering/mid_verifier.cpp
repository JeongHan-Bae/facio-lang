#include "mid_verifier.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <deque>
#include <new>
#include <optional>
#include <ranges>
#include <variant>

namespace facio::compiler::implementations {
namespace {
namespace m = domain::mid_ir;
namespace h = domain::typed_ir;

bool consteval_value_valid(const m::Program& program, h::ExprId id,
                           std::uint32_t depth = 0) {
    if (id >= program.typed.values.size() || depth > 512) return false;
    const auto& node = program.typed.values[id].node;
    const auto child = [&](h::ExprId next) {
        return consteval_value_valid(program, next, depth + 1);
    };
    if (std::holds_alternative<h::Integer>(node) ||
        std::holds_alternative<h::Boolean>(node) ||
        std::holds_alternative<h::ZeroValue>(node)) return true;
    if (const auto* read = std::get_if<h::Read>(&node))
        return read->symbol < program.typed.symbols.size() &&
            (program.typed.symbols[read->symbol].kind == h::SymbolKind::constant ||
             program.typed.symbols[read->symbol].compile_time_only);
    if (const auto* group = std::get_if<h::Group>(&node)) return child(group->inner);
    if (const auto* unary = std::get_if<h::Unary>(&node)) return child(unary->operand);
    if (const auto* binary = std::get_if<h::Binary>(&node))
        return child(binary->left) && child(binary->right);
    if (const auto* field = std::get_if<h::ExtractField>(&node)) return child(field->base);
    if (const auto* index = std::get_if<h::CheckedIndex>(&node))
        return child(index->base) && child(index->index);
    if (const auto* record = std::get_if<h::ConstructRecord>(&node))
        return std::ranges::all_of(record->fields,
            [&](const auto& member) { return child(member.value); });
    if (const auto* list = std::get_if<h::ConstructArrayList>(&node))
        return std::ranges::all_of(list->elements, child);
    if (const auto* repeat = std::get_if<h::ConstructArrayRepeat>(&node))
        return child(repeat->value) && child(repeat->count);
    if (const auto* call = std::get_if<h::ConstevalCall>(&node)) {
        if (!std::ranges::any_of(program.typed.consteval_functions,
                [&](const h::ConstevalFunction& function) { return function.name == call->name; }))
            return false;
        return std::ranges::all_of(call->arguments, child);
    }
    return false;
}

bool consteval_place_valid(const m::Program& program, h::PlaceId id) {
    if (id >= program.typed.places.size()) return false;
    const auto& place = program.typed.places[id];
    if (place.root >= program.typed.symbols.size() ||
        !program.typed.symbols[place.root].compile_time_only) return false;
    return std::ranges::all_of(place.steps, [&](const auto& step) {
        const auto* index = std::get_if<h::IndexStep>(&step);
        return !index || consteval_value_valid(program, index->index);
    });
}

bool consteval_assignment_valid(const m::Program& program, h::StmtId id) {
    if (id >= program.typed.statements.size()) return false;
    const auto& statement = program.typed.statements[id];
    if (!std::holds_alternative<h::Assign>(statement.node) &&
        !std::holds_alternative<h::ParallelAssign>(statement.node) &&
        !std::holds_alternative<h::Unpack>(statement.node)) return false;
    return std::ranges::all_of(statement.evaluation.locate_targets_first,
               [&](const auto target) { return consteval_place_valid(program, target); }) &&
           std::ranges::all_of(statement.evaluation.evaluate_values_second,
               [&](const auto value) { return consteval_value_valid(program, value); });
}

bool place_check_valid(const m::Program& program, const m::PlaceCheck& check) {
    if (check.places.empty() || check.places.size() != check.origins.size()) return false;
    for (std::size_t i = 0; i < check.places.size(); ++i) {
        if (check.origins[i].end < check.origins[i].begin ||
            check.places[i] >= program.typed.places.size()) return false;
        const auto& place = program.typed.places[check.places[i]];
        if (place.root >= program.typed.symbols.size()) return false;
        const auto& root = program.typed.symbols[place.root];
        if (root.kind == h::SymbolKind::constant || root.kind == h::SymbolKind::input ||
            root.compile_time_only || root.type >= program.typed.types.size()) return false;
        auto type = root.type;
        for (const auto& step : place.steps) {
            if (const auto* index = std::get_if<h::IndexStep>(&step)) {
                if (program.typed.types[type].kind != h::TypeKind::array ||
                    index->index >= program.typed.values.size() ||
                    program.typed.values[index->index].type != 0 ||
                    index->source.end < index->source.begin) return false;
                type = program.typed.types[type].element;
            } else {
                const auto& field = std::get<h::FieldStep>(step);
                if (program.typed.types[type].kind != h::TypeKind::record ||
                    field.source.end < field.source.begin) return false;
                const auto& fields = program.typed.types[type].fields;
                const auto found = std::ranges::find_if(fields,
                    [&](const h::Field& member) { return member.name == field.name; });
                if (found == fields.end()) return false;
                type = found->type;
            }
            if (type >= program.typed.types.size()) return false;
        }
        if (type != place.type || place.source.end < place.source.begin) return false;
    }
    return true;
}

bool collect_local_reads(const m::Program& program, h::ExprId id,
                         std::vector<h::SymbolId>& locals, std::uint32_t depth = 0) {
    if (id >= program.typed.values.size() || depth > 512) return false;
    const auto& node = program.typed.values[id].node;
    const auto child = [&](h::ExprId next) {
        return collect_local_reads(program, next, locals, depth + 1);
    };
    if (std::holds_alternative<h::Integer>(node) ||
        std::holds_alternative<h::Boolean>(node) ||
        std::holds_alternative<h::ZeroValue>(node))
        return true;
    if (const auto* read = std::get_if<h::Read>(&node)) {
        if (read->symbol >= program.typed.symbols.size() ||
            program.typed.symbols[read->symbol].compile_time_only) return false;
        if (program.typed.symbols[read->symbol].kind == h::SymbolKind::local &&
            std::ranges::find(locals, read->symbol) == locals.end())
            locals.push_back(read->symbol);
        return true;
    }
    if (const auto* group = std::get_if<h::Group>(&node)) return child(group->inner);
    if (const auto* unary = std::get_if<h::Unary>(&node)) return child(unary->operand);
    if (const auto* binary = std::get_if<h::Binary>(&node))
        return child(binary->left) && child(binary->right);
    if (const auto* field = std::get_if<h::ExtractField>(&node)) return child(field->base);
    if (const auto* index = std::get_if<h::CheckedIndex>(&node))
        return child(index->base) && child(index->index);
    return false;
}

bool whole_local_assignment(const m::Program& program, h::StmtId id, h::SymbolId symbol) {
    if (id >= program.typed.statements.size()) return false;
    const auto& node = program.typed.statements[id].node;
    const auto whole = [&](h::PlaceId place) {
        return place < program.typed.places.size() &&
            program.typed.places[place].root == symbol &&
            program.typed.places[place].steps.empty();
    };
    if (const auto* assign = std::get_if<h::Assign>(&node)) return whole(assign->target);
    if (const auto* parallel = std::get_if<h::ParallelAssign>(&node))
        return std::ranges::any_of(parallel->targets, whole);
    if (const auto* unpack = std::get_if<h::Unpack>(&node))
        return std::ranges::any_of(unpack->bindings,
            [&](const h::UnpackBinding& binding) { return whole(binding.target); });
    return false;
}

bool local_available_on_all_paths(const m::Program& program, std::uint32_t check_pc,
                                  h::SymbolId symbol) {
    const auto& code = program.code;
    std::vector<std::array<bool, 2>> seen(code.size());
    std::deque<std::pair<std::uint32_t, bool>> pending;
    const auto enqueue = [&](std::uint32_t pc, bool initialized) {
        if (pc >= code.size() || seen[pc][initialized]) return;
        seen[pc][initialized] = true;
        pending.emplace_back(pc, initialized);
    };
    enqueue(program.entry, false);
    for (const auto entry : program.procedure_entry) enqueue(entry, false);
    while (!pending.empty()) {
        const auto [pc, was_initialized] = pending.front();
        pending.pop_front();
        if (pc == check_pc && !was_initialized) return false;
        const auto& instruction = code[pc];
        bool initialized = was_initialized;
        if (instruction.op == m::Op::enter_block &&
            instruction.operand < program.typed.blocks.size()) {
            for (const auto& declaration : program.typed.blocks[instruction.operand].declarations)
                if (declaration.symbol == symbol) initialized = true;
        } else if (instruction.op == m::Op::execute_assignment &&
                   whole_local_assignment(program, instruction.operand, symbol)) {
            initialized = true;
        }
        switch (instruction.op) {
        case m::Op::branch_false:
            enqueue(instruction.target, initialized);
            enqueue(pc + 1, initialized);
            break;
        case m::Op::jump:
            enqueue(instruction.target, initialized);
            break;
        case m::Op::return_void:
        case m::Op::return_value:
        case m::Op::missing_return:
        case m::Op::halt:
        case m::Op::trap:
            break;
        default:
            enqueue(pc + 1, initialized);
            break;
        }
    }
    return true;
}

bool selector_availability_valid(const m::Program& program) {
    for (std::uint32_t pc = 0; pc < program.code.size(); ++pc) {
        const auto& instruction = program.code[pc];
        if (instruction.op != m::Op::check_places) continue;
        std::vector<h::SymbolId> locals;
        for (const auto place_id : program.place_checks[instruction.operand].places) {
            const auto& place = program.typed.places[place_id];
            for (const auto& step : place.steps)
                if (const auto* index = std::get_if<h::IndexStep>(&step))
                    if (!collect_local_reads(program, index->index, locals)) return false;
        }
        for (const auto symbol : locals)
            if (!local_available_on_all_paths(program, pc, symbol)) return false;
    }
    return true;
}

bool runtime_code_valid(const m::Program& program) {
    if (program.code.empty() || program.entry >= program.code.size()) return false;
    for (const auto& instruction : program.code) {
        if (instruction.origin.end < instruction.origin.begin) return false;
        switch (instruction.op) {
        case m::Op::enter_block:
            if (instruction.operand >= program.typed.blocks.size()) return false;
            break;
        case m::Op::execute_assignment:
        case m::Op::call:
            if (instruction.operand >= program.typed.statements.size()) return false;
            break;
        case m::Op::check_places:
            if (instruction.operand >= program.place_checks.size()) return false;
            break;
        case m::Op::branch_false:
            if (instruction.operand >= program.typed.values.size() ||
                instruction.target >= program.code.size()) return false;
            break;
        case m::Op::jump:
            if (instruction.target >= program.code.size()) return false;
            break;
        case m::Op::return_value:
        case m::Op::missing_return:
            return false;
        case m::Op::return_void:
        case m::Op::halt:
        case m::Op::trap:
        case m::Op::present:
        case m::Op::yield:
        case m::Op::wait_input:
            break;
        default: return false;
        }
    }
    return true;
}

bool consteval_code_valid(const m::Program& program) {
    if (program.consteval_entry.size() != program.typed.consteval_functions.size()) return false;
    if (program.consteval_entry.empty()) return program.consteval_code.empty();
    if (program.consteval_entry.front() != 0) return false;
    for (std::size_t i = 0; i < program.consteval_entry.size(); ++i) {
        const auto begin = program.consteval_entry[i];
        const auto end = i + 1 < program.consteval_entry.size()
            ? program.consteval_entry[i + 1]
            : static_cast<std::uint32_t>(program.consteval_code.size());
        if (begin >= end || end > program.consteval_code.size() ||
            program.consteval_code[end - 1].op != m::Op::missing_return)
            return false;
        const auto result_type = program.typed.consteval_functions[i].result;
        for (const auto parameter : program.typed.consteval_functions[i].parameters)
            if (parameter >= program.typed.symbols.size() ||
                !program.typed.symbols[parameter].compile_time_only) return false;
        for (std::uint32_t pc = begin; pc < end; ++pc) {
            const auto& instruction = program.consteval_code[pc];
            if (instruction.origin.end < instruction.origin.begin) return false;
            switch (instruction.op) {
            case m::Op::enter_block:
                if (instruction.operand >= program.typed.blocks.size()) return false;
                for (const auto& declaration : program.typed.blocks[instruction.operand].declarations)
                    if (declaration.symbol >= program.typed.symbols.size() ||
                        !program.typed.symbols[declaration.symbol].compile_time_only ||
                        (declaration.initializer &&
                         !consteval_value_valid(program, *declaration.initializer))) return false;
                break;
            case m::Op::execute_assignment:
                if (!consteval_assignment_valid(program, instruction.operand)) return false;
                break;
            case m::Op::branch_false:
                if (!consteval_value_valid(program, instruction.operand) ||
                    instruction.target < begin || instruction.target >= end) return false;
                break;
            case m::Op::jump:
                if (instruction.target < begin || instruction.target >= end) return false;
                break;
            case m::Op::return_value:
                if (!consteval_value_valid(program, instruction.operand) ||
                    program.typed.values[instruction.operand].type != result_type) return false;
                break;
            case m::Op::missing_return:
                if (pc != end - 1) return false;
                break;
            default: return false;
            }
        }
    }
    return true;
}
} // namespace

MidVerifier::Result MidVerifier::verify(const m::Program& program) noexcept {
    try {
        if (!std::ranges::all_of(program.place_checks,
                [&](const m::PlaceCheck& check) { return place_check_valid(program, check); }) ||
            !runtime_code_valid(program) || !consteval_code_valid(program) ||
            !selector_availability_valid(program))
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        return true;
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

MidVerifier::Result MidVerifier::verify_export(const m::Program& program) noexcept {
    auto valid = verify(program);
    if (!valid) return valid;
    if (program.typed.entry_exit != h::ExitKind::halt ||
        program.typed.procedure_exit != h::ExitKind::return_void ||
        !std::ranges::all_of(program.typed.types, [](const h::Type& type) {
            switch (type.kind) {
            case h::TypeKind::int32:
            case h::TypeKind::boolean:
            case h::TypeKind::record:
            case h::TypeKind::array:
                return true;
            }
            return false;
        }) ||
        !program.consteval_code.empty() ||
        !program.consteval_entry.empty() ||
        !program.typed.consteval_functions.empty() ||
        std::ranges::any_of(program.typed.values, [](const h::Value& value) {
            return std::holds_alternative<h::ZeroValue>(value.node) ||
                std::holds_alternative<h::ConstevalCall>(value.node);
        }) ||
        std::ranges::any_of(program.typed.symbols, [](const h::Symbol& symbol) {
            return symbol.compile_time_only;
        }) ||
        std::ranges::any_of(program.typed.procedures, [](const h::Procedure& procedure) {
            return (!procedure.parameter_modes.empty() &&
                    procedure.parameter_modes.size() != procedure.parameters.size()) ||
                std::ranges::any_of(procedure.parameter_modes, [](const h::ParameterMode mode) {
                    return mode == h::ParameterMode::into;
                });
        }) ||
        std::ranges::any_of(program.typed.statements, [](const h::Statement& statement) {
            const auto* call = std::get_if<h::Call>(&statement.node);
            return call && std::ranges::any_of(call->output_actuals,
                [](const std::optional<h::PlaceId>& actual) { return actual.has_value(); });
        }))
        return jh::meta::unexpected{CompileError::invalid_semantic_ast};
    return true;
}

} // namespace facio::compiler::implementations
