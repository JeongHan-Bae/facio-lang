%skeleton "lalr1.cc"
%define api.namespace {facio::compiler::adapters::generated}
%define api.parser.class {Parser}
%define api.value.type variant
%define api.token.constructor
%define api.location.type {facio::compiler::domain::SourceSpan}
%locations
%code requires {
    #include "parse_context.hpp"
}
%code provides {
    namespace facio::compiler::adapters::generated {
        Parser::symbol_type yylex(facio::compiler::adapters::ParseContext& context);
    }
}
%parse-param {facio::compiler::adapters::ParseContext& context}
%lex-param {facio::compiler::adapters::ParseContext& context}

%token <facio::compiler::domain::Token> IDENT DECIMAL
%token KW_INT KW_BOOL KW_CONST KW_CONSTEVAL KW_FUNCTION KW_INPUT KW_OUTPUT KW_STRUCT KW_PROCEDURE
%token KW_IF KW_ELSE KW_WHILE KW_FOR KW_RETURN KW_BREAK KW_CONTINUE KW_UNPACK
%token KW_TRUE KW_FALSE KW_PRESENT KW_YIELD KW_HALT KW_WAIT_INPUT KW_TRAP KW_INTO KW_TEMPLATE KW_REQUIRES
%token LPAREN RPAREN LBRACE RBRACE LBRACKET RBRACKET COMMA SEMICOLON COLON DOT
%token ASSIGN PLUS_ASSIGN MINUS_ASSIGN PLUS MINUS STAR SLASH PERCENT NOT
%token LESS LESS_EQUAL GREATER GREATER_EQUAL EQUAL NOT_EQUAL AND OR INVALID
%token TEMPLATE_LESS
%token TYPE_TEMPLATE_LESS

%type <facio::compiler::adapters::TopItems> top_items
%type <facio::compiler::adapters::TopItem> top_item
%type <facio::compiler::domain::ast::GlobalItem> global_item
%type <facio::compiler::domain::ast::StructDef> struct_def
%type <facio::compiler::adapters::Fields> field_decls
%type <facio::compiler::domain::ast::FieldDecl> field_decl
%type <facio::compiler::domain::ast::VariableDecl> variable_decl host_decl if_init for_decl
%type <facio::compiler::domain::ast::ConstantDecl> constant_decl
%type <facio::compiler::domain::ast::ConstevalFunction> consteval_function
%type <facio::compiler::domain::ast::TemplateDecl> template_decl
%type <facio::compiler::domain::ast::TemplatableDecl> templatable_decl
%type <facio::compiler::domain::ast::TypeRef> type
%type <facio::compiler::adapters::DeclTail> decl_tail
%type <std::optional<facio::compiler::domain::ast::ExprId>> array_opt
%type <facio::compiler::domain::ast::Procedure> procedure_def
%type <facio::compiler::adapters::Parameters> parameters_opt parameters
%type <facio::compiler::domain::ast::Parameter> parameter
%type <facio::compiler::adapters::Parameters> consteval_parameters_opt consteval_parameters
%type <facio::compiler::adapters::Parameters> template_formals
%type <std::optional<facio::compiler::domain::ast::ExprId>> requires_opt
%type <facio::compiler::adapters::TemplateArguments> template_arguments
%type <bool> template_open
%type <facio::compiler::domain::ast::Parameter> consteval_parameter template_formal
%type <facio::compiler::domain::ast::BlockId> block
%type <facio::compiler::adapters::BlockItems> block_items
%type <facio::compiler::adapters::BlockItem> block_item
%type <facio::compiler::domain::ast::LocalDecl> local_decl
%type <facio::compiler::domain::ast::StmtId> statement if_stmt while_stmt for_stmt
%type <facio::compiler::adapters::ElseBranch> else_opt
%type <facio::compiler::domain::ast::Assignment> assignment
%type <facio::compiler::domain::ast::AssignOp> assign_op
%type <facio::compiler::domain::ast::ParallelAssignment> parallel_assignment
%type <facio::compiler::domain::ast::Unpack> unpack_stmt
%type <facio::compiler::domain::ast::UnpackBinding> unpack_binding
%type <facio::compiler::adapters::UnpackBindings> unpack_bindings
%type <facio::compiler::domain::ast::Call> procedure_call
%type <facio::compiler::domain::ast::IntrinsicCall> intrinsic_call
%type <facio::compiler::adapters::ExprIds> arguments_opt arguments parallel_values
%type <facio::compiler::adapters::PlaceIds> parallel_places
%type <facio::compiler::domain::ast::PlaceId> lvalue
%type <facio::compiler::domain::ast::ExprId> expression logical_or logical_and
%type <facio::compiler::domain::ast::ExprId> angle_or angle_and angle_equal angle_relation
%type <facio::compiler::domain::ast::ExprId> equality relation additive multiplicative unary postfix primary record_literal
%type <facio::compiler::adapters::FieldInitializers> field_initializers
%type <facio::compiler::domain::ast::FieldInitializer> field_initializer
%%
program: top_items { if (!context.finish_top(std::move($1))) YYERROR; } ;
top_items: %empty { $$ = {}; }
    | top_items top_item { $1.push_back(std::move($2)); $$ = std::move($1); } ;
top_item: global_item { $$ = facio::compiler::adapters::TopItem{std::in_place_index<0>, std::move($1)}; }
    | procedure_def { $$ = facio::compiler::adapters::TopItem{std::in_place_index<1>, std::move($1)}; }
    | statement { $$ = facio::compiler::adapters::TopItem{std::in_place_index<2>, $1}; }
    | template_decl { $$ = facio::compiler::adapters::TopItem{std::in_place_index<3>, std::move($1)}; } ;
global_item: variable_decl { $$ = std::move($1); }
    | constant_decl { $$ = std::move($1); }
    | struct_def { $$ = std::move($1); }
    | consteval_function { $$ = std::move($1); }
    | host_decl { $$ = std::move($1); } ;
struct_def: KW_STRUCT IDENT LBRACE field_decls RBRACE SEMICOLON {
    $$ = {std::string($2.lexeme), std::move($4), @$};
} ;
field_decls: field_decl { $$ = {$1}; }
    | field_decls field_decl { $1.push_back(std::move($2)); $$ = std::move($1); } ;
field_decl: type IDENT array_opt SEMICOLON {
    $$ = {std::move($1), std::string($2.lexeme), $3, @$};
} ;
host_decl: KW_INPUT type IDENT array_opt SEMICOLON {
    $$ = {facio::compiler::domain::ast::Storage::input, std::move($2),
          std::string($3.lexeme), $4, std::nullopt, @$};
} | KW_OUTPUT type IDENT decl_tail SEMICOLON {
    $$ = {facio::compiler::domain::ast::Storage::output, std::move($2),
          std::string($3.lexeme), $4.extent, $4.initializer, @$};
} ;
variable_decl: type IDENT decl_tail SEMICOLON {
    $$ = {facio::compiler::domain::ast::Storage::ordinary, std::move($1),
          std::string($2.lexeme), $3.extent, $3.initializer, @$};
} ;
constant_decl: KW_CONST type IDENT array_opt ASSIGN expression SEMICOLON {
    $$ = {std::move($2), std::string($3.lexeme), $6, @$, $4};
} ;
type: KW_INT { $$ = {"int", @1}; }
    | KW_BOOL { $$ = {"bool", @1}; }
    | IDENT { $$ = {std::string($1.lexeme), @1}; }
    | IDENT TYPE_TEMPLATE_LESS template_arguments GREATER {
        $$ = {std::string($1.lexeme), @$, std::move($3)};
    } ;
template_open: LESS { $$ = true; } | TEMPLATE_LESS { $$ = true; } ;
array_opt: %empty { $$ = std::nullopt; }
    | LBRACKET expression RBRACKET { $$ = $2; } ;
decl_tail: %empty { $$ = {}; }
    | LBRACKET expression RBRACKET { $$ = {$2, std::nullopt}; }
    | ASSIGN expression { $$ = {std::nullopt, $2}; }
    | LBRACKET expression RBRACKET ASSIGN expression { $$ = {$2, $5}; } ;

procedure_def: KW_PROCEDURE IDENT LPAREN parameters_opt RPAREN block {
    $$ = {std::string($2.lexeme), std::move($4), $6, @$};
} ;
consteval_function: KW_CONSTEVAL KW_FUNCTION type array_opt IDENT LPAREN
                    consteval_parameters_opt RPAREN block {
    $$ = {std::move($3), $4, std::string($5.lexeme), std::move($7), $9, @$};
} ;
template_decl: KW_TEMPLATE LESS template_formals GREATER requires_opt templatable_decl {
    $$ = {std::move($3), $5, std::move($6), @$, {@1.begin, @4.end},
          $5 ? std::optional<facio::compiler::domain::SourceSpan>{@5} : std::nullopt};
} ;
templatable_decl: struct_def { $$ = std::move($1); }
    | procedure_def { $$ = std::move($1); }
    | consteval_function { $$ = std::move($1); } ;
template_formals: template_formal { $$ = {$1}; }
    | template_formals COMMA template_formal {
        $1.push_back(std::move($3)); $$ = std::move($1);
    } ;
template_formal: type IDENT array_opt {
    $$ = {std::move($1), std::string($2.lexeme), @$, $3};
} ;
requires_opt: %empty { $$ = std::nullopt; }
    | KW_REQUIRES expression { $$ = $2; } ;
consteval_parameters_opt: %empty { $$ = {}; }
    | consteval_parameters { $$ = std::move($1); } ;
consteval_parameters: consteval_parameter { $$ = {$1}; }
    | consteval_parameters COMMA consteval_parameter {
        $1.push_back(std::move($3)); $$ = std::move($1);
    } ;
consteval_parameter: type IDENT array_opt {
    $$ = {std::move($1), std::string($2.lexeme), @$, $3};
} | KW_CONST type IDENT array_opt {
    $$ = {std::move($2), std::string($3.lexeme), @$, $4,
          facio::compiler::domain::ast::ParameterMode::value, true, @1};
} ;
parameters_opt: %empty { $$ = {}; } | parameters { $$ = std::move($1); } ;
parameters: parameter { $$ = {$1}; }
    | parameters COMMA parameter { $1.push_back(std::move($3)); $$ = std::move($1); } ;
parameter: type IDENT array_opt {
        $$ = {std::move($1), std::string($2.lexeme), @$, $3};
    }
    | KW_CONST type IDENT array_opt {
        $$ = {std::move($2), std::string($3.lexeme), @$, $4,
              facio::compiler::domain::ast::ParameterMode::value, true, @1};
    }
    | KW_INTO type IDENT array_opt {
        $$ = {std::move($2), std::string($3.lexeme), @$, $4,
              facio::compiler::domain::ast::ParameterMode::into};
    } ;
block: LBRACE block_items RBRACE {
    auto parsed = context.finish_block(std::move($2), @$);
    if (!parsed) YYERROR;
    $$ = *parsed;
} ;
block_items: %empty { $$ = {}; }
    | block_items block_item { $1.push_back(std::move($2)); $$ = std::move($1); } ;
block_item: local_decl { $$ = facio::compiler::adapters::BlockItem{std::in_place_index<0>, std::move($1)}; }
    | statement { $$ = facio::compiler::adapters::BlockItem{std::in_place_index<1>, $1}; } ;
local_decl: variable_decl { $$ = std::move($1); }
    | constant_decl { $$ = std::move($1); } ;
statement: assignment SEMICOLON { $$ = context.add_stmt(std::move($1), @$); }
    | parallel_assignment SEMICOLON { $$ = context.add_stmt(std::move($1), @$); }
    | unpack_stmt SEMICOLON { $$ = context.add_stmt(std::move($1), @$); }
    | procedure_call SEMICOLON { $$ = context.add_stmt(std::move($1), @$); }
    | intrinsic_call SEMICOLON { $$ = context.add_stmt($1, @$); }
    | if_stmt { $$ = $1; }
    | while_stmt { $$ = $1; }
    | for_stmt { $$ = $1; }
    | KW_RETURN SEMICOLON { $$ = context.add_stmt(facio::compiler::domain::ast::Return{}, @$); }
    | KW_RETURN expression SEMICOLON {
        $$ = context.add_stmt(facio::compiler::domain::ast::Return{$2}, @$);
    }
    | KW_BREAK SEMICOLON { $$ = context.add_stmt(facio::compiler::domain::ast::Break{}, @$); }
    | KW_CONTINUE SEMICOLON { $$ = context.add_stmt(facio::compiler::domain::ast::Continue{}, @$); }
    | block { $$ = context.add_stmt(facio::compiler::domain::ast::BlockStatement{$1}, @$); } ;
assignment: lvalue assign_op expression { $$ = {$1, $2, $3}; } ;
assign_op: ASSIGN { $$ = facio::compiler::domain::ast::AssignOp::replace; }
    | PLUS_ASSIGN { $$ = facio::compiler::domain::ast::AssignOp::add; }
    | MINUS_ASSIGN { $$ = facio::compiler::domain::ast::AssignOp::subtract; } ;
parallel_assignment: LPAREN parallel_places RPAREN ASSIGN LPAREN parallel_values RPAREN {
    $$ = {std::move($2), std::move($6)};
} ;
parallel_places: lvalue COMMA lvalue { $$ = {$1, $3}; }
    | parallel_places COMMA lvalue { $1.push_back($3); $$ = std::move($1); } ;
parallel_values: expression COMMA expression { $$ = {$1, $3}; }
    | parallel_values COMMA expression { $1.push_back($3); $$ = std::move($1); } ;
unpack_stmt: KW_UNPACK LBRACE unpack_bindings RBRACE ASSIGN expression {
    $$ = {std::move($3), $6};
} ;
unpack_bindings: unpack_binding { $$ = {$1}; }
    | unpack_bindings COMMA unpack_binding { $1.push_back(std::move($3)); $$ = std::move($1); } ;
unpack_binding: IDENT COLON lvalue { $$ = {std::string($1.lexeme), $3, @$}; } ;
lvalue: IDENT { $$ = context.add_place({std::string($1.lexeme), {}, @$}); }
    | lvalue DOT IDENT {
        context.program.places[$1].steps.push_back(facio::compiler::domain::ast::FieldStep{std::string($3.lexeme), @3});
        context.program.places[$1].source = @$; $$ = $1;
    }
    | lvalue LBRACKET expression RBRACKET {
        context.program.places[$1].steps.push_back(facio::compiler::domain::ast::IndexStep{$3, @$});
        context.program.places[$1].source = @$; $$ = $1;
    } ;
procedure_call: IDENT LPAREN arguments_opt RPAREN { $$ = {std::string($1.lexeme), std::move($3)}; }
    | IDENT template_open template_arguments GREATER LPAREN arguments_opt RPAREN {
        $$ = {std::string($1.lexeme), std::move($6), std::move($3)};
    } ;
arguments_opt: %empty { $$ = {}; } | arguments { $$ = std::move($1); } ;
arguments: expression { $$ = {$1}; }
    | arguments COMMA expression { $1.push_back($3); $$ = std::move($1); } ;
template_arguments: angle_or {
    $$ = {{ $1, context.program.expressions[$1].source }};
} | template_arguments COMMA angle_or {
    $1.push_back({$3, context.program.expressions[$3].source}); $$ = std::move($1);
} ;
intrinsic_call: KW_PRESENT LPAREN RPAREN { $$ = {facio::compiler::domain::ast::IntrinsicKind::present, @$}; }
    | KW_YIELD LPAREN RPAREN { $$ = {facio::compiler::domain::ast::IntrinsicKind::yield, @$}; }
    | KW_HALT LPAREN RPAREN { $$ = {facio::compiler::domain::ast::IntrinsicKind::halt, @$}; }
    | KW_WAIT_INPUT LPAREN RPAREN { $$ = {facio::compiler::domain::ast::IntrinsicKind::wait_input, @$}; }
    | KW_TRAP LPAREN RPAREN { $$ = {facio::compiler::domain::ast::IntrinsicKind::trap, @$}; } ;
if_init: type IDENT array_opt ASSIGN expression {
    $$ = {facio::compiler::domain::ast::Storage::ordinary, std::move($1),
          std::string($2.lexeme), $3, $5, @$};
} ;
for_decl: type IDENT decl_tail {
    $$ = {facio::compiler::domain::ast::Storage::ordinary, std::move($1),
          std::string($2.lexeme), $3.extent, $3.initializer, @$};
} ;
if_stmt: KW_IF LPAREN expression RPAREN block else_opt {
    $$ = context.add_stmt(facio::compiler::domain::ast::If{$3, $5, $6}, @$);
} | KW_IF LPAREN if_init SEMICOLON expression RPAREN block else_opt {
    $$ = context.add_stmt(facio::compiler::domain::ast::If{$5, $7, $8, std::move($3)}, @$);
} ;
else_opt: %empty { $$ = std::nullopt; }
    | KW_ELSE block {
        $$ = context.add_stmt(facio::compiler::domain::ast::BlockStatement{$2}, @$);
    }
    | KW_ELSE if_stmt { $$ = $2; } ;
while_stmt: KW_WHILE LPAREN expression RPAREN block {
    $$ = context.add_stmt(facio::compiler::domain::ast::While{$3, $5}, @$);
} ;
for_stmt: KW_FOR LPAREN for_decl SEMICOLON expression SEMICOLON assignment RPAREN block {
    auto step = context.add_stmt(std::move($7), @7);
    $$ = context.add_stmt(facio::compiler::domain::ast::For{std::move($3), $5, step, $9}, @$);
} ;

expression: logical_or { $$ = $1; } ;
// A top-level '<' or '>' comparison inside one template argument is syntax
// error; parentheses route that comparison through ordinary expression.
angle_or: angle_and { $$ = $1; }
    | angle_or OR angle_and {
        $$ = context.add_binary(facio::compiler::domain::ast::BinaryOp::logical_or, $1, $3, @$);
    } ;
angle_and: angle_equal { $$ = $1; }
    | angle_and AND angle_equal {
        $$ = context.add_binary(facio::compiler::domain::ast::BinaryOp::logical_and, $1, $3, @$);
    } ;
angle_equal: angle_relation { $$ = $1; }
    | angle_relation EQUAL angle_relation {
        $$ = context.add_binary(facio::compiler::domain::ast::BinaryOp::equal, $1, $3, @$);
    } | angle_relation NOT_EQUAL angle_relation {
        $$ = context.add_binary(facio::compiler::domain::ast::BinaryOp::not_equal, $1, $3, @$);
    } ;
angle_relation: additive { $$ = $1; }
    | additive LESS_EQUAL additive {
        $$ = context.add_binary(facio::compiler::domain::ast::BinaryOp::less_equal, $1, $3, @$);
    } | additive GREATER_EQUAL additive {
        $$ = context.add_binary(facio::compiler::domain::ast::BinaryOp::greater_equal, $1, $3, @$);
    } ;
logical_or: logical_and { $$ = $1; }
    | logical_or OR logical_and { $$ = context.add_binary(facio::compiler::domain::ast::BinaryOp::logical_or, $1, $3, @$); } ;
logical_and: equality { $$ = $1; }
    | logical_and AND equality { $$ = context.add_binary(facio::compiler::domain::ast::BinaryOp::logical_and, $1, $3, @$); } ;
equality: relation { $$ = $1; }
    | relation EQUAL relation { $$ = context.add_binary(facio::compiler::domain::ast::BinaryOp::equal, $1, $3, @$); }
    | relation NOT_EQUAL relation { $$ = context.add_binary(facio::compiler::domain::ast::BinaryOp::not_equal, $1, $3, @$); } ;
relation: additive { $$ = $1; }
    | additive LESS additive { $$ = context.add_binary(facio::compiler::domain::ast::BinaryOp::less, $1, $3, @$); }
    | additive LESS_EQUAL additive { $$ = context.add_binary(facio::compiler::domain::ast::BinaryOp::less_equal, $1, $3, @$); }
    | additive GREATER additive { $$ = context.add_binary(facio::compiler::domain::ast::BinaryOp::greater, $1, $3, @$); }
    | additive GREATER_EQUAL additive { $$ = context.add_binary(facio::compiler::domain::ast::BinaryOp::greater_equal, $1, $3, @$); } ;
additive: multiplicative { $$ = $1; }
    | additive PLUS multiplicative { $$ = context.add_binary(facio::compiler::domain::ast::BinaryOp::add, $1, $3, @$); }
    | additive MINUS multiplicative { $$ = context.add_binary(facio::compiler::domain::ast::BinaryOp::subtract, $1, $3, @$); } ;
multiplicative: unary { $$ = $1; }
    | multiplicative STAR unary { $$ = context.add_binary(facio::compiler::domain::ast::BinaryOp::multiply, $1, $3, @$); }
    | multiplicative SLASH unary { $$ = context.add_binary(facio::compiler::domain::ast::BinaryOp::divide, $1, $3, @$); }
    | multiplicative PERCENT unary { $$ = context.add_binary(facio::compiler::domain::ast::BinaryOp::modulo, $1, $3, @$); } ;
unary: postfix { $$ = $1; }
    | MINUS unary { $$ = context.add_unary(facio::compiler::domain::ast::UnaryOp::negate, $2, @$); }
    | NOT unary { $$ = context.add_unary(facio::compiler::domain::ast::UnaryOp::logical_not, $2, @$); } ;
postfix: primary { $$ = $1; }
    | postfix DOT IDENT { $$ = context.add_expr(facio::compiler::domain::ast::FieldAccess{$1, std::string($3.lexeme)}, @$); }
    | postfix LBRACKET expression RBRACKET { $$ = context.add_expr(facio::compiler::domain::ast::IndexAccess{$1, $3}, @$); } ;
primary: DECIMAL { $$ = context.add_expr(facio::compiler::domain::ast::IntLiteral{std::string($1.lexeme)}, @$); }
    | KW_TRUE { $$ = context.add_expr(facio::compiler::domain::ast::BoolLiteral{true}, @$); }
    | KW_FALSE { $$ = context.add_expr(facio::compiler::domain::ast::BoolLiteral{false}, @$); }
    | IDENT { $$ = context.add_expr(facio::compiler::domain::ast::Name{std::string($1.lexeme)}, @$); }
    | IDENT LPAREN arguments_opt RPAREN {
        $$ = context.add_expr(facio::compiler::domain::ast::CallExpr{std::string($1.lexeme), std::move($3)}, @$);
    }
    | IDENT TEMPLATE_LESS template_arguments GREATER LPAREN arguments_opt RPAREN {
        $$ = context.add_expr(facio::compiler::domain::ast::CallExpr{
            std::string($1.lexeme), std::move($6), std::move($3)}, @$);
    }
    | record_literal { $$ = $1; }
    | LBRACKET arguments RBRACKET { $$ = context.add_expr(facio::compiler::domain::ast::ArrayList{std::move($2)}, @$); }
    | LBRACKET expression SEMICOLON expression RBRACKET {
        $$ = context.add_expr(facio::compiler::domain::ast::ArrayRepeat{$2, $4}, @$);
    }
    | LBRACE RBRACE {
        $$ = context.add_expr(facio::compiler::domain::ast::ZeroInitializer{}, @$);
    }
    | LBRACE arguments RBRACE {
        $$ = context.add_expr(facio::compiler::domain::ast::BraceInitializer{std::move($2), {}}, @$);
    }
    | LBRACE field_initializers RBRACE {
        $$ = context.add_expr(facio::compiler::domain::ast::BraceInitializer{{}, std::move($2)}, @$);
    }
    | LPAREN expression RPAREN { $$ = context.add_expr(facio::compiler::domain::ast::Grouped{$2}, @$); } ;
record_literal: IDENT LBRACE field_initializers RBRACE {
    $$ = context.add_expr(facio::compiler::domain::ast::RecordLiteral{std::string($1.lexeme), std::move($3)}, @$);
} | IDENT TEMPLATE_LESS template_arguments GREATER LBRACE field_initializers RBRACE {
    $$ = context.add_expr(facio::compiler::domain::ast::RecordLiteral{
        std::string($1.lexeme), std::move($6), std::move($3)}, @$);
} ;
field_initializers: field_initializer { $$ = {$1}; }
    | field_initializers COMMA field_initializer { $1.push_back(std::move($3)); $$ = std::move($1); } ;
field_initializer: IDENT COLON expression { $$ = {std::string($1.lexeme), $3, @$}; } ;
%%
namespace facio::compiler::adapters::generated {

Parser::symbol_type yylex(facio::compiler::adapters::ParseContext& context) {
    using facio::compiler::domain::TokenKind;
    if (context.cursor >= context.tokens.size()) return Parser::make_YYEOF({});
    const auto token = context.tokens[context.cursor++];
    switch (token.kind) {
    case TokenKind::identifier: return Parser::make_IDENT(token, token.source);
    case TokenKind::decimal: return Parser::make_DECIMAL(token, token.source);
#define TOKEN_CASE(kind, symbol) case TokenKind::kind: return Parser::make_##symbol(token.source)
    TOKEN_CASE(int_kw, KW_INT);
    TOKEN_CASE(bool_kw, KW_BOOL);
    TOKEN_CASE(const_kw, KW_CONST);
    TOKEN_CASE(consteval_kw, KW_CONSTEVAL);
    TOKEN_CASE(function_kw, KW_FUNCTION);
    TOKEN_CASE(input_kw, KW_INPUT);
    TOKEN_CASE(output_kw, KW_OUTPUT);
    TOKEN_CASE(struct_kw, KW_STRUCT);
    TOKEN_CASE(procedure_kw, KW_PROCEDURE);
    TOKEN_CASE(if_kw, KW_IF);
    TOKEN_CASE(else_kw, KW_ELSE);
    TOKEN_CASE(while_kw, KW_WHILE);
    TOKEN_CASE(for_kw, KW_FOR);
    TOKEN_CASE(return_kw, KW_RETURN);
    TOKEN_CASE(break_kw, KW_BREAK);
    TOKEN_CASE(continue_kw, KW_CONTINUE);
    TOKEN_CASE(unpack_kw, KW_UNPACK);
    TOKEN_CASE(true_kw, KW_TRUE);
    TOKEN_CASE(false_kw, KW_FALSE);
    TOKEN_CASE(present_kw, KW_PRESENT);
    TOKEN_CASE(yield_kw, KW_YIELD);
    TOKEN_CASE(halt_kw, KW_HALT);
    TOKEN_CASE(wait_input_kw, KW_WAIT_INPUT);
    TOKEN_CASE(trap_kw, KW_TRAP);
    TOKEN_CASE(into_kw, KW_INTO);
    TOKEN_CASE(template_kw, KW_TEMPLATE);
    TOKEN_CASE(requires_kw, KW_REQUIRES);
    TOKEN_CASE(template_less, TEMPLATE_LESS);
    TOKEN_CASE(type_template_less, TYPE_TEMPLATE_LESS);
    TOKEN_CASE(left_paren, LPAREN);
    TOKEN_CASE(right_paren, RPAREN);
    TOKEN_CASE(left_brace, LBRACE);
    TOKEN_CASE(right_brace, RBRACE);
    TOKEN_CASE(left_bracket, LBRACKET);
    TOKEN_CASE(right_bracket, RBRACKET);
    TOKEN_CASE(comma, COMMA);
    TOKEN_CASE(semicolon, SEMICOLON);
    TOKEN_CASE(colon, COLON);
    TOKEN_CASE(dot, DOT);
    TOKEN_CASE(assign, ASSIGN);
    TOKEN_CASE(plus_assign, PLUS_ASSIGN);
    TOKEN_CASE(minus_assign, MINUS_ASSIGN);
    TOKEN_CASE(plus, PLUS);
    TOKEN_CASE(minus, MINUS);
    TOKEN_CASE(star, STAR);
    TOKEN_CASE(slash, SLASH);
    TOKEN_CASE(percent, PERCENT);
    TOKEN_CASE(logical_not, NOT);
    TOKEN_CASE(less, LESS);
    TOKEN_CASE(less_equal, LESS_EQUAL);
    TOKEN_CASE(greater, GREATER);
    TOKEN_CASE(greater_equal, GREATER_EQUAL);
    TOKEN_CASE(equal, EQUAL);
    TOKEN_CASE(not_equal, NOT_EQUAL);
    TOKEN_CASE(logical_and, AND);
    TOKEN_CASE(logical_or, OR);
#undef TOKEN_CASE
    case TokenKind::end: return Parser::make_YYEOF(token.source);
    case TokenKind::invalid: return Parser::make_INVALID(token.source);
    }
    return Parser::make_INVALID(token.source);
}

void Parser::error(const location_type& source, const std::string&) {
    if (context.error_source.end <= context.error_source.begin) context.error_source = source;
}

} // namespace facio::compiler::adapters::generated

namespace facio::compiler::adapters {

int parse_tokens(ParseContext& context) {
    generated::Parser parser{context};
    return parser.parse();
}

} // namespace facio::compiler::adapters
