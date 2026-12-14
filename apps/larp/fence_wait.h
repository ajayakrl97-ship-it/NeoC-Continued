// The title's fence wait without its spin (upstream larp #4477, ported): fence_wait.cpp.
#pragma once

#include <string_view>

#include "larp/core/base.h"

namespace larp::app::fence_wait {

// Detours the title's fence wait on the retail build, unless LARP_OPT_FENCE_WAIT=0. Before title code runs.
void install(std::string_view blake3_hex, uptr base);

}  // namespace larp::app::fence_wait
