#include "zaima/zaima.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>

#if ZAIMA_ENABLE_FFMPEG
extern "C" {
#  include <libavcodec/avcodec.h>
#  include <libavutil/hwcontext.h>
#  include <libavutil/log.h>
}
#endif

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

#if ZAIMA_ENABLE_FFMPEG
struct HwProbeResult {
  bool available = false;
  const char* backend = "none";
};

struct HwCandidate {
  const char* backend;
  const char* encoder;
  AVHWDeviceType device;
};

const HwCandidate* hw_candidates(std::size_t* count) {
  static const HwCandidate kCandidates[] = {
#  if defined(_WIN32)
      {"nvenc", "h264_nvenc", AV_HWDEVICE_TYPE_CUDA},
      {"qsv", "h264_qsv", AV_HWDEVICE_TYPE_QSV},
      {"amf", "h264_amf", AV_HWDEVICE_TYPE_NONE},
#  elif defined(__APPLE__)
      {"videotoolbox", "h264_videotoolbox", AV_HWDEVICE_TYPE_VIDEOTOOLBOX},
#  elif defined(__ANDROID__)
      {"mediacodec", "h264_mediacodec", AV_HWDEVICE_TYPE_MEDIACODEC},
#  else
      {"nvenc", "h264_nvenc", AV_HWDEVICE_TYPE_CUDA},
      {"vaapi", "h264_vaapi", AV_HWDEVICE_TYPE_VAAPI},
      {"qsv", "h264_qsv", AV_HWDEVICE_TYPE_QSV},
#  endif
  };
  *count = sizeof(kCandidates) / sizeof(kCandidates[0]);
  return kCandidates;
}

/** Silences FFmpeg diagnostics while probing devices that may be absent. */
class QuietLogLevel {
public:
  QuietLogLevel() : previous_(av_log_get_level()) {
    av_log_set_level(AV_LOG_QUIET);
  }

  ~QuietLogLevel() {
    av_log_set_level(previous_);
  }

  QuietLogLevel(const QuietLogLevel&) = delete;
  QuietLogLevel& operator=(const QuietLogLevel&) = delete;

private:
  int previous_;
};

/** Opens an encoder with a tiny frame to prove the device really works. */
bool can_open_encoder(const char* name, AVHWDeviceType device_type) {
  const AVCodec* codec = avcodec_find_encoder_by_name(name);
  if (codec == nullptr) {
    return false;
  }

  AVCodecContext* ctx = avcodec_alloc_context3(codec);
  if (ctx == nullptr) {
    return false;
  }
  ctx->width = 128;
  ctx->height = 128;
  ctx->time_base = AVRational{1, 25};
  ctx->framerate = AVRational{25, 1};
  ctx->bit_rate = 1000000;

  AVBufferRef* frames = nullptr;
  bool opened = false;

  do {
    AVPixelFormat pixel_format = AV_PIX_FMT_YUV420P;
    const void* configs = nullptr;
    if (avcodec_get_supported_config(nullptr, codec, AV_CODEC_CONFIG_PIX_FORMAT, 0, &configs,
                                     nullptr) == 0 &&
        configs != nullptr) {
      const auto* formats = static_cast<const AVPixelFormat*>(configs);
      if (formats[0] != AV_PIX_FMT_NONE) {
        pixel_format = formats[0];
      }
    }

    if (device_type != AV_HWDEVICE_TYPE_NONE) {
      AVBufferRef* device = nullptr;
      if (av_hwdevice_ctx_create(&device, device_type, nullptr, nullptr, 0) < 0) {
        break;
      }
      ctx->hw_device_ctx = device;
    }

    if (pixel_format == AV_PIX_FMT_VAAPI || pixel_format == AV_PIX_FMT_QSV) {
      const AVHWDeviceType type =
          pixel_format == AV_PIX_FMT_VAAPI ? AV_HWDEVICE_TYPE_VAAPI : AV_HWDEVICE_TYPE_QSV;
      AVBufferRef* device = nullptr;
      if (av_hwdevice_ctx_create(&device, type, nullptr, nullptr, 0) < 0) {
        break;
      }
      frames = av_hwframe_ctx_alloc(device);
      av_buffer_unref(&device);
      if (frames == nullptr) {
        break;
      }

      auto* frames_context = reinterpret_cast<AVHWFramesContext*>(frames->data);
      frames_context->format = pixel_format;
      frames_context->sw_format = AV_PIX_FMT_NV12;
      frames_context->width = ctx->width;
      frames_context->height = ctx->height;
      if (av_hwframe_ctx_init(frames) < 0) {
        break;
      }
      ctx->hw_frames_ctx = av_buffer_ref(frames);
      if (ctx->hw_frames_ctx == nullptr) {
        break;
      }
      ctx->pix_fmt = pixel_format;
    } else {
      ctx->pix_fmt = pixel_format;
    }

    opened = avcodec_open2(ctx, codec, nullptr) >= 0;
  } while (false);

  av_buffer_unref(&frames);
  avcodec_free_context(&ctx);
  return opened;
}

HwProbeResult g_probe;
std::mutex g_probe_mutex;
bool g_probe_done = false;

void probe_hardware_encoder() {
  const QuietLogLevel quiet;
  std::size_t count = 0;
  const HwCandidate* candidates = hw_candidates(&count);
  for (std::size_t index = 0; index < count; ++index) {
    if (can_open_encoder(candidates[index].encoder, candidates[index].device)) {
      g_probe.available = true;
      g_probe.backend = candidates[index].backend;
      return;
    }
  }
}

void ensure_hardware_probe() {
  const std::lock_guard<std::mutex> lock(g_probe_mutex);
  if (g_probe_done) {
    return;
  }
  probe_hardware_encoder();
  g_probe_done = true;
}
#endif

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

#if ZAIMA_ENABLE_FFMPEG
  ensure_hardware_probe();
  out_caps->has_hw_video_enc = g_probe.available;
  out_caps->has_vulkan = false;
  copy_string(out_caps->hw_backend, sizeof(out_caps->hw_backend), g_probe.backend);
#else
  out_caps->has_hw_video_enc = false;
  out_caps->has_vulkan = false;
  copy_string(out_caps->hw_backend, sizeof(out_caps->hw_backend), "none");
#endif
  copy_string(out_caps->os_name, sizeof(out_caps->os_name), detect_os_name());
  copy_string(out_caps->arch_name, sizeof(out_caps->arch_name), detect_arch_name());

  return ZAIMA_OK;
}
