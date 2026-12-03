#include "media_engine.hpp"

namespace zaima::engine {

ZaimaStatus process_video(const ZaimaJob&, ZaimaProgressCallback, void*, const eco::Settings&) {
  return ZAIMA_ERR_UNSUPPORTED;
}

ZaimaStatus process_audio(const ZaimaJob&, ZaimaProgressCallback, void*, const eco::Settings&) {
  return ZAIMA_ERR_UNSUPPORTED;
}

ZaimaStatus process_audio_to_video(const ZaimaJob&, ZaimaProgressCallback, void*,
                                   const eco::Settings&) {
  return ZAIMA_ERR_UNSUPPORTED;
}

}  // namespace zaima::engine
