#include "media_engine.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/channel_layout.h>
#include <libavutil/error.h>
#include <libavutil/hwcontext.h>
#include <libavutil/mathematics.h>
#include <libavutil/opt.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

namespace zaima::engine {
namespace {

constexpr int kDefaultQuality = 80;
constexpr int kDefaultAudioFrameSize = 1024;

int write_output_header(AVFormatContext* output, const std::string& output_path);

struct BufferRefDeleter {
  void operator()(AVBufferRef* ref) const {
    if (ref != nullptr) {
      av_buffer_unref(&ref);
    }
  }
};

struct InputFormatDeleter {
  void operator()(AVFormatContext* context) const {
    if (context != nullptr) {
      avformat_close_input(&context);
    }
  }
};

struct CodecContextDeleter {
  void operator()(AVCodecContext* context) const {
    if (context != nullptr) {
      avcodec_free_context(&context);
    }
  }
};

struct FrameDeleter {
  void operator()(AVFrame* frame) const {
    if (frame != nullptr) {
      av_frame_free(&frame);
    }
  }
};

struct PacketDeleter {
  void operator()(AVPacket* packet) const {
    if (packet != nullptr) {
      av_packet_free(&packet);
    }
  }
};

struct SwsDeleter {
  void operator()(SwsContext* context) const {
    if (context != nullptr) {
      sws_freeContext(context);
    }
  }
};

struct SwrDeleter {
  void operator()(SwrContext* context) const {
    if (context != nullptr) {
      swr_free(&context);
    }
  }
};

struct AudioFifoDeleter {
  void operator()(AVAudioFifo* fifo) const {
    if (fifo != nullptr) {
      av_audio_fifo_free(fifo);
    }
  }
};

/** Owns an AVChannelLayout, which may allocate for custom layouts. */
class ChannelLayoutHolder {
public:
  ChannelLayoutHolder() = default;

  ~ChannelLayoutHolder() {
    av_channel_layout_uninit(&layout_);
  }

  ChannelLayoutHolder(const ChannelLayoutHolder&) = delete;
  ChannelLayoutHolder& operator=(const ChannelLayoutHolder&) = delete;

  AVChannelLayout* get() {
    return &layout_;
  }
  AVChannelLayout* operator->() {
    return &layout_;
  }
  const AVChannelLayout& value() const {
    return layout_;
  }

private:
  AVChannelLayout layout_{};
};

using BufferRefPtr = std::unique_ptr<AVBufferRef, BufferRefDeleter>;
using InputFormatPtr = std::unique_ptr<AVFormatContext, InputFormatDeleter>;
using CodecContextPtr = std::unique_ptr<AVCodecContext, CodecContextDeleter>;
using FramePtr = std::unique_ptr<AVFrame, FrameDeleter>;
using PacketPtr = std::unique_ptr<AVPacket, PacketDeleter>;
using SwsPtr = std::unique_ptr<SwsContext, SwsDeleter>;
using SwrPtr = std::unique_ptr<SwrContext, SwrDeleter>;
using AudioFifoPtr = std::unique_ptr<AVAudioFifo, AudioFifoDeleter>;

class OutputFormatContext {
public:
  OutputFormatContext() = default;

  ~OutputFormatContext() {
    reset(nullptr);
  }

  OutputFormatContext(const OutputFormatContext&) = delete;
  OutputFormatContext& operator=(const OutputFormatContext&) = delete;

  void reset(AVFormatContext* context) {
    if (ctx_ != nullptr) {
      if (!(ctx_->oformat->flags & AVFMT_NOFILE) && ctx_->pb != nullptr) {
        avio_closep(&ctx_->pb);
      }
      avformat_free_context(ctx_);
    }
    ctx_ = context;
  }

  AVFormatContext* get() const {
    return ctx_;
  }

private:
  AVFormatContext* ctx_ = nullptr;
};

/** Deletes a partially written output file unless commit() was called. */
class OutputGuard {
public:
  explicit OutputGuard(std::string path) : path_(std::move(path)) {}

  ~OutputGuard() {
    if (!committed_) {
      std::error_code error;
      std::filesystem::remove(path_, error);
    }
  }

  OutputGuard(const OutputGuard&) = delete;
  OutputGuard& operator=(const OutputGuard&) = delete;

  void commit() {
    committed_ = true;
  }

private:
  std::string path_;
  bool committed_ = false;
};

std::string lowercase_extension(const std::string& path) {
  std::string extension = std::filesystem::path(path).extension().string();
  std::transform(extension.begin(), extension.end(), extension.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return extension;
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

int64_t file_size(const std::string& path) {
  std::error_code error;
  const uintmax_t size = std::filesystem::file_size(path, error);
  return error ? 0 : static_cast<int64_t>(size);
}

void report(ZaimaProgressCallback cb, void* user_data, float progress, const char* stage) {
  if (cb != nullptr) {
    cb(progress, stage, user_data);
  }
}

bool is_cancelled(const ZaimaJob& job) {
  return job.cancel_requested.load(std::memory_order_relaxed);
}

ZaimaStatus validate_job_paths(const ZaimaJob& job) {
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
  return ZAIMA_OK;
}

/** Some demuxers emit packets without timestamps; keep the muxer happy. */
void ensure_packet_timestamps(AVPacket* packet, int64_t* next_pts) {
  if (packet->pts == AV_NOPTS_VALUE && packet->dts == AV_NOPTS_VALUE) {
    packet->pts = *next_pts;
    packet->dts = *next_pts;
  }
  const int64_t base = packet->dts != AV_NOPTS_VALUE ? packet->dts : packet->pts;
  if (base != AV_NOPTS_VALUE) {
    *next_pts = base + (packet->duration > 0 ? packet->duration : 1);
  }
}

class ProgressReporter {
public:
  ProgressReporter(const ZaimaJob& job, ZaimaProgressCallback cb, void* user_data,
                   int64_t duration_us, int64_t size)
      : job_(job), cb_(cb), user_data_(user_data), duration_us_(duration_us), size_(size) {}

  bool cancelled() const {
    return is_cancelled(job_);
  }

  void opening() {
    report(cb_, user_data_, 0.0f, "opening");
  }

  void update(int64_t pts, AVRational time_base, int64_t position) {
    if (duration_us_ > 0 && pts != AV_NOPTS_VALUE) {
      const int64_t microseconds = av_rescale_q(pts, time_base, AV_TIME_BASE_Q);
      publish(static_cast<float>(static_cast<double>(microseconds) / duration_us_));
    } else if (size_ > 0 && position > 0) {
      publish(static_cast<float>(static_cast<double>(position) / size_));
    }
  }

  void finish() {
    report(cb_, user_data_, 1.0f, "done");
  }

private:
  void publish(float progress) {
    const float clamped = std::clamp(progress, 0.0f, 0.99f);
    if (clamped <= last_) {
      return;
    }
    last_ = clamped;
    report(cb_, user_data_, clamped, "processing");
  }

  const ZaimaJob& job_;
  ZaimaProgressCallback cb_;
  void* user_data_;
  int64_t duration_us_;
  int64_t size_;
  float last_ = 0.0f;
};

ZaimaStatus open_input(const std::string& path, InputFormatPtr* out) {
  AVFormatContext* raw = nullptr;
  if (avformat_open_input(&raw, path.c_str(), nullptr, nullptr) < 0) {
    return ZAIMA_ERR_IO;
  }
  InputFormatPtr input(raw);
  if (avformat_find_stream_info(input.get(), nullptr) < 0) {
    return ZAIMA_ERR_ENGINE;
  }
  *out = std::move(input);
  return ZAIMA_OK;
}

ZaimaStatus create_output(const std::string& path, OutputFormatContext* out) {
  AVFormatContext* raw = nullptr;
  if (avformat_alloc_output_context2(&raw, nullptr, nullptr, path.c_str()) < 0 || raw == nullptr) {
    return ZAIMA_ERR_UNSUPPORTED;
  }
  out->reset(raw);
  return ZAIMA_OK;
}

bool container_supports(AVFormatContext* output, AVCodecID codec_id) {
  return avformat_query_codec(output->oformat, codec_id, FF_COMPLIANCE_NORMAL) != 0;
}

AVStream* add_stream(AVFormatContext* output, const AVCodecParameters* parameters) {
  AVStream* stream = avformat_new_stream(output, nullptr);
  if (stream == nullptr) {
    return nullptr;
  }
  if (avcodec_parameters_copy(stream->codecpar, parameters) < 0) {
    return nullptr;
  }
  stream->codecpar->codec_tag = 0;
  return stream;
}

int thread_count_for(const eco::Settings& settings) {
  if (!settings.limit_concurrency) {
    return 0;
  }
  return static_cast<int>(std::max(1u, settings.concurrency));
}

AVHWDeviceType hw_device_type_for(const char* backend) {
  if (backend == nullptr) {
    return AV_HWDEVICE_TYPE_NONE;
  }
  if (std::strcmp(backend, "nvenc") == 0) {
    return AV_HWDEVICE_TYPE_CUDA;
  }
  if (std::strcmp(backend, "vaapi") == 0) {
    return AV_HWDEVICE_TYPE_VAAPI;
  }
  if (std::strcmp(backend, "qsv") == 0) {
    return AV_HWDEVICE_TYPE_QSV;
  }
  if (std::strcmp(backend, "videotoolbox") == 0) {
    return AV_HWDEVICE_TYPE_VIDEOTOOLBOX;
  }
  if (std::strcmp(backend, "mediacodec") == 0) {
    return AV_HWDEVICE_TYPE_MEDIACODEC;
  }
  return AV_HWDEVICE_TYPE_NONE;
}

const char* hw_encoder_name(AVCodecID codec_id, const char* backend) {
  if (backend == nullptr) {
    return nullptr;
  }
  if (std::strcmp(backend, "nvenc") == 0) {
    switch (codec_id) {
      case AV_CODEC_ID_H264:
        return "h264_nvenc";
      case AV_CODEC_ID_HEVC:
        return "hevc_nvenc";
      case AV_CODEC_ID_AV1:
        return "av1_nvenc";
      default:
        return nullptr;
    }
  }
  if (std::strcmp(backend, "vaapi") == 0) {
    switch (codec_id) {
      case AV_CODEC_ID_H264:
        return "h264_vaapi";
      case AV_CODEC_ID_HEVC:
        return "hevc_vaapi";
      case AV_CODEC_ID_AV1:
        return "av1_vaapi";
      case AV_CODEC_ID_VP9:
        return "vp9_vaapi";
      default:
        return nullptr;
    }
  }
  if (std::strcmp(backend, "qsv") == 0) {
    switch (codec_id) {
      case AV_CODEC_ID_H264:
        return "h264_qsv";
      case AV_CODEC_ID_HEVC:
        return "hevc_qsv";
      case AV_CODEC_ID_AV1:
        return "av1_qsv";
      case AV_CODEC_ID_VP9:
        return "vp9_qsv";
      default:
        return nullptr;
    }
  }
  if (std::strcmp(backend, "amf") == 0) {
    switch (codec_id) {
      case AV_CODEC_ID_H264:
        return "h264_amf";
      case AV_CODEC_ID_HEVC:
        return "hevc_amf";
      case AV_CODEC_ID_AV1:
        return "av1_amf";
      default:
        return nullptr;
    }
  }
  if (std::strcmp(backend, "videotoolbox") == 0) {
    switch (codec_id) {
      case AV_CODEC_ID_H264:
        return "h264_videotoolbox";
      case AV_CODEC_ID_HEVC:
        return "hevc_videotoolbox";
      default:
        return nullptr;
    }
  }
  if (std::strcmp(backend, "mediacodec") == 0) {
    switch (codec_id) {
      case AV_CODEC_ID_H264:
        return "h264_mediacodec";
      case AV_CODEC_ID_HEVC:
        return "hevc_mediacodec";
      default:
        return nullptr;
    }
  }
  return nullptr;
}

std::string normalize_video_codec(const std::string& name) {
  if (name.empty()) {
    return "";
  }
  if (name == "h264" || name == "avc" || name == "avc1") {
    return "libx264";
  }
  if (name == "hevc" || name == "h265") {
    return "libx265";
  }
  if (name == "av1") {
    return "libsvtav1";
  }
  if (name == "vp9") {
    return "libvpx-vp9";
  }
  if (name == "vp8") {
    return "libvpx";
  }
  return name;
}

std::string default_video_encoder(const std::string& extension) {
  if (extension == ".webm") {
    return "libvpx-vp9";
  }
  return "libx264";
}

std::string normalize_audio_codec(const std::string& name) {
  if (name.empty()) {
    return "";
  }
  if (name == "aac") {
    return "aac";
  }
  if (name == "mp3") {
    return "libmp3lame";
  }
  if (name == "opus") {
    return "libopus";
  }
  if (name == "vorbis") {
    return "libvorbis";
  }
  if (name == "flac") {
    return "flac";
  }
  if (name == "wav" || name == "pcm_s16le") {
    return "pcm_s16le";
  }
  if (name == "alac") {
    return "alac";
  }
  return name;
}

std::string default_audio_encoder(const std::string& extension) {
  if (extension == ".mp3") {
    return "libmp3lame";
  }
  if (extension == ".m4a" || extension == ".aac" || extension == ".mp4") {
    return "aac";
  }
  if (extension == ".opus") {
    return "libopus";
  }
  if (extension == ".ogg" || extension == ".oga") {
    return "libvorbis";
  }
  if (extension == ".flac") {
    return "flac";
  }
  if (extension == ".wav") {
    return "pcm_s16le";
  }
  return "aac";
}

ZaimaStatus remux(const ZaimaJob& job, AVMediaType primary_type, ZaimaProgressCallback cb,
                  void* user_data) {
  InputFormatPtr input;
  ZaimaStatus status = open_input(job.input_path, &input);
  if (status != ZAIMA_OK) {
    return status;
  }

  OutputFormatContext output;
  status = create_output(job.output_path, &output);
  if (status != ZAIMA_OK) {
    return status;
  }

  std::vector<int> stream_map(input->nb_streams, -1);
  int copied = 0;
  for (unsigned int index = 0; index < input->nb_streams; ++index) {
    AVStream* stream = input->streams[index];
    const AVMediaType type = stream->codecpar->codec_type;
    const bool wanted =
        type == primary_type || (primary_type == AVMEDIA_TYPE_VIDEO && type == AVMEDIA_TYPE_AUDIO);
    if (!wanted) {
      continue;
    }
    if (!container_supports(output.get(), stream->codecpar->codec_id)) {
      if (type == primary_type) {
        return ZAIMA_ERR_UNSUPPORTED;
      }
      continue;
    }
    AVStream* out_stream = add_stream(output.get(), stream->codecpar);
    if (out_stream == nullptr) {
      return ZAIMA_ERR_OUT_OF_MEMORY;
    }
    out_stream->time_base = stream->time_base;
    stream_map[index] = out_stream->index;
    ++copied;
  }
  if (copied == 0) {
    return ZAIMA_ERR_UNSUPPORTED;
  }

  OutputGuard guard(job.output_path);
  if (!(output.get()->oformat->flags & AVFMT_NOFILE) &&
      avio_open(&output.get()->pb, job.output_path.c_str(), AVIO_FLAG_WRITE) < 0) {
    return ZAIMA_ERR_IO;
  }
  if (write_output_header(output.get(), job.output_path) < 0) {
    return ZAIMA_ERR_ENGINE;
  }

  ProgressReporter progress(job, cb, user_data, input->duration, file_size(job.input_path));
  progress.opening();

  PacketPtr packet(av_packet_alloc());
  if (packet == nullptr) {
    return ZAIMA_ERR_OUT_OF_MEMORY;
  }
  std::vector<int64_t> next_pts(input->nb_streams, 0);

  while (true) {
    const int ret = av_read_frame(input.get(), packet.get());
    if (ret == AVERROR_EOF) {
      break;
    }
    if (ret < 0) {
      return ZAIMA_ERR_ENGINE;
    }
    if (progress.cancelled()) {
      return ZAIMA_ERR_CANCELLED;
    }

    const int stream_index = packet->stream_index;
    if (stream_index >= 0 && static_cast<std::size_t>(stream_index) < stream_map.size() &&
        stream_map[stream_index] >= 0) {
      AVStream* input_stream = input->streams[stream_index];
      AVStream* output_stream = output.get()->streams[stream_map[stream_index]];
      ensure_packet_timestamps(packet.get(), &next_pts[stream_index]);
      progress.update(packet->pts != AV_NOPTS_VALUE ? packet->pts : packet->dts,
                      input_stream->time_base, avio_tell(input->pb));
      av_packet_rescale_ts(packet.get(), input_stream->time_base, output_stream->time_base);
      packet->stream_index = output_stream->index;
      packet->pos = -1;
      if (av_interleaved_write_frame(output.get(), packet.get()) < 0) {
        return ZAIMA_ERR_ENGINE;
      }
    }
    av_packet_unref(packet.get());
  }

  if (av_write_trailer(output.get()) < 0) {
    return ZAIMA_ERR_ENGINE;
  }
  progress.finish();
  guard.commit();
  return ZAIMA_OK;
}

struct PresetTuning {
  int crf = 0;
  const char* encoder_preset = nullptr;
  int audio_bit_rate = 0;
  bool cap_720p = false;
};

PresetTuning tuning_for(ZaimaCompressionPreset preset) {
  switch (preset) {
    case ZAIMA_PRESET_ARCHIVE:
      return PresetTuning{19, "slow", 160000, false};
    case ZAIMA_PRESET_WEB_BALANCED:
      return PresetTuning{22, "fast", 128000, false};
    case ZAIMA_PRESET_TINY_MOBILE:
      return PresetTuning{27, "fast", 96000, true};
    case ZAIMA_PRESET_NONE:
      break;
  }
  return PresetTuning{};
}

struct VideoEncodeSettings {
  int width = 0;
  int height = 0;
  AVRational fps{25, 1};
  int quality = kDefaultQuality;
  int thread_count = 0;
  int gop_size = 12;
  int crf = 0;
  int64_t target_bit_rate = 0;
  const char* encoder_preset = nullptr;
  const char* tune = nullptr;
  bool eco = false;
  bool global_header = false;
};

struct OpenedVideoEncoder {
  CodecContextPtr ctx;
  BufferRefPtr frames;
  AVPixelFormat sw_format = AV_PIX_FMT_YUV420P;
  bool hw_upload = false;
};

bool encoder_pixel_formats(const AVCodec* codec, const AVPixelFormat** formats) {
  const void* configs = nullptr;
  if (avcodec_get_supported_config(nullptr, codec, AV_CODEC_CONFIG_PIX_FORMAT, 0, &configs,
                                   nullptr) < 0) {
    *formats = nullptr;
    return false;
  }
  *formats = static_cast<const AVPixelFormat*>(configs);
  return true;
}

bool encoder_supports_pixel_format(const AVCodec* codec, AVPixelFormat format) {
  const AVPixelFormat* formats = nullptr;
  if (!encoder_pixel_formats(codec, &formats) || formats == nullptr) {
    return true;
  }
  for (int index = 0; formats[index] != AV_PIX_FMT_NONE; ++index) {
    if (formats[index] == format) {
      return true;
    }
  }
  return false;
}

AVPixelFormat first_pixel_format(const AVCodec* codec) {
  const AVPixelFormat* formats = nullptr;
  if (!encoder_pixel_formats(codec, &formats) || formats == nullptr ||
      formats[0] == AV_PIX_FMT_NONE) {
    return AV_PIX_FMT_YUV420P;
  }
  return formats[0];
}

bool is_hardware_pixel_format(AVPixelFormat format) {
  switch (format) {
    case AV_PIX_FMT_VAAPI:
    case AV_PIX_FMT_QSV:
    case AV_PIX_FMT_CUDA:
    case AV_PIX_FMT_VIDEOTOOLBOX:
    case AV_PIX_FMT_MEDIACODEC:
    case AV_PIX_FMT_OPENCL:
    case AV_PIX_FMT_VULKAN:
      return true;
    default:
      return false;
  }
}

void apply_video_quality(AVCodecContext* ctx, const VideoEncodeSettings& settings) {
  const char* codec_name = ctx->codec->name != nullptr ? ctx->codec->name : "";
  const int quality =
      std::clamp(settings.quality <= 0 ? kDefaultQuality : settings.quality, 1, 100);
  const bool bitrate_mode = settings.target_bit_rate > 0;
  if (bitrate_mode) {
    ctx->bit_rate = settings.target_bit_rate;
    ctx->rc_max_rate = settings.target_bit_rate;
    ctx->rc_buffer_size = static_cast<int>(std::max<int64_t>(settings.target_bit_rate / 2, 64000));
  }

  if (std::strcmp(codec_name, "libx264") == 0 || std::strcmp(codec_name, "libx265") == 0) {
    const char* preset =
        settings.eco ? "veryfast"
                     : (settings.encoder_preset != nullptr ? settings.encoder_preset : "medium");
    av_opt_set(ctx->priv_data, "preset", preset, 0);
    if (!bitrate_mode) {
      const int crf =
          settings.crf > 0 ? settings.crf : std::clamp(51 - (quality * 41) / 100, 0, 51);
      av_opt_set_int(ctx->priv_data, "crf", crf, 0);
    } else {
      av_opt_set_int(ctx->priv_data, "vbv-maxrate",
                     static_cast<int>(settings.target_bit_rate / 1000), 0);
      av_opt_set_int(ctx->priv_data, "vbv-bufsize", ctx->rc_buffer_size / 1000, 0);
    }
  } else if (std::strcmp(codec_name, "libvpx-vp9") == 0 || std::strcmp(codec_name, "libvpx") == 0) {
    av_opt_set(ctx->priv_data, "deadline", "good", 0);
    av_opt_set_int(ctx->priv_data, "cpu-used", settings.eco ? 8 : 4, 0);
    av_opt_set_int(ctx->priv_data, "row-mt", 1, 0);
    if (!bitrate_mode) {
      const int crf =
          settings.crf > 0 ? settings.crf : std::clamp(63 - (quality * 63) / 100, 0, 63);
      av_opt_set_int(ctx->priv_data, "crf", crf, 0);
      ctx->bit_rate = 0;
    }
  } else if (std::strcmp(codec_name, "libsvtav1") == 0) {
    if (!bitrate_mode) {
      const int crf =
          settings.crf > 0 ? settings.crf : std::clamp(63 - (quality * 63) / 100, 0, 63);
      av_opt_set_int(ctx->priv_data, "crf", crf, 0);
    }
  } else if (!bitrate_mode) {
    const double fps = settings.fps.num > 0 && settings.fps.den > 0 ? av_q2d(settings.fps) : 25.0;
    const double bits_per_pixel = 0.04 + 0.16 * (quality / 100.0);
    const double bitrate =
        static_cast<double>(settings.width) * settings.height * fps * bits_per_pixel;
    ctx->bit_rate = static_cast<int64_t>(std::clamp(bitrate, 100000.0, 100000000.0));
  }
}

bool open_video_encoder(const AVCodec* codec, const VideoEncodeSettings& settings,
                        AVHWDeviceType device_type, OpenedVideoEncoder* out) {
  CodecContextPtr ctx(avcodec_alloc_context3(codec));
  if (ctx == nullptr) {
    return false;
  }

  ctx->width = settings.width;
  ctx->height = settings.height;
  ctx->time_base = av_inv_q(settings.fps);
  ctx->framerate = settings.fps;
  ctx->gop_size = settings.gop_size;
  ctx->thread_count = settings.thread_count;
  if (settings.tune != nullptr) {
    av_opt_set(ctx->priv_data, "tune", settings.tune, 0);
  }
  if (settings.global_header) {
    ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
  }

  AVPixelFormat sw_format = AV_PIX_FMT_YUV420P;
  BufferRefPtr frames;
  bool hw_upload = false;

  if (encoder_supports_pixel_format(codec, AV_PIX_FMT_YUV420P)) {
    ctx->pix_fmt = AV_PIX_FMT_YUV420P;
  } else if (encoder_supports_pixel_format(codec, AV_PIX_FMT_NV12)) {
    ctx->pix_fmt = AV_PIX_FMT_NV12;
    sw_format = AV_PIX_FMT_NV12;
  } else if (encoder_supports_pixel_format(codec, AV_PIX_FMT_VAAPI) ||
             encoder_supports_pixel_format(codec, AV_PIX_FMT_QSV)) {
    const bool vaapi = encoder_supports_pixel_format(codec, AV_PIX_FMT_VAAPI);
    const AVPixelFormat hw_format = vaapi ? AV_PIX_FMT_VAAPI : AV_PIX_FMT_QSV;
    const AVHWDeviceType hw_type = vaapi ? AV_HWDEVICE_TYPE_VAAPI : AV_HWDEVICE_TYPE_QSV;

    AVBufferRef* device = nullptr;
    if (av_hwdevice_ctx_create(&device, hw_type, nullptr, nullptr, 0) < 0) {
      return false;
    }
    AVBufferRef* frames_raw = av_hwframe_ctx_alloc(device);
    av_buffer_unref(&device);
    if (frames_raw == nullptr) {
      return false;
    }

    auto* frames_context = reinterpret_cast<AVHWFramesContext*>(frames_raw->data);
    frames_context->format = hw_format;
    frames_context->sw_format = AV_PIX_FMT_NV12;
    frames_context->width = settings.width;
    frames_context->height = settings.height;
    if (av_hwframe_ctx_init(frames_raw) < 0) {
      av_buffer_unref(&frames_raw);
      return false;
    }
    frames.reset(frames_raw);
    ctx->hw_frames_ctx = av_buffer_ref(frames.get());
    if (ctx->hw_frames_ctx == nullptr) {
      return false;
    }
    ctx->pix_fmt = hw_format;
    sw_format = AV_PIX_FMT_NV12;
    hw_upload = true;
  } else {
    const AVPixelFormat first = first_pixel_format(codec);
    if (is_hardware_pixel_format(first)) {
      return false;
    }
    ctx->pix_fmt = first;
    sw_format = first;
  }

  if (device_type != AV_HWDEVICE_TYPE_NONE && !hw_upload && ctx->hw_device_ctx == nullptr) {
    AVBufferRef* device = nullptr;
    if (av_hwdevice_ctx_create(&device, device_type, nullptr, nullptr, 0) == 0) {
      ctx->hw_device_ctx = device;
    }
  }

  apply_video_quality(ctx.get(), settings);

  if (avcodec_open2(ctx.get(), codec, nullptr) < 0) {
    return false;
  }

  out->ctx = std::move(ctx);
  out->frames = std::move(frames);
  out->sw_format = sw_format;
  out->hw_upload = hw_upload;
  return true;
}

void compute_output_size(int source_width, int source_height, uint32_t target_width,
                         uint32_t target_height, int* width, int* height) {
  double out_width = source_width;
  double out_height = source_height;
  if (target_width > 0 && target_height > 0) {
    out_width = target_width;
    out_height = target_height;
  } else if (target_width > 0) {
    out_width = target_width;
    out_height = source_width > 0
                     ? source_height * (static_cast<double>(target_width) / source_width)
                     : source_height;
  } else if (target_height > 0) {
    out_height = target_height;
    out_width = source_height > 0
                    ? source_width * (static_cast<double>(target_height) / source_height)
                    : source_width;
  }
  *width = std::max(2, static_cast<int>(std::lround(out_width)) & ~1);
  *height = std::max(2, static_cast<int>(std::lround(out_height)) & ~1);
}

bool is_mp4_family_path(const std::string& path) {
  const std::string extension = lowercase_extension(path);
  return extension == ".mp4" || extension == ".m4v" || extension == ".mov" || extension == ".m4a";
}

int write_output_header(AVFormatContext* output, const std::string& output_path) {
  AVDictionary* options = nullptr;
  if (is_mp4_family_path(output_path)) {
    av_dict_set(&options, "movflags", "+faststart", 0);
  }
  const int result = avformat_write_header(output, &options);
  av_dict_free(&options);
  return result;
}

int64_t input_duration_us(const AVFormatContext* input, const AVStream* stream) {
  if (input->duration != AV_NOPTS_VALUE && input->duration > 0) {
    return input->duration;
  }
  if (stream != nullptr && stream->duration != AV_NOPTS_VALUE && stream->duration > 0) {
    return av_rescale_q(stream->duration, stream->time_base, AV_TIME_BASE_Q);
  }
  return 0;
}

ZaimaStatus validate_target_size(const ZaimaJob& job) {
  if (job.target_size_bytes == 0) {
    return ZAIMA_OK;
  }
  if (job.target_size_bytes < 4096 || job.target_size_bytes > (1ULL << 40)) {
    return ZAIMA_ERR_INVALID_ARG;
  }
  if (job.stream_copy) {
    return ZAIMA_ERR_INVALID_ARG;
  }
  return ZAIMA_OK;
}

int64_t target_video_bit_rate(uint64_t target_bytes, int64_t duration_us, int64_t audio_bps) {
  if (duration_us <= 0) {
    return 0;
  }
  const int64_t total_bits = static_cast<int64_t>(target_bytes) * 8 * 97 / 100;
  const int64_t audio_bits = audio_bps * duration_us / 1000000;
  const int64_t video_bits = total_bits - audio_bits;
  if (video_bits <= 0) {
    return 0;
  }
  const int64_t bit_rate = video_bits * 1000000 / duration_us;
  return bit_rate >= 1000 ? bit_rate : 0;
}

int64_t target_audio_bit_rate(uint64_t target_bytes, int64_t duration_us) {
  if (duration_us <= 0) {
    return 0;
  }
  const int64_t total_bits = static_cast<int64_t>(target_bytes) * 8 * 97 / 100;
  const int64_t bit_rate = total_bits * 1000000 / duration_us;
  if (bit_rate < 8000) {
    return 0;
  }
  return std::min<int64_t>(bit_rate, 256000);
}

void cap_resolution(int max_height, int* width, int* height) {
  if (max_height <= 0 || *height <= max_height) {
    return;
  }
  const double scale = static_cast<double>(max_height) / *height;
  *height = max_height & ~1;
  *width = std::max(2, static_cast<int>(std::lround(*width * scale)) & ~1);
}

const char* preset_audio_codec(AVFormatContext* output) {
  if (container_supports(output, AV_CODEC_ID_AAC)) {
    return "aac";
  }
  if (container_supports(output, AV_CODEC_ID_OPUS)) {
    return "libopus";
  }
  if (container_supports(output, AV_CODEC_ID_VORBIS)) {
    return "libvorbis";
  }
  return nullptr;
}

struct AudioEncodeTarget {
  int channels = 0;
  int sample_rate = 0;
  int bit_rate = 0;
  int quality = kDefaultQuality;
  int thread_count = 0;
  bool global_header = false;
};

const AVSampleFormat* supported_sample_formats(const AVCodec* codec) {
  const void* configs = nullptr;
  if (avcodec_get_supported_config(nullptr, codec, AV_CODEC_CONFIG_SAMPLE_FORMAT, 0, &configs,
                                   nullptr) < 0) {
    return nullptr;
  }
  return static_cast<const AVSampleFormat*>(configs);
}

const int* supported_sample_rates(const AVCodec* codec) {
  const void* configs = nullptr;
  if (avcodec_get_supported_config(nullptr, codec, AV_CODEC_CONFIG_SAMPLE_RATE, 0, &configs,
                                   nullptr) < 0) {
    return nullptr;
  }
  return static_cast<const int*>(configs);
}

const AVChannelLayout* supported_channel_layouts(const AVCodec* codec) {
  const void* configs = nullptr;
  if (avcodec_get_supported_config(nullptr, codec, AV_CODEC_CONFIG_CHANNEL_LAYOUT, 0, &configs,
                                   nullptr) < 0) {
    return nullptr;
  }
  return static_cast<const AVChannelLayout*>(configs);
}

bool open_audio_encoder(const AVCodec* codec, const AVChannelLayout& input_layout, int input_rate,
                        const AudioEncodeTarget& target, CodecContextPtr* out) {
  CodecContextPtr ctx(avcodec_alloc_context3(codec));
  if (ctx == nullptr) {
    return false;
  }

  const AVSampleFormat* formats = supported_sample_formats(codec);
  AVSampleFormat format = AV_SAMPLE_FMT_S16;
  if (formats != nullptr) {
    if (formats[0] == AV_SAMPLE_FMT_NONE) {
      return false;
    }
    format = formats[0];
  }

  const int* rates = supported_sample_rates(codec);
  int rate = target.sample_rate > 0 ? target.sample_rate : (input_rate > 0 ? input_rate : 48000);
  if (rates != nullptr) {
    bool found = false;
    for (int index = 0; rates[index] != 0; ++index) {
      if (rates[index] == rate) {
        found = true;
        break;
      }
    }
    if (!found) {
      rate = rates[0];
    }
  }

  const int desired_channels = target.channels > 0
                                   ? target.channels
                                   : (input_layout.nb_channels > 0 ? input_layout.nb_channels : 2);
  ChannelLayoutHolder desired;
  if (target.channels > 0 || input_layout.nb_channels <= 0 ||
      input_layout.order == AV_CHANNEL_ORDER_UNSPEC) {
    av_channel_layout_default(desired.get(), desired_channels);
  } else if (av_channel_layout_copy(desired.get(), &input_layout) < 0) {
    return false;
  }

  ChannelLayoutHolder layout;
  const AVChannelLayout* layouts = supported_channel_layouts(codec);
  bool layout_ready = false;
  if (layouts != nullptr) {
    for (int index = 0; layouts[index].nb_channels > 0; ++index) {
      if (av_channel_layout_compare(&layouts[index], desired.get()) == 0) {
        if (av_channel_layout_copy(layout.get(), &layouts[index]) < 0) {
          return false;
        }
        layout_ready = true;
        break;
      }
    }
    if (!layout_ready) {
      for (int index = 0; layouts[index].nb_channels > 0; ++index) {
        if (layouts[index].nb_channels == desired_channels) {
          if (av_channel_layout_copy(layout.get(), &layouts[index]) < 0) {
            return false;
          }
          layout_ready = true;
          break;
        }
      }
    }
    if (!layout_ready && layouts[0].nb_channels > 0) {
      if (av_channel_layout_copy(layout.get(), &layouts[0]) < 0) {
        return false;
      }
      layout_ready = true;
    }
  }
  if (!layout_ready && av_channel_layout_copy(layout.get(), desired.get()) < 0) {
    return false;
  }

  ctx->sample_rate = rate;
  ctx->sample_fmt = format;
  if (av_channel_layout_copy(&ctx->ch_layout, layout.get()) < 0) {
    return false;
  }

  ctx->time_base = AVRational{1, rate};
  ctx->thread_count = target.thread_count;
  if (target.global_header) {
    ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
  }

  const int clamped_quality =
      std::clamp(target.quality <= 0 ? kDefaultQuality : target.quality, 1, 100);
  const bool lossless = codec->id == AV_CODEC_ID_FLAC || codec->id == AV_CODEC_ID_ALAC ||
                        codec->id == AV_CODEC_ID_PCM_S16LE || codec->id == AV_CODEC_ID_PCM_S24LE ||
                        codec->id == AV_CODEC_ID_PCM_S32LE || codec->id == AV_CODEC_ID_PCM_F32LE;
  if (!lossless) {
    if (target.bit_rate > 0) {
      ctx->bit_rate = target.bit_rate;
    } else {
      const int channels = ctx->ch_layout.nb_channels > 0 ? ctx->ch_layout.nb_channels : 1;
      const double bits_per_sample = 0.5 + 2.0 * (clamped_quality / 100.0);
      const double computed = static_cast<double>(rate) * channels * bits_per_sample;
      ctx->bit_rate = static_cast<int64_t>(std::clamp(computed, 16000.0, 256000.0));
    }
  }

  if (avcodec_open2(ctx.get(), codec, nullptr) < 0) {
    return false;
  }

  *out = std::move(ctx);
  return true;
}

/** Decode, resample and encode one audio stream into an output stream. */
class AudioPipeline {
public:
  AudioPipeline() = default;

  AudioPipeline(const AudioPipeline&) = delete;
  AudioPipeline& operator=(const AudioPipeline&) = delete;

  ZaimaStatus init(AVFormatContext* output, const AVStream* input_stream, const char* encoder_name,
                   const AudioEncodeTarget& target) {
    input_index_ = input_stream->index;
    output_ = output;

    const AVCodec* decoder_codec = avcodec_find_decoder(input_stream->codecpar->codec_id);
    if (decoder_codec == nullptr) {
      return ZAIMA_ERR_UNSUPPORTED;
    }
    decoder_.reset(avcodec_alloc_context3(decoder_codec));
    if (decoder_ == nullptr) {
      return ZAIMA_ERR_OUT_OF_MEMORY;
    }
    if (avcodec_parameters_to_context(decoder_.get(), input_stream->codecpar) < 0) {
      return ZAIMA_ERR_ENGINE;
    }
    decoder_->thread_count = target.thread_count;
    if (avcodec_open2(decoder_.get(), decoder_codec, nullptr) < 0) {
      return ZAIMA_ERR_ENGINE;
    }

    const AVCodec* encoder_codec = avcodec_find_encoder_by_name(encoder_name);
    if (encoder_codec == nullptr) {
      return ZAIMA_ERR_UNSUPPORTED;
    }
    if (!open_audio_encoder(encoder_codec, decoder_->ch_layout, decoder_->sample_rate, target,
                            &encoder_)) {
      return ZAIMA_ERR_UNSUPPORTED;
    }
    if (!container_supports(output, encoder_->codec_id)) {
      return ZAIMA_ERR_UNSUPPORTED;
    }

    AVStream* output_stream = avformat_new_stream(output, nullptr);
    if (output_stream == nullptr) {
      return ZAIMA_ERR_OUT_OF_MEMORY;
    }
    output_stream->time_base = encoder_->time_base;
    if (avcodec_parameters_from_context(output_stream->codecpar, encoder_.get()) < 0) {
      return ZAIMA_ERR_ENGINE;
    }
    output_index_ = output_stream->index;

    packet_.reset(av_packet_alloc());
    decoded_.reset(av_frame_alloc());
    converted_.reset(av_frame_alloc());
    encode_frame_.reset(av_frame_alloc());
    if (packet_ == nullptr || decoded_ == nullptr || converted_ == nullptr ||
        encode_frame_ == nullptr) {
      return ZAIMA_ERR_OUT_OF_MEMORY;
    }
    frame_size_ = encoder_->frame_size > 0 ? encoder_->frame_size : kDefaultAudioFrameSize;
    return ZAIMA_OK;
  }

  int input_index() const {
    return input_index_;
  }

  ZaimaStatus push_packet(const AVPacket* packet) {
    if (packet->stream_index != input_index_) {
      return ZAIMA_OK;
    }
    if (avcodec_send_packet(decoder_.get(), packet) < 0) {
      return ZAIMA_ERR_ENGINE;
    }
    return drain_decoder();
  }

  ZaimaStatus flush() {
    if (avcodec_send_packet(decoder_.get(), nullptr) < 0) {
      return ZAIMA_ERR_ENGINE;
    }
    ZaimaStatus status = drain_decoder();
    if (status != ZAIMA_OK) {
      return status;
    }

    if (resampler_ != nullptr) {
      while (true) {
        const int out_samples = swr_get_out_samples(resampler_.get(), 0);
        if (out_samples <= 0) {
          break;
        }
        converted_->format = encoder_->sample_fmt;
        converted_->sample_rate = encoder_->sample_rate;
        if (av_channel_layout_copy(&converted_->ch_layout, &encoder_->ch_layout) < 0) {
          return ZAIMA_ERR_ENGINE;
        }
        converted_->nb_samples = out_samples;
        if (av_frame_get_buffer(converted_.get(), 0) < 0) {
          return ZAIMA_ERR_OUT_OF_MEMORY;
        }
        const int converted_samples =
            swr_convert(resampler_.get(), converted_->data, out_samples, nullptr, 0);
        if (converted_samples <= 0) {
          av_frame_unref(converted_.get());
          break;
        }
        if (av_audio_fifo_write(fifo_.get(), reinterpret_cast<void**>(converted_->data),
                                converted_samples) < converted_samples) {
          av_frame_unref(converted_.get());
          return ZAIMA_ERR_OUT_OF_MEMORY;
        }
        av_frame_unref(converted_.get());
      }
      status = encode_fifo(true);
      if (status != ZAIMA_OK) {
        return status;
      }
    }

    if (avcodec_send_frame(encoder_.get(), nullptr) < 0) {
      return ZAIMA_ERR_ENGINE;
    }
    return drain_encoder();
  }

private:
  ZaimaStatus drain_encoder() {
    while (true) {
      const int ret = avcodec_receive_packet(encoder_.get(), packet_.get());
      if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
        return ZAIMA_OK;
      }
      if (ret < 0) {
        return ZAIMA_ERR_ENGINE;
      }
      AVStream* output_stream = output_->streams[output_index_];
      av_packet_rescale_ts(packet_.get(), encoder_->time_base, output_stream->time_base);
      packet_->stream_index = output_index_;
      packet_->pos = -1;
      if (av_interleaved_write_frame(output_, packet_.get()) < 0) {
        return ZAIMA_ERR_ENGINE;
      }
    }
  }

  ZaimaStatus encode_fifo(bool flush) {
    while (fifo_ != nullptr) {
      const int available = av_audio_fifo_size(fifo_.get());
      if (available < frame_size_ && !(flush && available > 0)) {
        break;
      }
      const int chunk = std::min(frame_size_, available);
      if (av_frame_make_writable(encode_frame_.get()) < 0) {
        return ZAIMA_ERR_ENGINE;
      }
      if (av_audio_fifo_read(fifo_.get(), reinterpret_cast<void**>(encode_frame_->data), chunk) <
          chunk) {
        return ZAIMA_ERR_ENGINE;
      }
      encode_frame_->nb_samples = chunk;
      encode_frame_->pts = next_pts_;
      next_pts_ += chunk;
      if (avcodec_send_frame(encoder_.get(), encode_frame_.get()) < 0) {
        return ZAIMA_ERR_ENGINE;
      }
      const ZaimaStatus status = drain_encoder();
      if (status != ZAIMA_OK) {
        return status;
      }
    }
    return ZAIMA_OK;
  }

  ZaimaStatus init_conversion(AVFrame* frame) {
    if (resampler_ != nullptr) {
      return ZAIMA_OK;
    }

    ChannelLayoutHolder input_layout;
    if (frame->ch_layout.nb_channels > 0 && frame->ch_layout.order != AV_CHANNEL_ORDER_UNSPEC) {
      if (av_channel_layout_copy(input_layout.get(), &frame->ch_layout) < 0) {
        return ZAIMA_ERR_ENGINE;
      }
    } else {
      av_channel_layout_default(
          input_layout.get(), frame->ch_layout.nb_channels > 0 ? frame->ch_layout.nb_channels : 2);
    }

    SwrContext* raw = nullptr;
    const int ret = swr_alloc_set_opts2(
        &raw, &encoder_->ch_layout, encoder_->sample_fmt, encoder_->sample_rate, input_layout.get(),
        static_cast<AVSampleFormat>(frame->format), frame->sample_rate, 0, nullptr);
    if (ret < 0 || raw == nullptr) {
      return ZAIMA_ERR_ENGINE;
    }
    resampler_.reset(raw);
    if (swr_init(resampler_.get()) < 0) {
      return ZAIMA_ERR_ENGINE;
    }

    fifo_.reset(
        av_audio_fifo_alloc(encoder_->sample_fmt, encoder_->ch_layout.nb_channels, frame_size_));
    if (fifo_ == nullptr) {
      return ZAIMA_ERR_OUT_OF_MEMORY;
    }

    encode_frame_->format = encoder_->sample_fmt;
    encode_frame_->sample_rate = encoder_->sample_rate;
    if (av_channel_layout_copy(&encode_frame_->ch_layout, &encoder_->ch_layout) < 0) {
      return ZAIMA_ERR_ENGINE;
    }
    encode_frame_->nb_samples = frame_size_;
    if (av_frame_get_buffer(encode_frame_.get(), 0) < 0) {
      return ZAIMA_ERR_OUT_OF_MEMORY;
    }
    return ZAIMA_OK;
  }

  ZaimaStatus process_frame(AVFrame* frame) {
    const ZaimaStatus init_status = init_conversion(frame);
    if (init_status != ZAIMA_OK) {
      return init_status;
    }

    const int out_samples = swr_get_out_samples(resampler_.get(), frame->nb_samples);
    if (out_samples <= 0) {
      return ZAIMA_OK;
    }
    converted_->format = encoder_->sample_fmt;
    converted_->sample_rate = encoder_->sample_rate;
    if (av_channel_layout_copy(&converted_->ch_layout, &encoder_->ch_layout) < 0) {
      return ZAIMA_ERR_ENGINE;
    }
    converted_->nb_samples = out_samples;
    if (av_frame_get_buffer(converted_.get(), 0) < 0) {
      return ZAIMA_ERR_OUT_OF_MEMORY;
    }

    const int converted_samples =
        swr_convert(resampler_.get(), converted_->data, out_samples,
                    const_cast<const uint8_t**>(frame->extended_data), frame->nb_samples);
    if (converted_samples < 0) {
      av_frame_unref(converted_.get());
      return ZAIMA_ERR_ENGINE;
    }
    if (converted_samples > 0 &&
        av_audio_fifo_write(fifo_.get(), reinterpret_cast<void**>(converted_->data),
                            converted_samples) < converted_samples) {
      av_frame_unref(converted_.get());
      return ZAIMA_ERR_OUT_OF_MEMORY;
    }
    av_frame_unref(converted_.get());
    return encode_fifo(false);
  }

  ZaimaStatus drain_decoder() {
    while (true) {
      const int ret = avcodec_receive_frame(decoder_.get(), decoded_.get());
      if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
        return ZAIMA_OK;
      }
      if (ret < 0) {
        return ZAIMA_ERR_ENGINE;
      }
      const ZaimaStatus status = process_frame(decoded_.get());
      av_frame_unref(decoded_.get());
      if (status != ZAIMA_OK) {
        return status;
      }
    }
  }

  AVFormatContext* output_ = nullptr;
  int output_index_ = -1;
  CodecContextPtr decoder_;
  CodecContextPtr encoder_;
  SwrPtr resampler_;
  AudioFifoPtr fifo_;
  PacketPtr packet_;
  FramePtr decoded_;
  FramePtr converted_;
  FramePtr encode_frame_;
  int frame_size_ = kDefaultAudioFrameSize;
  int64_t next_pts_ = 0;
  int input_index_ = -1;
};

ZaimaStatus transcode_video(const ZaimaJob& job, ZaimaProgressCallback cb, void* user_data,
                            const eco::Settings& settings) {
  InputFormatPtr input;
  ZaimaStatus status = open_input(job.input_path, &input);
  if (status != ZAIMA_OK) {
    return status;
  }

  const int video_index = av_find_best_stream(input.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
  if (video_index < 0) {
    return ZAIMA_ERR_UNSUPPORTED;
  }
  AVStream* input_video = input->streams[video_index];

  const int64_t duration_us = input_duration_us(input.get(), input_video);
  if (job.target_size_bytes > 0 && duration_us <= 0) {
    return ZAIMA_ERR_UNSUPPORTED;
  }

  OutputFormatContext output;
  status = create_output(job.output_path, &output);
  if (status != ZAIMA_OK) {
    return status;
  }
  const bool global_header = (output.get()->oformat->flags & AVFMT_GLOBALHEADER) != 0;
  const PresetTuning tuning = tuning_for(job.preset);
  const bool encode_audio = job.preset != ZAIMA_PRESET_NONE || job.target_size_bytes > 0;

  int64_t audio_bit_rate = 0;
  bool audio_encoding = false;
  AudioPipeline audio_pipeline;
  std::vector<int> audio_map(input->nb_streams, -1);

  if (encode_audio) {
    const int audio_index =
        av_find_best_stream(input.get(), AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (audio_index >= 0) {
      const char* container_codec = preset_audio_codec(output.get());
      const std::string codec_name =
          job.audio_codec.empty() ? std::string(container_codec != nullptr ? container_codec : "")
                                  : normalize_audio_codec(job.audio_codec);
      if (codec_name.empty()) {
        return ZAIMA_ERR_UNSUPPORTED;
      }
      AudioEncodeTarget target;
      target.channels = 2;
      target.bit_rate = tuning.audio_bit_rate > 0 ? tuning.audio_bit_rate : 128000;
      target.quality = job.quality;
      target.thread_count = thread_count_for(settings);
      target.global_header = global_header;
      status = audio_pipeline.init(output.get(), input->streams[audio_index], codec_name.c_str(),
                                   target);
      if (status != ZAIMA_OK) {
        return status;
      }
      audio_bit_rate = target.bit_rate;
      audio_encoding = true;
    }
  } else {
    for (unsigned int index = 0; index < input->nb_streams; ++index) {
      AVStream* stream = input->streams[index];
      if (stream->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) {
        continue;
      }
      if (!container_supports(output.get(), stream->codecpar->codec_id)) {
        continue;
      }
      AVStream* out_stream = add_stream(output.get(), stream->codecpar);
      if (out_stream == nullptr) {
        return ZAIMA_ERR_OUT_OF_MEMORY;
      }
      out_stream->time_base = stream->time_base;
      audio_map[index] = out_stream->index;
    }
  }

  const std::string requested = job.video_codec.empty()
                                    ? default_video_encoder(lowercase_extension(job.output_path))
                                    : normalize_video_codec(job.video_codec);
  const AVCodec* cpu_codec = avcodec_find_encoder_by_name(requested.c_str());
  if (cpu_codec == nullptr) {
    return ZAIMA_ERR_UNSUPPORTED;
  }

  int output_width = 0;
  int output_height = 0;
  compute_output_size(input_video->codecpar->width, input_video->codecpar->height, job.target_width,
                      job.target_height, &output_width, &output_height);
  if (tuning.cap_720p && job.target_width == 0 && job.target_height == 0) {
    cap_resolution(720, &output_width, &output_height);
  }

  AVRational frame_rate = av_guess_frame_rate(input.get(), input_video, nullptr);
  if (frame_rate.num <= 0 || frame_rate.den <= 0) {
    frame_rate = AVRational{25, 1};
  }

  VideoEncodeSettings encode_settings{};
  encode_settings.width = output_width;
  encode_settings.height = output_height;
  encode_settings.fps = frame_rate;
  encode_settings.quality = job.quality;
  encode_settings.thread_count = thread_count_for(settings);
  encode_settings.eco = settings.lower_priority;
  encode_settings.global_header = global_header;
  encode_settings.crf = tuning.crf;
  encode_settings.encoder_preset = tuning.encoder_preset;
  if (job.target_size_bytes > 0) {
    const int64_t bit_rate =
        target_video_bit_rate(job.target_size_bytes, duration_us, audio_bit_rate);
    if (bit_rate <= 0) {
      return ZAIMA_ERR_INVALID_ARG;
    }
    // Single-pass ABR overshoots on short clips; keep 15% headroom so the
    // container stays under target_size_bytes.
    encode_settings.target_bit_rate = bit_rate * 85 / 100;
  }

  OpenedVideoEncoder encoder;
  if (job.accel_mode != ZAIMA_ACCEL_CPU_ONLY) {
    ZaimaSystemCaps caps{};
    if (zaima_get_system_caps(&caps) == ZAIMA_OK && caps.has_hw_video_enc) {
      const char* hardware_name = hw_encoder_name(cpu_codec->id, caps.hw_backend);
      const AVCodec* hardware_codec =
          hardware_name != nullptr ? avcodec_find_encoder_by_name(hardware_name) : nullptr;
      if (hardware_codec != nullptr && hardware_codec->id == cpu_codec->id) {
        open_video_encoder(hardware_codec, encode_settings, hw_device_type_for(caps.hw_backend),
                           &encoder);
      }
    }
    if (encoder.ctx == nullptr && job.accel_mode == ZAIMA_ACCEL_GPU_ONLY) {
      return ZAIMA_ERR_UNSUPPORTED;
    }
  } else if (job.accel_mode == ZAIMA_ACCEL_GPU_ONLY) {
    return ZAIMA_ERR_UNSUPPORTED;
  }

  if (encoder.ctx == nullptr &&
      !open_video_encoder(cpu_codec, encode_settings, AV_HWDEVICE_TYPE_NONE, &encoder)) {
    return ZAIMA_ERR_UNSUPPORTED;
  }

  if (!container_supports(output.get(), encoder.ctx->codec_id)) {
    return ZAIMA_ERR_UNSUPPORTED;
  }

  AVStream* output_video = avformat_new_stream(output.get(), nullptr);
  if (output_video == nullptr) {
    return ZAIMA_ERR_OUT_OF_MEMORY;
  }
  output_video->time_base = encoder.ctx->time_base;
  if (avcodec_parameters_from_context(output_video->codecpar, encoder.ctx.get()) < 0) {
    return ZAIMA_ERR_ENGINE;
  }

  const AVCodec* decoder_codec = avcodec_find_decoder(input_video->codecpar->codec_id);
  if (decoder_codec == nullptr) {
    return ZAIMA_ERR_UNSUPPORTED;
  }
  CodecContextPtr decoder(avcodec_alloc_context3(decoder_codec));
  if (decoder == nullptr) {
    return ZAIMA_ERR_OUT_OF_MEMORY;
  }
  if (avcodec_parameters_to_context(decoder.get(), input_video->codecpar) < 0) {
    return ZAIMA_ERR_ENGINE;
  }
  decoder->thread_count = encode_settings.thread_count;
  if (avcodec_open2(decoder.get(), decoder_codec, nullptr) < 0) {
    return ZAIMA_ERR_ENGINE;
  }

  OutputGuard guard(job.output_path);
  if (!(output.get()->oformat->flags & AVFMT_NOFILE) &&
      avio_open(&output.get()->pb, job.output_path.c_str(), AVIO_FLAG_WRITE) < 0) {
    return ZAIMA_ERR_IO;
  }
  if (write_output_header(output.get(), job.output_path) < 0) {
    return ZAIMA_ERR_ENGINE;
  }

  ProgressReporter progress(job, cb, user_data, duration_us, file_size(job.input_path));
  progress.opening();

  PacketPtr packet(av_packet_alloc());
  FramePtr frame(av_frame_alloc());
  if (packet == nullptr || frame == nullptr) {
    return ZAIMA_ERR_OUT_OF_MEMORY;
  }

  SwsPtr scaler;
  int64_t next_pts = 0;
  std::vector<int64_t> audio_next_pts(input->nb_streams, 0);

  auto process_frame = [&](AVFrame* decoded) -> ZaimaStatus {
    if (progress.cancelled()) {
      return ZAIMA_ERR_CANCELLED;
    }
    if (scaler == nullptr) {
      scaler.reset(sws_getContext(
          decoded->width, decoded->height, static_cast<AVPixelFormat>(decoded->format),
          output_width, output_height, encoder.sw_format, SWS_BILINEAR, nullptr, nullptr, nullptr));
      if (scaler == nullptr) {
        return ZAIMA_ERR_ENGINE;
      }
    }

    FramePtr converted(av_frame_alloc());
    if (converted == nullptr) {
      return ZAIMA_ERR_OUT_OF_MEMORY;
    }
    converted->format = encoder.sw_format;
    converted->width = output_width;
    converted->height = output_height;
    if (av_frame_get_buffer(converted.get(), 0) < 0) {
      return ZAIMA_ERR_OUT_OF_MEMORY;
    }
    sws_scale(scaler.get(), decoded->data, decoded->linesize, 0, decoded->height, converted->data,
              converted->linesize);

    AVFrame* to_encode = converted.get();
    FramePtr hardware;
    if (encoder.hw_upload) {
      hardware.reset(av_frame_alloc());
      if (hardware == nullptr) {
        return ZAIMA_ERR_OUT_OF_MEMORY;
      }
      hardware->format = encoder.ctx->pix_fmt;
      hardware->width = output_width;
      hardware->height = output_height;
      if (av_hwframe_get_buffer(encoder.frames.get(), hardware.get(), 0) < 0) {
        return ZAIMA_ERR_ENGINE;
      }
      if (av_hwframe_transfer_data(hardware.get(), converted.get(), 0) < 0) {
        return ZAIMA_ERR_ENGINE;
      }
      to_encode = hardware.get();
    }
    to_encode->pts = next_pts++;

    if (avcodec_send_frame(encoder.ctx.get(), to_encode) < 0) {
      return ZAIMA_ERR_ENGINE;
    }
    while (true) {
      const int ret = avcodec_receive_packet(encoder.ctx.get(), packet.get());
      if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
        break;
      }
      if (ret < 0) {
        return ZAIMA_ERR_ENGINE;
      }
      av_packet_rescale_ts(packet.get(), encoder.ctx->time_base, output_video->time_base);
      packet->stream_index = output_video->index;
      if (packet->duration <= 0) {
        packet->duration =
            av_rescale_q(1, av_inv_q(encoder.ctx->framerate), output_video->time_base);
      }
      packet->pos = -1;
      if (av_interleaved_write_frame(output.get(), packet.get()) < 0) {
        return ZAIMA_ERR_ENGINE;
      }
    }
    return ZAIMA_OK;
  };

  auto drain_decoder = [&]() -> ZaimaStatus {
    while (true) {
      const int ret = avcodec_receive_frame(decoder.get(), frame.get());
      if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
        return ZAIMA_OK;
      }
      if (ret < 0) {
        return ZAIMA_ERR_ENGINE;
      }
      const ZaimaStatus frame_status = process_frame(frame.get());
      av_frame_unref(frame.get());
      if (frame_status != ZAIMA_OK) {
        return frame_status;
      }
    }
  };

  while (true) {
    const int ret = av_read_frame(input.get(), packet.get());
    if (ret == AVERROR_EOF) {
      break;
    }
    if (ret < 0) {
      return ZAIMA_ERR_ENGINE;
    }
    if (progress.cancelled()) {
      return ZAIMA_ERR_CANCELLED;
    }

    const int stream_index = packet->stream_index;
    if (stream_index == video_index) {
      progress.update(packet->pts != AV_NOPTS_VALUE ? packet->pts : packet->dts,
                      input_video->time_base, avio_tell(input->pb));
      if (avcodec_send_packet(decoder.get(), packet.get()) < 0) {
        return ZAIMA_ERR_ENGINE;
      }
      const ZaimaStatus frame_status = drain_decoder();
      if (frame_status != ZAIMA_OK) {
        return frame_status;
      }
    } else if (audio_encoding && stream_index == audio_pipeline.input_index()) {
      AVStream* input_stream = input->streams[stream_index];
      progress.update(packet->pts != AV_NOPTS_VALUE ? packet->pts : packet->dts,
                      input_stream->time_base, avio_tell(input->pb));
      status = audio_pipeline.push_packet(packet.get());
      if (status != ZAIMA_OK) {
        return status;
      }
    } else if (stream_index >= 0 && static_cast<std::size_t>(stream_index) < audio_map.size() &&
               audio_map[stream_index] >= 0) {
      AVStream* input_stream = input->streams[stream_index];
      AVStream* output_stream = output.get()->streams[audio_map[stream_index]];
      ensure_packet_timestamps(packet.get(), &audio_next_pts[stream_index]);
      av_packet_rescale_ts(packet.get(), input_stream->time_base, output_stream->time_base);
      packet->stream_index = output_stream->index;
      packet->pos = -1;
      if (av_interleaved_write_frame(output.get(), packet.get()) < 0) {
        return ZAIMA_ERR_ENGINE;
      }
    }
    av_packet_unref(packet.get());
  }

  if (avcodec_send_packet(decoder.get(), nullptr) < 0) {
    return ZAIMA_ERR_ENGINE;
  }
  const ZaimaStatus flush_status = drain_decoder();
  if (flush_status != ZAIMA_OK) {
    return flush_status;
  }

  if (avcodec_send_frame(encoder.ctx.get(), nullptr) < 0) {
    return ZAIMA_ERR_ENGINE;
  }
  while (true) {
    const int ret = avcodec_receive_packet(encoder.ctx.get(), packet.get());
    if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
      break;
    }
    if (ret < 0) {
      return ZAIMA_ERR_ENGINE;
    }
    av_packet_rescale_ts(packet.get(), encoder.ctx->time_base, output_video->time_base);
    packet->stream_index = output_video->index;
    if (packet->duration <= 0) {
      packet->duration = av_rescale_q(1, av_inv_q(encoder.ctx->framerate), output_video->time_base);
    }
    packet->pos = -1;
    if (av_interleaved_write_frame(output.get(), packet.get()) < 0) {
      return ZAIMA_ERR_ENGINE;
    }
  }

  if (audio_encoding) {
    status = audio_pipeline.flush();
    if (status != ZAIMA_OK) {
      return status;
    }
  }

  if (av_write_trailer(output.get()) < 0) {
    return ZAIMA_ERR_ENGINE;
  }
  progress.finish();
  guard.commit();
  return ZAIMA_OK;
}

ZaimaStatus transcode_audio(const ZaimaJob& job, ZaimaProgressCallback cb, void* user_data,
                            const eco::Settings& settings) {
  InputFormatPtr input;
  ZaimaStatus status = open_input(job.input_path, &input);
  if (status != ZAIMA_OK) {
    return status;
  }

  const int audio_index = av_find_best_stream(input.get(), AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
  if (audio_index < 0) {
    return ZAIMA_ERR_UNSUPPORTED;
  }
  AVStream* input_audio = input->streams[audio_index];
  const int64_t duration_us = input_duration_us(input.get(), input_audio);
  if (job.target_size_bytes > 0 && duration_us <= 0) {
    return ZAIMA_ERR_UNSUPPORTED;
  }

  OutputFormatContext output;
  status = create_output(job.output_path, &output);
  if (status != ZAIMA_OK) {
    return status;
  }
  const bool global_header = (output.get()->oformat->flags & AVFMT_GLOBALHEADER) != 0;

  const std::string requested = job.audio_codec.empty()
                                    ? default_audio_encoder(lowercase_extension(job.output_path))
                                    : normalize_audio_codec(job.audio_codec);

  AudioEncodeTarget target;
  target.quality = job.quality;
  target.thread_count = thread_count_for(settings);
  target.global_header = global_header;
  const PresetTuning tuning = tuning_for(job.preset);
  if (tuning.audio_bit_rate > 0) {
    target.bit_rate = tuning.audio_bit_rate;
    target.channels = 2;
  }
  if (job.target_size_bytes > 0) {
    const int64_t bit_rate = target_audio_bit_rate(job.target_size_bytes, duration_us);
    if (bit_rate <= 0) {
      return ZAIMA_ERR_INVALID_ARG;
    }
    target.bit_rate = static_cast<int>(bit_rate);
  }

  AudioPipeline pipeline;
  status = pipeline.init(output.get(), input_audio, requested.c_str(), target);
  if (status != ZAIMA_OK) {
    return status;
  }

  OutputGuard guard(job.output_path);
  if (!(output.get()->oformat->flags & AVFMT_NOFILE) &&
      avio_open(&output.get()->pb, job.output_path.c_str(), AVIO_FLAG_WRITE) < 0) {
    return ZAIMA_ERR_IO;
  }
  if (write_output_header(output.get(), job.output_path) < 0) {
    return ZAIMA_ERR_ENGINE;
  }

  ProgressReporter progress(job, cb, user_data, duration_us, file_size(job.input_path));
  progress.opening();

  PacketPtr packet(av_packet_alloc());
  if (packet == nullptr) {
    return ZAIMA_ERR_OUT_OF_MEMORY;
  }

  while (true) {
    const int ret = av_read_frame(input.get(), packet.get());
    if (ret == AVERROR_EOF) {
      break;
    }
    if (ret < 0) {
      return ZAIMA_ERR_ENGINE;
    }
    if (progress.cancelled()) {
      return ZAIMA_ERR_CANCELLED;
    }

    if (packet->stream_index == audio_index) {
      progress.update(packet->pts != AV_NOPTS_VALUE ? packet->pts : packet->dts,
                      input_audio->time_base, avio_tell(input->pb));
      status = pipeline.push_packet(packet.get());
      if (status != ZAIMA_OK) {
        return status;
      }
    }
    av_packet_unref(packet.get());
  }

  status = pipeline.flush();
  if (status != ZAIMA_OK) {
    return status;
  }

  if (av_write_trailer(output.get()) < 0) {
    return ZAIMA_ERR_ENGINE;
  }
  progress.finish();
  guard.commit();
  return ZAIMA_OK;
}

}  // namespace

ZaimaStatus process_video(const ZaimaJob& job, ZaimaProgressCallback cb, void* user_data,
                          const eco::Settings& settings) {
  ZaimaStatus status = validate_job_paths(job);
  if (status != ZAIMA_OK) {
    return status;
  }
  status = validate_target_size(job);
  if (status != ZAIMA_OK) {
    return status;
  }
  if (job.stream_copy) {
    if (job.target_width > 0 || job.target_height > 0) {
      return ZAIMA_ERR_INVALID_ARG;
    }
    return remux(job, AVMEDIA_TYPE_VIDEO, cb, user_data);
  }
  return transcode_video(job, cb, user_data, settings);
}

ZaimaStatus process_audio(const ZaimaJob& job, ZaimaProgressCallback cb, void* user_data,
                          const eco::Settings& settings) {
  ZaimaStatus status = validate_job_paths(job);
  if (status != ZAIMA_OK) {
    return status;
  }
  status = validate_target_size(job);
  if (status != ZAIMA_OK) {
    return status;
  }
  if (job.stream_copy) {
    return remux(job, AVMEDIA_TYPE_AUDIO, cb, user_data);
  }
  if (job.accel_mode == ZAIMA_ACCEL_GPU_ONLY) {
    return ZAIMA_ERR_UNSUPPORTED;
  }
  return transcode_audio(job, cb, user_data, settings);
}

ZaimaStatus process_audio_to_video(const ZaimaJob& job, ZaimaProgressCallback cb, void* user_data,
                                   const eco::Settings& settings) {
  ZaimaStatus status = validate_job_paths(job);
  if (status != ZAIMA_OK) {
    return status;
  }
  if (job.cover_image_path.empty() || !file_exists(job.cover_image_path)) {
    return ZAIMA_ERR_INVALID_ARG;
  }
  if (job.target_size_bytes > 0 &&
      (job.target_size_bytes < 4096 || job.target_size_bytes > (1ULL << 40))) {
    return ZAIMA_ERR_INVALID_ARG;
  }
  if (job.accel_mode == ZAIMA_ACCEL_GPU_ONLY) {
    return ZAIMA_ERR_UNSUPPORTED;
  }

  InputFormatPtr audio_input;
  status = open_input(job.input_path, &audio_input);
  if (status != ZAIMA_OK) {
    return status;
  }
  const int audio_index =
      av_find_best_stream(audio_input.get(), AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
  if (audio_index < 0) {
    return ZAIMA_ERR_UNSUPPORTED;
  }
  AVStream* input_audio = audio_input->streams[audio_index];
  const int64_t duration_us = input_duration_us(audio_input.get(), input_audio);
  if (duration_us <= 0) {
    return ZAIMA_ERR_UNSUPPORTED;
  }

  InputFormatPtr cover_input;
  status = open_input(job.cover_image_path, &cover_input);
  if (status != ZAIMA_OK) {
    return status;
  }
  const int cover_index =
      av_find_best_stream(cover_input.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
  if (cover_index < 0) {
    return ZAIMA_ERR_UNSUPPORTED;
  }
  AVStream* cover_stream = cover_input->streams[cover_index];
  const AVCodec* cover_codec = avcodec_find_decoder(cover_stream->codecpar->codec_id);
  if (cover_codec == nullptr) {
    return ZAIMA_ERR_UNSUPPORTED;
  }
  CodecContextPtr cover_decoder(avcodec_alloc_context3(cover_codec));
  if (cover_decoder == nullptr) {
    return ZAIMA_ERR_OUT_OF_MEMORY;
  }
  if (avcodec_parameters_to_context(cover_decoder.get(), cover_stream->codecpar) < 0) {
    return ZAIMA_ERR_ENGINE;
  }
  if (avcodec_open2(cover_decoder.get(), cover_codec, nullptr) < 0) {
    return ZAIMA_ERR_UNSUPPORTED;
  }

  FramePtr cover_frame(av_frame_alloc());
  PacketPtr cover_packet(av_packet_alloc());
  if (cover_frame == nullptr || cover_packet == nullptr) {
    return ZAIMA_ERR_OUT_OF_MEMORY;
  }

  bool got_cover = false;
  while (!got_cover) {
    const int ret = av_read_frame(cover_input.get(), cover_packet.get());
    if (ret == AVERROR_EOF) {
      break;
    }
    if (ret < 0) {
      return ZAIMA_ERR_ENGINE;
    }
    if (cover_packet->stream_index == cover_index) {
      if (avcodec_send_packet(cover_decoder.get(), cover_packet.get()) < 0) {
        return ZAIMA_ERR_ENGINE;
      }
      if (avcodec_receive_frame(cover_decoder.get(), cover_frame.get()) == 0) {
        got_cover = true;
      }
    }
    av_packet_unref(cover_packet.get());
  }
  if (!got_cover && avcodec_send_packet(cover_decoder.get(), nullptr) == 0 &&
      avcodec_receive_frame(cover_decoder.get(), cover_frame.get()) == 0) {
    got_cover = true;
  }
  if (!got_cover) {
    return ZAIMA_ERR_UNSUPPORTED;
  }

  int output_width = 0;
  int output_height = 0;
  compute_output_size(cover_frame->width, cover_frame->height, job.target_width, job.target_height,
                      &output_width, &output_height);

  OutputFormatContext output;
  status = create_output(job.output_path, &output);
  if (status != ZAIMA_OK) {
    return status;
  }
  const bool global_header = (output.get()->oformat->flags & AVFMT_GLOBALHEADER) != 0;

  const std::string requested =
      job.video_codec.empty()
          ? (lowercase_extension(job.output_path) == ".webm" ? "libvpx-vp9" : "libx264")
          : normalize_video_codec(job.video_codec);
  const AVCodec* video_codec = avcodec_find_encoder_by_name(requested.c_str());
  if (video_codec == nullptr) {
    return ZAIMA_ERR_UNSUPPORTED;
  }

  const PresetTuning tuning = tuning_for(job.preset);
  const int frames_per_second = 1;
  VideoEncodeSettings video_settings{};
  video_settings.width = output_width;
  video_settings.height = output_height;
  video_settings.fps = AVRational{frames_per_second, 1};
  video_settings.quality = job.quality;
  video_settings.thread_count = thread_count_for(settings);
  video_settings.gop_size = 1;
  video_settings.eco = settings.lower_priority;
  video_settings.global_header = global_header;
  video_settings.crf = tuning.crf;
  video_settings.encoder_preset = tuning.encoder_preset;
  if (std::strcmp(requested.c_str(), "libx264") == 0 ||
      std::strcmp(requested.c_str(), "libx265") == 0) {
    video_settings.tune = "stillimage";
  }

  const bool copy_audio = job.target_size_bytes == 0 &&
                          container_supports(output.get(), input_audio->codecpar->codec_id);
  int output_audio_index = -1;
  int64_t audio_bit_rate = 0;
  bool audio_encoding = false;
  AudioPipeline audio_pipeline;

  if (copy_audio) {
    AVStream* output_audio = add_stream(output.get(), input_audio->codecpar);
    if (output_audio == nullptr) {
      return ZAIMA_ERR_OUT_OF_MEMORY;
    }
    output_audio->time_base = input_audio->time_base;
    output_audio_index = output_audio->index;
  } else {
    const char* container_codec = preset_audio_codec(output.get());
    const std::string codec_name =
        job.audio_codec.empty() ? std::string(container_codec != nullptr ? container_codec : "")
                                : normalize_audio_codec(job.audio_codec);
    if (codec_name.empty()) {
      return ZAIMA_ERR_UNSUPPORTED;
    }
    AudioEncodeTarget target;
    target.channels = 2;
    target.bit_rate = tuning.audio_bit_rate > 0 ? tuning.audio_bit_rate : 128000;
    target.quality = job.quality;
    target.thread_count = thread_count_for(settings);
    target.global_header = global_header;
    status = audio_pipeline.init(output.get(), input_audio, codec_name.c_str(), target);
    if (status != ZAIMA_OK) {
      return status;
    }
    audio_bit_rate = target.bit_rate;
    audio_encoding = true;
  }

  if (job.target_size_bytes > 0) {
    const int64_t bit_rate =
        target_video_bit_rate(job.target_size_bytes, duration_us, audio_bit_rate);
    if (bit_rate <= 0) {
      return ZAIMA_ERR_INVALID_ARG;
    }
    // Single-pass ABR overshoots on short clips; keep 15% headroom so the
    // container stays under target_size_bytes.
    video_settings.target_bit_rate = bit_rate * 85 / 100;
  }

  OpenedVideoEncoder encoder;
  if (!open_video_encoder(video_codec, video_settings, AV_HWDEVICE_TYPE_NONE, &encoder)) {
    return ZAIMA_ERR_UNSUPPORTED;
  }
  if (encoder.sw_format != AV_PIX_FMT_YUV420P || encoder.hw_upload) {
    return ZAIMA_ERR_UNSUPPORTED;
  }
  if (!container_supports(output.get(), encoder.ctx->codec_id)) {
    return ZAIMA_ERR_UNSUPPORTED;
  }

  AVStream* output_video = avformat_new_stream(output.get(), nullptr);
  if (output_video == nullptr) {
    return ZAIMA_ERR_OUT_OF_MEMORY;
  }
  output_video->time_base = encoder.ctx->time_base;
  if (avcodec_parameters_from_context(output_video->codecpar, encoder.ctx.get()) < 0) {
    return ZAIMA_ERR_ENGINE;
  }

  SwsPtr scaler(sws_getContext(
      cover_frame->width, cover_frame->height, static_cast<AVPixelFormat>(cover_frame->format),
      output_width, output_height, AV_PIX_FMT_YUV420P, SWS_BILINEAR, nullptr, nullptr, nullptr));
  if (scaler == nullptr) {
    return ZAIMA_ERR_ENGINE;
  }
  FramePtr still_frame(av_frame_alloc());
  FramePtr encode_frame(av_frame_alloc());
  if (still_frame == nullptr || encode_frame == nullptr) {
    return ZAIMA_ERR_OUT_OF_MEMORY;
  }
  still_frame->format = AV_PIX_FMT_YUV420P;
  still_frame->width = output_width;
  still_frame->height = output_height;
  if (av_frame_get_buffer(still_frame.get(), 0) < 0) {
    return ZAIMA_ERR_OUT_OF_MEMORY;
  }
  sws_scale(scaler.get(), cover_frame->data, cover_frame->linesize, 0, cover_frame->height,
            still_frame->data, still_frame->linesize);

  encode_frame->format = AV_PIX_FMT_YUV420P;
  encode_frame->width = output_width;
  encode_frame->height = output_height;
  if (av_frame_get_buffer(encode_frame.get(), 0) < 0) {
    return ZAIMA_ERR_OUT_OF_MEMORY;
  }

  OutputGuard guard(job.output_path);
  if (!(output.get()->oformat->flags & AVFMT_NOFILE) &&
      avio_open(&output.get()->pb, job.output_path.c_str(), AVIO_FLAG_WRITE) < 0) {
    return ZAIMA_ERR_IO;
  }
  if (write_output_header(output.get(), job.output_path) < 0) {
    return ZAIMA_ERR_ENGINE;
  }
  ProgressReporter progress(job, cb, user_data, duration_us, file_size(job.input_path));
  progress.opening();

  PacketPtr packet(av_packet_alloc());
  if (packet == nullptr) {
    return ZAIMA_ERR_OUT_OF_MEMORY;
  }
  int64_t audio_next_pts = 0;

  const int64_t frames_total =
      std::max<int64_t>(1, (duration_us * frames_per_second + 999999) / 1000000);
  int64_t next_frame = 0;

  auto emit_frame = [&]() -> ZaimaStatus {
    if (progress.cancelled()) {
      return ZAIMA_ERR_CANCELLED;
    }
    if (av_frame_make_writable(encode_frame.get()) < 0) {
      return ZAIMA_ERR_ENGINE;
    }
    if (av_frame_copy(encode_frame.get(), still_frame.get()) < 0) {
      return ZAIMA_ERR_ENGINE;
    }
    encode_frame->pts = next_frame;
    ++next_frame;
    if (avcodec_send_frame(encoder.ctx.get(), encode_frame.get()) < 0) {
      return ZAIMA_ERR_ENGINE;
    }
    while (true) {
      const int ret = avcodec_receive_packet(encoder.ctx.get(), packet.get());
      if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
        break;
      }
      if (ret < 0) {
        return ZAIMA_ERR_ENGINE;
      }
      av_packet_rescale_ts(packet.get(), encoder.ctx->time_base, output_video->time_base);
      packet->stream_index = output_video->index;
      if (packet->duration <= 0) {
        packet->duration =
            av_rescale_q(1, av_inv_q(encoder.ctx->framerate), output_video->time_base);
      }
      packet->pos = -1;
      if (av_interleaved_write_frame(output.get(), packet.get()) < 0) {
        return ZAIMA_ERR_ENGINE;
      }
    }
    return ZAIMA_OK;
  };

  while (true) {
    const int ret = av_read_frame(audio_input.get(), packet.get());
    if (ret == AVERROR_EOF) {
      break;
    }
    if (ret < 0) {
      return ZAIMA_ERR_ENGINE;
    }
    if (progress.cancelled()) {
      return ZAIMA_ERR_CANCELLED;
    }

    if (packet->stream_index == audio_index) {
      const int64_t packet_pts = packet->pts != AV_NOPTS_VALUE ? packet->pts : packet->dts;
      const int64_t pts_us = packet_pts != AV_NOPTS_VALUE
                                 ? av_rescale_q(packet_pts, input_audio->time_base, AV_TIME_BASE_Q)
                                 : 0;
      progress.update(packet_pts, input_audio->time_base, avio_tell(audio_input->pb));
      while (next_frame < frames_total && next_frame * 1000000 / frames_per_second <= pts_us) {
        status = emit_frame();
        if (status != ZAIMA_OK) {
          return status;
        }
      }
      if (audio_encoding) {
        status = audio_pipeline.push_packet(packet.get());
        if (status != ZAIMA_OK) {
          return status;
        }
      } else if (output_audio_index >= 0) {
        AVStream* output_audio = output.get()->streams[output_audio_index];
        ensure_packet_timestamps(packet.get(), &audio_next_pts);
        av_packet_rescale_ts(packet.get(), input_audio->time_base, output_audio->time_base);
        packet->stream_index = output_audio->index;
        packet->pos = -1;
        if (av_interleaved_write_frame(output.get(), packet.get()) < 0) {
          return ZAIMA_ERR_ENGINE;
        }
      }
    }
    av_packet_unref(packet.get());
  }

  while (next_frame < frames_total) {
    status = emit_frame();
    if (status != ZAIMA_OK) {
      return status;
    }
  }

  if (audio_encoding) {
    status = audio_pipeline.flush();
    if (status != ZAIMA_OK) {
      return status;
    }
  }

  if (avcodec_send_frame(encoder.ctx.get(), nullptr) < 0) {
    return ZAIMA_ERR_ENGINE;
  }
  while (true) {
    const int ret = avcodec_receive_packet(encoder.ctx.get(), packet.get());
    if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
      break;
    }
    if (ret < 0) {
      return ZAIMA_ERR_ENGINE;
    }
    av_packet_rescale_ts(packet.get(), encoder.ctx->time_base, output_video->time_base);
    packet->stream_index = output_video->index;
    if (packet->duration <= 0) {
      packet->duration = av_rescale_q(1, av_inv_q(encoder.ctx->framerate), output_video->time_base);
    }
    packet->pos = -1;
    if (av_interleaved_write_frame(output.get(), packet.get()) < 0) {
      return ZAIMA_ERR_ENGINE;
    }
  }

  if (av_write_trailer(output.get()) < 0) {
    return ZAIMA_ERR_ENGINE;
  }
  progress.finish();
  guard.commit();
  return ZAIMA_OK;
}

}  // namespace zaima::engine
