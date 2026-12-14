// `LARP_HOST_NAME=<file name>`: the name the process' main module goes by while mods load (port of
// apps/larp host_name.rs, as the released source has it).
//
// Some proxy DLLs and mods only start in a host program they know: in `DllMain` they read their host's
// file name (`GetModuleFileNameW(NULL)`) and stay inactive in any other process. Windows takes that name
// from the loader's entry for the main module (`PEB.Ldr`, the entry whose base is
// `PEB.ImageBaseAddress`). While `mods::load_all` loads `winmm.dll` (a proxy beside `larp.exe`), MFG
// Unlocker and `mods\`, that entry's `FullDllName` and `BaseDllName` carry the configured file name, in
// the same folder; afterwards they are put back, so the program's own later uses of its path see the real
// one. Unset (the default), nothing changes.
//
// The launchers start the program with only their own LARP_ variables: the line `LARP_HOST_NAME=<name>` in
// `neo-switches.txt` beside larp.exe sets it (neo_switches.h).
#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "larp/core/base.h"

namespace larp::app::host_name {

// A file name only: no folder, drive or stream part, at most 200 UTF-16 units, and not `.`/`..`.
[[nodiscard]] bool valid(std::wstring_view name) noexcept;

// The folder part of `full` (up to and with its last separator) followed by `name`.
[[nodiscard]] std::wstring with_file_name(std::wstring_view full, std::wstring_view name);

// What a value of LARP_HOST_NAME asks for: the trimmed name when it is a usable one. `refused` gets the
// trimmed text of a value that is set and not a plain file name (the caller warns).
[[nodiscard]] std::optional<std::wstring> name_of(std::optional<std::wstring_view> value,
                                                  std::wstring* refused = nullptr);

// The main module's loader entry under another name (`rename_main_module`), and what `restore` puts back.
struct Renamed {
  u8* entry = nullptr;
  // The entry's two UNICODE_STRINGs as they were: length, maximum length, buffer.
  u16 full_length = 0, full_maximum = 0;
  wchar_t* full_buffer = nullptr;
  u16 base_length = 0, base_maximum = 0;
  wchar_t* base_buffer = nullptr;
};
// Shows the main module as `name` (same folder). None when its loader entry is not found.
[[nodiscard]] std::optional<Renamed> rename_main_module(std::wstring_view name);
void restore(const Renamed& renamed);

// Keeps the main module under LARP_HOST_NAME until destroyed (see `apply`).
class Guard {
 public:
  Guard() = default;
  Guard(Guard&& other) noexcept;
  Guard& operator=(Guard&& other) noexcept;
  Guard(const Guard&) = delete;
  Guard& operator=(const Guard&) = delete;
  ~Guard();

  // The name the main module is shown under (UTF-8), if LARP_HOST_NAME took effect.
  [[nodiscard]] const std::optional<std::string>& shown_as() const noexcept { return name_; }
  // Puts the real name back now.
  void reset() noexcept;

 private:
  friend Guard apply();
  std::optional<Renamed> renamed_;
  std::optional<std::string> name_;
};

// Shows the main module as LARP_HOST_NAME when that is set and usable.
//
// Call this before anything that can load a mod: a library loaded early (the NVIDIA API, for one) can pull
// in a `winmm.dll` proxy beside `larp.exe` as its own dependency, and the proxy reads the host's name
// once, when it loads.
[[nodiscard]] Guard apply();

}  // namespace larp::app::host_name
