#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "backends/gnu89/pipeline.hpp"
#include "backends/subleq/lowering/op_lowering.hpp"
#include "backends/subleq/lowering/op_verifier.hpp"
#include "backends/subleq/codegen/op_machine_codegen.hpp"
#include "backends/subleq/pipeline.hpp"
#include "backends/subleq/symbolic/program.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <variant>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace subleq_target = facio::compiler::backends::subleq_target;
namespace gnu89_target = facio::compiler::backends::gnu89_target;

void source_case(std::string_view name) {
    const auto directory = name == "parenthesized-source"
        ? FACIO_CALL_BINDING_FIXTURES : FACIO_MID_CONSTANT_FIXTURES;
    const auto path = std::filesystem::path{directory} /
        (std::string{name} + ".facio");
    std::ifstream input(path, std::ios::binary);
    tt::expect(bool(input), std::string{name} + " fixture opens");
    if (!input) return;
    const std::string source{std::istreambuf_iterator<char>{input}, {}};
    const auto middle = facio::compiler::compile(source);
    tt::expect(bool(middle), std::string{name} + " compiles to Mid IR");
    if (!middle) return;
    tt::expect(bool(subleq_target::Pipeline{}.generate(*middle)),
               std::string{name} + " generates SUBLEQ");
    tt::expect(bool(gnu89_target::Pipeline{}.generate(*middle)),
               std::string{name} + " generates GNU89");
}

void anonymous_list() { source_case("repeat-literal-list"); }
void anonymous_record() { source_case("repeat-literal-record"); }
void parenthesized_source() { source_case("parenthesized-source"); }

} // namespace tests

#define FACIO_CASE(label, function) \
    template<> struct jh::test::tiny_test::test<label> : \
        jh::test::tiny_test::test_definition<label, &tests::function> {};
FACIO_CASE("anonymous list projects to both targets", anonymous_list)
FACIO_CASE("anonymous record projects to both targets", anonymous_record)
FACIO_CASE("parenthesized source reaches both targets", parenthesized_source)
#undef FACIO_CASE

template<> struct jh::test::tiny_test::session<"Target source acceptance"> :
    jh::test::tiny_test::session_definition<"Target source acceptance",
        jh::test::tiny_test::test<"anonymous list projects to both targets">,
        jh::test::tiny_test::test<"anonymous record projects to both targets">,
        jh::test::tiny_test::test<"parenthesized source reaches both targets"> > {};
namespace tests { [[maybe_unused]] const tt::session<"Target source acceptance"> registered{}; }
