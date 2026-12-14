// What `larp run` tells the crash reports about the run, once, before the
// title starts (larp/loader/crash_report.h): where crash files go, which
// image is the title's, the game tables' names for its code, and the lines
// a crash file repeats from the start of the log (build, resolution, the
// options set).
#pragma once

#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

#include "crash_sites.h"
#include "edition.h"
#include "larp/core/base.h"
#include "larp/core/platform.h"
#include "larp/hle/modules/files.h"
#include "larp/hle/runtime.h"
#include "larp/hle/settings.h"
#include "larp/loader/crash_report.h"
#include "larp/loader/image.h"

namespace larp::app::crashinfo {

// Crash files go beside the play log: the `logs` folder of the folder the
// program was started in (both launchers start it there and write
// logs\play.log), else `fallback` (the title's data folder).
inline Path crash_dir(const Path& fallback) {
  std::error_code ec;
  const Path logs = std::filesystem::current_path(ec) / "logs";
  if (!ec && std::filesystem::is_directory(logs, ec)) return logs;
  return fallback;
}

// The settings file's lines that set something, on one line.
inline std::string options_set(const Path& settings) {
  std::ifstream in(settings, std::ios::binary);
  std::string out;
  for (std::string line; std::getline(in, line);) {
    const usize comment = line.find_first_of(";#");
    if (comment != std::string::npos) line.resize(comment);
    while (!line.empty() && (line.back() == ' ' || line.back() == '\t' || line.back() == '\r')) line.pop_back();
    const usize first = line.find_first_not_of(" \t");
    if (first == std::string::npos || line.find('=') == std::string::npos) continue;
    if (!out.empty()) out += ", ";
    out.append(line, first);
  }
  return out.empty() ? std::string("every option at default (the title's own values)") : out;
}

// The LARP_ switches of the environment, on one line (the C runtime's wide
// environment, which a `wmain` program has).
inline std::string switches_set() {
  std::string out;
  if (_wenviron == nullptr) return out;
  for (wchar_t** at = _wenviron; *at != nullptr; ++at) {
    const std::wstring_view entry(*at);
    if (!entry.starts_with(L"LARP_")) continue;
    if (!out.empty()) out += ' ';
    const std::u8string text = Path(entry).u8string();
    out.append(text.begin(), text.end());
  }
  return out;
}

inline void describe_run(const loader::LoadedImage& image, std::string_view blake3_hex, const Path& images_dir,
                         const Path& fallback_dir) {
  crash::set_crash_dir(crash_dir(fallback_dir));
  crash::set_title_image(image.base());
  crash::set_title_image_dir(images_dir);
  crash::set_known_sites(crash_sites::of_build(blake3_hex));
  crash::set_path_translator(&hle::files::translate);
  crash::set_summary("build", std::format("{}, {}", edition::build(), edition::kName));
  crash::set_summary("title", std::format("{:08X}, executable {}", hle::runtime::title().id, blake3_hex));
  const auto size = hle::settings::output_size();
  crash::set_summary("resolution",
                     size ? std::format("{}x{}", size->first, size->second) : std::string("the title's own"));
  crash::set_summary("settings", options_set(hle::runtime::title().settings_file()));
  crash::set_summary("switches", switches_set());
}

}  // namespace larp::app::crashinfo
