#include "settings.h"

#include <charconv>
#include <format>

namespace larp::launcher {

namespace {

constexpr std::string_view kValues = "Values: ";
constexpr std::string_view kTakes = ". Takes effect";

std::optional<int> whole(std::string_view text) noexcept {
  int n = 0;
  const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), n);
  if (ec != std::errc{} || end != text.data() + text.size()) return std::nullopt;
  return n;
}

}  // namespace

std::vector<std::string> values_of(std::string_view comment) {
  std::vector<std::string> out;
  const usize from = comment.find(kValues);
  if (from == std::string_view::npos) return out;
  std::string_view list = comment.substr(from + kValues.size());
  if (const usize to = list.find(kTakes); to != std::string_view::npos) list = list.substr(0, to);
  while (!list.empty()) {
    const usize comma = list.find(", ");
    std::string_view item = trim(list.substr(0, comma));
    list = comma == std::string_view::npos ? std::string_view() : list.substr(comma + 2);
    // `default (off)`: the word before the note.
    if (const usize note = item.find(" ("); note != std::string_view::npos && item.ends_with(')'))
      item = item.substr(0, note);
    if (item.empty()) continue;
    // `0 to 30`: every whole number of the range.
    if (const usize to = item.find(" to "); to != std::string_view::npos) {
      const std::optional<int> lo = whole(item.substr(0, to));
      const std::optional<int> hi = whole(item.substr(to + 4));
      if (lo && hi && *lo <= *hi && *hi - *lo <= 256) {
        for (int v = *lo; v <= *hi; ++v) out.push_back(std::to_string(v));
        continue;
      }
    }
    // Free text ("a folder's path") is no value to choose.
    if (item.starts_with("a ") || item.starts_with("an ")) return {};
    out.emplace_back(item);
  }
  return out;
}

std::vector<SettingDef> setting_defs(const Ini& settings) {
  std::vector<SettingDef> out;
  for (const Ini::Entry& entry : settings.entries()) {
    const std::vector<std::string> comments = settings.comments_above(entry.key);
    if (comments.empty()) continue;
    SettingDef def;
    def.key = entry.key;
    def.value = entry.value;
    std::string first;
    for (const std::string& line : comments) {
      if (line.starts_with(kValues)) {
        def.values = values_of(line);
        def.at_start = line.find("Takes effect at the next start") != std::string::npos;
        if (const usize wins = line.find(" wins"); wins != std::string::npos) {
          const usize from = line.rfind(' ', wins - 1);
          if (from != std::string::npos && line.compare(from + 1, 5, "LARP_") == 0)
            def.env = line.substr(from + 1, wins - from - 1);
        }
      } else {
        if (!first.empty()) first += ' ';
        first += line;
      }
    }
    if (def.values.empty()) continue;
    const usize dot = first.find(". ");
    def.label = first.substr(0, dot);
    if (dot != std::string::npos) def.about = first.substr(dot + 2);
    // A key is in the file once; were it there twice, the last line is the one read.
    bool again = false;
    for (SettingDef& have : out) {
      if (!same_text(have.key, def.key)) continue;
      have = def;
      again = true;
    }
    if (!again) out.push_back(std::move(def));
  }
  return out;
}

bool setting_valid(const SettingDef& def, std::string_view value) noexcept {
  for (const std::string& v : def.values)
    if (same_text(v, value)) return true;
  return false;
}

std::span<const CommonKey> common_keys() noexcept {
  static constexpr CommonKey kKeys[] = {
      {"resolution", "Picture"},
      {"frame_rate", "Picture"},
      {"upscaler", "Upscaling"},
      {"upscaler_mode", "Upscaling"},
      {"upscaler_sharpening", "Upscaling"},
      {"frame_generation", "Frame generation"},
      {"frame_generator", "Frame generation"},
      {"reflex", "Frame generation"},
      {"anti_lag", "Frame generation"},
      {"texture_detail", "Card memory"},
      {"rt_directional_shadows", "Ray tracing"},
      {"rt_local_shadows", "Ray tracing"},
      {"rt_lod_light_shadows", "Ray tracing"},
      {"rt_dynamic_shadows", "Ray tracing"},
      {"bvh_quality", "Ray tracing"},
  };
  return kKeys;
}

Mode mode_of(std::string_view text) noexcept {
  const usize x = text.find('x');
  if (x == std::string_view::npos) return {};
  const std::optional<int> w = whole(text.substr(0, x));
  const std::optional<int> h = whole(text.substr(x + 1));
  if (!w || !h || *w <= 0 || *h <= 0) return {};
  return {static_cast<u32>(*w), static_cast<u32>(*h)};
}

std::string resolution_note(std::string_view value, std::span<const Mode> modes, Mode now) {
  const Mode m = mode_of(value);
  if (m.width == 0) return {};
  std::string out;
  const auto add = [&](std::string_view text) {
    if (!out.empty()) out += ", ";
    out += text;
  };
  bool listed = false;
  for (const Mode& have : modes) listed = listed || (have.width == m.width && have.height == m.height);
  if (now.width != 0 && m.width == now.width && m.height == now.height) add("this display's size");
  else if (now.width != 0 && (m.width > now.width || m.height > now.height)) add("larger than this display");
  else if (listed) add("a mode of this display");
  else if (now.width != 0) add("fits this display");
  // 21:9 and wider.
  if (u64{m.width} * 9 >= u64{m.height} * 21 - u64{m.height} / 2) add("ultrawide");
  return out;
}

}  // namespace larp::launcher
