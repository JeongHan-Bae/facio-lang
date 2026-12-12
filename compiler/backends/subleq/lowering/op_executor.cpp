#include "op_executor.hpp"
#include "op_verifier.hpp"

#include <algorithm>
#include <limits>
#include <new>
#include <utility>
#include <variant>

namespace facio::compiler::backends::subleq_target {
namespace {
namespace o = backends::subleq_target::op_ir;
template<class T> jh::meta::expected<T, OpExecutionError> fail(OpExecutionError error) {
    return jh::meta::unexpected{error};
}
std::int32_t i32(std::int64_t x) noexcept {
    const auto bits = static_cast<std::uint32_t>(static_cast<std::uint64_t>(x));
    return bits <= static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max())
        ? static_cast<std::int32_t>(bits)
        : static_cast<std::int32_t>(static_cast<std::int64_t>(bits) - (std::int64_t{1} << 32));
}
bool truth(const OpValue& value) noexcept { return value.scalar != 0; }
void fill_static(OpValue& value, const o::Program& program,
                 const std::vector<std::int32_t>& cells, std::size_t& index) {
    const auto kind = program.types[value.type].kind;
    if (kind == o::TypeKind::int32 || kind == o::TypeKind::boolean) {
        value.scalar = cells[index++];
        return;
    }
    for (auto& field : value.fields) fill_static(field.second, program, cells, index);
    for (auto& element : value.elements) fill_static(element, program, cells, index);
}
}

const OpValue* OpExecutor::get(o::ValueId id) const noexcept {
    return id.value < values_.size() && values_[id] ? &*values_[id] : nullptr;
}
const OpExecutor::Location* OpExecutor::get(o::PlaceId id) const noexcept {
    return id.value < places_.size() && places_[id] ? &*places_[id] : nullptr;
}

OpExecutor::ValueResult OpExecutor::zero(o::TypeId id) const {
    if (id.value >= program_.types.size()) return fail<OpValue>(OpExecutionError::invalid_program);
    const auto& type = program_.types[id];
    OpValue result{id};
    if (type.kind == o::TypeKind::record) {
        for (const auto& field : type.fields) {
            auto child = zero(field.type);
            if (!child) return child;
            result.fields.emplace_back(field.name, std::move(*child));
        }
    } else if (type.kind == o::TypeKind::array) {
        for (std::uint32_t i = 0; i < type.length; ++i) {
            auto child = zero(type.element);
            if (!child) return child;
            result.elements.push_back(std::move(*child));
        }
    }
    return result;
}

OpExecutor::ValueResult OpExecutor::read(const Location& location) const {
    if (location.root >= storage_.size()) return fail<OpValue>(OpExecutionError::invalid_program);
    const OpValue* current = &storage_[location.root];
    for (const auto& step : location.path) {
        if (step.is_index) {
            if (step.index < 0 || static_cast<std::size_t>(step.index) >= current->elements.size())
                return fail<OpValue>(OpExecutionError::invalid_program);
            current = &current->elements[static_cast<std::size_t>(step.index)];
        } else {
            const auto field = std::ranges::find_if(current->fields,
                [&](const auto& item) { return item.first == step.field; });
            if (field == current->fields.end()) return fail<OpValue>(OpExecutionError::invalid_program);
            current = &field->second;
        }
    }
    return *current;
}

OpExecutor::Status OpExecutor::write(const Location& location, OpValue assigned) {
    if (location.root >= storage_.size()) return fail<bool>(OpExecutionError::invalid_program);
    OpValue* current = &storage_[location.root];
    for (const auto& step : location.path) {
        if (step.is_index) {
            if (step.index < 0 || static_cast<std::size_t>(step.index) >= current->elements.size())
                return fail<bool>(OpExecutionError::invalid_program);
            current = &current->elements[static_cast<std::size_t>(step.index)];
        } else {
            const auto field = std::ranges::find_if(current->fields,
                [&](const auto& item) { return item.first == step.field; });
            if (field == current->fields.end()) return fail<bool>(OpExecutionError::invalid_program);
            current = &field->second;
        }
    }
    if (current->type.value != assigned.type.value) return fail<bool>(OpExecutionError::invalid_program);
    *current = std::move(assigned);
    return true;
}

OpExecutor::Status OpExecutor::latch_inputs() {
    std::vector<std::pair<std::size_t, OpValue>> ready;
    for (std::size_t i = 0; i < program_.symbols.size(); ++i)
        if (program_.symbols[i].kind == o::SymbolKind::input)
            ready.emplace_back(i, pending_inputs_[i]);
    for (auto& [index, value] : ready) storage_[index] = std::move(value);
    latched_version_ = input_version_;
    return true;
}

OpExecutor::LoadResult OpExecutor::load(o::Program&& program) noexcept {
    try {
        const auto valid = OpVerifier{}.verify(program);
        if (!valid) return fail<OpExecutor>(OpExecutionError::invalid_program);
        OpExecutor result{std::move(program)};
        for (const auto& symbol : result.program_.symbols) {
            auto initial = result.zero(symbol.type);
            if (!initial) return fail<OpExecutor>(initial.error());
            if (symbol.static_cells) {
                std::size_t index = 0;
                fill_static(*initial, result.program_, *symbol.static_cells, index);
            }
            result.storage_.push_back(std::move(*initial));
        }
        result.pending_inputs_ = result.storage_;
        result.borrowed_formals_.resize(result.storage_.size());
        result.values_.resize(result.program_.value_count);
        result.places_.resize(result.program_.place_count);
        result.pc_ = result.program_.entry;
        return std::move(result);
    } catch (const std::bad_alloc&) { return fail<OpExecutor>(OpExecutionError::out_of_memory); }
      catch (...) { return fail<OpExecutor>(OpExecutionError::internal_error); }
}

jh::meta::expected<bool, OpExecutionError>
OpExecutor::submit_inputs(const std::vector<std::pair<o::SymbolId, OpValue>>& inputs) noexcept {
    try {
        auto pending = pending_inputs_;
        std::vector<o::SymbolId> seen;
        for (const auto& [id, value] : inputs) {
            if (id >= program_.symbols.size() || program_.symbols[id].kind != o::SymbolKind::input ||
                program_.symbols[id].type.value != value.type.value ||
                std::find(seen.begin(), seen.end(), id) != seen.end())
                return fail<bool>(OpExecutionError::invalid_program);
            seen.push_back(id);
            pending[id] = value;
        }
        pending_inputs_.swap(pending);
        ++input_version_;
        return true;
    } catch (const std::bad_alloc&) { return fail<bool>(OpExecutionError::out_of_memory); }
      catch (...) { return fail<bool>(OpExecutionError::internal_error); }
}

OpExecutor::RunResult OpExecutor::step() {
    if (pc_ >= program_.operations.size()) return fail<OpExecutionState>(OpExecutionError::invalid_program);
    const auto& node = program_.operations[pc_].node;
    if (const auto* scalar = std::get_if<o::Scalar>(&node)) {
        values_[scalar->out] = OpValue{scalar->type, scalar->value};
    } else if (const auto* root = std::get_if<o::LocateRoot>(&node)) {
        if (root->root >= borrowed_formals_.size())
            return fail<OpExecutionState>(OpExecutionError::invalid_program);
        places_[root->out] = borrowed_formals_[root->root]
            ? *borrowed_formals_[root->root] : Location{root->root, {}};
    } else if (const auto* field_location = std::get_if<o::LocateField>(&node)) {
        const auto* base = get(field_location->base);
        if (!base) return fail<OpExecutionState>(OpExecutionError::invalid_program);
        auto current = read(*base);
        if (!current) return fail<OpExecutionState>(current.error());
        if (std::ranges::none_of(current->fields,
            [&](const auto& field) { return field.first == field_location->field; }))
            return fail<OpExecutionState>(OpExecutionError::invalid_program);
        auto location = *base;
        location.path.push_back({field_location->field, -1, false});
        places_[field_location->out] = std::move(location);
    } else if (const auto* indexed_location = std::get_if<o::LocateIndex>(&node)) {
        const auto* base = get(indexed_location->base);
        const auto* index = get(indexed_location->index);
        if (!base || !index) return fail<OpExecutionState>(OpExecutionError::invalid_program);
        auto current = read(*base);
        if (!current) return fail<OpExecutionState>(current.error());
        if (index->scalar < 0 || static_cast<std::size_t>(index->scalar) >= current->elements.size())
            return fail<OpExecutionState>(OpExecutionError::array_bounds);
        auto location = *base;
        location.path.push_back({{}, index->scalar, true});
        places_[indexed_location->out] = std::move(location);
    } else if (const auto* read_op = std::get_if<o::Read>(&node)) {
        const auto* place = get(read_op->place);
        if (!place) return fail<OpExecutionState>(OpExecutionError::invalid_program);
        auto value = read(*place);
        if (!value) return fail<OpExecutionState>(value.error());
        values_[read_op->out] = std::move(*value);
    } else if (const auto* unary = std::get_if<o::Unary>(&node)) {
        const auto* value = get(unary->operand);
        if (!value) return fail<OpExecutionState>(OpExecutionError::invalid_program);
        values_[unary->out] = OpValue{program_.value_types[unary->out],
            unary->op == o::UnaryOp::logical_not ? !truth(*value)
                : i32(-static_cast<std::int64_t>(value->scalar))};
    } else if (const auto* binary = std::get_if<o::Binary>(&node)) {
        const auto* left = get(binary->left);
        const auto* right = get(binary->right);
        if (!left || !right) return fail<OpExecutionState>(OpExecutionError::invalid_program);
        const std::int64_t a = left->scalar, b = right->scalar;
        std::int32_t result = 0;
        switch (binary->op) {
        case o::BinaryOp::add: result = i32(a + b); break;
        case o::BinaryOp::subtract: result = i32(a - b); break;
        case o::BinaryOp::multiply: result = i32(a * b); break;
        case o::BinaryOp::divide:
            if (b == 0) return fail<OpExecutionState>(OpExecutionError::division_by_zero);
            result = i32(a / b); break;
        case o::BinaryOp::modulo:
            if (b == 0) return fail<OpExecutionState>(OpExecutionError::division_by_zero);
            result = i32(a % b); break;
        case o::BinaryOp::less: result = a < b; break;
        case o::BinaryOp::less_equal: result = a <= b; break;
        case o::BinaryOp::greater: result = a > b; break;
        case o::BinaryOp::greater_equal: result = a >= b; break;
        case o::BinaryOp::equal: result = a == b; break;
        case o::BinaryOp::not_equal: result = a != b; break;
        }
        values_[binary->out] = OpValue{program_.value_types[binary->out], result};
    } else if (const auto* record_op = std::get_if<o::ConstructRecord>(&node)) {
        OpValue record{record_op->type};
        for (const auto& [name, id] : record_op->fields) {
            const auto* child = get(id);
            if (!child) return fail<OpExecutionState>(OpExecutionError::invalid_program);
            record.fields.emplace_back(name, *child);
        }
        values_[record_op->out] = std::move(record);
    } else if (const auto* list_op = std::get_if<o::ConstructArrayList>(&node)) {
        OpValue array{list_op->type};
        for (auto id : list_op->elements) {
            const auto* child = get(id);
            if (!child) return fail<OpExecutionState>(OpExecutionError::invalid_program);
            array.elements.push_back(*child);
        }
        values_[list_op->out] = std::move(array);
    } else if (const auto* repeat_op = std::get_if<o::ConstructArrayRepeat>(&node)) {
        const auto* child = get(repeat_op->element);
        if (!child) return fail<OpExecutionState>(OpExecutionError::invalid_program);
        OpValue array{repeat_op->type};
        array.elements.assign(repeat_op->count, *child);
        values_[repeat_op->out] = std::move(array);
    } else if (const auto* extract = std::get_if<o::ExtractField>(&node)) {
        const auto* base = get(extract->base);
        if (!base) return fail<OpExecutionState>(OpExecutionError::invalid_program);
        const auto field = std::ranges::find_if(base->fields,
            [&](const auto& item) { return item.first == extract->field; });
        if (field == base->fields.end()) return fail<OpExecutionState>(OpExecutionError::invalid_program);
        values_[extract->out] = field->second;
    } else if (const auto* indexed_value = std::get_if<o::CheckedIndexValue>(&node)) {
        const auto* base = get(indexed_value->base);
        const auto* index = get(indexed_value->index);
        if (!base || !index) return fail<OpExecutionState>(OpExecutionError::invalid_program);
        if (index->scalar < 0 || static_cast<std::size_t>(index->scalar) >= base->elements.size())
            return fail<OpExecutionState>(OpExecutionError::array_bounds);
        values_[indexed_value->out] = base->elements[static_cast<std::size_t>(index->scalar)];
    } else if (const auto* normalize = std::get_if<o::NormalizeBool>(&node)) {
        const auto* value = get(normalize->source);
        if (!value) return fail<OpExecutionState>(OpExecutionError::invalid_program);
        values_[normalize->out] = OpValue{o::TypeId{1}, truth(*value)};
    } else if (const auto* copy_value = std::get_if<o::CopyValue>(&node)) {
        const auto* value = get(copy_value->source);
        if (!value) return fail<OpExecutionState>(OpExecutionError::invalid_program);
        values_[copy_value->out] = *value;
    } else if (const auto* disjoint = std::get_if<o::CheckDisjoint>(&node)) {
        for (std::size_t i = 0; i < disjoint->targets.size(); ++i)
            for (std::size_t j = i + 1; j < disjoint->targets.size(); ++j) {
                const auto* left = get(disjoint->targets[i]);
                const auto* right = get(disjoint->targets[j]);
                if (!left || !right) return fail<OpExecutionState>(OpExecutionError::invalid_program);
                if (left->root != right->root) continue;
                bool common = true;
                for (std::size_t k = 0; k < std::min(left->path.size(), right->path.size()); ++k) {
                    const auto& a = left->path[k];
                    const auto& b = right->path[k];
                    if (a.is_index != b.is_index || (a.is_index ? a.index != b.index : a.field != b.field)) {
                        common = false; break;
                    }
                }
                if (common) return fail<OpExecutionState>(OpExecutionError::target_overlap);
            }
    } else if (const auto* prepare = std::get_if<o::PrepareValue>(&node)) {
        const auto* value = get(prepare->source);
        if (!value) return fail<OpExecutionState>(OpExecutionError::invalid_program);
        values_[prepare->out] = *value;
    } else if (const auto* commit = std::get_if<o::Commit>(&node)) {
        const auto* place = get(commit->target);
        if (!place || commit->prepared.value >= values_.size() || !values_[commit->prepared])
            return fail<OpExecutionState>(OpExecutionError::invalid_program);
        auto status = write(*place, std::move(*values_[commit->prepared]));
        if (!status) return fail<OpExecutionState>(status.error());
    } else if (const auto* initialize = std::get_if<o::InitSymbol>(&node)) {
        if (initialize->symbol >= storage_.size()) return fail<OpExecutionState>(OpExecutionError::invalid_program);
        if (initialize->value) {
            const auto* value = get(*initialize->value);
            if (!value) return fail<OpExecutionState>(OpExecutionError::invalid_program);
            storage_[initialize->symbol] = *value;
        } else {
            auto initial = zero(program_.symbols[initialize->symbol].type);
            if (!initial) return fail<OpExecutionState>(initial.error());
            storage_[initialize->symbol] = std::move(*initial);
        }
    } else if (const auto* branch_false = std::get_if<o::BranchFalse>(&node)) {
        const auto* condition = get(branch_false->condition);
        if (!condition) return fail<OpExecutionState>(OpExecutionError::invalid_program);
        pc_ = truth(*condition) ? pc_ + 1 : branch_false->target;
        return OpExecutionState::budget_exhausted;
    } else if (const auto* branch_true = std::get_if<o::BranchTrue>(&node)) {
        const auto* condition = get(branch_true->condition);
        if (!condition) return fail<OpExecutionState>(OpExecutionError::invalid_program);
        pc_ = truth(*condition) ? branch_true->target : pc_ + 1;
        return OpExecutionState::budget_exhausted;
    } else if (const auto* jump = std::get_if<o::Jump>(&node)) {
        pc_ = jump->target;
        return OpExecutionState::budget_exhausted;
    } else if (const auto* call = std::get_if<o::Call>(&node)) {
        if (call->procedure >= program_.procedure_entry.size()) return fail<OpExecutionState>(OpExecutionError::invalid_program);
        const auto& params = program_.procedure_parameters[call->procedure];
        if (params.size() != call->bindings.size()) return fail<OpExecutionState>(OpExecutionError::invalid_program);
        std::vector<std::variant<OpValue, Location>> args;
        for (const auto& binding : call->bindings) {
            if (const auto* snapshot = std::get_if<o::SnapshotArgument>(&binding)) {
                const auto* value = get(snapshot->value);
                if (!value) return fail<OpExecutionState>(OpExecutionError::invalid_program);
                args.emplace_back(*value);
            } else {
                const auto* location = get(std::get<o::BorrowArgument>(binding).source);
                if (!location) return fail<OpExecutionState>(OpExecutionError::invalid_program);
                args.emplace_back(*location);
            }
        }
        for (std::size_t i = 0; i < args.size(); ++i) {
            if (params[i] >= storage_.size())
                return fail<OpExecutionState>(OpExecutionError::invalid_program);
            if (auto* value = std::get_if<OpValue>(&args[i])) {
                borrowed_formals_[params[i]].reset();
                storage_[params[i]] = std::move(*value);
            } else borrowed_formals_[params[i]] = std::get<Location>(std::move(args[i]));
        }
        calls_.push_back({pc_ + 1, call->procedure});
        pc_ = program_.procedure_entry[call->procedure];
        return OpExecutionState::budget_exhausted;
    } else if (std::holds_alternative<o::Return>(node)) {
        if (calls_.empty()) return fail<OpExecutionState>(OpExecutionError::invalid_program);
        for (const auto parameter :
             program_.procedure_parameters[calls_.back().callee])
            if (parameter < borrowed_formals_.size())
                borrowed_formals_[parameter].reset();
        pc_ = calls_.back().return_pc;
        calls_.pop_back();
        return OpExecutionState::budget_exhausted;
    } else if (std::holds_alternative<o::Halt>(node)) {
        halted_ = true; return OpExecutionState::halted;
    } else if (std::holds_alternative<o::Trap>(node)) {
        return fail<OpExecutionState>(OpExecutionError::explicit_trap);
    } else if (std::holds_alternative<o::Present>(node)) {
        snapshot_.outputs.clear();
        for (std::size_t i = 0; i < program_.symbols.size(); ++i)
            if (program_.symbols[i].kind == o::SymbolKind::output)
                snapshot_.outputs.emplace_back(program_.symbols[i].name, storage_[i]);
        ++pc_;
        latch_on_resume_ = true;
        return OpExecutionState::presented;
    } else if (std::holds_alternative<o::Yield>(node)) {
        ++pc_; return OpExecutionState::yielded;
    } else if (std::holds_alternative<o::WaitInput>(node)) {
        if (input_version_ == latched_version_) return OpExecutionState::waiting_input;
        auto status = latch_inputs();
        if (!status) return fail<OpExecutionState>(status.error());
    }
    ++pc_;
    return OpExecutionState::budget_exhausted;
}

OpExecutor::RunResult OpExecutor::run(std::uint64_t budget) noexcept {
    if (trap_) return fail<OpExecutionState>(trap_->reason);
    if (halted_) return OpExecutionState::halted;
    if (budget == 0) return OpExecutionState::budget_exhausted;
    try {
        if (!started_ || latch_on_resume_) {
            if (input_version_ != latched_version_) {
                auto status = latch_inputs();
                if (!status) return fail<OpExecutionState>(status.error());
            }
            started_ = true;
            latch_on_resume_ = false;
        }
        for (std::uint64_t i = 0; i < budget; ++i) {
            auto state = step();
            if (!state) {
                if (state.error() == OpExecutionError::division_by_zero ||
                    state.error() == OpExecutionError::array_bounds ||
                    state.error() == OpExecutionError::target_overlap ||
                    state.error() == OpExecutionError::explicit_trap) {
                    const auto site = program_.operations[pc_].site;
                    trap_ = OpTrapInfo{state.error(), site, program_.source_sites[site]};
                }
                return state;
            }
            if (*state != OpExecutionState::budget_exhausted) return state;
        }
        return OpExecutionState::budget_exhausted;
    } catch (const std::bad_alloc&) { return fail<OpExecutionState>(OpExecutionError::out_of_memory); }
      catch (...) { return fail<OpExecutionState>(OpExecutionError::internal_error); }
}

} // namespace facio::compiler::backends::subleq_target
