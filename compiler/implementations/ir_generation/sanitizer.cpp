#include "sanitizer.hpp"
#include "../graph/acyclicity.hpp"

#include <algorithm>
#include <new>
#include <unordered_map>
#include <vector>

namespace facio::compiler::implementations {

SourceTypeAcyclicity::Result
SourceTypeAcyclicity::check(const domain::ast::Program& program) noexcept {
    try {
        namespace a = domain::ast;
        std::vector<const a::StructDef*> records;
        std::unordered_map<std::string, std::uint32_t> names;
        for (const auto& item : program.globals) {
            const auto* record = std::get_if<a::StructDef>(&item);
            if (!record) continue;
            const auto id = static_cast<std::uint32_t>(records.size());
            if (!names.emplace(record->name, id).second) return true;
            records.push_back(record);
        }
        std::vector<graph::Edge> edges;
        for (std::uint32_t id = 0; id < records.size(); ++id)
            for (const auto& field : records[id]->fields)
                if (const auto found = names.find(field.type.name); found != names.end())
                    edges.push_back({id, found->second, field.type.source});
        const auto found = graph::cycles(static_cast<std::uint32_t>(records.size()), edges);
        if (found.empty()) return true;
        CompileFailure failure{CompileError::recursive_type, {}, {}};
        for (const auto& witness : found) {
            DependencyCycle cycle;
            for (const auto& step : witness.steps)
                cycle.steps.push_back({records[step.from]->name, records[step.to]->name,
                                       {step.source.begin, step.source.end}});
            if (!cycle.steps.empty()) failure.cycles.push_back(std::move(cycle));
        }
        const auto& closing = failure.cycles.front().steps.back().source;
        failure.origin = closing;
        return failure;
    } catch (const std::bad_alloc&) {
        return CompileFailure{CompileError::out_of_memory, {}, {}};
    } catch (...) {
        return CompileFailure{CompileError::internal_error, {}, {}};
    }
}

SourceCallAcyclicity::Result
SourceCallAcyclicity::check(const domain::ast::Program& program) noexcept {
    try {
        namespace a = domain::ast;
        struct Body { domain::SourceSpan source; std::uint32_t owner; };
        std::vector<std::string> names;
        std::vector<Body> bodies;
        std::unordered_map<std::string, std::uint32_t> procedures;
        std::unordered_map<std::string, std::uint32_t> functions;
        const auto procedure_count = static_cast<std::uint32_t>(program.procedures.size());
        for (const auto& procedure : program.procedures) {
            const auto id = static_cast<std::uint32_t>(names.size());
            if (procedure.body.value >= program.blocks.size() ||
                !procedures.emplace(procedure.name, id).second) return true;
            names.push_back(procedure.name);
            bodies.push_back({program.blocks[procedure.body].source, id});
        }
        for (const auto& item : program.globals) {
            const auto* function = std::get_if<a::ConstevalFunction>(&item);
            if (!function) continue;
            const auto id = static_cast<std::uint32_t>(names.size());
            if (function->body.value >= program.blocks.size() ||
                !functions.emplace(function->name, id).second) return true;
            names.push_back(function->name);
            bodies.push_back({program.blocks[function->body].source, id});
        }
        std::ranges::sort(bodies, {}, [](const Body& body) { return body.source.begin; });
        const auto owner_of = [&](domain::SourceSpan source) -> std::uint32_t {
            const auto at = std::ranges::upper_bound(bodies, source.begin, {},
                [](const Body& body) { return body.source.begin; });
            if (at == bodies.begin()) return static_cast<std::uint32_t>(names.size());
            const auto& body = *std::prev(at);
            return source.end <= body.source.end ? body.owner :
                static_cast<std::uint32_t>(names.size());
        };
        std::vector<graph::Edge> edges;
        for (const auto& statement : program.statements) {
            const auto* call = std::get_if<a::Call>(&statement.node);
            if (!call) continue;
            const auto owner = owner_of(statement.source);
            if (owner >= procedure_count) continue;
            if (const auto target = procedures.find(call->name); target != procedures.end())
                edges.push_back({owner, target->second, statement.source});
        }
        for (const auto& expression : program.expressions) {
            const auto* call = std::get_if<a::CallExpr>(&expression.node);
            if (!call) continue;
            const auto owner = owner_of(expression.source);
            if (owner >= names.size()) continue;
            if (const auto target = functions.find(call->name); target != functions.end())
                edges.push_back({owner, target->second, expression.source});
        }
        const auto found = graph::cycles(static_cast<std::uint32_t>(names.size()), edges);
        if (found.empty()) return true;
        CompileFailure failure{CompileError::recursive_call, {}, {}};
        for (const auto& witness : found) {
            DependencyCycle cycle;
            for (const auto& step : witness.steps)
                cycle.steps.push_back({names[step.from], names[step.to],
                                       {step.source.begin, step.source.end}});
            if (!cycle.steps.empty()) failure.cycles.push_back(std::move(cycle));
        }
        failure.origin = failure.cycles.front().steps.back().source;
        return failure;
    } catch (const std::bad_alloc&) {
        return CompileFailure{CompileError::out_of_memory, {}, {}};
    } catch (...) {
        return CompileFailure{CompileError::internal_error, {}, {}};
    }
}

HighIrSanitizer::TypeResult
HighIrSanitizer::validate_types(const domain::typed_ir::Program& program) noexcept {
    try {
        namespace h = domain::typed_ir;
        std::vector<graph::Edge> edges;
        for (h::TypeId id = 0; id < program.types.size(); ++id) {
            const auto& type = program.types[id];
            if (type.kind != h::TypeKind::record) continue;
            for (const auto& field : type.fields) {
                auto target = field.type;
                std::size_t layers = 0;
                while (target < program.types.size() &&
                       program.types[target].kind == h::TypeKind::array) {
                    if (++layers > program.types.size())
                        return CompileFailure{CompileError::invalid_semantic_ast, {}, {}};
                    target = program.types[target].element;
                }
                if (target >= program.types.size())
                    return CompileFailure{CompileError::invalid_semantic_ast, {}, {}};
                if (program.types[target].kind == h::TypeKind::record)
                    edges.push_back({id, target, field.source});
            }
        }
        const auto found = graph::cycles(static_cast<std::uint32_t>(program.types.size()), edges);
        if (found.empty()) return true;
        CompileFailure failure{CompileError::recursive_type, {}, {}};
        for (const auto& witness : found) {
            DependencyCycle cycle;
            for (const auto& step : witness.steps)
                cycle.steps.push_back({program.types[step.from].name,
                                       program.types[step.to].name,
                                       {step.source.begin, step.source.end}});
            failure.cycles.push_back(std::move(cycle));
        }
        failure.origin = failure.cycles.front().steps.back().source;
        return failure;
    } catch (const std::bad_alloc&) {
        return CompileFailure{CompileError::out_of_memory, {}, {}};
    } catch (...) {
        return CompileFailure{CompileError::internal_error, {}, {}};
    }
}

HighIrSanitizer::CallResult
HighIrSanitizer::validate_calls(const domain::typed_ir::Program& program) noexcept {
    try {
        namespace h = domain::typed_ir;
        enum class Kind : std::uint8_t { block, statement, place, value };
        struct Work { Kind kind; std::uint32_t id; };
        const auto procedure_count = static_cast<std::uint32_t>(program.procedures.size());
        const auto vertex_count = procedure_count +
            static_cast<std::uint32_t>(program.consteval_functions.size());
        std::vector<std::string> names;
        names.reserve(vertex_count);
        for (const auto& procedure : program.procedures) names.push_back(procedure.name);
        std::unordered_map<std::string, std::uint32_t> functions;
        for (const auto& function : program.consteval_functions) {
            const auto id = static_cast<std::uint32_t>(names.size());
            if (!functions.emplace(function.name, id).second)
                return CompileFailure{CompileError::invalid_semantic_ast, {}, {}};
            names.push_back(function.name);
        }
        std::vector<graph::Edge> edges;
        std::vector<std::uint32_t> seen_blocks(program.blocks.size());
        std::vector<std::uint32_t> seen_statements(program.statements.size());
        std::vector<std::uint32_t> seen_places(program.places.size());
        std::vector<std::uint32_t> seen_values(program.values.size());
        for (std::uint32_t owner = 0; owner < vertex_count; ++owner) {
            const auto root = owner < procedure_count
                ? program.procedures[owner].body
                : program.consteval_functions[owner - procedure_count].body;
            std::vector<Work> pending{{Kind::block, root}};
            const auto stamp = owner + 1;
            while (!pending.empty()) {
                const auto [kind, id] = pending.back();
                pending.pop_back();
                if (kind == Kind::block) {
                    if (id >= program.blocks.size())
                        return CompileFailure{CompileError::invalid_semantic_ast, {}, {}};
                    if (seen_blocks[id] == stamp) continue;
                    seen_blocks[id] = stamp;
                    const auto& block = program.blocks[id];
                    for (const auto& declaration : block.declarations) {
                        if (declaration.extent)
                            pending.push_back({Kind::value, *declaration.extent});
                        if (declaration.initializer)
                            pending.push_back({Kind::value, *declaration.initializer});
                    }
                    for (const auto statement : block.statements)
                        pending.push_back({Kind::statement, statement});
                } else if (kind == Kind::statement) {
                    if (id >= program.statements.size())
                        return CompileFailure{CompileError::invalid_semantic_ast, {}, {}};
                    if (seen_statements[id] == stamp) continue;
                    seen_statements[id] = stamp;
                    const auto& statement = program.statements[id];
                    const auto& node = statement.node;
                    if (const auto* assign = std::get_if<h::Assign>(&node)) {
                        pending.push_back({Kind::place, assign->target});
                        pending.push_back({Kind::value, assign->value});
                    } else if (const auto* parallel = std::get_if<h::ParallelAssign>(&node)) {
                        for (const auto target : parallel->targets)
                            pending.push_back({Kind::place, target});
                        for (const auto value : parallel->values)
                            pending.push_back({Kind::value, value});
                    } else if (const auto* unpack = std::get_if<h::Unpack>(&node)) {
                        for (const auto& binding : unpack->bindings)
                            pending.push_back({Kind::place, binding.target});
                        pending.push_back({Kind::value, unpack->value});
                    } else if (const auto* call = std::get_if<h::Call>(&node)) {
                        if (call->procedure >= procedure_count)
                            return CompileFailure{CompileError::invalid_semantic_ast, {}, {}};
                        edges.push_back({owner, call->procedure, statement.source});
                        for (const auto argument : call->arguments)
                            pending.push_back({Kind::value, argument});
                    } else if (const auto* branch = std::get_if<h::If>(&node)) {
                        pending.push_back({Kind::value, branch->condition});
                        pending.push_back({Kind::block, branch->then_block});
                        if (branch->else_branch)
                            pending.push_back({Kind::statement, *branch->else_branch});
                    } else if (const auto* loop = std::get_if<h::While>(&node)) {
                        pending.push_back({Kind::value, loop->condition});
                        pending.push_back({Kind::block, loop->body});
                    } else if (const auto* returned = std::get_if<h::Return>(&node)) {
                        if (returned->value) pending.push_back({Kind::value, *returned->value});
                    } else if (const auto* nested = std::get_if<h::BlockStatement>(&node)) {
                        pending.push_back({Kind::block, nested->block});
                    }
                } else if (kind == Kind::place) {
                    if (id >= program.places.size())
                        return CompileFailure{CompileError::invalid_semantic_ast, {}, {}};
                    if (seen_places[id] == stamp) continue;
                    seen_places[id] = stamp;
                    for (const auto& step : program.places[id].steps)
                        if (const auto* index = std::get_if<h::IndexStep>(&step))
                            pending.push_back({Kind::value, index->index});
                } else {
                    if (id >= program.values.size())
                        return CompileFailure{CompileError::invalid_semantic_ast, {}, {}};
                    if (seen_values[id] == stamp) continue;
                    seen_values[id] = stamp;
                    const auto& value = program.values[id];
                    const auto& node = value.node;
                    if (const auto* group = std::get_if<h::Group>(&node))
                        pending.push_back({Kind::value, group->inner});
                    else if (const auto* unary = std::get_if<h::Unary>(&node))
                        pending.push_back({Kind::value, unary->operand});
                    else if (const auto* binary = std::get_if<h::Binary>(&node)) {
                        pending.push_back({Kind::value, binary->left});
                        pending.push_back({Kind::value, binary->right});
                    } else if (const auto* field = std::get_if<h::ExtractField>(&node))
                        pending.push_back({Kind::value, field->base});
                    else if (const auto* index = std::get_if<h::CheckedIndex>(&node)) {
                        pending.push_back({Kind::value, index->base});
                        pending.push_back({Kind::value, index->index});
                    } else if (const auto* record = std::get_if<h::ConstructRecord>(&node)) {
                        for (const auto& member : record->fields)
                            pending.push_back({Kind::value, member.value});
                    } else if (const auto* array = std::get_if<h::ConstructArrayList>(&node)) {
                        for (const auto element : array->elements)
                            pending.push_back({Kind::value, element});
                    } else if (const auto* repeat = std::get_if<h::ConstructArrayRepeat>(&node)) {
                        pending.push_back({Kind::value, repeat->value});
                        pending.push_back({Kind::value, repeat->count});
                    } else if (const auto* call = std::get_if<h::ConstevalCall>(&node)) {
                        const auto target = functions.find(call->name);
                        if (target == functions.end())
                            return CompileFailure{CompileError::invalid_semantic_ast, {}, {}};
                        edges.push_back({owner, target->second, value.source});
                        for (const auto argument : call->arguments)
                            pending.push_back({Kind::value, argument});
                    }
                }
            }
        }
        const auto found = graph::cycles(vertex_count, edges);
        if (found.empty()) return true;
        CompileFailure failure{CompileError::recursive_call, {}, {}};
        for (const auto& witness : found) {
            DependencyCycle cycle;
            for (const auto& step : witness.steps)
                cycle.steps.push_back({names[step.from], names[step.to],
                                       {step.source.begin, step.source.end}});
            failure.cycles.push_back(std::move(cycle));
        }
        failure.origin = failure.cycles.front().steps.back().source;
        return failure;
    } catch (const std::bad_alloc&) {
        return CompileFailure{CompileError::out_of_memory, {}, {}};
    } catch (...) {
        return CompileFailure{CompileError::internal_error, {}, {}};
    }
}

} // namespace facio::compiler::implementations
