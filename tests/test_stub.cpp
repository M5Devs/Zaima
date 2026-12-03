#include "zaima/zaima.h"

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

ZaimaJob* create_job(ZaimaTaskType task) {
  ZaimaJobOptions options{};
  options.task_type = task;
  options.exec_mode = ZAIMA_EXEC_AUTO;
  options.input_path = "input.bin";
  options.output_path = "output.bin";
  options.quality = 80;
  options.cover_image_path = task == ZAIMA_TASK_AUDIO_TO_VIDEO ? "cover.png" : nullptr;
  return zaima_job_create(&options);
}

[[maybe_unused]] void expect_status(ZaimaTaskType task, ZaimaStatus expected) {
  ZaimaJob* job = create_job(task);
  CHECK(job != nullptr);
  if (job == nullptr) {
    return;
  }
  CHECK(zaima_job_run(job, nullptr, nullptr) == expected);
  zaima_job_destroy(job);
}

void test_lifecycle_and_cancel() {
  ZaimaJob* job = create_job(ZAIMA_TASK_IMAGE_PROCESS);
  CHECK(job != nullptr);
  if (job == nullptr) {
    return;
  }
  zaima_job_cancel(job);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_ERR_CANCELLED);
  zaima_job_destroy(job);
}

void test_caps() {
  ZaimaSystemCaps caps{};
  CHECK(zaima_get_system_caps(&caps) == ZAIMA_OK);
  CHECK(caps.cpu_logical_cores >= 1);
  CHECK(caps.recommended_threads >= 1);
  CHECK(caps.recommended_threads <= caps.cpu_logical_cores);
  CHECK(caps.os_name[0] != '\0');
  CHECK(caps.arch_name[0] != '\0');
  CHECK(caps.hw_backend[0] != '\0');
  CHECK(caps.has_hw_video_enc == (std::strcmp(caps.hw_backend, "none") != 0));
}

}  // namespace

int main() {
  CHECK(zaima_get_version() != nullptr);
  test_caps();
  test_lifecycle_and_cancel();

#if !ZAIMA_TEST_VIPS_ENABLED
  expect_status(ZAIMA_TASK_IMAGE_PROCESS, ZAIMA_ERR_UNSUPPORTED);
#endif

#if !ZAIMA_TEST_FFMPEG_ENABLED
  expect_status(ZAIMA_TASK_VIDEO_PROCESS, ZAIMA_ERR_UNSUPPORTED);
  expect_status(ZAIMA_TASK_AUDIO_PROCESS, ZAIMA_ERR_UNSUPPORTED);
  expect_status(ZAIMA_TASK_AUDIO_TO_VIDEO, ZAIMA_ERR_UNSUPPORTED);
#endif

  if (g_failures != 0) {
    std::fprintf(stderr, "%d check(s) failed\n", g_failures);
    return 1;
  }
  std::printf("backend availability checks passed\n");
  return 0;
}
