#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "backends/gnu89/pipeline.hpp"

#include <sstream>
#include <string>
#include <string_view>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace backend = facio::compiler::backends::gnu89_target;

[[nodiscard]] std::string emit(std::string_view source) {
    auto middle = facio::compiler::compile(source);
    tt::expect(bool(middle), "arithmetic source compiles to public Mid IR");
    if (!middle) return {};
    auto artifact = backend::Pipeline{}.generate(*middle);
    tt::expect(bool(artifact), "GNU89 backend accepts verified Mid IR");
    if (!artifact) return {};
    std::ostringstream output;
    const auto written = backend::Writer::write(*artifact, output);
    tt::expect(bool(written), "GNU89 writer emits the artifact");
    return written ? output.str() : std::string{};
}

void known_nonzero_divisor_has_no_zero_guard() {
    const auto output = emit(
        "input int sample; output int result; "
        "result = sample / 4; present();");
    tt::expect(!output.empty() && output.find("goto L_div_ready_") ==
                   std::string::npos,
               "verified nonzero divisor requires no GNU89 zero check");
}

void materialized_consteval_divisor_has_no_zero_guard() {
    const auto output = emit(
        "consteval function int four() { return 4; } "
        "input int sample; output int result; "
        "result = sample % four(); present();");
    tt::expect(!output.empty() && output.find("goto L_div_ready_") ==
                   std::string::npos,
               "materialized Consteval divisor has the same guard proof");
}

void dynamic_divisor_keeps_zero_guard() {
    const auto output = emit(
        "input int sample; output int result; "
        "result = 4 / sample; present();");
    tt::expect(output.find("goto L_div_ready_") != std::string::npos,
               "runtime divisor keeps the GNU89 zero check");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"GNU89 nonzero divisor"> :
    jh::test::tiny_test::test_definition<"GNU89 nonzero divisor",
        &tests::known_nonzero_divisor_has_no_zero_guard> {};
template<> struct jh::test::tiny_test::test<"GNU89 Consteval divisor"> :
    jh::test::tiny_test::test_definition<"GNU89 Consteval divisor",
        &tests::materialized_consteval_divisor_has_no_zero_guard> {};
template<> struct jh::test::tiny_test::test<"GNU89 dynamic divisor"> :
    jh::test::tiny_test::test_definition<"GNU89 dynamic divisor",
        &tests::dynamic_divisor_keeps_zero_guard> {};
template<> struct jh::test::tiny_test::session<"GNU89 divisor guards"> :
    jh::test::tiny_test::session_definition<"GNU89 divisor guards",
        jh::test::tiny_test::test<"GNU89 nonzero divisor">,
        jh::test::tiny_test::test<"GNU89 Consteval divisor">,
        jh::test::tiny_test::test<"GNU89 dynamic divisor"> > {};
namespace tests {
[[maybe_unused]] const tt::session<"GNU89 divisor guards"> registered{};
}
