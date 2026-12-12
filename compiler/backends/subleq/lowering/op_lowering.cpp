#include "op_lowering.hpp"
#include "../../../implementations/lowering/mid_verifier.hpp"

#include <algorithm>
#include <charconv>
#include <limits>
#include <new>
#include <utility>

namespace facio::compiler::backends::subleq_target {
namespace {
namespace h = domain::typed_ir;
namespace m = domain::mid_ir;
namespace o = backends::subleq_target::op_ir;
template<class T> jh::meta::expected<T, CompileError> fail(CompileError error) {
    return jh::meta::unexpected{error};
}

jh::meta::expected<bool, CompileError> flatten_constant(
    const m::ConstantValue& value, const m::Program& program,
    std::vector<std::int32_t>& cells) {
    if (value.type >= program.typed.types.size()) return fail<bool>(CompileError::invalid_semantic_ast);
    const auto& type = program.typed.types[value.type];
    if (type.kind == h::TypeKind::int32 || type.kind == h::TypeKind::boolean) {
        if (cells.size() >= max_memory_cells ||
            (type.kind == h::TypeKind::boolean && value.scalar != 0 && value.scalar != 1))
            return fail<bool>(CompileError::program_too_large);
        cells.push_back(value.scalar);
    } else if (type.kind == h::TypeKind::array) {
        if (type.length != value.elements.size()) return fail<bool>(CompileError::type_mismatch);
        for (const auto& element : value.elements) {
            if (element.type != type.element) return fail<bool>(CompileError::type_mismatch);
            auto status = flatten_constant(element, program, cells);
            if (!status) return status;
        }
    } else {
        if (type.fields.size() != value.fields.size()) return fail<bool>(CompileError::type_mismatch);
        for (const auto& field : type.fields) {
            const auto found = std::ranges::find_if(value.fields,
                [&](const auto& item) { return item.first == field.name; });
            if (found == value.fields.end() || found->second.type != field.type)
                return fail<bool>(CompileError::type_mismatch);
            auto status = flatten_constant(found->second, program, cells);
            if (!status) return status;
        }
    }
    return true;
}

class Builder {
public:
    explicit Builder(const m::Program& source) : source_(source) {}

    jh::meta::expected<o::Program, CompileError> run() {
        auto copied = copy_contracts();
        if (!copied) return fail<o::Program>(copied.error());
        for (const auto& global : source_.typed.globals) {
            if (global.symbol >= source_.typed.symbols.size())
                return fail<o::Program>(CompileError::invalid_semantic_ast);
            const auto& symbol = source_.typed.symbols[global.symbol];
            auto mapped = map_symbol(global.symbol);
            if (!mapped) return fail<o::Program>(mapped.error());
            if (symbol.kind == h::SymbolKind::input || out_.symbols[*mapped].static_cells) continue;
            std::optional<o::ValueId> initial;
            if (global.initializer) {
                auto value = expression(*global.initializer);
                if (!value) return fail<o::Program>(value.error());
                initial = *value;
            }
            emit(o::InitSymbol{*mapped, initial}, global.source);
        }
        std::vector<std::uint32_t> map(source_.code.size() + 1);
        for (std::size_t i = 0; i < source_.code.size(); ++i) {
            map[i] = static_cast<std::uint32_t>(out_.operations.size());
            auto status = instruction(source_.code[i], i);
            if (!status) return fail<o::Program>(status.error());
        }
        map.back() = static_cast<std::uint32_t>(out_.operations.size());
        for (auto [operation, mid_target] : jumps_) {
            if (mid_target >= map.size()) return fail<o::Program>(CompileError::invalid_semantic_ast);
            if (auto* jump = std::get_if<o::Jump>(&out_.operations[operation].node)) jump->target = map[mid_target];
            else if (auto* branch = std::get_if<o::BranchFalse>(&out_.operations[operation].node))
                branch->target = map[mid_target];
            else return fail<o::Program>(CompileError::invalid_semantic_ast);
        }
        out_.procedure_entry.reserve(source_.procedure_entry.size());
        for (auto entry : source_.procedure_entry) {
            if (entry >= map.size()) return fail<o::Program>(CompileError::invalid_semantic_ast);
            out_.procedure_entry.push_back(map[entry]);
        }
        out_.value_count = value_count_;
        out_.place_count = place_count_;
        return std::move(out_);
    }

private:
    const m::Program& source_;
    o::Program out_;
    std::vector<o::SymbolId> symbol_map_;
    std::uint32_t value_count_ = 0;
    std::uint32_t place_count_ = 0;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> jumps_;

    [[nodiscard]] jh::meta::expected<o::SymbolId, CompileError> map_symbol(h::SymbolId id) const {
        if (id >= symbol_map_.size() || symbol_map_[id] == std::numeric_limits<o::SymbolId>::max())
            return fail<o::SymbolId>(CompileError::invalid_semantic_ast);
        return symbol_map_[id];
    }

    o::ValueId new_value(o::TypeId type) {
        out_.value_types.push_back(type);
        return o::ValueId{value_count_++};
    }

    o::PlaceId new_place(o::TypeId type) {
        out_.place_types.push_back(type);
        return o::PlaceId{place_count_++};
    }
    o::SourceSiteId site(domain::SourceSpan span) {
        const auto id = o::SourceSiteId{static_cast<std::uint32_t>(out_.source_sites.size())};
        out_.source_sites.push_back(span);
        return id;
    }
    template<class Node>
    std::uint32_t emit(Node node, domain::SourceSpan span) {
        o::Effect effect{};
        if constexpr (std::is_same_v<Node, o::Read>) effect.reads_state = true;
        if constexpr (std::is_same_v<Node, o::Commit> || std::is_same_v<Node, o::InitSymbol>) effect.writes_state = true;
        if constexpr (std::is_same_v<Node, o::CheckedIndexValue> || std::is_same_v<Node, o::LocateIndex> ||
                      std::is_same_v<Node, o::CheckDisjoint> || std::is_same_v<Node, o::Trap>) effect.may_trap = true;
        if constexpr (std::is_same_v<Node, o::Binary>)
            effect.may_trap = (node.op == o::BinaryOp::divide ||
                               node.op == o::BinaryOp::modulo) && !node.divisor_nonzero;
        if constexpr (std::is_same_v<Node, o::Present> || std::is_same_v<Node, o::Yield> ||
                      std::is_same_v<Node, o::WaitInput>) effect.may_suspend = true;
        if constexpr (std::is_same_v<Node, o::Present>) effect.publishes = true;
        if constexpr (std::is_same_v<Node, o::WaitInput>) effect.may_latch_input = true;
        if constexpr (std::is_same_v<Node, o::Halt> || std::is_same_v<Node, o::Trap>) effect.terminates = true;
        if constexpr (std::is_same_v<Node, o::Call>) {
            effect.reads_state = true; effect.writes_state = true;
            effect.may_trap = true; effect.may_suspend = true;
            effect.may_not_terminate = true;
        }
        const auto id = static_cast<std::uint32_t>(out_.operations.size());
        out_.operations.push_back({std::move(node), effect, site(span)});
        return id;
    }

    jh::meta::expected<bool, CompileError> copy_contracts() {
        symbol_map_.assign(source_.typed.symbols.size(), std::numeric_limits<o::SymbolId>::max());
        for (const auto& type : source_.typed.types) {
            o::Type copied{static_cast<o::TypeKind>(type.kind), o::TypeId{type.element}, type.length, {}};
            for (const auto& field : type.fields) copied.fields.push_back({field.name, o::TypeId{field.type}});
            out_.types.push_back(std::move(copied));
        }
        for (std::size_t i = 0; i < source_.typed.symbols.size(); ++i) {
            const auto& symbol = source_.typed.symbols[i];
            if (symbol.compile_time_only) continue;
            auto static_cells = symbol.static_cells;
            if (i < source_.constants.size() && source_.constants[i]) {
                if (source_.constants[i]->type != symbol.type)
                    return fail<bool>(CompileError::invalid_semantic_ast);
                std::vector<std::int32_t> cells;
                auto status = flatten_constant(*source_.constants[i], source_, cells);
                if (!status) return status;
                static_cells = std::move(cells);
            }
            symbol_map_[i] = static_cast<o::SymbolId>(out_.symbols.size());
            out_.symbols.push_back({symbol.name, o::TypeId{symbol.type},
                static_cast<o::SymbolKind>(symbol.kind), std::move(static_cells)});
        }
        for (const auto& procedure : source_.typed.procedures) {
            std::vector<o::SymbolId> parameters;
            for (auto source_id : procedure.parameters) {
                auto mapped = map_symbol(source_id);
                if (!mapped) return fail<bool>(mapped.error());
                parameters.push_back(*mapped);
            }
            out_.procedure_parameters.push_back(std::move(parameters));
            out_.source_procedures.push_back({procedure.source_procedure,
                                               procedure.source_name});
        }
        return true;
    }

    jh::meta::expected<o::PlaceId, CompileError> place(h::PlaceId id) {
        if (id >= source_.typed.places.size()) return fail<o::PlaceId>(CompileError::invalid_semantic_ast);
        const auto& source = source_.typed.places[id];
        auto root = map_symbol(source.root);
        if (!root) return fail<o::PlaceId>(root.error());
        auto current_type = source_.typed.symbols[source.root].type;
        auto current = new_place(o::TypeId{current_type});
        emit(o::LocateRoot{current, *root}, source.source);
        for (const auto& part : source.steps) {
            if (const auto* field = std::get_if<h::FieldStep>(&part)) {
                const auto& fields = source_.typed.types[current_type].fields;
                const auto found = std::ranges::find_if(fields,
                    [&](const h::Field& item) { return item.name == field->name; });
                if (found == fields.end()) return fail<o::PlaceId>(CompileError::invalid_field);
                current_type = found->type;
                auto next = new_place(o::TypeId{current_type});
                emit(o::LocateField{next, current, field->name}, field->source);
                current = next;
            } else {
                const auto& index = std::get<h::IndexStep>(part);
                auto evaluated = expression(index.index);
                if (!evaluated) return fail<o::PlaceId>(evaluated.error());
                current_type = source_.typed.types[current_type].element;
                auto next = new_place(o::TypeId{current_type});
                emit(o::LocateIndex{next, current, *evaluated}, index.source);
                current = next;
            }
        }
        return current;
    }

    jh::meta::expected<o::ValueId, CompileError> expression(h::ExprId id) {
        if (id >= source_.typed.values.size()) return fail<o::ValueId>(CompileError::invalid_semantic_ast);
        const auto& raw = source_.typed.values[id];
        if (std::holds_alternative<h::ConstevalCall>(raw.node))
            return fail<o::ValueId>(CompileError::invalid_constant);
        const o::ValueId result_id = new_value(o::TypeId{raw.type});
        const auto at = raw.source;
        if (const auto* integer = std::get_if<h::Integer>(&raw.node)) {
            std::uint64_t number = 0;
            const auto [end, error] = std::from_chars(integer->digits.data(),
                integer->digits.data() + integer->digits.size(), number);
            if (error != std::errc{} || end != integer->digits.data() + integer->digits.size() ||
                number > static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max()))
                return fail<o::ValueId>(CompileError::invalid_literal);
            emit(o::Scalar{result_id, o::TypeId{0}, static_cast<std::int32_t>(number)}, at);
        } else if (const auto* boolean = std::get_if<h::Boolean>(&raw.node)) {
            emit(o::Scalar{result_id, o::TypeId{1}, boolean->value}, at);
        } else if (const auto* literal =
                       std::get_if<h::MaterializedScalar>(&raw.node)) {
            emit(o::Scalar{result_id, o::TypeId{raw.type}, literal->value}, at);
        } else if (const auto* projected =
                       std::get_if<h::ProjectedRead>(&raw.node)) {
            if (projected->root >= source_.typed.symbols.size())
                return fail<o::ValueId>(CompileError::invalid_semantic_ast);
            auto symbol = map_symbol(projected->root);
            if (!symbol) return fail<o::ValueId>(symbol.error());
            auto current_type = source_.typed.symbols[projected->root].type;
            auto location = new_place(o::TypeId{current_type});
            emit(o::LocateRoot{location, *symbol}, at);
            for (const auto& step : projected->steps) {
                if (current_type >= source_.typed.types.size())
                    return fail<o::ValueId>(CompileError::invalid_semantic_ast);
                const auto& type = source_.typed.types[current_type];
                if (const auto* field = std::get_if<h::FieldStep>(&step)) {
                    const auto found = std::ranges::find_if(type.fields,
                        [&](const h::Field& member) {
                            return member.name == field->name;
                        });
                    if (found == type.fields.end())
                        return fail<o::ValueId>(CompileError::invalid_semantic_ast);
                    current_type = found->type;
                    const auto next = new_place(o::TypeId{current_type});
                    emit(o::LocateField{next, location, field->name}, field->source);
                    location = next;
                } else {
                    const auto& index = std::get<h::IndexStep>(step);
                    if (type.kind != h::TypeKind::array)
                        return fail<o::ValueId>(CompileError::invalid_semantic_ast);
                    auto position = expression(index.index);
                    if (!position) return position;
                    current_type = type.element;
                    const auto next = new_place(o::TypeId{current_type});
                    emit(o::LocateIndex{next, location, *position}, index.source);
                    location = next;
                }
            }
            emit(o::Read{result_id, location}, at);
        } else if (const auto* read = std::get_if<h::Read>(&raw.node)) {
            auto symbol = map_symbol(read->symbol);
            if (!symbol) return fail<o::ValueId>(symbol.error());
            const auto location = new_place(o::TypeId{raw.type});
            emit(o::LocateRoot{location, *symbol}, at);
            emit(o::Read{result_id, location}, at);
        } else if (const auto* group = std::get_if<h::Group>(&raw.node)) {
            auto inner = expression(group->inner);
            if (!inner) return inner;
            emit(o::CopyValue{result_id, *inner}, at);
        } else if (const auto* unary = std::get_if<h::Unary>(&raw.node)) {
            if (unary->operand >= source_.typed.values.size()) return fail<o::ValueId>(CompileError::invalid_semantic_ast);
            if (unary->op == h::UnaryOp::negate) {
                if (const auto* magnitude = std::get_if<h::Integer>(&source_.typed.values[unary->operand].node);
                    magnitude && magnitude->digits == "2147483648") {
                    emit(o::Scalar{result_id, o::TypeId{0}, std::numeric_limits<std::int32_t>::min()}, at);
                    return o::ValueId{result_id.value};
                }
            }
            auto inner = expression(unary->operand);
            if (!inner) return inner;
            emit(o::Unary{result_id, static_cast<o::UnaryOp>(unary->op), *inner}, at);
        } else if (const auto* binary = std::get_if<h::Binary>(&raw.node)) {
            if (binary->op == h::BinaryOp::logical_and || binary->op == h::BinaryOp::logical_or) {
                auto left = expression(binary->left);
                if (!left) return left;
                const bool is_and = binary->op == h::BinaryOp::logical_and;
                const auto branch = emit(is_and ? o::Node{o::BranchFalse{*left, 0}}
                                                : o::Node{o::BranchTrue{*left, 0}}, at);
                auto right = expression(binary->right);
                if (!right) return right;
                emit(o::NormalizeBool{result_id, *right}, at);
                const auto jump = emit(o::Jump{0}, at);
                const auto short_path = static_cast<std::uint32_t>(out_.operations.size());
                if (auto* b = std::get_if<o::BranchFalse>(&out_.operations[branch].node)) b->target = short_path;
                else std::get<o::BranchTrue>(out_.operations[branch].node).target = short_path;
                emit(o::Scalar{result_id, o::TypeId{1}, is_and ? 0 : 1}, at);
                std::get<o::Jump>(out_.operations[jump].node).target =
                    static_cast<std::uint32_t>(out_.operations.size());
            } else {
                auto left = expression(binary->left);
                if (!left) return left;
                auto right = expression(binary->right);
                if (!right) return right;
                const auto& divisor = source_.typed.values[binary->right];
                const bool nonzero = (binary->op == h::BinaryOp::divide ||
                                      binary->op == h::BinaryOp::modulo) &&
                    divisor.constant_state == h::ConstState::known &&
                    divisor.known_value != 0;
                auto completed_right = *right;
                if (nonzero && divisor.may_trap) {
                    completed_right = new_value(o::TypeId{divisor.type});
                    emit(o::Scalar{completed_right, o::TypeId{divisor.type},
                                   divisor.known_value}, divisor.source);
                }
                emit(o::Binary{result_id, static_cast<o::BinaryOp>(binary->op),
                               *left, completed_right, nonzero}, at);
            }
        } else if (const auto* field_projection = std::get_if<h::ExtractField>(&raw.node)) {
            auto base = expression(field_projection->base);
            if (!base) return base;
            emit(o::ExtractField{result_id, *base, field_projection->name}, at);
        } else if (const auto* index = std::get_if<h::CheckedIndex>(&raw.node)) {
            auto base = expression(index->base);
            if (!base) return base;
            auto position = expression(index->index);
            if (!position) return position;
            emit(o::CheckedIndexValue{result_id, *base, *position}, at);
        } else if (const auto* record = std::get_if<h::ConstructRecord>(&raw.node)) {
            std::vector<std::pair<std::string, o::ValueId>> fields;
            for (const auto& record_field : record->fields) {
                auto child = expression(record_field.value);
                if (!child) return child;
                fields.emplace_back(record_field.name, *child);
            }
            emit(o::ConstructRecord{result_id, o::TypeId{raw.type}, std::move(fields)}, at);
        } else if (const auto* list = std::get_if<h::ConstructArrayList>(&raw.node)) {
            std::vector<o::ValueId> elements;
            for (auto child : list->elements) {
                auto evaluated = expression(child);
                if (!evaluated) return evaluated;
                elements.push_back(*evaluated);
            }
            emit(o::ConstructArrayList{result_id, o::TypeId{raw.type}, std::move(elements)}, at);
        } else if (const auto* repeat = std::get_if<h::ConstructArrayRepeat>(&raw.node)) {
            auto element = expression(repeat->value);
            if (!element) return element;
            const auto& count = source_.typed.values[repeat->count];
            if (count.constant_state != h::ConstState::known || count.known_value <= 0)
                return fail<o::ValueId>(CompileError::invalid_array_length);
            emit(o::ConstructArrayRepeat{result_id, o::TypeId{raw.type}, *element,
                static_cast<std::uint32_t>(count.known_value)}, at);
        } else {
            return fail<o::ValueId>(CompileError::invalid_semantic_ast);
        }
        return o::ValueId{result_id.value};
    }

    jh::meta::expected<bool, CompileError> instruction(const m::Instruction& source,
                                                        std::size_t pc) {
        const auto at = source.origin;
        switch (source.op) {
        case m::Op::enter_block: {
            if (source.operand >= source_.typed.blocks.size()) return fail<bool>(CompileError::invalid_semantic_ast);
            const auto emit_initialization = [&](h::SymbolId symbol_id,
                                                 std::optional<h::ExprId> initializer,
                                                 domain::SourceSpan origin)
                -> jh::meta::expected<bool, CompileError> {
                auto symbol = map_symbol(symbol_id);
                if (!symbol) return fail<bool>(symbol.error());
                std::optional<o::ValueId> initial;
                if (initializer) {
                    auto value = expression(*initializer);
                    if (!value) return fail<bool>(value.error());
                    initial = *value;
                }
                emit(o::InitSymbol{*symbol, initial}, origin);
                return true;
            };
            if (pc < source_.code_scopes.size() && source_.code_scopes[pc]) {
                const auto scope = *source_.code_scopes[pc];
                if (scope >= source_.typed.scopes.size() ||
                    source_.typed.scopes[scope].block != source.operand)
                    return fail<bool>(CompileError::invalid_semantic_ast);
                for (const auto& planned : source_.typed.scopes[scope].initializations) {
                    if (planned.omit_default_zero) continue;
                    auto status = emit_initialization(planned.symbol, planned.initializer,
                                                      planned.source);
                    if (!status) return status;
                }
            } else for (const auto& declaration : source_.typed.blocks[source.operand].declarations) {
                auto status = emit_initialization(declaration.symbol,
                                                  declaration.initializer,
                                                  declaration.source);
                if (!status) return status;
            }
            break;
        }
        case m::Op::execute_assignment: {
            if (source.operand >= source_.typed.statements.size()) return fail<bool>(CompileError::invalid_semantic_ast);
            const auto& statement = source_.typed.statements[source.operand];
            std::vector<o::PlaceId> targets;
            for (auto id : statement.evaluation.locate_targets_first) {
                auto frozen = place(id);
                if (!frozen) return fail<bool>(frozen.error());
                targets.push_back(*frozen);
            }
            emit(o::CheckDisjoint{targets}, statement.source);
            std::optional<o::ValueId> old;
            if (statement.evaluation.read_old_target_once) {
                if (targets.size() != 1) return fail<bool>(CompileError::invalid_semantic_ast);
                old = new_value(o::TypeId{source_.typed.places[statement.evaluation.locate_targets_first[0]].type});
                emit(o::Read{*old, targets[0]}, statement.source);
            }
            std::vector<o::ValueId> values;
            for (auto id : statement.evaluation.evaluate_values_second) {
                auto evaluated = expression(id);
                if (!evaluated) return fail<bool>(evaluated.error());
                values.push_back(*evaluated);
            }
            if (const auto* single = std::get_if<h::Assign>(&statement.node);
                single && single->op != h::AssignOp::replace) {
                if (!old || values.size() != 1) return fail<bool>(CompileError::invalid_semantic_ast);
                const auto sum = new_value(o::TypeId{0});
                emit(o::Binary{sum, single->op == h::AssignOp::add ? o::BinaryOp::add : o::BinaryOp::subtract,
                               *old, values[0], false}, statement.source);
                values[0] = sum;
            }
            if (const auto* unpack = std::get_if<h::Unpack>(&statement.node)) {
                if (values.size() != 1) return fail<bool>(CompileError::invalid_semantic_ast);
                const auto aggregate = values[0];
                values.clear();
                for (const auto& binding : unpack->bindings) {
                    const auto projected = new_value(o::TypeId{source_.typed.places[binding.target].type});
                    emit(o::ExtractField{projected, aggregate, binding.field}, binding.source);
                    values.push_back(projected);
                }
            }
            if (targets.size() != values.size()) return fail<bool>(CompileError::arity_mismatch);
            std::vector<o::ValueId> prepared;
            for (auto id : values) {
                const auto snapshot = new_value(out_.value_types[id]);
                emit(o::PrepareValue{snapshot, id}, statement.source);
                prepared.push_back(snapshot);
            }
            for (std::size_t i = 0; i < targets.size(); ++i)
                emit(o::Commit{targets[i], prepared[i]}, statement.source);
            break;
        }
        case m::Op::check_places: {
            if (source.operand >= source_.place_checks.size())
                return fail<bool>(CompileError::invalid_semantic_ast);
            const auto& check = source_.place_checks[source.operand];
            if (check.places.empty()) return fail<bool>(CompileError::invalid_semantic_ast);
            std::vector<o::PlaceId> locations;
            locations.reserve(check.places.size());
            for (const auto id : check.places) {
                auto located = place(id);
                if (!located) return fail<bool>(located.error());
                locations.push_back(*located);
            }
            emit(o::CheckDisjoint{std::move(locations), true}, source.origin);
            break;
        }
        case m::Op::call: {
            if (source.operand >= source_.typed.statements.size()) return fail<bool>(CompileError::invalid_semantic_ast);
            const auto* call = std::get_if<h::Call>(&source_.typed.statements[source.operand].node);
            if (!call) return fail<bool>(CompileError::invalid_semantic_ast);
            if (!call->arguments.empty())
                return fail<bool>(CompileError::invalid_semantic_ast);
            std::vector<o::CallArgument> bindings;
            for (const auto& binding : call->bindings) {
                if (const auto* snapshot = std::get_if<h::SnapshotArgument>(&binding)) {
                    auto evaluated = expression(snapshot->value);
                    if (!evaluated) return fail<bool>(evaluated.error());
                    bindings.emplace_back(o::SnapshotArgument{*evaluated});
                } else {
                    auto located = place(std::get<h::BorrowArgument>(binding).source);
                    if (!located) return fail<bool>(located.error());
                    bindings.emplace_back(o::BorrowArgument{*located});
                }
            }
            emit(o::Call{call->procedure, std::move(bindings)}, at);
            break;
        }
        case m::Op::branch_false: {
            auto condition = expression(source.operand);
            if (!condition) return fail<bool>(condition.error());
            const auto op = emit(o::BranchFalse{*condition, 0}, at);
            jumps_.emplace_back(op, source.target);
            break;
        }
        case m::Op::jump: {
            const auto op = emit(o::Jump{0}, at);
            jumps_.emplace_back(op, source.target);
            break;
        }
        case m::Op::return_void: emit(o::Return{}, at); break;
        case m::Op::return_value:
        case m::Op::missing_return:
            return fail<bool>(CompileError::invalid_semantic_ast);
        case m::Op::halt: emit(o::Halt{}, at); break;
        case m::Op::trap: emit(o::Trap{}, at); break;
        case m::Op::present: emit(o::Present{}, at); break;
        case m::Op::yield: emit(o::Yield{}, at); break;
        case m::Op::wait_input: emit(o::WaitInput{}, at); break;
        }
        return true;
    }
};
} // namespace

OpLowering::Result OpLowering::lower(const m::Program& source) noexcept {
    try {
        auto verified = implementations::MidVerifier::verify_final_export(source);
        if (!verified) return jh::meta::unexpected{verified.error()};
        return Builder{source}.run();
    }
    catch (const std::bad_alloc&) { return jh::meta::unexpected{CompileError::out_of_memory}; }
    catch (...) { return jh::meta::unexpected{CompileError::internal_error}; }
}

} // namespace facio::compiler::backends::subleq_target
