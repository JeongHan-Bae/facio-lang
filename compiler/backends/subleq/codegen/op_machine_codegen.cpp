#include "op_machine_codegen.hpp"

#include "../lowering/machine_layout.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <new>
#include <optional>
#include <ranges>
#include <string>
#include <utility>

namespace facio::compiler::backends::subleq_target {
namespace {
namespace o = backends::subleq_target::op_ir;
namespace t = backends::subleq_target::symbolic;
using Status = jh::meta::expected<bool, CompileError>;

t::WordReference data(std::uint32_t index) { return {t::ReferenceKind::data, 0, index, 0}; }
t::WordReference code(std::uint32_t index) { return {t::ReferenceKind::code, 0, index, 0}; }
t::WordReference code_cell(std::uint32_t index, std::uint8_t component) {
    return {t::ReferenceKind::instruction_cell, 0, index, component};
}
t::WordReference event(ControlTarget target) {
    return {t::ReferenceKind::literal, static_cast<Cell>(target), 0, 0};
}

struct Location {
    // Static locations store a data-section offset. Dynamic locations store
    // the data cell containing a checked absolute guest address.
    std::uint32_t data_cell;
    o::TypeId type;
    bool dynamic = false;
};

class Builder {
public:
    Builder(const o::Program& source, MachineLayout layout)
        : source_(source), layout_(std::move(layout)), places_(source.place_count) {
        result_.data.resize(layout_.total_cells);
        for (std::size_t i = 0; i < source_.symbols.size(); ++i) {
            const auto& cells = source_.symbols[i].static_cells;
            if (!cells) continue;
            const auto offset = layout_.symbols[i];
            for (std::size_t j = 0; j < cells->size(); ++j)
                result_.data[offset + j] = (*cells)[j];
        }
        result_.exports = layout_.exports;
        result_.diagnostic_data_cells = DiagnosticDescriptor{layout_.trap_reason, layout_.trap_site};
        result_.source_sites.reserve(source_.source_sites.size());
        for (const auto& site : source_.source_sites)
            result_.source_sites.push_back(SourceSite{site.begin, site.end});
    }

    jh::meta::expected<t::SymbolicProgram, CompileError> run() {
        op_start_.resize(source_.operations.size());
        for (std::size_t i = 0; i < source_.operations.size(); ++i) {
            current_op_ = static_cast<std::uint32_t>(i);
            op_start_[i] = static_cast<std::uint32_t>(result_.instructions.size());
            auto status = lower(source_.operations[i]);
            if (!status) return jh::meta::unexpected{status.error()};
            if (too_large_) return jh::meta::unexpected{CompileError::program_too_large};
        }
        for (const auto [instruction, op] : patches_) {
            if (op >= op_start_.size() || op_start_[op] >= result_.instructions.size())
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
            result_.instructions[instruction].c = code(op_start_[op]);
        }
        if (op_start_[source_.entry] >= result_.instructions.size())
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        result_.entry_instruction = op_start_[source_.entry];
        if (!source_.source_procedures.empty() &&
            source_.source_procedures.size() != source_.procedure_entry.size())
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        for (std::size_t id = 0; id < source_.procedure_entry.size(); ++id) {
            const auto entry = source_.procedure_entry[id];
            if (entry >= op_start_.size() ||
                id >= layout_.procedure_returns.size())
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
            const auto source_id = source_.source_procedures.empty()
                ? std::optional<o::ProcedureId>{}
                : source_.source_procedures[id].source_id;
            const auto name = source_.source_procedures.empty()
                ? std::string{} : source_.source_procedures[id].source_name;
            result_.source_procedures.push_back({op_start_[entry],
                layout_.procedure_returns[id], source_id, name});
        }
        return std::move(result_);
    }

private:
    const o::Program& source_;
    MachineLayout layout_;
    t::SymbolicProgram result_;
    std::vector<std::optional<Location>> places_;
    std::vector<std::uint32_t> op_start_;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> patches_;
    bool too_large_ = false;
    std::uint32_t current_op_ = 0;

    [[nodiscard]] std::uint32_t pc() const { return static_cast<std::uint32_t>(result_.instructions.size()); }
    void emit(t::WordReference a, t::WordReference b) {
        if (result_.instructions.size() >= max_memory_cells / 3) { too_large_ = true; return; }
        result_.instructions.push_back({a, b, code(pc() + 1)});
    }
    void emit_event(ControlTarget target) {
        if (result_.instructions.size() >= max_memory_cells / 3) { too_large_ = true; return; }
        result_.instructions.push_back({data(layout_.zero), data(layout_.zero), event(target)});
    }
    void clear(std::uint32_t cell) { emit(data(cell), data(cell)); }
    void copy(std::uint32_t source, std::uint32_t destination) {
        clear(layout_.scratch);
        emit(data(source), data(layout_.scratch));
        clear(destination);
        emit(data(layout_.scratch), data(destination));
    }
    void copy_region(std::uint32_t source, std::uint32_t destination, std::uint32_t cells) {
        for (std::uint32_t i = 0; i < cells; ++i) copy(source + i, destination + i);
    }
    void add(std::uint32_t source, std::uint32_t destination) {
        clear(layout_.scratch);
        emit(data(source), data(layout_.scratch));
        emit(data(layout_.scratch), data(destination));
    }
    jh::meta::expected<std::uint32_t, CompileError> literal(Cell value) {
        if (result_.data.size() >= max_memory_cells)
            return jh::meta::unexpected{CompileError::program_too_large};
        const auto id = static_cast<std::uint32_t>(result_.data.size());
        result_.data.push_back(value);
        return id;
    }
    Status set_literal(std::uint32_t destination, Cell value) {
        auto constant = literal(value);
        if (!constant) return jh::meta::unexpected{constant.error()};
        copy(*constant, destination);
        return true;
    }
    Status trap(LanguageTrapReason reason, o::SourceSiteId site) {
        auto r = set_literal(layout_.trap_reason, static_cast<Cell>(reason));
        if (!r) return r;
        r = set_literal(layout_.trap_site, static_cast<Cell>(site.value));
        if (!r) return r;
        emit_event(ControlTarget::program_trap);
        return true;
    }
    Status jump(std::uint32_t target) {
        if (result_.instructions.size() >= max_memory_cells / 3)
            return jh::meta::unexpected{CompileError::program_too_large};
        const auto at = pc();
        result_.instructions.push_back({data(layout_.zero), data(layout_.zero), code(0)});
        patches_.emplace_back(at, target);
        return true;
    }
    Status branch_zero(std::uint32_t source, std::uint32_t zero_op, std::uint32_t nonzero_op) {
        if (result_.instructions.size() + 5 > max_memory_cells / 3)
            return jh::meta::unexpected{CompileError::program_too_large};
        auto minus_one = literal(-1);
        if (!minus_one) return jh::meta::unexpected{minus_one.error()};
        clear(layout_.scratch);
        if (too_large_) return jh::meta::unexpected{CompileError::program_too_large};
        const auto test = pc();
        emit(data(source), data(layout_.scratch));
        if (too_large_) return jh::meta::unexpected{CompileError::program_too_large};
        result_.instructions[test].c = code(test + 2);
        auto status = jump(nonzero_op);
        if (!status) return status;
        const auto positive = pc();
        emit(data(*minus_one), data(layout_.scratch));
        patches_.emplace_back(positive, nonzero_op);
        return jump(zero_op);
    }
    Status booleanize(std::uint32_t source, std::uint32_t out, bool invert) {
        if (result_.instructions.size() + 8 > max_memory_cells / 3)
            return jh::meta::unexpected{CompileError::program_too_large};
        auto minus_one = literal(-1);
        if (!minus_one) return jh::meta::unexpected{minus_one.error()};
        clear(out);
        clear(layout_.scratch);
        const auto test = pc();
        emit(data(source), data(layout_.scratch));
        if (invert) {
            result_.instructions[test].c = code(test + 2);
            result_.instructions.push_back({data(layout_.zero), data(layout_.zero), code(test + 4)});
            const auto second = pc();
            emit(data(*minus_one), data(layout_.scratch));
            result_.instructions[second].c = code(test + 4);
            emit(data(*minus_one), data(out));
        } else {
            result_.instructions[test].c = code(test + 3);
            emit(data(*minus_one), data(out));
            result_.instructions.push_back({data(layout_.zero), data(layout_.zero), code(test + 6)});
            const auto second = pc();
            emit(data(*minus_one), data(layout_.scratch));
            result_.instructions[second].c = code(test + 5);
            result_.instructions.push_back({data(layout_.zero), data(layout_.zero), code(test + 6)});
            emit(data(*minus_one), data(out));
        }
        return true;
    }
    Status sign_bit(std::uint32_t source, std::uint32_t out) {
        if (result_.instructions.size() + 10 > max_memory_cells / 3)
            return jh::meta::unexpected{CompileError::program_too_large};
        auto temporary = literal(0);
        if (!temporary) return jh::meta::unexpected{temporary.error()};
        auto minus_one = literal(-1);
        if (!minus_one) return jh::meta::unexpected{minus_one.error()};
        clear(out);
        const auto nonpositive_test = pc();
        emit(data(layout_.zero), data(source));
        const auto positive_jump = pc();
        result_.instructions.push_back({data(layout_.zero), data(layout_.zero), code(0)});
        result_.instructions[nonpositive_test].c = code(pc());
        copy(source, *temporary);
        const auto negative_test = pc();
        emit(data(*minus_one), data(*temporary));
        const auto zero_jump = pc();
        result_.instructions.push_back({data(layout_.zero), data(layout_.zero), code(0)});
        result_.instructions[negative_test].c = code(pc());
        emit(data(*minus_one), data(out));
        const auto end = code(pc());
        result_.instructions[positive_jump].c = end;
        result_.instructions[zero_jump].c = end;
        return true;
    }
    Status equal(std::uint32_t left, std::uint32_t right, std::uint32_t out, bool invert) {
        auto difference = literal(0);
        if (!difference) return jh::meta::unexpected{difference.error()};
        copy(left, *difference);
        emit(data(right), data(*difference));
        return booleanize(*difference, out, invert);
    }
    Status less(std::uint32_t left, std::uint32_t right, std::uint32_t out) {
        auto left_sign = literal(0);
        auto right_sign = literal(0);
        auto sign_delta = literal(0);
        auto different = literal(0);
        auto difference = literal(0);
        if (!left_sign || !right_sign || !sign_delta || !different || !difference)
            return jh::meta::unexpected{CompileError::program_too_large};
        auto status = sign_bit(left, *left_sign);
        if (!status) return status;
        status = sign_bit(right, *right_sign);
        if (!status) return status;
        copy(*left_sign, *sign_delta);
        emit(data(*right_sign), data(*sign_delta));
        copy(*left_sign, out);
        status = booleanize(*sign_delta, *different, false);
        if (!status) return status;
        if (result_.instructions.size() + 2 > max_memory_cells / 3)
            return jh::meta::unexpected{CompileError::program_too_large};
        const auto same_sign_test = pc();
        emit(data(layout_.zero), data(*different));
        const auto different_sign_jump = pc();
        result_.instructions.push_back({data(layout_.zero), data(layout_.zero), code(0)});
        result_.instructions[same_sign_test].c = code(pc());
        copy(left, *difference);
        emit(data(right), data(*difference));
        status = sign_bit(*difference, out);
        if (!status) return status;
        result_.instructions[different_sign_jump].c = code(pc());
        return true;
    }
    Status compare(o::BinaryOp operation, std::uint32_t left, std::uint32_t right, std::uint32_t out) {
        if (operation == o::BinaryOp::equal || operation == o::BinaryOp::not_equal)
            return equal(left, right, out, operation == o::BinaryOp::equal);
        const bool reverse = operation == o::BinaryOp::greater || operation == o::BinaryOp::greater_equal;
        auto status = reverse ? less(right, left, out) : less(left, right, out);
        if (!status) return status;
        if (operation == o::BinaryOp::less_equal || operation == o::BinaryOp::greater_equal) {
            auto same = literal(0);
            if (!same) return jh::meta::unexpected{same.error()};
            status = equal(left, right, *same, true);
            if (!status) return status;
            add(*same, out);
        }
        return true;
    }
    Status multiply(std::uint32_t left, std::uint32_t right, std::uint32_t out) {
        // One initialization, 31 doublings, one sign check and 31 fixed bit
        // tests. Runtime work is bounded by the Cell width, not the values.
        constexpr std::size_t instruction_count = 551;
        if (result_.instructions.size() + instruction_count > max_memory_cells / 3)
            return jh::meta::unexpected{CompileError::program_too_large};
        auto remaining = literal(0);
        auto sign = literal(0);
        auto top_bit = literal(std::numeric_limits<Cell>::min());
        if (!remaining || !sign || !top_bit)
            return jh::meta::unexpected{CompileError::program_too_large};
        std::array<std::uint32_t, 32> shifted{};
        for (auto& cell : shifted) {
            auto allocated = literal(0);
            if (!allocated) return jh::meta::unexpected{allocated.error()};
            cell = *allocated;
        }
        clear(out);
        copy(right, *remaining);
        copy(left, shifted[0]);
        for (std::size_t i = 1; i < shifted.size(); ++i) {
            copy(shifted[i - 1], shifted[i]);
            add(shifted[i - 1], shifted[i]);
        }
        auto checked = sign_bit(*remaining, *sign);
        if (!checked) return checked;
        const auto top_test = pc();
        emit(data(layout_.zero), data(*sign));
        emit(data(*top_bit), data(*remaining));
        add(shifted[31], out);
        result_.instructions[top_test].c = code(pc());
        for (int bit = 30; bit >= 0; --bit) {
            auto power = literal(static_cast<Cell>(std::uint32_t{1} << bit));
            auto comparison = literal(0);
            if (!power || !comparison)
                return jh::meta::unexpected{CompileError::program_too_large};
            copy(*power, *comparison);
            const auto bit_test = pc();
            emit(data(*remaining), data(*comparison));
            const auto skip = pc();
            result_.instructions.push_back({data(layout_.zero), data(layout_.zero), code(0)});
            result_.instructions[bit_test].c = code(pc());
            emit(data(*power), data(*remaining));
            add(shifted[static_cast<std::size_t>(bit)], out);
            result_.instructions[skip].c = code(pc());
        }
        return true;
    }
    Status local_jump(std::uint32_t& instruction) {
        if (too_large_ || result_.instructions.size() >= max_memory_cells / 3)
            return jh::meta::unexpected{CompileError::program_too_large};
        instruction = pc();
        result_.instructions.push_back({data(layout_.zero), data(layout_.zero), code(0)});
        return true;
    }
    Status local_test(std::uint32_t source, std::uint32_t destination, std::uint32_t& instruction) {
        if (too_large_ || result_.instructions.size() >= max_memory_cells / 3)
            return jh::meta::unexpected{CompileError::program_too_large};
        instruction = pc();
        emit(data(source), data(destination));
        return true;
    }
    Status nonpositive_magnitude(std::uint32_t source, std::uint32_t negative_flag,
                                 std::uint32_t out) {
        auto opposite = literal(0);
        if (!opposite) return jh::meta::unexpected{opposite.error()};
        copy(source, out);
        clear(*opposite);
        emit(data(source), data(*opposite));
        std::uint32_t normalize_test = 0, skip = 0;
        auto status = local_test(layout_.zero, negative_flag, normalize_test);
        if (!status) return status;
        status = local_jump(skip);
        if (!status) return status;
        result_.instructions[normalize_test].c = code(pc());
        copy(*opposite, out);
        if (too_large_) return jh::meta::unexpected{CompileError::program_too_large};
        result_.instructions[skip].c = code(pc());
        return true;
    }
    Status divide_or_modulo(std::uint32_t left, std::uint32_t right, std::uint32_t out,
                            bool remainder_result, o::SourceSiteId site,
                            bool divisor_nonzero) {
        Status status = true;
        if (!divisor_nonzero) {
            auto nonzero = literal(0);
            if (!nonzero) return jh::meta::unexpected{nonzero.error()};
            status = booleanize(right, *nonzero, false);
            if (!status) return status;
            std::uint32_t zero_test = 0, skip_trap = 0;
            status = local_test(layout_.zero, *nonzero, zero_test);
            if (!status) return status;
            status = local_jump(skip_trap);
            if (!status) return status;
            result_.instructions[zero_test].c = code(pc());
            status = trap(LanguageTrapReason::division_by_zero, site);
            if (!status || too_large_)
                return jh::meta::unexpected{status ? CompileError::program_too_large : status.error()};
            result_.instructions[skip_trap].c = code(pc());
        }

        auto left_sign = literal(0), right_sign = literal(0);
        auto dividend = literal(0), divisor = literal(0), quotient = literal(0);
        auto valid = literal(0), comparison = literal(0), negative = literal(0);
        auto minus_one = literal(-1);
        if (!left_sign || !right_sign || !dividend || !divisor || !quotient ||
            !valid || !comparison || !negative || !minus_one)
            return jh::meta::unexpected{CompileError::program_too_large};
        status = sign_bit(left, *left_sign);
        if (!status) return status;
        status = sign_bit(right, *right_sign);
        if (!status) return status;
        status = nonpositive_magnitude(left, *left_sign, *dividend);
        if (!status) return status;
        status = nonpositive_magnitude(right, *right_sign, *divisor);
        if (!status) return status;
        clear(*quotient);

        std::array<std::uint32_t, 32> table{}, weight{};
        for (std::size_t i = 0; i < table.size(); ++i) {
            auto value = literal(0), factor = literal(0);
            if (!value || !factor) return jh::meta::unexpected{CompileError::program_too_large};
            table[i] = *value;
            weight[i] = *factor;
        }
        copy(*divisor, table[0]);
        copy(*minus_one, weight[0]);
        for (std::size_t i = 1; i < table.size(); ++i) {
            copy(table[i - 1], table[i]);
            add(table[i - 1], table[i]);
            status = sign_bit(table[i], *valid);
            if (!status) return status;
            std::uint32_t invalid_test = 0, skip_invalid = 0;
            status = local_test(layout_.zero, *valid, invalid_test);
            if (!status) return status;
            copy(weight[i - 1], weight[i]);
            add(weight[i - 1], weight[i]);
            status = local_jump(skip_invalid);
            if (!status) return status;
            result_.instructions[invalid_test].c = code(pc());
            clear(table[i]);
            clear(weight[i]);
            if (too_large_) return jh::meta::unexpected{CompileError::program_too_large};
            result_.instructions[skip_invalid].c = code(pc());
        }
        for (int i = 31; i >= 0; --i) {
            const auto index = static_cast<std::size_t>(i);
            status = sign_bit(table[index], *valid);
            if (!status) return status;
            std::uint32_t invalid_test = 0, skip_take = 0, take_test = 0;
            status = local_test(layout_.zero, *valid, invalid_test);
            if (!status) return status;
            copy(table[index], *comparison);
            emit(data(*dividend), data(*comparison));
            status = sign_bit(*comparison, *negative);
            if (!status) return status;
            status = local_test(layout_.zero, *negative, take_test);
            if (!status) return status;
            status = local_jump(skip_take);
            if (!status) return status;
            result_.instructions[take_test].c = code(pc());
            emit(data(table[index]), data(*dividend));
            add(weight[index], *quotient);
            if (too_large_) return jh::meta::unexpected{CompileError::program_too_large};
            result_.instructions[invalid_test].c = code(pc());
            result_.instructions[skip_take].c = code(pc());
        }
        if (remainder_result) {
            auto opposite = literal(0);
            if (!opposite) return jh::meta::unexpected{opposite.error()};
            copy(*dividend, out);
            clear(*opposite);
            emit(data(*dividend), data(*opposite));
            std::uint32_t positive_test = 0, skip_negative = 0;
            status = local_test(layout_.zero, *left_sign, positive_test);
            if (!status) return status;
            status = local_jump(skip_negative);
            if (!status) return status;
            result_.instructions[positive_test].c = code(pc());
            copy(*opposite, out);
            if (too_large_) return jh::meta::unexpected{CompileError::program_too_large};
            result_.instructions[skip_negative].c = code(pc());
        } else {
            auto sign_delta = literal(0), same_sign = literal(0), opposite = literal(0);
            if (!sign_delta || !same_sign || !opposite)
                return jh::meta::unexpected{CompileError::program_too_large};
            copy(*left_sign, *sign_delta);
            emit(data(*right_sign), data(*sign_delta));
            status = booleanize(*sign_delta, *same_sign, true);
            if (!status) return status;
            copy(*quotient, out);
            clear(*opposite);
            emit(data(*quotient), data(*opposite));
            std::uint32_t different_test = 0;
            status = local_test(layout_.zero, *same_sign, different_test);
            if (!status) return status;
            copy(*opposite, out);
            if (too_large_) return jh::meta::unexpected{CompileError::program_too_large};
            result_.instructions[different_test].c = code(pc());
        }
        return true;
    }
    jh::meta::expected<std::uint32_t, CompileError> absolute_address(const Location& location) {
        if (location.dynamic) return location.data_cell;
        auto address = literal(0);
        if (!address) return jh::meta::unexpected{address.error()};
        result_.data_relocations.push_back({*address, data(location.data_cell)});
        return *address;
    }
    Status checked_array_address(const Location& base, std::uint32_t index,
                                  std::uint32_t destination, o::SourceSiteId site) {
        const auto& type = source_.types[base.type.value];
        const auto& layout = layout_.types[base.type.value];
        auto negative = literal(0);
        if (!negative) return jh::meta::unexpected{negative.error()};
        auto status = sign_bit(index, *negative);
        if (!status) return status;
        std::uint32_t nonnegative_test = 0;
        status = local_test(layout_.zero, *negative, nonnegative_test);
        if (!status) return status;
        status = trap(LanguageTrapReason::array_bounds, site);
        if (!status || too_large_) return jh::meta::unexpected{status ? CompileError::program_too_large : status.error()};
        result_.instructions[nonnegative_test].c = code(pc());

        auto length = literal(static_cast<Cell>(type.length));
        auto comparison = literal(0);
        if (!length || !comparison) return jh::meta::unexpected{CompileError::program_too_large};
        copy(*length, *comparison);
        std::uint32_t length_test = 0, skip_trap = 0;
        status = local_test(index, *comparison, length_test);
        if (!status) return status;
        status = local_jump(skip_trap);
        if (!status) return status;
        result_.instructions[length_test].c = code(pc());
        status = trap(LanguageTrapReason::array_bounds, site);
        if (!status || too_large_) return jh::meta::unexpected{status ? CompileError::program_too_large : status.error()};
        result_.instructions[skip_trap].c = code(pc());

        auto stride = literal(static_cast<Cell>(layout.element_stride));
        auto offset = literal(0);
        if (!stride || !offset) return jh::meta::unexpected{CompileError::program_too_large};
        status = multiply(index, *stride, *offset);
        if (!status) return status;
        auto start = absolute_address(base);
        if (!start) return jh::meta::unexpected{start.error()};
        copy(*start, destination);
        add(*offset, destination);
        if (too_large_) return jh::meta::unexpected{CompileError::program_too_large};
        return true;
    }
    void patch_operand(std::uint32_t address, std::uint32_t instruction, std::uint8_t component) {
        const auto word = code_cell(instruction, component);
        clear(layout_.scratch);
        emit(data(address), data(layout_.scratch));
        emit(word, word);
        emit(data(layout_.scratch), word);
    }
    Status dynamic_read_cell(std::uint32_t address, std::uint32_t destination) {
        if (result_.instructions.size() + 8 > max_memory_cells / 3)
            return jh::meta::unexpected{CompileError::program_too_large};
        auto negative = literal(0);
        if (!negative) return jh::meta::unexpected{negative.error()};
        const auto read_instruction = pc() + 5;
        patch_operand(address, read_instruction, 0);
        clear(*negative);
        emit(data(layout_.zero), data(*negative));
        clear(destination);
        emit(data(*negative), data(destination));
        return true;
    }
    Status dynamic_write_cell(std::uint32_t source, std::uint32_t address) {
        if (result_.instructions.size() + 16 > max_memory_cells / 3)
            return jh::meta::unexpected{CompileError::program_too_large};
        auto negative = literal(0);
        if (!negative) return jh::meta::unexpected{negative.error()};
        clear(*negative);
        emit(data(source), data(*negative));
        const auto clear_instruction = pc() + 12;
        const auto write_instruction = clear_instruction + 1;
        patch_operand(address, clear_instruction, 0);
        patch_operand(address, clear_instruction, 1);
        patch_operand(address, write_instruction, 1);
        emit(data(layout_.zero), data(layout_.zero));
        emit(data(*negative), data(layout_.zero));
        return true;
    }
    Status dynamic_read_region(std::uint32_t address, std::uint32_t destination,
                               std::uint32_t cells) {
        auto cursor = literal(0), one = literal(1);
        if (!cursor || !one) return jh::meta::unexpected{CompileError::program_too_large};
        copy(address, *cursor);
        for (std::uint32_t i = 0; i < cells; ++i) {
            auto status = dynamic_read_cell(*cursor, destination + i);
            if (!status) return status;
            if (i + 1 < cells) add(*one, *cursor);
        }
        if (too_large_) return jh::meta::unexpected{CompileError::program_too_large};
        return true;
    }
    Status dynamic_write_region(std::uint32_t source, std::uint32_t address,
                                std::uint32_t cells) {
        auto cursor = literal(0), one = literal(1);
        if (!cursor || !one) return jh::meta::unexpected{CompileError::program_too_large};
        copy(address, *cursor);
        for (std::uint32_t i = 0; i < cells; ++i) {
            auto status = dynamic_write_cell(source + i, *cursor);
            if (!status) return status;
            if (i + 1 < cells) add(*one, *cursor);
        }
        if (too_large_) return jh::meta::unexpected{CompileError::program_too_large};
        return true;
    }
    Status check_disjoint_pair(const Location& left, const Location& right,
                               o::SourceSiteId site) {
        if (!left.dynamic && !right.dynamic) {
            const auto left_end = left.data_cell + layout_.types[left.type.value].cells;
            const auto right_end = right.data_cell + layout_.types[right.type.value].cells;
            if (left.data_cell < right_end && right.data_cell < left_end)
                return trap(LanguageTrapReason::target_overlap, site);
            return true;
        }
        auto left_start = absolute_address(left), right_start = absolute_address(right);
        auto left_end = literal(0), right_end = literal(0);
        auto left_size = literal(static_cast<Cell>(layout_.types[left.type.value].cells));
        auto right_size = literal(static_cast<Cell>(layout_.types[right.type.value].cells));
        auto first = literal(0), second = literal(0);
        if (!left_start || !right_start || !left_end || !right_end ||
            !left_size || !right_size || !first || !second)
            return jh::meta::unexpected{CompileError::program_too_large};
        copy(*left_start, *left_end);
        add(*left_size, *left_end);
        copy(*right_start, *right_end);
        add(*right_size, *right_end);
        auto status = less(*left_start, *right_end, *first);
        if (!status) return status;
        status = less(*right_start, *left_end, *second);
        if (!status) return status;
        std::uint32_t first_test = 0, second_test = 0;
        status = local_test(layout_.zero, *first, first_test);
        if (!status) return status;
        status = local_test(layout_.zero, *second, second_test);
        if (!status) return status;
        status = trap(LanguageTrapReason::target_overlap, site);
        if (!status || too_large_)
            return jh::meta::unexpected{status ? CompileError::program_too_large : status.error()};
        result_.instructions[first_test].c = code(pc());
        result_.instructions[second_test].c = code(pc());
        return true;
    }
    Status call(const o::Call& operation) {
        if (operation.procedure >= source_.procedure_entry.size())
            return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        const auto& parameters = source_.procedure_parameters[operation.procedure];
        if (parameters.size() != operation.bindings.size())
            return jh::meta::unexpected{CompileError::arity_mismatch};
        for (std::size_t i = 0; i < parameters.size(); ++i) {
            const auto symbol = parameters[i];
            if (symbol >= layout_.formal_binding_addresses.size())
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
            const auto cells = layout_.types[source_.symbols[symbol].type.value].cells;
            if (const auto* snapshot =
                    std::get_if<o::SnapshotArgument>(&operation.bindings[i])) {
                copy_region(layout_.values[snapshot->value.value],
                            layout_.symbols[symbol], cells);
                if (const auto binding = layout_.formal_binding_addresses[symbol]) {
                    auto address = absolute_address(Location{layout_.symbols[symbol],
                        source_.symbols[symbol].type});
                    if (!address) return jh::meta::unexpected{address.error()};
                    copy(*address, *binding);
                }
            } else {
                const auto source = std::get<o::BorrowArgument>(operation.bindings[i]).source;
                if (source.value >= places_.size() || !places_[source.value] ||
                    !layout_.formal_binding_addresses[symbol])
                    return jh::meta::unexpected{CompileError::invalid_semantic_ast};
                auto address = absolute_address(*places_[source.value]);
                if (!address) return jh::meta::unexpected{address.error()};
                copy(*address, *layout_.formal_binding_addresses[symbol]);
            }
            if (too_large_) return jh::meta::unexpected{CompileError::program_too_large};
        }
        auto continuation = literal(0);
        if (!continuation) return jh::meta::unexpected{continuation.error()};
        copy(*continuation, layout_.procedure_returns[operation.procedure]);
        if (too_large_) return jh::meta::unexpected{CompileError::program_too_large};
        auto status = jump(source_.procedure_entry[operation.procedure]);
        if (!status) return status;
        result_.data_relocations.push_back({*continuation, code(pc())});
        const auto next = std::ranges::upper_bound(source_.procedure_entry,
            current_op_);
        const auto caller = static_cast<std::uint32_t>(
            next - source_.procedure_entry.begin());
        result_.source_calls.push_back({pc(), caller,
            operation.procedure + 1, source_.operations[current_op_].site.value});
        return true;
    }
    Status return_from_procedure() {
        std::optional<std::size_t> procedure;
        for (std::size_t i = 0; i < source_.procedure_entry.size(); ++i) {
            if (source_.procedure_entry[i] > current_op_) break;
            procedure = i;
        }
        if (!procedure) return jh::meta::unexpected{CompileError::invalid_semantic_ast};
        if (result_.instructions.size() + 5 > max_memory_cells / 3)
            return jh::meta::unexpected{CompileError::program_too_large};
        const auto return_instruction = pc() + 4;
        patch_operand(layout_.procedure_returns[*procedure], return_instruction, 2);
        result_.instructions.push_back({data(layout_.zero), data(layout_.zero), code(0)});
        return true;
    }
    [[nodiscard]] std::optional<std::uint32_t> field_offset(o::TypeId type, const std::string& name) const {
        const auto& fields = source_.types[type.value].fields;
        for (std::size_t i = 0; i < fields.size(); ++i)
            if (fields[i].name == name) return layout_.types[type.value].field_offsets[i];
        return std::nullopt;
    }
    Status lower(const o::Operation& operation) {
        const auto& node = operation.node;
        if (const auto* x = std::get_if<o::Scalar>(&node))
            return set_literal(layout_.values[x->out.value], x->value);
        if (const auto* x = std::get_if<o::LocateRoot>(&node)) {
            if (x->root >= layout_.formal_binding_addresses.size())
                return jh::meta::unexpected{CompileError::invalid_semantic_ast};
            if (const auto binding = layout_.formal_binding_addresses[x->root])
                places_[x->out.value] = Location{*binding,
                    source_.symbols[x->root].type, true};
            else places_[x->out.value] = Location{layout_.symbols[x->root],
                source_.symbols[x->root].type};
            return true;
        }
        if (const auto* x = std::get_if<o::LocateField>(&node)) {
            if (!places_[x->base.value]) return jh::meta::unexpected{CompileError::invalid_semantic_ast};
            const auto base = *places_[x->base.value];
            const auto offset = field_offset(base.type, x->field);
            if (!offset) return jh::meta::unexpected{CompileError::invalid_semantic_ast};
            if (base.dynamic) {
                const auto destination = layout_.places[x->out.value];
                copy(base.data_cell, destination);
                if (*offset != 0) {
                    auto distance = literal(static_cast<Cell>(*offset));
                    if (!distance) return jh::meta::unexpected{distance.error()};
                    add(*distance, destination);
                }
                places_[x->out.value] = Location{destination, source_.place_types[x->out.value], true};
            } else {
                places_[x->out.value] = Location{base.data_cell + *offset, source_.place_types[x->out.value]};
            }
            return true;
        }
        if (const auto* x = std::get_if<o::LocateIndex>(&node)) {
            if (!places_[x->base.value]) return jh::meta::unexpected{CompileError::invalid_semantic_ast};
            const auto destination = layout_.places[x->out.value];
            auto status = checked_array_address(*places_[x->base.value], layout_.values[x->index.value],
                                                destination, operation.site);
            if (!status) return status;
            places_[x->out.value] = Location{destination, source_.place_types[x->out.value], true};
            return true;
        }
        if (const auto* x = std::get_if<o::Read>(&node)) {
            if (!places_[x->place.value]) return jh::meta::unexpected{CompileError::invalid_semantic_ast};
            const auto& location = *places_[x->place.value];
            const auto count = layout_.types[source_.value_types[x->out.value].value].cells;
            if (location.dynamic)
                return dynamic_read_region(location.data_cell, layout_.values[x->out.value], count);
            copy_region(location.data_cell, layout_.values[x->out.value], count);
            return true;
        }
        if (const auto* x = std::get_if<o::CopyValue>(&node)) {
            copy_region(layout_.values[x->source.value], layout_.values[x->out.value],
                        layout_.types[source_.value_types[x->out.value].value].cells);
            return true;
        }
        if (const auto* x = std::get_if<o::PrepareValue>(&node)) {
            copy_region(layout_.values[x->source.value], layout_.values[x->out.value],
                        layout_.types[source_.value_types[x->out.value].value].cells);
            return true;
        }
        if (const auto* x = std::get_if<o::InitSymbol>(&node)) {
            const auto size = layout_.types[source_.symbols[x->symbol].type.value].cells;
            if (x->value) copy_region(layout_.values[x->value->value], layout_.symbols[x->symbol], size);
            else for (std::uint32_t i = 0; i < size; ++i) clear(layout_.symbols[x->symbol] + i);
            return true;
        }
        if (const auto* x = std::get_if<o::Commit>(&node)) {
            if (!places_[x->target.value]) return jh::meta::unexpected{CompileError::invalid_semantic_ast};
            const auto& location = *places_[x->target.value];
            const auto count = layout_.types[source_.value_types[x->prepared.value].value].cells;
            if (location.dynamic)
                return dynamic_write_region(layout_.values[x->prepared.value], location.data_cell, count);
            copy_region(layout_.values[x->prepared.value], location.data_cell, count);
            return true;
        }
        if (const auto* x = std::get_if<o::CheckDisjoint>(&node)) {
            if (x->targets.size() < 2) return true;
            for (std::size_t i = 0; i < x->targets.size(); ++i) {
                if (!places_[x->targets[i].value]) return jh::meta::unexpected{CompileError::invalid_semantic_ast};
                const auto left = *places_[x->targets[i].value];
                for (std::size_t j = 0; j < i; ++j) {
                    const auto right = *places_[x->targets[j].value];
                    auto status = check_disjoint_pair(left, right, operation.site);
                    if (!status) return status;
                }
            }
            return true;
        }
        if (const auto* x = std::get_if<o::Unary>(&node)) {
            if (x->op == o::UnaryOp::logical_not)
                return booleanize(layout_.values[x->operand.value], layout_.values[x->out.value], true);
            clear(layout_.values[x->out.value]);
            emit(data(layout_.values[x->operand.value]), data(layout_.values[x->out.value]));
            return true;
        }
        if (const auto* x = std::get_if<o::NormalizeBool>(&node))
            return booleanize(layout_.values[x->source.value], layout_.values[x->out.value], false);
        if (const auto* x = std::get_if<o::Binary>(&node)) {
            const auto left = layout_.values[x->left.value], right = layout_.values[x->right.value];
            const auto out = layout_.values[x->out.value];
            if (x->op >= o::BinaryOp::less) return compare(x->op, left, right, out);
            if (x->op == o::BinaryOp::multiply) return multiply(left, right, out);
            if (x->op == o::BinaryOp::divide || x->op == o::BinaryOp::modulo)
                return divide_or_modulo(left, right, out, x->op == o::BinaryOp::modulo,
                                        operation.site, x->divisor_nonzero);
            copy(left, out);
            if (x->op == o::BinaryOp::subtract) emit(data(right), data(out));
            else if (x->op == o::BinaryOp::add) add(right, out);
            else return jh::meta::unexpected{CompileError::unsupported_feature};
            return true;
        }
        if (const auto* x = std::get_if<o::ConstructArrayList>(&node)) {
            const auto stride = layout_.types[x->type.value].element_stride;
            for (std::size_t i = 0; i < x->elements.size(); ++i)
                copy_region(layout_.values[x->elements[i].value],
                            layout_.values[x->out.value] + static_cast<std::uint32_t>(i) * stride, stride);
            return true;
        }
        if (const auto* x = std::get_if<o::ConstructArrayRepeat>(&node)) {
            const auto stride = layout_.types[x->type.value].element_stride;
            for (std::uint32_t i = 0; i < x->count; ++i)
                copy_region(layout_.values[x->element.value], layout_.values[x->out.value] + i * stride, stride);
            return true;
        }
        if (const auto* x = std::get_if<o::ConstructRecord>(&node)) {
            for (const auto& [name, value] : x->fields) {
                const auto offset = field_offset(x->type, name);
                if (!offset) return jh::meta::unexpected{CompileError::invalid_semantic_ast};
                copy_region(layout_.values[value.value], layout_.values[x->out.value] + *offset,
                            layout_.types[source_.value_types[value.value].value].cells);
            }
            return true;
        }
        if (const auto* x = std::get_if<o::ExtractField>(&node)) {
            const auto offset = field_offset(source_.value_types[x->base.value], x->field);
            if (!offset) return jh::meta::unexpected{CompileError::invalid_semantic_ast};
            copy_region(layout_.values[x->base.value] + *offset, layout_.values[x->out.value],
                        layout_.types[source_.value_types[x->out.value].value].cells);
            return true;
        }
        if (const auto* x = std::get_if<o::CheckedIndexValue>(&node)) {
            const Location base{layout_.values[x->base.value], source_.value_types[x->base.value]};
            auto address = literal(0);
            if (!address) return jh::meta::unexpected{address.error()};
            auto status = checked_array_address(base, layout_.values[x->index.value],
                                                *address, operation.site);
            if (!status) return status;
            return dynamic_read_region(*address, layout_.values[x->out.value],
                                       layout_.types[source_.value_types[x->out.value].value].cells);
        }
        if (const auto* x = std::get_if<o::Jump>(&node)) return jump(x->target);
        if (const auto* x = std::get_if<o::Call>(&node)) return call(*x);
        if (std::holds_alternative<o::Return>(node)) return return_from_procedure();
        if (const auto* x = std::get_if<o::BranchFalse>(&node))
            return branch_zero(layout_.values[x->condition.value], x->target,
                               current_op_ + 1);
        if (const auto* x = std::get_if<o::BranchTrue>(&node))
            return branch_zero(layout_.values[x->condition.value],
                               current_op_ + 1, x->target);
        if (std::holds_alternative<o::Present>(node)) { emit_event(ControlTarget::present); return true; }
        if (std::holds_alternative<o::Yield>(node)) { emit_event(ControlTarget::yield); return true; }
        if (std::holds_alternative<o::WaitInput>(node)) { emit_event(ControlTarget::wait_input); return true; }
        if (std::holds_alternative<o::Halt>(node)) { emit_event(ControlTarget::halt); return true; }
        if (std::holds_alternative<o::Trap>(node))
            return trap(LanguageTrapReason::explicit_trap, operation.site);
        return jh::meta::unexpected{CompileError::unsupported_feature};
    }
};
} // namespace

jh::meta::expected<t::SymbolicProgram, CompileError>
OpMachineCodegen::generate(const o::Program& program) noexcept {
    auto layout = facio::compiler::backends::subleq_target::MachineLayoutBuilder::build(program);
    if (!layout) return jh::meta::unexpected{layout.error()};
    try { return Builder{program, std::move(*layout)}.run(); }
    catch (const std::bad_alloc&) { return jh::meta::unexpected{CompileError::out_of_memory}; }
    catch (...) { return jh::meta::unexpected{CompileError::internal_error}; }
}

} // namespace facio::compiler::backends::subleq_target
