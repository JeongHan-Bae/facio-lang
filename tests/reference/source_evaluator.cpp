#include "source_evaluator.hpp"

#include <algorithm>
#include <charconv>
#include <limits>
#include <new>
#include <ranges>

namespace subleq::tests::reference {
namespace {
template<class T> jh::meta::expected<T, Error> fail(Error error) { return jh::meta::unexpected{error}; }
std::int32_t i32(std::int64_t number) noexcept {
    const auto bits = static_cast<std::uint32_t>(static_cast<std::uint64_t>(number));
    return bits <= static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max())
        ? static_cast<std::int32_t>(bits)
        : static_cast<std::int32_t>(static_cast<std::int64_t>(bits) - (std::int64_t{1} << 32));
}
bool truth(const Value& value) noexcept { return value.scalar != 0; }
}

SourceEvaluator::ValueResult SourceEvaluator::zero(sem::TypeId id) const {
    if (id >= program_.types.size()) return fail<Value>(Error::invalid_program);
    const auto& type = program_.types[id];
    Value result{id};
    if (type.kind == sem::TypeKind::record) {
        for (const auto& field : type.fields) {
            auto child = zero(field.type);
            if (!child) return child;
            result.fields.emplace_back(field.name, std::move(*child));
        }
    } else if (type.kind == sem::TypeKind::array) {
        for (std::uint32_t i = 0; i < type.length; ++i) {
            auto child = zero(type.element);
            if (!child) return child;
            result.elements.push_back(std::move(*child));
        }
    }
    return result;
}

SourceEvaluator::ValueResult SourceEvaluator::expression(ast::ExprId id) const {
    if (id.value >= program_.syntax.expressions.size() || !program_.expressions[id])
        return fail<Value>(Error::invalid_program);
    const auto& source = program_.syntax.expressions[id];
    Value result{program_.expressions[id]->type};
    if (const auto* literal = std::get_if<ast::IntLiteral>(&source.node)) {
        std::uint64_t number = 0;
        const auto [end, error] = std::from_chars(literal->digits.data(),
            literal->digits.data() + literal->digits.size(), number);
        if (error != std::errc{} || end != literal->digits.data() + literal->digits.size() ||
            number > static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max()))
            return fail<Value>(Error::invalid_program);
        result.scalar = static_cast<std::int32_t>(number);
    } else if (const auto* literal = std::get_if<ast::BoolLiteral>(&source.node)) {
        result.scalar = literal->value;
    } else if (std::holds_alternative<ast::Name>(source.node)) {
        const auto binding = program_.expressions[id]->binding;
        if (!binding || *binding >= storage_.size()) return fail<Value>(Error::invalid_program);
        return storage_[*binding];
    } else if (const auto* grouped = std::get_if<ast::Grouped>(&source.node)) {
        return expression(grouped->inner);
    } else if (const auto* unary = std::get_if<ast::Unary>(&source.node)) {
        if (unary->operand.value >= program_.syntax.expressions.size()) return fail<Value>(Error::invalid_program);
        if (unary->op == ast::UnaryOp::negate) {
            if (const auto* literal = std::get_if<ast::IntLiteral>(&program_.syntax.expressions[unary->operand].node);
                literal && literal->digits == "2147483648") {
                result.scalar = std::numeric_limits<std::int32_t>::min();
                return result;
            }
        }
        auto child = expression(unary->operand);
        if (!child) return child;
        result.scalar = unary->op == ast::UnaryOp::logical_not ? !truth(*child)
            : i32(-static_cast<std::int64_t>(child->scalar));
    } else if (const auto* binary = std::get_if<ast::Binary>(&source.node)) {
        auto left = expression(binary->left);
        if (!left) return left;
        if (binary->op == ast::BinaryOp::logical_and && !truth(*left)) {
            result.scalar = 0; return result;
        }
        if (binary->op == ast::BinaryOp::logical_or && truth(*left)) {
            result.scalar = 1; return result;
        }
        auto right = expression(binary->right);
        if (!right) return right;
        const std::int64_t x = left->scalar, y = right->scalar;
        switch (binary->op) {
        case ast::BinaryOp::add: result.scalar = i32(x + y); break;
        case ast::BinaryOp::subtract: result.scalar = i32(x - y); break;
        case ast::BinaryOp::multiply: result.scalar = i32(x * y); break;
        case ast::BinaryOp::divide:
            if (y == 0) { fault_source_ = source.source; return fail<Value>(Error::divide_by_zero); }
            result.scalar = i32(x / y); break;
        case ast::BinaryOp::modulo:
            if (y == 0) { fault_source_ = source.source; return fail<Value>(Error::divide_by_zero); }
            result.scalar = i32(x % y); break;
        case ast::BinaryOp::less: result.scalar = x < y; break;
        case ast::BinaryOp::less_equal: result.scalar = x <= y; break;
        case ast::BinaryOp::greater: result.scalar = x > y; break;
        case ast::BinaryOp::greater_equal: result.scalar = x >= y; break;
        case ast::BinaryOp::equal: result.scalar = x == y; break;
        case ast::BinaryOp::not_equal: result.scalar = x != y; break;
        case ast::BinaryOp::logical_and:
        case ast::BinaryOp::logical_or:
            result.scalar = truth(*right); break;
        }
    } else if (const auto* field = std::get_if<ast::FieldAccess>(&source.node)) {
        auto base = expression(field->base);
        if (!base) return base;
        const auto found = std::ranges::find_if(base->fields,
            [&](const auto& entry) { return entry.first == field->field; });
        if (found == base->fields.end()) return fail<Value>(Error::invalid_program);
        return found->second;
    } else if (const auto* index = std::get_if<ast::IndexAccess>(&source.node)) {
        auto base = expression(index->base);
        if (!base) return base;
        auto at = expression(index->index);
        if (!at) return at;
        if (at->scalar < 0 || static_cast<std::size_t>(at->scalar) >= base->elements.size()) {
            fault_source_ = source.source;
            return fail<Value>(Error::bounds);
        }
        return base->elements[static_cast<std::size_t>(at->scalar)];
    } else if (const auto* record = std::get_if<ast::RecordLiteral>(&source.node)) {
        for (const auto& field : record->fields) {
            auto child = expression(field.value);
            if (!child) return child;
            result.fields.emplace_back(field.name, std::move(*child));
        }
    } else if (const auto* list = std::get_if<ast::ArrayList>(&source.node)) {
        for (auto child_id : list->elements) {
            auto child = expression(child_id);
            if (!child) return child;
            result.elements.push_back(std::move(*child));
        }
    } else if (const auto* repeated = std::get_if<ast::ArrayRepeat>(&source.node)) {
        auto child = expression(repeated->value);
        if (!child) return child;
        auto count = expression(repeated->count);
        if (!count || count->scalar <= 0) return fail<Value>(Error::invalid_program);
        result.elements.assign(static_cast<std::size_t>(count->scalar), *child);
    }
    return result;
}

SourceEvaluator::LocationResult SourceEvaluator::location(ast::PlaceId id) const {
    if (id.value >= program_.syntax.places.size() || !program_.places[id])
        return fail<Location>(Error::invalid_program);
    const auto& syntax = program_.syntax.places[id];
    const auto root = program_.places[id]->root;
    if (root >= storage_.size()) return fail<Location>(Error::invalid_program);
    Location result{root, {}};
    const Value* current = &storage_[root];
    for (const auto& part : syntax.steps) {
        if (const auto* field = std::get_if<ast::FieldStep>(&part)) {
            const auto found = std::ranges::find_if(current->fields,
                [&](const auto& entry) { return entry.first == field->name; });
            if (found == current->fields.end()) return fail<Location>(Error::invalid_program);
            result.path.push_back({field->name, -1, false});
            current = &found->second;
        } else {
            const auto& index_step = std::get<ast::IndexStep>(part);
            auto index = expression(index_step.index);
            if (!index) return fail<Location>(index.error());
            if (index->scalar < 0 || static_cast<std::size_t>(index->scalar) >= current->elements.size()) {
                fault_source_ = index_step.source;
                return fail<Location>(Error::bounds);
            }
            result.path.push_back({{}, index->scalar, true});
            current = &current->elements[static_cast<std::size_t>(index->scalar)];
        }
    }
    return result;
}

SourceEvaluator::ValueResult SourceEvaluator::read(const Location& place) const {
    if (place.root >= storage_.size()) return fail<Value>(Error::invalid_program);
    const Value* current = &storage_[place.root];
    for (const auto& part : place.path) {
        if (part.is_index) {
            if (part.index < 0 || static_cast<std::size_t>(part.index) >= current->elements.size())
                return fail<Value>(Error::invalid_program);
            current = &current->elements[static_cast<std::size_t>(part.index)];
        } else {
            const auto found = std::ranges::find_if(current->fields,
                [&](const auto& entry) { return entry.first == part.field; });
            if (found == current->fields.end()) return fail<Value>(Error::invalid_program);
            current = &found->second;
        }
    }
    return *current;
}

SourceEvaluator::Status SourceEvaluator::write(const Location& place, Value replacement) {
    if (place.root >= storage_.size()) return fail<bool>(Error::invalid_program);
    Value* current = &storage_[place.root];
    for (const auto& part : place.path) {
        if (part.is_index) {
            if (part.index < 0 || static_cast<std::size_t>(part.index) >= current->elements.size())
                return fail<bool>(Error::invalid_program);
            current = &current->elements[static_cast<std::size_t>(part.index)];
        } else {
            const auto found = std::ranges::find_if(current->fields,
                [&](const auto& entry) { return entry.first == part.field; });
            if (found == current->fields.end()) return fail<bool>(Error::invalid_program);
            current = &found->second;
        }
    }
    if (current->type != replacement.type) return fail<bool>(Error::invalid_program);
    *current = std::move(replacement);
    return true;
}

bool SourceEvaluator::overlaps(const Location& left, const Location& right) noexcept {
    if (left.root != right.root) return false;
    for (std::size_t i = 0; i < std::min(left.path.size(), right.path.size()); ++i) {
        const auto& x = left.path[i];
        const auto& y = right.path[i];
        if (x.is_index != y.is_index || (x.is_index ? x.index != y.index : x.field != y.field))
            return false;
    }
    return true;
}

SourceEvaluator::Status SourceEvaluator::assign(const ast::Statement& statement) {
    std::vector<ast::PlaceId> targets;
    std::vector<ast::ExprId> sources;
    const auto* single = std::get_if<ast::Assignment>(&statement.node);
    const auto* parallel = std::get_if<ast::ParallelAssignment>(&statement.node);
    const auto* unpack = std::get_if<ast::Unpack>(&statement.node);
    if (single) { targets.push_back(single->target); sources.push_back(single->value); }
    else if (parallel) { targets = parallel->targets; sources = parallel->values; }
    else if (unpack) {
        for (const auto& binding : unpack->bindings) targets.push_back(binding.target);
        sources.push_back(unpack->value);
    } else return fail<bool>(Error::invalid_program);
    std::vector<Location> frozen;
    for (auto target : targets) {
        auto place = location(target);
        if (!place) return fail<bool>(place.error());
        frozen.push_back(std::move(*place));
    }
    for (std::size_t i = 0; i < frozen.size(); ++i)
        for (std::size_t j = i + 1; j < frozen.size(); ++j)
            if (overlaps(frozen[i], frozen[j])) {
                fault_source_ = statement.source;
                return fail<bool>(Error::overlap);
            }
    Value old;
    if (single && single->op != ast::AssignOp::replace) {
        auto prior = read(frozen[0]);
        if (!prior) return fail<bool>(prior.error());
        old = std::move(*prior);
    }
    std::vector<Value> prepared;
    for (auto source : sources) {
        auto result = expression(source);
        if (!result) return fail<bool>(result.error());
        prepared.push_back(std::move(*result));
    }
    if (single && single->op != ast::AssignOp::replace) {
        if (prepared.size() != 1) return fail<bool>(Error::invalid_program);
        const std::int64_t x = old.scalar, y = prepared[0].scalar;
        prepared[0].scalar = i32(single->op == ast::AssignOp::add ? x + y : x - y);
    }
    if (unpack) {
        if (prepared.size() != 1) return fail<bool>(Error::invalid_program);
        Value original = std::move(prepared[0]);
        prepared.clear();
        for (const auto& binding : unpack->bindings) {
            const auto found = std::ranges::find_if(original.fields,
                [&](const auto& entry) { return entry.first == binding.field; });
            if (found == original.fields.end()) return fail<bool>(Error::invalid_program);
            prepared.push_back(found->second);
        }
    }
    if (prepared.size() != frozen.size()) return fail<bool>(Error::invalid_program);
    for (std::size_t i = 0; i < frozen.size(); ++i) {
        auto status = write(frozen[i], std::move(prepared[i]));
        if (!status) return status;
    }
    return true;
}

void SourceEvaluator::push_block(ast::BlockId id) {
    const auto& block = program_.syntax.blocks[id];
    for (const auto statement : block.statements | std::views::reverse)
        actions_.push_back({ActionKind::statement, statement.value});
    actions_.push_back({ActionKind::enter_block, id.value});
}

SourceEvaluator::Status SourceEvaluator::enter_block(ast::BlockId id) {
    if (id.value >= program_.syntax.blocks.size()) return fail<bool>(Error::invalid_program);
    const auto& block = program_.syntax.blocks[id];
    for (const auto& declaration : block.declarations) {
        std::string name;
        facio::compiler::domain::SourceSpan span{};
        std::optional<ast::ExprId> initializer;
        if (const auto* variable = std::get_if<ast::VariableDecl>(&declaration)) {
            name = variable->name; span = variable->source; initializer = variable->initializer;
        } else {
            const auto& constant = std::get<ast::ConstantDecl>(declaration);
            name = constant.name; span = constant.source; initializer = constant.value;
        }
        auto found = std::ranges::find_if(program_.symbols,
            [&](const sem::Symbol& symbol) {
                return symbol.name == name && symbol.source.begin == span.begin &&
                       symbol.source.end == span.end;
            });
        if (found == program_.symbols.end()) return fail<bool>(Error::invalid_program);
        const auto id_number = static_cast<std::size_t>(found - program_.symbols.begin());
        auto fresh = initializer ? expression(*initializer) : zero(found->type);
        if (!fresh) return fail<bool>(fresh.error());
        storage_[id_number] = std::move(*fresh);
    }
    return true;
}

SourceEvaluator::Status SourceEvaluator::initialize_globals() {
    for (const auto& symbol : program_.symbols) {
        auto fresh = zero(symbol.type);
        if (!fresh) return fail<bool>(fresh.error());
        storage_.push_back(std::move(*fresh));
    }
    for (const auto& item : program_.syntax.globals) {
        std::string name;
        facio::compiler::domain::SourceSpan span{};
        std::optional<ast::ExprId> initializer;
        if (const auto* variable = std::get_if<ast::VariableDecl>(&item)) {
            name = variable->name; span = variable->source; initializer = variable->initializer;
        } else if (const auto* constant = std::get_if<ast::ConstantDecl>(&item)) {
            name = constant->name; span = constant->source; initializer = constant->value;
        } else continue;
        if (!initializer) continue;
        auto found = std::ranges::find_if(program_.symbols,
            [&](const sem::Symbol& symbol) {
                return symbol.name == name && symbol.source.begin == span.begin &&
                       symbol.source.end == span.end;
            });
        if (found == program_.symbols.end()) return fail<bool>(Error::invalid_program);
        auto fresh = expression(*initializer);
        if (!fresh) return fail<bool>(fresh.error());
        storage_[static_cast<std::size_t>(found - program_.symbols.begin())] = std::move(*fresh);
    }
    pending_inputs_ = storage_;
    return true;
}

SourceEvaluator::Status SourceEvaluator::latch_inputs() {
    if (pending_inputs_.size() != storage_.size()) return fail<bool>(Error::invalid_program);
    std::vector<std::pair<std::size_t, Value>> staged;
    for (std::size_t i = 0; i < program_.symbols.size(); ++i)
        if (program_.symbols[i].kind == sem::SymbolKind::input)
            staged.emplace_back(i, pending_inputs_[i]);
    for (auto& [index, value] : staged) storage_[index] = std::move(value);
    latched_version_ = input_version_;
    return true;
}

SourceEvaluator::LoadResult SourceEvaluator::load(sem::Program&& source) noexcept {
    try {
        SourceEvaluator result{std::move(source)};
        auto initialized = result.initialize_globals();
        if (!initialized) return fail<SourceEvaluator>(initialized.error());
        result.actions_.push_back({ActionKind::end_program, 0});
        for (const auto statement : result.program_.syntax.entry | std::views::reverse)
            result.actions_.push_back({ActionKind::statement, statement.value});
        return std::move(result);
    } catch (const std::bad_alloc&) { return fail<SourceEvaluator>(Error::resource_error); }
      catch (...) { return fail<SourceEvaluator>(Error::invalid_program); }
}

jh::meta::expected<bool, Error>
SourceEvaluator::submit_inputs(const std::vector<std::pair<sem::SymbolId, Value>>& input) noexcept {
    try {
        auto staged = pending_inputs_;
        std::vector<sem::SymbolId> seen;
        for (const auto& [id, value] : input) {
            if (id >= storage_.size() || program_.symbols[id].kind != sem::SymbolKind::input ||
                value.type != program_.symbols[id].type ||
                std::find(seen.begin(), seen.end(), id) != seen.end())
                return fail<bool>(Error::invalid_program);
            seen.push_back(id);
            staged[id] = value;
        }
        pending_inputs_.swap(staged);
        ++input_version_;
        return true;
    } catch (const std::bad_alloc&) { return fail<bool>(Error::resource_error); }
      catch (...) { return fail<bool>(Error::invalid_program); }
}

SourceEvaluator::RunResult SourceEvaluator::run(std::uint64_t budget) noexcept {
    if (trap_) return fail<State>(trap_->reason);
    if (halted_) return State::halted;
    if (budget == 0) return State::budget_exhausted;
    try {
        if (!started_ || resume_after_present_) {
            if (input_version_ != latched_version_) {
                auto latched = latch_inputs();
                if (!latched) return fail<State>(latched.error());
            }
            started_ = true;
            resume_after_present_ = false;
        }
        for (std::uint64_t step = 0; step < budget; ++step) {
            if (actions_.empty()) return fail<State>(Error::invalid_program);
            const auto action = actions_.back();
            actions_.pop_back();
            if (action.kind == ActionKind::end_program) { halted_ = true; return State::halted; }
            if (action.kind == ActionKind::return_marker) continue;
            if (action.kind == ActionKind::enter_block) {
                auto entered = enter_block(ast::BlockId{action.id});
                if (!entered) {
                    if (entered.error() != Error::invalid_program && entered.error() != Error::resource_error)
                        trap_ = Trap{entered.error(), fault_source_};
                    return fail<State>(entered.error());
                }
                continue;
            }
            if (action.id >= program_.syntax.statements.size()) return fail<State>(Error::invalid_program);
            const auto& statement = program_.syntax.statements[action.id];
            if (action.kind == ActionKind::while_check) {
                const auto* loop = std::get_if<ast::While>(&statement.node);
                if (!loop) return fail<State>(Error::invalid_program);
                auto condition = expression(loop->condition);
                if (!condition) {
                    trap_ = Trap{condition.error(), fault_source_};
                    return fail<State>(condition.error());
                }
                if (truth(*condition)) {
                    actions_.push_back(action);
                    push_block(loop->body);
                }
                continue;
            }
            if (std::holds_alternative<ast::Assignment>(statement.node) ||
                std::holds_alternative<ast::ParallelAssignment>(statement.node) ||
                std::holds_alternative<ast::Unpack>(statement.node)) {
                auto assigned = assign(statement);
                if (!assigned) {
                    trap_ = Trap{assigned.error(), fault_source_};
                    return fail<State>(assigned.error());
                }
            } else if (const auto* branch = std::get_if<ast::If>(&statement.node)) {
                auto condition = expression(branch->condition);
                if (!condition) { trap_ = Trap{condition.error(), fault_source_}; return fail<State>(condition.error()); }
                if (truth(*condition)) push_block(branch->then_block);
                else if (branch->else_branch)
                    actions_.push_back({ActionKind::statement, branch->else_branch->value});
            } else if (std::holds_alternative<ast::While>(statement.node)) {
                actions_.push_back({ActionKind::while_check, action.id});
            } else if (const auto* nested = std::get_if<ast::BlockStatement>(&statement.node)) {
                push_block(nested->block);
            } else if (std::holds_alternative<ast::Break>(statement.node)) {
                while (!actions_.empty() && actions_.back().kind != ActionKind::while_check) actions_.pop_back();
                if (actions_.empty()) return fail<State>(Error::invalid_program);
                actions_.pop_back();
            } else if (std::holds_alternative<ast::Continue>(statement.node)) {
                while (!actions_.empty() && actions_.back().kind != ActionKind::while_check) actions_.pop_back();
                if (actions_.empty()) return fail<State>(Error::invalid_program);
            } else if (std::holds_alternative<ast::Return>(statement.node)) {
                while (!actions_.empty() && actions_.back().kind != ActionKind::return_marker) actions_.pop_back();
                if (actions_.empty()) return fail<State>(Error::invalid_program);
                actions_.pop_back();
            } else if (const auto* call = std::get_if<ast::Call>(&statement.node)) {
                const auto proc = std::ranges::find_if(program_.syntax.procedures,
                    [&](const ast::Procedure& item) { return item.name == call->name; });
                if (proc == program_.syntax.procedures.end() || proc->parameters.size() != call->arguments.size())
                    return fail<State>(Error::invalid_program);
                std::vector<Value> args;
                for (auto id : call->arguments) {
                    auto arg = expression(id);
                    if (!arg) { trap_ = Trap{arg.error(), fault_source_}; return fail<State>(arg.error()); }
                    args.push_back(std::move(*arg));
                }
                for (std::size_t i = 0; i < args.size(); ++i) {
                    const auto& param = proc->parameters[i];
                    const auto found = std::ranges::find_if(program_.symbols,
                        [&](const sem::Symbol& item) {
                            return item.name == param.name && item.source.begin == param.source.begin;
                        });
                    if (found == program_.symbols.end()) return fail<State>(Error::invalid_program);
                    storage_[static_cast<std::size_t>(found - program_.symbols.begin())] = std::move(args[i]);
                }
                actions_.push_back({ActionKind::return_marker, 0});
                push_block(proc->body);
            } else if (const auto* intrinsic = std::get_if<ast::IntrinsicCall>(&statement.node)) {
                switch (intrinsic->kind) {
                case ast::IntrinsicKind::present:
                    snapshot_.outputs.clear();
                    for (std::size_t i = 0; i < program_.symbols.size(); ++i)
                        if (program_.symbols[i].kind == sem::SymbolKind::output)
                            snapshot_.outputs.emplace_back(program_.symbols[i].name, storage_[i]);
                    resume_after_present_ = true;
                    return State::presented;
                case ast::IntrinsicKind::yield: return State::yielded;
                case ast::IntrinsicKind::wait_input:
                    if (input_version_ == latched_version_) {
                        actions_.push_back(action);
                        return State::waiting_input;
                    }
                    if (auto latched = latch_inputs(); !latched) return fail<State>(latched.error());
                    break;
                case ast::IntrinsicKind::halt: halted_ = true; return State::halted;
                case ast::IntrinsicKind::trap:
                    trap_ = Trap{Error::explicit_trap, statement.source};
                    return fail<State>(Error::explicit_trap);
                }
            }
        }
        return State::budget_exhausted;
    } catch (const std::bad_alloc&) { return fail<State>(Error::resource_error); }
      catch (...) { return fail<State>(Error::invalid_program); }
}

} // namespace subleq::tests::reference
