// The title's own ray-tracing denoisers, switched off in its code for DLSS Ray Reconstruction to take the raw
// signal (Clancy's title_denoisers, ported for the Neo RR project): title_denoisers.cpp.
#pragma once

#include <string_view>

#include "larp/core/base.h"

namespace larp::app::title_denoisers {

// LARP_NEO_TITLE_DENOISERS: on (default: the title's own, nothing written) | reflections (the reflections'
// spatial filter and blur off) | reflections_raw (also the reflections' temporal history) | off (also GI's
// temporal history). Only on the retail build the patches are for, each site checked before it is written.
// Before title code runs.
void install(std::string_view blake3_hex, uptr base);

}  // namespace larp::app::title_denoisers
