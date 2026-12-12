#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace facio::compiler {

struct SourceOrigin {
    std::uint32_t begin;
    std::uint32_t end;
};

enum class CompileError {
    syntax, empty_assembly, unreachable_statement, unsupported_feature,
    unknown_type, unknown_name, duplicate_name, duplicate_input_root,
    duplicate_output_root, type_mismatch,
    invalid_literal, invalid_constant, constant_trap, invalid_array_length,
    template_no_match, template_ambiguity, template_signature_mismatch,
    invalid_field, invalid_control, arity_mismatch, overlapping_target,
    readonly_target, invalid_output_use, invalid_output_actual,
    header_target_not_must_read, for_step_not_writing_target,
    literal_false_while, empty_loop_body, host_only_loop_body,
    output_missing_write, output_repeated_write,
    recursive_type, recursive_call, cyclic_compile_time_dependency, consteval_effect,
    consteval_fuel_exhausted, consteval_memory_exhausted,
    consteval_aggregate_limit_exhausted, consteval_call_depth_exhausted,
    consteval_missing_return, consteval_array_bounds,
    consteval_division_by_zero, invalid_semantic_ast, source_too_large,
    program_too_large, out_of_memory, internal_error,
};

[[nodiscard]] const char* compile_error_name(CompileError error) noexcept;

struct DependencyStep {
    std::string from;
    std::string to;
    SourceOrigin source;
};

struct DependencyCycle {
    std::vector<DependencyStep> steps;
};

struct CompileFailure {
    CompileError code;
    SourceOrigin origin;
    std::vector<DependencyCycle> cycles;
    std::vector<SourceOrigin> related_origins;
};

struct CompileOptions {
    std::uint32_t max_into_expansions = 10'000;
    std::uint32_t max_template_instances = 4'096;
    std::uint64_t max_consteval_steps = 4'000'000;
    std::uint64_t max_consteval_temporary_cells = 4'000'000;
    std::uint64_t max_consteval_aggregate_cells = 1'000'000;
    std::uint32_t max_consteval_call_depth = 64;
};

template <class Value>
class CompileOutcome {
public:
    CompileOutcome(Value value) : state_(std::move(value)) {}
    CompileOutcome(CompileFailure error) : state_(std::move(error)) {}
    [[nodiscard]] bool has_value() const noexcept {
        return std::holds_alternative<Value>(state_);
    }
    [[nodiscard]] explicit operator bool() const noexcept { return has_value(); }
    [[nodiscard]] const Value* operator->() const { return &std::get<Value>(state_); }
    [[nodiscard]] Value* operator->() { return &std::get<Value>(state_); }
    [[nodiscard]] const Value& operator*() const { return std::get<Value>(state_); }
    [[nodiscard]] Value& operator*() { return std::get<Value>(state_); }
    [[nodiscard]] CompileFailure error() const { return std::get<CompileFailure>(state_); }
private:
    std::variant<Value, CompileFailure> state_;
};

} // namespace facio::compiler
