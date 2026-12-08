#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include "adapters/flex_bison/flex_scanner.hpp"
#include "adapters/flex_bison/bison_parser.hpp"
#include "implementations/template_resolution/ast_specializer.hpp"

#include <cstdint>
#include <string_view>
#include <variant>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace a = facio::compiler::domain::ast;
namespace impl = facio::compiler::implementations;

auto parse(std::string_view source) {
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    if (!tokens) return facio::compiler::ports::ParseResult{
        facio::compiler::CompileFailure{tokens.error(), {}, {}}};
    return facio::compiler::adapters::BisonParser::parse(*tokens);
}

const a::Expression* returned_value(const a::Program& program,
                                     const a::Procedure& procedure) {
    const auto& block = program.blocks[procedure.body];
    if (block.statements.empty()) return nullptr;
    const auto* assign = std::get_if<a::Assignment>(
        &program.statements[block.statements.front()].node);
    return assign ? &program.expressions[assign->value] : nullptr;
}

void independent_scalar_instances_preserve_original_source() {
    auto parsed = parse(
        "template<int N> procedure add(int x, into int dst) { dst = x + N; }");
    if (!parsed || parsed->templates.size() != 1) {
        tt::expect(false, "procedure template source parses"); return;
    }
    const auto original = std::get<a::Procedure>(parsed->templates[0].declaration);
    auto first = impl::AstSpecializer::procedure(*parsed, original,
        {{"N", std::int32_t{3}}}, "add$3");
    auto second = impl::AstSpecializer::procedure(*parsed, original,
        {{"N", std::int32_t{4}}}, "add$4");
    tt::expect(first && second && first->body != second->body &&
               first->body != original.body && second->body != original.body,
               "each concrete procedure receives independent AST storage");
    if (!first || !second) return;
    const auto* original_value = returned_value(*parsed, original);
    const auto* first_value = returned_value(*parsed, *first);
    const auto* second_value = returned_value(*parsed, *second);
    if (!original_value || !first_value || !second_value) {
        tt::expect(false, "all three procedure bodies retain an assignment"); return;
    }
    const auto* original_binary = std::get_if<a::Binary>(&original_value->node);
    const auto* first_binary = std::get_if<a::Binary>(&first_value->node);
    const auto* second_binary = std::get_if<a::Binary>(&second_value->node);
    tt::expect(original_binary && first_binary && second_binary &&
               std::holds_alternative<a::Name>(parsed->expressions[original_binary->right].node) &&
               std::get<a::IntLiteral>(parsed->expressions[first_binary->right].node).digits == "3" &&
               std::get<a::IntLiteral>(parsed->expressions[second_binary->right].node).digits == "4",
               "the original formal remains symbolic while each clone receives its own value");
}

void local_shadow_is_not_substituted() {
    auto parsed = parse(
        "template<int N> procedure sample() { int N; int result; result = N; }");
    if (!parsed) { tt::expect(false, "shadowing template source parses"); return; }
    const auto original = std::get<a::Procedure>(parsed->templates[0].declaration);
    auto concrete = impl::AstSpecializer::procedure(*parsed, original,
        {{"N", std::int32_t{7}}}, "sample$7");
    if (!concrete) { tt::expect(false, "shadowing procedure specializes"); return; }
    const auto* value = returned_value(*parsed, *concrete);
    tt::expect(value && std::holds_alternative<a::Name>(value->node) &&
               std::get<a::Name>(value->node).value == "N",
               "a Block local shadows the outer template value formal");
}

void record_and_function_types_use_the_same_substitution() {
    auto parsed = parse(
        "template<int N> struct Buffer { int values[N]; }; "
        "template<int M> consteval function int plus(int x) { return x + M; }");
    if (!parsed || parsed->templates.size() != 2) {
        tt::expect(false, "record and function template source parses"); return;
    }
    auto record = impl::AstSpecializer::record(*parsed,
        std::get<a::StructDef>(parsed->templates[0].declaration),
        {{"N", std::int32_t{3}}}, "Buffer$3");
    auto function = impl::AstSpecializer::function(*parsed,
        std::get<a::ConstevalFunction>(parsed->templates[1].declaration),
        {{"M", std::int32_t{4}}}, "plus$4");
    tt::expect(record && function && record->fields[0].extent &&
               std::get<a::IntLiteral>(parsed->expressions[*record->fields[0].extent].node).digits == "3",
               "record field bounds receive their concrete formal value");
    if (!function) return;
    const auto& body = parsed->blocks[function->body];
    const auto& returned = std::get<a::Return>(
        parsed->statements[body.statements.front()].node);
    const auto& sum = std::get<a::Binary>(parsed->expressions[*returned.value].node);
    tt::expect(std::get<a::IntLiteral>(parsed->expressions[sum.right].node).digits == "4",
               "compile-time function bodies use the same concrete scalar substitution");
}

void predicate_clone_preserves_original_and_source() {
    auto parsed = parse(
        "template<int N> requires (N > 0) struct Choice { int raw; };");
    if (!parsed || parsed->templates.size() != 1 ||
        !parsed->templates[0].constraint) {
        tt::expect(false, "constrained template source parses"); return;
    }
    const auto original = *parsed->templates[0].constraint;
    auto concrete = impl::AstSpecializer::expression(*parsed, original,
        {{"N", std::int32_t{2}}});
    if (!concrete) {
        tt::expect(false, "predicate expression specializes"); return;
    }
    const auto comparison = [&](a::ExprId id) -> const a::Binary* {
        if (const auto* grouped =
                std::get_if<a::Grouped>(&parsed->expressions[id].node))
            id = grouped->inner;
        return std::get_if<a::Binary>(&parsed->expressions[id].node);
    };
    const auto* original_binary = comparison(original);
    const auto* concrete_binary = comparison(*concrete);
    tt::expect(original_binary && concrete_binary &&
               std::holds_alternative<a::Name>(
                   parsed->expressions[original_binary->left].node) &&
               std::holds_alternative<a::IntLiteral>(
                   parsed->expressions[concrete_binary->left].node) &&
               std::get<a::IntLiteral>(
                   parsed->expressions[concrete_binary->left].node).digits == "2" &&
               parsed->expressions[*concrete].source.begin ==
                   parsed->expressions[original].source.begin,
               "a concrete predicate substitutes only its clone and keeps the source site");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"independent template clones"> :
    jh::test::tiny_test::test_definition<"independent template clones",
        &tests::independent_scalar_instances_preserve_original_source> {};
template<> struct jh::test::tiny_test::test<"template local shadow"> :
    jh::test::tiny_test::test_definition<"template local shadow",
        &tests::local_shadow_is_not_substituted> {};
template<> struct jh::test::tiny_test::test<"record and function cloning"> :
    jh::test::tiny_test::test_definition<"record and function cloning",
        &tests::record_and_function_types_use_the_same_substitution> {};
template<> struct jh::test::tiny_test::test<"predicate expression cloning"> :
    jh::test::tiny_test::test_definition<"predicate expression cloning",
        &tests::predicate_clone_preserves_original_and_source> {};
template<> struct jh::test::tiny_test::session<"template AST specialization"> :
    jh::test::tiny_test::session_definition<"template AST specialization",
        jh::test::tiny_test::test<"independent template clones">,
        jh::test::tiny_test::test<"template local shadow">,
        jh::test::tiny_test::test<"record and function cloning">,
        jh::test::tiny_test::test<"predicate expression cloning">> {};
namespace tests { [[maybe_unused]] const tt::session<"template AST specialization"> registered{}; }
