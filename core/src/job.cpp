#include "eco_mode.hpp"
#include "image_engine.hpp"
#include "job_internal.hpp"
#include "media_engine.hpp"
#include "zaima/zaima.h"

#include <atomic>
#include <system_error>
#include <thread>

namespace {

ZaimaStatus run_task(const ZaimaJob& job, ZaimaProgressCallback cb, void* user_data,
                     const zaima::eco::Settings& settings) {
  switch (job.task_type) {
    case ZAIMA_TASK_IMAGE_PROCESS:
      return zaima::engine::process_image(job, cb, user_data, settings);
    case ZAIMA_TASK_VIDEO_PROCESS:
      return zaima::engine::process_video(job, cb, user_data, settings);
    case ZAIMA_TASK_AUDIO_PROCESS:
      return zaima::engine::process_audio(job, cb, user_data, settings);
    case ZAIMA_TASK_AUDIO_TO_VIDEO:
      return zaima::engine::process_audio_to_video(job, cb, user_data, settings);
  }
  return ZAIMA_ERR_UNSUPPORTED;
}

bool valid_task_type(ZaimaTaskType type) {
  return type == ZAIMA_TASK_IMAGE_PROCESS || type == ZAIMA_TASK_VIDEO_PROCESS ||
         type == ZAIMA_TASK_AUDIO_PROCESS || type == ZAIMA_TASK_AUDIO_TO_VIDEO;
}

bool valid_quality(int32_t quality) {
  return quality == -1 || (quality >= 1 && quality <= 100);
}

bool valid_exec_mode(ZaimaExecMode mode) {
  return mode == ZAIMA_EXEC_AUTO || mode == ZAIMA_EXEC_ECO_CPU || mode == ZAIMA_EXEC_MAX_PERF;
}

bool valid_accel_mode(ZaimaAccelMode mode) {
  return mode == ZAIMA_ACCEL_AUTO || mode == ZAIMA_ACCEL_CPU_ONLY || mode == ZAIMA_ACCEL_GPU_ONLY;
}

bool valid_preset(ZaimaCompressionPreset preset) {
  return preset == ZAIMA_PRESET_NONE || preset == ZAIMA_PRESET_ARCHIVE ||
         preset == ZAIMA_PRESET_WEB_BALANCED || preset == ZAIMA_PRESET_TINY_MOBILE;
}

bool valid_optional_codec(const char* codec) {
  return codec == nullptr || codec[0] != '\0';
}

ZaimaStatus run_job(ZaimaJob& job, ZaimaProgressCallback cb, void* user_data) {
  if (job.cancel_requested.load(std::memory_order_relaxed)) {
    return ZAIMA_ERR_CANCELLED;
  }

  const zaima::eco::Settings settings = zaima::eco::settings_for(job.exec_mode);
  ZaimaStatus result = ZAIMA_ERR_INTERNAL;

  auto execute = [&]() {
    try {
      const zaima::eco::ScopedThreadPriority priority_guard(settings.lower_priority);
      result = run_task(job, cb, user_data, settings);
    } catch (...) {
      result = ZAIMA_ERR_INTERNAL;
    }
  };

  std::thread worker;
  try {
    worker = std::thread(execute);
  } catch (const std::system_error&) {
    // Thread creation can fail under tight resource limits; run inline instead.
    execute();
    return result;
  }

  worker.join();
  return result;
}

}  // namespace

extern "C" ZaimaJob* zaima_job_create(const ZaimaJobOptions* options) {
  if (options == nullptr) {
    return nullptr;
  }
  if (!valid_task_type(options->task_type)) {
    return nullptr;
  }
  if (!valid_exec_mode(options->exec_mode) || !valid_accel_mode(options->accel_mode) ||
      !valid_quality(options->quality) || !valid_preset(options->preset)) {
    return nullptr;
  }
  if (options->input_path == nullptr || options->input_path[0] == '\0') {
    return nullptr;
  }
  if (options->output_path == nullptr || options->output_path[0] == '\0') {
    return nullptr;
  }
  if (!valid_optional_codec(options->video_codec) || !valid_optional_codec(options->audio_codec) ||
      !valid_optional_codec(options->cover_image_path)) {
    return nullptr;
  }
  if (options->task_type == ZAIMA_TASK_AUDIO_TO_VIDEO &&
      (options->cover_image_path == nullptr || options->cover_image_path[0] == '\0')) {
    return nullptr;
  }

  try {
    auto* job = new ZaimaJob();
    job->task_type = options->task_type;
    job->exec_mode = options->exec_mode;
    job->accel_mode = options->accel_mode;
    job->input_path = options->input_path;
    job->output_path = options->output_path;
    job->target_width = options->target_width;
    job->target_height = options->target_height;
    job->quality = options->quality;
    job->overwrite = options->overwrite;
    job->stream_copy = options->stream_copy;
    job->preset = options->preset;
    job->target_size_bytes = options->target_size_bytes;
    if (options->cover_image_path != nullptr) {
      job->cover_image_path = options->cover_image_path;
    }
    if (options->video_codec != nullptr) {
      job->video_codec = options->video_codec;
    }
    if (options->audio_codec != nullptr) {
      job->audio_codec = options->audio_codec;
    }
    return job;
  } catch (...) {
    return nullptr;
  }
}

extern "C" ZaimaStatus zaima_job_run(ZaimaJob* job, ZaimaProgressCallback cb, void* user_data) {
  if (job == nullptr) {
    return ZAIMA_ERR_INVALID_ARG;
  }

  try {
    return run_job(*job, cb, user_data);
  } catch (...) {
    return ZAIMA_ERR_INTERNAL;
  }
}

extern "C" void zaima_job_cancel(ZaimaJob* job) {
  if (job != nullptr) {
    job->cancel_requested.store(true, std::memory_order_relaxed);
  }
}

extern "C" void zaima_job_destroy(ZaimaJob* job) {
  delete job;
}
