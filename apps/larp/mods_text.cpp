// mods_text.h.
#include "mods_text.h"

#include <vector>

namespace larp::app::mods::text {

namespace {

constexpr bool high(wchar_t c) noexcept { return c >= 0xD800 && c <= 0xDBFF; }
constexpr bool low(wchar_t c) noexcept { return c >= 0xDC00 && c <= 0xDFFF; }
constexpr bool separator(wchar_t c) noexcept { return c == L'\\' || c == L'/'; }

constexpr bool white_space(wchar_t c) noexcept {
  return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0x85 || c == 0xA0 || c == 0x1680 ||
         (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
}

void put(std::string& out, u32 c) {
  if (c < 0x80) {
    out.push_back(static_cast<char>(c));
  } else if (c < 0x800) {
    out.push_back(static_cast<char>(0xC0 | (c >> 6)));
    out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
  } else if (c < 0x10000) {
    out.push_back(static_cast<char>(0xE0 | (c >> 12)));
    out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (c >> 18)));
    out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
  }
}

// UTF-8 of `v`; a surrogate without its pair as `lone` when that is not 0, else as its own three bytes.
std::string encoded(std::wstring_view v, u32 lone) {
  std::string out;
  out.reserve(v.size());
  for (usize i = 0; i < v.size(); ++i) {
    const wchar_t c = v[i];
    if (high(c) && i + 1 < v.size() && low(v[i + 1])) {
      put(out, 0x10000 + ((static_cast<u32>(c) - 0xD800) << 10) + (static_cast<u32>(v[i + 1]) - 0xDC00));
      ++i;
    } else if ((high(c) || low(c)) && lone != 0) {
      put(out, lone);
    } else {
      put(out, static_cast<u32>(c));
    }
  }
  return out;
}

// The length of a path's root: `C:`, `C:\`, `\\server\share`, `\\server\share\`, `\`; 0 for a relative one.
usize root_length(std::wstring_view path) noexcept {
  if (path.size() >= 2 && path[1] == L':') return path.size() >= 3 && separator(path[2]) ? 3 : 2;
  if (path.size() >= 2 && separator(path[0]) && separator(path[1])) {
    usize at = 2;
    for (int part = 0; part < 2; ++part) {
      while (at < path.size() && !separator(path[at])) ++at;
      if (part == 0 && at < path.size()) ++at;
    }
    return at < path.size() ? at + 1 : at;
  }
  return !path.empty() && separator(path[0]) ? 1 : 0;
}

// A path's parts after its root, without the empty ones and the `.` ones.
std::vector<std::wstring_view> parts(std::wstring_view path) {
  std::vector<std::wstring_view> out;
  path.remove_prefix(root_length(path));
  while (!path.empty()) {
    usize end = 0;
    while (end < path.size() && !separator(path[end])) ++end;
    const std::wstring_view part = path.substr(0, end);
    if (!part.empty() && part != L".") out.push_back(part);
    path.remove_prefix(end < path.size() ? end + 1 : end);
  }
  return out;
}

}  // namespace

bool well_formed(std::wstring_view v) noexcept {
  for (usize i = 0; i < v.size(); ++i) {
    if (high(v[i]) && i + 1 < v.size() && low(v[i + 1])) {
      ++i;
    } else if (high(v[i]) || low(v[i])) {
      return false;
    }
  }
  return true;
}

std::wstring_view trimmed(std::wstring_view v) noexcept {
  while (!v.empty() && white_space(v.front())) v.remove_prefix(1);
  while (!v.empty() && white_space(v.back())) v.remove_suffix(1);
  return v;
}

std::string lossy(std::wstring_view v) { return encoded(v, 0xFFFD); }

std::string os_bytes(std::wstring_view v) { return encoded(v, 0); }

std::string ascii_lower(std::string_view v) {
  std::string out(v);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

std::optional<std::wstring_view> file_name(std::wstring_view path) noexcept {
  path.remove_prefix(root_length(path));
  // A path's last part is what stands before its closing separators and `.` parts.
  for (;;) {
    while (!path.empty() && separator(path.back())) path.remove_suffix(1);
    if (path == L"." || (path.size() >= 2 && path.back() == L'.' && separator(path[path.size() - 2]))) {
      path.remove_suffix(1);
      continue;
    }
    break;
  }
  if (path.empty()) return std::nullopt;
  const usize slash = path.find_last_of(L"\\/");
  const std::wstring_view name = slash == std::wstring_view::npos ? path : path.substr(slash + 1);
  if (name == L"..") return std::nullopt;
  return name;
}

std::optional<std::wstring_view> extension(std::wstring_view path) noexcept {
  const std::optional<std::wstring_view> name = file_name(path);
  if (!name) return std::nullopt;
  const usize dot = name->rfind(L'.');
  if (dot == std::wstring_view::npos || dot == 0) return std::nullopt;
  return name->substr(dot + 1);
}

std::string file_stem(std::wstring_view path) {
  const std::optional<std::wstring_view> name = file_name(path);
  if (!name) return {};
  const usize dot = name->rfind(L'.');
  return lossy(dot == std::wstring_view::npos || dot == 0 ? *name : name->substr(0, dot));
}

std::optional<std::wstring> parent(std::wstring_view path) {
  const usize root = root_length(path);
  usize end = path.size();
  while (end > root && separator(path[end - 1])) --end;
  if (end == root) return std::nullopt;
  while (end > root && !separator(path[end - 1])) --end;
  while (end > root && separator(path[end - 1])) --end;
  return std::wstring(path.substr(0, end));
}

std::wstring join(std::wstring_view base, std::wstring_view name) {
  std::wstring out(base);
  const bool bare_drive = base.size() == 2 && base[1] == L':';
  if (!base.empty() && !separator(base.back()) && !bare_drive) out.push_back(L'\\');
  out.append(name);
  return out;
}

int compare_paths(std::wstring_view a, std::wstring_view b) {
  const auto order = [](std::wstring_view x, std::wstring_view y) {
    // `..` stands before every name (Rust's `Component::ParentDir` before `Normal`).
    if ((x == L"..") != (y == L"..")) return x == L".." ? -1 : 1;
    const int c = os_bytes(x).compare(os_bytes(y));
    return c < 0 ? -1 : c > 0 ? 1 : 0;
  };
  const usize root_a = root_length(a), root_b = root_length(b);
  if (const int c = order(a.substr(0, root_a), b.substr(0, root_b)); c != 0) return c;
  const std::vector<std::wstring_view> pa = parts(a), pb = parts(b);
  for (usize i = 0; i < pa.size() && i < pb.size(); ++i) {
    if (const int c = order(pa[i], pb[i]); c != 0) return c;
  }
  return pa.size() < pb.size() ? -1 : pa.size() > pb.size() ? 1 : 0;
}

}  // namespace larp::app::mods::text
