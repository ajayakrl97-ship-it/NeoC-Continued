#include "larp/gpu/present_hooks.h"

#include <array>
#include <mutex>

namespace larp::gpu::present {

namespace {
std::mutex g_lock;
PresentHooks g_hooks;
}  // namespace

void set_present_hooks(const PresentHooks& hooks) noexcept {
  const std::lock_guard guard(g_lock);
  g_hooks = hooks;
}

PresentHooks present_hooks() noexcept {
  const std::lock_guard guard(g_lock);
  return g_hooks;
}

std::string format_template(std::string_view message, std::span<const std::string_view> args) {
  std::string out;
  out.reserve(message.size());
  for (;;) {
    const usize open = message.find('{');
    if (open == std::string_view::npos) break;
    out += message.substr(0, open);
    const std::string_view rest = message.substr(open + 1);
    const usize close = rest.find('}');
    bool placed = false;
    if (close != std::string_view::npos) {
      // usize::from_str: digits, with one `+` in front allowed.
      std::string_view digits = rest.substr(0, close);
      if (digits.starts_with('+')) digits.remove_prefix(1);
      usize index = 0;
      bool ok = !digits.empty();
      for (const char c : digits) {
        if (c < '0' || c > '9' || index > (~usize{0} - static_cast<usize>(c - '0')) / 10) {
          ok = false;
          break;
        }
        index = index * 10 + static_cast<usize>(c - '0');
      }
      if (ok && index < args.size()) {
        out += args[index];
        message = rest.substr(close + 1);
        placed = true;
      }
    }
    if (!placed) {
      out += '{';
      message = rest;
    }
  }
  out += message;
  return out;
}

std::string_view text(std::string_view key, std::string_view english) noexcept {
  const auto lookup = present_hooks().i18n_lookup;
  if (lookup != nullptr) {
    const std::string_view found = lookup(key);
    if (!found.empty()) return found;
  }
  return english;
}

}  // namespace larp::gpu::present
