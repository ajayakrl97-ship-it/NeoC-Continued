#include <future>
#include <memory>
#include "check.h"
#include "larp/hle/modules/xasync.h"
using namespace larp;
using namespace larp::hle;
namespace {
void canceled_worker(bool succeeds) {
  xasync::Queue* queue = nullptr;
  REQUIRE(xasync::XTaskQueueCreate(3, 3, &queue) == xgameruntime::kOk);
  xasync::AsyncBlock block{};
  block.queue = queue;
  std::promise<void> release;
  auto gate = release.get_future().share();
  std::promise<void> exited;
  struct Exit {
    std::promise<void>* done;
    ~Exit() { done->set_value(); }
  };
  auto marker = std::make_shared<Exit>();
  marker->done = &exited;
  auto done = exited.get_future();
  const char identity = 0;
  REQUIRE(xasync::pending_with(&block, &identity, [gate, marker, succeeds]() -> xasync::AsyncData {
    gate.wait();
    if (succeeds) return std::vector<u8>{1, 2, 3};
    return std::unexpected(xasync::kInvalidArg);
  }) == xgameruntime::kOk);
  marker.reset();
  xasync::XAsyncCancel(&block);
  CHECK(xasync::XAsyncGetStatus(&block, false) == xasync::kAbort);
  auto provider = +[](u32, const xasync::ProviderData*) { return xgameruntime::kOk; };
  CHECK(xasync::XAsyncBegin(&block, nullptr, &identity, nullptr, provider) == xgameruntime::kOk);
  release.set_value();
  REQUIRE(done.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
  CHECK(xasync::XAsyncGetStatus(&block, false) == xasync::kPending);
  xasync::XAsyncCancel(&block);
  xasync::XTaskQueueCloseHandle(queue);
}

}  // namespace

TEST(xasync_canceled_failing_worker_cannot_complete_reused_block) { canceled_worker(false); }
TEST(xasync_canceled_successful_worker_keeps_state_alive) { canceled_worker(true); }

TEST(xasync_pending_worker_returns_result) {
  xasync::Queue* queue = nullptr;
  REQUIRE(xasync::XTaskQueueCreate(3, 3, &queue) == xgameruntime::kOk);
  xasync::AsyncBlock block{};
  block.queue = queue;
  const char identity = 0;
  CHECK(xasync::pending_with(&block, &identity, []() -> xasync::AsyncData {
    return std::vector<u8>{4, 5, 6};
  }) == xgameruntime::kOk);
  CHECK(xasync::XAsyncGetStatus(&block, true) == xgameruntime::kOk);
  std::vector<u8> result(3);
  usize used = 0;
  CHECK(xasync::XAsyncGetResult(&block, &identity, result.size(), result.data(), &used) == xgameruntime::kOk);
  CHECK(result == std::vector<u8>({4, 5, 6}));
  CHECK(used == 3);
  xasync::XTaskQueueCloseHandle(queue);
}
TEST(xasync_cancel_does_not_cancel_call_started_by_completion) {
  xasync::Queue* queue = nullptr;
  REQUIRE(xasync::XTaskQueueCreate(3, 3, &queue) == xgameruntime::kOk);
  xasync::AsyncBlock block{};
  block.queue = queue;
  block.callback = +[](xasync::AsyncBlock* b) {
    b->callback = nullptr;
    auto replacement = +[](u32, const xasync::ProviderData*) { return xgameruntime::kOk; };
    CHECK(xasync::XAsyncBegin(b, nullptr, nullptr, nullptr, replacement) == xgameruntime::kOk);
  };
  auto provider = +[](u32 op, const xasync::ProviderData* data) {
    if (op == xasync::kOpCancel) xasync::XAsyncComplete(data->block, xgameruntime::kOk, 0);
    return xgameruntime::kOk;
  };
  CHECK(xasync::XAsyncBegin(&block, nullptr, nullptr, nullptr, provider) == xgameruntime::kOk);
  xasync::XAsyncCancel(&block);
  CHECK(xasync::XAsyncGetStatus(&block, false) == xasync::kPending);
  xasync::XAsyncCancel(&block);
  xasync::XTaskQueueCloseHandle(queue);
}
