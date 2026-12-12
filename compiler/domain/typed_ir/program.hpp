#pragma once

#include "../scope/scope.hpp"

#include "../tokens/token.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace facio::compiler::domain::typed_ir {

using TypeId = std::uint32_t;
using SymbolId = std::uint32_t;
using ExprId = std::uint32_t;
using PlaceId = std::uint32_t;
using StmtId = std::uint32_t;
using BlockId = std::uint32_t;
using ProcedureId = std::uint32_t;

enum class TypeKind : std::uint8_t { int32, boolean, record, array };
struct Field { std::string name; TypeId type; SourceSpan source; };
struct Type {
    TypeKind kind;
    std::string name;
    TypeId element;
    std::uint32_t length;
    std::vector<Field> fields;
    SourceSpan source;
};
enum class SymbolKind : std::uint8_t { constant, global, input, output, local, parameter };
struct Symbol {
    std::string name;
    TypeId type;
    SymbolKind kind;
    bool known;
    std::int32_t known_value;
    SourceSpan source;
    std::optional<std::vector<std::int32_t>> static_cells;
    bool compile_time_only = false;
    bool declared_readonly = false;
    bool effective_readonly = false;
    bool generated_preparation = false;
    // Private evaluated data for explicit local constants; cleared before Mid IR export.
    std::optional<std::vector<std::int32_t>> local_constant_cells;
};

enum class UnaryOp : std::uint8_t { negate, logical_not };
enum class BinaryOp : std::uint8_t {
    add, subtract, multiply, divide, modulo,
    less, less_equal, greater, greater_equal,
    equal, not_equal, logical_and, logical_or,
};
struct FieldStep { std::string name; SourceSpan source; };
struct IndexStep { ExprId index; SourceSpan source; };
using PlaceStep = std::variant<FieldStep, IndexStep>;

struct Integer { std::string digits; };
struct Boolean { bool value; };
struct ZeroValue {};
// Only the optimized public Mid IR creates these normalized value operations.
struct MaterializedScalar { std::int32_t value; };
struct ProjectedRead { SymbolId root; std::vector<PlaceStep> steps; };
struct Read { SymbolId symbol; };
struct Group { ExprId inner; };
struct Unary { UnaryOp op; ExprId operand; };
struct Binary { BinaryOp op; ExprId left; ExprId right; };
struct ExtractField { ExprId base; std::string name; };
struct CheckedIndex { ExprId base; ExprId index; };
struct FieldValue { std::string name; ExprId value; SourceSpan source; };
struct ConstructRecord { std::string type_name; std::vector<FieldValue> fields; };
struct ConstructArrayList { std::vector<ExprId> elements; };
struct ConstructArrayRepeat { ExprId value; ExprId count; bool evaluate_value_once = true; };
struct ConstevalCall { std::string name; std::vector<ExprId> arguments; };
using ValueNode = std::variant<Integer, Boolean, ZeroValue, Read, Group, Unary, Binary,
                               ExtractField, CheckedIndex, ConstructRecord,
                               ConstructArrayList, ConstructArrayRepeat, ConstevalCall,
                               MaterializedScalar, ProjectedRead>;
enum class ConstState : std::uint8_t { unknown, known, would_trap };
struct Value {
    ValueNode node;
    TypeId type;
    ConstState constant_state;
    std::int32_t known_value;
    SourceSpan trap_origin;
    bool compile_time_evaluable;
    bool may_trap;
    SourceSpan source;
};

struct Place {
    SymbolId root;
    std::vector<PlaceStep> steps;
    TypeId type;
    bool may_trap;
    SourceSpan source;
};

enum class AssignOp : std::uint8_t { replace, add, subtract };
enum class ParameterMode : std::uint8_t { value, into };
struct Assign { PlaceId target; AssignOp op; ExprId value; };
struct ParallelAssign { std::vector<PlaceId> targets; std::vector<ExprId> values; };
struct UnpackBinding { std::string field; PlaceId target; SourceSpan source; };
struct Unpack { std::vector<UnpackBinding> bindings; ExprId value; };
struct SnapshotArgument { ExprId value; };
struct BorrowArgument { PlaceId source; SourceSpan capture; };
using CallArgument = std::variant<SnapshotArgument, BorrowArgument>;
struct Call {
    ProcedureId procedure;
    std::vector<ExprId> arguments;
    std::vector<std::optional<PlaceId>> output_actuals;
    // Final public Mid IR has one authoritative, source-ordered binding per
    // ordinary formal. Before binding normalization, arguments are source values.
    std::vector<CallArgument> bindings;
    // The source position survives into-parameter removal; bindings use the
    // compact ordinary-parameter position instead.
    std::vector<std::uint32_t> original_argument_indices;
};
enum class IntrinsicKind : std::uint8_t { present, yield, halt, wait_input, trap };
struct Intrinsic { IntrinsicKind kind; };
struct If {
    ExprId condition;
    BlockId then_block;
    std::optional<StmtId> else_branch;
    std::optional<BlockId> header_block = std::nullopt;
};
struct While { ExprId condition; BlockId body; };
struct For { BlockId header_block; ExprId condition; StmtId step; BlockId body; };
struct Return { std::optional<ExprId> value = std::nullopt; };
struct Break {};
struct Continue {};
struct BlockStatement { BlockId block; };
using StatementNode = std::variant<Assign, ParallelAssign, Unpack, Call, Intrinsic,
                                   If, While, For, Return, Break, Continue, BlockStatement>;
enum class CommitPolicy : std::uint8_t { none, validate_then_commit };
enum class AssignmentPhase : std::uint8_t {
    locate_targets, check_target_disjointness, capture_old_value,
    evaluate_right_values, prepare_assigned_values, commit_targets,
};
struct EvaluationPlan {
    std::vector<AssignmentPhase> phases;
    std::vector<PlaceId> locate_targets_first;
    std::vector<ExprId> evaluate_values_second;
    bool freeze_target_paths = false;
    bool read_old_target_once = false;
};
struct Statement {
    StatementNode node;
    CommitPolicy commit;
    EvaluationPlan evaluation;
    bool needs_dynamic_overlap_check;
    bool may_trap;
    bool may_suspend;
    SourceSpan source;
    std::optional<std::uint32_t> preparation_argument_index;
};

struct Declaration { SymbolId symbol; std::optional<ExprId> extent; std::optional<ExprId> initializer; SourceSpan source; };
enum class GlobalKind : std::uint8_t { record, declaration };
struct GlobalItem { GlobalKind kind; std::uint32_t index; SourceSpan source; };
struct Block { std::vector<Declaration> declarations; std::vector<StmtId> statements; SourceSpan source; };
struct Procedure {
    std::string name;
    std::vector<SymbolId> parameters;
    BlockId body;
    SourceSpan source;
    std::vector<ParameterMode> parameter_modes;
    // Stable source declaration identity; it is independent of the compact
    // runtime procedure table after reachability pruning.
    std::optional<ProcedureId> source_procedure = std::nullopt;
    std::string source_name;
    std::vector<SymbolId> source_formals;
};
struct ConstevalFunction {
    std::string name;
    TypeId result;
    std::vector<SymbolId> parameters;
    BlockId body;
    SourceSpan source;
};
enum class ExitKind : std::uint8_t { halt, return_void };
struct Program {
    std::vector<scope::Scope> scopes;
    std::vector<std::optional<scope::ScopeId>> block_scopes;
    std::vector<std::optional<scope::ScopeId>> statement_scopes;
    std::vector<std::optional<scope::ScopeId>> statement_header_scopes;
    std::vector<std::optional<scope::ScopeId>> statement_iteration_scopes;
    std::vector<Type> types;
    std::vector<Symbol> symbols;
    std::vector<Value> values;
    std::vector<Place> places;
    std::vector<Statement> statements;
    std::vector<Declaration> globals;
    std::vector<GlobalItem> global_order;
    std::vector<Block> blocks;
    std::vector<Procedure> procedures;
    std::vector<ConstevalFunction> consteval_functions;
    std::vector<StmtId> entry;
    ExitKind entry_exit = ExitKind::halt;
    ExitKind procedure_exit = ExitKind::return_void;
};

} // namespace facio::compiler::domain::typed_ir

