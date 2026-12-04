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
    unknown_type, unknown_name, duplicate_name, type_mismatch,
    invalid_literal, invalid_constant, constant_trap, invalid_array_length,
    invalid_field, invalid_control, arity_mismatch, overlapping_target,
    readonly_target, recursive_type, recursive_call, consteval_effect,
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
};

struct CompileOptions {
    bool optimize_mid_constants = true;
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
