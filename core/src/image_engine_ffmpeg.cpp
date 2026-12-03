#include "image_engine.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
}

namespace zaima::engine {
namespace {

constexpr int kDefaultQuality = 80;
constexpr int kMinQuality = 1;
constexpr int kMaxQuality = 100;

struct FormatDeleter {
  void operator()(AVFormatContext* context) const {
    if (context != nullptr) {
      avformat_close_input(&context);
    }
  }
};

struct OutputFormatDeleter {
  void operator()(AVFormatContext* context) const {
    if (context != nullptr) {
      if (context->pb != nullptr) {
        avio_closep(&context->pb);
      }
      avformat_free_context(context);
    }
  }
};

struct CodecContextDeleter {
  void operator()(AVCodecContext* context) const { avcodec_free_context(&context); }
};

struct FrameDeleter {
  void operator()(AVFrame* frame) const { av_frame_free(&frame); }
};

struct PacketDeleter {
  void operator()(AVPacket* packet) const { av_packet_free(&packet); }
};

struct SwsDeleter {
  void operator()(SwsContext* context) const { sws_freeContext(context); }
};

using FormatPtr = std::unique_ptr<AVFormatContext, FormatDeleter>;
using OutputFormatPtr = std::unique_ptr<AVFormatContext, OutputFormatDeleter>;
using CodecContextPtr = std::unique_ptr<AVCodecContext, CodecContextDeleter>;
using FramePtr = std::unique_ptr<AVFrame, FrameDeleter>;
using PacketPtr = std::unique_ptr<AVPacket, PacketDeleter>;
using SwsPtr = std::unique_ptr<SwsContext, SwsDeleter>;

struct ImageOutput {
  const char* encoder = nullptr;
  AVPixelFormat preferred_format = AV_PIX_FMT_NONE;
  bool jpeg = false;
  bool png = false;
  bool webp = false;
  const char* muxer = "image2";
  bool avif = false;
};

std::string lowercase_extension(const std::string& path) {
  std::string extension = std::filesystem::path(path).extension().string();
  std::transform(extension.begin(), extension.end(), extension.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return extension;
}

bool output_format_for(const std::string& path, ImageOutput* output) {
  const std::string extension = lowercase_extension(path);
  if (extension == ".jpg" || extension == ".jpeg") {
    *output = ImageOutput{"mjpeg", AV_PIX_FMT_YUVJ420P, true, false, false};
    return true;
  }
  if (extension == ".png") {
    *output = ImageOutput{"png", AV_PIX_FMT_RGB24, false, true, false};
    return true;
  }
  if (extension == ".webp") {
    *output = ImageOutput{"libwebp", AV_PIX_FMT_YUV420P, false, false, true};
    return true;
  }
  if (extension == ".avif") {
    *output = ImageOutput{"libaom-av1", AV_PIX_FMT_YUV420P, false, false, false, "avif", true};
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
  return std::clamp(9 - (quality * 9) / kMaxQuality, 0, 9);
}

AVPixelFormat choose_pixel_format(const AVCodec* encoder, AVPixelFormat preferred) {
  const AVPixelFormat* formats = nullptr;
  int format_count = 0;
  if (avcodec_get_supported_config(nullptr, encoder, AV_CODEC_CONFIG_PIX_FORMAT, 0,
                                   reinterpret_cast<const void**>(&formats),
                                   &format_count) < 0 ||
      formats == nullptr) {
    return preferred;
  }
  for (int index = 0; index < format_count && formats[index] != AV_PIX_FMT_NONE; ++index) {
    if (formats[index] == preferred) {
      return preferred;
    }
  }
  return formats[0];
}

bool decode_first_frame(const std::string& path, FramePtr* output, ZaimaStatus* status) {
  AVFormatContext* raw_input = nullptr;
  if (avformat_open_input(&raw_input, path.c_str(), nullptr, nullptr) < 0) {
    *status = ZAIMA_ERR_IO;
    return false;
  }
  FormatPtr input(raw_input);
  if (avformat_find_stream_info(input.get(), nullptr) < 0) {
    *status = ZAIMA_ERR_IO;
    return false;
  }
  const int stream_index =
      av_find_best_stream(input.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
  if (stream_index < 0) {
    *status = ZAIMA_ERR_UNSUPPORTED;
    return false;
  }

  const AVCodecParameters* parameters = input->streams[stream_index]->codecpar;
  const AVCodec* decoder = avcodec_find_decoder(parameters->codec_id);
  if (decoder == nullptr) {
    *status = ZAIMA_ERR_UNSUPPORTED;
    return false;
  }
  CodecContextPtr decoder_context(avcodec_alloc_context3(decoder));
  if (decoder_context == nullptr ||
      avcodec_parameters_to_context(decoder_context.get(), parameters) < 0 ||
      avcodec_open2(decoder_context.get(), decoder, nullptr) < 0) {
    *status = ZAIMA_ERR_ENGINE;
    return false;
  }

  PacketPtr packet(av_packet_alloc());
  FramePtr frame(av_frame_alloc());
  if (packet == nullptr || frame == nullptr) {
    *status = ZAIMA_ERR_OUT_OF_MEMORY;
    return false;
  }

  bool decoded = false;
  while (av_read_frame(input.get(), packet.get()) >= 0) {
    if (packet->stream_index == stream_index) {
      if (avcodec_send_packet(decoder_context.get(), packet.get()) == 0 &&
          avcodec_receive_frame(decoder_context.get(), frame.get()) == 0) {
        decoded = true;
      }
    }
    av_packet_unref(packet.get());
    if (decoded) {
      break;
    }
  }
  if (!decoded) {
    avcodec_send_packet(decoder_context.get(), nullptr);
    decoded = avcodec_receive_frame(decoder_context.get(), frame.get()) == 0;
  }
  if (!decoded) {
    *status = ZAIMA_ERR_ENGINE;
    return false;
  }

  *output = std::move(frame);
  *status = ZAIMA_OK;
  return true;
}

bool encode_image(AVFrame* source, const ImageOutput& output, const ZaimaJob& job,
                  const eco::Settings& settings, ZaimaStatus* status) {
  const AVCodec* encoder = avcodec_find_encoder_by_name(output.encoder);
  if (encoder == nullptr) {
    *status = ZAIMA_ERR_UNSUPPORTED;
    return false;
  }

  const AVPixelFormat pixel_format = choose_pixel_format(encoder, output.preferred_format);
  int width = source->width;
  int height = source->height;
  if (job.target_width > 0 && job.target_height > 0) {
    width = static_cast<int>(job.target_width);
    height = static_cast<int>(job.target_height);
  } else if (job.target_width > 0) {
    width = static_cast<int>(job.target_width);
    height = std::max(1, static_cast<int>(static_cast<int64_t>(source->height) * width /
                                          source->width));
  } else if (job.target_height > 0) {
    height = static_cast<int>(job.target_height);
    width = std::max(1, static_cast<int>(static_cast<int64_t>(source->width) * height /
                                         source->height));
  }
  if (width <= 0 || height <= 0) {
    *status = ZAIMA_ERR_INVALID_ARG;
    return false;
  }

  SwsPtr scaler(sws_getContext(source->width, source->height,
                               static_cast<AVPixelFormat>(source->format), width, height,
                               pixel_format, SWS_BICUBIC, nullptr, nullptr, nullptr));
  if (scaler == nullptr) {
    *status = ZAIMA_ERR_ENGINE;
    return false;
  }

  FramePtr frame(av_frame_alloc());
  if (frame == nullptr) {
    *status = ZAIMA_ERR_OUT_OF_MEMORY;
    return false;
  }
  frame->format = pixel_format;
  frame->width = width;
  frame->height = height;
  frame->pts = 0;
  if (av_frame_get_buffer(frame.get(), 32) < 0) {
    *status = ZAIMA_ERR_OUT_OF_MEMORY;
    return false;
  }
  if (sws_scale(scaler.get(), source->data, source->linesize, 0, source->height, frame->data,
                frame->linesize) <= 0) {
    *status = ZAIMA_ERR_ENGINE;
    return false;
  }

  CodecContextPtr encoder_context(avcodec_alloc_context3(encoder));
  if (encoder_context == nullptr) {
    *status = ZAIMA_ERR_OUT_OF_MEMORY;
    return false;
  }
  encoder_context->width = width;
  encoder_context->height = height;
  encoder_context->pix_fmt = pixel_format;
  encoder_context->time_base = AVRational{1, 1};
  encoder_context->framerate = AVRational{1, 1};
  encoder_context->thread_count = settings.limit_concurrency && settings.concurrency > 0
                                      ? static_cast<int>(settings.concurrency)
                                      : 0;

  const int quality = effective_quality(job.quality);
  if (output.jpeg) {
    encoder_context->flags |= AV_CODEC_FLAG_QSCALE;
    frame->quality = FF_QP2LAMBDA * std::clamp(31 - (quality * 30) / kMaxQuality, 2, 31);
  } else if (output.png) {
    av_opt_set_int(encoder_context->priv_data, "compression_level", png_compression(quality), 0);
  } else if (output.webp) {
    av_opt_set_int(encoder_context->priv_data, "quality", quality, 0);
    av_opt_set_int(encoder_context->priv_data, "lossless", 0, 0);
  } else if (output.avif) {
    const int crf = std::clamp(63 - (quality * 63) / kMaxQuality, 0, 63);
    encoder_context->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    av_opt_set_int(encoder_context->priv_data, "crf", crf, 0);
    av_opt_set_int(encoder_context->priv_data, "cpu-used", 6, 0);
    av_opt_set_int(encoder_context->priv_data, "still-picture", 1, 0);
    av_opt_set(encoder_context->priv_data, "usage", "allintra", 0);
  }

  if (avcodec_open2(encoder_context.get(), encoder, nullptr) < 0) {
    *status = ZAIMA_ERR_ENGINE;
    return false;
  }

  OutputFormatPtr output_context;
  AVFormatContext* raw_output = nullptr;
  if (avformat_alloc_output_context2(&raw_output, nullptr, output.muxer,
                                     job.output_path.c_str()) < 0 ||
      raw_output == nullptr) {
    *status = ZAIMA_ERR_ENGINE;
    return false;
  }
  output_context.reset(raw_output);

  AVStream* stream = avformat_new_stream(output_context.get(), nullptr);
  if (stream == nullptr || avcodec_parameters_from_context(stream->codecpar, encoder_context.get()) <
                               0) {
    *status = ZAIMA_ERR_OUT_OF_MEMORY;
    return false;
  }
  stream->time_base = encoder_context->time_base;

  if ((output_context->oformat->flags & AVFMT_NOFILE) == 0 &&
      avio_open(&output_context->pb, job.output_path.c_str(), AVIO_FLAG_WRITE) < 0) {
    *status = ZAIMA_ERR_IO;
    return false;
  }
  if (avformat_write_header(output_context.get(), nullptr) < 0) {
    *status = ZAIMA_ERR_ENGINE;
    return false;
  }

  PacketPtr packet(av_packet_alloc());
  if (packet == nullptr) {
    *status = ZAIMA_ERR_OUT_OF_MEMORY;
    return false;
  }

  bool written = false;
  auto write_packets = [&]() {
    while (avcodec_receive_packet(encoder_context.get(), packet.get()) == 0) {
      if (packet->pts == AV_NOPTS_VALUE) {
        packet->pts = 0;
      }
      if (packet->dts == AV_NOPTS_VALUE) {
        packet->dts = 0;
      }
      av_packet_rescale_ts(packet.get(), encoder_context->time_base, stream->time_base);
      packet->stream_index = stream->index;
      if (av_interleaved_write_frame(output_context.get(), packet.get()) < 0) {
        return false;
      }
      written = true;
      av_packet_unref(packet.get());
    }
    return true;
  };

  if (avcodec_send_frame(encoder_context.get(), frame.get()) < 0 || !write_packets()) {
    *status = ZAIMA_ERR_ENGINE;
    return false;
  }
  if (avcodec_send_frame(encoder_context.get(), nullptr) < 0 || !write_packets()) {
    *status = ZAIMA_ERR_ENGINE;
    return false;
  }
  if (av_write_trailer(output_context.get()) < 0 || !written) {
    *status = ZAIMA_ERR_ENGINE;
    return false;
  }

  *status = ZAIMA_OK;
  return true;
}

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

  ImageOutput output{};
  if (!output_format_for(job.output_path, &output)) {
    return ZAIMA_ERR_UNSUPPORTED;
  }

  report(cb, user_data, 0.1f, "loading");
  FramePtr frame;
  ZaimaStatus status = ZAIMA_OK;
  if (!decode_first_frame(job.input_path, &frame, &status)) {
    return status;
  }
  if (is_cancelled(job)) {
    return ZAIMA_ERR_CANCELLED;
  }

  report(cb, user_data, 0.5f, "resizing");
  if (!encode_image(frame.get(), output, job, settings, &status)) {
    std::error_code remove_error;
    std::filesystem::remove(job.output_path, remove_error);
    return status;
  }

  report(cb, user_data, 1.0f, "done");
  return ZAIMA_OK;
}

}  // namespace zaima::engine
