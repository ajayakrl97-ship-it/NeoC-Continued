// The launcher without the linked system check: "This PC" shows recommended-settings.txt, which larp.exe
// writes at each start (advice.h).
#include "advice.h"

namespace larp::launcher {

bool live_check_built() noexcept { return false; }

std::optional<PcReport> live_check(const Path&, const Options&, const Ini&, bool, bool, Flavor) { return std::nullopt; }

}  // namespace larp::launcher
