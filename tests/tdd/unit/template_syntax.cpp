#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include "adapters/flex_bison/flex_scanner.hpp"
#include "adapters/flex_bison/bison_parser.hpp"

#include <string>
#include <string_view>
#include <variant>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace a = facio::compiler::domain::ast;

auto parse(std::string_view source) {
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    if (!tokens) return facio::compiler::ports::ParseResult{
        facio::compiler::CompileFailure{tokens.error(), {}, {}}};
    return facio::compiler::adapters::BisonParser::parse(*tokens);
}

void declaration_arguments_and_constraint() {
    constexpr std::string_view source =
        "template<int N, bool Enabled> requires (Enabled && N > 0) "
        "struct Fixed { int raw; }; "
        "Fixed<128+128> value;";
    const auto parsed = parse(source);
    tt::expect(parsed && parsed->templates.size() == 1 && parsed->globals.size() == 1,
               "value template and concrete type use parse together");
    if (!parsed || parsed->templates.empty() || parsed->globals.empty()) return;
    const auto& templated = parsed->templates.front();
    tt::expect(templated.value_formals.size() == 2 && templated.constraint &&
               templated.constraint_source &&
               std::holds_alternative<a::StructDef>(templated.declaration),
               "AST keeps ordered typed formals, requires expression and declaration kind");
    const auto* variable = std::get_if<a::VariableDecl>(&parsed->globals.front());
    tt::expect(variable && variable->type.template_arguments.size() == 1 &&
               variable->type.template_arguments.front().source.begin == source.find("128+128") &&
               std::holds_alternative<a::Binary>(parsed->expressions[
                   variable->type.template_arguments.front().value].node),
               "type template-id keeps full arithmetic argument and its source span");
}

void nested_calls_and_parenthesized_comparison() {
    constexpr std::string_view source =
        "template<int N> struct Fixed { int raw; }; "
        "template<bool Enabled> struct Flag { int raw; }; "
        "template<int N> consteval function int scale(int x) { return x * N; } "
        "Fixed<scale<128>(2)> value; Flag<(3 > 2)> flag; "
        "Fixed<256> other = Fixed<256> { raw: 7 }; "
        "const int result = scale<128>(2);";
    const auto parsed = parse(source);
    tt::expect(parsed && parsed->templates.size() == 3 && parsed->globals.size() == 4,
               "nested template call and parenthesized greater-than parse");
    if (!parsed || parsed->globals.size() != 4) return;
    const auto* value = std::get_if<a::VariableDecl>(&parsed->globals[0]);
    const auto* flag = std::get_if<a::VariableDecl>(&parsed->globals[1]);
    const auto* other = std::get_if<a::VariableDecl>(&parsed->globals[2]);
    tt::expect(value && flag && other && value->type.template_arguments.size() == 1 &&
               flag->type.template_arguments.size() == 1 && other->initializer &&
               std::holds_alternative<a::CallExpr>(parsed->expressions[
                   value->type.template_arguments.front().value].node) &&
               std::holds_alternative<a::Grouped>(parsed->expressions[
                   flag->type.template_arguments.front().value].node) &&
               std::holds_alternative<a::RecordLiteral>(parsed->expressions[*other->initializer].node),
               "AST distinguishes nested call, grouped comparison and specialized constructor");
}

void procedure_call_and_legacy_comparison() {
    constexpr std::string_view source =
        "template<int N> struct Fixed { int raw; }; "
        "template<int N> procedure add(Fixed<N> x, into Fixed<N> dst) { dst = x; } "
        "input int x; bool less; Fixed<256> value; "
        "less = x < 2; add<128+128>(value, value);";
    const auto parsed = parse(source);
    tt::expect(parsed && parsed->templates.size() == 2 && parsed->entry.size() == 2,
               "template procedure and ordinary comparison share the grammar");
    if (!parsed || parsed->entry.size() != 2) return;
    const auto* call = std::get_if<a::Call>(&parsed->statements[parsed->entry[1]].node);
    tt::expect(call && call->template_arguments.size() == 1 &&
               call->template_arguments.front().source.begin == source.find("128+128"),
               "procedure template-id keeps its explicit argument source span");
    const auto* assignment = std::get_if<a::Assignment>(&parsed->statements[parsed->entry[0]].node);
    tt::expect(assignment &&
               std::get_if<a::Binary>(&parsed->expressions[assignment->value].node) &&
               std::get<a::Binary>(parsed->expressions[assignment->value].node).op == a::BinaryOp::less,
               "x < 2 remains a relational expression");
}

void local_shadow_keeps_comparisons() {
    constexpr std::string_view source =
        "template<int N> consteval function int calc() { return N; } "
        "procedure inspect(int calc, int x) { "
        "bool result; result = calc < 1 && x > (0); }";
    const auto parsed = parse(source);
    tt::expect(parsed && parsed->procedures.size() == 1,
               "a local value shadows the template family during comparison parsing");
    if (!parsed || parsed->procedures.empty()) return;
    const auto& body = parsed->blocks[parsed->procedures.front().body];
    const auto* assignment = body.statements.empty() ? nullptr :
        std::get_if<a::Assignment>(&parsed->statements[body.statements.front()].node);
    const auto* logical = assignment ? std::get_if<a::Binary>(&parsed->expressions[assignment->value].node) : nullptr;
    tt::expect(assignment != nullptr, "shadowed comparison retains assignment statement");
    tt::expect(logical != nullptr, "shadowed comparison retains binary expression");
    tt::expect(logical && logical->op == a::BinaryOp::logical_and,
               "comparison operands remain a logical conjunction");
    tt::expect(logical && std::get_if<a::Binary>(&parsed->expressions[logical->left].node) &&
               std::get<a::Binary>(parsed->expressions[logical->left].node).op == a::BinaryOp::less,
               "shadowed calc < 1 remains a relational operand before another greater-than");

    constexpr std::string_view formal_source =
        "template<int N> consteval function int calc() { return N; } "
        "template<int calc, int x> requires (calc < 1 && x > (0)) "
        "struct Choice { int raw; };";
    const auto formal = parse(formal_source);
    tt::expect(formal && formal->templates.size() == 2 && formal->templates[1].constraint,
               "a value formal shadows the template name in its own constraint");
    if (!formal || formal->templates.size() != 2 || !formal->templates[1].constraint) return;
    const auto* grouped = std::get_if<a::Grouped>(&formal->expressions[*formal->templates[1].constraint].node);
    const auto* predicate = grouped
        ? std::get_if<a::Binary>(&formal->expressions[grouped->inner].node) : nullptr;
    tt::expect(predicate && predicate->op == a::BinaryOp::logical_and,
               "constraint keeps the shadowed comparison and conjunction");

    constexpr std::string_view bounded_formal =
        "template<int N> consteval function int x() { return N; } "
        "template<int data[(1 < 2)], int x> "
        "requires (x < 1 && data[0] > (0)) struct Choice { int raw; };";
    const auto bounded = parse(bounded_formal);
    tt::expect(bounded && bounded->templates.size() == 2 && bounded->templates[1].constraint,
               "comparison inside a formal array bound does not end the template header");
    if (bounded && bounded->templates.size() == 2 && bounded->templates[1].constraint) {
        const auto* wrapper = std::get_if<a::Grouped>(&bounded->expressions[
            *bounded->templates[1].constraint].node);
        const auto* expression = wrapper
            ? std::get_if<a::Binary>(&bounded->expressions[wrapper->inner].node) : nullptr;
        tt::expect(expression && expression->op == a::BinaryOp::logical_and,
                   "later value formal still shadows the template family in requires");
    }

    constexpr std::string_view local_source =
        "template<int N> consteval function int calc() { return N; } "
        "input int x; procedure inspect() { "
        "int calc; bool result; result = calc < 1 && x > (0); }";
    const auto local = parse(local_source);
    tt::expect(local && local->procedures.size() == 1,
               "a local declaration shadows the template family inside its block");

    constexpr std::string_view restored_source =
        "template<int N> procedure mark() { } "
        "procedure inspect(int x) { "
        "{ int mark; bool b; b = mark < 1 && x > (0); } "
        "mark<1>(); }";
    const auto restored = parse(restored_source);
    tt::expect(restored && restored->procedures.size() == 1,
               "leaving a nested block restores the visible template callable");
    if (restored && !restored->procedures.empty()) {
        const auto& outer = restored->blocks[restored->procedures.front().body];
        const auto* call = outer.statements.size() == 2
            ? std::get_if<a::Call>(&restored->statements[outer.statements[1]].node) : nullptr;
        tt::expect(call && call->template_arguments.size() == 1,
                   "post-block template call retains its explicit argument");
    }
}

void record_constraint_preserves_template_name() {
    constexpr std::string_view source =
        "struct Pair { int raw; }; "
        "template<int N> requires (Pair { raw: 1 }.raw > 0) "
        "struct Choice { int raw; }; "
        "int result; result = Choice<1> { raw: 2 }.raw;";
    const auto parsed = parse(source);
    tt::expect(parsed && parsed->templates.size() == 1 && parsed->entry.size() == 1,
               "record literal in requires does not hide the following template header");
    if (!parsed || parsed->entry.empty()) return;
    const auto* assignment = std::get_if<a::Assignment>(&parsed->statements[parsed->entry.front()].node);
    const auto* field = assignment
        ? std::get_if<a::FieldAccess>(&parsed->expressions[assignment->value].node) : nullptr;
    const auto* record = field
        ? std::get_if<a::RecordLiteral>(&parsed->expressions[field->base].node) : nullptr;
    tt::expect(record && record->template_arguments.size() == 1,
               "Choice<1> constructor keeps its explicit argument");
}

void generic_return_type_does_not_hide_parameters() {
    constexpr std::string_view source =
        "template<int N> struct Fixed { int raw; }; "
        "template<int N> consteval function int calc() { return N; } "
        "consteval function Fixed<calc<1>()> make(int calc, int x) { "
        "bool less; less = calc < 1 && x > (0); "
        "return Fixed<1> { raw: 2 }; }";
    const auto parsed = parse(source);
    tt::expect(parsed && parsed->globals.size() == 1,
               "generic return type may contain a nested template call before parameters");
    if (!parsed || parsed->globals.empty()) return;
    const auto* function = std::get_if<a::ConstevalFunction>(&parsed->globals.front());
    if (!function) { tt::expect(false, "compile-time function remains a global definition"); return; }
    const auto& body = parsed->blocks[function->body];
    const auto* assignment = body.statements.empty() ? nullptr :
        std::get_if<a::Assignment>(&parsed->statements[body.statements.front()].node);
    const auto* binary = assignment
        ? std::get_if<a::Binary>(&parsed->expressions[assignment->value].node) : nullptr;
    tt::expect(binary && binary->op == a::BinaryOp::logical_and,
               "function parameter calc shadows the template in body comparisons");
}

void angle_comparison_requires_grouping() {
    constexpr std::string_view prefix =
        "template<bool B> struct Flag { int raw; }; ";
    constexpr std::string_view accepted[] = {
        "Flag<(1 < 3)> value;",
        "Flag<(3 > 1)> value;",
        "Flag<1 <= 3> value;",
        "Flag<(1 <= 3)> value;",
        "Flag<3 >= 1> value;",
        "Flag<(3 >= 1)> value;",
        "Flag<1 == 1> value;",
        "Flag<(1 == 1)> value;",
        "Flag<1 != 2> value;",
        "Flag<(1 != 2)> value;",
        "Flag<(A < B) && Enabled> value;",
        "Flag<pred(1 < 3)> value;",
    };
    for (const auto text : accepted) {
        const auto source = std::string(prefix) + std::string(text);
        const auto parsed = parse(source);
        tt::expect(parsed && parsed->globals.size() == 1,
                   "grouped angle comparison or whole-token operator parses");
    }
    const auto grouped_source = std::string(prefix) + "Flag<(1 < 3)> value;";
    const auto grouped = parse(grouped_source);
    const auto* variable = grouped && !grouped->globals.empty()
        ? std::get_if<a::VariableDecl>(&grouped->globals.front()) : nullptr;
    const auto* argument = variable && !variable->type.template_arguments.empty()
        ? &variable->type.template_arguments.front() : nullptr;
    const auto* wrapper = argument
        ? std::get_if<a::Grouped>(&grouped->expressions[argument->value].node) : nullptr;
    const auto* comparison = wrapper
        ? std::get_if<a::Binary>(&grouped->expressions[wrapper->inner].node) : nullptr;
    tt::expect(comparison && comparison->op == a::BinaryOp::less,
               "parenthesized template value retains a less-than AST node");
    constexpr std::string_view invalid[] = {
        "Flag<1 < 3> value;", "Flag<(1) < (3)> value;",
        "Flag<3 > 1> value;", "Flag<(3) > (1)> value;",
    };
    for (const auto text : invalid) {
        const auto source = std::string(prefix) + std::string(text);
        const auto parsed = parse(source);
        tt::expect(!parsed && parsed.error().code == facio::compiler::CompileError::syntax &&
                   parsed.error().origin.end > parsed.error().origin.begin,
                   "top-level less-than in template arguments is a source-located syntax error");
    }
    constexpr std::string_view nested =
        "template<bool B> struct Flag { int raw; }; "
        "template<bool B> consteval function bool pred_t() { return B; } "
        "Flag<pred_t<(1 < 3)>()> value;";
    const auto parsed_nested = parse(nested);
    tt::expect(parsed_nested && parsed_nested->globals.size() == 1,
               "nested compile-time function template applies the same comparison rule");
}

void forbidden_declaration_forms() {
    constexpr std::string_view invalid[] = {
        "template<int A = 3> struct Bad { int x; };",
        "template<> struct Choice<3> { int x; };",
        "template<int A> struct Pair<A, 3> { int x; };",
    };
    for (auto source : invalid) {
        const auto parsed = parse(source);
        tt::expect(!parsed && parsed.error().code == facio::compiler::CompileError::syntax,
                   "default argument or specialization declaration is rejected by grammar");
    }
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"template declarations"> :
    jh::test::tiny_test::test_definition<"template declarations",
        &tests::declaration_arguments_and_constraint> {};
template<> struct jh::test::tiny_test::test<"template nested expressions"> :
    jh::test::tiny_test::test_definition<"template nested expressions",
        &tests::nested_calls_and_parenthesized_comparison> {};
template<> struct jh::test::tiny_test::test<"template calls and comparison"> :
    jh::test::tiny_test::test_definition<"template calls and comparison",
        &tests::procedure_call_and_legacy_comparison> {};
template<> struct jh::test::tiny_test::test<"template forbidden declarations"> :
    jh::test::tiny_test::test_definition<"template forbidden declarations",
        &tests::forbidden_declaration_forms> {};
template<> struct jh::test::tiny_test::test<"template lexical shadow"> :
    jh::test::tiny_test::test_definition<"template lexical shadow",
        &tests::local_shadow_keeps_comparisons> {};
template<> struct jh::test::tiny_test::test<"template angle comparisons"> :
    jh::test::tiny_test::test_definition<"template angle comparisons",
        &tests::angle_comparison_requires_grouping> {};
template<> struct jh::test::tiny_test::test<"template record constraint"> :
    jh::test::tiny_test::test_definition<"template record constraint",
        &tests::record_constraint_preserves_template_name> {};
template<> struct jh::test::tiny_test::test<"template generic return shadow"> :
    jh::test::tiny_test::test_definition<"template generic return shadow",
        &tests::generic_return_type_does_not_hide_parameters> {};
template<> struct jh::test::tiny_test::session<"template syntax unit"> :
    jh::test::tiny_test::session_definition<"template syntax unit",
        jh::test::tiny_test::test<"template declarations">,
        jh::test::tiny_test::test<"template nested expressions">,
        jh::test::tiny_test::test<"template calls and comparison">,
        jh::test::tiny_test::test<"template forbidden declarations">,
        jh::test::tiny_test::test<"template lexical shadow">,
        jh::test::tiny_test::test<"template angle comparisons">,
        jh::test::tiny_test::test<"template record constraint">,
        jh::test::tiny_test::test<"template generic return shadow">> {};
namespace tests { [[maybe_unused]] const tt::session<"template syntax unit"> registered{}; }
