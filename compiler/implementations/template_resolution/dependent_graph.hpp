#pragma once

#include "../../domain/ast/program.hpp"
#include <facio/compiler/language.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace facio::compiler::implementations {

// Private source obligations only. No value operations or evaluation live here.
struct DependentGraph {
    enum class Kind : std::uint8_t { record, procedure, function };
    enum class UseKind : std::uint8_t { type, constructor, procedure_call, function_call };
    enum class NodeKind : std::uint8_t { candidate, use };

    struct Candidate {
        std::uint32_t declaration;
        Kind kind;
        std::string name;
        std::uint32_t arity;
        std::optional<domain::ast::ExprId> predicate;
        domain::SourceSpan head;
        std::vector<domain::SourceSpan> signature_types;
        std::vector<domain::ast::ParameterMode> parameter_modes;
    };
    struct Use {
        UseKind kind;
        std::string name;
        std::vector<domain::ast::ExprId> arguments;
        std::vector<std::uint32_t> candidates;
        domain::SourceSpan source;
        std::optional<domain::ast::ExprId> expression;
    };
    struct Projection {
        std::optional<domain::ast::ExprId> base_expression;
        std::optional<domain::ast::PlaceId> base_place;
        std::string field;
        domain::SourceSpan source;
    };
    struct Edge {
        NodeKind from_kind;
        std::uint32_t from;
        NodeKind to_kind;
        std::uint32_t to;
        domain::SourceSpan source;
    };

    std::vector<Candidate> candidates;
    std::vector<Use> uses;
    std::vector<Projection> projections;
    std::vector<Edge> edges;
};

class DependentGraphCollector {
public:
    using Result = CompileOutcome<DependentGraph>;
    [[nodiscard]] static Result collect(const domain::ast::Program& source) noexcept;
};

} // namespace facio::compiler::implementations
