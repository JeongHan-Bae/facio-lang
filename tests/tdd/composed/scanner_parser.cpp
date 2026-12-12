#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>
#include "adapters/flex_bison/flex_scanner.hpp"
#include "adapters/flex_bison/bison_parser.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <variant>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace ast = facio::compiler::domain::ast;

void parse_file(const char* path, bool breakout) {
    std::ifstream input(path);
    tt::expect(input.good(), "fixture opens");
    if (!input) return;
    const std::string source(std::istreambuf_iterator<char>{input}, {});
    const auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    tt::expect(bool(tokens), "source scans");
    if (!tokens) return;
    const auto parsed = facio::compiler::adapters::BisonParser{}.parse(*tokens);
    tt::expect(bool(parsed), "source parses");
    if (!parsed) return;
    tt::expect(!parsed->globals.empty() && !parsed->procedures.empty() && !parsed->entry.empty(),
               "global, procedure and entry sections retained");
    if (parsed->globals.empty() || parsed->procedures.empty() || parsed->entry.empty()) return;
    bool saw_unpack = false;
    bool saw_record = false;
    bool saw_parallel = false;
    bool saw_if = false;
    const ast::Unpack* unpack_node = nullptr;
    const ast::ParallelAssignment* parallel_node = nullptr;
    for (const auto& statement : parsed->statements) {
        saw_unpack |= std::holds_alternative<ast::Unpack>(statement.node);
        saw_parallel |= std::holds_alternative<ast::ParallelAssignment>(statement.node);
        saw_if |= std::holds_alternative<ast::If>(statement.node);
        if (const auto* node = std::get_if<ast::Unpack>(&statement.node)) unpack_node = node;
        if (const auto* node = std::get_if<ast::ParallelAssignment>(&statement.node)) parallel_node = node;
    }
    for (const auto& expression : parsed->expressions)
        saw_record |= std::holds_alternative<ast::RecordLiteral>(expression.node);
    tt::expect(saw_unpack && saw_record, "aggregate motion value forms retained");
    tt::expect(breakout ? saw_if : saw_parallel, "fixture-specific control or parallel form retained");
    tt::expect(unpack_node && unpack_node->bindings.size() == 2 &&
               unpack_node->bindings[0].field == "position" &&
               unpack_node->bindings[1].field == "velocity", "unpack keeps selected field source order");
    if (!breakout) {
        tt::expect(parallel_node && parallel_node->targets.size() == 2 &&
                   parallel_node->values.size() == 2, "parallel assignment keeps two independent lists");
        if (parallel_node) {
            const auto& left = parsed->places[parallel_node->targets[0]];
            const auto& right = parsed->places[parallel_node->targets[1]];
            tt::expect(left.root == "ball" && right.root == "ball" &&
                       left.steps.size() == 1 && right.steps.size() == 1,
                       "parallel targets keep source order and independent field paths");
        }
    }
    const auto& first = parsed->globals.front();
    const auto* structure = std::get_if<ast::StructDef>(&first);
    tt::expect(structure && structure->source.begin == source.find("struct") &&
               structure->source.end > structure->source.begin, "AST source span retained");
}

void aggregate_motion() { parse_file(FACIO_AGGREGATE_MOTION_FIXTURE, false); }
void breakout_sketch() { parse_file(SUBLEQ_BREAKOUT_FIXTURE, true); }

void constant_forms_and_lifetime() {
    const auto parsed = []() -> std::optional<ast::Program> {
        const std::string source =
            "const int STEP = 4; int x; int k; "
            "x = x * 4; x = 4 * x; x = x * (2 + 2); x = x * STEP; x = x * k;";
        const auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
        if (!tokens) return std::nullopt;
        auto program = facio::compiler::adapters::BisonParser{}.parse(*tokens);
        if (!program) return std::nullopt;
        return std::move(*program);
    }();
    tt::expect(parsed && parsed->entry.size() == 5, "five aggregate motion multiplication forms parse");
    if (!parsed || parsed->entry.size() != 5 || parsed->globals.empty()) return;
    for (std::size_t i = 0; i < 5; ++i) {
        const auto* assignment = std::get_if<ast::Assignment>(&parsed->statements[parsed->entry[i]].node);
        const auto* multiply = assignment ?
            std::get_if<ast::Binary>(&parsed->expressions[assignment->value].node) : nullptr;
        tt::expect(multiply && multiply->op == ast::BinaryOp::multiply,
                   "parser retains multiplication without classifying it");
        if (!multiply) return;
        const auto& left = parsed->expressions[multiply->left].node;
        const auto& right = parsed->expressions[multiply->right].node;
        const bool left_literal = std::holds_alternative<ast::IntLiteral>(left);
        const bool right_literal = std::holds_alternative<ast::IntLiteral>(right);
        const bool right_group = std::holds_alternative<ast::Grouped>(right);
        const auto* right_name = std::get_if<ast::Name>(&right);
        tt::expect(i == 0 ? right_literal : i == 1 ? left_literal : i == 2 ? right_group :
                   right_name && right_name->value == (i == 3 ? "STEP" : "k"),
                   "literal, grouped expression and names retain original side");
    }
    const auto* constant = std::get_if<ast::ConstantDecl>(&parsed->globals[0]);
    tt::expect(constant && constant->name == "STEP", "AST owns identifier text after source dies");
}

void record_order_and_semantic_boundary() {
    const std::string source =
        "struct V { int x; int y; }; V value; value = V { y: 2, x: 1 };";
    const auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    tt::expect(bool(tokens), "record source scans");
    if (!tokens) return;
    const auto parsed = facio::compiler::adapters::BisonParser{}.parse(*tokens);
    tt::expect(bool(parsed), "record source parses");
    if (!parsed || parsed->entry.empty()) return;
    const auto* assignment = std::get_if<ast::Assignment>(&parsed->statements[parsed->entry[0]].node);
    const auto* record = assignment ?
        std::get_if<ast::RecordLiteral>(&parsed->expressions[assignment->value].node) : nullptr;
    tt::expect(record && record->fields.size() == 2 && record->fields[0].name == "y" &&
               record->fields[1].name == "x", "record field source order survives parsing");
    if (record && record->fields.size() >= 2) {
        tt::expect(record->fields[0].source.begin == source.find("y: 2") &&
                   record->fields[1].source.begin == source.find("x: 1"),
                   "field source spans correspond to original order");
    }
    const std::string semantic_invalid_source =
        "struct S { int x; int x; }; const int K = 1 / 0; return;";
    const auto semantic_invalid = facio::compiler::adapters::FlexScanner::scan(semantic_invalid_source);
    tt::expect(bool(semantic_invalid), "semantic boundary corpus scans");
    if (semantic_invalid)
        tt::expect(bool(facio::compiler::adapters::BisonParser{}.parse(*semantic_invalid)),
                   "duplicate field, constant trap and top-level return remain semantic checks");
}

void deterministic_source_mutations() {
    const std::string baseline = "struct V { int x; }; V v; v.x += 1; halt();";
    const facio::compiler::adapters::BisonParser parser;
    for (std::size_t i = 0; i <= baseline.size(); i += 3) {
        auto source = baseline;
        source.insert(i, "@");
        const auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
        tt::expect(bool(tokens), "mutated source scans to invalid token");
        if (!tokens) return;
        const auto parsed = parser.parse(*tokens);
        tt::expect(!parsed && parsed.error().code == facio::compiler::CompileError::syntax,
                   "invalid byte at deterministic offset gives syntax code");
    }
    const auto tokens = facio::compiler::adapters::FlexScanner::scan(baseline);
    tt::expect(tokens && bool(parser.parse(*tokens)), "valid source parses after mutation corpus");
}

void array_value_source() {
    const std::string source =
        "struct Board { int bricks[50]; }; "
        "Board board = Board { bricks: [1; 50] }; "
        "int values[50] = [1; 50]; "
        "int trio[3] = [1, 2, 3]; trio = [4, 5, 6]; "
        "board.bricks = values;";
    const auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    tt::expect(bool(tokens), "array value source scans");
    if (!tokens) return;
    const auto parsed = facio::compiler::adapters::BisonParser{}.parse(*tokens);
    tt::expect(parsed && parsed->globals.size() == 4 && parsed->entry.size() == 2,
               "array values parse in record, declaration and assignment positions");
    if (!parsed) return;
    bool saw_repeat = false;
    bool saw_list = false;
    for (const auto& expr : parsed->expressions) {
        saw_repeat |= std::holds_alternative<ast::ArrayRepeat>(expr.node);
        saw_list |= std::holds_alternative<ast::ArrayList>(expr.node);
    }
    tt::expect(saw_repeat && saw_list, "both array constructors survive Scanner to Parser");
}

void arithmetic_operator_ast() {
    const std::string source =
        "int x; x = 2 * 3; x = 8 / 2; x = 8 % 3; x = -x; if (!x) { x = 1; }";
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    tt::expect(bool(tokens), "arithmetic operator family scans");
    if (!tokens) return;
    auto parsed = facio::compiler::adapters::BisonParser{}.parse(*tokens);
    tt::expect(parsed && parsed->entry.size() == 5, "operator family produces five source statements");
    if (!parsed) return;
    bool multiply = false, divide = false, modulo = false;
    bool negate = false, logical_not = false;
    for (const auto& expression : parsed->expressions) {
        if (const auto* binary = std::get_if<ast::Binary>(&expression.node)) {
            multiply |= binary->op == ast::BinaryOp::multiply;
            divide |= binary->op == ast::BinaryOp::divide;
            modulo |= binary->op == ast::BinaryOp::modulo;
        }
        if (const auto* unary = std::get_if<ast::Unary>(&expression.node)) {
            negate |= unary->op == ast::UnaryOp::negate;
            logical_not |= unary->op == ast::UnaryOp::logical_not;
        }
    }
    tt::expect(multiply && divide && modulo && negate && logical_not,
               "parser AST retains *, /, %, unary minus and logical not as distinct operations");
}

void consteval_source_round_trip() {
    const std::string source =
        "const int SCALE = 256; "
        "consteval function int[4] make(int seed) { "
        "  int table[4]; int i = 0; "
        "  while (i < 4) { table[i] = seed + i; i += 1; } "
        "  return table; "
        "} "
        "const int values[4] = make(SCALE);";
    const auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    tt::expect(tokens && std::ranges::any_of(*tokens, [](const facio::compiler::domain::Token& token) {
        return token.kind == facio::compiler::domain::TokenKind::consteval_kw;
    }),
               "composed scanner retains the consteval keyword");
    if (!tokens) return;
    const auto parsed = facio::compiler::adapters::BisonParser{}.parse(*tokens);
    tt::expect(parsed && parsed->globals.size() == 3,
               "scanner and parser preserve constant, function and aggregate result declaration");
    if (!parsed || parsed->globals.size() != 3) return;
    const auto* function = std::get_if<ast::ConstevalFunction>(&parsed->globals[1]);
    const auto* constant = std::get_if<ast::ConstantDecl>(&parsed->globals[2]);
    tt::expect(function && function->parameters.size() == 1 &&
               function->result_extent && constant && constant->extent &&
               std::holds_alternative<ast::CallExpr>(parsed->expressions[constant->value].node),
               "typed call boundary retains parameter and fixed array shapes without executing them");
}
}

template<> struct jh::test::tiny_test::test<"aggregate motion source"> :
    jh::test::tiny_test::test_definition<"aggregate motion source", &tests::aggregate_motion> {};
template<> struct jh::test::tiny_test::test<"breakout sketch source"> :
    jh::test::tiny_test::test_definition<"breakout sketch source", &tests::breakout_sketch> {};
template<> struct jh::test::tiny_test::test<"constant raw forms"> :
    jh::test::tiny_test::test_definition<"constant raw forms", &tests::constant_forms_and_lifetime> {};
template<> struct jh::test::tiny_test::test<"record field order"> :
    jh::test::tiny_test::test_definition<"record field order", &tests::record_order_and_semantic_boundary> {};
template<> struct jh::test::tiny_test::test<"source mutations"> :
    jh::test::tiny_test::test_definition<"source mutations", &tests::deterministic_source_mutations> {};
template<> struct jh::test::tiny_test::test<"array value source"> :
    jh::test::tiny_test::test_definition<"array value source", &tests::array_value_source> {};
template<> struct jh::test::tiny_test::test<"arithmetic AST operators"> :
    jh::test::tiny_test::test_definition<"arithmetic AST operators", &tests::arithmetic_operator_ast> {};
template<> struct jh::test::tiny_test::test<"consteval scanner parser"> :
    jh::test::tiny_test::test_definition<"consteval scanner parser", &tests::consteval_source_round_trip> {};
template<> struct jh::test::tiny_test::session<"scanner parser composed"> :
    jh::test::tiny_test::session_definition<"scanner parser composed",
        jh::test::tiny_test::test<"aggregate motion source">,
        jh::test::tiny_test::test<"breakout sketch source">,
        jh::test::tiny_test::test<"constant raw forms">,
        jh::test::tiny_test::test<"record field order">,
        jh::test::tiny_test::test<"source mutations">,
        jh::test::tiny_test::test<"array value source">,
        jh::test::tiny_test::test<"arithmetic AST operators">,
        jh::test::tiny_test::test<"consteval scanner parser">> {};
namespace tests { [[maybe_unused]] const tt::session<"scanner parser composed"> registered{}; }
