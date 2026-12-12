#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>
#include "adapters/flex_bison/flex_scanner.hpp"
#include "adapters/flex_bison/bison_parser.hpp"
#include "implementations/semantic_ast/builder.hpp"
#include "implementations/ir_generation/generator.hpp"
#include "implementations/lowering/mid_lowering.hpp"

#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <variant>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace h = facio::compiler::domain::typed_ir;
std::optional<h::Program> from_source(const std::string& source) {
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    tt::expect(bool(tokens), "Scanner accepts source");
    if (!tokens) return std::nullopt;
    auto parsed = facio::compiler::adapters::BisonParser{}.parse(*tokens);
    tt::expect(bool(parsed), "Parser accepts source");
    if (!parsed) return std::nullopt;
    const auto expression_count = parsed->expressions.size();
    const auto statement_count = parsed->statements.size();
    const auto block_count = parsed->blocks.size();
    auto typed = facio::compiler::implementations::SemanticAstBuilder{}.build(std::move(*parsed));
    tt::expect(bool(typed), "semantic AST accepts source");
    if (!typed) return std::nullopt;
    auto ir = facio::compiler::implementations::HighIrGenerator{}.generate(*typed);
    tt::expect(bool(ir), "IRGen accepts semantic AST");
    if (!ir) return std::nullopt;
    tt::expect(ir->values.size() == expression_count && ir->statements.size() == statement_count &&
               ir->blocks.size() == block_count, "every source arena node maps one-to-one");
    return std::move(*ir);
}

std::optional<h::Program> from_file(const char* path) {
    std::ifstream input(path);
    tt::expect(input.good(), "fixture opens");
    if (!input) return std::nullopt;
    return from_source(std::string(std::istreambuf_iterator<char>{input}, {}));
}

void aggregate_motion_mapping() {
    const auto ir = from_file(FACIO_AGGREGATE_MOTION_FIXTURE);
    tt::expect(ir && ir->procedures.size() == 1 && ir->entry.size() == 1,
               "aggregate motion example reaches high IR");
    if (!ir) return;
    bool saw_unpack = false;
    bool saw_parallel = false;
    bool saw_record = false;
    for (const auto& stmt : ir->statements) {
        saw_unpack |= std::holds_alternative<h::Unpack>(stmt.node);
        saw_parallel |= std::holds_alternative<h::ParallelAssign>(stmt.node);
        if (std::holds_alternative<h::Unpack>(stmt.node) ||
            std::holds_alternative<h::ParallelAssign>(stmt.node))
            tt::expect(stmt.commit == h::CommitPolicy::validate_then_commit,
                       "aggregate assignments retain atomic commit policy");
    }
    for (const auto& value : ir->values) saw_record |= std::holds_alternative<h::ConstructRecord>(value.node);
    tt::expect(saw_unpack && saw_parallel && saw_record, "aggregate motion operations stay high-level");
}

void breakout_mapping() {
    const auto ir = from_file(SUBLEQ_BREAKOUT_FIXTURE);
    tt::expect(ir && !ir->entry.empty() && ir->procedures.size() == 1,
               "Breakout state sketch reaches high IR");
    if (!ir) return;
    bool saw_while = false;
    bool saw_present = false;
    bool saw_wait = false;
    for (const auto& stmt : ir->statements) {
        saw_while |= std::holds_alternative<h::While>(stmt.node);
        if (const auto* intrinsic = std::get_if<h::Intrinsic>(&stmt.node)) {
            saw_present |= intrinsic->kind == h::IntrinsicKind::present;
            saw_wait |= intrinsic->kind == h::IntrinsicKind::wait_input;
        }
    }
    tt::expect(saw_while && saw_present && saw_wait, "control and host events remain distinct");
}

void array_and_empty_mapping() {
    const auto arrays = from_source(
        "struct Board { int bricks[3]; }; "
        "Board board = Board { bricks: [1; 3] }; "
        "int values[3] = [1, 2, 3]; values = board.bricks;");
    tt::expect(bool(arrays), "array value program reaches high IR");
    if (arrays) {
        bool repeat = false;
        bool list = false;
        for (const auto& value : arrays->values) {
            if (const auto* node = std::get_if<h::ConstructArrayRepeat>(&value.node))
                repeat |= node->evaluate_value_once;
            list |= std::holds_alternative<h::ConstructArrayList>(value.node);
        }
        tt::expect(repeat && list, "list and once-evaluated repeat survive IRGen");
    }
    const auto empty = from_source(" // comment only\n ");
    tt::expect(empty && empty->entry.empty() && empty->entry_exit == h::ExitKind::halt,
               "empty program has implicit normal exit without fabricated source statement");
}

void complete_construct_mapping() {
    const auto ir = from_source(
        "const int LIMIT = 2; "
        "struct Vec { int x; bool ok; }; "
        "int data[2]; bool flag; "
        "procedure tick(int n, Vec v) { "
        "  int i = 0; "
        "  while (i < n) { "
        "    if (i == 0) { i += 1; continue; } "
        "    else if (i > 1) { break; } "
        "    else { data[i] = v.x; } "
        "    { i = data[0]; } "
        "  } "
        "  return; "
        "} "
        "tick(LIMIT, Vec { x: 1, ok: true }); "
        "flag = !false || (1 < 2 && 3 >= 2); "
        "data[0] -= 1; "
        "present(); yield(); wait_input(); trap(); halt();");
    tt::expect(bool(ir), "all first-version control forms reach high IR");
    if (!ir) return;
    bool call = false, branch = false, loop = false, ret = false, brk = false, cont = false;
    bool block = false, compound = false, index = false, grouped = false, field = false;
    bool present = false, yielded = false, waited = false, trapped = false, halted = false;
    for (const auto& statement : ir->statements) {
        call |= std::holds_alternative<h::Call>(statement.node);
        branch |= std::holds_alternative<h::If>(statement.node);
        loop |= std::holds_alternative<h::While>(statement.node);
        ret |= std::holds_alternative<h::Return>(statement.node);
        brk |= std::holds_alternative<h::Break>(statement.node);
        cont |= std::holds_alternative<h::Continue>(statement.node);
        block |= std::holds_alternative<h::BlockStatement>(statement.node);
        if (const auto* assign = std::get_if<h::Assign>(&statement.node))
            compound |= assign->op == h::AssignOp::subtract && statement.evaluation.read_old_target_once;
        if (const auto* intrinsic = std::get_if<h::Intrinsic>(&statement.node)) {
            present |= intrinsic->kind == h::IntrinsicKind::present;
            yielded |= intrinsic->kind == h::IntrinsicKind::yield;
            waited |= intrinsic->kind == h::IntrinsicKind::wait_input;
            trapped |= intrinsic->kind == h::IntrinsicKind::trap;
            halted |= intrinsic->kind == h::IntrinsicKind::halt;
        }
    }
    for (const auto& value : ir->values) {
        index |= std::holds_alternative<h::CheckedIndex>(value.node);
        grouped |= std::holds_alternative<h::Group>(value.node);
        field |= std::holds_alternative<h::ExtractField>(value.node);
    }
    tt::expect(call && branch && loop && ret && brk && cont && block && compound,
               "call, control, loop exits and compound assignment are distinct nodes");
    tt::expect(index && grouped && field, "checked index, grouping and field projection survive");
    tt::expect(present && yielded && waited && trapped && halted,
               "all five control intrinsics survive distinctly");
}


void consteval_shared_mid_path() {
    const std::string source =
        "consteval function int compute() { int x = 1; x += 2; return x; } halt();";
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    tt::expect(bool(tokens), "shared Mid IR fixture scans");
    if (!tokens) return;
    auto parsed = facio::compiler::adapters::BisonParser{}.parse(*tokens);
    tt::expect(bool(parsed), "shared Mid IR fixture parses");
    if (!parsed) return;
    auto semantic = facio::compiler::implementations::SemanticAstBuilder::build(std::move(*parsed));
    tt::expect(bool(semantic), "shared Mid IR fixture is typed");
    if (!semantic) return;
    auto high = facio::compiler::implementations::HighIrGenerator::generate(*semantic);
    tt::expect(high && high->consteval_functions.size() == 1,
               "High IR owns the compile-time function beside runtime entry");
    if (!high) return;
    auto middle = facio::compiler::implementations::MidLowering::lower(std::move(*high));
    tt::expect(middle && middle->consteval_entry.size() == 1,
               "common MidLowering emits a separate compile-time code region");
    if (!middle) return;
    namespace m = facio::compiler::domain::mid_ir;
    bool ce_assignment = false, ce_return = false, runtime_assignment = false;
    for (const auto& instruction : middle->consteval_code) {
        ce_assignment |= instruction.op == m::Op::execute_assignment;
        ce_return |= instruction.op == m::Op::return_value;
    }
    for (const auto& instruction : middle->code)
        runtime_assignment |= instruction.op == m::Op::execute_assignment;
    tt::expect(ce_assignment && ce_return && !runtime_assignment,
               "function assignment and value return are Mid IR only, absent from runtime code");
}
}

template<> struct jh::test::tiny_test::test<"aggregate motion AST IRGen"> :
    jh::test::tiny_test::test_definition<"aggregate motion AST IRGen", &tests::aggregate_motion_mapping> {};
template<> struct jh::test::tiny_test::test<"breakout AST IRGen"> :
    jh::test::tiny_test::test_definition<"breakout AST IRGen", &tests::breakout_mapping> {};
template<> struct jh::test::tiny_test::test<"array and empty AST IRGen"> :
    jh::test::tiny_test::test_definition<"array and empty AST IRGen", &tests::array_and_empty_mapping> {};
template<> struct jh::test::tiny_test::test<"complete construct AST IRGen"> :
    jh::test::tiny_test::test_definition<"complete construct AST IRGen", &tests::complete_construct_mapping> {};
template<> struct jh::test::tiny_test::test<"consteval shared Mid path"> :
    jh::test::tiny_test::test_definition<"consteval shared Mid path", &tests::consteval_shared_mid_path> {};
template<> struct jh::test::tiny_test::session<"AST IRGen composed"> :
    jh::test::tiny_test::session_definition<"AST IRGen composed",
        jh::test::tiny_test::test<"aggregate motion AST IRGen">,
        jh::test::tiny_test::test<"breakout AST IRGen">,
        jh::test::tiny_test::test<"array and empty AST IRGen">,
        jh::test::tiny_test::test<"complete construct AST IRGen">,
        jh::test::tiny_test::test<"consteval shared Mid path">> {};
namespace tests { [[maybe_unused]] const tt::session<"AST IRGen composed"> registered{}; }
