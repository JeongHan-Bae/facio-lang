#pragma once

#include "json_program.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace subleq::runtime::adapters {
namespace {
constexpr std::size_t max_json_bytes = 32 * 1024 * 1024;
constexpr std::size_t max_json_nodes = 1'500'000;
constexpr int max_json_depth = 32;

std::string bounded_document(std::istream& input) {
    std::string text;
    std::array<char, 8192> chunk{};
    while (input) {
        input.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        const auto read = static_cast<std::size_t>(input.gcount());
        if (read > max_json_bytes - text.size())
            throw std::runtime_error("program image JSON exceeds 32 MiB");
        text.append(chunk.data(), read);
    }
    if (input.bad()) throw std::runtime_error("cannot read program image JSON");
    return text;
}

std::uint32_t unsigned_cell(const nlohmann::json& value) {
    if (value.is_number_unsigned()) {
        const auto number = value.get<std::uint64_t>();
        if (number <= std::numeric_limits<std::uint32_t>::max())
            return static_cast<std::uint32_t>(number);
    } else if (value.is_number_integer()) {
        const auto number = value.get<std::int64_t>();
        if (number >= 0 && number <= std::numeric_limits<std::uint32_t>::max())
            return static_cast<std::uint32_t>(number);
    }
    throw std::runtime_error("unsigned field is outside uint32 range");
}

Cell signed_cell(const nlohmann::json& value) {
    if (value.is_number_unsigned()) {
        const auto number = value.get<std::uint64_t>();
        if (number <= static_cast<std::uint64_t>(std::numeric_limits<Cell>::max()))
            return static_cast<Cell>(number);
    } else if (value.is_number_integer()) {
        const auto number = value.get<std::int64_t>();
        if (number >= std::numeric_limits<Cell>::min() &&
            number <= std::numeric_limits<Cell>::max())
            return static_cast<Cell>(number);
    }
    throw std::runtime_error("image value is outside int32 range");
}

} // namespace

ProgramImage read_program(std::istream& input) {
    const auto source = bounded_document(input);
    std::size_t parsed_nodes = 0;
    const auto document = nlohmann::json::parse(source,
        [&parsed_nodes](int depth, nlohmann::json::parse_event_t event, nlohmann::json&) {
            if (depth > max_json_depth ||
                ((event == nlohmann::json::parse_event_t::object_start ||
                  event == nlohmann::json::parse_event_t::array_start) &&
                 depth >= max_json_depth))
                throw std::runtime_error("program image JSON exceeds nesting limit");
            if (event == nlohmann::json::parse_event_t::object_start ||
                event == nlohmann::json::parse_event_t::array_start ||
                event == nlohmann::json::parse_event_t::value) {
                if (++parsed_nodes > max_json_nodes)
                    throw std::runtime_error("program image JSON exceeds node limit");
            }
            return true;
        });
    if (document.at("format") != "subleq-program")
        throw std::runtime_error("unsupported program image format");
    if (unsigned_cell(document.at("machine").at("cell_bits")) != cell_bits)
        throw std::runtime_error("unsupported cell width");
    ProgramImage program;
    program.format = unsigned_cell(document.at("version"));
    program.abi = unsigned_cell(document.at("abi"));
    program.memory_cells = unsigned_cell(document.at("machine").at("memory_cells"));
    program.entry_point = unsigned_cell(document.at("machine").at("entry_point"));
    if (!document.at("image").is_array()) throw std::runtime_error("image must be an array");
    if (document.at("image").size() > max_memory_cells)
        throw std::runtime_error("image exceeds machine memory limit");
    for (const auto& value : document.at("image")) program.image.push_back(signed_cell(value));
    if (document.contains("exports")) {
        if (!document.at("exports").is_object() ||
            document.at("exports").size() > max_export_bindings)
            throw std::runtime_error("exports exceed machine resource limit");
        for (auto item = document.at("exports").begin(); item != document.at("exports").end(); ++item)
            program.exports.push_back({item.key(), unsigned_cell(item.value().at("address")),
                                       unsigned_cell(item.value().at("length")),
                                       item.value().at("type").get<std::string>(),
                                       item.value().at("access").get<std::string>()});
        std::ranges::sort(program.exports, [](const auto& left, const auto& right) {
            return std::lexicographical_compare(left.name.begin(), left.name.end(),
                right.name.begin(), right.name.end(),
                [](unsigned char a, unsigned char b) { return a < b; });
        });
    }
    if (document.contains("source_sites")) {
        if (!document.at("source_sites").is_array())
            throw std::runtime_error("source_sites must be an array");
        if (document.at("source_sites").size() > max_source_sites)
            throw std::runtime_error("source_sites exceed machine resource limit");
        for (const auto& site : document.at("source_sites"))
            program.source_sites.push_back({unsigned_cell(site.at("begin")),
                                            unsigned_cell(site.at("end"))});
    }
    if (document.contains("diagnostic") && !document.at("diagnostic").is_null()) {
        const auto& diagnostic = document.at("diagnostic");
        program.diagnostic = DiagnosticDescriptor{
            unsigned_cell(diagnostic.at("reason_address")),
            unsigned_cell(diagnostic.at("site_address"))};
    }
    if (document.contains("source_calls") && !document.at("source_calls").is_null()) {
        const auto& metadata = document.at("source_calls");
        if (!metadata.at("procedures").is_array() ||
            !metadata.at("calls").is_array() ||
            metadata.at("procedures").size() > max_source_sites ||
            metadata.at("calls").size() > max_source_sites)
            throw std::runtime_error("source call metadata exceeds resource limit");
        SourceCallMetadata parsed;
        for (const auto& procedure : metadata.at("procedures")) {
            std::optional<std::uint32_t> source_id;
            if (!procedure.at("source_id").is_null())
                source_id = unsigned_cell(procedure.at("source_id"));
            parsed.procedures.push_back({
                unsigned_cell(procedure.at("entry_point")),
                unsigned_cell(procedure.at("return_address_cell")),
                source_id, procedure.at("source_name").get<std::string>()});
        }
        for (const auto& call : metadata.at("calls"))
            parsed.calls.push_back({
                unsigned_cell(call.at("continuation_point")),
                unsigned_cell(call.at("caller_owner")),
                unsigned_cell(call.at("callee_owner")),
                unsigned_cell(call.at("source_site_id"))});
        program.source_calls = std::move(parsed);
    }
    return program;
}

} // namespace subleq::runtime::adapters
