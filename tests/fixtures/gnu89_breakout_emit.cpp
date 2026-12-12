// Test and verification fixture: emit paired Mid IR dumps and GNU89 artifacts.
#include <facio/compiler/compiler.hpp>

#include "backends/gnu89/pipeline.hpp"
#include "backends/gnu89/writer/ostream_writer.hpp"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <variant>

namespace {
namespace c = facio::compiler;
namespace h = c::domain::typed_ir;
namespace m = c::domain::mid_ir;
namespace g = c::backends::gnu89_target;

void dump(const m::Program& program, const g::FrameLayout& layout,
          std::ostream& output) {
    std::size_t aggregate_values = 0;
    std::size_t whole_aggregate_reads = 0;
    std::size_t projected_reads = 0;
    std::size_t scalar_constants = 0;
    for (const auto& value : program.typed.values) {
        const auto kind = program.typed.types[value.type].kind;
        aggregate_values += kind == h::TypeKind::array || kind == h::TypeKind::record;
        if (const auto* read = std::get_if<h::Read>(&value.node)) {
            const auto root_kind = program.typed.types[
                program.typed.symbols[read->symbol].type].kind;
            whole_aggregate_reads += root_kind == h::TypeKind::array ||
                root_kind == h::TypeKind::record;
        }
        projected_reads += std::holds_alternative<h::ProjectedRead>(value.node);
        scalar_constants += std::holds_alternative<h::MaterializedScalar>(value.node);
    }
    output << "values=" << program.typed.values.size()
           << " aggregate_values=" << aggregate_values
           << " whole_aggregate_reads=" << whole_aggregate_reads
           << " projected_reads=" << projected_reads
           << " materialized_scalars=" << scalar_constants
           << " scratch_cells=" << layout.scratch_cells
           << " state_cells=" << layout.total_state_cells << '\n';
    output << "symbols:\n";
    for (std::size_t id = 0; id < program.typed.symbols.size(); ++id) {
        const auto& symbol = program.typed.symbols[id];
        output << "  $" << id << ' ' << symbol.name << " type=" << symbol.type
               << " kind=" << static_cast<int>(symbol.kind);
        if (id < program.constants.size() && program.constants[id]) {
            const auto& constant = *program.constants[id];
            output << " materialized_elements=" << constant.elements.size();
            if (!constant.elements.empty())
                output << " first=" << constant.elements.front().scalar
                       << " last=" << constant.elements.back().scalar;
        }
        output << '\n';
    }
    output << "values:\n";
    for (std::size_t id = 0; id < program.typed.values.size(); ++id) {
        const auto& value = program.typed.values[id];
        output << "  %" << id << " type=" << value.type << " origin="
               << value.source.begin << ':' << value.source.end << ' ';
        const auto& node = value.node;
        if (const auto* read = std::get_if<h::Read>(&node))
            output << "Read($" << read->symbol << ')';
        else if (const auto* field = std::get_if<h::ExtractField>(&node))
            output << "ExtractField(%" << field->base << ", " << field->name << ')';
        else if (const auto* index = std::get_if<h::CheckedIndex>(&node))
            output << "CheckedIndex(%" << index->base << ", %" << index->index << ')';
        else if (const auto* projection = std::get_if<h::ProjectedRead>(&node)) {
            output << "ProjectedRead($" << projection->root;
            for (const auto& step : projection->steps) {
                if (const auto* field = std::get_if<h::FieldStep>(&step))
                    output << '.' << field->name;
                else output << "[%" << std::get<h::IndexStep>(step).index << ']';
            }
            output << ')';
        } else if (const auto* literal =
                       std::get_if<h::MaterializedScalar>(&node))
            output << "MaterializedScalar(" << literal->value << ')';
        else if (const auto* group = std::get_if<h::Group>(&node))
            output << "Group(%" << group->inner << ')';
        else if (const auto* unary = std::get_if<h::Unary>(&node))
            output << "Unary(%" << unary->operand << ')';
        else if (const auto* binary = std::get_if<h::Binary>(&node))
            output << "Binary(%" << binary->left << ", %" << binary->right << ')';
        else if (const auto* record = std::get_if<h::ConstructRecord>(&node))
            output << "ConstructRecord(fields=" << record->fields.size() << ')';
        else if (const auto* list = std::get_if<h::ConstructArrayList>(&node))
            output << "ConstructArrayList(elements=" << list->elements.size() << ')';
        else if (const auto* repeat = std::get_if<h::ConstructArrayRepeat>(&node))
            output << "ConstructArrayRepeat(%" << repeat->value << ", %"
                   << repeat->count << ')';
        else if (const auto* integer = std::get_if<h::Integer>(&node))
            output << "Integer(" << integer->digits << ')';
        else if (const auto* boolean = std::get_if<h::Boolean>(&node))
            output << "Boolean(" << boolean->value << ')';
        else output << "Other";
        output << '\n';
    }
    output << "instructions:\n";
    for (std::size_t pc = 0; pc < program.code.size(); ++pc) {
        const auto& instruction = program.code[pc];
        output << "  @" << pc << " op=" << static_cast<int>(instruction.op)
               << " operand=" << instruction.operand
               << " target=" << instruction.target
               << " origin=" << instruction.origin.begin << ':'
               << instruction.origin.end << '\n';
    }
}

bool emit_one(std::string_view source,
              const char* c_path, const char* dump_path) {
    auto program = c::compile(source);
    if (!program) {
        std::cerr << c::compile_error_name(program.error().code) << '\n';
        return false;
    }
    auto artifact = g::Pipeline{}.generate(*program);
    if (!artifact) {
        std::cerr << c::compile_error_name(artifact.error()) << '\n';
        return false;
    }
    std::ofstream c_output(c_path);
    std::ofstream ir_output(dump_path);
    if (!c_output || !ir_output) return false;
    dump(*program, artifact->layout, ir_output);
    return bool(g::OstreamWriter::write(*artifact, c_output)) &&
        c_output.good() && ir_output.good();
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 4) return 2;
    std::ifstream input(argv[1]);
    if (!input) return 1;
    const std::string source{std::istreambuf_iterator<char>{input}, {}};
    if (input.bad()) return 1;
    return emit_one(source, argv[2], argv[3]) ? 0 : 1;
}
