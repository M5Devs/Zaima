#ifndef ZAIMA_SRC_MEDIA_ENGINE_HPP
#define ZAIMA_SRC_MEDIA_ENGINE_HPP

#include "eco_mode.hpp"
#include "job_internal.hpp"
#include "zaima/zaima.h"

namespace zaima::engine {

ZaimaStatus process_video(const ZaimaJob& job, ZaimaProgressCallback cb, void* user_data,
                          const eco::Settings& settings);

ZaimaStatus process_audio(const ZaimaJob& job, ZaimaProgressCallback cb, void* user_data,
                          const eco::Settings& settings);

ZaimaStatus process_audio_to_video(const ZaimaJob& job, ZaimaProgressCallback cb, void* user_data,
                                   const eco::Settings& settings);

}  // namespace zaima::engine

#endif  // ZAIMA_SRC_MEDIA_ENGINE_HPP
