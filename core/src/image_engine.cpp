#include "image_engine.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <vips/vips.h>

namespace zaima::engine {
namespace {

constexpr int kDefaultQuality = 80;
constexpr int kMinQuality = 1;
constexpr int kMaxQuality = 100;
constexpr int kMaxPngCompression = 9;

std::mutex g_vips_init_mutex;
bool g_vips_initialized = false;
ZaimaStatus g_vips_init_status = ZAIMA_ERR_ENGINE;

ZaimaStatus ensure_vips() {
  const std::lock_guard<std::mutex> lock(g_vips_init_mutex);
  if (g_vips_initialized) {
    return g_vips_init_status;
  }
  g_vips_init_status = VIPS_INIT("zaima") == 0 ? ZAIMA_OK : ZAIMA_ERR_ENGINE;
  if (g_vips_init_status != ZAIMA_OK) {
    vips_error_clear();
  }
  g_vips_initialized = true;
  return g_vips_init_status;
}

struct VipsImageDeleter {
  void operator()(VipsImage* image) const {
    if (image != nullptr) {
      g_object_unref(image);
    }
  }
};

using VipsImagePtr = std::unique_ptr<VipsImage, VipsImageDeleter>;

enum class ImageFormat { kJpeg, kPng, kWebp, kAvif };

std::string lowercase_extension(const std::string& path) {
  std::string extension = std::filesystem::path(path).extension().string();
  std::transform(extension.begin(), extension.end(), extension.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return extension;
}

bool format_from_path(const std::string& path, ImageFormat* format) {
  const std::string extension = lowercase_extension(path);
  if (extension == ".jpg" || extension == ".jpeg") {
    *format = ImageFormat::kJpeg;
    return true;
  }
  if (extension == ".png") {
    *format = ImageFormat::kPng;
    return true;
  }
  if (extension == ".webp") {
    *format = ImageFormat::kWebp;
    return true;
  }
  if (extension == ".avif") {
    *format = ImageFormat::kAvif;
    return true;
  }
  return false;
}

void report(ZaimaProgressCallback cb, void* user_data, float progress, const char* stage) {
  if (cb != nullptr) {
    cb(progress, stage, user_data);
  }
}

bool is_cancelled(const ZaimaJob& job) {
  return job.cancel_requested.load(std::memory_order_relaxed);
}

bool file_exists(const std::string& path) {
  std::error_code error;
  return std::filesystem::exists(path, error) && !error;
}

bool same_file(const std::string& lhs, const std::string& rhs) {
  std::error_code lhs_error;
  std::error_code rhs_error;
  const std::filesystem::path lhs_path = std::filesystem::weakly_canonical(lhs, lhs_error);
  const std::filesystem::path rhs_path = std::filesystem::weakly_canonical(rhs, rhs_error);
  if (lhs_error || rhs_error) {
    return lhs == rhs;
  }
  return lhs_path == rhs_path;
}

int effective_quality(int32_t quality) {
  if (quality < 0) {
    return kDefaultQuality;
  }
  return std::clamp(static_cast<int>(quality), kMinQuality, kMaxQuality);
}

int png_compression(int quality) {
  return std::clamp(kMaxPngCompression - (quality * kMaxPngCompression) / kMaxQuality, 0,
                    kMaxPngCompression);
}

bool compute_scales(const VipsImage* image, uint32_t target_width, uint32_t target_height,
                    double* hscale, double* vscale) {
  if (target_width == 0 && target_height == 0) {
    return false;
  }
  const double width = static_cast<double>(image->Xsize);
  const double height = static_cast<double>(image->Ysize);
  if (width <= 0.0 || height <= 0.0) {
    return false;
  }

  if (target_width > 0 && target_height > 0) {
    *hscale = static_cast<double>(target_width) / width;
    *vscale = static_cast<double>(target_height) / height;
  } else if (target_width > 0) {
    *hscale = *vscale = static_cast<double>(target_width) / width;
  } else {
    *hscale = *vscale = static_cast<double>(target_height) / height;
  }
  return true;
}

bool save_image(VipsImage* image, const std::string& path, ImageFormat format, int quality) {
  switch (format) {
    case ImageFormat::kJpeg:
      return vips_jpegsave(image, path.c_str(), "Q", quality, nullptr) == 0;
    case ImageFormat::kPng:
      return vips_pngsave(image, path.c_str(), "compression", png_compression(quality), nullptr) ==
             0;
    case ImageFormat::kWebp:
      return vips_webpsave(image, path.c_str(), "Q", quality, nullptr) == 0;
    case ImageFormat::kAvif:
      return vips_heifsave(image, path.c_str(), "Q", quality, "compression",
                           VIPS_FOREIGN_HEIF_COMPRESSION_AV1, nullptr) == 0;
  }
  return false;
}

/** Applies the job's concurrency cap to libvips and restores the old value. */
class VipsConcurrencyGuard {
public:
  explicit VipsConcurrencyGuard(const eco::Settings& settings) : previous_(vips_concurrency_get()) {
    if (settings.limit_concurrency && settings.concurrency > 0) {
      vips_concurrency_set(static_cast<int>(settings.concurrency));
    }
  }

  ~VipsConcurrencyGuard() {
    vips_concurrency_set(previous_);
  }

  VipsConcurrencyGuard(const VipsConcurrencyGuard&) = delete;
  VipsConcurrencyGuard& operator=(const VipsConcurrencyGuard&) = delete;

private:
  int previous_;
};

}  // namespace

ZaimaStatus process_image(const ZaimaJob& job, ZaimaProgressCallback cb, void* user_data,
                          const eco::Settings& settings) {
  if (job.input_path.empty() || job.output_path.empty()) {
    return ZAIMA_ERR_INVALID_ARG;
  }
  if (is_cancelled(job)) {
    return ZAIMA_ERR_CANCELLED;
  }
  if (same_file(job.input_path, job.output_path)) {
    return ZAIMA_ERR_INVALID_ARG;
  }
  if (!job.overwrite && file_exists(job.output_path)) {
    return ZAIMA_ERR_IO;
  }

  ImageFormat format{};
  if (!format_from_path(job.output_path, &format)) {
    return ZAIMA_ERR_UNSUPPORTED;
  }

  const ZaimaStatus init_status = ensure_vips();
  if (init_status != ZAIMA_OK) {
    return init_status;
  }

  // libvips concurrency is process-global, so engine runs are serialized to
  // keep one job's Eco settings from leaking into another job.
  static std::mutex engine_mutex;
  const std::lock_guard<std::mutex> lock(engine_mutex);

  VipsConcurrencyGuard concurrency_guard(settings);

  report(cb, user_data, 0.1f, "loading");
  if (is_cancelled(job)) {
    return ZAIMA_ERR_CANCELLED;
  }

  VipsImagePtr input(vips_image_new_from_file(job.input_path.c_str(), nullptr));
  if (!input) {
    vips_error_clear();
    return ZAIMA_ERR_IO;
  }

  if (is_cancelled(job)) {
    return ZAIMA_ERR_CANCELLED;
  }
  report(cb, user_data, 0.4f, "resizing");

  VipsImage* output = input.get();
  VipsImagePtr resized;
  double hscale = 1.0;
  double vscale = 1.0;
  if (compute_scales(input.get(), job.target_width, job.target_height, &hscale, &vscale)) {
    VipsImage* raw_resized = nullptr;
    if (vips_resize(input.get(), &raw_resized, hscale, "vscale", vscale, nullptr) != 0) {
      vips_error_clear();
      return ZAIMA_ERR_ENGINE;
    }
    resized.reset(raw_resized);
    output = resized.get();
  }

  if (is_cancelled(job)) {
    return ZAIMA_ERR_CANCELLED;
  }
  report(cb, user_data, 0.7f, "encoding");

  if (!save_image(output, job.output_path, format, effective_quality(job.quality))) {
    vips_error_clear();
    std::error_code remove_error;
    std::filesystem::remove(job.output_path, remove_error);
    return ZAIMA_ERR_ENGINE;
  }

  report(cb, user_data, 1.0f, "done");
  return ZAIMA_OK;
}

}  // namespace zaima::engine
