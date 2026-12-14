// apps/larp graphics_mode.h: the mode's bundle, what the player set standing over it, and `default`
// changing nothing; with hle::settings' start defaults, which carry the mode's settings values.
#include <windows.h>

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "check.h"
#include "../../../apps/larp/graphics_mode.h"
#include "../../../apps/larp/neo_switches.h"
#include "larp/game/settings.h"
#include "larp/hle/settings.h"

using namespace larp;
namespace gfxmode = larp::app::gfxmode;
namespace settings = larp::hle::settings;
using gfxmode::Mode;

namespace {

gfxmode::Env env_of(std::map<std::string, std::string, std::less<>> vars) {
  return [vars = std::move(vars)](std::string_view var) -> std::optional<std::string> {
    const auto at = vars.find(var);
    return at == vars.end() ? std::nullopt : std::optional<std::string>(at->second);
  };
}

const game::settings::Setting* option(std::string_view key) {
  for (const game::settings::Setting& s : game::settings::SETTINGS)
    if (s.key == key) return &s;
  return nullptr;
}

bool has_choice(const game::settings::Setting& s, std::string_view text) {
  for (const game::settings::Choice& c : s.choices)
    if (c.text == text) return true;
  return false;
}

u32 field(const std::vector<u8>& block, usize at) {
  u32 v;
  std::memcpy(&v, block.data() + at, 4);
  return v;
}
void put(std::vector<u8>& block, usize at, u32 v) { std::memcpy(block.data() + at, &v, 4); }

std::string bytes_of(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void write(const std::filesystem::path& path, std::string_view text) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

std::vector<settings::StartDefault> defaults_of(Mode mode) {
  std::vector<settings::StartDefault> out;
  for (const gfxmode::Entry& e : gfxmode::settings(mode)) out.push_back({std::string(e.name), std::string(e.value)});
  return out;
}

const settings::StartDefaultResult* result_of(const std::vector<settings::StartDefaultResult>& all,
                                              std::string_view key) {
  for (const settings::StartDefaultResult& r : all)
    if (r.def.key == key) return &r;
  return nullptr;
}

}  // namespace

TEST(graphics_mode_reads_its_variable) {
  bool unknown = true;
  CHECK(gfxmode::parse(std::nullopt, &unknown) == Mode::Default && !unknown);
  CHECK(gfxmode::parse("", &unknown) == Mode::Default && !unknown);
  CHECK(gfxmode::parse("default", &unknown) == Mode::Default && !unknown);
  CHECK(gfxmode::parse(" Low ", &unknown) == Mode::Low && !unknown);
  CHECK(gfxmode::parse("LOWEST", &unknown) == Mode::Lowest && !unknown);
  // A word that is no mode is the default, and said.
  CHECK(gfxmode::parse("potato", &unknown) == Mode::Default && unknown);
  CHECK(gfxmode::name(Mode::Default) == "default" && gfxmode::name(Mode::Low) == "low" &&
        gfxmode::name(Mode::Lowest) == "lowest");
}

TEST(graphics_mode_default_changes_nothing) {
  CHECK(gfxmode::switches(Mode::Default).empty());
  CHECK(gfxmode::settings(Mode::Default).empty());
  const gfxmode::SwitchPlan plan = gfxmode::plan_switches(Mode::Default, env_of({}));
  CHECK(plan.set.empty() && plan.stands.empty());
}

TEST(graphics_mode_bundles_name_real_switches_and_options) {
  for (const Mode mode : {Mode::Low, Mode::Lowest}) {
    CHECK(!gfxmode::switches(mode).empty());
    for (const gfxmode::Entry& e : gfxmode::switches(mode)) {
      // A switch of the start (larp/hle/perf_switch.h) or of the patch queue's table.
      bool known = e.name == "LARP_RESIDENCY_BY_CARD";
      for (const app::neo::Switch& s : app::neo::switches()) known = known || s.var == e.name;
      CHECK(known);
      CHECK(!e.value.empty() && !e.why.empty());
      // Never a switch whose patch is not in every flavor's default build.
      CHECK(e.name != "LARP_NEO_PAGER_PARK");
    }
    CHECK(!gfxmode::settings(mode).empty());
    for (const gfxmode::Entry& e : gfxmode::settings(mode)) {
      const game::settings::Setting* const s = option(e.name);
      REQUIRE(s != nullptr);
      CHECK(has_choice(*s, e.value));
      CHECK(!e.why.empty());
    }
  }
  // `lowest` has every key of `low`.
  for (const gfxmode::Entry& low : gfxmode::settings(Mode::Low)) {
    bool there = false;
    for (const gfxmode::Entry& lowest : gfxmode::settings(Mode::Lowest)) there = there || lowest.name == low.name;
    CHECK(there);
  }
}

TEST(graphics_mode_switches_leave_what_the_player_set) {
  const gfxmode::SwitchPlan all = gfxmode::plan_switches(Mode::Low, env_of({}));
  CHECK(all.set.size() == gfxmode::switches(Mode::Low).size() && all.stands.empty());
  // A value of the player's stands, also one that turns the switch off; blanks are "not set".
  const gfxmode::SwitchPlan some = gfxmode::plan_switches(
      Mode::Low, env_of({{"LARP_NEO_CARD_TRIM", "0"}, {"LARP_NEO_CARD_RESERVE", "  "}, {"LARP_OTHER", "1"}}));
  REQUIRE(some.stands.size() == 1);
  CHECK(some.stands[0].first == "LARP_NEO_CARD_TRIM" && some.stands[0].second == "0");
  CHECK(some.set.size() == all.set.size() - 1);
  for (const auto& [var, value] : some.set) CHECK(var != "LARP_NEO_CARD_TRIM" && value == "1");
}

TEST(graphics_mode_settings_are_start_defaults_and_the_file_wins) {
  const game::settings::Setting* const frame_rate = option("frame_rate");
  const game::settings::Setting* const resolution = option("resolution");
  REQUIRE(frame_rate != nullptr && resolution != nullptr);
  for (const game::settings::Setting& s : game::settings::SETTINGS)
    if (s.env) _putenv_s(std::string(*s.env).c_str(), "");
  _putenv_s("LARP_NATIVE_OUTPUT", "");
  _putenv_s("LARP_NATIVE_SIZE", "");
  const std::filesystem::path dir =
      std::filesystem::temp_directory_path() / ("larp_gfxmode_test_" + std::to_string(GetCurrentProcessId()));
  std::filesystem::create_directories(dir);
  const std::filesystem::path path = dir / "settings.ini";
  std::vector<u8> title(game::settings::BLOCK_SIZE, 0);
  put(title, resolution->target.width_at, 3840);
  put(title, resolution->target.height_at, 2160);
  put(title, frame_rate->target.at, 60);

  // No mode: nothing of ours goes into the title's block, and no result is kept.
  write(path, "[picture]\nframe_rate = default\n");
  settings::detail::reset_for_test();
  settings::load(path);
  CHECK(settings::start_default_results().empty());
  CHECK(!settings::running_text("frame_rate").has_value());
  std::vector<u8> block = title;
  settings::applying(block.data());
  CHECK(field(block, frame_rate->target.at) == 60 && field(block, resolution->target.width_at) == 3840);

  // `low` over a file at its defaults: the mode's values are used, and the file is not written.
  const std::string before = bytes_of(path);
  settings::detail::reset_for_test();
  settings::set_start_defaults(defaults_of(Mode::Low));
  settings::load(path);
  std::vector<settings::StartDefaultResult> results = settings::start_default_results();
  REQUIRE(results.size() == gfxmode::settings(Mode::Low).size());
  for (const settings::StartDefaultResult& r : results) CHECK(r.fate == settings::StartDefaultFate::Taken);
  CHECK(settings::running_text("frame_rate") == std::optional<std::string>("30"));
  CHECK(settings::running_text("resolution") == std::optional<std::string>("1920x1080"));
  block = title;
  settings::applying(block.data());
  CHECK(field(block, frame_rate->target.at) == 30);
  CHECK(field(block, resolution->target.width_at) == 1920 && field(block, resolution->target.height_at) == 1080);
  CHECK(bytes_of(path) == before);
  const std::string line = gfxmode::summary(Mode::Low, gfxmode::plan_switches(Mode::Low, env_of({})), results);
  CHECK(line.find("graphics mode low") != std::string::npos);
  CHECK(line.find("frame_rate = 30") != std::string::npos && line.find("LARP_NEO_CARD_TRIM=1") != std::string::npos);
  CHECK(line.find("left as you set them: nothing") != std::string::npos);

  // The player's value in the file wins; the other key still comes from the mode.
  write(path, "[picture]\nframe_rate = 40\n");
  settings::detail::reset_for_test();
  settings::set_start_defaults(defaults_of(Mode::Low));
  settings::load(path);
  results = settings::start_default_results();
  const settings::StartDefaultResult* rate = result_of(results, "frame_rate");
  const settings::StartDefaultResult* size = result_of(results, "resolution");
  REQUIRE(rate != nullptr && size != nullptr);
  CHECK(rate->fate == settings::StartDefaultFate::FileSet && rate->stands == "40");
  CHECK(size->fate == settings::StartDefaultFate::Taken);
  block = title;
  settings::applying(block.data());
  CHECK(field(block, frame_rate->target.at) == 40 && field(block, resolution->target.width_at) == 1920);
  CHECK(gfxmode::summary(Mode::Low, {}, results).find("frame_rate = 40 (settings.ini; the mode's is 30)") !=
        std::string::npos);

  // So does the option's variable (the launcher's frame_rate of options.ini).
  write(path, "[picture]\n");
  _putenv_s("LARP_FRAME_RATE", "60");
  settings::detail::reset_for_test();
  settings::set_start_defaults(defaults_of(Mode::Low));
  settings::load(path);
  results = settings::start_default_results();
  rate = result_of(results, "frame_rate");
  REQUIRE(rate != nullptr);
  CHECK(rate->fate == settings::StartDefaultFate::EnvFixed);
  block = title;
  settings::applying(block.data());
  CHECK(field(block, frame_rate->target.at) == 60);
  _putenv_s("LARP_FRAME_RATE", "");

  // A key or a value no option has is said and changes nothing.
  settings::detail::reset_for_test();
  settings::set_start_defaults({{"not_a_key", "1"}, {"frame_rate", "31"}, {"frame_rate", "default"}});
  settings::load(path);
  results = settings::start_default_results();
  REQUIRE(results.size() == 3);
  for (const settings::StartDefaultResult& r : results) CHECK(r.fate == settings::StartDefaultFate::NotAnOption);
  CHECK(!settings::running_text("frame_rate").has_value());

  settings::detail::reset_for_test();
  CHECK(settings::start_default_results().empty());
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
}
