#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "implementations/lowering/mid_executor.hpp"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace h = facio::compiler::domain::typed_ir;
namespace imp = facio::compiler::implementations;

struct Case {
    std::string_view file;
    char submit_at;
    std::vector<std::int32_t> frames;
    int yields;
};

void replay(const Case& test_case) {
    std::ifstream input(std::string{FACIO_CONTRACT_FIXTURES_PATH} + "/" +
                        std::string{test_case.file} + ".facio");
    tt::expect(bool(input), "real-source Mid IR fixture opens");
    if (!input) return;
    const std::string source{std::istreambuf_iterator<char>{input}, {}};
    auto program = facio::compiler::compile(source);
    tt::expect(bool(program), "real-source Mid IR fixture compiles");
    if (!program) return;
    const auto input_symbol = std::ranges::find_if(program->typed.symbols,
        [](const h::Symbol& symbol) {
            return symbol.kind == h::SymbolKind::input;
        });
    tt::expect(input_symbol != program->typed.symbols.end(),
               "fixture declares one input root");
    if (input_symbol == program->typed.symbols.end()) return;
    const auto input_id = static_cast<h::SymbolId>(
        input_symbol - program->typed.symbols.begin());
    const auto input_type = input_symbol->type;
    for (const std::uint64_t budget : {1ULL, 7ULL, 1'000'000ULL}) {
        auto machine = imp::MidExecutor::load(
            facio::compiler::domain::mid_ir::Program{*program});
        tt::expect(bool(machine), "each budget starts from a new MidExecutor");
        if (!machine) continue;
        const auto submit = [&](std::int32_t scalar) {
            auto result = machine->submit_input(input_id,
                imp::MidValue{input_type, scalar});
            return result && *result;
        };
        tt::expect(submit(3), "initial complete input version is accepted");
        std::vector<std::int32_t> frames;
        bool submitted_second = false;
        bool halted = false;
        int yields = 0;
        int waits = 0;
        for (int turn = 0; turn < 10'000; ++turn) {
            auto zero = machine->run(0);
            if (!zero || *zero != imp::MidExecutionState::budget_exhausted)
                break;
            auto event = machine->run(budget);
            if (!event) break;
            if (*event == imp::MidExecutionState::budget_exhausted) continue;
            if (*event == imp::MidExecutionState::halted) {
                halted = true;
                break;
            }
            char kind = '?';
            if (*event == imp::MidExecutionState::presented) {
                const auto& outputs = machine->last_snapshot().outputs;
                if (outputs.size() != 1) break;
                frames.push_back(outputs.front().second.scalar);
                kind = 'P';
            } else if (*event == imp::MidExecutionState::yielded) {
                ++yields;
                kind = 'Y';
            } else if (*event == imp::MidExecutionState::waiting_input) {
                ++waits;
                kind = 'W';
            }
            if (!submitted_second && test_case.submit_at == kind) {
                if (!submit(9)) break;
                submitted_second = true;
            }
        }
        const auto label = std::string{test_case.file} +
            " budget=" + std::to_string(budget);
        tt::expect(halted && frames == test_case.frames &&
                   submitted_second == (test_case.submit_at != '-') &&
                   yields == test_case.yields &&
                   waits == int(test_case.submit_at == 'W'),
                   label);
    }
}

void relay() { replay({"relay", '-', {3, 9}, 0}); }
void twice() { replay({"twice", 'P', {3, 3, 9}, 0}); }
void resume() { replay({"resume", 'Y', {33, 39}, 1}); }
void wait_ready() { replay({"wait", 'Y', {39}, 1}); }
void wait_returned() { replay({"wait", 'W', {39}, 1}); }
void private_local() { replay({"private", 'P', {0, 39}, 0}); }
void pairs() { replay({"pairs", 'Y', {34, 56}, 2}); }
void inferred() { replay({"inferred", 'Y', {34, 56}, 2}); }
} // namespace tests

template<> struct jh::test::tiny_test::test<"contract relay"> :
    jh::test::tiny_test::test_definition<"contract relay", &tests::relay> {};
template<> struct jh::test::tiny_test::test<"contract twice"> :
    jh::test::tiny_test::test_definition<"contract twice", &tests::twice> {};
template<> struct jh::test::tiny_test::test<"contract resume"> :
    jh::test::tiny_test::test_definition<"contract resume", &tests::resume> {};
template<> struct jh::test::tiny_test::test<"contract immediate wait"> :
    jh::test::tiny_test::test_definition<"contract immediate wait", &tests::wait_ready> {};
template<> struct jh::test::tiny_test::test<"contract returned wait"> :
    jh::test::tiny_test::test_definition<"contract returned wait", &tests::wait_returned> {};
template<> struct jh::test::tiny_test::test<"contract private local"> :
    jh::test::tiny_test::test_definition<"contract private local", &tests::private_local> {};
template<> struct jh::test::tiny_test::test<"contract pairs"> :
    jh::test::tiny_test::test_definition<"contract pairs", &tests::pairs> {};
template<> struct jh::test::tiny_test::test<"contract inferred"> :
    jh::test::tiny_test::test_definition<"contract inferred", &tests::inferred> {};
template<> struct jh::test::tiny_test::session<"public Mid IR contract replay"> :
    jh::test::tiny_test::session_definition<"public Mid IR contract replay",
        jh::test::tiny_test::test<"contract relay">,
        jh::test::tiny_test::test<"contract twice">,
        jh::test::tiny_test::test<"contract resume">,
        jh::test::tiny_test::test<"contract immediate wait">,
        jh::test::tiny_test::test<"contract returned wait">,
        jh::test::tiny_test::test<"contract private local">,
        jh::test::tiny_test::test<"contract pairs">,
        jh::test::tiny_test::test<"contract inferred"> > {};
namespace tests { [[maybe_unused]] const tt::session<"public Mid IR contract replay"> registered{}; }
