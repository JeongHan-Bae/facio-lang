#include "scope_graph.hpp"

#include <cstdint>
#include <limits>
#include <new>
#include <optional>
#include <ranges>
#include <stack>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace facio::compiler::implementations {
namespace {
namespace a = domain::ast;
namespace s = domain::semantic_ast;
namespace sc = domain::scope;
template<class T> using Result = jh::meta::expected<T, CompileError>;
template<class T> Result<T> fail(CompileError code) { return jh::meta::unexpected{code}; }

class Builder {
public:
    explicit Builder(s::Program& program) : program_(program) {}

    Result<bool> run() {
        program_.scopes.clear();
        program_.block_scopes.assign(program_.syntax.blocks.size(), std::nullopt);
        program_.statement_scopes.assign(program_.syntax.statements.size(), std::nullopt);
        program_.statement_header_scopes.assign(program_.syntax.statements.size(), std::nullopt);
        program_.statement_iteration_scopes.assign(program_.syntax.statements.size(), std::nullopt);
        auto entry = add_scope(sc::ScopeKind::entry, sc::OwnerKind::entry, 0,
                               std::nullopt, std::nullopt, std::nullopt, {});
        if (!entry) return fail<bool>(entry.error());
        for (const auto symbol : program_.global_symbols)
            if (symbol) program_.scopes[*entry].bindings.push_back(*symbol);
        for (const auto stmt : program_.syntax.entry | std::views::reverse)
            pending_.push({ItemKind::statement, stmt.value, *entry,
                sc::ScopeKind::block, sc::OwnerKind::entry, 0});
        auto walked = walk();
        if (!walked) return walked;
        for (std::uint32_t id = 0; id < program_.procedures.size(); ++id) {
            const auto& procedure = program_.procedures[id];
            pending_.push({ItemKind::block, procedure.body.value, 0,
                sc::ScopeKind::procedure, sc::OwnerKind::procedure, id});
            walked = walk();
            if (!walked) return walked;
            auto root_scope = program_.block_scopes[procedure.body.value];
            if (!root_scope) return fail<bool>(CompileError::invalid_semantic_ast);
            auto& bindings = program_.scopes[*root_scope].bindings;
            bindings.insert(bindings.begin(), procedure.parameter_symbols.begin(),
                            procedure.parameter_symbols.end());
        }
        for (std::uint32_t id = 0; id < program_.consteval_functions.size(); ++id) {
            const auto& function = program_.consteval_functions[id];
            pending_.push({ItemKind::block, function.body.value, 0,
                sc::ScopeKind::consteval_function, sc::OwnerKind::consteval_function, id});
            walked = walk();
            if (!walked) return walked;
            auto root_scope = program_.block_scopes[function.body.value];
            if (!root_scope) return fail<bool>(CompileError::invalid_semantic_ast);
            auto& bindings = program_.scopes[*root_scope].bindings;
            bindings.insert(bindings.begin(), function.parameter_symbols.begin(),
                            function.parameter_symbols.end());
        }
        return true;
    }

private:
    enum class ItemKind : std::uint8_t { block, statement };
    struct Item {
        ItemKind kind;
        std::uint32_t id;
        sc::ScopeId parent;
        sc::ScopeKind role;
        sc::OwnerKind owner_kind;
        std::uint32_t owner;
    };
    s::Program& program_;
    std::stack<Item, std::vector<Item>> pending_;

    Result<sc::ScopeId> add_scope(sc::ScopeKind kind, sc::OwnerKind owner_kind,
                                  std::uint32_t owner,
                                  std::optional<sc::ScopeId> parent,
                                  std::optional<std::uint32_t> block,
                                  std::optional<std::uint32_t> statement,
                                  domain::SourceSpan source) {
        if (program_.scopes.size() >= std::numeric_limits<sc::ScopeId>::max())
            return fail<sc::ScopeId>(CompileError::program_too_large);
        if (parent && *parent >= program_.scopes.size())
            return fail<sc::ScopeId>(CompileError::invalid_semantic_ast);
        const auto id = static_cast<sc::ScopeId>(program_.scopes.size());
        program_.scopes.push_back({kind, owner_kind, owner, parent, {}, block,
                                   statement, {}, {}, source});
        if (parent) program_.scopes[*parent].children.push_back(id);
        return id;
    }

    Result<bool> add_header(sc::ScopeId scope, a::StmtId id,
                            const a::VariableDecl& declaration) {
        if (id.value >= program_.statement_header_symbols.size() ||
            !program_.statement_header_symbols[id])
            return fail<bool>(CompileError::invalid_semantic_ast);
        const auto symbol = *program_.statement_header_symbols[id];
        program_.scopes[scope].bindings.push_back(symbol);
        program_.scopes[scope].initializations.push_back({symbol,
            declaration.extent ? std::optional<std::uint32_t>{declaration.extent->value} : std::nullopt,
            declaration.initializer ? std::optional<std::uint32_t>{declaration.initializer->value} : std::nullopt,
            declaration.source, false});
        program_.statement_header_scopes[id] = scope;
        return true;
    }

    Result<bool> walk() {
        while (!pending_.empty()) {
            const auto item = pending_.top();
            pending_.pop();
            if (item.kind == ItemKind::block) {
                if (item.id >= program_.syntax.blocks.size() ||
                    item.id >= program_.block_symbols.size() ||
                    program_.block_scopes[item.id])
                    return fail<bool>(CompileError::invalid_semantic_ast);
                const auto& block = program_.syntax.blocks[item.id];
                const auto parent = item.role == sc::ScopeKind::procedure ||
                    item.role == sc::ScopeKind::consteval_function
                    ? std::nullopt : std::optional<sc::ScopeId>{item.parent};
                auto created = add_scope(item.role, item.owner_kind, item.owner,
                    parent, item.id, std::nullopt, block.source);
                if (!created) return fail<bool>(created.error());
                program_.block_scopes[item.id] = *created;
                if (block.declarations.size() != program_.block_symbols[item.id].size())
                    return fail<bool>(CompileError::invalid_semantic_ast);
                for (std::size_t index = 0; index < block.declarations.size(); ++index) {
                    const auto symbol = program_.block_symbols[item.id][index];
                    program_.scopes[*created].bindings.push_back(symbol);
                    const auto& declaration = block.declarations[index];
                    std::visit([&](const auto& value) {
                        std::optional<std::uint32_t> extent;
                        std::optional<std::uint32_t> initializer;
                        if (value.extent) extent = value.extent->value;
                        if constexpr (std::is_same_v<std::decay_t<decltype(value)>,
                                                     a::VariableDecl>) {
                            if (value.initializer) initializer = value.initializer->value;
                        } else initializer = value.value.value;
                        program_.scopes[*created].initializations.push_back(
                            {symbol, extent, initializer, value.source, false});
                    }, declaration);
                }
                for (const auto stmt : block.statements | std::views::reverse)
                    pending_.push({ItemKind::statement, stmt.value, *created,
                        sc::ScopeKind::block, item.owner_kind, item.owner});
                continue;
            }
            if (item.id >= program_.syntax.statements.size() ||
                program_.statement_scopes[item.id])
                return fail<bool>(CompileError::invalid_semantic_ast);
            const auto id = a::StmtId{item.id};
            program_.statement_scopes[item.id] = item.parent;
            const auto& statement = program_.syntax.statements[id];
            if (const auto* branch = std::get_if<a::If>(&statement.node)) {
                auto branch_parent = item.parent;
                if (branch->header) {
                    auto header = add_scope(sc::ScopeKind::if_header, item.owner_kind,
                        item.owner, item.parent, std::nullopt, item.id,
                        branch->header->source);
                    if (!header) return fail<bool>(header.error());
                    auto bound = add_header(*header, id, *branch->header);
                    if (!bound) return bound;
                    branch_parent = *header;
                }
                if (branch->else_branch) {
                    const auto alternative = *branch->else_branch;
                    if (alternative.value >= program_.syntax.statements.size())
                        return fail<bool>(CompileError::invalid_semantic_ast);
                    if (const auto* else_block = std::get_if<a::BlockStatement>(
                            &program_.syntax.statements[alternative].node)) {
                        program_.statement_scopes[alternative] = branch_parent;
                        pending_.push({ItemKind::block, else_block->block.value, branch_parent,
                            sc::ScopeKind::if_branch, item.owner_kind, item.owner});
                    } else pending_.push({ItemKind::statement, alternative.value, branch_parent,
                        sc::ScopeKind::block, item.owner_kind, item.owner});
                }
                pending_.push({ItemKind::block, branch->then_block.value, branch_parent,
                    sc::ScopeKind::if_branch, item.owner_kind, item.owner});
            } else if (const auto* loop = std::get_if<a::While>(&statement.node)) {
                pending_.push({ItemKind::block, loop->body.value, item.parent,
                    sc::ScopeKind::while_body, item.owner_kind, item.owner});
            } else if (const auto* loop = std::get_if<a::For>(&statement.node)) {
                auto header = add_scope(sc::ScopeKind::for_header, item.owner_kind,
                    item.owner, item.parent, std::nullopt, item.id, loop->header.source);
                if (!header) return fail<bool>(header.error());
                auto bound = add_header(*header, id, loop->header);
                if (!bound) return bound;
                auto iteration = add_scope(sc::ScopeKind::for_iteration,
                    item.owner_kind, item.owner, *header, std::nullopt, item.id,
                    statement.source);
                if (!iteration) return fail<bool>(iteration.error());
                program_.statement_iteration_scopes[id] = *iteration;
                pending_.push({ItemKind::statement, loop->step.value, *iteration,
                    sc::ScopeKind::block, item.owner_kind, item.owner});
                pending_.push({ItemKind::block, loop->body.value, *iteration,
                    sc::ScopeKind::for_body, item.owner_kind, item.owner});
            } else if (const auto* nested = std::get_if<a::BlockStatement>(&statement.node)) {
                pending_.push({ItemKind::block, nested->block.value, item.parent,
                    sc::ScopeKind::block, item.owner_kind, item.owner});
            }
        }
        return true;
    }
};
} // namespace

jh::meta::expected<bool, CompileError> ScopeGraph::populate(s::Program& program) noexcept {
    try {
        return Builder{program}.run();
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

} // namespace facio::compiler::implementations
