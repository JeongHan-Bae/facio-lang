#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include "implementations/ir_generation/sanitizer.hpp"

#include <string>
#include <variant>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace h = facio::compiler::domain::typed_ir;
using facio::compiler::CompileError;
using facio::compiler::CompileFailure;
using facio::compiler::implementations::HighIrSanitizer;

void independent_type_cycle() {
    h::Program program;
    program.types.push_back({h::TypeKind::record, "A", 0, 0,
                             {{"child", 1, {1, 2}}}, {0, 5}});
    program.types.push_back({h::TypeKind::array, {}, 2, 2, {}, {6, 9}});
    program.types.push_back({h::TypeKind::record, "B", 0, 0,
                             {{"child", 0, {10, 11}}}, {6, 13}});
    const auto result = HighIrSanitizer::validate_types(program);
    const auto* error = std::get_if<CompileFailure>(&result);
    tt::expect(error && error->code == CompileError::recursive_type &&
               error->cycles.size() == 1 && error->cycles[0].steps.size() == 2 &&
               error->origin.begin == error->cycles[0].steps.back().source.begin,
               "independent High IR array/record type cycle is rejected");
}

void independent_call_cycle() {
    h::Program program;
    for (std::uint32_t id = 0; id < 4; ++id) {
        program.blocks.push_back({{}, {id}, {id * 10, id * 10 + 9}});
        program.procedures.push_back({std::string(1, static_cast<char>('A' + id)),
                                      {}, id, {id * 10, id * 10 + 9}});
        program.statements.push_back({h::Call{(id + 1) % 4, {}},
            h::CommitPolicy::none, {}, false, false, false,
            {id * 10 + 2, id * 10 + 6}});
    }
    const auto result = HighIrSanitizer::validate_calls(program);
    const auto* error = std::get_if<CompileFailure>(&result);
    tt::expect(error && error->code == CompileError::recursive_call &&
               error->cycles.size() == 1 && error->cycles[0].steps.size() == 4,
               "independent High IR four-call graph has one real witness");
    if (!error || error->cycles.empty() || error->cycles[0].steps.size() != 4) return;
    tt::expect(error->cycles[0].steps[0].from == "A" &&
               error->cycles[0].steps[3].to == "A" &&
               error->origin.begin == error->cycles[0].steps[3].source.begin,
               "High IR witness closes at the primary source edge");
}

void constant_false_branch() {
    h::Program program;
    program.values.push_back({h::Boolean{false}, 1, h::ConstState::known,
                              0, {}, true, false, {5, 10}});
    program.blocks.push_back({{}, {0}, {0, 30}});
    program.blocks.push_back({{}, {1}, {11, 25}});
    program.procedures.push_back({"A", {}, 0, {0, 30}});
    program.statements.push_back({h::If{0, 1, std::nullopt},
        h::CommitPolicy::none, {}, false, false, false, {4, 26}});
    program.statements.push_back({h::Call{0, {}},
        h::CommitPolicy::none, {}, false, false, false, {16, 20}});
    const auto result = HighIrSanitizer::validate_calls(program);
    const auto* error = std::get_if<CompileFailure>(&result);
    tt::expect(error && error->code == CompileError::recursive_call &&
               error->cycles.size() == 1 && error->cycles[0].steps.size() == 1 &&
               error->origin.begin == 16,
               "constant-false branch still contains a source-level self-call");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"High type cycle"> :
    jh::test::tiny_test::test_definition<"High type cycle", &tests::independent_type_cycle> {};
template<> struct jh::test::tiny_test::test<"High call cycle"> :
    jh::test::tiny_test::test_definition<"High call cycle", &tests::independent_call_cycle> {};
template<> struct jh::test::tiny_test::test<"High false branch call"> :
    jh::test::tiny_test::test_definition<"High false branch call", &tests::constant_false_branch> {};
template<> struct jh::test::tiny_test::session<"high sanitizing"> :
    jh::test::tiny_test::session_definition<"high sanitizing",
        jh::test::tiny_test::test<"High type cycle">,
        jh::test::tiny_test::test<"High call cycle">,
        jh::test::tiny_test::test<"High false branch call">> {};
namespace tests { [[maybe_unused]] const tt::session<"high sanitizing"> registered{}; }
