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

struct ConvertOptions {
  std::string input;
  std::string output;
  uint32_t width = 0;
  uint32_t height = 0;
  int32_t quality = 80;
  bool eco = false;
  bool overwrite = false;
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
                       "  -i, --input PATH    Input image path\n"
                       "  -o, --output PATH   Output image (.jpg, .jpeg, .png, .webp, .avif)\n"
                       "  -q, --quality N     Quality 1-100 (default 80, -1 = auto)\n"
                       "      --width N       Target width in pixels (0 = auto)\n"
                       "      --height N      Target height in pixels (0 = auto)\n"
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
  std::printf("HW video encoding: %s\n", caps.has_hw_video_enc ? "yes" : "no");
  return kExitOk;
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
    } else if (std::strcmp(arg, "--eco") == 0) {
      options->eco = true;
    } else if (std::strcmp(arg, "--overwrite") == 0) {
      options->overwrite = true;
    } else {
      *error = std::string("unknown option '") + arg + "'";
      return false;
    }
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
  ZaimaJobOptions job_options{};
  job_options.task_type = ZAIMA_TASK_IMAGE_PROCESS;
  job_options.exec_mode = options.eco ? ZAIMA_EXEC_ECO_CPU : ZAIMA_EXEC_AUTO;
  job_options.input_path = options.input.c_str();
  job_options.output_path = options.output.c_str();
  job_options.target_width = options.width;
  job_options.target_height = options.height;
  job_options.quality = options.quality;
  job_options.overwrite = options.overwrite;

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
