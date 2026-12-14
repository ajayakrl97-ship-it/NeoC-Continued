// apps/larp host_name.h: LARP_HOST_NAME's reading, and the main module's name while it is in place (the
// release's host_name.rs tests).
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include <windows.h>

#include "check.h"
#include "../../../apps/larp/host_name.h"

using namespace larp;
namespace host_name = larp::app::host_name;

namespace {

// What a mod reads in `DllMain`.
std::wstring module_file_name() {
  wchar_t buf[1024];
  const DWORD n = GetModuleFileNameW(nullptr, buf, 1024);
  return std::wstring(buf, n);
}

}  // namespace

TEST(host_name_plain_file_names_only) {
  CHECK(host_name::valid(L"host.exe"));
  CHECK(host_name::valid(L"my host.exe"));
  CHECK(!host_name::valid(L""));
  CHECK(!host_name::valid(L"."));
  CHECK(!host_name::valid(L".."));
  CHECK(!host_name::valid(L"a\\b.exe"));
  CHECK(!host_name::valid(L"a/b.exe"));
  CHECK(!host_name::valid(L"C:b.exe"));
  CHECK(!host_name::valid(L"b.exe:stream"));
  CHECK(!host_name::valid(std::wstring_view(L"a\0b", 3)));
  CHECK(!host_name::valid(L"a<b") && !host_name::valid(L"a>b") && !host_name::valid(L"a\"b"));
  CHECK(!host_name::valid(L"a|b") && !host_name::valid(L"a?b") && !host_name::valid(L"a*b"));
  CHECK(host_name::valid(std::wstring(200, L'x')));
  CHECK(!host_name::valid(std::wstring(201, L'x')));
}

TEST(host_name_keeps_the_folder) {
  CHECK((host_name::with_file_name(L"C:\\games\\larp\\bin\\larp.exe", L"host.exe") ==
         L"C:\\games\\larp\\bin\\host.exe"));
  CHECK((host_name::with_file_name(L"C:/games/larp.exe", L"host.exe") == L"C:/games/host.exe"));
  CHECK((host_name::with_file_name(L"larp.exe", L"host.exe") == L"host.exe"));
  CHECK((host_name::with_file_name(L"", L"host.exe") == L"host.exe"));
}

TEST(host_name_value_is_trimmed_and_checked) {
  std::wstring refused;
  CHECK(!host_name::name_of(std::nullopt, &refused) && refused.empty());
  CHECK(!host_name::name_of(L"", &refused) && refused.empty());
  CHECK(!host_name::name_of(L"  \t ", &refused) && refused.empty());
  CHECK((host_name::name_of(L" host.exe\r\n", &refused) == std::optional<std::wstring>(L"host.exe")));
  CHECK(refused.empty());
  CHECK(!host_name::name_of(L" bin\\host.exe ", &refused));
  CHECK((refused == L"bin\\host.exe"));
  // A value that is not Unicode is no value (std::env::var), and nothing is said of it.
  refused.clear();
  const wchar_t lone[] = {L'a', static_cast<wchar_t>(0xD800), L'.', L'e', L'x', L'e', 0};
  CHECK(!host_name::name_of(lone, &refused) && refused.empty());
}

TEST(host_name_module_file_name_follows_and_comes_back) {
  const std::wstring before = module_file_name();
  const usize slash = before.find_last_of(L'\\');
  const std::wstring folder = before.substr(0, slash == std::wstring::npos ? 0 : slash + 1);
  {
    const std::optional<host_name::Renamed> renamed = host_name::rename_main_module(L"larp-host-test.exe");
    REQUIRE(renamed.has_value());
    CHECK((module_file_name() == folder + L"larp-host-test.exe"));
    host_name::restore(*renamed);
  }
  CHECK((module_file_name() == before));
}

TEST(host_name_unset_changes_nothing) {
  // The tests' environment has no LARP_HOST_NAME: the guard holds nothing and its end restores nothing.
  if (_wgetenv(L"LARP_HOST_NAME") != nullptr) return;
  const std::wstring before = module_file_name();
  {
    host_name::Guard guard = host_name::apply();
    CHECK(!guard.shown_as().has_value());
    CHECK((module_file_name() == before));
    host_name::Guard moved = std::move(guard);
    CHECK(!moved.shown_as().has_value());
  }
  CHECK((module_file_name() == before));
}
