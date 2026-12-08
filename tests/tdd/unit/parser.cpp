#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>
#include "adapters/flex_bison/bison_parser.hpp"

#include <initializer_list>
#include <variant>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace ast = facio::compiler::domain::ast;
using facio::compiler::domain::Token;
using facio::compiler::domain::TokenKind;
using facio::compiler::domain::TokenSequence;

TokenSequence sequence(std::initializer_list<std::pair<TokenKind, std::string_view>> items) {
    TokenSequence result;
    std::uint32_t offset = 0;
    for (auto [kind, lexeme] : items) {
        result.push_back(Token{kind, {offset, offset + static_cast<std::uint32_t>(lexeme.size())}, lexeme});
        offset += static_cast<std::uint32_t>(lexeme.size()) + 1;
    }
    result.push_back(Token{TokenKind::end, {offset, offset}, {}});
    return result;
}

void precedence_ast() {
    using enum TokenKind;
    auto tokens = sequence({{identifier,"x"},{assign,"="},{decimal,"1"},{plus,"+"},
        {decimal,"2"},{star,"*"},{decimal,"3"},{semicolon,";"}});
    const auto parsed = facio::compiler::adapters::BisonParser{}.parse(tokens);
    tt::expect(bool(parsed) && parsed->entry.size() == 1, "direct token sequence parses");
    if (!parsed || parsed->entry.size() != 1) return;
    const auto* assign_node = std::get_if<ast::Assignment>(&parsed->statements[parsed->entry[0]].node);
    tt::expect(assign_node != nullptr, "assignment retained");
    if (!assign_node) return;
    const auto* add = std::get_if<ast::Binary>(&parsed->expressions[assign_node->value].node);
    tt::expect(add && add->op == ast::BinaryOp::add, "addition is expression root");
    if (!add) return;
    const auto* multiply = std::get_if<ast::Binary>(&parsed->expressions[add->right].node);
    tt::expect(multiply && multiply->op == ast::BinaryOp::multiply, "multiplication binds tighter");
}

void consteval_function_ast() {
    using enum TokenKind;
    const auto tokens = sequence({
        {consteval_kw, "consteval"}, {function_kw, "function"}, {int_kw, "int"},
        {left_bracket, "["}, {decimal, "3"}, {right_bracket, "]"},
        {identifier, "make"}, {left_paren, "("}, {right_paren, ")"},
        {left_brace, "{"}, {int_kw, "int"}, {identifier, "table"},
        {left_bracket, "["}, {decimal, "3"}, {right_bracket, "]"}, {semicolon, ";"},
        {return_kw, "return"}, {identifier, "table"}, {semicolon, ";"},
        {right_brace, "}"}, {const_kw, "const"}, {int_kw, "int"},
        {identifier, "values"}, {left_bracket, "["}, {decimal, "3"},
        {right_bracket, "]"}, {assign, "="}, {identifier, "make"},
        {left_paren, "("}, {right_paren, ")"}, {semicolon, ";"},
    });
    const auto parsed = facio::compiler::adapters::BisonParser{}.parse(tokens);
    tt::expect(parsed && parsed->globals.size() == 2,
               "consteval function and following aggregate constant parse as globals");
    if (!parsed || parsed->globals.size() != 2) return;
    const auto* function = std::get_if<ast::ConstevalFunction>(&parsed->globals[0]);
    const auto* constant = std::get_if<ast::ConstantDecl>(&parsed->globals[1]);
    tt::expect(function && function->result_extent && function->name == "make" &&
               constant && constant->extent && constant->name == "values",
               "raw AST retains function return and constant array extents");
    if (!function || !constant) return;
    const auto& body = parsed->blocks[function->body];
    tt::expect(body.declarations.size() == 1 && body.statements.size() == 1 &&
               std::get_if<ast::Return>(&parsed->statements[body.statements[0]].node) &&
               std::get<ast::Return>(parsed->statements[body.statements[0]].node).value.has_value(),
               "consteval return expression is retained in the AST");
    tt::expect(std::holds_alternative<ast::CallExpr>(parsed->expressions[constant->value].node),
               "constant initializer retains a function call expression");
}

void consteval_result_required() {
    using enum TokenKind;
    const auto tokens = sequence({
        {consteval_kw, "consteval"}, {function_kw, "function"},
        {identifier, "missing_type"}, {left_paren, "("}, {right_paren, ")"},
        {left_brace, "{"}, {return_kw, "return"}, {decimal, "1"},
        {semicolon, ";"}, {right_brace, "}"},
    });
    const auto parsed = facio::compiler::adapters::BisonParser{}.parse(tokens);
    tt::expect(!parsed && parsed.error().code == facio::compiler::CompileError::syntax,
               "CE-001 rejects consteval function without explicit result type");
}

void struct_and_parallel_ast() {
    using enum TokenKind;
    auto tokens = sequence({{struct_kw,"struct"},{identifier,"Pair"},{left_brace,"{"},
        {int_kw,"int"},{identifier,"x"},{semicolon,";"},{int_kw,"int"},{identifier,"y"},
        {semicolon,";"},{right_brace,"}"},{semicolon,";"},
        {left_paren,"("},{identifier,"a"},{comma,","},{identifier,"b"},{right_paren,")"},
        {assign,"="},{left_paren,"("},{decimal,"1"},{comma,","},{decimal,"2"},
        {right_paren,")"},{semicolon,";"}});
    const auto parsed = facio::compiler::adapters::BisonParser{}.parse(tokens);
    tt::expect(bool(parsed), "struct and parallel assignment parse");
    if (!parsed || parsed->globals.size() != 1 || parsed->entry.size() != 1) return;
    tt::expect(parsed->globals.size() == 1 && parsed->entry.size() == 1, "top-level phase retained");
    const auto* structure = std::get_if<ast::StructDef>(&parsed->globals[0]);
    tt::expect(structure && structure->fields.size() == 2, "named fields retained");
    const auto* parallel = std::get_if<ast::ParallelAssignment>(&parsed->statements[parsed->entry[0]].node);
    tt::expect(parallel && parallel->targets.size() == 2 && parallel->values.size() == 2,
               "parallel assignment preserves both sides");
}

void invalid_tokens_and_order() {
    using enum TokenKind;
    auto missing = sequence({{halt_kw,"halt"},{left_paren,"("},{right_paren,")"}});
    auto result = facio::compiler::adapters::BisonParser{}.parse(missing);
    tt::expect(!result && result.error().code == facio::compiler::CompileError::syntax, "missing semicolon rejected");
    auto order = sequence({{halt_kw,"halt"},{left_paren,"("},{right_paren,")"},
        {semicolon,";"},{int_kw,"int"},{identifier,"x"},{semicolon,";"}});
    result = facio::compiler::adapters::BisonParser{}.parse(order);
    tt::expect(!result && result.error().code == facio::compiler::CompileError::syntax,
               "global declaration after entry rejected");
    auto early_end = sequence({{halt_kw,"halt"},{left_paren,"("},{right_paren,")"},
        {semicolon,";"}});
    early_end.insert(early_end.begin(), Token{TokenKind::end, {0,0}, {}});
    result = facio::compiler::adapters::BisonParser{}.parse(early_end);
    tt::expect(!result && result.error().code == facio::compiler::CompileError::syntax,
               "premature EOF token cannot hide later tokens");
}

void control_ast() {
    using enum TokenKind;
    auto tokens = sequence({{if_kw,"if"},{left_paren,"("},{identifier,"a"},{right_paren,")"},
        {left_brace,"{"},{return_kw,"return"},{semicolon,";"},{right_brace,"}"},
        {else_kw,"else"},{if_kw,"if"},{left_paren,"("},{identifier,"b"},{right_paren,")"},
        {left_brace,"{"},{break_kw,"break"},{semicolon,";"},{right_brace,"}"},
        {else_kw,"else"},{left_brace,"{"},{continue_kw,"continue"},{semicolon,";"},
        {right_brace,"}"}});
    const auto parsed = facio::compiler::adapters::BisonParser{}.parse(tokens);
    tt::expect(bool(parsed), "else-if control chain parses");
    if (!parsed || parsed->entry.size() != 1) return;
    const auto* outer = std::get_if<ast::If>(&parsed->statements[parsed->entry[0]].node);
    tt::expect(outer && outer->else_branch.has_value(), "outer if keeps else branch");
    if (!outer || !outer->else_branch) return;
    const auto* inner = std::get_if<ast::If>(&parsed->statements[*outer->else_branch].node);
    tt::expect(inner && inner->else_branch.has_value(), "else-if is a nested if node");
}

void declaration_boundaries() {
    using enum TokenKind;
    const facio::compiler::adapters::BisonParser parser;
    auto named = sequence({{identifier,"Point"},{identifier,"p"},{semicolon,";"},
        {identifier,"p"},{dot,"."},{identifier,"x"},{plus_assign,"+="},
        {decimal,"1"},{semicolon,";"}});
    const auto accepted = parser.parse(named);
    tt::expect(accepted && accepted->globals.size() == 1 && accepted->entry.size() == 1,
               "named type declaration ends before identifier-led assignment");

    auto late_local = sequence({{procedure_kw,"procedure"},{identifier,"f"},{left_paren,"("},
        {right_paren,")"},{left_brace,"{"},{identifier,"p"},{assign,"="},{decimal,"1"},
        {semicolon,";"},{identifier,"Point"},{identifier,"q"},{semicolon,";"},{right_brace,"}"}});
    tt::expect(!parser.parse(late_local), "local declaration after statement rejected");

    auto empty_struct = sequence({{struct_kw,"struct"},{identifier,"S"},{left_brace,"{"},
        {right_brace,"}"},{semicolon,";"}});
    tt::expect(!parser.parse(empty_struct), "record requires at least one field");

    auto initialized_input = sequence({{input_kw,"input"},{int_kw,"int"},
        {identifier,"x"},{assign,"="},{decimal,"1"},{semicolon,";"}});
    tt::expect(!parser.parse(initialized_input), "input initializer rejected by grammar");

    auto unbraced_if = sequence({{if_kw,"if"},{left_paren,"("},{true_kw,"true"},
        {right_paren,")"},{halt_kw,"halt"},{left_paren,"("},{right_paren,")"},
        {semicolon,";"}});
    tt::expect(!parser.parse(unbraced_if), "control branch requires braces");
}

void semantic_deferment() {
    using enum TokenKind;
    const facio::compiler::adapters::BisonParser parser;
    auto duplicate_fields = sequence({{struct_kw,"struct"},{identifier,"S"},{left_brace,"{"},
        {int_kw,"int"},{identifier,"x"},{semicolon,";"},{int_kw,"int"},
        {identifier,"x"},{semicolon,";"},{right_brace,"}"},{semicolon,";"}});
    tt::expect(bool(parser.parse(duplicate_fields)), "duplicate fields are parsed for later semantic rejection");

    auto zero_extent = sequence({{int_kw,"int"},{identifier,"a"},{left_bracket,"["},
        {decimal,"0"},{right_bracket,"]"},{semicolon,";"}});
    tt::expect(bool(parser.parse(zero_extent)), "zero array extent is a semantic error, not grammar error");

    auto trap_constant = sequence({{const_kw,"const"},{int_kw,"int"},{identifier,"K"},
        {assign,"="},{decimal,"1"},{slash,"/"},{decimal,"0"},{semicolon,";"}});
    tt::expect(bool(parser.parse(trap_constant)), "constant division trap is deferred to constant analysis");

    auto top_return = sequence({{return_kw,"return"},{semicolon,";"}});
    tt::expect(bool(parser.parse(top_return)), "return context is checked after parsing");

    auto mismatched_parallel = sequence({{left_paren,"("},{identifier,"a"},{comma,","},
        {identifier,"b"},{right_paren,")"},{assign,"="},{left_paren,"("},
        {decimal,"1"},{comma,","},{decimal,"2"},{comma,","},{decimal,"3"},
        {right_paren,")"},{semicolon,";"}});
    tt::expect(bool(parser.parse(mismatched_parallel)), "parallel arity is checked after parsing");
}

void precedence_and_rejection() {
    using enum TokenKind;
    const facio::compiler::adapters::BisonParser parser;
    auto boolean = sequence({{identifier,"x"},{assign,"="},{identifier,"a"},
        {logical_or,"||"},{identifier,"b"},{logical_and,"&&"},{identifier,"c"},
        {semicolon,";"}});
    const auto parsed = parser.parse(boolean);
    tt::expect(bool(parsed), "boolean precedence source parses");
    if (parsed && parsed->entry.size() == 1) {
        const auto* assignment = std::get_if<ast::Assignment>(&parsed->statements[parsed->entry[0]].node);
        const auto* root = assignment ? std::get_if<ast::Binary>(&parsed->expressions[assignment->value].node) : nullptr;
        tt::expect(root && root->op == ast::BinaryOp::logical_or, "OR stays root");
        if (root) {
            const auto* right = std::get_if<ast::Binary>(&parsed->expressions[root->right].node);
            tt::expect(right && right->op == ast::BinaryOp::logical_and, "AND binds tighter than OR");
        }
    }
    auto chain_relation = sequence({{identifier,"x"},{assign,"="},{identifier,"a"},
        {less,"<"},{identifier,"b"},{less,"<"},{identifier,"c"},{semicolon,";"}});
    tt::expect(!parser.parse(chain_relation), "chained relation rejected");
    auto chain_equality = sequence({{identifier,"x"},{assign,"="},{identifier,"a"},
        {equal,"=="},{identifier,"b"},{equal,"=="},{identifier,"c"},{semicolon,";"}});
    tt::expect(!parser.parse(chain_equality), "chained equality rejected");
}

void assignment_shape_and_malformed_stream() {
    using enum TokenKind;
    const facio::compiler::adapters::BisonParser parser;
    auto tokens = sequence({{identifier,"data"},{left_bracket,"["},{identifier,"index"},
        {right_bracket,"]"},{dot,"."},{identifier,"score"},{plus_assign,"+="},
        {identifier,"value"},{semicolon,";"}});
    const auto parsed = parser.parse(tokens);
    tt::expect(bool(parsed), "compound assignment parses");
    if (parsed && parsed->entry.size() == 1) {
        const auto* assignment = std::get_if<ast::Assignment>(&parsed->statements[parsed->entry[0]].node);
        tt::expect(assignment && assignment->op == ast::AssignOp::add, "compound operation is not desugared");
        if (assignment) {
            const auto& place = parsed->places[assignment->target];
            tt::expect(place.root == "data" && place.steps.size() == 2 &&
                       std::holds_alternative<ast::IndexStep>(place.steps[0]) &&
                       std::holds_alternative<ast::FieldStep>(place.steps[1]),
                       "mixed path preserves one index and one field step");
            tt::expect(parsed->expressions.size() == 2, "target index is represented once");
        }
    }
    auto bad_kind = sequence({{identifier,"x"},{assign,"="},{decimal,"1"},{semicolon,";"}});
    bad_kind[2].kind = static_cast<TokenKind>(255);
    tt::expect(!parser.parse(bad_kind), "unknown token enum rejected");
    bad_kind[2].kind = template_less;
    tt::expect(!parser.parse(bad_kind), "parser-private template marker cannot be supplied by a caller");
    bad_kind[2].kind = decimal;
    bad_kind.pop_back();
    tt::expect(!parser.parse(bad_kind), "missing EOF rejected");
    tt::expect(bool(parser.parse(tokens)), "same parser handles another source after errors");
}

void deterministic_token_mutations() {
    using enum TokenKind;
    const facio::compiler::adapters::BisonParser parser;
    const auto baseline = sequence({{identifier,"x"},{assign,"="},{decimal,"1"},
        {plus,"+"},{decimal,"2"},{semicolon,";"}});
    tt::expect(bool(parser.parse(baseline)), "baseline parses before mutations");
    for (std::size_t i = 0; i + 1 < baseline.size(); ++i) {
        auto mutated = baseline;
        mutated.erase(mutated.begin() + static_cast<std::ptrdiff_t>(i));
        const auto result = parser.parse(mutated);
        tt::expect(result || result.error().code == facio::compiler::CompileError::syntax,
                   "token deletion yields AST or syntax error, never internal error");
    }
    for (unsigned raw = 0; raw <= 255; ++raw) {
        auto mutated = baseline;
        mutated[2].kind = static_cast<TokenKind>(raw);
        const auto result = parser.parse(mutated);
        tt::expect(result || result.error().code == facio::compiler::CompileError::syntax,
                   "all byte-sized token kinds fail or parse deterministically");
    }
    tt::expect(bool(parser.parse(baseline)), "baseline reparses after mutation corpus");
}

void malformed_source_spans() {
    using enum TokenKind;
    const facio::compiler::adapters::BisonParser parser;
    const auto baseline = sequence({{halt_kw,"halt"},{left_paren,"("},
        {right_paren,")"},{semicolon,";"}});
    auto bad = baseline;
    bad[1].source.end = bad[1].source.begin - 1;
    tt::expect(!parser.parse(bad), "reversed token span rejected");
    bad = baseline;
    bad[1].source.begin = 0;
    tt::expect(!parser.parse(bad), "overlapping token spans rejected");
    bad = baseline;
    bad[1].lexeme = "extra";
    tt::expect(!parser.parse(bad), "lexeme length must match span");
    bad = baseline;
    bad.back().source.end += 1;
    tt::expect(!parser.parse(bad), "EOF span must be empty");
    tt::expect(bool(parser.parse(baseline)), "valid spans still parse");
}

void array_value_syntax() {
    using enum TokenKind;
    const facio::compiler::adapters::BisonParser parser;
    auto list = sequence({{int_kw,"int"},{identifier,"values"},{left_bracket,"["},
        {decimal,"3"},{right_bracket,"]"},{assign,"="},{left_bracket,"["},
        {decimal,"1"},{comma,","},{decimal,"2"},{comma,","},{decimal,"3"},
        {right_bracket,"]"},{semicolon,";"}});
    const auto parsed = parser.parse(list);
    tt::expect(parsed && parsed->globals.size() == 1, "array declaration and list value parse");
    if (parsed && parsed->globals.size() == 1) {
        const auto* decl = std::get_if<ast::VariableDecl>(&parsed->globals[0]);
        tt::expect(decl && decl->extent && decl->initializer, "extent and initializer coexist");
        if (decl && decl->initializer) {
            const auto* elements = std::get_if<ast::ArrayList>(&parsed->expressions[*decl->initializer].node);
            tt::expect(elements && elements->elements.size() == 3, "list value retains element order");
        }
    }
    auto repeat = sequence({{identifier,"x"},{assign,"="},{left_bracket,"["},
        {decimal,"7"},{semicolon,";"},{decimal,"3"},{right_bracket,"]"},{semicolon,";"}});
    const auto repeated = parser.parse(repeat);
    tt::expect(repeated && repeated->entry.size() == 1, "repeat value parses");
    if (repeated && repeated->entry.size() == 1) {
        const auto* assignment = std::get_if<ast::Assignment>(&repeated->statements[repeated->entry[0]].node);
        tt::expect(assignment &&
                   std::holds_alternative<ast::ArrayRepeat>(repeated->expressions[assignment->value].node),
                   "repeat node is independent of list node");
    }
    auto empty = sequence({{identifier,"x"},{assign,"="},{left_bracket,"["},
        {right_bracket,"]"},{semicolon,";"}});
    tt::expect(!parser.parse(empty), "empty array value rejected");
}

void associativity_and_short_circuit_shape() {
    using enum TokenKind;
    const facio::compiler::adapters::BisonParser parser;
    auto subtract = sequence({{identifier,"x"},{assign,"="},{identifier,"a"},{minus,"-"},
        {identifier,"b"},{minus,"-"},{identifier,"c"},{semicolon,";"}});
    const auto parsed = parser.parse(subtract);
    tt::expect(bool(parsed), "subtraction chain parses");
    if (parsed && parsed->entry.size() == 1) {
        const auto* assignment = std::get_if<ast::Assignment>(&parsed->statements[parsed->entry[0]].node);
        const auto* outer = assignment ? std::get_if<ast::Binary>(&parsed->expressions[assignment->value].node) : nullptr;
        const auto* inner = outer ? std::get_if<ast::Binary>(&parsed->expressions[outer->left].node) : nullptr;
        tt::expect(outer && inner && outer->op == ast::BinaryOp::subtract &&
                   inner->op == ast::BinaryOp::subtract, "subtraction is left associative");
    }
    auto short_circuit = sequence({{identifier,"x"},{assign,"="},{false_kw,"false"},
        {logical_and,"&&"},{identifier,"data"},{left_bracket,"["},{identifier,"i"},
        {right_bracket,"]"},{semicolon,";"}});
    const auto guarded = parser.parse(short_circuit);
    tt::expect(bool(guarded), "guarded array access parses");
    if (guarded && guarded->entry.size() == 1) {
        const auto* assignment = std::get_if<ast::Assignment>(&guarded->statements[guarded->entry[0]].node);
        const auto* root = assignment ? std::get_if<ast::Binary>(&guarded->expressions[assignment->value].node) : nullptr;
        tt::expect(root && root->op == ast::BinaryOp::logical_and &&
                   std::holds_alternative<ast::BoolLiteral>(guarded->expressions[root->left].node) &&
                   std::holds_alternative<ast::IndexAccess>(guarded->expressions[root->right].node),
                   "raw tree retains short-circuit sides and potentially trapping index");
    }
}
}

template<> struct jh::test::tiny_test::test<"parser precedence"> :
    jh::test::tiny_test::test_definition<"parser precedence", &tests::precedence_ast> {};
template<> struct jh::test::tiny_test::test<"parser structure"> :
    jh::test::tiny_test::test_definition<"parser structure", &tests::struct_and_parallel_ast> {};
template<> struct jh::test::tiny_test::test<"parser errors"> :
    jh::test::tiny_test::test_definition<"parser errors", &tests::invalid_tokens_and_order> {};
template<> struct jh::test::tiny_test::test<"parser control"> :
    jh::test::tiny_test::test_definition<"parser control", &tests::control_ast> {};
template<> struct jh::test::tiny_test::test<"parser declaration boundaries"> :
    jh::test::tiny_test::test_definition<"parser declaration boundaries", &tests::declaration_boundaries> {};
template<> struct jh::test::tiny_test::test<"parser semantic deferment"> :
    jh::test::tiny_test::test_definition<"parser semantic deferment", &tests::semantic_deferment> {};
template<> struct jh::test::tiny_test::test<"parser precedence boundaries"> :
    jh::test::tiny_test::test_definition<"parser precedence boundaries", &tests::precedence_and_rejection> {};
template<> struct jh::test::tiny_test::test<"parser assignment shape"> :
    jh::test::tiny_test::test_definition<"parser assignment shape", &tests::assignment_shape_and_malformed_stream> {};
template<> struct jh::test::tiny_test::test<"parser token mutations"> :
    jh::test::tiny_test::test_definition<"parser token mutations", &tests::deterministic_token_mutations> {};
template<> struct jh::test::tiny_test::test<"parser associativity and short circuit"> :
    jh::test::tiny_test::test_definition<"parser associativity and short circuit", &tests::associativity_and_short_circuit_shape> {};
template<> struct jh::test::tiny_test::test<"parser malformed spans"> :
    jh::test::tiny_test::test_definition<"parser malformed spans", &tests::malformed_source_spans> {};
template<> struct jh::test::tiny_test::test<"parser array values"> :
    jh::test::tiny_test::test_definition<"parser array values", &tests::array_value_syntax> {};
template<> struct jh::test::tiny_test::test<"parser consteval function"> :
    jh::test::tiny_test::test_definition<"parser consteval function", &tests::consteval_function_ast> {};
template<> struct jh::test::tiny_test::test<"parser consteval result required"> :
    jh::test::tiny_test::test_definition<"parser consteval result required", &tests::consteval_result_required> {};
template<> struct jh::test::tiny_test::session<"parser unit"> :
    jh::test::tiny_test::session_definition<"parser unit",
        jh::test::tiny_test::test<"parser precedence">,
        jh::test::tiny_test::test<"parser structure">,
        jh::test::tiny_test::test<"parser errors">,
        jh::test::tiny_test::test<"parser control">,
        jh::test::tiny_test::test<"parser declaration boundaries">,
        jh::test::tiny_test::test<"parser semantic deferment">,
        jh::test::tiny_test::test<"parser precedence boundaries">,
        jh::test::tiny_test::test<"parser assignment shape">,
        jh::test::tiny_test::test<"parser token mutations">,
        jh::test::tiny_test::test<"parser associativity and short circuit">,
        jh::test::tiny_test::test<"parser malformed spans">,
        jh::test::tiny_test::test<"parser array values">,
        jh::test::tiny_test::test<"parser consteval function">,
        jh::test::tiny_test::test<"parser consteval result required">> {};
namespace tests { [[maybe_unused]] const tt::session<"parser unit"> registered{}; }
