#include "zaima/zaima.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

namespace {

int g_failures = 0;

void check(bool condition, const char* expression, int line) {
  if (!condition) {
    std::fprintf(stderr, "FAILED line %d: %s\n", line, expression);
    ++g_failures;
  }
}

#define CHECK(expression) check((expression), #expression, __LINE__)

class TempDir {
public:
  TempDir() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path_ = std::filesystem::temp_directory_path() / ("zaima-tests-" + std::to_string(stamp));
    std::filesystem::create_directories(path_);
  }

  ~TempDir() {
    std::error_code error;
    std::filesystem::remove_all(path_, error);
  }

  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;

  const std::filesystem::path& path() const {
    return path_;
  }

private:
  std::filesystem::path path_;
};

bool write_ppm(const std::filesystem::path& path, int width, int height) {
  std::ofstream file(path, std::ios::binary);
  if (!file) {
    return false;
  }
  file << "P6\n" << width << " " << height << "\n255\n";
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      const unsigned char pixel[3] = {
          static_cast<unsigned char>((x * 255) / std::max(1, width - 1)),
          static_cast<unsigned char>((y * 255) / std::max(1, height - 1)),
          static_cast<unsigned char>(((x + y) * 255) / std::max(1, width + height - 2))};
      file.write(reinterpret_cast<const char*>(pixel), sizeof(pixel));
    }
  }
  return file.good();
}

bool read_png_size(const std::filesystem::path& path, int* width, int* height) {
  std::ifstream file(path, std::ios::binary);
  unsigned char header[24] = {};
  file.read(reinterpret_cast<char*>(header), sizeof(header));
  if (file.gcount() != static_cast<std::streamsize>(sizeof(header))) {
    return false;
  }
  if (header[0] != 0x89 || header[1] != 'P' || header[2] != 'N' || header[3] != 'G') {
    return false;
  }

  const auto read_be32 = [&header](std::size_t offset) {
    return (static_cast<uint32_t>(header[offset]) << 24) |
           (static_cast<uint32_t>(header[offset + 1]) << 16) |
           (static_cast<uint32_t>(header[offset + 2]) << 8) |
           static_cast<uint32_t>(header[offset + 3]);
  };
  *width = static_cast<int>(read_be32(16));
  *height = static_cast<int>(read_be32(20));
  return *width > 0 && *height > 0;
}

bool file_starts_with(const std::filesystem::path& path, const std::vector<unsigned char>& prefix) {
  std::ifstream file(path, std::ios::binary);
  std::vector<unsigned char> buffer(prefix.size());
  file.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
  if (file.gcount() != static_cast<std::streamsize>(buffer.size())) {
    return false;
  }
  return buffer == prefix;
}

bool is_jpeg(const std::filesystem::path& path) {
  return file_starts_with(path, {0xFF, 0xD8, 0xFF});
}

bool is_png(const std::filesystem::path& path) {
  return file_starts_with(path, {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A});
}

bool is_webp(const std::filesystem::path& path) {
  std::ifstream file(path, std::ios::binary);
  char header[12] = {};
  file.read(header, sizeof(header));
  if (file.gcount() != static_cast<std::streamsize>(sizeof(header))) {
    return false;
  }
  return std::memcmp(header, "RIFF", 4) == 0 && std::memcmp(header + 8, "WEBP", 4) == 0;
}

ZaimaJob* create_job(const std::filesystem::path& input, const std::filesystem::path& output,
                     ZaimaExecMode mode = ZAIMA_EXEC_AUTO, int32_t quality = 80, uint32_t width = 0,
                     uint32_t height = 0, bool overwrite = true) {
  const std::string input_path = input.string();
  const std::string output_path = output.string();

  ZaimaJobOptions options{};
  options.task_type = ZAIMA_TASK_IMAGE_PROCESS;
  options.exec_mode = mode;
  options.input_path = input_path.c_str();
  options.output_path = output_path.c_str();
  options.target_width = width;
  options.target_height = height;
  options.quality = quality;
  options.overwrite = overwrite;
  return zaima_job_create(&options);
}

struct ProgressLog {
  std::vector<float> values;
  std::vector<std::string> stages;
  ZaimaJob* cancel_job = nullptr;
  float cancel_at = 2.0f;
};

void capture_progress(float progress, const char* stage, void* user_data) {
  auto* log = static_cast<ProgressLog*>(user_data);
  log->values.push_back(progress);
  log->stages.emplace_back(stage != nullptr ? stage : "");
  if (log->cancel_job != nullptr && progress >= log->cancel_at) {
    zaima_job_cancel(log->cancel_job);
  }
}

bool has_stage(const ProgressLog& log, const char* stage) {
  return std::find(log.stages.begin(), log.stages.end(), stage) != log.stages.end();
}

void test_create_validation() {
  ZaimaJobOptions options{};
  options.task_type = ZAIMA_TASK_IMAGE_PROCESS;
  options.exec_mode = ZAIMA_EXEC_AUTO;
  options.input_path = "input.png";
  options.output_path = "output.png";
  options.quality = 80;

  CHECK(zaima_job_create(nullptr) == nullptr);

  ZaimaJob* job = zaima_job_create(&options);
  CHECK(job != nullptr);
  zaima_job_destroy(job);

  ZaimaJobOptions invalid = options;
  invalid.task_type = static_cast<ZaimaTaskType>(99);
  CHECK(zaima_job_create(&invalid) == nullptr);

  invalid = options;
  invalid.exec_mode = static_cast<ZaimaExecMode>(99);
  CHECK(zaima_job_create(&invalid) == nullptr);

  invalid = options;
  invalid.quality = 0;
  CHECK(zaima_job_create(&invalid) == nullptr);

  invalid = options;
  invalid.quality = 101;
  CHECK(zaima_job_create(&invalid) == nullptr);

  invalid = options;
  invalid.quality = -2;
  CHECK(zaima_job_create(&invalid) == nullptr);

  invalid = options;
  invalid.input_path = nullptr;
  CHECK(zaima_job_create(&invalid) == nullptr);

  invalid = options;
  invalid.input_path = "";
  CHECK(zaima_job_create(&invalid) == nullptr);

  invalid = options;
  invalid.output_path = nullptr;
  CHECK(zaima_job_create(&invalid) == nullptr);

  invalid = options;
  invalid.output_path = "";
  CHECK(zaima_job_create(&invalid) == nullptr);
}

void test_webp_convert_and_resize() {
  TempDir dir;
  const auto source = dir.path() / "source.ppm";
  const auto webp = dir.path() / "out.webp";
  const auto roundtrip = dir.path() / "roundtrip.png";
  CHECK(write_ppm(source, 64, 48));

  ZaimaJob* job = create_job(source, webp, ZAIMA_EXEC_AUTO, 80, 32, 0);
  CHECK(job != nullptr);

  ProgressLog log;
  const ZaimaStatus status = zaima_job_run(job, capture_progress, &log);
  zaima_job_destroy(job);

  CHECK(status == ZAIMA_OK);
  CHECK(std::filesystem::exists(webp));
  CHECK(is_webp(webp));

  CHECK(!log.values.empty());
  if (!log.values.empty()) {
    CHECK(log.values.back() == 1.0f);
    for (std::size_t index = 1; index < log.values.size(); ++index) {
      CHECK(log.values[index] >= log.values[index - 1]);
    }
  }
  CHECK(has_stage(log, "loading"));
  CHECK(has_stage(log, "resizing"));
  CHECK(has_stage(log, "encoding"));
  CHECK(has_stage(log, "done"));

  ZaimaJob* probe = create_job(webp, roundtrip);
  CHECK(probe != nullptr);
  CHECK(zaima_job_run(probe, nullptr, nullptr) == ZAIMA_OK);
  zaima_job_destroy(probe);

  int width = 0;
  int height = 0;
  CHECK(read_png_size(roundtrip, &width, &height));
  CHECK(width == 32);
  CHECK(height == 24);
}

void test_jpeg_convert() {
  TempDir dir;
  const auto source = dir.path() / "source.ppm";
  const auto jpeg = dir.path() / "out.jpeg";
  CHECK(write_ppm(source, 40, 30));

  ZaimaJob* job = create_job(source, jpeg, ZAIMA_EXEC_AUTO, 90);
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_OK);
  zaima_job_destroy(job);

  CHECK(std::filesystem::exists(jpeg));
  CHECK(is_jpeg(jpeg));
}

void test_eco_mode_png() {
  TempDir dir;
  const auto source = dir.path() / "source.ppm";
  const auto png = dir.path() / "out.png";
  CHECK(write_ppm(source, 48, 32));

  ZaimaJob* job = create_job(source, png, ZAIMA_EXEC_ECO_CPU, 80);
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_OK);
  zaima_job_destroy(job);

  CHECK(std::filesystem::exists(png));
  CHECK(is_png(png));
}

void test_cancel_before_run() {
  TempDir dir;
  const auto source = dir.path() / "source.ppm";
  const auto output = dir.path() / "out.png";
  CHECK(write_ppm(source, 16, 16));

  ZaimaJob* job = create_job(source, output);
  CHECK(job != nullptr);
  zaima_job_cancel(job);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_ERR_CANCELLED);
  zaima_job_destroy(job);

  CHECK(!std::filesystem::exists(output));
}

void test_cancel_during_run() {
  TempDir dir;
  const auto source = dir.path() / "source.ppm";
  const auto output = dir.path() / "out.png";
  CHECK(write_ppm(source, 128, 96));

  ZaimaJob* job = create_job(source, output);
  CHECK(job != nullptr);

  ProgressLog log;
  log.cancel_job = job;
  log.cancel_at = 0.1f;
  CHECK(zaima_job_run(job, capture_progress, &log) == ZAIMA_ERR_CANCELLED);
  zaima_job_destroy(job);

  CHECK(!std::filesystem::exists(output));
  CHECK(!log.values.empty());
}

void test_overwrite_guard() {
  TempDir dir;
  const auto source = dir.path() / "source.ppm";
  const auto output = dir.path() / "out.png";
  CHECK(write_ppm(source, 16, 16));
  {
    std::ofstream existing(output);
    existing << "keep";
  }

  ZaimaJob* job = create_job(source, output, ZAIMA_EXEC_AUTO, 80, 0, 0, false);
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_ERR_IO);
  zaima_job_destroy(job);

  job = create_job(source, output, ZAIMA_EXEC_AUTO, 80, 0, 0, true);
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_OK);
  zaima_job_destroy(job);
  CHECK(is_png(output));
}

void test_invalid_run_cases() {
  CHECK(zaima_job_run(nullptr, nullptr, nullptr) == ZAIMA_ERR_INVALID_ARG);
  zaima_job_cancel(nullptr);
  zaima_job_destroy(nullptr);

  TempDir dir;
  const auto source = dir.path() / "source.ppm";
  CHECK(write_ppm(source, 16, 16));

  ZaimaJob* job = create_job(source, dir.path() / "out.gif");
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_ERR_UNSUPPORTED);
  zaima_job_destroy(job);

  job = create_job(dir.path() / "missing.png", dir.path() / "out.png");
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_ERR_IO);
  zaima_job_destroy(job);

  job = create_job(source, source);
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_ERR_INVALID_ARG);
  zaima_job_destroy(job);
}

}  // namespace

int main() {
  test_create_validation();
  test_webp_convert_and_resize();
  test_jpeg_convert();
  test_eco_mode_png();
  test_cancel_before_run();
  test_cancel_during_run();
  test_overwrite_guard();
  test_invalid_run_cases();

  if (g_failures != 0) {
    std::fprintf(stderr, "%d check(s) failed\n", g_failures);
    return 1;
  }

  std::printf("all job checks passed\n");
  return 0;
}
