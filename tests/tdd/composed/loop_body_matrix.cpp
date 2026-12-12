#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>
#include <facio/compiler/compiler.hpp>

#include <string_view>

namespace tests {
namespace tt = jh::test::tiny_test;
enum class Expected { accept, empty, host, literal_false, syntax };
struct Case { std::string_view name; Expected expected; std::string_view source; };
constexpr Case cases[] = {
    {"empty-forever", Expected::empty, "while (true) {}"},
    {"empty-variable", Expected::empty, "input bool active; while (active) {}"},
    {"nested-braces", Expected::empty, "while (true) { { {} } }"},
    {"empty-for", Expected::empty, "for (int i = 1; i < 10; i += 1) {}"},
    {"empty-for-default", Expected::empty, "for (int i; i < 10; i += 1) { { } }"},
    {"just-events", Expected::host, "while (true) { yield(); present(); wait_input(); }"},
    {"for-events", Expected::host, "for (int i; i < 10; i += 1) { present(); }"},
    {"call-events", Expected::host, "procedure poll() { yield(); } procedure next() { poll(); } while (true) { next(); }"},
    {"read-blocked-by-halt", Expected::accept, "int n; while (true) { halt(); n += 1; }"},
    {"write-after-continue", Expected::accept, "int n; while (true) { continue; n += 1; }"},
    {"literal-dead-arm", Expected::host, "int n; while (true) { if (false) { n += 1; } yield(); }"},
    {"just-break", Expected::accept, "input int active; while (active) { break; }"},
    {"just-declare", Expected::empty, "while (true) { int t; int s = 1; }"},
    {"literal-false", Expected::literal_false, "int n; while (false) { n += 1; }"},
    {"group-false", Expected::literal_false, "int n; while (((false))) { n += 1; }"},
    {"int-zero", Expected::literal_false, "int n; while (0) { n += 1; }"},
    {"both-errors", Expected::literal_false, "while (false) {}"},
    {"false-from-name-empty", Expected::empty, "const bool OFF = false; while (OFF) {}"},
    {"no-do", Expected::syntax, "int n; do { n += 1; } while (n < 3);"},
    {"for-needs-declaration", Expected::syntax, "int i; int n; for (i = 1; i < 10; i += 1) { n += i; }"},
    {"for-no-semicolon-body", Expected::syntax, "for (int i; i < 10; i += 1);"},
    {"while-no-semicolon-body", Expected::syntax, "while (true);"},
    {"while-expression", Expected::accept, "output int n; while (1 == 2) { n += 1; } present();"},
    {"while-unary", Expected::accept, "output int n; while (!true) { n += 1; } present();"},
    {"while-const", Expected::accept, "const bool OFF = false; output int n; while (OFF) { n += 1; } present();"},
    {"while-default", Expected::accept, "output int n; while (n) { n -= 1; } present();"},
    {"write-only", Expected::accept, "output int result; while (true) { result = 5; present(); }"},
    {"branch-read-only", Expected::accept, "input bool done; while (true) { if (done) { break; } wait_input(); }"},
    {"real-call", Expected::accept, "output int score; procedure tick() { score += 1; } while (true) { tick(); present(); }"},
    {"into-call", Expected::accept, "output int score; procedure set(int x, into int dst) { dst = x; } while (true) { set(1, score); present(); }"},
    {"for-default", Expected::accept, "output int total; for (int i; i < 10; i += 1) { total += i; } present();"},
    {"for-zero-trip", Expected::accept, "output int total; for (int i; i < 0; i += 1) { total += i; } present();"},
    {"skip-one-path", Expected::accept, "output int total; for (int i; i < 10; i += 1) { if (i == 2) { continue; } total += i; } present();"},
    {"nested-for", Expected::accept, "output int total; for (int i; i < 2; i += 1) { for (int j; j < 3; j += 1) { total += j; } } present();"},
    {"nested-invalid-loop", Expected::host, "output int n; while (true) { n += 1; present(); while (n) { yield(); } }"},
    {"empty-standalone", Expected::accept, "{} { {} }"},
    {"if-event", Expected::accept, "input bool flag; if (flag) { yield(); }"},
    {"consteval-zero-trip", Expected::accept, "consteval function int f(int n) { int s; while (n > 0) { s += n; n -= 1; } return s; } const int Z = f(0);"},
    {"consteval-bad", Expected::empty, "consteval function int f(int n) { while (n) {} return 0; } const int Z = f(0);"},
    {"consteval-literal", Expected::literal_false, "consteval function int f() { int x; while (false) { x = 1; } return x; } const int Z = f();"},
    {"host-yield", Expected::host, "while (true) { yield(); }"},
    {"host-present", Expected::host, "while (true) { present(); }"},
    {"host-wait_input", Expected::host, "while (true) { wait_input(); }"},
    {"host-trap", Expected::accept, "while (true) { trap(); }"},
    {"host-halt", Expected::accept, "while (true) { halt(); }"},
    {"discarded-read", Expected::empty, "input int x; for (int i; i < 4; i += 1) { int discarded = x; }"},
    {"closed-local", Expected::empty, "input int x; for (int i; i < 4; i += 1) { int t = x; t += i; }"},
    {"counter-only", Expected::accept, "int i; while (i < 8) { i += 1; }"},
    {"counter-used", Expected::accept, "int i; output int result; while (i < 8) { i += 1; } result = i; present();"},
    {"counter-used-then-dead", Expected::accept, "int i; int copy; while (i < 8) { i += 1; } copy = i;"},
    {"counter-overwritten", Expected::accept, "output int y; for (int i; i < 3; i += 1) { y = i; } y = 0; present();"},
    {"unpublished", Expected::accept, "output int y; while (true) { y += 1; }"},
    {"counted-yield", Expected::accept, "int i; while (i < 4) { i += 1; yield(); }"},
    {"wait-head-only", Expected::host, "input bool ready; while (!ready) { wait_input(); }"},
    {"wait-backedge", Expected::accept, "input bool stop; bool running = true; while (running) { wait_input(); running = !stop; }"},
    {"explicit-check", Expected::accept, "input int a[2]; for (int i; i < 2; i += 1) { if (a[i] == 0) { trap(); } } halt();"},
    {"implicit-only", Expected::accept, "input int a[2]; for (int i; i < 2; i += 1) { int t = 1 / a[i]; } halt();"},
    {"just-break-on-data", Expected::accept, "input int a[2]; for (int i; i < 2; i += 1) { if (a[i] == 0) { break; } } halt();"},
    {"into-discarded", Expected::empty, "procedure assign_value(int v, into int dst) { dst = v; } for (int i; i < 3; i += 1) { int tmp; assign_value(i, tmp); }"},
    {"into-published", Expected::accept, "output int result; procedure assign_value(int v, into int dst) { dst = v; } for (int i; i < 3; i += 1) { assign_value(i, result); } present();"},
    {"value-param-only", Expected::empty, "procedure bump(int n) { n += 1; } for (int i; i < 4; i += 1) { bump(i); }"},
    {"nested-unused", Expected::empty, "for (int i; i < 4; i += 1) { int sum; for (int j; j < 3; j += 1) { sum += j; } }"},
    {"nested-used", Expected::accept, "output int result; for (int i; i < 4; i += 1) { int sum; for (int j; j < 3; j += 1) { sum += j; } result += sum; } present();"},
    {"consteval-search", Expected::accept, "consteval function int find(int data[3], int key) { for (int i; i < 3; i += 1) { if (data[i] == key) { return i; } } return -1; } const int sample[3] = [2,5,6]; const int found = find(sample,5); output int result; result = found; present();"},
    {"void-controls-publication", Expected::accept, "input int a[2]; procedure check_all() { for (int i; i < 2; i += 1) { if (a[i] < 0) { return; } } present(); } check_all();"},
    {"identity-scalar", Expected::accept, "output int y; for (int i; i < 3; i += 1) { y = y; } present();"},
    {"cancellation", Expected::accept, "input int a; output int y; y = a; for (int i; i < 3; i += 1) { y += a; y -= a; } present();"},
    {"in-between-publication", Expected::accept, "output int y; for (int i; i < 3; i += 1) { y += 2; present(); y -= 2; } present();"},
    {"rhs-is-target", Expected::accept, "output int y = 1; for (int i; i < 3; i += 1) { y += y; y -= y; } present();"},
    {"private-divergence", Expected::empty, "input bool hold; while (hold) { int t; t = 1; } present();"},
    {"private-bounds", Expected::accept, "input int v; while (true) { int t[1]; t[v] = 0; break; } halt();"},
    {"ready-wait", Expected::accept, "input int req; output int out; yield(); for (int i; i < 1; i += 1) { int t = req; if (t < 0) { wait_input(); } } out = req; present();"},
    {"zero-step-unknown", Expected::accept, "input int stride; int i; while (i < 10) { i += stride; } halt();"},
    {"read-ignored-but-published", Expected::accept, "input int sample; output int value; for (int i; i < 3; i += 1) { int copy = sample; value = copy; present(); }"},
    {"dynamic-overlap", Expected::accept, "input int idx; for (int i; i < 1; i += 1) { int tmp[2]; (tmp[0], tmp[idx]) = (1, 2); } halt();"},
    {"unknown-prior-condition", Expected::accept, "input int d; if (d != 0) { for (int i; i < 3; i += 1) { int t = 1 / d; } } halt();"},
    {"void-return-only", Expected::accept, "procedure p(int value) { while (value) { return; } } p(1);"},
    {"continue-step", Expected::accept, "output int result; for (int i; i < 3; i += 1) { if (i == 1) { continue; } result += i; } present();"},
    {"break-inner-only", Expected::accept, "output int result; for (int i; i < 2; i += 1) { for (int j; j < 2; j += 1) { result += 1; break; } result += 2; } present();"},
    {"private-may-trap", Expected::accept, "input int idx; for (int i; i < 3; i += 1) { int t[1]; t[idx] = i; }"},
    {"private-no-transfer", Expected::empty, "input int value; for (int i; i < 3; i += 1) { int t = value; t += i; }"},
    {"procedure-halt", Expected::accept, "output int x; procedure stop() { x = 8; halt(); } x = 7; present(); stop(); x = 9; present();"},
    {"procedure-trap", Expected::accept, "output int x; procedure fail() { x = 8; trap(); } x = 7; present(); fail(); x = 9; present();"},
    {"halt-no-publish", Expected::accept, "output int x; x = 3; halt();"},
    {"yield-then-halt", Expected::accept, "while (true) { yield(); halt(); }"},
    {"wait-then-break", Expected::accept, "while (true) { wait_input(); break; }"},
    {"present-then-call-halt", Expected::accept, "procedure stop() { halt(); } while (true) { present(); stop(); }"},
    {"yield-then-exterior-write", Expected::accept, "int x; while (true) { yield(); x += 1; }"},
    {"fault-then-yield", Expected::accept, "input int d; while (true) { int t = 1 / d; yield(); }"},
    {"dead-halt-host", Expected::host, "while (true) { yield(); if (false) { halt(); } }"},
    {"host-combination", Expected::host, "while (true) { yield(); wait_input(); present(); }"},
    {"read-then-host", Expected::host, "input int x; while (true) { int t = x; wait_input(); }"},
    {"data-controls-wait", Expected::accept, "input bool ready; while (true) { bool t = ready; if (t) { wait_input(); } }"},
    {"private-increment", Expected::empty, "input int x; for (int i; i < 2; i += 1) { int t = x; t += 1; }"},
    {"fault-in-step-only", Expected::empty, "input int d; for (int i; i < 3; i += 1 / d) { int t = i; }"},
    {"fault-in-body", Expected::accept, "input int d; for (int i; i < 3; i += 1) { int t = i / d; }"},
    {"for-header-body-write", Expected::accept, "for (int i; i < 3; i += 1) { i -= 1; }"},
    {"conditional-exterior-write", Expected::accept, "input bool enabled; int total; while (true) { if (enabled) { total += 1; } }"},
    {"private-array-safe", Expected::empty, "for (int i; i < 2; i += 1) { int a[1]; a[0] = 0; }"},
    {"private-array-unknown", Expected::accept, "input int index; for (int i; i < 2; i += 1) { int a[1]; a[index] = 0; }"},
    {"exterior-cancel-pair", Expected::accept, "input int a; int y; for (int i; i < 3; i += 1) { y += a; y -= a; }"},
    {"exterior-self-copy", Expected::accept, "int y; for (int i; i < 3; i += 1) { y = y; }"},
    {"nested-private-outer", Expected::empty, "for (int i; i < 3; i += 1) { int sum; for (int j; j < 4; j += 1) { sum += j; } }"},
    {"nested-output-outer", Expected::accept, "output int result; for (int i; i < 3; i += 1) { int sum; for (int j; j < 4; j += 1) { sum += j; } result += sum; } present();"},
    {"nested-unknown-step", Expected::accept, "input int step; for (int i; i < 3; i += 1) { int j; while (j < 3) { j += step; } }"},
    {"call-terminal-halt", Expected::accept, "procedure stop() { halt(); } while (true) { stop(); }"},
    {"call-terminal-trap", Expected::accept, "procedure fail() { trap(); } while (true) { fail(); }"},
    {"conditional-present", Expected::accept, "input bool ready; while (true) { if (ready) { present(); } }"},
    {"call-only-host", Expected::host, "procedure pause() { yield(); } while (true) { pause(); }"},
    {"dead-write-host", Expected::host, "int x; while (true) { if (false) { x = 1; } present(); }"},
    {"return-from-body", Expected::accept, "procedure p(int x) { while (x) { return; } } p(1);"},
    {"continue-from-body", Expected::accept, "while (true) { continue; }"},
    {"safe-private-read", Expected::empty, "input int x; while (true) { int t = x; }"},
    {"outer-condition-independent", Expected::accept, "input bool active; int x; while (active) { x = 1; }"},
};

void compile_loop_body_matrix() {
    for (const auto& item : cases) {
        const auto result = facio::compiler::compile(item.source);
        bool correct = false;
        switch (item.expected) {
        case Expected::accept: correct = bool(result); break;
        case Expected::empty:
            correct = !result && result.error().code == facio::compiler::CompileError::empty_loop_body;
            break;
        case Expected::host:
            correct = !result && result.error().code == facio::compiler::CompileError::host_only_loop_body;
            break;
        case Expected::literal_false:
            correct = !result && result.error().code == facio::compiler::CompileError::literal_false_while;
            break;
        case Expected::syntax:
            correct = !result && result.error().code == facio::compiler::CompileError::syntax;
            break;
        }
        tt::expect(correct, item.name);
    }
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"loop body matrix"> :
    jh::test::tiny_test::test_definition<"loop body matrix",
        &tests::compile_loop_body_matrix> {};
template<> struct jh::test::tiny_test::session<"loop body acceptance"> :
    jh::test::tiny_test::session_definition<"loop body acceptance",
        jh::test::tiny_test::test<"loop body matrix"> > {};
namespace tests {
[[maybe_unused]] const tt::session<"loop body acceptance"> registered{};
}
