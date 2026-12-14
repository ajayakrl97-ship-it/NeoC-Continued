#pragma once

#ifdef _WIN32
namespace larp::gpu {

void fast_mutex_lock(void** ptr) noexcept;
void fast_mutex_unlock(void** ptr) noexcept;
bool fast_mutex_try_lock(void** ptr) noexcept;

// Lightweight non-recursive mutex backed by Windows SRWLOCK (8 bytes, zero msvcp140.dll _Mtx_lock
// thunk overhead; inlined across larp_gpu under /GL /LTCG).
class FastMutex {
 public:
  constexpr FastMutex() noexcept = default;
  FastMutex(const FastMutex&) = delete;
  FastMutex& operator=(const FastMutex&) = delete;
  void lock() noexcept { fast_mutex_lock(&ptr_); }
  void unlock() noexcept { fast_mutex_unlock(&ptr_); }
  [[nodiscard]] bool try_lock() noexcept { return fast_mutex_try_lock(&ptr_); }

 private:
  void* ptr_ = nullptr;
};

}  // namespace larp::gpu
#else
#include <mutex>
namespace larp::gpu {
using FastMutex = std::mutex;
}  // namespace larp::gpu
#endif
