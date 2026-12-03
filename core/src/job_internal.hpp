#ifndef ZAIMA_SRC_JOB_INTERNAL_HPP
#define ZAIMA_SRC_JOB_INTERNAL_HPP

#include "zaima/zaima.h"

#include <atomic>
#include <cstdint>
#include <string>

struct ZaimaJob {
  ZaimaTaskType task_type = ZAIMA_TASK_IMAGE_PROCESS;
  ZaimaExecMode exec_mode = ZAIMA_EXEC_AUTO;
  ZaimaAccelMode accel_mode = ZAIMA_ACCEL_AUTO;
  std::string input_path;
  std::string output_path;
  std::string video_codec;
  std::string audio_codec;
  std::string cover_image_path;
  uint32_t target_width = 0;
  uint32_t target_height = 0;
  int32_t quality = -1;
  bool overwrite = false;
  bool stream_copy = false;
  ZaimaCompressionPreset preset = ZAIMA_PRESET_NONE;
  uint64_t target_size_bytes = 0;
  std::atomic<bool> cancel_requested{false};
};

#endif  // ZAIMA_SRC_JOB_INTERNAL_HPP
