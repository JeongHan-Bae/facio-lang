#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>
#include "adapters/flex_bison/flex_scanner.hpp"
#include "adapters/flex_bison/bison_parser.hpp"
#include "implementations/semantic_ast/builder.hpp"
#include "implementations/ir_generation/generator.hpp"

#include <string>
#include <string_view>
#include <limits>
#include <variant>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace s = facio::compiler::domain::semantic_ast;
namespace h = facio::compiler::domain::typed_ir;
using facio::compiler::CompileError;
using Typed = facio::compiler::implementations::SemanticAstBuilder::Result;
using High = facio::compiler::implementations::HighIrGenerator::Result;

Typed typed(std::string_view text) {
    const std::string source(text);
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    if (!tokens) return facio::compiler::CompileFailure{tokens.error(), {}, {}};
    auto parsed = facio::compiler::adapters::BisonParser{}.parse(*tokens);
    if (!parsed) return parsed.error();
    return facio::compiler::implementations::SemanticAstBuilder{}.build(std::move(*parsed));
}

High high(std::string_view text) {
    auto ast = typed(text);
    if (!ast) return jh::meta::unexpected{ast.error().code};
    return facio::compiler::implementations::HighIrGenerator{}.generate(*ast);
}

void array_list_typing() {
    auto good = high("int values[3] = [1,2,3]; values = [4,5,6];");
    tt::expect(bool(good), "list values match int[3]");
    if (good) {
        bool saw_list = false;
        for (const auto& value : good->values)
            if (const auto* list = std::get_if<h::ConstructArrayList>(&value.node))
                saw_list |= list->elements.size() == 3;
        tt::expect(saw_list, "list element order remains in IR");
    }
    auto mixed = typed("int values[2] = [1,true];");
    tt::expect(!mixed && mixed.error().code == CompileError::type_mismatch, "mixed element types rejected");
    auto mismatch = typed("int values[3] = [1,2];");
    tt::expect(!mismatch && mismatch.error().code == CompileError::type_mismatch, "array length mismatch rejected");
    auto empty = typed("int values[1] = [];");
    tt::expect(!empty && empty.error().code == CompileError::syntax, "empty array value rejected by grammar");
}

void array_repeat_length() {
    auto good = high("int values[3] = [1;3];");
    tt::expect(bool(good), "repeat value matches int[3]");
    if (good) {
        std::size_t repeat_count = 0;
        for (const auto& value : good->values)
            if (const auto* repeat = std::get_if<h::ConstructArrayRepeat>(&value.node)) {
                ++repeat_count;
                tt::expect(repeat->evaluate_value_once, "repeat operand has one evaluation slot");
            }
        tt::expect(repeat_count == 1, "one repeat construction node emitted");
    }
    auto zero = typed("int values[1] = [1;0];");
    tt::expect(!zero && zero.error().code == CompileError::invalid_array_length, "zero repeat rejected");
    auto runtime = typed("int n; int values[1] = [1;n];");
    tt::expect(!runtime && runtime.error().code == CompileError::invalid_array_length,
               "runtime repeat count rejected");
}

void record_array_construction() {
    auto good = high("struct Board { int bricks[3]; }; Board board = Board { bricks: [1;3] }; "
                     "Board previous; board.bricks = previous.bricks;");
    tt::expect(bool(good), "record array construction and whole-array read accepted");
    if (good) {
        bool read_array = false;
        for (const auto& value : good->values)
            if (std::holds_alternative<h::ExtractField>(value.node) &&
                good->types[value.type].kind == h::TypeKind::array) read_array = true;
        tt::expect(read_array, "whole array field is a value, not a scalar element");
    }
    auto missing = typed("struct Board { int bricks[3]; }; Board b = Board { }; ");
    tt::expect(!missing && missing.error().code == CompileError::syntax,
               "empty record literal is syntactically rejected");
    auto wrong = typed("struct Board { int bricks[3]; int score; }; "
                       "Board b = Board { bricks: [1;3] }; ");
    tt::expect(!wrong && wrong.error().code == CompileError::invalid_field,
               "omitted record field rejected");
    auto duplicate = typed("struct Board { int bricks[3]; }; "
                           "Board b = Board { bricks: [1;3], bricks: [1;3] }; ");
    tt::expect(!duplicate && duplicate.error().code == CompileError::invalid_field,
               "duplicate record field rejected");
}

void unpack_overlap_validation() {
    auto good = high("struct Pair { int x; int y; }; Pair p; int a; int b; "
                     "unpack { x:a, y:b } = p;");
    tt::expect(bool(good), "nonoverlapping unpack accepted");
    if (good && !good->entry.empty()) {
        const auto& stmt = good->statements[good->entry[0]];
        tt::expect(stmt.commit == h::CommitPolicy::validate_then_commit &&
                   stmt.evaluation.locate_targets_first.size() == 2 &&
                   stmt.evaluation.evaluate_values_second.size() == 1,
                   "unpack locates both targets before reading source value");
    }
    auto overlap = typed("struct Pair { int x; int y; }; Pair p; int a; "
                         "unpack { x:a, y:a } = p;");
    tt::expect(!overlap && overlap.error().code == CompileError::overlapping_target,
               "same destination rejected");
    auto duplicate = typed("struct Pair { int x; int y; }; Pair p; int a; int b; "
                           "unpack { x:a, x:b } = p;");
    tt::expect(!duplicate && duplicate.error().code == CompileError::invalid_field,
               "duplicate source field rejected independently");
}

void dynamic_overlap_metadata() {
    auto dynamic = high("struct Pair { int x; int y; }; Pair p; int data[3]; int i; int j; "
                        "unpack { x:data[i], y:data[j] } = p;");
    tt::expect(bool(dynamic), "dynamic target overlap stays representable");
    if (dynamic && !dynamic->entry.empty())
        tt::expect(dynamic->statements[dynamic->entry[0]].needs_dynamic_overlap_check,
                   "IR requires overlap check before commit");
    auto distinct = high("struct Pair { int x; int y; }; Pair p; int data[3]; "
                         "unpack { x:data[0], y:data[1] } = p;");
    tt::expect(bool(distinct), "statically distinct targets accepted");
    if (distinct && !distinct->entry.empty())
        tt::expect(!distinct->statements[distinct->entry[0]].needs_dynamic_overlap_check,
                   "proven distinct targets need no dynamic check");
    auto identical = typed("struct Pair { int x; int y; }; Pair p; int data[3]; "
                           "unpack { x:data[0], y:data[0] } = p;");
    tt::expect(!identical && identical.error().code == CompileError::overlapping_target,
               "statically equal indexed targets rejected");
}

void atomic_assignment_plan() {
    auto input_write = typed("input int x; x = 1;");
    tt::expect(!input_write && input_write.error().code == CompileError::readonly_target,
               "host input is read-only");
    auto type_error = typed("int x; x = true;");
    tt::expect(!type_error && type_error.error().code == CompileError::type_mismatch,
               "assignment type mismatch rejected");
    auto good = high("int x; int y; int divisor; x += 1 / divisor; (x,y) = (y,x);");
    tt::expect(bool(good), "compound and parallel assignments accepted");
    if (good && good->entry.size() == 2) {
        const auto& compound = good->statements[good->entry[0]];
        const auto& parallel = good->statements[good->entry[1]];
        tt::expect(compound.evaluation.read_old_target_once && compound.may_trap &&
                   compound.commit == h::CommitPolicy::validate_then_commit,
                   "compound assignment reads old target once and keeps division trap");
        tt::expect(parallel.evaluation.locate_targets_first.size() == 2 &&
                   parallel.evaluation.evaluate_values_second.size() == 2 &&
                   parallel.commit == h::CommitPolicy::validate_then_commit,
                   "parallel assignment retains locate/evaluate/commit plan");
        tt::expect(parallel.evaluation.freeze_target_paths &&
                   parallel.evaluation.phases == std::vector<h::AssignmentPhase>{
                       h::AssignmentPhase::locate_targets,
                       h::AssignmentPhase::check_target_disjointness,
                       h::AssignmentPhase::capture_old_value,
                       h::AssignmentPhase::evaluate_right_values,
                       h::AssignmentPhase::prepare_assigned_values,
                       h::AssignmentPhase::commit_targets},
                   "six assignment phases have a fixed observable priority");
    }
}

void record_constructor_fault() {
    auto compile_time_trap = typed("struct Board { int bricks[3]; }; "
        "Board board = Board { bricks: [1 / 0; 3] }; ");
    tt::expect(!compile_time_trap && compile_time_trap.error().code == CompileError::constant_trap,
               "trapping aggregate in required constant context reports WouldTrap");
    auto ir = high("struct Board { int bricks[3]; }; Board board; int divisor; "
                   "board = Board { bricks: [1 / divisor; 3] }; ");
    tt::expect(bool(ir), "trapping record construction remains a runtime expression");
    if (!ir || ir->entry.empty()) return;
    const auto& assignment = ir->statements[ir->entry[0]];
    tt::expect(assignment.commit == h::CommitPolicy::validate_then_commit && assignment.may_trap,
               "target commit follows complete potentially trapping value");
    bool divide = false;
    bool repeat = false;
    for (const auto& value : ir->values) {
        if (const auto* binary = std::get_if<h::Binary>(&value.node))
            divide |= binary->op == h::BinaryOp::divide && value.may_trap;
        repeat |= std::holds_alternative<h::ConstructArrayRepeat>(value.node);
    }
    tt::expect(divide && repeat, "division and array construction are both preserved");
}

void implicit_control_exit() {
    auto empty = high(" // only comment\n ");
    auto declarations = high("int x; struct Box { int value; }; Box box;");
    auto procedure = high("procedure f() { int x; } f();");
    tt::expect(empty && empty->entry.empty() && empty->entry_exit == h::ExitKind::halt,
               "empty source has implicit halt metadata");
    tt::expect(declarations && declarations->entry.empty() && declarations->entry_exit == h::ExitKind::halt,
               "declarations-only source has implicit halt metadata");
    tt::expect(procedure && procedure->procedure_exit == h::ExitKind::return_void,
               "procedure fallthrough returns without fabricated statement");
}

void constant_fact_categories() {
    auto arithmetic = typed("const int MIN = -2147483648; "
        "const int WRAP = 2147483647 + 1; "
        "const int Q = -2147483648 / -1; "
        "const int R = -2147483648 % -1; "
        "const int NEG = -(-2147483648); "
        "const int D = -7 / 3; const int M = -7 % 3;");
    tt::expect(bool(arithmetic), "Int32 constant boundary expressions are valid");
    if (arithmetic) {
        bool min = false, wrap = false, quotient = false, remainder = false;
        bool neg = false, division = false, modulo = false;
        for (const auto& symbol : arithmetic->symbols) {
            min |= symbol.name == "MIN" && symbol.constant.state == s::ConstState::known &&
                   symbol.constant.value == std::numeric_limits<std::int32_t>::min();
            wrap |= symbol.name == "WRAP" && symbol.constant.state == s::ConstState::known &&
                    symbol.constant.value == std::numeric_limits<std::int32_t>::min();
            quotient |= symbol.name == "Q" && symbol.constant.state == s::ConstState::known &&
                        symbol.constant.value == std::numeric_limits<std::int32_t>::min();
            remainder |= symbol.name == "R" && symbol.constant.state == s::ConstState::known &&
                         symbol.constant.value == 0;
            neg |= symbol.name == "NEG" && symbol.constant.state == s::ConstState::known &&
                   symbol.constant.value == std::numeric_limits<std::int32_t>::min();
            division |= symbol.name == "D" && symbol.constant.state == s::ConstState::known &&
                        symbol.constant.value == -2;
            modulo |= symbol.name == "M" && symbol.constant.state == s::ConstState::known &&
                      symbol.constant.value == -1;
        }
        tt::expect(min && wrap && quotient && remainder && neg && division && modulo,
                   "Int32 wrap, division and remainder retain exact Known values");
    }
    auto known = typed("const int STEP = 4; int x; x = x * STEP;");
    tt::expect(bool(known), "declared constant program typed");
    if (known) {
        bool saw_known = false;
        bool saw_unknown = false;
        for (const auto& expr : known->expressions)
            if (expr) {
                saw_known |= expr->constant.state == s::ConstState::known && expr->constant.value == 4;
                saw_unknown |= expr->constant.state == s::ConstState::unknown;
            }
        tt::expect(saw_known && saw_unknown, "known const and unknown variable remain distinct");
    }
    auto runtime = typed("input int direction; procedure f() { int x = direction; x = x * 4; } f();");
    tt::expect(bool(runtime), "runtime input initialized local typed");
    if (runtime) {
        bool local_unknown = false;
        for (const auto& symbol : runtime->symbols)
            if (symbol.name == "x") local_unknown = symbol.constant.state == s::ConstState::unknown;
        tt::expect(local_unknown, "single source assignment does not imply Known(value)");
    }
    auto invalid = typed("const int K = 1 / 0;");
    tt::expect(!invalid && invalid.error().code == CompileError::constant_trap,
               "required constant with trap rejected");
}

void asymmetric_operand_position() {
    auto ir = high("int x; x = x - 4; x = 4 - x; x = x / 4; x = 4 / x;");
    tt::expect(ir && ir->entry.size() == 4, "four mixed operator forms reach IR");
    if (!ir || ir->entry.size() != 4) return;
    for (std::size_t i = 0; i < 4; ++i) {
        const auto* assignment = std::get_if<h::Assign>(&ir->statements[ir->entry[i]].node);
        const auto* binary = assignment ? std::get_if<h::Binary>(&ir->values[assignment->value].node) : nullptr;
        tt::expect(binary != nullptr, "mixed expression stays binary");
        if (!binary) continue;
        tt::expect(binary->op == (i < 2 ? h::BinaryOp::subtract : h::BinaryOp::divide),
                   "subtraction and division remain distinct");
        tt::expect(i % 2 == 0 ? ir->values[binary->right].constant_state == h::ConstState::known
                              : ir->values[binary->left].constant_state == h::ConstState::known,
                   "constant side retained for asymmetric operation");
    }
}

void short_circuit_fault_metadata() {
    auto ir = high("int data[2]; int i; int guard; bool result; "
                   "result = false && data[i]; result = guard && data[i];");
    tt::expect(ir && ir->entry.size() == 2, "short-circuit cases reach IR");
    if (!ir || ir->entry.size() != 2) return;
    const auto* first = std::get_if<h::Assign>(&ir->statements[ir->entry[0]].node);
    const auto* second = std::get_if<h::Assign>(&ir->statements[ir->entry[1]].node);
    tt::expect(first && second, "both source assignments retained");
    if (!first || !second) return;
    tt::expect(!ir->values[first->value].may_trap && ir->values[second->value].may_trap,
               "known-false guard suppresses trap; unknown guard keeps potential trap");
    bool index = false;
    for (const auto& value : ir->values) index |= std::holds_alternative<h::CheckedIndex>(value.node);
    tt::expect(index, "guarded index operation is preserved for later CFG generation");
}

void recursive_call_diagnostic() {
    auto recursive = typed("procedure f() { f(); } f();");
    tt::expect(!recursive && recursive.error().code == CompileError::recursive_call,
               "direct recursion rejected after call graph analysis");
}

void parameter_local_duplicate_diagnostic() {
    auto duplicate = typed("procedure f(int x) { int x; } f(1);");
    tt::expect(!duplicate && duplicate.error().code == CompileError::duplicate_name,
               "parameter and outermost local share scope");
}

void boolean_input_root() {
    auto boolean_root = typed("input bool flag;");
    tt::expect(bool(boolean_root), "boolean Input root binds as a language value");
}

void break_outside_loop_diagnostic() {
    auto break_outside = typed("break;");
    tt::expect(!break_outside && break_outside.error().code == CompileError::invalid_control,
               "break outside loop rejected");
}

void unknown_name_diagnostic() {
    auto unknown = typed("int x; x = missing;");
    tt::expect(!unknown && unknown.error().code == CompileError::unknown_name,
               "unbound name rejected");
}

void legal_loop_control() {
    auto legal = high("procedure f(int x) { while (x) { x -= 1; break; } return; } f(1);");
    tt::expect(bool(legal), "nonrecursive call and loop control accepted");
}

void aggregate_projection_fault() {
    auto green = typed("struct Pair { int x; int y; }; "
        "const int N = Pair { x: 3, y: 4 }.x; int data[N];");
    tt::expect(bool(green), "full constant record construction permits field projection");
    if (green) {
        bool n_is_three = false;
        for (const auto& symbol : green->symbols)
            n_is_three |= symbol.name == "N" && symbol.constant.state == s::ConstState::known &&
                          symbol.constant.value == 3;
        tt::expect(n_is_three, "projected constant is Known(3)");
    }
    auto red = typed("struct Pair { int x; int y; }; "
        "const int N = Pair { x: 3, y: 1 / 0 }.x;");
    tt::expect(!red && red.error().code == CompileError::constant_trap,
               "unselected field trap still rejects required constant");
    auto runtime = high("struct Pair { int x; int y; }; int result; int divisor; "
        "result = Pair { x: 3, y: 1 / divisor }.x;");
    tt::expect(bool(runtime), "runtime record projection remains valid");
    if (runtime && !runtime->entry.empty()) {
        const auto* assignment = std::get_if<h::Assign>(&runtime->statements[runtime->entry[0]].node);
        tt::expect(assignment && runtime->values[assignment->value].may_trap,
                   "runtime projection keeps base constructor trap risk");
    }
}

void short_circuit_left_fault() {
    auto runtime = high("struct Pair { int x; int y; }; int divisor; bool result; "
        "result = Pair { x: 0, y: 1 / divisor }.x && (1 / 0);");
    tt::expect(bool(runtime), "left record expression and guarded right trap type-check");
    if (runtime && !runtime->entry.empty()) {
        const auto* assignment = std::get_if<h::Assign>(&runtime->statements[runtime->entry[0]].node);
        tt::expect(assignment && runtime->values[assignment->value].may_trap,
                   "short-circuit retains left constructor trap risk");
    }
    auto unknown_name = typed("bool result; result = false && undeclared_name;");
    tt::expect(!unknown_name && unknown_name.error().code == CompileError::unknown_name,
               "short-circuit does not bypass static name checking");
    auto bad_type = typed("bool result; result = false && (true + 1);");
    tt::expect(!bad_type && bad_type.error().code == CompileError::type_mismatch,
               "short-circuit does not bypass static type checking");
}

void nested_path_overlap() {
    auto distinct = high("struct Pair { int x; int y; }; Pair data[3]; int i; int j; "
        "(data[i].x, data[j].y) = (1,2);");
    tt::expect(bool(distinct), "different fields stay disjoint even for equal dynamic indexes");
    if (distinct && !distinct->entry.empty())
        tt::expect(!distinct->statements[distinct->entry[0]].needs_dynamic_overlap_check,
                   "full object paths avoid false overlap check");
    auto prefix = high("struct Pair { int x; int y; }; Pair data[3]; int i; int j; "
        "(data[i], data[j].x) = (Pair { x: 1, y: 2 }, 3);");
    tt::expect(bool(prefix), "dynamic whole-element versus field overlap remains representable");
    if (prefix && !prefix->entry.empty())
        tt::expect(prefix->statements[prefix->entry[0]].needs_dynamic_overlap_check,
                   "whole-element prefix retains dynamic overlap check");
    auto snapshot = high("struct Pair { int x; int y; }; Pair p; "
        "unpack { x:p.y, y:p.x } = p;");
    tt::expect(bool(snapshot), "right-value alias to targets is allowed for snapshot swap");
}
}

template<> struct jh::test::tiny_test::test<"array list typing">
    : jh::test::tiny_test::test_definition<"array list typing", &tests::array_list_typing> {};
template<> struct jh::test::tiny_test::test<"array repeat length">
    : jh::test::tiny_test::test_definition<"array repeat length", &tests::array_repeat_length> {};
template<> struct jh::test::tiny_test::test<"record array construction">
    : jh::test::tiny_test::test_definition<"record array construction", &tests::record_array_construction> {};
template<> struct jh::test::tiny_test::test<"unpack target overlap">
    : jh::test::tiny_test::test_definition<"unpack target overlap", &tests::unpack_overlap_validation> {};
template<> struct jh::test::tiny_test::test<"dynamic target overlap">
    : jh::test::tiny_test::test_definition<"dynamic target overlap", &tests::dynamic_overlap_metadata> {};
template<> struct jh::test::tiny_test::test<"assignment atomicity">
    : jh::test::tiny_test::test_definition<"assignment atomicity", &tests::atomic_assignment_plan> {};
template<> struct jh::test::tiny_test::test<"record constructor fault">
    : jh::test::tiny_test::test_definition<"record constructor fault", &tests::record_constructor_fault> {};
template<> struct jh::test::tiny_test::test<"implicit control exit">
    : jh::test::tiny_test::test_definition<"implicit control exit", &tests::implicit_control_exit> {};
template<> struct jh::test::tiny_test::test<"constant fact categories">
    : jh::test::tiny_test::test_definition<"constant fact categories", &tests::constant_fact_categories> {};
template<> struct jh::test::tiny_test::test<"asymmetric operand positions">
    : jh::test::tiny_test::test_definition<"asymmetric operand positions", &tests::asymmetric_operand_position> {};
template<> struct jh::test::tiny_test::test<"short-circuit fault metadata">
    : jh::test::tiny_test::test_definition<"short-circuit fault metadata", &tests::short_circuit_fault_metadata> {};
template<> struct jh::test::tiny_test::test<"recursive call diagnostic">
    : jh::test::tiny_test::test_definition<"recursive call diagnostic", &tests::recursive_call_diagnostic> {};
template<> struct jh::test::tiny_test::test<"parameter local duplicate diagnostic">
    : jh::test::tiny_test::test_definition<"parameter local duplicate diagnostic", &tests::parameter_local_duplicate_diagnostic> {};
template<> struct jh::test::tiny_test::test<"boolean input root">
    : jh::test::tiny_test::test_definition<"boolean input root", &tests::boolean_input_root> {};
template<> struct jh::test::tiny_test::test<"break outside loop diagnostic">
    : jh::test::tiny_test::test_definition<"break outside loop diagnostic", &tests::break_outside_loop_diagnostic> {};
template<> struct jh::test::tiny_test::test<"unknown name diagnostic">
    : jh::test::tiny_test::test_definition<"unknown name diagnostic", &tests::unknown_name_diagnostic> {};
template<> struct jh::test::tiny_test::test<"legal loop control">
    : jh::test::tiny_test::test_definition<"legal loop control", &tests::legal_loop_control> {};
template<> struct jh::test::tiny_test::test<"aggregate projection fault">
    : jh::test::tiny_test::test_definition<"aggregate projection fault", &tests::aggregate_projection_fault> {};
template<> struct jh::test::tiny_test::test<"short-circuit left fault">
    : jh::test::tiny_test::test_definition<"short-circuit left fault", &tests::short_circuit_left_fault> {};
template<> struct jh::test::tiny_test::test<"nested object path overlap">
    : jh::test::tiny_test::test_definition<"nested object path overlap", &tests::nested_path_overlap> {};

template<> struct jh::test::tiny_test::session<"AST IRGen boundaries"> :
    jh::test::tiny_test::session_definition<"AST IRGen boundaries",
        jh::test::tiny_test::test<"array list typing">,
        jh::test::tiny_test::test<"array repeat length">,
        jh::test::tiny_test::test<"record array construction">,
        jh::test::tiny_test::test<"unpack target overlap">,
        jh::test::tiny_test::test<"dynamic target overlap">,
        jh::test::tiny_test::test<"assignment atomicity">,
        jh::test::tiny_test::test<"record constructor fault">,
        jh::test::tiny_test::test<"implicit control exit">,
        jh::test::tiny_test::test<"constant fact categories">,
        jh::test::tiny_test::test<"asymmetric operand positions">,
        jh::test::tiny_test::test<"short-circuit fault metadata">,
        jh::test::tiny_test::test<"recursive call diagnostic">,
        jh::test::tiny_test::test<"parameter local duplicate diagnostic">,
        jh::test::tiny_test::test<"boolean input root">,
        jh::test::tiny_test::test<"break outside loop diagnostic">,
        jh::test::tiny_test::test<"unknown name diagnostic">,
        jh::test::tiny_test::test<"legal loop control">,
        jh::test::tiny_test::test<"aggregate projection fault">,
        jh::test::tiny_test::test<"short-circuit left fault">,
        jh::test::tiny_test::test<"nested object path overlap">> {};
namespace tests { [[maybe_unused]] const tt::session<"AST IRGen boundaries"> registered{}; }
