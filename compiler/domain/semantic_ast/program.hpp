#pragma once

#include "../ast/program.hpp"
#include "../scope/scope.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace facio::compiler::domain::semantic_ast {

using TypeId = std::uint32_t;
using SymbolId = std::uint32_t;
using ProcedureId = std::uint32_t;

enum class TypeKind : std::uint8_t { int32, boolean, record, array };
struct Field { std::string name; TypeId type; SourceSpan source; };
struct Type {
    TypeKind kind;
    std::string name;
    TypeId element = 0;
    std::uint32_t length = 0;
    std::vector<Field> fields;
    SourceSpan source{};
};

enum class SymbolKind : std::uint8_t { constant, global, input, output, local, parameter };
enum class ConstState : std::uint8_t { unknown, known, would_trap };
struct Constant {
    ConstState state = ConstState::unknown;
    std::int32_t value = 0;
    SourceSpan trap_origin{};
};
struct ConstantValue {
    TypeId type = 0;
    std::int32_t scalar = 0;
    std::vector<std::pair<std::string, ConstantValue>> fields;
    std::vector<ConstantValue> elements;
    std::uint32_t repeat_count = 0;
};
struct Symbol {
    std::string name;
    TypeId type;
    SymbolKind kind;
    Constant constant;
    SourceSpan source;
    std::optional<ConstantValue> evaluated;
    bool compile_time_only = false;
    bool materialized_binding = false;
    bool declared_readonly = false;
    bool effective_readonly = false;
};
struct Expression {
    TypeId type;
    Constant constant;
    std::optional<SymbolId> binding;
    bool compile_time_evaluable;
    bool may_trap;
    SourceSpan source;
    std::optional<ConstantValue> evaluated;
    bool source_eligible = false;
};
struct Place {
    TypeId type;
    SymbolId root;
    bool writable;
    bool may_trap;
    SourceSpan source;
};
struct Statement {
    bool may_trap;
    bool may_suspend;
    bool needs_dynamic_overlap_check;
    SourceSpan source;
    std::vector<std::optional<ast::PlaceId>> output_actuals;
};
struct Procedure {
    std::string name;
    std::vector<TypeId> parameters;
    ast::BlockId body;
    SourceSpan source;
    std::vector<ast::ParameterMode> parameter_modes;
    std::vector<SymbolId> parameter_symbols;
};
struct ConstevalFunction {
    std::string name;
    TypeId result;
    std::vector<TypeId> parameters;
    ast::BlockId body;
    SourceSpan source;
    std::vector<SymbolId> parameter_symbols;
};

// Each fact vector has the same index as its raw AST arena. The raw tree remains
// owned here so IRGen can preserve every source operation without re-parsing.
struct Program {
    ast::Program syntax;
    std::vector<Type> types;
    std::vector<Symbol> symbols;
    std::vector<std::optional<SymbolId>> global_symbols;
    std::optional<SymbolId> input_root;
    std::optional<SymbolId> output_root;
    std::vector<std::vector<SymbolId>> block_symbols;
    std::vector<std::optional<Expression>> expressions;
    std::vector<std::optional<Place>> places;
    std::vector<std::optional<Statement>> statements;
    std::vector<std::optional<SymbolId>> statement_header_symbols;
    std::vector<scope::Scope> scopes;
    std::vector<std::optional<scope::ScopeId>> block_scopes;
    std::vector<std::optional<scope::ScopeId>> statement_scopes;
    std::vector<std::optional<scope::ScopeId>> statement_header_scopes;
    std::vector<std::optional<scope::ScopeId>> statement_iteration_scopes;
    std::vector<Procedure> procedures;
    std::vector<ConstevalFunction> consteval_functions;
    std::uint32_t frame_effects = 0;
    std::uint32_t yield_effects = 0;
};

} // namespace facio::compiler::domain::semantic_ast
