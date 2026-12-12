#pragma once
#include <jh/test/tiny_test/tiny_test.hpp>
#include <facio/compiler/compiler.hpp>
#include "implementations/lowering/mid_executor.hpp"
#include "implementations/lowering/mid_verifier.hpp"
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <variant>
#include <vector>

namespace tests::fixture {
namespace tt = jh::test::tiny_test;
namespace h = facio::compiler::domain::typed_ir;
namespace m = facio::compiler::domain::mid_ir;
struct Observations {
    bool store_x = false;
    bool folded_six = false;
    bool divrem = false;
    bool projection = false;
    bool borrow = false;
    bool snapshot = false;
    bool record_preparation = false;
};

[[nodiscard]] std::optional<Observations> inspect(std::string_view name, const std::filesystem::path& root) {
    const auto path = root /
        (std::string{name} + ".facio");
    std::ifstream input(path);
    tt::expect(bool(input), std::string{name} + " fixture opens");
    if (!input) return std::nullopt;
    const std::string source{std::istreambuf_iterator<char>{input}, {}};
    const auto program = facio::compiler::compile(source);
    tt::expect(bool(program), std::string{name} + " compiles");
    if (!program) return std::nullopt;
    const auto& typed = program->typed;
    Observations result;
    for (const auto& value : typed.values) {
        if (const auto* binary = std::get_if<h::Binary>(&value.node))
            result.divrem |= binary->op == h::BinaryOp::divide ||
                             binary->op == h::BinaryOp::modulo;
        result.projection |= std::holds_alternative<h::ProjectedRead>(value.node) ||
                             std::holds_alternative<h::CheckedIndex>(value.node);
    }
    for (const auto& operation : program->code) {
        if (operation.op == m::Op::execute_assignment) {
            const auto* assign = std::get_if<h::Assign>(
                &typed.statements[operation.operand].node);
            if (!assign) continue;
            const auto& root = typed.symbols[typed.places[assign->target].root];
            result.store_x |= root.name == "x";
            result.record_preparation |= root.generated_preparation &&
                typed.types[root.type].kind == h::TypeKind::record;
            if (root.name == "r") {
                const auto& value = typed.values[assign->value];
                result.folded_six |= value.constant_state == h::ConstState::known &&
                    value.known_value == 6 && !value.may_trap;
            }
        } else if (operation.op == m::Op::call) {
            const auto* call = std::get_if<h::Call>(
                &typed.statements[operation.operand].node);
            if (!call) continue;
            const auto& procedure = typed.procedures[call->procedure];
            if (name == "pass-through" && procedure.name != "sink") continue;
            for (std::size_t index = 0; index < call->bindings.size(); ++index) {
                const auto formal = procedure.parameters[index];
                if (typed.types[typed.symbols[formal].type].kind != h::TypeKind::record)
                    continue;
                result.borrow |= std::holds_alternative<h::BorrowArgument>(
                    call->bindings[index]);
                result.snapshot |= std::holds_alternative<h::SnapshotArgument>(
                    call->bindings[index]);
            }
        }
    }
    return result;
}

[[nodiscard]] facio::compiler::CompileResult compile_case(std::string_view name, const std::filesystem::path& root) {
    const auto path = root /
        (std::string{name} + ".facio");
    std::ifstream input(path, std::ios::binary);
    if (!input) return facio::compiler::CompileFailure{
        facio::compiler::CompileError::internal_error, {}};
    const std::string source{std::istreambuf_iterator<char>{input}, {}};
    return facio::compiler::compile(source);
}

} // namespace tests::fixture
