#include "frame_layout.hpp"
#include "../../../implementations/lowering/mid_verifier.hpp"

#include <algorithm>
#include <deque>
#include <limits>
#include <new>
#include <ranges>
#include <stack>
#include <utility>
#include <variant>

namespace facio::compiler::backends::gnu89_target {
namespace {
namespace h = domain::typed_ir;
namespace m = domain::mid_ir;
namespace sc = domain::scope;

template<class T>
jh::meta::expected<T, CompileError> fail(CompileError error) {
    return jh::meta::unexpected{error};
}

[[nodiscard]] bool add(std::uint64_t a, std::uint64_t b,
                       std::uint64_t& result) noexcept {
    if (a > std::numeric_limits<std::uint64_t>::max() - b) return false;
    result = a + b;
    return true;
}

[[nodiscard]] bool multiply(std::uint64_t a, std::uint64_t b,
                            std::uint64_t& result) noexcept {
    if (b && a > std::numeric_limits<std::uint64_t>::max() / b) return false;
    result = a * b;
    return true;
}

class Planner {
public:
    Planner(const m::Program& program, std::uint64_t object_limit,
            std::uint64_t state_limit)
        : program_(program), limit_(object_limit),
          state_limit_(state_limit) {}

    StaticFrameLayout::Result run() {
        if (!implementations::MidVerifier::verify_final_export(program_) ||
            program_.typed.scopes.empty() ||
            program_.typed.scopes.front().kind != sc::ScopeKind::entry)
            return fail<FrameLayout>(CompileError::invalid_semantic_ast);
        auto widths = type_sizes();
        if (!widths) return fail<FrameLayout>(widths.error());
        layout_.type_cells = *widths;
        auto modes = binding_modes();
        if (!modes) return fail<FrameLayout>(modes.error());
        auto scoped = scope_sizes(*widths);
        if (!scoped) return fail<FrameLayout>(scoped.error());
        auto based = owner_bases();
        if (!based) return fail<FrameLayout>(based.error());
        if (!add(layout_.persistent_cells, layout_.work_cells,
                 layout_.total_object_cells) ||
            layout_.total_object_cells > limit_)
            return fail<FrameLayout>(CompileError::program_too_large);
        auto state = state_regions();
        if (!state) return fail<FrameLayout>(state.error());
        return std::move(layout_);
    }

private:
    const m::Program& program_;
    std::uint64_t limit_;
    std::uint64_t state_limit_;
    FrameLayout layout_;
    std::vector<std::uint64_t> own_;
    std::vector<bool> has_snapshot_;
    std::vector<bool> has_borrow_;

    jh::meta::expected<bool, CompileError> binding_modes() {
        has_snapshot_.resize(program_.typed.symbols.size());
        has_borrow_.resize(program_.typed.symbols.size());
        for (const auto& instruction : program_.code) {
            if (instruction.op != m::Op::call) continue;
            if (instruction.operand >= program_.typed.statements.size())
                return fail<bool>(CompileError::invalid_semantic_ast);
            const auto* call = std::get_if<h::Call>(
                &program_.typed.statements[instruction.operand].node);
            if (!call || call->procedure >= program_.typed.procedures.size())
                return fail<bool>(CompileError::invalid_semantic_ast);
            const auto& parameters = program_.typed.procedures[call->procedure].parameters;
            if (parameters.size() != call->bindings.size())
                return fail<bool>(CompileError::invalid_semantic_ast);
            for (std::size_t i = 0; i < parameters.size(); ++i) {
                const auto parameter = parameters[i];
                if (parameter >= has_borrow_.size())
                    return fail<bool>(CompileError::invalid_semantic_ast);
                if (std::holds_alternative<h::BorrowArgument>(call->bindings[i]))
                    has_borrow_[parameter] = true;
                else has_snapshot_[parameter] = true;
            }
        }
        return true;
    }

    [[nodiscard]] jh::meta::expected<std::vector<std::uint64_t>, CompileError>
    type_sizes() const {
        std::vector<std::uint64_t> widths(program_.typed.types.size());
        for (std::size_t id = 0; id < widths.size(); ++id) {
            const auto& type = program_.typed.types[id];
            std::uint64_t width = 1;
            switch (type.kind) {
            case h::TypeKind::int32:
            case h::TypeKind::boolean: break;
            case h::TypeKind::array:
                if (type.element >= id || type.length == 0 ||
                    !multiply(widths[type.element], type.length, width))
                    return fail<std::vector<std::uint64_t>>(CompileError::program_too_large);
                break;
            case h::TypeKind::record:
                width = 0;
                for (const auto& field : type.fields)
                    if (field.type >= id ||
                        !add(width, widths[field.type], width))
                        return fail<std::vector<std::uint64_t>>(
                            CompileError::program_too_large);
                break;
            }
            widths[id] = width;
        }
        return widths;
    }

    jh::meta::expected<bool, CompileError>
    scope_sizes(const std::vector<std::uint64_t>& widths) {
        const auto& typed = program_.typed;
        layout_.scope_peaks.resize(typed.scopes.size());
        layout_.scope_offsets.resize(typed.scopes.size());
        own_.resize(typed.scopes.size());
        std::vector<std::uint8_t> global_seen(typed.symbols.size());
        std::vector<std::uint8_t> bound_seen(typed.symbols.size());
        for (sc::ScopeId id = 0; id < typed.scopes.size(); ++id) {
            const auto& scope = typed.scopes[id];
            if (scope.owner_kind == sc::OwnerKind::consteval_function ||
                (scope.parent && *scope.parent >= id))
                return fail<bool>(CompileError::invalid_semantic_ast);
            if (scope.parent &&
                !add(layout_.scope_offsets[*scope.parent], own_[*scope.parent],
                     layout_.scope_offsets[id]))
                return fail<bool>(CompileError::program_too_large);
            for (const auto symbol : scope.bindings) {
                if (symbol >= typed.symbols.size() ||
                    typed.symbols[symbol].type >= widths.size())
                    return fail<bool>(CompileError::invalid_semantic_ast);
                bound_seen[symbol] = 1;
                const auto& object = typed.symbols[symbol];
                if (object.kind == h::SymbolKind::parameter &&
                    has_borrow_[symbol] && !has_snapshot_[symbol])
                    continue;
                const auto width = widths[object.type];
                if (object.kind == h::SymbolKind::global ||
                    object.kind == h::SymbolKind::input ||
                    object.kind == h::SymbolKind::output ||
                    (object.kind == h::SymbolKind::constant &&
                     scope.owner_kind == sc::OwnerKind::entry &&
                     !scope.parent)) {
                    if (scope.owner_kind != sc::OwnerKind::entry ||
                        scope.parent || global_seen[symbol]++)
                        return fail<bool>(CompileError::invalid_semantic_ast);
                    layout_.global_slots.push_back({id, symbol,
                        layout_.persistent_cells, width});
                    if (!add(layout_.persistent_cells, width,
                             layout_.persistent_cells))
                        return fail<bool>(CompileError::program_too_large);
                } else {
                    std::uint64_t offset = 0;
                    if (!add(layout_.scope_offsets[id], own_[id], offset) ||
                        !add(own_[id], width, own_[id]))
                        return fail<bool>(CompileError::program_too_large);
                    layout_.slots.push_back({id, symbol, offset, width});
                }
            }
        }
        std::vector<std::uint8_t> anonymous_addressed(typed.symbols.size());
        for (const auto& value : typed.values)
            if (const auto* projected =
                    std::get_if<h::ProjectedRead>(&value.node)) {
                const auto root = projected->root;
                if (root >= typed.symbols.size())
                    return fail<bool>(CompileError::invalid_semantic_ast);
                if (typed.symbols[root].kind == h::SymbolKind::constant &&
                    !bound_seen[root]) anonymous_addressed[root] = 1;
            }
        for (h::SymbolId id = 0; id < anonymous_addressed.size(); ++id) {
            if (!anonymous_addressed[id]) continue;
            if (typed.scopes.empty() ||
                typed.symbols[id].type >= widths.size() ||
                (!typed.symbols[id].static_cells &&
                 (id >= program_.constants.size() || !program_.constants[id])))
                return fail<bool>(CompileError::invalid_semantic_ast);
            const auto width = widths[typed.symbols[id].type];
            layout_.global_slots.push_back({0, id,
                layout_.persistent_cells, width});
            if (!add(layout_.persistent_cells, width,
                     layout_.persistent_cells))
                return fail<bool>(CompileError::program_too_large);
        }
        for (std::size_t id = typed.scopes.size(); id-- > 0;) {
            auto peak = own_[id];
            for (const auto child : typed.scopes[id].children) {
                if (child <= id || child >= typed.scopes.size())
                    return fail<bool>(CompileError::invalid_semantic_ast);
                std::uint64_t candidate = 0;
                if (!add(own_[id], layout_.scope_peaks[child], candidate))
                    return fail<bool>(CompileError::program_too_large);
                peak = std::max(peak, candidate);
            }
            layout_.scope_peaks[id] = peak;
        }
        return true;
    }

    jh::meta::expected<bool, CompileError> owner_bases() {
        const auto owner_count = program_.typed.procedures.size() + 1;
        layout_.owners.resize(owner_count);
        layout_.owners[0].cells = layout_.scope_peaks[0];
        for (std::size_t id = 0; id < program_.typed.procedures.size(); ++id) {
            const auto body = program_.typed.procedures[id].body;
            const auto root = std::ranges::find_if(program_.typed.scopes,
                [&](const sc::Scope& scope) {
                    return scope.owner_kind == sc::OwnerKind::procedure &&
                        scope.owner == id && !scope.parent &&
                        scope.kind == sc::ScopeKind::procedure &&
                        scope.block == body;
                });
            if (root == program_.typed.scopes.end())
                return fail<bool>(CompileError::invalid_semantic_ast);
            if (std::ranges::find_if(root + 1, program_.typed.scopes.end(),
                    [&](const sc::Scope& scope) {
                        return scope.owner_kind == sc::OwnerKind::procedure &&
                            scope.owner == id && !scope.parent;
                    }) != program_.typed.scopes.end())
                return fail<bool>(CompileError::invalid_semantic_ast);
            layout_.owners[id + 1].cells = layout_.scope_peaks[
                root - program_.typed.scopes.begin()];
        }
        std::vector<std::vector<std::uint32_t>> calls(owner_count);
        for (std::size_t pc = 0; pc < program_.code.size(); ++pc) {
            const auto& instruction = program_.code[pc];
            if (instruction.op != m::Op::call) continue;
            const auto* call = std::get_if<h::Call>(
                &program_.typed.statements[instruction.operand].node);
            if (!call || call->procedure >= program_.typed.procedures.size() ||
                !program_.code_scopes[pc])
                return fail<bool>(CompileError::invalid_semantic_ast);
            const auto& scope = program_.typed.scopes[*program_.code_scopes[pc]];
            const auto caller = scope.owner_kind == sc::OwnerKind::entry
                ? 0u : scope.owner + 1;
            if (caller >= owner_count)
                return fail<bool>(CompileError::invalid_semantic_ast);
            calls[caller].push_back(call->procedure + 1);
        }
        std::stack<std::uint32_t, std::vector<std::uint32_t>> pending;
        pending.push(0);
        while (!pending.empty()) {
            const auto owner = pending.top();
            pending.pop();
            if (layout_.owners[owner].reachable) continue;
            layout_.owners[owner].reachable = true;
            for (const auto callee : calls[owner]) pending.push(callee);
        }
        std::vector<std::uint32_t> indegree(owner_count);
        std::size_t reachable = 0;
        for (std::size_t owner = 0; owner < owner_count; ++owner) {
            if (!layout_.owners[owner].reachable) continue;
            ++reachable;
            for (const auto callee : calls[owner]) ++indegree[callee];
        }
        std::deque<std::uint32_t> ready;
        for (std::uint32_t owner = 0; owner < owner_count; ++owner)
            if (layout_.owners[owner].reachable && indegree[owner] == 0)
                ready.push_back(owner);
        std::size_t processed = 0;
        while (!ready.empty()) {
            const auto owner = ready.front();
            ready.pop_front();
            ++processed;
            std::uint64_t water = 0;
            if (!add(layout_.owners[owner].base, layout_.owners[owner].cells,
                     water)) return fail<bool>(CompileError::program_too_large);
            layout_.work_cells = std::max(layout_.work_cells, water);
            for (const auto callee : calls[owner]) {
                layout_.owners[callee].base =
                    std::max(layout_.owners[callee].base, water);
                if (--indegree[callee] == 0) ready.push_back(callee);
            }
        }
        if (processed != reachable)
            return fail<bool>(CompileError::invalid_semantic_ast);
        return true;
    }

    jh::meta::expected<bool, CompileError> state_regions() {
        const auto& typed = program_.typed;
        for (const auto& value : typed.values) {
            if (value.type >= layout_.type_cells.size() ||
                !add(layout_.scratch_cells,
                     layout_.type_cells[value.type], layout_.scratch_cells))
                return fail<bool>(CompileError::program_too_large);
        }
        layout_.place_cells = typed.places.size();
        layout_.formal_binding_slots.resize(typed.symbols.size());
        layout_.formal_binding_cells = std::ranges::count(has_borrow_, true);
        layout_.return_cells = layout_.owners.size() - 1;
        for (const auto& symbol : typed.symbols) {
            if (symbol.type >= layout_.type_cells.size())
                return fail<bool>(CompileError::invalid_semantic_ast);
            if (symbol.kind == h::SymbolKind::input &&
                !add(layout_.pending_input_cells,
                     layout_.type_cells[symbol.type],
                     layout_.pending_input_cells))
                return fail<bool>(CompileError::program_too_large);
            if (symbol.kind == h::SymbolKind::output &&
                !add(layout_.published_output_cells,
                     layout_.type_cells[symbol.type],
                     layout_.published_output_cells))
                return fail<bool>(CompileError::program_too_large);
        }
        // A resumable transfer preserves progress, source, destination and PC.
        layout_.transfer_cells = 4;
        layout_.published_staging_cells = layout_.published_output_cells;
        // PC, status, started, waiting, frame-valid, input versions,
        // fault sources, and the pending/pinned input buffer state.
        layout_.control_cells = 18;
        std::uint64_t cursor = layout_.persistent_cells;
        const auto region = [&](std::uint64_t cells,
                                std::uint64_t& start) {
            start = cursor;
            return add(cursor, cells, cursor);
        };
        if (!region(layout_.work_cells, layout_.work_start) ||
            !region(layout_.scratch_cells, layout_.scratch_start) ||
            !region(layout_.place_cells, layout_.place_start) ||
            !region(layout_.formal_binding_cells,
                    layout_.formal_binding_start) ||
            !region(layout_.return_cells, layout_.return_start) ||
            !region(layout_.pending_input_cells,
                    layout_.pending_input_start) ||
            !region(layout_.pending_input_cells,
                    layout_.pending_input_alternate_start) ||
            !region(layout_.published_output_cells,
                    layout_.published_output_start) ||
            !region(layout_.published_staging_cells,
                    layout_.published_staging_start) ||
            !region(layout_.transfer_cells, layout_.transfer_start) ||
            !region(layout_.control_cells, layout_.control_start))
            return fail<bool>(CompileError::program_too_large);
        layout_.total_state_cells = cursor;
        auto next_binding = layout_.formal_binding_start;
        for (h::SymbolId symbol = 0; symbol < has_borrow_.size(); ++symbol)
            if (has_borrow_[symbol])
                layout_.formal_binding_slots[symbol] = next_binding++;
        if (cursor > state_limit_ ||
            cursor > std::numeric_limits<std::uint32_t>::max())
            return fail<bool>(CompileError::program_too_large);
        auto next_return = layout_.return_start;
        for (std::size_t owner = 1; owner < layout_.owners.size(); ++owner)
            layout_.owners[owner].return_slot = next_return++;
        return true;
    }
};
} // namespace

StaticFrameLayout::Result StaticFrameLayout::plan(
    const m::Program& program, std::uint64_t max_object_cells,
    std::uint64_t max_state_cells) noexcept {
    try {
        return Planner{program, max_object_cells, max_state_cells}.run();
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

} // namespace facio::compiler::backends::gnu89_target
