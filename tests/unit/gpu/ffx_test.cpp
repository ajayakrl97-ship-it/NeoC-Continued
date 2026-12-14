// The FidelityFX API's binding (ffx.rs, which has no tests of its own): the
// formats, a texture's description, the library's path, and the versions and
// the provider through functions standing in for the loader's.
#include <cstring>
#include <expected>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "larp/gpu/ffx.h"
#include "larp/gpu/present_hooks.h"

// A condition with commas of its own.
#define CHK(...) CHECK((__VA_ARGS__))

using namespace larp;
namespace fx = larp::gpu::ffx;

namespace {

bool there(const std::string&) { return true; }
bool not_there(const std::string&) { return false; }

// ffxQueryDescGetVersions, as the loader reads it.
struct GetVersions {
  fx::Header header;
  u64 create_desc_type;
  void* device;
  u64* count;
  u64* ids;
  const char** names;
};

int g_device_stand_in = 0;
ID3D12Device* device() { return reinterpret_cast<ID3D12Device*>(&g_device_stand_in); }

u32 __cdecl query(fx::Context* context, fx::Header* header) {
  if (header->kind == fx::kQueryGetVersions) {
    auto* q = reinterpret_cast<GetVersions*>(header);
    if (q->device != &g_device_stand_in || q->create_desc_type != fx::kCreateUpscale) return fx::kParameter;
    *q->count = 2;
    if (q->ids != nullptr) {
      q->ids[0] = 7;
      q->ids[1] = 9;
      q->names[0] = "3.1.4";
      q->names[1] = nullptr;
    }
    return fx::kOk;
  }
  if (header->kind == fx::kQueryGetProviderVersion && context != nullptr) {
    reinterpret_cast<fx::ProviderVersion*>(header)->name = "FSR 3.1.4";
    return fx::kOk;
  }
  return fx::kUnknownDesctype;
}

}  // namespace

TEST(gpu_ffx_formats_and_descriptions) {
  CHECK(fx::surface_format(10) == 4);   // R16G16B16A16_FLOAT
  CHECK(fx::surface_format(28) == 10);  // R8G8B8A8_UNORM
  CHECK(fx::surface_format(24) == 17);  // R10G10B10A2_UNORM
  CHECK(fx::surface_format(40) == 28 && fx::surface_format(41) == 28);  // D32_FLOAT, R32_FLOAT
  CHECK(fx::surface_format(55) == 23 && fx::surface_format(0) == 0 && fx::surface_format(98) == 0);
  // A 2D colour target with unordered access; a depth buffer; a cube.
  CHK(fx::detail::description_of(3, 10, 4, 3840, 2160, 1, 1) == fx::ResourceDescription{2, 4, 3840, 2160, 1, 1, 0, 2});
  CHK(fx::detail::description_of(3, 45, 0, 1920, 1080, 1, 1) == fx::ResourceDescription{2, 8, 1920, 1080, 1, 1, 0, 36});
  CHK(fx::detail::description_of(3, 28, 0, 64, 64, 6, 7) == fx::ResourceDescription{3, 10, 64, 64, 6, 7, 0, 0});
  CHECK(fx::detail::description_of(1, 28, 0, 64, 1, 1, 1).kind == 0);  // a buffer
  CHECK(fx::detail::description_of(4, 28, 0, 64, 64, 6, 1).kind == 4);
  CHECK(fx::name(fx::Library::Amd) == "FSR" && fx::name(fx::Library::Ditto) == "DittoSR");
}

TEST(gpu_ffx_library_path) {
  using Path = std::expected<std::string, std::string>;
  // The folder named, its last separators dropped; whether the file is there is load's to say.
  CHK(fx::detail::library_path(fx::Library::Amd, std::string("D:\\sdk\\"), Path("C:\\x\\fsr"), not_there) ==
      Path("D:\\sdk\\amd_fidelityfx_loader_dx12.dll"));
  // None named: the folder beside the executable, if the loader is in it.
  CHK(fx::detail::library_path(fx::Library::Amd, std::nullopt, Path("C:\\x\\fsr"), there) ==
      Path("C:\\x\\fsr\\amd_fidelityfx_loader_dx12.dll"));
  const auto unset = fx::detail::library_path(fx::Library::Amd, std::nullopt, Path("C:\\x\\fsr"), not_there);
  CHECK(!unset && unset.error() == "LARP_FSR_PATH unset (and no fsr\\ folder beside the executable)");
  const auto no_folder =
      fx::detail::library_path(fx::Library::Amd, std::nullopt, std::unexpected(std::string("why")), there);
  CHECK(!no_folder && no_folder.error() == "why");
  CHK(fx::detail::library_path(fx::Library::Ditto, std::nullopt, Path("C:\\x\\dittosr"), not_there) ==
      Path("C:\\x\\dittosr\\amd_fidelityfx_dx12.dll"));
  CHK(fx::detail::loaded_text(fx::Library::Amd, "P", {"3.1.4", "4.0.2"}, {}) ==
      "FidelityFX loader P; upscaler versions 3.1.4, 4.0.2; frame generation versions none");
  CHK(fx::detail::loaded_text(fx::Library::Ditto, "P", {}, {"x"}) == "DittoSR P; upscaler versions none");
}

TEST(gpu_ffx_versions_and_provider_through_the_loader) {
  const gpu::present::PresentHooks before = gpu::present::present_hooks();
  gpu::present::PresentHooks hooks = before;
  hooks.host_device = device;
  gpu::present::set_present_hooks(hooks);
  // Not loaded: nothing.
  fx::detail::set_api(fx::Library::Amd, nullptr);
  CHECK(fx::api(fx::Library::Amd) == nullptr);
  CHECK(fx::versions(fx::Library::Amd, fx::kCreateUpscale).empty());
  fx::Context context = &g_device_stand_in;
  CHECK(!fx::provider(fx::Library::Amd, &context));
  static fx::Api api;
  api.query = query;
  fx::detail::set_api(fx::Library::Amd, &api);
  const auto versions = fx::versions(fx::Library::Amd, fx::kCreateUpscale);
  REQUIRE(versions.size() == 2);
  CHK(versions[0] == std::pair<u64, std::string>(7, "3.1.4"));
  CHK(versions[1] == std::pair<u64, std::string>(9, "?"));
  CHECK(fx::versions(fx::Library::Amd, fx::kCreateFramegeneration).empty());
  CHECK(fx::versions(fx::Library::Ditto, fx::kCreateUpscale).empty());
  CHECK(fx::provider(fx::Library::Amd, &context) == std::optional<std::string>("FSR 3.1.4"));
  const auto backend = fx::backend();
  REQUIRE(backend.has_value());
  CHECK(backend->header.kind == fx::kCreateBackendDx12 && backend->device == &g_device_stand_in);
  fx::detail::set_api(fx::Library::Amd, nullptr);
  gpu::present::set_present_hooks(before);
  CHECK(!fx::backend() || before.host_device != nullptr);
}
