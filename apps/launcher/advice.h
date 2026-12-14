// "This PC": the system check's findings and what it recommends, as the launcher shows and applies them.
//
// The check itself is the program's (apps/larp/syscheck.h): it is the one place the PC is asked and the
// advice is made. The launcher takes its result in one of two ways and shows both the same:
//   - from recommended-settings.txt, which larp.exe writes beside options.ini at each start (report_of_file);
//   - from the module linked into the launcher (advice_syscheck.cpp, where the build has it), which asks
//     the PC now, with the choices options.ini and settings.ini hold.
//
// Applying is the launcher's own part and is only ever done on the player's confirmation: the exact
// changes are listed first (plan_apply), a value the player set stays unless they tick it, every comment
// and unknown key of both files stays, and each file changed is copied to <name>.bak first (apply).
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ini.h"
#include "launch.h"
#include "util.h"

namespace larp::launcher {

enum class Where : unsigned char { OptionsIni, SettingsIni, Fix };

struct AdviceItem {
  Where where = Where::Fix;
  std::string key;    // empty for a fix
  std::string value;  // the recommended value; for a fix, what to do
  std::string why;
  std::string has;       // what the player has now, where the check knew it
  bool by_mode = false;  // the recommended graphics mode gives this by itself
};

struct PcReport {
  // The findings: `card`, `processor`, `memory` ... with their text.
  std::vector<std::pair<std::string, std::string>> facts;
  std::vector<AdviceItem> items;
  std::vector<std::string> notes;
  std::string source;  // where it is from, for the page: "this PC, asked now" or the file's date
};

// recommended-settings.txt as larp.exe writes it.
[[nodiscard]] Result<PcReport> report_of_file(std::string_view text);

// The recommended graphics mode: the options.ini item of that key; empty when the check names none.
[[nodiscard]] std::string recommended_mode(const PcReport& report);

struct Change {
  Where where = Where::OptionsIni;
  std::string key;
  std::string from;  // the file's value now (`default` for a settings.ini key the file leaves out)
  std::string to;
  std::string why;
  bool yours = false;    // `from` is a value the player set: not ticked unless they tick it
  bool by_mode = false;  // covered by the graphics mode when that is applied too: not ticked
  bool possible = true;  // false: the file is not there, or does not take the key
  std::string blocked;   // why not, when not possible
  bool ticked = false;   // what Apply writes
};

// The changes the advice asks for, each against the file's value now. A recommendation the file already
// has is left out. `settings` may be empty (no settings.ini yet).
[[nodiscard]] std::vector<Change> plan_apply(const PcReport& report, const Ini& options, const Ini& settings,
                                             bool have_settings, Flavor flavor);

// The lines of the preview for a change: `graphics_mode: default -> low`.
[[nodiscard]] std::string change_text(const Change& change);

// Writes the ticked changes into the two texts. Nothing but the values on their lines differs afterwards.
void apply_to(const std::vector<Change>& changes, Ini& options, Ini& settings);

// The ticked changes into the files: a backup of each file that changes, then the file. Answers the
// files written.
[[nodiscard]] Result<std::vector<Path>> apply(const std::vector<Change>& changes, const Path& options_ini,
                                              const Path& settings_ini);

// The system check linked into the launcher (advice_syscheck.cpp), where the build has it: asks this PC
// now and makes the advice for the choices the two files hold. Without it (advice_file.cpp) the answer is
// none and the page shows what larp.exe wrote at its last start.
[[nodiscard]] bool live_check_built() noexcept;
[[nodiscard]] std::optional<PcReport> live_check(const Path& game_dir, const Options& options, const Ini& settings,
                                                 bool have_settings, bool series_s, Flavor flavor);

}  // namespace larp::launcher
