#include "definition_validator.hpp"

#include <algorithm>
#include <new>
#include <cstdint>
#include <optional>
#include <ranges>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace facio::compiler::implementations {
namespace {
namespace a = domain::ast;
using Result = TemplateDefinitionValidator::Result;

class Validator {
public:
    explicit Validator(const a::Program& source) : source_(source) {
        types_.insert("int");
        types_.insert("bool");
        for (const auto& item : source.globals) {
            if (const auto* variable = std::get_if<a::VariableDecl>(&item)) {
                globals_.insert(variable->name);
                if (variable->storage != a::Storage::ordinary)
                    host_visible_.insert(variable->name);
            } else if (const auto* constant = std::get_if<a::ConstantDecl>(&item)) {
                globals_.insert(constant->name);
            } else if (const auto* record = std::get_if<a::StructDef>(&item)) {
                types_.insert(record->name);
            } else {
                functions_.insert(std::get<a::ConstevalFunction>(item).name);
            }
        }
        for (const auto& procedure : source.procedures)
            procedures_.insert(procedure.name);
        for (const auto& templated : source.templates) {
            if (const auto* record = std::get_if<a::StructDef>(&templated.declaration))
                types_.insert(record->name);
            else if (const auto* procedure = std::get_if<a::Procedure>(&templated.declaration))
                procedures_.insert(procedure->name);
            else functions_.insert(std::get<a::ConstevalFunction>(templated.declaration).name);
        }
        scopes_.push_back(globals_);
    }

    Result run() {
        for (const auto& templated : source_.templates) {
            ScopeFrame formals{scopes_};
            for (const auto& formal : templated.value_formals) {
                auto type = check_type(formal.type);
                if (!type) return type;
                if (formal.extent) {
                    auto length = check_expression(*formal.extent);
                    if (!length) return length;
                }
                if (!scopes_.back().insert(formal.name).second)
                    return error(CompileError::duplicate_name, formal.source);
            }
            if (const auto* record = std::get_if<a::StructDef>(&templated.declaration)) {
                std::unordered_set<std::string> fields;
                for (const auto& field : record->fields) {
                    if (!fields.insert(field.name).second)
                        return error(CompileError::duplicate_name, field.source);
                    auto type = check_type(field.type);
                    if (!type) return type;
                    if (field.extent) {
                        auto length = check_expression(*field.extent);
                        if (!length) return length;
                    }
                }
            } else if (const auto* procedure = std::get_if<a::Procedure>(&templated.declaration)) {
                auto body = check_callable(procedure->parameters, procedure->body);
                if (!body) return body;
            } else {
                const auto& function = std::get<a::ConstevalFunction>(templated.declaration);
                auto type = check_type(function.result_type);
                if (!type) return type;
                if (function.result_extent) {
                    auto length = check_expression(*function.result_extent);
                    if (!length) return length;
                }
                auto body = check_callable(function.parameters, function.body, false);
                if (!body) return body;
            }
        }
        return true;
    }

private:
    class ScopeFrame {
    public:
        explicit ScopeFrame(std::vector<std::unordered_set<std::string>>& scopes)
            : scopes_(scopes) { scopes_.emplace_back(); }
        ScopeFrame(const ScopeFrame&) = delete;
        ScopeFrame& operator=(const ScopeFrame&) = delete;
        ~ScopeFrame() { scopes_.pop_back(); }
    private:
        std::vector<std::unordered_set<std::string>>& scopes_;
    };

    class OutputFormalsFrame {
    public:
        OutputFormalsFrame(std::unordered_set<std::string>& current,
                           const std::vector<a::Parameter>& parameters)
            : current_(current), saved_(std::move(current)) {
            for (const auto& parameter : parameters)
                if (parameter.mode == a::ParameterMode::into)
                    current_.insert(parameter.name);
        }
        OutputFormalsFrame(const OutputFormalsFrame&) = delete;
        OutputFormalsFrame& operator=(const OutputFormalsFrame&) = delete;
        ~OutputFormalsFrame() { current_ = std::move(saved_); }
    private:
        std::unordered_set<std::string>& current_;
        std::unordered_set<std::string> saved_;
    };

    class RuntimeBodyFrame {
    public:
        RuntimeBodyFrame(bool& current, bool value)
            : current_(current), previous_(std::exchange(current, value)) {}
        RuntimeBodyFrame(const RuntimeBodyFrame&) = delete;
        RuntimeBodyFrame& operator=(const RuntimeBodyFrame&) = delete;
        ~RuntimeBodyFrame() { current_ = previous_; }
    private:
        bool& current_;
        bool previous_;
    };

    class LoopFrame {
    public:
        explicit LoopFrame(std::uint32_t& depth) : depth_(depth) { ++depth_; }
        LoopFrame(const LoopFrame&) = delete;
        LoopFrame& operator=(const LoopFrame&) = delete;
        ~LoopFrame() { --depth_; }
    private:
        std::uint32_t& depth_;
    };

    const a::Program& source_;
    std::unordered_set<std::string> types_;
    std::unordered_set<std::string> globals_;
    std::unordered_set<std::string> host_visible_;
    std::unordered_set<std::string> procedures_;
    std::unordered_set<std::string> functions_;
    std::unordered_set<std::string> output_formals_;
    bool runtime_body_ = false;
    std::uint32_t loop_depth_ = 0;
    std::vector<std::unordered_set<std::string>> scopes_;

    [[nodiscard]] static Result error(CompileError code, domain::SourceSpan source) {
        return CompileFailure{code, source, {}};
    }

    [[nodiscard]] bool visible(const std::string& name) const {
        return std::ranges::any_of(std::views::reverse(scopes_),
            [&](const auto& scope) { return scope.contains(name); });
    }

    Result check_type(const a::TypeRef& type) {
        if (!types_.contains(type.name))
            return error(CompileError::unknown_type, type.source);
        for (const auto& argument : type.template_arguments) {
            auto checked = check_expression(argument.value);
            if (!checked) return checked;
        }
        return true;
    }

    Result check_expression(a::ExprId id, std::uint32_t depth = 0) {
        if (id.value >= source_.expressions.size() || depth > 512)
            return error(CompileError::invalid_semantic_ast, {});
        const auto& expression = source_.expressions[id];
        const auto& node = expression.node;
        const auto child = [&](a::ExprId value) { return check_expression(value, depth + 1); };
        if (const auto* name = std::get_if<a::Name>(&node)) {
            if (!visible(name->value)) return error(CompileError::unknown_name, expression.source);
            if (output_formals_.contains(name->value))
                return error(CompileError::invalid_output_use, expression.source);
        } else if (const auto* grouped = std::get_if<a::Grouped>(&node)) {
            return child(grouped->inner);
        } else if (const auto* unary = std::get_if<a::Unary>(&node)) {
            return child(unary->operand);
        } else if (const auto* binary = std::get_if<a::Binary>(&node)) {
            auto left = child(binary->left);
            if (!left) return left;
            return child(binary->right);
        } else if (const auto* call = std::get_if<a::CallExpr>(&node)) {
            if (!functions_.contains(call->name))
                return error(CompileError::unknown_name, expression.source);
            for (const auto& argument : call->template_arguments) {
                auto checked = child(argument.value);
                if (!checked) return checked;
            }
            for (const auto argument : call->arguments) {
                auto checked = child(argument);
                if (!checked) return checked;
            }
        } else if (const auto* projection = std::get_if<a::FieldAccess>(&node)) {
            return child(projection->base);
        } else if (const auto* index = std::get_if<a::IndexAccess>(&node)) {
            auto base = child(index->base);
            if (!base) return base;
            return child(index->index);
        } else if (const auto* record = std::get_if<a::RecordLiteral>(&node)) {
            if (!types_.contains(record->type_name))
                return error(CompileError::unknown_type, expression.source);
            for (const auto& argument : record->template_arguments) {
                auto checked = child(argument.value);
                if (!checked) return checked;
            }
            for (const auto& initializer : record->fields) {
                auto checked = child(initializer.value);
                if (!checked) return checked;
            }
        } else if (const auto* list = std::get_if<a::ArrayList>(&node)) {
            for (const auto element : list->elements) {
                auto checked = child(element);
                if (!checked) return checked;
            }
        } else if (const auto* repeat = std::get_if<a::ArrayRepeat>(&node)) {
            auto value = child(repeat->value);
            if (!value) return value;
            return child(repeat->count);
        } else if (const auto* braces = std::get_if<a::BraceInitializer>(&node)) {
            for (const auto element : braces->elements) {
                auto checked = child(element);
                if (!checked) return checked;
            }
            for (const auto& initializer : braces->fields) {
                auto checked = child(initializer.value);
                if (!checked) return checked;
            }
        }
        return true;
    }

    Result check_place(a::PlaceId id) {
        if (id.value >= source_.places.size())
            return error(CompileError::invalid_semantic_ast, {});
        const auto& place = source_.places[id];
        if (!visible(place.root))
            return error(CompileError::unknown_name, place.source);
        if (output_formals_.contains(place.root) && !place.steps.empty())
            return error(CompileError::invalid_output_use, place.source);
        for (const auto& step : place.steps)
            if (const auto* index = std::get_if<a::IndexStep>(&step)) {
                auto checked = check_expression(index->index);
                if (!checked) return checked;
            }
        return true;
    }

    Result check_statement(a::StmtId id, std::uint32_t depth) {
        if (id.value >= source_.statements.size() || depth > 512)
            return error(CompileError::invalid_semantic_ast, {});
        const auto& statement = source_.statements[id];
        if (const auto* assign = std::get_if<a::Assignment>(&statement.node)) {
            auto target = check_place(assign->target);
            if (!target) return target;
            if (output_formals_.contains(source_.places[assign->target].root) &&
                assign->op != a::AssignOp::replace)
                return error(CompileError::invalid_output_use, statement.source);
            return check_expression(assign->value);
        }
        if (const auto* parallel = std::get_if<a::ParallelAssignment>(&statement.node)) {
            for (const auto target : parallel->targets) {
                if (target.value < source_.places.size() &&
                    output_formals_.contains(source_.places[target].root))
                    return error(CompileError::invalid_output_use,
                                 source_.places[target].source);
                auto checked = check_place(target);
                if (!checked) return checked;
            }
            for (const auto value : parallel->values) {
                auto checked = check_expression(value);
                if (!checked) return checked;
            }
        } else if (const auto* unpack = std::get_if<a::Unpack>(&statement.node)) {
            auto value = check_expression(unpack->value);
            if (!value) return value;
            for (const auto& binding : unpack->bindings) {
                if (binding.target.value < source_.places.size() &&
                    output_formals_.contains(source_.places[binding.target].root))
                    return error(CompileError::invalid_output_use,
                                 source_.places[binding.target].source);
                auto checked = check_place(binding.target);
                if (!checked) return checked;
            }
        } else if (const auto* call = std::get_if<a::Call>(&statement.node)) {
            if (!runtime_body_)
                return error(CompileError::consteval_effect, statement.source);
            if (!procedures_.contains(call->name))
                return error(CompileError::unknown_name, statement.source);
            for (const auto& argument : call->template_arguments) {
                auto checked = check_expression(argument.value);
                if (!checked) return checked;
            }
            for (const auto argument : call->arguments) {
                auto checked = check_expression(argument);
                if (!checked) return checked;
            }
        } else if (const auto* branch = std::get_if<a::If>(&statement.node)) {
            std::optional<ScopeFrame> header_scope;
            if (branch->header) {
                header_scope.emplace(scopes_);
                auto checked = check_header(*branch->header);
                if (!checked) return checked;
            }
            auto condition = check_expression(branch->condition);
            if (!condition) return condition;
            auto then_branch = check_block(branch->then_block, true, depth + 1);
            if (!then_branch) return then_branch;
            if (branch->else_branch)
                return check_statement(*branch->else_branch, depth + 1);
        } else if (const auto* loop = std::get_if<a::While>(&statement.node)) {
            auto condition = check_expression(loop->condition);
            if (!condition) return condition;
            LoopFrame active{loop_depth_};
            return check_block(loop->body, true, depth + 1);
        } else if (const auto* loop = std::get_if<a::For>(&statement.node)) {
            ScopeFrame header_scope{scopes_};
            auto header = check_header(loop->header);
            if (!header) return header;
            auto condition = check_expression(loop->condition);
            if (!condition) return condition;
            LoopFrame active{loop_depth_};
            auto body = check_block(loop->body, true, depth + 1);
            if (!body) return body;
            return check_statement(loop->step, depth + 1);
        } else if (const auto* returned = std::get_if<a::Return>(&statement.node)) {
            if (runtime_body_ && returned->value)
                return error(CompileError::type_mismatch, statement.source);
            if (!runtime_body_ && !returned->value)
                return error(CompileError::type_mismatch, statement.source);
            if (returned->value) return check_expression(*returned->value);
        } else if (const auto* block = std::get_if<a::BlockStatement>(&statement.node)) {
            return check_block(block->block, true, depth + 1);
        } else if (std::holds_alternative<a::Break>(statement.node) ||
                   std::holds_alternative<a::Continue>(statement.node)) {
            if (loop_depth_ == 0)
                return error(CompileError::invalid_control, statement.source);
        } else if (std::holds_alternative<a::IntrinsicCall>(statement.node) &&
                   !runtime_body_) {
            return error(CompileError::consteval_effect, statement.source);
        }
        return true;
    }

    Result check_header(const a::VariableDecl& header) {
        auto type = check_type(header.type);
        if (!type) return type;
        if (header.extent) {
            auto extent = check_expression(*header.extent);
            if (!extent) return extent;
        }
        if (header.initializer) {
            auto initializer = check_expression(*header.initializer);
            if (!initializer) return initializer;
        }
        if (host_visible_.contains(header.name) ||
            !scopes_.back().insert(header.name).second)
            return error(CompileError::duplicate_name, header.source);
        return true;
    }

    Result check_block(a::BlockId id, bool nested, std::uint32_t depth) {
        if (id.value >= source_.blocks.size() || depth > 512)
            return error(CompileError::invalid_semantic_ast, {});
        std::optional<ScopeFrame> scope;
        if (nested) scope.emplace(scopes_);
        const auto& block = source_.blocks[id];
        for (const auto& declaration : block.declarations) {
            const auto& name = std::visit([](const auto& item) -> const std::string& {
                return item.name;
            }, declaration);
            const auto& type = std::visit([](const auto& item) -> const a::TypeRef& {
                return item.type;
            }, declaration);
            const auto source = std::visit([](const auto& item) {
                return item.source;
            }, declaration);
            auto checked_type = check_type(type);
            if (!checked_type) return checked_type;
            if (const auto* variable = std::get_if<a::VariableDecl>(&declaration)) {
                if (variable->extent) {
                    auto extent = check_expression(*variable->extent);
                    if (!extent) return extent;
                }
                if (variable->initializer) {
                    auto value = check_expression(*variable->initializer);
                    if (!value) return value;
                }
            } else {
                const auto& constant = std::get<a::ConstantDecl>(declaration);
                if (constant.extent) {
                    auto extent = check_expression(*constant.extent);
                    if (!extent) return extent;
                }
                auto value = check_expression(constant.value);
                if (!value) return value;
            }
            if (host_visible_.contains(name) || !scopes_.back().insert(name).second)
                return error(CompileError::duplicate_name, source);
        }
        for (const auto statement : block.statements) {
            auto checked = check_statement(statement, depth + 1);
            if (!checked) return checked;
        }
        return true;
    }

    static constexpr std::uint8_t zero_writes = 1;
    static constexpr std::uint8_t one_write = 2;
    static constexpr std::uint8_t repeated_writes = 4;
    struct OutputFlow {
        std::uint8_t normal = 0;
        std::uint8_t returned = 0;
        std::uint8_t broken = 0;
        std::uint8_t continued = 0;
        bool saw_write = false;
        std::optional<domain::SourceSpan> repeated;
        std::optional<domain::SourceSpan> missing_return;
    };

    static void join_flow(OutputFlow& into, const OutputFlow& branch) {
        into.normal |= branch.normal;
        into.returned |= branch.returned;
        into.broken |= branch.broken;
        into.continued |= branch.continued;
        into.saw_write |= branch.saw_write;
        if (!into.repeated) into.repeated = branch.repeated;
        if (!into.missing_return) into.missing_return = branch.missing_return;
    }

    [[nodiscard]] std::pair<bool, bool> condition_edges(a::ExprId id) const {
        if (id.value >= source_.expressions.size()) return {true, true};
        const auto& node = source_.expressions[id].node;
        if (const auto* grouped = std::get_if<a::Grouped>(&node))
            return condition_edges(grouped->inner);
        if (const auto* boolean = std::get_if<a::BoolLiteral>(&node))
            return {boolean->value, !boolean->value};
        return {true, true};
    }

    [[nodiscard]] OutputFlow output_block(a::BlockId id, const std::string& formal,
                                          std::uint8_t incoming) const {
        OutputFlow path{.normal = incoming};
        for (const auto statement : source_.blocks[id].statements) {
            if (path.normal == 0) break;
            const auto step = output_statement(statement, formal, path.normal);
            path.normal = step.normal;
            path.returned |= step.returned;
            path.broken |= step.broken;
            path.continued |= step.continued;
            path.saw_write |= step.saw_write;
            if (!path.repeated) path.repeated = step.repeated;
            if (!path.missing_return) path.missing_return = step.missing_return;
        }
        return path;
    }

    [[nodiscard]] OutputFlow output_statement(a::StmtId id,
                                              const std::string& formal,
                                              std::uint8_t incoming) const {
        const auto& statement = source_.statements[id];
        if (const auto* assignment = std::get_if<a::Assignment>(&statement.node)) {
            const auto& target = source_.places[assignment->target];
            if (target.root != formal) return OutputFlow{.normal = incoming};
            OutputFlow result;
            result.normal = static_cast<std::uint8_t>(
                ((incoming & zero_writes) ? one_write : 0) |
                ((incoming & (one_write | repeated_writes)) ? repeated_writes : 0));
            result.saw_write = true;
            if (incoming & (one_write | repeated_writes)) result.repeated = target.source;
            return result;
        }
        if (const auto* branch = std::get_if<a::If>(&statement.node)) {
            const auto [take_then, take_else] = condition_edges(branch->condition);
            OutputFlow result;
            if (take_then)
                join_flow(result, output_block(branch->then_block, formal, incoming));
            if (take_else) {
                const auto alternative = branch->else_branch
                    ? output_statement(*branch->else_branch, formal, incoming)
                    : OutputFlow{.normal = incoming};
                join_flow(result, alternative);
            }
            return result;
        }
        if (const auto* loop = std::get_if<a::While>(&statement.node)) {
            const auto [take_body, take_exit] = condition_edges(loop->condition);
            std::uint8_t at_head = incoming;
            OutputFlow body;
            if (take_body) {
                for (;;) {
                    body = output_block(loop->body, formal, at_head);
                    const auto next = static_cast<std::uint8_t>(
                        at_head | body.normal | body.continued);
                    if (next == at_head) break;
                    at_head = next;
                }
            }
            OutputFlow result;
            result.normal = static_cast<std::uint8_t>(
                (take_exit ? at_head : 0) | body.broken);
            result.returned = body.returned;
            result.saw_write = body.saw_write;
            result.repeated = body.repeated;
            result.missing_return = body.missing_return;
            return result;
        }
        if (const auto* loop = std::get_if<a::For>(&statement.node)) {
            const auto [take_body, take_exit] = condition_edges(loop->condition);
            std::uint8_t at_head = incoming;
            OutputFlow body;
            OutputFlow step;
            if (take_body) {
                for (;;) {
                    body = output_block(loop->body, formal, at_head);
                    step = output_statement(loop->step, formal,
                        static_cast<std::uint8_t>(body.normal | body.continued));
                    const auto next = static_cast<std::uint8_t>(at_head | step.normal);
                    if (next == at_head) break;
                    at_head = next;
                }
            }
            OutputFlow result;
            result.normal = static_cast<std::uint8_t>(
                (take_exit ? at_head : 0) | body.broken | step.broken);
            result.returned = static_cast<std::uint8_t>(body.returned | step.returned);
            result.saw_write = body.saw_write || step.saw_write;
            result.repeated = body.repeated ? body.repeated : step.repeated;
            result.missing_return = body.missing_return ? body.missing_return : step.missing_return;
            return result;
        }
        if (std::holds_alternative<a::Return>(statement.node)) {
            OutputFlow result;
            result.returned = incoming;
            if (incoming & (zero_writes | repeated_writes))
                result.missing_return = statement.source;
            return result;
        }
        if (std::holds_alternative<a::Break>(statement.node))
            return OutputFlow{.broken = incoming};
        if (std::holds_alternative<a::Continue>(statement.node))
            return OutputFlow{.continued = incoming};
        if (const auto* nested = std::get_if<a::BlockStatement>(&statement.node))
            return output_block(nested->block, formal, incoming);
        if (const auto* intrinsic = std::get_if<a::IntrinsicCall>(&statement.node))
            if (intrinsic->kind == a::IntrinsicKind::trap ||
                intrinsic->kind == a::IntrinsicKind::halt) return {};
        return OutputFlow{.normal = incoming};
    }

    [[nodiscard]] Result check_output_flow(a::BlockId body, const a::Parameter& formal) const {
        const auto flow = output_block(body, formal.name, zero_writes);
        if (flow.repeated)
            return error(CompileError::output_repeated_write, *flow.repeated);
        if (!flow.saw_write)
            return error(CompileError::output_missing_write, formal.source);
        if ((flow.normal | flow.returned) & (zero_writes | repeated_writes)) {
            const auto end = source_.blocks[body].source.end;
            const auto origin = flow.missing_return.value_or(domain::SourceSpan{
                end > 0 ? end - 1 : 0, end});
            return error(CompileError::output_missing_write,
                         origin.end > origin.begin ? origin : formal.source);
        }
        return true;
    }

    Result check_callable(const std::vector<a::Parameter>& parameters,
                          a::BlockId body, bool runtime = true) {
        ScopeFrame scope{scopes_};
        OutputFormalsFrame outputs{output_formals_, parameters};
        RuntimeBodyFrame mode{runtime_body_, runtime};
        for (const auto& parameter : parameters) {
            auto type = check_type(parameter.type);
            if (!type) return type;
            if (parameter.extent) {
                auto extent = check_expression(*parameter.extent);
                if (!extent) return extent;
            }
            if (host_visible_.contains(parameter.name) ||
                !scopes_.back().insert(parameter.name).second)
                return error(CompileError::duplicate_name, parameter.source);
        }
        auto checked = check_block(body, false, 0);
        if (!checked) return checked;
        if (runtime)
            for (const auto& parameter : parameters)
                if (parameter.mode == a::ParameterMode::into) {
                    auto flow = check_output_flow(body, parameter);
                    if (!flow) return flow;
                }
        return true;
    }
};
} // namespace

TemplateDefinitionValidator::Result TemplateDefinitionValidator::validate(
    const a::Program& source) noexcept {
    try {
        return Validator{source}.run();
    } catch (const std::bad_alloc&) {
        return CompileFailure{CompileError::out_of_memory, {}, {}};
    } catch (...) {
        return CompileFailure{CompileError::internal_error, {}, {}};
    }
}

} // namespace facio::compiler::implementations
