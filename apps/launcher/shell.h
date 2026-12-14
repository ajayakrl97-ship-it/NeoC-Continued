// What the launcher asks of Windows outside its own window: starting larp.exe and waiting for it, running
// one of its commands and reading what it says, the one elevated action, the folder picker, opening a
// folder or a page, the display's modes and the one HTTPS request of the update check.
//
// Nothing here runs unless the player asked for it, the request of the update check included.
#pragma once

#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "launch.h"
#include "settings.h"
#include "util.h"

namespace larp::launcher {

// How a run of the game ended.
struct RunEnd {
  u32 exit_code = 0;
  // The crash file larp.exe wrote during this run (logs\crash-<date>-<time>.txt), and its first line.
  Path crash_file;
  std::string crash_line;
};

// Starts larp.exe as the plan says, with no console window of its own, stdout into the plan's log and
// stderr appended to it when the run ends, as launch.ps1 does, and after that one line of the launcher's
// own: `launcher: larp.exe exited 0xC0000409 after 812 s`. `started` is told the process id. Waits.
[[nodiscard]] Result<RunEnd> run_game(const LaunchPlan& plan, const std::function<void(u32)>& started);

// The newest logs\crash-*.txt in `logs` written at or after `since` (a FILETIME as one number; 0: any).
[[nodiscard]] std::optional<Path> newest_crash(const Path& logs, u64 since);
// The time now, as that number.
[[nodiscard]] u64 file_time_now();
// The local time of day now, as 14:02.
[[nodiscard]] std::string clock_text();
// A file's last write as local text (2026-12-09 14:02); empty when there is no such file.
[[nodiscard]] std::string file_time_text(const Path& file);

// Runs a program hidden and answers what it wrote (stdout and stderr together) with its exit code. The
// LARP_ variables are `env` alone, as for the game.
struct Said {
  u32 exit_code = 0;
  std::string text;
};
[[nodiscard]] Result<Said> run_and_read(const Path& exe, std::span<const std::wstring> args, const Path& cwd,
                                        const std::map<std::wstring, std::wstring>& env, u32 timeout_ms);

// Runs a program as administrator (Windows asks the player) and waits for it. The one place the launcher
// asks for more rights; called for the NVIDIA shader heap alone, on the button's click.
[[nodiscard]] Result<u32> run_elevated(const Path& exe, std::span<const std::wstring> args, void* owner);

// Explorer on a folder, the player's editor on a file.
void open_path(const Path& path);
// The player's browser on a page. Only an https address is ever opened.
void open_page(std::string_view url);
// The folder dialog. None when the player closed it.
[[nodiscard]] std::optional<Path> pick_folder(void* owner, std::wstring_view title);

// The modes of the main display, each size once, and its size now.
[[nodiscard]] std::vector<Mode> display_modes();
[[nodiscard]] Mode display_now();
// Whether Windows is set to dark for programs.
[[nodiscard]] bool system_dark();

// One HTTPS GET with a time limit, the launcher's User-Agent, no cookies and no credentials. Answers the
// body of a 200 (at most 2 MB).
[[nodiscard]] Result<std::string> https_get(std::wstring_view host, std::wstring_view path, u32 timeout_ms);

// The process's own environment as NAME=value strings.
[[nodiscard]] std::vector<std::wstring> own_environment();
// The folder the launcher's program is in.
[[nodiscard]] Path own_folder();

}  // namespace larp::launcher
