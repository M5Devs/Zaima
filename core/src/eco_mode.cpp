#include "eco_mode.hpp"

#include <algorithm>
#include <cerrno>
#include <thread>

#if defined(_WIN32)
#  include <windows.h>
#elif defined(__APPLE__)
#  include <sys/resource.h>
#else
#  include <sys/resource.h>
#endif

namespace zaima::eco {
namespace {

uint32_t logical_core_count() {
  ZaimaSystemCaps caps{};
  if (zaima_get_system_caps(&caps) == ZAIMA_OK) {
    return caps.cpu_logical_cores;
  }
  return std::max(1u, std::thread::hardware_concurrency());
}

}  // namespace

Settings settings_for(ZaimaExecMode mode) {
  Settings settings{};
  switch (mode) {
    case ZAIMA_EXEC_ECO_CPU: {
      ZaimaSystemCaps caps{};
      const bool have_caps = zaima_get_system_caps(&caps) == ZAIMA_OK;
      settings.limit_concurrency = true;
      settings.concurrency =
          have_caps ? caps.recommended_threads : std::max(1u, logical_core_count() - 1);
      settings.lower_priority = true;
      break;
    }
    case ZAIMA_EXEC_MAX_PERF:
      settings.limit_concurrency = true;
      settings.concurrency = logical_core_count();
      settings.lower_priority = false;
      break;
    case ZAIMA_EXEC_AUTO:
      break;
  }
  return settings;
}

ScopedThreadPriority::ScopedThreadPriority(bool lower_priority) {
  if (!lower_priority) {
    return;
  }

#if defined(_WIN32)
  const int previous = static_cast<int>(GetThreadPriority(GetCurrentThread()));
  if (previous == THREAD_PRIORITY_ERROR_RETURN) {
    return;
  }
  if (previous <= THREAD_PRIORITY_BELOW_NORMAL) {
    return;
  }
  if (SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL) != 0) {
    previous_ = previous;
    applied_ = true;
  }
#elif defined(__APPLE__) && defined(PRIO_DARWIN_BG)
  // PRIO_DARWIN_THREAD lowers only the calling thread instead of the process.
  errno = 0;
  const int previous = getpriority(PRIO_DARWIN_THREAD, 0);
  if (previous == -1 && errno != 0) {
    return;
  }
  if (setpriority(PRIO_DARWIN_THREAD, 0, PRIO_DARWIN_BG) == 0) {
    previous_ = previous;
    applied_ = true;
  }
#else
  errno = 0;
  const int previous = getpriority(PRIO_PROCESS, 0);
  if (previous == -1 && errno != 0) {
    return;
  }
  const int target = std::min(19, previous + 10);
  if (target <= previous) {
    return;
  }
  if (setpriority(PRIO_PROCESS, 0, target) == 0) {
    previous_ = previous;
    applied_ = true;
  }
#endif
}

ScopedThreadPriority::~ScopedThreadPriority() {
  if (!applied_) {
    return;
  }

#if defined(_WIN32)
  SetThreadPriority(GetCurrentThread(), previous_);
#elif defined(__APPLE__) && defined(PRIO_DARWIN_BG)
  setpriority(PRIO_DARWIN_THREAD, 0, previous_);
#else
  // Unprivileged processes may raise nice but not lower it again; the worker
  // thread exits right after the job, so a failed restore is harmless.
  setpriority(PRIO_PROCESS, 0, previous_);
#endif
}

}  // namespace zaima::eco
