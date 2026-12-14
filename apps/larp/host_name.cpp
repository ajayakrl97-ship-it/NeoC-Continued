// `LARP_HOST_NAME` (host_name.h; port of apps/larp host_name.rs).
#include "host_name.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <new>
#include <utility>

#include <intrin.h>
#include <windows.h>

#include "larp/core/log.h"
#include "mods_text.h"

namespace larp::app::host_name {

namespace {

constexpr std::string_view kModule = "larp::host_name";

// `UNICODE_STRING`.
struct UnicodeString {
  u16 length;
  u16 maximum_length;
  wchar_t* buffer;
};

// x64 layouts (stable since Windows XP x64, and Wine's).
constexpr usize kPebImageBase = 0x10;
constexpr usize kPebLdr = 0x18;
constexpr usize kLdrInLoadOrder = 0x10;
constexpr usize kEntryDllBase = 0x30;
constexpr usize kEntryFullName = 0x48;
constexpr usize kEntryBaseName = 0x58;

using LockFn = LONG(NTAPI*)(ULONG, ULONG*, ULONG_PTR*);
using UnlockFn = LONG(NTAPI*)(ULONG, ULONG_PTR);

// The loader lock, held while the entry's names are swapped, so that no other thread's loader call reads
// a half-written pair.
class LoaderLock {
 public:
  LoaderLock() noexcept {
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (ntdll == nullptr) return;
    const FARPROC lock = GetProcAddress(ntdll, "LdrLockLoaderLock");
    const FARPROC unlock = GetProcAddress(ntdll, "LdrUnlockLoaderLock");
    if (lock == nullptr || unlock == nullptr) return;
    ULONG_PTR cookie = 0;
    // Flags 0 (wait, return status), no state out.
    if (reinterpret_cast<LockFn>(reinterpret_cast<void*>(lock))(0, nullptr, &cookie) < 0) return;
    unlock_ = reinterpret_cast<UnlockFn>(reinterpret_cast<void*>(unlock));
    cookie_ = cookie;
  }
  ~LoaderLock() {
    if (unlock_ != nullptr) unlock_(0, cookie_);
  }
  LoaderLock(const LoaderLock&) = delete;
  LoaderLock& operator=(const LoaderLock&) = delete;
  [[nodiscard]] bool held() const noexcept { return unlock_ != nullptr; }

 private:
  UnlockFn unlock_ = nullptr;
  ULONG_PTR cookie_ = 0;
};

template <class T>
T read_at(const u8* at) noexcept {
  T v;
  std::memcpy(&v, at, sizeof v);
  return v;
}

// The loader entry of the main module. Called with the loader lock held.
u8* main_entry() noexcept {
  // On x64 Windows `gs:[0x60]` is the current PEB.
  const u8* const peb = reinterpret_cast<const u8*>(__readgsqword(0x60));
  const uptr base = read_at<uptr>(peb + kPebImageBase);
  u8* const ldr = read_at<u8*>(peb + kPebLdr);
  if (ldr == nullptr) return nullptr;
  u8* const head = ldr + kLdrInLoadOrder;
  u8* link = read_at<u8*>(head);
  while (link != nullptr && link != head) {
    if (read_at<uptr>(link + kEntryDllBase) == base) return link;
    link = read_at<u8*>(link);
  }
  return nullptr;
}

// Never freed, so a reader that kept a pointer to one never sees freed memory.
std::optional<UnicodeString> leaked(std::wstring_view text) noexcept {
  wchar_t* const buffer = new (std::nothrow) wchar_t[text.size() + 1];
  if (buffer == nullptr) return std::nullopt;
  std::memcpy(buffer, text.data(), text.size() * sizeof(wchar_t));
  buffer[text.size()] = 0;
  const u16 length = static_cast<u16>(text.size() * 2);
  return UnicodeString{length, static_cast<u16>(length + 2), buffer};
}

void write_at(u8* at, const UnicodeString& s) noexcept { std::memcpy(at, &s, sizeof s); }

}  // namespace

bool valid(std::wstring_view name) noexcept {
  if (name.empty() || name.size() > 200 || name == L"." || name == L"..") return false;
  for (const wchar_t c : name) {
    switch (c) {
      case L'\\': case L'/': case L':': case L'\0': case L'<': case L'>': case L'"': case L'|': case L'?': case L'*':
        return false;
      default:
        break;
    }
  }
  return true;
}

std::wstring with_file_name(std::wstring_view full, std::wstring_view name) {
  const usize slash = full.find_last_of(L"\\/");
  std::wstring out(full.substr(0, slash == std::wstring_view::npos ? 0 : slash + 1));
  out.append(name);
  return out;
}

std::optional<std::wstring> name_of(std::optional<std::wstring_view> value, std::wstring* refused) {
  // As `std::env::var`: a value that is not Unicode is no value.
  if (!value || !mods::text::well_formed(*value)) return std::nullopt;
  const std::wstring_view name = mods::text::trimmed(*value);
  if (name.empty()) return std::nullopt;
  if (!valid(name)) {
    if (refused != nullptr) refused->assign(name);
    return std::nullopt;
  }
  return std::wstring(name);
}

std::optional<Renamed> rename_main_module(std::wstring_view name) {
  // An entry's lengths are 16 bits of bytes.
  if (name.size() > 0x3fff) return std::nullopt;
  const LoaderLock lock;
  if (!lock.held()) return std::nullopt;
  u8* const entry = main_entry();
  if (entry == nullptr) return std::nullopt;
  const UnicodeString full = read_at<UnicodeString>(entry + kEntryFullName);
  const UnicodeString base = read_at<UnicodeString>(entry + kEntryBaseName);
  const std::wstring_view old =
      full.buffer == nullptr ? std::wstring_view{} : std::wstring_view(full.buffer, full.length / 2);
  const std::wstring full_name = with_file_name(old, name);
  if (full_name.size() > 0x7ffe) return std::nullopt;
  const std::optional<UnicodeString> new_full = leaked(full_name);
  const std::optional<UnicodeString> new_base = leaked(name);
  if (!new_full || !new_base) return std::nullopt;
  write_at(entry + kEntryFullName, *new_full);
  write_at(entry + kEntryBaseName, *new_base);
  Renamed out;
  out.entry = entry;
  out.full_length = full.length, out.full_maximum = full.maximum_length, out.full_buffer = full.buffer;
  out.base_length = base.length, out.base_maximum = base.maximum_length, out.base_buffer = base.buffer;
  return out;
}

void restore(const Renamed& renamed) {
  const LoaderLock lock;
  if (!lock.held())
    log_text(Level::Warn, kModule, "loader lock not taken; restoring the main module's name anyway");
  // The entry found by `rename_main_module`; loader entries of the main module live for the whole process.
  write_at(renamed.entry + kEntryFullName,
           UnicodeString{renamed.full_length, renamed.full_maximum, renamed.full_buffer});
  write_at(renamed.entry + kEntryBaseName,
           UnicodeString{renamed.base_length, renamed.base_maximum, renamed.base_buffer});
}

Guard::Guard(Guard&& other) noexcept
    : renamed_(std::exchange(other.renamed_, std::nullopt)), name_(std::exchange(other.name_, std::nullopt)) {}

Guard& Guard::operator=(Guard&& other) noexcept {
  if (this != &other) {
    reset();
    renamed_ = std::exchange(other.renamed_, std::nullopt);
    name_ = std::exchange(other.name_, std::nullopt);
  }
  return *this;
}

Guard::~Guard() { reset(); }

void Guard::reset() noexcept {
  if (renamed_) restore(*renamed_);
  renamed_.reset();
  name_.reset();
}

Guard apply() {
  Guard guard;
  const wchar_t* const value = _wgetenv(L"LARP_HOST_NAME");
  std::wstring refused;
  const std::optional<std::wstring> name =
      name_of(value == nullptr ? std::nullopt : std::optional<std::wstring_view>(value), &refused);
  if (!name) {
    if (!refused.empty()) {
      const std::string shown = mods::text::lossy(refused);
      log_text(Level::Warn, kModule,
               std::format("LARP_HOST_NAME is not a plain file name (e.g. `host.exe`): ignored value={}", shown));
      std::fprintf(stderr, "LARP_HOST_NAME=%s is not a plain file name: ignored.\n", shown.c_str());
    }
    return guard;
  }
  const std::string shown = mods::text::lossy(*name);
  guard.renamed_ = rename_main_module(*name);
  if (guard.renamed_) {
    log_text(Level::Info, kModule,
             std::format("main module shown under LARP_HOST_NAME until the mods are loaded name={}", shown));
    guard.name_ = shown;
  } else {
    log_text(Level::Warn, kModule,
             std::format("LARP_HOST_NAME: main module entry not found, name unchanged name={}", shown));
  }
  return guard;
}

}  // namespace larp::app::host_name
