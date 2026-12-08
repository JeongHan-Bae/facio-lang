#include "candidate_resolver.hpp"

#include <new>

namespace facio::compiler::implementations {
namespace {
namespace a = domain::ast;
namespace s = domain::semantic_ast;

std::optional<s::SymbolId> formal_symbol(const s::Program& source,
                                         const a::Parameter& formal) {
    for (s::SymbolId id = 0; id < source.symbols.size(); ++id) {
        const auto& symbol = source.symbols[id];
        if (symbol.compile_time_only && symbol.name == formal.name &&
            symbol.source.begin == formal.source.begin &&
            symbol.source.end == formal.source.end)
            return id;
    }
    return std::nullopt;
}
} // namespace

CandidateResolver::Result CandidateResolver::select(
    const s::Program& source, const DependentGraph& dependencies,
    std::uint32_t use_id, const std::vector<MidValue>& arguments,
    MidConstevalLimits limits,
    const std::vector<std::vector<s::TypeId>>* concrete_signatures) noexcept {
    const auto origin = use_id < dependencies.uses.size()
        ? dependencies.uses[use_id].source : domain::SourceSpan{};
    try {
        if (use_id >= dependencies.uses.size())
            return CompileFailure{CompileError::invalid_semantic_ast, origin, {}};
        const auto& use = dependencies.uses[use_id];
        if (arguments.size() != use.arguments.size())
            return CompileFailure{CompileError::arity_mismatch, origin, {}};
        std::vector<std::uint32_t> matches;
        bool matching_signature = false;
        for (const auto candidate_id : use.candidates) {
            if (candidate_id >= dependencies.candidates.size())
                return CompileFailure{CompileError::invalid_semantic_ast, origin, {}};
            const auto& candidate = dependencies.candidates[candidate_id];
            if (candidate.declaration >= source.syntax.templates.size())
                return CompileFailure{CompileError::invalid_semantic_ast, origin, {}};
            const auto& definition = source.syntax.templates[candidate.declaration];
            if (definition.value_formals.size() != arguments.size())
                return CompileFailure{CompileError::invalid_semantic_ast, origin, {}};
            std::vector<PrerequisiteBinding> bindings;
            bindings.reserve(arguments.size());
            bool types_match = true;
            for (std::size_t index = 0; index < arguments.size(); ++index) {
                const auto symbol = formal_symbol(source, definition.value_formals[index]);
                if (!symbol) {
                    return CompileFailure{CompileError::invalid_semantic_ast,
                        definition.value_formals[index].source, {}};
                }
                const auto expected_type =
                    concrete_signatures &&
                        candidate_id < concrete_signatures->size() &&
                        (*concrete_signatures)[candidate_id].size() ==
                            arguments.size()
                    ? (*concrete_signatures)[candidate_id][index]
                    : source.symbols[*symbol].type;
                if (arguments[index].type != expected_type) {
                    types_match = false;
                    break;
                }
                bindings.push_back({*symbol, arguments[index]});
            }
            if (!types_match) continue;
            matching_signature = true;
            if (candidate.predicate) {
                auto satisfied = PrerequisiteEvaluator::evaluate(source,
                    *candidate.predicate, bindings, limits);
                if (!satisfied) return satisfied.error();
                if (satisfied->type != 1 ||
                    (satisfied->scalar != 0 && satisfied->scalar != 1))
                    return CompileFailure{CompileError::type_mismatch,
                        source.syntax.expressions[*candidate.predicate].source, {}};
                if (satisfied->scalar == 0) continue;
            }
            matches.push_back(candidate_id);
        }
        if (matches.empty())
            return CompileFailure{matching_signature ? CompileError::template_no_match
                                                     : CompileError::type_mismatch, origin, {}};
        if (matches.size() > 1) {
            CompileFailure ambiguous{CompileError::template_ambiguity, origin, {}};
            for (const auto id : matches)
                ambiguous.related_origins.push_back(dependencies.candidates[id].head);
            return ambiguous;
        }
        return matches.front();
    } catch (const std::bad_alloc&) {
        return CompileFailure{CompileError::out_of_memory, origin, {}};
    } catch (...) {
        return CompileFailure{CompileError::internal_error, origin, {}};
    }
}

} // namespace facio::compiler::implementations
