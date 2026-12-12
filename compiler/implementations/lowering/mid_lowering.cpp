#include "mid_lowering.hpp"
#include "mid_control_flow.hpp"

#include <algorithm>
#include <limits>
#include <new>
#include <optional>
#include <utility>

namespace facio::compiler::implementations {
namespace {

namespace h = domain::typed_ir;
namespace m = domain::mid_ir;
template<class T> using Result = jh::meta::expected<T, CompileError>;
template<class T> Result<T> fail(CompileError error) { return jh::meta::unexpected{error}; }

class Builder {
public:
    explicit Builder(h::Program&& source) { output_.typed = std::move(source); }

    Result<m::Program> run() {
        auto valid = validate_sizes();
        if (!valid) return fail<m::Program>(valid.error());
        output_.constants.resize(output_.typed.symbols.size());
        for (std::size_t i = 0; i < output_.typed.symbols.size(); ++i) {
            const auto& symbol = output_.typed.symbols[i];
            if (symbol.kind != h::SymbolKind::constant || !symbol.static_cells) continue;
            std::size_t offset = 0;
            auto decoded = static_constant(symbol.type, *symbol.static_cells, offset);
            if (!decoded) return fail<m::Program>(decoded.error());
            if (offset != symbol.static_cells->size())
                return fail<m::Program>(CompileError::invalid_semantic_ast);
            output_.constants[i] = std::move(*decoded);
        }
        output_.value_flows.resize(output_.typed.values.size());
        for (std::size_t i = 0; i < output_.typed.values.size(); ++i) {
            const auto* binary = std::get_if<h::Binary>(&output_.typed.values[i].node);
            if (!binary) continue;
            const bool and_op = binary->op == h::BinaryOp::logical_and;
            const bool or_op = binary->op == h::BinaryOp::logical_or;
            if (!and_op && !or_op) continue;
            output_.value_flows[i] = {
                {m::ValueOp::evaluate_left, 0},
                {and_op ? m::ValueOp::branch_false : m::ValueOp::branch_true, 5},
                {m::ValueOp::evaluate_right, 0},
                {m::ValueOp::normalize_boolean, 0},
                {m::ValueOp::jump, 6},
                {and_op ? m::ValueOp::push_false : m::ValueOp::push_true, 0},
            };
        }
        for (auto id : output_.typed.entry) {
            if (!output_.typed.scopes.empty()) current_scope_ = 0;
            auto status = statement(id);
            if (!status) return fail<m::Program>(status.error());
        }
        if (!output_.typed.scopes.empty()) current_scope_ = 0;
        emit(m::Op::halt);
        output_.procedure_entry.resize(output_.typed.procedures.size());
        for (std::size_t i = 0; i < output_.typed.procedures.size(); ++i) {
            output_.procedure_entry[i] = pc();
            ActiveScope owner_scope{current_scope_,
                block_scope(output_.typed.procedures[i].body)};
            auto status = block(output_.typed.procedures[i].body);
            if (!status) return fail<m::Program>(status.error());
            emit(m::Op::return_void);
        }
        compile_time_ = true;
        output_.consteval_entry.reserve(output_.typed.consteval_functions.size());
        for (const auto& function : output_.typed.consteval_functions) {
            output_.consteval_entry.push_back(pc());
            ActiveScope owner_scope{current_scope_, block_scope(function.body)};
            auto status = block(function.body);
            if (!status) return fail<m::Program>(status.error());
            emit(m::Op::missing_return);
        }
        auto blocks = MidControlFlow::derive(output_);
        if (!blocks) return fail<m::Program>(blocks.error());
        output_.blocks = std::move(*blocks);
        return std::move(output_);
    }

private:
    class ActiveScope {
    public:
        ActiveScope(std::optional<domain::scope::ScopeId>& current,
                    std::optional<domain::scope::ScopeId> next)
            : current_(current), previous_(current) { current_ = next; }
        ActiveScope(const ActiveScope&) = delete;
        ActiveScope& operator=(const ActiveScope&) = delete;
        ~ActiveScope() { current_ = previous_; }
    private:
        std::optional<domain::scope::ScopeId>& current_;
        std::optional<domain::scope::ScopeId> previous_;
    };
    struct Loop {
        std::optional<std::uint32_t> continue_target;
        std::vector<std::uint32_t> exits;
        std::vector<std::uint32_t> continues;
    };
    m::Program output_;
    std::vector<Loop> loops_;
    bool compile_time_ = false;
    std::optional<domain::scope::ScopeId> current_scope_;

    Result<m::ConstantValue> static_constant(h::TypeId id,
                                              const std::vector<std::int32_t>& cells,
                                              std::size_t& offset,
                                              std::uint32_t depth = 0) const {
        if (id >= output_.typed.types.size() || depth > 512)
            return fail<m::ConstantValue>(CompileError::invalid_semantic_ast);
        const auto& type = output_.typed.types[id];
        m::ConstantValue value{id};
        if (type.kind == h::TypeKind::int32 || type.kind == h::TypeKind::boolean) {
            if (offset >= cells.size()) return fail<m::ConstantValue>(CompileError::invalid_semantic_ast);
            value.scalar = cells[offset++];
        } else if (type.kind == h::TypeKind::array) {
            for (std::uint32_t i = 0; i < type.length; ++i) {
                auto element = static_constant(type.element, cells, offset, depth + 1);
                if (!element) return element;
                value.elements.push_back(std::move(*element));
            }
        } else {
            for (const auto& field : type.fields) {
                auto member = static_constant(field.type, cells, offset, depth + 1);
                if (!member) return member;
                value.fields.emplace_back(field.name, std::move(*member));
            }
        }
        return value;
    }

    [[nodiscard]] std::vector<m::Instruction>& code() {
        return compile_time_ ? output_.consteval_code : output_.code;
    }
    [[nodiscard]] const std::vector<m::Instruction>& code() const {
        return compile_time_ ? output_.consteval_code : output_.code;
    }

    [[nodiscard]] std::vector<std::optional<domain::scope::ScopeId>>& code_scopes() {
        return compile_time_ ? output_.consteval_code_scopes : output_.code_scopes;
    }

    [[nodiscard]] std::optional<domain::scope::ScopeId> block_scope(h::BlockId id) const {
        return id < output_.typed.block_scopes.size()
            ? output_.typed.block_scopes[id] : std::nullopt;
    }

    [[nodiscard]] std::optional<domain::scope::ScopeId> statement_scope(h::StmtId id) const {
        return id < output_.typed.statement_scopes.size()
            ? output_.typed.statement_scopes[id] : std::nullopt;
    }

    [[nodiscard]] std::uint32_t pc() const { return static_cast<std::uint32_t>(code().size()); }
    std::uint32_t emit(m::Op op, std::uint32_t operand = 0,
                       domain::SourceSpan origin = {}) {
        const auto at = pc();
        code().push_back({op, operand, 0, origin});
        code_scopes().push_back(current_scope_);
        return at;
    }

    [[nodiscard]] Result<bool> validate_sizes() const {
        const auto& p = output_.typed;
        if (p.types.size() < 2 || p.statements.size() > std::numeric_limits<std::uint32_t>::max())
            return fail<bool>(CompileError::invalid_semantic_ast);
        std::vector<std::uint64_t> sizes(p.types.size());
        for (std::size_t i = 0; i < p.types.size(); ++i) {
            const auto& type = p.types[i];
            std::uint64_t size = 1;
            if (type.kind == h::TypeKind::array) {
                if (type.element >= i || type.length == 0) return fail<bool>(CompileError::invalid_semantic_ast);
                size = sizes[type.element] * static_cast<std::uint64_t>(type.length);
            } else if (type.kind == h::TypeKind::record) {
                size = 0;
                for (const auto& field : type.fields) {
                    if (field.type >= i) return fail<bool>(CompileError::invalid_semantic_ast);
                    size += sizes[field.type];
                }
            }
            if (size > static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max()))
                return fail<bool>(CompileError::program_too_large);
            sizes[i] = size;
        }
        for (const auto& symbol : p.symbols)
            if (symbol.type >= p.types.size()) return fail<bool>(CompileError::invalid_semantic_ast);
        const auto expr_ok = [&](h::ExprId id) { return id < p.values.size(); };
        const auto place_ok = [&](h::PlaceId id) { return id < p.places.size(); };
        const auto stmt_ok = [&](h::StmtId id) { return id < p.statements.size(); };
        const auto block_ok = [&](h::BlockId id) { return id < p.blocks.size(); };
        for (const auto& value : p.values) {
            if (value.type >= p.types.size() || value.source.end < value.source.begin)
                return fail<bool>(CompileError::invalid_semantic_ast);
            if (const auto* read = std::get_if<h::Read>(&value.node)) {
                if (read->symbol >= p.symbols.size()) return fail<bool>(CompileError::invalid_semantic_ast);
            } else if (const auto* group = std::get_if<h::Group>(&value.node)) {
                if (!expr_ok(group->inner)) return fail<bool>(CompileError::invalid_semantic_ast);
            } else if (const auto* unary = std::get_if<h::Unary>(&value.node)) {
                if (!expr_ok(unary->operand)) return fail<bool>(CompileError::invalid_semantic_ast);
            } else if (const auto* binary = std::get_if<h::Binary>(&value.node)) {
                if (!expr_ok(binary->left) || !expr_ok(binary->right)) return fail<bool>(CompileError::invalid_semantic_ast);
            } else if (const auto* field = std::get_if<h::ExtractField>(&value.node)) {
                if (!expr_ok(field->base)) return fail<bool>(CompileError::invalid_semantic_ast);
            } else if (const auto* index = std::get_if<h::CheckedIndex>(&value.node)) {
                if (!expr_ok(index->base) || !expr_ok(index->index)) return fail<bool>(CompileError::invalid_semantic_ast);
            } else if (const auto* record = std::get_if<h::ConstructRecord>(&value.node)) {
                for (const auto& member : record->fields)
                    if (!expr_ok(member.value)) return fail<bool>(CompileError::invalid_semantic_ast);
            } else if (const auto* list = std::get_if<h::ConstructArrayList>(&value.node)) {
                for (auto id : list->elements) if (!expr_ok(id)) return fail<bool>(CompileError::invalid_semantic_ast);
            } else if (const auto* repeat = std::get_if<h::ConstructArrayRepeat>(&value.node)) {
                if (!expr_ok(repeat->value) || !expr_ok(repeat->count)) return fail<bool>(CompileError::invalid_semantic_ast);
            } else if (const auto* call = std::get_if<h::ConstevalCall>(&value.node)) {
                for (auto id : call->arguments)
                    if (!expr_ok(id)) return fail<bool>(CompileError::invalid_semantic_ast);
            }
        }
        for (const auto& value : p.values) {
            if (std::holds_alternative<h::Integer>(value.node) && value.type != 0)
                return fail<bool>(CompileError::invalid_semantic_ast);
            if (std::holds_alternative<h::Boolean>(value.node) && value.type != 1)
                return fail<bool>(CompileError::invalid_semantic_ast);
            if (const auto* read = std::get_if<h::Read>(&value.node)) {
                if (value.type != p.symbols[read->symbol].type)
                    return fail<bool>(CompileError::invalid_semantic_ast);
            } else if (const auto* group = std::get_if<h::Group>(&value.node)) {
                if (value.type != p.values[group->inner].type)
                    return fail<bool>(CompileError::invalid_semantic_ast);
            } else if (const auto* unary = std::get_if<h::Unary>(&value.node)) {
                const auto input = p.values[unary->operand].type;
                if ((unary->op == h::UnaryOp::negate && (input != 0 || value.type != 0)) ||
                    (unary->op == h::UnaryOp::logical_not && (input > 1 || value.type != 1)))
                    return fail<bool>(CompileError::invalid_semantic_ast);
            } else if (const auto* binary = std::get_if<h::Binary>(&value.node)) {
                const auto left = p.values[binary->left].type;
                const auto right = p.values[binary->right].type;
                const bool logical = binary->op == h::BinaryOp::logical_and || binary->op == h::BinaryOp::logical_or;
                const bool equality = binary->op == h::BinaryOp::equal || binary->op == h::BinaryOp::not_equal;
                const bool compare = binary->op >= h::BinaryOp::less && binary->op <= h::BinaryOp::greater_equal;
                if (logical ? (left > 1 || right > 1 || value.type != 1) :
                    equality ? (left != right || left > 1 || value.type != 1) :
                    (left != 0 || right != 0 || value.type != (compare ? 1u : 0u)))
                    return fail<bool>(CompileError::invalid_semantic_ast);
            } else if (const auto* field = std::get_if<h::ExtractField>(&value.node)) {
                const auto& type = p.types[p.values[field->base].type];
                if (type.kind != h::TypeKind::record) return fail<bool>(CompileError::invalid_semantic_ast);
                const auto found = std::ranges::find_if(type.fields,
                    [&](const h::Field& item) { return item.name == field->name; });
                if (found == type.fields.end() || found->type != value.type)
                    return fail<bool>(CompileError::invalid_semantic_ast);
            } else if (const auto* index = std::get_if<h::CheckedIndex>(&value.node)) {
                const auto& type = p.types[p.values[index->base].type];
                if (type.kind != h::TypeKind::array || p.values[index->index].type != 0 ||
                    type.element != value.type) return fail<bool>(CompileError::invalid_semantic_ast);
            } else if (const auto* record = std::get_if<h::ConstructRecord>(&value.node)) {
                const auto& type = p.types[value.type];
                if (type.kind != h::TypeKind::record || type.name != record->type_name ||
                    type.fields.size() != record->fields.size())
                    return fail<bool>(CompileError::invalid_semantic_ast);
                for (const auto& member : record->fields) {
                    const auto found = std::ranges::find_if(type.fields,
                        [&](const h::Field& item) { return item.name == member.name; });
                    if (found == type.fields.end() || found->type != p.values[member.value].type)
                        return fail<bool>(CompileError::invalid_semantic_ast);
                }
            } else if (const auto* list = std::get_if<h::ConstructArrayList>(&value.node)) {
                const auto& type = p.types[value.type];
                if (type.kind != h::TypeKind::array || type.length != list->elements.size())
                    return fail<bool>(CompileError::invalid_semantic_ast);
                for (auto id : list->elements)
                    if (p.values[id].type != type.element) return fail<bool>(CompileError::invalid_semantic_ast);
            } else if (const auto* repeat = std::get_if<h::ConstructArrayRepeat>(&value.node)) {
                const auto& type = p.types[value.type];
                if (type.kind != h::TypeKind::array || p.values[repeat->value].type != type.element ||
                    p.values[repeat->count].type != 0 || !repeat->evaluate_value_once)
                    return fail<bool>(CompileError::invalid_semantic_ast);
            }
        }
        for (const auto& place : p.places) {
            if (place.root >= p.symbols.size() || place.type >= p.types.size())
                return fail<bool>(CompileError::invalid_semantic_ast);
            auto resolved = p.symbols[place.root].type;
            for (const auto& step : place.steps)
                if (const auto* index = std::get_if<h::IndexStep>(&step)) {
                    if (!expr_ok(index->index) || p.types[resolved].kind != h::TypeKind::array ||
                        p.values[index->index].type != 0)
                        return fail<bool>(CompileError::invalid_semantic_ast);
                    resolved = p.types[resolved].element;
                } else {
                    const auto& field = std::get<h::FieldStep>(step);
                    if (p.types[resolved].kind != h::TypeKind::record)
                        return fail<bool>(CompileError::invalid_semantic_ast);
                    const auto& fields = p.types[resolved].fields;
                    const auto found = std::ranges::find_if(fields,
                        [&](const h::Field& item) { return item.name == field.name; });
                    if (found == fields.end()) return fail<bool>(CompileError::invalid_semantic_ast);
                    resolved = found->type;
                }
            if (resolved != place.type) return fail<bool>(CompileError::invalid_semantic_ast);
        }
        for (const auto& stmt : p.statements) {
            for (auto id : stmt.evaluation.locate_targets_first)
                if (!place_ok(id)) return fail<bool>(CompileError::invalid_semantic_ast);
            for (auto id : stmt.evaluation.evaluate_values_second)
                if (!expr_ok(id)) return fail<bool>(CompileError::invalid_semantic_ast);
            if (const auto* assign = std::get_if<h::Assign>(&stmt.node)) {
                if (!place_ok(assign->target) || !expr_ok(assign->value) ||
                    p.places[assign->target].type != p.values[assign->value].type ||
                    (assign->op != h::AssignOp::replace && p.places[assign->target].type != 0))
                    return fail<bool>(CompileError::invalid_semantic_ast);
            } else if (const auto* parallel = std::get_if<h::ParallelAssign>(&stmt.node)) {
                if (parallel->targets.size() != parallel->values.size())
                    return fail<bool>(CompileError::invalid_semantic_ast);
                for (std::size_t i = 0; i < parallel->targets.size(); ++i)
                    if (!place_ok(parallel->targets[i]) || !expr_ok(parallel->values[i]) ||
                        p.places[parallel->targets[i]].type != p.values[parallel->values[i]].type)
                        return fail<bool>(CompileError::invalid_semantic_ast);
            } else if (const auto* unpack = std::get_if<h::Unpack>(&stmt.node)) {
                if (!expr_ok(unpack->value) ||
                    p.types[p.values[unpack->value].type].kind != h::TypeKind::record)
                    return fail<bool>(CompileError::invalid_semantic_ast);
                const auto& fields = p.types[p.values[unpack->value].type].fields;
                for (const auto& binding : unpack->bindings) {
                    const auto found = std::ranges::find_if(fields,
                        [&](const h::Field& item) { return item.name == binding.field; });
                    if (!place_ok(binding.target) || found == fields.end() ||
                        p.places[binding.target].type != found->type)
                        return fail<bool>(CompileError::invalid_semantic_ast);
                }
            } else if (const auto* call = std::get_if<h::Call>(&stmt.node)) {
                if (call->procedure >= p.procedures.size() ||
                    call->arguments.size() != p.procedures[call->procedure].parameters.size())
                    return fail<bool>(CompileError::invalid_semantic_ast);
                for (std::size_t i = 0; i < call->arguments.size(); ++i)
                    if (!expr_ok(call->arguments[i]) ||
                        p.procedures[call->procedure].parameters[i] >= p.symbols.size() ||
                        p.values[call->arguments[i]].type != p.symbols[p.procedures[call->procedure].parameters[i]].type)
                        return fail<bool>(CompileError::invalid_semantic_ast);
            }
            if (const auto* branch = std::get_if<h::If>(&stmt.node)) {
                if (!expr_ok(branch->condition) || !block_ok(branch->then_block) ||
                    (branch->header_block && !block_ok(*branch->header_block)) ||
                    (branch->else_branch && !stmt_ok(*branch->else_branch)))
                    return fail<bool>(CompileError::invalid_semantic_ast);
            } else if (const auto* loop = std::get_if<h::While>(&stmt.node)) {
                if (!expr_ok(loop->condition) || !block_ok(loop->body))
                    return fail<bool>(CompileError::invalid_semantic_ast);
            } else if (const auto* loop = std::get_if<h::For>(&stmt.node)) {
                if (!block_ok(loop->header_block) || !expr_ok(loop->condition) ||
                    !stmt_ok(loop->step) || !block_ok(loop->body))
                    return fail<bool>(CompileError::invalid_semantic_ast);
            } else if (const auto* inner = std::get_if<h::BlockStatement>(&stmt.node)) {
                if (!block_ok(inner->block)) return fail<bool>(CompileError::invalid_semantic_ast);
            }
        }
        for (const auto& block : p.blocks) {
            for (const auto& decl : block.declarations)
                if (decl.symbol >= p.symbols.size() || (decl.initializer && !expr_ok(*decl.initializer)))
                    return fail<bool>(CompileError::invalid_semantic_ast);
            for (auto id : block.statements) if (!stmt_ok(id)) return fail<bool>(CompileError::invalid_semantic_ast);
        }
        for (const auto& proc : p.procedures) {
            if (!block_ok(proc.body)) return fail<bool>(CompileError::invalid_semantic_ast);
            for (auto id : proc.parameters) if (id >= p.symbols.size()) return fail<bool>(CompileError::invalid_semantic_ast);
        }
        for (const auto& function : p.consteval_functions) {
            if (function.result >= p.types.size() || !block_ok(function.body))
                return fail<bool>(CompileError::invalid_semantic_ast);
            for (auto id : function.parameters)
                if (id >= p.symbols.size()) return fail<bool>(CompileError::invalid_semantic_ast);
        }
        for (auto id : p.entry) if (!stmt_ok(id)) return fail<bool>(CompileError::invalid_semantic_ast);
        return true;
    }

    Result<bool> block(h::BlockId id) {
        if (id >= output_.typed.blocks.size()) return fail<bool>(CompileError::invalid_semantic_ast);
        ActiveScope active{current_scope_, block_scope(id)};
        const auto& source = output_.typed.blocks[id];
        emit(m::Op::enter_block, id, source.source);
        for (auto stmt : source.statements) {
            auto status = statement(stmt);
            if (!status) return status;
        }
        return true;
    }

    Result<bool> statement(h::StmtId id) {
        if (id >= output_.typed.statements.size()) return fail<bool>(CompileError::invalid_semantic_ast);
        ActiveScope active{current_scope_, statement_scope(id)};
        const auto& stmt = output_.typed.statements[id];
        if (std::holds_alternative<h::Assign>(stmt.node) ||
            std::holds_alternative<h::ParallelAssign>(stmt.node) ||
            std::holds_alternative<h::Unpack>(stmt.node)) {
            emit(m::Op::execute_assignment, id, stmt.source);
        } else if (const auto* call = std::get_if<h::Call>(&stmt.node)) {
            if (call->procedure >= output_.typed.procedures.size()) return fail<bool>(CompileError::invalid_semantic_ast);
            emit(m::Op::call, id, stmt.source);
        } else if (const auto* intrinsic = std::get_if<h::Intrinsic>(&stmt.node)) {
            m::Op op = m::Op::trap;
            switch (intrinsic->kind) {
            case h::IntrinsicKind::present: op = m::Op::present; break;
            case h::IntrinsicKind::yield: op = m::Op::yield; break;
            case h::IntrinsicKind::halt: op = m::Op::halt; break;
            case h::IntrinsicKind::wait_input: op = m::Op::wait_input; break;
            case h::IntrinsicKind::trap: op = m::Op::trap; break;
            }
            emit(op, 0, stmt.source);
        } else if (const auto* branch = std::get_if<h::If>(&stmt.node)) {
            if (branch->header_block) {
                auto header = block(*branch->header_block);
                if (!header) return header;
            }
            std::optional<ActiveScope> header_scope;
            if (branch->header_block &&
                id < output_.typed.statement_header_scopes.size())
                header_scope.emplace(current_scope_,
                    output_.typed.statement_header_scopes[id]);
            const auto skip = emit(m::Op::branch_false, branch->condition, stmt.source);
            auto body = block(branch->then_block);
            if (!body) return body;
            if (branch->else_branch) {
                const auto end = emit(m::Op::jump, 0, stmt.source);
                code()[skip].target = pc();
                auto other = statement(*branch->else_branch);
                if (!other) return other;
                code()[end].target = pc();
            } else code()[skip].target = pc();
        } else if (const auto* loop = std::get_if<h::While>(&stmt.node)) {
            const auto condition = pc();
            const auto exit = emit(m::Op::branch_false, loop->condition, stmt.source);
            loops_.push_back({condition, {}, {}});
            auto body = block(loop->body);
            if (!body) return body;
            const auto exits = std::move(loops_.back().exits);
            loops_.pop_back();
            const auto back = emit(m::Op::jump, 0, stmt.source);
            code()[back].target = condition;
            code()[exit].target = pc();
            for (auto fixup : exits) code()[fixup].target = pc();
        } else if (const auto* loop = std::get_if<h::For>(&stmt.node)) {
            auto header = block(loop->header_block);
            if (!header) return header;
            ActiveScope header_scope{current_scope_,
                id < output_.typed.statement_header_scopes.size()
                    ? output_.typed.statement_header_scopes[id] : std::nullopt};
            const auto condition = pc();
            const auto exit = emit(m::Op::branch_false, loop->condition, stmt.source);
            loops_.push_back({std::nullopt, {}, {}});
            ActiveScope iteration_scope{current_scope_,
                id < output_.typed.statement_iteration_scopes.size()
                    ? output_.typed.statement_iteration_scopes[id] : std::nullopt};
            auto body = block(loop->body);
            if (!body) return body;
            const auto step_target = pc();
            for (auto fixup : loops_.back().continues)
                code()[fixup].target = step_target;
            auto step = statement(loop->step);
            if (!step) return step;
            const auto exits = std::move(loops_.back().exits);
            loops_.pop_back();
            const auto back = emit(m::Op::jump, 0, stmt.source);
            code()[back].target = condition;
            code()[exit].target = pc();
            for (auto fixup : exits) code()[fixup].target = pc();
        } else if (std::holds_alternative<h::Break>(stmt.node)) {
            if (loops_.empty()) return fail<bool>(CompileError::invalid_semantic_ast);
            loops_.back().exits.push_back(emit(m::Op::jump, 0, stmt.source));
        } else if (std::holds_alternative<h::Continue>(stmt.node)) {
            if (loops_.empty()) return fail<bool>(CompileError::invalid_semantic_ast);
            const auto jump = emit(m::Op::jump, 0, stmt.source);
            if (!loops_.back().continue_target)
                loops_.back().continues.push_back(jump);
            else code()[jump].target = *loops_.back().continue_target;
        } else if (std::holds_alternative<h::Return>(stmt.node)) {
            const auto& returned = std::get<h::Return>(stmt.node);
            emit(returned.value ? m::Op::return_value : m::Op::return_void,
                 returned.value.value_or(0), stmt.source);
        } else if (const auto* inner = std::get_if<h::BlockStatement>(&stmt.node)) {
            return block(inner->block);
        }
        return true;
    }
};
} // namespace

MidLowering::Result MidLowering::lower(domain::typed_ir::Program&& source) noexcept {
    try {
        return Builder{std::move(source)}.run();
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

} // namespace facio::compiler::implementations
