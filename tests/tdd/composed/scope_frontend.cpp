#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "adapters/flex_bison/flex_scanner.hpp"
#include "adapters/flex_bison/bison_parser.hpp"
#include "implementations/semantic_ast/builder.hpp"
#include "implementations/lowering/mid_executor.hpp"

#include <string_view>
#include <utility>
#include <ranges>
#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

namespace tests {
namespace tt = jh::test::tiny_test;

void header_symbols_bind_in_semantic_ast() {
    constexpr std::string_view source =
        "output int result; procedure run(int seed) { "
        "if (int candidate = seed + 1; candidate > 0) { result = candidate; } "
        "for (int index = 0; index < 2; index += 1) { result += index; } "
        "}";
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    tt::expect(bool(tokens), "header source scans");
    if (!tokens) return;
    auto parsed = facio::compiler::adapters::BisonParser::parse(*tokens);
    tt::expect(bool(parsed), "header source parses");
    if (!parsed) return;
    auto semantic = facio::compiler::implementations::SemanticAstBuilder::build(std::move(*parsed));
    tt::expect(bool(semantic), "header names resolve in Semantic AST");
    if (!semantic) return;
    const auto& body = semantic->syntax.blocks[semantic->syntax.procedures.front().body];
    tt::expect(body.statements.size() == 2 &&
               semantic->statement_header_symbols[body.statements[0]].has_value() &&
               semantic->statement_header_symbols[body.statements[1]].has_value(),
               "headed if and for have distinct semantic symbol identities");
    if (body.statements.size() != 2) return;
    namespace ast = facio::compiler::domain::ast;
    namespace scope = facio::compiler::domain::scope;
    const auto* branch = std::get_if<ast::If>(
        &semantic->syntax.statements[body.statements[0]].node);
    const auto* loop = std::get_if<ast::For>(
        &semantic->syntax.statements[body.statements[1]].node);
    tt::expect(branch && loop &&
               semantic->statement_header_scopes[body.statements[0]] &&
               semantic->statement_header_scopes[body.statements[1]] &&
               semantic->statement_iteration_scopes[body.statements[1]],
               "header and iteration scopes have stable identities");
    if (!branch || !loop || !semantic->statement_header_scopes[body.statements[0]] ||
        !semantic->statement_header_scopes[body.statements[1]] ||
        !semantic->statement_iteration_scopes[body.statements[1]]) return;
    const auto if_head = *semantic->statement_header_scopes[body.statements[0]];
    const auto for_head = *semantic->statement_header_scopes[body.statements[1]];
    const auto iteration = *semantic->statement_iteration_scopes[body.statements[1]];
    const auto for_body = semantic->block_scopes[loop->body];
    const auto if_body = semantic->block_scopes[branch->then_block];
    const auto outer = semantic->block_scopes[semantic->syntax.procedures.front().body];
    tt::expect(for_body && if_body && outer &&
               semantic->scopes[for_head].parent == outer &&
               semantic->scopes[iteration].parent == for_head &&
               semantic->scopes[*for_body].parent == iteration &&
               semantic->scopes[*if_body].parent == if_head &&
               semantic->scopes[iteration].kind == scope::ScopeKind::for_iteration &&
               semantic->scopes[*for_body].kind == scope::ScopeKind::for_body,
               "for header, iteration and body have the specified parent chain");
}

void branch_and_bare_block_scope_identity() {
    constexpr std::string_view source =
        "output int result; procedure run(int seed) { "
        "if (int x = seed; x) { result = x; } "
        "else if (seed) { result = x; } "
        "else if (int y = x + 1; y) { result = y; } "
        "else { result = 0; } "
        "{ int temp; result += temp; } "
        "}";
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    tt::expect(bool(tokens), "nested branch scope source scans");
    if (!tokens) return;
    auto parsed = facio::compiler::adapters::BisonParser::parse(*tokens);
    tt::expect(bool(parsed), "nested branch scope source parses");
    if (!parsed) return;
    auto semantic = facio::compiler::implementations::SemanticAstBuilder::build(std::move(*parsed));
    tt::expect(bool(semantic), "nested branch scope binds");
    if (!semantic) return;
    namespace ast = facio::compiler::domain::ast;
    namespace scope = facio::compiler::domain::scope;
    const auto& root_block = semantic->syntax.blocks[semantic->syntax.procedures[0].body];
    if (root_block.statements.size() != 2) {
        tt::expect(false, "if chain and bare block remain two outer statements");
        return;
    }
    const auto* first = std::get_if<ast::If>(&semantic->syntax.statements[root_block.statements[0]].node);
    if (!first || !first->else_branch) {
        tt::expect(false, "first headed branch keeps else-if suffix");
        return;
    }
    const auto* second = std::get_if<ast::If>(&semantic->syntax.statements[*first->else_branch].node);
    if (!second || !second->else_branch) {
        tt::expect(false, "unheaded else-if keeps later headed branch");
        return;
    }
    const auto* third = std::get_if<ast::If>(&semantic->syntax.statements[*second->else_branch].node);
    if (!third) {
        tt::expect(false, "later headed else-if remains a distinct statement");
        return;
    }
    const auto first_head = semantic->statement_header_scopes[root_block.statements[0]];
    const auto later_head = semantic->statement_header_scopes[*second->else_branch];
    const auto outer = semantic->block_scopes[semantic->syntax.procedures[0].body];
    const auto* bare = std::get_if<ast::BlockStatement>(
        &semantic->syntax.statements[root_block.statements[1]].node);
    tt::expect(first_head && later_head && outer && bare &&
               semantic->statement_scopes[*first->else_branch] == first_head &&
               semantic->scopes[*later_head].parent == first_head &&
               semantic->scopes[*later_head].kind == scope::ScopeKind::if_header &&
               semantic->block_scopes[third->then_block] &&
               semantic->scopes[*semantic->block_scopes[third->then_block]].parent == later_head &&
               semantic->block_scopes[bare->block] &&
               semantic->scopes[*semantic->block_scopes[bare->block]].parent == outer,
               "unheaded suffix shares scope, new header nests, bare block stays a sibling");
}

void value_formal_readonly_inference() {
    constexpr std::string_view source =
        "procedure set(into int destination) { destination = 1; } "
        "procedure inspect(int untouched, int changed, int forwarded) { "
        "  changed += 1; set(forwarded); "
        "} inspect(0, 0, 0);";
    auto tokens = facio::compiler::adapters::FlexScanner::scan(source);
    tt::expect(bool(tokens), "value formal source scans");
    if (!tokens) return;
    auto parsed = facio::compiler::adapters::BisonParser::parse(*tokens);
    tt::expect(bool(parsed), "value formal source parses");
    if (!parsed) return;
    auto semantic = facio::compiler::implementations::SemanticAstBuilder::build(std::move(*parsed));
    tt::expect(bool(semantic), "value formal source binds");
    if (!semantic) return;
    const auto& parameters = semantic->procedures[1].parameter_symbols;
    tt::expect(parameters.size() == 3 &&
               semantic->symbols[parameters[0]].effective_readonly &&
               !semantic->symbols[parameters[1]].effective_readonly &&
               !semantic->symbols[parameters[2]].effective_readonly,
               "unwritten value is inferred read-only; direct and into writes prevent inference");
    const auto compiled = facio::compiler::compile(source);
    tt::expect(bool(compiled), "value formal facts reach public Mid IR");
    if (!compiled) return;
    const auto& symbols = compiled->typed.symbols;
    const auto find = [&](std::string_view name) {
        return std::ranges::find_if(symbols,
            [&](const auto& symbol) { return symbol.name == name; });
    };
    const auto untouched = find("untouched");
    const auto changed = find("changed");
    const auto forwarded = find("forwarded");
    tt::expect(untouched != symbols.end() && changed != symbols.end() &&
               forwarded != symbols.end() && untouched->effective_readonly &&
               !changed->effective_readonly && !forwarded->effective_readonly,
               "readonly inference survives IR generation and runtime pruning");
    const auto mixed_family = facio::compiler::compile(
        "template<int N> requires (N > 0) procedure choose(const int value) {} "
        "template<int N> requires (N < 0) procedure choose(int value) {}"
    );
    tt::expect(!mixed_family && mixed_family.error().code ==
               facio::compiler::CompileError::template_signature_mismatch,
               "explicit const qualifier remains consistent within a template family");
}

void headed_if_reaches_mid_ir() {
    auto result = facio::compiler::compile(
        "output int result; "
        "procedure run(int seed) { "
        "  if (int candidate = seed + 1; candidate > 0) { result = candidate; } "
        "  else { result = 0; } "
        "} "
        "run(2);");
    tt::expect(bool(result), "declaration-headed if reaches resolved Mid IR");
    if (!result) return;
    const auto output = std::ranges::find_if(result->typed.symbols,
        [](const auto& symbol) {
            return symbol.kind == facio::compiler::domain::typed_ir::SymbolKind::output;
        });
    tt::expect(output != result->typed.symbols.end(), "output root remains bound");
    if (output == result->typed.symbols.end()) return;
    const auto output_id = static_cast<std::size_t>(output - result->typed.symbols.begin());
    auto machine = facio::compiler::implementations::MidExecutor::load(std::move(*result));
    tt::expect(bool(machine), "headed if Mid IR loads");
    if (!machine) return;
    const auto state = machine->run(100'000);
    tt::expect(state && *state == facio::compiler::implementations::MidExecutionState::halted &&
               machine->storage()[output_id].scalar == 3,
               "header initializer executes before condition and branch");
}

void for_reaches_mid_ir() {
    auto result = facio::compiler::compile(
        "output int result; "
        "procedure run(int limit) { "
        "  for (int index = 0; index < limit; index += 1) { result += index; } "
        "} "
        "run(3);");
    tt::expect(bool(result), "for reaches resolved Mid IR");
    if (!result) return;
    namespace scope = facio::compiler::domain::scope;
    const auto header = std::ranges::find_if(result->typed.scopes,
        [](const scope::Scope& item) { return item.kind == scope::ScopeKind::for_header; });
    const auto iteration = std::ranges::find_if(result->typed.scopes,
        [](const scope::Scope& item) { return item.kind == scope::ScopeKind::for_iteration; });
    const auto body = std::ranges::find_if(result->typed.scopes,
        [](const scope::Scope& item) { return item.kind == scope::ScopeKind::for_body; });
    tt::expect(header != result->typed.scopes.end() &&
               iteration != result->typed.scopes.end() &&
               body != result->typed.scopes.end() &&
               iteration->parent == static_cast<scope::ScopeId>(header - result->typed.scopes.begin()) &&
               body->parent == static_cast<scope::ScopeId>(iteration - result->typed.scopes.begin()) &&
               header->initializations.size() == 1 &&
               header->initializations[0].initializer &&
               *header->initializations[0].initializer < result->typed.values.size(),
               "public Mid IR retains for scope hierarchy and mapped initialization plan");
    const auto output = std::ranges::find_if(result->typed.symbols,
        [](const auto& symbol) {
            return symbol.kind == facio::compiler::domain::typed_ir::SymbolKind::output;
        });
    tt::expect(output != result->typed.symbols.end(), "for output root remains bound");
    if (output == result->typed.symbols.end()) return;
    const auto output_id = static_cast<std::size_t>(output - result->typed.symbols.begin());
    auto machine = facio::compiler::implementations::MidExecutor::load(std::move(*result));
    tt::expect(bool(machine), "for Mid IR loads");
    if (!machine) return;
    const auto state = machine->run(100'000);
    tt::expect(state && *state == facio::compiler::implementations::MidExecutionState::halted &&
               machine->storage()[output_id].scalar == 3,
               "for initializes once, evaluates three rounds and steps after each body");
}

void for_continue_and_break() {
    const auto run_value = [](std::string_view source) -> std::optional<std::int32_t> {
        auto compiled = facio::compiler::compile(source);
        if (!compiled) return std::nullopt;
        const auto output = std::ranges::find_if(compiled->typed.symbols,
            [](const auto& symbol) {
                return symbol.kind == facio::compiler::domain::typed_ir::SymbolKind::output;
            });
        if (output == compiled->typed.symbols.end()) return std::nullopt;
        const auto id = static_cast<std::size_t>(output - compiled->typed.symbols.begin());
        auto machine = facio::compiler::implementations::MidExecutor::load(std::move(*compiled));
        if (!machine) return std::nullopt;
        auto state = machine->run(100'000);
        if (!state || *state != facio::compiler::implementations::MidExecutionState::halted)
            return std::nullopt;
        return machine->storage()[id].scalar;
    };
    constexpr std::string_view continuing =
        "output int result; for (int index = 0; index < 3; index += 1) { "
        "if (index == 1) { continue; } result += index; }";
    const auto continued = run_value(continuing);
    tt::expect(continued && *continued == 2,
               "continue reaches the for step exactly once");
    constexpr std::string_view breaking =
        "output int result; for (int index = 0; index < 4; index += 1) { "
        "if (index == 2) { break; } result += index; }";
    const auto broken = run_value(breaking);
    tt::expect(broken && *broken == 1,
               "break skips the for step and exits the header scope");
}

void loop_scopes_and_output_flow() {
    using facio::compiler::CompileError;
    const auto escaped_for = facio::compiler::compile(
        "output int total; for (int i = 0; i < 1; i += 1) { total += i; } total = i;"
    );
    tt::expect(!escaped_for && escaped_for.error().code == CompileError::unknown_name,
               "for header object is not visible after the loop");
    const auto escaped_if = facio::compiler::compile(
        "output int total; if (int x = 1; x) { total = x; } total = x;"
    );
    tt::expect(!escaped_if && escaped_if.error().code == CompileError::unknown_name,
               "headed if object is not visible after its selection chain");
    auto shadowed = facio::compiler::compile(
        "output int total; procedure run(int i) { "
        "for (int i = 0; i < 2; i += 1) { int i = 5; total += i; } "
        "total += i; } run(7);"
    );
    tt::expect(bool(shadowed), "for header, body and procedure formals have separate bindings");
    if (shadowed) {
        auto machine = facio::compiler::implementations::MidExecutor::load(
            std::move(*shadowed));
        tt::expect(bool(machine), "shadowed loop program loads");
        if (machine) {
            const auto result = machine->run(100'000);
            tt::expect(result &&
                       *result == facio::compiler::implementations::MidExecutionState::halted &&
                       machine->storage()[0].scalar == 17,
                       "body shadow does not alter the header step or later outer formal read");
        }
    }
    auto exact = facio::compiler::compile(
        "output int result; "
        "procedure choose(int n, into int destination) { "
        "for (int i = 0; i < n; i += 1) { "
        "  if (i == 2) { destination = 7; return; } "
        "} destination = 9; } choose(3, result);"
    );
    tt::expect(bool(exact),
               "into output written in an early return or after a for remains exactly-once");
    if (exact) {
        auto machine = facio::compiler::implementations::MidExecutor::load(std::move(*exact));
        tt::expect(bool(machine), "for and into Mid IR loads");
        if (machine) {
            const auto result = machine->run(100'000);
            tt::expect(result &&
                       *result == facio::compiler::implementations::MidExecutionState::halted &&
                       machine->storage()[0].scalar == 7,
                       "early return through for writes the bound output once");
        }
    }
    const auto break_then_write = facio::compiler::compile(
        "output int result; "
        "procedure choose(int n, into int destination) { "
        "for (int i = 0; i < n; i += 1) { if (i == 1) { break; } } "
        "destination = 3; } choose(4, result);"
    );
    tt::expect(bool(break_then_write), "for break joins the following into write");
    const auto missing = facio::compiler::compile(
        "output int result; "
        "procedure choose(int n, into int destination) { "
        "for (int i = 0; i < n; i += 1) { "
        "  if (i == 1) { continue; } destination = i; "
        "} } choose(0, result);"
    );
    tt::expect(!missing &&
               (missing.error().code == CompileError::output_missing_write ||
                missing.error().code == CompileError::output_repeated_write),
               "zero-trip and repeated loop paths cannot satisfy into exactly-once");
}

void for_budget_resume_preserves_frame_sequence() {
    auto program = facio::compiler::compile(
        "output int score; "
        "for (int i = 0; i < 3; i += 1) { score += i; present(); }"
    );
    tt::expect(bool(program), "resumable for source compiles");
    if (!program) return;
    auto unsliced = facio::compiler::implementations::MidExecutor::load(
        facio::compiler::domain::mid_ir::Program{*program});
    auto sliced = facio::compiler::implementations::MidExecutor::load(
        std::move(*program));
    tt::expect(bool(unsliced) && bool(sliced), "both execution schedules load the same Mid IR");
    if (!unsliced || !sliced) return;
    const auto collect = [](auto& machine, std::uint64_t budget)
        -> std::optional<std::vector<std::int32_t>> {
        std::vector<std::int32_t> frames;
        for (int turn = 0; turn < 1'000; ++turn) {
            auto result = machine.run(budget);
            if (!result) return std::nullopt;
            if (*result == facio::compiler::implementations::MidExecutionState::presented)
                frames.push_back(machine.storage()[0].scalar);
            if (*result == facio::compiler::implementations::MidExecutionState::halted)
                return frames;
        }
        return std::nullopt;
    };
    const auto full = collect(*unsliced, 100'000);
    const auto one = collect(*sliced, 1);
    tt::expect(full && one && *full == std::vector<std::int32_t>{0, 1, 3} &&
               *one == *full && unsliced->pc() == sliced->pc() &&
               unsliced->storage()[0].scalar == sliced->storage()[0].scalar,
               "single-step resume keeps for initialization, publications and final state");
}

void header_and_body_initialization_timing() {
    auto while_scope = facio::compiler::compile(
        "output int total; int i; while (i < 3) { "
        "int stamp; stamp += 1; total += stamp; i += 1; }"
    );
    tt::expect(bool(while_scope), "while body with a local value compiles");
    if (while_scope) {
        auto machine = facio::compiler::implementations::MidExecutor::load(
            std::move(*while_scope));
        tt::expect(bool(machine), "while body Mid IR loads");
        if (machine) {
            const auto state = machine->run(100'000);
            tt::expect(state &&
                       *state == facio::compiler::implementations::MidExecutionState::halted &&
                       machine->storage()[0].scalar == 3,
                       "while body local is reinitialized for every iteration");
        }
    }
    auto defaults = facio::compiler::compile(
        "output int total; "
        "for (int i; i < 3; i += 1) { int stamp; stamp += 1; total += stamp; } "
        "if (int zero = {}; zero == 0) { total += 4; }"
    );
    tt::expect(bool(defaults), "default zero and repeated body initialization compile");
    if (defaults) {
        auto machine = facio::compiler::implementations::MidExecutor::load(std::move(*defaults));
        tt::expect(bool(machine), "default initialization Mid IR loads");
        if (machine) {
            const auto state = machine->run(100'000);
            tt::expect(state &&
                       *state == facio::compiler::implementations::MidExecutionState::halted &&
                       machine->storage()[0].scalar == 7,
                       "for body locals reset each round and headed if zero initializer runs once");
        }
    }
    auto skipped = facio::compiler::compile(
        "output int result; "
        "if (int first = 1; first) { result = 1; } "
        "else if (int later = 1 / 0; later) { result = 2; }"
    );
    tt::expect(bool(skipped), "later headed else-if with a trapping initializer compiles");
    if (skipped) {
        auto machine = facio::compiler::implementations::MidExecutor::load(std::move(*skipped));
        tt::expect(bool(machine), "headed else-if Mid IR loads");
        if (machine) {
            const auto state = machine->run(100'000);
            tt::expect(state &&
                       *state == facio::compiler::implementations::MidExecutionState::halted &&
                       machine->storage()[0].scalar == 1,
                       "unreached headed else-if does not execute its initializer");
        }
    }
    auto trapping_step = facio::compiler::compile(
        "input int divisor; output int result; "
        "for (int i = 0; i < 2; i += 1 / divisor) { result += 1; present(); }"
    );
    tt::expect(bool(trapping_step), "for step fault source compiles");
    if (trapping_step) {
        auto machine = facio::compiler::implementations::MidExecutor::load(
            std::move(*trapping_step));
        tt::expect(bool(machine), "for step fault Mid IR loads");
        if (machine) {
            const auto first = machine->run(100'000);
            tt::expect(first &&
                       *first == facio::compiler::implementations::MidExecutionState::presented &&
                       machine->storage()[1].scalar == 1,
                       "body publishes before its step is evaluated");
            const auto fault = machine->run(100'000);
            tt::expect(!fault && fault.error() ==
                       facio::compiler::implementations::MidExecutionError::division_by_zero &&
                       machine->storage()[1].scalar == 1,
                       "step fault follows the publication without replaying body writes");
        }
    }
}

void consteval_and_nested_headers() {
    auto compiled = facio::compiler::compile(
        "consteval function int sum(const int limit) { "
        "  int total; for (int i = 0; i < limit; i += 1) { total += i; } "
        "  if (int candidate = total; candidate >= 0) { return candidate; } "
        "  return 0; "
        "} "
        "const int ANSWER = sum(4); output int result = ANSWER;"
    );
    tt::expect(bool(compiled), "consteval accepts const value formal, for and headed if");
    if (compiled) {
        const auto output = std::ranges::find_if(compiled->typed.symbols,
            [](const auto& symbol) {
                return symbol.kind == facio::compiler::domain::typed_ir::SymbolKind::output;
            });
        tt::expect(output != compiled->typed.symbols.end(), "materialized output remains bound");
        if (output == compiled->typed.symbols.end()) return;
        const auto output_id = static_cast<std::size_t>(
            output - compiled->typed.symbols.begin());
        auto machine = facio::compiler::implementations::MidExecutor::load(
            std::move(*compiled));
        tt::expect(bool(machine), "materialized consteval result loads");
        if (machine) {
            const auto state = machine->run(100'000);
            tt::expect(state &&
                       *state == facio::compiler::implementations::MidExecutionState::halted &&
                       machine->storage()[output_id].scalar == 6,
                       "compile-time loop and headed branch materialize six");
        }
    }
    const auto bad_consteval_write = facio::compiler::compile(
        "consteval function int bad(const int x) { x = 1; return x; } "
        "const int value = bad(2);"
    );
    tt::expect(!bad_consteval_write &&
               bad_consteval_write.error().code == facio::compiler::CompileError::readonly_target,
               "consteval const formal is also read-only");
    auto nested = facio::compiler::compile(
        "output int result; "
        "if (int first = 0; first) { result = 8; } "
        "else if (int second = first + 1; second) { result = second; } "
        "else { result = 9; }"
    );
    tt::expect(bool(nested), "later headed else-if sees the earlier header object");
    if (nested) {
        auto machine = facio::compiler::implementations::MidExecutor::load(
            std::move(*nested));
        tt::expect(bool(machine), "nested headed selection loads");
        if (machine) {
            const auto state = machine->run(100'000);
            tt::expect(state &&
                       *state == facio::compiler::implementations::MidExecutionState::halted &&
                       machine->storage()[0].scalar == 1,
                       "later header initializes only after the first condition fails");
        }
    }
}

void step_must_write_header() {
    constexpr std::string_view source =
        "int other[2]; for (int index = 0; index < 2; other[index] = 1) { }";
    const auto result = facio::compiler::compile(source);
    tt::expect(!result && result.error().code ==
               facio::compiler::CompileError::for_step_not_writing_target &&
               result.error().origin.begin == source.find("other[index]"),
               "step writing another root reports its left-hand source location");
    const auto zero_trip = facio::compiler::compile(
        "int other; output int total; "
        "for (int index = 0; index < 0; other = 1) { total += index; }"
    );
    tt::expect(!zero_trip && zero_trip.error().code ==
               facio::compiler::CompileError::for_step_not_writing_target,
               "step root is checked even when the loop executes zero iterations");
    const auto subobject = facio::compiler::compile(
        "struct Counter { int value; }; output int total; "
        "for (Counter counter; counter.value < 3; counter.value += 1) { "
        "total += counter.value; }"
    );
    tt::expect(bool(subobject), "writing a header subobject satisfies the step rule");
}

void header_condition_must_read() {
    using facio::compiler::CompileError;
    constexpr std::string_view bypass =
        "if (int x = 1; true || x > 0) { }";
    const auto bypass_result = facio::compiler::compile(bypass);
    tt::expect(!bypass_result &&
               bypass_result.error().code == CompileError::header_target_not_must_read &&
               bypass_result.error().origin.begin == bypass.find("true ||") &&
               !bypass_result.error().related_origins.empty(),
               "literal true may bypass the declared object on a normal path");
    tt::expect(bool(facio::compiler::compile(
        "if (int x = 1; false || x > 0) { }")),
        "literal false forces the right operand to read the header object");
    tt::expect(bool(facio::compiler::compile(
        "bool flag; if (int x = 1; (flag && x > 0) || x < 0) { }")),
        "distinct short-circuit paths may read the object at different sites");
    const auto missing = facio::compiler::compile(
        "bool flag; bool other; if (int x = 1; (flag && x > 0) || other) { }");
    tt::expect(!missing && missing.error().code == CompileError::header_target_not_must_read,
               "unknown short-circuit bypass is rejected");
    const auto for_missing = facio::compiler::compile(
        "bool enabled; int limit; for (int i = 0; enabled && i < limit; i += 1) { }");
    tt::expect(!for_missing &&
               for_missing.error().code == CompileError::header_target_not_must_read,
               "for condition must read its header before any normal exit");
    tt::expect(bool(facio::compiler::compile(
        "bool enabled; int limit; output int total; "
        "for (int i; i < limit && enabled; i += 1) { total += i; }")),
        "for condition reading header before an unknown right operand is valid");
    const auto no_normal_before_read = facio::compiler::compile(
        "if (int x = 1; (1 / 0) && x) { }"
    );
    tt::expect(!no_normal_before_read &&
               no_normal_before_read.error().code == CompileError::header_target_not_must_read,
               "known trap before the header read does not establish reachability");
    constexpr std::string_view after_read_trap =
        "if (int x = 1; (x && (1 / 0)) || (1 / 0)) { }";
    auto after_tokens = facio::compiler::adapters::FlexScanner::scan(after_read_trap);
    tt::expect(bool(after_tokens), "after-read trap source scans");
    if (after_tokens) {
        auto after_ast = facio::compiler::adapters::BisonParser::parse(*after_tokens);
        tt::expect(bool(after_ast), "after-read trap source parses");
        if (after_ast) {
            auto after_semantic = facio::compiler::implementations::SemanticAstBuilder::build(
                std::move(*after_ast));
            tt::expect(bool(after_semantic),
                       "a reachable header read qualifies even when every path later traps");
        }
    }
    const auto correlated = facio::compiler::compile(
        "bool flag; if (int x = 1; (flag && x) || (!flag && x)) { }"
    );
    tt::expect(!correlated &&
               correlated.error().code == CompileError::header_target_not_must_read,
               "unknown predicate correlation is not used to prove a mandatory read");
    const auto only_branch_read = facio::compiler::compile(
        "bool check; output int result; "
        "if (int x = 1; check) { result = x; }"
    );
    tt::expect(!only_branch_read &&
               only_branch_read.error().code == CompileError::header_target_not_must_read,
               "a body read cannot compensate for a missing header condition read");
    const auto selector_read = facio::compiler::compile(
        "int values[2]; if (int x = 1; values[x]) { }"
    );
    tt::expect(bool(selector_read), "a bound array selector read counts as a header read");
}

void loop_body_requires_source_access() {
    using facio::compiler::CompileError;
    constexpr std::string_view false_loop = "int n; while (((false))) { n += 1; }";
    const auto false_result = facio::compiler::compile(false_loop);
    tt::expect(!false_result && false_result.error().code == CompileError::literal_false_while &&
               false_result.error().origin.begin == false_loop.find("false"),
               "direct false literal is diagnosed at the literal through grouping");
    const auto zero_result = facio::compiler::compile("int n; while (0) { n += 1; }");
    tt::expect(!zero_result && zero_result.error().code == CompileError::literal_false_while,
               "direct zero integer condition is rejected");
    const auto empty_while = facio::compiler::compile("while (true) { }");
    tt::expect(!empty_while && empty_while.error().code == CompileError::empty_loop_body,
               "empty while body is rejected");
    const auto host_only = facio::compiler::compile("while (true) { yield(); present(); }");
    tt::expect(!host_only && host_only.error().code == CompileError::host_only_loop_body,
               "pure suspension and publication have a distinct loop diagnostic");
    const auto empty_for = facio::compiler::compile(
        "for (int i = 0; i < 2; i += 1) { }"
    );
    tt::expect(!empty_for && empty_for.error().code == CompileError::empty_loop_body,
               "for condition and step do not count as body access");
    const auto unreachable = facio::compiler::compile(
        "int n; while (true) { break; n += 1; }"
    );
    tt::expect(bool(unreachable),
               "reachable break keeps the loop valid without counting the dead write");
    tt::expect(bool(facio::compiler::compile("while (true) { halt(); }")) &&
               bool(facio::compiler::compile("while (true) { trap(); }")),
               "terminal control effects keep a loop body valid");
    tt::expect(bool(facio::compiler::compile(
        "const bool OFF = false; int n; while (OFF) { n += 1; }")),
        "inferred false condition remains legal when source is not a literal");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"headed if semantic"> :
    jh::test::tiny_test::test_definition<"headed if semantic",
        &tests::headed_if_reaches_mid_ir> {};
template<> struct jh::test::tiny_test::test<"header symbols semantic AST"> :
    jh::test::tiny_test::test_definition<"header symbols semantic AST",
        &tests::header_symbols_bind_in_semantic_ast> {};
template<> struct jh::test::tiny_test::test<"branch and bare scopes"> :
    jh::test::tiny_test::test_definition<"branch and bare scopes",
        &tests::branch_and_bare_block_scope_identity> {};
template<> struct jh::test::tiny_test::test<"value formal permissions"> :
    jh::test::tiny_test::test_definition<"value formal permissions",
        &tests::value_formal_readonly_inference> {};
template<> struct jh::test::tiny_test::test<"for semantic"> :
    jh::test::tiny_test::test_definition<"for semantic",
        &tests::for_reaches_mid_ir> {};
template<> struct jh::test::tiny_test::test<"for control edges"> :
    jh::test::tiny_test::test_definition<"for control edges",
        &tests::for_continue_and_break> {};
template<> struct jh::test::tiny_test::test<"loop scope and into flow"> :
    jh::test::tiny_test::test_definition<"loop scope and into flow",
        &tests::loop_scopes_and_output_flow> {};
template<> struct jh::test::tiny_test::test<"for budget resume"> :
    jh::test::tiny_test::test_definition<"for budget resume",
        &tests::for_budget_resume_preserves_frame_sequence> {};
template<> struct jh::test::tiny_test::test<"scope initialization timing"> :
    jh::test::tiny_test::test_definition<"scope initialization timing",
        &tests::header_and_body_initialization_timing> {};
template<> struct jh::test::tiny_test::test<"consteval and nested headers"> :
    jh::test::tiny_test::test_definition<"consteval and nested headers",
        &tests::consteval_and_nested_headers> {};
template<> struct jh::test::tiny_test::test<"for step target"> :
    jh::test::tiny_test::test_definition<"for step target",
        &tests::step_must_write_header> {};
template<> struct jh::test::tiny_test::test<"header must read"> :
    jh::test::tiny_test::test_definition<"header must read",
        &tests::header_condition_must_read> {};
template<> struct jh::test::tiny_test::test<"loop source access"> :
    jh::test::tiny_test::test_definition<"loop source access",
        &tests::loop_body_requires_source_access> {};
template<> struct jh::test::tiny_test::session<"scope frontend composed"> :
    jh::test::tiny_test::session_definition<"scope frontend composed",
        jh::test::tiny_test::test<"header symbols semantic AST">,
        jh::test::tiny_test::test<"branch and bare scopes">,
        jh::test::tiny_test::test<"value formal permissions">,
        jh::test::tiny_test::test<"headed if semantic">,
        jh::test::tiny_test::test<"for semantic">,
        jh::test::tiny_test::test<"for control edges">,
        jh::test::tiny_test::test<"loop scope and into flow">,
        jh::test::tiny_test::test<"for budget resume">,
        jh::test::tiny_test::test<"scope initialization timing">,
        jh::test::tiny_test::test<"consteval and nested headers">,
        jh::test::tiny_test::test<"for step target">,
        jh::test::tiny_test::test<"header must read">,
        jh::test::tiny_test::test<"loop source access"> > {};
namespace tests { [[maybe_unused]] const tt::session<"scope frontend composed"> registered{}; }
