#pragma once

#include <jh/meta>

#include <concepts>
#include <ostream>
#include <type_traits>

namespace facio::compiler::ports {

template <class T, class Artifact>
concept ArtifactWriter = requires(T& writer, const Artifact& artifact, std::ostream& output) {
    typename T::Error;
    requires std::is_enum_v<typename T::Error>;
    { writer.write(artifact, output) } noexcept ->
        std::same_as<jh::meta::expected<bool, typename T::Error>>;
};

} // namespace facio::compiler::ports
