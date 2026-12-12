#pragma once

#include "../tokens/token.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace facio::compiler::domain::ast {

template <typename Tag>
struct NodeId {
    std::uint32_t value;
    using tag_type [[maybe_unused]] = Tag;
    constexpr NodeId() = default;

    [[maybe_unused]] constexpr NodeId(std::uint32_t raw) noexcept : value(raw) {}
    constexpr operator std::size_t() const noexcept { return value; }
};
struct ExprTag {};
struct PlaceTag {};
struct StmtTag {};
struct BlockTag {};
using ExprId = NodeId<ExprTag>;
using PlaceId = NodeId<PlaceTag>;
using StmtId = NodeId<StmtTag>;
using BlockId = NodeId<BlockTag>;
static_assert(jh::pod::pod_like<ExprId> && jh::pod::pod_like<PlaceId> &&
              jh::pod::pod_like<StmtId> && jh::pod::pod_like<BlockId>);

enum class IntrinsicKind : std::uint8_t { present, yield, halt, wait_input, trap };
enum class UnaryOp : std::uint8_t { negate, logical_not };
enum class BinaryOp : std::uint8_t {
    add, subtract, multiply, divide, modulo,
    less, less_equal, greater, greater_equal,
    equal, not_equal, logical_and, logical_or,
};
enum class AssignOp : std::uint8_t { replace, add, subtract };
enum class Storage : std::uint8_t { ordinary, input, output };

struct TemplateArgument { ExprId value; SourceSpan source; };
struct TypeRef {
    std::string name;
    SourceSpan source;
    std::vector<TemplateArgument> template_arguments;
};
struct IntLiteral { std::string digits; };
struct BoolLiteral { bool value; };
struct Name { std::string value; };
struct Grouped { ExprId inner; };
struct Unary { UnaryOp op; ExprId operand; };
struct Binary { BinaryOp op; ExprId left; ExprId right; };
struct CallExpr {
    std::string name;
    std::vector<ExprId> arguments;
    std::vector<TemplateArgument> template_arguments;
};
struct FieldAccess { ExprId base; std::string field; };
struct IndexAccess { ExprId base; ExprId index; };
struct FieldInitializer { std::string name; ExprId value; SourceSpan source; };
struct RecordLiteral {
    std::string type_name;
    std::vector<FieldInitializer> fields;
    std::vector<TemplateArgument> template_arguments;
};
struct ArrayList { std::vector<ExprId> elements; };
struct ArrayRepeat { ExprId value; ExprId count; };
struct ZeroInitializer {};
struct BraceInitializer {
    std::vector<ExprId> elements;
    std::vector<FieldInitializer> fields;
};
using ExprNode = std::variant<IntLiteral, BoolLiteral, Name, Grouped, Unary, Binary, CallExpr,
                              FieldAccess, IndexAccess, RecordLiteral, ArrayList, ArrayRepeat,
                              ZeroInitializer, BraceInitializer>;
struct Expression { ExprNode node; SourceSpan source; };

struct FieldStep { std::string name; SourceSpan source; };
struct IndexStep { ExprId index; SourceSpan source; };
using PlaceStep = std::variant<FieldStep, IndexStep>;
struct Place { std::string root; std::vector<PlaceStep> steps; SourceSpan source; };

struct VariableDecl {
    Storage storage;
    TypeRef type;
    std::string name;
    std::optional<ExprId> extent;
    std::optional<ExprId> initializer;
    SourceSpan source;
};
struct ConstantDecl {
    TypeRef type;
    std::string name;
    ExprId value;
    SourceSpan source;
    std::optional<ExprId> extent = std::nullopt;
};
struct FieldDecl { TypeRef type; std::string name; std::optional<ExprId> extent; SourceSpan source; };
struct StructDef { std::string name; std::vector<FieldDecl> fields; SourceSpan source; };
enum class ParameterMode : std::uint8_t { value, into };
struct Parameter {
    TypeRef type;
    std::string name;
    SourceSpan source;
    std::optional<ExprId> extent = std::nullopt;
    ParameterMode mode = ParameterMode::value;
    bool declared_const = false;
    std::optional<SourceSpan> const_source = std::nullopt;
};
struct ConstevalFunction {
    TypeRef result_type;
    std::optional<ExprId> result_extent;
    std::string name;
    std::vector<Parameter> parameters;
    BlockId body;
    SourceSpan source;
};
using GlobalItem = std::variant<VariableDecl, ConstantDecl, StructDef, ConstevalFunction>;
using LocalDecl = std::variant<VariableDecl, ConstantDecl>;
struct Procedure { std::string name; std::vector<Parameter> parameters; BlockId body; SourceSpan source; };
using TemplatableDecl = std::variant<StructDef, Procedure, ConstevalFunction>;
struct TemplateDecl {
    std::vector<Parameter> value_formals;
    std::optional<ExprId> constraint;
    TemplatableDecl declaration;
    SourceSpan source;
    SourceSpan head_source;
    std::optional<SourceSpan> constraint_source;
};

struct Assignment { PlaceId target; AssignOp op; ExprId value; };
struct ParallelAssignment { std::vector<PlaceId> targets; std::vector<ExprId> values; };
struct UnpackBinding { std::string field; PlaceId target; SourceSpan source; };
struct Unpack { std::vector<UnpackBinding> bindings; ExprId value; };
struct Call {
    std::string name;
    std::vector<ExprId> arguments;
    std::vector<TemplateArgument> template_arguments;
};
struct IntrinsicCall { IntrinsicKind kind; SourceSpan source; };
struct If {
    ExprId condition;
    BlockId then_block;
    std::optional<StmtId> else_branch;
    std::optional<VariableDecl> header = std::nullopt;
};
struct While { ExprId condition; BlockId body; };
struct For { VariableDecl header; ExprId condition; StmtId step; BlockId body; };
struct Return { std::optional<ExprId> value = std::nullopt; };
struct Break {};
struct Continue {};
struct BlockStatement { BlockId block; };
using StmtNode = std::variant<Assignment, ParallelAssignment, Unpack, Call,
                              IntrinsicCall, If, While, For, Return, Break, Continue,
                              BlockStatement>;
struct Statement { StmtNode node; SourceSpan source; };
struct Block { std::vector<LocalDecl> declarations; std::vector<StmtId> statements; SourceSpan source; };

enum class TopLevelKind : std::uint8_t { global, procedure, template_decl, statement };
struct TopLevelItem { TopLevelKind kind; std::uint32_t index; SourceSpan source; };

struct Program {
    std::vector<GlobalItem> globals;
    std::vector<Procedure> procedures;
    std::vector<TemplateDecl> templates;
    std::vector<StmtId> entry;
    std::vector<Expression> expressions;
    std::vector<Place> places;
    std::vector<Statement> statements;
    std::vector<Block> blocks;
    std::vector<TopLevelItem> top_level_items;
};

static_assert(jh::pod::pod_like<IntrinsicCall>);

} // namespace facio::compiler::domain::ast
