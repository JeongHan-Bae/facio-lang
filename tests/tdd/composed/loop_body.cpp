#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>

#include <string_view>

namespace tests {
namespace tt = jh::test::tiny_test;
using facio::compiler::CompileError;

void expect_error(std::string_view source, CompileError code, std::string_view label) {
    const auto result = facio::compiler::compile(source);
    tt::expect(!result && result.error().code == code, label);
}

void expect_valid(std::string_view source, std::string_view label) {
    const auto result = facio::compiler::compile(source);
    tt::expect(bool(result), label);
}

void source_bans_and_host_only() {
    expect_error("while (true) {}", CompileError::empty_loop_body,
                 "source-empty while body is rejected");
    expect_error("for (int i; i < 3; i += 1) {}", CompileError::empty_loop_body,
                 "source-empty for body is rejected independently of its step");
    expect_error("int n; while (((false))) { n += 1; }",
                 CompileError::literal_false_while,
                 "direct false literal keeps priority over the body");
    expect_error("while (true) { yield(); present(); wait_input(); }",
                 CompileError::host_only_loop_body,
                 "only suspension and interaction yields the distinct diagnostic");
    expect_error("input bool ready; while (!ready) { wait_input(); }",
                 CompileError::host_only_loop_body,
                 "a header read does not make a host-only body data-dependent");
    expect_error("input int x; while (true) { int t = x; wait_input(); }",
                 CompileError::host_only_loop_body,
                 "a harmless discarded read does not mask host-only interaction");
    expect_valid("input bool ready; while (true) { bool t = ready; "
                 "if (t) { wait_input(); } }",
                 "body data controls whether waiting occurs");
}

void exterior_writes_qualify() {
    expect_valid("int i; while (i < 8) { i += 1; }",
                 "write to a preexisting loop counter qualifies without a later consumer");
    expect_valid("int i; int copy; while (i < 8) { i += 1; } copy = i;",
                 "a later dead copy does not change body admission");
    expect_valid("output int y; for (int i; i < 3; i += 1) { y = i; } "
                 "y = 0; present();",
                 "later overwrite does not retroactively invalidate an exterior write");
    expect_valid("output int y; for (int i; i < 3; i += 1) { y = y; } present();",
                 "exterior self-assignment remains a source write");
    expect_valid("input int a; output int y; y = a; "
                 "for (int i; i < 3; i += 1) { y += a; y -= a; } present();",
                 "algebraic cancellation is left to optimization");
    expect_valid("output int total; for (int i; i < 3; i += 1) { i -= 1; "
                 "total += 1; break; }",
                 "body write to its for header is exterior to the body scope");
}

void safe_private_work_is_empty() {
    expect_error("input int x; for (int i; i < 4; i += 1) { int t = x; }",
                 CompileError::empty_loop_body,
                 "a safe read into an unobserved body local is empty");
    expect_error("input int x; for (int i; i < 4; i += 1) { int t = x; t += i; }",
                 CompileError::empty_loop_body,
                 "safe private calculation leaves no body effect");
    expect_error("input bool hold; while (hold) { int t; t = 1; }",
                 CompileError::empty_loop_body,
                 "possible whole-loop divergence does not rescue one empty body entry");
    expect_error("procedure bump(int n) { n += 1; } "
                 "for (int i; i < 4; i += 1) { bump(i); }",
                 CompileError::empty_loop_body,
                 "mutation of a by-value callee formal does not escape");
    expect_error("procedure set(int value, into int dst) { dst = value; } "
                 "for (int i; i < 3; i += 1) { int temporary; set(i, temporary); }",
                 CompileError::empty_loop_body,
                 "into write to a body-private actual does not escape");
    constexpr std::string_view nested =
        "for (int i; i < 3; i += 1) { int sum; "
        "for (int j; j < 4; j += 1) { sum += j; } }";
    const auto result = facio::compiler::compile(nested);
    tt::expect(!result && result.error().code == CompileError::empty_loop_body &&
               result.error().origin.begin == nested.find('{'),
               "finite inner loop writing only an outer-body local rejects the outer body");
}

void transfers_and_faults_are_retained() {
    expect_valid("input int active; while (active) { break; }",
                 "reachable break is a control effect");
    expect_valid("int n; while (true) { continue; n += 1; }",
                 "reachable continue qualifies even though the following write is dead");
    expect_valid("procedure p(int value) { while (value) { return; } } p(1);",
                 "reachable source return qualifies its loop");
    expect_valid("while (true) { halt(); }", "HALT qualifies without a data write");
    expect_valid("while (true) { trap(); }", "TRAP qualifies without a data write");
    expect_valid("input int index; while (true) { int values[1]; "
                 "values[index] = 0; break; }",
                 "dynamic local bounds fault is retained");
    expect_valid("input int divisor; for (int i; i < 3; i += 1) { "
                 "int t = 1 / divisor; }",
                 "possible division fault prevents private-work rejection");
    expect_valid("input int divisor; if (divisor != 0) { "
                 "for (int i; i < 3; i += 1) { int t = 1 / divisor; } }",
                 "current analysis does not infer nonzero from a prior branch");
    expect_valid("input int index; for (int i; i < 1; i += 1) { "
                 "int values[2]; (values[0], values[index]) = (1, 2); }",
                 "dynamic target overlap remains a possible body fault");
    expect_error("int n; while (true) { if (false) { n += 1; } yield(); }",
                 CompileError::host_only_loop_body,
                 "a literal-dead write does not mask host-only behavior");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"loop source bans"> :
    jh::test::tiny_test::test_definition<"loop source bans",
        &tests::source_bans_and_host_only> {};
template<> struct jh::test::tiny_test::test<"loop exterior writes"> :
    jh::test::tiny_test::test_definition<"loop exterior writes",
        &tests::exterior_writes_qualify> {};
template<> struct jh::test::tiny_test::test<"loop private work"> :
    jh::test::tiny_test::test_definition<"loop private work",
        &tests::safe_private_work_is_empty> {};
template<> struct jh::test::tiny_test::test<"loop transfers and faults"> :
    jh::test::tiny_test::test_definition<"loop transfers and faults",
        &tests::transfers_and_faults_are_retained> {};
template<> struct jh::test::tiny_test::session<"loop body composed"> :
    jh::test::tiny_test::session_definition<"loop body composed",
        jh::test::tiny_test::test<"loop source bans">,
        jh::test::tiny_test::test<"loop exterior writes">,
        jh::test::tiny_test::test<"loop private work">,
        jh::test::tiny_test::test<"loop transfers and faults"> > {};
namespace tests { [[maybe_unused]] const tt::session<"loop body composed"> registered{}; }
