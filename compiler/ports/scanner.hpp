#pragma once

#include "../domain/tokens/token.hpp"
#include <facio/compiler/language.hpp>

#include <concepts>
#include <string_view>

namespace facio::compiler::ports {

using ScanResult = jh::meta::expected<domain::TokenSequence, CompileError>;

template<class T>
concept Scanner = requires(T& scanner, std::string_view source) {
    { scanner.scan(source) } noexcept -> std::same_as<ScanResult>;
};

} // namespace facio::compiler::ports
