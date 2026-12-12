#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>
#include "application/language.hpp"

#include <string_view>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace app = facio::compiler::application;

void language_stops_at_mid_ir() {
    auto result = app::compile_language("output int answer; answer = 42; present();", {});
    tt::expect(result.has_value(), "valid FacIO reaches language Mid IR");
    if (result) {
        tt::expect(!result->code.empty() && !result->typed.values.empty(),
                   "language result retains executable Mid IR and typed values");
    }
    auto invalid = app::compile_language("int x = ;", {});
    tt::expect(!invalid && invalid.error().code == facio::compiler::CompileError::syntax,
               "language diagnostics do not require a target backend");
}

void output_procedure_reaches_language_core() {
    constexpr std::string_view source =
        "output int result; procedure copy(int value, into int destination) { "
        "destination = value; } copy(7, result);";
    auto result = app::compile_language(source, {});
    tt::expect(bool(result), "a valid output procedure reaches normalized Mid IR");
}

void template_instance_reaches_language_core() {
    constexpr std::string_view source =
        "template<int N> struct Fixed { int raw; }; Fixed<256> value;";
    const auto result = app::compile_language(source, {});
    tt::expect(bool(result), "a concrete template instance reaches normalized Mid IR");
}

void output_expansion_limit_is_source_located() {
    constexpr std::string_view source =
        "output int result; procedure put(into int dst) { dst = 1; } "
        "put(result); put(result);";
    auto options = facio::compiler::CompileOptions{};
    options.max_into_expansions = 1;
    const auto limited = app::compile_language(source, options);
    tt::expect(!limited && limited.error().code == facio::compiler::CompileError::program_too_large &&
               limited.error().origin.begin == source.rfind("put(result)"),
               "the configured expansion limit reports the call that exceeds it");
    options.max_into_expansions = 2;
    const auto accepted = app::compile_language(source, options);
    tt::expect(bool(accepted), "the same program compiles when its expansion budget is sufficient");
}

void canonical_template_instance_limit_counts_distinct_values() {
    constexpr std::string_view distinct =
        "template<int N> struct Fixed { int raw; }; "
        "Fixed<2> first; Fixed<3> second;";
    auto options = facio::compiler::CompileOptions{};
    options.max_template_instances = 1;
    const auto limited = app::compile_language(distinct, options);
    tt::expect(!limited && limited.error().code == facio::compiler::CompileError::program_too_large &&
               limited.error().origin.begin == distinct.find("Fixed<3>"),
               "a second distinct canonical template instance exceeds the configured limit at its use");
    options.max_template_instances = 2;
    tt::expect(bool(app::compile_language(distinct, options)),
               "two distinct instances fit a two-instance limit");

    constexpr std::string_view identical =
        "template<int N> struct Fixed { int raw; }; "
        "Fixed<2> first; Fixed<1 + 1> second;";
    options.max_template_instances = 1;
    tt::expect(bool(app::compile_language(identical, options)),
               "equal typed values reuse one instance and consume one limit unit");
}

void compile_time_fuel_limit_reports_evaluation_site() {
    constexpr std::string_view source =
        "consteval function int count() { int n = 0; while (n < 10) { n += 1; } return n; } "
        "const int VALUE = count(); output int result; result = VALUE;";
    auto options = facio::compiler::CompileOptions{};
    options.max_consteval_steps = 1;
    const auto limited = app::compile_language(source, options);
    tt::expect(!limited &&
               limited.error().code == facio::compiler::CompileError::consteval_fuel_exhausted &&
               limited.error().origin.end > limited.error().origin.begin,
               "a small compile-time fuel budget fails at a real source operation");
    options.max_consteval_steps = 1'000;
    tt::expect(bool(app::compile_language(source, options)),
               "the same compile-time function completes with sufficient fuel");
}

void invalid_returns_name_their_source() {
    constexpr std::string_view value_return =
        "procedure bad() { return 1; } bad();";
    const auto invalid_value = app::compile_language(value_return, {});
    tt::expect(!invalid_value &&
               invalid_value.error().code == facio::compiler::CompileError::type_mismatch &&
               invalid_value.error().origin.begin == value_return.find("return 1;"),
               "a value-bearing runtime return points to the return statement");

    constexpr std::string_view entry_return = "return;";
    const auto invalid_entry = app::compile_language(entry_return, {});
    tt::expect(!invalid_entry &&
               invalid_entry.error().code == facio::compiler::CompileError::invalid_control &&
               invalid_entry.error().origin.begin == 0 &&
               invalid_entry.error().origin.end == entry_return.size(),
               "a bare return in the entry points to its source statement");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"language core result"> :
    jh::test::tiny_test::test_definition<"language core result", &tests::language_stops_at_mid_ir> {};
template<> struct jh::test::tiny_test::test<"output procedure normalization"> :
    jh::test::tiny_test::test_definition<"output procedure normalization",
        &tests::output_procedure_reaches_language_core> {};
template<> struct jh::test::tiny_test::test<"template instance normalization"> :
    jh::test::tiny_test::test_definition<"template instance normalization",
        &tests::template_instance_reaches_language_core> {};
template<> struct jh::test::tiny_test::test<"output expansion limit"> :
    jh::test::tiny_test::test_definition<"output expansion limit",
        &tests::output_expansion_limit_is_source_located> {};
template<> struct jh::test::tiny_test::test<"canonical template instance limit"> :
    jh::test::tiny_test::test_definition<"canonical template instance limit",
        &tests::canonical_template_instance_limit_counts_distinct_values> {};
template<> struct jh::test::tiny_test::test<"compile-time fuel limit"> :
    jh::test::tiny_test::test_definition<"compile-time fuel limit",
        &tests::compile_time_fuel_limit_reports_evaluation_site> {};
template<> struct jh::test::tiny_test::test<"invalid return source"> :
    jh::test::tiny_test::test_definition<"invalid return source",
        &tests::invalid_returns_name_their_source> {};
template<> struct jh::test::tiny_test::session<"language core unit"> :
    jh::test::tiny_test::session_definition<"language core unit",
        jh::test::tiny_test::test<"language core result">,
        jh::test::tiny_test::test<"output procedure normalization">,
        jh::test::tiny_test::test<"template instance normalization">,
        jh::test::tiny_test::test<"output expansion limit">,
        jh::test::tiny_test::test<"canonical template instance limit">,
        jh::test::tiny_test::test<"compile-time fuel limit">,
        jh::test::tiny_test::test<"invalid return source">> {};
namespace tests { [[maybe_unused]] const tt::session<"language core unit"> registered{}; }
