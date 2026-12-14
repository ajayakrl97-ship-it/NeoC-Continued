// The helpers of the launcher's tests (test_util.h).
#include "test_util.h"

#include <windows.h>

#include <filesystem>
#include <format>
#include <iterator>
#include <system_error>

using namespace larp::launcher;

namespace test {

Path fixture_path(std::string_view name) { return Path(wide(LAUNCHER_FIXTURES)) / wide(name); }

std::string fixture(std::string_view name) {
  Result<std::string> text = read_file(fixture_path(name));
  return text ? *text : std::string();
}

Folder::Folder(std::string_view name) {
  wchar_t temp[MAX_PATH + 2] = {};
  GetTempPathW(static_cast<DWORD>(std::size(temp)), temp);
  path_ = Path(temp) / L"larp launcher tests \u00FC \u6E2C\u8A66" /
          wide(std::format("{}-{}", name, GetCurrentProcessId()));
  std::error_code ec;
  std::filesystem::remove_all(path_, ec);
  std::filesystem::create_directories(path_, ec);
}

Folder::~Folder() {
  std::error_code ec;
  std::filesystem::remove_all(path_, ec);
}

void put(const Path& file, std::string_view text) {
  std::error_code ec;
  std::filesystem::create_directories(file.parent_path(), ec);
  (void)write_file(file, text);
}

std::string get(const Path& file) {
  Result<std::string> text = read_file(file);
  return text ? *text : std::string("<no file>");
}

}  // namespace test
