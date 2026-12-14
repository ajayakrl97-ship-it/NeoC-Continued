#include <future>
#include "check.h"
#include "larp/hle/modules/xasync.h"
using namespace larp;
using namespace larp::hle;
TEST(xtaskqueue_termination_cancels_delayed_work_before_returning) {
  xasync::Queue* queue = nullptr;
  REQUIRE(xasync::XTaskQueueCreate(3, 3, &queue) == xgameruntime::kOk);
  struct State { std::promise<bool> done; };
  // The callback owns the state until it runs, even if this assertion fails.
  auto* state = new State;
  auto done = state->done.get_future();
  auto callback = +[](void* context, bool canceled) {
    auto* value = static_cast<State*>(context);
    value->done.set_value(canceled);
    delete value;
  };
  CHECK(xasync::XTaskQueueSubmitDelayedCallback(queue, 0, 60'000, state, callback) == xgameruntime::kOk);
  CHECK(xasync::XTaskQueueTerminate(queue, true, nullptr, nullptr) == xgameruntime::kOk);
  CHECK(done.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready);
  REQUIRE(done.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
  CHECK(done.get());
  xasync::XTaskQueueCloseHandle(queue);
}

TEST(xtaskqueue_delayed_work_still_runs_normally) {
  xasync::Queue* queue = nullptr;
  REQUIRE(xasync::XTaskQueueCreate(3, 3, &queue) == xgameruntime::kOk);
  std::promise<bool> done;
  auto result = done.get_future();
  auto callback = +[](void* context, bool canceled) {
    static_cast<std::promise<bool>*>(context)->set_value(canceled);
  };
  CHECK(xasync::XTaskQueueSubmitDelayedCallback(queue, 0, 1, &done, callback) == xgameruntime::kOk);
  REQUIRE(result.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
  CHECK(!result.get());
  CHECK(xasync::XTaskQueueTerminate(queue, true, nullptr, nullptr) == xgameruntime::kOk);
  xasync::XTaskQueueCloseHandle(queue);
}
TEST(xtaskqueue_delayed_manual_work_is_canceled_once_after_enqueue) {
  xasync::Queue* queue = nullptr;
  REQUIRE(xasync::XTaskQueueCreate(0, 0, &queue) == xgameruntime::kOk);
  auto* queued = new std::promise<void>;
  auto ready = queued->get_future();
  u64 token = 0;
  auto monitor = +[](void* context, xasync::Queue*, u32) {
    auto* promise = static_cast<std::promise<void>*>(context);
    promise->set_value();
    delete promise;
  };
  CHECK(xasync::XTaskQueueRegisterMonitor(queue, queued, monitor, &token) == xgameruntime::kOk);
  struct State { int count = 0; bool canceled = false; } state;
  auto callback = +[](void* context, bool canceled) {
    auto* value = static_cast<State*>(context);
    ++value->count;
    value->canceled = canceled;
  };
  CHECK(xasync::XTaskQueueSubmitDelayedCallback(queue, 0, 1, &state, callback) == xgameruntime::kOk);
  REQUIRE(ready.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
  CHECK(xasync::XTaskQueueTerminate(queue, true, nullptr, nullptr) == xgameruntime::kOk);
  CHECK(state.count == 1);
  CHECK(state.canceled);
  CHECK(!xasync::XTaskQueueDispatch(queue, 0, 0));
  xasync::XTaskQueueUnregisterMonitor(queue, token);
  xasync::XTaskQueueCloseHandle(queue);
}
