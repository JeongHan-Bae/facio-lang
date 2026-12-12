#include "mid_executor.hpp"
#include "mid_scalar_arithmetic.hpp"
#include "mid_verifier.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <limits>
#include <new>
#include <utility>

namespace facio::compiler::implementations {
namespace {
namespace h = domain::typed_ir;
namespace m = domain::mid_ir;
template<class T> jh::meta::expected<T, MidExecutionError> fail(MidExecutionError error) {
    return jh::meta::unexpected{error};
}
std::int32_t wrap(std::uint32_t bits) noexcept { return std::bit_cast<std::int32_t>(bits); }
bool truth(const MidValue& v) noexcept { return v.scalar != 0; }
class TemporaryLease {
public:
    TemporaryLease(std::uint64_t& active, std::uint64_t limit) noexcept
        : active_(active), limit_(limit) {}
    TemporaryLease(const TemporaryLease&) = delete;
    TemporaryLease& operator=(const TemporaryLease&) = delete;
    ~TemporaryLease() { active_ -= cells_; }
    [[nodiscard]] bool add(std::uint64_t cells) noexcept {
        if (active_ > limit_ || cells > limit_ - active_) return false;
        active_ += cells;
        cells_ += cells;
        return true;
    }
private:
    std::uint64_t& active_;
    std::uint64_t limit_;
    std::uint64_t cells_ = 0;
};
}

MidExecutor::ValueResult MidExecutor::zero(h::TypeId id) const {
    if (id >= program_.typed.types.size()) return fail<MidValue>(MidExecutionError::invalid_ir);
    const auto& type = program_.typed.types[id];
    MidValue result{id};
    if (type.kind == h::TypeKind::record) {
        for (const auto& field : type.fields) {
            auto child = zero(field.type);
            if (!child) return child;
            result.fields.emplace_back(field.name, std::move(*child));
        }
    } else if (type.kind == h::TypeKind::array) {
        for (std::uint32_t i = 0; i < type.length; ++i) {
            auto child = zero(type.element);
            if (!child) return child;
            result.elements.push_back(std::move(*child));
        }
    }
    return result;
}

MidExecutor::ValueResult MidExecutor::logical_value(h::ExprId id, const h::Binary& binary) {
    if (id >= program_.value_flows.size() || program_.value_flows[id].empty())
        return fail<MidValue>(MidExecutionError::invalid_ir);
    const auto& flow = program_.value_flows[id];
    MidValue result{1};
    std::size_t steps = 0;
    for (std::size_t at = 0; at < flow.size();) {
        if (++steps > flow.size() * 2) return fail<MidValue>(MidExecutionError::invalid_ir);
        const auto step = flow[at];
        switch (step.op) {
        case m::ValueOp::evaluate_left: {
            auto left = value(binary.left);
            if (!left) return left;
            result.scalar = left->scalar;
            ++at; break;
        }
        case m::ValueOp::evaluate_right: {
            auto right = value(binary.right);
            if (!right) return right;
            result.scalar = right->scalar;
            ++at; break;
        }
        case m::ValueOp::branch_false:
            if (step.target > flow.size()) return fail<MidValue>(MidExecutionError::invalid_ir);
            at = truth(result) ? at + 1 : step.target;
            break;
        case m::ValueOp::branch_true:
            if (step.target > flow.size()) return fail<MidValue>(MidExecutionError::invalid_ir);
            at = truth(result) ? step.target : at + 1;
            break;
        case m::ValueOp::normalize_boolean: result.scalar = truth(result); ++at; break;
        case m::ValueOp::jump:
            if (step.target > flow.size()) return fail<MidValue>(MidExecutionError::invalid_ir);
            at = step.target;
            break;
        case m::ValueOp::push_false: result.scalar = 0; ++at; break;
        case m::ValueOp::push_true: result.scalar = 1; ++at; break;
        }
    }
    return result;
}

MidExecutor::ValueResult MidExecutor::value(h::ExprId id) {
    if (id >= program_.typed.values.size()) return fail<MidValue>(MidExecutionError::invalid_ir);
    const auto& expr = program_.typed.values[id];
    if (consteval_mode_ && (expr.type >= type_cells_.size() ||
        type_cells_[expr.type] > consteval_limits_.aggregate_cells)) {
        fault_origin_ = expr.source;
        return fail<MidValue>(MidExecutionError::aggregate_limit_exhausted);
    }
    const auto value_cells = consteval_mode_ ? type_cells_[expr.type] : std::uint64_t{0};
    const auto value_limit = consteval_mode_ &&
        consteval_symbol_cells_ <= consteval_limits_.temporary_cells
        ? consteval_limits_.temporary_cells - consteval_symbol_cells_
        : std::uint64_t{0};
    TemporaryLease charge{consteval_active_value_cells_, value_limit};
    if (!charge.add(value_cells)) {
        fault_origin_ = expr.source;
        return fail<MidValue>(MidExecutionError::memory_exhausted);
    }
    MidValue result{expr.type};
    if (const auto* integer_literal = std::get_if<h::Integer>(&expr.node)) {
        std::uint64_t n = 0;
        const auto [end, err] = std::from_chars(integer_literal->digits.data(),
            integer_literal->digits.data() + integer_literal->digits.size(), n);
        if (err != std::errc{} || end != integer_literal->digits.data() + integer_literal->digits.size() ||
            n > static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max()))
            return fail<MidValue>(MidExecutionError::invalid_ir);
        result.scalar = static_cast<std::int32_t>(n);
    } else if (const auto* boolean_literal = std::get_if<h::Boolean>(&expr.node)) {
        result.scalar = boolean_literal->value;
    } else if (std::holds_alternative<h::ZeroValue>(expr.node)) {
        return zero(expr.type);
    } else if (const auto* literal =
                   std::get_if<h::MaterializedScalar>(&expr.node)) {
        result.scalar = literal->value;
    } else if (const auto* projected =
                   std::get_if<h::ProjectedRead>(&expr.node)) {
        if (consteval_mode_ || projected->root >= storage_.size())
            return fail<MidValue>(MidExecutionError::invalid_ir);
        const MidValue* selected = projected->root < borrowed_formals_.size() &&
            borrowed_formals_[projected->root]
            ? at(*borrowed_formals_[projected->root]) : &storage_[projected->root];
        if (!selected) return fail<MidValue>(MidExecutionError::invalid_ir);
        for (const auto& step : projected->steps) {
            if (const auto* field = std::get_if<h::FieldStep>(&step)) {
                const auto found = std::ranges::find_if(selected->fields,
                    [&](const auto& entry) { return entry.first == field->name; });
                if (found == selected->fields.end())
                    return fail<MidValue>(MidExecutionError::invalid_ir);
                selected = &found->second;
            } else {
                const auto& index = std::get<h::IndexStep>(step);
                auto at = value(index.index);
                if (!at) return at;
                if (at->scalar < 0 ||
                    static_cast<std::size_t>(at->scalar) >= selected->elements.size()) {
                    fault_origin_ = index.source;
                    return fail<MidValue>(MidExecutionError::array_bounds);
                }
                selected = &selected->elements[static_cast<std::size_t>(at->scalar)];
            }
        }
        if (selected->type != expr.type)
            return fail<MidValue>(MidExecutionError::invalid_ir);
        return *selected;
    } else if (const auto* read = std::get_if<h::Read>(&expr.node)) {
        if (read->symbol >= storage_.size()) return fail<MidValue>(MidExecutionError::invalid_ir);
        if (consteval_mode_) {
            const auto& symbol = program_.typed.symbols[read->symbol];
            if (symbol.kind != h::SymbolKind::constant && !symbol.compile_time_only)
                return fail<MidValue>(MidExecutionError::invalid_effect);
        }
        if (read->symbol < borrowed_formals_.size() && borrowed_formals_[read->symbol])
            return this->read(*borrowed_formals_[read->symbol]);
        return storage_[read->symbol];
    } else if (const auto* group = std::get_if<h::Group>(&expr.node)) {
        return value(group->inner);
    } else if (const auto* unary = std::get_if<h::Unary>(&expr.node)) {
        if (unary->operand >= program_.typed.values.size()) return fail<MidValue>(MidExecutionError::invalid_ir);
        if (unary->op == h::UnaryOp::negate) {
            if (const auto* magnitude_literal = std::get_if<h::Integer>(&program_.typed.values[unary->operand].node);
                magnitude_literal && magnitude_literal->digits == "2147483648") {
                result.scalar = std::numeric_limits<std::int32_t>::min();
                return result;
            }
        }
        auto child = value(unary->operand);
        if (!child) return child;
        result.scalar = unary->op == h::UnaryOp::logical_not ? !truth(*child)
            : wrap(0u - static_cast<std::uint32_t>(child->scalar));
    } else if (const auto* binary = std::get_if<h::Binary>(&expr.node)) {
        if (binary->op == h::BinaryOp::logical_and || binary->op == h::BinaryOp::logical_or)
            return logical_value(id, *binary);
        auto left = value(binary->left);
        if (!left) return left;
        if (!charge.add(consteval_mode_ ? type_cells_[left->type] : 0)) {
            fault_origin_ = expr.source;
            return fail<MidValue>(MidExecutionError::memory_exhausted);
        }
        auto right = value(binary->right);
        if (!right) return right;
        const auto scalar = evaluate_scalar_binary(
            binary->op, left->scalar, right->scalar);
        if (!scalar) {
            fault_origin_ = expr.source;
            return fail<MidValue>(
                scalar.error() == ScalarArithmeticError::division_by_zero
                    ? MidExecutionError::division_by_zero
                    : MidExecutionError::invalid_ir);
        }
        result.scalar = *scalar;
    } else if (const auto* field = std::get_if<h::ExtractField>(&expr.node)) {
        auto base = value(field->base);
        if (!base) return base;
        if (!charge.add(consteval_mode_ ? type_cells_[base->type] : 0)) {
            fault_origin_ = expr.source;
            return fail<MidValue>(MidExecutionError::memory_exhausted);
        }
        const auto found = std::ranges::find_if(base->fields,
            [&](const auto& entry) { return entry.first == field->name; });
        if (found == base->fields.end()) return fail<MidValue>(MidExecutionError::invalid_ir);
        return found->second;
    } else if (const auto* index = std::get_if<h::CheckedIndex>(&expr.node)) {
        auto base = value(index->base);
        if (!base) return base;
        if (!charge.add(consteval_mode_ ? type_cells_[base->type] : 0)) {
            fault_origin_ = expr.source;
            return fail<MidValue>(MidExecutionError::memory_exhausted);
        }
        auto at = value(index->index);
        if (!at) return at;
        if (at->scalar < 0 || static_cast<std::size_t>(at->scalar) >= base->elements.size()) {
            fault_origin_ = expr.source;
            return fail<MidValue>(MidExecutionError::array_bounds);
        }
        return base->elements[static_cast<std::size_t>(at->scalar)];
    } else if (const auto* record = std::get_if<h::ConstructRecord>(&expr.node)) {
        for (const auto& record_field : record->fields) {
            auto child = value(record_field.value);
            if (!child) return child;
            result.fields.emplace_back(record_field.name, std::move(*child));
        }
    } else if (const auto* list = std::get_if<h::ConstructArrayList>(&expr.node)) {
        for (auto child_id : list->elements) {
            auto child = value(child_id);
            if (!child) return child;
            result.elements.push_back(std::move(*child));
        }
    } else if (const auto* repeat = std::get_if<h::ConstructArrayRepeat>(&expr.node)) {
        auto child = value(repeat->value);
        if (!child) return child;
        if (!charge.add(consteval_mode_ ? type_cells_[child->type] : 0)) {
            fault_origin_ = expr.source;
            return fail<MidValue>(MidExecutionError::memory_exhausted);
        }
        auto count = value(repeat->count);
        if (!count) return count;
        if (count->scalar <= 0) return fail<MidValue>(MidExecutionError::invalid_ir);
        result.elements.assign(static_cast<std::size_t>(count->scalar), *child);
    } else if (const auto* call = std::get_if<h::ConstevalCall>(&expr.node)) {
        if (!consteval_mode_) return fail<MidValue>(MidExecutionError::invalid_effect);
        const auto found = std::ranges::find_if(program_.typed.consteval_functions,
            [&](const h::ConstevalFunction& function) { return function.name == call->name; });
        if (found == program_.typed.consteval_functions.end())
            return fail<MidValue>(MidExecutionError::invalid_ir);
        std::vector<MidValue> arguments;
        for (auto id_argument : call->arguments) {
            auto argument = value(id_argument);
            if (!argument) return argument;
            if (!charge.add(type_cells_[argument->type])) {
                fault_origin_ = expr.source;
                return fail<MidValue>(MidExecutionError::memory_exhausted);
            }
            arguments.push_back(std::move(*argument));
        }
        fault_origin_ = expr.source;
        return invoke_consteval(static_cast<std::uint32_t>(
            found - program_.typed.consteval_functions.begin()), arguments);
    } else return fail<MidValue>(MidExecutionError::invalid_ir);
    return result;
}

MidExecutor::LocationResult MidExecutor::locate(h::PlaceId id) {
    if (id >= program_.typed.places.size()) return fail<Location>(MidExecutionError::invalid_ir);
    const auto& source = program_.typed.places[id];
    if (source.root >= storage_.size()) return fail<Location>(MidExecutionError::invalid_ir);
    Location location = source.root < borrowed_formals_.size() &&
        borrowed_formals_[source.root]
        ? *borrowed_formals_[source.root] : Location{source.root, {}};
    const MidValue* current = at(location);
    if (!current) return fail<Location>(MidExecutionError::invalid_ir);
    for (const auto& step : source.steps) {
        if (const auto* field = std::get_if<h::FieldStep>(&step)) {
            const auto found = std::ranges::find_if(current->fields,
                [&](const auto& entry) { return entry.first == field->name; });
            if (found == current->fields.end()) return fail<Location>(MidExecutionError::invalid_ir);
            location.path.push_back({field->name, -1, false});
            current = &found->second;
        } else {
            auto index = value(std::get<h::IndexStep>(step).index);
            if (!index) return fail<Location>(index.error());
            if (index->scalar < 0 || static_cast<std::size_t>(index->scalar) >= current->elements.size()) {
                fault_origin_ = std::get<h::IndexStep>(step).source;
                return fail<Location>(MidExecutionError::array_bounds);
            }
            location.path.push_back({{}, index->scalar, true});
            current = &current->elements[static_cast<std::size_t>(index->scalar)];
        }
    }
    return location;
}

const MidValue* MidExecutor::at(const Location& location) const {
    if (location.root >= storage_.size()) return nullptr;
    const MidValue* current = &storage_[location.root];
    for (const auto& step : location.path) {
        if (step.is_index) {
            if (step.index < 0 || static_cast<std::size_t>(step.index) >= current->elements.size())
                return nullptr;
            current = &current->elements[static_cast<std::size_t>(step.index)];
        } else {
            const auto found = std::ranges::find_if(current->fields,
                [&](const auto& entry) { return entry.first == step.field; });
            if (found == current->fields.end()) return nullptr;
            current = &found->second;
        }
    }
    return current;
}

MidExecutor::ValueResult MidExecutor::read(const Location& location) const {
    const MidValue* current = at(location);
    if (!current) return fail<MidValue>(MidExecutionError::invalid_ir);
    return *current;
}

MidExecutor::Status MidExecutor::write(const Location& location, MidValue assigned) {
    if (location.root >= storage_.size()) return fail<bool>(MidExecutionError::invalid_ir);
    MidValue* current = &storage_[location.root];
    for (const auto& step : location.path) {
        if (step.is_index) {
            if (step.index < 0 || static_cast<std::size_t>(step.index) >= current->elements.size())
                return fail<bool>(MidExecutionError::invalid_ir);
            current = &current->elements[static_cast<std::size_t>(step.index)];
        } else {
            const auto found = std::ranges::find_if(current->fields,
                [&](const auto& entry) { return entry.first == step.field; });
            if (found == current->fields.end()) return fail<bool>(MidExecutionError::invalid_ir);
            current = &found->second;
        }
    }
    if (current->type != assigned.type) return fail<bool>(MidExecutionError::invalid_ir);
    *current = std::move(assigned);
    return true;
}

bool MidExecutor::overlaps(const Location& left, const Location& right) noexcept {
    if (left.root != right.root) return false;
    for (std::size_t i = 0; i < std::min(left.path.size(), right.path.size()); ++i) {
        const auto& a = left.path[i];
        const auto& b = right.path[i];
        if (a.is_index != b.is_index || (a.is_index ? a.index != b.index : a.field != b.field)) return false;
    }
    return true;
}

MidExecutor::Status MidExecutor::execute_assignment(h::StmtId id) {
    if (id >= program_.typed.statements.size()) return fail<bool>(MidExecutionError::invalid_ir);
    const auto& statement = program_.typed.statements[id];
    const auto& plan = statement.evaluation;
    const auto value_limit = consteval_mode_ &&
        consteval_symbol_cells_ <= consteval_limits_.temporary_cells
        ? consteval_limits_.temporary_cells - consteval_symbol_cells_
        : std::uint64_t{0};
    TemporaryLease held{consteval_active_value_cells_, value_limit};
    const auto reserve = [&](const MidValue& value) {
        if (!consteval_mode_) return true;
        if (value.type >= type_cells_.size() || !held.add(type_cells_[value.type])) {
            fault_origin_ = statement.source;
            return false;
        }
        return true;
    };
    std::vector<Location> locations;
    for (auto target : plan.locate_targets_first) {
        auto frozen = locate(target);
        if (!frozen) return fail<bool>(frozen.error());
        locations.push_back(std::move(*frozen));
    }
    for (std::size_t i = 0; i < locations.size(); ++i)
        for (std::size_t j = i + 1; j < locations.size(); ++j)
            if (overlaps(locations[i], locations[j])) {
                fault_origin_ = statement.source;
                fault_target_a_ = program_.typed.places[plan.locate_targets_first[i]].source;
                fault_target_b_ = program_.typed.places[plan.locate_targets_first[j]].source;
                return fail<bool>(MidExecutionError::target_overlap);
            }
    MidValue old;
    if (plan.read_old_target_once) {
        if (locations.size() != 1) return fail<bool>(MidExecutionError::invalid_ir);
        auto snapshot = read(locations[0]);
        if (!snapshot) return fail<bool>(snapshot.error());
        if (!reserve(*snapshot)) return fail<bool>(MidExecutionError::memory_exhausted);
        old = std::move(*snapshot);
    }
    std::vector<MidValue> assigned;
    for (auto source : plan.evaluate_values_second) {
        auto rhs = value(source);
        if (!rhs) return fail<bool>(rhs.error());
        if (!reserve(*rhs)) return fail<bool>(MidExecutionError::memory_exhausted);
        assigned.push_back(std::move(*rhs));
    }
    if (const auto* assign = std::get_if<h::Assign>(&statement.node);
        assign && assign->op != h::AssignOp::replace) {
        if (assigned.size() != 1) return fail<bool>(MidExecutionError::invalid_ir);
        const auto x = static_cast<std::uint32_t>(old.scalar);
        const auto y = static_cast<std::uint32_t>(assigned[0].scalar);
        assigned[0].scalar = wrap(assign->op == h::AssignOp::add ? x + y : x - y);
    }
    if (const auto* unpack = std::get_if<h::Unpack>(&statement.node)) {
        if (assigned.size() != 1) return fail<bool>(MidExecutionError::invalid_ir);
        MidValue source = std::move(assigned[0]);
        assigned.clear();
        for (const auto& binding : unpack->bindings) {
            const auto found = std::ranges::find_if(source.fields,
                [&](const auto& field) { return field.first == binding.field; });
            if (found == source.fields.end()) return fail<bool>(MidExecutionError::invalid_ir);
            if (!reserve(found->second)) return fail<bool>(MidExecutionError::memory_exhausted);
            assigned.push_back(found->second);
        }
    }
    if (assigned.size() != locations.size()) return fail<bool>(MidExecutionError::invalid_ir);
    for (std::size_t i = 0; i < locations.size(); ++i) {
        auto status = write(locations[i], std::move(assigned[i]));
        if (!status) return status;
    }
    return true;
}

MidExecutor::Status MidExecutor::check_places(std::uint32_t id, domain::SourceSpan origin) {
    if (id >= program_.place_checks.size()) return fail<bool>(MidExecutionError::invalid_ir);
    const auto& check = program_.place_checks[id];
    if (check.places.empty() || check.places.size() != check.origins.size())
        return fail<bool>(MidExecutionError::invalid_ir);
    std::vector<Location> locations;
    locations.reserve(check.places.size());
    for (const auto place : check.places) {
        auto location = locate(place);
        if (!location) return fail<bool>(location.error());
        locations.push_back(std::move(*location));
    }
    for (std::size_t i = 0; i < locations.size(); ++i)
        for (std::size_t j = i + 1; j < locations.size(); ++j)
            if (overlaps(locations[i], locations[j])) {
                fault_origin_ = origin;
                fault_target_a_ = check.origins[i];
                fault_target_b_ = check.origins[j];
                return fail<bool>(MidExecutionError::target_overlap);
            }
    return true;
}

MidExecutor::Status MidExecutor::enter_block(
    h::BlockId id, std::optional<domain::scope::ScopeId> scope) {
    if (id >= program_.typed.blocks.size()) return fail<bool>(MidExecutionError::invalid_ir);
    const auto initialize = [&](h::SymbolId symbol,
                                std::optional<h::ExprId> initializer) -> Status {
        if (symbol >= storage_.size()) return fail<bool>(MidExecutionError::invalid_ir);
        auto initial = initializer ? value(*initializer) : zero(program_.typed.symbols[symbol].type);
        if (!initial) return fail<bool>(initial.error());
        storage_[symbol] = std::move(*initial);
        return true;
    };
    if (scope) {
        if (*scope >= program_.typed.scopes.size() ||
            program_.typed.scopes[*scope].block != id)
            return fail<bool>(MidExecutionError::invalid_ir);
        for (const auto& planned : program_.typed.scopes[*scope].initializations) {
            if (planned.omit_default_zero) continue;
            auto status = initialize(planned.symbol, planned.initializer);
            if (!status) return status;
        }
    } else for (const auto& declaration : program_.typed.blocks[id].declarations) {
        auto status = initialize(declaration.symbol, declaration.initializer);
        if (!status) return status;
    }
    return true;
}

MidExecutor::Status MidExecutor::initialize_globals() {
    storage_.reserve(program_.typed.symbols.size());
    for (const auto& symbol : program_.typed.symbols) {
        if (consteval_mode_ && symbol.kind != h::SymbolKind::constant &&
            !symbol.compile_time_only) {
            storage_.push_back(MidValue{symbol.type});
            continue;
        }
        auto initial = zero(symbol.type);
        if (!initial) return fail<bool>(initial.error());
        storage_.push_back(std::move(*initial));
    }
    for (std::size_t i = 0; i < program_.constants.size(); ++i)
        if (program_.constants[i]) {
            if (i >= storage_.size() ||
                storage_[i].type != program_.constants[i]->type)
                return fail<bool>(MidExecutionError::invalid_ir);
            storage_[i] = *program_.constants[i];
        }
    for (const auto& decl : program_.typed.globals) {
        if (decl.symbol >= storage_.size()) return fail<bool>(MidExecutionError::invalid_ir);
        if (consteval_mode_ && program_.typed.symbols[decl.symbol].kind != h::SymbolKind::constant)
            continue;
        if (decl.symbol < program_.constants.size() && program_.constants[decl.symbol]) {
            storage_[decl.symbol] = *program_.constants[decl.symbol];
            continue;
        }
        if (decl.initializer) {
            if (consteval_mode_ && std::holds_alternative<h::ConstevalCall>(
                    program_.typed.values[*decl.initializer].node)) continue;
            auto initial = value(*decl.initializer);
            if (!initial) return fail<bool>(initial.error());
            storage_[decl.symbol] = std::move(*initial);
        }
    }
    if (!consteval_mode_) pending_inputs_ = storage_;
    return true;
}

MidExecutor::Status MidExecutor::latch_inputs() {
    if (pending_inputs_.size() != storage_.size()) return fail<bool>(MidExecutionError::invalid_ir);
    std::vector<std::pair<std::size_t, MidValue>> staged;
    for (std::size_t i = 0; i < program_.typed.symbols.size(); ++i)
        if (program_.typed.symbols[i].kind == h::SymbolKind::input)
            staged.emplace_back(i, pending_inputs_[i]);
    for (auto& [index, value] : staged) storage_[index] = std::move(value);
    consumed_input_version_ = input_version_;
    return true;
}

MidExecutor::LoadResult MidExecutor::load(m::Program&& program) noexcept {
    try {
        for (std::size_t i = 0; i < program.typed.types.size(); ++i) {
            const auto& type = program.typed.types[i];
            if (type.kind == h::TypeKind::array && type.element >= i)
                return fail<MidExecutor>(MidExecutionError::invalid_ir);
            if (type.kind == h::TypeKind::record)
                for (const auto& field : type.fields)
                    if (field.type >= i) return fail<MidExecutor>(MidExecutionError::invalid_ir);
        }
        MidExecutor result{std::move(program)};
        auto status = result.initialize_globals();
        if (!status) return fail<MidExecutor>(status.error());
        result.borrowed_formals_.resize(result.storage_.size());
        return std::move(result);
    } catch (const std::bad_alloc&) { return fail<MidExecutor>(MidExecutionError::out_of_memory); }
      catch (...) { return fail<MidExecutor>(MidExecutionError::internal_error); }
}

MidExecutor::CompileTimeResult MidExecutor::evaluate_consteval(
    const m::Program& program, std::uint32_t function, const std::vector<MidValue>& arguments,
    MidConstevalLimits limits) noexcept {
    return evaluate_entry(program, function, std::nullopt, arguments, limits);
}

MidExecutor::CompileTimeResult MidExecutor::evaluate_consteval_expression(
    const m::Program& program, h::ExprId expression, MidConstevalLimits limits) noexcept {
    return evaluate_entry(program, std::nullopt, expression, {}, limits);
}

MidExecutor::CompileTimeResult MidExecutor::evaluate_entry(
    const m::Program& program, std::optional<std::uint32_t> function,
    std::optional<h::ExprId> expression, const std::vector<MidValue>& arguments,
    MidConstevalLimits limits) noexcept {
    const auto origin = function && *function < program.typed.consteval_functions.size()
        ? program.typed.consteval_functions[*function].source
        : expression && *expression < program.typed.values.size()
            ? program.typed.values[*expression].source : domain::SourceSpan{};
    const auto failure = [](MidExecutionError reason, domain::SourceSpan source) -> CompileTimeResult {
        return MidConstevalFailure{reason, source};
    };
    try {
        if (!MidVerifier::verify(program)) return failure(MidExecutionError::invalid_ir, origin);
        std::vector<std::uint64_t> sizes(program.typed.types.size(), 1);
        for (std::size_t i = 0; i < program.typed.types.size(); ++i) {
            const auto& type = program.typed.types[i];
            if (type.kind == h::TypeKind::array) {
                if (type.element >= i || type.length == 0 ||
                    sizes[type.element] > std::numeric_limits<std::uint64_t>::max() / type.length)
                    return failure(MidExecutionError::invalid_ir, origin);
                sizes[i] = sizes[type.element] * type.length;
            } else if (type.kind == h::TypeKind::record) {
                sizes[i] = 0;
                for (const auto& field : type.fields) {
                    if (field.type >= i ||
                        sizes[field.type] > std::numeric_limits<std::uint64_t>::max() - sizes[i])
                        return failure(MidExecutionError::invalid_ir, origin);
                    sizes[i] += sizes[field.type];
                }
            }
        }
        std::uint64_t total = 0;
        for (const auto& symbol : program.typed.symbols) {
            if (symbol.kind != h::SymbolKind::constant && !symbol.compile_time_only) continue;
            if (symbol.type >= sizes.size()) return failure(MidExecutionError::invalid_ir, origin);
            if (sizes[symbol.type] > limits.aggregate_cells)
                return failure(MidExecutionError::aggregate_limit_exhausted, symbol.source);
            if (total > limits.temporary_cells ||
                sizes[symbol.type] > limits.temporary_cells - total)
                return failure(MidExecutionError::memory_exhausted, symbol.source);
            total += sizes[symbol.type];
        }
        MidExecutor evaluator{m::Program(program)};
        evaluator.consteval_mode_ = true;
        evaluator.consteval_limits_ = limits;
        evaluator.consteval_fuel_ = limits.fuel;
        evaluator.consteval_symbol_cells_ = total;
        evaluator.type_cells_ = std::move(sizes);
        auto initialized = evaluator.initialize_globals();
        if (!initialized) return failure(initialized.error(), evaluator.fault_origin_);
        auto result = function ? evaluator.invoke_consteval(*function, arguments)
                               : expression ? evaluator.value(*expression)
                                            : fail<MidValue>(MidExecutionError::invalid_ir);
        if (!result) {
            const auto source = evaluator.fault_origin_.end > evaluator.fault_origin_.begin
                ? evaluator.fault_origin_ : origin;
            return failure(result.error(), source);
        }
        return std::move(*result);
    } catch (const std::bad_alloc&) { return failure(MidExecutionError::out_of_memory, origin); }
      catch (...) { return failure(MidExecutionError::internal_error, origin); }
}

jh::meta::expected<bool, MidExecutionError> MidExecutor::reset() noexcept {
    try {
        auto copy = program_;
        MidExecutor fresh{std::move(copy)};
        auto initialized = fresh.initialize_globals();
        if (!initialized) return fail<bool>(initialized.error());
        fresh.borrowed_formals_.resize(fresh.storage_.size());
        *this = std::move(fresh);
        return true;
    } catch (const std::bad_alloc&) { return fail<bool>(MidExecutionError::out_of_memory); }
      catch (...) { return fail<bool>(MidExecutionError::internal_error); }
}

jh::meta::expected<bool, MidExecutionError>
MidExecutor::submit_input(h::SymbolId symbol, MidValue incoming) noexcept {
    try {
        return submit_inputs({{symbol, std::move(incoming)}});
    } catch (const std::bad_alloc&) { return fail<bool>(MidExecutionError::out_of_memory); }
      catch (...) { return fail<bool>(MidExecutionError::internal_error); }
}

jh::meta::expected<bool, MidExecutionError>
MidExecutor::submit_inputs(const std::vector<std::pair<h::SymbolId, MidValue>>& inputs) noexcept {
    try {
        auto staged = pending_inputs_;
        std::vector<h::SymbolId> seen;
        for (const auto& [symbol, incoming] : inputs) {
            if (symbol >= storage_.size() || program_.typed.symbols[symbol].kind != h::SymbolKind::input ||
                incoming.type != program_.typed.symbols[symbol].type ||
                std::find(seen.begin(), seen.end(), symbol) != seen.end())
                return fail<bool>(MidExecutionError::invalid_ir);
            seen.push_back(symbol);
            staged[symbol] = incoming;
        }
        pending_inputs_.swap(staged);
        ++input_version_;
        return true;
    } catch (const std::bad_alloc&) { return fail<bool>(MidExecutionError::out_of_memory); }
      catch (...) { return fail<bool>(MidExecutionError::internal_error); }
}

MidExecutor::RunResult MidExecutor::run(std::uint64_t budget) noexcept {
    if (trap_) return fail<MidExecutionState>(trap_->reason);
    if (halted_) return MidExecutionState::halted;
    if (budget == 0) return MidExecutionState::budget_exhausted;
    auto result = run_once(budget);
    if (!result && (result.error() == MidExecutionError::division_by_zero ||
                    result.error() == MidExecutionError::array_bounds ||
                    result.error() == MidExecutionError::target_overlap ||
                    result.error() == MidExecutionError::explicit_trap)) {
        try {
            MidTrapInfo frozen{result.error(), fault_origin_, fault_target_a_, fault_target_b_};
            frozen.call_chain.reserve(calls_.size() + 1);
            frozen.call_chain.push_back({std::nullopt, {}});
            for (const auto& frame : calls_) {
                if (frame.callee >= program_.typed.procedures.size())
                    return fail<MidExecutionState>(MidExecutionError::invalid_ir);
                const auto source = program_.typed.procedures[frame.callee].source_procedure;
                if (source) frozen.call_chain.push_back({source, frame.call_origin});
            }
            trap_ = std::move(frozen);
        } catch (const std::bad_alloc&) {
            return fail<MidExecutionState>(MidExecutionError::out_of_memory);
        } catch (...) {
            return fail<MidExecutionState>(MidExecutionError::internal_error);
        }
    }
    return result;
}

MidExecutor::RunResult MidExecutor::run_once(std::uint64_t budget) noexcept {
    try {
        if (halted_) return MidExecutionState::halted;
        if (!started_ || latch_on_resume_) {
            if (input_version_ != consumed_input_version_) {
                auto latched = latch_inputs();
                if (!latched) return fail<MidExecutionState>(latched.error());
            }
            started_ = true;
            latch_on_resume_ = false;
        }
        for (std::uint64_t steps = 0; steps < budget; ++steps) {
            auto outcome = execute_one();
            if (!outcome) return fail<MidExecutionState>(outcome.error());
            switch (*outcome) {
            case StepOutcome::running: break;
            case StepOutcome::halted: return MidExecutionState::halted;
            case StepOutcome::presented: return MidExecutionState::presented;
            case StepOutcome::yielded: return MidExecutionState::yielded;
            case StepOutcome::waiting_input: return MidExecutionState::waiting_input;
            case StepOutcome::returned_value: return fail<MidExecutionState>(MidExecutionError::invalid_ir);
            }
        }
        return MidExecutionState::budget_exhausted;
    } catch (const std::bad_alloc&) { return fail<MidExecutionState>(MidExecutionError::out_of_memory); }
      catch (...) { return fail<MidExecutionState>(MidExecutionError::internal_error); }
}

jh::meta::expected<MidExecutor::StepOutcome, MidExecutionError> MidExecutor::execute_one() {
    const auto& instructions = consteval_mode_ ? program_.consteval_code : program_.code;
    if (pc_ >= instructions.size()) return fail<StepOutcome>(MidExecutionError::invalid_ir);
    if (consteval_mode_) {
        if (consteval_fuel_ == 0) {
            fault_origin_ = instructions[pc_].origin;
            return fail<StepOutcome>(MidExecutionError::fuel_exhausted);
        }
        --consteval_fuel_;
    }
    const auto ins = instructions[pc_];
    switch (ins.op) {
    case m::Op::enter_block: {
        const auto& scopes = consteval_mode_ ? program_.consteval_code_scopes
                                             : program_.code_scopes;
        if (pc_ >= scopes.size()) return fail<StepOutcome>(MidExecutionError::invalid_ir);
        auto status = enter_block(ins.operand, scopes[pc_]);
        if (!status) return fail<StepOutcome>(status.error());
        ++pc_;
        return StepOutcome::running;
    }
    case m::Op::execute_assignment: {
        auto status = execute_assignment(ins.operand);
        if (!status) return fail<StepOutcome>(status.error());
        ++pc_;
        return StepOutcome::running;
    }
    case m::Op::check_places: {
        if (const auto status = check_places(ins.operand, ins.origin); !status)
            return fail<StepOutcome>(status.error());
        ++pc_;
        return StepOutcome::running;
    }
    case m::Op::call: {
        if (consteval_mode_) return fail<StepOutcome>(MidExecutionError::invalid_effect);
        if (ins.operand >= program_.typed.statements.size())
            return fail<StepOutcome>(MidExecutionError::invalid_ir);
        const auto* call = std::get_if<h::Call>(&program_.typed.statements[ins.operand].node);
        if (!call || call->procedure >= program_.procedure_entry.size())
            return fail<StepOutcome>(MidExecutionError::invalid_ir);
        const auto& params = program_.typed.procedures[call->procedure].parameters;
        if (!call->arguments.empty() || params.size() != call->bindings.size())
            return fail<StepOutcome>(MidExecutionError::invalid_ir);
        std::vector<std::variant<MidValue, Location>> captured;
        captured.reserve(params.size());
        for (const auto& binding : call->bindings) {
            if (const auto* snapshot = std::get_if<h::SnapshotArgument>(&binding)) {
                auto value_at_call = value(snapshot->value);
                if (!value_at_call) return fail<StepOutcome>(value_at_call.error());
                captured.emplace_back(std::move(*value_at_call));
            } else {
                auto location = locate(std::get<h::BorrowArgument>(binding).source);
                if (!location) return fail<StepOutcome>(location.error());
                captured.emplace_back(std::move(*location));
            }
        }
        for (std::size_t i = 0; i < params.size(); ++i) {
            if (params[i] >= storage_.size() || params[i] >= borrowed_formals_.size())
                return fail<StepOutcome>(MidExecutionError::invalid_ir);
            if (auto* snapshot = std::get_if<MidValue>(&captured[i])) {
                borrowed_formals_[params[i]].reset();
                storage_[params[i]] = std::move(*snapshot);
            } else borrowed_formals_[params[i]] = std::get<Location>(std::move(captured[i]));
        }
        calls_.push_back({pc_ + 1, call->procedure, ins.origin});
        pc_ = program_.procedure_entry[call->procedure];
        return StepOutcome::running;
    }
    case m::Op::branch_false: {
        auto condition = value(ins.operand);
        if (!condition) return fail<StepOutcome>(condition.error());
        pc_ = truth(*condition) ? pc_ + 1 : ins.target;
        return StepOutcome::running;
    }
    case m::Op::jump: pc_ = ins.target; return StepOutcome::running;
    case m::Op::return_void:
        if (consteval_mode_) return fail<StepOutcome>(MidExecutionError::invalid_effect);
        if (calls_.empty()) return fail<StepOutcome>(MidExecutionError::invalid_ir);
        for (const auto parameter :
             program_.typed.procedures[calls_.back().callee].parameters)
            if (parameter < borrowed_formals_.size()) borrowed_formals_[parameter].reset();
        pc_ = calls_.back().return_pc;
        calls_.pop_back();
        return StepOutcome::running;
    case m::Op::return_value: {
        if (!consteval_mode_) return fail<StepOutcome>(MidExecutionError::invalid_ir);
        auto result = value(ins.operand);
        if (!result) return fail<StepOutcome>(result.error());
        consteval_return_ = std::move(*result);
        return StepOutcome::returned_value;
    }
    case m::Op::missing_return:
        fault_origin_ = ins.origin;
        return fail<StepOutcome>(consteval_mode_ ? MidExecutionError::missing_return
                                                : MidExecutionError::invalid_ir);
    case m::Op::halt:
        if (consteval_mode_) return fail<StepOutcome>(MidExecutionError::invalid_effect);
        halted_ = true;
        return StepOutcome::halted;
    case m::Op::trap:
        if (consteval_mode_) return fail<StepOutcome>(MidExecutionError::invalid_effect);
        fault_origin_ = ins.origin;
        return fail<StepOutcome>(MidExecutionError::explicit_trap);
    case m::Op::present:
        if (consteval_mode_) return fail<StepOutcome>(MidExecutionError::invalid_effect);
        snapshot_.outputs.clear();
        for (std::size_t i = 0; i < program_.typed.symbols.size(); ++i)
            if (program_.typed.symbols[i].kind == h::SymbolKind::output)
                snapshot_.outputs.emplace_back(program_.typed.symbols[i].name, storage_[i]);
        ++pc_;
        latch_on_resume_ = true;
        return StepOutcome::presented;
    case m::Op::yield:
        if (consteval_mode_) return fail<StepOutcome>(MidExecutionError::invalid_effect);
        ++pc_;
        return StepOutcome::yielded;
    case m::Op::wait_input:
        if (consteval_mode_) return fail<StepOutcome>(MidExecutionError::invalid_effect);
        if (input_version_ == consumed_input_version_) return StepOutcome::waiting_input;
        if (auto latched = latch_inputs(); !latched) return fail<StepOutcome>(latched.error());
        ++pc_;
        return StepOutcome::running;
    }
    return fail<StepOutcome>(MidExecutionError::invalid_ir);
}

MidExecutor::ValueResult MidExecutor::invoke_consteval(
    std::uint32_t function, const std::vector<MidValue>& arguments) {
    if (!consteval_mode_ || function >= program_.typed.consteval_functions.size() ||
        function >= program_.consteval_entry.size())
        return fail<MidValue>(MidExecutionError::invalid_ir);
    if (consteval_calls_.size() >= consteval_limits_.call_depth) {
        return fail<MidValue>(MidExecutionError::call_depth_exhausted);
    }
    if (std::find(consteval_calls_.begin(), consteval_calls_.end(), function) != consteval_calls_.end()) {
        return fail<MidValue>(MidExecutionError::recursive_call);
    }
    const auto& definition = program_.typed.consteval_functions[function];
    if (definition.result >= type_cells_.size() ||
        type_cells_[definition.result] > consteval_limits_.aggregate_cells)
        return fail<MidValue>(MidExecutionError::aggregate_limit_exhausted);
    if (arguments.size() != definition.parameters.size())
        return fail<MidValue>(MidExecutionError::invalid_ir);
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const auto symbol = definition.parameters[i];
        if (symbol >= storage_.size() || arguments[i].type != program_.typed.symbols[symbol].type)
            return fail<MidValue>(MidExecutionError::invalid_ir);
        storage_[symbol] = arguments[i];
    }
    const auto saved_pc = pc_;
    auto saved_result = std::move(consteval_return_);
    consteval_return_.reset();
    consteval_calls_.push_back(function);
    struct CallScope {
        std::uint32_t& pc;
        std::uint32_t previous_pc;
        std::optional<MidValue>& returned;
        std::optional<MidValue> previous_result;
        std::vector<std::uint32_t>& calls;
        ~CallScope() {
            pc = previous_pc;
            returned = std::move(previous_result);
            calls.pop_back();
        }
    } scope{pc_, saved_pc, consteval_return_, std::move(saved_result), consteval_calls_};
    pc_ = program_.consteval_entry[function];
    for (;;) {
        auto step = execute_one();
        if (!step) return fail<MidValue>(step.error());
        if (*step == StepOutcome::returned_value) {
            if (!consteval_return_ || consteval_return_->type != definition.result)
                return fail<MidValue>(MidExecutionError::invalid_ir);
            return std::move(*consteval_return_);
        }
        if (*step != StepOutcome::running) return fail<MidValue>(MidExecutionError::invalid_effect);
    }
}

} // namespace facio::compiler::implementations
