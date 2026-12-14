// NeoC Dynamic Weather Engine (native C++23 port of VarIable Weather Everywhere).
// Default ON (opt out with LARP_VARIABLE_WEATHER=0; force a weather with LARP_WEATHER_FORCE=<name>).
#pragma once

#include <string_view>

#include "larp/core/base.h"

namespace larp::hle::weather {

using ToastFn = void (*)(std::string_view title, std::string_view detail);
void set_toast_hook(ToastFn fn) noexcept;

// Scans the mapped game image for script commands + verified 1.0.2.1 weather/script sites
// and hooks GET_GAME_TIMER via callhook::hook_entry. Safe no-op if disabled or sites don't match.
void install(uptr image_base);

}  // namespace larp::hle::weather
