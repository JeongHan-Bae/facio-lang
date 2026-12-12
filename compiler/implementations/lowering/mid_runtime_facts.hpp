#pragma once

#include "../../domain/mid_ir/program.hpp"
#include <facio/compiler/language.hpp>

#include <jh/meta>

#include <compare>
#include <cstdint>
#include <optional>
#include <set>
#include <vector>

namespace facio::compiler::implementations {

using RootSet = std::set<domain::typed_ir::SymbolId>;

struct ValueVersion {
    domain::typed_ir::SymbolId destination;
    domain::typed_ir::SymbolId source;
    bool operator==(const ValueVersion&) const = default;
    auto operator<=>(const ValueVersion&) const = default;
};

struct OwnerEffects {
    RootSet may_read;
    RootSet may_write;
    bool may_trap = false;
    bool may_suspend = false;
    bool may_publish = false;
};

struct InstructionFacts {
    RootSet reads;
    RootSet writes;
    RootSet defines;
    std::optional<ValueVersion> copy;
    std::optional<domain::typed_ir::ProcedureId> callee;
    bool may_trap = false;
    bool may_suspend = false;
    bool may_publish = false;
};

struct BlockFacts {
    RootSet may_write;
    RootSet use_before_def;
    RootSet local_must_def;
    RootSet must_def_in;
    RootSet must_def_out;
    RootSet live_in;
    RootSet live_out;
    std::set<ValueVersion> versions_in;
    std::set<ValueVersion> versions_out;
};

struct RuntimeFacts {
    std::vector<OwnerEffects> owners;
    std::vector<BlockFacts> blocks;
    std::vector<InstructionFacts> instructions;
};

class MidRuntimeFacts {
public:
    using Result = jh::meta::expected<RuntimeFacts, CompileError>;
    [[nodiscard]] static Result analyze(
        const domain::mid_ir::Program& program) noexcept;
    // Called only after the verifier has checked structure and CFG identity.
    [[nodiscard]] static Result analyze_verified_structure(
        const domain::mid_ir::Program& program) noexcept;
};

} // namespace facio::compiler::implementations
