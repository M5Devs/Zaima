#include "zaima/zaima.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <thread>

namespace {

constexpr uint32_t kMinCoresForTwoReserved = 4;
constexpr uint32_t kReservedCores = 2;
constexpr uint32_t kReservedCoresSingle = 1;

const char* detect_os_name() {
#if defined(_WIN32)
  return "Windows";
#elif defined(__ANDROID__)
  return "Android";
#elif defined(__APPLE__)
  return "macOS";
#elif defined(__linux__)
  return "Linux";
#elif defined(__FreeBSD__)
  return "FreeBSD";
#else
  return "Unknown";
#endif
}

const char* detect_arch_name() {
#if defined(__x86_64__) || defined(_M_X64)
  return "x86_64";
#elif defined(__aarch64__) || defined(_M_ARM64)
  return "arm64";
#elif defined(__i386__) || defined(_M_IX86)
  return "x86";
#elif defined(__arm__) || defined(_M_ARM)
  return "arm";
#elif defined(__riscv) && (__riscv_xlen == 64)
  return "riscv64";
#else
  return "unknown";
#endif
}

void copy_string(char* destination, std::size_t capacity, const char* source) {
  if (capacity == 0) {
    return;
  }
  std::snprintf(destination, capacity, "%s", source);
}

uint32_t compute_recommended_threads(uint32_t logical_cores) {
  const uint32_t reserved =
      logical_cores >= kMinCoresForTwoReserved ? kReservedCores : kReservedCoresSingle;
  return std::max(1u, logical_cores - reserved);
}

}  // namespace

extern "C" ZaimaStatus zaima_get_system_caps(ZaimaSystemCaps* out_caps) {
  if (out_caps == nullptr) {
    return ZAIMA_ERR_INVALID_ARG;
  }

  std::memset(out_caps, 0, sizeof(*out_caps));

  uint32_t logical_cores = std::thread::hardware_concurrency();
  if (logical_cores == 0) {
    logical_cores = 1;
  }

  out_caps->cpu_logical_cores = logical_cores;
  out_caps->recommended_threads = compute_recommended_threads(logical_cores);

  // Probes land here once the Vulkan and hardware encoder backends exist.
  out_caps->has_vulkan = false;
  out_caps->has_hw_video_enc = false;

  copy_string(out_caps->os_name, sizeof(out_caps->os_name), detect_os_name());
  copy_string(out_caps->arch_name, sizeof(out_caps->arch_name), detect_arch_name());

  return ZAIMA_OK;
}
