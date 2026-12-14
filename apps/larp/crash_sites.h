// The game tables as names for crash reports: every code offset the tables
// of a build hold, with the path of its entry (`hooks.stream_pager.alloc`),
// so a report can say which known function of the title an address is in
// (larp/loader/crash_report.h).
//
// The tables are walked by the field lists their Debug printing uses
// (game/builds.h), once, before the title runs. A `Function` is a
// function's start; a `CallSite` or a `Load` an instruction inside one; any
// other plain offset is passed on as a number and kept only if the image
// has a function starting there.
#pragma once

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "larp/core/base.h"
#include "larp/game/debug.h"
#include "larp/game/hooks.h"
#include "larp/game/mips.h"
#include "larp/game/subrender.h"
#include "larp/loader/crash_report.h"

namespace larp::app::crash_sites {

class Collector {
 public:
  explicit Collector(std::vector<crash::Site>& out) noexcept : out_(&out) {}

  // Every offset of `table`, named from `name` down.
  template <game::DebugStruct T>
  void table(std::string_view name, const T& table) {
    path_.assign(name);
    value(table);
  }

 private:
  void add(usize rva, crash::SiteKind kind) {
    if (rva == 0 || rva > 0xFFFF'FFFFu) return;
    out_->push_back({static_cast<u32>(rva), kind, path_});
  }

  // A value under the entry `name` of the entry the path names now.
  template <class T>
  void under(std::string_view name, const T& v) {
    const usize len = path_.size();
    path_ += '.';
    path_ += name;
    value(v);
    path_.resize(len);
  }

  void value(const game::hooks::Function& v) { add(v.rva, crash::SiteKind::Function); }
  void value(const game::mips::CallSite& v) { add(v.rva, crash::SiteKind::Site); }
  void value(const game::hooks::Load& v) { add(v.rva, crash::SiteKind::Site); }
  void value(usize v) { add(v, crash::SiteKind::Value); }

  template <game::DebugStruct T>
  void value(const T& v) {
    v.debug_fields([this](std::string_view name, const auto& field) { this->under(name, field); });
  }
  template <game::DebugStruct T>
  void value(const T* v) {
    if (v != nullptr) value(*v);
  }
  template <class T>
  void value(const std::optional<T>& v) {
    if (v) value(*v);
  }
  template <class T, usize N>
  void value(std::span<T, N> v) {
    list(v.begin(), v.end());
  }
  template <class T, usize N>
  void value(const std::array<T, N>& v) {
    list(v.begin(), v.end());
  }
  // Anything else (a byte, a flag, a text, a pair) is no offset.
  template <class T>
    requires(!game::DebugStruct<T> && !std::is_same_v<T, usize>)
  void value(const T&) {}

  template <class It>
  void list(It first, It last) {
    using Element = std::remove_cvref_t<decltype(*first)>;
    // Not bytes of code and the like.
    if constexpr (!std::is_arithmetic_v<Element> || std::is_same_v<Element, usize>) {
      usize i = 0;
      for (; first != last; ++first, ++i) {
        const usize len = path_.size();
        path_ += '[';
        path_ += std::to_string(i);
        path_ += ']';
        value(*first);
        path_.resize(len);
      }
    }
  }

  std::vector<crash::Site>* out_;
  std::string path_;
};

// Where the retail build stops itself (a breakpoint, or its watchdog's write
// to address 0) for a cause that is known: the offsets and causes of the
// release's docs/troubleshooting-and-crashes.md. A report at one of them
// says the cause beside the address.
struct KnownTrap {
  u32 rva;
  std::string_view cause;
};
inline constexpr std::string_view kTrapsBuild = "b99f876b74d4a77f03af5f878223b27bd647b5c35a79d5decd9f716504239e93";
inline constexpr KnownTrap kKnownTraps[] = {
    {0x0247'af2d,
     "known cause: the title's check of its UI pool - the output size is one the pool was not sized for (the "
     "`resolution` of settings.ini; take it out, or use a listed size)"},
    {0x0221'9650,
     "known cause: the smaller console's mode has no room for `upscaler_mode = native`; use quality or lower, or "
     "the larger console's mode"},
    {0x03e4'2541, "known cause: a texture database file of the game folder is missing (an incomplete copy)"},
    {0x0223'7178, "known cause: the game's package was not mounted (a package file missing, renamed or elsewhere)"},
    {0x0223'7320, "known cause: the game's package was not mounted (a package file missing, renamed or elsewhere)"},
    {0x01ce'6e13, "known cause: a package file of the game folder is cut short or filled with zeros"},
    {0x029d'efb1, "known cause: a package file of the game folder is cut short or filled with zeros"},
    {0x04dc'bc9d,
     "known cause: the title has no audio output and an effect command buffer filled up (the playback device)"},
    {0x0221'5c35, "known cause: the title's watchdog - its main loop stood still for 30 seconds"},
    {0x023c'f683, "known cause: the title's watchdog - its main loop stood still for 30 seconds"},
};

// The named offsets of the build `blake3_hex`; empty for a build without tables.
inline std::vector<crash::Site> of_build(std::string_view blake3_hex) {
  std::vector<crash::Site> sites;
  Collector collector(sites);
  const game::hooks::Hooks* hooks = game::hooks::hooks(blake3_hex);
  if (hooks == nullptr) return sites;
  collector.table("hooks", *hooks);
  if (const game::mips::Mips* mips = game::mips::mips(blake3_hex)) collector.table("mips", *mips);
  // The recording threads' table is of the one build that has tables.
  collector.table("subrender", game::subrender::SUBRENDER);
  if (blake3_hex == kTrapsBuild) {
    for (const KnownTrap& trap : kKnownTraps) sites.push_back({trap.rva, crash::SiteKind::Trap, std::string(trap.cause)});
  }
  return sites;
}

}  // namespace larp::app::crash_sites
