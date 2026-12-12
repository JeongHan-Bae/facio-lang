#pragma once

#include "../op_ir/program.hpp"
#include <jh/meta>

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace facio::compiler::backends::subleq_target {

enum class OpExecutionError : std::uint8_t {
    invalid_program, division_by_zero, array_bounds, target_overlap,
    explicit_trap, out_of_memory, internal_error,
};
enum class OpExecutionState : std::uint8_t {
    halted, presented, yielded, waiting_input, budget_exhausted,
};
struct OpValue {
    backends::subleq_target::op_ir::TypeId type;
    std::int32_t scalar = 0;
    std::vector<std::pair<std::string, OpValue>> fields;
    std::vector<OpValue> elements;
};
struct OpTrapInfo {
    OpExecutionError reason;
    backends::subleq_target::op_ir::SourceSiteId site;
    domain::SourceSpan span;
};
struct OpSnapshot { std::vector<std::pair<std::string, OpValue>> outputs; };

class OpExecutor {
public:
    using LoadResult = jh::meta::expected<OpExecutor, OpExecutionError>;
    using RunResult = jh::meta::expected<OpExecutionState, OpExecutionError>;
    OpExecutor() = default;
    [[nodiscard]] static LoadResult load(backends::subleq_target::op_ir::Program&& program) noexcept;
    [[nodiscard]] RunResult run(std::uint64_t budget) noexcept;
    [[nodiscard]] jh::meta::expected<bool, OpExecutionError>
        submit_inputs(const std::vector<std::pair<backends::subleq_target::op_ir::SymbolId, OpValue>>& inputs) noexcept;
    [[nodiscard]] const std::vector<OpValue>& storage() const noexcept { return storage_; }
    [[nodiscard]] const OpSnapshot& last_snapshot() const noexcept { return snapshot_; }
    [[nodiscard]] const std::optional<OpTrapInfo>& last_trap() const noexcept { return trap_; }
    [[nodiscard]] std::uint32_t pc() const noexcept { return pc_; }

private:
    struct PathStep { std::string field; std::int32_t index = -1; bool is_index = false; };
    struct Location { backends::subleq_target::op_ir::SymbolId root; std::vector<PathStep> path; };
    struct Frame { std::uint32_t return_pc; op_ir::ProcedureId callee; };
    backends::subleq_target::op_ir::Program program_;
    std::vector<OpValue> storage_;
    std::vector<std::optional<Location>> borrowed_formals_;
    std::vector<OpValue> pending_inputs_;
    std::vector<std::optional<OpValue>> values_;
    std::vector<std::optional<Location>> places_;
    std::vector<Frame> calls_;
    OpSnapshot snapshot_;
    std::optional<OpTrapInfo> trap_;
    std::uint32_t pc_ = 0;
    std::uint64_t input_version_ = 0;
    std::uint64_t latched_version_ = 0;
    bool started_ = false;
    bool latch_on_resume_ = false;
    bool halted_ = false;
    explicit OpExecutor(backends::subleq_target::op_ir::Program&& program) : program_(std::move(program)) {}
    using Status = jh::meta::expected<bool, OpExecutionError>;
    using ValueResult = jh::meta::expected<OpValue, OpExecutionError>;
    [[nodiscard]] ValueResult zero(backends::subleq_target::op_ir::TypeId type) const;
    [[nodiscard]] ValueResult read(const Location& location) const;
    [[nodiscard]] Status write(const Location& location, OpValue value);
    [[nodiscard]] Status latch_inputs();
    [[nodiscard]] RunResult step();
    [[nodiscard]] const OpValue* get(backends::subleq_target::op_ir::ValueId id) const noexcept;
    [[nodiscard]] const Location* get(backends::subleq_target::op_ir::PlaceId id) const noexcept;
};

} // namespace facio::compiler::backends::subleq_target
