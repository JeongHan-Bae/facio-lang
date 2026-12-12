#include "mid_scope_access.hpp"

#include <algorithm>
#include <optional>
#include <ranges>
#include <stack>
#include <variant>
#include <vector>

namespace facio::compiler::implementations {
namespace {
namespace h = domain::typed_ir;
namespace m = domain::mid_ir;
namespace sc = domain::scope;

class AccessVerifier {
public:
    explicit AccessVerifier(const m::Program& program) : program_(program) {}

    [[nodiscard]] bool run() const {
        if (program_.typed.scopes.empty()) return true;
        if (program_.code_scopes.size() != program_.code.size()) return false;
        for (std::size_t pc = 0; pc < program_.code.size(); ++pc) {
            const auto scope = program_.code_scopes[pc];
            if (!scope || *scope >= program_.typed.scopes.size()) return false;
            const auto& instruction = program_.code[pc];
            switch (instruction.op) {
            case m::Op::enter_block:
                if (!initializations(*scope, instruction.operand)) return false;
                break;
            case m::Op::execute_assignment:
            case m::Op::call:
                if (!statement(*scope, instruction.operand)) return false;
                break;
            case m::Op::check_places:
                if (instruction.operand >= program_.place_checks.size()) return false;
                for (const auto place : program_.place_checks[instruction.operand].places)
                    if (!check_place(*scope, place, false)) return false;
                break;
            case m::Op::branch_false:
                if (!expression(*scope, instruction.operand)) return false;
                break;
            default: break;
            }
        }
        return true;
    }

private:
    const m::Program& program_;

    [[nodiscard]] bool in_ancestry(sc::ScopeId scope, h::SymbolId symbol) const {
        while (scope < program_.typed.scopes.size()) {
            const auto& current = program_.typed.scopes[scope];
            if (std::ranges::find(current.bindings, symbol) !=
                current.bindings.end()) return true;
            if (!current.parent) break;
            scope = *current.parent;
        }
        return false;
    }

    [[nodiscard]] bool global(h::SymbolId symbol) const {
        if (symbol >= program_.typed.symbols.size() ||
            program_.typed.scopes.empty()) return false;
        const auto& object = program_.typed.symbols[symbol];
        const auto kind = object.kind;
        if (kind == h::SymbolKind::constant &&
            (object.static_cells ||
             (symbol < program_.constants.size() && program_.constants[symbol])))
            return true;
        return (kind == h::SymbolKind::global ||
                kind == h::SymbolKind::input ||
                kind == h::SymbolKind::output ||
                kind == h::SymbolKind::constant) &&
            std::ranges::find(program_.typed.scopes[0].bindings, symbol) !=
                program_.typed.scopes[0].bindings.end();
    }

    [[nodiscard]] bool borrowed_for_preparation(
        sc::ScopeId scope, h::SymbolId symbol) const {
        const auto& current = program_.typed.scopes[scope];
        for (const auto& clone : program_.typed.scopes)
            for (const auto& binding : clone.generated_bindings) {
                if (binding.preparation_scope >= program_.typed.scopes.size() ||
                    binding.caller_scope >= program_.typed.scopes.size()) return false;
                const auto& preparation =
                    program_.typed.scopes[binding.preparation_scope];
                if (current.owner_kind == preparation.owner_kind &&
                    current.owner == preparation.owner &&
                    in_ancestry(binding.caller_scope, symbol))
                    return true;
            }
        return false;
    }

    [[nodiscard]] bool borrowed_for_clone(
        sc::ScopeId scope, h::SymbolId symbol) const {
        const auto& current = program_.typed.scopes[scope];
        if (current.owner_kind != sc::OwnerKind::procedure) return false;
        for (const auto& clone : program_.typed.scopes) {
            if (clone.owner_kind != current.owner_kind ||
                clone.owner != current.owner) continue;
            for (const auto& binding : clone.generated_bindings) {
                if (binding.preparation_scope >= program_.typed.scopes.size())
                    return false;
                const auto& preparation =
                    program_.typed.scopes[binding.preparation_scope];
                if (std::ranges::find(preparation.bindings, symbol) !=
                    preparation.bindings.end()) return true;
            }
        }
        return false;
    }

    [[nodiscard]] bool readable(sc::ScopeId scope, h::SymbolId symbol) const {
        return global(symbol) || in_ancestry(scope, symbol) ||
            borrowed_for_preparation(scope, symbol) ||
            borrowed_for_clone(scope, symbol);
    }

    [[nodiscard]] bool bound_place(sc::ScopeId scope, h::PlaceId place) const {
        const auto& current = program_.typed.scopes[scope];
        if (current.owner_kind != sc::OwnerKind::procedure) return false;
        for (const auto& owner_scope : program_.typed.scopes)
            if (owner_scope.owner_kind == current.owner_kind &&
                owner_scope.owner == current.owner &&
                std::ranges::any_of(owner_scope.generated_bindings,
                    [&](const sc::GeneratedBinding& binding) {
                        return binding.place == place;
                    })) return true;
        return false;
    }

    [[nodiscard]] bool expression(sc::ScopeId scope, h::ExprId root,
                                   std::optional<std::size_t> plan_index =
                                       std::nullopt) const {
        std::stack<h::ExprId, std::vector<h::ExprId>> pending;
        std::vector<bool> seen(program_.typed.values.size());
        pending.push(root);
        while (!pending.empty()) {
            const auto id = pending.top();
            pending.pop();
            if (id >= program_.typed.values.size()) return false;
            if (seen[id]) continue;
            seen[id] = true;
            const auto& node = program_.typed.values[id].node;
            if (const auto* read = std::get_if<h::Read>(&node)) {
                if (!readable(scope, read->symbol)) return false;
                if (plan_index) {
                    const auto& plans = program_.typed.scopes[scope].initializations;
                    for (std::size_t i = *plan_index; i < plans.size(); ++i)
                        if (plans[i].symbol == read->symbol) return false;
                }
            } else if (const auto* projected =
                           std::get_if<h::ProjectedRead>(&node)) {
                if (!readable(scope, projected->root)) return false;
                if (plan_index) {
                    const auto& plans = program_.typed.scopes[scope].initializations;
                    for (std::size_t i = *plan_index; i < plans.size(); ++i)
                        if (plans[i].symbol == projected->root) return false;
                }
                for (const auto& step : projected->steps)
                    if (const auto* index = std::get_if<h::IndexStep>(&step))
                        pending.push(index->index);
            } else if (const auto* group = std::get_if<h::Group>(&node)) {
                pending.push(group->inner);
            } else if (const auto* unary = std::get_if<h::Unary>(&node)) {
                pending.push(unary->operand);
            } else if (const auto* binary = std::get_if<h::Binary>(&node)) {
                pending.push(binary->right);
                pending.push(binary->left);
            } else if (const auto* field = std::get_if<h::ExtractField>(&node)) {
                pending.push(field->base);
            } else if (const auto* index = std::get_if<h::CheckedIndex>(&node)) {
                pending.push(index->index);
                pending.push(index->base);
            } else if (const auto* record = std::get_if<h::ConstructRecord>(&node)) {
                for (const auto& member : record->fields)
                    pending.push(member.value);
            } else if (const auto* list = std::get_if<h::ConstructArrayList>(&node)) {
                for (const auto element : list->elements) pending.push(element);
            } else if (const auto* repeat = std::get_if<h::ConstructArrayRepeat>(&node)) {
                pending.push(repeat->count);
                pending.push(repeat->value);
            } else if (std::holds_alternative<h::ConstevalCall>(node)) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] bool check_place(sc::ScopeId scope, h::PlaceId id,
                                   bool writes) const {
        if (id >= program_.typed.places.size()) return false;
        const auto& place = program_.typed.places[id];
        if (place.root >= program_.typed.symbols.size()) return false;
        if (writes ? !(global(place.root) ||
                       in_ancestry(scope, place.root) ||
                       bound_place(scope, id))
                   : !readable(scope, place.root) && !bound_place(scope, id))
            return false;
        for (const auto& step : place.steps)
            if (const auto* index = std::get_if<h::IndexStep>(&step))
                if (!expression(scope, index->index)) return false;
        return true;
    }

    [[nodiscard]] bool initializations(sc::ScopeId scope, h::BlockId block) const {
        if (program_.typed.scopes[scope].block != block) return false;
        const auto& plans = program_.typed.scopes[scope].initializations;
        for (std::size_t i = 0; i < plans.size(); ++i) {
            if (plans[i].extent && !expression(scope, *plans[i].extent, i))
                return false;
            if (plans[i].initializer &&
                !expression(scope, *plans[i].initializer, i))
                return false;
        }
        return true;
    }

    [[nodiscard]] bool statement(sc::ScopeId scope, h::StmtId id) const {
        if (id >= program_.typed.statements.size()) return false;
        const auto& item = program_.typed.statements[id];
        for (const auto place : item.evaluation.locate_targets_first)
            if (!check_place(scope, place, true)) return false;
        for (const auto value : item.evaluation.evaluate_values_second)
            if (!expression(scope, value)) return false;
        if (const auto* assign = std::get_if<h::Assign>(&item.node))
            return check_place(scope, assign->target, true) &&
                expression(scope, assign->value);
        if (const auto* parallel = std::get_if<h::ParallelAssign>(&item.node)) {
            for (const auto place : parallel->targets)
                if (!check_place(scope, place, true)) return false;
            for (const auto value : parallel->values)
                if (!expression(scope, value)) return false;
        }
        if (const auto* unpack = std::get_if<h::Unpack>(&item.node)) {
            for (const auto& binding : unpack->bindings)
                if (!check_place(scope, binding.target, true)) return false;
            return expression(scope, unpack->value);
        }
        if (const auto* call = std::get_if<h::Call>(&item.node)) {
            for (const auto value : call->arguments)
                if (!expression(scope, value)) return false;
            for (const auto& binding : call->bindings) {
                if (const auto* snapshot = std::get_if<h::SnapshotArgument>(&binding)) {
                    if (!expression(scope, snapshot->value)) return false;
                } else if (!check_place(scope,
                               std::get<h::BorrowArgument>(binding).source, false))
                    return false;
            }
            for (const auto& place : call->output_actuals)
                if (place && !check_place(scope, *place, true)) return false;
        }
        return true;
    }
};
} // namespace

bool mid_scope_access_valid(const m::Program& program) {
    return AccessVerifier{program}.run();
}

} // namespace facio::compiler::implementations
