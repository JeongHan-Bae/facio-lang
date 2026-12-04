#pragma once

#include "domain/semantic_ast/program.hpp"
#include <jh/meta>

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace subleq::tests::reference {
namespace ast = facio::compiler::domain::ast;
namespace sem = facio::compiler::domain::semantic_ast;

enum class Error : std::uint8_t { invalid_program, divide_by_zero, bounds, overlap, explicit_trap, resource_error };
enum class State : std::uint8_t { halted, presented, yielded, waiting_input, budget_exhausted };
struct Value {
    facio::compiler::domain::semantic_ast::TypeId type = 0;
    std::int32_t scalar = 0;
    std::vector<std::pair<std::string, Value>> fields;
    std::vector<Value> elements;
};
struct Trap { Error reason; facio::compiler::domain::SourceSpan source; };
struct Snapshot { std::vector<std::pair<std::string, Value>> outputs; };

class SourceEvaluator {
public:
    using LoadResult = jh::meta::expected<SourceEvaluator, Error>;
    using RunResult = jh::meta::expected<State, Error>;
    SourceEvaluator() = default;
    [[nodiscard]] static LoadResult load(facio::compiler::domain::semantic_ast::Program&& source) noexcept;
    [[nodiscard]] RunResult run(std::uint64_t source_step_budget) noexcept;
    [[nodiscard]] jh::meta::expected<bool, Error>
        submit_inputs(const std::vector<std::pair<facio::compiler::domain::semantic_ast::SymbolId, Value>>& inputs) noexcept;
    [[nodiscard]] const std::vector<Value>& storage() const noexcept { return storage_; }
    [[nodiscard]] const Snapshot& last_snapshot() const noexcept { return snapshot_; }
    [[nodiscard]] const std::optional<Trap>& last_trap() const noexcept { return trap_; }

private:
    enum class ActionKind : std::uint8_t { statement, enter_block, while_check, return_marker, end_program };
    struct Action { ActionKind kind; std::uint32_t id; };
    struct PathStep { std::string field; std::int32_t index = -1; bool is_index = false; };
    struct Location { sem::SymbolId root; std::vector<PathStep> path; };
    sem::Program program_;
    std::vector<Value> storage_;
    std::vector<Value> pending_inputs_;
    std::vector<Action> actions_;
    Snapshot snapshot_;
    std::optional<Trap> trap_;
    mutable facio::compiler::domain::SourceSpan fault_source_{};
    std::uint64_t input_version_ = 0;
    std::uint64_t latched_version_ = 0;
    bool started_ = false;
    bool resume_after_present_ = false;
    bool halted_ = false;

    explicit SourceEvaluator(sem::Program&& source) : program_(std::move(source)) {}
    using ValueResult = jh::meta::expected<Value, Error>;
    using LocationResult = jh::meta::expected<Location, Error>;
    using Status = jh::meta::expected<bool, Error>;
    [[nodiscard]] ValueResult zero(sem::TypeId type) const;
    [[nodiscard]] ValueResult expression(ast::ExprId id) const;
    [[nodiscard]] LocationResult location(ast::PlaceId id) const;
    [[nodiscard]] ValueResult read(const Location& place) const;
    [[nodiscard]] Status write(const Location& place, Value value);
    [[nodiscard]] Status assign(const ast::Statement& statement);
    [[nodiscard]] Status initialize_globals();
    [[nodiscard]] Status enter_block(ast::BlockId id);
    [[nodiscard]] Status latch_inputs();
    [[nodiscard]] static bool overlaps(const Location& left, const Location& right) noexcept;
    void push_block(ast::BlockId id);
};

} // namespace subleq::tests::reference
