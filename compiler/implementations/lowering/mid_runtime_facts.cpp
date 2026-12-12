#include "mid_runtime_facts.hpp"

#include "mid_verifier.hpp"

#include <algorithm>
#include <iterator>
#include <limits>
#include <new>
#include <optional>
#include <stack>
#include <utility>
#include <variant>

namespace facio::compiler::implementations {
namespace {
namespace h = domain::typed_ir;
namespace m = domain::mid_ir;

template<class T>
jh::meta::expected<T, CompileError> invalid() {
    return jh::meta::unexpected{CompileError::invalid_semantic_ast};
}

using Effect = InstructionFacts;

[[nodiscard]] RootSet intersection(const RootSet& left,
                                   const RootSet& right) {
    RootSet result;
    std::set_intersection(left.begin(), left.end(), right.begin(), right.end(),
                          std::inserter(result, result.end()));
    return result;
}

[[nodiscard]] std::set<ValueVersion> intersection(
    const std::set<ValueVersion>& left,
    const std::set<ValueVersion>& right) {
    std::set<ValueVersion> result;
    std::set_intersection(left.begin(), left.end(), right.begin(), right.end(),
                          std::inserter(result, result.end()));
    return result;
}

template<class Set>
void append(Set& target, const Set& source) {
    target.insert(source.begin(), source.end());
}

class Collector {
public:
    explicit Collector(const m::Program& program) : program_(program) {}

    [[nodiscard]] std::optional<Effect> instruction(std::uint32_t pc) const {
        const auto& operation = program_.code[pc];
        Effect effect;
        switch (operation.op) {
        case m::Op::enter_block: {
            if (!program_.code_scopes[pc]) return std::nullopt;
            const auto scope = *program_.code_scopes[pc];
            if (scope >= program_.typed.scopes.size()) return std::nullopt;
            for (const auto& plan : program_.typed.scopes[scope].initializations) {
                if (plan.symbol >= program_.typed.symbols.size() ||
                    (plan.initializer && !read(*plan.initializer, effect)))
                    return std::nullopt;
                if (!plan.omit_default_zero) effect.writes.insert(plan.symbol);
                // MustDef proves a replacement for the entry value. A default
                // zero write cannot prove that the same write may be elided.
                if (plan.initializer) effect.defines.insert(plan.symbol);
            }
            break;
        }
        case m::Op::execute_assignment: {
            if (operation.operand >= program_.typed.statements.size())
                return std::nullopt;
            const auto& statement = program_.typed.statements[operation.operand];
            effect.may_trap |= statement.may_trap;
            if (const auto* assign = std::get_if<h::Assign>(&statement.node)) {
                h::SymbolId root = 0;
                bool whole = false;
                if (!place(assign->target, effect, root, whole) ||
                    !read(assign->value, effect)) return std::nullopt;
                effect.writes.insert(root);
                if (assign->op != h::AssignOp::replace)
                    effect.reads.insert(root);
                if (whole && assign->op == h::AssignOp::replace) {
                    effect.defines.insert(root);
                    if (!effect.may_trap) {
                        const auto& value = program_.typed.values[assign->value];
                        if (const auto* source = std::get_if<h::Read>(&value.node);
                            source && source->symbol != root)
                            effect.copy = ValueVersion{root, source->symbol};
                    }
                }
            } else if (const auto* parallel =
                           std::get_if<h::ParallelAssign>(&statement.node)) {
                for (const auto target : parallel->targets) {
                    h::SymbolId root = 0;
                    bool whole = false;
                    if (!place(target, effect, root, whole)) return std::nullopt;
                    effect.writes.insert(root);
                    if (whole) effect.defines.insert(root);
                }
                for (const auto value : parallel->values)
                    if (!read(value, effect)) return std::nullopt;
            } else if (const auto* unpack =
                           std::get_if<h::Unpack>(&statement.node)) {
                if (!read(unpack->value, effect)) return std::nullopt;
                for (const auto& binding : unpack->bindings) {
                    h::SymbolId root = 0;
                    bool whole = false;
                    if (!place(binding.target, effect, root, whole))
                        return std::nullopt;
                    effect.writes.insert(root);
                    if (whole) effect.defines.insert(root);
                }
            } else return std::nullopt;
            break;
        }
        case m::Op::check_places:
            if (operation.operand >= program_.place_checks.size())
                return std::nullopt;
            for (const auto place_id :
                 program_.place_checks[operation.operand].places) {
                h::SymbolId root = 0;
                bool whole = false;
                if (!place(place_id, effect, root, whole)) return std::nullopt;
            }
            break;
        case m::Op::call: {
            if (operation.operand >= program_.typed.statements.size())
                return std::nullopt;
            const auto* call = std::get_if<h::Call>(
                &program_.typed.statements[operation.operand].node);
            if (!call || call->procedure >= program_.typed.procedures.size())
                return std::nullopt;
            effect.callee = call->procedure;
            for (const auto argument : call->arguments)
                if (!read(argument, effect)) return std::nullopt;
            for (const auto& binding : call->bindings) {
                if (const auto* snapshot = std::get_if<h::SnapshotArgument>(&binding)) {
                    if (!read(snapshot->value, effect)) return std::nullopt;
                } else {
                    h::SymbolId root = 0;
                    bool whole = false;
                    if (!place(std::get<h::BorrowArgument>(binding).source,
                               effect, root, whole)) return std::nullopt;
                    effect.reads.insert(root);
                }
            }
            for (const auto& actual : call->output_actuals) {
                if (!actual) continue;
                h::SymbolId root = 0;
                bool whole = false;
                if (!place(*actual, effect, root, whole)) return std::nullopt;
                effect.writes.insert(root);
            }
            break;
        }
        case m::Op::branch_false:
        case m::Op::return_value:
            if (!read(operation.operand, effect)) return std::nullopt;
            break;
        case m::Op::present:
            effect.may_publish = true;
            effect.may_suspend = true;
            for (h::SymbolId id = 0; id < program_.typed.symbols.size(); ++id)
                if (program_.typed.symbols[id].kind == h::SymbolKind::output)
                    effect.reads.insert(id);
                else if (program_.typed.symbols[id].kind == h::SymbolKind::input)
                    effect.writes.insert(id);
            break;
        case m::Op::wait_input:
            effect.may_suspend = true;
            for (h::SymbolId id = 0; id < program_.typed.symbols.size(); ++id)
                if (program_.typed.symbols[id].kind == h::SymbolKind::input) {
                    effect.reads.insert(id);
                    effect.writes.insert(id);
                }
            break;
        case m::Op::yield:
            effect.may_suspend = true;
            break;
        case m::Op::trap:
        case m::Op::missing_return:
            effect.may_trap = true;
            break;
        case m::Op::jump:
        case m::Op::return_void:
        case m::Op::halt:
            break;
        }
        return effect;
    }

private:
    const m::Program& program_;

    [[nodiscard]] bool read(h::ExprId id, Effect& effect) const {
        if (id >= program_.typed.values.size()) return false;
        std::stack<h::ExprId, std::vector<h::ExprId>> pending;
        std::vector<bool> seen(program_.typed.values.size());
        pending.push(id);
        while (!pending.empty()) {
            const auto current = pending.top();
            pending.pop();
            if (current >= seen.size()) return false;
            if (seen[current]) continue;
            seen[current] = true;
            const auto& value = program_.typed.values[current];
            effect.may_trap |= value.may_trap;
            if (const auto* source = std::get_if<h::Read>(&value.node)) {
                if (source->symbol >= program_.typed.symbols.size()) return false;
                effect.reads.insert(source->symbol);
            } else if (const auto* projected =
                           std::get_if<h::ProjectedRead>(&value.node)) {
                if (projected->root >= program_.typed.symbols.size()) return false;
                effect.reads.insert(projected->root);
                for (const auto& step : projected->steps)
                    if (const auto* index = std::get_if<h::IndexStep>(&step))
                        pending.push(index->index);
            } else if (const auto* group = std::get_if<h::Group>(&value.node)) {
                pending.push(group->inner);
            } else if (const auto* unary = std::get_if<h::Unary>(&value.node)) {
                pending.push(unary->operand);
            } else if (const auto* binary = std::get_if<h::Binary>(&value.node)) {
                pending.push(binary->right);
                pending.push(binary->left);
            } else if (const auto* field =
                           std::get_if<h::ExtractField>(&value.node)) {
                pending.push(field->base);
            } else if (const auto* index =
                           std::get_if<h::CheckedIndex>(&value.node)) {
                pending.push(index->index);
                pending.push(index->base);
            } else if (const auto* record =
                           std::get_if<h::ConstructRecord>(&value.node)) {
                for (const auto& member : record->fields)
                    pending.push(member.value);
            } else if (const auto* list =
                           std::get_if<h::ConstructArrayList>(&value.node)) {
                for (const auto element : list->elements) pending.push(element);
            } else if (const auto* repeat =
                           std::get_if<h::ConstructArrayRepeat>(&value.node)) {
                pending.push(repeat->count);
                pending.push(repeat->value);
            } else if (const auto* call =
                           std::get_if<h::ConstevalCall>(&value.node)) {
                for (const auto argument : call->arguments) pending.push(argument);
            }
        }
        return true;
    }

    [[nodiscard]] bool place(h::PlaceId id, Effect& effect,
                             h::SymbolId& root, bool& whole) const {
        if (id >= program_.typed.places.size()) return false;
        const auto& destination = program_.typed.places[id];
        if (destination.root >= program_.typed.symbols.size()) return false;
        root = destination.root;
        whole = destination.steps.empty();
        effect.may_trap |= destination.may_trap;
        for (const auto& step : destination.steps)
            if (const auto* index = std::get_if<h::IndexStep>(&step))
                if (!read(index->index, effect)) return false;
        return true;
    }
};

[[nodiscard]] bool same(const OwnerEffects& left,
                        const OwnerEffects& right) {
    return left.may_read == right.may_read &&
        left.may_write == right.may_write &&
        left.may_trap == right.may_trap &&
        left.may_suspend == right.may_suspend &&
        left.may_publish == right.may_publish;
}

void combine(OwnerEffects& target, const OwnerEffects& source) {
    append(target.may_read, source.may_read);
    append(target.may_write, source.may_write);
    target.may_trap |= source.may_trap;
    target.may_suspend |= source.may_suspend;
    target.may_publish |= source.may_publish;
}

[[nodiscard]] std::size_t owner_of(const m::BasicBlock& block) {
    return block.owner_kind == domain::scope::OwnerKind::entry
        ? 0 : static_cast<std::size_t>(block.owner) + 1;
}

[[nodiscard]] std::set<ValueVersion> version_transfer(
    const std::set<ValueVersion>& input,
    const std::vector<Effect>& effects,
    const m::BasicBlock& block,
    const m::Program& program) {
    auto versions = input;
    for (std::uint32_t pc = block.begin; pc < block.end; ++pc) {
        if (program.code[pc].op == m::Op::enter_block &&
            program.code_scopes[pc]) {
            const auto scope = *program.code_scopes[pc];
            if (scope < program.typed.scopes.size())
                for (const auto root : program.typed.scopes[scope].bindings)
                    std::erase_if(versions, [&](const ValueVersion& fact) {
                        return fact.destination == root || fact.source == root;
                    });
        }
        for (const auto root : effects[pc].writes)
            std::erase_if(versions, [&](const ValueVersion& fact) {
                return fact.destination == root || fact.source == root;
            });
        if (effects[pc].copy) versions.insert(*effects[pc].copy);
    }
    return versions;
}

[[nodiscard]] RootSet edge_invalidated(const m::Program& program,
                                       const m::ControlEdge& edge) {
    RootSet invalidated;
    for (const auto scope : edge.exited)
        if (scope < program.typed.scopes.size())
            invalidated.insert(program.typed.scopes[scope].bindings.begin(),
                               program.typed.scopes[scope].bindings.end());
    for (const auto scope : edge.entered)
        if (scope < program.typed.scopes.size())
            invalidated.insert(program.typed.scopes[scope].bindings.begin(),
                               program.typed.scopes[scope].bindings.end());
    return invalidated;
}

[[nodiscard]] std::set<ValueVersion> edge_versions(
    const std::set<ValueVersion>& input, const RootSet& invalidated) {
    auto result = input;
    std::erase_if(result, [&](const ValueVersion& fact) {
        return invalidated.contains(fact.destination) ||
               invalidated.contains(fact.source);
    });
    return result;
}

[[nodiscard]] RootSet edge_definitions(const RootSet& input,
                                       const RootSet& invalidated) {
    auto result = input;
    for (const auto root : invalidated) result.erase(root);
    return result;
}
} // namespace

namespace {
[[nodiscard]] MidRuntimeFacts::Result analyze_impl(
    const m::Program& program, bool verify_export) noexcept {
    try {
        if (verify_export) {
            auto verified = MidVerifier::verify_export(program);
            if (!verified) return jh::meta::unexpected{verified.error()};
        }
        RuntimeFacts report;
        const auto owner_count = program.typed.procedures.size() + 1;
        report.owners.resize(owner_count);
        report.blocks.resize(program.blocks.size());
        Collector collector{program};
        std::vector<Effect> effects;
        effects.reserve(program.code.size());
        for (std::uint32_t pc = 0; pc < program.code.size(); ++pc) {
            auto effect = collector.instruction(pc);
            if (!effect) return invalid<RuntimeFacts>();
            effects.push_back(std::move(*effect));
        }
        std::vector<OwnerEffects> direct(owner_count);
        std::vector<std::vector<h::ProcedureId>> calls(owner_count);
        for (const auto& block : program.blocks) {
            const auto owner = owner_of(block);
            if (owner >= owner_count) return invalid<RuntimeFacts>();
            for (std::uint32_t pc = block.begin; pc < block.end; ++pc) {
                append(direct[owner].may_read, effects[pc].reads);
                append(direct[owner].may_write, effects[pc].writes);
                direct[owner].may_trap |= effects[pc].may_trap;
                direct[owner].may_suspend |= effects[pc].may_suspend;
                direct[owner].may_publish |= effects[pc].may_publish;
                if (effects[pc].callee)
                    calls[owner].push_back(*effects[pc].callee);
            }
        }
        report.owners = direct;
        bool changed = false;
        for (std::size_t round = 0; round <= owner_count; ++round) {
            changed = false;
            for (std::size_t owner = 0; owner < owner_count; ++owner) {
                auto next = direct[owner];
                for (const auto callee : calls[owner]) {
                    if (callee + 1 >= owner_count)
                        return invalid<RuntimeFacts>();
                    combine(next, report.owners[callee + 1]);
                }
                if (!same(next, report.owners[owner])) {
                    report.owners[owner] = std::move(next);
                    changed = true;
                }
            }
            if (!changed) break;
        }
        if (changed) return invalid<RuntimeFacts>();
        for (auto& effect : effects)
            if (effect.callee) {
                const auto& summary = report.owners[*effect.callee + 1];
                append(effect.reads, summary.may_read);
                append(effect.writes, summary.may_write);
                effect.may_trap |= summary.may_trap;
                effect.may_suspend |= summary.may_suspend;
                effect.may_publish |= summary.may_publish;
            }
        std::vector<m::BlockId> block_at(program.code.size());
        for (m::BlockId id = 0; id < program.blocks.size(); ++id)
            for (std::uint32_t pc = program.blocks[id].begin;
                 pc < program.blocks[id].end; ++pc)
                block_at[pc] = id;
        std::vector<std::uint8_t> initial_entry(program.blocks.size());
        initial_entry[block_at[program.entry]] = 1;
        for (const auto entry : program.procedure_entry)
            initial_entry[block_at[entry]] = 1;
        using Predecessor = std::pair<m::BlockId, std::size_t>;
        std::vector<std::vector<Predecessor>> predecessors(
            program.blocks.size());
        for (m::BlockId id = 0; id < program.blocks.size(); ++id)
            for (std::size_t edge_id = 0;
                 edge_id < program.blocks[id].successors.size(); ++edge_id) {
                const auto& edge = program.blocks[id].successors[edge_id];
                if (edge.target >= predecessors.size())
                    return invalid<RuntimeFacts>();
                predecessors[edge.target].emplace_back(id, edge_id);
            }
        std::vector<std::vector<m::BlockId>> callers(
            program.typed.procedures.size());
        for (const auto& block : program.blocks)
            if (block.call_target && block.resume_pc) {
                if (*block.call_target >= program.blocks.size() ||
                    *block.resume_pc >= program.code.size())
                    return invalid<RuntimeFacts>();
                const auto& callee = program.blocks[*block.call_target];
                if (callee.owner_kind != domain::scope::OwnerKind::procedure ||
                    callee.owner >= callers.size())
                    return invalid<RuntimeFacts>();
                callers[callee.owner].push_back(block_at[*block.resume_pc]);
            }
        std::vector<std::vector<m::BlockId>> return_successors(
            program.blocks.size());
        for (m::BlockId id = 0; id < program.blocks.size(); ++id) {
            const auto& block = program.blocks[id];
            if (block.owner_kind == domain::scope::OwnerKind::procedure &&
                program.code[block.end - 1].op == m::Op::return_void) {
                if (block.owner >= callers.size())
                    return invalid<RuntimeFacts>();
                return_successors[id] = callers[block.owner];
            }
        }
        for (m::BlockId id = 0; id < program.blocks.size(); ++id) {
            const auto& block = program.blocks[id];
            auto& facts = report.blocks[id];
            for (std::uint32_t pc = block.begin; pc < block.end; ++pc) {
                for (const auto root : effects[pc].reads)
                    if (!facts.local_must_def.contains(root))
                        facts.use_before_def.insert(root);
                append(facts.may_write, effects[pc].writes);
                append(facts.local_must_def, effects[pc].defines);
            }
        }
        const auto symbols = program.typed.symbols.size();
        if (program.blocks.size() >
            (std::numeric_limits<std::size_t>::max() - 1) / (symbols + 1))
            return jh::meta::unexpected{CompileError::program_too_large};
        const auto max_rounds = program.blocks.size() * (symbols + 1) + 1;
        bool stable = false;
        for (std::size_t round = 0; round < max_rounds; ++round) {
            stable = true;
            for (m::BlockId id = 0; id < program.blocks.size(); ++id) {
                auto& facts = report.blocks[id];
                RootSet must_in;
                std::set<ValueVersion> versions_in;
                if (!initial_entry[id] && !predecessors[id].empty()) {
                    const auto [first_source, first_edge_id] =
                        predecessors[id].front();
                    const auto& first_edge =
                        program.blocks[first_source].successors[first_edge_id];
                    const auto first_invalidated =
                        edge_invalidated(program, first_edge);
                    must_in = edge_definitions(
                        report.blocks[first_source].must_def_out,
                        first_invalidated);
                    versions_in = edge_versions(
                        report.blocks[first_source].versions_out,
                        first_invalidated);
                    for (std::size_t index = 1; index < predecessors[id].size(); ++index) {
                        const auto [source, edge_id] = predecessors[id][index];
                        const auto invalidated = edge_invalidated(
                            program, program.blocks[source].successors[edge_id]);
                        must_in = intersection(must_in,
                            edge_definitions(report.blocks[source].must_def_out,
                                             invalidated));
                        versions_in = intersection(versions_in,
                            edge_versions(report.blocks[source].versions_out,
                                          invalidated));
                    }
                }
                RootSet must_out = must_in;
                append(must_out, facts.local_must_def);
                auto versions_out = version_transfer(versions_in, effects,
                                                      program.blocks[id], program);
                RootSet live_out;
                for (const auto& edge : program.blocks[id].successors)
                    append(live_out, report.blocks[edge.target].live_in);
                for (const auto continuation : return_successors[id])
                    append(live_out, report.blocks[continuation].live_in);
                RootSet live_in = facts.use_before_def;
                for (const auto root : live_out)
                    if (!facts.local_must_def.contains(root))
                        live_in.insert(root);
                if (must_in != facts.must_def_in ||
                    must_out != facts.must_def_out ||
                    versions_in != facts.versions_in ||
                    versions_out != facts.versions_out ||
                    live_in != facts.live_in || live_out != facts.live_out) {
                    facts.must_def_in = std::move(must_in);
                    facts.must_def_out = std::move(must_out);
                    facts.versions_in = std::move(versions_in);
                    facts.versions_out = std::move(versions_out);
                    facts.live_in = std::move(live_in);
                    facts.live_out = std::move(live_out);
                    stable = false;
                }
            }
            if (stable) break;
        }
        if (!stable) return invalid<RuntimeFacts>();
        report.instructions = std::move(effects);
        return report;
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}
} // namespace

MidRuntimeFacts::Result MidRuntimeFacts::analyze(
    const m::Program& program) noexcept {
    return analyze_impl(program, true);
}

MidRuntimeFacts::Result MidRuntimeFacts::analyze_verified_structure(
    const m::Program& program) noexcept {
    return analyze_impl(program, false);
}

} // namespace facio::compiler::implementations
