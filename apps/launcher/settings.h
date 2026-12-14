// The title's settings (data\<title>\settings.ini) as the launcher offers them. The file says itself what
// each key takes: larp.exe writes it with two comment lines above every key,
//
//   ; Frame-rate cap. Frames a second the title aims for ...
//   ; Values: default, 30, 40, 60. Takes effect at once. LARP_FRAME_RATE wins over it.
//   frame_rate = default
//
// and the launcher reads the label, the values, when a change takes effect and the variable that wins from
// those lines. So the lists and the check are the file's own, for either flavor and for a later build,
// and a key without such lines is shown as it is and not offered for a change.
#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "ini.h"
#include "util.h"

namespace larp::launcher {

struct SettingDef {
  std::string key;
  std::string label;
  std::string about;
  std::vector<std::string> values;  // `default` first; empty when the comment gives no list
  bool at_start = false;            // takes effect at the next start
  std::string env;                  // the variable that wins over the file; may be empty
  std::string value;                // the file's value now
};

// Every key of the file that has its two comment lines, in the file's order.
[[nodiscard]] std::vector<SettingDef> setting_defs(const Ini& settings);
// The values of a `Values:` comment line (`default, 0 to 4`, `default (off), off, on`); empty when the line
// lists none (a path, free text).
[[nodiscard]] std::vector<std::string> values_of(std::string_view comment);
// Whether the comment's list has the value (without regard to case).
[[nodiscard]] bool setting_valid(const SettingDef& def, std::string_view value) noexcept;

// The keys the launcher's Settings page shows, in its order, with the heading each group is under. A key
// the file does not have is passed over.
struct CommonKey {
  std::string_view key;
  std::string_view group;
};
[[nodiscard]] std::span<const CommonKey> common_keys() noexcept;

// A display mode of this PC.
struct Mode {
  u32 width = 0;
  u32 height = 0;
};
// What to say beside a resolution of the file's list, given the display's modes and its mode now:
// "this display's size", "fits this display", "ultrawide", "larger than this display" (joined by commas).
[[nodiscard]] std::string resolution_note(std::string_view value, std::span<const Mode> modes, Mode now);
// `2560x1440` as a size; a zero size for any other text.
[[nodiscard]] Mode mode_of(std::string_view text) noexcept;

}  // namespace larp::launcher
