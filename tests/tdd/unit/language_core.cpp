#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>
#include "application/language.hpp"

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
} // namespace tests

template<> struct jh::test::tiny_test::test<"language core result"> :
    jh::test::tiny_test::test_definition<"language core result", &tests::language_stops_at_mid_ir> {};
template<> struct jh::test::tiny_test::session<"language core unit"> :
    jh::test::tiny_test::session_definition<"language core unit",
        jh::test::tiny_test::test<"language core result">> {};
namespace tests { [[maybe_unused]] const tt::session<"language core unit"> registered{}; }
