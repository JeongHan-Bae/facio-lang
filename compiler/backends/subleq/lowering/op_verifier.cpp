#include "op_verifier.hpp"

#include <algorithm>
#include <limits>
#include <new>
#include <queue>

namespace facio::compiler::backends::subleq_target {
namespace {
namespace o = backends::subleq_target::op_ir;
template<class T> jh::meta::expected<T, CompileError> fail(CompileError error) {
    return jh::meta::unexpected{error};
}

struct Access {
    std::vector<o::ValueId> values;
    std::vector<o::PlaceId> places;
    std::optional<o::ValueId> value_def;
    std::optional<o::PlaceId> place_def;
};

Access access(const o::Node& node) {
    Access result;
    if (const auto* scalar = std::get_if<o::Scalar>(&node)) result.value_def = scalar->out;
    else if (const auto* read = std::get_if<o::Read>(&node)) {
        result.value_def = read->out; result.places.push_back(read->place);
    } else if (const auto* unary = std::get_if<o::Unary>(&node)) {
        result.value_def = unary->out; result.values.push_back(unary->operand);
    } else if (const auto* binary = std::get_if<o::Binary>(&node)) {
        result.value_def = binary->out; result.values = {binary->left, binary->right};
    } else if (const auto* record = std::get_if<o::ConstructRecord>(&node)) {
        result.value_def = record->out;
        for (const auto& field : record->fields) result.values.push_back(field.second);
    } else if (const auto* list = std::get_if<o::ConstructArrayList>(&node)) {
        result.value_def = list->out; result.values = list->elements;
    } else if (const auto* repeat = std::get_if<o::ConstructArrayRepeat>(&node)) {
        result.value_def = repeat->out; result.values.push_back(repeat->element);
    } else if (const auto* field = std::get_if<o::ExtractField>(&node)) {
        result.value_def = field->out; result.values.push_back(field->base);
    } else if (const auto* index = std::get_if<o::CheckedIndexValue>(&node)) {
        result.value_def = index->out; result.values = {index->base, index->index};
    } else if (const auto* normalize = std::get_if<o::NormalizeBool>(&node)) {
        result.value_def = normalize->out; result.values.push_back(normalize->source);
    } else if (const auto* copy = std::get_if<o::CopyValue>(&node)) {
        result.value_def = copy->out; result.values.push_back(copy->source);
    } else if (const auto* root = std::get_if<o::LocateRoot>(&node)) result.place_def = root->out;
    else if (const auto* field_location = std::get_if<o::LocateField>(&node)) {
        result.place_def = field_location->out; result.places.push_back(field_location->base);
    } else if (const auto* index_location = std::get_if<o::LocateIndex>(&node)) {
        result.place_def = index_location->out;
        result.places.push_back(index_location->base);
        result.values.push_back(index_location->index);
    } else if (const auto* check = std::get_if<o::CheckDisjoint>(&node)) result.places = check->targets;
    else if (const auto* prepare = std::get_if<o::PrepareValue>(&node)) {
        result.value_def = prepare->out; result.values.push_back(prepare->source);
    } else if (const auto* commit = std::get_if<o::Commit>(&node)) {
        result.places.push_back(commit->target); result.values.push_back(commit->prepared);
    } else if (const auto* init = std::get_if<o::InitSymbol>(&node)) {
        if (init->value) result.values.push_back(*init->value);
    } else if (const auto* branch_false = std::get_if<o::BranchFalse>(&node))
        result.values.push_back(branch_false->condition);
    else if (const auto* branch_true = std::get_if<o::BranchTrue>(&node))
        result.values.push_back(branch_true->condition);
    else if (const auto* call = std::get_if<o::Call>(&node)) {
        for (const auto& binding : call->bindings)
            if (const auto* snapshot = std::get_if<o::SnapshotArgument>(&binding))
                result.values.push_back(snapshot->value);
            else result.places.push_back(std::get<o::BorrowArgument>(binding).source);
    }
    return result;
}

bool type_ok(const o::Program& p, const o::Node& node) {
    const auto vt = [&](o::ValueId id) { return p.value_types[id].value; };
    const auto pt = [&](o::PlaceId id) { return p.place_types[id].value; };
    if (const auto* x = std::get_if<o::Scalar>(&node))
        return vt(x->out) == x->type.value && x->type.value <= 1 &&
               (x->type.value != 1 || x->value == 0 || x->value == 1);
    if (const auto* x = std::get_if<o::Read>(&node)) return vt(x->out) == pt(x->place);
    if (const auto* x = std::get_if<o::Unary>(&node))
        return x->op == o::UnaryOp::negate ? vt(x->out) == 0 && vt(x->operand) == 0
                                         : vt(x->out) == 1 && vt(x->operand) <= 1;
    if (const auto* x = std::get_if<o::Binary>(&node)) {
        const bool compare = x->op >= o::BinaryOp::less;
        return vt(x->left) == 0 && vt(x->right) == 0 &&
               vt(x->out) == (compare ? 1u : 0u) &&
               (!x->divisor_nonzero || x->op == o::BinaryOp::divide ||
                x->op == o::BinaryOp::modulo);
    }
    if (const auto* x = std::get_if<o::ConstructRecord>(&node)) {
        if (vt(x->out) != x->type.value || p.types[x->type].kind != o::TypeKind::record ||
            p.types[x->type].fields.size() != x->fields.size()) return false;
        for (const auto& [name, id] : x->fields) {
            const auto& fields = p.types[x->type].fields;
            const auto found = std::ranges::find_if(fields,
                [&](const o::Field& field) { return field.name == name; });
            if (found == fields.end() || found->type.value != vt(id)) return false;
        }
        return true;
    }
    if (const auto* x = std::get_if<o::ConstructArrayList>(&node)) {
        if (vt(x->out) != x->type.value || p.types[x->type].kind != o::TypeKind::array ||
            p.types[x->type].length != x->elements.size()) return false;
        return std::ranges::all_of(x->elements,
            [&](const auto id) { return vt(id) == p.types[x->type].element.value; });
    }
    if (const auto* x = std::get_if<o::ConstructArrayRepeat>(&node))
        return vt(x->out) == x->type.value && p.types[x->type].kind == o::TypeKind::array &&
               p.types[x->type].element.value == vt(x->element) && p.types[x->type].length == x->count;
    if (const auto* x = std::get_if<o::ExtractField>(&node)) {
        const auto& type = p.types[o::TypeId{vt(x->base)}];
        if (type.kind != o::TypeKind::record) return false;
        const auto found = std::ranges::find_if(type.fields,
            [&](const o::Field& field) { return field.name == x->field; });
        return found != type.fields.end() && vt(x->out) == found->type.value;
    }
    if (const auto* x = std::get_if<o::CheckedIndexValue>(&node)) {
        const auto& type = p.types[o::TypeId{vt(x->base)}];
        return type.kind == o::TypeKind::array && vt(x->index) == 0 && vt(x->out) == type.element.value;
    }
    if (const auto* x = std::get_if<o::NormalizeBool>(&node)) return vt(x->out) == 1 && vt(x->source) <= 1;
    if (const auto* x = std::get_if<o::CopyValue>(&node)) return vt(x->out) == vt(x->source);
    if (const auto* x = std::get_if<o::LocateRoot>(&node))
        return pt(x->out) == p.symbols[x->root].type.value;
    if (const auto* x = std::get_if<o::LocateField>(&node)) {
        const auto& type = p.types[o::TypeId{pt(x->base)}];
        if (type.kind != o::TypeKind::record) return false;
        const auto found = std::ranges::find_if(type.fields,
            [&](const o::Field& field) { return field.name == x->field; });
        return found != type.fields.end() && pt(x->out) == found->type.value;
    }
    if (const auto* x = std::get_if<o::LocateIndex>(&node)) {
        const auto& type = p.types[o::TypeId{pt(x->base)}];
        return type.kind == o::TypeKind::array && vt(x->index) == 0 && pt(x->out) == type.element.value;
    }
    if (const auto* x = std::get_if<o::PrepareValue>(&node)) return vt(x->out) == vt(x->source);
    if (const auto* x = std::get_if<o::Commit>(&node)) return pt(x->target) == vt(x->prepared);
    if (const auto* x = std::get_if<o::InitSymbol>(&node))
        return !x->value || p.symbols[x->symbol].type.value == vt(*x->value);
    if (const auto* x = std::get_if<o::BranchFalse>(&node)) return vt(x->condition) <= 1;
    if (const auto* x = std::get_if<o::BranchTrue>(&node)) return vt(x->condition) <= 1;
    if (const auto* x = std::get_if<o::Call>(&node)) {
        if (x->procedure >= p.procedure_parameters.size() ||
            x->bindings.size() != p.procedure_parameters[x->procedure].size()) return false;
        for (std::size_t i = 0; i < x->bindings.size(); ++i) {
            const auto expected = p.symbols[p.procedure_parameters[x->procedure][i]].type.value;
            if (const auto* snapshot = std::get_if<o::SnapshotArgument>(&x->bindings[i])) {
                if (vt(snapshot->value) != expected) return false;
            } else if (pt(std::get<o::BorrowArgument>(x->bindings[i]).source) != expected)
                return false;
        }
    }
    return true;
}

bool effect_ok(const o::Operation& operation) {
    const auto& node = operation.node;
    o::Effect expected{};
    expected.reads_state = std::holds_alternative<o::Read>(node);
    expected.writes_state = std::holds_alternative<o::Commit>(node) ||
                            std::holds_alternative<o::InitSymbol>(node);
    expected.may_trap = std::holds_alternative<o::CheckedIndexValue>(node) ||
                        std::holds_alternative<o::LocateIndex>(node) ||
                        std::holds_alternative<o::CheckDisjoint>(node) ||
                        std::holds_alternative<o::Trap>(node);
    if (const auto* binary = std::get_if<o::Binary>(&node))
        expected.may_trap = (binary->op == o::BinaryOp::divide ||
                             binary->op == o::BinaryOp::modulo) &&
                            !binary->divisor_nonzero;
    expected.may_suspend = std::holds_alternative<o::Present>(node) ||
                           std::holds_alternative<o::Yield>(node) ||
                           std::holds_alternative<o::WaitInput>(node);
    expected.publishes = std::holds_alternative<o::Present>(node);
    expected.may_latch_input = std::holds_alternative<o::WaitInput>(node);
    expected.terminates = std::holds_alternative<o::Halt>(node) ||
                          std::holds_alternative<o::Trap>(node);
    if (std::holds_alternative<o::Call>(node)) {
        expected.reads_state = true; expected.writes_state = true;
        expected.may_trap = true; expected.may_suspend = true;
        expected.may_not_terminate = true;
    }
    const auto& actual = operation.effect;
    return actual.reads_state == expected.reads_state && actual.writes_state == expected.writes_state &&
           actual.may_trap == expected.may_trap && actual.may_suspend == expected.may_suspend &&
           actual.publishes == expected.publishes && actual.may_latch_input == expected.may_latch_input &&
           actual.terminates == expected.terminates &&
           actual.may_not_terminate == expected.may_not_terminate;
}

bool commit_regions_ok(const o::Program& program) {
    enum class Phase { evaluate, prepare, commit };
    const o::CheckDisjoint* assignment = nullptr;
    Phase phase = Phase::evaluate;
    std::vector<o::ValueId> prepared;
    std::size_t committed = 0;
    for (const auto& operation : program.operations) {
        if (const auto* check = std::get_if<o::CheckDisjoint>(&operation.node)) {
            if (assignment || check->targets.empty()) return false;
            if (check->check_only) continue;
            assignment = check;
            phase = Phase::evaluate;
            prepared.clear();
            committed = 0;
            continue;
        }
        if (!assignment) {
            if (std::holds_alternative<o::PrepareValue>(operation.node) ||
                std::holds_alternative<o::Commit>(operation.node)) return false;
            continue;
        }
        if (phase == Phase::evaluate) {
            if (const auto* snapshot = std::get_if<o::PrepareValue>(&operation.node)) {
                prepared.push_back(snapshot->out);
                if (prepared.size() > assignment->targets.size()) return false;
                phase = Phase::prepare;
            } else if (std::holds_alternative<o::Commit>(operation.node)) return false;
            continue;
        }
        if (phase == Phase::prepare) {
            if (const auto* snapshot = std::get_if<o::PrepareValue>(&operation.node)) {
                prepared.push_back(snapshot->out);
                if (prepared.size() > assignment->targets.size()) return false;
                continue;
            }
            if (prepared.size() != assignment->targets.size()) return false;
            phase = Phase::commit;
        }
        const auto* write = std::get_if<o::Commit>(&operation.node);
        if (!write || committed >= assignment->targets.size() ||
            write->target.value != assignment->targets[committed].value ||
            write->prepared.value != prepared[committed].value) return false;
        ++committed;
        if (committed == assignment->targets.size()) assignment = nullptr;
    }
    return assignment == nullptr;
}

jh::meta::expected<bool, CompileError> verify_impl(const o::Program& p) {
    if (p.types.size() < 2 || p.operations.empty() || p.entry >= p.operations.size() ||
        p.value_types.size() != p.value_count || p.place_types.size() != p.place_count ||
        p.procedure_entry.size() != p.procedure_parameters.size() ||
        (!p.source_procedures.empty() &&
         p.source_procedures.size() != p.procedure_entry.size()))
        return fail<bool>(CompileError::invalid_semantic_ast);
    for (const auto& procedure : p.source_procedures)
        if (procedure.source_id &&
            procedure.source_name.empty())
            return fail<bool>(CompileError::invalid_semantic_ast);
    if (p.types[0].kind != o::TypeKind::int32 || p.types[1].kind != o::TypeKind::boolean)
        return fail<bool>(CompileError::invalid_semantic_ast);
    for (std::size_t i = 0; i < p.types.size(); ++i) {
        const auto& type = p.types[i];
        switch (type.kind) {
        case o::TypeKind::int32:
        case o::TypeKind::boolean:
            if (i > 1) return fail<bool>(CompileError::invalid_semantic_ast);
            break;
        case o::TypeKind::array:
            if (type.element.value >= i || type.length == 0)
                return fail<bool>(CompileError::invalid_semantic_ast);
            break;
        case o::TypeKind::record:
            if (type.fields.empty()) return fail<bool>(CompileError::invalid_semantic_ast);
            for (std::size_t f = 0; f < type.fields.size(); ++f) {
                if (type.fields[f].type.value >= i || type.fields[f].name.empty())
                    return fail<bool>(CompileError::invalid_semantic_ast);
                for (std::size_t prior = 0; prior < f; ++prior)
                    if (type.fields[prior].name == type.fields[f].name)
                        return fail<bool>(CompileError::invalid_semantic_ast);
            }
            break;
        default: return fail<bool>(CompileError::invalid_semantic_ast);
        }
    }
    std::vector<std::uint64_t> sizes(p.types.size(), 1);
    for (std::size_t i = 0; i < p.types.size(); ++i) {
        const auto& type = p.types[i];
        if (type.kind == o::TypeKind::array)
            sizes[i] = sizes[type.element] * static_cast<std::uint64_t>(type.length);
        else if (type.kind == o::TypeKind::record) {
            sizes[i] = 0;
            for (const auto& field : type.fields) sizes[i] += sizes[field.type];
        }
        if (sizes[i] > static_cast<std::uint64_t>(max_memory_cells))
            return fail<bool>(CompileError::program_too_large);
    }
    for (const auto& symbol : p.symbols)
        if (symbol.type.value >= p.types.size()) return fail<bool>(CompileError::invalid_semantic_ast);
    std::uint64_t static_cells = 0;
    for (const auto& symbol : p.symbols) {
        if (symbol.static_cells &&
            ((symbol.kind != o::SymbolKind::constant &&
              symbol.kind != o::SymbolKind::global &&
              symbol.kind != o::SymbolKind::output) ||
             symbol.static_cells->size() != sizes[symbol.type]))
            return fail<bool>(CompileError::invalid_semantic_ast);
        static_cells += sizes[symbol.type];
        if (static_cells > max_memory_cells) return fail<bool>(CompileError::program_too_large);
    }
    for (auto type : p.value_types)
        if (type.value >= p.types.size()) return fail<bool>(CompileError::invalid_semantic_ast);
    for (auto type : p.place_types)
        if (type.value >= p.types.size()) return fail<bool>(CompileError::invalid_semantic_ast);
    for (std::size_t i = 0; i < p.procedure_entry.size(); ++i)
        if (p.procedure_entry[i] >= p.operations.size() || p.procedure_entry[i] <= p.entry ||
            (i != 0 && p.procedure_entry[i] <= p.procedure_entry[i - 1]))
            return fail<bool>(CompileError::invalid_semantic_ast);
    for (const auto& params : p.procedure_parameters)
        for (auto id : params) if (id >= p.symbols.size()) return fail<bool>(CompileError::invalid_semantic_ast);
    const auto count = p.operations.size();
    std::vector<Access> accesses;
    accesses.reserve(count);
    for (const auto& operation : p.operations) {
        if (operation.site.value >= p.source_sites.size()) return fail<bool>(CompileError::invalid_semantic_ast);
        if (p.source_sites[operation.site].end < p.source_sites[operation.site].begin || !effect_ok(operation))
            return fail<bool>(CompileError::invalid_semantic_ast);
        auto used = access(operation.node);
        for (auto id : used.values) if (id.value >= p.value_count) return fail<bool>(CompileError::invalid_semantic_ast);
        for (auto id : used.places) if (id.value >= p.place_count) return fail<bool>(CompileError::invalid_semantic_ast);
        if (used.value_def && used.value_def->value >= p.value_count) return fail<bool>(CompileError::invalid_semantic_ast);
        if (used.place_def && used.place_def->value >= p.place_count) return fail<bool>(CompileError::invalid_semantic_ast);
        if (const auto* x = std::get_if<o::LocateRoot>(&operation.node);
            x && x->root >= p.symbols.size())
            return fail<bool>(CompileError::invalid_semantic_ast);
        if (const auto* x = std::get_if<o::InitSymbol>(&operation.node);
            x && x->symbol >= p.symbols.size())
            return fail<bool>(CompileError::invalid_semantic_ast);
        if (const auto* x = std::get_if<o::Scalar>(&operation.node); x && x->type.value >= p.types.size())
            return fail<bool>(CompileError::invalid_semantic_ast);
        if (const auto* x = std::get_if<o::ConstructRecord>(&operation.node); x && x->type.value >= p.types.size())
            return fail<bool>(CompileError::invalid_semantic_ast);
        if (const auto* x = std::get_if<o::ConstructArrayList>(&operation.node); x && x->type.value >= p.types.size())
            return fail<bool>(CompileError::invalid_semantic_ast);
        if (const auto* x = std::get_if<o::ConstructArrayRepeat>(&operation.node); x && x->type.value >= p.types.size())
            return fail<bool>(CompileError::invalid_semantic_ast);
        if (const auto* x = std::get_if<o::BranchFalse>(&operation.node); x && x->target >= count)
            return fail<bool>(CompileError::invalid_semantic_ast);
        if (const auto* x = std::get_if<o::BranchTrue>(&operation.node); x && x->target >= count)
            return fail<bool>(CompileError::invalid_semantic_ast);
        if (const auto* x = std::get_if<o::Jump>(&operation.node); x && x->target >= count)
            return fail<bool>(CompileError::invalid_semantic_ast);
        if (!type_ok(p, operation.node)) return fail<bool>(CompileError::invalid_semantic_ast);
        accesses.push_back(std::move(used));
    }
    std::vector<std::uint8_t> definitions(p.value_count);
    std::vector<std::optional<std::int32_t>> scalar_values(p.value_count);
    for (std::size_t pc = 0; pc < count; ++pc) {
        if (accesses[pc].value_def) {
            const auto id = accesses[pc].value_def->value;
            if (definitions[id] < 2) ++definitions[id];
            if (const auto* scalar = std::get_if<o::Scalar>(&p.operations[pc].node))
                scalar_values[id] = scalar->value;
        }
    }
    for (const auto& operation : p.operations) {
        const auto* binary = std::get_if<o::Binary>(&operation.node);
        if (!binary || !binary->divisor_nonzero) continue;
        const auto right = binary->right.value;
        if (definitions[right] != 1 || !scalar_values[right] ||
            *scalar_values[right] == 0)
            return fail<bool>(CompileError::invalid_semantic_ast);
    }
    if (!commit_regions_ok(p)) return fail<bool>(CompileError::invalid_semantic_ast);
    // Must-definition dataflow. Procedure entries are separate roots; Call is
    // a fallthrough for this local analysis and parameters reside in symbols.
    const auto width = static_cast<std::size_t>(p.value_count) + static_cast<std::size_t>(p.place_count);
    std::vector<std::vector<std::uint8_t>> in(count, std::vector<std::uint8_t>(width, 1));
    std::vector<std::uint8_t> seen(count);
    std::queue<std::size_t> work;
    const auto seed = [&](std::size_t pc) {
        in[pc].assign(width, 0); seen[pc] = 1; work.push(pc);
    };
    seed(p.entry);
    for (auto pc : p.procedure_entry) if (!seen[pc]) seed(pc);
    while (!work.empty()) {
        const auto pc = work.front(); work.pop();
        auto state = in[pc];
        if (accesses[pc].value_def) state[accesses[pc].value_def->value] = 1;
        if (accesses[pc].place_def) state[p.value_count + accesses[pc].place_def->value] = 1;
        const auto propagate = [&](std::size_t next) {
            if (next >= count) return;
            bool changed = !seen[next];
            if (!seen[next]) { in[next] = state; seen[next] = 1; }
            else for (std::size_t i = 0; i < width; ++i) {
                const auto both = static_cast<std::uint8_t>(in[next][i] & state[i]);
                if (both != in[next][i]) { in[next][i] = both; changed = true; }
            }
            if (changed) work.push(next);
        };
        const auto& node = p.operations[pc].node;
        if (const auto* jump = std::get_if<o::Jump>(&node)) propagate(jump->target);
        else if (const auto* branch_false = std::get_if<o::BranchFalse>(&node)) {
            if (pc + 1 >= count) return fail<bool>(CompileError::invalid_semantic_ast);
            propagate(branch_false->target); propagate(pc + 1);
        } else if (const auto* branch_true = std::get_if<o::BranchTrue>(&node)) {
            if (pc + 1 >= count) return fail<bool>(CompileError::invalid_semantic_ast);
            propagate(branch_true->target); propagate(pc + 1);
        } else if (!std::holds_alternative<o::Halt>(node) && !std::holds_alternative<o::Trap>(node) &&
                   !std::holds_alternative<o::Return>(node)) {
            if (pc + 1 >= count) return fail<bool>(CompileError::invalid_semantic_ast);
            propagate(pc + 1);
        }
    }
    for (std::size_t pc = 0; pc < count; ++pc) if (seen[pc]) {
        for (auto id : accesses[pc].values)
            if (!in[pc][id.value]) return fail<bool>(CompileError::invalid_semantic_ast);
        for (auto id : accesses[pc].places)
            if (!in[pc][p.value_count + id.value]) return fail<bool>(CompileError::invalid_semantic_ast);
    }
    return true;
}
} // namespace

OpVerifier::Result OpVerifier::verify(const backends::subleq_target::op_ir::Program& program) noexcept {
    try { return verify_impl(program); }
    catch (const std::bad_alloc&) { return jh::meta::unexpected{CompileError::out_of_memory}; }
    catch (...) { return jh::meta::unexpected{CompileError::internal_error}; }
}
} // namespace facio::compiler::backends::subleq_target
