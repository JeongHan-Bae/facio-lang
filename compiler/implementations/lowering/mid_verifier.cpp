#include "mid_verifier.hpp"

#include <algorithm>
#include <cstddef>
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
        std::holds_alternative<h::Boolean>(node)) return true;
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
    if (!runtime_code_valid(program) || !consteval_code_valid(program))
        return jh::meta::unexpected{CompileError::invalid_semantic_ast};
    return true;
}

} // namespace facio::compiler::implementations
