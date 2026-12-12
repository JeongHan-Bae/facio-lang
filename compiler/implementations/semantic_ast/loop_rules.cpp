#include "loop_rules.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <new>
#include <optional>
#include <ranges>
#include <stack>
#include <type_traits>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace facio::compiler::implementations {
namespace {
namespace a = domain::ast;
namespace s = domain::semantic_ast;
template<class T> using Result = CompileOutcome<T>;
template<class T>
Result<T> fail(CompileError code, domain::SourceSpan source = {},
               std::vector<domain::SourceSpan> related = {}) {
    return CompileFailure{code, source, {}, std::move(related)};
}

struct Effect {
    bool read = false;
    bool write = false;
    bool normal = true;
    bool breaks = false;
    bool continues = false;
    bool returns = false;
    bool terminal = false;
    bool host_event = false;
    bool data_control = false;
    bool may_fault = false;
    bool unknown = false;
    std::vector<s::SymbolId> writes;
};

void merge_effect(Effect& into, const Effect& from) {
    into.read |= from.read;
    into.write |= from.write;
    into.breaks |= from.breaks;
    into.continues |= from.continues;
    into.returns |= from.returns;
    into.terminal |= from.terminal;
    into.host_event |= from.host_event;
    into.data_control |= from.data_control;
    into.may_fault |= from.may_fault;
    into.unknown |= from.unknown;
    into.writes.insert(into.writes.end(), from.writes.begin(), from.writes.end());
}

Effect choice(Effect first, Effect second) {
    const bool normal = first.normal || second.normal;
    merge_effect(first, second);
    first.normal = normal;
    return first;
}

class Checker {
public:
    explicit Checker(const s::Program& program)
        : program_(program), summaries_(program.procedures.size()),
          states_(program.procedures.size()) {
        for (std::size_t id = 0; id < program.procedures.size(); ++id)
            procedures_.emplace(program.procedures[id].name,
                static_cast<std::uint32_t>(id));
    }

    Result<bool> run() {
        for (std::uint32_t id = 0; id < program_.procedures.size(); ++id) {
            auto summary = procedure(id, 0);
            if (!summary) return summary.error();
        }
        for (const auto& function : program_.consteval_functions) {
            auto summary = block(function.body, 0);
            if (!summary) return summary.error();
        }
        for (const auto id : program_.syntax.entry) {
            auto summary = statement(id, 0);
            if (!summary) return summary.error();
        }
        return true;
    }

private:
    const s::Program& program_;
    std::unordered_map<std::string, std::uint32_t> procedures_;
    std::vector<std::optional<Effect>> summaries_;
    std::vector<std::uint8_t> states_;

    [[nodiscard]] std::optional<bool> literal_truth(a::ExprId id,
                                                    std::uint32_t depth = 0) const {
        if (id.value >= program_.syntax.expressions.size() || depth > 512)
            return std::nullopt;
        const auto& node = program_.syntax.expressions[id].node;
        if (const auto* group = std::get_if<a::Grouped>(&node))
            return literal_truth(group->inner, depth + 1);
        if (const auto* value = std::get_if<a::BoolLiteral>(&node)) return value->value;
        if (const auto* value = std::get_if<a::IntLiteral>(&node))
            return !std::ranges::all_of(value->digits, [](char digit) { return digit == '0'; });
        if (const auto* unary = std::get_if<a::Unary>(&node);
            unary && unary->op == a::UnaryOp::logical_not) {
            auto operand = literal_truth(unary->operand, depth + 1);
            if (operand) return !*operand;
        }
        if (const auto* binary = std::get_if<a::Binary>(&node)) {
            const auto left = literal_truth(binary->left, depth + 1);
            if (binary->op == a::BinaryOp::logical_and && left && !*left)
                return false;
            if (binary->op == a::BinaryOp::logical_or && left && *left)
                return true;
            if (binary->op == a::BinaryOp::logical_and ||
                binary->op == a::BinaryOp::logical_or) {
                const auto right = literal_truth(binary->right, depth + 1);
                if (left && right)
                    return binary->op == a::BinaryOp::logical_and
                        ? *left && *right : *left || *right;
            }
        }
        return std::nullopt;
    }

    [[nodiscard]] std::optional<domain::SourceSpan> direct_false(a::ExprId id) const {
        while (id.value < program_.syntax.expressions.size()) {
            const auto& expression = program_.syntax.expressions[id];
            if (const auto* group = std::get_if<a::Grouped>(&expression.node)) {
                id = group->inner;
                continue;
            }
            if (std::holds_alternative<a::BoolLiteral>(expression.node) ||
                std::holds_alternative<a::IntLiteral>(expression.node)) {
                if (literal_truth(id) == false) return expression.source;
            }
            break;
        }
        return std::nullopt;
    }

    [[nodiscard]] bool reads(a::ExprId root) const {
        std::stack<a::ExprId, std::vector<a::ExprId>> pending;
        pending.push(root);
        while (!pending.empty()) {
            const auto id = pending.top();
            pending.pop();
            if (id.value >= program_.syntax.expressions.size() ||
                id.value >= program_.expressions.size() ||
                !program_.expressions[id]) continue;
            const auto& node = program_.syntax.expressions[id].node;
            if (std::holds_alternative<a::Name>(node)) {
                const auto binding = program_.expressions[id]->binding;
                if (binding && *binding < program_.symbols.size() &&
                    program_.symbols[*binding].kind != s::SymbolKind::constant)
                    return true;
            } else if (const auto* group = std::get_if<a::Grouped>(&node))
                pending.push(group->inner);
            else if (const auto* unary = std::get_if<a::Unary>(&node))
                pending.push(unary->operand);
            else if (const auto* binary = std::get_if<a::Binary>(&node)) {
                const auto left = literal_truth(binary->left);
                const bool skip_right =
                    (binary->op == a::BinaryOp::logical_and && left && !*left) ||
                    (binary->op == a::BinaryOp::logical_or && left && *left);
                if (!skip_right) pending.push(binary->right);
                pending.push(binary->left);
            } else if (const auto* call = std::get_if<a::CallExpr>(&node)) {
                for (const auto argument : call->arguments) pending.push(argument);
            } else if (const auto* field = std::get_if<a::FieldAccess>(&node))
                pending.push(field->base);
            else if (const auto* index = std::get_if<a::IndexAccess>(&node)) {
                pending.push(index->index);
                pending.push(index->base);
            } else if (const auto* record = std::get_if<a::RecordLiteral>(&node)) {
                for (const auto& member : record->fields) pending.push(member.value);
            } else if (const auto* list = std::get_if<a::ArrayList>(&node)) {
                for (const auto element : list->elements) pending.push(element);
            } else if (const auto* repeat = std::get_if<a::ArrayRepeat>(&node)) {
                pending.push(repeat->count);
                pending.push(repeat->value);
            } else if (const auto* braces = std::get_if<a::BraceInitializer>(&node)) {
                for (const auto element : braces->elements) pending.push(element);
                for (const auto& member : braces->fields) pending.push(member.value);
            }
        }
        return false;
    }

    [[nodiscard]] bool place_selector_reads(a::PlaceId id) const {
        if (id.value >= program_.syntax.places.size()) return false;
        for (const auto& step : program_.syntax.places[id].steps)
            if (const auto* index = std::get_if<a::IndexStep>(&step))
                if (reads(index->index)) return true;
        return false;
    }

    [[nodiscard]] bool expression_may_fault(a::ExprId root) const {
        std::stack<a::ExprId, std::vector<a::ExprId>> pending;
        pending.push(root);
        while (!pending.empty()) {
            const auto id = pending.top();
            pending.pop();
            if (id.value >= program_.syntax.expressions.size() ||
                id.value >= program_.expressions.size() ||
                !program_.expressions[id]) return true;
            const auto& fact = *program_.expressions[id];
            if (fact.constant.state == s::ConstState::would_trap) return true;
            const auto& node = program_.syntax.expressions[id].node;
            if (const auto* group = std::get_if<a::Grouped>(&node))
                pending.push(group->inner);
            else if (const auto* unary = std::get_if<a::Unary>(&node))
                pending.push(unary->operand);
            else if (const auto* binary = std::get_if<a::Binary>(&node)) {
                if (binary->op == a::BinaryOp::divide ||
                    binary->op == a::BinaryOp::modulo) {
                    if (binary->right.value >= program_.expressions.size() ||
                        !program_.expressions[binary->right] ||
                        program_.expressions[binary->right]->constant.state !=
                            s::ConstState::known ||
                        program_.expressions[binary->right]->constant.value == 0)
                        return true;
                }
                const auto left = literal_truth(binary->left);
                const bool skip_right =
                    (binary->op == a::BinaryOp::logical_and && left && !*left) ||
                    (binary->op == a::BinaryOp::logical_or && left && *left);
                if (!skip_right) pending.push(binary->right);
                pending.push(binary->left);
            } else if (const auto* field = std::get_if<a::FieldAccess>(&node))
                pending.push(field->base);
            else if (const auto* index = std::get_if<a::IndexAccess>(&node)) {
                if (index->base.value >= program_.expressions.size() ||
                    index->index.value >= program_.expressions.size() ||
                    !program_.expressions[index->base] ||
                    !program_.expressions[index->index]) return true;
                const auto type = program_.expressions[index->base]->type;
                const auto known = program_.expressions[index->index]->constant;
                if (type >= program_.types.size() ||
                    program_.types[type].kind != s::TypeKind::array ||
                    known.state != s::ConstState::known || known.value < 0 ||
                    static_cast<std::uint32_t>(known.value) >= program_.types[type].length)
                    return true;
                pending.push(index->index);
                pending.push(index->base);
            } else if (const auto* call = std::get_if<a::CallExpr>(&node)) {
                for (const auto argument : call->arguments) pending.push(argument);
            } else if (const auto* record = std::get_if<a::RecordLiteral>(&node)) {
                for (const auto& member : record->fields) pending.push(member.value);
            } else if (const auto* list = std::get_if<a::ArrayList>(&node)) {
                for (const auto element : list->elements) pending.push(element);
            } else if (const auto* repeat = std::get_if<a::ArrayRepeat>(&node)) {
                pending.push(repeat->count);
                pending.push(repeat->value);
            } else if (const auto* braces = std::get_if<a::BraceInitializer>(&node)) {
                for (const auto element : braces->elements) pending.push(element);
                for (const auto& member : braces->fields) pending.push(member.value);
            }
        }
        return false;
    }

    [[nodiscard]] bool place_may_fault(a::PlaceId id) const {
        if (id.value >= program_.syntax.places.size() ||
            id.value >= program_.places.size() || !program_.places[id]) return true;
        if (program_.places[id]->root >= program_.symbols.size()) return true;
        auto type = program_.symbols[program_.places[id]->root].type;
        for (const auto& step : program_.syntax.places[id].steps) {
            if (type >= program_.types.size()) return true;
            if (const auto* index = std::get_if<a::IndexStep>(&step)) {
                if (expression_may_fault(index->index) ||
                    index->index.value >= program_.expressions.size() ||
                    !program_.expressions[index->index]) return true;
                const auto known = program_.expressions[index->index]->constant;
                const auto& array = program_.types[type];
                if (array.kind != s::TypeKind::array ||
                    known.state != s::ConstState::known || known.value < 0 ||
                    static_cast<std::uint32_t>(known.value) >= array.length) return true;
                type = array.element;
            } else {
                const auto& field = std::get<a::FieldStep>(step);
                const auto& record = program_.types[type];
                if (record.kind != s::TypeKind::record) return true;
                const auto found = std::ranges::find_if(record.fields,
                    [&](const s::Field& member) { return member.name == field.name; });
                if (found == record.fields.end()) return true;
                type = found->type;
            }
        }
        return false;
    }

    [[nodiscard]] std::optional<s::SymbolId> place_root(a::PlaceId id) const {
        if (id.value >= program_.places.size() || !program_.places[id])
            return std::nullopt;
        return program_.places[id]->root;
    }

    [[nodiscard]] std::vector<bool> body_owned_symbols(a::BlockId body) const {
        std::vector<bool> owned(program_.symbols.size());
        if (body.value >= program_.block_scopes.size() ||
            !program_.block_scopes[body]) return owned;
        std::stack<domain::scope::ScopeId,
                   std::vector<domain::scope::ScopeId>> pending;
        pending.push(*program_.block_scopes[body]);
        while (!pending.empty()) {
            const auto id = pending.top();
            pending.pop();
            if (id >= program_.scopes.size()) continue;
            for (const auto symbol : program_.scopes[id].bindings)
                if (symbol < owned.size()) owned[symbol] = true;
            for (const auto child : program_.scopes[id].children) pending.push(child);
        }
        return owned;
    }

    [[nodiscard]] bool has_outside_write(const Effect& body, a::BlockId id) const {
        const auto owned = body_owned_symbols(id);
        return std::ranges::any_of(body.writes,
            [&](s::SymbolId symbol) { return symbol >= owned.size() || !owned[symbol]; });
    }

    Result<bool> admit_body(const Effect& body, a::BlockId id,
                            domain::SourceSpan loop_source) const {
        if (has_outside_write(body, id) || body.breaks || body.continues ||
            body.returns || body.terminal || body.may_fault || body.unknown ||
            body.data_control)
            return true;
        const auto code = body.host_event ? CompileError::host_only_loop_body
                                          : CompileError::empty_loop_body;
        return fail<bool>(code, program_.syntax.blocks[id].source, {loop_source});
    }

    [[nodiscard]] bool finite_for(a::StmtId id, const a::For& loop,
                                  const Effect& body, const Effect& step) const {
        if (!body.normal || body.unknown || !step.normal || step.may_fault ||
            id.value >= program_.statement_header_symbols.size() ||
            !program_.statement_header_symbols[id]) return false;
        const auto header = *program_.statement_header_symbols[id];
        if (header >= program_.symbols.size() ||
            program_.symbols[header].type >= program_.types.size() ||
            program_.types[program_.symbols[header].type].kind != s::TypeKind::int32 ||
            std::ranges::find(body.writes, header) != body.writes.end())
            return false;
        const auto* condition = std::get_if<a::Binary>(
            &program_.syntax.expressions[loop.condition].node);
        if (!condition ||
            (condition->op != a::BinaryOp::less &&
             condition->op != a::BinaryOp::less_equal) ||
            condition->left.value >= program_.expressions.size() ||
            !program_.expressions[condition->left] ||
            program_.expressions[condition->left]->binding != header ||
            condition->right.value >= program_.expressions.size() ||
            !program_.expressions[condition->right] ||
            program_.expressions[condition->right]->constant.state != s::ConstState::known)
            return false;
        const auto* assignment = std::get_if<a::Assignment>(
            &program_.syntax.statements[loop.step].node);
        if (!assignment || assignment->op != a::AssignOp::add ||
            assignment->target.value >= program_.syntax.places.size() ||
            !program_.syntax.places[assignment->target].steps.empty() ||
            place_root(assignment->target) != header ||
            assignment->value.value >= program_.expressions.size() ||
            !program_.expressions[assignment->value] ||
            program_.expressions[assignment->value]->constant.state != s::ConstState::known)
            return false;
        const auto delta = program_.expressions[assignment->value]->constant.value;
        if (delta <= 0) return false;
        std::int64_t initial = 0;
        if (loop.header.initializer) {
            if (loop.header.initializer->value >= program_.expressions.size() ||
                !program_.expressions[*loop.header.initializer] ||
                program_.expressions[*loop.header.initializer]->constant.state !=
                    s::ConstState::known) return false;
            initial = program_.expressions[*loop.header.initializer]->constant.value;
        }
        const auto bound = static_cast<std::int64_t>(
            program_.expressions[condition->right]->constant.value);
        const auto distance = bound - initial +
            (condition->op == a::BinaryOp::less_equal ? 1 : 0);
        if (distance <= 0) return true;
        const auto iterations = (distance + delta - 1) / delta;
        const auto final_value = initial + iterations * delta;
        return final_value <= std::numeric_limits<std::int32_t>::max();
    }

    Result<Effect> procedure(std::uint32_t id, std::uint32_t depth) {
        if (id >= summaries_.size() || depth > 512)
            return fail<Effect>(CompileError::invalid_semantic_ast);
        if (states_[id] == 2) return *summaries_[id];
        if (states_[id] == 1)
            return fail<Effect>(CompileError::recursive_call);
        states_[id] = 1;
        auto summary = block(program_.procedures[id].body, depth + 1);
        if (!summary) return summary;
        summary->normal |= summary->returns;
        summaries_[id] = *summary;
        states_[id] = 2;
        return *summary;
    }

    Result<Effect> block(a::BlockId id, std::uint32_t depth) {
        if (id.value >= program_.syntax.blocks.size() || depth > 512)
            return fail<Effect>(CompileError::invalid_semantic_ast);
        Effect result{};
        const auto& body = program_.syntax.blocks[id];
        for (const auto& declaration : body.declarations) {
            const auto initializer = std::visit([](const auto& item)
                -> std::optional<a::ExprId> {
                if constexpr (std::is_same_v<std::decay_t<decltype(item)>, a::VariableDecl>)
                    return item.initializer;
                else return item.value;
            }, declaration);
            if (initializer && result.normal) {
                result.read |= reads(*initializer);
                result.may_fault |= expression_may_fault(*initializer);
            }
        }
        for (const auto id : body.statements) {
            auto child = statement(id, depth + 1);
            if (!child) return child;
            if (!result.normal) continue;
            merge_effect(result, *child);
            result.normal = child->normal;
        }
        return result;
    }

    Result<Effect> statement(a::StmtId id, std::uint32_t depth) {
        if (id.value >= program_.syntax.statements.size() || depth > 512)
            return fail<Effect>(CompileError::invalid_semantic_ast);
        const auto& source_statement = program_.syntax.statements[id];
        const auto& node = source_statement.node;
        Effect result{};
        if (const auto* assignment = std::get_if<a::Assignment>(&node)) {
            result.write = true;
            result.read = place_selector_reads(assignment->target) || reads(assignment->value) ||
                assignment->op != a::AssignOp::replace;
            result.may_fault = place_may_fault(assignment->target) ||
                expression_may_fault(assignment->value);
            if (const auto root = place_root(assignment->target))
                result.writes.push_back(*root);
        } else if (const auto* parallel = std::get_if<a::ParallelAssignment>(&node)) {
            result.write = !parallel->targets.empty();
            for (const auto target : parallel->targets) {
                result.read |= place_selector_reads(target);
                result.may_fault |= place_may_fault(target);
                if (const auto root = place_root(target)) result.writes.push_back(*root);
            }
            for (const auto value : parallel->values) {
                result.read |= reads(value);
                result.may_fault |= expression_may_fault(value);
            }
            if (id.value < program_.statements.size() && program_.statements[id])
                result.may_fault |= program_.statements[id]->needs_dynamic_overlap_check;
        } else if (const auto* unpack = std::get_if<a::Unpack>(&node)) {
            result.write = !unpack->bindings.empty();
            result.read = reads(unpack->value);
            result.may_fault = expression_may_fault(unpack->value);
            for (const auto& binding : unpack->bindings) {
                result.read |= place_selector_reads(binding.target);
                result.may_fault |= place_may_fault(binding.target);
                if (const auto root = place_root(binding.target))
                    result.writes.push_back(*root);
            }
            if (id.value < program_.statements.size() && program_.statements[id])
                result.may_fault |= program_.statements[id]->needs_dynamic_overlap_check;
        } else if (const auto* call = std::get_if<a::Call>(&node)) {
            for (std::size_t index = 0; index < call->arguments.size(); ++index) {
                const auto actual = id.value < program_.statements.size() &&
                    program_.statements[id] &&
                    index < program_.statements[id]->output_actuals.size()
                    ? program_.statements[id]->output_actuals[index] : std::nullopt;
                result.read |= actual ? place_selector_reads(*actual) : reads(call->arguments[index]);
                result.may_fault |= actual ? place_may_fault(*actual)
                                           : expression_may_fault(call->arguments[index]);
            }
            if (const auto found = procedures_.find(call->name); found != procedures_.end()) {
                auto callee = procedure(found->second, depth + 1);
                if (!callee) return callee;
                result.read |= callee->read;
                result.write |= callee->write;
                result.normal = callee->normal;
                result.host_event |= callee->host_event;
                result.data_control |= callee->data_control;
                result.may_fault |= callee->may_fault;
                result.terminal |= callee->terminal;
                result.unknown |= callee->unknown;
                const auto& definition = program_.procedures[found->second];
                for (const auto root : callee->writes) {
                    if (root >= program_.symbols.size()) { result.unknown = true; continue; }
                    const auto kind = program_.symbols[root].kind;
                    if (kind == s::SymbolKind::global ||
                        kind == s::SymbolKind::output)
                        result.writes.push_back(root);
                    else if (kind == s::SymbolKind::parameter) {
                        const auto formal = std::ranges::find(
                            definition.parameter_symbols, root);
                        if (formal == definition.parameter_symbols.end()) continue;
                        const auto index = static_cast<std::size_t>(
                            formal - definition.parameter_symbols.begin());
                        if (index >= definition.parameter_modes.size()) {
                            result.unknown = true;
                            continue;
                        }
                        if (definition.parameter_modes[index] == a::ParameterMode::value)
                            continue;
                        if (id.value >= program_.statements.size() ||
                            !program_.statements[id] ||
                            index >= program_.statements[id]->output_actuals.size() ||
                            !program_.statements[id]->output_actuals[index]) {
                            result.unknown = true;
                            continue;
                        }
                        if (const auto actual = place_root(
                                *program_.statements[id]->output_actuals[index]))
                            result.writes.push_back(*actual);
                        else result.unknown = true;
                    }
                }
            } else result.unknown = true;
        } else if (const auto* branch = std::get_if<a::If>(&node)) {
            if (branch->header && branch->header->initializer) {
                result.read |= reads(*branch->header->initializer);
                result.may_fault |= expression_may_fault(*branch->header->initializer);
            }
            result.read |= reads(branch->condition);
            result.may_fault |= expression_may_fault(branch->condition);
            auto then_effect = block(branch->then_block, depth + 1);
            if (!then_effect) return then_effect;
            Result<Effect> else_effect = branch->else_branch
                ? statement(*branch->else_branch, depth + 1) : Effect{};
            if (!else_effect) return else_effect;
            const auto truth = literal_truth(branch->condition);
            if (truth && *truth) result = choice(result, *then_effect);
            else if (truth && !*truth) result = choice(result, *else_effect);
            else result = choice(result, choice(*then_effect, *else_effect));
            if (reads(branch->condition) &&
                (then_effect->host_event || else_effect->host_event))
                result.data_control = true;
            result.normal = truth && *truth ? then_effect->normal :
                truth && !*truth ? else_effect->normal :
                then_effect->normal || else_effect->normal;
        } else if (const auto* loop = std::get_if<a::While>(&node)) {
            if (const auto literal = direct_false(loop->condition))
                return fail<Effect>(CompileError::literal_false_while, *literal);
            auto body = block(loop->body, depth + 1);
            if (!body) return body;
            auto admitted = admit_body(*body, loop->body, source_statement.source);
            if (!admitted) return fail<Effect>(admitted.error().code,
                admitted.error().origin, admitted.error().related_origins);
            result.read = reads(loop->condition);
            result.may_fault = expression_may_fault(loop->condition);
            const auto truth = literal_truth(loop->condition);
            if (!truth || *truth) {
                merge_effect(result, *body);
                result.unknown |= body->normal || body->continues;
            }
            result.normal = !truth || !*truth || body->breaks;
            result.breaks = false;
            result.continues = false;
        } else if (const auto* loop = std::get_if<a::For>(&node)) {
            auto body = block(loop->body, depth + 1);
            if (!body) return body;
            auto step = statement(loop->step, depth + 1);
            if (!step) return step;
            auto admitted = admit_body(*body, loop->body, source_statement.source);
            if (!admitted) return fail<Effect>(admitted.error().code,
                admitted.error().origin, admitted.error().related_origins);
            result.read = reads(loop->condition) ||
                (loop->header.initializer && reads(*loop->header.initializer));
            result.may_fault = expression_may_fault(loop->condition) ||
                (loop->header.initializer &&
                 expression_may_fault(*loop->header.initializer));
            const auto truth = literal_truth(loop->condition);
            if (!truth || *truth) {
                merge_effect(result, *body);
                if (body->normal || body->continues) merge_effect(result, *step);
                result.unknown |= !finite_for(id, *loop, *body, *step);
            }
            result.normal = !truth || !*truth || body->breaks;
            result.breaks = false;
            result.continues = false;
        } else if (const auto* nested = std::get_if<a::BlockStatement>(&node)) {
            return block(nested->block, depth + 1);
        } else if (const auto* ret = std::get_if<a::Return>(&node)) {
            if (ret->value) {
                result.read = reads(*ret->value);
                result.may_fault = expression_may_fault(*ret->value);
            }
            result.normal = false;
            result.returns = true;
        } else if (std::holds_alternative<a::Break>(node)) {
            result.normal = false;
            result.breaks = true;
        } else if (std::holds_alternative<a::Continue>(node)) {
            result.normal = false;
            result.continues = true;
        } else if (const auto* intrinsic = std::get_if<a::IntrinsicCall>(&node)) {
            if (intrinsic->kind == a::IntrinsicKind::halt ||
                intrinsic->kind == a::IntrinsicKind::trap) {
                result.normal = false;
                result.terminal = true;
            } else result.host_event = true;
        }
        return result;
    }
};
} // namespace

CompileOutcome<bool> LoopRules::check(const s::Program& program) noexcept {
    try {
        return Checker{program}.run();
    } catch (const std::bad_alloc&) {
        return fail<bool>(CompileError::out_of_memory);
    } catch (...) {
        return fail<bool>(CompileError::internal_error);
    }
}

} // namespace facio::compiler::implementations
