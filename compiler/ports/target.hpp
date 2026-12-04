#pragma once

#include "../domain/mid_ir/program.hpp"
#include <jh/meta>

#include <concepts>
#include <type_traits>

namespace facio::compiler::ports {

template <class T>
concept TargetBackend = requires(T& backend, const domain::mid_ir::Program& program) {
    typename T::Artifact;
    typename T::Error;
    requires std::is_enum_v<typename T::Error>;
    { backend.generate(program) } noexcept ->
        std::same_as<jh::meta::expected<typename T::Artifact, typename T::Error>>;
};

template <class T, class Input>
concept TargetLowering = requires(T& adapter, const Input& input) {
    typename T::Output;
    typename T::Error;
    requires std::is_enum_v<typename T::Error>;
    { adapter.lower(input) } noexcept ->
        std::same_as<jh::meta::expected<typename T::Output, typename T::Error>>;
};

template <class T, class Input>
concept TargetVerifier = requires(T& adapter, const Input& input) {
    typename T::Error;
    requires std::is_enum_v<typename T::Error>;
    { adapter.verify(input) } noexcept ->
        std::same_as<jh::meta::expected<bool, typename T::Error>>;
};

template <class T, class Input>
concept TargetCodegen = requires(T& adapter, const Input& input) {
    typename T::Output;
    typename T::Error;
    requires std::is_enum_v<typename T::Error>;
    { adapter.generate(input) } noexcept ->
        std::same_as<jh::meta::expected<typename T::Output, typename T::Error>>;
};

template <class T, class Input>
concept TargetAssembler = requires(T& adapter, const Input& input) {
    typename T::Output;
    typename T::Error;
    requires std::is_enum_v<typename T::Error>;
    { adapter.assemble(input) } noexcept ->
        std::same_as<jh::meta::expected<typename T::Output, typename T::Error>>;
};

} // namespace facio::compiler::ports
