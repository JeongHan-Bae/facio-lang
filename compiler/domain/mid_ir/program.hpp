#pragma once

#include "../typed_ir/program.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace facio::compiler::domain::mid_ir {

enum class Op : std::uint8_t {
    enter_block, execute_assignment, check_places, call, branch_false, jump,
    return_void, return_value, missing_return,
    halt, trap, present, yield, wait_input,
};

struct Instruction {
    Op op;
    std::uint32_t operand;
    std::uint32_t target;
    SourceSpan origin;
};

static_assert(jh::pod::pod_like<Instruction>);

enum class ValueOp : std::uint8_t {
    evaluate_left, branch_false, branch_true, evaluate_right,
    normalize_boolean, jump, push_false, push_true,
};
struct ValueInstruction { ValueOp op; std::uint32_t target; };
static_assert(jh::pod::pod_like<ValueInstruction>);

struct ConstantValue {
    typed_ir::TypeId type = 0;
    std::int32_t scalar = 0;
    std::vector<std::pair<std::string, ConstantValue>> fields;
    std::vector<ConstantValue> elements;
};

enum class PlaceCheckRole : std::uint8_t { output_target, read_source };

struct PlaceCheck {
    std::vector<typed_ir::PlaceId> places;
    std::vector<SourceSpan> origins;
    PlaceCheckRole role = PlaceCheckRole::output_target;
    std::optional<std::uint32_t> argument_index;
};


using BlockId = std::uint32_t;

struct ControlEdge {
    BlockId target;
    std::vector<scope::ScopeId> exited;
    std::vector<scope::ScopeId> entered;
    bool operator==(const ControlEdge&) const = default;
};

struct BasicBlock {
    std::uint32_t begin;
    std::uint32_t end;
    std::optional<scope::ScopeId> scope;
    scope::OwnerKind owner_kind;
    std::uint32_t owner;
    std::vector<ControlEdge> successors;
    std::optional<std::uint32_t> resume_pc;
    std::optional<BlockId> call_target;
    bool operator==(const BasicBlock&) const = default;
};

// Mid IR owns the common typed graph. MidLowering adds explicit control flow
// and short-circuit value flows; both runtime and compile-time execution read it.
struct Program {
    typed_ir::Program typed;
    std::vector<std::optional<ConstantValue>> constants;
    std::vector<Instruction> code;
    std::vector<std::optional<scope::ScopeId>> code_scopes;
    std::vector<BasicBlock> blocks;
    std::vector<PlaceCheck> place_checks;
    std::vector<std::vector<ValueInstruction>> value_flows;
    std::vector<std::uint32_t> procedure_entry;
    std::vector<Instruction> consteval_code;
    std::vector<std::optional<scope::ScopeId>> consteval_code_scopes;
    std::vector<std::uint32_t> consteval_entry;
    std::uint32_t entry = 0;
};

} // namespace facio::compiler::domain::mid_ir
