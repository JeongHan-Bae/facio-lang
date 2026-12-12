#pragma once

#include "../lowering/frame_layout.hpp"

#include <string>

namespace facio::compiler::backends::gnu89_target {

struct Artifact {
    std::string source;
    FrameLayout layout;
};

} // namespace facio::compiler::backends::gnu89_target
