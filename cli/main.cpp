#include "zaima/zaima.h"

#include <cerrno>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>

namespace {

constexpr int kExitOk = 0;
constexpr int kExitFailure = 1;
constexpr int kExitUsage = 2;

enum class TaskOverride { kAuto, kImage, kVideo, kAudio, kAudioToVideo };

enum class MediaKind { kUnknown, kImage, kVideo, kAudio };

struct ConvertOptions {
  std::string input;
  std::string output;
  std::string video_codec;
  std::string audio_codec;
  std::string cover_image;
  uint32_t width = 0;
  uint32_t height = 0;
  int32_t quality = 80;
  uint64_t target_size = 0;
  ZaimaCompressionPreset preset = ZAIMA_PRESET_NONE;
  TaskOverride task = TaskOverride::kAuto;
  ZaimaAccelMode accel_mode = ZAIMA_ACCEL_AUTO;
  bool eco = false;
  bool overwrite = false;
  bool stream_copy = false;
  bool cpu_only = false;
  bool gpu_only = false;
};

struct ProgressState {
  bool printed = false;
};

void print_usage(std::FILE* stream) {
  std::fprintf(stream, "zaima-cli - Zaima media conversion front end\n"
                       "\n"
                       "Usage:\n"
                       "  zaima-cli --info\n"
                       "  zaima-cli --version\n"
                       "  zaima-cli -i <input> -o <output> [options]\n"
                       "\n"
                       "Options:\n"
                       "  -h, --help          Show this help text\n"
                       "  -v, --version       Print the Zaima version\n"
                       "      --info          Print detected host capabilities\n"
                       "  -i, --input PATH    Input file\n"
                       "  -o, --output PATH   Output file\n"
                       "      --task TYPE     Force image, video, audio or audio2video\n"
                       "  -q, --quality N     Quality 1-100 (default 80, -1 = auto)\n"
                       "      --width N       Target width in pixels (0 = auto)\n"
                       "      --height N      Target height in pixels (0 = auto)\n"
                       "      --copy          Stream copy (remux) instead of re-encoding\n"
                       "      --cpu-only      Never use a hardware encoder\n"
                       "      --gpu-only      Fail if no hardware encoder is available\n"
                       "      --vcodec NAME   Video encoder (e.g. libx264, libx265, libvpx-vp9)\n"
                       "      --acodec NAME   Audio encoder (e.g. aac, libmp3lame, libopus)\n"
                       "      --preset NAME   Compression preset: archive, balanced, tiny\n"
                       "      --target-size N Output size cap (e.g. 10M, 25MB, 500K, bytes)\n"
                       "      --cover PATH    Cover image for audio-to-video jobs\n"
                       "      --eco           CPU Eco mode: fewer threads, lower priority\n"
                       "      --overwrite     Replace an existing output file\n");
}

void print_version() {
  std::printf("zaima-cli %s\n", zaima_get_version());
}

int print_info() {
  ZaimaSystemCaps caps{};
  const ZaimaStatus status = zaima_get_system_caps(&caps);
  if (status != ZAIMA_OK) {
    std::fprintf(stderr, "zaima-cli: cannot read system capabilities: %s\n",
                 zaima_status_string(status));
    return kExitFailure;
  }

  std::printf("Zaima %s\n", zaima_get_version());
  std::printf("OS:                %s\n", caps.os_name);
  std::printf("Architecture:      %s\n", caps.arch_name);
  std::printf("Logical CPU cores: %" PRIu32 "\n", caps.cpu_logical_cores);
  std::printf("Eco threads:       %" PRIu32 "\n", caps.recommended_threads);
  std::printf("Vulkan:            %s\n", caps.has_vulkan ? "yes" : "no");
  std::printf("HW video encoding: %s (%s)\n", caps.has_hw_video_enc ? "yes" : "no",
              caps.hw_backend);
  return kExitOk;
}

std::string lowercase_extension(const std::string& path) {
  std::string extension = std::filesystem::path(path).extension().string();
  for (char& character : extension) {
    if (character >= 'A' && character <= 'Z') {
      character = static_cast<char>(character - 'A' + 'a');
    }
  }
  return extension;
}

bool extension_in(const std::string& extension, std::initializer_list<const char*> choices) {
  for (const char* choice : choices) {
    if (extension == choice) {
      return true;
    }
  }
  return false;
}

MediaKind kind_from_path(const std::string& path) {
  const std::string extension = lowercase_extension(path);
  if (extension_in(extension,
                   {".jpg", ".jpeg", ".png", ".webp", ".avif", ".bmp", ".tif", ".tiff", ".gif"})) {
    return MediaKind::kImage;
  }
  if (extension_in(extension,
                   {".mp4", ".m4v", ".mkv", ".webm", ".mov", ".avi", ".ts", ".m2ts", ".y4m"})) {
    return MediaKind::kVideo;
  }
  if (extension_in(extension,
                   {".mp3", ".aac", ".m4a", ".opus", ".ogg", ".oga", ".flac", ".wav", ".mka"})) {
    return MediaKind::kAudio;
  }
  return MediaKind::kUnknown;
}

bool resolve_task(const ConvertOptions& options, ZaimaTaskType* task, std::string* error) {
  switch (options.task) {
    case TaskOverride::kImage:
      *task = ZAIMA_TASK_IMAGE_PROCESS;
      return true;
    case TaskOverride::kVideo:
      *task = ZAIMA_TASK_VIDEO_PROCESS;
      return true;
    case TaskOverride::kAudio:
      *task = ZAIMA_TASK_AUDIO_PROCESS;
      return true;
    case TaskOverride::kAudioToVideo:
      *task = ZAIMA_TASK_AUDIO_TO_VIDEO;
      return true;
    case TaskOverride::kAuto:
      break;
  }

  const MediaKind input_kind = kind_from_path(options.input);
  const MediaKind output_kind = kind_from_path(options.output);
  if (!options.cover_image.empty() && input_kind == MediaKind::kAudio) {
    *task = ZAIMA_TASK_AUDIO_TO_VIDEO;
    return true;
  }
  if (output_kind == MediaKind::kAudio) {
    *task = ZAIMA_TASK_AUDIO_PROCESS;
    return true;
  }
  if (output_kind == MediaKind::kVideo) {
    *task = ZAIMA_TASK_VIDEO_PROCESS;
    return true;
  }
  if (output_kind == MediaKind::kImage) {
    *task = ZAIMA_TASK_IMAGE_PROCESS;
    return true;
  }
  if (input_kind == MediaKind::kVideo) {
    *task = ZAIMA_TASK_VIDEO_PROCESS;
    return true;
  }
  if (input_kind == MediaKind::kAudio) {
    *task = ZAIMA_TASK_AUDIO_PROCESS;
    return true;
  }
  if (input_kind == MediaKind::kImage) {
    *task = ZAIMA_TASK_IMAGE_PROCESS;
    return true;
  }

  *error = "cannot infer task type; use --task <image|video|audio|audio2video>";
  return false;
}

bool parse_uint32(const char* text, uint32_t* out_value) {
  if (text == nullptr || text[0] == '\0' || text[0] == '-') {
    return false;
  }
  errno = 0;
  char* end = nullptr;
  const unsigned long value = std::strtoul(text, &end, 10);
  if (errno != 0 || end == text || *end != '\0' || value > 1000000UL) {
    return false;
  }
  *out_value = static_cast<uint32_t>(value);
  return true;
}

bool parse_quality(const char* text, int32_t* out_value) {
  if (text == nullptr || text[0] == '\0') {
    return false;
  }
  errno = 0;
  char* end = nullptr;
  const long value = std::strtol(text, &end, 10);
  if (errno != 0 || end == text || *end != '\0') {
    return false;
  }
  if (value != -1 && (value < 1 || value > 100)) {
    return false;
  }
  *out_value = static_cast<int32_t>(value);
  return true;
}

bool parse_task(const char* text, TaskOverride* task) {
  if (std::strcmp(text, "image") == 0) {
    *task = TaskOverride::kImage;
    return true;
  }
  if (std::strcmp(text, "video") == 0) {
    *task = TaskOverride::kVideo;
    return true;
  }
  if (std::strcmp(text, "audio") == 0) {
    *task = TaskOverride::kAudio;
    return true;
  }
  if (std::strcmp(text, "audio2video") == 0 || std::strcmp(text, "audio-to-video") == 0 ||
      std::strcmp(text, "a2v") == 0) {
    *task = TaskOverride::kAudioToVideo;
    return true;
  }
  return false;
}

bool parse_preset(const char* text, ZaimaCompressionPreset* preset) {
  if (std::strcmp(text, "none") == 0) {
    *preset = ZAIMA_PRESET_NONE;
    return true;
  }
  if (std::strcmp(text, "archive") == 0) {
    *preset = ZAIMA_PRESET_ARCHIVE;
    return true;
  }
  if (std::strcmp(text, "balanced") == 0) {
    *preset = ZAIMA_PRESET_WEB_BALANCED;
    return true;
  }
  if (std::strcmp(text, "tiny") == 0) {
    *preset = ZAIMA_PRESET_TINY_MOBILE;
    return true;
  }
  return false;
}

bool parse_size(const char* text, uint64_t* out_value) {
  if (text == nullptr || text[0] == '\0') {
    return false;
  }
  errno = 0;
  char* end = nullptr;
  const unsigned long long value = std::strtoull(text, &end, 10);
  if (errno != 0 || end == text) {
    return false;
  }

  std::string suffix(end);
  for (char& character : suffix) {
    if (character >= 'A' && character <= 'Z') {
      character = static_cast<char>(character - 'A' + 'a');
    }
  }
  uint64_t multiplier = 1;
  if (suffix.empty()) {
    multiplier = 1;
  } else if (suffix == "k" || suffix == "kb") {
    multiplier = 1024;
  } else if (suffix == "m" || suffix == "mb") {
    multiplier = 1024ULL * 1024ULL;
  } else if (suffix == "g" || suffix == "gb") {
    multiplier = 1024ULL * 1024ULL * 1024ULL;
  } else {
    return false;
  }

  if (value > UINT64_MAX / multiplier) {
    return false;
  }
  *out_value = static_cast<uint64_t>(value) * multiplier;
  return true;
}

bool parse_convert_args(int argc, char** argv, ConvertOptions* options, std::string* error) {
  for (int index = 1; index < argc; ++index) {
    const char* arg = argv[index];

    const auto take_value = [&](const char* name) -> const char* {
      if (index + 1 >= argc) {
        *error = std::string("missing value for ") + name;
        return nullptr;
      }
      return argv[++index];
    };

    if (std::strcmp(arg, "-i") == 0 || std::strcmp(arg, "--input") == 0) {
      const char* value = take_value(arg);
      if (value == nullptr) {
        return false;
      }
      options->input = value;
    } else if (std::strcmp(arg, "-o") == 0 || std::strcmp(arg, "--output") == 0) {
      const char* value = take_value(arg);
      if (value == nullptr) {
        return false;
      }
      options->output = value;
    } else if (std::strcmp(arg, "-q") == 0 || std::strcmp(arg, "--quality") == 0) {
      const char* value = take_value(arg);
      if (value == nullptr) {
        return false;
      }
      if (!parse_quality(value, &options->quality)) {
        *error = std::string("invalid quality '") + value + "' (expected 1-100 or -1)";
        return false;
      }
    } else if (std::strcmp(arg, "--width") == 0) {
      const char* value = take_value(arg);
      if (value == nullptr) {
        return false;
      }
      if (!parse_uint32(value, &options->width)) {
        *error = std::string("invalid width '") + value + "'";
        return false;
      }
    } else if (std::strcmp(arg, "--height") == 0) {
      const char* value = take_value(arg);
      if (value == nullptr) {
        return false;
      }
      if (!parse_uint32(value, &options->height)) {
        *error = std::string("invalid height '") + value + "'";
        return false;
      }
    } else if (std::strcmp(arg, "--task") == 0) {
      const char* value = take_value(arg);
      if (value == nullptr) {
        return false;
      }
      if (!parse_task(value, &options->task)) {
        *error = std::string("invalid task '") + value +
                 "' (expected image, video, audio or audio2video)";
        return false;
      }
    } else if (std::strcmp(arg, "--vcodec") == 0) {
      const char* value = take_value(arg);
      if (value == nullptr) {
        return false;
      }
      options->video_codec = value;
    } else if (std::strcmp(arg, "--acodec") == 0) {
      const char* value = take_value(arg);
      if (value == nullptr) {
        return false;
      }
      options->audio_codec = value;
    } else if (std::strcmp(arg, "--preset") == 0) {
      const char* value = take_value(arg);
      if (value == nullptr) {
        return false;
      }
      if (!parse_preset(value, &options->preset)) {
        *error = std::string("invalid preset '") + value + "' (expected archive, balanced or tiny)";
        return false;
      }
    } else if (std::strcmp(arg, "--target-size") == 0) {
      const char* value = take_value(arg);
      if (value == nullptr) {
        return false;
      }
      if (!parse_size(value, &options->target_size)) {
        *error = std::string("invalid target size '") + value +
                 "' (examples: 500K, 10M, 25MB, raw bytes)";
        return false;
      }
    } else if (std::strcmp(arg, "--cover") == 0) {
      const char* value = take_value(arg);
      if (value == nullptr) {
        return false;
      }
      options->cover_image = value;
    } else if (std::strcmp(arg, "--copy") == 0) {
      options->stream_copy = true;
    } else if (std::strcmp(arg, "--cpu-only") == 0) {
      options->cpu_only = true;
    } else if (std::strcmp(arg, "--gpu-only") == 0) {
      options->gpu_only = true;
    } else if (std::strcmp(arg, "--eco") == 0) {
      options->eco = true;
    } else if (std::strcmp(arg, "--overwrite") == 0) {
      options->overwrite = true;
    } else {
      *error = std::string("unknown option '") + arg + "'";
      return false;
    }
  }

  if (options->cpu_only && options->gpu_only) {
    *error = "cannot combine --cpu-only and --gpu-only";
    return false;
  }
  if (options->gpu_only) {
    options->accel_mode = ZAIMA_ACCEL_GPU_ONLY;
  } else if (options->cpu_only) {
    options->accel_mode = ZAIMA_ACCEL_CPU_ONLY;
  }

  if (options->input.empty()) {
    *error = "missing -i <input>";
    return false;
  }
  if (options->output.empty()) {
    *error = "missing -o <output>";
    return false;
  }
  return true;
}

void print_progress(float progress, const char* stage, void* user_data) {
  auto* state = static_cast<ProgressState*>(user_data);
  const int percent = static_cast<int>(progress * 100.0f + 0.5f);
  std::printf("\r[%-8s] %3d%%", stage, percent);
  std::fflush(stdout);
  state->printed = true;
}

bool file_size(const std::string& path, uintmax_t* size) {
  std::error_code error;
  const uintmax_t value = std::filesystem::file_size(path, error);
  if (error) {
    return false;
  }
  *size = value;
  return true;
}

void print_summary(const ConvertOptions& options) {
  uintmax_t input_size = 0;
  uintmax_t output_size = 0;
  std::printf("Output:   %s\n", options.output.c_str());
  if (!file_size(options.input, &input_size) || !file_size(options.output, &output_size)) {
    return;
  }

  double saved_percent = 0.0;
  if (input_size > 0) {
    saved_percent =
        (1.0 - static_cast<double>(output_size) / static_cast<double>(input_size)) * 100.0;
  }
  std::printf("Original: %" PRIuMAX " bytes\n", input_size);
  std::printf("Output:   %" PRIuMAX " bytes\n", output_size);
  std::printf("Saved:    %.1f%%\n", saved_percent);
}

int run_conversion(const ConvertOptions& options) {
  ZaimaTaskType task = ZAIMA_TASK_IMAGE_PROCESS;
  std::string task_error;
  if (!resolve_task(options, &task, &task_error)) {
    std::fprintf(stderr, "zaima-cli: %s\n", task_error.c_str());
    return kExitUsage;
  }

  ZaimaJobOptions job_options{};
  job_options.task_type = task;
  job_options.exec_mode = options.eco ? ZAIMA_EXEC_ECO_CPU : ZAIMA_EXEC_AUTO;
  job_options.accel_mode = options.accel_mode;
  job_options.input_path = options.input.c_str();
  job_options.output_path = options.output.c_str();
  job_options.target_width = options.width;
  job_options.target_height = options.height;
  job_options.quality = options.quality;
  job_options.overwrite = options.overwrite;
  job_options.stream_copy = options.stream_copy;
  job_options.video_codec = options.video_codec.empty() ? nullptr : options.video_codec.c_str();
  job_options.audio_codec = options.audio_codec.empty() ? nullptr : options.audio_codec.c_str();
  job_options.preset = options.preset;
  job_options.target_size_bytes = options.target_size;
  job_options.cover_image_path =
      options.cover_image.empty() ? nullptr : options.cover_image.c_str();

  ZaimaJob* job = zaima_job_create(&job_options);
  if (job == nullptr) {
    std::fprintf(stderr, "zaima-cli: invalid job options\n");
    return kExitUsage;
  }

  ProgressState progress{};
  const ZaimaStatus status = zaima_job_run(job, print_progress, &progress);
  zaima_job_destroy(job);

  if (progress.printed) {
    std::printf("\n");
  }
  if (status != ZAIMA_OK) {
    std::fprintf(stderr, "zaima-cli: conversion failed: %s\n", zaima_status_string(status));
    return kExitFailure;
  }

  print_summary(options);
  return kExitOk;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    print_usage(stdout);
    return kExitOk;
  }

  const char* first = argv[1];
  if (std::strcmp(first, "-h") == 0 || std::strcmp(first, "--help") == 0) {
    print_usage(stdout);
    return kExitOk;
  }
  if (std::strcmp(first, "-v") == 0 || std::strcmp(first, "--version") == 0) {
    print_version();
    return kExitOk;
  }
  if (std::strcmp(first, "--info") == 0) {
    return print_info();
  }

  ConvertOptions options;
  std::string error;
  if (!parse_convert_args(argc, argv, &options, &error)) {
    std::fprintf(stderr, "zaima-cli: %s\n\n", error.c_str());
    print_usage(stderr);
    return kExitUsage;
  }

  return run_conversion(options);
}
