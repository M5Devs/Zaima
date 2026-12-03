#include "zaima/zaima.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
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
    path_ = std::filesystem::temp_directory_path() / ("zaima-media-" + std::to_string(stamp));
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

void write_le16(std::ofstream& file, uint16_t value) {
  const unsigned char bytes[2] = {static_cast<unsigned char>(value & 0xFF),
                                  static_cast<unsigned char>((value >> 8) & 0xFF)};
  file.write(reinterpret_cast<const char*>(bytes), sizeof(bytes));
}

void write_le32(std::ofstream& file, uint32_t value) {
  const unsigned char bytes[4] = {static_cast<unsigned char>(value & 0xFF),
                                  static_cast<unsigned char>((value >> 8) & 0xFF),
                                  static_cast<unsigned char>((value >> 16) & 0xFF),
                                  static_cast<unsigned char>((value >> 24) & 0xFF)};
  file.write(reinterpret_cast<const char*>(bytes), sizeof(bytes));
}

bool write_y4m(const std::filesystem::path& path, int width, int height, int frame_count) {
  std::ofstream file(path, std::ios::binary);
  if (!file) {
    return false;
  }
  file << "YUV4MPEG2 W" << width << " H" << height << " F25:1 Ip A1:1 C420jpeg\n";
  const int chroma_width = width / 2;
  const int chroma_height = height / 2;
  for (int frame = 0; frame < frame_count; ++frame) {
    file << "FRAME\n";
    for (int y = 0; y < height; ++y) {
      for (int x = 0; x < width; ++x) {
        file.put(static_cast<char>((x * 4 + y * 2 + frame * 8) & 0xFF));
      }
    }
    for (int y = 0; y < chroma_height; ++y) {
      for (int x = 0; x < chroma_width; ++x) {
        file.put(static_cast<char>(96 + frame * 4));
      }
    }
    for (int y = 0; y < chroma_height; ++y) {
      for (int x = 0; x < chroma_width; ++x) {
        file.put(static_cast<char>(160 - frame * 4));
      }
    }
  }
  return file.good();
}

bool write_noisy_y4m(const std::filesystem::path& path, int width, int height, int frame_count) {
  std::ofstream file(path, std::ios::binary);
  if (!file) {
    return false;
  }
  file << "YUV4MPEG2 W" << width << " H" << height << " F25:1 Ip A1:1 C420jpeg\n";
  const int chroma_width = width / 2;
  const int chroma_height = height / 2;
  uint32_t state = 0x12345678U;
  for (int frame = 0; frame < frame_count; ++frame) {
    file << "FRAME\n";
    for (int y = 0; y < height; ++y) {
      for (int x = 0; x < width; ++x) {
        state = state * 1664525U + 1013904223U;
        file.put(static_cast<char>((state >> 24) & 0xFF));
      }
    }
    for (int y = 0; y < chroma_height; ++y) {
      for (int x = 0; x < chroma_width; ++x) {
        file.put(static_cast<char>(96 + frame * 4));
      }
    }
    for (int y = 0; y < chroma_height; ++y) {
      for (int x = 0; x < chroma_width; ++x) {
        file.put(static_cast<char>(160 - frame * 4));
      }
    }
  }
  return file.good();
}

bool write_ppm(const std::filesystem::path& path, int width, int height) {
  std::ofstream file(path, std::ios::binary);
  if (!file) {
    return false;
  }
  file << "P6\n" << width << " " << height << "\n255\n";
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      file.put(static_cast<char>((x * 255) / width));
      file.put(static_cast<char>((y * 255) / height));
      file.put(static_cast<char>(128));
    }
  }
  return file.good();
}

bool write_wav(const std::filesystem::path& path, int sample_rate, int sample_count) {
  constexpr uint16_t kChannels = 1;
  constexpr uint16_t kBitsPerSample = 16;
  const uint32_t data_size = static_cast<uint32_t>(sample_count) * kChannels * kBitsPerSample / 8;

  std::ofstream file(path, std::ios::binary);
  if (!file) {
    return false;
  }
  file.write("RIFF", 4);
  write_le32(file, 36 + data_size);
  file.write("WAVE", 4);
  file.write("fmt ", 4);
  write_le32(file, 16);
  write_le16(file, 1);
  write_le16(file, kChannels);
  write_le32(file, static_cast<uint32_t>(sample_rate));
  write_le32(file, static_cast<uint32_t>(sample_rate) * kChannels * kBitsPerSample / 8);
  write_le16(file, kChannels * kBitsPerSample / 8);
  write_le16(file, kBitsPerSample);
  file.write("data", 4);
  write_le32(file, data_size);
  for (int index = 0; index < sample_count; ++index) {
    const double time = static_cast<double>(index) / sample_rate;
    const double sample = 0.4 * std::sin(2.0 * 3.141592653589793 * 440.0 * time);
    write_le16(file, static_cast<uint16_t>(static_cast<int16_t>(sample * 32767.0)));
  }
  return file.good();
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

bool is_mp4_family(const std::filesystem::path& path) {
  std::ifstream file(path, std::ios::binary);
  char header[12] = {};
  file.read(header, sizeof(header));
  if (file.gcount() != static_cast<std::streamsize>(sizeof(header))) {
    return false;
  }
  return std::memcmp(header + 4, "ftyp", 4) == 0;
}

bool is_matroska(const std::filesystem::path& path) {
  return file_starts_with(path, {0x1A, 0x45, 0xDF, 0xA3});
}

bool is_ogg(const std::filesystem::path& path) {
  return file_starts_with(path, {'O', 'g', 'g', 'S'});
}

bool is_flac(const std::filesystem::path& path) {
  return file_starts_with(path, {'f', 'L', 'a', 'C'});
}

bool is_mp3(const std::filesystem::path& path) {
  std::ifstream file(path, std::ios::binary);
  unsigned char header[3] = {};
  file.read(reinterpret_cast<char*>(header), sizeof(header));
  if (file.gcount() != static_cast<std::streamsize>(sizeof(header))) {
    return false;
  }
  if (std::memcmp(header, "ID3", 3) == 0) {
    return true;
  }
  return header[0] == 0xFF && (header[1] & 0xE0) == 0xE0;
}

ZaimaJob* create_job(ZaimaTaskType task, const std::filesystem::path& input,
                     const std::filesystem::path& output, ZaimaExecMode exec_mode = ZAIMA_EXEC_AUTO,
                     ZaimaAccelMode accel_mode = ZAIMA_ACCEL_AUTO, bool stream_copy = false,
                     int32_t quality = 80, uint32_t width = 0, uint32_t height = 0,
                     const char* video_codec = nullptr, const char* audio_codec = nullptr,
                     ZaimaCompressionPreset preset = ZAIMA_PRESET_NONE, uint64_t target_size = 0,
                     const char* cover_image = nullptr) {
  const std::string input_path = input.string();
  const std::string output_path = output.string();

  ZaimaJobOptions options{};
  options.task_type = task;
  options.exec_mode = exec_mode;
  options.accel_mode = accel_mode;
  options.input_path = input_path.c_str();
  options.output_path = output_path.c_str();
  options.target_width = width;
  options.target_height = height;
  options.quality = quality;
  options.overwrite = true;
  options.stream_copy = stream_copy;
  options.video_codec = video_codec;
  options.audio_codec = audio_codec;
  options.preset = preset;
  options.target_size_bytes = target_size;
  options.cover_image_path = cover_image;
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

void test_video_transcode_and_resize() {
  TempDir dir;
  const auto source = dir.path() / "source.y4m";
  const auto output = dir.path() / "output.mp4";
  CHECK(write_y4m(source, 64, 48, 12));

  ZaimaJob* job = create_job(ZAIMA_TASK_VIDEO_PROCESS, source, output, ZAIMA_EXEC_ECO_CPU,
                             ZAIMA_ACCEL_AUTO, false, 70, 32, 0);
  CHECK(job != nullptr);

  ProgressLog log;
  const ZaimaStatus status = zaima_job_run(job, capture_progress, &log);
  zaima_job_destroy(job);

  CHECK(status == ZAIMA_OK);
  CHECK(std::filesystem::exists(output));
  CHECK(is_mp4_family(output));
  CHECK(!log.values.empty());
  if (!log.values.empty()) {
    CHECK(log.values.back() == 1.0f);
  }
}

void test_video_stream_copy() {
  TempDir dir;
  const auto source = dir.path() / "source.y4m";
  const auto mp4 = dir.path() / "encoded.mp4";
  const auto mkv = dir.path() / "remuxed.mkv";
  CHECK(write_y4m(source, 64, 48, 10));

  ZaimaJob* job = create_job(ZAIMA_TASK_VIDEO_PROCESS, source, mp4);
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_OK);
  zaima_job_destroy(job);

  job = create_job(ZAIMA_TASK_VIDEO_PROCESS, mp4, mkv, ZAIMA_EXEC_AUTO, ZAIMA_ACCEL_AUTO, true);
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_OK);
  zaima_job_destroy(job);
  CHECK(is_matroska(mkv));

  const auto rejected = dir.path() / "rejected.mkv";
  job = create_job(ZAIMA_TASK_VIDEO_PROCESS, mp4, rejected, ZAIMA_EXEC_AUTO, ZAIMA_ACCEL_AUTO, true,
                   80, 32, 0);
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_ERR_INVALID_ARG);
  zaima_job_destroy(job);
  CHECK(!std::filesystem::exists(rejected));
}

void test_audio_conversions() {
  TempDir dir;
  const auto source = dir.path() / "source.wav";
  CHECK(write_wav(source, 8000, 4000));

  const auto mp3 = dir.path() / "out.mp3";
  ZaimaJob* job = create_job(ZAIMA_TASK_AUDIO_PROCESS, source, mp3);
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_OK);
  zaima_job_destroy(job);
  CHECK(is_mp3(mp3));

  const auto ogg = dir.path() / "out.ogg";
  job = create_job(ZAIMA_TASK_AUDIO_PROCESS, source, ogg);
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_OK);
  zaima_job_destroy(job);
  CHECK(is_ogg(ogg));

  const auto flac = dir.path() / "out.flac";
  job = create_job(ZAIMA_TASK_AUDIO_PROCESS, source, flac);
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_OK);
  zaima_job_destroy(job);
  CHECK(is_flac(flac));

  const auto m4a = dir.path() / "out.m4a";
  job = create_job(ZAIMA_TASK_AUDIO_PROCESS, source, m4a);
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_OK);
  zaima_job_destroy(job);
  CHECK(is_mp4_family(m4a));

  const auto extracted = dir.path() / "extracted.mp3";
  job = create_job(ZAIMA_TASK_AUDIO_PROCESS, m4a, extracted);
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_OK);
  zaima_job_destroy(job);
  CHECK(is_mp3(extracted));

  const auto mka = dir.path() / "copy.mka";
  job = create_job(ZAIMA_TASK_AUDIO_PROCESS, m4a, mka, ZAIMA_EXEC_AUTO, ZAIMA_ACCEL_AUTO, true);
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_OK);
  zaima_job_destroy(job);
  CHECK(is_matroska(mka));
}

void test_audio_codec_override() {
  TempDir dir;
  const auto source = dir.path() / "source.wav";
  CHECK(write_wav(source, 8000, 2000));

  const auto opus = dir.path() / "out.ogg";
  ZaimaJob* job = create_job(ZAIMA_TASK_AUDIO_PROCESS, source, opus, ZAIMA_EXEC_AUTO,
                             ZAIMA_ACCEL_AUTO, false, 80, 0, 0, nullptr, "libopus");
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_OK);
  zaima_job_destroy(job);
  CHECK(is_ogg(opus));
}

void test_cancellation() {
  TempDir dir;
  const auto video = dir.path() / "source.y4m";
  CHECK(write_y4m(video, 32, 24, 6));

  const auto video_output = dir.path() / "cancelled.mp4";
  ZaimaJob* job = create_job(ZAIMA_TASK_VIDEO_PROCESS, video, video_output);
  CHECK(job != nullptr);
  zaima_job_cancel(job);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_ERR_CANCELLED);
  zaima_job_destroy(job);
  CHECK(!std::filesystem::exists(video_output));

  const auto audio = dir.path() / "source.wav";
  CHECK(write_wav(audio, 8000, 8000));
  const auto audio_output = dir.path() / "cancelled.mp3";
  job = create_job(ZAIMA_TASK_AUDIO_PROCESS, audio, audio_output);
  CHECK(job != nullptr);

  ProgressLog log;
  log.cancel_job = job;
  log.cancel_at = 0.0f;
  CHECK(zaima_job_run(job, capture_progress, &log) == ZAIMA_ERR_CANCELLED);
  zaima_job_destroy(job);
  CHECK(!std::filesystem::exists(audio_output));
  CHECK(!log.values.empty());
}

void test_gpu_only_falls_back_or_fails() {
  TempDir dir;
  const auto video = dir.path() / "source.y4m";
  CHECK(write_y4m(video, 32, 24, 4));

  ZaimaSystemCaps caps{};
  CHECK(zaima_get_system_caps(&caps) == ZAIMA_OK);

  const auto output = dir.path() / "gpu-only.mp4";
  ZaimaJob* job =
      create_job(ZAIMA_TASK_VIDEO_PROCESS, video, output, ZAIMA_EXEC_AUTO, ZAIMA_ACCEL_GPU_ONLY);
  CHECK(job != nullptr);
  const ZaimaStatus status = zaima_job_run(job, nullptr, nullptr);
  zaima_job_destroy(job);

  if (!caps.has_hw_video_enc) {
    CHECK(status == ZAIMA_ERR_UNSUPPORTED);
    CHECK(!std::filesystem::exists(output));
  } else {
    CHECK(status == ZAIMA_OK);
  }

  const auto audio = dir.path() / "source.wav";
  CHECK(write_wav(audio, 8000, 1000));
  const auto audio_output = dir.path() / "gpu-only.mp3";
  job = create_job(ZAIMA_TASK_AUDIO_PROCESS, audio, audio_output, ZAIMA_EXEC_AUTO,
                   ZAIMA_ACCEL_GPU_ONLY);
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_ERR_UNSUPPORTED);
  zaima_job_destroy(job);
  CHECK(!std::filesystem::exists(audio_output));
}

void test_unsupported_combinations() {
  TempDir dir;
  const auto video = dir.path() / "source.y4m";
  const auto audio = dir.path() / "source.wav";
  CHECK(write_y4m(video, 32, 24, 4));
  CHECK(write_wav(audio, 8000, 1000));

  ZaimaJob* job = create_job(ZAIMA_TASK_VIDEO_PROCESS, audio, dir.path() / "no-video.mp4");
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_ERR_UNSUPPORTED);
  zaima_job_destroy(job);

  job = create_job(ZAIMA_TASK_VIDEO_PROCESS, video, dir.path() / "h264.webm", ZAIMA_EXEC_AUTO,
                   ZAIMA_ACCEL_AUTO, false, 80, 0, 0, "libx264");
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_ERR_UNSUPPORTED);
  zaima_job_destroy(job);

  job = create_job(ZAIMA_TASK_AUDIO_PROCESS, audio, dir.path() / "unknown.xyz", ZAIMA_EXEC_AUTO,
                   ZAIMA_ACCEL_AUTO, false, 80, 0, 0, nullptr, "no-such-encoder");
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_ERR_UNSUPPORTED);
  zaima_job_destroy(job);
}

void test_job_option_copying() {
  TempDir dir;
  const auto video = dir.path() / "source.y4m";
  CHECK(write_y4m(video, 32, 24, 4));

  const auto output = dir.path() / "explicit.mkv";
  std::string codec = "libx264";
  ZaimaJob* job = create_job(ZAIMA_TASK_VIDEO_PROCESS, video, output, ZAIMA_EXEC_AUTO,
                             ZAIMA_ACCEL_AUTO, false, 60, 0, 0, codec.c_str());
  CHECK(job != nullptr);
  codec.assign("corrupted-after-create");
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_OK);
  zaima_job_destroy(job);
  CHECK(is_matroska(output));
}

void test_compression_presets() {
  TempDir dir;
  const auto source = dir.path() / "noisy.y4m";
  CHECK(write_noisy_y4m(source, 160, 120, 50));

  const auto archive = dir.path() / "archive.mp4";
  ZaimaJob* job =
      create_job(ZAIMA_TASK_VIDEO_PROCESS, source, archive, ZAIMA_EXEC_ECO_CPU,
                 ZAIMA_ACCEL_CPU_ONLY, false, 80, 0, 0, nullptr, nullptr, ZAIMA_PRESET_ARCHIVE);
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_OK);
  zaima_job_destroy(job);
  CHECK(is_mp4_family(archive));

  const auto tiny = dir.path() / "tiny.mp4";
  job = create_job(ZAIMA_TASK_VIDEO_PROCESS, source, tiny, ZAIMA_EXEC_ECO_CPU, ZAIMA_ACCEL_CPU_ONLY,
                   false, 80, 0, 0, nullptr, nullptr, ZAIMA_PRESET_TINY_MOBILE);
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_OK);
  zaima_job_destroy(job);
  CHECK(is_mp4_family(tiny));

  std::error_code error;
  const uintmax_t archive_size = std::filesystem::file_size(archive, error);
  CHECK(!error);
  const uintmax_t tiny_size = std::filesystem::file_size(tiny, error);
  CHECK(!error);
  CHECK(tiny_size < archive_size);
}

void test_target_size() {
  TempDir dir;
  const auto source = dir.path() / "noisy.y4m";
  CHECK(write_noisy_y4m(source, 320, 240, 75));

  const auto source_mp4 = dir.path() / "source.mp4";
  ZaimaJob* job = create_job(ZAIMA_TASK_VIDEO_PROCESS, source, source_mp4, ZAIMA_EXEC_ECO_CPU,
                             ZAIMA_ACCEL_CPU_ONLY);
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_OK);
  zaima_job_destroy(job);

  const uint64_t target = 150ULL * 1024ULL;
  const auto output = dir.path() / "target.mp4";
  job = create_job(ZAIMA_TASK_VIDEO_PROCESS, source_mp4, output, ZAIMA_EXEC_ECO_CPU,
                   ZAIMA_ACCEL_CPU_ONLY, false, 80, 0, 0, nullptr, nullptr, ZAIMA_PRESET_NONE,
                   target);
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_OK);
  zaima_job_destroy(job);

  std::error_code error;
  const uintmax_t output_size = std::filesystem::file_size(output, error);
  CHECK(!error);
  CHECK(output_size <= target);

  job = create_job(ZAIMA_TASK_VIDEO_PROCESS, source_mp4, dir.path() / "too-small.mp4",
                   ZAIMA_EXEC_ECO_CPU, ZAIMA_ACCEL_CPU_ONLY, false, 80, 0, 0, nullptr, nullptr,
                   ZAIMA_PRESET_NONE, 1024);
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_ERR_INVALID_ARG);
  zaima_job_destroy(job);

  job = create_job(ZAIMA_TASK_VIDEO_PROCESS, source_mp4, dir.path() / "copy-target.mp4",
                   ZAIMA_EXEC_ECO_CPU, ZAIMA_ACCEL_CPU_ONLY, true, 80, 0, 0, nullptr, nullptr,
                   ZAIMA_PRESET_NONE, target);
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_ERR_INVALID_ARG);
  zaima_job_destroy(job);
}

void test_audio_to_video() {
  TempDir dir;
  const auto audio = dir.path() / "audio.wav";
  const auto cover = dir.path() / "cover.ppm";
  CHECK(write_wav(audio, 8000, 16000));
  CHECK(write_ppm(cover, 320, 240));

  const auto output = dir.path() / "cover-video.mp4";
  ZaimaJob* job =
      create_job(ZAIMA_TASK_AUDIO_TO_VIDEO, audio, output, ZAIMA_EXEC_ECO_CPU, ZAIMA_ACCEL_CPU_ONLY,
                 false, 80, 0, 0, nullptr, nullptr, ZAIMA_PRESET_NONE, 0, cover.string().c_str());
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_OK);
  zaima_job_destroy(job);
  CHECK(is_mp4_family(output));

  std::error_code error;
  const uintmax_t output_size = std::filesystem::file_size(output, error);
  CHECK(!error);
  CHECK(output_size > 2000);

  const auto extracted = dir.path() / "extracted.mp3";
  job = create_job(ZAIMA_TASK_AUDIO_PROCESS, output, extracted);
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_OK);
  zaima_job_destroy(job);
  CHECK(is_mp3(extracted));

  const auto missing_cover = dir.path() / "missing.mp4";
  job = create_job(ZAIMA_TASK_AUDIO_TO_VIDEO, audio, missing_cover, ZAIMA_EXEC_ECO_CPU,
                   ZAIMA_ACCEL_CPU_ONLY, false, 80, 0, 0, nullptr, nullptr, ZAIMA_PRESET_NONE, 0,
                   (dir.path() / "nope.ppm").string().c_str());
  CHECK(job != nullptr);
  CHECK(zaima_job_run(job, nullptr, nullptr) == ZAIMA_ERR_INVALID_ARG);
  zaima_job_destroy(job);

  CHECK(create_job(ZAIMA_TASK_AUDIO_TO_VIDEO, audio, dir.path() / "no-cover.mp4") == nullptr);
}

}  // namespace

int main() {
  test_video_transcode_and_resize();
  test_video_stream_copy();
  test_audio_conversions();
  test_audio_codec_override();
  test_cancellation();
  test_gpu_only_falls_back_or_fails();
  test_unsupported_combinations();
  test_job_option_copying();
  test_compression_presets();
  test_target_size();
  test_audio_to_video();

  if (g_failures != 0) {
    std::fprintf(stderr, "%d check(s) failed\n", g_failures);
    return 1;
  }

  std::printf("all media checks passed\n");
  return 0;
}
