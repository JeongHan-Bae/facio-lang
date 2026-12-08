#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>
#include "implementations/semantic_ast/builder.hpp"

#include <variant>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace a = facio::compiler::domain::ast;
namespace s = facio::compiler::domain::semantic_ast;
using facio::compiler::CompileError;
using facio::compiler::implementations::SemanticAstBuilder;

struct Fixture {
    a::Program syntax;
    a::ExprId expr(a::ExprNode node) {
        auto id = a::ExprId{static_cast<std::uint32_t>(syntax.expressions.size())};
        syntax.expressions.push_back({std::move(node), {id.value, id.value + 1}});
        return id;
    }
    a::PlaceId place(std::string name) {
        auto id = a::PlaceId{static_cast<std::uint32_t>(syntax.places.size())};
        syntax.places.push_back({std::move(name), {}, {id.value, id.value + 1}});
        return id;
    }
    void statement(a::StmtNode node) {
        auto id = a::StmtId{static_cast<std::uint32_t>(syntax.statements.size())};
        syntax.statements.push_back({std::move(node), {id.value, id.value + 1}});
        syntax.entry.push_back(id);
    }
};

void empty_and_known_sides() {
    const auto empty = SemanticAstBuilder{}.build({});
    tt::expect(empty && empty->syntax.entry.empty(), "empty source has a valid semantic AST");

    Fixture f;
    auto four = f.expr(a::IntLiteral{"4"});
    f.syntax.globals.emplace_back(a::ConstantDecl{{"int", {}}, "STEP", four, {1, 2}});
    f.syntax.globals.emplace_back(a::VariableDecl{a::Storage::ordinary, {"int", {}}, "x", {}, {}, {3, 4}});
    auto x = f.expr(a::Name{"x"});
    auto step = f.expr(a::Name{"STEP"});
    auto product = f.expr(a::Binary{a::BinaryOp::multiply, x, step});
    f.statement(a::Assignment{f.place("x"), a::AssignOp::replace, product});
    const auto result = SemanticAstBuilder{}.build(std::move(f.syntax));
    tt::expect(bool(result), "declared constant and runtime variable bind");
    if (!result) return;
    tt::expect(result->expressions[step]->constant.state == s::ConstState::known &&
               result->expressions[step]->constant.value == 4, "declared constant is Known(4)");
    tt::expect(result->expressions[x]->constant.state == s::ConstState::unknown &&
               result->expressions[product]->constant.state == s::ConstState::unknown,
               "ordinary variable stays unknown despite one source assignment");
    tt::expect(result->expressions[x]->binding && result->expressions[step]->binding &&
               *result->expressions[x]->binding != *result->expressions[step]->binding,
               "name nodes bind to distinct symbols");
}

void record_array_value() {
    Fixture f;
    auto length = f.expr(a::IntLiteral{"3"});
    f.syntax.globals.emplace_back(a::StructDef{"Board",
        {{{"int", {}}, "bricks", length, {1, 2}}}, {0, 3}});
    auto one = f.expr(a::IntLiteral{"1"});
    auto three = f.expr(a::IntLiteral{"3"});
    auto repeated = f.expr(a::ArrayRepeat{one, three});
    auto board = f.expr(a::RecordLiteral{"Board", {{"bricks", repeated, {4, 5}}}});
    f.syntax.globals.emplace_back(a::VariableDecl{a::Storage::output, {"Board", {}},
        "frame", {}, board, {6, 7}});
    const auto result = SemanticAstBuilder{}.build(std::move(f.syntax));
    tt::expect(bool(result), "record with repeated array initializer is typed");
    if (!result) return;
    tt::expect(result->types[result->expressions[repeated]->type].kind == s::TypeKind::array &&
               result->types[result->expressions[repeated]->type].length == 3,
               "repeat count determines array type");
    tt::expect(result->expressions[board]->compile_time_evaluable &&
               result->expressions[board]->constant.state == s::ConstState::unknown,
               "constant aggregate initializes global record without false scalar Known(0)");
}

void typed_failures_and_runtime_trap() {
    Fixture f;
    auto one = f.expr(a::IntLiteral{"1"});
    auto zero = f.expr(a::IntLiteral{"0"});
    auto divide = f.expr(a::Binary{a::BinaryOp::divide, one, zero});
    f.syntax.globals.emplace_back(a::VariableDecl{a::Storage::ordinary, {"int", {}}, "x", {}, {}, {1,2}});
    f.statement(a::Assignment{f.place("x"), a::AssignOp::replace, divide});
    auto runtime = SemanticAstBuilder{}.build(std::move(f.syntax));
    tt::expect(runtime && runtime->expressions[divide]->constant.state == s::ConstState::would_trap &&
               runtime->expressions[divide]->may_trap,
               "runtime division by zero remains a conditional trap fact");

    Fixture invalid;
    auto one_id = invalid.expr(a::IntLiteral{"1"});
    auto zero_id = invalid.expr(a::IntLiteral{"0"});
    auto bad = invalid.expr(a::Binary{a::BinaryOp::divide, one_id, zero_id});
    invalid.syntax.globals.emplace_back(a::ConstantDecl{{"int", {}}, "K", bad, {1, 2}});
    auto rejected = SemanticAstBuilder{}.build(std::move(invalid.syntax));
    tt::expect(!rejected && rejected.error().code == CompileError::constant_trap,
               "required constant trap is a typed compile error");
}

void logical_constant_and_host_record_boundaries() {
    Fixture f;
    const auto t = f.expr(a::BoolLiteral{true});
    const auto zero = f.expr(a::BoolLiteral{false});
    const auto and_true = f.expr(a::Binary{a::BinaryOp::logical_and, t, t});
    const auto and_false = f.expr(a::Binary{a::BinaryOp::logical_and, t, zero});
    const auto or_true = f.expr(a::Binary{a::BinaryOp::logical_or, zero, t});
    const auto or_false = f.expr(a::Binary{a::BinaryOp::logical_or, zero, zero});
    f.syntax.globals.emplace_back(a::ConstantDecl{{"bool", {}}, "AT", and_true, {1, 2}});
    f.syntax.globals.emplace_back(a::ConstantDecl{{"bool", {}}, "AF", and_false, {2, 3}});
    f.syntax.globals.emplace_back(a::ConstantDecl{{"bool", {}}, "OT", or_true, {3, 4}});
    f.syntax.globals.emplace_back(a::ConstantDecl{{"bool", {}}, "OF", or_false, {4, 5}});
    auto result = SemanticAstBuilder::build(std::move(f.syntax));
    tt::expect(bool(result), "known logical constants are accepted");
    if (result)
        tt::expect(result->expressions[and_true]->constant.value == 1 &&
                   result->expressions[and_false]->constant.value == 0 &&
                   result->expressions[or_true]->constant.value == 1 &&
                   result->expressions[or_false]->constant.value == 0,
                   "short-circuit facts leave the right operand as the decisive known value");

    Fixture boundary;
    boundary.syntax.globals.emplace_back(a::StructDef{"Mixed",
        {{{"bool", {}}, "flag", {}, {1, 2}}}, {0, 3}});
    boundary.syntax.globals.emplace_back(a::VariableDecl{a::Storage::output,
        {"Mixed", {}}, "frame", {}, {}, {4, 5}});
    auto accepted = SemanticAstBuilder::build(std::move(boundary.syntax));
    tt::expect(bool(accepted),
               "program Output root accepts a named record with a bool field");
}

void single_root_program_boundary() {
    Fixture roots;
    auto length = roots.expr(a::IntLiteral{"2"});
    roots.syntax.globals.emplace_back(a::StructDef{"Command",
        {{{"bool", {}}, "enabled", {}, {1, 2}},
          {{"int", {}}, "values", length, {3, 4}}}, {0, 5}});
    roots.syntax.globals.emplace_back(a::VariableDecl{a::Storage::input,
        {"Command", {}}, "request", {}, {}, {6, 7}});
    roots.syntax.globals.emplace_back(a::VariableDecl{a::Storage::output,
        {"bool", {}}, "ready", {}, {}, {8, 9}});
    const auto accepted = SemanticAstBuilder::build(std::move(roots.syntax));
    tt::expect(accepted && accepted->input_root && accepted->output_root &&
               accepted->symbols[*accepted->input_root].name == "request" &&
               accepted->symbols[*accepted->output_root].name == "ready",
               "one Input and one Output root accept mixed bool, int and fixed-array values");

    Fixture two_inputs;
    two_inputs.syntax.globals.emplace_back(a::VariableDecl{a::Storage::input,
        {"int", {}}, "left", {}, {}, {10, 11}});
    two_inputs.syntax.globals.emplace_back(a::VariableDecl{a::Storage::input,
        {"int", {}}, "right", {}, {}, {12, 13}});
    const auto rejected_input = SemanticAstBuilder::build(std::move(two_inputs.syntax));
    tt::expect(!rejected_input && rejected_input.error().code == CompileError::duplicate_input_root &&
               rejected_input.error().origin.begin == 12,
               "a second Input declaration is rejected at its own source site");

    Fixture two_outputs;
    two_outputs.syntax.globals.emplace_back(a::VariableDecl{a::Storage::output,
        {"int", {}}, "first", {}, {}, {20, 21}});
    two_outputs.syntax.globals.emplace_back(a::VariableDecl{a::Storage::output,
        {"int", {}}, "second", {}, {}, {22, 23}});
    const auto rejected_output = SemanticAstBuilder::build(std::move(two_outputs.syntax));
    tt::expect(!rejected_output && rejected_output.error().code == CompileError::duplicate_output_root &&
               rejected_output.error().origin.begin == 22,
               "a second Output declaration is rejected at its own source site");
}

a::BlockId function_body(Fixture& f, a::StmtNode statement) {
    const auto stmt = a::StmtId{static_cast<std::uint32_t>(f.syntax.statements.size())};
    f.syntax.statements.push_back({std::move(statement), {10, 11}});
    const auto block = a::BlockId{static_cast<std::uint32_t>(f.syntax.blocks.size())};
    f.syntax.blocks.push_back({{}, {stmt}, {9, 12}});
    return block;
}

void consteval_function_boundary() {
    Fixture valid;
    auto one = valid.expr(a::IntLiteral{"1"});
    auto body = function_body(valid, a::Return{one});
    valid.syntax.globals.emplace_back(a::ConstevalFunction{{"int", {}}, {}, "make",
        {}, body, {1, 12}});
    auto typed = SemanticAstBuilder::build(std::move(valid.syntax));
    tt::expect(typed && typed->consteval_functions.size() == 1 &&
               typed->consteval_functions[0].result == 0,
               "consteval result has a distinct typed function contract");

    Fixture mismatch;
    auto flag = mismatch.expr(a::BoolLiteral{true});
    auto wrong = function_body(mismatch, a::Return{flag});
    mismatch.syntax.globals.emplace_back(a::ConstevalFunction{{"int", {}}, {}, "wrong",
        {}, wrong, {1, 12}});
    auto rejected = SemanticAstBuilder::build(std::move(mismatch.syntax));
    tt::expect(!rejected && rejected.error().code == CompileError::type_mismatch,
               "consteval return type mismatch is rejected");
}

void consteval_effect_and_cycle() {
    Fixture input;
    input.syntax.globals.emplace_back(a::VariableDecl{a::Storage::input, {"int", {}},
        "key", {}, {}, {1, 2}});
    auto key = input.expr(a::Name{"key"});
    auto body = function_body(input, a::Return{key});
    input.syntax.globals.emplace_back(a::ConstevalFunction{{"int", {}}, {}, "read_key",
        {}, body, {3, 12}});
    auto rejected = SemanticAstBuilder::build(std::move(input.syntax));
    tt::expect(!rejected && rejected.error().code == CompileError::consteval_effect,
               "consteval cannot read host input");

    Fixture event;
    auto event_body = function_body(event, a::IntrinsicCall{a::IntrinsicKind::present, {3, 4}});
    event.syntax.globals.emplace_back(a::ConstevalFunction{{"int", {}}, {}, "emit",
        {}, event_body, {1, 12}});
    rejected = SemanticAstBuilder::build(std::move(event.syntax));
    tt::expect(!rejected && rejected.error().code == CompileError::consteval_effect,
               "consteval cannot publish a host event");

    Fixture recursion;
    auto call = recursion.expr(a::CallExpr{"self", {}});
    auto recursive_body = function_body(recursion, a::Return{call});
    recursion.syntax.globals.emplace_back(a::ConstevalFunction{{"int", {}}, {}, "self",
        {}, recursive_body, {1, 12}});
    rejected = SemanticAstBuilder::build(std::move(recursion.syntax));
    tt::expect(!rejected && rejected.error().code == CompileError::recursive_call,
               "direct consteval recursion is rejected");

    Fixture indirect;
    auto call_g = indirect.expr(a::CallExpr{"g", {}});
    auto f_body = function_body(indirect, a::Return{call_g});
    auto call_f = indirect.expr(a::CallExpr{"f", {}});
    auto g_body = function_body(indirect, a::Return{call_f});
    indirect.syntax.globals.emplace_back(a::ConstevalFunction{{"int", {}}, {}, "f",
        {}, f_body, {1, 12}});
    indirect.syntax.globals.emplace_back(a::ConstevalFunction{{"int", {}}, {}, "g",
        {}, g_body, {13, 24}});
    rejected = SemanticAstBuilder::build(std::move(indirect.syntax));
    tt::expect(!rejected && rejected.error().code == CompileError::recursive_call,
               "indirect consteval recursion is rejected");

    Fixture mutable_global;
    mutable_global.syntax.globals.emplace_back(a::VariableDecl{a::Storage::ordinary,
        {"int", {}}, "counter", {}, {}, {1, 2}});
    auto counter = mutable_global.expr(a::Name{"counter"});
    auto global_body = function_body(mutable_global, a::Return{counter});
    mutable_global.syntax.globals.emplace_back(a::ConstevalFunction{{"int", {}}, {}, "read_global",
        {}, global_body, {3, 12}});
    rejected = SemanticAstBuilder::build(std::move(mutable_global.syntax));
    tt::expect(!rejected && rejected.error().code == CompileError::consteval_effect,
               "consteval cannot read mutable global state");

    Fixture mutable_write;
    mutable_write.syntax.globals.emplace_back(a::VariableDecl{a::Storage::ordinary,
        {"int", {}}, "counter", {}, {}, {1, 2}});
    auto one_global = mutable_write.expr(a::IntLiteral{"1"});
    auto global_target = mutable_write.place("counter");
    auto write_body = function_body(mutable_write,
        a::Assignment{global_target, a::AssignOp::replace, one_global});
    mutable_write.syntax.globals.emplace_back(a::ConstevalFunction{{"int", {}}, {}, "write_global",
        {}, write_body, {3, 12}});
    rejected = SemanticAstBuilder::build(std::move(mutable_write.syntax));
    tt::expect(!rejected && rejected.error().code == CompileError::consteval_effect,
               "CE-004 forbids consteval mutation of mutable global state");

    Fixture output;
    output.syntax.globals.emplace_back(a::VariableDecl{a::Storage::output,
        {"int", {}}, "frame", {}, {}, {1, 2}});
    auto one_out = output.expr(a::IntLiteral{"1"});
    auto target = output.place("frame");
    auto output_body = function_body(output, a::Assignment{target, a::AssignOp::replace, one_out});
    output.syntax.globals.emplace_back(a::ConstevalFunction{{"int", {}}, {}, "write_frame",
        {}, output_body, {3, 12}});
    rejected = SemanticAstBuilder::build(std::move(output.syntax));
    tt::expect(!rejected && rejected.error().code == CompileError::consteval_effect,
               "consteval cannot write host output");

    Fixture bad_call;
    auto one = bad_call.expr(a::IntLiteral{"1"});
    auto g_return = function_body(bad_call, a::Return{one});
    auto wrong_argument = bad_call.expr(a::BoolLiteral{true});
    auto call_g_bad = bad_call.expr(a::CallExpr{"g", {wrong_argument}});
    auto f_return = function_body(bad_call, a::Return{call_g_bad});
    bad_call.syntax.globals.emplace_back(a::ConstevalFunction{{"int", {}}, {}, "g",
        {{{"int", {}}, "x", {1, 2}}}, g_return, {1, 12}});
    bad_call.syntax.globals.emplace_back(a::ConstevalFunction{{"int", {}}, {}, "f",
        {}, f_return, {13, 24}});
    rejected = SemanticAstBuilder::build(std::move(bad_call.syntax));
    tt::expect(!rejected && rejected.error().code == CompileError::type_mismatch,
               "consteval call checks value parameter types");

    Fixture nonrecursive;
    auto value = nonrecursive.expr(a::IntLiteral{"7"});
    auto callee_body = function_body(nonrecursive, a::Return{value});
    auto nested_call = nonrecursive.expr(a::CallExpr{"callee", {}});
    auto caller_body = function_body(nonrecursive, a::Return{nested_call});
    nonrecursive.syntax.globals.emplace_back(a::ConstevalFunction{{"int", {}}, {}, "callee",
        {}, callee_body, {1, 12}});
    nonrecursive.syntax.globals.emplace_back(a::ConstevalFunction{{"int", {}}, {}, "caller",
        {}, caller_body, {13, 24}});
    auto accepted = SemanticAstBuilder::build(std::move(nonrecursive.syntax));
    tt::expect(accepted && accepted->consteval_functions.size() == 2,
               "nonrecursive consteval-to-consteval call is typed and accepted");
}
}

template<> struct jh::test::tiny_test::test<"semantic empty and constants"> :
    jh::test::tiny_test::test_definition<"semantic empty and constants", &tests::empty_and_known_sides> {};
template<> struct jh::test::tiny_test::test<"semantic record array"> :
    jh::test::tiny_test::test_definition<"semantic record array", &tests::record_array_value> {};
template<> struct jh::test::tiny_test::test<"semantic typed failures"> :
    jh::test::tiny_test::test_definition<"semantic typed failures", &tests::typed_failures_and_runtime_trap> {};
template<> struct jh::test::tiny_test::test<"semantic logical host boundaries"> :
    jh::test::tiny_test::test_definition<"semantic logical host boundaries", &tests::logical_constant_and_host_record_boundaries> {};
template<> struct jh::test::tiny_test::test<"semantic single-root boundary"> :
    jh::test::tiny_test::test_definition<"semantic single-root boundary", &tests::single_root_program_boundary> {};
template<> struct jh::test::tiny_test::test<"semantic consteval function"> :
    jh::test::tiny_test::test_definition<"semantic consteval function", &tests::consteval_function_boundary> {};
template<> struct jh::test::tiny_test::test<"semantic consteval effects"> :
    jh::test::tiny_test::test_definition<"semantic consteval effects", &tests::consteval_effect_and_cycle> {};
template<> struct jh::test::tiny_test::session<"semantic AST unit"> :
    jh::test::tiny_test::session_definition<"semantic AST unit",
        jh::test::tiny_test::test<"semantic empty and constants">,
        jh::test::tiny_test::test<"semantic record array">,
        jh::test::tiny_test::test<"semantic typed failures">,
        jh::test::tiny_test::test<"semantic logical host boundaries">,
        jh::test::tiny_test::test<"semantic single-root boundary">,
        jh::test::tiny_test::test<"semantic consteval function">,
        jh::test::tiny_test::test<"semantic consteval effects">> {};
namespace tests { [[maybe_unused]] const tt::session<"semantic AST unit"> registered{}; }
