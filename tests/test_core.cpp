#include "zaima/zaima.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {

int g_failures = 0;

void check(bool condition, const char* expression, int line) {
  if (!condition) {
    std::fprintf(stderr, "FAILED line %d: %s\n", line, expression);
    ++g_failures;
  }
}

#define CHECK(expression) check((expression), #expression, __LINE__)

void test_abi_contract() {
  CHECK(ZAIMA_OK == 0);
  CHECK(ZAIMA_ERR_INVALID_ARG == 1);
  CHECK(ZAIMA_ERR_UNSUPPORTED == 2);
  CHECK(ZAIMA_ERR_CANCELLED == 7);
  CHECK(ZAIMA_ERR_ENGINE == 8);
  CHECK(ZAIMA_TASK_IMAGE_PROCESS == 1);
  CHECK(ZAIMA_TASK_VIDEO_PROCESS == 2);
  CHECK(ZAIMA_TASK_AUDIO_PROCESS == 3);
  CHECK(ZAIMA_TASK_AUDIO_TO_VIDEO == 4);
  CHECK(ZAIMA_PRESET_NONE == 0);
  CHECK(ZAIMA_PRESET_ARCHIVE == 1);
  CHECK(ZAIMA_PRESET_WEB_BALANCED == 2);
  CHECK(ZAIMA_PRESET_TINY_MOBILE == 3);
  CHECK(ZAIMA_EXEC_AUTO == 0);
  CHECK(ZAIMA_EXEC_ECO_CPU == 1);
  CHECK(ZAIMA_EXEC_MAX_PERF == 2);
  CHECK(ZAIMA_ACCEL_AUTO == 0);
  CHECK(ZAIMA_ACCEL_CPU_ONLY == 1);
  CHECK(ZAIMA_ACCEL_GPU_ONLY == 2);
  CHECK(sizeof(ZaimaSystemCaps) >= 2 * sizeof(uint32_t) + 2 * sizeof(bool) + 96);
}

void test_version() {
  const char* version = zaima_get_version();
  CHECK(version != nullptr);
  CHECK(version[0] != '\0');
  CHECK(std::strchr(version, '.') != nullptr);
  CHECK(std::strcmp(version, zaima_get_version()) == 0);
}

void test_status_strings() {
  const ZaimaStatus statuses[] = {
      ZAIMA_OK,        ZAIMA_ERR_INVALID_ARG, ZAIMA_ERR_UNSUPPORTED, ZAIMA_ERR_OUT_OF_MEMORY,
      ZAIMA_ERR_IO,    ZAIMA_ERR_BACKEND,     ZAIMA_ERR_INTERNAL,    ZAIMA_ERR_CANCELLED,
      ZAIMA_ERR_ENGINE};
  for (ZaimaStatus status : statuses) {
    const char* text = zaima_status_string(status);
    CHECK(text != nullptr);
    CHECK(text != nullptr && text[0] != '\0');
  }
}

void test_system_caps_rejects_null() {
  CHECK(zaima_get_system_caps(nullptr) == ZAIMA_ERR_INVALID_ARG);
}

void test_system_caps() {
  ZaimaSystemCaps caps{};
  CHECK(zaima_get_system_caps(&caps) == ZAIMA_OK);

  CHECK(caps.cpu_logical_cores >= 1);
  CHECK(caps.recommended_threads >= 1);
  CHECK(caps.recommended_threads <= caps.cpu_logical_cores);

  CHECK(std::strlen(caps.os_name) > 0);
  CHECK(std::strlen(caps.os_name) < sizeof(caps.os_name));
  CHECK(std::strlen(caps.arch_name) > 0);
  CHECK(std::strlen(caps.arch_name) < sizeof(caps.arch_name));
  CHECK(std::strlen(caps.hw_backend) > 0);
  CHECK(std::strlen(caps.hw_backend) < sizeof(caps.hw_backend));
  CHECK(caps.has_hw_video_enc == (std::strcmp(caps.hw_backend, "none") != 0));

  ZaimaSystemCaps second{};
  CHECK(zaima_get_system_caps(&second) == ZAIMA_OK);
  CHECK(std::strcmp(caps.os_name, second.os_name) == 0);
  CHECK(std::strcmp(caps.arch_name, second.arch_name) == 0);
  CHECK(caps.cpu_logical_cores == second.cpu_logical_cores);
}

}  // namespace

int main() {
  test_abi_contract();
  test_version();
  test_status_strings();
  test_system_caps_rejects_null();
  test_system_caps();

  if (g_failures != 0) {
    std::fprintf(stderr, "%d check(s) failed\n", g_failures);
    return 1;
  }

  std::printf("all core checks passed\n");
  return 0;
}
