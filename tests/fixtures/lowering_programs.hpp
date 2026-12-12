#pragma once

#include "domain/typed_ir/program.hpp"
#include "domain/mid_ir/program.hpp"
#include "implementations/lowering/mid_control_flow.hpp"

#include <utility>

namespace subleq::tests::fixtures {
namespace h = facio::compiler::domain::typed_ir;
namespace m = facio::compiler::domain::mid_ir;

inline h::Program high_sum() {
    h::Program p;
    p.types.push_back({h::TypeKind::int32, "int", 0, 0, {}, {}});
    p.types.push_back({h::TypeKind::boolean, "bool", 0, 0, {}, {}});
    p.symbols.push_back({"answer", 0, h::SymbolKind::output, false, 0, {}});
    p.places.push_back({0, {}, 0, false, {1, 7}});
    p.values.push_back({h::Integer{"40"}, 0, h::ConstState::known, 40, {}, true, false, {10, 12}});
    p.values.push_back({h::Integer{"2"}, 0, h::ConstState::known, 2, {}, true, false, {15, 16}});
    p.values.push_back({h::Binary{h::BinaryOp::add, 0, 1}, 0,
        h::ConstState::known, 42, {}, true, false, {10, 16}});
    h::EvaluationPlan plan;
    plan.phases = {h::AssignmentPhase::locate_targets,
        h::AssignmentPhase::check_target_disjointness,
        h::AssignmentPhase::capture_old_value,
        h::AssignmentPhase::evaluate_right_values,
        h::AssignmentPhase::prepare_assigned_values,
        h::AssignmentPhase::commit_targets};
    plan.locate_targets_first = {0};
    plan.evaluate_values_second = {2};
    plan.freeze_target_paths = true;
    p.statements.push_back({h::Assign{0, h::AssignOp::replace, 2},
        h::CommitPolicy::validate_then_commit, std::move(plan), false, false, false, {1, 17}});
    p.statements.push_back({h::Intrinsic{h::IntrinsicKind::present},
        h::CommitPolicy::none, {}, false, false, true, {18, 27}});
    p.entry = {0, 1};
    return p;
}

inline m::Program mid_sum() {
    m::Program p;
    p.typed = high_sum();
    p.code = {{m::Op::execute_assignment, 0, 0, {1, 17}},
              {m::Op::present, 0, 0, {18, 27}},
              {m::Op::halt, 0, 0, {27, 27}}};
    p.code_scopes.resize(p.code.size());
    p.entry = 0;
    auto blocks = facio::compiler::implementations::MidControlFlow::derive(p);
    if (blocks) p.blocks = std::move(*blocks);
    return p;
}

} // namespace subleq::tests::fixtures
