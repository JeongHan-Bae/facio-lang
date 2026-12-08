#pragma once

#include "../domain/ast/program.hpp"
#include <facio/compiler/language.hpp>

#include <concepts>

namespace facio::compiler::ports {

using ParseResult = CompileOutcome<domain::ast::Program>;

template<class T>
concept Parser = requires(T& parser, const domain::TokenSequence& tokens) {
    { parser.parse(tokens) } noexcept -> std::same_as<ParseResult>;
};

} // namespace facio::compiler::ports
