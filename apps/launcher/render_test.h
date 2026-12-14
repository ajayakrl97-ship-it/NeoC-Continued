// `LarpNeo.exe --render-test <dir>`: every page of the launcher drawn into PNG files, light and dark, at
// 100% and 200%, from a made-up package folder written under <dir>\sample. No window is made, shown or
// focused: the pages are drawn by Direct2D into bitmaps in memory.
#pragma once

#include "util.h"

namespace larp::launcher {

// Answers 0 when every picture was written; <dir>\render-test.txt lists them.
[[nodiscard]] int render_test(const Path& out_dir);

}  // namespace larp::launcher
