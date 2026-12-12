#include "c_codegen.hpp"

#include "../../../implementations/lowering/mid_verifier.hpp"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <limits>
#include <new>
#include <optional>
#include <ranges>
#include <sstream>
#include <stack>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace facio::compiler::backends::gnu89_target {
namespace {
namespace h = domain::typed_ir;
namespace m = domain::mid_ir;
namespace sc = domain::scope;
enum class FaultReason : std::uint32_t {
    explicit_trap = 1, array_bounds = 2, target_overlap = 3,
    division_by_zero = 4,
};

template<class T>
jh::meta::expected<T, CompileError> fail(CompileError error) {
    return jh::meta::unexpected{error};
}

class Emitter {
public:
    Emitter(const m::Program& program, FrameLayout&& layout)
        : program_(program), layout_(std::move(layout)) {}

    jh::meta::expected<Artifact, CompileError> run() {
        auto verified = implementations::MidVerifier::verify_final_export(program_);
        if (!verified) return fail<Artifact>(verified.error());
        value_offsets_.reserve(program_.typed.values.size());
        auto offset = layout_.scratch_start;
        for (const auto& value : program_.typed.values) {
            value_offsets_.push_back(offset);
            offset += layout_.type_cells[value.type];
        }
        emit_declarations();
        auto api = emit_api();
        if (!api) return fail<Artifact>(api.error());
        auto body = emit_run();
        if (!body) return fail<Artifact>(body.error());
        out_ << "#endif /* FACIO_DECLARATIONS_ONLY */\n";
        return Artifact{out_.str(), std::move(layout_)};
    }

private:
    const m::Program& program_;
    FrameLayout layout_;
    std::vector<std::uint64_t> value_offsets_;
    std::ostringstream out_;
    std::uint32_t label_number_ = 0;
    struct ResumeSite { std::uint64_t pc; std::uint32_t label; };
    std::vector<ResumeSite> run_resume_sites_;
    static constexpr std::uint64_t unroll_threshold = 16;

    [[nodiscard]] static std::string number(std::uint64_t value) {
        return std::to_string(value) + "U";
    }

    [[nodiscard]] std::string cell(std::uint64_t offset) const {
        return "s->cells[" + number(offset) + "]";
    }

    [[nodiscard]] std::string value_cell(h::ExprId id) const {
        return cell(value_offsets_[id]);
    }

    [[nodiscard]] std::string place_cell(h::PlaceId id) const {
        return cell(layout_.place_start + id);
    }

    [[nodiscard]] std::string located_cell(h::PlaceId id) const {
        return "s->cells[" + place_cell(id) + "]";
    }

    [[nodiscard]] static std::string indexed_cell(
        const std::string& base, const std::string& index) {
        return "s->cells[(" + base + ") + (" + index + ")]";
    }

    void emit_run_copy(const std::string& destination,
                       const std::string& source, std::uint64_t width) {
        if (width <= unroll_threshold) {
            for (std::uint64_t index = 0; index < width; ++index)
                out_ << "    " << indexed_cell(destination, number(index)) <<
                    " = " << indexed_cell(source, number(index)) << ";\n";
            return;
        }
        const auto label = label_number_++;
        const auto resume = static_cast<std::uint64_t>(program_.code.size()) +
            run_resume_sites_.size();
        run_resume_sites_.push_back({resume, label});
        const auto progress = cell(layout_.transfer_start);
        const auto saved_source = cell(layout_.transfer_start + 1);
        const auto saved_destination = cell(layout_.transfer_start + 2);
        const auto saved_pc = cell(layout_.transfer_start + 3);
        const auto pc = cell(layout_.control_start);
        out_ << "    " << progress << " = 0U;\n"
             << "    " << saved_source << " = " << source << ";\n"
             << "    " << saved_destination << " = " << destination << ";\n"
             << "    " << saved_pc << " = " << pc << ";\n"
             << "    " << pc << " = " << number(resume) << ";\n"
             << "    goto dispatch;\n"
             << "L_transfer_" << label << ":\n"
             << "    " << indexed_cell(saved_destination, progress) <<
                " = " << indexed_cell(saved_source, progress) << ";\n"
             << "    " << progress << " += 1U;\n"
             << "    if (" << progress << " >= " << number(width) <<
                ") goto L_transfer_" << label << "_done;\n"
             << "    goto dispatch;\n"
             << "L_transfer_" << label << "_done:\n"
             << "    " << pc << " = " << saved_pc << ";\n";
    }

    void emit_run_zero(const std::string& destination,
                       std::uint64_t width) {
        if (width <= unroll_threshold) {
            for (std::uint64_t index = 0; index < width; ++index)
                out_ << "    " << indexed_cell(destination, number(index)) <<
                    " = 0U;\n";
            return;
        }
        const auto label = label_number_++;
        const auto resume = static_cast<std::uint64_t>(program_.code.size()) +
            run_resume_sites_.size();
        run_resume_sites_.push_back({resume, label});
        const auto progress = cell(layout_.transfer_start);
        const auto saved_destination = cell(layout_.transfer_start + 2);
        const auto saved_pc = cell(layout_.transfer_start + 3);
        const auto pc = cell(layout_.control_start);
        out_ << "    " << progress << " = 0U;\n"
             << "    " << saved_destination << " = " << destination << ";\n"
             << "    " << saved_pc << " = " << pc << ";\n"
             << "    " << pc << " = " << number(resume) << ";\n"
             << "    goto dispatch;\n"
             << "L_transfer_" << label << ":\n"
             << "    " << indexed_cell(saved_destination, progress) <<
                " = 0U;\n"
             << "    " << progress << " += 1U;\n"
             << "    if (" << progress << " >= " << number(width) <<
                ") goto L_transfer_" << label << "_done;\n"
             << "    goto dispatch;\n"
             << "L_transfer_" << label << "_done:\n"
             << "    " << pc << " = " << saved_pc << ";\n";
    }

    void copy_words(std::uint64_t destination, std::uint64_t source,
                    std::uint64_t width) {
        emit_run_copy(number(destination), number(source), width);
    }

    [[nodiscard]] static std::string transfer_element(
        const std::string& base, const std::string& index,
        bool external) {
        return external ? "(" + base + ")[" + index + "]" :
            indexed_cell(base, index);
    }

    void emit_sync_copy(const std::string& destination,
                        const std::string& source, std::uint64_t width,
                        bool destination_external = false,
                        bool source_external = false) {
        if (width <= unroll_threshold) {
            for (std::uint64_t index = 0; index < width; ++index)
                out_ << "    " << transfer_element(destination, number(index),
                    destination_external) << " = " <<
                    transfer_element(source, number(index), source_external) <<
                    ";\n";
            return;
        }
        const auto label = label_number_++;
        out_ << "    transfer_index = 0U;\n"
             << "L_transfer_" << label << "_test:\n"
             << "    if (transfer_index >= " << number(width) <<
                ") goto L_transfer_" << label << "_done;\n"
             << "    " << transfer_element(destination, "transfer_index",
                    destination_external) << " = " <<
                    transfer_element(source, "transfer_index", source_external) <<
                    ";\n"
             << "    transfer_index += 1U;\n"
             << "    goto L_transfer_" << label << "_test;\n"
             << "L_transfer_" << label << "_done:\n";
    }

    void emit_sync_zero(const std::string& destination,
                        std::uint64_t width) {
        if (width <= unroll_threshold) {
            for (std::uint64_t index = 0; index < width; ++index)
                out_ << "    " << indexed_cell(destination, number(index)) <<
                    " = 0U;\n";
            return;
        }
        const auto label = label_number_++;
        out_ << "    transfer_index = 0U;\n"
             << "L_transfer_" << label << "_test:\n"
             << "    if (transfer_index >= " << number(width) <<
                ") goto L_transfer_" << label << "_done;\n"
             << "    " << indexed_cell(destination, "transfer_index") <<
                " = 0U;\n"
             << "    transfer_index += 1U;\n"
             << "    goto L_transfer_" << label << "_test;\n"
             << "L_transfer_" << label << "_done:\n";
    }

    [[nodiscard]] std::optional<std::uint64_t> field_offset(
        h::TypeId record, std::string_view name) const {
        if (record >= program_.typed.types.size() ||
            program_.typed.types[record].kind != h::TypeKind::record)
            return std::nullopt;
        std::uint64_t offset = 0;
        for (const auto& field : program_.typed.types[record].fields) {
            if (field.name == name) return offset;
            offset += layout_.type_cells[field.type];
        }
        return std::nullopt;
    }

    [[nodiscard]] std::optional<std::uint64_t>
    slot(h::SymbolId symbol, sc::ScopeId scope) const {
        for (const auto& global : layout_.global_slots)
            if (global.symbol == symbol) return global.offset;
        while (scope < program_.typed.scopes.size()) {
            for (const auto& local : layout_.slots)
                if (local.scope == scope && local.symbol == symbol) {
                    const auto& owner_scope = program_.typed.scopes[scope];
                    const auto owner = owner_scope.owner_kind == sc::OwnerKind::entry
                        ? 0u : owner_scope.owner + 1;
                    if (owner >= layout_.owners.size()) return std::nullopt;
                    return layout_.work_start + layout_.owners[owner].base +
                        local.offset;
                }
            const auto parent = program_.typed.scopes[scope].parent;
            if (!parent) break;
            scope = *parent;
        }
        return std::nullopt;
    }

    [[nodiscard]] std::optional<std::uint64_t>
    read_slot(h::SymbolId symbol, sc::ScopeId scope) const {
        if (const auto owned = slot(symbol, scope)) return owned;
        const auto& current = program_.typed.scopes[scope];
        for (const auto& clone : program_.typed.scopes)
            for (const auto& binding : clone.generated_bindings) {
                const auto& preparation =
                    program_.typed.scopes[binding.preparation_scope];
                if (current.owner_kind == preparation.owner_kind &&
                    current.owner == preparation.owner) {
                    if (const auto caller = slot(symbol, binding.caller_scope))
                        return caller;
                }
                if (current.owner_kind == clone.owner_kind &&
                    current.owner == clone.owner) {
                    if (const auto prepared =
                            slot(symbol, binding.preparation_scope))
                        return prepared;
                }
            }
        return std::nullopt;
    }

    [[nodiscard]] std::optional<std::uint64_t>
    binding_slot(h::SymbolId symbol) const {
        if (symbol >= layout_.formal_binding_slots.size()) return std::nullopt;
        return layout_.formal_binding_slots[symbol];
    }

    [[nodiscard]] std::optional<std::string>
    read_address(h::SymbolId symbol, sc::ScopeId scope) const {
        if (const auto binding = binding_slot(symbol)) return cell(*binding);
        if (const auto owned = read_slot(symbol, scope)) return number(*owned);
        return std::nullopt;
    }

    [[nodiscard]] std::optional<std::uint64_t>
    place_root_slot(h::PlaceId place, sc::ScopeId scope) const {
        if (place >= program_.typed.places.size()) return std::nullopt;
        const auto root = program_.typed.places[place].root;
        if (const auto owned = slot(root, scope)) return owned;
        const auto& current = program_.typed.scopes[scope];
        for (const auto& clone : program_.typed.scopes)
            for (const auto& binding : clone.generated_bindings) {
                if (current.owner_kind == clone.owner_kind &&
                    current.owner == clone.owner && binding.place == place)
                    return slot(root, binding.caller_scope);
                const auto& preparation =
                    program_.typed.scopes[binding.preparation_scope];
                if (current.owner_kind == preparation.owner_kind &&
                    current.owner == preparation.owner)
                    if (const auto caller = slot(root, binding.caller_scope))
                        return caller;
            }
        return std::nullopt;
    }

    [[nodiscard]] std::optional<std::uint64_t>
    output_slot() const {
        for (const auto& global : layout_.global_slots)
            if (program_.typed.symbols[global.symbol].kind ==
                h::SymbolKind::output) return global.offset;
        return std::nullopt;
    }

    [[nodiscard]] std::optional<std::uint64_t>
    input_slot() const {
        for (const auto& global : layout_.global_slots)
            if (program_.typed.symbols[global.symbol].kind ==
                h::SymbolKind::input) return global.offset;
        return std::nullopt;
    }

    void emit_declarations() {
        out_ << R"(#ifndef FACIO_GENERATED_API
#define FACIO_GENERATED_API
#include <limits.h>
#include <stddef.h>
#if UINT_MAX != 0xffffffffU
#error FacIO GNU89 target requires a 32-bit unsigned int
#endif
typedef unsigned int facio_word;
typedef char facio_word_width_check[sizeof(facio_word) * CHAR_BIT == 32 ? 1 : -1];
typedef enum {
    FA_OK, FA_BAD_INPUT, FA_BAD_OUTPUT, FA_NO_FRAME, FA_BUDGET,
    FA_PRESENT, FA_YIELD, FA_WAIT_INPUT, FA_HALT, FA_TRAP, FA_LIMIT
} facio_status;
typedef enum {
    FA_FAULT_NONE, FA_FAULT_EXPLICIT, FA_FAULT_ARRAY_BOUNDS,
    FA_FAULT_TARGET_OVERLAP, FA_FAULT_DIVISION_BY_ZERO
} facio_fault_reason;
typedef struct {
    facio_word procedure_id;
    size_t call_begin;
    size_t call_end;
} facio_source_frame;
)";
        out_ << "#define FA_MAX_CALL_DEPTH " <<
            number(program_.typed.procedures.size() + 1) << "\n";
        out_ << R"(typedef struct {
    facio_fault_reason reason;
    size_t begin;
    size_t end;
    size_t target_a_begin;
    size_t target_a_end;
    size_t target_b_begin;
    size_t target_b_end;
    facio_word depth;
    facio_source_frame frames[FA_MAX_CALL_DEPTH];
} facio_fault;
typedef struct {
    facio_status status;
    facio_word used;
} facio_result;
)";
        out_ << "#define FA_INPUT_WORDS " <<
            number(layout_.pending_input_cells) << "\n";
        out_ << "#define FA_OUTPUT_WORDS " <<
            number(layout_.published_output_cells) << "\n";
        out_ << "typedef struct { facio_word cells[" <<
            number(layout_.total_state_cells) << "]; } facio_state;\n";
        out_ << R"(void facio_init(facio_state *);
void facio_reset(facio_state *);
facio_status facio_submit(facio_state *, const facio_word *, size_t);
facio_result facio_run(facio_state *, facio_word);
facio_status facio_read_frame(const facio_state *, facio_word *, size_t);
facio_fault facio_last_fault(const facio_state *);
#endif /* FACIO_GENERATED_API */

#ifndef FACIO_DECLARATIONS_ONLY
)";
    }

    [[nodiscard]] jh::meta::expected<std::vector<std::uint32_t>, CompileError>
    static_words(const m::ConstantValue& root) const {
        struct Task {
            const m::ConstantValue* value;
            h::TypeId type;
        };
        std::stack<Task, std::vector<Task>> pending;
        std::vector<std::uint32_t> words;
        pending.push({&root, root.type});
        while (!pending.empty()) {
            const auto current = pending.top();
            pending.pop();
            if (current.type >= program_.typed.types.size() ||
                current.value->type != current.type)
                return fail<std::vector<std::uint32_t>>(
                    CompileError::invalid_semantic_ast);
            const auto& type = program_.typed.types[current.type];
            if (type.kind == h::TypeKind::int32 ||
                type.kind == h::TypeKind::boolean) {
                words.push_back(std::bit_cast<std::uint32_t>(
                    current.value->scalar));
            } else if (type.kind == h::TypeKind::array) {
                if (current.value->elements.size() != type.length)
                    return fail<std::vector<std::uint32_t>>(
                        CompileError::invalid_semantic_ast);
                for (std::size_t index = type.length; index-- > 0;)
                    pending.push({&current.value->elements[index], type.element});
            } else {
                if (current.value->fields.size() != type.fields.size())
                    return fail<std::vector<std::uint32_t>>(
                        CompileError::invalid_semantic_ast);
                for (std::size_t index = type.fields.size(); index-- > 0;) {
                    const auto& field = type.fields[index];
                    const auto found = std::ranges::find_if(current.value->fields,
                        [&](const auto& item) { return item.first == field.name; });
                    if (found == current.value->fields.end())
                        return fail<std::vector<std::uint32_t>>(
                            CompileError::invalid_semantic_ast);
                    pending.push({&found->second, field.type});
                }
            }
        }
        return words;
    }

    [[nodiscard]] std::vector<std::uint64_t> boolean_offsets(
        h::TypeId root) const {
        struct Task { h::TypeId type; std::uint64_t offset; };
        std::stack<Task, std::vector<Task>> pending;
        std::vector<std::uint64_t> offsets;
        pending.push({root, 0});
        while (!pending.empty()) {
            const auto current = pending.top();
            pending.pop();
            const auto& type = program_.typed.types[current.type];
            if (type.kind == h::TypeKind::boolean) {
                offsets.push_back(current.offset);
            } else if (type.kind == h::TypeKind::array) {
                const auto width = layout_.type_cells[type.element];
                for (std::size_t index = type.length; index-- > 0;)
                    pending.push({type.element,
                        current.offset + index * width});
            } else if (type.kind == h::TypeKind::record) {
                std::vector<std::uint64_t> field_offsets(type.fields.size());
                auto offset = current.offset;
                for (std::size_t index = 0; index < type.fields.size(); ++index) {
                    field_offsets[index] = offset;
                    offset += layout_.type_cells[type.fields[index].type];
                }
                for (std::size_t index = type.fields.size(); index-- > 0;)
                    pending.push({type.fields[index].type,
                                  field_offsets[index]});
            }
        }
        return offsets;
    }

    [[nodiscard]] jh::meta::expected<bool, CompileError>
    emit_initial_state(std::string_view name) {
        out_ << "void " << name << "(facio_state *s)\n{\n";
        if (layout_.total_state_cells > unroll_threshold)
            out_ << "    size_t transfer_index;\n";
        emit_sync_zero("0U", layout_.total_state_cells);
        out_ << "    " << cell(layout_.control_start) << " = " <<
            number(program_.entry) << ";\n";
        for (const auto& global : layout_.global_slots) {
            const auto& symbol = program_.typed.symbols[global.symbol];
            std::vector<std::uint32_t> words;
            if (symbol.static_cells) {
                words.reserve(symbol.static_cells->size());
                for (const auto cell_value : *symbol.static_cells)
                    words.push_back(std::bit_cast<std::uint32_t>(cell_value));
            } else if (global.symbol < program_.constants.size() &&
                       program_.constants[global.symbol]) {
                auto flattened = static_words(*program_.constants[global.symbol]);
                if (!flattened) return fail<bool>(flattened.error());
                words = std::move(*flattened);
            }
            if (!words.empty() && words.size() != global.cells)
                return fail<bool>(CompileError::invalid_semantic_ast);
            for (std::size_t index = 0; index < words.size(); ++index)
                if (words[index] != 0)
                    out_ << "    " << cell(global.offset + index) << " = " <<
                        number(words[index]) << ";\n";
        }
        out_ << "}\n";
        return true;
    }

    [[nodiscard]] jh::meta::expected<bool, CompileError> emit_api() {
        const auto pc = layout_.control_start;
        const auto status = pc + 1;
        const auto frame_valid = pc + 4;
        const auto pending_version = pc + 5;
        const auto pending_slot = pc + 14;
        const auto pinned_slot = pc + 15;
        const auto latch_active = pc + 17;
        const auto reason = pc + 7;
        const auto fault_begin = pc + 8;
        const auto fault_end = pc + 9;
        auto initialized = emit_initial_state("facio_init");
        if (!initialized) return initialized;
        initialized = emit_initial_state("facio_reset");
        if (!initialized) return initialized;
        out_ << "facio_status facio_submit(facio_state *s, "
             << "const facio_word *data, size_t count)\n{\n";
        if (layout_.pending_input_cells > unroll_threshold)
            out_ << "    size_t transfer_index;\n";
        out_ << "    if (count != FA_INPUT_WORDS || "
             << "(count != 0U && data == NULL)) goto L_submit_bad_input;\n";
        for (const auto& global : layout_.global_slots) {
            if (program_.typed.symbols[global.symbol].kind !=
                h::SymbolKind::input) continue;
            const auto type = program_.typed.symbols[global.symbol].type;
            for (const auto offset : boolean_offsets(type))
                out_ << "    if (data[" << number(offset) <<
                    "] > 1U) goto L_submit_bad_input;\n";
        }
        out_ << "    if (" << cell(status) << " == FA_HALT) goto L_submit_halt;\n"
             << "    if (" << cell(status) << " == FA_TRAP) goto L_submit_trap;\n"
             << "    if (" << cell(pending_version) <<
                " == UINT_MAX) goto L_submit_limit;\n";
        out_ << "    " << cell(pending_slot) << " = (" <<
            cell(latch_active) << " && " << cell(pinned_slot) <<
            " == 0U) ? 1U : 0U;\n";
        emit_sync_copy("(" + cell(pending_slot) + " == 0U ? " +
                           number(layout_.pending_input_start) + " : " +
                           number(layout_.pending_input_alternate_start) + ")",
                       "data", layout_.pending_input_cells, false, true);
        out_ << "    " << cell(pending_version) << " += 1U;\n"
             << "    return FA_OK;\n"
             << "L_submit_bad_input: return FA_BAD_INPUT;\n"
             << "L_submit_halt: return FA_HALT;\n"
             << "L_submit_trap: return FA_TRAP;\n"
             << "L_submit_limit: return FA_LIMIT;\n}\n";
        out_ << "facio_status facio_read_frame(const facio_state *s, "
             << "facio_word *output, size_t count)\n{\n";
        if (layout_.published_output_cells > unroll_threshold)
            out_ << "    size_t transfer_index;\n";
        out_ << "    if (count != FA_OUTPUT_WORDS || "
             << "(count != 0U && output == NULL)) goto L_read_bad_output;\n"
             << "    if (!" << cell(frame_valid) << ") goto L_read_no_frame;\n";
        const auto published_base = "(" + cell(frame_valid) + " == 1U ? " +
            number(layout_.published_output_start) + " : " +
            number(layout_.published_staging_start) + ")";
        emit_sync_copy("output", published_base,
                       layout_.published_output_cells, true, false);
        out_ << "    return FA_OK;\n"
             << "L_read_bad_output: return FA_BAD_OUTPUT;\n"
             << "L_read_no_frame: return FA_NO_FRAME;\n}\n";
        out_ << "facio_fault facio_last_fault(const facio_state *s)\n{\n"
             << "    facio_fault result = {0};\n";
        if (!program_.typed.procedures.empty())
            out_ << R"(    facio_word owner;
    facio_word continuation;
    facio_word caller;
    facio_word traversed;
    facio_word index;
    facio_word other;
    size_t call_begin;
    size_t call_end;
    int found;
    facio_source_frame swapped;
)";
        out_ << "    result.reason = (facio_fault_reason)" <<
                cell(reason) << ";\n"
             << "    result.begin = (size_t)" << cell(fault_begin) << ";\n"
             << "    result.end = (size_t)" << cell(fault_end) << ";\n"
             << "    result.target_a_begin = (size_t)" << cell(fault_end + 1) << ";\n"
             << "    result.target_a_end = (size_t)" << cell(fault_end + 2) << ";\n"
             << "    result.target_b_begin = (size_t)" << cell(fault_end + 3) << ";\n"
             << "    result.target_b_end = (size_t)" << cell(fault_end + 4) << ";\n"
             << "    if (result.reason == FA_FAULT_NONE) goto L_fault_return;\n";
        if (!program_.typed.procedures.empty()) {
            out_ << "    owner = 0U;\n";
            for (std::size_t id = 0; id < program_.procedure_entry.size(); ++id)
                out_ << "    if (" << cell(pc) << " < " <<
                    number(program_.procedure_entry[id]) <<
                    ") goto L_owner_skip_" << id << ";\n"
                    << "    owner = " << number(id + 1) << ";\n"
                    << "L_owner_skip_" << id << ":\n";
            out_ << "    traversed = 0U;\n"
                 << "L_fault_walk:\n"
                 << "    if (owner == 0U || traversed >= " <<
                    number(program_.typed.procedures.size()) <<
                    ") goto L_fault_walk_done;\n"
                 << "        traversed += 1U;\n"
                 << "        continuation = 0U;\n";
            for (std::size_t id = 0; id < layout_.owners.size() - 1; ++id)
                if (layout_.owners[id + 1].return_slot)
                    out_ << "        if (owner != " << number(id + 1) <<
                        ") goto L_return_skip_" << id << ";\n"
                        << "        continuation = " <<
                        cell(*layout_.owners[id + 1].return_slot) << ";\n"
                        << "L_return_skip_" << id << ":\n";
            out_ << "        caller = 0U;\n"
                 << "        call_begin = 0U; call_end = 0U; found = 0;\n";
            for (std::size_t call_pc = 0; call_pc < program_.code.size(); ++call_pc) {
                const auto& instruction = program_.code[call_pc];
                if (instruction.op != m::Op::call) continue;
                const auto* call = std::get_if<h::Call>(
                    &program_.typed.statements[instruction.operand].node);
                if (!call) return fail<bool>(CompileError::invalid_semantic_ast);
                const auto scope_id = program_.code_scopes[call_pc];
                if (!scope_id) return fail<bool>(CompileError::invalid_semantic_ast);
                const auto& caller_scope = program_.typed.scopes[*scope_id];
                const auto caller_owner =
                    caller_scope.owner_kind == sc::OwnerKind::entry
                        ? 0u : caller_scope.owner + 1;
                out_ << "        if (owner != " << number(call->procedure + 1) <<
                    " || continuation != " << number(call_pc + 1) <<
                    ") goto L_callsite_skip_" << call_pc << ";\n"
                    << "        caller = " << number(caller_owner) << ";\n"
                    << "        call_begin = " << number(instruction.origin.begin) << ";\n"
                    << "        call_end = " << number(instruction.origin.end) << ";\n"
                    << "        found = 1;\n"
                    << "L_callsite_skip_" << call_pc << ":\n";
            }
            out_ << "        if (!found) goto L_fault_walk_done;\n";
            for (std::size_t id = 0; id < program_.typed.procedures.size(); ++id) {
                const auto source_id =
                    program_.typed.procedures[id].source_procedure;
                if (!source_id) continue;
                out_ << "        if (owner != " << number(id + 1) <<
                    ") goto L_source_skip_" << id << ";\n"
                     << "        result.frames[result.depth].procedure_id = " <<
                    number(*source_id) << ";\n"
                     << "        result.frames[result.depth].call_begin = call_begin;\n"
                     << "        result.frames[result.depth].call_end = call_end;\n"
                     << "        result.depth += 1U;\n"
                     << "L_source_skip_" << id << ":\n";
            }
            out_ << "        owner = caller;\n"
                 << "        goto L_fault_walk;\n"
                 << "L_fault_walk_done:\n"
                 << "    result.frames[result.depth].procedure_id = UINT_MAX;\n"
                 << "    result.depth += 1U;\n"
                 << "    index = 0U; other = result.depth - 1U;\n"
                 << "L_fault_reverse:\n"
                 << "    if (index >= other) goto L_fault_reverse_done;\n"
                 << "        swapped = result.frames[index];\n"
                 << "        result.frames[index] = result.frames[other];\n"
                 << "        result.frames[other] = swapped;\n"
                 << "        index += 1U; other -= 1U;\n"
                 << "        goto L_fault_reverse;\n"
                 << "L_fault_reverse_done:\n";
        } else {
            out_ << "    result.frames[0].procedure_id = UINT_MAX;\n"
                 << "    result.depth = 1U;\n";
        }
        out_ << "L_fault_return:\n"
             << "    return result;\n}\n";
        return true;
    }

    void emit_fault(FaultReason reason, domain::SourceSpan source,
                    domain::SourceSpan target_a = {},
                    domain::SourceSpan target_b = {}) {
        const auto base = layout_.control_start;
        out_ << "    " << cell(base + 7) << " = " <<
            number(static_cast<std::uint32_t>(reason)) << ";\n"
             << "    " << cell(base + 8) << " = " <<
            number(source.begin) << ";\n"
             << "    " << cell(base + 9) << " = " <<
            number(source.end) << ";\n"
             << "    " << cell(base + 10) << " = " <<
            number(target_a.begin) << ";\n"
             << "    " << cell(base + 11) << " = " <<
            number(target_a.end) << ";\n"
             << "    " << cell(base + 12) << " = " <<
            number(target_b.begin) << ";\n"
             << "    " << cell(base + 13) << " = " <<
            number(target_b.end) << ";\n"
             << "    " << cell(base + 1) << " = FA_TRAP;\n"
             << "    r.status = FA_TRAP;\n"
             << "    return r;\n";
    }

    [[nodiscard]] jh::meta::expected<bool, CompileError>
    emit_value(h::ExprId id, sc::ScopeId scope, std::uint32_t depth = 0) {
        if (id >= program_.typed.values.size() || depth > 512 ||
            program_.typed.values[id].type >= layout_.type_cells.size())
            return fail<bool>(CompileError::invalid_semantic_ast);
        const auto& value = program_.typed.values[id];
        const auto destination = value_cell(id);
        const auto width = layout_.type_cells[value.type];
        if (const auto* integer = std::get_if<h::Integer>(&value.node)) {
            if (width != 1) return fail<bool>(CompileError::invalid_semantic_ast);
            const auto raw = std::stoull(integer->digits);
            if (raw > std::numeric_limits<std::uint32_t>::max())
                return fail<bool>(CompileError::invalid_literal);
            out_ << "    " << destination << " = " << number(raw) << ";\n";
        } else if (const auto* boolean = std::get_if<h::Boolean>(&value.node)) {
            if (width != 1) return fail<bool>(CompileError::invalid_semantic_ast);
            out_ << "    " << destination << " = " <<
                (boolean->value ? "1U" : "0U") << ";\n";
        } else if (const auto* literal =
                       std::get_if<h::MaterializedScalar>(&value.node)) {
            if (width != 1) return fail<bool>(CompileError::invalid_semantic_ast);
            out_ << "    " << destination << " = " <<
                number(std::bit_cast<std::uint32_t>(literal->value)) << ";\n";
        } else if (const auto* projected =
                       std::get_if<h::ProjectedRead>(&value.node)) {
            if (projected->root >= program_.typed.symbols.size())
                return fail<bool>(CompileError::invalid_semantic_ast);
            const auto root = read_address(projected->root, scope);
            if (!root) return fail<bool>(CompileError::invalid_semantic_ast);
            auto type = program_.typed.symbols[projected->root].type;
            std::string base = *root;
            for (const auto& step : projected->steps) {
                if (type >= program_.typed.types.size())
                    return fail<bool>(CompileError::invalid_semantic_ast);
                const auto& parent = program_.typed.types[type];
                if (const auto* field = std::get_if<h::FieldStep>(&step)) {
                    const auto offset = field_offset(type, field->name);
                    const auto found = std::ranges::find_if(parent.fields,
                        [&](const h::Field& item) {
                            return item.name == field->name;
                        });
                    if (!offset || found == parent.fields.end())
                        return fail<bool>(CompileError::invalid_semantic_ast);
                    base += " + " + number(*offset);
                    type = found->type;
                } else {
                    const auto& index = std::get<h::IndexStep>(step);
                    if (parent.kind != h::TypeKind::array)
                        return fail<bool>(CompileError::invalid_semantic_ast);
                    auto evaluated = emit_value(index.index, scope, depth + 1);
                    if (!evaluated) return evaluated;
                    const auto ready = label_number_++;
                    out_ << "    if (" << value_cell(index.index) << " < " <<
                        number(parent.length) << ") goto L_projection_ready_" <<
                        ready << ";\n";
                    emit_fault(FaultReason::array_bounds, index.source);
                    out_ << "L_projection_ready_" << ready << ":\n";
                    type = parent.element;
                    base += " + " + value_cell(index.index) + " * " +
                        number(layout_.type_cells[type]);
                }
            }
            if (type != value.type) return fail<bool>(CompileError::invalid_semantic_ast);
            emit_run_copy(number(value_offsets_[id]), base, width);
        } else if (const auto* read = std::get_if<h::Read>(&value.node)) {
            if (const auto binding = binding_slot(read->symbol)) {
                emit_run_copy(number(value_offsets_[id]), cell(*binding), width);
                return true;
            }
            auto source = read_slot(read->symbol, scope);
            if (!source) {
                std::vector<std::uint32_t> words;
                if (read->symbol < program_.constants.size() &&
                    program_.constants[read->symbol]) {
                    auto flattened = static_words(*program_.constants[read->symbol]);
                    if (!flattened) return fail<bool>(flattened.error());
                    words = std::move(*flattened);
                } else if (read->symbol < program_.typed.symbols.size() &&
                           program_.typed.symbols[read->symbol].static_cells) {
                    for (const auto raw :
                         *program_.typed.symbols[read->symbol].static_cells)
                        words.push_back(std::bit_cast<std::uint32_t>(raw));
                }
                if (words.size() != width)
                    return fail<bool>(CompileError::invalid_semantic_ast);
                for (std::size_t index = 0; index < words.size(); ++index)
                    out_ << "    " << cell(value_offsets_[id] + index) << " = " <<
                        number(words[index]) << ";\n";
            } else copy_words(value_offsets_[id], *source, width);
        } else if (const auto* group = std::get_if<h::Group>(&value.node)) {
            auto result = emit_value(group->inner, scope, depth + 1);
            if (!result) return result;
            copy_words(value_offsets_[id], value_offsets_[group->inner], width);
        } else if (const auto* unary = std::get_if<h::Unary>(&value.node)) {
            if (width != 1) return fail<bool>(CompileError::invalid_semantic_ast);
            auto result = emit_value(unary->operand, scope, depth + 1);
            if (!result) return result;
            out_ << "    " << destination << " = ";
            if (unary->op == h::UnaryOp::negate)
                out_ << "0U - " << value_cell(unary->operand);
            else
                out_ << "!" << value_cell(unary->operand);
            out_ << ";\n";
        } else if (const auto* binary = std::get_if<h::Binary>(&value.node)) {
            if (width != 1) return fail<bool>(CompileError::invalid_semantic_ast);
            auto result = emit_value(binary->left, scope, depth + 1);
            if (!result) return result;
            const auto left = value_cell(binary->left);
            const auto right = value_cell(binary->right);
            if (binary->op == h::BinaryOp::logical_and ||
                binary->op == h::BinaryOp::logical_or) {
                const auto label = label_number_++;
                out_ << "    if (" << left <<
                    (binary->op == h::BinaryOp::logical_and
                         ? " == 0U" : " != 0U") <<
                    ") goto L_short_" << label << ";\n";
                result = emit_value(binary->right, scope, depth + 1);
                if (!result) return result;
                out_ << "    " << destination << " = " <<
                    right << " != 0U;\n"
                     << "    goto L_end_" << label << ";\n"
                     << "L_short_" << label << ":\n"
                     << "    " << destination << " = " <<
                    (binary->op == h::BinaryOp::logical_and ? "0U" : "1U") <<
                    ";\nL_end_" << label << ":\n";
                return true;
            }
            result = emit_value(binary->right, scope, depth + 1);
            if (!result) return result;
            if (binary->op == h::BinaryOp::divide ||
                binary->op == h::BinaryOp::modulo) {
                const auto& divisor = program_.typed.values[binary->right];
                const bool known_nonzero =
                    divisor.constant_state == h::ConstState::known &&
                    divisor.known_value != 0;
                if (!known_nonzero) {
                    const auto ready = label_number_++;
                    out_ << "    if (" << right << " != 0U) goto L_div_ready_" <<
                        ready << ";\n";
                    emit_fault(FaultReason::division_by_zero, value.source);
                    out_ << "L_div_ready_" << ready << ":\n";
                }
                const auto magnitude = [](const std::string& operand) {
                    return "((" + operand + " & 0x80000000U) ? "
                           "0U - " + operand + " : " + operand + ")";
                };
                const auto raw = "(" + magnitude(left) +
                    (binary->op == h::BinaryOp::divide ? " / " : " % ") +
                    magnitude(right) + ")";
                const auto negative = binary->op == h::BinaryOp::divide
                    ? "((" + left + " ^ " + right + ") & 0x80000000U)"
                    : "(" + left + " & 0x80000000U)";
                out_ << "    " << destination << " = " << negative <<
                    " ? 0U - " << raw << " : " << raw << ";\n";
                return true;
            }
            const auto signed_left = "(" + left + " ^ 0x80000000U)";
            const auto signed_right = "(" + right + " ^ 0x80000000U)";
            out_ << "    " << destination << " = ";
            switch (binary->op) {
            case h::BinaryOp::add: out_ << left << " + " << right; break;
            case h::BinaryOp::subtract: out_ << left << " - " << right; break;
            case h::BinaryOp::multiply: out_ << left << " * " << right; break;
            case h::BinaryOp::equal: out_ << left << " == " << right; break;
            case h::BinaryOp::not_equal: out_ << left << " != " << right; break;
            case h::BinaryOp::less:
                out_ << signed_left << " < " << signed_right; break;
            case h::BinaryOp::less_equal:
                out_ << signed_left << " <= " << signed_right; break;
            case h::BinaryOp::greater:
                out_ << signed_left << " > " << signed_right; break;
            case h::BinaryOp::greater_equal:
                out_ << signed_left << " >= " << signed_right; break;
            default: return fail<bool>(CompileError::invalid_semantic_ast);
            }
            out_ << ";\n";
        } else if (const auto* field = std::get_if<h::ExtractField>(&value.node)) {
            auto result = emit_value(field->base, scope, depth + 1);
            if (!result) return result;
            const auto base_type = program_.typed.values[field->base].type;
            const auto offset = field_offset(base_type, field->name);
            if (!offset) return fail<bool>(CompileError::invalid_semantic_ast);
            copy_words(value_offsets_[id], value_offsets_[field->base] + *offset,
                       width);
        } else if (const auto* index = std::get_if<h::CheckedIndex>(&value.node)) {
            auto result = emit_value(index->base, scope, depth + 1);
            if (!result) return result;
            result = emit_value(index->index, scope, depth + 1);
            if (!result) return result;
            const auto type = program_.typed.values[index->base].type;
            if (type >= program_.typed.types.size() ||
                program_.typed.types[type].kind != h::TypeKind::array)
                return fail<bool>(CompileError::invalid_semantic_ast);
            const auto valid = label_number_++;
            out_ << "    if (" << value_cell(index->index) << " < " <<
                number(program_.typed.types[type].length) <<
                ") goto L_index_ready_" << valid << ";\n";
            emit_fault(FaultReason::array_bounds, value.source);
            out_ << "L_index_ready_" << valid << ":\n";
            emit_run_copy(number(value_offsets_[id]),
                number(value_offsets_[index->base]) + " + " +
                value_cell(index->index) + " * " + number(width), width);
        } else if (const auto* record =
                       std::get_if<h::ConstructRecord>(&value.node)) {
            for (const auto& member : record->fields) {
                auto result = emit_value(member.value, scope, depth + 1);
                if (!result) return result;
                const auto offset = field_offset(value.type, member.name);
                if (!offset) return fail<bool>(CompileError::invalid_semantic_ast);
                copy_words(value_offsets_[id] + *offset,
                           value_offsets_[member.value],
                           layout_.type_cells[
                               program_.typed.values[member.value].type]);
            }
        } else if (const auto* list =
                       std::get_if<h::ConstructArrayList>(&value.node)) {
            const auto& type = program_.typed.types[value.type];
            if (type.kind != h::TypeKind::array ||
                list->elements.size() != type.length)
                return fail<bool>(CompileError::invalid_semantic_ast);
            const auto element_width = layout_.type_cells[type.element];
            for (std::size_t element = 0; element < list->elements.size(); ++element) {
                auto result = emit_value(list->elements[element], scope, depth + 1);
                if (!result) return result;
                copy_words(value_offsets_[id] + element * element_width,
                           value_offsets_[list->elements[element]], element_width);
            }
        } else if (const auto* repeat =
                       std::get_if<h::ConstructArrayRepeat>(&value.node)) {
            const auto& type = program_.typed.types[value.type];
            if (type.kind != h::TypeKind::array)
                return fail<bool>(CompileError::invalid_semantic_ast);
            auto result = emit_value(repeat->value, scope, depth + 1);
            if (!result) return result;
            result = emit_value(repeat->count, scope, depth + 1);
            if (!result) return result;
            const auto element_width = layout_.type_cells[type.element];
            for (std::uint32_t element = 0; element < type.length; ++element)
                copy_words(value_offsets_[id] +
                               static_cast<std::uint64_t>(element) * element_width,
                           value_offsets_[repeat->value], element_width);
        } else return fail<bool>(CompileError::invalid_semantic_ast);
        return true;
    }

    [[nodiscard]] jh::meta::expected<bool, CompileError>
    emit_place(h::PlaceId id, sc::ScopeId scope) {
        if (id >= program_.typed.places.size())
            return fail<bool>(CompileError::invalid_semantic_ast);
        const auto& place = program_.typed.places[id];
        std::optional<std::string> root;
        if (const auto binding = binding_slot(place.root))
            root = cell(*binding);
        else if (const auto owned = place_root_slot(id, scope))
            root = number(*owned);
        if (!root || place.root >= program_.typed.symbols.size())
            return fail<bool>(CompileError::invalid_semantic_ast);
        auto type = program_.typed.symbols[place.root].type;
        out_ << "    " << place_cell(id) << " = " << *root << ";\n";
        for (const auto& step : place.steps) {
            if (const auto* field = std::get_if<h::FieldStep>(&step)) {
                const auto offset = field_offset(type, field->name);
                if (!offset) return fail<bool>(CompileError::invalid_semantic_ast);
                const auto& fields = program_.typed.types[type].fields;
                const auto member = std::ranges::find_if(fields,
                    [&](const h::Field& item) {
                        return item.name == field->name;
                    });
                if (member == fields.end())
                    return fail<bool>(CompileError::invalid_semantic_ast);
                type = member->type;
                out_ << "    " << place_cell(id) << " += " <<
                    number(*offset) << ";\n";
            } else {
                const auto& index = std::get<h::IndexStep>(step);
                if (type >= program_.typed.types.size() ||
                    program_.typed.types[type].kind != h::TypeKind::array)
                    return fail<bool>(CompileError::invalid_semantic_ast);
                auto evaluated = emit_value(index.index, scope);
                if (!evaluated) return evaluated;
                const auto& array = program_.typed.types[type];
                const auto valid = label_number_++;
                out_ << "    if (" << value_cell(index.index) << " < " <<
                    number(array.length) << ") goto L_place_ready_" <<
                    valid << ";\n";
                emit_fault(FaultReason::array_bounds, index.source);
                out_ << "L_place_ready_" << valid << ":\n";
                type = array.element;
                out_ << "    " << place_cell(id) << " += " <<
                    value_cell(index.index) << " * " <<
                    number(layout_.type_cells[type]) << ";\n";
            }
        }
        if (type != place.type)
            return fail<bool>(CompileError::invalid_semantic_ast);
        return true;
    }

    void emit_disjoint_check(const std::vector<h::PlaceId>& places,
                             domain::SourceSpan source) {
        for (std::size_t left = 0; left < places.size(); ++left)
            for (std::size_t right = left + 1; right < places.size(); ++right) {
                const auto a = places[left];
                const auto b = places[right];
                const auto width_a = layout_.type_cells[
                    program_.typed.places[a].type];
                const auto width_b = layout_.type_cells[
                    program_.typed.places[b].type];
                const auto disjoint = label_number_++;
                out_ << "    if (" << place_cell(a) << " >= " <<
                    place_cell(b) << " + " << number(width_b) <<
                    " || " << place_cell(b) << " >= " <<
                    place_cell(a) << " + " << number(width_a) <<
                    ") goto L_disjoint_" << disjoint << ";\n";
                emit_fault(FaultReason::target_overlap, source,
                           program_.typed.places[a].source,
                           program_.typed.places[b].source);
                out_ << "L_disjoint_" << disjoint << ":\n";
            }
    }

    void commit_value(h::PlaceId place, h::ExprId value) {
        const auto width = layout_.type_cells[
            program_.typed.places[place].type];
        emit_run_copy(place_cell(place), number(value_offsets_[value]), width);
    }

    [[nodiscard]] jh::meta::expected<bool, CompileError>
    emit_instruction(std::uint32_t pc) {
        const auto& instruction = program_.code[pc];
        const auto scope = *program_.code_scopes[pc];
        const auto control = layout_.control_start;
        const auto next = number(pc + 1);
        out_ << "L_" << pc << ":\n";
        switch (instruction.op) {
        case m::Op::enter_block: {
            const auto& plans = program_.typed.scopes[scope].initializations;
            for (const auto& plan : plans) {
                if (plan.omit_default_zero) continue;
                auto address = slot(plan.symbol, scope);
                if (!address) return fail<bool>(CompileError::invalid_semantic_ast);
                const auto width = layout_.type_cells[
                    program_.typed.symbols[plan.symbol].type];
                if (plan.initializer) {
                    auto result = emit_value(*plan.initializer, scope);
                    if (!result) return result;
                    copy_words(*address, value_offsets_[*plan.initializer],
                               width);
                } else
                    emit_run_zero(number(*address), width);
            }
            break;
        }
        case m::Op::execute_assignment: {
            const auto& statement =
                program_.typed.statements[instruction.operand];
            if (const auto* assign = std::get_if<h::Assign>(&statement.node)) {
                auto result = emit_place(assign->target, scope);
                if (!result) return result;
                result = emit_value(assign->value, scope);
                if (!result) return result;
                if (assign->op == h::AssignOp::replace)
                    commit_value(assign->target, assign->value);
                else {
                    if (layout_.type_cells[
                            program_.typed.places[assign->target].type] != 1)
                        return fail<bool>(CompileError::invalid_semantic_ast);
                    out_ << "    " << located_cell(assign->target) <<
                        (assign->op == h::AssignOp::add ? " += " : " -= ") <<
                        value_cell(assign->value) << ";\n";
                }
            } else if (const auto* parallel =
                           std::get_if<h::ParallelAssign>(&statement.node)) {
                if (parallel->targets.size() != parallel->values.size())
                    return fail<bool>(CompileError::invalid_semantic_ast);
                for (const auto target : parallel->targets) {
                    auto result = emit_place(target, scope);
                    if (!result) return result;
                }
                emit_disjoint_check(parallel->targets, statement.source);
                for (const auto value : parallel->values) {
                    auto result = emit_value(value, scope);
                    if (!result) return result;
                }
                for (std::size_t index = 0; index < parallel->targets.size(); ++index)
                    commit_value(parallel->targets[index], parallel->values[index]);
            } else if (const auto* unpack =
                           std::get_if<h::Unpack>(&statement.node)) {
                std::vector<h::PlaceId> targets;
                for (const auto& binding : unpack->bindings) {
                    auto result = emit_place(binding.target, scope);
                    if (!result) return result;
                    targets.push_back(binding.target);
                }
                emit_disjoint_check(targets, statement.source);
                auto result = emit_value(unpack->value, scope);
                if (!result) return result;
                const auto record_type =
                    program_.typed.values[unpack->value].type;
                for (const auto& binding : unpack->bindings) {
                    const auto offset = field_offset(record_type, binding.field);
                    if (!offset)
                        return fail<bool>(CompileError::invalid_semantic_ast);
                    const auto width = layout_.type_cells[
                        program_.typed.places[binding.target].type];
                    emit_run_copy(place_cell(binding.target),
                        number(value_offsets_[unpack->value] + *offset), width);
                }
            } else {
                return fail<bool>(CompileError::invalid_semantic_ast);
            }
            break;
        }
        case m::Op::check_places: {
            if (instruction.operand >= program_.place_checks.size())
                return fail<bool>(CompileError::invalid_semantic_ast);
            const auto& check = program_.place_checks[instruction.operand];
            for (const auto place : check.places) {
                auto result = emit_place(place, scope);
                if (!result) return result;
            }
            emit_disjoint_check(check.places, instruction.origin);
            break;
        }
        case m::Op::call: {
            if (instruction.operand >= program_.typed.statements.size())
                return fail<bool>(CompileError::invalid_semantic_ast);
            const auto* call = std::get_if<h::Call>(
                &program_.typed.statements[instruction.operand].node);
            if (!call || call->procedure >= program_.typed.procedures.size())
                return fail<bool>(CompileError::invalid_semantic_ast);
            const auto callee = call->procedure;
            const auto& procedure = program_.typed.procedures[callee];
            if (!call->arguments.empty() ||
                call->bindings.size() != procedure.parameters.size() ||
                !layout_.owners[callee + 1].return_slot)
                return fail<bool>(CompileError::invalid_semantic_ast);
            const auto root = std::ranges::find_if(program_.typed.scopes,
                [&](const sc::Scope& item) {
                    return item.owner_kind == sc::OwnerKind::procedure &&
                        item.owner == callee && !item.parent &&
                        item.block == procedure.body;
                });
            if (root == program_.typed.scopes.end())
                return fail<bool>(CompileError::invalid_semantic_ast);
            const auto root_id = static_cast<sc::ScopeId>(
                root - program_.typed.scopes.begin());
            for (const auto& binding : call->bindings) {
                auto status = std::holds_alternative<h::SnapshotArgument>(binding)
                    ? emit_value(std::get<h::SnapshotArgument>(binding).value, scope)
                    : emit_place(std::get<h::BorrowArgument>(binding).source, scope);
                if (!status) return status;
            }
            for (std::size_t index = 0; index < call->bindings.size(); ++index) {
                const auto parameter = procedure.parameters[index];
                const auto destination = slot(parameter, root_id);
                const auto width = layout_.type_cells[
                    program_.typed.symbols[parameter].type];
                if (const auto* snapshot = std::get_if<h::SnapshotArgument>(
                        &call->bindings[index])) {
                    if (!destination)
                        return fail<bool>(CompileError::invalid_semantic_ast);
                    copy_words(*destination, value_offsets_[snapshot->value], width);
                    if (const auto alias = binding_slot(parameter))
                        out_ << "    " << cell(*alias) << " = " <<
                            number(*destination) << ";\n";
                } else {
                    const auto alias = binding_slot(parameter);
                    if (!alias) return fail<bool>(CompileError::invalid_semantic_ast);
                    out_ << "    " << cell(*alias) << " = " <<
                        place_cell(std::get<h::BorrowArgument>(
                            call->bindings[index]).source) << ";\n";
                }
            }
            out_ << "    " << cell(*layout_.owners[callee + 1].return_slot) <<
                " = " << next << ";\n"
                 << "    " << cell(control) << " = " <<
                number(program_.procedure_entry[callee]) << ";\n"
                 << "    goto dispatch;\n";
            return true;
        }
        case m::Op::branch_false: {
            auto result = emit_value(instruction.operand, scope);
            if (!result) return result;
            out_ << "    " << cell(control) << " = (" <<
                value_cell(instruction.operand) << " == 0U) ? " <<
                number(instruction.target) << " : " << next << ";\n"
                 << "    goto dispatch;\n";
            return true;
        }
        case m::Op::jump:
            out_ << "    " << cell(control) << " = " <<
                number(instruction.target) << ";\n"
                 << "    goto dispatch;\n";
            return true;
        case m::Op::return_void: {
            const auto& owner_scope = program_.typed.scopes[scope];
            if (owner_scope.owner_kind != sc::OwnerKind::procedure ||
                owner_scope.owner + 1 >= layout_.owners.size() ||
                !layout_.owners[owner_scope.owner + 1].return_slot)
                return fail<bool>(CompileError::invalid_semantic_ast);
            out_ << "    " << cell(control) << " = " <<
                cell(*layout_.owners[owner_scope.owner + 1].return_slot) <<
                ";\n    goto dispatch;\n";
            return true;
        }
        case m::Op::present:
            if (const auto output = output_slot())
                emit_run_copy("(" + cell(control + 4) + " == 1U ? " +
                    number(layout_.published_staging_start) + " : " +
                    number(layout_.published_output_start) + ")",
                              number(*output), layout_.published_output_cells);
            out_ << "    " << cell(control + 4) << " = (" <<
                cell(control + 4) << " == 1U) ? 2U : 1U;\n"
                 << "    " << cell(control) << " = " << next << ";\n"
                 << "    " << cell(control + 1) << " = FA_PRESENT;\n"
                 << "    r.status = FA_PRESENT;\n"
                 << "    return r;\n";
            return true;
        case m::Op::yield:
            out_ << "    " << cell(control) << " = " << next << ";\n"
                 << "    " << cell(control + 1) << " = FA_YIELD;\n"
                 << "    r.status = FA_YIELD;\n"
                 << "    return r;\n";
            return true;
        case m::Op::wait_input:
            out_ << "    if (" << cell(control + 5) << " != " <<
                cell(control + 6) << ") goto L_wait_ready_" << pc << ";\n"
                 << "        " << cell(control + 3) << " = 1U;\n"
                 << "        " << cell(control + 1) << " = FA_WAIT_INPUT;\n"
                 << "        r.status = FA_WAIT_INPUT; return r;\n"
                 << "L_wait_ready_" << pc << ":\n"
                 << "    " << cell(control + 3) << " = 0U;\n"
                 << "    " << cell(control + 15) << " = " <<
                    cell(control + 14) << ";\n"
                 << "    " << cell(control + 16) << " = " <<
                    cell(control + 5) << ";\n"
                 << "    " << cell(control + 17) << " = 1U;\n";
            if (const auto input = input_slot())
                emit_run_copy(number(*input),
                    "(" + cell(control + 15) + " == 0U ? " +
                        number(layout_.pending_input_start) + " : " +
                        number(layout_.pending_input_alternate_start) + ")",
                    layout_.pending_input_cells);
            out_ << "    " << cell(control + 6) << " = " <<
                cell(control + 16) << ";\n"
                 << "    " << cell(control + 17) << " = 0U;\n";
            break;
        case m::Op::halt:
            out_ << "    " << cell(control + 1) << " = FA_HALT;\n"
                 << "    r.status = FA_HALT;\n"
                 << "    return r;\n";
            return true;
        case m::Op::trap:
            emit_fault(FaultReason::explicit_trap, instruction.origin);
            return true;
        default:
            return fail<bool>(CompileError::invalid_semantic_ast);
        }
        out_ << "    " << cell(control) << " = " << next << ";\n"
             << "    goto dispatch;\n";
        return true;
    }

    [[nodiscard]] jh::meta::expected<bool, CompileError> emit_run() {
        const auto control = layout_.control_start;
        std::ostringstream previous;
        out_.swap(previous);
        out_ << "    if (" << cell(control + 2) << " && " <<
            cell(control + 1) << " != FA_PRESENT) goto L_latch_done;\n"
             << "        " << cell(control + 1) << " = FA_OK;\n"
             << "        " << cell(control + 2) << " = 1U;\n"
             << "        " << cell(control + 15) << " = " <<
                cell(control + 14) << ";\n"
             << "        " << cell(control + 16) << " = " <<
                cell(control + 5) << ";\n"
             << "        " << cell(control + 17) << " = 1U;\n";
        if (const auto input = input_slot())
            emit_run_copy(number(*input),
                "(" + cell(control + 15) + " == 0U ? " +
                    number(layout_.pending_input_start) + " : " +
                    number(layout_.pending_input_alternate_start) + ")",
                layout_.pending_input_cells);
        out_ << "        " << cell(control + 6) << " = " <<
            cell(control + 16) << ";\n"
             << "        " << cell(control + 17) << " = 0U;\n"
             << "L_latch_done:\n"
             << "    " << cell(control + 1) << " = FA_OK;\n";
        const auto latch_body = out_.str();
        out_.str({});
        out_.clear();
        for (std::uint32_t pc = 0; pc < program_.code.size(); ++pc) {
            auto done = emit_instruction(pc);
            if (!done) return done;
        }
        const auto program_body = out_.str();
        out_.swap(previous);
        if (static_cast<std::uint64_t>(program_.code.size()) +
            run_resume_sites_.size() >
            std::numeric_limits<std::uint32_t>::max())
            return fail<bool>(CompileError::program_too_large);
        out_ << "facio_result facio_run(facio_state *s, facio_word budget)\n{\n"
             << "    facio_result r;\n"
             << "    r.used = 0U;\n"
             << "    if (" << cell(control + 1) <<
                " == FA_HALT) goto L_run_halt;\n"
             << "    if (" << cell(control + 1) <<
                " == FA_TRAP) goto L_run_trap;\n"
             << "    if (budget == 0U) goto L_run_budget;\n"
             << "    if (" << cell(control + 3) << " && " <<
                cell(control + 5) << " == " << cell(control + 6) <<
                ") goto L_run_wait;\n"
             << "    goto dispatch;\n"
             << "dispatch:\n"
             << "    if (r.used == budget) goto L_run_budget;\n"
             << "    r.used += 1U;\n"
             << latch_body;
        for (std::uint32_t pc = 0; pc < program_.code.size(); ++pc)
            out_ << "    if (" << cell(control) << " == " <<
                number(pc) << ") goto L_" << pc << ";\n";
        for (const auto& site : run_resume_sites_)
            out_ << "    if (" << cell(control) << " == " <<
                number(site.pc) << ") goto L_transfer_" <<
                site.label << ";\n";
        out_ << "    goto L_run_invalid;\n"
             << program_body
             << "    goto L_run_invalid;\n"
             << "L_run_halt: r.status = FA_HALT; return r;\n"
             << "L_run_trap: r.status = FA_TRAP; return r;\n"
             << "L_run_budget: r.status = FA_BUDGET; return r;\n"
             << "L_run_wait: r.status = FA_WAIT_INPUT; return r;\n"
             << "L_run_invalid:\n"
             << "    " << cell(control + 1) << " = FA_TRAP;\n"
             << "    r.status = FA_TRAP; return r;\n";
        out_ << "}\n";
        return true;
    }
};
} // namespace

jh::meta::expected<Codegen::Artifact, Codegen::Error>
Codegen::generate(const domain::mid_ir::Program& program,
                  FrameLayout layout) noexcept {
    try {
        return Emitter{program, std::move(layout)}.run();
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

} // namespace facio::compiler::backends::gnu89_target
