#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include "adapters/flex_bison/flex_scanner.hpp"
#include "adapters/flex_bison/bison_parser.hpp"
#include <facio/compiler/compiler.hpp>

#include <string_view>
#include <variant>

namespace tests {
namespace tt = jh::test::tiny_test;

bool parses(std::string_view source) {
    const auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    return tokens && bool(facio::compiler::adapters::BisonParser::parse(*tokens));
}

void header_ast_fidelity() {
    constexpr std::string_view source =
        "procedure run(const int seed) { "
        "if (int selected = seed; selected) { int a; } else { int b; } "
        "for (int index = 0; index < 2; index += 1) { int c; } "
        "{ int d; } }";
    const auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    tt::expect(bool(tokens), "source scans");
    if (!tokens) return;
    const auto parsed = facio::compiler::adapters::BisonParser::parse(*tokens);
    tt::expect(bool(parsed), "source parses");
    if (!parsed) return;
    namespace ast = facio::compiler::domain::ast;
    const auto& procedure = parsed->procedures.front();
    tt::expect(procedure.parameters.size() == 1 && procedure.parameters[0].declared_const &&
               procedure.parameters[0].const_source &&
               procedure.parameters[0].const_source->begin == source.find("const int seed"),
               "const mode survives in AST");
    const auto& body = parsed->blocks[procedure.body];
    tt::expect(body.statements.size() == 3, "three sibling statements retained");
    if (body.statements.size() != 3) return;
    const auto* branch = std::get_if<ast::If>(&parsed->statements[body.statements[0]].node);
    tt::expect(branch && branch->header && branch->header->name == "selected" &&
               branch->header->initializer && branch->else_branch,
               "if header and else remain distinct");
    if (branch && branch->header)
        tt::expect(branch->header->source.begin == source.find("int selected") &&
                   branch->header->source.end > branch->header->source.begin &&
                   parsed->statements[body.statements[0]].source.begin == source.find("if ("),
                   "if header and statement retain source locations");
    const auto* loop = std::get_if<ast::For>(&parsed->statements[body.statements[1]].node);
    tt::expect(loop && loop->header.name == "index" && loop->header.initializer &&
               std::holds_alternative<ast::Assignment>(parsed->statements[loop->step].node),
               "for header, step and body remain distinct");
    if (loop)
        tt::expect(loop->header.source.begin == source.find("int index") &&
                   parsed->statements[loop->step].source.begin == source.find("index +=") &&
                   parsed->blocks[loop->body].source.begin == source.find("{ int c; }"),
                   "for header, step and body retain distinct source locations");
    tt::expect(std::holds_alternative<ast::BlockStatement>(parsed->statements[body.statements[2]].node),
               "standalone block remains its own statement");
}

void qualified_value_formals() {
    tt::expect(parses("procedure project(const int v, into int out) { out = v; }"),
               "runtime procedure accepts a read-only value and a separate output formal");
    tt::expect(parses("consteval function int project(const int v) { return v; }"),
               "compile-time function accepts the same read-only value syntax");
    tt::expect(!parses("procedure bad(const into int x) {}") &&
               !parses("procedure bad(into const int x) {}") &&
               !parses("procedure bad(const const int x) {}"),
               "qualifiers cannot be stacked or repeated");
    tt::expect(!parses("template<const int N> struct Box { int value; };"),
               "template value formals do not inherit the callable qualifier grammar");
}

void headed_control_and_standalone_blocks() {
    tt::expect(parses("procedure run() { for (int i; i < 3; i += 1) { int value = i; } }"),
               "for header may use default initialization and a single assignment step");
    tt::expect(parses("procedure run() { if (int x = 1; x) { int a = x; } "
                      "else if (int y = 2; y) { int b = y; } else { int c; } }"),
               "each declaration-headed condition retains its own branch syntax");
    tt::expect(parses("procedure run() { { int x; } { int x; } }"),
               "sequential standalone blocks remain distinct statements");
    tt::expect(parses("input int req; output int out; yield(); "
                      "for (int i; i < 1; i += 1) { int t = req; "
                      "if (t < 0) { wait_input(); } } out = req; present();"),
               "a local comparison in a for body remains a comparison, not a template type");
}

void incomplete_headers_are_syntax_errors() {
    tt::expect(!parses("procedure run() { if (int x; x) {} }") &&
               !parses("procedure run() { for (;; ) {} }") &&
               !parses("procedure run() { for (int i = 0; i < 3; ) {} }") &&
               !parses("procedure run() { for (int i = 0; ; i += 1) {} }") &&
               !parses("procedure run() { while (int i = 0; i < 3) {} }"),
               "headed if requires an initializer, for requires three parts and while has no header declaration");
}

void const_formal_rejects_writes() {
    using facio::compiler::CompileError;
    constexpr std::string_view scalar =
        "procedure mutate(const int value) { value = 1; }";
    const auto scalar_result = facio::compiler::compile(scalar);
    tt::expect(!scalar_result && scalar_result.error().code == CompileError::readonly_target &&
               scalar_result.error().origin.begin == scalar.find("value = 1") &&
               !scalar_result.error().related_origins.empty() &&
               scalar_result.error().related_origins[0].begin == scalar.find("const int value"),
               "direct write through const formal is rejected at target");
    constexpr std::string_view field =
        "struct Pair { int item; }; procedure mutate(const Pair value) { value.item = 1; }";
    const auto field_result = facio::compiler::compile(field);
    tt::expect(!field_result && field_result.error().code == CompileError::readonly_target &&
               field_result.error().origin.begin == field.find("value.item"),
               "field write through const formal is rejected at target");
    constexpr std::string_view indexed =
        "struct Box { int values[2]; }; "
        "procedure mutate(const Box value) { value.values[0] = 1; }";
    const auto indexed_result = facio::compiler::compile(indexed);
    tt::expect(!indexed_result && indexed_result.error().code == CompileError::readonly_target &&
               indexed_result.error().origin.begin == indexed.find("value.values[0]"),
               "indexed subobject write through const formal is rejected");
    constexpr std::string_view unpack =
        "struct Pair { int item; }; procedure mutate(const Pair value) { "
        "unpack { item: value.item } = Pair{item: 1}; }";
    const auto unpack_result = facio::compiler::compile(unpack);
    tt::expect(!unpack_result && unpack_result.error().code == CompileError::readonly_target &&
               unpack_result.error().origin.begin == unpack.find("value.item"),
               "unpack destination through const formal is rejected");
    constexpr std::string_view parallel =
        "procedure mutate(const int value) { int other; (other, value) = (1, 2); }";
    const auto parallel_result = facio::compiler::compile(parallel);
    tt::expect(!parallel_result && parallel_result.error().code == CompileError::readonly_target &&
               parallel_result.error().origin.begin == parallel.find("value) ="),
               "parallel assignment rejects const destination at its place");
    constexpr std::string_view into =
        "procedure set(into int dst) { dst = 1; } "
        "procedure use(const int value) { set(value); }";
    const auto into_result = facio::compiler::compile(into);
    tt::expect(!into_result && into_result.error().code == CompileError::readonly_target &&
               into_result.error().origin.begin == into.find("value);"),
               "const value cannot be passed as an into destination");
    const auto dead_branch = facio::compiler::compile(
        "procedure mutate(const int value) { if (false) { value = 1; } }");
    tt::expect(!dead_branch && dead_branch.error().code == CompileError::readonly_target,
               "source const write is rejected even in a false branch");
    const auto read_result = facio::compiler::compile(
        "output int result; procedure copy(const int value) { result = value; }");
    tt::expect(bool(read_result), "read-only value formal remains readable");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"qualified value formal syntax"> :
    jh::test::tiny_test::test_definition<"qualified value formal syntax",
        &tests::qualified_value_formals> {};
template<> struct jh::test::tiny_test::test<"headed control syntax"> :
    jh::test::tiny_test::test_definition<"headed control syntax",
        &tests::headed_control_and_standalone_blocks> {};
template<> struct jh::test::tiny_test::test<"incomplete header syntax"> :
    jh::test::tiny_test::test_definition<"incomplete header syntax",
        &tests::incomplete_headers_are_syntax_errors> {};
template<> struct jh::test::tiny_test::test<"scope header AST fidelity"> :
    jh::test::tiny_test::test_definition<"scope header AST fidelity",
        &tests::header_ast_fidelity> {};
template<> struct jh::test::tiny_test::test<"const formal source semantics"> :
    jh::test::tiny_test::test_definition<"const formal source semantics",
        &tests::const_formal_rejects_writes> {};
template<> struct jh::test::tiny_test::session<"scope syntax unit"> :
    jh::test::tiny_test::session_definition<"scope syntax unit",
        jh::test::tiny_test::test<"qualified value formal syntax">,
        jh::test::tiny_test::test<"headed control syntax">,
        jh::test::tiny_test::test<"incomplete header syntax">,
        jh::test::tiny_test::test<"scope header AST fidelity">,
        jh::test::tiny_test::test<"const formal source semantics"> > {};
namespace tests { [[maybe_unused]] const tt::session<"scope syntax unit"> registered{}; }
