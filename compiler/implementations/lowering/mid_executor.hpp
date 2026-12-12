#pragma once

#include "../../domain/mid_ir/program.hpp"
#include <jh/meta>

#include <cstdint>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace facio::compiler::implementations {

enum class MidExecutionError : std::uint8_t {
    invalid_ir, division_by_zero, array_bounds, target_overlap, explicit_trap,
    fuel_exhausted, memory_exhausted, aggregate_limit_exhausted,
    call_depth_exhausted, missing_return, invalid_effect, recursive_call,
    out_of_memory, internal_error,
};
enum class MidExecutionState : std::uint8_t {
    halted, presented, yielded, waiting_input, budget_exhausted,
};

using MidValue = domain::mid_ir::ConstantValue;

struct MidSnapshot {
    std::vector<std::pair<std::string, MidValue>> outputs;
};
struct MidSourceFrame {
    std::optional<domain::typed_ir::ProcedureId> procedure;
    domain::SourceSpan call_origin;
};
struct MidTrapInfo {
    MidExecutionError reason;
    domain::SourceSpan source;
    std::optional<domain::SourceSpan> conflicting_target_a;
    std::optional<domain::SourceSpan> conflicting_target_b;
    std::vector<MidSourceFrame> call_chain;
};
struct MidConstevalFailure {
    MidExecutionError reason;
    domain::SourceSpan origin;
};
static_assert(jh::pod::pod_like<MidConstevalFailure>);
class MidConstevalResult {
public:
    MidConstevalResult(MidValue value) : state_(std::move(value)) {}
    MidConstevalResult(MidConstevalFailure error) : state_(error) {}
    [[nodiscard]] explicit operator bool() const noexcept {
        return std::holds_alternative<MidValue>(state_);
    }
    [[nodiscard]] const MidValue* operator->() const { return &std::get<MidValue>(state_); }
    [[nodiscard]] const MidValue& operator*() const { return std::get<MidValue>(state_); }
    [[nodiscard]] MidConstevalFailure error() const { return std::get<MidConstevalFailure>(state_); }
private:
    std::variant<MidValue, MidConstevalFailure> state_;
};
struct MidConstevalLimits {
    std::uint64_t fuel = 4'000'000;
    std::uint64_t temporary_cells = 4'000'000;
    std::uint64_t aggregate_cells = 1'000'000;
    std::uint32_t call_depth = 64;
};

class MidExecutor {
public:
    MidExecutor() = default; // jh::meta::expected requires a default-constructible value type.
    using LoadResult = jh::meta::expected<MidExecutor, MidExecutionError>;
    using RunResult = jh::meta::expected<MidExecutionState, MidExecutionError>;
    using CompileTimeResult = MidConstevalResult;

    [[nodiscard]] static LoadResult load(domain::mid_ir::Program&& program) noexcept;
    [[nodiscard]] static CompileTimeResult evaluate_consteval(
        const domain::mid_ir::Program& program, std::uint32_t function,
        const std::vector<MidValue>& arguments, MidConstevalLimits limits = {}) noexcept;
    [[nodiscard]] static CompileTimeResult evaluate_consteval_expression(
        const domain::mid_ir::Program& program, domain::typed_ir::ExprId expression,
        MidConstevalLimits limits = {}) noexcept;
    [[nodiscard]] RunResult run(std::uint64_t instruction_budget) noexcept;
    [[nodiscard]] jh::meta::expected<bool, MidExecutionError>
        submit_input(domain::typed_ir::SymbolId symbol, MidValue value) noexcept;
    [[nodiscard]] jh::meta::expected<bool, MidExecutionError>
        submit_inputs(const std::vector<std::pair<domain::typed_ir::SymbolId, MidValue>>& inputs) noexcept;
    [[nodiscard]] jh::meta::expected<bool, MidExecutionError> reset() noexcept;

    [[nodiscard]] const std::vector<MidValue>& storage() const noexcept { return storage_; }
    [[nodiscard]] const MidSnapshot& last_snapshot() const noexcept { return snapshot_; }
    [[nodiscard]] std::uint32_t pc() const noexcept { return pc_; }
    [[nodiscard]] std::size_t active_call_depth() const noexcept {
        return halted_ ? 0 : calls_.size();
    }
    [[nodiscard]] const std::optional<MidTrapInfo>& last_trap() const noexcept { return trap_; }

private:
    struct PathStep { std::string field; std::int32_t index = -1; bool is_index = false; };
    struct Location { domain::typed_ir::SymbolId root; std::vector<PathStep> path; };
    struct CallFrame {
        std::uint32_t return_pc;
        domain::typed_ir::ProcedureId callee;
        domain::SourceSpan call_origin;
    };
    enum class StepOutcome : std::uint8_t {
        running, halted, presented, yielded, waiting_input, returned_value,
    };

    domain::mid_ir::Program program_;
    std::vector<MidValue> storage_;
    std::vector<std::optional<Location>> borrowed_formals_;
    std::vector<MidValue> pending_inputs_;
    std::vector<CallFrame> calls_;
    std::vector<std::uint32_t> consteval_calls_;
    MidSnapshot snapshot_;
    std::uint32_t pc_ = 0;
    std::uint64_t input_version_ = 0;
    std::uint64_t consumed_input_version_ = 0;
    bool halted_ = false;
    bool started_ = false;
    bool latch_on_resume_ = false;
    std::optional<MidTrapInfo> trap_;
    std::optional<MidValue> consteval_return_;
    MidConstevalLimits consteval_limits_{};
    std::uint64_t consteval_fuel_ = 0;
    std::uint64_t consteval_symbol_cells_ = 0;
    std::uint64_t consteval_active_value_cells_ = 0;
    std::vector<std::uint64_t> type_cells_;
    bool consteval_mode_ = false;
    mutable domain::SourceSpan fault_origin_{};
    std::optional<domain::SourceSpan> fault_target_a_;
    std::optional<domain::SourceSpan> fault_target_b_;

    explicit MidExecutor(domain::mid_ir::Program&& program) : program_(std::move(program)) {}
    using ValueResult = jh::meta::expected<MidValue, MidExecutionError>;
    using LocationResult = jh::meta::expected<Location, MidExecutionError>;
    using Status = jh::meta::expected<bool, MidExecutionError>;
    [[nodiscard]] ValueResult zero(domain::typed_ir::TypeId type) const;
    [[nodiscard]] ValueResult value(domain::typed_ir::ExprId id);
    [[nodiscard]] ValueResult logical_value(domain::typed_ir::ExprId id,
                                            const domain::typed_ir::Binary& binary);
    [[nodiscard]] LocationResult locate(domain::typed_ir::PlaceId id);
    [[nodiscard]] const MidValue* at(const Location& location) const;
    [[nodiscard]] ValueResult read(const Location& location) const;
    [[nodiscard]] Status write(const Location& location, MidValue value);
    [[nodiscard]] Status execute_assignment(domain::typed_ir::StmtId id);
    [[nodiscard]] Status check_places(std::uint32_t id, domain::SourceSpan origin);
    [[nodiscard]] Status enter_block(domain::typed_ir::BlockId id,
                                     std::optional<domain::scope::ScopeId> scope);
    [[nodiscard]] Status initialize_globals();
    [[nodiscard]] Status latch_inputs();
    [[nodiscard]] RunResult run_once(std::uint64_t instruction_budget) noexcept;
    [[nodiscard]] jh::meta::expected<StepOutcome, MidExecutionError> execute_one();
    [[nodiscard]] ValueResult invoke_consteval(std::uint32_t function,
                                               const std::vector<MidValue>& arguments);
    [[nodiscard]] static CompileTimeResult evaluate_entry(
        const domain::mid_ir::Program& program, std::optional<std::uint32_t> function,
        std::optional<domain::typed_ir::ExprId> expression,
        const std::vector<MidValue>& arguments, MidConstevalLimits limits) noexcept;
    [[nodiscard]] static bool overlaps(const Location& left, const Location& right) noexcept;
};

} // namespace facio::compiler::implementations
