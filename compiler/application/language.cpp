#include "language.hpp"

#include "../adapters/flex_bison/flex_scanner.hpp"
#include "../adapters/flex_bison/bison_parser.hpp"
#include "../implementations/semantic_ast/builder.hpp"
#include "../implementations/ir_generation/generator.hpp"
#include "../implementations/ir_generation/pruner.hpp"
#include "../implementations/ir_generation/semantic_compactor.hpp"
#include "../implementations/ir_generation/sanitizer.hpp"
#include "../implementations/lowering/mid_lowering.hpp"
#include "../implementations/lowering/mid_verifier.hpp"
#include "../implementations/lowering/mid_consteval_pass.hpp"
#include "../implementations/lowering/mid_scalar_facts.hpp"
#include "../implementations/lowering/into_expander.hpp"
#include "../implementations/lowering/mid_runtime_code_pruner.hpp"
#include "../implementations/lowering/mid_runtime_pruner.hpp"
#include "../implementations/lowering/mid_call_binding_planner.hpp"
#include "../implementations/lowering/mid_transparent_scope_simplifier.hpp"
#include "../implementations/lowering/mid_projection_simplifier.hpp"
#include "../implementations/lowering/mid_dead_store_eliminator.hpp"
#include "../implementations/lowering/mid_zero_write_eliminator.hpp"
#include "../implementations/template_resolution/definition_validator.hpp"

#include <cstddef>
#include <utility>

namespace facio::compiler {
const char* compile_error_name(CompileError error) noexcept {
    switch (error) {
    case CompileError::syntax: return "FacIO syntax error";
    case CompileError::empty_assembly: return "assembly has no instructions";
    case CompileError::unreachable_statement: return "statement after halt() is unreachable";
    case CompileError::unsupported_feature: return "language feature is not implemented in this compiler version";
    case CompileError::unknown_type: return "unknown type";
    case CompileError::unknown_name: return "unknown name";
    case CompileError::duplicate_name: return "duplicate name";
    case CompileError::duplicate_input_root: return "program declares more than one input root";
    case CompileError::duplicate_output_root: return "program declares more than one output root";
    case CompileError::type_mismatch: return "type mismatch";
    case CompileError::invalid_literal: return "invalid integer literal";
    case CompileError::invalid_constant: return "expression is not a compile-time constant";
    case CompileError::constant_trap: return "compile-time constant would trap";
    case CompileError::invalid_array_length: return "array length must be a positive constant";
    case CompileError::template_no_match: return "no template candidate satisfies its constraint";
    case CompileError::template_ambiguity: return "template_ambiguity";
    case CompileError::template_signature_mismatch: return "conflicting template family declarations";
    case CompileError::invalid_field: return "invalid record field";
    case CompileError::invalid_control: return "invalid control statement context";
    case CompileError::arity_mismatch: return "argument or assignment count mismatch";
    case CompileError::overlapping_target: return "assignment targets overlap";
    case CompileError::readonly_target: return "assignment target is read-only";
    case CompileError::invalid_output_use: return "output formal requires a direct whole-value assignment";
    case CompileError::invalid_output_actual: return "output argument must name a writable place";
    case CompileError::header_target_not_must_read: return "header condition can finish without reading its declared object";
    case CompileError::for_step_not_writing_target: return "for step must write its header object";
    case CompileError::literal_false_while: return "literal_false_while: direct false literal in while condition";
    case CompileError::empty_loop_body: return "empty_loop_body: body has no surviving effect or control transfer";
    case CompileError::host_only_loop_body: return "host_only_loop_body: loop body only suspends or interacts with the host";
    case CompileError::output_missing_write: return "output formal is not written exactly once on every normal exit";
    case CompileError::output_repeated_write: return "output formal may be written more than once";
    case CompileError::recursive_type: return "recursive by-value struct type";
    case CompileError::recursive_call: return "recursive callable dependency";
    case CompileError::cyclic_compile_time_dependency: return "cyclic compile-time dependency";
    case CompileError::consteval_effect: return "consteval function uses a runtime effect";
    case CompileError::consteval_fuel_exhausted: return "consteval execution fuel exhausted";
    case CompileError::consteval_memory_exhausted: return "consteval temporary memory exhausted";
    case CompileError::consteval_aggregate_limit_exhausted: return "consteval aggregate exceeds size limit";
    case CompileError::consteval_call_depth_exhausted: return "consteval call depth exhausted";
    case CompileError::consteval_missing_return: return "consteval function reached end without a return";
    case CompileError::consteval_array_bounds: return "consteval array index out of bounds";
    case CompileError::consteval_division_by_zero: return "consteval division by zero";
    case CompileError::invalid_semantic_ast: return "invalid semantic AST input";
    case CompileError::source_too_large: return "source is too large";
    case CompileError::program_too_large: return "program exceeds supported size";
    case CompileError::out_of_memory: return "out of memory";
    case CompileError::internal_error: return "internal compiler error";
    }
    return "unknown compile error";
}
} // namespace facio::compiler

namespace facio::compiler::application {
namespace {
CompileFailure failure(CompileError code, domain::SourceSpan origin = {}) noexcept {
    return {code, origin};
}
}

namespace {
template <class ScannerAdapter, class ParserAdapter>
requires ports::Scanner<ScannerAdapter> && ports::Parser<ParserAdapter>
struct CompilerPipeline {
    ScannerAdapter scanner;
    ParserAdapter parser;

    LanguageResult run(std::string_view source, CompileOptions options) noexcept {
        auto tokens = scanner.scan(source);
        if (!tokens) return failure(tokens.error());
        auto ast = parser.parse(*tokens);
        if (!ast) return ast.error();
        auto source_types = implementations::SourceTypeAcyclicity::check(*ast);
        if (auto* cycle = std::get_if<CompileFailure>(&source_types)) return std::move(*cycle);
        auto source_calls = implementations::SourceCallAcyclicity::check(*ast);
        if (auto* cycle = std::get_if<CompileFailure>(&source_calls)) return std::move(*cycle);
        auto definitions = implementations::TemplateDefinitionValidator::validate(*ast);
        if (!definitions) return definitions.error();
        auto dependencies = implementations::DependentGraphCollector::collect(*ast);
        if (!dependencies) return dependencies.error();
        auto semantic = implementations::SemanticAstBuilder::build(
            std::move(*ast), options.max_template_instances, &*dependencies,
            {options.max_consteval_steps, options.max_consteval_temporary_cells,
             options.max_consteval_aggregate_cells, options.max_consteval_call_depth});
        if (!semantic) return semantic.error();
        auto compacted = implementations::SemanticAstCompactor::compact(*semantic);
        if (!compacted) return failure(compacted.error());
        auto high = implementations::HighIrGenerator::generate(*compacted);
        if (!high) return failure(high.error());
        auto sanitized = implementations::HighIrSanitizer::validate_types(*high);
        if (auto* cycle = std::get_if<CompileFailure>(&sanitized)) return std::move(*cycle);
        auto high_calls = implementations::HighIrSanitizer::validate_calls(*high);
        if (auto* cycle = std::get_if<CompileFailure>(&high_calls)) return std::move(*cycle);
        auto pruned = implementations::HighIrPruner::prune(std::move(*high));
        if (!pruned) return failure(pruned.error());
        auto middle = implementations::MidLowering::lower(std::move(*pruned));
        if (!middle) return failure(middle.error());
        auto optimized = implementations::MidConstantOptimizer::optimize(*middle);
        if (!optimized) return failure(optimized.error());
        auto plan = implementations::MidConstantAnalysis::analyze(*middle);
        if (!plan) return failure(plan.error());
        auto mid_verified = implementations::MidVerifier::verify(*middle);
        if (!mid_verified) return failure(mid_verified.error());
        auto evaluated = implementations::MidConstevalPass::execute(*middle, *plan, {
            options.max_consteval_steps,
            options.max_consteval_temporary_cells,
            options.max_consteval_aggregate_cells,
            options.max_consteval_call_depth,
        });
        if (const auto* error = std::get_if<implementations::MidCompileFailure>(&evaluated))
            return failure(error->code, error->origin);
        auto simplified = implementations::MidConstevalSimplifier::simplify(*middle, *plan);
        if (!simplified) return failure(simplified.error());
        auto scalar_facts = implementations::MidScalarFacts::refresh(*middle);
        if (!scalar_facts) return failure(scalar_facts.error());
        auto expanded = implementations::IntoExpander::expand(
            std::move(*middle), options.max_into_expansions);
        if (!expanded) return expanded.error();
        const auto scalar_round_limit = expanded->typed.values.size();
        for (std::size_t round = 0; round <= scalar_round_limit; ++round) {
            scalar_facts = implementations::MidScalarFacts::refresh(*expanded);
            if (!scalar_facts) return failure(scalar_facts.error());
            const auto previous_count = expanded->typed.values.size();
            auto projected = implementations::MidProjectionSimplifier::simplify(*expanded);
            if (!projected) return failure(projected.error());
            const auto revised = implementations::MidScalarFacts::refresh(*expanded);
            if (!revised) return failure(revised.error());
            if (!*revised && expanded->typed.values.size() == previous_count)
                break;
            if (round == scalar_round_limit)
                return failure(CompileError::program_too_large);
        }
        auto runtime_pruned = implementations::MidRuntimeCodePruner::prune(*expanded);
        if (!runtime_pruned) return failure(runtime_pruned.error());
        auto graph_pruned = implementations::MidRuntimePruner::prune_export(*expanded);
        if (!graph_pruned) return failure(graph_pruned.error());
        auto compressed = implementations::MidTransparentScopeSimplifier::simplify(*expanded);
        if (!compressed) return failure(compressed.error());
        graph_pruned = implementations::MidRuntimePruner::prune_export(*expanded);
        if (!graph_pruned) return failure(graph_pruned.error());
        const auto convergence_limit = expanded->code.size() +
            expanded->typed.values.size() + 1;
        bool converged = false;
        // A fact discovered after projection must be consumed by another projection pass.
        bool pending_projection = false;
        for (std::size_t round = 0; round < convergence_limit; ++round) {
            scalar_facts = implementations::MidScalarFacts::refresh(*expanded);
            if (!scalar_facts) return failure(scalar_facts.error());
            auto eliminated = implementations::MidDeadStoreEliminator::eliminate(*expanded);
            if (!eliminated) return failure(eliminated.error());
            auto after_elimination = implementations::MidScalarFacts::refresh(*expanded);
            if (!after_elimination) return failure(after_elimination.error());
            if (!pending_projection && !*scalar_facts && !*eliminated &&
                !*after_elimination) {
                converged = true;
                break;
            }
            auto projected = implementations::MidProjectionSimplifier::simplify(*expanded);
            if (!projected) return failure(projected.error());
            auto after_projection = implementations::MidScalarFacts::refresh(*expanded);
            if (!after_projection) return failure(after_projection.error());
            pending_projection = *after_projection;
            runtime_pruned = implementations::MidRuntimeCodePruner::prune(*expanded);
            if (!runtime_pruned) return failure(runtime_pruned.error());
            graph_pruned = implementations::MidRuntimePruner::prune_export(*expanded);
            if (!graph_pruned) return failure(graph_pruned.error());
        }
        if (!converged) return failure(CompileError::program_too_large);
        auto omitted = implementations::MidZeroWriteEliminator::eliminate(*expanded);
        if (!omitted) return failure(omitted.error());
        auto bindings = implementations::MidCallBindingPlanner::normalize(*expanded);
        if (!bindings) return failure(bindings.error());
        graph_pruned = implementations::MidRuntimePruner::prune_export(*expanded);
        if (!graph_pruned) return failure(graph_pruned.error());
        for (auto& symbol : expanded->typed.symbols)
            symbol.local_constant_cells.reset();
        auto final_check = implementations::MidVerifier::verify_final_export(*expanded);
        if (!final_check) return failure(final_check.error());
        return std::move(*expanded);
    }
};
} // namespace

LanguageResult compile_language(std::string_view source, CompileOptions options) noexcept {
    return CompilerPipeline<adapters::FlexScanner, adapters::BisonParser>{}.run(source, options);
}

} // namespace facio::compiler::application

namespace facio::compiler {
CompileResult compile(std::string_view source, CompileOptions options) noexcept {
    return application::compile_language(source, options);
}
} // namespace facio::compiler
