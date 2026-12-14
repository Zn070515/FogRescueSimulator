#include "fogrescue/core/version.hpp"

#ifndef FOGRE_VERSION
#error "FOGRE_VERSION must be defined by the build system"
#endif

namespace fogrescue::core {

auto version() noexcept -> std::string_view
{
    return FOGRE_VERSION;
}

}  // namespace fogrescue::core
