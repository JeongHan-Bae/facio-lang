#pragma once

#include <facio/compiler/language.hpp>

#include <cstdint>
#include <optional>
#include <vector>

namespace facio::compiler::domain::scope {

using ScopeId = std::uint32_t;
enum class OwnerKind : std::uint8_t { entry, procedure, consteval_function };
enum class ScopeKind : std::uint8_t {
    entry, procedure, consteval_function, block, if_header, if_branch,
    while_body, for_header, for_iteration, for_body,
};

struct Initialization {
    std::uint32_t symbol;
    std::optional<std::uint32_t> extent;
    std::optional<std::uint32_t> initializer;
    SourceOrigin source;
    bool omit_default_zero;
};

struct GeneratedBinding {
    std::uint32_t formal;
    std::uint32_t place;
    ScopeId caller_scope;
    ScopeId preparation_scope;
    std::uint32_t source_call;
    std::uint32_t nested_call;
    SourceOrigin source;
};

struct Scope {
    ScopeKind kind;
    OwnerKind owner_kind;
    std::uint32_t owner;
    std::optional<ScopeId> parent;
    std::vector<ScopeId> children;
    std::optional<std::uint32_t> block;
    std::optional<std::uint32_t> statement;
    std::vector<std::uint32_t> bindings;
    std::vector<Initialization> initializations;
    SourceOrigin source;
    bool generated = false;
    std::vector<GeneratedBinding> generated_bindings;
};

} // namespace facio::compiler::domain::scope
